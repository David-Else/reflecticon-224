// dppro::Unit - one DP Pro: the 68340 host model running the OS, the two ESP2 cores, the panel.
// This is the object a Reflecticon kit machine would own (the DP/4's dp4::Machine counterpart).
//
//   Unit u;
//   u.load_rom(image);            // 1 MB interleaved OS image (tools/interleave.py output)
//   u.load_ram(bytes);            // optional battery RAM (1 MB image from ram())
//   u.power_on();
//   u.run(n, in, out);            // n frames at fs(), interleaved stereo float, either may be null
//   u.key(raw, down); u.knob(steps);
//   u.panel.line(0/1), u.panel.led_on
//
// Musashi's CPU state is per thread here (the M68K_TLS change, m68kconf_dppro.h). Each Unit owns a saved CPU
// context; run() takes the unit's own lock, installs its context and machine on the calling thread, runs, and
// saves the context again. So several units run at once on different threads (plugin hosts with many
// instances), and in turn on one thread.
#pragma once
#include "audio.hpp"
#include "machine.hpp"
#include "panel.hpp"
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <string>
#include <vector>

namespace dppro {

class Unit {
public:
	Unit();
	~Unit();
	Unit(const Unit &) = delete;
	Unit &operator=(const Unit &) = delete;

	bool load_rom(const std::vector<uint8_t> &image);
	void load_ram(const std::vector<uint8_t> &bytes);
	std::vector<uint8_t> ram() const { return m.ram; }
	void power_on();

	// Runs the host and both DSPs for n sample frames. in/out: interleaved L/R, full scale = 1.0.
	void run(size_t n, const float *in, float *out);
	void run_seconds(double s) { run((size_t)(s * fs), nullptr, nullptr); }

	// Panel key by raw code (panel.hpp key_name), Value knob detents (+ up, - down). Knob steps
	// are fed one per knob_spacing seconds, after any still queued (the OS merges detents that come
	// faster than its debounce and accelerates below 20 ms; notes 2026-12-03-0405, 2026-12-07-1543).
	void key(int raw, bool down);
	void knob(int steps);
	double knob_spacing = 0.2;
	void press(int raw, double hold_s = 0.1); // key down now, up after hold_s

	double fs = 48000.0;   // the OS's internal clock default (clock code 4) [V notes 2026-12-01-0345]
	bool dsp = true;       // false: run only the host (fast; the ESPs stay suspended)
	// Converter resolution in bits: 24 = the ADC-24 option (and the default: renders as before), 20 = the
	// stock A/D and D/A [manual v1.10: "upgrades ... converters from 20-bit to 24-bit"]. The serial words
	// are 24 bits, MSB first, 64 BCLK per frame [V: SCLK0_REG0/1 = $1F1800/$3F3820 on both chips].
	int conv_bits = 24;
	Machine m;
	AudioBus bus;
	Panel panel;
	uint64_t frames() const { return frame_; }
	double seconds() const { return frame_ / fs; }

	// Call an OS routine on this unit's own CPU, as part of its normal run. At the next pass of the main loop
	// ($856: `jsr $3B02; jsr $3BF6; bra $856`, the scheduler between two task steps, so nothing is half done)
	// the CPU is sent to fn(args...), 32-bit arguments pushed right to left. It returns through a trampoline in
	// RAM the OS never uses ($2FFE00; the OS writes nothing above $21FFFF) that stores d0, pops the arguments and
	// jumps back to $856. The machine keeps running meanwhile (DSPs, timers, interrupts), so routines that talk
	// to the ESPs work. Calls queue (up to 16) and run one per main-loop pass during the following run() calls.
	// screen != 0: run only if the OS's current screen ($2032E0) is that one when the call's turn comes, else skip.
	// keep_result: do not replace os_call_result() with this call's d0. flag_after != 0: write the long 1 there
	// once the call has returned. false if the queue is full.
	bool os_call(uint32_t fn, std::initializer_list<uint32_t> args, uint32_t screen = 0, bool keep_result = false,
	             uint32_t flag_after = 0);
	bool os_call_busy() const { return call_state_ != 0 || calls_n_ != 0; }
	int os_calls_queued() const { return calls_n_ + (call_state_ != 0); }   // calls waiting, and the one running
	uint32_t os_call_result() const { return call_d0_; }   // d0 of the last call that ran (and kept its result)
	unsigned os_calls_done = 0, os_call_stack_errors = 0;   // checked when a call returns to $856: A7 as before
	// The OS's set-parameter path, as a knob detent on a Params page uses it [V: notes 2026-12-07-1625]:
	// $562D2(chip << 8 | section, entry, raw value) stores the value in the edit buffer and updates the ESP
	// ($55A46): the same host writes as the detent that ends on that value. It does not clamp: keep value in the
	// parameter's lo..hi. chip 0 = ESP-A, 1 = ESP-B; section 0 = Mixer, 1 = Algo; entry = descriptor entry
	// (`entry` in build/pages/values_*.json). Then, if that chip's Params screen is showing, its handler re-reads
	// the page (op 0, flag -1, as the screen code does after a knob op: the shown value $200AAC and the line
	// buffers) and the OS's redraw request ($201428, served by $21C42 -> $21D1A) sends the screen to the panel.
	// os_call_result(): $562D2's d0, 0 = done.
	// Thread-safe (both calls are queued under the unit lock); false if the queue is full.
	bool set_param(int chip, int section, int entry, int value);
	// The OS's effect loader, as the Algo page uses it [V: notes 2026-12-07-1855]. Once the load task is idle
	// ($2034B0 = $C), $51536(chip << 8 | 1, family, index, var, 1) asks it to load variation var of algorithm
	// (family, index) on that chip; both the Var field (1 s after the last detent) and Enter on the algorithm field call
	// it so. If that algorithm is already running, the task only copies the variation's parameter block and modulation
	// block from ROM into the edit buffer and sends the parameters to the ESP (load state $11); otherwise it loads the
	// algorithm. load_variation passes the algorithm the chip runs (the preset's id pair, read when the call starts);
	// load_algorithm the one given (family, index = descriptor +6, +8). var: 0 .. count - 1 (the OS loads variation 0
	// for larger values, except $FF, "*User Variation*", which it takes as an index and copies from past the table:
	// refused here, as is anything above 254). Once the task is idle again, the screen is redrawn if it is that chip's Algo page (its shown
	// algorithm and variation set, its handler's redraw) or Params page (as after set_param), then the redraw request
	// $201428. os_call_result(): $51536's d0, 0 = request accepted. loading(): a load is queued or running.
	// Thread-safe; false if the queue is full.
	bool load_variation(int chip, int var);
	bool load_algorithm(int chip, int family, int index, int var);
	// The OS's effect (program) recall, as Enter on the Select Effect page does it [V: notes 2026-12-07-1915].
	// number = bank * 1000 + index, as the OS numbers effects ($200E2C): 0-127 and 1000-1127 are the two user banks
	// in battery RAM; 2000-2127 and 3000-3005 the 134 ROM effects (2000 = DepTh oF SpaCe, the factory default;
	// 2001 = MaJestiC HaLL, the first one the knob reaches; 3005 = Stereo Mix Template). Once the load task is idle,
	// $1C65E(bank, index, 1) checks the slot, resets both chips' Params pages and starts the full load of the 340-byte
	// preset where it lies ($5130A); the task copies it into the edit buffer and loads both ESPs, then sets the
	// current effect number. Then, as the Enter key does, the Select Effect page is redrawn if it is showing ($1C076,
	// op 0) and its pending-selection flag $2003F2 cleared; once the task is idle again, either chip's Algo or Params
	// page is redrawn as after load_algorithm. os_call_result(): $1C65E's d0, 0 = load started, $301 = empty slot.
	// Thread-safe; false if the queue is full or the number is out of range.
	bool load_effect(int number);
	// A Set Tweak slot, as a knob detent on the Set Tweak Params page sets it [V: notes 2026-12-07-1915]: slot 0-7
	// (Param A1-A8 / B1-B8) to the running algorithm's descriptor entry `entry` (as in set_param), or -1 = Undefined.
	// The OS stores the entry's parameter number (entry record byte +5, which differs from the entry index in 130 of
	// the 888 entries), or $FF, at preset +$86 + slot (A) / +$11E + slot (B); nothing goes to the ESP. Done at the
	// main loop's safe point with the OS's edited mark ($112C6(1)), then the chip's Params page re-reads if showing
	// (as after set_param). false if the
	// queue is full or the arguments are out of range; an entry past the algorithm's list stores $FF, as the OS does.
	bool set_tweak(int chip, int slot, int entry);
	// Modulation, as the Mod A/B, Tweak and LFO pages set it [V: notes 2026-12-07-1915]. Each stores the preset bytes
	// at the main loop's safe point, with the OS's edited mark ($112C6(1)) and the notice its page code sends; then
	// the page is redrawn if showing (the page handler's op 0, draw; its ops 3-5 are knob steps).
	// set_mod_slot: modulation slot 0-3 of a chip, 8 bytes at its modulation block + $E + 8 * slot (preset +$9C A,
	// +$134 B): source 0-15 (flag byte low nibble) and map 0-15 (high nibble), destination code 0-127 with
	// bit 7 = Method Absolute, source min and max 0-127, destination min and max (words; the destination's raw units
	// with Absolute, range and result with Additive). Destination codes: 0 Off; 1-8 mixer parameters, which ones by
	// routing (1 ANA Inp Level, 2 ANA Inp Balance, 5/6 the other ESP's input level/balance, 7/8 Out Level / Out Mix);
	// 20 + n = the running algorithm's descriptor entry n (build/pages/mod_lists.json has the lists). Then the notice the page's field routines send: if the source,
	// map or destination code changed, the chip's modulation rebuild after $28 ticks ($5531E($28, 1 << chip) ->
	// $565A6); otherwise (method, ranges) an immediate refresh ($5531E(0, 0)), under which a source's current output
	// stays as it is until the source moves, as on the panel.
	// set_mod_knob: Knob1 / Knob2 Mod Value (the Tweak page; DP Cntr1 / DP Cntr2 as a modulation source), 0-127, at
	// the chip's modulation block +0 (knob 0 = ESP-A's block, preset +$8E; knob 1 = ESP-B's, +$126). The modulation
	// engine reads it live. (The panel also sends it as a MIDI controller when that is enabled, $63E2: not here.)
	// set_lfo: LFO 1 / 2 (lfo 0 / 1): rate code at preset +$1A + 2 * lfo, shape (low nibble) and phase (high nibble)
	// at +$1B + 2 * lfo; then the LFO is re-set from them ($160CE(lfo)).
	// false if the queue is full or a value is out of range.
	bool set_mod_slot(int chip, int slot, int source, int map, int dest, bool absolute, int src_min, int src_max,
	                  int dest_min, int dest_max);
	bool set_mod_knob(int knob, int value);
	bool set_lfo(int lfo, int rate, int shape, int phase);
	bool loading();
	unsigned os_calls_dropped = 0;   // calls whose wait condition did not hold within 10 s (dropped)
	// Real-time use (a plugin's audio thread): no panel trace, no I/O log, so run() and the calls above never
	// allocate. The calls queue at most 16 OS calls (each of the calls above takes 1-6): false when full.
	void set_realtime(bool on) { panel.logging = !on; m.io_logging = !on; }

private:
	// One queued OS call (os_call and the calls above build them). Fixed size, in a fixed ring: queueing one, and
	// running it, never allocates (the plugin drives the unit from the audio thread).
	struct Call {
		uint32_t fn = 0;   // 0: no call, only prepare (at the safe point)
		uint32_t args[8] = {};
		uint8_t nargs = 0;
		uint32_t screens[2] = {};   // run only if the current screen is one of these (none: any), else skip
		uint8_t nscreens = 0;
		bool keep = false;
		uint32_t flag_after = 0;
		uint32_t wait_addr = 0, wait_val = 0;   // hold the call until the long at wait_addr equals wait_val (10 s max)
		void (*prepare)(Unit &, Call &) = nullptr;      // run just before the call starts (may set args or RAM)
		void (*done)(Unit &, const Call &) = nullptr;   // run once the call has returned (with flag_after)
		int p[10] = {};                                 // prepare's and done's own values
		uint64_t wait_deadline = 0;
	};
	static Call mk_(uint32_t fn, std::initializer_list<uint32_t> args, std::initializer_list<uint32_t> screens = {},
	                bool keep = false, uint32_t flag_after = 0);
	static constexpr int kCalls = 16;
	Call calls_[kCalls];
	int calls_head_ = 0, calls_n_ = 0;
	Call &call_at_(int i) { return calls_[(calls_head_ + i) % kCalls]; }
	void push_(const Call &c) { calls_[(calls_head_ + calls_n_) % kCalls] = c; calls_n_++; }   // room checked first
	void pop_() { calls_head_ = (calls_head_ + 1) % kCalls; calls_n_--; }
	Call cur_;   // the call on the CPU, for its done routine
	uint32_t call_d0_ = 0, call_flag_after_ = 0, call_sp_ = 0;
	bool call_keep_ = false;
	int call_state_ = 0;   // 0 no call on the CPU, 2 one running
	void start_call_();
	void push_load_(int chip, std::initializer_list<uint32_t> args, bool ids_now);
	void push_page_redraws_(int chip);
	// panel events (key, knob detent) by frame, in order; a full queue drops new ones
	struct Ev { uint64_t frame; int kind, arg; };
	static constexpr int kEvs = 64;
	Ev ev_[kEvs] = {};
	int ev_n_ = 0;
	void add_ev_(Ev e);
	std::vector<uint8_t> ctx_;
	double next_frame_clock_ = 0;
	uint64_t frame_ = 0;
	uint64_t next_knob_frame_ = 0;
	int irq_ = 0;
	mutable std::mutex mu_;   // run() and the calls' queue against the API's other callers
	friend struct UnitGlue;
	friend class SideCpu;
};

// A second 68340 that runs single OS routines over a copy of a unit's RAM, to read what the OS would show
// without touching the running unit (the DP/4 PageReader's counterpart). It has the unit's ROM and SIM40
// state but no ESPs, panel, timers or interrupts; a routine runs until it returns to a sentinel. call() installs
// its context on the calling thread's CPU (Musashi's state is per thread); that thread's next Unit::run()
// reinstalls its own. copy_from() takes the unit's lock.
class SideCpu {
public:
	SideCpu() = default;
	SideCpu(const SideCpu &) = delete;
	SideCpu &operator=(const SideCpu &) = delete;

	// Copy the unit's machine state (ROM, RAM, SIM40) and CPU context. The stack for calls starts 2 KB below
	// the unit's stack pointer.
	void copy_from(const Unit &u);
	// Call fn(args...) as the OS's C code does (32-bit arguments pushed right to left, result in d0).
	// *ok = false if it did not return within max_cycles CPU cycles.
	uint32_t call(uint32_t fn, std::initializer_list<uint32_t> args, bool *ok = nullptr, uint64_t max_cycles = 20000000);
	uint64_t last_cycles = 0;   // CPU cycles the last call took
	Machine m;                  // the side bus: read and write its RAM between calls
private:
	std::vector<uint8_t> ctx_;
	uint32_t sp0_ = 0;
};

} // namespace dppro
