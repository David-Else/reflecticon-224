// dp4.cpp - Ensoniq DP/4 machine (see dp4.h for the map, timing and wiring, and what is guessed).
#include "dp4.h"
#include "../../ensoniq/cpu6303/hd6303.hpp"
#include <cstring>
#include <stdexcept>

namespace dp4 {

using ensoniq::ES5510;
using Cpu = hd6303::Cpu<Bus>;

static constexpr uint64_t kPeriod96 = 5375;   // one sample in 1/96 E cycles (55.99 E)
static constexpr int kSteps = 86;             // ESP instruction slots per sample

Machine::Machine(std::vector<uint8_t> os_rom, std::vector<uint8_t> data_rom, const ES5510::Options &esp_opt)
	: os_(std::move(os_rom)), data_(std::move(data_rom)) {
	if (os_.size() != 0x8000) throw std::runtime_error("OS ROM must be 32 KB (CPU $8000-$FFFF)");
	if (data_.size() != 0x20000) throw std::runtime_error("data ROM must be 128 KB");
	bus_.m = this;
	cpu_.reset(new Cpu(bus_, hd6303::Variant::MC6801));
	for (int i = 0; i < 4; i++) {
		esp_[i].reset(new ES5510(esp_opt));
		hook_ctx_[i] = {this, i};
		esp_[i]->set_transfer_hook(&Machine::on_transfer, &hook_ctx_[i]);
	}
	std::memset(ram_, 0, sizeof ram_);
}

Machine::~Machine() = default;

void Machine::power_on(uint8_t ram_fill) {
	std::memset(ram_, ram_fill, sizeof ram_);
	latch_ = 0; port1_ = 0; port2_in_ = 0xff;
	acia_ = Acia();
	panel_ = Panel();
	for (int i = 0; i < 4; i++) { esp_[i]->reset(); esp_[i]->set_halt_line(false); }
	for (auto &u : spr_written_) for (auto &v : u) v = -1;
	snapshots.clear(); transfers.clear(); midi_out.clear(); unknown_access.clear();
	knob_q_.clear();
	for (int i = 0; i < 4; i++) halt_releases[i] = halt_release_sample[i] = 0;
	last_transfer_sample = 0; unknown_count = midi_out_count = 0;
	link_ba_[0] = link_ba_[1] = link_dc_[0] = link_dc_[1] = 0;
	sample_ = 0;
	cpu_->cycles = 0;
	cpu_->reset();
	period_start96_ = cpu_->cycles * 96;
	period_end96_ = period_start96_ + kPeriod96;
}

uint64_t Machine::cpu_cycles() const { return cpu_->cycles; }
uint16_t Machine::cpu_pc() const { return cpu_->pc; }
bool Machine::cpu_stopped(std::string *why) const {
	if (why) *why = cpu_->why;
	return cpu_->stopped;
}

void Machine::on_transfer(void *ctx, uint8_t sel, uint8_t addr, int32_t gpr, uint64_t instr) {
	auto *h = static_cast<HookCtx *>(ctx);
	Machine *m = h->m;
	if ((sel == 0xa0 || sel == 0xe0) && addr >= 0xc0) m->spr_written_[h->unit][addr - 0xc0] = gpr & 0xffffff;
	m->last_transfer_sample = m->sample_;
	if (m->log_transfers)
		m->transfers.push_back({h->unit, m->sample_, sel, addr, gpr, instr, m->esp_[h->unit]->halted()});
}

void Machine::set_latch(uint8_t v) {
	uint8_t old = latch_;
	latch_ = v;
	for (int i = 0; i < 4; i++) {
		bool halt = (v >> (4 + i)) & 1;
		bool was = (old >> (4 + i)) & 1;
		esp_[i]->set_halt_line(halt);
		if (was && !halt) halt_releases[i]++, halt_release_sample[i] = sample_;
		if (was && !halt && record_snapshots) {   // HALT released: record what the OS loaded
			Snapshot s;
			s.unit = i; s.sample = sample_;
			for (int r = 0; r < 0x100; r++) s.gpr[r] = esp_[i]->read_gpr(uint8_t(r));
			for (int k = 0; k < 160; k++) s.instr[k] = esp_[i]->read_instr(uint8_t(k));
			for (int k = 0; k < 0x40; k++) s.spr_written[k] = spr_written_[i][k];
			for (uint32_t a = 0; a < esp_[i]->options().dram_words; a++)
				if (int16_t w = esp_[i]->dram_at(a)) s.dram_nonzero.push_back({a, w});
			snapshots.push_back(s);
		}
	}
}

int Machine::esp_slot() const {
	uint64_t now96 = cpu_->cycles * 96;
	if (now96 <= period_start96_) return 0;
	uint64_t s = (now96 - period_start96_) * kSteps / kPeriod96;
	return s >= uint64_t(kSteps) ? kSteps - 1 : int(s);
}

// ---- ACIA ------------------------------------------------------------------------------------

void Machine::acia_update() {
	Acia &a = acia_;
	uint64_t now = cpu_->cycles;
	if (a.shifting && now >= a.shift_done) { a.shifting = false; panel_.rx(a.shift_byte); }
	if (!a.shifting && a.tdr_full) {
		a.shift_byte = a.tdr; a.tdr_full = false; a.shifting = true; a.shift_done = now + uint64_t(a.char_cycles);
	}
	if (!a.rxq.empty() && now >= a.rxq.front().first) {
		uint8_t b = a.rxq.front().second; a.rxq.pop_front();
		if (!a.reset_state) { if (a.rdrf) a.ovrn = true; else { a.rdr = b; a.rdrf = true; } }
	}
}

// ---- bus ---------------------------------------------------------------------------------------

uint8_t Bus::read(uint16_t a) {
	Machine &M = *m;
	if (a >= 0x8000) return M.os_[a - 0x8000];
	if (a >= 0x6000) return M.ram_[((M.port1_ & 3) << 13) | (a - 0x6000)];
	if (a >= 0x4000) return M.ram_[a - 0x4000];
	if (a >= 0x2000) return M.data_[((M.latch_ & 0x0f) << 13) | (a - 0x2000)];
	if (a >= 0x0800 && a < 0x1000) {
		int u = (a - 0x0800) >> 9;
		ES5510 &e = *M.esp_[u];
		e.set_frame_slot(M.esp_slot());
		return e.host_r(uint8_t(a & 0xff));
	}
	if (a == 0x1800 || a == 0x1801) {
		M.acia_update();
		Acia &c = M.acia_;
		if (a == 0x1800) {
			if (c.reset_state) return 0x00;
			uint8_t st = uint8_t((c.rdrf ? 0x01 : 0) | (!c.tdr_full ? 0x02 : 0) | (c.ovrn ? 0x20 : 0));
			if (c.irq()) st |= 0x80;
			return st;
		}
		c.rdrf = false; c.ovrn = false;
		return c.rdr;
	}
	if (a == 0x0200) return 0x00;
	if (a == 0x0400) return M.pedal;
	M.note_unmapped(a);
	return 0xff;
}

void Bus::write(uint16_t a, uint8_t v) {
	Machine &M = *m;
	if (a >= 0x8000) { M.note_unmapped(0x10000u | a); return; }
	if (a >= 0x4000 && a >= M.watch_lo && a <= M.watch_hi && M.write_hits.size() < 100000)
		M.write_hits.push_back({M.samples(), M.cpu_pc(), a, v});
	if (a >= 0x6000) { M.ram_[((M.port1_ & 3) << 13) | (a - 0x6000)] = v; return; }
	if (a >= 0x4000) { M.ram_[a - 0x4000] = v; return; }
	if (a >= 0x2000) { M.note_unmapped(0x10000u | a); return; }
	if (a >= 0x0800 && a < 0x1000) {
		int u = (a - 0x0800) >> 9;
		M.esp_[u]->host_w(uint8_t(a & 0xff), v);
		return;
	}
	if (a == 0x0600) { M.set_latch(v); return; }
	if (a == 0x1800 || a == 0x1801) {
		M.acia_update();
		Acia &c = M.acia_;
		if (a == 0x1800) {
			c.control = v;
			if ((v & 3) == 3) { c.reset_state = true; c.rdrf = c.ovrn = c.tdr_full = false; }
			else c.reset_state = false;
		} else {
			c.tdr = v; c.tdr_full = true;
			M.acia_update();
		}
		return;
	}
	M.note_unmapped(0x10000u | a);
}

uint8_t Bus::port_in(int port) {
	if (port == 2) return m->port2_in_;
	return 0xff;
}

void Bus::port_out(int port, uint8_t data, uint8_t ddr) {
	if (port == 1) m->port1_ = uint8_t((data & ddr) | (~ddr & 0xff));
}

void Bus::sci_tx(uint8_t byte) { m->midi_out_count++; if (m->record_midi_out) m->midi_out.push_back(byte); }

bool Bus::irq1() {
	m->acia_update();
	return m->acia_.irq();
}

uint8_t Machine::peek(uint16_t a) {
	if (a < 0x20 || (a >= 0x80 && a < 0x100)) return cpu_->rd(a);
	if (a >= 0x0800 && a < 0x2000) return 0xff;   // no I/O side effects
	return bus_.read(a);
}

// ---- inputs ---------------------------------------------------------------------------------------

void Machine::midi_in(const uint8_t *bytes, size_t n) {
	uint64_t t = cpu_->cycles;
	if (!cpu_->sci_rxq.empty()) t = std::max(t, cpu_->sci_rxq.back().first);
	for (size_t i = 0; i < n; i++) { t += uint64_t(cpu_->sci_char_cycles); cpu_->sci_rx_push(bytes[i], t); }
}

void Machine::key(int raw_code, bool down) {
	uint64_t t = cpu_->cycles;
	if (!acia_.rxq.empty()) t = std::max(t, acia_.rxq.back().first);
	acia_.rxq.emplace_back(t + uint64_t(acia_.char_cycles), uint8_t((raw_code & 0x0f) | (down ? 0x80 : 0)));
}

void Machine::knob(int steps) {
	uint64_t t = cpu_->cycles;
	if (!knob_q_.empty()) t = std::max(t, knob_q_.back().at);
	for (int i = 0; i < (steps < 0 ? -steps : steps); i++) {
		t += 8000;   // 4 ms between detents (the OS ignores edges for 2 ticks after one, $AE1F)
		knob_q_.push_back({t, steps > 0});
	}
}

// ---- main loop --------------------------------------------------------------------------------------

static inline int16_t sat16(int v) { return int16_t(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

// One sample of audio through the gate-array model (dp4.h) and the four ESPs.
void Machine::step_audio(const int16_t *in4, int16_t *out4, int16_t *tap) {
	int16_t i1 = in4 ? in4[0] : 0, i2 = in4 ? in4[1] : 0, i3 = in4 ? in4[2] : 0, i4 = in4 ? in4[3] : 0;
	int sel = gate_select();
	int16_t cl, cr;
	if (sel == 0) { cl = link_b1_[0]; cr = link_b1_[1]; }
	else if (sel == 2) { cl = i3; cr = i4; }
	else { cl = i1; cr = i2; }                         // 1, and the unused 3 [G]
	esp_[0]->ser_w(0, i1); esp_[0]->ser_w(1, i2);
	esp_[1]->ser_w(0, i1); esp_[1]->ser_w(1, i2);
	esp_[2]->ser_w(0, cl); esp_[2]->ser_w(1, cr);
	esp_[3]->ser_w(0, cl); esp_[3]->ser_w(1, cr);
	esp_[0]->ser_w(4, link_ba_[0]); esp_[0]->ser_w(5, link_ba_[1]);
	esp_[1]->ser_w(4, link_ab_[0]); esp_[1]->ser_w(5, link_ab_[1]);
	esp_[2]->ser_w(4, link_dc_[0]); esp_[2]->ser_w(5, link_dc_[1]);
	esp_[3]->ser_w(4, link_cd_[0]); esp_[3]->ser_w(5, link_cd_[1]);
	for (int u = 0; u < 4; u++) {
		ES5510 &e = *esp_[u];
		if (e.halted() && (latch_ >> (4 + u) & 1)) e.idle(kSteps);
		else e.run_frame(kSteps);
	}
	link_ba_[0] = esp_[1]->ser_r(6); link_ba_[1] = esp_[1]->ser_r(7);
	link_dc_[0] = esp_[3]->ser_r(6); link_dc_[1] = esp_[3]->ser_r(7);
	link_ab_[0] = esp_[0]->ser_r(6); link_ab_[1] = esp_[0]->ser_r(7);
	link_cd_[0] = esp_[2]->ser_r(6); link_cd_[1] = esp_[2]->ser_r(7);
	link_b1_[0] = esp_[1]->ser_r(2); link_b1_[1] = esp_[1]->ser_r(3);
	if (out4) {
		int d12l = esp_[1]->ser_r(2), d12r = esp_[1]->ser_r(3), d34l = esp_[3]->ser_r(2), d34r = esp_[3]->ser_r(3);
		if (rts_high() && four_u == FourU::Mix) {
			if (sel == 0) d12l = d12r = 0;
			int l = d12l + d34l, r = d12r + d34r;
			out4[0] = sat16(l); out4[1] = sat16(r);
			out4[2] = out4[3] = 0;   // muted, as POST_DM does on the DP/4+ board (classic unknown)
		} else {
			out4[0] = int16_t(d12l); out4[1] = int16_t(d12r); out4[2] = int16_t(d34l); out4[3] = int16_t(d34r);
		}
	}
	if (tap) {
		int base = (out_unit == 0 || out_unit == 2) ? 6 : 2;   // A/C: SER3, B/D: SER1
		tap[0] = esp_[out_unit]->ser_r(base); tap[1] = esp_[out_unit]->ser_r(base + 1);
	}
}

void Machine::run4(size_t n, const int16_t *in4, int16_t *out4) {
	Cpu &c = *cpu_;
	for (size_t k = 0; k < n; k++) {
		while (c.cycles * 96 < period_end96_) {
			if (!knob_q_.empty() && c.cycles >= knob_q_.front().at) {
				KnobEdge e = knob_q_.front(); knob_q_.pop_front();
				port2_in_ = uint8_t(e.up ? (port2_in_ | 0x02) : (port2_in_ & ~0x02));
				c.input_capture();
			}
			if (trace) trace(*this, trace_ctx);
			c.step();
			if (c.stopped) break;
		}
		step_audio(in4 ? in4 + 4 * k : nullptr, out4 ? out4 + 4 * k : nullptr, nullptr);
		++sample_;
		period_start96_ = period_end96_;
		period_end96_ += kPeriod96;
		if (c.stopped) break;
	}
}

void Machine::run(size_t n, const int16_t *in, int16_t *out) {
	Cpu &c = *cpu_;
	for (size_t k = 0; k < n; k++) {
		while (c.cycles * 96 < period_end96_) {
			if (!knob_q_.empty() && c.cycles >= knob_q_.front().at) {
				KnobEdge e = knob_q_.front(); knob_q_.pop_front();
				port2_in_ = uint8_t(e.up ? (port2_in_ | 0x02) : (port2_in_ & ~0x02));
				c.input_capture();
			}
			if (trace) trace(*this, trace_ctx);
			c.step();
			if (c.stopped) break;
		}
		int16_t i4[4] = {0, 0, 0, 0};
		if (in) { i4[0] = in[2 * k]; i4[1] = in[2 * k + 1]; }
		step_audio(i4, nullptr, out ? out + 2 * k : nullptr);
		++sample_;
		period_start96_ = period_end96_;
		period_end96_ += kPeriod96;
		if (c.stopped) break;
	}
}

} // namespace dp4
