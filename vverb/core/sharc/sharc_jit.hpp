// sharc_jit.hpp -- load-time translation of the SHARC program into AArch64 code (see sharc_jit.cpp).
//
// The JIT is an accelerator of Core::run_, not a second model: it compiles a region of the
// program reached from a given sequencer state, runs it, and leaves the core in exactly the state
// the interpreter would have reached at the same instruction.  Anything it does not translate it
// leaves to the interpreter.  Build with SH_NO_JIT (or on a host other than AArch64) to leave it out.
#pragma once
#include <cstdint>

#if defined(__aarch64__) && !defined(SH_NO_JIT)
#define SH_JIT 1
#endif

namespace sh {

class Core;

// Jit::run results
constexpr int JIT_NONE = 0;     // nothing executed: no region for this state (the caller goes on as before)
constexpr int JIT_STATE = 1;    // the members hold the sequencer state between two instructions (qn may be < 2)
constexpr int JIT_POST = 2;     // the members hold the state just after executing cur_pc, before its
                                // fetch: q[0] (qn = 1), fetch_pc, redirect, and br_kind as the handler left it

class Jit {
public:
    explicit Jit(Core& c);
    ~Jit();
    Jit(const Jit&) = delete;
    Jit& operator=(const Jit&) = delete;

    // From the canonical state at pc: queue [pc, pc+1], next fetch pc+2, no segment start pending,
    // no redirect, no delayed-branch window, no MODE1 change pending.  Runs at most lim - steps
    // instructions and never executes an instruction at stop_at.
    int run(uint32_t pc, uint64_t lim);

    void code_written(int idx);     // a decoded instruction (op index) was invalidated
    void flush();                   // drop every region (decode tables freed / reset)
    bool refused() const;           // the host refused executable memory: everything is interpreted

    // statistics
    uint64_t compiled = 0, entries = 0, insns = 0, code_bytes = 0;

    struct Impl;
private:
    Impl* p;
};

} // namespace sh
