// sharc_decode.cpp -- 48-bit instruction word -> Op, and the instruction handlers.
//
// Instruction types follow the ADSP-2116x PGR (ch. 9/10) as the Python reference core decodes
// them (emu/vendor/sharc_emulate_app.py SharcExt._dec_t*, emu/vv21161.py): every type the
// reference implements is decoded the same way, with the same order of effects (compute, then
// memory transfers, then DAG post-modify, then the BDCST broadcast copy).  A word, operation or
// mode this file does not implement decodes to an error op: it stops with the PC and the word
// the first time it is executed (never skipped).
//
// The decode is specialised to one MODE1 configuration (MODE1_KEY bits): SIMD (PEYEN) or not,
// BDCST1/BDCST9, CBUFEN, and whether floating point is in the modelled mode (RND32 = TRUNC = 1,
// ALUSAT = 0).
#include "sharc.hpp"
#include <array>
#include <atomic>
#if defined(__aarch64__) && !defined(SH_NO_PAIR) && !defined(SH_SOFT_FLOAT)
#include <arm_neon.h>
#define SH_NEON 1
#endif

namespace sh {

namespace {

std::vector<std::string>& err_table()
{
    static std::vector<std::string> t;
    return t;
}
uint32_t err_id(const std::string& s)
{
    auto& t = err_table();
    for (size_t k = 0; k < t.size(); ++k) if (t[k] == s) return (uint32_t)k;
    t.push_back(s);
    return (uint32_t)(t.size() - 1);
}

inline int64_t sext(uint64_t v, int bits)
{
    v &= (1ull << bits) - 1;
    return (v >> (bits - 1)) ? (int64_t)v - (int64_t)(1ull << bits) : (int64_t)v;
}

// complementary registers for SIMD (PGR Table 10-3); -1 = none
int cureg(int u)
{
    if (u < 0x10) return 0x50 + u;
    if (u >= 0x50 && u < 0x60) return u - 0x50;
    switch (u) {
    case 0x70: return 0x71; case 0x71: return 0x70; case 0x7E: return 0x7F; case 0x7F: return 0x7E;
    case 0x6C: return 0x6D; case 0x6D: return 0x6C; case 0x76: return 0x77; case 0x77: return 0x76;
    case 0x78: return 0x79; case 0x79: return 0x78;
    default: return -1;
    }
}

uint32_t g_comp_err = 0;            // error id of the last refused compute field (decode is single-threaded)
constexpr uint8_t F_CBUF = 0x80;     // x8 bit: CBUFEN in the decode mode

inline bool cbuf(const Op& o) { return o.x8 & F_CBUF; }
inline uint32_t simd_k(uint32_t a) { return (a - 0x80000u) < 0x80000u ? 2u : 1u; }   // short-word: +2

// ===================================================================== compute functions
void c_bad(Core& c, PE&, const Op&) { c.fail("refused compute field"); }   // never installed (see decode)
void c_alu_fixed(Core& c, PE& p, const Op& o) { alu_fixed(p, o.cop, o.crn, o.crx, o.cry, c.mode1_eff & TRUNC); }
void c_dual_fixed(Core&, PE& p, const Op& o) { dual_fixed(p, o.crn, o.crs, o.crx, o.cry); }
void c_dual_float(Core&, PE& p, const Op& o) { dual_float(p, o.crn, o.crs, o.crx, o.cry); }
void c_falu(Core&, PE& p, const Op& o) { falu(p, o.cop, o.crn, o.crx, o.cry); }
void c_mul_float(Core&, PE& p, const Op& o) { mul_float(p, o.crn, o.crx, o.cry); }
void c_mul_fixed(Core&, PE& p, const Op& o) { mul_fixed(p, o.cop, o.crn, o.crx, o.cry); }
void c_shift_reg(Core&, PE& p, const Op& o) { shift_op(p, o.cop, o.crn, o.crx, shift_reg_data(p, o.cop, o.cry)); }
void c_multi_fixed(Core& c, PE& p, const Op& o)
{
    multi_fixed(p, o.cop, o.caux, o.crm, o.cra, o.cxm, o.cym, o.cxa, o.cya, c.mode1_eff & TRUNC);
}
void c_mr_xfer(Core&, PE& p, const Op& o) { mr_xfer(p, o.caux, o.crm, o.crn); }
void c_multi_float_dual(Core&, PE& p, const Op& o) { multi_float_dual(p, o.crm, o.cra, o.crs, o.cxm, o.cym, o.cxa, o.cya); }
void c_multi_float(Core&, PE& p, const Op& o) { multi_float(p, o.cop, o.crm, o.cra, o.cxm, o.cym, o.cxa, o.cya); }

// shift-immediate (Type 6): data in Op.imm
inline void shift_imm(PE& p, const Op& o) { shift_op(p, o.cop, o.crn, o.crx, o.imm); }

// index = 8-bit shifter opcode, value = 6-bit Type 6 numbering + 1 (0 = not a shifter op)
const std::array<int, 256> SHIFT_REG_OPS = [] {
    const int ops[][2] = {
        {0x00, 0x00}, {0x20, 0x08}, {0x04, 0x01}, {0x24, 0x09}, {0x08, 0x02}, {0xC4, 0x31},
        {0xC0, 0x30}, {0xC8, 0x32}, {0xCC, 0x33}, {0x44, 0x11}, {0x4C, 0x13}, {0x64, 0x19},
        {0x6C, 0x1B}, {0x40, 0x10}, {0x48, 0x12}, {0x80, 0x20}, {0x84, 0x21}, {0x88, 0x22},
        {0x8C, 0x23},
    };
    std::array<int, 256> v{};
    for (const auto& o : ops) v[size_t(o[0])] = o[1] + 1;
    return v;
}();

struct FixedMulti { int mulop, aluop; };
bool fixed_multi(int mop, FixedMulti& f)
{
    switch (mop) {
    case 0x04: f = {0x79, 0x01}; return true; case 0x05: f = {0x79, 0x02}; return true; case 0x06: f = {0x79, 0x09}; return true;
    case 0x08: f = {0xBC, 0x01}; return true; case 0x09: f = {0xBC, 0x02}; return true; case 0x0A: f = {0xBC, 0x09}; return true;
    case 0x0C: f = {0xB9, 0x01}; return true; case 0x0D: f = {0xB9, 0x02}; return true; case 0x0E: f = {0xB9, 0x09}; return true;
    case 0x10: f = {0xFC, 0x01}; return true; case 0x11: f = {0xFC, 0x02}; return true; case 0x12: f = {0xFC, 0x09}; return true;
    case 0x14: f = {0xF9, 0x01}; return true; case 0x15: f = {0xF9, 0x02}; return true; case 0x16: f = {0xF9, 0x09}; return true;
    default: return false;
    }
}

// fills op.comp & compute fields from the 23-bit compute field.  fl_ok: float mode modelled;
// fx_ok: fixed ALU mode modelled (ALUSAT = 0)
void decode_compute(Op& o, uint32_t cf, bool fl_ok, bool fx_ok)
{
    o.comp = nullptr;
    if (!cf) return;
    auto bad = [&](const std::string& s) { o.comp = c_bad; g_comp_err = err_id(s); };
    if (cf & 0x400000) {
        int mop = (cf >> 16) & 0x3F, top = (cf >> 20) & 7;
        o.cra = (cf >> 8) & 0xF;
        o.cxm = (cf >> 6) & 3; o.cym = 4 + ((cf >> 4) & 3);
        o.cxa = 8 + ((cf >> 2) & 3); o.cya = 12 + (cf & 3);
        o.crm = (cf >> 12) & 0xF;
        FixedMulti fm;
        if ((top == 4 || top == 5) && fixed_multi(mop, fm) && !((mop == 0 || mop == 1) && top == 4)) {
            if (!fx_ok) return bad("fixed multifunction with ALUSAT = 1 not modelled");
            o.cop = (uint8_t)fm.mulop; o.caux = (uint8_t)fm.aluop; o.comp = c_multi_fixed; return;
        }
        if ((mop == 0 || mop == 1) && top == 4) {
            int mreg = (cf >> 12) & 0xF;
            if (!(mreg == 0 || mreg == 1 || mreg == 2 || mreg == 4 || mreg == 5 || mreg == 6) || (cf & 0xFF))
                return bad("MR transfer form not modelled");
            o.caux = (uint8_t)(mop & 1); o.crm = (uint8_t)mreg; o.crn = (cf >> 8) & 0xF; o.comp = c_mr_xfer; return;
        }
        if (top == 6 || top == 7) {
            if (top != 7) return bad("fixed MUL + dual add/sub not modelled");
            if (!fl_ok) return bad("float multifunction outside RND32=TRUNC=1, ALUSAT=0 not modelled");
            o.crs = (cf >> 16) & 0xF; o.comp = c_multi_float_dual; return;
        }
        if (mop >= 0x18 && mop <= 0x1F) {
            if (!fl_ok) return bad("float multifunction outside RND32=TRUNC=1, ALUSAT=0 not modelled");
            o.cop = (uint8_t)mop; o.comp = c_multi_float; return;
        }
        return bad("multifunction op " + hx(mop) + " not modelled");
    }
    int cu = (cf >> 20) & 3;
    int op = (cf >> 12) & 0xFF;
    o.crn = (cf >> 8) & 0xF; o.crx = (cf >> 4) & 0xF; o.cry = cf & 0xF; o.cop = (uint8_t)op;
    if (cu == 0) {
        if ((op >= 0x70 && op <= 0x7F) || op >= 0xF0) {
            o.crs = op & 0xF;
            if (op & 0x80) { if (!fl_ok) return bad("float dual add/sub outside RND32=TRUNC=1, ALUSAT=0 not modelled"); o.comp = c_dual_float; }
            else { if (!fx_ok) return bad("fixed dual add/sub with ALUSAT = 1 not modelled"); o.comp = c_dual_fixed; }
            return;
        }
        if (op & 0x80) {
            if (!falu_known(op)) return bad("float ALU op " + hx(op) + " not modelled");
            if (!fl_ok) return bad("float ALU op outside RND32=TRUNC=1, ALUSAT=0 not modelled");
            o.comp = c_falu; return;
        }
        if (!alu_fixed_known(op)) return bad("fixed ALU op " + hx(op) + " not modelled");
        if (!fx_ok) return bad("fixed ALU op with ALUSAT = 1 not modelled");
        o.comp = c_alu_fixed; return;
    }
    if (cu == 1) {
        if (op == 0x30) { if (!fl_ok) return bad("float multiply outside RND32=TRUNC=1 not modelled"); o.comp = c_mul_float; return; }
        if (!mul_fixed_known(op)) return bad("multiplier op " + hx(op) + " not modelled");
        o.comp = c_mul_fixed; return;
    }
    if (cu == 2) {
        int s = SHIFT_REG_OPS[op] - 1;
        if (s < 0 || !shift_known(s)) return bad("shifter op " + hx(op) + " not modelled");
        o.cop = (uint8_t)s; o.comp = c_shift_reg; return;
    }
    bad("compute unit 3");
}

// ===================================================================== handlers
inline void comp(Core& c, PE& p, const Op& o) { if (o.comp) o.comp(c, p, o); }

void h_err(Core& c, const Op& o) { c.fail(err_table()[o.imm]); }
void h_nop(Core&, const Op&) {}
void h_bcast(Core& c, const Op& o)
{
    o.inner(c, o);
    for (int r = 0; r < 16; ++r) if (o.bmask & (1u << r)) c.Y.R[r] = c.X.R[r];
}

// ---- Type 1: compute + dual DM/PM dreg moves.  i/m = DM DAG, i2/m2 = PM DAG, ra = DM dreg,
//      rb = PM dreg, x8 bit0 = DM write, bit1 = PM write
[[maybe_unused]] void h_t1(Core& c, const Op& o)
{
    uint32_t da = c.I[o.i], pa = c.I[o.i2];
    uint32_t vxd = c.X.R[o.ra], vxp = c.X.R[o.rb];
    comp(c, c.X, o);
    if (o.x8 & 1) c.st(da, vxd); else c.X.R[o.ra] = c.ld(da);
    if (o.x8 & 2) c.st(pa, vxp); else c.X.R[o.rb] = c.ld(pa);
    c.dag_mod(o.i, c.M[o.m], cbuf(o));
    c.dag_mod(o.i2, c.M[o.m2], cbuf(o));
}
[[maybe_unused]] void h_t1_simd(Core& c, const Op& o)
{
    uint32_t da = c.I[o.i], pa = c.I[o.i2];
    uint32_t vxd = c.X.R[o.ra], vxp = c.X.R[o.rb], vyd = c.Y.R[o.ra], vyp = c.Y.R[o.rb];
    comp(c, c.X, o);
    comp(c, c.Y, o);
    uint32_t kd = simd_k(da), kp = simd_k(pa);
    if (o.x8 & 1) { c.st(da, vxd); c.st(da + kd, vyd); }
    else { c.X.R[o.ra] = c.ld(da); c.Y.R[o.ra] = c.ld(da + kd); }
    if (o.x8 & 2) { c.st(pa, vxp); c.st(pa + kp, vyp); }
    else { c.X.R[o.rb] = c.ld(pa); c.Y.R[o.rb] = c.ld(pa + kp); }
    c.dag_mod(o.i, c.M[o.m], cbuf(o));
    c.dag_mod(o.i2, c.M[o.m2], cbuf(o));
}

// ---- Type 2: compute
[[maybe_unused]] void h_t2(Core& c, const Op& o) { if (c.cond(c.X, o.cond)) o.comp(c, c.X, o); }
[[maybe_unused]] void h_t2_simd(Core& c, const Op& o)
{
    if (c.cond(c.X, o.cond)) o.comp(c, c.X, o);
    if (c.cond(c.Y, o.cond)) o.comp(c, c.Y, o);
}

// ureg <-> memory, one PE's half (lw and PX are refused at decode time)
inline void load_ureg(Core& c, int u, uint32_t a) { uint32_t v = c.ld(a); if (u < 0x10) c.X.R[u] = v; else c.set_ureg(u, v); }
inline uint32_t read_ureg(Core& c, int u) { return u < 0x10 ? c.X.R[u] : c.get_ureg(u); }

// ---- Type 3: compute + ureg <-> DM/PM(I, M).  ra = ureg, x8: bit0 d (write), bit1 u (post-modify)
void h_t3(Core& c, const Op& o)
{
    if (!c.cond(c.X, o.cond)) return;
    uint32_t a = (o.x8 & 2) ? c.I[o.i] : c.I[o.i] + c.M[o.m];
    if (o.x8 & 1) {
        uint32_t v = read_ureg(c, o.ra);
        comp(c, c.X, o);
        c.st(a, v);
    } else {
        comp(c, c.X, o);
        load_ureg(c, o.ra, a);
    }
    if (o.x8 & 2) c.dag_mod(o.i, c.M[o.m], cbuf(o));
}
// SIMD: rb = complementary ureg (0xFF none)
void h_t3_simd(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond), cy = c.cond(c.Y, o.cond);
    if (!(cx || cy)) return;
    uint32_t base = (o.x8 & 2) ? c.I[o.i] : c.I[o.i] + c.M[o.m];
    uint32_t k = simd_k(base);
    bool d = o.x8 & 1;
    int ur = o.ra, cu = o.rb == 0xFF ? -1 : o.rb;
    uint32_t vx = 0, vy = 0;
    if (d) { vx = c.get_ureg(ur); if (cu >= 0) vy = c.get_ureg(cu); }
    if (o.comp) { if (cx) o.comp(c, c.X, o); if (cy) o.comp(c, c.Y, o); }
    if (cu < 0) {
        if (d) { if (cx) c.st(base, vx); if (cy) c.st(base + k, vx); }   // same value to both (PGR 2-13)
        else c.set_ureg(ur, c.ld(base));                                  // ureg load if either PE true
    } else if (d) {
        if (cx) c.st(base, vx);
        if (cy) c.st(base + k, vy);
    } else {
        if (cx) c.set_ureg(ur, c.ld(base));
        if (cy) c.set_ureg(cu, c.ld(base + k));
    }
    if (o.x8 & 2) c.dag_mod(o.i, c.M[o.m], cbuf(o));
}

// ---- Type 4: compute + dreg <-> DM/PM(I, imm6).  ra = dreg, imm = data, x8 bit0 d, bit1 u
[[maybe_unused]] void h_t4(Core& c, const Op& o)
{
    if (!c.cond(c.X, o.cond)) return;
    uint32_t a = (o.x8 & 2) ? c.I[o.i] : c.I[o.i] + o.imm;
    if (o.x8 & 1) {
        uint32_t v = c.X.R[o.ra];
        comp(c, c.X, o);
        c.st(a, v);
    } else {
        comp(c, c.X, o);
        c.X.R[o.ra] = c.ld(a);
    }
    if (o.x8 & 2) c.dag_mod(o.i, o.imm, cbuf(o));
}
[[maybe_unused]] void h_t4_simd(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond), cy = c.cond(c.Y, o.cond);
    if (!(cx || cy)) return;
    uint32_t base = (o.x8 & 2) ? c.I[o.i] : c.I[o.i] + o.imm;
    uint32_t k = simd_k(base);
    uint32_t vx = c.X.R[o.ra], vy = c.Y.R[o.ra];
    if (o.comp) { if (cx) o.comp(c, c.X, o); if (cy) o.comp(c, c.Y, o); }
    if (o.x8 & 1) { if (cx) c.st(base, vx); if (cy) c.st(base + k, vy); }
    else { if (cx) c.X.R[o.ra] = c.ld(base); if (cy) c.Y.R[o.ra] = c.ld(base + k); }
    if (o.x8 & 2) c.dag_mod(o.i, o.imm, cbuf(o));
}

// ===================================================================== specialised handlers
// Templates over (compute kind, SIMD, transfer direction, conditional or not) for the types
// that make up nearly all executed instructions (Types 1-4), so the decode-time choices are
// not re-tested per instruction and the common computes are inlined.  Each is the generic
// handler above with the constant parts folded; the compute kinds fall back to the generic
// arithmetic (sharc_arith.hpp) for every case their inline path does not cover.
// the software-float fallbacks of the inline compute kinds (out-of-line copies measured slower)
SH_AI void slow_mf(PE& p, int mop, const Op& o) { multi_float(p, mop, o.crm, o.cra, o.cxm, o.cym, o.cxa, o.cya); }
SH_AI void slow_falu(PE& p, int op, const Op& o) { falu(p, op, o.crn, o.crx, o.cry); }
SH_AI void slow_fmul(PE& p, const Op& o) { mul_float(p, o.crn, o.crx, o.cry); }

// ---- SIMD pairs.  With the data registers interleaved (Core::RR), a SIMD instruction's X and Y
// registers are one 64-bit pair, and a normal-word SIMD transfer touches words a and a+1, which
// are one 64-bit pair of internal memory when both lie in the same block.  The pair helpers keep
// the order of the scalar code (X then Y) and fall back to it for every other address.
#ifndef SH_NO_PAIR
SH_AI uint64_t rpair(const Core& c, int r) { uint64_t v; std::memcpy(&v, &c.RR[2 * r], 8); return v; }
SH_AI void wpair(Core& c, int r, uint64_t v) { std::memcpy(&c.RR[2 * r], &v, 8); }
SH_AI bool pair_off(uint32_t a, uint32_t& off) { off = a - 0x40000u; return Core::nw_off(off) && (off & 0x3FFFu) != 0x3FFFu; }
SH_AI uint64_t ld_pair(Core& c, uint32_t a)
{
    uint32_t off;
    if (SH_LIKELY(pair_off(a, off))) { uint64_t v; std::memcpy(&v, &c.flat[off], 8); return v; }
    uint32_t x = c.ld(a);
    return x | (uint64_t)c.ld(a + simd_k(a)) << 32;
}
SH_AI void st_pair(Core& c, uint32_t a, uint64_t v)
{
    uint32_t off;
    if (SH_LIKELY(pair_off(a, off))) {
        std::memcpy(&c.flat[off], &v, 8);
        if (SH_UNLIKELY(off + 1 < c.code_hi)) c.invalidate_words(a, 2);
        return;
    }
    c.st(a, (uint32_t)v);
    c.st(a + simd_k(a), (uint32_t)(v >> 32));
}
#endif
#ifdef SH_NEON
// both lanes of hf_add / hf_mul (sharc_arith.hpp): the same acceptance test per lane.  (Tried:
// accepting only all-normal operands and results through min/max reductions -- slower, the
// reductions lengthen the dependency chain.)
SH_AI uint32x2_t v_ftz(uint32x2_t b)
{
    return vbsl_u32(vtst_u32(b, vdup_n_u32(0x7F800000u)), b, vand_u32(b, vdup_n_u32(0x80000000u)));
}
SH_AI uint32x2_t v_ok(uint32x2_t bx, uint32x2_t by, uint32x2_t r)
{
    const uint32x2_t E = vdup_n_u32(0x7F800000u);
    uint32x2_t ex = vand_u32(bx, E), ey = vand_u32(by, E);
    uint32x2_t fin = vmvn_u32(vorr_u32(vceq_u32(ex, E), vceq_u32(ey, E)));
    uint32x2_t mag = vand_u32(r, vdup_n_u32(0x7FFFFFFFu));
    uint32x2_t nrm = vclt_u32(vsub_u32(mag, vdup_n_u32(0x00800000u)), vdup_n_u32(0x7F7FFFFFu - 0x00800000u));
    uint32x2_t zr = vand_u32(vceqz_u32(mag), vorr_u32(vceqz_u32(ex), vceqz_u32(ey)));
    return vand_u32(fin, vorr_u32(nrm, zr));
}
SH_AI bool v_all(uint32x2_t m) { return vget_lane_u64(vreinterpret_u64_u32(m), 0) == ~0ull; }
SH_AI uint32x2_t v_ld(const Core& c, int r) { return vld1_u32(&c.RR[2 * r]); }
SH_AI void v_st(Core& c, int r, uint32x2_t v) { vst1_u32(&c.RR[2 * r], v); }
SH_AI float32x2_t v_f(uint32x2_t v) { return vreinterpret_f32_u32(v_ftz(v)); }
SH_AI uint32x2_t v_u(float32x2_t v) { return vreinterpret_u32_f32(v); }
SH_AI uint32x2_t v_alu_fl(uint32x2_t r)                // AZ for zero, else AN for negative
{
    uint32x2_t z = vceqz_u32(vand_u32(r, vdup_n_u32(0x7FFFFFFFu)));
    return vbsl_u32(z, vdup_n_u32(AZ), vand_u32(vtst_u32(r, vdup_n_u32(0x80000000u)), vdup_n_u32(AN)));
}
SH_AI uint32x2_t v_mul_fl(uint32x2_t r) { return vand_u32(vtst_u32(r, vdup_n_u32(0x80000000u)), vdup_n_u32(MN)); }
SH_AI void v_astat(Core& c, uint32_t clear, uint32x2_t fl)
{
    c.X.astat = (c.X.astat & ~clear) | vget_lane_u32(fl, 0);
    c.Y.astat = (c.Y.astat & ~clear) | vget_lane_u32(fl, 1);
}
#endif

struct KNone { static constexpr bool none = true; static constexpr uint8_t id = K_NONE; SH_AI static void run(Core&, PE&, const Op&) {} SH_AI static void run2(Core&, const Op&) {} };
struct KGen { static constexpr bool none = false; static constexpr uint8_t id = K_GEN; SH_AI static void run(Core& c, PE& p, const Op& o) { if (o.comp) o.comp(c, p, o); }
               SH_AI static void run2(Core& c, const Op& o) { if (o.comp) { o.comp(c, c.X, o); o.comp(c, c.Y, o); } } };
// float multifunction Fm = Fxm * Fym, Fa = Fxa +/- Fya (mop 0x18 / 0x19)
template <bool SUB> struct KMF {
    static constexpr bool none = false;
    static constexpr uint8_t id = SUB ? K_MFS : K_MF;
    SH_AI static void run(Core&, PE& p, const Op& o)
    {
#ifndef SH_SOFT_FLOAT
        uint32_t m, a, mf, af;
        bool okm = hf_mul(p.R[o.cxm], p.R[o.cym], m, mf);
        if (hf_add<SUB>(p.R[o.cxa], p.R[o.cya], a, af) & okm) {
            p.R[o.crm] = m;
            p.R[o.cra] = a;
            p.astat = (p.astat & ~(ALU_FL | MUL_FL)) | mf | af | AF;
            return;
        }
#endif
        slow_mf(p, SUB ? 0x19 : 0x18, o);
    }
    SH_AI static void run2(Core& c, const Op& o)              // both PEs
    {
#ifdef SH_NEON
        uint32x2_t xm = v_ld(c, o.cxm), ym = v_ld(c, o.cym), xa = v_ld(c, o.cxa), ya = v_ld(c, o.cya);
        uint32x2_t m = v_u(vmul_f32(v_f(xm), v_f(ym)));
        uint32x2_t a = v_u(SUB ? vsub_f32(v_f(xa), v_f(ya)) : vadd_f32(v_f(xa), v_f(ya)));
        if (SH_LIKELY(v_all(vand_u32(v_ok(xm, ym, m), v_ok(xa, ya, a))))) {
            v_st(c, o.crm, m);
            v_st(c, o.cra, a);                                  // the ALU result wins on crm == cra
            v_astat(c, ALU_FL | MUL_FL, vorr_u32(vorr_u32(v_mul_fl(m), v_alu_fl(a)), vdup_n_u32(AF)));
            return;
        }
#endif
        run(c, c.X, o);
        run(c, c.Y, o);
    }
};
// float ALU Fn = Fx +/- Fy (0x81 / 0x82)
template <bool SUB> struct KFAdd {
    static constexpr bool none = false;
    static constexpr uint8_t id = SUB ? K_FSUB : K_FADD;
    SH_AI static void run(Core&, PE& p, const Op& o)
    {
#ifndef SH_SOFT_FLOAT
        uint32_t r, fl;
        if (hf_add<SUB>(p.R[o.crx], p.R[o.cry], r, fl)) {
            p.R[o.crn] = r;
            p.astat = (p.astat & ~ALU_FL) | fl | AF;
            return;
        }
#endif
        slow_falu(p, SUB ? 0x82 : 0x81, o);
    }
    SH_AI static void run2(Core& c, const Op& o)
    {
#ifdef SH_NEON
        uint32x2_t x = v_ld(c, o.crx), y = v_ld(c, o.cry);
        uint32x2_t r = v_u(SUB ? vsub_f32(v_f(x), v_f(y)) : vadd_f32(v_f(x), v_f(y)));
        if (SH_LIKELY(v_all(v_ok(x, y, r)))) {
            v_st(c, o.crn, r);
            v_astat(c, ALU_FL, vorr_u32(v_alu_fl(r), vdup_n_u32(AF)));
            return;
        }
#endif
        run(c, c.X, o);
        run(c, c.Y, o);
    }
};
// float multiply Fn = Fx * Fy
struct KFMul {
    static constexpr bool none = false;
    static constexpr uint8_t id = K_FMUL;
    SH_AI static void run(Core&, PE& p, const Op& o)
    {
#ifndef SH_SOFT_FLOAT
        uint32_t r, fl;
        if (hf_mul(p.R[o.crx], p.R[o.cry], r, fl)) {
            p.R[o.crn] = r;
            p.astat = (p.astat & ~MUL_FL) | fl;
            return;
        }
#endif
        slow_fmul(p, o);
    }
    SH_AI static void run2(Core& c, const Op& o)
    {
#ifdef SH_NEON
        uint32x2_t x = v_ld(c, o.crx), y = v_ld(c, o.cry);
        uint32x2_t r = v_u(vmul_f32(v_f(x), v_f(y)));
        if (SH_LIKELY(v_all(v_ok(x, y, r)))) {
            v_st(c, o.crn, r);
            v_astat(c, MUL_FL, v_mul_fl(r));
            return;
        }
#endif
        run(c, c.X, o);
        run(c, c.Y, o);
    }
};

SH_AI void bcast_copy(Core& c, uint32_t mask)
{
    while (mask) { int r = ctz32(mask); c.Y.R[r] = c.X.R[r]; mask &= mask - 1; }
}

template <class K, bool SIMD, bool DMD, bool PMD>
void t1(Core& c, const Op& o)
{
    uint32_t da = c.I[o.i], pa = c.I[o.i2];
#ifndef SH_NO_PAIR
    if (SIMD) {
        uint64_t vd = DMD ? rpair(c, o.ra) : 0, vp = PMD ? rpair(c, o.rb) : 0;
        K::run2(c, o);
        if (DMD) st_pair(c, da, vd); else wpair(c, o.ra, ld_pair(c, da));
        if (PMD) st_pair(c, pa, vp); else wpair(c, o.rb, ld_pair(c, pa));
        c.dag_mod(o.i, c.M[o.m], cbuf(o));
        c.dag_mod(o.i2, c.M[o.m2], cbuf(o));
        if (!(DMD && PMD) && o.bmask) bcast_copy(c, o.bmask);
        return;
    }
#endif
    uint32_t vxd = 0, vxp = 0, vyd = 0, vyp = 0;
    if (DMD) { vxd = c.X.R[o.ra]; if (SIMD) vyd = c.Y.R[o.ra]; }
    if (PMD) { vxp = c.X.R[o.rb]; if (SIMD) vyp = c.Y.R[o.rb]; }
    K::run(c, c.X, o);
    if (SIMD) K::run(c, c.Y, o);
    if (DMD) { c.st(da, vxd); if (SIMD) c.st(da + simd_k(da), vyd); }
    else { c.X.R[o.ra] = c.ld(da); if (SIMD) c.Y.R[o.ra] = c.ld(da + simd_k(da)); }
    if (PMD) { c.st(pa, vxp); if (SIMD) c.st(pa + simd_k(pa), vyp); }
    else { c.X.R[o.rb] = c.ld(pa); if (SIMD) c.Y.R[o.rb] = c.ld(pa + simd_k(pa)); }
    c.dag_mod(o.i, c.M[o.m], cbuf(o));
    c.dag_mod(o.i2, c.M[o.m2], cbuf(o));
    if (!(DMD && PMD) && o.bmask) bcast_copy(c, o.bmask);
}

template <class K, bool SIMD, bool COND>
void t2(Core& c, const Op& o)
{
#ifndef SH_NO_PAIR
    if (SIMD && !COND) { K::run2(c, o); return; }
#endif
    if (!COND || c.cond(c.X, o.cond)) K::run(c, c.X, o);
    if (SIMD && (!COND || c.cond(c.Y, o.cond))) K::run(c, c.Y, o);
}

// Type 3 with a data register (ra < 0x10; the SIMD partner is the S register of the same number)
template <class K, bool SIMD, bool COND, bool D>
void t3d(Core& c, const Op& o)
{
    bool cx = true, cy = SIMD;
    if (COND) {
        cx = c.cond(c.X, o.cond);
        if (SIMD) { cy = c.cond(c.Y, o.cond); if (!(cx || cy)) return; }
        else if (!cx) return;
    }
    uint32_t a = (o.x8 & 2) ? c.I[o.i] : c.I[o.i] + c.M[o.m];
    const int r = o.ra;
#ifndef SH_NO_PAIR
    if (SIMD && !COND) {
        if (D) { uint64_t v = rpair(c, r); K::run2(c, o); st_pair(c, a, v); }
        else { K::run2(c, o); wpair(c, r, ld_pair(c, a)); }
    } else
#endif
    if (!SIMD) {
        if (D) { uint32_t v = c.X.R[r]; K::run(c, c.X, o); c.st(a, v); }
        else { K::run(c, c.X, o); c.X.R[r] = c.ld(a); }
    } else {
        uint32_t k = simd_k(a);
        if (D) {
            uint32_t vx = c.X.R[r], vy = c.Y.R[r];
            if (!K::none) { if (cx) K::run(c, c.X, o); if (cy) K::run(c, c.Y, o); }
            if (cx) c.st(a, vx);
            if (cy) c.st(a + k, vy);
        } else {
            if (!K::none) { if (cx) K::run(c, c.X, o); if (cy) K::run(c, c.Y, o); }
            if (cx) c.X.R[r] = c.ld(a);
            if (cy) c.Y.R[r] = c.ld(a + k);
        }
    }
    if (o.x8 & 2) c.dag_mod(o.i, c.M[o.m], cbuf(o));
    if (!D && o.bmask) bcast_copy(c, o.bmask);
}

template <class K, bool SIMD, bool COND, bool D>
void t4(Core& c, const Op& o)
{
    bool cx = true, cy = SIMD;
    if (COND) {
        cx = c.cond(c.X, o.cond);
        if (SIMD) { cy = c.cond(c.Y, o.cond); if (!(cx || cy)) return; }
        else if (!cx) return;
    }
    uint32_t a = (o.x8 & 2) ? c.I[o.i] : c.I[o.i] + o.imm;
    const int r = o.ra;
#ifndef SH_NO_PAIR
    if (SIMD && !COND) {
        if (D) { uint64_t v = rpair(c, r); K::run2(c, o); st_pair(c, a, v); }
        else { K::run2(c, o); wpair(c, r, ld_pair(c, a)); }
    } else
#endif
    if (!SIMD) {
        if (D) { uint32_t v = c.X.R[r]; K::run(c, c.X, o); c.st(a, v); }
        else { K::run(c, c.X, o); c.X.R[r] = c.ld(a); }
    } else {
        uint32_t k = simd_k(a);
        uint32_t vx = c.X.R[r], vy = c.Y.R[r];
        if (!K::none) { if (cx) K::run(c, c.X, o); if (cy) K::run(c, c.Y, o); }
        if (D) { if (cx) c.st(a, vx); if (cy) c.st(a + k, vy); }
        else { if (cx) c.X.R[r] = c.ld(a); if (cy) c.Y.R[r] = c.ld(a + k); }
    }
    if (o.x8 & 2) c.dag_mod(o.i, o.imm, cbuf(o));
    if (!D && o.bmask) bcast_copy(c, o.bmask);
}

// ---- threaded handlers (Core::run_): run the instruction, count it, and continue with the next
// instruction's threaded handler unless the run must return to run_ (step limit, branch, MODE1
// write, t_exit, or the next instruction marked stop).  One instance per specialised handler, so
// each has its own indirect jump; everything else goes through thr_generic.
template <Handler H> void thr(Core& c, const Op* op)
{
    c.cur_pc = op->pc;
    c.q[0] = op->pc + 1;                                    // the queue as the instruction sees it
    H(c, *op);
    if (SH_UNLIKELY(((++c.steps == c.t_lim) | c.br_kind | (c.mpend_n != 0) | c.t_exit | op[1].stop) != 0)) {
        c.t_last = op;
        return;
    }
    SH_MUSTTAIL return op[1].t(c, op + 1);
}
void thr_generic(Core& c, const Op* op)
{
    c.cur_pc = op->pc;
    c.q[0] = op->pc + 1;
    op->h(c, *op);
    if (SH_UNLIKELY(((++c.steps == c.t_lim) | c.br_kind | (c.mpend_n != 0) | c.t_exit | op[1].stop) != 0)) {
        c.t_last = op;
        return;
    }
    SH_MUSTTAIL return op[1].t(c, op + 1);
}
// The specialised handlers met so far, with their threaded forms and shapes (for the JIT). One
// registry for the process, filled as decoding first meets each handler, on whichever thread runs a
// core (two plugin instances may decode at once): fixed storage, a spin lock, nothing allocated.
struct Registry {
    struct Entry { Handler h; Thr t; Shape sh; };
    static constexpr int N = 4096;
    Entry e[N];
    int n = 0;
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    void lock() { while (busy.test_and_set(std::memory_order_acquire)) {} }
    void unlock() { busy.clear(std::memory_order_release); }
};
Registry& registry() { static Registry r; return r; }
void enrol(Handler h, Thr t, Shape sh)
{
    Registry& r = registry();
    r.lock();
    bool known = false;
    for (int i = 0; i < r.n && !known; ++i) known = r.e[i].h == h;
    if (!known && r.n < Registry::N) r.e[r.n++] = {h, t, sh};
    r.unlock();
}
// a specialised handler, with its threaded form and its shape (for the JIT) registered
template <Handler H> Handler R(Shape sh)
{
    static const bool once = (enrol(H, thr<H>, sh), true);
    (void)once;
    return H;
}

template <class K> struct Pick {
    template <bool S, bool D, bool P> static Handler h1() { return R<t1<K, S, D, P>>(Shape{1, K::id, S, false, D, P}); }
    template <bool S, bool C> static Handler h2() { return R<t2<K, S, C>>(Shape{2, K::id, S, C, false, false}); }
    template <bool S, bool C, bool D> static Handler h3() { return R<t3d<K, S, C, D>>(Shape{3, K::id, S, C, D, false}); }
    template <bool S, bool C, bool D> static Handler h4() { return R<t4<K, S, C, D>>(Shape{4, K::id, S, C, D, false}); }
    static Handler p_t1(bool s, bool d, bool p)
    {
        if (s) return d ? (p ? h1<true, true, true>() : h1<true, true, false>()) : (p ? h1<true, false, true>() : h1<true, false, false>());
        return d ? (p ? h1<false, true, true>() : h1<false, true, false>()) : (p ? h1<false, false, true>() : h1<false, false, false>());
    }
    static Handler p_t2(bool s, bool cnd)
    {
        if (s) return cnd ? h2<true, true>() : h2<true, false>();
        return cnd ? h2<false, true>() : h2<false, false>();
    }
    static Handler p_t3d(bool s, bool cnd, bool d)
    {
        if (s) return cnd ? (d ? h3<true, true, true>() : h3<true, true, false>()) : (d ? h3<true, false, true>() : h3<true, false, false>());
        return cnd ? (d ? h3<false, true, true>() : h3<false, true, false>()) : (d ? h3<false, false, true>() : h3<false, false, false>());
    }
    static Handler p_t4(bool s, bool cnd, bool d)
    {
        if (s) return cnd ? (d ? h4<true, true, true>() : h4<true, true, false>()) : (d ? h4<true, false, true>() : h4<true, false, false>());
        return cnd ? (d ? h4<false, true, true>() : h4<false, true, false>()) : (d ? h4<false, false, true>() : h4<false, false, false>());
    }
};
// -> the specialised handler for o's compute; f(Pick<K>) selects the instruction form
template <class F> Handler by_kind(const Op& o, F f)
{
#ifdef SH_NO_SPECIAL
    return f(Pick<KGen>());     // (for measurements: generic computes; KGen tolerates comp == nullptr below)
#endif
    if (!o.comp) return f(Pick<KNone>());
    if (o.comp == c_multi_float && o.cop == 0x18) return f(Pick<KMF<false>>());
    if (o.comp == c_multi_float && o.cop == 0x19) return f(Pick<KMF<true>>());
    if (o.comp == c_falu && o.cop == 0x81) return f(Pick<KFAdd<false>>());
    if (o.comp == c_falu && o.cop == 0x82) return f(Pick<KFAdd<true>>());
    if (o.comp == c_mul_float) return f(Pick<KFMul>());
    return f(Pick<KGen>());
}

// ---- Type 5: ureg = ureg (+ compute).  ra = src, rb = dst, i = csrc, m = cdst (0xFF none)
void h_t5(Core& c, const Op& o)
{
    if (!c.cond(c.X, o.cond)) return;
    uint32_t v = c.get_ureg(o.ra);
    comp(c, c.X, o);
    c.set_ureg(o.rb, v);
}
void h_t5_simd(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond), cy = c.cond(c.Y, o.cond);
    uint32_t vx = c.get_ureg(o.ra);
    uint32_t vy = o.i != 0xFF ? c.get_ureg(o.i) : vx;
    if (o.comp) { if (cx) o.comp(c, c.X, o); if (cy) o.comp(c, c.Y, o); }
    if (cx) c.set_ureg(o.rb, vx);
    if (o.m != 0xFF && cy) c.set_ureg(o.m, vy);
}
// ---- Type 5 swap: Dreg <-> CDreg.  ra = dreg, rb = cdreg
void h_t5swap(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond);
    bool cy = cx;
    uint32_t a = c.X.R[o.ra], b = c.Y.R[o.rb];
    if (o.comp && cx) o.comp(c, c.X, o);
    if (cx) c.X.R[o.ra] = b;
    if (cy) c.Y.R[o.rb] = a;
}
void h_t5swap_simd(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond), cy = c.cond(c.Y, o.cond);
    uint32_t a = c.X.R[o.ra], b = c.Y.R[o.rb];
    if (o.comp) { if (cx) o.comp(c, c.X, o); if (cy) o.comp(c, c.Y, o); }
    if (cx) c.X.R[o.ra] = b;
    if (cy) c.Y.R[o.rb] = a;
}

// ---- Type 6: shift immediate (cop/crn/crx, imm = data)
void h_t6(Core& c, const Op& o) { if (c.cond(c.X, o.cond)) shift_imm(c.X, o); }
void h_t6_simd(Core& c, const Op& o)
{
    if (c.cond(c.X, o.cond)) shift_imm(c.X, o);
    if (c.cond(c.Y, o.cond)) shift_imm(c.Y, o);
}
// ---- Type 6 + memory: shift immediate + dreg <-> DM/PM(I, M).  ra = dreg, x8 bit0 = d
void h_t6m(Core& c, const Op& o)
{
    if (!c.cond(c.X, o.cond)) return;
    uint32_t a = c.I[o.i];
    uint32_t vx = c.X.R[o.ra];
    shift_imm(c.X, o);
    if (o.x8 & 1) c.st(a, vx); else c.X.R[o.ra] = c.ld(a);
    c.dag_mod(o.i, c.M[o.m], cbuf(o));
}
void h_t6m_simd(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond), cy = c.cond(c.Y, o.cond);
    if (!(cx || cy)) return;
    uint32_t a = c.I[o.i];
    uint32_t k = simd_k(a);
    uint32_t vx = c.X.R[o.ra], vy = c.Y.R[o.ra];
    if (cx) shift_imm(c.X, o);
    if (cy) shift_imm(c.Y, o);
    if (o.x8 & 1) { if (cx) c.st(a, vx); if (cy) c.st(a + k, vy); }
    else { if (cx) c.X.R[o.ra] = c.ld(a); if (cy) c.Y.R[o.ra] = c.ld(a + k); }
    c.dag_mod(o.i, c.M[o.m], cbuf(o));
}

// ---- Type 7: compute + MODIFY(I, M) (always circular when L != 0)
void h_t7(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond);
    uint32_t mv = c.M[o.m];
    if (o.comp && cx) o.comp(c, c.X, o);
    if (cx) c.dag_mod(o.i, mv, true);
}
void h_t7_simd(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond), cy = c.cond(c.Y, o.cond);
    uint32_t mv = c.M[o.m];
    if (o.comp) { if (cx) o.comp(c, c.X, o); if (cy) o.comp(c, c.Y, o); }
    if (cx || cy) c.dag_mod(o.i, mv, true);
}

// ---- Type 8: direct / PC-relative jump or call.  imm = target (resolved), x8 bit0 call,
//      bit1 delayed, bit2 loop abort
inline void branch(Core& c, uint32_t tgt, bool delayed) { c.br_kind = delayed ? 2 : 1; c.br_tgt = tgt & 0xFFFFFF; }
void h_t8(Core& c, const Op& o)
{
    if (!c.cond(c.X, o.cond)) return;
    if (o.x8 & 1) c.push_pc(o.pc + ((o.x8 & 2) ? 3 : 1));
    if (o.x8 & 4) {
        if (!c.nloops) c.fail("JUMP (LA) with no active loop");
        --c.nloops;
        c.pop_pc();
    }
    branch(c, o.imm, o.x8 & 2);
}
void h_t8_simd(Core& c, const Op& o)
{
    if (!c.cond(c.X, o.cond) || !c.cond(c.Y, o.cond)) return;
    if (o.x8 & 1) c.push_pc(o.pc + ((o.x8 & 2) ? 3 : 1));
    if (o.x8 & 4) {
        if (!c.nloops) c.fail("JUMP (LA) with no active loop");
        --c.nloops;
        c.pop_pc();
    }
    branch(c, o.imm, o.x8 & 2);
}

// ---- Type 9: indirect / PC-relative(6) jump or call + compute/else.  i2/m2 = PM DAG,
//      imm = relative target (when x8 bit3), x8 bit0 call, bit1 delayed, bit2 else, bit3 relative
void h_t9(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond);
    bool els = o.x8 & 4;
    uint32_t tgt = (o.x8 & 8) ? o.imm : ((c.I[o.i2] + c.M[o.m2]) & 0xFFFFFF);
    if (o.comp && cx != els) o.comp(c, c.X, o);
    if (cx) {
        if (o.x8 & 1) c.push_pc(o.pc + ((o.x8 & 2) ? 3 : 1));
        branch(c, tgt, o.x8 & 2);
    }
}
void h_t9_simd(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond), cy = c.cond(c.Y, o.cond);
    bool els = o.x8 & 4;
    uint32_t tgt = (o.x8 & 8) ? o.imm : ((c.I[o.i2] + c.M[o.m2]) & 0xFFFFFF);
    if (o.comp) { if (cx != els) o.comp(c, c.X, o); if (cy != els) o.comp(c, c.Y, o); }
    if (cx && cy) {
        if (o.x8 & 1) c.push_pc(o.pc + ((o.x8 & 2) ? 3 : 1));
        branch(c, tgt, o.x8 & 2);
    }
}

// ---- Type 11: RTS + compute/else.  x8 bit1 delayed, bit2 else
void h_rts(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond);
    bool els = o.x8 & 4;
    if (o.comp && cx != els) o.comp(c, c.X, o);
    if (cx) branch(c, c.pop_pc(), o.x8 & 2);
}
void h_rts_simd(Core& c, const Op& o)
{
    bool cx = c.cond(c.X, o.cond), cy = c.cond(c.Y, o.cond);
    bool els = o.x8 & 4;
    if (o.comp) { if (cx != els) o.comp(c, c.X, o); if (cy != els) o.comp(c, c.Y, o); }
    if (cx && cy) branch(c, c.pop_pc(), o.x8 & 2);
}
// RTI (unconditional, no compute; vv21161): return from interrupt, x8 bit1 delayed
void h_rti(Core& c, const Op& o)
{
    branch(c, c.pop_pc(), o.x8 & 2);
    if (c.imaskp) {                                // return_from_interrupt: clear the highest
        int hi = 31 - clz32(c.imaskp);     // IMASKP bit; LPISUMI also clears the LIRPTL
        c.imaskp &= ~(1u << hi);                   // mask pointer bits
        if (hi == LPISUMI) c.lrptl &= ~0x0F000000u;
    }
}

// ---- Type 12: DO addr UNTIL LCE.  imm = end address, x8 bit0: count from ureg ra, else from i16 (in m:i2)
void h_do(Core& c, const Op& o)
{
    uint32_t n = (o.x8 & 1) ? c.get_ureg(o.ra) : ((uint32_t)o.m << 8 | o.i2) | ((uint32_t)o.rb << 16);
    c.lcntr = n;
    if (n == 0) c.fail("DO with LCNTR=0 not modelled");
    uint32_t top = o.pc + 1;
    c.push_pc(top);
    uint32_t end = o.imm;
    if (c.nloops && c.loops[c.nloops - 1].end == end) c.fail("nested loops with the same end address (PGR 4-70: illegal)");
    if (c.nloops >= 6) c.fail("loop stack overflow");
    c.loops[c.nloops++] = {end, top, n};
    c.br_kind = 3;
}

// ---- Type 14: ureg <-> DM/PM(addr32).  ra = ureg, rb = complementary (0xFF), x8 bit0 = d
void h_t14(Core& c, const Op& o)
{
    if (o.x8 & 1) c.st(o.imm, read_ureg(c, o.ra));
    else load_ureg(c, o.ra, o.imm);
}
void h_t14_simd(Core& c, const Op& o)
{
    if (o.rb == 0xFF) { h_t14(c, o); return; }
    uint32_t k = simd_k(o.imm);
    if (o.x8 & 1) {
        uint32_t vx = c.get_ureg(o.ra), vy = c.get_ureg(o.rb);
        c.st(o.imm, vx);
        c.st(o.imm + k, vy);
    } else {
        c.set_ureg(o.ra, c.ld(o.imm));
        c.set_ureg(o.rb, c.ld(o.imm + k));
    }
}
// ---- Type 15: ureg <-> DM/PM(data32, I)
void h_t15(Core& c, const Op& o)
{
    uint32_t a = c.I[o.i] + o.imm;
    if (o.x8 & 1) c.st(a, read_ureg(c, o.ra));
    else load_ureg(c, o.ra, a);
}
void h_t15_simd(Core& c, const Op& o)
{
    if (o.rb == 0xFF) { h_t15(c, o); return; }
    uint32_t a = c.I[o.i] + o.imm;
    uint32_t k = simd_k(a);
    if (o.x8 & 1) {
        uint32_t vx = c.get_ureg(o.ra), vy = c.get_ureg(o.rb);
        c.st(a, vx);
        c.st(a + k, vy);
    } else {
        c.set_ureg(o.ra, c.ld(a));
        c.set_ureg(o.rb, c.ld(a + k));
    }
}
// ---- Type 16: DM/PM(I, M) = imm32
void h_t16(Core& c, const Op& o)
{
    uint32_t a = c.I[o.i];
    c.st(a, o.imm);
    c.dag_mod(o.i, c.M[o.m], cbuf(o));
}
void h_t16_simd(Core& c, const Op& o)
{
    uint32_t a = c.I[o.i];
    c.st(a, o.imm);
    c.st(a + simd_k(a), o.imm);
    c.dag_mod(o.i, c.M[o.m], cbuf(o));
}
// ---- Type 17: ureg = imm32 (complementary too in SIMD)
void h_t17(Core& c, const Op& o) { c.set_ureg(o.ra, o.imm); }
void h_t17_simd(Core& c, const Op& o) { c.set_ureg(o.ra, o.imm); if (o.rb != 0xFF) c.set_ureg(o.rb, o.imm); }
void h_t17_dreg(Core& c, const Op& o) { c.X.R[o.ra] = o.imm; }

// ---- Type 18: BIT op sreg data32.  x8 = bop, ra = ureg, rb = complementary
inline void bitop(Core& c, int reg, PE& p, int bop, uint32_t data)
{
    uint32_t v = c.get_ureg(reg);
    switch (bop) {
    case 0: c.set_ureg(reg, v | data); break;
    case 1: c.set_ureg(reg, v & ~data); break;
    case 2: c.set_ureg(reg, v ^ data); break;
    default: {
        bool t = bop == 4 ? ((v & data) == data) : (v == data);
        p.astat = t ? (p.astat | BTF) : (p.astat & ~BTF);
    }
    }
}
void h_t18(Core& c, const Op& o) { bitop(c, o.ra, c.X, o.x8 & 7, o.imm); }
void h_t18_simd(Core& c, const Op& o)
{
    bitop(c, o.ra, c.X, o.x8 & 7, o.imm);
    if (o.rb != 0xFF) bitop(c, o.rb, c.Y, o.x8 & 7, o.imm);
}
// ---- Type 19: MODIFY (I, imm32) / BITREV
void h_t19(Core& c, const Op& o) { c.dag_mod(o.i, o.imm, true); }
void h_t19b(Core& c, const Op& o)
{
    uint32_t v = c.I[o.i] + o.imm, r = 0;
    for (int k = 0; k < 32; ++k) if (v & (1u << k)) r |= 1u << (31 - k);
    c.I[o.i] = r;
}
// ---- Type 20: PUSH/POP STS, FLUSH CACHE.  x8 bit0 push sts, bit1 pop sts
void h_t20(Core& c, const Op& o)
{
    if (o.x8 & 1) {
        if (c.stsp >= 16) c.fail("status stack overflow");
        c.ststack[c.stsp][0] = c.X.astat; c.ststack[c.stsp][1] = c.Y.astat; c.ststack[c.stsp][2] = c.mode1;
        ++c.stsp;
    }
    if (o.x8 & 2) {
        if (!c.stsp) c.fail("status stack underflow");
        --c.stsp;
        c.X.astat = c.ststack[c.stsp][0]; c.Y.astat = c.ststack[c.stsp][1];
        c.write_mode1(c.ststack[c.stsp][2]);
    }
}
// PUSH / POP PCSTK alone (vv21161)
void h_pcstk(Core& c, const Op& o)
{
    if (o.x8 & 1) c.push_pc(o.pc + 1);
    if (o.x8 & 2) c.pop_pc();
}

// ---- Type 25: CJUMP addr (DB): R2 = I6, I6 = I7, delayed jump (PGR 9-73)
void h_cjump(Core& c, const Op& o) { c.X.R[2] = c.I[6]; c.I[6] = c.I[7]; branch(c, o.imm, true); }
void h_cjump_simd(Core& c, const Op& o) { c.X.R[2] = c.Y.R[2] = c.I[6]; c.I[6] = c.I[7]; branch(c, o.imm, true); }
// RFRAME: I7 = I6, I6 = DM(0, I6)
void h_rframe(Core& c, const Op&) { uint32_t old = c.I[6]; c.I[7] = old; c.I[6] = c.ld(old); }

// ===================================================================== decoder
struct Dec {
    Op& o;
    uint32_t key;
    bool simd, fl_ok, fx_ok;
    bool bc_aware = false;      // the handler does the BDCST copy itself (Op.bmask)
    void err(const std::string& s) { o.h = h_err; o.imm = err_id(s); }
    bool ureg_ok(int u, const char* what)
    {
        if (u == 0x6B || u == 0x6C || u == 0x6D) { err(std::string(what) + ": PX register transfers not modelled"); return false; }
        return true;
    }
};

// broadcast targets (vv21161.broadcast_targets): -> cond, list of (dag, reg); at most two, kept
// in place (decoding runs on the audio thread when new code is first reached: no allocation)
struct Targets {
    std::pair<int, int> v[2];
    int n = 0;
    void push_back(std::pair<int, int> t) { v[n++] = t; }
    const std::pair<int, int>* begin() const { return v; }
    const std::pair<int, int>* end() const { return v + n; }
};
int broadcast_targets(uint64_t w, Targets& out)
{
    int top3 = (int)(w >> 45);
    int cond = (int)((w >> 33) & 0x1F);
    if (top3 == 1) {
        int dmd = (w >> 44) & 1, dmi = (w >> 41) & 7, dmr = (w >> 33) & 0xF;
        int pmd = (w >> 37) & 1, pmi = 8 + ((w >> 30) & 7), pmr = (w >> 23) & 0xF;
        if (!dmd && dmi == 1) out.push_back({1, dmr});
        if (!pmd && pmi == 9) out.push_back({9, pmr});
        return 31;
    }
    if (top3 == 2) {
        int i = (w >> 41) & 7, g = (w >> 32) & 1, d = (w >> 31) & 1, lw = (w >> 30) & 1, ur = (w >> 23) & 0x7F;
        i += 8 * g;
        if (!d && !lw && (i == 1 || i == 9) && (ur < 0x10 || (ur >= 0x50 && ur < 0x60))) out.push_back({i, ur});
        return cond;
    }
    if (top3 == 3 && !((w >> 44) & 1)) {
        int i = (w >> 41) & 7, g = (w >> 40) & 1, d = (w >> 39) & 1;
        i += 8 * g;
        if (!d && (i == 1 || i == 9)) out.push_back({i, (int)((w >> 23) & 0xF)});
        return cond;
    }
    if (top3 == 4 && !((w >> 44) & 1)) {
        int i = (w >> 41) & 7, g = (w >> 32) & 1, d = (w >> 31) & 1;
        i += 8 * g;
        if (!d && (i == 1 || i == 9)) out.push_back({i, (int)((w >> 23) & 0xF)});
        return cond;
    }
    if (top3 == 5) {
        int g = (w >> 44) & 1, i = (w >> 41) & 7, d = (w >> 40) & 1, lw = (w >> 39) & 1, ur = (w >> 32) & 0x7F;
        i += 8 * g;
        if (!d && !lw && (i == 1 || i == 9) && (ur < 0x10 || (ur >= 0x50 && ur < 0x60))) out.push_back({i, ur});
        return 31;
    }
    return 31;
}

void decode_body(Dec& D, uint64_t w, uint32_t pc)
{
    Op& o = D.o;
    bool simd = D.simd;
    int top3 = (int)(w >> 45);
    int b8 = (int)((w >> 40) & 0xFF);
    int cnd = (int)((w >> 33) & 0x1F);
    uint32_t cf = (uint32_t)(w & 0x7FFFFF);
    o.cond = (uint8_t)cnd;

    if (top3 == 1) {                                          // Type 1
        o.cond = 31;
        o.i = (w >> 41) & 7; o.m = (w >> 38) & 7;
        o.i2 = 8 + ((w >> 30) & 7); o.m2 = 8 + ((w >> 27) & 7);
        o.ra = (w >> 33) & 0xF; o.rb = (w >> 23) & 0xF;
        o.x8 |= (uint8_t)(((w >> 44) & 1) | (((w >> 37) & 1) << 1));
        decode_compute(o, cf, D.fl_ok, D.fx_ok);
        o.h = by_kind(o, [&](auto P) { return decltype(P)::p_t1(simd, o.x8 & 1, o.x8 & 2); });
        D.bc_aware = true;
        return;
    }
    if (top3 == 2) {                                          // Type 3
        int u = (w >> 44) & 1, i = (w >> 41) & 7, m = (w >> 38) & 7;
        int g = (w >> 32) & 1, d = (w >> 31) & 1, lw = (w >> 30) & 1, ur = (w >> 23) & 0x7F;
        if (lw) return D.err("Type 3 LW transfer not modelled");
        if (!D.ureg_ok(ur, "Type 3")) return;
        o.i = (uint8_t)(i + 8 * g); o.m = (uint8_t)(m + 8 * g);
        o.ra = (uint8_t)ur;
        int cu = cureg(ur);
        o.rb = cu < 0 ? 0xFF : (uint8_t)cu;
        o.x8 |= (uint8_t)(d | (u << 1));
        decode_compute(o, cf, D.fl_ok, D.fx_ok);
        if (ur < 0x10) {
            o.h = by_kind(o, [&](auto P) { return decltype(P)::p_t3d(simd, o.cond != 31, d); });
            D.bc_aware = true;
        } else o.h = simd ? h_t3_simd : h_t3;
        return;
    }
    if (top3 == 3) {
        if (!((w >> 44) & 1)) {                               // Type 4
            int i = (w >> 41) & 7, g = (w >> 40) & 1, d = (w >> 39) & 1, u = (w >> 38) & 1;
            o.i = (uint8_t)(i + 8 * g);
            o.imm = (uint32_t)sext((w >> 27) & 0x3F, 6);
            o.ra = (w >> 23) & 0xF;
            o.x8 |= (uint8_t)(d | (u << 1));
            decode_compute(o, cf, D.fl_ok, D.fx_ok);
            o.h = by_kind(o, [&](auto P) { return decltype(P)::p_t4(simd, o.cond != 31, d); });
            D.bc_aware = true;
            return;
        }
        if ((w >> 43) & 1) {                                  // Type 5 swap
            o.rb = (w >> 39) & 0xF; o.ra = (w >> 23) & 0xF;
            decode_compute(o, cf, D.fl_ok, D.fx_ok);
            o.h = simd ? h_t5swap_simd : h_t5swap;
            return;
        }
        int src = (int)((((w >> 38) & 0x1F) << 2) | ((w >> 31) & 3));
        int dst = (int)((w >> 23) & 0x7F);
        if ((w >> 30) & 1) return D.err("Type 5a with bit30 set not modelled");
        if (!D.ureg_ok(src, "Type 5") || !D.ureg_ok(dst, "Type 5")) return;
        o.ra = (uint8_t)src; o.rb = (uint8_t)dst;
        int cs = cureg(src), cd = cureg(dst);
        o.i = cs < 0 ? 0xFF : (uint8_t)cs; o.m = cd < 0 ? 0xFF : (uint8_t)cd;
        decode_compute(o, cf, D.fl_ok, D.fx_ok);
        o.h = simd ? h_t5_simd : h_t5;
        return;
    }
    if (top3 == 4) {
        if ((w >> 44) & 1) {                                  // Type 16
            if ((w >> 32) & 0x1F) return D.err("Type 16 reserved bits set");
            int i = (w >> 41) & 7, m = (w >> 38) & 7, g = (w >> 37) & 1;
            o.i = (uint8_t)(i + 8 * g); o.m = (uint8_t)(m + 8 * g);
            o.imm = (uint32_t)w;
            o.cond = 31;
            o.h = simd ? h_t16_simd : h_t16;
            return;
        }
        // Type 6 + memory
        int i = (w >> 41) & 7, m = (w >> 38) & 7, g = (w >> 32) & 1, d = (w >> 31) & 1;
        int sop = (cf >> 16) & 0x3F;
        if (!shift_known(sop)) return D.err("shift-immediate op " + hx(sop) + " not modelled");
        o.i = (uint8_t)(i + 8 * g); o.m = (uint8_t)(m + 8 * g);
        o.ra = (w >> 23) & 0xF;
        o.cop = (uint8_t)sop; o.crn = (cf >> 4) & 0xF; o.crx = cf & 0xF;
        o.imm = (uint32_t)((((w >> 27) & 0xF) << 8) | ((cf >> 8) & 0xFF));
        o.x8 |= (uint8_t)d;
        o.h = simd ? h_t6m_simd : h_t6m;
        return;
    }
    if (top3 == 5) {                                          // Type 15
        int g = (w >> 44) & 1, i = (w >> 41) & 7, d = (w >> 40) & 1, lw = (w >> 39) & 1, ur = (w >> 32) & 0x7F;
        if (lw) return D.err("Type 15 LW transfer not modelled");
        if (!D.ureg_ok(ur, "Type 15")) return;
        o.i = (uint8_t)(i + 8 * g);
        o.imm = (uint32_t)w;
        o.ra = (uint8_t)ur;
        int cu = cureg(ur);
        o.rb = cu < 0 ? 0xFF : (uint8_t)cu;
        o.x8 |= (uint8_t)d;
        o.cond = 31;
        o.h = simd ? h_t15_simd : h_t15;
        return;
    }
    if (top3 >= 6) return D.err("Type 10 not modelled");
    // group 000
    o.cond = 31;
    switch (b8) {
    case 0x00:
        if (w == 0) { o.h = h_nop; return; }
        if (w == 0x008000000000ull) return D.err("IDLE not modelled (no interrupt sources run asynchronously)");
        return D.err("data word executed (group 0x00)");
    case 0x01:                                                // Type 2
        o.cond = (uint8_t)cnd;
        decode_compute(o, cf, D.fl_ok, D.fx_ok);
        if (!o.comp) { o.h = h_nop; return; }
        o.h = by_kind(o, [&](auto P) { return decltype(P)::p_t2(simd, o.cond != 31); });
        return;
    case 0x02: {                                              // Type 6
        o.cond = (uint8_t)cnd;
        if (cf & 0x400000) return D.err("bad shift-immediate");
        int sop = (cf >> 16) & 0x3F;
        if (!shift_known(sop)) return D.err("shift-immediate op " + hx(sop) + " not modelled");
        o.cop = (uint8_t)sop; o.crn = (cf >> 4) & 0xF; o.crx = cf & 0xF;
        o.imm = (uint32_t)((((w >> 27) & 0xF) << 8) | ((cf >> 8) & 0xFF));
        o.h = simd ? h_t6_simd : h_t6;
        return;
    }
    case 0x04: {                                              // Type 7
        o.cond = (uint8_t)cnd;
        int g = (w >> 38) & 1;
        if ((w >> 23) & 0xF) return D.err("Type 7 Ia = MODIFY form not modelled");
        if ((w >> 39) & 1) return D.err("Type 7 bit 39 set");
        o.i = (uint8_t)(8 * g + ((w >> 30) & 7)); o.m = (uint8_t)(8 * g + ((w >> 27) & 7));
        decode_compute(o, cf, D.fl_ok, D.fx_ok);
        o.h = simd ? h_t7_simd : h_t7;
        return;
    }
    case 0x06: case 0x07: {                                   // Type 8
        o.cond = (uint8_t)cnd;
        int rel = (w >> 40) & 1, call = (w >> 39) & 1, la = (w >> 38) & 1;
        int delayed = (w >> 26) & 1, ci = (w >> 24) & 1;
        uint32_t addr = (uint32_t)(w & 0xFFFFFF);
        if (ci) return D.err("Type 8 (CI) not modelled");
        if (la && (call || delayed)) return D.err("Type 8 (LA) with CALL/DB not modelled");
        o.imm = rel ? (uint32_t)((pc + sext(addr, 24)) & 0xFFFFFF) : addr;
        o.x8 |= (uint8_t)(call | (delayed << 1) | (la << 2));
        o.h = simd ? h_t8_simd : h_t8;
        return;
    }
    case 0x08: case 0x09: {                                   // Type 9
        o.cond = (uint8_t)cnd;
        int rel = (w >> 40) & 1, call = (w >> 39) & 1, la = (w >> 38) & 1;
        int delayed = (w >> 26) & 1, e = (w >> 25) & 1, ci = (w >> 24) & 1;
        if (la || ci) return D.err("Type 9 (LA)/(CI) not modelled");
        if (e && cnd == 31) return D.err("Type 9 ELSE without condition");
        o.i2 = (uint8_t)(8 + ((w >> 30) & 7)); o.m2 = (uint8_t)(8 + ((w >> 27) & 7));
        o.imm = (uint32_t)((pc + sext((w >> 27) & 0x3F, 6)) & 0xFFFFFF);
        o.x8 |= (uint8_t)(call | (delayed << 1) | (e << 2) | (rel << 3));
        decode_compute(o, cf, D.fl_ok, D.fx_ok);
        o.h = simd ? h_t9_simd : h_t9;
        return;
    }
    case 0x0A: case 0x0B: {                                   // Type 11 RTS / RTI
        o.cond = (uint8_t)cnd;
        int rti = (w >> 40) & 1, delayed = (w >> 26) & 1, e = (w >> 25) & 1, lr = (w >> 24) & 1;
        if (rti) {
            if (w & 0x00FFFFFFFFull & ~(1ull << 26)) return D.err("RTI with condition/compute not modelled");
            if (cnd != 31) return D.err("conditional RTI not modelled");
            o.x8 |= (uint8_t)(delayed << 1);
            o.h = h_rti;
            return;
        }
        if (lr) return D.err("RTS (LR) not modelled");
        o.x8 |= (uint8_t)((delayed << 1) | (e << 2));
        decode_compute(o, cf, D.fl_ok, D.fx_ok);
        o.h = simd ? h_rts_simd : h_rts;
        return;
    }
    case 0x0C: case 0x0D: {                                   // Type 12
        o.imm = (uint32_t)((pc + sext(w & 0xFFFFFF, 24)) & 0xFFFFFF);
        if (b8 == 0x0C) {
            uint32_t n = (uint32_t)((w >> 24) & 0xFFFF);
            o.i2 = (uint8_t)(n & 0xFF); o.m = (uint8_t)((n >> 8) & 0xFF); o.rb = 0;
        } else {
            if ((w >> 39) & 1) return D.err("bad Type 12 ureg form");
            int ur = (int)((w >> 32) & 0x7F);
            if (!D.ureg_ok(ur, "Type 12")) return;
            o.ra = (uint8_t)ur; o.x8 |= 1;
        }
        o.h = h_do;
        return;
    }
    case 0x0E: return D.err("Type 13 DO UNTIL <cond> not modelled");
    case 0x0F: {                                              // Type 17
        if ((w >> 39) & 1) return D.err("bad Type 17");
        int ur = (int)((w >> 32) & 0x7F);
        if (!D.ureg_ok(ur, "Type 17")) return;
        o.ra = (uint8_t)ur; o.imm = (uint32_t)w;
        int cu = cureg(ur);
        o.rb = cu < 0 ? 0xFF : (uint8_t)cu;
        if (simd) o.h = h_t17_simd;
        else o.h = ur < 0x10 ? h_t17_dreg : h_t17;
        return;
    }
    case 0x10: case 0x11: case 0x12: case 0x13: {             // Type 14
        int d = (w >> 40) & 1, lw = (w >> 39) & 1, ur = (int)((w >> 32) & 0x7F);
        if (lw) return D.err("Type 14 LW transfer not modelled");
        if (!D.ureg_ok(ur, "Type 14")) return;
        o.ra = (uint8_t)ur; o.imm = (uint32_t)w;
        int cu = cureg(ur);
        o.rb = cu < 0 ? 0xFF : (uint8_t)cu;
        o.x8 |= (uint8_t)d;
        o.h = simd ? h_t14_simd : h_t14;
        return;
    }
    case 0x14: {                                              // Type 18
        int bop = (w >> 37) & 7, sreg = (w >> 32) & 0xF;
        if ((w >> 36) & 1) return D.err("bad Type 18");
        if (!(bop == 0 || bop == 1 || bop == 2 || bop == 4 || bop == 5)) return D.err("BIT op " + std::to_string(bop) + " not modelled");
        int ur = 0x70 | sreg;
        o.ra = (uint8_t)ur; o.imm = (uint32_t)w; o.x8 = (uint8_t)((o.x8 & F_CBUF) | bop);
        int cu = cureg(ur);
        o.rb = cu < 0 ? 0xFF : (uint8_t)cu;
        o.h = simd ? h_t18_simd : h_t18;
        return;
    }
    case 0x16: {                                              // Type 19
        int br = (w >> 39) & 1, g = (w >> 38) & 1, idis = (w >> 35) & 7, i = (w >> 32) & 7;
        if (idis) return D.err("Type 19 Id field not modelled");
        o.i = (uint8_t)(i + 8 * g); o.imm = (uint32_t)w;
        o.h = br ? h_t19b : h_t19;
        return;
    }
    case 0x17: {                                              // Type 20
        int lpu = (w >> 39) & 1, lpo = (w >> 38) & 1, spu = (w >> 37) & 1, spo = (w >> 36) & 1;
        int ppu = (w >> 35) & 1, ppo = (w >> 34) & 1;
        if (ppu || ppo) {
            if (w & ~((1ull << 35) | (1ull << 34)) & ((1ull << 40) - 1)) return D.err("Type 20 PCSTK combined with other ops not modelled");
            o.x8 |= (uint8_t)(ppu | (ppo << 1));
            o.h = h_pcstk;
            return;
        }
        if (w & ((1ull << 33) - 1)) return D.err("Type 20 reserved bits");
        if (lpu || lpo) return D.err("PUSH/POP LOOP not modelled");
        o.x8 |= (uint8_t)(spu | (spo << 1));                  // FLUSH CACHE (bit 32): nothing to do
        o.h = (spu || spo) ? h_t20 : h_nop;
        return;
    }
    default:
        if ((w >> 24) == 0x180400 || (w >> 24) == 0x184400) {   // Type 25 CJUMP (PGR 9-73)
            uint32_t addr = (uint32_t)(w & 0xFFFFFF);
            o.imm = ((w >> 24) == 0x184400) ? (uint32_t)((pc + sext(addr, 24)) & 0xFFFFFF) : addr;
            o.h = simd ? h_cjump_simd : h_cjump;
            return;
        }
        if (w == 0x190000000000ull) { o.h = h_rframe; return; }  // RFRAME
        return D.err("opcode group " + hx(b8) + " not modelled");
    }
}

} // namespace

bool op_is_do(const Op& o) { return o.h == h_do; }
bool op_is_err(const Op& o) { return o.h == h_err; }

int op_simple(const Op& o)
{
    if (o.h == h_nop) return SIMPLE_NOP;
    if (o.h == h_t19) return SIMPLE_MODIFY;
    if (o.h == h_t17_dreg) return SIMPLE_DREG_IMM;
    if (o.h == h_t5) return SIMPLE_T5;
    if (o.h == h_t5_simd) return SIMPLE_T5_SIMD;
    return 0;
}
bool comp_is_alu_fixed(const Op& o) { return o.comp == c_alu_fixed; }

// ---- computes specialised on their opcode (for the JIT's calls): the generic functions with the
// opcode a constant, so only its case is compiled in
namespace {
template <int OP> void cs_alu(Core& c, PE& p, const Op& o) { alu_fixed(p, OP, o.crn, o.crx, o.cry, c.mode1_eff & TRUNC); }
template <int OP> void cs_falu(Core&, PE& p, const Op& o) { falu(p, OP, o.crn, o.crx, o.cry); }
template <int OP> void cs_shift(Core&, PE& p, const Op& o) { shift_op(p, OP, o.crn, o.crx, shift_reg_data(p, OP, o.cry)); }
template <int M, int A> void cs_mfix(Core& c, PE& p, const Op& o)
{
    multi_fixed(p, M, A, o.crm, o.cra, o.cxm, o.cym, o.cxa, o.cya, c.mode1_eff & TRUNC);
}
template <int MOP> void cs_mflt(Core&, PE& p, const Op& o) { multi_float(p, MOP, o.crm, o.cra, o.cxm, o.cym, o.cxa, o.cya); }
template <int... OPS> struct OpTab {
    template <template <int> class F> static CompFn find(int op)
    {
        CompFn f = nullptr;
        ((op == OPS ? (f = F<OPS>::fn, 0) : 0), ...);
        return f;
    }
};
template <int OP> struct FAlu { static constexpr CompFn fn = cs_falu<OP>; };
template <int OP> struct FFix { static constexpr CompFn fn = cs_alu<OP>; };
template <int OP> struct FShf { static constexpr CompFn fn = cs_shift<OP>; };
template <int OP> struct FMfl { static constexpr CompFn fn = cs_mflt<OP>; };
template <int MA> struct FMfx { static constexpr CompFn fn = cs_mfix<(MA >> 8), (MA & 0xFF)>; };
} // namespace

CompFn comp_special(const Op& o)
{
    CompFn f = nullptr;
    if (o.comp == c_falu)
        f = OpTab<0x81, 0x82, 0x89, 0x91, 0x92, 0x8A, 0xA2, 0xB0, 0xA1, 0xBD, 0xC1, 0xC9, 0xD9, 0xCD, 0xDD,
                  0xCA, 0xDA, 0xC4, 0xE0, 0xE1, 0xE2, 0xE3>::find<FAlu>(o.cop);
    else if (o.comp == c_alu_fixed)
        f = OpTab<0x01, 0x02, 0x05, 0x06, 0x25, 0x26, 0x29, 0x2A, 0x22, 0x09, 0x0A, 0x0B, 0x30, 0x21, 0x40,
                  0x41, 0x42, 0x43, 0x61, 0x62, 0x63>::find<FFix>(o.cop);
    else if (o.comp == c_shift_reg)
        f = OpTab<0x00, 0x08, 0x01, 0x09, 0x02, 0x30, 0x31, 0x32, 0x33, 0x10, 0x12, 0x11, 0x13, 0x19, 0x1B,
                  0x22, 0x23>::find<FShf>(o.cop);
    else if (o.comp == c_multi_float)
        f = OpTab<0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F>::find<FMfl>(o.cop);
    else if (o.comp == c_multi_fixed)
        f = OpTab<0x7901, 0x7902, 0x7909, 0xBC01, 0xBC02, 0xBC09, 0xB901, 0xB902, 0xB909,
                  0xFC01, 0xFC02, 0xFC09, 0xF901, 0xF902, 0xF909>::find<FMfx>(o.cop << 8 | o.caux);
    return f ? f : o.comp;
}

uint8_t comp_kind(const Op& o)
{
    if (!o.comp) return K_NONE;
    if (o.comp == c_multi_float && o.cop == 0x18) return K_MF;
    if (o.comp == c_multi_float && o.cop == 0x19) return K_MFS;
    if (o.comp == c_falu && o.cop == 0x81) return K_FADD;
    if (o.comp == c_falu && o.cop == 0x82) return K_FSUB;
    if (o.comp == c_mul_float) return K_FMUL;
    return K_GEN;
}

bool op_shape(const Op& o, Shape& sh)
{
    Registry& r = registry();
    r.lock();
    bool found = false;
    for (int i = 0; i < r.n && !found; ++i)
        if (r.e[i].h == o.h) sh = r.e[i].sh, found = true;
    r.unlock();
    return found;
}

// ---- slow paths of translated code (sharc_jit.cpp): the interpreter's own code, with exceptions
// held for run_ (generated frames have no unwind information)
namespace {
void jit_caught(Core* c)
{
    if (!c->jit_exc) c->jit_exc = std::current_exception();
    c->t_exit = 1;
}
uint64_t jit_ld_pair(Core* c, uint32_t a) noexcept
{
#ifndef SH_NO_PAIR
    try { return ld_pair(*c, a); } catch (...) { jit_caught(c); }
#endif
    return 0;
}
void jit_st_pair(Core* c, uint32_t a, uint64_t v) noexcept
{
#ifndef SH_NO_PAIR
    try { st_pair(*c, a, v); } catch (...) { jit_caught(c); }
#endif
}
template <class K> void jit_compute2(Core* c, const Op* o) noexcept
{
    try { K::run(*c, c->X, *o); K::run(*c, c->Y, *o); } catch (...) { jit_caught(c); }
}
template <class K> void jit_compute1(Core* c, const Op* o) noexcept
{
    try { K::run(*c, c->X, *o); } catch (...) { jit_caught(c); }
}
uint32_t jit_ld(Core* c, uint32_t a) noexcept
{
    try { return c->ld(a); } catch (...) { jit_caught(c); }
    return 0;
}
void jit_st(Core* c, uint32_t a, uint32_t v) noexcept
{
    try { c->st(a, v); } catch (...) { jit_caught(c); }
}
void jit_comp(Core* c, PE* p, const Op* o) noexcept
{
    try { o->comp(*c, *p, *o); } catch (...) { jit_caught(c); }
}
JitHelpers make_helpers()
{
    JitHelpers h{};
    h.ld_pair = jit_ld_pair;
    h.st_pair = jit_st_pair;
    h.compute2[K_NONE] = jit_compute2<KNone>;
    h.compute2[K_GEN] = jit_compute2<KGen>;
    h.compute2[K_MF] = jit_compute2<KMF<false>>;
    h.compute2[K_MFS] = jit_compute2<KMF<true>>;
    h.compute2[K_FADD] = jit_compute2<KFAdd<false>>;
    h.compute2[K_FSUB] = jit_compute2<KFAdd<true>>;
    h.compute2[K_FMUL] = jit_compute2<KFMul>;
    h.compute1[K_NONE] = jit_compute1<KNone>;
    h.compute1[K_GEN] = jit_compute1<KGen>;
    h.compute1[K_MF] = jit_compute1<KMF<false>>;
    h.compute1[K_MFS] = jit_compute1<KMF<true>>;
    h.compute1[K_FADD] = jit_compute1<KFAdd<false>>;
    h.compute1[K_FSUB] = jit_compute1<KFAdd<true>>;
    h.compute1[K_FMUL] = jit_compute1<KFMul>;
    h.ld = jit_ld;
    h.st = jit_st;
    h.comp = jit_comp;
    return h;
}
} // namespace
const JitHelpers& jit_helpers() { static const JitHelpers h = make_helpers(); return h; }

void decode(Op& o, uint64_t w, uint32_t pc, uint32_t key)
{
    o = Op{};
    o.pc = pc;
    o.cond = 31;
    if (key & CBUFEN) o.x8 = F_CBUF;
    Dec D{o, key, (key & PEYEN) != 0, (key & (RND32 | TRUNC | ALUSAT)) == (RND32 | TRUNC), !(key & ALUSAT)};
    decode_body(D, w, pc);
    if (o.h == h_err) return;
    if (o.comp == c_bad) { o.h = h_err; o.imm = g_comp_err; return; }   // stop when executed, whatever the condition
    if ((o.cond & 15) >= 1 && (o.cond & 15) <= 2 && (key & ALUSAT)) {
        o.h = h_err; o.imm = err_id("LT/LE/GE/GT condition with ALUSAT = 1 not modelled"); return;
    }
    // compute errors surface when executed (the compute pointer is c_bad)
    Targets tg;
    int bcond = broadcast_targets(w, tg);
    bool bc1 = key & BDCST1, bc9 = key & BDCST9;
    uint16_t mask = 0;
    for (auto& t : tg) {
        if (!((t.first == 1 && bc1) || (t.first == 9 && bc9))) continue;
        if (t.second >= 0x50) { o.inner = o.h; o.h = h_err; o.imm = err_id("broadcast load to an S register not modelled"); return; }
        mask |= (uint16_t)(1u << t.second);
    }
    if (mask) {
        if (bcond != 31) { o.h = h_err; o.imm = err_id("conditional broadcast load not modelled"); return; }
        o.bmask = mask;
        if (!D.bc_aware) { o.inner = o.h; o.h = h_bcast; }
    }
}

std::string disasm(uint64_t w, uint32_t pc)
{
    char b[64];
    std::snprintf(b, sizeof b, "word %012llx at pc %#07x", (unsigned long long)w, pc);
    return b;
}

Thr thr_of(Handler h)
{
#ifndef SH_NO_THREAD
    Registry& r = registry();
    r.lock();
    Thr t = thr_generic;
    for (int i = 0; i < r.n; ++i)
        if (r.e[i].h == h) { t = r.e[i].t; break; }
    r.unlock();
    return t;
#else
    return thr_generic;
#endif
}

} // namespace sh
