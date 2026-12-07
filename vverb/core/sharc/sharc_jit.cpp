// sharc_jit.cpp -- load-time translation of the running SHARC program into AArch64 code.
//
// Nothing here knows the program.  A region is compiled from a sequencer state the first times
// Core::run_ reaches it (canonical state at pc, with the active loops), and covers everything
// reachable from there without leaving the translator's model.
//
// Exactness by construction.  The translator runs the interpreter's own sequencer (run_'s general
// path: the two-deep prefetch queue, fetch(), loop_end_fetched(), DO's refetch) symbolically at
// translate time.  The symbolic state is the queue contents with their segment flags, the fetch
// address, the redirect flag and the static loop stack (end, top of each active loop).  The only
// run-time unknowns are loop decisions (is this the last iteration?), so where a fetch hits the
// innermost loop's end the generated code takes the decision as loop_end_fetched() does (count
// in Core::loops, the PC stack) and the translation forks.  A symbolic state already translated
// becomes a branch to its code, which closes the loops.  Every point where generated code can
// leave has a known symbolic state, and the exit writes exactly that state into the core's
// members, so the interpreter carries on from the same state it would have reached itself.
//
// What the generated code keeps in host registers: the instruction count (x20).  Everything else
// lives in Core, as the interpreter has it.  Each instruction is executed by its decoded handler
// (stage 1); the sequencer around it -- queue, segment marks, loop counters -- is native.
//
// Exits:
//   * after any handler that branched (br_kind), wrote MODE1 (mpend_n), raised an exception, or
//     made the board move the block boundary / invalidate code (t_exit): JIT_POST, the state
//     after that instruction, before its fetch -- run_ finishes it exactly as its general path;
//   * before an instruction not decoded yet, an error instruction, or a point outside internal
//     memory; when a loop decision finds the PC stack not as the loop pushed it; at a loop
//     back edge when the step limit is near (see margin): JIT_STATE.
// A region is not entered when stop_at lies in its pc range or fewer than margin steps remain, so
// it never runs an instruction at stop_at and never passes the step limit (stop_at moved by the
// board while a region runs comes with t_exit).
//
// macOS: asmjit's JitRuntime allocates MAP_JIT memory and toggles write protection per thread.
#include "sharc_jit.hpp"
#include "sharc.hpp"

#ifdef SH_JIT
#include <asmjit/a64.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <unordered_map>
#include <vector>

namespace sh {

using asmjit::BaseEmitter;
using asmjit::CodeHolder;
using asmjit::ErrorHandler;
using asmjit::JitRuntime;
using asmjit::Label;
using asmjit::kErrorOk;
using namespace asmjit::a64;

namespace {

// a handler call from generated code: exceptions must not unwind through generated frames
void jit_call(Core* c, const Op* o) noexcept
{
    try { o->h(*c, *o); }
    catch (...) { c->jit_exc = std::current_exception(); c->t_exit = 1; }
}

struct Off {            // byte offsets of the Core members generated code touches
    int32_t steps, cur_pc, q, qseg, qn, fetch_pc, redirect, br_kind, t_exit, mpend_n, seg_pc, seg_steps,
            nloops, loops, pcsp, pcstack, RR, I, M, L, B, xastat, yastat, xstky, ystky, xpe, ype, code_hi, flat;
    explicit Off(const Core& c)
    {
        auto o = [&](const void* m) { return (int32_t)((const char*)m - (const char*)&c); };
        steps = o(&c.steps); cur_pc = o(&c.cur_pc); q = o(&c.q[0]); qseg = o(&c.qseg[0]); qn = o(&c.qn);
        fetch_pc = o(&c.fetch_pc); redirect = o(&c.redirect); br_kind = o(&c.br_kind); t_exit = o(&c.t_exit);
        mpend_n = o(&c.mpend_n); seg_pc = o(&c.seg_pc); seg_steps = o(&c.seg_steps); nloops = o(&c.nloops);
        loops = o(&c.loops[0]); pcsp = o(&c.pcsp); pcstack = o(&c.pcstack[0]);
        RR = o(&c.RR[0]); I = o(&c.I[0]); M = o(&c.M[0]); L = o(&c.L[0]); B = o(&c.B[0]);
        xastat = o(&c.X.astat); yastat = o(&c.Y.astat); xstky = o(&c.X.stky); ystky = o(&c.Y.stky);
        xpe = o(&c.X); ype = o(&c.Y); code_hi = o(&c.code_hi); flat = o(&c.flat);
        static_assert(sizeof(c.redirect) == 1 && sizeof(c.br_kind) == 1 && sizeof(c.t_exit) == 1, "byte flags");
        static_assert(sizeof(Loop) == 12, "Loop layout");
        for (int32_t v : {steps, seg_steps, flat}) if (v % 8 || v > 32000) throw Error("JIT: Core layout beyond load/store offsets");
        for (int32_t v : {pcstack + 4 * 30, RR + 128, B + 64, xastat, yastat, xstky, ystky, xpe, ype, code_hi, loops + 72})
            if (v > 16000) throw Error("JIT: Core layout beyond load/store offsets");
        if (RR % 8) throw Error("JIT: register file not 8-byte aligned");
    }
};

// ---------------------------------------------------------------- symbolic sequencer state
struct QE { uint32_t pc; uint8_t seg; };
struct SymState {
    QE q[2] = {};
    int qn = 0;
    uint32_t fpc = 0;
    uint8_t rdr = 0;
    int nl = 0;
    uint32_t end[6] = {}, top[6] = {};
};
typedef std::array<uint32_t, 20> Key;
Key key_of(const SymState& s)
{
    Key k{};
    k[0] = s.q[0].pc; k[1] = s.q[0].seg; k[2] = s.q[1].pc; k[3] = s.q[1].seg;
    k[4] = (uint32_t)s.qn; k[5] = s.fpc; k[6] = s.rdr; k[7] = (uint32_t)s.nl;
    for (int i = 0; i < s.nl; ++i) { k[8 + i] = s.end[i]; k[14 + i] = s.top[i]; }
    for (int i = s.qn; i < 2; ++i) { k[2 * i] = 0; k[2 * i + 1] = 0; }
    return k;
}
struct KeyHash {
    size_t operator()(const Key& k) const
    {
        uint64_t h = 1469598103934665603ull;
        for (uint32_t v : k) { h ^= v; h *= 1099511628211ull; }
        return (size_t)h;
    }
};

// region entry key: pc, decode table, active loops
typedef std::array<uint32_t, 15> EKey;

class ThrowingHandler : public ErrorHandler {
public:
    void handle_error(asmjit::Error, const char* message, BaseEmitter*) override
    {
        throw sh::Error(std::string("JIT: asmjit: ") + message);
    }
};

} // namespace

struct Region {
    EKey key;
    int (*fn)(Core*, uint64_t) = nullptr;
    uint32_t lo = 0, hi = 0;             // pc range of every instruction the region can execute
    uint64_t margin = 0;                 // more than the longest run between two back-edge checks
    uint32_t undecoded = 0;              // exits at instructions not decoded yet
    int generation = 0;                  // recompilations
};

struct Jit::Impl {
    Core& c;
    Off off;
    JitRuntime rt;
    std::unordered_map<uint64_t, std::vector<Region*>> map;   // hash(EKey) -> regions
    std::unordered_map<uint64_t, uint32_t> tries;             // hash(EKey) -> entries without a region
    std::vector<Region*> regions, retired;
    std::vector<uint8_t> cover;                               // op index -> some region executes it
    explicit Impl(Core& core) : c(core), off(core), cover(2 * PM48_PER_BLK + 1, 0) {}
    ~Impl()
    {
        for (Region* r : regions) { rt.release(r->fn); delete r; }
        for (Region* r : retired) { rt.release(r->fn); delete r; }
    }
    void release_retired()
    {
        for (Region* r : retired) { if (r->fn) rt.release(r->fn); delete r; }
        retired.clear();
    }
    Region* compile(const EKey& k, int generation);
    bool refused = false;                                     // the host gave no executable memory
};

// ---------------------------------------------------------------- the translator
namespace {

constexpr size_t MAX_STATES = 4096;
constexpr uint32_t MASK24 = 0xFFFFFF;

struct Tr {
    Core& c;
    const Off& o;
    Assembler& a;
    CodeHolder& code;
    Region& R;
    Op* ops;
    std::unordered_map<Key, Label, KeyHash> memo;
    std::vector<std::pair<Label, SymState>> work;
    std::unordered_map<Key, Label, KeyHash> stub_st, stub_po;
    std::vector<std::pair<Label, SymState>> stubs_state, stubs_post, stubs_undec;
    Label epilogue;
    Label pending;
    bool has_pending = false;
    size_t nstates = 0, nnative = 0;
    bool native_on = true;
    std::vector<int> cover;

    Tr(Core& core, const Off& off, Assembler& as, CodeHolder& ch, Region& r)
        : c(core), o(off), a(as), code(ch), R(r), ops(core.cur_ops) {}

    // ---- emission helpers
    void imm(const Gp& r, uint64_t v)
    {
        bool w = r.is_gp32();
        int n = w ? 2 : 4;
        bool first = true;
        for (int k = 0; k < n; ++k) {
            uint32_t part = (uint32_t)(v >> (16 * k)) & 0xFFFF;
            if (!part && !(first && k == n - 1)) continue;
            if (first) { a.movz(r, part, 16 * k); first = false; }
            else a.movk(r, part, 16 * k);
        }
        if (first) a.movz(r, 0, 0);
    }
    void flush_pending()
    {
        if (has_pending) { a.b(pending); has_pending = false; }
    }
    void jump(const Label& L) { flush_pending(); pending = L; has_pending = true; }
    void bind(const Label& L)
    {
        if (has_pending && pending.id() == L.id()) has_pending = false;
        else flush_pending();
        a.bind(L);
    }

    Label stub_state(const SymState& s)
    {
        Key k = key_of(s);
        auto it = stub_st.find(k);
        if (it != stub_st.end()) return it->second;
        Label L = a.new_label();
        stub_st.emplace(k, L);
        stubs_state.push_back({L, s});
        return L;
    }
    Label stub_post(const SymState& s)
    {
        Key k = key_of(s);
        auto it = stub_po.find(k);
        if (it != stub_po.end()) return it->second;
        Label L = a.new_label();
        stub_po.emplace(k, L);
        stubs_post.push_back({L, s});
        return L;
    }
    void write_state(const SymState& s)
    {
        for (int k = 0; k < s.qn; ++k) {
            imm(w9, s.q[k].pc); a.str(w9, ptr(x19, o.q + 4 * k));
            imm(w9, s.q[k].seg); a.strb(w9, ptr(x19, o.qseg + k));
        }
        imm(w9, (uint32_t)s.qn); a.str(w9, ptr(x19, o.qn));
        imm(w9, s.fpc); a.str(w9, ptr(x19, o.fetch_pc));
        imm(w9, s.rdr); a.strb(w9, ptr(x19, o.redirect));
        a.str(x20, ptr(x19, o.steps));
    }

    // ---- control flow between symbolic states (qn == 2)
    void goto_state(const SymState& s)
    {
        Key k = key_of(s);
        auto it = memo.find(k);
        if (it != memo.end()) {
            if (code.is_label_bound(it->second)) {          // a back edge: the step-limit check
                flush_pending();
                a.cmp(x20, x21);
                a.b_hi(stub_state(s));
            }
            jump(it->second);
            return;
        }
        Label L = a.new_label();
        memo.emplace(k, L);
        work.push_back({L, s});
        jump(L);
    }

    // complete the queue (fetch() until two entries), taking loop decisions where a fetch hits
    // the innermost loop's end; then continue at the resulting state
    void fill(SymState s)
    {
        while (s.qn < 2) {
            uint32_t at = s.fpc;
            uint8_t r = s.rdr;
            if (s.nl && at == s.end[s.nl - 1]) {
                int li = s.nl - 1;
                flush_pending();
                Label bail = stub_state(s);             // fetch not done yet: run_ does it
                Label lexit = a.new_label();
                a.ldr(w9, ptr(x19, o.pcsp));
                a.cbz(w9, bail);
                a.sub(w10, w9, 1);
                a.add(x11, x19, x10, lsl(2));
                a.ldr(w11, ptr(x11, o.pcstack));
                a.ldr(w12, ptr(x19, o.loops + 12 * li + 8));
                a.cmp(w12, 1);
                a.b_eq(lexit);
                // back: --count, fetch_pc = PC stack top (must be the loop's top), redirect
                a.and_(w11, w11, MASK24);
                imm(w13, s.top[li]);
                a.cmp(w11, w13);
                a.b_ne(bail);
                a.sub(w12, w12, 1);
                a.str(w12, ptr(x19, o.loops + 12 * li + 8));
                SymState bk = s;
                bk.q[bk.qn++] = {at, r};
                bk.rdr = 1;
                bk.fpc = s.top[li];
                fill(bk);
                // last iteration: pop the loop and the PC stack, fetch_pc = end + 1
                bind(lexit);
                imm(w13, (uint32_t)li);
                a.str(w13, ptr(x19, o.nloops));
                a.str(w10, ptr(x19, o.pcsp));
                SymState ex = s;
                ex.q[ex.qn++] = {at, r};
                ex.rdr = 0;
                ex.fpc = (s.end[li] + 1) & MASK24;
                ex.nl = li;
                fill(ex);
                return;
            }
            s.q[s.qn++] = {at, r};
            s.rdr = 0;
            s.fpc = (at + 1) & MASK24;
        }
        goto_state(s);
    }

    // ---------------------------------------------------------------- native instructions
    // Registers inside a region: x19 Core, x20 steps, x21 back-edge step limit, x22/x23 values
    // stored by the current instruction, x24 internal memory (Core::flat), x25 exit request (a
    // slow path met t_exit), x26 = ~0x13FFF (the normal-word block test); d8..d15 constants.
    // Scratch: x0..x16, v0..v7, v16..v23.
    // a slow path out of line: kind 0 compute (both PEs / X), 1 ld_pair, 2 st_pair, 3 ld, 4 st
    struct Cold { Label from, back; int kind; const Op* op; uint32_t pc, next; int reg; };
    std::vector<Cold> colds;
    uint32_t cur_p = 0, cur_next = 0;

    static constexpr uint32_t C_E = 0x7F800000u, C_SGN = 0x80000000u, C_MAG = 0x7FFFFFFFu, C_MINN = 0x00800000u,
                              C_RNG = 0x7F7FFFFFu - 0x00800000u;
    void ftz(const Vec& d, const Vec& s)        // v_ftz: exponent 0 -> signed zero
    {
        a.cmtst(d.s2(), s.s2(), v8.s2());
        a.and_(v23.b8(), s.b8(), v9.b8());
        a.bsl(d.b8(), s.b8(), v23.b8());
    }
    void vok(const Vec& out, const Vec& bx, const Vec& by, const Vec& r)   // v_ok
    {
        a.and_(v18.b8(), bx.b8(), v8.b8());
        a.and_(v19.b8(), by.b8(), v8.b8());
        a.cmeq(v20.s2(), v18.s2(), v8.s2());
        a.cmeq(v21.s2(), v19.s2(), v8.s2());
        a.orr(v20.b8(), v20.b8(), v21.b8());        // an operand Inf/NaN
        a.and_(v21.b8(), r.b8(), v10.b8());           // |r|
        a.sub(v22.s2(), v21.s2(), v11.s2());
        a.cmhi(v22.s2(), v12.s2(), v22.s2());         // r normal
        a.cmeq(v21.s2(), v21.s2(), 0);                // r zero
        a.cmeq(v18.s2(), v18.s2(), 0);
        a.cmeq(v19.s2(), v19.s2(), 0);
        a.orr(v18.b8(), v18.b8(), v19.b8());          // an operand zero (or denormal)
        a.and_(v21.b8(), v21.b8(), v18.b8());
        a.orr(v22.b8(), v22.b8(), v21.b8());
        a.bic(out.b8(), v22.b8(), v20.b8());
    }
    void alu_fl(const Vec& out, const Vec& r)   // v_alu_fl: AZ for zero, else AN for negative
    {
        a.and_(out.b8(), r.b8(), v10.b8());
        a.cmeq(out.s2(), out.s2(), 0);
        a.cmtst(v18.s2(), r.s2(), v9.s2());
        a.and_(v18.b8(), v18.b8(), v14.b8());
        a.bsl(out.b8(), v13.b8(), v18.b8());
    }
    void mul_fl(const Vec& out, const Vec& r)   // v_mul_fl: MN for negative
    {
        a.cmtst(out.s2(), r.s2(), v9.s2());
        a.and_(out.b8(), out.b8(), v15.b8());
    }
    // ASTAT: (astat & ~clear) | flags (x9: lane 0 X, lane 1 Y), for one or both PEs
    void astat_merge(int lanes, uint32_t clear, uint32_t or_both)
    {
        if (or_both) { imm(x12, (uint64_t)or_both | (uint64_t)or_both << 32); a.orr(x9, x9, x12); }
        imm(w11, clear);
        a.ldr(w10, ptr(x19, o.xastat)); a.bic(w10, w10, w11); a.orr(w10, w10, w9); a.str(w10, ptr(x19, o.xastat));
        if (lanes == 1) return;
        a.lsr(x9, x9, 32);
        a.ldr(w10, ptr(x19, o.yastat)); a.bic(w10, w10, w11); a.orr(w10, w10, w9); a.str(w10, ptr(x19, o.yastat));
    }
    int32_t rr(int r, int lane = 0) const { return o.RR + 8 * r + 4 * lane; }
    void cold(int kind, const Op* op, Label from, Label back, int reg = 0)
    {
        colds.push_back({from, back, kind, op, cur_p, cur_next, reg});
    }
    void vstore(const Vec& v, int r, int lanes)
    {
        if (lanes == 2) a.str(v.d(), ptr(x19, rr(r))); else a.str(v.s(), ptr(x19, rr(r)));
    }
    void acc_test(const Vec& ok, int lanes, const Label& slow)
    {
        if (lanes == 2) { a.fmov(x9, ok.d()); a.cmn(x9, 1); }
        else { a.fmov(w9, ok.s()); a.cmn(w9, 1); }
        a.b_ne(slow);
    }
    // the inline float kinds (KMF / KFAdd / KFMul): the lanes that run, each through the
    // acceptance test; any lane failing sends the whole instruction to the scalar path
    void compute_float(const Op& op, uint8_t kind, int lanes)
    {
        Label slow = a.new_label(), done = a.new_label();
        if (kind == K_MF || kind == K_MFS) {
            a.ldr(d0, ptr(x19, rr(op.cxm))); a.ldr(d1, ptr(x19, rr(op.cym)));
            a.ldr(d2, ptr(x19, rr(op.cxa))); a.ldr(d3, ptr(x19, rr(op.cya)));
            ftz(v4, v0); ftz(v5, v1); a.fmul(v4.s2(), v4.s2(), v5.s2());
            ftz(v5, v2); ftz(v6, v3);
            if (kind == K_MFS) a.fsub(v5.s2(), v5.s2(), v6.s2()); else a.fadd(v5.s2(), v5.s2(), v6.s2());
            vok(v16, v0, v1, v4); vok(v17, v2, v3, v5);
            a.and_(v16.b8(), v16.b8(), v17.b8());
            acc_test(v16, lanes, slow);
            vstore(v4, op.crm, lanes);
            vstore(v5, op.cra, lanes);              // the ALU result wins on crm == cra
            mul_fl(v6, v4); alu_fl(v7, v5);
            a.orr(v6.b8(), v6.b8(), v7.b8());
            a.fmov(x9, d6);
            astat_merge(lanes, ALU_FL | MUL_FL, AF);
        } else {
            a.ldr(d0, ptr(x19, rr(op.crx))); a.ldr(d1, ptr(x19, rr(op.cry)));
            ftz(v4, v0); ftz(v5, v1);
            if (kind == K_FMUL) a.fmul(v4.s2(), v4.s2(), v5.s2());
            else if (kind == K_FSUB) a.fsub(v4.s2(), v4.s2(), v5.s2());
            else a.fadd(v4.s2(), v4.s2(), v5.s2());
            vok(v16, v0, v1, v4);
            acc_test(v16, lanes, slow);
            vstore(v4, op.crn, lanes);
            if (kind == K_FMUL) { mul_fl(v6, v4); a.fmov(x9, d6); astat_merge(lanes, MUL_FL, 0); }
            else { alu_fl(v6, v4); a.fmov(x9, d6); astat_merge(lanes, ALU_FL, AF); }
        }
        a.bind(done);
        cold(0, &op, slow, done, kind | (lanes == 1 ? 0x100 : 0));
    }
    // fixed-point ALU ops of alu_fixed (sharc_arith.hpp) emitted inline, one PE
    static bool fixed_inline(int cop)
    {
        switch (cop) {
        case 0x01: case 0x02: case 0x29: case 0x2A: case 0x21: case 0x40: case 0x41: case 0x42: case 0x43:
        case 0x61: case 0x62: return true;
        default: return false;
        }
    }
    void fixed_lane(const Op& op, int lane)
    {
        int cop = op.cop;
        int32_t astat = lane ? o.yastat : o.xastat, stky = lane ? o.ystky : o.xstky;
        a.ldr(w0, ptr(x19, rr(op.crx, lane)));
        a.ldr(w1, ptr(x19, rr(op.cry, lane)));
        bool arith = cop == 0x01 || cop == 0x02 || cop == 0x29 || cop == 0x2A;
        switch (cop) {
        case 0x01: a.adds(w2, w0, w1); break;
        case 0x02: a.subs(w2, w0, w1); break;
        case 0x29: a.adds(w2, w0, 1); break;
        case 0x2A: a.subs(w2, w0, 1); break;
        case 0x21: a.mov(w2, w0); break;
        case 0x40: a.and_(w2, w0, w1); break;
        case 0x41: a.orr(w2, w0, w1); break;
        case 0x42: a.eor(w2, w0, w1); break;
        case 0x43: a.mvn(w2, w0); break;
        case 0x61: a.cmp(w0, w1); a.csel(w2, w0, w1, CondCode::kLT); break;
        case 0x62: a.cmp(w0, w1); a.csel(w2, w0, w1, CondCode::kGT); break;
        }
        // flags: AC = carry out (bit 3), AV = signed overflow (bit 1, sticky AOS), AZ, AN
        if (arith) { a.cset(w3, CondCode::kCS); a.cset(w4, CondCode::kVS); }
        a.cmp(w2, 0);
        a.cset(w5, CondCode::kEQ);
        a.lsr(w6, w2, 31);
        a.orr(w5, w5, w6, lsl(2));
        if (arith) { a.orr(w5, w5, w4, lsl(1)); a.orr(w5, w5, w3, lsl(3)); }
        a.str(w2, ptr(x19, rr(op.crn, lane)));
        imm(w11, ALU_FL);
        a.ldr(w10, ptr(x19, astat)); a.bic(w10, w10, w11); a.orr(w10, w10, w5); a.str(w10, ptr(x19, astat));
        if (arith) {
            a.ldr(w10, ptr(x19, stky)); a.orr(w10, w10, w4, lsl(2)); a.str(w10, ptr(x19, stky));   // AOS = 4
        }
    }
    // a compute through its C++ function specialised on the opcode, one PE (the arithmetic
    // functions do not throw)
    void comp_call(const Op& op, int lane)
    {
        a.mov(x0, x19);
        a.add(x1, x19, lane ? o.ype : o.xpe);
        imm(x2, (uint64_t)&op);
        imm(x16, (uint64_t)comp_special(op));
        a.blr(x16);
    }
    // a data register as a universal register code: R (0x00..0x0F) or S (0x50..0x5F); -1 otherwise
    int dreg_loc(int u) const
    {
        if (u < 0x10) return rr(u, 0);
        if (u >= 0x50 && u < 0x60) return rr(u - 0x50, 1);
        return -1;
    }
    // K::run on X (lanes 1) or both PEs (lanes 2), X first
    void compute(const Op& op, uint8_t kind, int lanes)
    {
        if (kind == K_NONE) return;
        if (kind != K_GEN) { compute_float(op, kind, lanes); return; }
        if (!op.comp) return;
        bool fx = comp_is_alu_fixed(op) && fixed_inline(op.cop);
        for (int l = 0; l < lanes; ++l) {
            if (fx) fixed_lane(op, l); else comp_call(op, l);
        }
    }
    // address in w0 -> internal word offset in x1 when a and a+1 are one pair of internal
    // memory (ld_pair / st_pair fast case); else to slow
    void pair_test(const Label& slow)
    {
        a.sub(w1, w0, 0x40000);
        a.tst(w1, w26);
        a.b_ne(slow);
        a.add(w2, w1, 1);
        a.tst(w2, 0x3FFF);
        a.b_eq(slow);
    }
    void ld_pair_to(int reg)                    // R/S pair reg = ld_pair(w0)
    {
        Label slow = a.new_label(), done = a.new_label();
        pair_test(slow);
        a.add(x4, x24, x1, lsl(2));
        a.ldr(x3, ptr(x4));
        a.bind(done);
        a.str(x3, ptr(x19, rr(reg)));
        cold(1, nullptr, slow, done);
    }
    void st_pair_from(int xv)                   // st_pair(w0, x22 / x23)
    {
        Label slow = a.new_label(), done = a.new_label();
        pair_test(slow);
        a.ldr(w3, ptr(x19, o.code_hi));
        a.cmp(w2, w3);
        a.b_lo(slow);                           // may hold decoded code: st_pair invalidates
        a.add(x4, x24, x1, lsl(2));
        a.str(xv == 22 ? x22 : x23, ptr(x4));
        a.bind(done);
        cold(2, nullptr, slow, done, xv);
    }
    void ld_to(int reg)                         // X.R[reg] = ld(w0)
    {
        Label slow = a.new_label(), done = a.new_label();
        a.sub(w1, w0, 0x40000);
        a.tst(w1, w26);
        a.b_ne(slow);
        a.add(x4, x24, x1, lsl(2));
        a.ldr(w3, ptr(x4));
        a.bind(done);
        a.str(w3, ptr(x19, rr(reg)));
        cold(3, nullptr, slow, done);
    }
    void st_from(int xv)                        // st(w0, w22 / w23)
    {
        Label slow = a.new_label(), done = a.new_label();
        a.sub(w1, w0, 0x40000);
        a.tst(w1, w26);
        a.b_ne(slow);
        a.ldr(w3, ptr(x19, o.code_hi));
        a.cmp(w1, w3);
        a.b_lo(slow);                           // may hold decoded code: st invalidates
        a.add(x4, x24, x1, lsl(2));
        a.str(xv == 22 ? w22 : w23, ptr(x4));
        a.bind(done);
        cold(4, nullptr, slow, done, xv);
    }
    void dag_mod(int i, bool from_m, int m, uint32_t immv, bool cb)   // Core::dag_mod
    {
        a.ldr(w9, ptr(x19, o.I + 4 * i));
        if (from_m) a.ldr(w10, ptr(x19, o.M + 4 * m)); else imm(w10, immv);
        a.add(w9, w9, w10);
        if (cb) {                               // L = 0 leaves v unchanged on both sides
            a.ldr(w11, ptr(x19, o.L + 4 * i));
            a.ldr(w12, ptr(x19, o.B + 4 * i));
            a.add(x13, x12, x11);
            a.sub(x14, x9, x11);
            a.add(x15, x9, x11);
            a.cmp(x9, x12);
            a.csel(x15, x15, x9, CondCode::kLO);
            a.cmp(x9, x13);
            a.csel(x9, x14, x15, CondCode::kHS);
        }
        a.str(w9, ptr(x19, o.I + 4 * i));
    }
    void bcast(uint16_t mask)
    {
        while (mask) {
            int r = ctz32(mask);
            a.ldr(w9, ptr(x19, rr(r)));
            a.str(w9, ptr(x19, rr(r) + 4));
            mask &= mask - 1;
        }
    }
    // a value to store: the pair (SIMD) or the X register, read before the compute
    void save(int xv, int reg, bool simd)
    {
        if (simd) a.ldr(xv == 22 ? x22 : x23, ptr(x19, rr(reg)));
        else a.ldr(xv == 22 ? w22 : w23, ptr(x19, rr(reg)));
    }
    void xfer(bool write, bool simd, int xv, int reg)   // address in w0
    {
        if (simd) { if (write) st_pair_from(xv); else ld_pair_to(reg); }
        else { if (write) st_from(xv); else ld_to(reg); }
    }
    // the unconditional forms of t1 / t2 / t3d / t4 (sharc_decode.cpp), SIMD through the pair
    // paths, with the same order of effects; and a few simple handlers
    bool native(const Op& op)
    {
#if defined(SH_NO_PAIR) || defined(SH_SOFT_FLOAT) || defined(SH_NO_JIT_NATIVE)
        return false;
#else
        if (int k = op_simple(op)) {
            if (k == SIMPLE_MODIFY) dag_mod(op.i, false, 0, op.imm, true);
            else if (k == SIMPLE_DREG_IMM) { imm(w9, op.imm); a.str(w9, ptr(x19, rr(op.ra))); }
            else if (k == SIMPLE_T5 || k == SIMPLE_T5_SIMD) {
                // h_t5 / h_t5_simd with data registers only, unconditional: read the source(s),
                // compute (X, then Y), write the destination(s)
                bool S = k == SIMPLE_T5_SIMD;
                if (op.cond != 31) return false;
                int src = dreg_loc(op.ra), dst = dreg_loc(op.rb);
                int csrc = S && op.i != 0xFF ? dreg_loc(op.i) : src;
                int cdst = S && op.m != 0xFF ? dreg_loc(op.m) : 0;
                if (src < 0 || dst < 0 || csrc < 0 || cdst < 0) return false;
                a.ldr(w22, ptr(x19, src));
                if (S && op.m != 0xFF) a.ldr(w23, ptr(x19, csrc));
                compute(op, comp_kind(op), S ? 2 : 1);
                a.str(w22, ptr(x19, dst));
                if (S && op.m != 0xFF) a.str(w23, ptr(x19, cdst));
            }
            return true;
        }
        Shape sh;
        if (!op_shape(op, sh) || sh.cond) return false;
        bool cb = op.x8 & 0x80;                 // F_CBUF
        bool S = sh.simd;
        int lanes = S ? 2 : 1;
        if (sh.type == 1) {
            if (sh.d) save(22, op.ra, S);
            if (sh.p) save(23, op.rb, S);
            compute(op, sh.kind, lanes);
            a.ldr(w0, ptr(x19, o.I + 4 * op.i));
            xfer(sh.d, S, 22, op.ra);
            a.ldr(w0, ptr(x19, o.I + 4 * op.i2));
            xfer(sh.p, S, 23, op.rb);
            dag_mod(op.i, true, op.m, 0, cb);
            dag_mod(op.i2, true, op.m2, 0, cb);
            if (!(sh.d && sh.p) && op.bmask) bcast(op.bmask);
            return true;
        }
        if (sh.type == 2) { compute(op, sh.kind, lanes); return true; }
        if (sh.type == 3 || sh.type == 4) {
            bool post = op.x8 & 2;
            if (sh.d) save(22, op.ra, S);
            compute(op, sh.kind, lanes);
            a.ldr(w0, ptr(x19, o.I + 4 * op.i));
            if (!post) {
                if (sh.type == 3) a.ldr(w1, ptr(x19, o.M + 4 * op.m)); else imm(w1, op.imm);
                a.add(w0, w0, w1);
            }
            xfer(sh.d, S, 22, op.ra);
            if (post) dag_mod(op.i, sh.type == 3, op.m, op.imm, cb);
            if (!sh.d && op.bmask) bcast(op.bmask);
            return true;
        }
        return false;
#endif
    }
    void emit_colds()
    {
        const JitHelpers& H = jit_helpers();
        for (auto& k : colds) {
            bind(k.from);
            imm(w9, k.pc); a.str(w9, ptr(x19, o.cur_pc));
            imm(w9, k.next); a.str(w9, ptr(x19, o.q));
            a.str(x20, ptr(x19, o.steps));
            if (k.kind == 0) {
                auto fn = (k.reg & 0x100) ? H.compute1[k.reg & 0xFF] : H.compute2[k.reg & 0xFF];
                a.mov(x0, x19); imm(x1, (uint64_t)k.op); imm(x16, (uint64_t)fn);
            } else if (k.kind == 1) {
                a.mov(w1, w0); a.mov(x0, x19); imm(x16, (uint64_t)H.ld_pair);
            } else if (k.kind == 2) {
                a.mov(w1, w0); a.mov(x2, k.reg == 22 ? x22 : x23); a.mov(x0, x19); imm(x16, (uint64_t)H.st_pair);
            } else if (k.kind == 3) {
                a.mov(w1, w0); a.mov(x0, x19); imm(x16, (uint64_t)H.ld);
            } else {
                a.mov(w1, w0); a.mov(w2, k.reg == 22 ? w22 : w23); a.mov(x0, x19); imm(x16, (uint64_t)H.st);
            }
            a.blr(x16);
            if (k.kind == 1) a.mov(x3, x0);
            if (k.kind == 3) a.mov(w3, w0);
            a.ldrb(w9, ptr(x19, o.t_exit));
            a.orr(x25, x25, x9);
            a.b(k.back);
        }
    }

    // one instruction at a full-queue state
    void emit_state(const SymState& s)
    {
        uint32_t p = s.q[0].pc;
        int idx = Core::op_index(p);
        Op* op = idx >= 0 ? &ops[idx] : nullptr;
        if (!op || op_is_err(*op) || ++nstates > MAX_STATES) { jump(stub_state(s)); return; }
        if (op->h == h_lazy) {                      // not executed yet: leave it to the interpreter
            Label L = a.new_label();
            stubs_undec.push_back({L, s});
            jump(L);
            return;
        }
        cover.push_back(idx);
        if (p < R.lo) R.lo = p;
        if (p > R.hi) R.hi = p;
        if (s.q[0].seg) {                           // run_: a segment starts here
            imm(w9, p); a.str(w9, ptr(x19, o.seg_pc));
            a.str(x20, ptr(x19, o.seg_steps));
        }
        SymState r = s;                                   // the queue as the instruction sees it
        r.q[0] = s.q[1];
        r.qn = 1;
        bool is_do = op_is_do(*op);
        cur_p = p; cur_next = r.q[0].pc;
        if (native_on && native(*op)) {
            a.add(x20, x20, 1);
            a.cbnz(x25, stub_post(r));
            ++nnative;
            fill(r);
            return;
        }
        // the handler, with the state it reads (cur_pc, the queue for code_written, steps for errors)
        imm(w9, p); a.str(w9, ptr(x19, o.cur_pc));
        imm(w9, r.q[0].pc); a.str(w9, ptr(x19, o.q));
        a.str(x20, ptr(x19, o.steps));
        a.mov(x0, x19);
        imm(x1, (uint64_t)op);
        imm(x16, (uint64_t)&jit_call);
        a.blr(x16);
        a.add(x20, x20, 1);
        a.ldrb(w9, ptr(x19, o.t_exit));
        a.ldr(w10, ptr(x19, o.mpend_n));
        a.orr(w9, w9, w10);
        if (!is_do) { a.ldrb(w10, ptr(x19, o.br_kind)); a.orr(w9, w9, w10); }
        a.cbnz(w9, stub_post(r));
        if (is_do) {
            // h_do pushed the loop and the PC stack and asked for a refetch (br_kind 3): the queue
            // restarts at pc + 1 with the new loop innermost
            a.strb(wzr, ptr(x19, o.br_kind));
            if (s.nl >= 6) { jump(stub_post(r)); return; }   // (h_do stops on overflow first)
            SymState d = r;
            d.qn = 0;
            d.fpc = (p + 1) & MASK24;
            d.end[d.nl] = op->imm & MASK24;
            d.top[d.nl] = (p + 1) & MASK24;
            ++d.nl;
            fill(d);
            return;
        }
        fill(r);
    }

    void run(const SymState& entry)
    {
        epilogue = a.new_label();
        // int fn(Core* c, uint64_t back_edge_limit)
        a.stp(x29, x30, ptr_pre(sp, -128));
        a.mov(x29, sp);
        a.stp(x19, x20, ptr(sp, 16));
        a.stp(x21, x22, ptr(sp, 32));
        a.stp(x23, x24, ptr(sp, 48));
        a.stp(x25, x26, ptr(sp, 64));
        a.stp(d8, d9, ptr(sp, 80));
        a.stp(d10, d11, ptr(sp, 96));
        a.stp(d12, d13, ptr(sp, 112));
        a.sub(sp, sp, 16);
        a.stp(d14, d15, ptr(sp, 0));
        a.mov(x19, x0);
        a.mov(x21, x1);
        a.ldr(x20, ptr(x19, o.steps));
        a.ldr(x24, ptr(x19, o.flat));
        a.mov(x25, 0);
        imm(w26, ~0x13FFFu);
        const uint32_t cv[8] = {C_E, C_SGN, C_MAG, C_MINN, C_RNG, AZ, AN, MN};
        for (int k = 0; k < 8; ++k) { imm(w9, cv[k]); a.dup(Vec::make_v64_with_element_type(VecElementType::kS, 8 + k), w9); }
        goto_state(entry);
        while (!work.empty()) {
            auto [L, s] = work.back();
            work.pop_back();
            bind(L);
            emit_state(s);
        }
        flush_pending();
        for (size_t k = 0; k < stubs_state.size(); ++k) {   // (the list grows while stubs are emitted? no: stubs emit no state jumps)
            bind(stubs_state[k].first);
            write_state(stubs_state[k].second);
            imm(w0, JIT_STATE);
            a.b(epilogue);
        }
        for (auto& [L, s] : stubs_undec) {
            bind(L);
            imm(x9, (uint64_t)&R.undecoded);
            a.ldr(w10, ptr(x9));
            a.add(w10, w10, 1);
            a.str(w10, ptr(x9));
            write_state(s);
            imm(w0, JIT_STATE);
            a.b(epilogue);
        }
        emit_colds();
        for (auto& [L, s] : stubs_post) {
            bind(L);
            write_state(s);
            imm(w0, JIT_POST);
            a.b(epilogue);
        }
        bind(epilogue);
        a.ldp(d14, d15, ptr(sp, 0));
        a.add(sp, sp, 16);
        a.ldp(d12, d13, ptr(sp, 112));
        a.ldp(d10, d11, ptr(sp, 96));
        a.ldp(d8, d9, ptr(sp, 80));
        a.ldp(x25, x26, ptr(sp, 64));
        a.ldp(x23, x24, ptr(sp, 48));
        a.ldp(x21, x22, ptr(sp, 32));
        a.ldp(x19, x20, ptr(sp, 16));
        a.ldp(x29, x30, ptr_post(sp, 128));
        a.ret(x30);
    }
};

EKey ekey(const Core& c, uint32_t pc)
{
    EKey k{};
    k[0] = pc; k[1] = c.cur_key; k[2] = (uint32_t)c.nloops;
    for (int i = 0; i < c.nloops; ++i) { k[3 + i] = c.loops[i].end; k[9 + i] = c.loops[i].top; }
    return k;
}
uint64_t ehash(const EKey& k)
{
    uint64_t h = 1469598103934665603ull;
    for (uint32_t v : k) { h ^= v; h *= 1099511628211ull; }
    return h;
}

} // namespace

Region* Jit::Impl::compile(const EKey& k, int generation)
{
    uint32_t pc = k[0];
    int idx = Core::op_index(pc);
    if (idx < 0 || c.cur_ops[idx].h == h_lazy || op_is_err(c.cur_ops[idx])) return nullptr;
    auto R = new Region;
    R->key = k;
    R->lo = 0xFFFFFFFFu; R->hi = 0;
    R->generation = generation;
    CodeHolder code;
    ThrowingHandler eh;
    code.init(rt.environment(), rt.cpu_features());
    code.set_error_handler(&eh);
    Assembler a(&code);
    Tr t(c, off, a, code, *R);
    SymState e;
    e.q[0] = {pc, 0};
    e.q[1] = {(pc + 1) & MASK24, 0};
    e.qn = 2;
    e.fpc = (pc + 2) & MASK24;
    e.rdr = 0;
    e.nl = (int)k[2];
    for (int i = 0; i < e.nl; ++i) { e.end[i] = k[3 + i]; e.top[i] = k[9 + i]; }
    t.run(e);
    R->margin = t.nstates + 2;
    asmjit::Error err = rt.add(&R->fn, &code);
    if (err != kErrorOk) { delete R; refused = true; return nullptr; }   // no executable memory: interpret
    for (int i : t.cover) cover[i] = 1;
    regions.push_back(R);
    map[ehash(k)].push_back(R);
    c.jit->compiled++;
    c.jit->code_bytes += code.code_size();
    return R;
}

Jit::Jit(Core& c) : p(new Impl(c)) {}
Jit::~Jit() { delete p; }

int Jit::run(uint32_t pc, uint64_t lim)
{
    Core& c = p->c;
    if (!p->retired.empty()) p->release_retired();
    EKey k = ekey(c, pc);
    uint64_t h = ehash(k);
    Region* R = nullptr;
    auto it = p->map.find(h);
    if (it != p->map.end())
        for (Region* r : it->second) if (r->key == k) { R = r; break; }
    if (!c.jit_compile || p->refused) {                         // run what is translated, interpret the rest
        if (!R) return JIT_NONE;
    } else if (R && R->undecoded > 64 && R->generation < 4) {          // recompile once more code is decoded
        auto& v = p->map[h];
        v.erase(std::find(v.begin(), v.end(), R));
        p->regions.erase(std::find(p->regions.begin(), p->regions.end(), R));
        int g = R->generation + 1;
        p->retired.push_back(R);
        R = p->compile(k, g);
        if (!R) return JIT_NONE;
    }
    if (!R) {
        if (++p->tries[h] < 3) return JIT_NONE;
        p->tries.erase(h);
        R = p->compile(k, 0);
        if (!R) return JIT_NONE;
    }
    if (c.stop_at >= R->lo && c.stop_at <= R->hi) return JIT_NONE;
    if (lim <= c.steps || lim - c.steps <= R->margin) return JIT_NONE;
    c.t_exit = 0;
    uint64_t s0 = c.steps;
    int r = R->fn(&c, lim - R->margin);
    ++entries;
    insns += c.steps - s0;
    if (r == JIT_STATE && c.steps == s0) return JIT_NONE;      // stopped before its first instruction
    return r;
}

bool Jit::refused() const { return p->refused; }

void Jit::code_written(int idx)
{
    if (idx < 0 || !p->cover[idx]) return;
    flush();
    p->c.t_exit = 1;                    // a region running now leaves after this instruction
}

void Jit::flush()
{
    for (Region* r : p->regions) p->retired.push_back(r);
    p->regions.clear();
    p->map.clear();
    p->tries.clear();
    std::fill(p->cover.begin(), p->cover.end(), 0);
}

} // namespace sh

#else
namespace sh {
// built without the JIT: Core never creates one, so these are never reached
Jit::~Jit() {}
void Jit::code_written(int) {}
void Jit::flush() {}
} // namespace sh
#endif
