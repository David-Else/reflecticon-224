// Ensoniq DP/2 machine: HD6303 host running the real U28 OS, U27 code ROM in 8 KB banks, two ES5510s fed only
// by the OS's host-port writes, the front-panel ACIA link, MIDI on the 6303 SCI, battery RAM.
// Plain C++17. ROM images are passed in at run time; nothing ROM-derived is in this file.
// Real-time use (the Reflecticon kit, round 5): frame(), key(), midi_in(ptr, n) and the CPU core allocate
// nothing once record_midi_out and record_unmapped are false (key and MIDI queues are fixed rings).
// Shared cores: ../../ensoniq/cpu6303/hd6303.hpp and ../../ensoniq/es5510/ (see ../../ensoniq/SOURCE.md).
//
// Tags: [V] read from the DP/2 1.02 OS code (address given), [G] guessed (no DP/2 schematic exists),
//       [S] from the DP/4+ schematic, assumed the same on the DP/2.
//   $0400 (r)    pedal A/D, read at bank 17 $32C9 after a PORT1 bit 6 strobe [V]; >= $F0 = no pedal [V]
//   $0600 (w)    latch: bit 4 = ESP A HALT, bit 5 = ESP B HALT, active high [G from the code; the DP/4 OS's
//                $0600 bits 4-7 are the four HALTs, [V] by the DP/4 session]. Reset writes $34 before the boot
//                check of the ESPs; a program load sets the unit's bit, loads, and clears it (bank 17 $2FCC).
//                Bit 2 [G] audio mute: set at reset, cleared by bank 17 $270C once the programs run.
//   $0800/$0A00  ESP A / ESP B host registers (offset = address & $FF) [V]
//   $1000 (w)    bank latch [V]: bits 4-0 = U27 bank at $2000-$3FFF; bits 7-6 = RAM page in the $6000-$7FFF
//                window (sub_867F writes page sel 0-3 as (sel+1) & 3); bit 5 unknown (kept by the OS)
//   $1200 (rw)   audio control latch [V written, read back by RMW; meaning G]
//   $1800/$1801  MC6850 ACIA to the front panel [V], see panel.h; IRQ1 = ACIA IRQ [V: vec_IRQ reads $1800 bit 7]
//   $4000-$7FFF  battery RAM, 32 KB in four 8 KB pages [V: the cold-start init sub_8C46 copies 50 factory
//                1U records and 50 2U records to $6000 in page sel 0 and again in sel 1, configurations in
//                sel 2]. $4000-$5FFF is page 0; $6000-$7FFF shows page (bits 7-6 of $1000) [G: bits 00 show
//                page 0 again, as page sel 3's copy goes to $4000; same model as the DP/4's PORT1 window].
//   P20 = encoder phase (input capture), P21 = encoder direction [V: vec_ICF]; SCI = MIDI [V]
//   E clock 2 MHz [G: the DP/4+ has an 8 MHz CPU crystal]; fs = 35720.93 Hz (73.728 MHz / 2064) [G, see notes].
//   Serial wiring: B SER3 -> A SER2, hard-wired [S]; both SER0 = the stereo input [S: from the gate array];
//   A SER3 -> B SER2 through the gate array [G]; the output is B SER1 [G]. Both links carry the word the other
//   chip wrote in the previous frame [G]: an ES5510 shifts its serial outputs out only after END (spec 5.2.1),
//   so the receiver cannot use a word before the next frame; the same model as the DP/4 session's (round 4;
//   until then A -> B was same-frame here, an artefact of running A before B). Evidence [V]: every
//   unit-B routing block (1, 3, 11, 13) reads SER2 and writes the final mix to SER1; unit-A blocks write SER3.
//   The same fixed wiring serves every configuration: the OS chooses the routing block per unit (unit byte $24:
//   $51EA for A, $5228 for B; bit 7 = mono source, input L into both channels) [V]. Measured from the real OS
//   with emu/dp2route (round 4); "in" is the stereo input, "A out" A's SER3 (B's SER2), "B alg" B's r82/r83:
//     00/01  serial            A: in;              B: A out;  out = r7d A out + r7c B wet + r7b in
//     02/03  parallel          A: in;              B: in;     out = r7d in + r7c B wet + r88 A out (2 samples later)
//     04/05  serial, feedback  A: in + r7b B alg;  B: A out;  out = r7c B wet + r88 A out + r7d in; B SER3 = B alg
//     06/07  serial, feedback  A: in + r7b B alg;  B: A out;  out = r7d A out + r7c B wet;          B SER3 = B alg
//     08/09  2 sources, mono   A: in L;            B: in R;   out L = A's mono mix, out R = B's mono mix
//     0A/0B  2 sources, stereo A: in L;            B: in R;   out = A out + r7d in R + r7c B wet (both channels)
//     0C/0D  2U pair           A: in + B alg;      B: A out;  out as 04/05 (the 2U Mix lands on ESP B)
//   In 0A A also writes its mix to its SER1 and in 08 A sends r7b * in R on SER3R; neither is read by B, and
//   this model leaves A SER1 unconnected [G; on the DP/4+ (sheets 5-8) A and C SER1 have no net, S by analogy].
#pragma once
#include "../../ensoniq/cpu6303/hd6303.hpp"
#include "../../ensoniq/es5510/es5510.h"
#include "panel.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace dp2 {

constexpr double kFs = 73728000.0 / 2064.0;     // 35720.93 Hz
constexpr double kEclock = 2000000.0;           // [G]
constexpr double kCyclesPerFrame = kEclock / kFs;
constexpr int kSteps = 88;                      // DP/2 program length (routing block END at $57)

// ESP options: the one chip model the DP/4 uses too (ES5510Options::dp4(): a 24-bit ALU, delay addresses
// masked to the MEMSIZ bits, real host-port timing, the low 4 bits of a DLENGTH/ABASE/BBASE/SIGREG
// read-back as 1s, the skip test after the ALU write). Only the board differs, and here it does not:
// the DP/2 OS writes MEMSIZ = $0000FF to both ESPs (16 address bits), so each is given 64K words of
// delay DRAM, as the DP/4's 64K x 16 per ESP (SOURCE.md, "The ESP model").
inline ensoniq::ES5510Options esp_options(bool timed_halt = true) {
    ensoniq::ES5510Options o = ensoniq::ES5510Options::dp4();
    o.dram_words = 1u << 16;         // MEMSIZ $0000FF: 64K words per ESP
    o.halt_dram_timed = timed_halt;  // RAM Clear runs through DRAM while halted (the OS waits for it)
    return o;
}

// One host write to an ESP, as tools/dp2sim.py logs it: 'I' instruction (addr = PC), 'G' GPR, 'D' DRAM word.
// 'D' addresses are (DADR & memmask) >> memshift from the MEMSIZ the OS wrote, as the core addresses DRAM.
struct Write { char kind; uint8_t unit; uint16_t addr; uint64_t value; uint64_t frame; };

struct Machine {
    std::vector<uint8_t> u28, u27;
    uint8_t ram[0x8000];                             // battery RAM, 4 pages of 8 KB (see ram_index)
    uint8_t latch0600 = 0, latch1000 = 0, latch1200 = 0;
    ensoniq::ES5510 esp[2];
    struct Shadow { uint32_t dol = 0, dadr = 0, memsiz = 0xFFFFFF; bool ram_sel = false; } shadow[2];
    struct HookCtx { Machine* m; uint8_t unit; } hook_ctx[2];
    Panel panel;
    hd6303::RxRing keys;                             // (E cycle, byte) waiting to go to the host (fixed ring)
    // ACIA
    uint8_t acia_ctrl = 0, acia_rx = 0;
    bool acia_rdrf = false;
    // ports and other inputs
    uint8_t p2_pins = 0xFF;
    uint8_t pedal = 0xFF;                // $0400: >= $F0 reads as 'no pedal' in the OS
    std::vector<uint8_t> midi_out;                   // bytes the OS sent on the SCI (while record_midi_out)
    bool record_midi_out = true;
    hd6303::Cpu<Machine> cpu;
    double frame_end = 0, frame_start = 0;
    uint64_t frames = 0;
    int16_t a_ser3[2] = {0, 0}, b_ser3[2] = {0, 0};   // each chip's SER3 of the previous frame
    std::function<void(const Write&)> on_write;      // every ESP write, in the order the ESP carried it out
    std::function<void(int unit, bool halt)> on_halt; // a unit's HALT bit changed
    std::function<void(uint16_t pc, uint8_t a)> on_swi; // the OS executed SWI (its error trap: A = code)
    std::vector<std::string> unmapped;               // first few unmapped accesses, for debugging
    bool record_unmapped = true;                     // false: nothing recorded (no allocation)
    bool trace_latch = false;
    bool frozen_pc = false;                          // test harness: $16 always reads PC 0 (as tools/dp2sim.py)
    bool flat_ram = false;                           // test harness: 16 KB, every page aliased (as tools/dp2sim.py)

    explicit Machine(bool timed_halt = true)
        : esp{ensoniq::ES5510(esp_options(timed_halt)), ensoniq::ES5510(esp_options(timed_halt))},
          cpu(*this, hd6303::Variant::HD6303) {
        std::memset(ram, 0, sizeof ram);
        for (uint8_t u = 0; u < 2; u++) {
            hook_ctx[u] = {this, u};
            esp[u].set_transfer_hook(&Machine::transfer_hook, &hook_ctx[u]);
        }
    }
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    bool load(const std::vector<uint8_t>& os, const std::vector<uint8_t>& code) {
        if (os.size() != 0x8000 || code.size() != 0x40000) return false;
        u28 = os; u27 = code;
        return true;
    }
    // Cold start: RAM is whatever `ram` holds (zeros unless the caller filled it), ESPs reset and running.
    void power_on() {
        for (auto& e : esp) { e.reset(); e.set_halt_line(false); }
        latch0600 = latch1000 = latch1200 = 0;
        acia_ctrl = acia_rx = 0; acia_rdrf = false;
        a_ser3[0] = a_ser3[1] = b_ser3[0] = b_ser3[1] = 0;
        cpu.reset();
        frame_end = frame_start = double(cpu.cycles);
    }

    // ---- bus -------------------------------------------------------------------------
    double phase() const { return (double(cpu.cycles) - frame_start) / kCyclesPerFrame; }
    int slot() const {
        if (frozen_pc) return 0;
        int s = int(phase() * kSteps); return s < 0 ? 0 : s >= kSteps ? kSteps - 1 : s; }
    uint8_t read(uint16_t a) {
        if (a >= 0x8000) return u28[a - 0x8000];
        if (a >= 0x4000) return ram[ram_index(a)];
        if (a >= 0x2000) return u27[(latch1000 & 0x1F) * 0x2000u + (a - 0x2000u)];
        if ((a & 0xFD00) == 0x0800) {
            ensoniq::ES5510& e = esp[(a >> 9) & 1];
            e.set_frame_slot(slot());
            return e.host_r(uint8_t(a));
        }
        if (a == 0x1800) return uint8_t((acia_rdrf ? 0x01 : 0) | 0x02 | ((acia_rdrf && (acia_ctrl & 0x80)) ? 0x80 : 0));
        if (a == 0x1801) { acia_rdrf = false; return acia_rx; }
        if (a == 0x0400) return pedal;
        if (a == 0x0600) return latch0600;   // read only by read-modify-write instructions (CLR)
        if (a == 0x1200) return latch1200;
        note_unmapped('r', a);
        return 0xFF;
    }
    void write(uint16_t a, uint8_t v) {
        if (a >= 0x8000 || (a >= 0x2000 && a < 0x4000)) return;
        if (a >= 0x4000) { ram[ram_index(a)] = v; return; }
        if ((a & 0xFD00) == 0x0800) { esp_write((a >> 9) & 1, uint8_t(a), v); return; }
        switch (a) {
        case 0x0600: {
            if (trace_latch) std::fprintf(stderr, "[%.1f ms] $0600 <- %02X at pc %04X (bank %02X)\n",
                                          double(cpu.cycles) * 1000.0 / kEclock, v, cpu.pc, latch1000 & 0x1F);
            uint8_t old = latch0600;
            latch0600 = v;
            for (int u = 0; u < 2; u++) {
                bool h = (v >> (4 + u)) & 1;
                esp[u].set_halt_line(h);
                if (on_halt && h != bool((old >> (4 + u)) & 1)) on_halt(u, h);
            }
            return;
        }
        case 0x1000: latch1000 = v; return;
        case 0x1200: latch1200 = v; return;
        case 0x1800:
            acia_ctrl = v;
            if ((v & 3) == 3) acia_rdrf = false;   // master reset
            return;
        case 0x1801: panel.rx(v); return;
        default: note_unmapped('w', a); return;
        }
    }
    void esp_write(int u, uint8_t off, uint8_t v) {
        Shadow& s = shadow[u];
        switch (off) {
        case 0x0C: s.dol = (s.dol & 0x00FFFF) | uint32_t(v) << 16; break;
        case 0x0D: s.dol = (s.dol & 0xFF00FF) | uint32_t(v) << 8; break;
        case 0x0F:
            s.dadr = (s.dadr & 0x00FFFF) | uint32_t(v) << 16;
            if (!s.ram_sel && on_write) {
                int shift = 0;
                while (shift < 24 && ((s.memsiz >> shift) & 1)) shift++;
                uint32_t mask = 0xFFFFFFu & ~(0xFFFFFFu >> (24 - shift));
                on_write({'D', uint8_t(u), uint16_t((s.dadr & mask) >> shift), (s.dol >> 8) & 0xFFFF, frames});
            }
            break;
        case 0x10: s.dadr = (s.dadr & 0xFF00FF) | uint32_t(v) << 8; break;
        case 0x11: s.dadr = (s.dadr & 0xFFFF00) | v; break;
        case 0x14: s.ram_sel = v & 0x80; break;
        }
        esp[u].host_w(off, v);
    }
    static void transfer_hook(void* ctx, uint8_t sel, uint8_t addr, int32_t gpr, uint64_t instr) {
        HookCtx* h = static_cast<HookCtx*>(ctx);
        Machine* m = h->m;
        if ((sel == 0xA0 || sel == 0xE0) && addr == 0xF4) m->shadow[h->unit].memsiz = uint32_t(gpr) & 0xFFFFFF;
        if (!m->on_write) return;
        if (sel == 0xA0 || sel == 0xE0) m->on_write({'G', h->unit, addr, uint64_t(uint32_t(gpr) & 0xFFFFFF), m->frames});
        if (sel == 0xC0 || sel == 0xE0) m->on_write({'I', h->unit, addr, instr, m->frames});
    }
    uint8_t port_in(int port) { return port == 2 ? p2_pins : 0xFF; }
    void port_out(int, uint8_t, uint8_t) {}
    void sci_tx(uint8_t b) { if (record_midi_out) midi_out.push_back(b); }
    bool irq1() { return acia_rdrf && (acia_ctrl & 0x80); }
    void note_unmapped(char rw, uint16_t a) {
        if (record_unmapped && unmapped.size() < 32) {
            char buf[48]; std::snprintf(buf, sizeof buf, "%c %04X at pc %04X", rw, a, cpu.pc);
            unmapped.push_back(buf);
        }
    }

    // ---- inputs ----------------------------------------------------------------------
    void midi_in(const uint8_t* bytes, int n) {
        uint64_t t = cpu.cycles + 1;
        if (!cpu.sci_rxq.empty()) t = std::max(t, cpu.sci_rxq.back().first);
        for (int i = 0; i < n; i++) { t += uint64_t(cpu.sci_char_cycles); cpu.sci_rx_push(bytes[i], t); }
    }
    void midi_in(const std::vector<uint8_t>& bytes) { midi_in(bytes.data(), int(bytes.size())); }
    // A panel key event: raw code 0-15 as the panel sends it (bit 7 = press [G]); at least 10 ms apart.
    void key(uint8_t raw, bool press, double delay_ms = 0) {
        uint64_t t = cpu.cycles + uint64_t(delay_ms * kEclock / 1000.0);
        if (!keys.empty()) t = std::max(t, keys.back().first + uint64_t(kEclock / 100));
        keys.emplace_back(t, uint8_t((raw & 0x0F) | (press ? 0x80 : 0)));
    }

    // ---- time ------------------------------------------------------------------------
    void run_esp(int u) {
        ensoniq::ES5510& e = esp[u];
        if (e.run_frame() == 0 && e.halted()) e.idle(kSteps);
    }
    // Run the host for one sample period, then both ESPs. in: both SER0; out: B SER1.
    void frame(int16_t inL, int16_t inR, int16_t& outL, int16_t& outR) {
        frame_start = frame_end;
        frame_end += kCyclesPerFrame;
        while (double(cpu.cycles) < frame_end) {
            if (!acia_rdrf && !keys.empty() && cpu.cycles >= keys.front().first) {
                acia_rx = keys.front().second; acia_rdrf = true; keys.pop_front();
            }
            uint16_t pc0 = cpu.pc;
            cpu.step();
            if (cpu.last_op == 0x3F && on_swi && cpu.pc != pc0 + 1) on_swi(pc0, cpu.a);
            if (cpu.stopped) break;
        }
        for (auto& e : esp) { e.ser_w(0, inL); e.ser_w(1, inR); }
        esp[0].ser_w(4, b_ser3[0]); esp[0].ser_w(5, b_ser3[1]);     // B SER3 of the previous frame
        esp[1].ser_w(4, a_ser3[0]); esp[1].ser_w(5, a_ser3[1]);     // A SER3 of the previous frame
        run_esp(0);
        run_esp(1);
        a_ser3[0] = esp[0].ser_r(6); a_ser3[1] = esp[0].ser_r(7);
        b_ser3[0] = esp[1].ser_r(6); b_ser3[1] = esp[1].ser_r(7);
        outL = esp[1].ser_r(2); outR = esp[1].ser_r(3);
        frames++;
    }
    void run_ms(double ms) {
        long n = long(ms * kFs / 1000.0);
        int16_t l, r;
        for (long i = 0; i < n && !cpu.stopped; i++) frame(0, 0, l, r);
    }
    // Battery RAM index of host address a ($4000-$7FFF): page 0 fixed at $4000, the selected page at $6000.
    size_t ram_index(uint16_t a) const {
        if (flat_ram) return size_t(a - 0x4000);
        return a < 0x6000 ? size_t(a - 0x4000) : size_t((latch1000 >> 6) & 3) * 0x2000u + size_t(a - 0x6000);
    }
    // RAM as the host sees it now, without side effects ($80-$FF internal RAM, $4000-$7FFF battery RAM)
    uint8_t peek(uint16_t a) const {
        if (a >= 0x4000 && a < 0x8000) return ram[ram_index(a)];
        if (a >= 0x80 && a < 0x100) return cpu.iram[a - 0x80];
        return 0;
    }
};

}  // namespace dp2
