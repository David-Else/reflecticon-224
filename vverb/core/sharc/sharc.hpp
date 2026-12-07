// sharc.hpp -- ADSP-21161 SHARC interpreter core.
//
// A generic instruction-set interpreter: nothing in it refers to a particular program.  The
// program is whatever 48-bit words are in internal memory when they are executed; each word is
// decoded on first execution into an Op (a handler plus decoded fields) and cached per MODE1
// configuration (see Core::Table).  Writes to memory that holds decoded code drop the cached
// decode.
//
// Execution model (the reference is the Python core emu/vendor/sharc_emulate_app.py, which the
// oracle model/engine is bit-exact against):
//   * a two-deep prefetch queue; a counter loop's termination is decided when its last
//     instruction is fetched; delayed branches fetch one more slot and run two slots;
//   * a MODE1 write takes effect from the second instruction after it (PGR A-31);
//   * PEYEN (SIMD), BDCST1/BDCST9 broadcast loads, SRD secondary DAG registers;
//   * 32-bit floating point with RND32 = 1, TRUNC = 1 (other float modes stop with an error);
//     the 8-bit register extensions are not modelled, and every way they could become visible
//     (PX transfers, 40-bit data memory, RND32 = 0 float ops) stops with an error;
//   * interrupts: dispatched when raised and enabled, vectored through the IVT at 0x40000.
//
// Memory: the two internal blocks (0.5 Mbit each, normal-word 0x40000.. / 0x50000.., 48-bit
// words three 16-bit columns each), short-word space; IOP registers and external memory go to
// a Bus supplied by the board model.
#pragma once
#include "sharc_arith.hpp"
#include <cstdint>
#include <exception>
#include <functional>
#include <string>
#include <vector>

namespace sh {

constexpr uint32_t BLK_WORDS = 0x4000;       // 32-bit words per block (0x8000 16-bit columns)
constexpr uint32_t BLK_COLS = 0x8000;
constexpr uint32_t PM48_PER_BLK = BLK_COLS / 3;   // 0x2AAA
constexpr uint32_t IVT_BASE = 0x40000;

// MODE1 bits (PGR A-1)
constexpr uint32_t BR8 = 1u << 0, BR0 = 1u << 1, SRCU = 1u << 2, SRD1H = 1u << 3, SRD1L = 1u << 4,
                   SRD2H = 1u << 5, SRD2L = 1u << 6, SRRFH = 1u << 7, SRRFL = 1u << 10,
                   NESTM = 1u << 11, IRPTEN = 1u << 12, ALUSAT = 1u << 13, SSE = 1u << 14,
                   TRUNC = 1u << 15, RND32 = 1u << 16, PEYEN = 1u << 21, BDCST9 = 1u << 22,
                   BDCST1 = 1u << 23, CBUFEN = 1u << 24;
constexpr uint32_t MODE1_UNMODELLED = BR8 | BR0 | SRCU | SRRFH | SRRFL;
// the MODE1 bits a decoded instruction depends on: one decode table per combination
constexpr uint32_t MODE1_KEY = PEYEN | BDCST1 | BDCST9 | ALUSAT | SSE | TRUNC | RND32 | CBUFEN;

// IRPTL / LIRPTL (HRM Table A-9/A-10)
constexpr int LPISUMI = 14;
constexpr uint32_t SPIRI_LAT = 1u << 2, SPIRI_MSK = 1u << 18, SPIRI_PTR = 1u << 26;
constexpr uint32_t TIMEN = 1u << 5;          // MODE2

// The board: everything outside the core's internal memory.
struct Bus {
    virtual ~Bus() = default;
    virtual uint32_t iop_read(uint32_t a) = 0;              // a < 0x20000
    virtual void iop_write(uint32_t a, uint32_t v) = 0;
    virtual uint32_t* ext_word(uint32_t a) = 0;             // a >= 0x800000; nullptr = unmapped
};

class Core;
class Jit;
struct Op;
typedef void (*Handler)(Core&, const Op&);
typedef void (*CompFn)(Core&, PE&, const Op&);
typedef void (*Thr)(Core&, const Op*);       // threaded form of a handler (see Core::run_)

// One decoded instruction.  The field meaning depends on the handler (see sharc_decode.cpp).
struct Op {
    Handler h;
    Handler inner;          // wrapped handler (broadcast loads, errors) or nullptr
    CompFn comp;            // compute field, or nullptr
    uint16_t bmask;         // BDCST1/9: data registers copied X -> Y after the instruction
    uint8_t stop;           // threaded runs return before this instruction (STOP_*; armed by run_)
    uint32_t imm;           // data32 / address / immediate
    uint8_t cond;           // condition code (31 = always)
    uint8_t i, m, i2, m2;   // DAG register indices
    uint8_t ra, rb;         // register / ureg codes
    uint8_t x8;             // per-handler extra bits
    // compute fields
    uint8_t cop, crn, crx, cry;
    uint8_t crm, cra, cxm, cym, cxa, cya, crs, caux;
    uint32_t pc;
    Thr t;                  // threaded handler: runs h, then the next instruction's t
};

constexpr uint8_t STOP_EDGE = 1, STOP_AT = 2, STOP_LOOP = 4;
struct Loop { uint32_t end, top, count; };

class Core {
public:
    Core();
    ~Core();
    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;
    void reset();                                            // power-on state, memory zeroed
    Bus* bus = nullptr;

    // ---------------------------------------------------------------- architectural state
    alignas(16) uint32_t RR[32] = {};                        // R0 S0 R1 S1 ... (see PE)
    PE X, Y;                                                 // X.R -> RR, Y.R -> RR + 1
    uint32_t I[16] = {}, M[16] = {}, L[16] = {}, B[16] = {};
    uint32_t Ia[16] = {}, Ma[16] = {}, La[16] = {}, Ba[16] = {};   // secondary DAG registers
    uint32_t mode1 = 0, mode1_eff = 0;
    uint32_t mpend_val = 0; int mpend_n = 0;                 // pending MODE1 (0 = none)
    uint32_t ustat[5] = {};
    uint32_t mode2 = 0, mmask = 0, flags = 0, irptl = 0, imask = 0, imaskp = 0, lrptl = 0;
    uint32_t timer[2] = {};                                  // TPERIOD, TCOUNT
    uint64_t tc_base = 0;
    uint32_t lcntr = 0;
    uint32_t pcstack[30]; int pcsp = 0;
    Loop loops[6]; int nloops = 0;
    uint32_t ststack[16][3]; int stsp = 0;
    uint32_t sysctl_imdw = 0;                                // SYSCON IMDW bits as last written

    // internal memory: per block 0x4000 32-bit words = 0x8000 16-bit columns (little-endian).
    // One allocation, laid out as the normal-word address space from 0x40000: block 0 at word
    // offset 0, block 1 at 0x10000 (the words between are never addressed), so a normal-word
    // address maps to flat[a - 0x40000] after one range test.
    static constexpr uint32_t FLAT_WORDS = 0x10000 + BLK_WORDS;
    uint32_t* flat;
    uint32_t* mem[2];                                        // flat, flat + 0x10000

    // ---------------------------------------------------------------- sequencer state
    uint32_t q[2]; uint8_t qseg[2]; int qn = 0;              // prefetch queue (pcs)
    uint32_t fetch_pc = 0;
    bool redirect = false;                                   // next fetch starts a segment
    int db_window = 0;
    uint64_t steps = 0;                                      // instructions executed
    uint32_t cur_pc = 0;
    uint32_t seg_pc = 0; uint64_t seg_steps = 0;             // start of the current straight-line run

    // TCOUNT is read as the oracle's harness computes it: the instruction count at the start
    // of the host's current run() chunk, which the board sets (chunk_steps).  See the notes.
    uint64_t chunk_steps = 0;

    // ---------------------------------------------------------------- running
    // Execute until the next instruction to run is at stop_at (outside a delayed-branch
    // window), or n instructions have run.  skip_first: do not stop before the first one.
    // -> true if stopped at stop_at.  (stop_at is a member so the board can move it mid-run.)
    uint32_t stop_at = 0xFFFFFFFFu;
    bool run(uint64_t n, bool skip_first = false);
    // pc of the next instruction to execute
    uint32_t next_pc();
    void set_pc(uint32_t pc);                                // empty queue, fetch from pc

    // interrupts (only those the board raises; see the notes)
    bool can_take_spi() const;
    void take_spi_interrupt();

    // memory access for the board / host (no side effects on decoding beyond invalidation)
    uint32_t* imem_word(uint32_t a);                         // NW 32-bit internal word or nullptr
    uint64_t pm48(uint32_t a);
    void set_pm48(uint32_t a, uint64_t w);
    void write32(uint32_t a, uint32_t v);                    // internal NW / external
    uint32_t read32(uint32_t a);
    void invalidate_words(uint32_t a, uint32_t n);           // NW 32-bit word range written by DMA

    // load-time translator (sharc_jit.cpp); nullptr when built without it or switched off
    Jit* jit = nullptr;
    void use_jit(bool on);                                   // on: a translator if the build has one
    bool jit_compile = true;                                 // false: run regions already translated, compile none
    bool jit_run = true;                                     // false: interpret everything (the translator stays)
    std::exception_ptr jit_exc;                              // an exception raised inside translated code

    // statistics / diagnostics
    std::function<void(Core&, uint32_t)> trace;             // called before each instruction
    bool tracing = false;
    uint64_t decodes = 0;

    // ---------------------------------------------------------------- used by the handlers
    // threaded straight-line runs (run_): return after the instruction that reaches t_lim
    // steps, branches, writes MODE1 or sets t_exit, or before an instruction marked stop
    uint64_t t_lim = 0;
    uint8_t t_exit = 0;
    const Op* t_last = nullptr;
    uint8_t br_kind = 0;      // 0 none, 1 jump, 2 delayed jump, 3 refetch (DO)
    uint32_t br_tgt = 0;
    void apply_mode(uint32_t v);
    void write_mode1(uint32_t v) { mode1 = v; mpend_val = v; mpend_n = 2; }
    uint32_t get_ureg(int u);
    void set_ureg(int u, uint32_t v);
    uint32_t tcount() const;
    void push_pc(uint32_t a);
    uint32_t pop_pc();
    uint32_t curlcntr() const;
    [[noreturn]] void fail(const std::string& what) const;

    // internal normal-word address: off = a - 0x40000 < FLAT_WORDS and inside a block
    static bool nw_off(uint32_t off) { return off < FLAT_WORDS && !(off & 0xC000u); }
    uint32_t ld(uint32_t a)
    {
        uint32_t off = a - 0x40000u;
        if (SH_LIKELY(nw_off(off))) return flat[off];
        return ld_slow(a);
    }
    void st(uint32_t a, uint32_t v)
    {
        uint32_t off = a - 0x40000u;
        if (SH_LIKELY(nw_off(off))) {
            flat[off] = v;
            if (SH_UNLIKELY(off < code_hi)) code_written(off >> 16, off & 0xFFFFu);
            return;
        }
        st_slow(a, v);
    }
    uint32_t ld_slow(uint32_t a);
    void st_slow(uint32_t a, uint32_t v);

    // DAG post-modify (CBUFEN per mode) / MODIFY (always circular)
    void dag_mod(int i, uint32_t m, bool cbuf)
    {
        uint64_t v = (uint32_t)(I[i] + m);
        uint64_t Lv = L[i];
        if (Lv && cbuf) {
            uint64_t Bv = B[i];
            if (v >= Bv + Lv) v -= Lv;
            else if (v < Bv) v += Lv;
        }
        I[i] = (uint32_t)v;
    }
    bool cond(const PE& p, int c) const
    {
        if (c == 31) return true;
        int b = c & 15;
        if (b <= 8 || b == 13) return cond_astat(p.astat, c);
        return cond_other(c);
    }
    bool cond_other(int c) const;

    // decode tables: one per MODE1_KEY combination
    struct Table { uint32_t key; Op* ops; };
    std::vector<Table> tables;
    // decode tables made ahead (reserve_tables, on the control thread): a MODE1 combination first
    // met while audio runs takes one of these rather than allocating there
    std::vector<Op*> spare_tables;
    void reserve_tables(size_t n);
    Op* cur_ops = nullptr;
    uint32_t cur_key = 0;
    uint32_t code_hi = 0;                                    // flat word offset below which code may be decoded
    void code_written(uint32_t blk, uint32_t w);
    void select_table();
    static int op_index(uint32_t pc);                        // -1 if not in internal PM48 space
    void decode_into(Op& op, uint32_t pc, uint32_t key);

private:
    bool run_(uint64_t n, bool skip_first);
    void fetch();
    void loop_end_fetched();
};

// the handler of a table entry not decoded yet (sharc_core.cpp)
void h_lazy(Core& c, const Op& o);
void t_lazy(Core& c, const Op* o);
Thr thr_of(Handler h);                                   // threaded form of a handler (sharc_decode.cpp)

// decoder (sharc_decode.cpp)
void decode(Op& op, uint64_t w, uint32_t pc, uint32_t key);
bool op_is_do(const Op& o);                      // DO addr UNTIL LCE
bool op_is_err(const Op& o);                     // stops with an error when executed

// The form of a specialised handler (sharc_decode.cpp t1/t2/t3d/t4), for the JIT: instruction
// type (1, 2, 3 with a data register, 4), compute kind, SIMD, conditional, transfer directions
// (type 1: d = DM write, p = PM write; types 3/4: d = write).
constexpr uint8_t K_NONE = 1, K_GEN = 2, K_MF = 3, K_MFS = 4, K_FADD = 5, K_FSUB = 6, K_FMUL = 7;
struct Shape { uint8_t type = 0, kind = 0; bool simd = false, cond = false, d = false, p = false; };
bool op_shape(const Op& o, Shape& s);           // false: not a specialised handler
// slow paths for translated code; exceptions are held in jit_exc (with t_exit set)
struct JitHelpers {
    uint64_t (*ld_pair)(Core*, uint32_t);
    void (*st_pair)(Core*, uint32_t, uint64_t);
    void (*compute2[8])(Core*, const Op*);       // both PEs through the scalar path, by kind
    void (*compute1[8])(Core*, const Op*);       // PE X only
    uint32_t (*ld)(Core*, uint32_t);
    void (*st)(Core*, uint32_t, uint32_t);
    void (*comp)(Core*, PE*, const Op*);         // o->comp on one PE
};
// handlers simple enough for the JIT to emit (op_simple)
constexpr int SIMPLE_NOP = 1, SIMPLE_MODIFY = 2, SIMPLE_DREG_IMM = 3, SIMPLE_T5 = 4, SIMPLE_T5_SIMD = 5;
int op_simple(const Op& o);                     // 0: none of them
bool comp_is_alu_fixed(const Op& o);
CompFn comp_special(const Op& o);               // o.comp specialised on its opcode (or o.comp); never throws
uint8_t comp_kind(const Op& o);                 // the compute's kind, as the specialised handlers pick it
const JitHelpers& jit_helpers();
std::string disasm(uint64_t w, uint32_t pc);     // short description for errors

} // namespace sh
