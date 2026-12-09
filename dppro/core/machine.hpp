// DP Pro host board: MC68340 + ROM + RAM + I/O decode, built on Musashi.
//
// Memory map [V] from the reset code ($410) and the OS's absolute references:
//   CS0 $000000 2 MB, 16-bit port: EPROM pair (1 MB, mirrored)
//   CS1 $200000 1 MB, 8-bit port:  RAM (SSP $220000; size not yet known, 1 MB modelled)
//   CS2 $400000 4 MB, 8-bit port:  $400000 output latch (written from $2037DB),
//                                   $440000 ESP-A host registers, $480000 ESP-B (HA4:0 = A4:0)
//   CS3 $C00000 4 MB, 8-bit port:  $C00000 latch, $C40000/1 LED multiplex (segments / digit
//                                   select, scanned from the timer tick $20F6), $C80000-3 and
//                                   $CC0000-B: two not yet identified devices (audio
//                                   interface / clock detect?)
//   MBAR $F00000: SIM40 modules (sim40.hpp)
// Interrupts [V]: AVR = $68 autovectors IRQ3, IRQ5, IRQ6 (handlers $232E, $2F02, $2C7A).
// Timer 1 IR = $021A (level 2, vector $1A, handler $1F02, the OS tick); serial IVR $1C
// (level 4 slot, handler $1976).
#pragma once
#include "esp_port.hpp"
#include "sim40.hpp"
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace dppro {

struct Access {
	uint64_t reads = 0, writes = 0;
	uint32_t first_pc = 0;
	uint8_t last_w = 0;
};

class Machine {
public:
	static constexpr uint32_t kSysClk = 16000000; // [G] "16 MHz" (SOS review); tick = 1 kHz with PREL1 8000

	std::vector<uint8_t> rom = std::vector<uint8_t>(0x100000, 0xff);
	std::vector<uint8_t> ram = std::vector<uint8_t>(0x100000, 0x00);
	uint32_t mbar = 0;
	bool mbar_valid = false;
	unsigned fc = 6;
	Sim40 sim;
	Timer340 tmr[2];
	Duart340 ser;
	Dma340 dma[2];
	EspPort *esp[2] = {nullptr, nullptr};
	uint8_t latch400 = 0, latchC00 = 0, led_seg = 0, led_sel = 0xff;
	// The LED multiplex: the 4-digit auxiliary display [V]. The tick ($20F6) writes select = $1F (all off),
	// then the segments (bit 0 a .. bit 6 g, bit 7 dp; from RAM $2038C8 + n, masked by the blink bytes at
	// $2038C0), then select = ~(1 << n), n = 0..4 in turn, 3 ticks each. The display writer $23944 puts the
	// four characters in n = 1..4 and clears n = 0, which nothing else in OS 1.10 writes: select 0 stays dark.
	uint8_t mux[5] = {};
	uint8_t dev_c8[4] = {0, 0, 0, 0}, dev_cc[16] = {};
	uint8_t c8_in[4] = {0xff, 0xff, 0xff, 0xff}, cc_in[16] = {};
	int ext_irq[8] = {}; // external IRQ pins asserted, by level
	unsigned dma_block = 0;   // bytes into the current ESP block (external counter preset by the $400000 latch)
	int dma_clock = 0;
	uint64_t dma_blocks = 0;
	uint64_t cycles = 0;
	uint32_t pc_now = 0;
	bool stopped = false;
	std::map<uint32_t, Access> io_log; // unknown or interesting I/O, by address (while io_logging)
	bool io_logging = true;             // false: no log (nothing allocates; the plugin runs this way)
	std::function<void(int, uint8_t)> on_panel_tx; // serial channel, byte
	// Research hook: reads of ROM/RAM addresses in [watch_lo, watch_lo + watch_len) call on_watch(addr, pc);
	// with watch_writes, RAM writes there call on_watch(addr | 0x80000000, pc) too.
	uint32_t watch_lo = 0, watch_len = 0;
	bool watch_writes = false;
	std::function<void(uint32_t, uint32_t)> on_watch;

	bool knob_latch = false; // IRQ3 flip-flop: set by a knob detent, cleared by TOUT2 low [V use]

	Machine() {
		ser.on_tx = [this](int c, uint8_t b) { if (on_panel_tx) on_panel_tx(c, b); };
		tmr[1].on_tout = [this](bool t) { if (!t) knob_latch = false; };
	}
	// One Value-knob detent: PORTA bit 0 = direction (1 = down) [V $235E], then IRQ3.
	void knob_step(int dir) {
		sim.porta_in = (uint8_t)((sim.porta_in & ~1) | (dir < 0 ? 1 : 0));
		knob_latch = true;
	}
	// Panel key: bit 7 set = press [V $1A00].
	void key(int raw, bool press) { ser.receive(0, (uint8_t)((raw & 0x7f) | (press ? 0x80 : 0))); }

	// ------------------------------------------------------------ bus
	void note(uint32_t a, bool w, uint8_t v) {
		if (!io_logging) return;
		Access &x = io_log[a];
		if (!x.reads && !x.writes) x.first_pc = pc_now;
		if (w) { x.writes++; x.last_w = v; } else x.reads++;
	}
	bool in_mbar(uint32_t a) const { return mbar_valid && a >= mbar && a < mbar + 0x1000; }

	uint8_t io_r8(uint32_t a) {
		if (in_mbar(a)) return mod_r8(a - mbar);
		if (a >= 0x400000 && a < 0x800000) {
			if ((a & 0xfc0000) == 0x440000 || (a & 0xfc0000) == 0x480000) {
				int c = (a & 0x80000) ? 1 : 0;
				if (esp[c]) return esp[c]->host_read(a & 31);
				return 0xff;
			}
			note(a, false, 0);
			return 0xff;
		}
		if (a >= 0xc00000) {
			note(a, false, 0);
			if (a >= 0xc80000 && a < 0xc80004) return c8_in[a & 3];
			if (a >= 0xcc0000 && a < 0xcc0010) return cc_in[a & 15];
			return 0xff;
		}
		note(a, false, 0);
		return 0xff;
	}
	void io_w8(uint32_t a, uint8_t v) {
		if (in_mbar(a)) { mod_w8(a - mbar, v); return; }
		if (a >= 0x400000 && a < 0x800000) {
			if ((a & 0xfc0000) == 0x440000 || (a & 0xfc0000) == 0x480000) {
				int c = (a & 0x80000) ? 1 : 0;
				if (esp[c]) esp[c]->host_write(a & 31, v);
				return;
			}
			if (a == 0x400000) {
				if ((v & 0x10) && !(latch400 & 0x10)) dma_block = 0; // block counter restarts [G]
				latch400 = v;
			}
			note(a, true, v);
			return;
		}
		if (a >= 0xc00000) {
			if (a == 0xc40000) { led_seg = v; return; }
			if (a == 0xc40001) {
				led_sel = v;
				for (int n = 0; n < 5; n++)
					if (!(v >> n & 1)) mux[n] = led_seg;
				return;
			}
			if (a == 0xc00000) latchC00 = v;
			if (a >= 0xc80000 && a < 0xc80004) dev_c8[a & 3] = v;
			if (a >= 0xcc0000 && a < 0xcc0010) dev_cc[a & 15] = v;
			note(a, true, v);
			return;
		}
		note(a, true, v);
	}

	uint8_t r8(uint32_t a) {
		a &= 0xffffff;
		if (a - watch_lo < watch_len) on_watch(a, pc_now);
		if (a < 0x200000) return rom[a & 0xfffff];
		if (a < 0x300000) return ram[a & 0xfffff];
		return io_r8(a);
	}
	void w8(uint32_t a, uint8_t v) {
		a &= 0xffffff;
		if (watch_writes && a - watch_lo < watch_len) on_watch(a | 0x80000000u, pc_now);
		if (a < 0x200000) { note(a, true, v); return; }
		if (a < 0x300000) { ram[a & 0xfffff] = v; return; }
		io_w8(a, v);
	}
	uint16_t r16(uint32_t a) {
		a &= 0xffffff;
		if (a - watch_lo < watch_len) on_watch(a, pc_now);
		if (a < 0x200000) { uint32_t o = a & 0xfffff; return (uint16_t)(rom[o] << 8 | rom[(o + 1) & 0xfffff]); }
		if (a < 0x300000) { uint32_t o = a & 0xfffff; return (uint16_t)(ram[o] << 8 | ram[(o + 1) & 0xfffff]); }
		if (in_mbar(a)) return mod_r16(a - mbar);
		return (uint16_t)(io_r8(a) << 8 | io_r8(a + 1)); // 8-bit port: dynamic bus sizing
	}
	void w16(uint32_t a, uint16_t v) {
		a &= 0xffffff;
		if (watch_writes && a - watch_lo < watch_len) on_watch(a | 0x80000000u, pc_now);
		if (a >= 0x200000 && a < 0x300000) { uint32_t o = a & 0xfffff; ram[o] = v >> 8; ram[(o + 1) & 0xfffff] = v & 0xff; return; }
		if (in_mbar(a)) { mod_w16(a - mbar, v, 0xffff); return; }
		w8(a, v >> 8);
		w8(a + 1, v & 0xff);
	}
	uint32_t r32(uint32_t a) { return (uint32_t)r16(a) << 16 | r16(a + 2); }
	void w32(uint32_t a, uint32_t v) { w16(a, v >> 16); w16(a + 2, v & 0xffff); }

	// CPU space (FC 7): MBAR at $3FF00 [V reset code]
	void cpu_space_w32(uint32_t a, uint32_t v) {
		if ((a & 0xffffff) == 0x03ff00) {
			mbar = v & 0xfffff000u;
			mbar_valid = v & 1;
		}
	}

	// ------------------------------------------------------------ modules
	uint8_t mod_r8(uint32_t o) {
		if (o < 0x80) return sim.r8(o);
		if (o >= 0x600 && o < 0x680) {
			Timer340 &t = tmr[(o >> 6) & 1];
			uint16_t w = t.r16((o & 0x3e));
			return (o & 1) ? (w & 0xff) : (w >> 8);
		}
		if (o >= 0x700 && o < 0x740) return ser.r8(o & 0x3f);
		if (o >= 0x780 && o < 0x7c0) {
			Dma340 &d = dma[(o >> 5) & 1];
			uint16_t w = d.r16(o & 0x1e);
			return (o & 1) ? (w & 0xff) : (w >> 8);
		}
		note(mbar + o, false, 0);
		return 0;
	}
	void mod_w8(uint32_t o, uint8_t v) {
		if (o < 0x80) { sim.w8(o, v); return; }
		if (o >= 0x600 && o < 0x680) {
			tmr[(o >> 6) & 1].w16(o & 0x3e, (o & 1) ? v : (uint16_t)(v << 8), (o & 1) ? 0x00ff : 0xff00);
			return;
		}
		if (o >= 0x700 && o < 0x740) { ser.w8(o & 0x3f, v); return; }
		if (o >= 0x780 && o < 0x7c0) {
			dma[(o >> 5) & 1].w16(o & 0x1e, (o & 1) ? v : (uint16_t)(v << 8), (o & 1) ? 0x00ff : 0xff00);
			return;
		}
		note(mbar + o, true, v);
	}
	uint16_t mod_r16(uint32_t o) {
		if (o >= 0x600 && o < 0x680) return tmr[(o >> 6) & 1].r16(o & 0x3e);
		if (o >= 0x780 && o < 0x7c0) return dma[(o >> 5) & 1].r16(o & 0x1e);
		return (uint16_t)(mod_r8(o) << 8 | mod_r8(o + 1));
	}
	void mod_w16(uint32_t o, uint16_t v, uint16_t mask) {
		if (o >= 0x600 && o < 0x680) { tmr[(o >> 6) & 1].w16(o & 0x3e, v, mask); return; }
		if (o >= 0x780 && o < 0x7c0) { dma[(o >> 5) & 1].w16(o & 0x1e, v, mask); return; }
		mod_w8(o, v >> 8);
		mod_w8(o + 1, v & 0xff);
	}

	// ------------------------------------------------------------ interrupts
	// Highest requested level; internal sources first in arbitration order at equal level [G].
	int irq_level() const {
		int l = sim.pit_level();
		for (auto &t : tmr) l = std::max(l, t.irq_level());
		l = std::max(l, ser.irq_level());
		for (auto &d : dma) l = std::max(l, d.irq_level());
		for (int i = 7; i > 0; i--) if (ext_irq[i] || (i == 3 && knob_latch)) { l = std::max(l, i); break; }
		return l;
	}
	// Returns a vector number, or -1 for autovector.
	int int_ack(int level) {
		if (sim.pit_level() == level) { sim.pit_irq = false; return sim.picr & 0xff; }
		for (auto &t : tmr) if (t.irq_level() == level) return t.vector();
		if (ser.irq_level() == level) return ser.ivr;
		for (auto &d : dma) if (d.irq_level() == level) return d.vector();
		if ((ext_irq[level] || (level == 3 && knob_latch)) && (sim.avr & (1 << level))) return -1;
		return 24; // spurious
	}

	void tick(uint32_t clocks) {
		cycles += clocks;
		sim.tick(clocks, kSysClk);
		tmr[0].tick(clocks);
		tmr[1].tick(clocks);
		ser.tick(clocks);
		dma_run(clocks);
	}

	// ------------------------------------------------------------ DMA to the ESP host windows
	// [V] $2B46: channel 1 copies RAM to an ESP window, B bytes per block (7 = one GPR/AOR/SPR
	// write: data B2-B0, addr 1/0, pad, CNTL; 16 = one instruction write: B11-B0, addr, pad, CNTL).
	// Channel 2 (fixed addresses, word) rewrites channel 1's DAR low word from $2037FC after each
	// block, so every block lands at the window base again. The $400000 latch: bits 3-0 = 16 - B,
	// bit 5 lets single requests through (the 1-byte priming transfer), bit 4 runs the block
	// counter: requests for channel 1 and, after each block, one for channel 2.
	// [G] Request timing: one byte per 8 system clocks, and a new block only once the target ESP
	// shows no pending transfer (both PEND bits clear).
	uint32_t dma_bsize() const { unsigned n = latch400 & 15; return n ? 16 - n : 16; }
	bool esp_busy(uint32_t a) {
		if ((a & 0xfc0000) != 0x440000 && (a & 0xfc0000) != 0x480000) return false;
		EspPort *e = esp[(a & 0x80000) ? 1 : 0];
		if (!e) return false;
		return (e->host_read(0x0f) & 0x80) || (e->host_read(0x17) & 0x80);
	}
	void dma_run(uint32_t clocks) {
		Dma340 &c1 = dma[0], &c2 = dma[1];
		dma_clock += (int)clocks;
		while (dma_clock >= 8) {
			dma_clock -= 8;
			if (!c1.active()) { dma_clock = 0; return; }
			if (c1.external() && !(latch400 & 0x30)) { dma_clock = 0; return; }
			if (dma_block == 0 && (latch400 & 0x10) && esp_busy(c1.dar)) return;
			unsigned ss = c1.ssize(), ds = c1.dsize();
			uint32_t v = ss == 1 ? r8(c1.sar) : ss == 2 ? r16(c1.sar) : r32(c1.sar);
			if (ds == 1) w8(c1.dar, (uint8_t)v); else if (ds == 2) w16(c1.dar, (uint16_t)v); else w32(c1.dar, v);
			if (c1.ccr & 0x0800) c1.sar += ss;
			if (c1.ccr & 0x0400) c1.dar += ds;
			c1.btc = c1.btc > ss ? c1.btc - ss : 0;
			c1.bytes += ss;
			if (latch400 & 0x10) {
				if (++dma_block >= dma_bsize()) {
					dma_block = 0;
					dma_blocks++;
					if (c2.active()) {
						uint32_t w = c2.ssize() == 2 ? r16(c2.sar) : c2.ssize() == 1 ? r8(c2.sar) : r32(c2.sar);
						if (c2.dsize() == 2) w16(c2.dar, (uint16_t)w); else if (c2.dsize() == 1) w8(c2.dar, (uint8_t)w); else w32(c2.dar, w);
						if (c2.ccr & 0x0800) c2.sar += c2.ssize();
						if (c2.ccr & 0x0400) c2.dar += c2.dsize();
						c2.btc = c2.btc > c2.ssize() ? c2.btc - c2.ssize() : 0;
						if (!c2.btc) c2.finish();
					}
				}
			}
			if (!c1.btc) c1.finish();
		}
	}
};

} // namespace dppro
