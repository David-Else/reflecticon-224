// sharc_core.cpp -- sequencer, registers, internal memory and decode cache of the interpreter.
// Reference: emu/vendor/sharc_emulate_app.py SharcExt.run / fetch / _loop_end_fetched,
// sharc_emulate.py SHARC.get_ureg / set_ureg, emu/vv21161.py Sharc21161 (interrupts, timer).
#include "sharc.hpp"
#include "sharc_jit.hpp"
#include <cfenv>
#include <cstdio>

namespace sh {

void h_lazy(Core& c, const Op& o)
{
    Op& e = const_cast<Op&>(o);
    c.decode_into(e, o.pc, c.cur_key);
    e.h(c, e);
}
void t_lazy(Core& c, const Op* o)
{
    Op& e = const_cast<Op&>(*o);
    c.decode_into(e, o->pc, c.cur_key);
    e.t(c, o);
}

Core::Core()
{
    flat = new uint32_t[FLAT_WORDS];
    std::memset(flat, 0, FLAT_WORDS * 4);
    mem[0] = flat;
    mem[1] = flat + 0x10000;
    X.R = RegView{RR};
    Y.R = RegView{RR + 1};
    apply_mode(0);
#ifdef SH_JIT
    jit = new Jit(*this);
#endif
}

void Core::reset()
{
    std::memset(flat, 0, FLAT_WORDS * 4);
    std::memset(RR, 0, sizeof RR);
    X = PE{}; Y = PE{};
    X.R = RegView{RR};
    Y.R = RegView{RR + 1};
    for (int k = 0; k < 16; ++k) I[k] = M[k] = L[k] = B[k] = Ia[k] = Ma[k] = La[k] = Ba[k] = 0;
    mode1 = 0; mpend_val = 0; mpend_n = 0;
    for (auto& u : ustat) u = 0;
    mode2 = mmask = flags = irptl = imask = imaskp = lrptl = 0;
    timer[0] = timer[1] = 0; tc_base = 0; lcntr = 0;
    pcsp = 0; nloops = 0; stsp = 0;
    qn = 0; fetch_pc = 0; redirect = false; db_window = 0;
    steps = 0; cur_pc = 0; seg_pc = 0; seg_steps = 0; chunk_steps = 0;
    if (jit) jit->flush();
    for (auto& t : tables) delete[] t.ops;
    tables.clear();
    cur_ops = nullptr;
    code_hi = 0;
    mode1_eff = 0;
    apply_mode(0);
}

void Core::reserve_tables(size_t n)
{
    tables.reserve(64);
    while (spare_tables.size() < n) spare_tables.push_back(new Op[2 * PM48_PER_BLK + 1]);
}

void Core::use_jit(bool on)
{
#ifdef SH_JIT
    if (on && !jit) jit = new Jit(*this);
    if (!on && jit) { delete jit; jit = nullptr; }
#else
    (void)on;
#endif
}

Core::~Core()
{
    delete jit;
    delete[] flat;
    for (auto& t : tables) delete[] t.ops;
    for (Op* t : spare_tables) delete[] t;
}

void Core::fail(const std::string& what) const
{
    char b[96];
    int idx = op_index(cur_pc);
    uint64_t w = 0;
    if (idx >= 0) {
        const uint16_t* col = (const uint16_t*)mem[(cur_pc >> 16) & 1];
        uint32_t c = (cur_pc & 0xFFFF) * 3;
        w = (uint64_t)col[c] | ((uint64_t)col[c + 1] << 16) | ((uint64_t)col[c + 2] << 32);
    }
    std::snprintf(b, sizeof b, " [pc %#07x word %012llx, instruction %llu]", cur_pc,
                  (unsigned long long)w, (unsigned long long)steps);
    throw Error(what + b);
}

// ---------------------------------------------------------------- memory
int Core::op_index(uint32_t pc)
{
    uint32_t off = pc - 0x40000u;
    if (off >= 0x20000u) return -1;
    uint32_t w = off & 0xFFFFu;
    if (w >= PM48_PER_BLK) return -1;
    return (int)((off >> 16) * PM48_PER_BLK + w);
}

uint64_t Core::pm48(uint32_t a)
{
    int idx = op_index(a);
    if (idx < 0) fail("48-bit access outside internal normal-word memory: " + hx(a));
    const uint16_t* col = (const uint16_t*)mem[(a >> 16) & 1];
    uint32_t c = (a & 0xFFFF) * 3;
    return (uint64_t)col[c] | ((uint64_t)col[c + 1] << 16) | ((uint64_t)col[c + 2] << 32);
}

void Core::set_pm48(uint32_t a, uint64_t w)
{
    int idx = op_index(a);
    if (idx < 0) fail("48-bit access outside internal normal-word memory: " + hx(a));
    uint32_t b = (a >> 16) & 1;
    uint16_t* col = (uint16_t*)mem[b];
    uint32_t c = (a & 0xFFFF) * 3;
    for (int k = 0; k < 3; ++k) col[c + k] = (uint16_t)(w >> (16 * k));
    for (uint32_t ww = c / 2; ww <= (c + 2) / 2; ++ww)
        if ((b << 16) + ww < code_hi) code_written(b, ww);
}

uint32_t* Core::imem_word(uint32_t a)
{
    uint32_t off = a - 0x40000u;
    if (nw_off(off)) return &flat[off];
    return nullptr;
}

static const char* space_name(uint32_t a)
{
    if (a < 0x20000) return "IOP";
    if (a < 0x40000) return "long-word";
    if (a < 0x60000) return "normal-word";
    if (a < 0x80000) return "reserved normal-word";
    if (a < 0x100000) return "short-word";
    if (a < 0x800000) return "multiprocessor";
    return "external";
}

uint32_t Core::ld_slow(uint32_t a)
{
    if (a >= 0x800000u) {
        uint32_t* p = bus->ext_word(a);
        if (!p) fail("load from unmapped external address " + hx(a));
        return *p;
    }
    if (a < 0x20000u) return bus->iop_read(a);
    if (a - 0x80000u < 0x80000u) {
        uint32_t c = a & 0x1FFFF;
        if (c >= BLK_COLS) fail("short-word load beyond the 0.5 Mbit block: " + hx(a));
        uint32_t v = ((const uint16_t*)mem[((a - 0x80000u) >> 17) & 1])[c];
        if (mode1_eff & SSE) v = (uint32_t)(int32_t)(int16_t)v;
        return v;
    }
    // normal-word addresses past either block's 0.5 Mbit (0x44000..0x4FFFF, 0x54000..0x7FFFF):
    // the manual does not say what a read there returns. The V-Verb's chorus reaches them (a
    // modulated delay read whose offset overruns its circular buffer; SOURCE.md A7), so they
    // read 0 rather than stop the DSP.
    if ((a >= 0x44000u && a < 0x50000u) || (a >= 0x54000u && a < 0x80000u)) return 0;
    fail(std::string("load from ") + space_name(a) + " address " + hx(a) + " not modelled");
}

void Core::st_slow(uint32_t a, uint32_t v)
{
    if (a >= 0x800000u) {
        uint32_t* p = bus->ext_word(a);
        if (!p) fail("store to unmapped external address " + hx(a));
        *p = v;
        return;
    }
    if (a < 0x20000u) { bus->iop_write(a, v); return; }
    if (a - 0x80000u < 0x80000u) {
        uint32_t c = a & 0x1FFFF;
        if (c >= BLK_COLS) fail("short-word store beyond the 0.5 Mbit block: " + hx(a));
        uint32_t b = ((a - 0x80000u) >> 17) & 1;
        ((uint16_t*)mem[b])[c] = (uint16_t)v;
        if ((b << 16) + c / 2 < code_hi) code_written(b, c / 2);
        return;
    }
    fail(std::string("store to ") + space_name(a) + " address " + hx(a) + " not modelled");
}

void Core::write32(uint32_t a, uint32_t v) { st(a, v); }
uint32_t Core::read32(uint32_t a) { return ld(a); }

void Core::invalidate_words(uint32_t a, uint32_t n)
{
    uint32_t off = a - 0x40000u;
    if (off >= 0x20000u) return;
    uint32_t b = off >> 16, w0 = off & 0xFFFF;
    for (uint32_t w = w0; w < w0 + n && (b << 16) + w < code_hi; ++w) code_written(b, w);
}

// a 32-bit word of block blk that may hold decoded code was written: drop the decodes of the
// (one or two) 48-bit instructions it overlaps
void Core::code_written(uint32_t blk, uint32_t w)
{
    for (uint32_t c = 2 * w; c <= 2 * w + 1; ++c) {
        uint32_t p = c / 3;
        if (p >= PM48_PER_BLK) continue;
        uint32_t pc = 0x40000u + (blk << 16) + p;
        int idx = (int)(blk * PM48_PER_BLK + p);
        bool any = false;
        for (auto& t : tables) {
            if (t.ops[idx].h != h_lazy) { t.ops[idx].h = h_lazy; t.ops[idx].t = t_lazy; any = true; }
        }
        // an instruction already in the prefetch queue would run as fetched on the hardware;
        // this interpreter decodes at execution, so refuse instead of guessing
        for (int k = 0; k < qn; ++k)
            if (q[k] == pc) fail("write to instruction " + hx(pc) + " already in the prefetch queue");
        (void)any;
        if (jit) jit->code_written(idx);
    }
}

// ---------------------------------------------------------------- decode tables
void Core::select_table()
{
    cur_key = mode1_eff & MODE1_KEY;
    for (auto& t : tables)
        if (t.key == cur_key) { cur_ops = t.ops; return; }
    Op* ops;                                                 // + a sentinel (threaded runs look one ahead)
    if (!spare_tables.empty()) ops = spare_tables.back(), spare_tables.pop_back();
    else ops = new Op[2 * PM48_PER_BLK + 1];
    for (uint32_t k = 0; k <= 2 * PM48_PER_BLK; ++k) {
        ops[k] = Op{};
        ops[k].h = h_lazy;
        ops[k].t = t_lazy;
        ops[k].pc = 0x40000u + ((k / PM48_PER_BLK) << 16) + (k % PM48_PER_BLK);
    }
    // a threaded run never runs from the last instruction of a block into the next table entry
    ops[PM48_PER_BLK].stop = ops[2 * PM48_PER_BLK].stop = STOP_EDGE;
    tables.push_back({cur_key, ops});
    cur_ops = ops;
}

void Core::decode_into(Op& op, uint32_t pc, uint32_t key)
{
    uint64_t w = pm48(pc);
    uint8_t stop = op.stop;
    decode(op, w, pc, key);
    op.stop = stop;
    op.t = thr_of(op.h);
    ++decodes;
    uint32_t b = (pc >> 16) & 1;
    uint32_t last = (b << 16) + ((pc & 0xFFFF) * 3 + 2) / 2 + 1;
    if (last > code_hi) code_hi = last;
}

// ---------------------------------------------------------------- MODE1 (latency: PGR A-31)
void Core::apply_mode(uint32_t v)
{
    if (v & MODE1_UNMODELLED) fail("MODE1 bits " + hx(v & MODE1_UNMODELLED) + " not modelled");
    uint32_t ch = mode1_eff ^ v;
    static const struct { uint32_t bit; int lo; } SRD[4] = {{SRD1L, 0}, {SRD1H, 4}, {SRD2L, 8}, {SRD2H, 12}};
    for (auto& s : SRD) {
        if (!(ch & s.bit)) continue;
        for (int k = s.lo; k < s.lo + 4; ++k) {
            std::swap(I[k], Ia[k]); std::swap(M[k], Ma[k]);
            std::swap(L[k], La[k]); std::swap(B[k], Ba[k]);
        }
    }
    mode1_eff = v;
    if ((v & MODE1_KEY) != cur_key || !cur_ops) select_table();
}

// ---------------------------------------------------------------- universal registers
uint32_t Core::curlcntr() const { return nloops ? loops[nloops - 1].count : 0; }

uint32_t Core::tcount() const
{
    // vv21161.Sharc21161.get_ureg(TCOUNT): (TCOUNT - elapsed) mod (TPERIOD + 1) when TIMEN,
    // elapsed counted in the harness's run() chunks (see chunk_steps)
    if (!(mode2 & TIMEN)) return timer[1];
    int64_t per = (int64_t)timer[0] + 1;
    int64_t el = (int64_t)chunk_steps - (int64_t)tc_base;
    int64_t r = ((int64_t)timer[1] - el) % per;
    if (r < 0) r += per;
    return (uint32_t)r;
}

uint32_t Core::get_ureg(int u)
{
    int g = u >> 4, r = u & 15;
    switch (g) {
    case 0: return X.R[r];
    case 5: return Y.R[r];
    case 1: return I[r];
    case 2: return M[r];
    case 3: return L[r];
    case 4: return B[r];
    default: break;
    }
    switch (u) {
    case 0x63: return cur_pc;
    case 0x64: return pcsp ? pcstack[pcsp - 1] : 0;
    case 0x65: return (uint32_t)pcsp;
    case 0x67: return curlcntr();
    case 0x68: return lcntr;
    case 0x6E: return timer[0];
    case 0x6F: return tcount();
    case 0x70: return ustat[1];
    case 0x71: return ustat[2];
    case 0x72: return mode1;
    case 0x73: return mmask;
    case 0x74: return mode2;
    case 0x75: return flags;
    case 0x76: return X.astat;
    case 0x77: return Y.astat;
    case 0x78: return X.stky;
    case 0x79: return Y.stky;
    case 0x7A: return irptl;
    case 0x7B: return imask;
    case 0x7C: return imaskp;
    case 0x7D: return lrptl;
    case 0x7E: return ustat[3];
    case 0x7F: return ustat[4];
    default: fail("read of universal register " + hx(u) + " not modelled");
    }
}

void Core::set_ureg(int u, uint32_t v)
{
    int g = u >> 4, r = u & 15;
    switch (g) {
    case 0: X.R[r] = v; return;
    case 5: Y.R[r] = v; return;
    case 1: I[r] = v; return;
    case 2: M[r] = v; return;
    case 3: L[r] = v; return;
    case 4: B[r] = v; I[r] = v; return;          // writing B also loads I
    default: break;
    }
    switch (u) {
    case 0x64:
        if (!pcsp) fail("PCSTK write with empty PC stack");
        pcstack[pcsp - 1] = v & 0xFFFFFF; return;
    case 0x67:
        if (!nloops) fail("CURLCNTR write with no counter loop");
        loops[nloops - 1].count = v; return;
    case 0x68: lcntr = v; return;
    case 0x6E: tc_base = chunk_steps; timer[0] = v; return;
    case 0x6F: tc_base = chunk_steps; timer[1] = v; return;
    case 0x70: ustat[1] = v; return;
    case 0x71: ustat[2] = v; return;
    case 0x72: write_mode1(v); return;
    case 0x73: mmask = v; return;
    case 0x74: mode2 = v; return;
    case 0x75: flags = v; return;
    case 0x76: X.astat = v; return;
    case 0x77: Y.astat = v; return;
    case 0x78: X.stky = v; return;
    case 0x79: Y.stky = v; return;
    case 0x7A: irptl = v; return;
    case 0x7B: imask = v; return;
    case 0x7C: imaskp = v; return;
    case 0x7D: lrptl = v; return;
    case 0x7E: ustat[3] = v; return;
    case 0x7F: ustat[4] = v; return;
    default: fail("write of universal register " + hx(u) + " not modelled");
    }
}

void Core::push_pc(uint32_t a)
{
    if (pcsp >= 30) fail("PC stack overflow");
    pcstack[pcsp++] = a & 0xFFFFFF;
}
uint32_t Core::pop_pc()
{
    if (!pcsp) fail("PC stack underflow");
    return pcstack[--pcsp];
}

bool Core::cond_other(int c) const
{
    int b = c & 15;
    bool neg = c >= 16;
    bool t;
    if (b == 15) return curlcntr() != 1;          // NOT LCE (code 15); 31 = always, handled by cond()
    if (b >= 9 && b <= 12) t = flags & (1u << (2 * (b - 9)));
    else t = !(mode1 & (3u << 17));               // 14: BM
    return neg ? !t : t;
}

// ---------------------------------------------------------------- interrupts
bool Core::can_take_spi() const
{
    return (mode1 & IRPTEN) && (imask & (1u << LPISUMI)) && (lrptl & SPIRI_MSK) && !imaskp &&
           !(lrptl & 0x0F000000u) && db_window == 0 && nloops == 0;
}

void Core::take_spi_interrupt()
{
    uint32_t ret = qn ? q[0] : fetch_pc;
    push_pc(ret);
    lrptl &= ~SPIRI_LAT;
    lrptl |= SPIRI_PTR;
    imaskp |= 1u << LPISUMI;
    qn = 0;
    fetch_pc = IVT_BASE + 0x40;
    redirect = true;
}

// ---------------------------------------------------------------- sequencer
void Core::loop_end_fetched()
{
    Loop& lp = loops[nloops - 1];
    if (lp.count == 1) {
        --nloops;
        pop_pc();
        fetch_pc = (lp.end + 1) & 0xFFFFFF;
    } else {
        --lp.count;
        fetch_pc = pcstack[pcsp - 1] & 0xFFFFFF;
        redirect = true;
    }
}

void Core::fetch()
{
    uint32_t a = fetch_pc;
    q[qn] = a;
    qseg[qn] = redirect;
    redirect = false;
    ++qn;
    if (nloops && a == loops[nloops - 1].end) loop_end_fetched();
    else fetch_pc = (a + 1) & 0xFFFFFF;
}

uint32_t Core::next_pc()
{
    while (qn < 2) fetch();
    return q[0];
}

void Core::set_pc(uint32_t pc)
{
    qn = 0;
    fetch_pc = pc;
    redirect = true;
}

// the host's rounding mode for the host-float fast path (sharc_arith.hpp), held while the
// interpreter runs and restored for the caller
namespace {
struct FpRound {
#ifndef SH_SOFT_FLOAT
    int old;
    FpRound() : old(std::fegetround()) { if (old != FE_TOWARDZERO) std::fesetround(FE_TOWARDZERO); }
    ~FpRound() { if (old != FE_TOWARDZERO) std::fesetround(old); }
#endif
};
}

bool Core::run(uint64_t n, bool skip_first)
{
    FpRound fp;
    return run_(n, skip_first);
}

bool Core::run_(uint64_t n, bool skip_first)
{
    for (uint64_t done = 0; done < n; ++done) {
        while (qn < 2) fetch();
        uint32_t pc = q[0];
        if (pc == stop_at && db_window == 0 && !(skip_first && done == 0)) return true;
        // Straight-line fast path.  When the queue holds [pc, pc+1] with the next fetch at pc+2
        // (no redirect pending, no delayed-branch window, no MODE1 change pending), executing pc
        // and fetching pc+2 leaves the queue as [pc+1, pc+2] -- unless pc+2 is the end of the
        // innermost loop (the loop decision is taken at that fetch), or the instruction branches
        // / starts a loop / writes MODE1.  The fast path runs instructions while none of that
        // happens and leaves the exact queue state behind; everything else takes the path below.
#ifndef SH_NO_FASTPATH
        // Fast path: the code below, with the prefetch queue, the fetch address and the redirect
        // flag held in locals, for as long as no delayed branch, DO, MODE1 write, tracing, stop
        // point or step limit needs the general code.  Each step does what the general code does,
        // in the same order: shift the queue (marking a segment start), run the instruction,
        // then fetch one word -- taking the loop decision when the fetched address is the
        // innermost loop end (as fetch / loop_end_fetched) -- or, after a plain jump, refill the
        // queue from the target with two fetches (as the jump case plus the refill at the top of
        // the loop).  On leaving, the members hold exactly the state the general code would have.
        if (db_window == 0 && mpend_n == 0 && !tracing && !(skip_first && done == 0) && op_index(pc) >= 0) {
            uint32_t q1 = q[1], fpc = fetch_pc;
            bool segp = qseg[0], s1 = qseg[1], rdr = redirect;
            const uint64_t s0 = steps, lim = steps + (n - done);
            const Op* op = &cur_ops[op_index(pc)];
            br_kind = 0;
            qn = 1;
            // one fetch, as fetch(): -> address, segment flag
            auto fetch1 = [&](uint32_t& a, bool& sa) {
                a = fpc; sa = rdr; rdr = false;
                if (nloops && a == loops[nloops - 1].end) {
                    Loop& lp = loops[nloops - 1];
                    if (lp.count == 1) { --nloops; pop_pc(); fpc = (lp.end + 1) & 0xFFFFFF; }
                    else { --lp.count; fpc = pcstack[pcsp - 1] & 0xFFFFFF; rdr = true; }
                } else fpc = (a + 1) & 0xFFFFFF;
            };
#ifndef SH_NO_THREAD
            // Threaded straight-line runs (thr in sharc_decode.cpp) from the canonical state --
            // queue [pc, pc+1], next fetch pc+2, no segment start -- return before stop_at and
            // before the innermost loop's end - 2 (whose fetch takes the loop decision), marked in
            // the decode table while this loop runs (armed lazily, cleared on every exit).
            Op* a_sa = nullptr; Op* a_e2 = nullptr;
            auto arm = [&](Op*& slot, uint32_t at, uint8_t bit) {
                int k = op_index(at);
                Op* want = k >= 0 ? &cur_ops[k] : nullptr;
                if (want == slot) return;
                if (slot) slot->stop &= (uint8_t)~bit;
                if (want) want->stop |= bit;
                slot = want;
            };
            auto disarm = [&]() {
                if (a_sa) a_sa->stop &= (uint8_t)~STOP_AT;
                if (a_e2) a_e2->stop &= (uint8_t)~STOP_LOOP;
            };
#endif
            for (;;) {
                if (segp) { seg_pc = pc; seg_steps = steps; }
#ifdef SH_JIT
                // translated code from the canonical state (sharc_jit.cpp); it leaves the members
                // holding the exact sequencer state (JIT_STATE), or the state after an instruction
                // that branched / wrote MODE1 / set t_exit, before its fetch (JIT_POST)
                if (jit && jit_run && !segp && q1 == pc + 1 && fpc == pc + 2 && !rdr) {
                    int r = jit->run(pc, lim);
                    if (r != JIT_NONE) {
#ifndef SH_NO_THREAD
                        disarm();
#endif
                        done += steps - s0;
                        if (jit_exc) { std::exception_ptr e = jit_exc; jit_exc = nullptr; std::rethrow_exception(e); }
                        if (r == JIT_POST) { pc = cur_pc; goto post; }
                        goto jit_state;
                    }
                }
#endif
#ifndef SH_NO_THREAD
                bool thr_ok = !segp && q1 == pc + 1 && fpc == pc + 2 && !rdr;
                if (thr_ok) {
                    arm(a_sa, stop_at, STOP_AT);
                    arm(a_e2, nloops ? loops[nloops - 1].end - 2 : 0xFFFFFFFFu, STOP_LOOP);
                    thr_ok = !op->stop;
                }
                if (thr_ok) {
                    t_lim = lim; t_exit = 0;
                    op->t(*this, op);
                    op = t_last; pc = op->pc; q1 = pc + 1; fpc = pc + 2;
                } else
#endif
                {
                    cur_pc = pc;
                    q[0] = q1;                              // the queue as the instruction sees it (code_written)
                    op->h(*this, *op);
                    ++steps;
                }
                uint64_t s = steps;
                uint32_t npc; bool nseg;
                if (SH_UNLIKELY(br_kind | mpend_n)) {
                    if (br_kind == 1 && !mpend_n) {         // plain jump: empty queue, refill from the target
                        br_kind = 0;
                        fpc = br_tgt; rdr = true;
                        fetch1(npc, nseg);
                        fetch1(q1, s1);
                    } else {
                        q[0] = q1; qseg[0] = s1; fetch_pc = fpc; redirect = rdr;
                        done += s - s0;
#ifndef SH_NO_THREAD
                        disarm();
#endif
                        goto post;
                    }
                } else {
                    npc = q1; nseg = s1;
                    fetch1(q1, s1);
                }
                if (npc == pc + 1 && (npc & 0xFFFF) < PM48_PER_BLK) ++op;
                else {
                    int ni = op_index(npc);
                    if (ni < 0) { pc = npc; segp = nseg; break; }
                    op = &cur_ops[ni];
                }
                pc = npc; segp = nseg;
                if (pc == stop_at || s == lim) break;
            }
#ifndef SH_NO_THREAD
            disarm();
#endif
            q[0] = pc; q[1] = q1; qseg[0] = segp; qseg[1] = s1; qn = 2; fetch_pc = fpc; redirect = rdr;
            done += steps - s0;
            --done;                                         // the for loop's ++done
            continue;
#ifdef SH_JIT
        jit_state:
            --done;
            continue;
#endif
        post:
            switch (br_kind) {
            case 0: fetch(); break;
            case 1: qn = 0; fetch_pc = br_tgt; redirect = true; break;
            case 2: fetch(); fetch_pc = br_tgt; redirect = true; db_window = 2; break;
            default: qn = 0; fetch_pc = (pc + 1) & 0xFFFFFF; break;
            }
            --done;
            continue;
        }
#endif
        bool seg = qseg[0];
        q[0] = q[1]; qseg[0] = qseg[1]; qn = 1;
        cur_pc = pc;
        if (seg) { seg_pc = pc; seg_steps = steps; }
        if (mpend_n && --mpend_n == 0) apply_mode(mpend_val);
        br_kind = 0;
        int idx = op_index(pc);
        if (idx < 0) fail("instruction fetch outside internal normal-word memory");
        const Op& op = cur_ops[idx];
        op.h(*this, op);
        ++steps;
        if (tracing) trace(*this, pc);
        if (db_window) --db_window;
        switch (br_kind) {
        case 0: fetch(); break;
        case 1: qn = 0; fetch_pc = br_tgt; redirect = true; break;
        case 2:
            if (db_window) fail("branch inside a delayed-branch window");
            fetch();
            fetch_pc = br_tgt; redirect = true; db_window = 2;
            break;
        default: qn = 0; fetch_pc = (pc + 1) & 0xFFFFFF; break;   // DO: refetch
        }
    }
    return false;
}

} // namespace sh
