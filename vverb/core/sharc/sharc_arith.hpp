// sharc_arith.hpp -- ADSP-2116x compute-unit arithmetic (ALU, multiplier, shifter) on one
// processing element, for the interpreter in this directory.
//
// Source of the semantics: the Python reference core emu/vendor/sharc_emulate_app.py (+ the
// 21161 changes in emu/vv21161.py), which follows the ADSP-2116x/2136x PGR.  Most helpers are
// a copy of the integer arithmetic in model/engine/vv_rt.hpp (itself a port of that Python
// core, bit-exact against it); the differences are:
//   * STKY: the sticky status bits are set as the Python core sets them (AUS/AVS/AIS for the
//     ALU, MUS/MVS/MIS for the multiplier).  vv_rt.hpp leaves several of them out (STKY is not
//     part of its comparison digests).
//   * nothing here refers to a program; the interpreter decides per MODE1 which of these may
//     be used (see sharc_decode.cpp: anything outside RND32 = 1, TRUNC = 1, ALUSAT = 0 for
//     floating point stops with an error instead of running a different rounding).
//
// Float model with MODE1.RND32 = 1 and TRUNC = 1: operands are 32-bit (the 8 extension bits
// are ignored), results are truncated (round toward zero) to a 24-bit significand, denormal
// operands are zero, post-rounded denormal results are +-0 (AZ, AUS), overflow is +-NORM.MAX
// (AV, AVS), NaN results are all ones.
#pragma once
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <stdexcept>
#include <string>

#include "sharc_port.hpp"

namespace sh {


struct Error : std::runtime_error {
    explicit Error(const std::string& s) : std::runtime_error(s) {}
};
inline std::string hx(uint64_t v) { char b[32]; std::snprintf(b, sizeof b, "%#llx", (unsigned long long)v); return b; }

// ASTAT (PGR A-6)
constexpr uint32_t AZ = 1u << 0, AV = 1u << 1, AN = 1u << 2, AC = 1u << 3, AS = 1u << 4,
                   AI = 1u << 5, MN = 1u << 6, MV = 1u << 7, MU = 1u << 8, MI = 1u << 9,
                   AF = 1u << 10, SV = 1u << 11, SZ = 1u << 12, SS = 1u << 13, BTF = 1u << 18;
constexpr uint32_t ALU_FL = AZ | AV | AN | AC | AS | AI | AF;
constexpr uint32_t MUL_FL = MN | MV | MU | MI;
constexpr uint32_t SHF_FL = SV | SZ | SS;
constexpr uint32_t CACC = 0xFF000000u;
// STKY (PGR A-7)
constexpr uint32_t AUS = 1, AVS = 2, AOS = 4, AIS = 0x20, MOS = 0x40, MVS = 0x80, MUS = 0x100, MIS = 0x200;

// The data registers of both PEs live interleaved in one array owned by the core (Core::RR:
// R0 S0 R1 S1 ...), so that a SIMD instruction's X and Y operands are adjacent and can be
// moved as one 64-bit pair.  A PE sees its own registers through a stride-2 view.
struct RegView {
    uint32_t* p;
    SH_AI uint32_t& operator[](int k) const { return p[2 * k]; }
};
struct PE {
    RegView R{nullptr};
    uint32_t astat = 0;
    uint32_t stky = 0;
    i128 mrf = 0, mrb = 0;      // 80-bit two's complement accumulators, kept sign-extended
};

// ---------------------------------------------------------------- 80-bit MR
SH_AI i128 to80(i128 v)
{
    u128 u = (u128)v & (((u128)1 << 80) - 1);
    if (u >> 79) return (i128)u - ((i128)1 << 80);
    return (i128)u;
}
SH_AI i128 rnd80(i128 v)               // round to nearest at bit 32, ties to even
{
    uint64_t lo = (uint64_t)((u128)v & 0xFFFFFFFFu);
    i128 q = v >> 32;
    if (lo > 0x80000000u || (lo == 0x80000000u && (q & 1))) q += 1;
    return to80(q << 32);
}
SH_AI uint32_t mr_flags(i128 v, bool frac, bool sgn)
{
    uint32_t fl = v < 0 ? MN : 0;
    if (frac) {
        i128 top = sgn ? (v >> 63) : (v >> 64);
        if (sgn ? !(top == 0 || top == -1) : (top != 0)) fl |= MV;
        i128 up48 = v >> 32;
        if ((up48 == 0 || (sgn && up48 == -1)) && ((u128)v & 0xFFFFFFFFu)) fl |= MU;
    } else {
        i128 top = sgn ? (v >> 31) : (v >> 32);
        if (sgn ? !(top == 0 || top == -1) : (top != 0)) fl |= MV;
    }
    return fl;
}

// ---------------------------------------------------------------- float helpers
SH_AI int fcls(uint32_t r)                  // 0 zero (incl. denormal), 1 finite, 2 inf, 3 nan
{
    uint32_t ex = (r >> 23) & 0xFF;
    if (ex == 0) return 0;
    if (ex == 0xFF) return (r & 0x7FFFFF) ? 3 : 2;
    return 1;
}
SH_AI uint32_t fman(uint32_t r) { return 0x800000u | (r & 0x7FFFFF); }
SH_AI int fexp(uint32_t r) { return (int)((r >> 23) & 0xFF) - 127 - 23; }
SH_AI int bitlen128(u128 m)
{
    uint64_t hi = (uint64_t)(m >> 64);
    if (hi) return 64 + (64 - clz64(hi));
    uint64_t lo = (uint64_t)m;
    return lo ? 64 - clz64(lo) : 0;
}
struct FR { uint32_t r, fl, stk; };          // result, ASTAT flags, STKY bits
// round (-1)^neg * m * 2^e to a 24-bit significand, truncating; fl: AZ (underflow or m=0) / AV
SH_AI FR round_pack(bool neg, u128 m, int e)
{
    uint32_t sb = neg ? 0x80000000u : 0;
    if (m == 0) return {sb, AZ, 0};
    int nb = bitlen128(m);
    int sh = nb - 24;
    if (sh > 0) { m >>= sh; e += sh; }
    else if (sh < 0) { m <<= -sh; e += sh; }
    int be = e + 23 + 127;
    if (be >= 255) return {sb | 0x7F7FFFFFu, AV, AVS};
    if (be <= 0) return {sb, AZ, AUS};
    return {sb | ((uint32_t)be << 23) | ((uint32_t)m - 0x800000u), 0, 0};
}
constexpr FR NANRES_A = {0xFFFFFFFFu, AI | AN, AIS};

// Fx +/- Fy with both operands normal: exact aligned sum in 64 bits, then truncation (see
// vv_rt.hpp fadd_fast for why the 30-bit sticky limit is exact under truncation).
SH_AI bool fadd_fast(uint32_t bx, uint32_t by, bool sub, FR& out)
{
    uint32_t xe = (bx >> 23) & 0xFF, ye = (by >> 23) & 0xFF;
    if (xe - 1u >= 254u || ye - 1u >= 254u) return false;
    int64_t ma = (int64_t)(0x800000u | (bx & 0x7FFFFFu));
    int64_t mb = (int64_t)(0x800000u | (by & 0x7FFFFFu));
    if (bx >> 31) ma = -ma;
    if ((by >> 31) != (uint32_t)sub) mb = -mb;
    int ea = (int)xe, eb = (int)ye;
    int64_t mt; int e0;
    if (ea >= eb) {
        int d = ea - eb;
        if (d > 30) { mb = mb < 0 ? -1 : 1; d = 30; }
        mt = (ma << d) + mb; e0 = ea - d;
    } else {
        int d = eb - ea;
        if (d > 30) { ma = ma < 0 ? -1 : 1; d = 30; }
        mt = (mb << d) + ma; e0 = eb - d;
    }
    if (mt == 0) { out = {0, AZ, 0}; return true; }
    uint32_t sb = 0;
    uint64_t m = (uint64_t)mt;
    if (mt < 0) { sb = 0x80000000u; m = (uint64_t)(-mt); }
    int nb = 64 - clz64(m);
    int sh = nb - 24;
    int be = e0 + sh;
    if (sh > 0) m >>= sh; else m <<= -sh;
    if (be >= 255) { out = {sb | 0x7F7FFFFFu, AV | (sb ? AN : 0u), AVS}; return true; }
    if (be <= 0) { out = {sb, AZ | (sb ? AN : 0u), AUS}; return true; }
    out = {sb | ((uint32_t)be << 23) | ((uint32_t)m - 0x800000u), sb ? AN : 0u, 0};
    return true;
}

// Fx +/- Fy family: op 0x81 add, 0x82 sub, 0x89 (x+y)/2, 0x91 ABS(x+y), 0x92 ABS(x-y)
SH_NOINLINE inline FR fadd_slow(uint32_t bx, uint32_t by, int op)
{
    int cx = fcls(bx), cy = fcls(by);
    if (cx == 3 || cy == 3) return NANRES_A;
    bool sub = (op == 0x82 || op == 0x92);
    if (cx == 2 || cy == 2) {
        int sx = cx == 2 ? ((bx >> 31) ? -1 : 1) : 0;
        int sy = cy == 2 ? ((by >> 31) ? -1 : 1) : 0;
        if (sub) sy = -sy;
        if (cx == 2 && cy == 2 && sx != sy) return NANRES_A;          // inf - inf
        int sgn = cx == 2 ? sx : sy;
        if (op >= 0x91) sgn = 1;
        uint32_t sbit = sgn < 0 ? 0x80000000u : 0;
        return {sbit | 0x7F800000u, sbit ? AN : 0u, 0};
    }
    i128 ma = 0, mb = 0; int ea = 0, eb = 0;
    if (cx) { ma = fman(bx); ea = fexp(bx); if (bx >> 31) ma = -ma; }
    if (cy) { mb = fman(by); eb = fexp(by); if (by >> 31) mb = -mb; }
    if (sub) mb = -mb;
    if (ma == 0 && mb == 0) {
        bool neg0 = (bx >> 31) == 1 && (((by >> 31) == 1) != sub);
        if (op >= 0x91) neg0 = false;
        return {neg0 ? 0x80000000u : 0u, AZ, 0};
    }
    i128 mt; int e0;
    if (ma == 0) { mt = mb; e0 = eb; }
    else if (mb == 0) { mt = ma; e0 = ea; }
    else {
        if (ea - eb > 40) { mb = mb < 0 ? -1 : 1; eb = ea - 40; }
        else if (eb - ea > 40) { ma = ma < 0 ? -1 : 1; ea = eb - 40; }
        e0 = ea < eb ? ea : eb;
        mt = (ma << (ea - e0)) + (mb << (eb - e0));
    }
    if (op == 0x89) e0 -= 1;
    if (mt == 0) return {0, AZ, 0};
    bool neg = mt < 0;
    if (op >= 0x91) neg = false;
    FR r = round_pack(neg, (u128)(mt < 0 ? -mt : mt), e0);
    if (op == 0x89) { r.fl &= ~AV; r.stk &= ~AVS; }
    if (r.r & 0x80000000u) r.fl |= AN;
    return r;
}

// Host-float fast path (SH_HW_FLOAT, the default build): with both operands normal, the host's
// IEEE single add/subtract/multiply in round-toward-zero mode is the exact result truncated to
// 24 bits -- the SHARC result whenever that is a normal number below +-0x7F7FFFFF (an
// overflowed RZ result is +-0x7F7FFFFF too, so that value goes to the software path, as do
// zero and denormal results, whose flags need the exact case).  The caller must hold the host
// in round-toward-zero (Core::run does, see FpRound); flush-to-zero is not needed: denormal
// operands and results never take the host path.
// Host float, round toward zero (Core::run holds FE_TOWARDZERO).  With RND32 = TRUNC = 1 the
// SHARC's 32-bit float add, subtract and multiply equal IEEE round-toward-zero whenever
//   - neither operand is Inf/NaN (exponent 0xFF),
//   - operands with exponent 0 (zero or denormal) are read as zero of the same sign, as the
//     SHARC reads them (fcls() == 0), and
//   - the result is normal and below the largest finite value (so no overflow / underflow
//     ambiguity), or the result is zero and an operand was zero (x*0, 0+0: exact signed zeros;
//     a zero from two nonzero operands -- cancellation or underflow -- is left to software).
// hf_add / hf_mul return false in every other case; the caller then uses the software path.
// vverb/tests/float_check.cpp compares them with the software path on random and edge operands.
SH_AI float f_of(uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }
SH_AI uint32_t u_of(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
SH_AI bool both_normal(uint32_t bx, uint32_t by)
{
    return ((bx >> 23) & 0xFF) - 1u < 254u && ((by >> 23) & 0xFF) - 1u < 254u;
}
SH_AI bool normal_result(uint32_t r) { return (r & 0x7FFFFFFFu) - 0x00800000u < 0x7F7FFFFFu - 0x00800000u; }
SH_AI uint32_t hf_ftz(uint32_t b) { return (b & 0x7F800000u) ? b : (b & 0x80000000u); }
SH_AI bool hf_ok(uint32_t bx, uint32_t by, uint32_t r)
{
    if (((bx & 0x7F800000u) == 0x7F800000u) | ((by & 0x7F800000u) == 0x7F800000u)) return false;
    if (normal_result(r)) return true;
    return (r & 0x7FFFFFFFu) == 0 && (!(bx & 0x7F800000u) || !(by & 0x7F800000u));
}
// Fx +/- Fy: r and the ALU flags (AZ for zero, else AN for negative)
template <bool SUB> SH_AI bool hf_add(uint32_t bx, uint32_t by, uint32_t& r, uint32_t& fl)
{
    float x = f_of(hf_ftz(bx)), y = f_of(hf_ftz(by));
    r = u_of(SUB ? x - y : x + y);
    fl = (r & 0x7FFFFFFFu) ? ((r >> 31) ? AN : 0u) : AZ;
    return hf_ok(bx, by, r);
}
// Fx * Fy: r and the multiplier flags (MN for negative, zero included)
SH_AI bool hf_mul(uint32_t bx, uint32_t by, uint32_t& r, uint32_t& fl)
{
    r = u_of(f_of(hf_ftz(bx)) * f_of(hf_ftz(by)));
    fl = (r >> 31) ? MN : 0u;
    return hf_ok(bx, by, r);
}

SH_AI FR fadd_op(uint32_t bx, uint32_t by, int op)
{
#ifndef SH_SOFT_FLOAT
    if (op == 0x81 || op == 0x82) {
        uint32_t r, fl;
        if (op == 0x81 ? hf_add<false>(bx, by, r, fl) : hf_add<true>(bx, by, r, fl)) return {r, fl, 0};
    }
#endif
    if (op == 0x81 || op == 0x82) {
        FR f;
        if (fadd_fast(bx, by, op == 0x82, f)) return f;
        uint32_t xe = (bx >> 23) & 0xFF, ye = (by >> 23) & 0xFF;
        uint32_t fl = (op == 0x82) ? 0x80000000u : 0u;
        if (xe == 0 && ye - 1u < 254u) { uint32_t r = by ^ fl; return {r, (r >> 31) ? AN : 0u, 0}; }
        if (ye == 0 && xe - 1u < 254u) return {bx, (bx >> 31) ? AN : 0u, 0};
        if (xe == 0 && ye == 0) {
            bool neg0 = (bx >> 31) == 1 && (((by >> 31) == 1) != (op == 0x82));
            return {neg0 ? 0x80000000u : 0u, AZ, 0};
        }
    }
    return fadd_slow(bx, by, op);
}

// Fx * Fy -> r, MUL flags, STKY
SH_NOINLINE inline FR fmul_slow(uint32_t bx, uint32_t by)
{
    int cx = fcls(bx), cy = fcls(by);
    uint32_t sign = (bx ^ by) >> 31;
    if (cx == 3 || cy == 3 || (cx == 2 && cy == 0) || (cx == 0 && cy == 2))
        return {0xFFFFFFFFu, MI | MN, MIS};
    if (cx == 2 || cy == 2) return {(sign << 31) | 0x7F800000u, sign ? MN : 0u, 0};
    if (cx == 0 || cy == 0) return {sign << 31, sign ? MN : 0u, 0};
    u128 m = (u128)((uint64_t)fman(bx) * (uint64_t)fman(by));
    FR r = round_pack(sign, m, fexp(bx) + fexp(by));
    uint32_t mfl = ((r.r >> 31) ? MN : 0) | ((r.fl & AZ) ? MU : 0) | ((r.fl & AV) ? MV : 0);
    uint32_t stk = ((r.fl & AZ) ? MUS : 0) | ((r.fl & AV) ? MVS : 0);
    return {r.r, mfl, stk};
}
SH_AI FR fmul_op(uint32_t bx, uint32_t by)
{
#ifndef SH_SOFT_FLOAT
    {
        uint32_t r, fl;
        if (hf_mul(bx, by, r, fl)) return {r, fl, 0};
    }
#endif
    uint32_t xe = (bx >> 23) & 0xFF, ye = (by >> 23) & 0xFF;
    if (xe - 1u < 254u && ye - 1u < 254u) {
        uint32_t sb = (bx ^ by) & 0x80000000u;
        uint64_t m = (uint64_t)(0x800000u | (bx & 0x7FFFFFu)) * (0x800000u | (by & 0x7FFFFFu));
        int be = (int)xe + (int)ye - 127;
        if (m >> 47) { m >>= 24; be += 1; } else m >>= 23;
        uint32_t mn = sb ? MN : 0u;
        if (be >= 255) return {sb | 0x7F7FFFFFu, mn | MV, MVS};
        if (be <= 0) return {sb, mn | MU, MUS};
        return {sb | ((uint32_t)be << 23) | ((uint32_t)m - 0x800000u), mn, 0};
    }
    if ((xe == 0 && ye != 0xFF) || (ye == 0 && xe != 0xFF)) {
        uint32_t sb = (bx ^ by) & 0x80000000u;
        return {sb, sb ? MN : 0u, 0};
    }
    return fmul_slow(bx, by);
}

// ---------------------------------------------------------------- conditions
// The flag-only part (codes 0-8, 13 and their complements); codes 9-12 (FLAGx), 14 (BM) and
// 15 (LCE) need core state and are handled by the caller.  ALUSAT = 0 is assumed for LT/LE
// (the decoder refuses conditions LT/LE/GE/GT under ALUSAT = 1).
SH_AI bool cond_astat(uint32_t a, int c)
{
    bool neg = c >= 16;
    int b = c & 15;
    bool t;
    switch (b) {
    case 0: t = a & AZ; break;
    case 1: case 2: {
        bool lt, le;
        if (a & AF) { lt = (a & AN) && !(a & AZ); le = (a & AN) || (a & AZ); }
        else { lt = ((a & AN) != 0) != ((a & AV) != 0); le = lt || (a & AZ); }
        t = (b == 1) ? lt : le;
        break;
    }
    case 3: t = a & AC; break;
    case 4: t = a & AV; break;
    case 5: t = a & MV; break;
    case 6: t = a & MN; break;
    case 7: t = a & SV; break;
    case 8: t = a & SZ; break;
    default: t = a & BTF; break;   // 13
    }
    return neg ? !t : t;
}

// ---------------------------------------------------------------- fixed-point ALU
SH_AI int32_t s32(uint32_t v) { return (int32_t)v; }
SH_AI uint32_t flags_zn(uint32_t r) { return (r == 0 ? AZ : 0) | ((r & 0x80000000u) ? AN : 0); }

// ALUSAT = 0.  trunc = MODE1.TRUNC (only (Rx+Ry)/2 depends on it).
SH_AI void alu_fixed(PE& p, int op, int rn, int rx, int ry, bool trunc)
{
    RegView R = p.R;
    uint32_t x = R[rx], y = R[ry];
    switch (op) {
    case 0x01: case 0x02: case 0x05: case 0x06: case 0x25: case 0x26: case 0x29: case 0x2A: case 0x22: {
        uint64_t c = (p.astat & AC) ? 1 : 0;
        uint64_t a_, b_, ci; int64_t ex;
        switch (op) {
        case 0x01: a_ = x; b_ = y; ci = 0; ex = (int64_t)s32(x) + s32(y); break;
        case 0x05: a_ = x; b_ = y; ci = c; ex = (int64_t)s32(x) + s32(y) + (int64_t)c; break;
        case 0x25: a_ = x; b_ = 0; ci = c; ex = (int64_t)s32(x) + (int64_t)c; break;
        case 0x29: a_ = x; b_ = 1; ci = 0; ex = (int64_t)s32(x) + 1; break;
        case 0x02: a_ = x; b_ = (uint32_t)~y; ci = 1; ex = (int64_t)s32(x) - s32(y); break;
        case 0x06: a_ = x; b_ = (uint32_t)~y; ci = c; ex = (int64_t)s32(x) - s32(y) + (int64_t)c - 1; break;
        case 0x26: a_ = x; b_ = 0xFFFFFFFFu; ci = c; ex = (int64_t)s32(x) + (int64_t)c - 1; break;
        case 0x2A: a_ = x; b_ = 0xFFFFFFFFu; ci = 0; ex = (int64_t)s32(x) - 1; break;
        default: a_ = 0; b_ = (uint32_t)~x; ci = 1; ex = -(int64_t)s32(x); break;   // -Rx
        }
        uint64_t tt = a_ + b_ + ci;
        uint32_t r = (uint32_t)tt;
        uint32_t fl = (tt >> 32) ? AC : 0;
        bool ov = !(ex >= -0x80000000ll && ex <= 0x7FFFFFFFll);
        if (ov) { fl |= AV; p.stky |= AOS; }
        fl |= flags_zn(r);
        R[rn] = r;
        p.astat = (p.astat & ~ALU_FL) | fl;
        return;
    }
    case 0x09: {                                            // (Rx + Ry)/2
        uint32_t fl = (((uint64_t)x + y) >> 32) ? AC : 0;
        int64_t t = (int64_t)s32(x) + s32(y);
        int64_t q = t >> 1;
        if ((t & 1) && !trunc && (q & 1)) q += 1;           // round to nearest even
        uint32_t r = (uint32_t)q;
        R[rn] = r;
        p.astat = (p.astat & ~ALU_FL) | fl | flags_zn(r);
        return;
    }
    case 0x0A: case 0x0B: {                                 // COMP / COMPU
        bool eq, lt, gt;
        if (op == 0x0A) { eq = s32(x) == s32(y); lt = s32(x) < s32(y); gt = s32(x) > s32(y); }
        else { eq = x == y; lt = x < y; gt = x > y; }
        uint32_t fl = (eq ? AZ : 0) | (lt ? AN : 0);
        uint32_t cacc = ((p.astat >> 1) & 0x7F000000u) | (gt ? 0x80000000u : 0);
        p.astat = (p.astat & ~(ALU_FL | CACC)) | fl | cacc;
        return;
    }
    case 0x30: {                                            // ABS
        uint32_t fl = (x & 0x80000000u) ? AS : 0;
        bool ov = x == 0x80000000u;
        uint32_t r = (x & 0x80000000u) ? (uint32_t)(-(int64_t)s32(x)) : x;
        if (ov) { fl |= AV; r = 0x80000000u; p.stky |= AOS; }
        R[rn] = r;
        p.astat = (p.astat & ~ALU_FL) | fl | flags_zn(r);
        return;
    }
    default: {                                              // 0x21 0x40 0x41 0x42 0x43 0x61 0x62 0x63
        uint32_t r;
        switch (op) {
        case 0x21: r = x; break;
        case 0x40: r = x & y; break;
        case 0x41: r = x | y; break;
        case 0x42: r = x ^ y; break;
        case 0x43: r = ~x; break;
        case 0x61: r = (uint32_t)(s32(x) < s32(y) ? s32(x) : s32(y)); break;
        case 0x62: r = (uint32_t)(s32(x) > s32(y) ? s32(x) : s32(y)); break;
        default: {                                          // 0x63 CLIP Rx BY Ry
            int64_t sx = s32(x), sy = s32(y); if (sy < 0) sy = -sy;
            int64_t ax = sx < 0 ? -sx : sx;
            r = ax < sy ? x : (uint32_t)(sx >= 0 ? sy : -sy);
        }
        }
        R[rn] = r;
        p.astat = (p.astat & ~ALU_FL) | flags_zn(r);
        return;
    }
    }
}
inline bool alu_fixed_known(int op)
{
    switch (op) {
    case 0x01: case 0x02: case 0x05: case 0x06: case 0x25: case 0x26: case 0x29: case 0x2A: case 0x22:
    case 0x09: case 0x0A: case 0x0B: case 0x30: case 0x21: case 0x40: case 0x41: case 0x42: case 0x43:
    case 0x61: case 0x62: case 0x63: return true;
    default: return false;
    }
}

// ---------------------------------------------------------------- float ALU (RND32 = TRUNC = 1, ALUSAT = 0)
SH_AI FR falu_value(const PE& p, int op, int rx, int ry)
{
    uint32_t bx = p.R[rx], by = p.R[ry];
    switch (op) {
    case 0x81: case 0x82: case 0x89: case 0x91: case 0x92: return fadd_op(bx, by, op);
    case 0xA2: case 0xB0: case 0xA1: {                      // -Fx, ABS Fx, PASS Fx
        int c = fcls(bx);
        if (c == 3) return NANRES_A;
        uint32_t r = bx;
        if (c == 0) r &= 0x80000000u;
        uint32_t fl = 0;
        if (op == 0xA2) r ^= 0x80000000u;
        else if (op == 0xB0) { if (r & 0x80000000u) fl |= AS; r &= 0x7FFFFFFFu; }
        if ((r & 0x7FFFFFFFu) == 0) fl |= AZ;
        if (r & 0x80000000u) fl |= AN;
        return {r, fl, 0};
    }
    case 0xBD: {                                            // SCALB Fx BY Ry
        int c = fcls(bx);
        int32_t n = s32(by);
        if (c == 3) return NANRES_A;
        if (c == 0) return {bx & 0x80000000u, AZ | ((bx >> 31) ? AN : 0u), 0};
        if (c == 2) return {bx, (bx >> 31) ? AN : 0u, 0};
        int64_t e = (int64_t)fexp(bx) + n;
        if (e > 400) e = 400; else if (e < -400) e = -400;   // beyond any representable range
        FR r = round_pack(bx >> 31, fman(bx), (int)e);
        r.fl |= (r.r >> 31) ? AN : 0u;
        return r;
    }
    case 0xC1: {                                            // Rn = LOGB Fx
        int c = fcls(bx);
        uint32_t fl = 0, stk = 0, r;
        if (c == 3) { r = 0xFFFFFFFFu; fl |= AI; stk |= AIS; }
        else if (c == 0 || c == 2) { fl |= AV; stk |= AVS; r = c == 2 ? 0x7F800000u : 0xFF800000u; }
        else r = (uint32_t)((int)((bx >> 23) & 0xFF) - 127);
        if (r == 0) fl |= AZ;
        if (r & 0x80000000u) fl |= AN;
        return {r, fl, stk};
    }
    case 0xC9: case 0xD9: case 0xCD: case 0xDD: {           // FIX / TRUNC [BY Ry]
        bool scaled = op & 0x10, trunc_op = op & 0x04;
        int c = fcls(bx);
        int32_t n = scaled ? s32(by) : 0;
        uint32_t fl = 0, stk = 0, r;
        if (c == 3) { r = 0xFFFFFFFFu; fl |= AI; stk |= AIS; }
        else if (c == 2) { fl |= AV | AI; stk |= AVS | AIS; r = 0xFFFFFFFFu; }
        else {
            i128 q = 0;
            bool big = false;
            if (c != 0) {
                bool neg = bx >> 31;
                uint64_t m = fman(bx);
                int64_t e = (int64_t)fexp(bx) + n;
                if (e >= 0) {
                    if (e < 64) q = (i128)m << e;
                    else big = true;
                } else {
                    int64_t sh = -e;
                    uint64_t qq, rem;
                    if (sh >= 64) { qq = 0; rem = m; }
                    else { qq = m >> sh; rem = m - (qq << sh); }
                    q = qq;
                    if (rem) {
                        if (qq == 0) stk |= AUS;           // |value| < 1 (Python: ldexp(m, e) < 1)
                        if (!trunc_op && neg) q += 1;      // FIX with TRUNC=1: toward -inf
                    }
                }
                if (neg) q = -q;
                if ((int64_t)((bx >> 23) & 0xFF) + n > 157) { fl |= AV; stk |= AVS; }
            }
            if (!big && q >= -(i128)0x80000000ll && q <= 0x7FFFFFFF) r = (uint32_t)(int32_t)q;
            else { r = 0xFFFFFFFFu; fl |= AI; stk |= AIS; }
        }
        if (r == 0) fl |= AZ;
        if (r & 0x80000000u) fl |= AN;
        return {r, fl, stk};
    }
    case 0xCA: case 0xDA: {                                 // FLOAT Rx [BY Ry]
        bool scaled = op & 0x10;
        int32_t x = s32(bx);
        int32_t n = scaled ? s32(by) : 0;
        FR r;
        if (x == 0) r = {0, AZ, 0};
        else {
            int64_t ax = x < 0 ? -(int64_t)x : x;
            // the hardware rounds FLOAT to the 40-bit (32-bit significand) boundary; with RND32 = 1
            // the 8 low bits land in the (unmodelled) extension byte, and truncating to 24 bits
            // gives the same 32-bit word because TRUNC = 1 (both steps truncate)
            r = round_pack(x < 0, (u128)ax, n);
        }
        if (scaled) { r.stk = ((r.fl & AZ) && x ? AUS : 0) | ((r.fl & AV) ? AVS : 0); }
        else { r.fl &= ~AV; r.stk = 0; }
        if (r.r & 0x80000000u) r.fl |= AN;
        return r;
    }
    case 0xC4: {                                            // RECIPS
        // The seed mantissa table and the exponent range test are MAME's: adsp21062_device's
        // recips_mantissa_lookup and RECIPS in src/devices/cpu/sharc/compute.hxx, copyright
        // Ville Linde, BSD 3-Clause (LICENSE-mame-sharc in this directory). ADI's manuals do not
        // give the table.
        int c = fcls(bx);
        uint32_t fl = (bx >> 31) ? AN : 0, stk = 0, r;
        static const uint32_t TAB[128] = {
            0x7f8000,0x7e0000,0x7c0000,0x7a0000,0x780000,0x760000,0x740000,0x720000,
            0x700000,0x6f0000,0x6d0000,0x6b0000,0x6a0000,0x680000,0x660000,0x650000,
            0x630000,0x610000,0x600000,0x5e0000,0x5d0000,0x5b0000,0x5a0000,0x590000,
            0x570000,0x560000,0x540000,0x530000,0x520000,0x500000,0x4f0000,0x4e0000,
            0x4c0000,0x4b0000,0x4a0000,0x490000,0x470000,0x460000,0x450000,0x440000,
            0x430000,0x410000,0x400000,0x3f0000,0x3e0000,0x3d0000,0x3c0000,0x3b0000,
            0x3a0000,0x390000,0x380000,0x370000,0x360000,0x350000,0x340000,0x330000,
            0x320000,0x310000,0x300000,0x2f0000,0x2e0000,0x2d0000,0x2c0000,0x2b0000,
            0x2a0000,0x290000,0x280000,0x280000,0x270000,0x260000,0x250000,0x240000,
            0x230000,0x230000,0x220000,0x210000,0x200000,0x1f0000,0x1f0000,0x1e0000,
            0x1d0000,0x1c0000,0x1c0000,0x1b0000,0x1a0000,0x190000,0x190000,0x180000,
            0x170000,0x170000,0x160000,0x150000,0x140000,0x140000,0x130000,0x120000,
            0x120000,0x110000,0x100000,0x100000,0x0f0000,0x0f0000,0x0e0000,0x0d0000,
            0x0d0000,0x0c0000,0x0c0000,0x0b0000,0x0a0000,0x0a0000,0x090000,0x090000,
            0x080000,0x070000,0x070000,0x060000,0x060000,0x050000,0x050000,0x040000,
            0x040000,0x030000,0x030000,0x020000,0x020000,0x010000,0x010000,0x000000};
        if (c == 3) { r = 0xFFFFFFFFu; fl |= AI; stk |= AIS; }
        else if (c == 0) { r = (bx & 0x80000000u) | 0x7F800000u; fl |= AV; stk |= AVS; }
        else if (c == 2) { r = bx & 0x80000000u; fl |= AZ; stk |= AUS; }
        else {
            int res_e = -((int)((bx >> 23) & 0xFF) - 127) - 1;
            if (res_e > 125 || res_e < -126) { r = bx & 0x80000000u; fl |= AZ; stk |= AUS; }
            else r = (bx & 0x80000000u) | ((uint32_t)(res_e + 127) << 23) | TAB[(bx >> 16) & 0x7F];
        }
        return {r, fl, stk};
    }
    default: {                                              // 0xE0..0xE3 COPYSIGN, MIN, MAX, CLIP
        int cx = fcls(bx), cy = fcls(by);
        if (cx == 3 || cy == 3) return NANRES_A;
        uint32_t ax = cx ? bx : (bx & 0x80000000u);
        uint32_t ay = cy ? by : (by & 0x80000000u);
        auto key = [](uint32_t u) -> int64_t {
            int64_t m = (int64_t)(u & 0x7FFFFFFFu);
            if ((u & 0x7FFFFFFFu) == 0) m = 0;
            return (u >> 31) ? -m : m;
        };
        int64_t x = key(ax), y = key(ay);
        uint32_t res;
        if (op == 0xE0) res = (ax & 0x7FFFFFFFu) | (ay & 0x80000000u);
        else if (op == 0xE1) res = x < y ? ax : (y < x ? ay : ((ax >> 31) ? ax : ay));
        else if (op == 0xE2) res = x > y ? ax : (y > x ? ay : ((ax >> 31) ? ay : ax));
        else {
            int64_t mx = x < 0 ? -x : x, my = y < 0 ? -y : y;
            res = mx < my ? ax : ((ay & 0x7FFFFFFFu) | (ax & 0x80000000u));
        }
        uint32_t fl = ((res & 0x7FFFFFFFu) == 0 ? AZ : 0) | ((res >> 31) ? AN : 0);
        return {res, fl, 0};
    }
    }
}
inline bool falu_known(int op)
{
    switch (op) {
    case 0x81: case 0x82: case 0x89: case 0x91: case 0x92: case 0x8A: case 0xA2: case 0xB0: case 0xA1:
    case 0xBD: case 0xC1: case 0xC9: case 0xD9: case 0xCD: case 0xDD: case 0xCA: case 0xDA: case 0xC4:
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: return true;
    default: return false;
    }
}
SH_AI void falu_comp(PE& p, int rx, int ry)                 // COMP(Fx, Fy)
{
    uint32_t bx = p.R[rx], by = p.R[ry];
    int cx = fcls(bx), cy = fcls(by);
    uint32_t fl; bool gt;
    if (cx == 3 || cy == 3) { fl = AI; gt = false; p.stky |= AIS; }
    else {
        auto key = [](uint32_t u, int c) -> int64_t {
            if (c == 0) return 0;
            int64_t m = (int64_t)(u & 0x7FFFFFFFu);
            return (u >> 31) ? -m : m;
        };
        int64_t x = key(bx, cx), y = key(by, cy);
        fl = (x == y ? AZ : 0) | (x < y ? AN : 0);
        gt = x > y;
    }
    uint32_t cacc = ((p.astat >> 1) & 0x7F000000u) | (gt ? 0x80000000u : 0);
    p.astat = (p.astat & ~(ALU_FL | CACC)) | fl | AF | cacc;
}
SH_AI void falu(PE& p, int op, int rn, int rx, int ry)
{
    if (op == 0x8A) { falu_comp(p, rx, ry); return; }
    FR r = falu_value(p, op, rx, ry);
    p.R[rn] = r.r;
    p.astat = (p.astat & ~ALU_FL) | r.fl | AF;
    p.stky |= r.stk;
}

// ---------------------------------------------------------------- multiplier
SH_AI void mul_float(PE& p, int rn, int rx, int ry)
{
    FR r = fmul_op(p.R[rx], p.R[ry]);
    p.R[rn] = r.r;
    p.astat = (p.astat & ~MUL_FL) | r.fl;
    p.stky |= r.stk;
}
inline bool mul_fixed_known(int op)
{
    int hi = op >> 6;
    return (hi >= 1 && hi <= 3) || op == 0x14 || op == 0x16;
}
SH_AI void mul_fixed(PE& p, int op, int rn, int rx, int ry)
{
    int hi = op >> 6;
    if (hi >= 1 && hi <= 3) {
        bool ysgn = (op >> 5) & 1, xsgn = (op >> 4) & 1, frac = (op >> 3) & 1, rnd = op & 1;
        bool to_mr = (op >> 2) & 1, use_b = (op >> 1) & 1;
        i128 x = xsgn ? (i128)s32(p.R[rx]) : (i128)p.R[rx];
        i128 y = ysgn ? (i128)s32(p.R[ry]) : (i128)p.R[ry];
        i128 pr = x * y;
        if (frac) pr <<= 1;
        i128 v;
        if (hi == 1) v = pr;
        else { i128 acc = use_b ? p.mrb : p.mrf; v = hi == 2 ? acc + pr : acc - pr; }
        v = to80(v);
        if (rnd && frac) v = rnd80(v);
        uint32_t fl = mr_flags(v, frac, xsgn || ysgn);
        if (to_mr) { if (use_b) p.mrb = v; else p.mrf = v; }
        else p.R[rn] = (uint32_t)(frac ? (v >> 32) : v);
        p.astat = (p.astat & ~MUL_FL) | fl;
        if (fl & MV) p.stky |= MOS;
        return;
    }
    if (op == 0x16) p.mrb = 0; else p.mrf = 0;              // 0x14 MRF = 0 / 0x16 MRB = 0
    p.astat &= ~MUL_FL;
}

// ---------------------------------------------------------------- shifter
inline int sext8(uint32_t d) { return (int)(int8_t)(uint8_t)d; }
SH_AI void shf_fin(PE& p, int rn, bool has_r, uint32_t r, uint32_t fl)
{
    if (has_r) { if (r == 0) fl |= SZ; p.R[rn] = r; }
    p.astat = (p.astat & ~SHF_FL) | fl;
}
inline bool shift_known(int sop)
{
    switch (sop) {
    case 0x00: case 0x08: case 0x01: case 0x09: case 0x02: case 0x30: case 0x31: case 0x32: case 0x33:
    case 0x10: case 0x12: case 0x11: case 0x13: case 0x19: case 0x1B: case 0x22: case 0x23: return true;
    default: return false;
    }
}
// sop: 6-bit Type-6 opcode numbering; data: 12-bit immediate / field spec
SH_AI void shift_op(PE& p, int sop, int rn, int rx, uint32_t data)
{
    uint32_t x = p.R[rx];
    switch (sop) {
    case 0x00: case 0x08: case 0x01: case 0x09: {           // [Rn OR] LSHIFT / ASHIFT
        int n = sext8(data);
        uint32_t fl = n > 0 ? SV : 0, r;
        if (sop == 0x00 || sop == 0x08) r = (n >= 32 || n <= -32) ? 0 : (n >= 0 ? x << n : x >> -n);
        else {
            int32_t sx = s32(x);
            if (n >= 32) r = 0;
            else if (n <= -32) r = sx < 0 ? 0xFFFFFFFFu : 0;
            else if (n >= 0) r = x << n;
            else r = (uint32_t)(sx >> -n);
        }
        if (sop == 0x08 || sop == 0x09) r |= p.R[rn];
        shf_fin(p, rn, true, r, fl);
        return;
    }
    case 0x02: {                                            // ROT
        int k = ((sext8(data) % 32) + 32) % 32;
        shf_fin(p, rn, true, k ? ((x << k) | (x >> (32 - k))) : x, 0);
        return;
    }
    case 0x30: case 0x31: case 0x32: case 0x33: {           // BSET BCLR BTGL BTST
        int n = sext8(data);
        uint32_t bit, fl;
        if (n > 31 || n < 0) { bit = 0; fl = SV; } else { bit = 1u << n; fl = 0; }
        if (sop == 0x30) shf_fin(p, rn, true, x | bit, fl);
        else if (sop == 0x31) shf_fin(p, rn, true, x & ~bit, fl);
        else if (sop == 0x32) shf_fin(p, rn, true, x ^ bit, fl);
        else { if (!(x & bit)) fl |= SZ; shf_fin(p, rn, false, 0, fl); }
        return;
    }
    case 0x10: case 0x12: {                                 // FEXT [SE]
        int bit = data & 0x3F, ln = (data >> 6) & 0x3F;
        uint32_t fl = (bit + ln > 32) ? SV : 0;
        uint64_t mask = (ln >= 64) ? ~0ull : ((1ull << ln) - 1);
        uint64_t field = bit < 32 ? (((uint64_t)x >> bit) & mask) : 0;
        if (sop == 0x12 && ln && bit + ln <= 32 && ((field >> (ln - 1)) & 1))
            field |= ((uint64_t)0xFFFFFFFFu << ln) & 0xFFFFFFFFu;
        shf_fin(p, rn, true, (uint32_t)field, fl);
        return;
    }
    case 0x11: case 0x13: case 0x19: case 0x1B: {           // FDEP [SE] [Rn OR]
        int bit = data & 0x3F, ln = (data >> 6) & 0x3F;
        uint32_t fl = (bit + ln > 32) ? SV : 0;
        uint64_t mask = (ln >= 64) ? ~0ull : ((1ull << ln) - 1);
        uint64_t fld = (uint64_t)x & mask;
        if ((sop == 0x13 || sop == 0x1B) && ln && ((fld >> (ln - 1)) & 1) && bit + ln <= 32)
            fld |= ((uint64_t)0xFFFFFFFFu << ln) & 0xFFFFFFFFu;
        uint32_t val = bit < 64 ? (uint32_t)(fld << bit) : 0;
        if (sop == 0x19 || sop == 0x1B) val |= p.R[rn];
        shf_fin(p, rn, true, val, fl);
        return;
    }
    default: {                                              // 0x22 / 0x23 LEFTZ / LEFTO
        uint32_t v = sop == 0x22 ? x : ~x;
        uint32_t r = v ? clz32(v) : 32;
        uint32_t fl = (r == 32 ? SV : 0) | (((x >> 31) == (sop == 0x22 ? 1u : 0u)) ? SZ : 0);
        p.R[rn] = r;
        p.astat = (p.astat & ~SHF_FL) | fl;
        return;
    }
    }
}
SH_AI bool shift_is_field(int sop)
{
    return sop == 0x10 || sop == 0x11 || sop == 0x12 || sop == 0x13 || sop == 0x19 || sop == 0x1B;
}
SH_AI uint32_t shift_reg_data(const PE& p, int sop, int ry)
{
    uint32_t yv = p.R[ry];
    if (shift_is_field(sop)) return yv & 0xFFF;
    int32_t sy = s32(yv);
    int32_t c = sy < -128 ? -128 : (sy > 127 ? 127 : sy);
    return (uint32_t)c & 0xFF;
}

// ---------------------------------------------------------------- multifunction
// float MUL + ALU (mop 0x18..0x1F); Rm = Rxm*Rym, Ra = Rxa (op) Rya, both from the
// pre-instruction registers; the ALU result wins on rm == ra
SH_AI void multi_float(PE& p, int mop, int rm, int ra, int rxm, int rym, int rxa, int rya)
{
    FR mres = fmul_op(p.R[rxm], p.R[rym]);
    if (mop == 0x18 || mop == 0x19 || mop == 0x1C) {
        int aop = mop == 0x18 ? 0x81 : (mop == 0x19 ? 0x82 : 0x89);
        FR a = fadd_op(p.R[rxa], p.R[rya], aop);
        p.R[rm] = mres.r;
        p.R[ra] = a.r;
        p.astat = (p.astat & ~(ALU_FL | MUL_FL)) | mres.fl | a.fl | AF;
        p.stky |= mres.stk | a.stk;
        return;
    }
    static const int ALU_OF[8] = {0, 0, 0xDA, 0xD9, 0, 0xB0, 0xE2, 0xE1};
    int aluop = ALU_OF[mop - 0x18];
    FR a = falu_value(p, aluop, rxa, rya);
    uint32_t alu_astat = (p.astat & ~ALU_FL) | a.fl | AF;
    p.R[rm] = mres.r;
    p.R[ra] = a.r;
    p.astat = (alu_astat & ~MUL_FL) | mres.fl;
    p.stky |= mres.stk | a.stk;
}
// float MUL + dual add/sub (top 7)
SH_AI void multi_float_dual(PE& p, int rm, int ra, int rs, int rxm, int rym, int rxa, int rya)
{
    FR mres = fmul_op(p.R[rxm], p.R[rym]);
    FR a = fadd_op(p.R[rxa], p.R[rya], 0x81);
    FR b = fadd_op(p.R[rxa], p.R[rya], 0x82);
    p.R[rm] = mres.r; p.R[ra] = a.r; p.R[rs] = b.r;
    p.astat = (p.astat & ~(ALU_FL | MUL_FL)) | mres.fl | a.fl | b.fl | AF;
    p.stky |= mres.stk | a.stk | b.stk;
}
// fixed MUL + ALU (21161 PGR multifunction table; vv21161.FIXED_MULTI): the ALU reads the
// pre-instruction registers, the ALU result wins on rm == ra, ALU flags replace the ALU bits
SH_AI void multi_fixed(PE& p, int mulop, int aluop, int rm, int ra, int rxm, int rym, int rxa, int rya, bool trunc)
{
    uint32_t tmp[32];                                       // the ALU half works on a copy
    tmp[2 * rxa] = p.R[rxa];
    tmp[2 * rya] = p.R[rya];
    PE sp = p;
    sp.R = RegView{tmp};
    sp.stky = 0;
    alu_fixed(sp, aluop, 0, rxa, rya, trunc);
    mul_fixed(p, mulop, rm, rxm, rym);
    p.R[ra] = sp.R[0];
    p.astat = (p.astat & ~ALU_FL) | (sp.astat & ALU_FL);
    p.stky |= sp.stky;
}
// dual fixed add/sub: Ra = Rx + Ry, Rs = Rx - Ry (ALUSAT = 0)
SH_AI void dual_fixed(PE& p, int ra, int rs, int rx, int ry)
{
    uint32_t x = p.R[rx], y = p.R[ry];
    uint32_t fl = 0, res[2];
    for (int k = 0; k < 2; ++k) {
        bool sub = k == 1;
        uint64_t b_ = sub ? (uint32_t)~y : y;
        uint64_t tt = (uint64_t)x + b_ + (sub ? 1 : 0);
        uint32_t r = (uint32_t)tt;
        if (tt >> 32) fl |= AC;
        int64_t ex = sub ? (int64_t)s32(x) - s32(y) : (int64_t)s32(x) + s32(y);
        if (!(ex >= -0x80000000ll && ex <= 0x7FFFFFFFll)) fl |= AV;
        fl |= flags_zn(r);
        res[k] = r;
    }
    p.R[ra] = res[0]; p.R[rs] = res[1];
    p.astat = (p.astat & ~ALU_FL) | fl;
    if (fl & AV) p.stky |= AOS;
}
// dual float add/sub: Fa = Fx + Fy, Fs = Fx - Fy
SH_AI void dual_float(PE& p, int ra, int rs, int rx, int ry)
{
    FR a = fadd_op(p.R[rx], p.R[ry], 0x81);
    FR b = fadd_op(p.R[rx], p.R[ry], 0x82);
    p.R[ra] = a.r; p.R[rs] = b.r;
    p.astat = (p.astat & ~ALU_FL) | a.fl | b.fl | AF;
    p.stky |= a.stk | b.stk;
}
// MR transfers (multifunction top 4, mop 0/1)
SH_AI void mr_xfer(PE& p, int d, int mreg, int dreg)
{
    int part = mreg & 3; bool back = mreg & 4;
    i128 v = back ? p.mrb : p.mrf;
    u128 u = (u128)v & (((u128)1 << 80) - 1);
    if (d) {
        uint32_t x = p.R[dreg];
        if (part == 0) u = (u & ~(u128)0xFFFFFFFFu & (((u128)1 << 80) - 1)) | x;
        else if (part == 1) u = (u & 0xFFFFFFFFu) | ((u128)x << 32) | ((x >> 31) ? ((u128)0xFFFF << 64) : 0);
        else u = (u & (((u128)1 << 64) - 1)) | ((u128)(x & 0xFFFF) << 64);
        v = to80((i128)u);
        if (back) p.mrb = v; else p.mrf = v;
    } else {
        uint32_t r;
        if (part == 0) r = (uint32_t)u;
        else if (part == 1) r = (uint32_t)(u >> 32);
        else r = (uint32_t)(int32_t)(int16_t)(uint16_t)(u >> 64);
        p.R[dreg] = r;
    }
    p.astat &= ~MUL_FL;
}

} // namespace sh
