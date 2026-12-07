// See vv_system.hpp. Register names follow the Triscend A7S datasheet (TCH305-0001) Appendix A.
#include "vv_system.hpp"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace vv7 {

std::vector<uint8_t> read_file(const std::string &path) {
	std::ifstream f(path, std::ios::binary);
	if (!f) throw std::runtime_error("cannot open " + path);
	return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// ------------------------------------------------------------------ A7S register offsets
enum : uint32_t {
	IO_BASE = 0xD1010000,
	MSS_CONFIG = 0x000, MSS_TIM_CTRL = 0x004, MSS_SDR_MODE = 0x008, MSS_SDR_CTRL = 0x00C,
	MSS_STATUS = 0x010, MSS_STATUS_CLEAR = 0x014,
	INT_IRQ_STATUS = 0x200, INT_IRQ_RAW_STATUS = 0x204, INT_IRQ_ENABLE = 0x208,
	INT_IRQ_ENABLE_CLEAR = 0x20C, INT_IRQ_SOFT = 0x210,
	REMAP_ALIAS_ENABLE = 0x440,
	TIMER0_LOAD = 0x500, TIMER0_VALUE = 0x504, TIMER0_CONTROL = 0x508, TIMER0_CLEAR = 0x50C,
	DMA0_CONTROL = 0x800, DMA0_SRC = 0x814, DMA0_DST = 0x818, DMA0_TRANS_CNT = 0x81C,
	DMA0_CUR_TRANS_CNT = 0x82C,
	UART0_CONTROL = 0x900, UART0_RBR = 0x920, UART0_IER = 0x924, UART0_IIR = 0x928,
	UART0_LCR = 0x92C, UART0_MCR = 0x930, UART0_LSR = 0x934, UART0_MSR = 0x938, UART0_SCR = 0x93C,
};
// interrupt sources as the firmware uses them (handler c000008c): bit 2 UART0, bit 3 TIMER0
enum : uint32_t { IRQ_UART0 = 1u << 2, IRQ_TIMER0 = 1u << 3 };

// glue registers (CSL), survey §3b
enum : uint32_t {
	G_BASE = 0x10001000,
	G_OUT4 = 0x04, G_PANEL = 0x08, G_IN = 0x0C, G_CTL = 0x10, G_SPI = 0x14, G_DSPFLAG = 0x1C,
	G_LCDCTL = 0x20, G_LCDDATA = 0x24, G_28 = 0x28, G_LINKCTL = 0x2C, G_LINKDATA = 0x30,
};

System::System(const Config &c) : cfg(c) {
	sram.assign(SRAM_SIZE, 0);
	sdram.assign(SDRAM_SIZE, 0);
	flash.assign(FLASH_SIZE, 0xFF);
	vv_arm7_bus b{};
	b.ud = this;
	b.read32 = b_r32; b.read16 = b_r16; b.read8 = b_r8;
	b.write32 = b_w32; b.write16 = b_w16; b.write8 = b_w8;
	b.cp_read = b_cpr; b.cp_write = b_cpw;
	core = vv_arm7_new(&b);
	glue.dsp_next = cfg.dsp_flag_half_period;
	uart_tx.reserve(4096);
	log.reserve(200);
}
System::~System() { vv_arm7_free(core); }

void System::note(const char *fmt, ...) {
	if (log.size() >= 200) return;
	if (pr.on) pr.bad = true;
	char buf[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	log.emplace_back(buf);
}

// --------------------------------------------------------------------------- memory map
// 0x0000_0000  SRAM alias once REMAP_ALIAS_ENABLE bit 2 is set; before that the reset alias
//              of the flash [datasheet: see note]
// 0xC000_0000  SDRAM (4 MB modelled)
// 0xD000_0000  flash (512 KB, SST39SF040-class)
// 0xD101_xxxx  A7S control registers
// 0xD103_0000  16 KB internal SRAM
// 0x1000_10xx  board glue in the CSL
uint8_t *System::ram_ptr(uint32_t a, uint32_t n) {
	if (a - SDRAM_BASE <= SDRAM_SIZE - n) return &sdram[a - SDRAM_BASE];
	if (a - SRAM_BASE <= SRAM_SIZE - n) return &sram[a - SRAM_BASE];
	if (a < 0x100000) {
		// REMAP_ALIAS_ENABLE priority (datasheet): boot ROM (bit 0, not modelled) > flash (bit 1)
		// > SRAM (bit 2) > SDRAM (bit 3). Flash is handled by the callers' read-only path.
		if (alias_enable & 2) return nullptr;
		if (alias_enable & 4) return a < SRAM_SIZE ? &sram[a] : nullptr;  // [?] above 16 KB
		if (alias_enable & 8) return &sdram[a];
		return nullptr;
	}
	return nullptr;
}

static inline uint32_t ld32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint16_t ld16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

uint32_t System::b_r32(void *ud, uint32_t a) {
	System *s = (System *)ud;
	if (uint8_t *p = s->ram_ptr(a, 4)) return ld32(p);
	if (a - FLASH_BASE < 0x100000 || (a < 0x100000 && (s->alias_enable & 2))) {
		uint32_t o = a & (FLASH_SIZE - 1);
		if (s->fl.mode == 3) return b_r16(ud, a) | b_r16(ud, a + 2) << 16;
		return ld32(&s->flash[o]);
	}
	return s->io_read(a, 4);
}
uint32_t System::b_r16(void *ud, uint32_t a) {
	System *s = (System *)ud;
	if (uint8_t *p = s->ram_ptr(a, 2)) return ld16(p);
	if (a - FLASH_BASE < 0x100000 || (a < 0x100000 && (s->alias_enable & 2))) {
		if (s->fl.mode == 3) return (uint32_t)b_r8(ud, a) | (uint32_t)b_r8(ud, a + 1) << 8;
		return ld16(&s->flash[a & (FLASH_SIZE - 1)]);
	}
	return s->io_read(a, 2) & 0xFFFF;
}
uint8_t System::b_r8(void *ud, uint32_t a) {
	System *s = (System *)ud;
	if (uint8_t *p = s->ram_ptr(a, 1)) return *p;
	if (a - FLASH_BASE < 0x100000 || (a < 0x100000 && (s->alias_enable & 2))) {
		uint32_t o = a & (FLASH_SIZE - 1);
		if (s->fl.mode == 3) {  // software ID mode: manufacturer / device ID
			return (o & 1) ? 0xB7 : 0xBF;  // SST39SF040: BF / B7 [W: SST datasheet]
		}
		return s->flash[o];
	}
	return (uint8_t)s->io_read(a, 1);
}
void System::b_w32(void *ud, uint32_t a, uint32_t v) {
	System *s = (System *)ud;
	if (uint8_t *p = s->ram_ptr(a, 4)) { if (s->pr.on) s->pr_write(a, p, 4); memcpy(p, &v, 4); return; }
	s->io_write(a, v, 4);
}
void System::b_w16(void *ud, uint32_t a, uint16_t v) {
	System *s = (System *)ud;
	if (uint8_t *p = s->ram_ptr(a, 2)) { if (s->pr.on) s->pr_write(a, p, 2); memcpy(p, &v, 2); return; }
	s->io_write(a, v, 2);
}
void System::b_w8(void *ud, uint32_t a, uint8_t v) {
	System *s = (System *)ud;
	if (uint8_t *p = s->ram_ptr(a, 1)) { if (s->pr.on) s->pr_write(a, p, 1); *p = v; return; }
	s->io_write(a, v, 1);
}

// CP15: the firmware writes c6 (protection region 0) and c2 (cacheable bits) once and never
// enables the unit (no c1 write), so the values are only stored.
uint32_t System::b_cpr(void *ud, int cp, int op, int cn, int cm, int cpop) {
	System *s = (System *)ud;
	s->note("MRC p%d c%d c%d op %d/%d -> 0", cp, cn, cm, op, cpop);
	return 0;
}
void System::b_cpw(void *ud, int cp, int op, int cn, int cm, int cpop, uint32_t v) {
	System *s = (System *)ud;
	if (cp == 15 && cn == 2) s->cp15_c2 = v;
	else if (cp == 15 && cn == 6) s->cp15_c6 = v;
	else s->note("MCR p%d c%d c%d op %d/%d = %08x", cp, cn, cm, op, cpop, v);
}

uint32_t System::r32(uint32_t a) {
	if (uint8_t *p = ram_ptr(a, 4)) return ld32(p);
	if (a - FLASH_BASE < FLASH_SIZE) return ld32(&flash[a - FLASH_BASE]);
	throw std::runtime_error("r32: not memory");
}
void System::w32(uint32_t a, uint32_t v) {
	if (uint8_t *p = ram_ptr(a, 4)) { memcpy(p, &v, 4); return; }
	throw std::runtime_error("w32: not memory");
}
uint8_t System::r8(uint32_t a) {
	if (uint8_t *p = ram_ptr(a, 1)) return *p;
	if (a - FLASH_BASE < FLASH_SIZE) return flash[a - FLASH_BASE];
	throw std::runtime_error("r8: not memory");
}
void System::w8(uint32_t a, uint8_t v) {
	if (uint8_t *p = ram_ptr(a, 1)) { *p = v; return; }
	throw std::runtime_error("w8: not memory");
}

// ------------------------------------------------------------------------ interrupts
uint32_t System::raw_status() {
	uint32_t r = intc.raw_latched;
	if (timer0.pending) r |= IRQ_TIMER0;
	if ((uart0.ier & 1) && !uart0.rx.empty()) r |= IRQ_UART0;  // received-data-available
	return r;
}
void System::update_irq() { irq_line = (raw_status() & intc.enable) != 0; }

uint32_t System::uart_lsr() {
	// DR (bit 0) from the receive FIFO; THRE/TEMT (bits 5/6) always: transmit is instant here
	return (uart0.rx.empty() ? 0 : 1) | 0x60;
}

bool System::midi_in(const uint8_t *bytes, size_t n) {
	if (uart0.rx_wire.size() + n > 4096) return false;
	if (uart0.rx_wire.empty()) uart0.next_rx = t + steps_per_rx_byte;
	for (size_t i = 0; i < n; i++) uart0.rx_wire.push_back(bytes[i]);
	return true;
}

// ------------------------------------------------------------------------ events
// returns whether anything happened (an event can change what the core does next)
bool System::events() {
	bool any = false;
	if (t >= timer0.next) {
		timer0.pending = true;
		uint64_t period = (uint64_t)(timer0.load + 1) * cfg.steps_per_timer_count;
		timer0.next += period ? period : 1;
		update_irq();
		any = true;
	}
	while (t >= glue.dsp_next) {
		glue.dsp_flag = !glue.dsp_flag;
		glue.dsp_next += cfg.dsp_flag_half_period;
		any = true;
	}
	if (!uart0.rx_wire.empty() && t >= uart0.next_rx) {
		if (uart0.rx.size() < 16) uart0.rx.push_back(uart0.rx_wire.front());
		else note("UART0 RX overrun");
		uart0.rx_wire.pop_front();
		uart0.next_rx = t + steps_per_rx_byte;
		update_irq();
		any = true;
	}
	return any;
}

// The run loop calls events() every cfg.chunk steps from the start of the call; the core runs in
// between. Skipping (cfg.skip_idle): much of the firmware's time goes to loops that only wait for
// an interrupt or for the DSP flag. Such a loop is found as it runs, with nothing known about the
// firmware: from a state s0 at pc0 the core runs on, and each time it is at pc0 again its state is
// compared with s0. Equal, with every RAM byte written meanwhile back at its old value and no I/O
// written, nothing time-dependent or side-effecting read and no event in between, the period P is
// pure: the core would repeat it until an event changes something. So the run jumps whole periods,
// up to the call's end or the first chunk boundary where events() would act, and runs the rest as
// usual; the core's state, RAM and devices are then those of running every step (the core's i-cycle
// counter is advanced too; its debugger rings are not kept). check_machine compares runs with and
// without skipping.
static constexpr uint64_t PROBE_MAX = 4096;   // steps a probe may follow the core
static constexpr int PROBE_COOL = 4;          // chunk boundaries without a probe after one fails

void System::pr_write(uint32_t a, const uint8_t *p, int n) {
	if (pr.bad) return;
	for (int i = 0; i < n; i++) {
		bool seen = false;
		for (int k = 0; k < pr.n && !seen; k++) seen = pr.addr[k] == a + i;
		if (seen) continue;
		if (pr.n == 64) { pr.bad = true; return; }
		pr.addr[pr.n] = a + i, pr.old[pr.n] = p[i], pr.n++;
	}
}
bool System::pr_restored() const {
	for (int k = 0; k < pr.n; k++) {
		const uint8_t *p = const_cast<System *>(this)->ram_ptr(pr.addr[k], 1);
		if (!p || *p != pr.old[k]) return false;
	}
	return true;
}
void System::pr_check(uint64_t start, uint64_t end) {
	if (pr.bad) { pr.on = false, pr.cool = PROBE_COOL; return; }
	vv_arm7_state s;
	vv_arm7_get_state(core, &s);
	if (memcmp(&s, &pr.s0, sizeof s) != 0 || !pr_restored()) return;
	const uint64_t P = t - pr.t0;
	const uint32_t di = vv_arm7_icycles(core) - pr.ic0;
	uint64_t ev = timer0.next < glue.dsp_next ? timer0.next : glue.dsp_next;
	if (!uart0.rx_wire.empty() && uart0.next_rx < ev) ev = uart0.next_rx;
	uint64_t lim = end;
	if (ev < end) {   // the first chunk boundary at or after the event
		const uint64_t c = cfg.chunk;
		const uint64_t g = ev <= start ? start : start + (ev - start + c - 1) / c * c;
		if (g < lim) lim = g;
	}
	if (lim > t) {
		const uint64_t k = (lim - t) / P;
		t += k * P;
		skipped_steps += k * P;
		vv_arm7_add_icycles(core, (uint32_t)(k * di));
	}
	pr.on = false, pr.cool = 0;
}

bool System::call(uint32_t fn, const uint32_t a[4], uint32_t hook, CallHook on_hook, void *ctx, uint64_t max_steps) {
	if (!vv_arm7_settled(core)) return false;
	vv_arm7_state saved;
	vv_arm7_get_state(core, &saved);
	const Lcd lcd0 = lcd;
	const auto glue0 = glue;
	pr.on = false;
	static const volatile int zero = 0;
	// System mode, IRQ and FIQ masked, on the stack of the mode the core was in, below its pointer
	// (the firmware never sets up the System/User stack)
	call_sp = vv_arm7_reg(core, 13);
	call_depth = 0;
	uint8_t *win = ram_ptr(call_sp - kCallWindow, kCallWindow);
	if (!win) return false;
	uint8_t was[kCallWindow];
	memcpy(was, win, kCallWindow);
	const uint32_t sp0 = call_sp & ~7u;   // the window below it is put back whatever the call writes
	vv_arm7_set_cpsr(core, 0xDF);
	vv_arm7_set_reg(core, 13, sp0);
	vv_arm7_set_reg(core, 14, hook);   // its return lands on the hook with the stack where it began
	const uint32_t stop = hook & ~1u;
	for (int i = 0; i < 4; i++) vv_arm7_set_reg(core, i, a[i]);
	vv_arm7_jump(core, fn);
	bool ok = false;
	uint64_t left = max_steps;
	while (left) {
		left -= vv_arm7_run(core, left, &zero, stop, &zero);
		if (vv_arm7_reg(core, 15) != stop || !vv_arm7_settled(core)) break;
		if (vv_arm7_reg(core, 13) == sp0) {
			ok = true;
			break;
		}
		uint32_t r[4];
		for (int i = 0; i < 4; i++) r[i] = vv_arm7_reg(core, i);
		on_hook(ctx, r);
		vv_arm7_jump(core, vv_arm7_reg(core, 14));
	}
	vv_arm7_set_state(core, &saved);
	lcd = lcd0;
	glue = glue0;
	uint32_t low = 0;
	while (low < kCallWindow && win[low] == was[low]) low++;
	call_depth = kCallWindow - low;
	memcpy(win, was, kCallWindow);
	return ok && low > 0;
}

bool System::run_until(uint32_t stop_pc, uint64_t max_steps) {
	const uint64_t start = t, end = t + max_steps, c = cfg.chunk;
	const bool skip = cfg.skip_idle && stop_pc == 1;
	uint64_t last_ev = ~0ull;
	stop_req = 0;
	pr.on = false;
	while (t < end) {
		if ((t - start) % c == 0 && t != last_ev) {
			last_ev = t;
			if (events()) pr.on = false;
			if (pr.cool > 0) pr.cool--;
			else if (skip && !pr.on && vv_arm7_settled(core)) {
				pr.on = true, pr.bad = false, pr.n = 0;
				vv_arm7_get_state(core, &pr.s0);
				pr.pc0 = pr.s0.r[15], pr.t0 = t, pr.ic0 = vv_arm7_icycles(core);
			}
		}
		uint64_t g = start + ((t - start) / c + 1) * c;
		if (g > end) g = end;
		const uint64_t n = g - t;
		if (!pr.on) {
			const uint64_t done = vv_arm7_run(core, n, &irq_line, stop_pc, &stop_req);
			t += done;
			if (done < n) return !stop_req || vv_arm7_reg(core, 15) == stop_pc;
			continue;
		}
		// probing: step off pc0, then run until the core is at pc0 again
		const uint64_t m = t == pr.t0 ? 1 : n;
		const uint64_t done = vv_arm7_run(core, m, &irq_line, t == pr.t0 ? 1 : pr.pc0, &stop_req);
		t += done;
		if (stop_req) { pr.on = false; return false; }
		if (pr.bad) { pr.on = false, pr.cool = PROBE_COOL; continue; }
		if (done == m) continue;
		pr_check(start, end);
		if (pr.on && t - pr.t0 > PROBE_MAX) pr.on = false, pr.cool = PROBE_COOL;
		if (pr.on) {
			const uint64_t d1 = vv_arm7_run(core, 1, &irq_line, 1, &stop_req);
			t += d1;
			if (stop_req) { pr.on = false; return false; }
		}
	}
	pr.on = false;
	return false;
}

// ------------------------------------------------------------------------ DMA channel 0
// The firmware uses it for one thing: 64 bytes of LCD frame buffer to the LCD data port
// 0x10001024 per timer tick. Control 0x8800 = set up, 0x8806 = start; bit 1 reads as busy.
// The transfer completes at once here (bytes delivered to the glue in order).
void System::dma_start() {
	uint32_t n = dma0.cnt + 1;  // TRANS_CNT 0x3f for 64 bytes [I: matches the 64-byte LCD page half]
	for (uint32_t i = 0; i < n; i++) {
		uint8_t b = b_r8(this, dma0.src + i);
		io_write(dma0.dst, b, 1);
	}
	dma0.cur_cnt = 0;  // bytes remaining; the enable bit (1) stays set, init (2) self-clears
	dma0.ctrl &= ~4u;
}

// ------------------------------------------------------------------------ panel chain
// 0x1000_1008 bit 2 latches the panel inputs, bit 3 clocks the chain; 0x1000_100C bits 0..1
// are the two serial lanes. panel_in is in the layout the firmware assembles (c0000bf4 and the
// bootloader's copy): read k (k = 0..15 after the latch) puts lane j at bit 2*(15-k)+j, except
// that the bit 1 position comes from lane 0 of a 17th read. Keys: 1 = pressed; bits 22..31 are
// the five encoders' quadrature pairs [S].
uint32_t System::panel_bits() {
	uint32_t k = glue.panel_k, P = glue.panel_in, r = 0;
	if (k < 16) {
		r = (P >> (2 * (15 - k))) & 1;
		if (k < 15) r |= ((P >> (2 * (15 - k) + 1)) & 1) << 1;
	} else if (k == 16) {
		r = (P >> 1) & 1;
	}
	return r;
}

// ------------------------------------------------------------------------ host link
void System::link_byte_out(uint8_t wire) {
	uint8_t v = rev8(wire);
	if (glue.link_byte == 0) glue.link_reply = slave ? slave->reply_for_next_word() : 0;
	glue.link_word |= (uint32_t)v << (8 * glue.link_byte);
	glue.link_rx = rev8((uint8_t)(glue.link_reply >> (8 * glue.link_byte)));
	if (++glue.link_byte == 4) {
		link_words++;
		if (slave) slave->word(glue.link_word);
		glue.link_byte = 0;
		glue.link_word = 0;
	}
}

// ------------------------------------------------------------------------ flash (JEDEC)
// SST39SF040 software command sequences [W: SST datasheet]: unlock 5555=AA, 2AAA=55, then
// A0 (byte program), 80 + unlock + 30 (4 KB sector erase) / 10 (chip erase), 90 (ID), F0 (reset).
// Program and erase complete at once, so DQ7 polling reads true data immediately.
void System::flash_write(uint32_t off, uint8_t v) {
	uint32_t a15 = off & 0x7FFF;
	if (fl.mode == 1) {  // program
		flash[off] &= v;
		fl.programs++;
		fl.mode = 0;
		fl.cycle = 0;
		return;
	}
	if (v == 0xF0) { fl.mode = 0; fl.cycle = 0; return; }
	if (fl.cycle == 0 && a15 == 0x5555 && v == 0xAA) { fl.cycle = 1; return; }
	if (fl.cycle == 1 && a15 == 0x2AAA && v == 0x55) { fl.cycle = 2; return; }
	if (fl.cycle == 2) {
		fl.cycle = 0;
		if (fl.mode == 2) {  // second half of an erase
			if (v == 0x30) { memset(&flash[off & ~0xFFFu], 0xFF, 0x1000); fl.erases++; }
			else if (a15 == 0x5555 && v == 0x10) { std::fill(flash.begin(), flash.end(), 0xFF); fl.erases++; }
			fl.mode = 0;
			return;
		}
		if (a15 == 0x5555 && v == 0xA0) { fl.mode = 1; return; }
		if (a15 == 0x5555 && v == 0x80) { fl.mode = 2; return; }
		if (a15 == 0x5555 && v == 0x90) { fl.mode = 3; return; }
	}
	note("flash: unexpected write %05x=%02x (cycle %d mode %d)", off, v, fl.cycle, fl.mode);
	fl.cycle = 0;
}

// ------------------------------------------------------------------------ MMIO
uint32_t System::io_read(uint32_t a, int size) {
	if (a - IO_BASE < 0x10000) {
		uint32_t o = a - IO_BASE;
		switch (o) {
		case MSS_CONFIG: case MSS_TIM_CTRL: case MSS_SDR_MODE: case MSS_SDR_CTRL:
			return mss[o / 4];
		case INT_IRQ_STATUS: return raw_status() & intc.enable;
		case INT_IRQ_RAW_STATUS: return raw_status();
		case INT_IRQ_ENABLE: return intc.enable;
		case REMAP_ALIAS_ENABLE: return alias_enable;
		case TIMER0_LOAD: return timer0.load;
		case TIMER0_CONTROL: return timer0.ctrl;
		case TIMER0_VALUE: {
			pr.bad = true;   // depends on the time
			if (timer0.next == ~0ull) return timer0.load;
			uint64_t left = (timer0.next - t) / cfg.steps_per_timer_count;
			return (uint32_t)left;
		}
		case DMA0_CONTROL: return dma0.ctrl;
		case DMA0_SRC: return dma0.src;
		case DMA0_DST: return dma0.dst;
		case DMA0_TRANS_CNT: return dma0.cnt;
		case DMA0_CUR_TRANS_CNT: return dma0.cur_cnt;
		case UART0_CONTROL: return uart0.control;
		case UART0_RBR:
			pr.bad = true;   // pops the FIFO
			if (uart0.lcr & 0x80) return uart0.dll;
			if (!uart0.rx.empty()) {
				uint8_t b = uart0.rx.front();
				uart0.rx.pop_front();
				update_irq();
				return b;
			}
			return 0;
		case UART0_IER: return (uart0.lcr & 0x80) ? uart0.dlm : uart0.ier;
		case UART0_IIR:
			if ((uart0.ier & 1) && !uart0.rx.empty()) return 0xC4;  // RX data available, FIFOs on
			return 0xC1;
		case UART0_LCR: return uart0.lcr;
		case UART0_MCR: return uart0.mcr;
		case UART0_LSR: return uart_lsr();
		case UART0_MSR: return 0;
		case UART0_SCR: return uart0.scr;
		}
	} else if (a - G_BASE < 0x100) {
		uint32_t o = a - G_BASE;
		switch (o) {
		case G_IN: return (glue.in100c & ~3u) | panel_bits();
		case G_CTL: return glue.ctl1010;
		case G_SPI: return glue.spi1014;
		case G_DSPFLAG: return glue.dsp_flag ? 8 : 0;
		case G_LINKCTL: return (glue.link_ctl & ~2u) | 2;  // bit 1: byte done (transfer is instant)
		case G_LINKDATA: return glue.link_rx;
		case G_OUT4: return glue.out1004;
		case G_PANEL: return glue.panel1008;
		}
	}
	n_unmapped++;
	note("read%d %08x (unmapped) pc=%08x", size * 8, a, vv_arm7_reg(core, 15));
	return 0;
}

void System::io_write(uint32_t a, uint32_t v, int size) {
	pr.bad = true;
	if (a - FLASH_BASE < 0x100000 || (a < 0x100000 && (alias_enable & 2))) {
		// the bootloader's RAM-or-flash probe writes a word to 0xd0000000; byte commands only
		if (size != 1) { note("flash write%d %08x=%x ignored", size * 8, a, v); return; }
		flash_write(a & (FLASH_SIZE - 1), (uint8_t)v);
		return;
	}
	if (a - IO_BASE < 0x10000) {
		uint32_t o = a - IO_BASE;
		switch (o) {
		case MSS_CONFIG: case MSS_TIM_CTRL: case MSS_SDR_MODE: case MSS_SDR_CTRL:
			mss[o / 4] = v; return;
		case MSS_STATUS_CLEAR: return;
		case INT_IRQ_ENABLE: intc.enable |= v; update_irq(); return;
		case INT_IRQ_ENABLE_CLEAR: intc.enable &= ~v; update_irq(); return;
		case INT_IRQ_SOFT: intc.raw_latched = v; update_irq(); return;
		case REMAP_ALIAS_ENABLE: alias_enable = v; return;
		case TIMER0_LOAD: timer0.load = v & 0xFFFF; return;
		case TIMER0_CONTROL:
			timer0.ctrl = v;
			if (v & 0x80)  // bit 7 enable, bit 6 periodic, bits 3:2 prescale (01 = /16)
				timer0.next = t + (uint64_t)(timer0.load + 1) * cfg.steps_per_timer_count;
			else
				timer0.next = ~0ull;
			return;
		case TIMER0_CLEAR: timer0.pending = false; update_irq(); return;
		case DMA0_CONTROL:
			dma0.ctrl = v;
			if ((v & 6) == 6) { dma0.cur_cnt = dma0.cnt; dma_start(); }
			return;
		case DMA0_SRC: dma0.src = v; return;
		case DMA0_DST: dma0.dst = v; return;
		case DMA0_TRANS_CNT: dma0.cnt = v; dma0.cur_cnt = v; return;
		case UART0_CONTROL: uart0.control = v; return;
		case UART0_RBR:
			if (uart0.lcr & 0x80) uart0.dll = v & 0xFF;
			else if (uart_tx.size() < uart_tx.capacity()) uart_tx.push_back((uint8_t)v);
			return;
		case UART0_IER:
			if (uart0.lcr & 0x80) uart0.dlm = v & 0xFF;
			else { uart0.ier = v & 0x0F; update_irq(); }
			return;
		case UART0_IIR:  // FCR on write
			uart0.fcr = v;
			if (v & 2) { uart0.rx.clear(); update_irq(); }
			return;
		case UART0_LCR: uart0.lcr = v & 0xFF; return;
		case UART0_MCR: uart0.mcr = v; return;
		case UART0_SCR: uart0.scr = v; return;
		}
	} else if (a - G_BASE < 0x100) {
		uint32_t o = a - G_BASE;
		if (on_glue_write) on_glue_write(a, v);
		switch (o) {
		case G_OUT4: glue.out1004 = v; return;
		case G_PANEL:
			if (v & 4) { glue.panel_k = 0; glue.leds = glue.led_shift; }        // latch
			else if ((v & 8) && !(glue.panel1008 & 8)) {                        // clock rising edge
				// bits 0..1: the two lanes out (LEDs), shifted with the inputs, two bits a clock
				// from bit 0 [S]; shown from the next latch
				if (glue.panel_k < 16) glue.led_shift = (glue.led_shift & ~(3u << (2 * glue.panel_k))) | ((v & 3) << (2 * glue.panel_k));
				glue.panel_k++;
			}
			glue.panel1008 = v;
			return;
		case G_CTL: glue.ctl1010 = v; return;
		case G_SPI: glue.spi1014 = v; return;
		case G_LCDCTL: glue.lcd_ctl = v; return;
		case G_LCDDATA: {
			// 0x1000_1020 bit 0: data (1) or command; bits 2 and 3: the left and right controller's
			// select, both at once for the set-up commands [S: the firmware writes 0x0c/0x1c while
			// setting up, 0x34/0x38 before commands, 0x15/0x19 before data]
			const uint8_t b = (uint8_t)v;
			for (int c = 0; c < 2; c++) {
				if (!((glue.lcd_ctl >> (2 + c)) & 1)) continue;
				if (glue.lcd_ctl & 1) {
					lcd.ram[c][lcd.page[c]][lcd.col[c]] = b;
					lcd.col[c] = (lcd.col[c] + 1) & 63;
					lcd.writes++;
				} else if ((b & 0xFE) == 0x3E) lcd.on[c] = b & 1;    // KS0108: display on/off
				else if ((b & 0xC0) == 0x40) lcd.col[c] = b & 63;     // Y address
				else if ((b & 0xF8) == 0xB8) lcd.page[c] = b & 7;     // X address (page)
				else if ((b & 0xC0) == 0xC0) lcd.start[c] = b & 63;   // display start line
			}
			return;
		}
		case G_28: glue.r1028 = v; return;
		case G_LINKCTL:
			if ((v & 4) && !(glue.link_ctl & 4)) { glue.link_byte = 0; glue.link_word = 0; }
			glue.link_ctl = v;
			return;
		case G_LINKDATA: link_byte_out((uint8_t)v); return;
		}
	}
	n_unmapped++;
	note("write%d %08x=%08x (unmapped) pc=%08x", size * 8, a, v, vv_arm7_reg(core, 15));
}

}  // namespace vv7
