// REV2496 V-Verb control board around the vendored ARM7TDMI core: Triscend A7S on-chip
// peripherals (names from the A7S datasheet TCH305-0001, Appendix A), the external flash, and
// the board glue the firmware reaches at 0x1000_10xx (in the A7S's configurable logic, CSL).
//
// No firmware bytes live here: the flash image (or the app image for the stage-1 harness) is
// read from the user's own files at run time.
#pragma once
#include "arm7_core.h"
#include <cstdint>
#include <array>
#include <functional>
#include <string>
#include <vector>

namespace vv7 {

// The SHARC end of the byte-serial host link (0x1000102C/30). Words travel LSB byte first,
// framed by select (0x102C = 5) ... release (0x102C = 1). The board's wire carries each byte
// bit-reversed relative to the word value; the firmware does the reversal with a table, the
// slave sees plain words here.
struct LinkSlave {
	virtual ~LinkSlave() = default;
	// called when the first byte of a word is clocked; returns the word shifted back meanwhile
	virtual uint32_t reply_for_next_word() = 0;
	// called when the fourth byte has been clocked: the complete word the ARM sent
	virtual void word(uint32_t w) = 0;
};

// A byte FIFO of fixed size (the UART's; nothing allocates while the unit runs).
template <size_t N> struct ByteFifo {
	std::array<uint8_t, N> b{};
	size_t head = 0, n = 0;
	bool empty() const { return n == 0; }
	size_t size() const { return n; }
	bool push_back(uint8_t v) { if (n == N) return false; b[(head + n++) % N] = v; return true; }
	uint8_t front() const { return b[head]; }
	void pop_front() { head = (head + 1) % N; --n; }
	void clear() { head = n = 0; }
};

// Host-side record of the port: every complete word, plus what the board did with it.
struct Config {
	// timing, in core steps (one step = one instruction or one pipeline-refill phase)
	// [?] core speed: 16 steps per microsecond assumed (ARM7TDMI at a 32 MHz bus, cache off).
	// TIMER0 counts the bus clock / 16 = 2 MHz (datasheet; 32 MHz bus implied by the UART
	// divisor), so one count = 0.5 us = 8 steps and LOAD 2000 gives a ~1 ms tick.
	uint32_t steps_per_timer_count = 8;
	uint32_t dsp_flag_half_period = 333;  // [?] 0x1000101C bit 3 toggles once per DSP block (~20 us)
	uint32_t chunk = 64;                  // event granularity of the run loop
	bool skip_idle = true;                // skip whole periods of a pure loop (see run_until)
};

class System {
public:
	explicit System(const Config &cfg = Config());
	~System();
	System(const System &) = delete;

	// ---- memory images
	std::vector<uint8_t> sram, sdram, flash;
	static constexpr uint32_t SDRAM_BASE = 0xC0000000, SDRAM_SIZE = 0x400000;
	static constexpr uint32_t FLASH_BASE = 0xD0000000, FLASH_SIZE = 0x80000;
	static constexpr uint32_t SRAM_BASE = 0xD1030000, SRAM_SIZE = 0x4000;

	uint32_t r32(uint32_t a);   // debugger-style access (no side effects on RAM/flash)
	void w32(uint32_t a, uint32_t v);
	uint8_t r8(uint32_t a);
	void w8(uint32_t a, uint8_t v);

	vv_arm7 *cpu() { return core; }
	uint64_t now() const { return t; }
	const uint64_t *clock() const { return &t; }

	// run until stop_pc is the next instruction, *or* max_steps elapse; returns true on stop_pc
	bool run_until(uint32_t stop_pc, uint64_t max_steps);
	// run for n steps (stop_pc disabled)
	void run(uint64_t n) { run_until(1, n); }
	volatile int stop_req = 0;
	void set_skip_idle(bool on) { cfg.skip_idle = on; }
	uint32_t steps_per_timer_count() const { return cfg.steps_per_timer_count; }

	// Call the firmware routine at fn (bit 0 set: Thumb code) with r0-r3 = a, in System mode on the System/User
	// stack below its pointer, interrupts masked, no devices running and no time passing. Calls it
	// makes to `hook` (bit 0 as fn's) are not run: on_hook(ctx, their r0-r3) is told of each and it returns at once.
	// The core, the LCD, the glue registers and the kCallWindow bytes of RAM below the stack pointer
	// are then put back as they were: the firmware reads stack it has not written (check_machine 6b
	// found loads failing when the call's stack writes were left). false: the core was
	// mid-instruction, max_steps ran out, the stack is not in RAM, or the call wrote at the bottom
	// of the window (it may have written below it).
	using CallHook = void (*)(void *ctx, const uint32_t r[4]);
	bool call(uint32_t fn, const uint32_t a[4], uint32_t hook, CallHook on_hook, void *ctx, uint64_t max_steps);
	static constexpr uint32_t kCallWindow = 4096;
	uint32_t call_sp = 0;     // the stack pointer the core had when the last call() began (it writes below it)
	uint32_t call_depth = 0;  // how far below call_sp the last call wrote, in bytes

	// ---- host inputs
	// queued onto the MIDI wire into UART0's receiver, one byte per 320 us; false (nothing queued)
	// if the 4096-byte wire queue has no room for all of them
	bool midi_in(const uint8_t *bytes, size_t n);
	bool midi_in(const std::vector<uint8_t> &bytes) { return midi_in(bytes.data(), bytes.size()); }
	LinkSlave *slave = nullptr;

	// ---- observation
	std::vector<std::string> log;       // unmapped accesses, odd events (bounded)
	uint64_t n_unmapped = 0;
	std::vector<uint8_t> uart_tx;       // MIDI out (the first 4096 bytes; reserved, so never reallocated)
	uint32_t cp15_c2 = 0, cp15_c6 = 0;
	std::function<void(uint32_t a, uint32_t v)> on_glue_write;  // optional tap
	uint64_t link_words = 0;
	uint64_t skipped_steps = 0;         // steps skipped in pure loops (Config::skip_idle)

	// ---- A7S state (public for tests)
	struct {
		uint32_t enable = 0, raw_latched = 0;
	} intc;
	struct {
		uint32_t load = 0, ctrl = 0;
		uint64_t next = ~0ull;
		bool pending = false;
	} timer0;
	struct {
		uint32_t ctrl = 0, src = 0, dst = 0, cnt = 0, cur_cnt = 0;
	} dma0;
	struct {
		uint32_t control = 0, ier = 0, lcr = 0, mcr = 0, scr = 0, dll = 0, dlm = 0, fcr = 0;
		ByteFifo<16> rx;               // the 16550's receive FIFO
		uint64_t next_rx = 0;          // when the next queued byte "arrives"
		ByteFifo<4096> rx_wire;        // bytes still on the wire (queued by midi_in)
	} uart0;
	uint32_t alias_enable = 0xE;    // REMAP_ALIAS_ENABLE_REG: 0xE after a system reset (flash at 0)
	uint32_t mss[6] = {};           // MSS_* (external memory interface): stored only

	// ---- glue (CSL) state
	struct {
		uint32_t out1004 = 0, panel1008 = 0, ctl1010 = 0, spi1014 = 0, lcd_ctl = 0, r1028 = 0;
		uint32_t in100c = 0;        // converter status inputs, bits 2.. (host-driven)
		uint32_t panel_in = 0;      // keys/encoders, firmware layout (see panel_bits)
		uint32_t panel_k = 0;
		uint32_t led_shift = 0, leds = 0;   // the LED word shifted out on the chain; as latched
		uint32_t link_ctl = 0;
		uint32_t link_word = 0, link_reply = 0;
		int link_byte = 0;
		uint8_t link_rx = 0;
		bool dsp_flag = false;
		uint64_t dsp_next = 0;
	} glue;
	// ---- the LCD: two KS0108-style controllers, 64 x 64 pixels each (left, right). What they hold
	// is what the firmware wrote through 0x1000_1020/1024; byte `col` of page `p` is column col,
	// rows 8p (bit 0) .. 8p+7 (bit 7). Display on/off and the start line are kept; the display is
	// drawn by the plugin's panel.
	struct Lcd {
		uint8_t ram[2][8][64] = {};
		uint8_t page[2] = {}, col[2] = {}, start[2] = {};
		bool on[2] = {};
		uint64_t writes = 0;
		bool pixel(int x, int y) const {   // x 0..127, y 0..63, as shown (start line applied)
			const int c = x >> 6;
			if (!on[c]) return false;
			const int r = (y + start[c]) & 63;
			return (ram[c][r >> 3][x & 63] >> (r & 7)) & 1;
		}
	} lcd;
	uint32_t steps_per_rx_byte = 5120;  // MIDI byte time at 31250 baud (320 us) at 16 steps/us

	// ---- flash (JEDEC, SST-style 39SF040 command set) state
	struct {
		int cycle = 0;              // unlock sequence position
		int mode = 0;               // 0 read, 1 after 0xA0 (program next), 2 after 0x80 (erase setup), 3 ID
		uint64_t programs = 0, erases = 0;
	} fl;

private:
	Config cfg;
	vv_arm7 *core;
	uint64_t t = 0;
	volatile int irq_line = 0;
	void update_irq();
	bool events();
	// pure-loop skipping (run_until): a probe follows the core from a state s0 at pc0 while it
	// records the old value of every RAM byte written; any I/O write, time-dependent or
	// side-effecting read, or log note spoils it
	struct Probe {
		bool on = false, bad = false;
		int n = 0, cool = 0;
		uint32_t pc0 = 0, ic0 = 0;
		uint64_t t0 = 0;
		vv_arm7_state s0;
		uint32_t addr[64];
		uint8_t old[64];
	} pr;
	void pr_write(uint32_t a, const uint8_t *p, int n);
	bool pr_restored() const;
	void pr_check(uint64_t start, uint64_t end);
	uint32_t uart_lsr();
	uint32_t panel_bits();
	uint32_t raw_status();
	uint8_t *ram_ptr(uint32_t a, uint32_t n);
	void note(const char *fmt, ...);
	// bus
	uint32_t io_read(uint32_t a, int size);
	void io_write(uint32_t a, uint32_t v, int size);
	void flash_write(uint32_t off, uint8_t v);
	void dma_start();
	void link_byte_out(uint8_t wire);
	static uint32_t b_r32(void *, uint32_t);
	static uint32_t b_r16(void *, uint32_t);
	static uint8_t b_r8(void *, uint32_t);
	static void b_w32(void *, uint32_t, uint32_t);
	static void b_w16(void *, uint32_t, uint16_t);
	static void b_w8(void *, uint32_t, uint8_t);
	static uint32_t b_cpr(void *, int, int, int, int, int);
	static void b_cpw(void *, int, int, int, int, int, uint32_t);
};

inline uint8_t rev8(uint8_t b) {
	b = (b & 0xF0) >> 4 | (b & 0x0F) << 4;
	b = (b & 0xCC) >> 2 | (b & 0x33) << 2;
	b = (b & 0xAA) >> 1 | (b & 0x55) << 1;
	return b;
}

std::vector<uint8_t> read_file(const std::string &path);

}  // namespace vv7
