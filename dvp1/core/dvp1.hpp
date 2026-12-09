// Korg DVP-1, the whole unit: the uPD7811 host on MAME's uPD7810 core (BSD-3-Clause, Juergen
// Buchmueller; ported out of MAME by the Lemus project, third_party/upd7810/) and two TMS320M10s
// on our TMS32010 interpreter (tms32010.cpp, from TI's 1985 user's guide), joined by a board model.
// The wiring is Korg's DVP-1 service manual (circuit diagrams KLM-1000/1001; scan via
// polynominal.com, credited to Alfred Migs); the memory map and port B bit names were first read in
// MAME's skeleton driver korgdvp1.cpp (AJR, BSD-3-Clause). The one guess left is the M10 mask-ROM
// loader [H-BOOT], reconstructed (build_mask_rom; notes 2026-12-08-0252).
//
// No JUCE, no files, no globals. Feed it the 32 KB ROM, power it on, then either run it in time
// (run_us) or process audio (process: one sample per CO1 period, 46 us, 21 739.13 Hz). MIDI goes
// in through the host's serial port; keys, pots, the display and the LEDs are the panel's.
// Debug logging goes to `log` when it is set (the scenario harness in ../emu uses it).
#pragma once
#include "third_party/upd7810/upd7810.h"
#include "tms32010.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace dvp1 {

constexpr double kHostClock = 12e6;                // uPD7811 crystal (MAME driver: 12_MHz_XTAL)
constexpr double kHostState = kHostClock / 3.0;    // the core counts states of 3 clocks
constexpr double kDspClock = 20e6;                 // TMS32010 crystal (CSA20.00MX11, parts list)
constexpr double kDspCycle = kDspClock / 4.0;      // UG 2.12: cycle = crystal / 4
constexpr double kSamplePeriodUs = 46.0;           // CO1: 2 us x 23 (host 0634, ETM1 = 17h)
constexpr double kSampleRate = 1e6 / kSamplePeriodUs; // 21 739.13 Hz
constexpr int kRomSize = 0x8000;
constexpr int kRamSize = 0x800;                    // HM6116 at 8000-87FF (battery-backed)

struct Unit;

// One TMS320M10 with its external program RAM, as the board sees it.
struct Dsp : Tms32010Bus
{
    Unit *unit = nullptr;
    int idx = 0;               // 0 = DSP 1 (IC9, mailbox 0xC100), 1 = DSP 2 (IC8, 0xC200)
    uint16_t pram[4096] = {};
    Tms32010 cpu{this};
    enum { RESET, BOOT, RUN } state = RESET;
    // M10 mask ROM [H-BOOT]: the reconstructed loader runs from rom[] while MC/MP (PB5,
    // "ROM/RAM") is high, i.e. in microcomputer mode (UG 2.5.1: words 0-1535 internal, the rest
    // external; TBLW always writes the external RAM, UG 2.8.3). boot_rom = false uses the older
    // behavioural stand-in instead (state BOOT: the 4 bytes go straight into pram).
    uint16_t rom[0x600] = {};
    bool mcmp = false;         // MC/MP pin level (1 = microcomputer mode: rom[] at 000-5FF)
    // boot statistics (reconstructed-ROM mode)
    double mb_write_us = 0, boot_last_write_us = -1, boot_min_gap_us = 1e9, boot_max_lat_us = 0;
    double boot_last_tblw_us = -1, boot_reset_gap_us = -1; // last TBLW, and host reset, after the last host byte
    int boot_bytes = 0, boot_overruns = 0;
    // behavioural stand-in (boot_rom = false): 4 bytes per word, addr lo/hi, data lo/hi
    int boot_n = 0;
    uint8_t boot_b[4] = {};
    std::vector<std::pair<uint16_t, uint16_t>> boot_writes; // this boot session (logging)
    bool record_boot = true;   // keep boot_writes (off in the plugin: it allocates)
    // mailbox [MBOX]: one byte latch with a "full" flag
    bool mb_full = false;
    uint8_t mb_byte = 0;
    bool req = false;          // request latch [REQ]
    double budget = 0;
    uint16_t dac = 0, pa5_out = 0;
    uint64_t port_counts[0x30] = {}; // 0x10 + pa = IN, 0x20 + pa = OUT

    uint16_t prog_read(uint16_t a) override { a &= 0xFFF; return (mcmp && a < 0x600) ? rom[a] : pram[a]; }
    void prog_write(uint16_t a, uint16_t d) override;
    uint16_t port_in(int pa) override;
    void port_out(int pa, uint16_t d) override;
    int bio_pin() override { return mb_full ? 1 : 0; } // [BIO]
    void mailbox_write(uint8_t b);
};

struct Unit : upd7810_device::Bus
{
    Unit();
    Unit(const Unit &) = delete;
    Unit &operator=(const Unit &) = delete;

    // ---- configuration (before power_on)
    bool boot_rom = true;          // false: the older instant boot stand-in
    int boot_pad = 0;              // NOPs after each mailbox read in the loader (speed-limit test)
    bool dsp_stub = false;         // true: the DSPs run nothing, requests are faked (host tests)
    double stub_req_period_us = 2000;
    bool clock_co1 = true;         // false: a fixed-rate sample interrupt at fs (old harness mode)
    double fs = kSampleRate;
    bool dac_offset_binary = true; // [DAC]

    bool set_rom(const uint8_t *data, size_t n); // 32 KB
    // Builds the mask ROMs and resets the host. Call once, after set_rom (and after loading ram[]
    // for a warm start). Returns false if boot_pad makes the loader too long.
    bool power_on();

    // ---- running
    double t_us = 0;               // time since power-on
    void run_us(double us);        // whole 1 us slices
    void step_slice();
    // n samples at kSampleRate: in[k] goes to the ADC at the k-th CO1 period, out[k] is the DAC
    // word then (-1..1), or 0 while MUTE (PB2) is on. Before the firmware has started its timer
    // there are no sample periods; those outputs are 0. No allocation.
    void process(const float *in, float *out, int n);
    uint64_t sample_n = 0;         // sample periods since power-on

    // ---- the outside world
    void midi_in(uint8_t b);       // queued; one byte per 320 us into the host's serial port
    void set_key(int row, int bit, bool down);
    void set_pot(int n, uint8_t v) { pots[n & 7] = v; }
    uint8_t keys[4] = {0xFF, 0xFF, 0xFF, 0xFF}; // switch matrix rows (active low) [KEYS]
    uint8_t pots[8] = {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80};
    uint8_t leds[256] = {};        // LED latch groups at A000+off: 01..20 = digits, 40, 80 = LEDs
    uint8_t ram[kRamSize] = {};    // battery-backed host RAM
    char display_char(int digit) const; // 0..5, left to right
    bool display_dot(int digit) const { return leds[1 << (digit & 7)] & 0x80; }
    bool muted() const { return pb_last & 0x04; } // PB2 MUTE

    // ---- debugging (the scenario harness)
    std::function<void(const char *)> log;   // whole or partial lines; unset = no logging
    void log_line(const char *fmt, ...);     // "%10.3f ms  " time prefix
    void log_raw(const char *fmt, ...);      // no prefix
    bool log_packets = true, log_leds = false, log_dsp_ports = false;
    int hw_lo = -1, hw_hi = -1;              // host RAM write watch
    std::function<void()> slice_hook;        // called once per slice, before the clock moves on
    std::function<double()> input;           // ADC input per sample when process() is not used
    std::function<void(int16_t dac, int16_t adc)> output; // per sample when process() is not used
    int packet_count[2] = {0, 0};
    double pkt_first_us[2] = {-1, -1}, pkt_last_us[2] = {0, 0};
    int pkt_window_count[2] = {0, 0};
    double stats_from_us = 0;
    uint64_t co1_samples = 0;
    double co1_first_us = -1, co1_last_us = 0;
    void end_boot_session();

    // ---- the board
    upd7810_device host;
    Dsp dsp[2];
    uint8_t rom[kRomSize] = {};
    uint8_t pb_last = 0;
    bool int2_level = false;
    double stub_next[2] = {1000, 1000};
    double next_sample_us = 0;
    // CO1 sample clock (service manual + schematic + NEC 78C18 manual, notes 0220): timer 1 on
    // phi12 with TM1 = 1 toggles TO every 1 us (500 kHz). TO (pin 21) is wired to CI (pin 22) on
    // KLM-1001 and is also the ADC's SAR clock. ETMM = FEh: ECNT counts CI falling edges, clears
    // on ECNT == ETM1, CO1 inverts at ETM0 and at ETM1, so CO1 (ADC START) is a 2 us pulse every
    // 23 CI periods. The core does not model the CI pin, so the board counts the core's TO edges.
    // Simplification: the real DSP INT is the ADC's EOC (~13 SAR clocks after START, via a
    // 74HC74); here the DSPs are interrupted at the CO1 edge: same period, earlier phase.
    static constexpr int ETM0_FW = 0x0001, ETM1_FW = 0x0017; // host 062F / 0634
    int ecnt = 0, co1_level = 1, to_prev = 0;
    double adc_fullscale = 2047.0 * 16; // [ADC]: 12-bit two's complement, left-justified
    uint16_t adc_latch = 0;
    uint16_t pa5_latch[2] = {0, 0};     // [PA5]: last OUT PA5 of DSP i, read by the other DSP
    uint8_t last_packet[2][10] = {};
    uint8_t cur_packet[2][10] = {};
    int cur_packet_n[2] = {0, 0};

    u8 read(u16 a) override;
    void write(u16 a, u8 d) override;
    u8 pb_in();
    void pb_write(u8 v);
    void update_int2();
    void ecnt_tick();
    void do_sample();

private:
    // MIDI queue: a fixed ring (no allocation)
    uint8_t midi_q_[4096] = {};
    unsigned midi_head_ = 0, midi_tail_ = 0;
    double midi_next_us_ = 0;
    // process() buffers
    const float *in_buf_ = nullptr;
    float *out_buf_ = nullptr;
    int buf_n_ = 0, in_k_ = 0, out_k_ = 0;
    size_t match_rom(const std::vector<uint16_t> &w, size_t i0, size_t &off_out, bool &le_out) const;
};

// The reconstructed mask-ROM loader (27 words + pad NOPs per byte); returns its length.
int build_mask_rom(uint16_t *rom, int pad);

// The board model and where each part of it comes from (the harness's --help-board).
extern const char *const kBoardNotes;

} // namespace dvp1
