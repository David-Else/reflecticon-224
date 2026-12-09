// TMS32010 instruction interpreter for the Korg DVP-1 harness.
//
// Written for this project from the TI "TMS32010 User's Guide" (1985, bitsavers copy in
// korg-dvp1/docs/ti-tms32010/TMS32010_Users_Guide_1985.pdf), section 2 (architecture) and 3.4.3
// (instruction descriptions); the 1987 "First-Generation TMS320 User's Guide" is used only where
// the 1985 text is unclear (SUBC: "affects OV but not affected by OVM"). It is not derived from
// MAME's tms32010.cpp. Each instruction's case in tms32010.cpp names the guide page it follows.
//
// Scope: the TMS32010 core. The memory map is the bus's job: prog_read() decides where each word
// comes from, so the board model in dvp1.cpp gives the M10 its microcomputer mode (words 000-5FF
// from the mask ROM while MC/MP is high) and microprocessor mode (all 4K words external). The M10's
// mask ROM is undumped; dvp1.cpp runs a reconstructed loader in it (build_mask_rom, [H-BOOT]).
#pragma once
#include <cstdint>
#include <cstdio>

struct Tms32010Bus
{
    virtual ~Tms32010Bus() = default;
    virtual uint16_t prog_read(uint16_t addr) = 0;              // 12-bit address
    virtual void prog_write(uint16_t addr, uint16_t data) = 0;  // TBLW
    virtual uint16_t port_in(int pa) = 0;                       // IN  (PA0-PA7)
    virtual void port_out(int pa, uint16_t data) = 0;           // OUT (PA0-PA7)
    virtual int bio_pin() = 0;                                  // level of the BIO pin, 0 = low
};

class Tms32010
{
public:
    explicit Tms32010(Tms32010Bus *bus) : m_bus(bus) {}

    // Guide 2.11: RS clears the PC, sets INTM (interrupts disabled) and clears the interrupt
    // flag; OVM is left unchanged. Other registers are not specified there and are left as they are.
    void reset();
    // Guide 2.10: a negative-going edge on INT is latched into the interrupt flag.
    void int_edge() { if (m_int_flag) lost_ints++; m_int_flag = true; }
    // Executes one instruction (or takes the interrupt) and returns the machine cycles used.
    int step();

    // State (public for the harness and the tests).
    uint32_t acc = 0;        // 32-bit accumulator
    uint32_t p = 0;          // 32-bit product register
    uint16_t t = 0;          // T register
    uint16_t ar[2] = {0, 0}; // auxiliary registers
    uint16_t pc = 0;         // 12-bit program counter
    uint16_t stack[4] = {0, 0, 0, 0}; // stack[0] = top of stack (12 bits each)
    bool ov = false, ovm = false, intm = true;
    int arp = 0, dp = 0;
    uint16_t ram[256] = {};  // 144 words exist (0x00-0x8F); see dm_addr()

    uint64_t cycles = 0;     // machine cycles since construction
    uint64_t lost_ints = 0;  // edges that arrived while the previous one was still latched (harness statistic)
    uint64_t intm_cycles = 0; // cycles executed with INTM = 1 (harness statistic)
    uint64_t bad_ram = 0;    // accesses to data addresses >= 0x90 (nonexistent RAM)
    uint64_t bad_ops = 0;    // undefined opcodes executed
    uint16_t last_bad_op = 0, last_bad_pc = 0;

private:
    Tms32010Bus *m_bus;
    bool m_int_flag = false;
    bool m_inhibit = false;  // guide 2.10: no interrupt after MPY/MPYK or EINT until the next instruction ran

    void push(uint16_t v);
    uint16_t pop();
    uint16_t dm_addr(uint16_t op);        // effective data address of a memory-reference opcode
    void post_modify(uint16_t op, bool skip_ar_change = false);
    uint16_t rd(uint16_t a);
    void wr(uint16_t a, uint16_t v);
    void alu_add(int64_t operand, bool saturate = true); // ACC + operand with OV/OVM (guide 2.2.1.1)
    uint16_t fetch() { uint16_t w = m_bus->prog_read(pc); pc = (pc + 1) & 0xFFF; return w; }
};
