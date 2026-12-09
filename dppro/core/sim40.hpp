// MC68340 SIM40 on-chip modules, as far as the DP Pro OS 1.10 uses them.
//
// Written for this project from the MC68340 register layout. MAME's 68340 files
// (BSD-3, David Haywood / Joakim Larsson Edstrom) were read as a cross-check of offsets
// and bit names; no code was copied.
//
// Layout (offsets from MBAR, $F00000 in the DP Pro):
//   $000-$07F SIM: MCR $00, SYNCR $04, AVR $06, RSR $07, PORTA $11, DDRA $13, PPARA1 $15,
//             PPARA2 $17, PORTB $19, PORTB1 $1B, DDRB $1D, PPARB $1F, SWIV $20, SYPCR $21,
//             PICR $22, PITR $24, SWSR $27, chip selects $40-$5F (AM, BA per CS0-CS3)
//   $600 / $640 timer 1 / 2: MCR $0, IR $4, CR $6, SR $8, CNTR $A, PREL1 $C, PREL2 $E, COM $10
//   $700 serial (MC68681-style DUART): MCR $0, ILR $4, IVR $5, MR1A $10, SRA/CSRA $11, CRA $12,
//        RBA/TBA $13, IPCR/ACR $14, ISR/IER $15, MR1B $18, SRB/CSRB $19, CRB $1A, RBB/TBB $1B,
//        IP/OPCR $1D, OP set $1E, OP reset $1F, MR2A $20, MR2B $21
//   $780 / $7A0 DMA channel 1 / 2: MCR $0, IR $4, CCR $8, CSR $A, FCR $B, SAR $C, DAR $10, BTC $14
//
// Status tags as in the notes: [V] seen in the DP Pro code, [G] general 68340 knowledge not yet
// checked against this unit.
#pragma once
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

namespace dppro {

// ---------------------------------------------------------------- timer module
struct Timer340 {
	uint16_t mcr = 0x0080, ir = 0x000f, cr = 0, sr = 0x00ff, cntr = 0, prel1 = 0xffff, prel2 = 0xffff, com = 0;
	bool on = false;
	uint32_t acc = 0; // system clocks not yet turned into counter clocks
	bool tout = false;
	unsigned timeouts = 0;
	std::function<void(bool)> on_tout; // TOUT pin level changes
	void set_tout(bool t) { if (t != tout) { tout = t; if (on_tout) on_tout(t); } }

	int irq_level() const { return (sr & 0x8000) ? (ir >> 8) & 7 : 0; }
	uint8_t vector() const { return ir & 0xff; }
	void update_irq() {
		bool p = ((sr & 0x4000) && (cr & 0x4000)) || ((sr & 0x2000) && (cr & 0x2000)) ||
		         ((sr & 0x1000) && (cr & 0x1000));
		sr = p ? (sr | 0x8000) : (sr & ~0x8000);
	}
	// system clocks per counter clock: fsys/2 directly (PCLK=0) or through the prescaler tap [G]
	uint32_t divider() const {
		if (!(cr & 0x0400)) return 2;
		static const uint16_t tap[8] = {256, 2, 4, 8, 16, 32, 64, 128};
		return 2u * tap[(cr >> 5) & 7];
	}
	uint16_t r16(unsigned off) const {
		switch (off) {
		case 0x0: return mcr;
		case 0x4: return ir;
		case 0x6: return cr;
		case 0x8: return sr;
		case 0xa: return cntr;
		case 0xc: return prel1;
		case 0xe: return prel2;
		case 0x10: return com;
		}
		return 0;
	}
	void w16(unsigned off, uint16_t v, uint16_t mask) {
		auto m = [&](uint16_t &r) { r = (r & ~mask) | (v & mask); };
		switch (off) {
		case 0x0: m(mcr); break;
		case 0x4: m(ir); break;
		case 0x6:
			m(cr);
			if (!(cr & 0x8000)) { // software reset active
				on = false;
				sr = (sr & 0x7000) | 0x00ff; // flags stay until cleared [G]
				cntr = 0;
				if ((cr & 3) == 3) set_tout(true);
				if ((cr & 3) == 2 || (cr & 3) == 1) set_tout(false);
			} else if ((cr & 0x0200) && !on) {
				on = true;
				acc = 0;
				cntr = prel1;
				sr |= 0x0400;
			} else if (!(cr & 0x0200)) {
				on = false;
				sr &= ~0x0400;
			}
			break;
		case 0x8: sr &= ~(v & mask & 0x7000); break; // write 1 to clear TO/TG/TC
		case 0xa: break;
		case 0xc: m(prel1); break;
		case 0xe: m(prel2); break;
		case 0x10: m(com); break;
		}
		update_irq();
	}
	void tick(uint32_t clocks) {
		if (!on || (cr & 0x0100)) return; // TIN clock not modelled
		acc += clocks;
		uint32_t d = divider();
		while (acc >= d) {
			acc -= d;
			if (cntr == com) sr |= 0x0100; else sr &= ~0x0100;
			if (cntr == 0 || --cntr == 0) {
				// timeout: ICOC mode reloads PREL1 and flags TO [G]
				sr |= 0x4000;
				timeouts++;
				if ((cr & 3) == 1) set_tout(!tout);
				cntr = prel1;
			}
			if (cntr == com && (cr & 0x1000)) sr |= 0x1000;
		}
		update_irq();
	}
};

// ---------------------------------------------------------------- serial module
// A channel's receive queue: at most 64 bytes held (receive() drops the rest), in a fixed ring, so receiving
// never allocates (the plugin runs the machine on the audio thread).
struct RxFifo {
	uint8_t b[64] = {};
	uint8_t head = 0, n = 0;
	bool empty() const { return n == 0; }
	size_t size() const { return n; }
	void clear() { head = 0; n = 0; }
	uint8_t front() const { return b[head]; }
	void pop_front() { head = (uint8_t)((head + 1) & 63); n--; }
	void push_back(uint8_t v) { if (n < 64) { b[(head + n) & 63] = v; n++; } }
};

struct Duart340 {
	struct Chan {
		uint8_t mr1 = 0, mr2 = 0, csr = 0, sr = 0x00;
		bool rx_en = false, tx_en = false;
		RxFifo rx;
		int tx_busy = 0;     // system clocks until the shifter is empty
		bool tx_hold = false; // byte waiting in the holding register
		uint8_t tx_byte = 0;
	} ch[2];
	uint8_t mcr_hi = 0x00, mcr_lo = 0x00, ilr = 0, ivr = 0x0f, acr = 0, ier = 0, opcr = 0, op = 0;
	uint8_t ip = 0x00;
	uint32_t byte_clocks = 16000000 / 3125; // 10 bits at 31250 baud by default
	std::function<void(int, uint8_t)> on_tx; // (channel, byte)
	std::function<void(uint8_t, uint8_t)> on_op; // (new OP, changed bits)

	uint8_t isr() const {
		uint8_t v = 0;
		const Chan &a = ch[0], &b = ch[1];
		if (a.tx_en && !a.tx_hold) v |= 0x01;
		if (!a.rx.empty()) v |= 0x02;
		if (b.tx_en && !b.tx_hold) v |= 0x10;
		if (!b.rx.empty()) v |= 0x20;
		// bit 3 reads 0: crystal oscillator running (the OS waits for it, $1CD8) [V use]
		return v;
	}
	int irq_level() const { return (isr() & ier) ? (ilr & 7) : 0; }
	uint8_t chan_sr(int c) const {
		const Chan &h = ch[c];
		uint8_t v = 0;
		if (!h.rx.empty()) v |= 0x01;
		if (h.rx.size() >= 3) v |= 0x02;
		if (h.tx_en && !h.tx_hold) v |= 0x04;
		if (h.tx_en && !h.tx_hold && h.tx_busy <= 0) v |= 0x08;
		return v;
	}
	void command(int c, uint8_t v) {
		Chan &h = ch[c];
		switch ((v >> 4) & 7) {
		case 2: h.rx.clear(); h.rx_en = false; break;   // reset receiver
		case 3: h.tx_hold = false; h.tx_busy = 0; h.tx_en = false; break; // reset transmitter
		default: break;
		}
		if (v & 0x01) h.rx_en = true;
		if (v & 0x02) h.rx_en = false;
		if (v & 0x04) h.tx_en = true;
		if (v & 0x08) h.tx_en = false;
	}
	uint8_t r8(unsigned off) {
		switch (off) {
		case 0x00: return mcr_hi;
		case 0x01: return mcr_lo;
		case 0x04: return ilr;
		case 0x05: return ivr;
		case 0x10: return ch[0].mr1;
		case 0x11: return chan_sr(0);
		case 0x13: { uint8_t b = 0; if (!ch[0].rx.empty()) { b = ch[0].rx.front(); ch[0].rx.pop_front(); } return b; }
		case 0x14: return 0x00; // IPCR
		case 0x15: return isr();
		case 0x18: return ch[1].mr1;
		case 0x19: return chan_sr(1);
		case 0x1b: { uint8_t b = 0; if (!ch[1].rx.empty()) { b = ch[1].rx.front(); ch[1].rx.pop_front(); } return b; }
		case 0x1d: return ip;
		case 0x20: return ch[0].mr2;
		case 0x21: return ch[1].mr2;
		}
		return 0xff;
	}
	void w8(unsigned off, uint8_t v) {
		switch (off) {
		case 0x00: mcr_hi = v; break;
		case 0x01: mcr_lo = v; break;
		case 0x04: ilr = v; break;
		case 0x05: ivr = v; break;
		case 0x10: ch[0].mr1 = v; break;
		case 0x11: ch[0].csr = v; break;
		case 0x12: command(0, v); break;
		case 0x13: tx(0, v); break;
		case 0x14: acr = v; break;
		case 0x15: ier = v; break;
		case 0x18: ch[1].mr1 = v; break;
		case 0x19: ch[1].csr = v; break;
		case 0x1a: command(1, v); break;
		case 0x1b: tx(1, v); break;
		case 0x1d: opcr = v; break;
		case 0x1e: { uint8_t o = op; op |= v; if (on_op) on_op(op, op ^ o); } break;
		case 0x1f: { uint8_t o = op; op &= ~v; if (on_op) on_op(op, op ^ o); } break;
		case 0x20: ch[0].mr2 = v; break;
		case 0x21: ch[1].mr2 = v; break;
		}
	}
	void tx(int c, uint8_t v) {
		Chan &h = ch[c];
		if (!h.tx_en) return;
		if (h.tx_busy <= 0) { h.tx_busy = byte_clocks; if (on_tx) on_tx(c, v); }
		else { h.tx_hold = true; h.tx_byte = v; }
	}
	void tick(uint32_t clocks) {
		for (int c = 0; c < 2; c++) {
			Chan &h = ch[c];
			if (h.tx_busy > 0) {
				h.tx_busy -= (int)clocks;
				if (h.tx_busy <= 0 && h.tx_hold) {
					h.tx_hold = false;
					h.tx_busy = byte_clocks;
					if (on_tx) on_tx(c, h.tx_byte);
				}
			}
		}
	}
	void receive(int c, uint8_t v) { if (ch[c].rx_en && ch[c].rx.size() < 64) ch[c].rx.push_back(v); }
};

// ---------------------------------------------------------------- DMA
// CCR bits [G from the 68340 layout, consistent with the OS's values $416C/$4D6C/$02BC]:
//   14 INTN (interrupt on normal end), 13 INTE, 12 ECO, 11 SAPI, 10 DAPI, 9-8 SSIZE, 7-6 DSIZE
//   (00 long, 01 byte, 10 word), 5-4 REQG (0x internal, 10 external burst, 11 external cycle
//   steal), 2 S/D (1 = dual address), 0 STR.
// CSR: 7 IRQ, 6 DONE, 5 BES, 4 BED, 3 CONF, 2 BRKP; write 1 to clear.
// The transfers themselves are run by the machine (it owns the bus and the request lines).
struct Dma340 {
	uint16_t mcr = 0, ir = 0x000f, ccr = 0;
	uint8_t csr = 0, fcr = 0;
	uint32_t sar = 0, dar = 0, btc = 0;
	unsigned starts = 0;
	uint64_t bytes = 0;

	bool active() const { return (ccr & 1) && !(csr & 0x40) && btc > 0; }
	bool external() const { return (ccr & 0x20) != 0; }
	unsigned ssize() const { unsigned s = (ccr >> 8) & 3; return s == 1 ? 1 : s == 2 ? 2 : 4; }
	unsigned dsize() const { unsigned s = (ccr >> 6) & 3; return s == 1 ? 1 : s == 2 ? 2 : 4; }
	void finish() {
		csr |= 0x40;
		if (ccr & 0x4000) csr |= 0x80;
	}
	int irq_level() const { return (csr & 0x80) ? (ir >> 8) & 7 : 0; }
	uint8_t vector() const { return ir & 0xff; }
	uint16_t r16(unsigned off) const {
		switch (off) {
		case 0x0: return mcr;
		case 0x4: return ir;
		case 0x8: return ccr;
		case 0xa: return (uint16_t)(csr << 8 | fcr);
		case 0xc: return sar >> 16;
		case 0xe: return sar & 0xffff;
		case 0x10: return dar >> 16;
		case 0x12: return dar & 0xffff;
		case 0x14: return btc >> 16;
		case 0x16: return btc & 0xffff;
		}
		return 0;
	}
	void w16(unsigned off, uint16_t v, uint16_t mask) {
		auto m16 = [&](uint16_t &r) { r = (r & ~mask) | (v & mask); };
		auto hi = [&](uint32_t &r) { uint16_t h = r >> 16; m16(h); r = (r & 0xffff) | (uint32_t)h << 16; };
		auto lo = [&](uint32_t &r) { uint16_t l = r & 0xffff; m16(l); r = (r & 0xffff0000u) | l; };
		switch (off) {
		case 0x0: m16(mcr); break;
		case 0x4: m16(ir); break;
		case 0x8: { uint16_t o = ccr; m16(ccr); if ((ccr & 1) && !(o & 1)) starts++; } break;
		case 0xa:
			if (mask & 0xff00) {
				csr &= ~((v >> 8) & 0x7c);
				if (!(csr & 0x40)) csr &= ~0x80;
			}
			if (mask & 0xff) fcr = v & 0xff;
			break;
		case 0xc: hi(sar); break;
		case 0xe: lo(sar); break;
		case 0x10: hi(dar); break;
		case 0x12: lo(dar); break;
		case 0x14: hi(btc); break;
		case 0x16: lo(btc); break;
		}
	}
};

// ---------------------------------------------------------------- SIM proper
struct Sim40 {
	uint16_t mcr = 0x608f, syncr = 0x3f00;
	uint8_t avr = 0, rsr = 0x80, swiv = 0x0f, sypcr = 0x00, swsr = 0;
	uint16_t picr = 0x000f, pitr = 0;
	uint8_t porta = 0, ddra = 0, ppara1 = 0xff, ppara2 = 0, portb = 0, portb1 = 0, ddrb = 0, pparb = 0xff;
	uint8_t porta_in = 0xff, portb_in = 0xff;
	uint32_t am[4] = {0, 0, 0, 0}, ba[4] = {0, 0, 0, 0};
	uint32_t pit_count = 0, pit_acc = 0;
	bool pit_irq = false;
	uint32_t extal = 16000000; // PIT clock source is EXTAL [G]: assumed 16 MHz external clock
	std::function<void(uint8_t, uint8_t)> on_porta; // (value, changed)

	int pit_level() const { return pit_irq ? (picr >> 8) & 7 : 0; }
	uint8_t r8(unsigned off) const {
		switch (off) {
		case 0x00: return mcr >> 8;
		case 0x01: return mcr & 0xff;
		case 0x04: return syncr >> 8;
		case 0x05: return (syncr & 0xff) | 0x08; // SLOCK
		case 0x06: return avr;
		case 0x07: return rsr;
		case 0x11: return (porta & ddra) | (porta_in & ~ddra);
		case 0x13: return ddra;
		case 0x15: return ppara1;
		case 0x17: return ppara2;
		case 0x19: case 0x1b: return (portb & ddrb) | (portb_in & ~ddrb);
		case 0x1d: return ddrb;
		case 0x1f: return pparb;
		case 0x20: return swiv;
		case 0x21: return sypcr;
		case 0x22: return picr >> 8;
		case 0x23: return picr & 0xff;
		case 0x24: return pitr >> 8;
		case 0x25: return pitr & 0xff;
		case 0x27: return swsr;
		}
		if (off >= 0x40 && off < 0x60) {
			unsigned i = (off - 0x40) >> 3, b = (off & 7);
			uint32_t r = (b < 4) ? am[i] : ba[i];
			return r >> (8 * (3 - (b & 3)));
		}
		return 0;
	}
	void w8(unsigned off, uint8_t v) {
		switch (off) {
		case 0x00: mcr = (mcr & 0x00ff) | v << 8; return;
		case 0x01: mcr = (mcr & 0xff00) | v; return;
		case 0x04: syncr = (syncr & 0x00ff) | v << 8; return;
		case 0x05: syncr = (syncr & 0xff00) | v; return;
		case 0x06: avr = v; return;
		case 0x07: return;
		case 0x11: { uint8_t o = porta; porta = v; if (on_porta) on_porta(porta, o ^ porta); } return;
		case 0x13: ddra = v; return;
		case 0x15: ppara1 = v; return;
		case 0x17: ppara2 = v; return;
		case 0x19: case 0x1b: portb = v; return;
		case 0x1d: ddrb = v; return;
		case 0x1f: pparb = v; return;
		case 0x20: swiv = v; return;
		case 0x21: sypcr = v; return;
		case 0x22: picr = (picr & 0x00ff) | v << 8; return;
		case 0x23: picr = (picr & 0xff00) | v; return;
		case 0x24: pitr = (pitr & 0x00ff) | v << 8; pit_count = pitr & 0xff; return;
		case 0x25: pitr = (pitr & 0xff00) | v; pit_count = pitr & 0xff; return;
		case 0x27: swsr = v; return;
		}
		if (off >= 0x40 && off < 0x60) {
			unsigned i = (off - 0x40) >> 3, b = (off & 7), sh = 8 * (3 - (b & 3));
			uint32_t &r = (b < 4) ? am[i] : ba[i];
			r = (r & ~(0xffu << sh)) | (uint32_t)v << sh;
		}
	}
	// PIT: counts EXTAL/4 (prescaled by 512 if PTP) [G]
	void tick(uint32_t sysclocks, uint32_t sysclk) {
		if ((pitr & 0xff) == 0) return;
		uint64_t ext = (uint64_t)sysclocks * extal / sysclk;
		uint32_t d = 4u * ((pitr & 0x100) ? 512u : 1u);
		pit_acc += (uint32_t)ext;
		while (pit_acc >= d) {
			pit_acc -= d;
			if (pit_count == 0 || --pit_count == 0) {
				pit_irq = true;
				pit_count = pitr & 0xff;
			}
		}
	}
};

} // namespace dppro
