// Sony DRE-2000 (v.02 firmware): the emulator core as C++, with no global state (several instances
// per process). Ported from the reverb-80 project's Python tools (core/SOURCE.md):
//
//   dre2000::Firmware  the real Z80 control firmware (six 2716 EPROMs, supplied by the user) on
//                      floooh's z80.h, with the I/O the unit's INT board gives it: the DSP's microcode
//                      loader (ports 00-05, 0B, 0C), its register file (0F, 12, 10), the serial link
//                      to the remote (1E, 1F) and the run/load flag (08). Port of tools/sony/dre_emu.py.
//   dre2000::Dsp       the DSP datapath (Am2901 ALU, 16 x 16-bit multiplier, delay memory with
//                      pointer/limit registers), running the real microcode word by word once per
//                      sample. Port of tools/sony/dre_dp.py (class DP, its compiled semantics): the
//                      same operations in the same order on doubles, so it gives the same numbers.
//   dre2000::Engine    the two together as a streaming effect: the firmware on the control thread,
//                      the datapath on the audio thread, the firmware's register writes handed over
//                      one per sample frame as the DSP's own commit slot takes them.
//
// Header-only, except that exactly one translation unit must define DRE2000_IMPLEMENTATION before
// including this header (it compiles floooh's z80.h implementation there, zlib licence).
//
// What is not known and therefore not modelled (the reverb-80 notes, 2026-12-08): which product bits
// the multiplier hands on (truncation/rounding), which 16 of the datapath's bits the DAC takes and
// whether it clips, and the analog LOW CUT / HIGH CUT filters. The arithmetic is exact (doubles in
// units of the datapath's least significant bit), as in the Python model that was compared with a
// real DRE-2000A.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#ifdef DRE2000_IMPLEMENTATION
#define CHIPS_IMPL
#endif
#include "../../shared/chips/z80/z80.h"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/rate_bridge.hpp"

namespace dre2000 {

// The design sample rate: the AD-DA board's 8.056 MHz crystal / 256 (reverb-80 notes 2026-12-08
// 0235, divider confirmed by a real unit's delays in the 0340 / 0345 notes).
constexpr double kFs = 31468.75;
constexpr long kFsTimes8 = 251750;   // kFs in eighths of a hertz, for the rate bridge

// The v.02 EPROMs in address order (reverb-80 tools/sony/dre_load.py, CONFIRMED by the loader).
enum Chip { E12, E11, E09, E08, E06, E05, NumChips };
constexpr uint16_t kChipAddr[NumChips] = {0x0000, 0x0800, 0x1000, 0x1800, 0x2000, 0x2800};
constexpr size_t kChipSize = 2048;

using UWord = std::array<uint8_t, 6>;   // one 48-bit microcode word as the loader writes it (ports 00-05)

// ---- The DSP datapath ----------------------------------------------------------------------------
// Field layout of a microcode word (bit n = (b[n/8] >> (n%8)) & 1; dre_dp.py's docstring):
//   0-8 Am2901 I8..I0   9-12 A   13-16 B   17 Cn   18-20 D-bus source   21-23 Y-bus strobe
//   24 multiplicand from memory   25 multiplier clock   26 memory cycle   29-31 register-file word
//   loaded into AR / BL / TL / CR   32-33 Z80 commit slot   34-41 register-file address   42-47 sequencer
class Dsp {
public:
    struct Op {
        uint8_t src, fun, dst, a, b, cn, dsrc, ydst, xsel, mclk, mcyc, pcls, lo2, reg, hi;
    };
    static int bit(const UWord& w, int n) { return (w[size_t(n / 8)] >> (n % 8)) & 1; }
    static int field(const UWord& w, int lo, int hi) {
        int v = 0;
        for (int i = 0; i <= hi - lo; i++) v |= bit(w, lo + i) << i;
        return v;
    }
    static Op decode(const UWord& w) {
        Op o;
        int I = field(w, 0, 8);
        o.src = uint8_t(I & 7), o.fun = uint8_t((I >> 3) & 7), o.dst = uint8_t((I >> 6) & 7);
        o.a = uint8_t(field(w, 9, 12)), o.b = uint8_t(field(w, 13, 16)), o.cn = uint8_t(bit(w, 17));
        o.dsrc = uint8_t(field(w, 18, 20)), o.ydst = uint8_t(field(w, 21, 23));
        o.xsel = uint8_t(bit(w, 24)), o.mclk = uint8_t(bit(w, 25)), o.mcyc = uint8_t(bit(w, 26));
        o.pcls = uint8_t(field(w, 29, 31)), o.lo2 = uint8_t(field(w, 32, 33));
        o.reg = uint8_t(field(w, 34, 41)), o.hi = uint8_t(field(w, 42, 47));
        return o;
    }

    // A program (one microcode bank). The frame is the words after the Z80 commit slot up to the
    // unconditional jump back, as in dre_dp.py; false (and *err) if the bank breaks an assumption
    // the model makes. Control thread (allocates).
    bool load(const std::vector<UWord>& words, std::string* err) {
        ops_.clear();
        for (auto& w : words) ops_.push_back(decode(w));
        int commit = -1;
        for (size_t j = 0; j < ops_.size(); j++)
            if (ops_[j].lo2 == 3 && !ops_[j].hi) {
                commit = int(j);
                break;
            }
        if (commit < 0) return fail(err, "no commit slot");
        f0_ = commit + 1;
        f1_ = -1;
        for (size_t j = size_t(f0_); j < ops_.size(); j++)
            if (ops_[j].hi) {
                f1_ = int(j);
                break;
            }
        if (f1_ < 0 || ops_[size_t(f1_)].hi != 1) return fail(err, "the frame does not end with the jump back");
        for (int j = f0_; j <= f1_; j++) {
            const Op& o = ops_[size_t(j)];
            if (o.fun > 4) return fail(err, "an ALU function the model does not have");
            if ((o.fun == 3 || o.fun == 4) && !(o.src == 2 || o.src == 3 || o.src == 4 || o.src == 7))
                return fail(err, "OR/AND of two live operands");
            if (o.mcyc && o.mclk && o.xsel) return fail(err, "a memory read and X <- memory in one word");
        }
        frame_.assign(ops_.begin() + f0_, ops_.begin() + f1_ + 1);
        return true;
    }
    int first_word() const { return f0_; }
    int last_word() const { return f1_; }
    const std::vector<Op>& frame_ops() const { return frame_; }

    // The register file (the Z80's writes and the microcode's own); doubles, as dre_dp.py keeps
    // them (pointers and coefficients are whole numbers, scratch words may not be).
    double rf[256] = {};

    // Back to the state of a freshly made dre_dp.DP: datapath registers and delay memory zero,
    // limits open. The register file is left as it is.
    void clear() {
        std::fill(std::begin(R_), std::end(R_), 0.0);
        Q_ = AR_ = BL_ = CR_ = NP_ = P_ = X_ = MDR_ = 0.0;
        TL_ = 65535.0;
        std::fill(mem_.begin(), mem_.end(), 0.0);
    }

    // One sample frame: the ADC word in (datapath LSBs: a 16-bit converter gives -32768..32767),
    // the first two DAC words of the frame out.
    void frame(double adc, double& dac0, double& dac1) {
        double R[16];
        std::memcpy(R, R_, sizeof R);
        double Q = Q_, AR = AR_, BL = BL_, TL = TL_, CR = CR_, NP = NP_, P = P_, X = X_, MDR = MDR_;
        double dac[2] = {0.0, 0.0};
        int nd = 0;
        double* mem = mem_.data();
        for (const Op& o : frame_) {
            double D;
            switch (o.dsrc) {
            case 1: D = P; break;
            case 2: D = AR; break;
            case 3: D = NP < TL ? NP : BL + (NP > TL ? 1.0 : 0.0); break;   // the wrap of JPS58-75315
            case 4: D = MDR; break;
            case 5: D = adc; break;
            default: D = 0.0; break;
            }
            const double a = R[o.a], b = R[o.b];
            double r, t;
            bool r0 = false, t0 = false;   // operand is a literal zero (left out of the sum, as dre_dp.py does)
            switch (o.src) {
            case 0: r = a, t = Q; break;
            case 1: r = a, t = b; break;
            case 2: r = 0, r0 = true, t = Q; break;
            case 3: r = 0, r0 = true, t = b; break;
            case 4: r = 0, r0 = true, t = a; break;
            case 5: r = D, t = a; break;
            case 6: r = D, t = Q; break;
            default: r = D, t = 0, t0 = true; break;
            }
            double F;
            switch (o.fun) {
            case 0:
                if (r0 && t0) F = 0.0;
                else if (r0) F = t;
                else if (t0) F = r;
                else F = r + t;
                if (o.cn) F = F + 1.0;
                break;
            case 1: F = t - r; if (!o.cn) F = F - 1.0; break;
            case 2: F = r - t; if (!o.cn) F = F - 1.0; break;
            case 3: F = t0 ? r : t; break;
            default: F = 0.0; break;
            }
            switch (o.dst) {
            case 0: Q = F; break;
            case 2: R[o.b] = F; F = a; break;   // RAMA: the B register gets F, Y is the old A
            case 3: R[o.b] = F; break;
            case 4: R[o.b] = F * 0.5; Q = Q * 0.5; break;
            case 5: R[o.b] = F * 0.5; break;
            case 6: R[o.b] = F * 2.0; Q = Q * 2.0; break;
            case 7: R[o.b] = F * 2.0; break;
            default: break;
            }
            const double rfv = rf[o.reg];
            if (o.mcyc) {
                const int ptr = int(o.pcls == 4 ? rfv : AR) & 0xFFFF;
                if (o.ydst == 4) mem[ptr] = F;
                else MDR = mem[ptr];
            }
            if (o.mclk) {
                P = X * CR;
                X = o.xsel ? MDR : F;
            }
            switch (o.pcls) {
            case 4: AR = rfv; break;
            case 5: BL = rfv; break;
            case 6: TL = rfv; break;
            case 7: CR = (rfv >= 32768.0 ? rfv - 65536.0 : rfv) * (1.0 / 32768.0); break;
            default: break;
            }
            if (o.ydst == 2 && o.lo2 != 3) rf[o.reg] = F;
            else if (o.ydst == 3) NP = F;
            else if (o.ydst == 5 && nd < 2) dac[nd++] = F;
        }
        std::memcpy(R_, R, sizeof R);
        Q_ = Q, AR_ = AR, BL_ = BL, TL_ = TL, CR_ = CR, NP_ = NP, P_ = P, X_ = X, MDR_ = MDR;
        dac0 = dac[0];
        dac1 = dac[1];
    }

private:
    static bool fail(std::string* err, const char* why) {
        if (err) *err = why;
        return false;
    }
    std::vector<Op> ops_, frame_;
    int f0_ = 0, f1_ = -1;
    double R_[16] = {}, Q_ = 0, AR_ = 0, BL_ = 0, TL_ = 65535.0, CR_ = 0, NP_ = 0, P_ = 0, X_ = 0, MDR_ = 0;
    std::vector<double> mem_ = std::vector<double>(0x10000, 0.0);
};

// ---- The firmware --------------------------------------------------------------------------------
// The Z80 with the v.02 memory map (ROM 0000-2FFF, RAM 3800-3FFF) and the INT board's ports as
// dre_emu.py stubs them: port 14 reads 0 (DSP not busy, no fault), 1F is the serial status (RxRDY
// bit 1, TxRDY bit 0), 1E the serial data to and from the remote, 21 the switches (0).
// The maskable interrupt (IM 1, 0038 -> 0800) comes every kIrqPeriod clocks, as dre_emu.py gives it;
// a request that finds interrupts disabled is dropped, as there.
class Firmware {
public:
    struct RegWrite {
        uint8_t reg;
        uint16_t value;
    };
    static constexpr long kIrqPeriod = 3000;   // clocks between interrupts (dre_emu.py's; the real rate is not known)
    // The panel protocol (reverb-80 notes 2026-11-11 1808, CONFIRMED by driving the firmware).
    enum Key : uint8_t {
        KeyRt = 0x30, KeyLevel1 = 0x31, KeyLevel2 = 0x32, KeyDelay1 = 0x33, KeyDelay2 = 0x34, KeyDelay3 = 0x35,
        KeyUp = 0x70, KeyDown = 0x71, KeyRtLow = 0x20, KeyRtHigh = 0x24, KeyProgram = 0x40,
    };
    // RAM the panel values live in (the same notes; the 2026-12-08 probes for T1/T2).
    enum Ram : uint16_t {
        RamFilters = 0x381E,   // bits 1-0 RT LOW key, 3-2 RT HIGH key, 7-4 the LOW / HIGH CUT keys
        RamRt = 0x381F,        // reverb time in tenths of a second
        RamLevel1 = 0x3820,    // E.RFL level / K1 digit
        RamLevel2 = 0x3821,    // SUB REV level / K2 digit
        RamDelay1 = 0x3822,    // E.RFL delay / T1, ms, 16 bits
        RamDelay2 = 0x3824,    // PRE DLY / T2
        RamDelay3 = 0x3826,    // SUB REV delay, 8 bits (0x3827 is the program)
        RamMode = 0x3827,      // program 0-7: A-D REVERB, ECHO-1, ECHO-2, DELAY-1, DELAY-2
    };

    // 0 on success, -1 if the firmware does not reach its main loop with the four microcode banks
    // loaded (not a v.02 set). chips: the six EPROM images in Chip order, 2048 bytes each.
    int boot(const uint8_t* const chips[NumChips]) {
        M_ = Machine();
        for (int c = 0; c < NumChips; c++) std::memcpy(M_.mem + kChipAddr[c], chips[c], kChipSize);
        M_.pins = z80_init(&M_.cpu);
        M_.next_irq = kIrqPeriod;
        for (long t = 0; t < 60000000 && !(idle() && M_.banks_loaded()); t += 20000) run(20000);
        if (!idle() || !M_.banks_loaded()) return -1;
        static const size_t kWords[4] = {198, 200, 202, 39};   // v.02 (reverb-80 notes 2026-11-11 1647)
        for (int b = 0; b < 4; b++)
            if (M_.bank[b].size() < kWords[b]) return -1;
        return 0;
    }
    // A panel key byte through the serial link; runs the firmware until it has taken it and is
    // waiting again. False if it never got back to its main loop.
    bool key(uint8_t code) {
        M_.rx[M_.rx_n++ & 15] = code;
        long t = 0, idle_runs = 0;
        for (; t < 200000000 && idle_runs < 2; t += 20000) {
            run(20000);
            idle_runs = (M_.rx_n == M_.rx_r && idle()) ? idle_runs + 1 : 0;
        }
        return idle_runs >= 2;
    }
    uint8_t ram(uint16_t a) const { return M_.mem[a]; }
    void poke(uint16_t a, uint8_t v) {
        if (a >= 0x3800) M_.mem[a] = v;
    }
    uint16_t ram16(uint16_t a) const { return uint16_t(M_.mem[a] | M_.mem[a + 1] << 8); }
    void poke16(uint16_t a, uint16_t v) { poke(a, uint8_t(v & 255)), poke(uint16_t(a + 1), uint8_t(v >> 8)); }
    int mode() const { return M_.mem[RamMode] & 7; }

    // Register-file writes since the last take, in order (reg, 16-bit value).
    std::vector<RegWrite> take_writes() {
        std::vector<RegWrite> w;
        w.swap(M_.writes);
        return w;
    }
    // The register file as the Z80 has written it (its last value per register), 0 where never.
    uint16_t reg(int r) const { return M_.regs[r & 255]; }
    // The microcode as the loader wrote it (bank 0-3).
    const std::vector<UWord>& bank(int b) const { return M_.bank[b & 3]; }
    // What the firmware last sent the remote for each of its addresses 00-0F (07 the program keys'
    // LEDs, 08-09 the REVERB TIME digits, 0A the LEVEL digit, 0B-0D the DELAY TIME digits, 03-06 the
    // other keys' LEDs; segment bits a..g = bits 0..6, the point bit 7).
    uint8_t remote(int addr) const { return M_.remote[addr & 15]; }
    // The battery-backed RAM, 3917-39FF (the boot clears only 3800-3916): per program a pointer at
    // 3917 + 2n to its stored power-up values at 3927 + 12n (WRITE then '.' stores them; WRITE then
    // a program key puts the factory values back), and the ten memories at 3987 + 12n (WRITE or READ
    // then a digit). Read from the v.02 code at 00E2, 02B3-0328, 0487, 07B8 and 0CC6, and driven.
    static constexpr uint16_t kBattery = 0x3917, kBatteryEnd = 0x3A00;
    std::vector<uint8_t> battery() const { return std::vector<uint8_t>(M_.mem + kBattery, M_.mem + kBatteryEnd); }
    void set_battery(const std::vector<uint8_t>& b) {
        std::memcpy(M_.mem + kBattery, b.data(), std::min(b.size(), size_t(kBatteryEnd - kBattery)));
    }
    // How many times the firmware has stopped the DSP to load a program (port 08 = 2).
    uint32_t loads() const { return M_.loads; }
    // The BUZZER ON/OFF key's flag (380E, toggled by keys 01-0F; 1 after the boot). HYPOTHESIS: 1 = on.
    bool buzzer() const { return M_.mem[0x380E] != 0; }

private:
    struct Machine {
        uint8_t mem[0x10000] = {};
        z80_t cpu{};
        uint64_t pins = 0;
        long clock = 0, next_irq = 0;
        bool int_pending = false;
        uint8_t rx[16] = {};
        unsigned rx_n = 0, rx_r = 0;
        uint8_t wordbuf[6] = {}, widx = 0, wbank = 0, reg_sel = 0, mid = 0;
        uint16_t regs[256] = {};
        std::vector<RegWrite> writes;
        std::vector<UWord> bank[4];
        uint8_t remote[16] = {};
        int tx_addr = -1;
        uint32_t loads = 0;
        bool banks_loaded() const { return !bank[0].empty() && !bank[1].empty() && !bank[2].empty() && !bank[3].empty(); }
    };
    bool idle() const { return M_.cpu.pc >= 0x015D && M_.cpu.pc <= 0x016C; }   // the main loop waiting for a key

    uint8_t in(uint8_t port) {
        switch (port) {
        case 0x1F: return uint8_t(0x05 | (M_.rx_n != M_.rx_r ? 0x02 : 0));
        case 0x1E: return M_.rx_n != M_.rx_r ? M_.rx[M_.rx_r++ & 15] : 0;
        default: return 0;   // 14: not busy, no fault; 21: switches; 0B
        }
    }
    void out(uint8_t port, uint8_t v) {
        if (port <= 5) {
            M_.wordbuf[port] = v;
            if (port == 5) {   // the index first (0B), then bytes 0..5; the last commits
                auto& b = M_.bank[M_.wbank & 3];
                if (b.size() <= M_.widx) b.resize(size_t(M_.widx) + 1);
                std::memcpy(b[M_.widx].data(), M_.wordbuf, 6);
            }
            return;
        }
        switch (port) {
        case 0x0B: M_.widx = v; break;
        case 0x0C: M_.wbank = v; break;
        case 0x08: if (v == 2) M_.loads++; break;   // 2: the DSP stopped for a load, 1: running
        case 0x0F: M_.reg_sel = v; break;
        case 0x12: M_.mid = v; break;
        case 0x10: {
            uint16_t val = uint16_t(M_.mid << 8 | v);
            M_.regs[M_.reg_sel] = val;
            M_.writes.push_back({M_.reg_sel, val});
            break;
        }
        case 0x1E:   // to the remote: an address byte (00-0F) then its data; 80-FF are commands
            if (M_.tx_addr >= 0) {
                M_.remote[M_.tx_addr] = v;
                M_.tx_addr = -1;
            } else if (v < 0x10) {
                M_.tx_addr = v;
            }
            break;
        default: break;
        }
    }
    void run(long cycles) {
        Machine& m = M_;
        for (long i = 0; i < cycles; i++) {
            if (++m.clock >= m.next_irq) {
                m.next_irq += kIrqPeriod;
                if (m.cpu.iff1) m.int_pending = true;
            }
            m.pins = m.int_pending ? (m.pins | Z80_INT) : (m.pins & ~Z80_INT);
            m.pins = z80_tick(&m.cpu, m.pins);
            if (m.pins & Z80_MREQ) {
                const uint16_t a = Z80_GET_ADDR(m.pins);
                if (m.pins & Z80_RD) {
                    Z80_SET_DATA(m.pins, m.mem[a]);
                } else if ((m.pins & Z80_WR) && a >= 0x3800 && a < 0x4000) {
                    m.mem[a] = Z80_GET_DATA(m.pins);
                }
            } else if (m.pins & Z80_IORQ) {
                if (m.pins & Z80_M1) {   // interrupt acknowledge (IM 1: the data bus is not read)
                    m.int_pending = false;
                    Z80_SET_DATA(m.pins, 0xFF);
                } else if (m.pins & Z80_RD) {
                    Z80_SET_DATA(m.pins, in(uint8_t(Z80_GET_ADDR(m.pins) & 255)));
                } else if (m.pins & Z80_WR) {
                    out(uint8_t(Z80_GET_ADDR(m.pins) & 255), Z80_GET_DATA(m.pins));
                }
            }
        }
    }
    Machine M_;
};

// The microcode bank each program runs (the firmware's own choice at 0287-0298: A 0, B 1, C and D 2,
// the echo and delay programs 3).
inline int bank_of(int mode) {
    static const int b[8] = {0, 1, 2, 2, 3, 3, 3, 3};
    return b[mode & 7];
}

// ---- The panel values the plugin sets --------------------------------------------------------------
struct Settings {
    int mode = 0;          // 0-7: A-D REVERB, ECHO-1, ECHO-2, DELAY-1, DELAY-2
    int rt = 30;           // REVERB TIME in tenths of a second, 0-99
    int level1 = 5;        // E.RFL level or K1, digit 0-9 (0.0-0.9)
    int level2 = 0;        // SUB REV level or K2
    int delay1 = 45;       // E.RFL delay (0-255) or T1 (0-999), ms
    int delay2 = 67;       // PRE DLY (0-255) or T2 (0-499)
    int delay3 = 0;        // SUB REV delay (0-255)
    int rt_low = 2;        // RT LOW FREQ RANGE key 0-3: x0.5 x1.0 x1.5 x2.0
    int rt_high = 1;       // RT HIGH FREQ RANGE key 0-3: x0.25 x0.33 x0.5 x1.0
};
inline bool is_reverb(int mode) { return mode < 4; }
// Which keys a program takes (the firmware ignores the rest; CONFIRMED by driving it, 2026-12-08).
struct Uses {
    bool rt, level1, level2, delay1, delay2, delay3, filters;
    int delay1_max, delay2_max;
};
inline Uses uses(int mode) {
    switch (mode & 7) {
    case 4: return {false, true, false, true, false, false, false, 999, 0};      // ECHO-1: K1, T1
    case 5: return {false, true, true, true, true, false, false, 999, 499};      // ECHO-2: K1, K2, T1, T2
    case 6: return {false, false, false, true, false, false, false, 999, 0};     // DELAY-1: T1
    case 7: return {false, false, false, true, true, false, false, 999, 499};    // DELAY-2: T1, T2
    default: return {true, true, true, true, true, true, true, 255, 255};
    }
}

// ---- The engine ----------------------------------------------------------------------------------
// Control thread: boot(), prepare(), apply(). Audio thread: process().
//
// A setting is typed into the firmware as the panel does it: the function key, then UP or DOWN
// with the value one step away poked into RAM first (as reverb-80's dre_emu.py helpers do; the
// firmware then computes every coefficient itself). Its register-file writes reach the datapath
// through a lock-free queue, one per sample frame at the commit slot, as the hardware takes them:
// so a delay change slews (the firmware moves a tap one sample per pulse, a pulse being two writes)
// and a coefficient change lands within a few frames.
//
// A program change instead loads a whole new state: the firmware selects the program and types the
// settings, the datapath for it is set up on the control thread with the slews done (frames run in
// silence), and the audio thread fades the old program out, swaps, clears the delay memory and
// fades in. The unit itself stops its DSP while it loads (port 08 = 2); the ramp is not modelled.
class Engine {
public:
    // ---- control thread ----
    bool boot(const uint8_t* const chips[NumChips], std::string* err) {
        if (fw_.boot(chips) != 0) {
            *err = "the firmware did not start (not the DRE-2000 v.02 EPROM set?)";
            return false;
        }
        for (int b = 0; b < 4; b++)
            if (!audio_dsp_[b].load(fw_.bank(b), err) || !settle_dsp_.load(fw_.bank(b), err)) {
                *err = "microcode bank " + std::to_string(b) + ": " + *err;
                return false;
            }
        fw_.take_writes();
        booted_ = fw_;
        loaded_ = false;
        return true;
    }
    void prepare(int host_rate, int max_block) {
        bridge_.setup(host_rate, max_block, kFsTimes8, 8, 0.0, 1);
        fade_len_ = std::max(1, int(0.010 * kFs));
    }
    long latency() const { return bridge_.latency(); }
    double latency_exact() const { return bridge_.latency_exact(); }

    // Set the unit to `s` (values outside a key's range are clamped to it). Returns false if the
    // firmware stopped answering. May take tens of milliseconds (the firmware runs).
    bool apply(const Settings& want) {
        Settings s = clamp(want);
        if (!loaded_ || s.mode != cur_.mode) return load(s);
        return type(s, /*live=*/true);
    }
    const Settings& settings() const { return cur_; }
    const Firmware& firmware() const { return fw_; }

    // A key from the remote (the hardware panel), the byte the remote sends. Control thread. The
    // firmware takes it as the unit does. A key that makes it load a program (a program key, READ
    // then a digit) gives the datapath a new settled state as load() does, from the booted
    // register file and that load's writes; any other key's writes go to the running datapath.
    // Keys a program does not take keep their values in settings(). False if the firmware
    // stopped answering.
    bool press(uint8_t code) {
        if (!loaded_) return false;
        fw_.take_writes();
        const uint32_t loads = fw_.loads();
        if (!fw_.key(code)) return false;
        auto w = fw_.take_writes();
        Settings got = read_back();
        const Uses u = uses(got.mode);
        if (!u.rt) got.rt = cur_.rt;
        if (!u.level1) got.level1 = cur_.level1;
        if (!u.level2) got.level2 = cur_.level2;
        if (!u.delay2) got.delay2 = cur_.delay2;
        if (!u.delay3) got.delay3 = cur_.delay3;
        if (!u.filters) got.rt_low = cur_.rt_low, got.rt_high = cur_.rt_high;
        cur_ = got;
        if (fw_.loads() == loads) {
            post(w);
            return true;
        }
        Dsp& d = settle_dsp_;
        if (!d.load(fw_.bank(bank_of(got.mode)), nullptr)) return false;
        for (int r = 0; r < 256; r++) d.rf[r] = booted_.reg(r);
        for (auto& x : w) d.rf[x.reg] = x.value;
        d.clear();
        for (auto& c : pulses(w)) run_pulses(d, c.first, c.second);
        Program p;
        p.bank = bank_of(got.mode);
        p.gen = ++gen_;
        std::memcpy(p.rf, d.rf, sizeof p.rf);
        programs_.post(p);
        return true;
    }
    // The battery RAM, for a session (Firmware::battery). set_battery() before the first apply().
    std::vector<uint8_t> battery() const { return fw_.battery(); }
    void set_battery(const std::vector<uint8_t>& b) {
        booted_.set_battery(b);
        fw_.set_battery(b);
    }

    // The four DAC words' scale: the 16-bit converter's full scale is 32768 LSB (the ADC word sits in
    // bits 15..0 of the datapath, reverb-80 notes 2026-12-08 0235 section 5; the DAC is taken from the
    // same bits, HYPOTHESIS, unclipped).
    static constexpr double kFullScale = 32768.0;
    // Output polarity: v.02's microcode inverts every path (reverb outputs -(sum)/2, the delays x -1;
    // v.01's does not), and a real DRE-2000A's output is the negative of the DAC words against its
    // input (reverb-80 notes 2026-12-08 0340 section 7, CONFIRMED as measured). So the plugin gives
    // -DAC: the unit is non-inverting overall. Why (an inverting analog stage) is HYPOTHESIS.
    static constexpr double kOutSign = -1.0;

    // ---- audio thread ----
    // Mono input, stereo out: OUT-1 (the first DAC word of the frame) left, OUT-2 right.
    void process(const float* in, float* out_l, float* out_r, int n) {
        if (!bridge_.ready()) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        Program p;
        if (programs_.take(p)) next_ = p, have_next_ = true;
        const float* ins[1] = {in};
        bridge_.process(ins, out_l, out_r, n, [this](const float* const* x, float* l, float* r, int c) { render(x[0], l, r, c); });
    }

private:
    struct Program {
        int bank = 0;
        uint32_t gen = 0;
        double rf[256] = {};
    };
    struct Cmd {
        uint32_t gen;
        int16_t reg;     // the register (writes and pulses)
        int32_t value;   // a write: the 16-bit value; a pulse run: +n (n samples longer) or -n
        bool pulse;
    };
    // single producer (control), single consumer (audio)
    static constexpr size_t kQueue = 8192;

    static Settings clamp(Settings s) {
        s.mode = std::clamp(s.mode, 0, 7);
        Uses u = uses(s.mode);
        s.rt = std::clamp(s.rt, 0, 99);
        s.level1 = std::clamp(s.level1, 0, 9);
        s.level2 = std::clamp(s.level2, 0, 9);
        s.delay1 = std::clamp(s.delay1, 0, u.delay1_max);
        s.delay2 = std::clamp(s.delay2, 0, std::max(u.delay2_max, 0));
        s.delay3 = std::clamp(s.delay3, 0, 255);
        s.rt_low = std::clamp(s.rt_low, 0, 3);
        s.rt_high = std::clamp(s.rt_high, 0, 3);
        return s;
    }
    // From the booted unit: select the program, type every setting it takes, and post the
    // datapath for it, settled.
    bool load(const Settings& s) {
        // a fresh unit, so the datapath's register file is the same whatever came before; the
        // battery RAM (memories, stored power-up values) goes with it, as on the unit
        const auto bat = fw_.battery();
        fw_ = booted_;
        fw_.set_battery(bat);
        fw_.take_writes();
        if (!fw_.key(uint8_t(Firmware::KeyProgram + s.mode))) return false;
        cur_ = read_back();
        cur_.mode = s.mode;
        std::vector<Firmware::RegWrite> w;
        if (!type(s, /*live=*/false, &w)) return false;
        // the datapath: the register file as the Z80 has written it, then the slews run through the
        // microcode (frames in silence), then a clear (the audio side clears the memory again)
        Dsp& d = settle_dsp_;
        if (!d.load(fw_.bank(bank_of(s.mode)), nullptr)) return false;
        // every register's last value (the program select's writes and the settings'); only the
        // slews need frames: replay the pulse runs through the microcode
        for (int r = 0; r < 256; r++) d.rf[r] = fw_.reg(r);
        d.clear();
        for (auto& c : pulses(w)) run_pulses(d, c.first, c.second);
        Program p;
        p.bank = bank_of(s.mode);
        p.gen = ++gen_;
        std::memcpy(p.rf, d.rf, sizeof p.rf);
        programs_.post(p);
        loaded_ = true;
        return true;
    }
    // Type the settings that differ from cur_. live: post the writes to the running datapath.
    bool type(const Settings& s, bool live, std::vector<Firmware::RegWrite>* sink = nullptr) {
        const Uses u = uses(s.mode);
        bool ok = true;
        auto step = [&](uint8_t fn, uint16_t addr, int want, int cur, bool wide) {
            if (want == cur) return;
            ok = ok && fw_.key(fn);
            const int from = want > cur ? want - 1 : want + 1;
            if (wide) fw_.poke16(addr, uint16_t(from));
            else fw_.poke(addr, uint8_t(from));
            ok = ok && fw_.key(want > cur ? Firmware::KeyUp : Firmware::KeyDown);
        };
        if (u.filters && s.rt_low != cur_.rt_low) ok = ok && fw_.key(uint8_t(Firmware::KeyRtLow + s.rt_low));
        if (u.filters && s.rt_high != cur_.rt_high) ok = ok && fw_.key(uint8_t(Firmware::KeyRtHigh + s.rt_high));
        if (u.rt) step(Firmware::KeyRt, Firmware::RamRt, s.rt, cur_.rt, false);
        if (u.level1) step(Firmware::KeyLevel1, Firmware::RamLevel1, s.level1, cur_.level1, false);
        if (u.level2) step(Firmware::KeyLevel2, Firmware::RamLevel2, s.level2, cur_.level2, false);
        if (u.delay1) step(Firmware::KeyDelay1, Firmware::RamDelay1, s.delay1, cur_.delay1, true);
        if (u.delay2) step(Firmware::KeyDelay2, Firmware::RamDelay2, s.delay2, cur_.delay2, true);
        if (u.delay3) step(Firmware::KeyDelay3, Firmware::RamDelay3, s.delay3, cur_.delay3, false);
        Settings got = read_back();
        got.mode = s.mode;
        // keep the host's values for keys this program does not take (they are typed when it is chosen)
        if (!u.rt) got.rt = s.rt;
        if (!u.level1) got.level1 = s.level1;
        if (!u.level2) got.level2 = s.level2;
        if (!u.delay2) got.delay2 = s.delay2;
        if (!u.delay3) got.delay3 = s.delay3;
        if (!u.filters) got.rt_low = s.rt_low, got.rt_high = s.rt_high;
        cur_ = got;
        auto w = fw_.take_writes();
        if (sink) sink->insert(sink->end(), w.begin(), w.end());
        if (live) post(w);
        return ok;
    }
    Settings read_back() const {
        Settings g;
        g.mode = fw_.mode();
        g.rt = fw_.ram(Firmware::RamRt);
        g.level1 = fw_.ram(Firmware::RamLevel1);
        g.level2 = fw_.ram(Firmware::RamLevel2);
        g.delay1 = fw_.ram16(Firmware::RamDelay1);
        g.delay2 = fw_.ram16(Firmware::RamDelay2);
        g.delay3 = fw_.ram(Firmware::RamDelay3);
        g.rt_low = fw_.ram(Firmware::RamFilters) & 3;
        g.rt_high = (fw_.ram(Firmware::RamFilters) >> 2) & 3;
        return g;
    }
    // Slew pulses in a write stream: (reg, 0) then (reg, 1) holds a tap one frame (one sample
    // longer); (reg, 2) then (reg, 1) moves it two (one shorter). The firmware's 0DAD / 0DD0.
    static std::vector<std::pair<int, int>> pulses(const std::vector<Firmware::RegWrite>& w) {
        std::vector<std::pair<int, int>> out;
        for (size_t i = 0; i + 1 < w.size(); i++) {
            if (w[i + 1].reg != w[i].reg || w[i + 1].value != 1 || (w[i].value != 0 && w[i].value != 2)) continue;
            const int d = w[i].value == 0 ? 1 : -1;
            if (!out.empty() && out.back().first == w[i].reg && (out.back().second > 0) == (d > 0)) out.back().second += d;
            else out.push_back({w[i].reg, d});
            i++;
        }
        return out;
    }
    static void run_pulses(Dsp& d, int reg, int n) {
        double a, b;
        const int k = std::abs(n);
        for (int i = 0; i < k; i++) {
            d.rf[reg] = n > 0 ? 0.0 : 2.0;
            d.frame(0.0, a, b);
            d.rf[reg] = 1.0;
            d.frame(0.0, a, b);
        }
    }
    void post(const std::vector<Firmware::RegWrite>& w) {
        // pulse pairs become runs; everything else goes over as it is, in order
        for (size_t i = 0; i < w.size(); i++) {
            Cmd c{gen_, int16_t(w[i].reg), int32_t(w[i].value), false};
            if (i + 1 < w.size() && w[i + 1].reg == w[i].reg && w[i + 1].value == 1 && (w[i].value == 0 || w[i].value == 2)) {
                const int d = w[i].value == 0 ? 1 : -1;
                c.pulse = true;
                c.value = d;
                // merge with the run being built (not yet published)
                if (have_pending_ && pending_.reg == c.reg && (pending_.value > 0) == (d > 0)) {
                    pending_.value += d;
                } else {
                    flush_pending();
                    pending_ = c;
                    have_pending_ = true;
                }
                i++;
                continue;
            }
            flush_pending();
            push(c);
        }
        flush_pending();
    }
    void flush_pending() {
        if (have_pending_) push(pending_);
        have_pending_ = false;
        pending_ = Cmd{0, 0, 0, false};
    }
    void push(const Cmd& c) {
        const size_t h = q_head_.load(std::memory_order_relaxed);
        const size_t next = (h + 1) % kQueue;
        if (next == q_tail_.load(std::memory_order_acquire)) return;   // full: dropped (8192 runs; never seen)
        q_[h] = c;
        q_head_.store(next, std::memory_order_release);
    }

    // ---- audio thread ----
    void render(const float* x, float* l, float* r, int count) {
        for (int i = 0; i < count; i++) {
            if (have_next_) {
                if (!playing_ || fade_ <= 0) {
                    dsp_ = &audio_dsp_[next_.bank];
                    std::memcpy(dsp_->rf, next_.rf, sizeof next_.rf);
                    dsp_->clear();
                    gen_audio_ = next_.gen;
                    playing_ = true;
                    have_next_ = false;
                    cmd_active_ = false;
                }
            }
            if (!playing_) {
                l[i] = r[i] = 0.0f;
                continue;
            }
            commit_slot();
            double v = double(x[i]) * kFullScale;
            v = v >= 32767.0 ? 32767.0 : v <= -32768.0 ? -32768.0 : std::nearbyint(v);   // the 16-bit ADC
            double d0, d1;
            dsp_->frame(v, d0, d1);
            if (have_next_) {
                if (fade_ > 0) fade_--;
            } else if (fade_ < fade_len_) {
                fade_++;
            }
            const float g = float(fade_) / float(fade_len_);
            l[i] = g * float(kOutSign * d0 / kFullScale);
            r[i] = g * float(kOutSign * d1 / kFullScale);
        }
    }
    // One register write per frame, as the microcode's commit word takes the Z80's latch.
    void commit_slot() {
        if (!cmd_active_) {
            for (;;) {
                const size_t t = q_tail_.load(std::memory_order_relaxed);
                if (t == q_head_.load(std::memory_order_acquire)) return;
                cmd_ = q_[t];
                if (int32_t(cmd_.gen - gen_audio_) > 0) return;   // for a program not taken yet: wait
                q_tail_.store((t + 1) % kQueue, std::memory_order_release);
                if (cmd_.gen == gen_audio_) break;                // an older program's: dropped
            }
            cmd_active_ = true;
            phase_ = 0;
        }
        if (!cmd_.pulse) {
            dsp_->rf[cmd_.reg & 255] = double(cmd_.value);
            cmd_active_ = false;
            return;
        }
        if (phase_ == 0) {
            dsp_->rf[cmd_.reg & 255] = cmd_.value > 0 ? 0.0 : 2.0;
            phase_ = 1;
        } else {
            dsp_->rf[cmd_.reg & 255] = 1.0;
            phase_ = 0;
            cmd_.value += cmd_.value > 0 ? -1 : 1;
            if (cmd_.value == 0) cmd_active_ = false;
        }
    }

    // control side
    Firmware fw_, booted_;
    Dsp settle_dsp_;
    Settings cur_;
    bool loaded_ = false;
    uint32_t gen_ = 0;
    Cmd pending_{0, 0, 0, false};
    bool have_pending_ = false;
    // shared
    kit::Mailbox<Program> programs_;
    Cmd q_[kQueue] = {};
    std::atomic<size_t> q_head_{0}, q_tail_{0};
    kit::RateBridgeT<32> bridge_;
    // audio side
    Dsp audio_dsp_[4];
    Dsp* dsp_ = nullptr;
    Program next_;
    bool have_next_ = false, playing_ = false, cmd_active_ = false;
    int phase_ = 0;
    Cmd cmd_{0, 0, 0, false};
    uint32_t gen_audio_ = 0;
    int fade_ = 0, fade_len_ = 315;
};

}  // namespace dre2000
