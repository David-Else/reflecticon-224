// license:BSD-3-Clause
// copyright-holders:Aaron Giles (MAME m6800/m6801: cycle tables, timer/SCI/interrupt behaviour)
/*
 * hd6303.hpp - HD6303 / MC6801-6803 host CPU core, header-only, plain C++17.
 *
 * Written for the Ensoniq DP/2 (HD6303) and DP/4 (6801/6803) emulators. The instruction set,
 * flags and on-chip peripherals follow MAME's src/devices/cpu/m6800/{6800ops.hxx,m6801.cpp}
 * (BSD-3-Clause, copyright Aaron Giles); the cycle tables are MAME's cycles_63701 (HD6301/6303)
 * and cycles_6803 (MC6801/6803). This file is a re-implementation, not a copy: one switch, no MAME
 * device plumbing. 2026-12-01.
 *
 * Model:
 *  - Variant::HD6303: adds XGDX, SLP, AIM/OIM/EIM/TIM; an undefined opcode takes the TRAP vector ($FFEE).
 *  - Variant::MC6801: 6801/6803 instruction set only; an undefined opcode stops the core (error()).
 *  - On-chip registers $00-$1F: ports 1-4 (DDR + data), timer (TCSR, free-running counter, OCR, ICR),
 *    SCI (RMCR, TRCSR, RDR, TDR), RAM control $14. Internal RAM $80-$FF (128 bytes) while RAME
 *    (RAMCR bit 6) is set. Everything else goes to the Bus.
 *  - Interrupts: NMI (edge), IRQ1 (level, from the bus), then the internal IRQ2 sources in MAME's
 *    priority order ICI > OCI > TOI > SCI, TRAP and SWI. Entry costs 12 cycles (4 after WAI/SLP).
 *    CLI/TAP that clear I delay the first IRQ check by one instruction (as MAME).
 *  - Timer: the counter advances by each instruction's cycle count; OCF sets when the counter passes
 *    OCR, TOF when it wraps. Flag clearing needs a TCSR read first (flags set after that read stay).
 *  - SCI: byte-level. Received bytes are queued with an arrival time in E cycles (sci_rx_push); the
 *    transmitter hands each byte to Bus::sci_tx after one character time (sci_char_cycles). The receive
 *    queue is a fixed ring (RxRing, 1024 bytes; a byte pushed when it is full is dropped), so a machine
 *    can run on a real-time audio thread without allocating (2026-12-01, for the Reflecticon kit).
 *  - Not modelled: port 3 handshake (IS3), STBY/standby RAM retention, mode pins (expanded mode
 *    assumed: the bus sees every address outside $00-$1F and the enabled internal RAM).
 *
 * The Bus type must provide:
 *   uint8_t read(uint16_t a);  void write(uint16_t a, uint8_t v);
 *   uint8_t port_in(int port);                        // pin levels of port 1..4 (input bits)
 *   void port_out(int port, uint8_t data, uint8_t ddr);
 *   void sci_tx(uint8_t byte);
 *   bool irq1();                                      // external IRQ line level (true = asserted)
 */
#pragma once
#include <cstdint>
#include <cstdio>
#include <utility>

namespace hd6303 {

enum class Variant { HD6303, MC6801 };

// The SCI receive queue: (arrival cycle, byte) pairs in a fixed ring, with the std::deque members the
// cores and tools use. No allocation; push on a full ring drops the byte and returns false.
class RxRing {
public:
    static constexpr unsigned kSize = 1024;
    using value_type = std::pair<uint64_t, uint8_t>;
    bool empty() const { return r_ == w_; }
    unsigned size() const { return w_ - r_; }
    const value_type& front() const { return q_[r_ % kSize]; }
    const value_type& back() const { return q_[(w_ - 1) % kSize]; }
    void pop_front() { if (r_ != w_) r_++; }
    bool emplace_back(uint64_t at, uint8_t byte) {
        if (w_ - r_ >= kSize) return false;
        q_[w_ % kSize] = {at, byte};
        w_++;
        return true;
    }
    void clear() { r_ = w_ = 0; }
private:
    value_type q_[kSize] = {};
    unsigned r_ = 0, w_ = 0;
};

// MAME cycles_63701 (HD6301/6303); XX entries (undefined) are 4 there, here 4 as well.
static constexpr uint8_t kCycles6303[256] = {
    4, 1, 4, 4, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 4, 4, 4, 4, 1, 1, 2, 2, 4, 1, 4, 4, 4, 4,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    1, 1, 3, 3, 1, 1, 4, 4, 4, 5, 1,10, 5, 7, 9,12,
    1, 4, 4, 1, 1, 4, 1, 1, 1, 1, 1, 4, 1, 1, 4, 1,
    1, 4, 4, 1, 1, 4, 1, 1, 1, 1, 1, 4, 1, 1, 4, 1,
    6, 7, 7, 6, 6, 7, 6, 6, 6, 6, 6, 5, 6, 4, 3, 5,
    6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 4, 6, 4, 3, 5,
    2, 2, 2, 3, 2, 2, 2, 4, 2, 2, 2, 2, 3, 5, 3, 4,
    3, 3, 3, 4, 3, 3, 3, 3, 3, 3, 3, 3, 4, 5, 4, 4,
    4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5,
    4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 6, 5, 5,
    2, 2, 2, 3, 2, 2, 2, 4, 2, 2, 2, 2, 3, 4, 3, 4,
    3, 3, 3, 4, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4,
    4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5,
    4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5,
};
// MAME cycles_6803 (MC6801/6803).
static constexpr uint8_t kCycles6801[256] = {
    4, 2, 4, 4, 3, 3, 2, 2, 3, 3, 2, 2, 2, 2, 2, 2,
    2, 2, 4, 4, 4, 4, 2, 2, 4, 2, 4, 2, 4, 4, 4, 4,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 4, 4, 3, 3, 3, 3, 5, 5, 3,10, 4,10, 9,12,
    2, 4, 4, 2, 2, 4, 2, 2, 2, 2, 2, 4, 2, 2, 4, 2,
    2, 4, 4, 2, 2, 4, 2, 2, 2, 2, 2, 4, 2, 2, 4, 2,
    6, 4, 4, 6, 6, 4, 6, 6, 6, 6, 6, 4, 6, 6, 3, 6,
    6, 4, 4, 6, 6, 4, 6, 6, 6, 6, 6, 4, 6, 6, 3, 6,
    2, 2, 2, 4, 2, 2, 2, 2, 2, 2, 2, 2, 4, 6, 3, 3,
    3, 3, 3, 5, 3, 3, 3, 3, 3, 3, 3, 3, 5, 5, 4, 4,
    4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 4, 6, 6, 5, 5,
    4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 4, 6, 6, 5, 5,
    2, 2, 2, 4, 2, 2, 2, 2, 2, 2, 2, 2, 3, 4, 3, 3,
    3, 3, 3, 5, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4,
    4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5,
    4, 4, 4, 6, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5,
};

enum : uint8_t { fC = 0x01, fV = 0x02, fZ = 0x04, fN = 0x08, fI = 0x10, fH = 0x20 };

// TCSR bits
enum : uint8_t { OLVL = 0x01, IEDG = 0x02, ETOI = 0x04, EOCI = 0x08, EICI = 0x10, TOF = 0x20, OCF = 0x40, ICF = 0x80 };
// TRCSR bits
enum : uint8_t { WU = 0x01, TE = 0x02, TIE = 0x04, RE = 0x08, RIE = 0x10, TDRE = 0x20, ORFE = 0x40, RDRF = 0x80 };

template <class Bus>
class Cpu {
public:
    // registers (public for tracing and test harnesses)
    uint8_t a = 0, b = 0, cc = 0xD0;
    uint16_t x = 0, sp = 0, pc = 0;
    uint64_t cycles = 0;        // E cycles since reset
    uint64_t steps = 0;         // instructions executed
    uint8_t last_op = 0;        // opcode of the last instruction executed
    bool stopped = false;       // an undefined opcode in MC6801 mode
    bool bare = false;          // validation mode: every access goes to the Bus, no interrupts or peripherals
    char why[96] = {0};

    // on-chip state
    uint8_t ddr[4] = {0, 0, 0, 0}, pdata[4] = {0, 0, 0, 0};
    uint8_t tcsr = 0, tcsr_seen = 0;                // tcsr_seen: flags present at the last TCSR read
    uint16_t counter = 0, ocr = 0xFFFF, icr = 0;
    uint8_t latch09 = 0;
    uint8_t rmcr = 0, trcsr = TDRE, rdr = 0, tdr = 0;
    bool trcsr_seen_rdrf = false, trcsr_seen_orfe = false, trcsr_seen_tdre = false;
    uint8_t ramcr = 0x40;
    uint8_t iram[128] = {0};
    int sci_char_cycles = 640;  // one 10-bit character; 640 E cycles = MIDI at E = 2 MHz
    RxRing sci_rxq;             // (arrival cycle, byte), fixed ring

    Cpu(Bus& bus, Variant v) : bus_(bus), var_(v), cyc_(v == Variant::HD6303 ? kCycles6303 : kCycles6801) {}

    void reset() {
        for (int i = 0; i < 4; i++) ddr[i] = 0;
        tcsr = tcsr_seen = 0; counter = 0; ocr = 0xFFFF; latch09 = 0;
        rmcr = 0; trcsr = TDRE; tx_busy_ = false;
        trcsr_seen_rdrf = trcsr_seen_orfe = trcsr_seen_tdre = false;
        ramcr |= 0x40;
        cc = 0xC0 | fI;
        wai_ = slp_ = false; nmi_pending_ = false; inhibit_ = false;
        stopped = false;
        pc = rd16(0xFFFE);
        for (int p = 0; p < 4; p++) bus_.port_out(p + 1, pdata[p], ddr[p]);
    }

    void nmi() { nmi_pending_ = true; }
    bool sci_rx_push(uint8_t byte, uint64_t at_cycle) { return sci_rxq.emplace_back(at_cycle, byte); }
    // Input capture pin edge (port 2 bit 0) of the configured polarity.
    void input_capture() { icr = counter; tcsr |= ICF; }

    uint8_t d_hi() const { return a; }
    uint16_t d() const { return uint16_t(a << 8 | b); }
    void set_d(uint16_t v) { a = uint8_t(v >> 8); b = uint8_t(v); }

    // Execute one instruction (or take one interrupt, or idle one cycle in WAI/SLP).
    // Returns the number of E cycles used.
    int step() {
        if (stopped) return 1;
        if (bare) { int m = execute(); cycles += uint64_t(m); return m; }
        int n = 0;
        if (inhibit_) inhibit_ = false;
        else n = check_interrupts();
        if (n) { advance(n); return n; }
        if (wai_ || slp_) { advance(1); return 1; }
        n = execute();
        advance(n);
        return n;
    }

    // memory access as the CPU sees it (internal registers / RAM first)
    uint8_t rd(uint16_t ad) {
        if (bare) return bus_.read(ad);
        if (ad < 0x20) return io_r(ad);
        if (ad >= 0x80 && ad < 0x100 && (ramcr & 0x40)) return iram[ad - 0x80];
        return bus_.read(ad);
    }
    void wr(uint16_t ad, uint8_t v) {
        if (bare) { bus_.write(ad, v); return; }
        if (ad < 0x20) { io_w(ad, v); return; }
        if (ad >= 0x80 && ad < 0x100 && (ramcr & 0x40)) { iram[ad - 0x80] = v; return; }
        bus_.write(ad, v);
    }
    uint16_t rd16(uint16_t ad) { uint16_t h = rd(ad); return uint16_t(h << 8 | rd(uint16_t(ad + 1))); }  // high byte first
    void wr16(uint16_t ad, uint16_t v) { wr(ad, uint8_t(v >> 8)); wr(uint16_t(ad + 1), uint8_t(v)); }

    bool waiting() const { return wai_ || slp_; }

private:
    Bus& bus_;
    Variant var_;
    const uint8_t* cyc_;
    bool wai_ = false, slp_ = false, nmi_pending_ = false, inhibit_ = false;
    bool tx_busy_ = false;
    uint64_t tx_done_ = 0;
    uint8_t tx_byte_ = 0;

    // ---- on-chip registers ------------------------------------------------
    uint8_t io_r(uint16_t ad) {
        switch (ad) {
        case 0x00: return ddr[0];
        case 0x01: return ddr[1];
        case 0x04: return ddr[2];
        case 0x05: return ddr[3];
        case 0x02: return port_read(0);
        case 0x03: return port_read(1);
        case 0x06: return port_read(2);
        case 0x07: return port_read(3);
        case 0x08: tcsr_seen = tcsr; return tcsr;
        case 0x09:
            if (tcsr_seen & TOF) { tcsr &= ~TOF; tcsr_seen &= ~TOF; }
            latch_lo_ = uint8_t(counter);
            return uint8_t(counter >> 8);
        case 0x0A: return latch_lo_;
        case 0x0B: return uint8_t(ocr >> 8);
        case 0x0C: return uint8_t(ocr);
        case 0x0D:
            if (tcsr_seen & ICF) { tcsr &= ~ICF; tcsr_seen &= ~ICF; }
            return uint8_t(icr >> 8);
        case 0x0E: return uint8_t(icr);
        case 0x0F: return 0;
        case 0x10: return rmcr;
        case 0x11:
            trcsr_seen_rdrf = trcsr & RDRF; trcsr_seen_orfe = trcsr & ORFE; trcsr_seen_tdre = trcsr & TDRE;
            return trcsr;
        case 0x12:
            if (trcsr_seen_orfe) { trcsr &= ~ORFE; trcsr_seen_orfe = false; }
            if (trcsr_seen_rdrf) { trcsr &= ~RDRF; trcsr_seen_rdrf = false; }
            return rdr;
        case 0x13: return tdr;
        case 0x14: return ramcr | 0x3F;
        default: return 0xFF;
        }
    }
    void io_w(uint16_t ad, uint8_t v) {
        switch (ad) {
        case 0x00: ddr[0] = v; bus_.port_out(1, pdata[0], ddr[0]); break;
        case 0x01: ddr[1] = v; bus_.port_out(2, pdata[1], ddr[1]); break;
        case 0x04: ddr[2] = v; bus_.port_out(3, pdata[2], ddr[2]); break;
        case 0x05: ddr[3] = v; bus_.port_out(4, pdata[3], ddr[3]); break;
        case 0x02: pdata[0] = v; bus_.port_out(1, v, ddr[0]); break;
        case 0x03: pdata[1] = v; bus_.port_out(2, v, ddr[1]); break;
        case 0x06: pdata[2] = v; bus_.port_out(3, v, ddr[2]); break;
        case 0x07: pdata[3] = v; bus_.port_out(4, v, ddr[3]); break;
        case 0x08: tcsr = uint8_t((tcsr & 0xE0) | (v & 0x1F)); tcsr_seen &= tcsr; break;
        case 0x09: latch09 = v; counter = 0xFFF8; break;
        case 0x0A: counter = uint16_t(latch09 << 8 | v); break;
        case 0x0B:
            if (tcsr_seen & OCF) { tcsr &= ~OCF; tcsr_seen &= ~OCF; }
            ocr = uint16_t((ocr & 0x00FF) | v << 8); break;
        case 0x0C:
            if (tcsr_seen & OCF) { tcsr &= ~OCF; tcsr_seen &= ~OCF; }
            ocr = uint16_t((ocr & 0xFF00) | v); break;
        case 0x10: rmcr = v & 0x0F; break;
        case 0x11: trcsr = uint8_t((trcsr & 0xE0) | (v & 0x1F)); break;
        case 0x13:
            if (trcsr_seen_tdre) { trcsr &= ~TDRE; trcsr_seen_tdre = false; }
            tdr = v; break;
        case 0x14: ramcr = v & 0xC0; break;
        default: break;
        }
    }
    uint8_t latch_lo_ = 0;
    uint8_t port_read(int p) {
        uint8_t pins = bus_.port_in(p + 1);
        return uint8_t((pdata[p] & ddr[p]) | (pins & ~ddr[p]));
    }

    // ---- time: timer and SCI ---------------------------------------------
    void advance(int n) {
        uint16_t old = counter;
        cycles += uint64_t(n);
        counter = uint16_t(old + n);
        // OCF: the counter reached OCR somewhere in (old, old + n]
        if (uint16_t(ocr - old - 1) < uint16_t(n)) {
            tcsr |= OCF;
            if (ddr[1] & 0x02) {
                pdata[1] = uint8_t((pdata[1] & ~0x02) | ((tcsr & OLVL) << 1));
                bus_.port_out(2, pdata[1], ddr[1]);
            }
        }
        if (uint32_t(old) + uint32_t(n) > 0xFFFF) tcsr |= TOF;
        // SCI receive
        if (!sci_rxq.empty() && cycles >= sci_rxq.front().first) {
            uint8_t byte = sci_rxq.front().second;
            sci_rxq.pop_front();
            if (trcsr & RE) {
                if (trcsr & RDRF) trcsr |= ORFE;
                else { rdr = byte; trcsr |= RDRF; }
            }
        }
        // SCI transmit
        if (tx_busy_ && cycles >= tx_done_) { tx_busy_ = false; bus_.sci_tx(tx_byte_); }
        if (!tx_busy_ && (trcsr & TE) && !(trcsr & TDRE)) {
            tx_byte_ = tdr; tx_busy_ = true; tx_done_ = cycles + uint64_t(sci_char_cycles);
            trcsr |= TDRE;
        }
    }

    // ---- interrupts --------------------------------------------------------
    int enter(uint16_t vec) {
        int n;
        if (wai_) { n = 4; wai_ = false; }
        else {
            push16(pc); push16(x); push(a); push(b); push(cc);
            n = 12;
        }
        slp_ = false;
        cc |= fI;
        pc = rd16(vec);
        return n;
    }
    int check_interrupts() {
        if (nmi_pending_) { nmi_pending_ = false; return enter(0xFFFC); }
        if (bus_.irq1()) {
            slp_ = false;
            if (!(cc & fI)) return enter(0xFFF8);
            return 0;
        }
        uint16_t vec = 0;
        if ((tcsr & (EICI | ICF)) == (EICI | ICF)) vec = 0xFFF6;
        else if ((tcsr & (EOCI | OCF)) == (EOCI | OCF)) vec = 0xFFF4;
        else if ((tcsr & (ETOI | TOF)) == (ETOI | TOF)) vec = 0xFFF2;
        else if (((trcsr & (RIE | RDRF)) == (RIE | RDRF)) || ((trcsr & (RIE | ORFE)) == (RIE | ORFE)) ||
                 ((trcsr & (TIE | TDRE)) == (TIE | TDRE))) vec = 0xFFF0;
        if (vec) {
            slp_ = false;
            if (!(cc & fI)) return enter(vec);
        }
        return 0;
    }

    // ---- helpers -----------------------------------------------------------
    void push(uint8_t v) { wr(sp, v); sp--; }
    uint8_t pull() { sp++; return rd(sp); }
    void push16(uint16_t v) { push(uint8_t(v)); push(uint8_t(v >> 8)); }
    uint16_t pull16() { uint16_t h = pull(); return uint16_t(h << 8 | pull()); }
    uint8_t fetch() { return rd(pc++); }
    uint16_t fetch16() { uint16_t h = fetch(); return uint16_t(h << 8 | fetch()); }

    void setf(uint8_t m, bool c) { cc = c ? (cc | m) : (cc & ~m); }
    void nz8(uint8_t r) { setf(fN, r & 0x80); setf(fZ, r == 0); }
    void nz16(uint16_t r) { setf(fN, r & 0x8000); setf(fZ, r == 0); }
    uint8_t add8(uint8_t p, uint8_t q, int c) {
        unsigned r = unsigned(p) + q + c;
        setf(fH, (p ^ q ^ r) & 0x10); nz8(uint8_t(r));
        setf(fV, (~(p ^ q) & (p ^ r)) & 0x80); setf(fC, r & 0x100);
        return uint8_t(r);
    }
    uint8_t sub8(uint8_t p, uint8_t q, int c) {
        unsigned r = unsigned(p) - q - c;
        nz8(uint8_t(r)); setf(fV, ((p ^ q) & (p ^ r)) & 0x80); setf(fC, r & 0x100);
        return uint8_t(r);
    }
    uint16_t add16(uint16_t p, uint16_t q) {
        uint32_t r = uint32_t(p) + q;
        nz16(uint16_t(r)); setf(fV, (~(p ^ q) & (p ^ r)) & 0x8000); setf(fC, r & 0x10000);
        return uint16_t(r);
    }
    uint16_t sub16(uint16_t p, uint16_t q) {
        uint32_t r = uint32_t(p) - q;
        nz16(uint16_t(r)); setf(fV, ((p ^ q) & (p ^ r)) & 0x8000); setf(fC, r & 0x10000);
        return uint16_t(r);
    }
    uint8_t logic(uint8_t r) { nz8(r); cc &= ~fV; return r; }
    void nvc_shift() { setf(fV, bool(cc & fN) != bool(cc & fC)); }

    // read-modify-write group by low nibble (0 NEG, 3 COM, 4 LSR, 6 ROR, 7 ASR, 8 ASL, 9 ROL, A DEC, C INC, D TST, F CLR)
    bool rmw(int k, uint8_t v, uint8_t& r) {
        switch (k) {
        case 0x0: r = sub8(0, v, 0); return true;
        case 0x3: r = uint8_t(~v); logic(r); cc |= fC; return true;
        case 0x4: setf(fC, v & 1); r = uint8_t(v >> 1); nz8(r); nvc_shift(); return true;
        case 0x6: { bool c = cc & fC; setf(fC, v & 1); r = uint8_t((v >> 1) | (c ? 0x80 : 0)); nz8(r); nvc_shift(); return true; }
        case 0x7: setf(fC, v & 1); r = uint8_t((v >> 1) | (v & 0x80)); nz8(r); nvc_shift(); return true;
        case 0x8: setf(fC, v & 0x80); r = uint8_t(v << 1); nz8(r); nvc_shift(); return true;
        case 0x9: { bool c = cc & fC; setf(fC, v & 0x80); r = uint8_t((v << 1) | (c ? 1 : 0)); nz8(r); nvc_shift(); return true; }
        case 0xA: r = uint8_t(v - 1); nz8(r); setf(fV, v == 0x80); return true;
        case 0xC: r = uint8_t(v + 1); nz8(r); setf(fV, v == 0x7F); return true;
        case 0xD: logic(v); cc &= ~fC; r = v; return false;
        case 0xF: cc = uint8_t((cc & ~(fN | fV | fC)) | fZ); r = 0; return true;
        default: return false;
        }
    }
    bool rmw_valid(int k) const { return k == 0 || k == 3 || k == 4 || k == 6 || k == 7 || k == 8 || k == 9 || k == 0xA || k == 0xC || k == 0xD || k == 0xF; }

    bool cond(int k) const {
        bool c = cc & fC, z = cc & fZ, n = cc & fN, v = cc & fV;
        switch (k) {
        case 0x0: return true;  case 0x1: return false;
        case 0x2: return !(c || z); case 0x3: return c || z;
        case 0x4: return !c; case 0x5: return c;
        case 0x6: return !z; case 0x7: return z;
        case 0x8: return !v; case 0x9: return v;
        case 0xA: return !n; case 0xB: return n;
        case 0xC: return n == v; case 0xD: return n != v;
        case 0xE: return !z && n == v; default: return z || n != v;
        }
    }

    int illegal(uint8_t op) {
        if (var_ == Variant::HD6303) {
            // TRAP: stacks the address of the undefined opcode
            pc--;
            push16(pc); push16(x); push(a); push(b); push(cc);
            cc |= fI;
            pc = rd16(0xFFEE);
            return cyc_[op];
        }
        std::snprintf(why, sizeof why, "undefined opcode %02X at %04X", op, uint16_t(pc - 1));
        stopped = true;
        return cyc_[op];
    }

    // 8-bit accumulator op k (low nibble of $8x-$Fx: 0 SUB 1 CMP 2 SBC 4 AND 5 BIT 6 LDA 8 EOR 9 ADC A ORA B ADD)
    void acc_op(int k, uint8_t& acc, uint8_t v) {
        switch (k) {
        case 0x0: acc = sub8(acc, v, 0); break;
        case 0x1: sub8(acc, v, 0); break;
        case 0x2: acc = sub8(acc, v, cc & fC); break;
        case 0x4: acc = logic(acc & v); break;
        case 0x5: logic(acc & v); break;
        case 0x6: acc = logic(v); break;
        case 0x8: acc = logic(acc ^ v); break;
        case 0x9: acc = add8(acc, v, cc & fC); break;
        case 0xA: acc = logic(acc | v); break;
        case 0xB: acc = add8(acc, v, 0); break;
        default: break;
        }
    }

    int execute() {
        uint8_t op = fetch();
        last_op = op;
        steps++;
        int n = cyc_[op];
        const bool h63 = var_ == Variant::HD6303;
        switch (op >> 4) {
        case 0x0:
            switch (op) {
            case 0x01: break;
            case 0x04: { uint16_t t = d(); setf(fC, t & 1); t >>= 1; set_d(t); cc &= ~fN; setf(fZ, t == 0); setf(fV, cc & fC); break; }
            case 0x05: { uint16_t t = d(); setf(fC, t & 0x8000); t = uint16_t(t << 1); set_d(t); nz16(t); nvc_shift(); break; }
            case 0x06: { bool was = cc & fI; cc = uint8_t(0xC0 | (a & 0x3F)); (void)was; inhibit_ = true; break; }
            case 0x07: a = uint8_t(cc | 0xC0); break;
            case 0x08: x++; setf(fZ, x == 0); break;
            case 0x09: x--; setf(fZ, x == 0); break;
            case 0x0A: cc &= ~fV; break;
            case 0x0B: cc |= fV; break;
            case 0x0C: cc &= ~fC; break;
            case 0x0D: cc |= fC; break;
            case 0x0E: if (cc & fI) inhibit_ = true; cc &= ~fI; break;
            case 0x0F: cc |= fI; break;
            default: return illegal(op);
            }
            return n;
        case 0x1:
            switch (op) {
            case 0x10: a = sub8(a, b, 0); break;
            case 0x11: sub8(a, b, 0); break;
            case 0x16: b = logic(a); break;
            case 0x17: a = logic(b); break;
            case 0x18: if (!h63) return illegal(op); { uint16_t t = x; x = d(); set_d(t); } break;
            case 0x19: {
                uint8_t msn = a & 0xF0, lsn = a & 0x0F; unsigned cf = 0;
                if (lsn > 9 || (cc & fH)) cf |= 0x06;
                if (msn > 0x80 && lsn > 9) cf |= 0x60;
                if (msn > 0x90 || (cc & fC)) cf |= 0x60;
                unsigned t = cf + a;
                cc &= ~(fN | fZ | fV); nz8(uint8_t(t)); if (t & 0x100) cc |= fC;
                a = uint8_t(t); break;
            }
            case 0x1A: if (!h63) return illegal(op); slp_ = true; break;
            case 0x1B: a = add8(a, b, 0); break;
            default: return illegal(op);
            }
            return n;
        case 0x2: {
            int8_t off = int8_t(fetch());
            if (cond(op & 15)) pc = uint16_t(pc + off);
            return n;
        }
        case 0x3:
            switch (op) {
            case 0x30: x = uint16_t(sp + 1); break;
            case 0x31: sp++; break;
            case 0x32: a = pull(); break;
            case 0x33: b = pull(); break;
            case 0x34: sp--; break;
            case 0x35: sp = uint16_t(x - 1); break;
            case 0x36: push(a); break;
            case 0x37: push(b); break;
            case 0x38: x = pull16(); break;
            case 0x39: pc = pull16(); break;
            case 0x3A: x = uint16_t(x + b); break;
            case 0x3B: cc = uint8_t(pull() | 0xC0); b = pull(); a = pull(); x = pull16(); pc = pull16(); break;
            case 0x3C: push16(x); break;
            case 0x3D: { uint16_t t = uint16_t(a * b); set_d(t); setf(fC, t & 0x80); break; }
            case 0x3E: push16(pc); push16(x); push(a); push(b); push(cc); wai_ = true; break;
            case 0x3F: push16(pc); push16(x); push(a); push(b); push(cc); cc |= fI; pc = rd16(0xFFFA); break;
            }
            return n;
        case 0x4: case 0x5: {
            int k = op & 15;
            if (!rmw_valid(k)) return illegal(op);
            uint8_t& r8 = (op & 0x10) ? b : a;
            uint8_t r;
            if (rmw(k, r8, r)) r8 = r;
            return n;
        }
        case 0x6: case 0x7: {
            int k = op & 15;
            bool ix = !(op & 0x10);
            if (h63 && (k == 1 || k == 2 || k == 5 || k == 0xB)) {
                uint8_t imm = fetch();
                uint16_t ea = ix ? uint16_t(x + fetch()) : fetch();   // 6303: $6x indexed, $7x direct
                uint8_t v = rd(ea), r = 0;
                switch (k) { case 1: r = v & imm; break; case 2: r = v | imm; break; case 5: r = v ^ imm; break; default: r = v & imm; break; }
                logic(r);
                if (k != 0xB) wr(ea, r);
                return n;
            }
            uint16_t ea = ix ? uint16_t(x + fetch()) : fetch16();
            if (k == 0xE) { pc = ea; return n; }
            if (!rmw_valid(k)) return illegal(op);
            uint8_t r;
            if (rmw(k, rd(ea), r)) wr(ea, r);
            return n;
        }
        default: break;
        }
        // $80-$FF: accumulator / 16-bit groups
        int mode = (op >> 4) & 3;     // 0 imm, 1 dir, 2 idx, 3 ext
        bool accB = op & 0x40;
        int k = op & 15;
        uint8_t& acc = accB ? b : a;
        auto ea_of = [&]() -> uint16_t {
            switch (mode) { case 1: return fetch(); case 2: return uint16_t(x + fetch()); default: return fetch16(); }
        };
        // 16-bit and special cases first
        if (!accB) {
            switch (k) {
            case 0x3: { uint16_t v = mode == 0 ? fetch16() : rd16(ea_of()); set_d(sub16(d(), v)); return n; }   // SUBD
            case 0xC: { uint16_t v = mode == 0 ? fetch16() : rd16(ea_of()); sub16(x, v); return n; }            // CPX
            case 0xD:
                if (mode == 0) { int8_t off = int8_t(fetch()); push16(pc); pc = uint16_t(pc + off); return n; } // BSR
                { uint16_t ea = ea_of(); push16(pc); pc = ea; return n; }                                        // JSR
            case 0xE: { uint16_t v = mode == 0 ? fetch16() : rd16(ea_of()); sp = v; nz16(v); cc &= ~fV; return n; } // LDS
            case 0xF:
                if (mode == 0) return illegal(op);
                { uint16_t ea = ea_of(); wr16(ea, sp); nz16(sp); cc &= ~fV; return n; }                          // STS
            case 0x7:
                if (mode == 0) return illegal(op);
                { uint16_t ea = ea_of(); wr(ea, a); logic(a); return n; }                                        // STAA
            default: break;
            }
        } else {
            switch (k) {
            case 0x3: { uint16_t v = mode == 0 ? fetch16() : rd16(ea_of()); set_d(add16(d(), v)); return n; }   // ADDD
            case 0xC: { uint16_t v = mode == 0 ? fetch16() : rd16(ea_of()); set_d(v); nz16(v); cc &= ~fV; return n; } // LDD
            case 0xD:
                if (mode == 0) return illegal(op);
                { uint16_t ea = ea_of(); uint16_t v = d(); wr16(ea, v); nz16(v); cc &= ~fV; return n; }          // STD
            case 0xE: { uint16_t v = mode == 0 ? fetch16() : rd16(ea_of()); x = v; nz16(v); cc &= ~fV; return n; } // LDX
            case 0xF:
                if (mode == 0) return illegal(op);
                { uint16_t ea = ea_of(); wr16(ea, x); nz16(x); cc &= ~fV; return n; }                            // STX
            case 0x7:
                if (mode == 0) return illegal(op);
                { uint16_t ea = ea_of(); wr(ea, b); logic(b); return n; }                                        // STAB
            default: break;
            }
        }
        uint8_t v = mode == 0 ? fetch() : rd(ea_of());
        acc_op(k, acc, v);
        return n;
    }
};

}  // namespace hd6303
