// dppro::Unit implementation and the Musashi glue for it (see unit.hpp).
#include "unit.hpp"
extern "C" {
#include "m68k.h"
}
#include <algorithm>
#include <cstring>
#include <mutex>

namespace dppro {

// Musashi's CPU state is per thread (M68K_TLS, m68kconf_dppro.h): each run installs its own context, so units
// on different threads run at once. These say whose run this thread is in.
static thread_local Unit *g_unit = nullptr; // the unit running on this thread; null in a side call
static thread_local Machine *g_m = nullptr; // the bus the CPU sees: g_unit->m, or a SideCpu's
static std::once_flag g_musashi_init;        // m68k_init builds the shared opcode tables once
static std::vector<uint8_t> g_fresh_ctx;     // the CPU as m68k_init leaves it: every power_on starts from it

// Unit::os_call's trampoline and mailbox, in RAM the OS never touches [V: notes 2026-12-07-1545 §4]
static const uint32_t kTramp = 0x2FFE00, kMail = 0x2FFE40, kMainLoop = 0x856;

struct UnitGlue {
	static Machine &m() { return *g_m; }
	static void main_loop_top() {
		if (!g_unit) return;
		Unit &u = *g_unit;
		if (u.call_state_ == 2 && u.m.r8(kMail + 4) && u.call_sp_) {   // back from the trampoline: same stack?
			if (m68k_get_reg(nullptr, M68K_REG_A7) != u.call_sp_) u.os_call_stack_errors++;
			u.os_calls_done++;
			u.call_sp_ = 0;
		}
		if (u.call_state_ == 0 && u.calls_n_) u.start_call_();
	}
};


} // namespace dppro

using dppro::UnitGlue;

extern "C" {
unsigned int m68k_read_memory_8(unsigned int a) { return UnitGlue::m().r8(a); }
unsigned int m68k_read_memory_16(unsigned int a) { return UnitGlue::m().r16(a); }
unsigned int m68k_read_memory_32(unsigned int a) { return UnitGlue::m().r32(a); }
void m68k_write_memory_8(unsigned int a, unsigned int v) { UnitGlue::m().w8(a, (uint8_t)v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { UnitGlue::m().w16(a, (uint16_t)v); }
void m68k_write_memory_32(unsigned int a, unsigned int v) {
	dppro::Machine &m = UnitGlue::m();
	if (m.fc == 7) { m.cpu_space_w32(a, v); return; }
	m.w32(a, v);
}
unsigned int m68k_read_disassembler_8(unsigned int a) { return UnitGlue::m().r8(a); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return UnitGlue::m().r16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return UnitGlue::m().r32(a); }
int dppro_int_ack(int level) {
	int v = UnitGlue::m().int_ack(level);
	return v < 0 ? (int)M68K_INT_ACK_AUTOVECTOR : v;
}
void dppro_reset_instr(void) {}
int dppro_illegal(int) { return 0; }
void dppro_set_fc(unsigned int fc) { UnitGlue::m().fc = fc; }
void dppro_instr_hook(unsigned int pc) {
	UnitGlue::m().pc_now = pc;
	if (pc == dppro::kMainLoop) UnitGlue::main_loop_top();   // before the instruction there executes
}
}

namespace dppro {

Unit::Unit() {
	m.esp[0] = &bus.esp[0];
	m.esp[1] = &bus.esp[1];
	m.on_panel_tx = [this](int c, uint8_t b) { if (c == 0) panel.put(b); };
	std::call_once(g_musashi_init, [] {
		m68k_init();
		g_fresh_ctx.resize(m68k_context_size());
		m68k_get_context(g_fresh_ctx.data());
	});
	ctx_.resize(m68k_context_size());
}

Unit::~Unit() {
	if (g_unit == this) { g_unit = nullptr; g_m = nullptr; }
}

bool Unit::load_rom(const std::vector<uint8_t> &image) {
	if (image.size() < 0x80000) return false;
	std::fill(m.rom.begin(), m.rom.end(), 0xff);
	std::copy(image.begin(), image.begin() + std::min(image.size(), m.rom.size()), m.rom.begin());
	return true;
}

void Unit::load_ram(const std::vector<uint8_t> &bytes) {
	std::copy(bytes.begin(), bytes.begin() + std::min(bytes.size(), m.ram.size()), m.ram.begin());
}

void Unit::power_on() {
	std::lock_guard<std::mutex> lk(mu_);
	g_unit = this;
	g_m = &m;
	// a reset leaves D0-D7/A0-A6 as they were: start from the same CPU every time, whatever this thread ran
	// before, so a unit's boot does not depend on the units booted before it (the OS pushes them at boot)
	m68k_set_context(g_fresh_ctx.data());
	m68k_set_cpu_type(M68K_CPU_TYPE_68020);
	m68k_pulse_reset();
	m68k_get_context(ctx_.data());
	next_frame_clock_ = Machine::kSysClk / fs;
	frame_ = 0;
	irq_ = 0;
}

// after every event at the same frame or earlier (stable, as the sort was)
void Unit::add_ev_(Ev e) {
	if (ev_n_ >= kEvs) return;
	int i = ev_n_;
	while (i > 0 && ev_[i - 1].frame > e.frame) { ev_[i] = ev_[i - 1]; i--; }
	ev_[i] = e;
	ev_n_++;
}

void Unit::key(int raw, bool down) { add_ev_({frame_, down ? 0 : 1, raw}); }

void Unit::press(int raw, double hold_s) {
	add_ev_({frame_, 0, raw});
	add_ev_({frame_ + (uint64_t)(hold_s * fs), 1, raw});
}

void Unit::knob(int steps) {
	uint64_t f = std::max(next_knob_frame_, frame_);
	for (int i = 0; i < std::abs(steps); i++) {
		add_ev_({f, 2, steps < 0 ? -1 : 1});
		f += (uint64_t)(knob_spacing * fs);
	}
	next_knob_frame_ = f;
}

void Unit::run(size_t n, const float *in, float *out) {
	std::lock_guard<std::mutex> lk(mu_);
	g_unit = this;
	g_m = &m;
	m68k_set_context(ctx_.data());
	const double cpf = Machine::kSysClk / fs;
	for (size_t i = 0; i < n; i++) {
		while (ev_n_ && ev_[0].frame <= frame_) {
			const Ev e = ev_[0];
			for (int k = 1; k < ev_n_; k++) ev_[k - 1] = ev_[k];
			ev_n_--;
			if (e.kind == 0) m.key(e.arg, true);
			else if (e.kind == 1) m.key(e.arg, false);
			else m.knob_step(e.arg);
		}
		// host up to the next frame boundary
		while ((double)m.cycles < next_frame_clock_) {
			int l = m.irq_level();
			if (l != irq_) { m68k_set_irq(l); irq_ = l; }
			int used = m68k_execute(64);
			m.tick(used > 0 ? (uint32_t)used : 64u);
		}
		next_frame_clock_ += cpf;
		if (call_state_ == 2 && m.r8(kMail + 4)) {
			if (!call_keep_) call_d0_ = m.r32(kMail);
			if (call_flag_after_) m.w32(call_flag_after_, 1);
			if (cur_.done) cur_.done(*this, cur_);
			call_state_ = 0;
		}
		// one sample frame on both DSPs
		// converters: 24-bit MSB-first words on the serial lines; a conv_bits-bit converter fills or
		// reads only the top conv_bits of them (the low bits are 0 from the ADC, ignored by the DAC)
		const int cb = conv_bits < 1 ? 1 : conv_bits > 24 ? 24 : conv_bits, drop = 24 - cb;
		auto q = [cb, drop](float x) {
			const double fsv = (double)(1 << (cb - 1));
			double v = std::max(-1.0, std::min(1.0, (double)x)) * fsv;
			return (int32_t)std::max(-fsv, std::min(fsv - 1, v)) * (1 << drop);
		};
		bus.adc_now[0] = in ? q(in[2 * i]) : 0;
		bus.adc_now[1] = in ? q(in[2 * i + 1]) : 0;
		if (dsp) bus.run_frame();
		if (out) {
			const int32_t l = drop ? (bus.dac[0] >> drop) * (1 << drop) : bus.dac[0];
			const int32_t r = drop ? (bus.dac[1] >> drop) * (1 << drop) : bus.dac[1];
			out[2 * i] = (float)(l / 8388608.0);
			out[2 * i + 1] = (float)(r / 8388608.0);
		}
		frame_++;
	}
	m68k_get_context(ctx_.data());
}

Unit::Call Unit::mk_(uint32_t fn, std::initializer_list<uint32_t> args, std::initializer_list<uint32_t> screens, bool keep,
                     uint32_t flag_after) {
	Call c;
	c.fn = fn;
	for (uint32_t a : args) if (c.nargs < 8) c.args[c.nargs++] = a;
	for (uint32_t x : screens) if (c.nscreens < 2) c.screens[c.nscreens++] = x;
	c.keep = keep;
	c.flag_after = flag_after;
	return c;
}

bool Unit::os_call(uint32_t fn, std::initializer_list<uint32_t> args, uint32_t screen, bool keep_result, uint32_t flag_after) {
	std::lock_guard<std::mutex> lk(mu_);
	if (calls_n_ >= kCalls || args.size() > 8) return false;
	Call c = mk_(fn, args, {}, keep_result, flag_after);
	if (screen) c.screens[c.nscreens++] = screen;
	push_(c);
	return true;
}

// the load task is idle when its state long is $C [V: $51536 sets $D, then 7 or 8; the task ends at $C]
static const uint32_t kLoadState = 0x2034B0, kLoadIdle = 0xC;

// $51536 once the task is idle; once it is idle again, the redraw of that chip's Algo or Params page if showing.
// Not through the screen code's dispatcher $11E4E: on an Algo page it also sets bit 1 of $2003F2 after the redraw,
// and the panel code then asks for a load of the page's shown values ~1 s later ($23CB0), so a stale shown variation
// would be loaded [V: notes 2026-12-07-1855 §3]. Instead, as a knob op does, the Algo page's shown values are set
// first (value table $200318 A / $200334 B: the algorithm's index in the current routing's list $511E2[$20483D], the
// variation) and its handler redraws ($FDB2 A / $1025A B, op 0); a Params page re-reads as after set_param.
void Unit::push_load_(int chip, std::initializer_list<uint32_t> args, bool ids_now) {
	Call load = mk_(0x51536, args);
	load.wait_addr = kLoadState;
	load.wait_val = kLoadIdle;
	load.p[0] = chip;
	if (ids_now)
		load.prepare = [](Unit &u, Call &c) {
			const uint32_t ids = c.p[0] ? 0x204849 : 0x204846;   // the preset's family, index, variation for this chip
			c.args[1] = u.m.r8(ids);
			c.args[2] = u.m.r8(ids + 1);
		};
	push_(load);
	push_page_redraws_(chip);
}

// Once the load task is idle: the chip's Algo page (shown values set, handler redraw) or Params page (re-read), if
// showing, then the redraw request.
void Unit::push_page_redraws_(int chip) {
	Call algo = mk_(chip ? 0x1025Au : 0xFDB2u, {0, 0, 0}, {chip ? 0x3FEu : 0x3FAu}, true, 0x201428);
	algo.p[0] = chip;
	algo.prepare = [](Unit &u, Call &c) {
		const int chip = c.p[0];
		const uint32_t ids = chip ? 0x204849 : 0x204846;
		const uint32_t vt = chip ? 0x200334 : 0x200318, list = u.m.r32(0x511E2 + 4 * u.m.r8(0x20483D));
		for (int i = 0; i < 64; i++) {
			const uint32_t d = u.m.r32(list + 4 * i);
			if (!d) break;
			if (u.m.r16(d + 6) == u.m.r8(ids) && u.m.r16(d + 8) == u.m.r8(ids + 1)) { u.m.w16(vt, (uint16_t)i); break; }
		}
		u.m.w16(vt + 2, u.m.r8(ids + 2));
	};
	Call params = mk_(chip ? 0x197A2u : 0x19342u, {0, 0xFFFFFFFFu, 0}, {chip ? 0x3FFu : 0x3FBu}, true, 0x201428);
	for (Call *c : {&algo, &params}) { c->wait_addr = kLoadState; c->wait_val = kLoadIdle; }
	push_(algo);
	push_(params);
}

bool Unit::load_variation(int chip, int var) {
	std::lock_guard<std::mutex> lk(mu_);
	if (var < 0 || var > 254 || calls_n_ + 3 > kCalls) return false;   // $FF would make the task copy from past the table
	push_load_(chip, {(uint32_t)(chip << 8 | 1), 0, 0, (uint32_t)var & 0xffu, 1}, true);
	return true;
}

bool Unit::load_algorithm(int chip, int family, int index, int var) {
	std::lock_guard<std::mutex> lk(mu_);
	if (var < 0 || var > 254 || calls_n_ + 3 > kCalls) return false;
	push_load_(chip, {(uint32_t)(chip << 8 | 1), (uint32_t)family, (uint32_t)index, (uint32_t)var & 0xffu, 1}, false);
	return true;
}

// Enter on the Select Effect page (screen $3F2, or Find Effect $3F3 with $20041C = 0; key handler $12696 -> $12872)
// takes the selected number ($200E2E), calls $1C65E(bank, index, 1), redraws ($1C076(0, -1, 0)) and clears $2003F2.
// $1C65E: $1C7E2 checks the bank (0-3) and gives the program number (bank * 128 + index) for $200E10; the slot's
// +$16 bit 7 must be set (else $301); with its last argument 1 it calls $641A(bank, index) unless $2003BE; it resets
// the Params A and B pages ($23872(5, 0), $23872(11, 0)) and calls $5130A(slot), which starts the full load (state 0);
// at its end the task writes the number to $200E2C and $200E2E ($51F18, $51F32).
bool Unit::load_effect(int number) {
	std::lock_guard<std::mutex> lk(mu_);
	const int bank = number / 1000, index = number % 1000;
	if (number < 0 || bank > 3 || index > 127 || (bank == 3 && index > 5) || calls_n_ + 6 > kCalls) return false;
	Call fx = mk_(0x1C65E, {(uint32_t)bank, (uint32_t)index, 1});
	fx.wait_addr = kLoadState;
	fx.wait_val = kLoadIdle;
	Call page = mk_(0x1C076, {0, 0xFFFFFFFFu, 0}, {0x3F2, 0x3F3}, true, 0x201428);
	page.done = [](Unit &u, const Call &) { u.m.w8(0x2003F2, 0); };
	push_(fx);
	push_(page);
	push_page_redraws_(0);
	push_page_redraws_(1);
	return true;
}

// The Params handler's set-and-draw routine $18DA6, section 2 ($191E6): knob value v selects entry v - 1 of the running
// algorithm's descriptor (0 or past the list: none); it stores that entry record's byte +5 (or $FF) at $2048AE + page
// (Params A) / $204946 + page (Params B), page = the section's remembered page ($200AE8 / $200AEE + 4) [V]. The knob
// code then marks the preset edited ($112C6(1): $2003F6, $200388, the panel's edited state), as here.
bool Unit::set_tweak(int chip, int slot, int entry) {
	std::lock_guard<std::mutex> lk(mu_);
	if (chip < 0 || chip > 1 || slot < 0 || slot > 7 || entry < -1 || entry > 254 || calls_n_ + 2 > kCalls) return false;
	Call w = mk_(0x112C6, {1}, {}, true, 0);   // the edited mark, as the Params knob code does after a Set Tweak change ($1975C)
	w.p[0] = chip, w.p[1] = slot, w.p[2] = entry;
	w.prepare = [](Unit &u, Call &c) {
		const int chip = c.p[0], slot = c.p[1], entry = c.p[2];
		const uint32_t ids = chip ? 0x204849 : 0x204846;
		uint8_t b = 0xFF;
		for (int d = 0; d < 42 && entry >= 0; d++) {
			const uint32_t a = u.m.r32(0x5113A + 4 * (uint32_t)d);
			if (u.m.r16(a + 6) != u.m.r8(ids) || u.m.r16(a + 8) != u.m.r8(ids + 1)) continue;
			if (entry < u.m.r16(a + 0xE)) b = u.m.r8(u.m.r32(a + 0x10) + 14 * (uint32_t)entry + 5);
			break;
		}
		u.m.w8((chip ? 0x204946u : 0x2048AEu) + (uint32_t)slot, b);
	};
	push_(w);
	push_(mk_(chip ? 0x197A2u : 0x19342u, {0, 0xFFFFFFFFu, 0}, {chip ? 0x3FFu : 0x3FBu}, true, 0x201428));
	return true;
}

// Modulation [V: the Mod page engine $1654A (state $200570 A / $200610 B), its field routines $17146 (source), $17292
// (source min), $173C2 (source max, map), $17712 (destination), $1571A (method, range), $15A7E (destination min/max);
// the Tweak page $25486 (knob value $24B22 family, after $112C6(1)); the LFO fields ($16232, $16320) and $160CE].
static const uint32_t kModBlock[2] = {0x2048B6, 0x20494E};
static const uint32_t kModPage[2] = {0x3FC, 0x400}, kModHandler[2] = {0x17BA2, 0x17BDE};
static const uint32_t kTweakPage = 0x3F4, kTweakHandler = 0x25486;

bool Unit::set_mod_slot(int chip, int slot, int source, int map, int dest, bool absolute, int src_min, int src_max,
                        int dest_min, int dest_max) {
	std::lock_guard<std::mutex> lk(mu_);
	if (chip < 0 || chip > 1 || slot < 0 || slot > 3 || source < 0 || source > 15 || map < 0 || map > 15 || dest < 0 || dest > 127 ||
	    src_min < 0 || src_min > 127 || src_max < 0 || src_max > 127 || dest_min < 0 || dest_min > 0xffff || dest_max < 0 ||
	    dest_max > 0xffff || calls_n_ + 3 > kCalls)
		return false;
	// the edited mark first, then the bytes and the notice the field routines send: a change of source, map or
	// destination asks for the chip's rebuild after $28 ticks ($17146, $173C2, $17712: $5531E($28, 1 << chip)); a
	// change of method, the source range or the destination range only refreshes the running modulation at once
	// ($17292, $1571A, $15A7E: $5531E(0, 0)), which leaves a source's current output as it is until it moves.
	push_(mk_(0x112C6, {1}, {}, true, 0));
	Call w = mk_(0x5531E, {0, 0}, {}, true, 0);
	const int vals[10] = {chip, slot, source, map, dest, absolute ? 1 : 0, src_min, src_max, dest_min, dest_max};
	std::copy(vals, vals + 10, w.p);
	w.prepare = [](Unit &u, Call &c) {
		const int chip = c.p[0], slot = c.p[1], source = c.p[2], map = c.p[3], dest = c.p[4], src_min = c.p[6], src_max = c.p[7],
		          dest_min = c.p[8], dest_max = c.p[9];
		const bool absolute = c.p[5] != 0;
		const uint32_t a = kModBlock[chip] + 0xE + 8 * (uint32_t)slot;
		const uint8_t f = (uint8_t)(map << 4 | source), d = (uint8_t)((absolute ? 0x80 : 0) | dest);
		const bool rebuild = u.m.r8(a) != f || (u.m.r8(a + 1) & 0x7f) != dest;
		u.m.w8(a, f);
		u.m.w8(a + 1, d);
		u.m.w8(a + 2, (uint8_t)src_min);
		u.m.w8(a + 3, (uint8_t)src_max);
		u.m.w16(a + 4, (uint16_t)dest_min);
		u.m.w16(a + 6, (uint16_t)dest_max);
		if (rebuild) c.args[0] = 0x28, c.args[1] = 1u << chip;
	};
	push_(w);
	push_(mk_(kModHandler[chip], {0, 0xFFFFFFFFu, 0}, {kModPage[chip]}, true, 0x201428));
	return true;
}

bool Unit::set_mod_knob(int knob, int value) {
	std::lock_guard<std::mutex> lk(mu_);
	if (knob < 0 || knob > 1 || value < 0 || value > 127 || calls_n_ + 2 > kCalls) return false;
	Call w = mk_(0x112C6, {1}, {}, true, 0);
	w.p[0] = knob, w.p[1] = value;
	w.done = [](Unit &u, const Call &c) { u.m.w8(kModBlock[c.p[0]], (uint8_t)c.p[1]); };   // after the mark, as the page does
	push_(w);
	push_(mk_(kTweakHandler, {0, 0xFFFFFFFFu, 0}, {kTweakPage}, true, 0x201428));
	return true;
}

bool Unit::set_lfo(int lfo, int rate, int shape, int phase) {
	std::lock_guard<std::mutex> lk(mu_);
	if (lfo < 0 || lfo > 1 || rate < 0 || rate > 255 || shape < 0 || shape > 15 || phase < 0 || phase > 15 || calls_n_ + 4 > kCalls)
		return false;
	Call w = mk_(0x112C6, {1}, {}, true, 0);
	w.p[0] = lfo, w.p[1] = rate, w.p[2] = shape, w.p[3] = phase;
	w.done = [](Unit &u, const Call &c) {
		u.m.w8(0x204842 + 2 * (uint32_t)c.p[0], (uint8_t)c.p[1]);
		u.m.w8(0x204843 + 2 * (uint32_t)c.p[0], (uint8_t)(c.p[3] << 4 | c.p[2]));
	};
	push_(w);
	push_(mk_(0x160CE, {(uint32_t)lfo}, {}, true, 0));
	for (int c = 0; c < 2; c++) push_(mk_(kModHandler[c], {0, 0xFFFFFFFFu, 0}, {kModPage[c]}, true, 0x201428));
	return true;
}

bool Unit::loading() {
	std::lock_guard<std::mutex> lk(mu_);
	if (call_state_ != 0 || m.r32(kLoadState) != kLoadIdle) return true;
	for (int i = 0; i < calls_n_; i++) if (call_at_(i).fn == 0x51536 || call_at_(i).fn == 0x1C65E) return true;
	return false;
}

bool Unit::set_param(int chip, int section, int entry, int value) {
	std::lock_guard<std::mutex> lk(mu_);
	if (calls_n_ + 2 > kCalls) return false;
	push_(mk_(0x562D2, {(uint32_t)(chip << 8 | section), (uint32_t)entry, (uint32_t)value & 0xffffu}, {}, false, 0));
	// as the screen code does after a knob op ($12176): the Params handler re-reads the page, then the redraw request
	push_(mk_(chip ? 0x197A2u : 0x19342u, {0, 0xFFFFFFFFu, 0}, {chip ? 0x3FFu : 0x3FBu}, true, 0x201428));
	return true;
}

// From the instruction hook, with this unit's context installed, before the instruction at $856 executes:
// start the next queued call whose conditions hold. A call whose wait condition does not hold yet stays at the head
// (the main loop goes on; it is tried again at the next pass) and is dropped after 10 s; a call whose screen is not
// showing is skipped.
void Unit::start_call_() {
	while (calls_n_) {
		Call &f = call_at_(0);
		if (f.wait_addr && m.r32(f.wait_addr) != f.wait_val) {
			if (!f.wait_deadline) f.wait_deadline = frame_ + (uint64_t)(10.0 * fs);
			if (frame_ < f.wait_deadline) return;
			os_calls_dropped++;
			pop_();
			continue;
		}
		if (f.nscreens) {
			const uint32_t now = m.r32(0x2032E0);
			bool on = false;
			for (int i = 0; i < f.nscreens; i++) on = on || f.screens[i] == now;
			if (!on) { pop_(); continue; }
		}
		break;
	}
	if (!calls_n_) return;
	cur_ = call_at_(0);
	pop_();
	if (cur_.prepare) cur_.prepare(*this, cur_);
	if (!cur_.fn) { cur_ = Call(); return; }   // memory work only; the next call waits for the next pass
	const uint16_t n = (uint16_t)(4 * cur_.nargs);
	const uint16_t code[] = {
		0x23C0, (uint16_t)(kMail >> 16), (uint16_t)kMail,                       // move.l d0, kMail
		0x13FC, 0x0001, (uint16_t)((kMail + 4) >> 16), (uint16_t)(kMail + 4),   // move.b #1, kMail+4
		0x4FEF, n,                                                              // lea n(a7), a7
		0x4EF9, (uint16_t)(kMainLoop >> 16), (uint16_t)kMainLoop,               // jmp $856
	};
	for (size_t i = 0; i < sizeof code / sizeof code[0]; i++) m.w16(kTramp + 2 * (uint32_t)i, code[i]);
	m.w8(kMail + 4, 0);
	uint32_t sp = m68k_get_reg(nullptr, M68K_REG_A7);
	call_sp_ = sp;
	for (int i = cur_.nargs; i-- > 0; ) { sp -= 4; m.w32(sp, cur_.args[i]); }
	sp -= 4;
	m.w32(sp, kTramp);
	m68k_set_reg(M68K_REG_A7, sp);
	m68k_set_reg(M68K_REG_PC, cur_.fn);
	call_keep_ = cur_.keep;
	call_flag_after_ = cur_.flag_after;
	call_state_ = 2;
}

void SideCpu::copy_from(const Unit &u) {
	std::lock_guard<std::mutex> lk(u.mu_);
	m = u.m;
	m.esp[0] = m.esp[1] = nullptr;   // ESP reads give $FF, writes go nowhere
	m.on_panel_tx = nullptr;
	m.on_watch = nullptr;
	m.watch_len = 0;
	m.ser.on_tx = nullptr;
	m.tmr[1].on_tout = nullptr;
	ctx_ = u.ctx_;
	sp0_ = (m68k_get_reg(ctx_.data(), M68K_REG_A7) - 0x800) & ~3u;
}

uint32_t SideCpu::call(uint32_t fn, std::initializer_list<uint32_t> args, bool *ok, uint64_t max_cycles) {
	g_unit = nullptr;   // this thread's next Unit::run() reinstalls its context (it always does)
	g_m = &m;
	m68k_set_context(ctx_.data());
	const uint32_t sentinel = sp0_ + 0x10;
	m.w16(sentinel, 0x60FE);   // bra.s * : where fn returns to
	uint32_t sp = sp0_;
	const uint32_t *a = args.begin();
	for (size_t i = args.size(); i-- > 0; ) { sp -= 4; m.w32(sp, a[i]); }
	sp -= 4;
	m.w32(sp, sentinel);
	m68k_set_reg(M68K_REG_SR, 0x2700);
	m68k_set_reg(M68K_REG_A7, sp);
	m68k_set_reg(M68K_REG_PC, fn);
	uint64_t used = 0;
	bool done = false;
	while (used < max_cycles) {
		used += (uint64_t)m68k_execute(2000);
		if (m68k_get_reg(nullptr, M68K_REG_PC) == sentinel) { done = true; break; }
	}
	last_cycles = used;
	if (ok) *ok = done;
	return m68k_get_reg(nullptr, M68K_REG_D0);
}

} // namespace dppro
