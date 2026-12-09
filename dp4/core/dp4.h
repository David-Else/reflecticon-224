// dp4.h - Ensoniq DP/4 machine: the real host OS (6801/6803) driving four ES5510 ESPs.
//
// Plain C++17, no framework. ROM images are passed in by the caller (nothing is embedded).
// Shared cores: ../../ensoniq/cpu6303/hd6303.hpp and ../../ensoniq/es5510/ (see ../../ensoniq/SOURCE.md).
// Tags in comments: [V] read from the OS code (address given), [G] guess, [S] DP/4+ schematic.
//
// Host memory map:
//   $0000-$001F 6801 registers, $0080-$00FF internal RAM (RAMCR $40)               [V] (in the CPU core)
//   $0200 (r)   acknowledges the non-ACIA IRQ1 source once ($86F0); reads 0 here     [V] access, [G] meaning
//   $0400 (r)   CV pedal A/D after a PORT1 bit 6 pulse ($848D); reads `pedal`        [V] access, [G] meaning
//   $0600 (w)   latch: bits 0-3 data ROM bank at $2000, bits 4-7 HALT of ESP A-D     [V]
//   $0800/$0A00/$0C00/$0E00  ES5510 A-D host registers (offset = address & $FF)      [V]
//   $1800/$1801 MC6850 ACIA = panel link (see panel.h)                               [V]
//   $2000-$3FFF data ROM bank (latch bits 0-3), 16 x 8 KB                             [V]
//   $4000-$5FFF battery RAM page 0                                                    [V] use, [G] size
//   $6000-$7FFF battery RAM page selected by PORT1 bits 0-1 ($86FC writes sel+1)      [V] use, [G] decode:
//               one 32 KB RAM (28-pin U58), so page 0 also appears here when bits 0-1 = 0
//   $8000-$FFFF OS ROM                                                                [V]
// PORT1 (all outputs): bits 0-1 RAM page, 2-3 gate-array input select (below, $8728), 4 knob latch reset
//   pulse ($83FD), 5 set at reset and cleared after the DC-offset measurement ($883B), 6 pedal A/D start
//   ($847D), 7 pulsed at reset ($84F6); PORT2 (inputs): P20 knob edge (input capture), P21 direction [V]
// IRQ1 = ACIA. SCI = MIDI (external 250 kHz clock [S]: 640 E cycles per byte).
//
// Timing: E = 2 MHz (8 MHz crystal / 4 [S]); the ESPs free-run at 73.728 MHz / 8 / (3 x 86) = 35,720.9 Hz,
// so one sample = 2e6 x 258 / 9.216e6 = 5375/96 = 55.99 E cycles. The CPU runs for one sample period,
// then every ESP runs one 86-step frame (or idles while halted). Host transfers made during the period
// complete at that frame's END (ES5510 spec 5.2); the PC the host reads at $16 is the slot of the period
// the access falls in.
//
// Serial wiring and the gate array:
//   [S] B SER3 -> A SER2 and D SER3 -> C SER2 are hard-wired (DP/4+ digital sheets 5-8). The gate array
//   (U45, sheet 3) takes AD_1_2, AD_3_4, A SER3, C SER3, B SER1, D SER1 and drives every SER0, B SER2,
//   D SER2, DA_1_2 and DA_3_4; its internal selection is not visible. The classic DP/4 has no schematic;
//   the same wiring is assumed [G].
//   What the OS controls [V]: PORT1 bits 2-3 = config byte $9D ($4978): 0 "AB ~ CD serial" (4U), 1 "AB + CD
//   parallel" (4U), 2 separate sources (2, 3 and 4 Source configs) ($8728, set by $390C/$3945 in bank 9);
//   the DC trims follow it (A/B always the input 1/2 trims, C/D none / 1/2 / 3/4, $C4DB). ACIA RTS is driven
//   high exactly in 1 Source (4U) configs ($868E via bank 9 $38EC; on the DP/4+ RTS is the net PRE_DM [S]).
//   Routing model [G, derived from the firmware and the manual]:
//     A SER0 = B SER0 = inputs 1/2;  C SER0 = D SER0 = B SER1 (sel 0) / inputs 1/2 (sel 1) / inputs 3/4 (2)
//     B SER2 = A SER3, D SER2 = C SER3 (each pair's link; all links one sample late here)
//     DA_1_2 = B SER1, DA_3_4 = D SER1 (every routing block leaves a pair's final mix on B/D SER1)
//     4U (RTS high): outputs 1/2 and 3/4 both carry DA_1_2 + DA_3_4, with DA_1_2 muted when B SER1 feeds C/D
//     (sel 0), so serial gives the chain's end and parallel the AB + CD mix the manual describes.
#pragma once
#include "../../ensoniq/es5510/es5510.h"
#include "panel.h"
#include <cstdint>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace hd6303 { template <class Bus> class Cpu; }

namespace dp4 {

class Machine;

struct Bus {
	Machine *m;
	uint8_t read(uint16_t a);
	void write(uint16_t a, uint8_t v);
	uint8_t port_in(int port);
	void port_out(int port, uint8_t data, uint8_t ddr);
	void sci_tx(uint8_t byte);
	bool irq1();
};

// A fixed ring with the std::deque members the machine uses (same as hd6303::RxRing): no allocation; a push on
// a full ring drops the item and returns false. N must be a power of 2 (the indexes run freely and wrap).
template <class T, unsigned N> class Ring {
	static_assert(N && (N & (N - 1)) == 0, "Ring size must be a power of 2");
public:
	bool empty() const { return r_ == w_; }
	unsigned size() const { return w_ - r_; }
	const T &front() const { return q_[r_ % N]; }
	const T &back() const { return q_[(w_ - 1) % N]; }
	void pop_front() { if (r_ != w_) r_++; }
	template <class... A> bool emplace_back(A &&...a) { return push_back(T{std::forward<A>(a)...}); }
	bool push_back(const T &v) { if (w_ - r_ >= N) return false; q_[w_ % N] = v; w_++; return true; }
	void clear() { r_ = w_ = 0; }
private:
	T q_[N] = {};
	unsigned r_ = 0, w_ = 0;
};

// MC6850 ACIA (the parts the OS uses: control, status, data, RX/TX interrupts)
struct Acia {
	uint8_t control = 0;
	bool reset_state = true;
	bool rdrf = false, ovrn = false;
	uint8_t rdr = 0;
	bool tdr_full = false; uint8_t tdr = 0;
	bool shifting = false; uint64_t shift_done = 0; uint8_t shift_byte = 0;
	int char_cycles = 320;   // [G] ACIA clock = the board's 1MHZ net [S], /16, 10-bit frames -> 160 us
	Ring<std::pair<uint64_t, uint8_t>, 256> rxq;   // panel key bytes (arrival cycle, byte)
	bool irq() const {
		if (reset_state) return false;
		bool rx = (control & 0x80) && (rdrf || ovrn);
		bool tx = ((control & 0x60) == 0x20) && !tdr_full;
		return rx || tx;
	}
};

struct Snapshot {          // an ESP's state when its HALT line is released (= what the OS loaded)
	int unit = 0;
	uint64_t sample = 0;
	int32_t gpr[0x100];
	uint64_t instr[160];
	std::vector<std::pair<uint32_t, int16_t>> dram_nonzero;   // (word address, value)
	int32_t spr_written[0x40];   // last value the host wrote to SPR $C0+i, -1 = never (SPRs read back differently)
};

struct Transfer {          // one host GPR/INSTR transfer carried out by an ESP
	int unit; uint64_t sample; uint8_t sel, addr; int32_t gpr; uint64_t instr; bool halted;
};

class Machine {
public:
	Machine(std::vector<uint8_t> os_rom, std::vector<uint8_t> data_rom,
	        const ensoniq::ES5510::Options &esp_opt = ensoniq::ES5510::Options::dp4());
	~Machine();

	void power_on(uint8_t ram_fill = 0x00);  // cold start: RAM filled, CPU reset through $FFFE

	// Run n samples. in4: interleaved inputs 1-4, may be null (silence). out4: interleaved outputs 1-4
	// (the routing model above), may be null.
	void run4(size_t n, const int16_t *in4, int16_t *out4);
	// Older interface: in = interleaved inputs 1/2 (3/4 silent); out = the raw output of unit `out_unit`
	// (A/C: SER3, B/D: SER1), before the gate array: used to compare a unit with an image.
	void run(size_t n, const int16_t *in = nullptr, int16_t *out = nullptr);
	void run_seconds(double s) { run(size_t(s * fs())); }

	// front panel and MIDI
	void midi_in(const uint8_t *bytes, size_t n);           // queued on the SCI, 320 us per byte
	void midi_in(std::initializer_list<uint8_t> bytes) { midi_in(bytes.begin(), bytes.size()); }
	void midi_in(const std::vector<uint8_t> &bytes) { midi_in(bytes.data(), bytes.size()); }
	void key(int raw_code, bool down);                      // raw panel code 0-15 (panel.h)
	void knob(int steps);                                   // data knob detents, + or -
	const Panel &panel() const { return panel_; }
	Panel &panel() { return panel_; }

	// audio routing
	int out_unit = 0;            // 0-3 = A-D, for run()
	enum class FourU { Mix, Separate };
	// [G] Mix: in 4U (rts_high), outputs 1/2 = both DAC pairs summed and outputs 3/4 muted, as PRE_DM and
	// POST_DM do on the DP/4+ board (classic unknown). Separate: outputs 1/2 = B SER1 and 3/4 = D SER1 as in
	// the others.
	FourU four_u = FourU::Mix;
	bool four_u_mixed() const { return rts_high() && four_u == FourU::Mix; }
	int gate_select() const { return (port1_ >> 2) & 3; }          // PORT1 bits 2-3
	bool rts_high() const { return (acia_.control & 0x60) == 0x40; }  // ACIA CR6-5 = 10
	uint8_t pedal = 0;

	static double fs() { return 9216000.0 / 258.0; }
	uint64_t samples() const { return sample_; }
	uint64_t cpu_cycles() const;
	bool cpu_stopped(std::string *why = nullptr) const;
	uint16_t cpu_pc() const;
	hd6303::Cpu<Bus> &cpu() { return *cpu_; }   // for debuggers (include hd6303.hpp to use it)
	uint8_t latch() const { return latch_; }
	uint8_t port1() const { return port1_; }

	ensoniq::ES5510 &esp(int i) { return *esp_[i]; }

	// Real-time use (a plugin's audio thread; API agreed with the DP/2 session for the Reflecticon kit): with
	// record_snapshots, record_midi_out and record_unmapped false (set_realtime(true)), nothing allocates from
	// power_on() on: run4/run, midi_in(bytes, n) or midi_in({...}), key and knob only touch fixed storage. The
	// three recordings are skipped (the snapshots' 64K-word DRAM scan with them) and only counted; audio is
	// unchanged. All three default to true, so the tools behave as before. Load tracking without snapshots:
	// halt_releases / halt_release_sample (per unit) and last_transfer_sample (every GPR/INSTR transfer, always).
	// Panel::text()/line()/leds() build strings: read panel().lcd directly on the audio thread.
	bool record_snapshots = true, record_midi_out = true, record_unmapped = true;
	void set_realtime(bool on) { record_snapshots = record_midi_out = record_unmapped = !on; }
	uint64_t halt_releases[4] = {0, 0, 0, 0};       // HALT releases per unit since power_on
	uint64_t halt_release_sample[4] = {0, 0, 0, 0}; // sample of the latest release per unit
	uint64_t last_transfer_sample = 0;              // sample of the latest host GPR/INSTR transfer (any unit)
	uint64_t unknown_count = 0, midi_out_count = 0; // unknown accesses and SCI bytes sent (counted in every mode)
	// Config state in RAM, read with peek() [V by RAM diffs, not traced in code]:
	//   $49A5 (= $49A8): the config number on the digits: the pending choice while browsing in Select mode
	//   $49A4: 1 while a Select choice is pending (Select LED blinking), else 0
	//   (after a preset load the digits, and $49A5, show the preset number)
	//   $51FF (= $520B): the loaded config number; it follows loads from MIDI and from the panel, not the cursor
	//   or preset loads (the fifth of the program-slot structs at $510D + n*$3C, n = 0-3 units A-D, 4 Config;
	//   +2 and +$0E hold the slot's last program: $510F is unit A's preset) [DP/2 session's finding, rechecked]
	//   config numbers 50 and 51 are the 4U and 2U preset modes ("Select 4U/2U Psets"); $4979 = Source Config

	std::vector<Snapshot> snapshots;     // one per HALT release (when record_snapshots)
	std::vector<Transfer> transfers;     // every GPR/INSTR transfer (when log_transfers)
	bool log_transfers = false;
	std::vector<uint8_t> midi_out;       // bytes the OS sent on the SCI (when record_midi_out)
	std::map<uint32_t, uint64_t> unknown_access;   // (write << 16 | address) -> count (when record_unmapped)
	// RAM write watch (debugging): writes to [watch_lo, watch_hi] are logged with the writer's PC
	uint16_t watch_lo = 1, watch_hi = 0;
	struct WriteHit { uint64_t sample; uint16_t pc, addr; uint8_t value; };
	std::vector<WriteHit> write_hits;

	// memory as the CPU sees it, for tools (no side effects except on I/O)
	uint8_t peek(uint16_t a);
	uint8_t ram_at(uint32_t i) const { return ram_[i & 0x7fff]; }
	// the battery RAM from a saved image, after power_on() and before the first run (for a session) [DP/2 session]
	void load_ram(const uint8_t *p, size_t n) { for (size_t i = 0; i < n && i < sizeof ram_; i++) ram_[i] = p[i]; }

	// trace hook: called before each CPU instruction when set
	void (*trace)(Machine &, void *) = nullptr;
	void *trace_ctx = nullptr;

private:
	friend struct Bus;
	std::vector<uint8_t> os_, data_;
	uint8_t ram_[0x8000];
	uint8_t latch_ = 0, port1_ = 0;
	uint8_t port2_in_ = 0xff;
	Panel panel_;
	Acia acia_;
	Bus bus_;
	std::unique_ptr<hd6303::Cpu<Bus>> cpu_;
	std::unique_ptr<ensoniq::ES5510> esp_[4];
	uint64_t sample_ = 0;
	uint64_t period_start96_ = 0, period_end96_ = 0;   // current sample period in 1/96 E cycles
	struct KnobEdge { uint64_t at; bool up; };
	Ring<KnobEdge, 256> knob_q_;
	void note_unmapped(uint32_t key) { unknown_count++; if (record_unmapped) unknown_access[key]++; }
	int16_t link_ba_[2] = {0, 0}, link_dc_[2] = {0, 0};   // B SER3 -> A SER2, D SER3 -> C SER2
	int16_t link_ab_[2] = {0, 0}, link_cd_[2] = {0, 0};   // A SER3 -> B SER2, C SER3 -> D SER2 (gate array)
	int16_t link_b1_[2] = {0, 0};                         // B SER1 -> C/D SER0 (gate array, select 0)
	void step_audio(const int16_t *in4, int16_t *out4, int16_t *tap);

	void set_latch(uint8_t v);
	void acia_update();
	int esp_slot() const;
	static void on_transfer(void *ctx, uint8_t sel, uint8_t addr, int32_t gpr, uint64_t instr);
	struct HookCtx { Machine *m; int unit; } hook_ctx_[4];
	int32_t spr_written_[4][0x40];
};

} // namespace dp4
