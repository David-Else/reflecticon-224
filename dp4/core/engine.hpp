// dp4::Engine: the whole DP/4 (core/dp4.h: the 6803 running the unit's own OS, the four ES5510s it
// loads, the gate array's routing, the front-panel link, MIDI, the battery RAM) as a streaming effect
// at the host's rate. JUCE-free, so tests drive it the way the plugin does.
//
// The machine runs whole on the audio thread, as the DP/2's does (dp2/core/engine.hpp): settings go in
// the way a MIDI controller sends them and come back from the firmware's own display.
//
//   control thread   set_target() posts the wanted configuration (0-51) and, per unit, a preset
//                    (0-99) or none (the configuration's own).
//   audio thread     process() runs the machine. Between loads its driver compares the newest target
//                    with what the OS last loaded and sends what differs as MIDI program changes on the
//                    channels the OS listens to after a cold start: the configuration on channel 5,
//                    unit A-D's preset on channels 1-4. A configuration goes first (it reloads every
//                    unit), then the presets of the units it takes them on: one 4U preset on A, 2U
//                    presets on A and C, 1U presets on each unit (the configuration's arrangement,
//                    $4979 [M]); going back to a configuration's own preset reloads the configuration.
//                    A load is over once the HALT bits it set are all released and the OS has written
//                    nothing to the ESPs for 0.3 s (its mix ramp done), or 1.5 s after the release; with
//                    no HALT 2.5 s after a program change the OS has ignored it, and the driver says so
//                    and goes on.
//   either           panel(): the LCD, LEDs and driver state, published through a seqlock.
//
// Before audio starts, run_until_idle() runs the driver on the calling thread instead.
//
// Inputs and outputs: the DP/4 has four of each, the kit a stereo pair. The host's pair feeds inputs
// 1/2 and, unless set otherwise, inputs 3/4 too (so a configuration with separate sources hears it on
// both); the host hears outputs 1/2, outputs 3/4, or the two pairs summed. The sum is the board's own
// (DP/4+ analog board sheets 11-12: POSTOUT3/4 through R374/R386 84.5k into outputs 1/2's summing nodes,
// whose feedback is R394 84.5k, so each pair at unity), which the DP/4+ manual (Section 1, the jacks) says
// a stereo setup gets: with nothing in Output 3, outputs 3/4 are summed with 1/2. In 4U configurations
// outputs 1/2 carry both DAC pairs and outputs 3/4 are muted (dp4.h four_u_mixed), so the sum is outputs
// 1/2 there.
//
// Hardware mode: panel_key() queues a raw key (0-15) or a data-knob detent. A key stops the driver: it
// forgets its target and waits for the keys to be quiet and a new target to arrive. Once quiet, if the
// OS loaded something since the keys, what it holds is published as adopt: the configuration ($51FF [M]:
// the one loaded, which a preset load or the cursor in the configuration list leave alone; $520B holds it
// too) and each separate unit's program, from the unit's struct ($510D + u*$3C: +$02 the number of the
// program last loaded into the unit, +$03 its kind, 0-2 a 1U/2U/4U preset, 3 the configuration's own, the
// number then the configuration's [M: round-11 probe, configuration and preset loads by MIDI and on the
// panel, configurations 14, 41, 43 and 50]). The host writes them into its Configuration and Preset A-D, so
// its target is what the OS holds, and battery()'s trailer names it for the session. A unit whose struct
// names no preset of the kind its arrangement takes is marked as set on the panel (preset -2) until the
// host sends a target, which the driver loads over it.
//
// The same records after each load the driver makes (check_records): the unit does what its own MIDI
// settings say, so a Program Change Map turned on in its SYSTEM pages ($49C4 + slot, the table at $49D3 +
// slot*$80), or a unit given another channel ($49B1), can load another program than the one sent, or load it
// on another unit (core/SOURCE.md, "What a program change loads"). Once a load settles, the configuration and
// every separate unit's record are compared with what the driver asked for. What differs is taken from the
// records, offered to the host as the panel's settings are (adopt, with only what differs), and the status
// names the cause (Shown::divert_*). The host's asked value for that unit counts as the one it came out as
// until the host asks for something else, so the same request is not loaded again. A program change the OS
// ignores keeps its kGiveUp status (Shown::ignored).
//
// Meters (Shown::meter): the expanders' and gates' GainChange page shows the gain the unit's program
// applies, which its microcode keeps in GPR $BF. While that page is up the OS reads the register from the
// unit's ESP (the unit's struct +$24 names its host registers) every fourth pass of its unit task ($CB37:
// $C65A, a host GPR read), turns the top two bytes into a step through a data-ROM table (bank 10, $CB58-
// $CB82) and prints it ($A621). The engine publishes the register for every unit; core/pagereader.h
// meter() runs the OS's own conversion and printer on it.
//
// The Signal/Peak LEDs (take_level_leds): per input, three LEDs the gate array lights from the converter's
// codes, not the OS (core/SOURCE.md, "The Signal/Peak LEDs"): green while a code reaches -30 dB, yellow and
// red held by RC networks after a code reaches -12 / -6 dB. Counted per machine sample here, the LED's
// brightness the share of samples it is lit.
//
// Edits (set_edits): per unit, the first kSlots fields of its algorithm's edit pages, and its bypass. The
// driver sends them, between loads and while the panel keys are quiet, the way a MIDI editor does: a SysEx
// parameter change, F0 0F 40 00 <channel> 01 then nybbles of 01 <unit> <field> <value hi> <value lo>, F7
// ($BBE0: the OS's SysEx parser; sub-command 1 goes through $B5F8, which shows the field's edit page,
// checks the value against the field's range and sets it as the data knob would). Bypass is the unit's
// key, sent as a SysEx virtual key (sub-command 2: key 0-3, then the same with bit 7 for its release),
// pressed until the unit's bypass bit ($510D + u*$3C, bit 7) is as asked: the first press selects the
// unit, the next toggles it, as on the panel. One message at a time: the OS has taken it when its command
// buffer pointer ($D7) is back at $50D0 and the panel ring ($A4/$A6) is empty. An edit holds the load it
// was worked out against (load_gen); one from before a load or a panel key is dropped.
//
// Levels (set_gains): the front panel's four input and four output pots, each a plain gain on its own
// channel: input k before converter k, output k after DAC k (the DP/4+ manual, Section 1, items 5 and 6).
//
// The RAM (32 KB) is copied out every half second, after each load and after each edit: ram() for the
// readouts (core/pagereader.h reads the edit pages from it), battery() for the session, with a trailer
// naming what the driver had loaded, so a session that comes back to the same configuration keeps the
// units' edits rather than loading the configuration again.
#pragma once
#include "dp4.h"
#include "../../ensoniq/analog.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/panel.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace dp4 {

// fs = 9.216 MHz / 258 = 1,536,000 / 43 Hz, as a ratio for the kit's rate bridge
constexpr long kRateNum = 1536000, kRateDen = 43;
constexpr double kFs = double(kRateNum) / double(kRateDen);
constexpr uint64_t frames_ms(double t) { return uint64_t(t * kFs / 1000.0); }

// per unit, fields 1-23 of its algorithm: every field before the modulation pages of all 62 (the catalog's
// Algorithm::before_modulation; plugin/dp4_machine.cpp says why not the modulation pages)
constexpr int kSlots = 23;

struct Target {
    int config = 14;
    int preset[4] = {-1, -1, -1, -1};   // -1 = the configuration's own
    bool operator==(const Target& o) const {
        return config == o.config && std::equal(preset, preset + 4, o.preset);
    }
    bool operator!=(const Target& o) const { return !(*this == o); }
};

enum class Outs { Out12 = 0, Out34 = 1, Mix = 2 };

// What the host wants sent to the OS (Engine::set_edits): the whole set each time; what moved is what has a
// new serial.
struct Edits {
    uint32_t load_gen = 0;             // the load the words were worked out against (Loaded::load_gen)
    uint16_t word[4][kSlots] = {};     // per unit and slot (field slot + 1): the value as the SysEx message carries it
    uint32_t serial[4][kSlots] = {};   // moves when the host changes the slot
    uint8_t bypass[4] = {};            // per unit: 1 bypassed
    uint32_t bypass_serial[4] = {};
    uint8_t mode[4] = {};              // per unit: what a bypass does, 0 (b)ypass (dry), 1 (k)ill ($497E + u)
    int8_t mode_field[4] = {-1, -1, -1, -1};   // the configuration's field for it (SysEx unit 4), -1 unknown
    uint32_t mode_serial[4] = {};
    uint32_t post = 0;                 // Engine::set_edits numbers each set (Shown::edits_taken)
};

// What the driver had loaded when a RAM copy was taken (Engine::ram).
struct Loaded {
    uint32_t serial = 0;    // the copy's: moves with every copy
    uint32_t load_gen = 0;  // moves with every load (and panel key): edits are worked out against one
    int config = -1;        // as Shown
    int preset[4] = {-2, -2, -2, -2};
    int units = 0;          // bit u: unit u takes presets (and edits) of its own
    int arrangement = -1;   // the configuration's unit arrangement ($4979 [M])
};

struct Shown {
    bool valid = false, stopped = false, busy = false;
    char lcd[32] = {};
    uint32_t led_on = 0, led_blink = 0;
    int number = -1;                    // the number on the digits ($49A5): the configuration, or the preset last loaded
    int config = -1;                    // the configuration loaded, as far as the driver knows (-1 not yet)
    int units = 0;                      // bit u: unit u takes presets in this configuration
    int preset[4] = {-2, -2, -2, -2};   // per unit: -1 the configuration's own, -2 not known (set on the panel)
    char name[17] = {};                 // the configuration's name, from the LCD after its load
    char unit_name[4][17] = {};         // each unit's preset name, from the LCD after its load
    int ignored = -1;                   // the last program change the OS did not act on: channel (0-4) * 128 + program
    // A load the driver made that came out other than asked (check_records), until the next load or panel key:
    // the unit (0-3, 4 the configuration; -1 none), the program asked for, the one its record names (-1 the
    // configuration's own, -2 not known), and the cause: 1 the slot's Program Change Map is on ($49C4 + slot),
    // 2 the slot's MIDI channel or enable is not the cold start's ($49B1 + 2 * slot), 3 another unit takes the
    // channel the program change went on, 0 none of these
    int divert_unit = -1, divert_asked = -1, divert_got = -1, divert_cause = 0;
    int adopt_config = -1;              // what the OS holds, for the host: after the panel keys (adopt_panel), or
                                        // after a load that came out other than asked (check_records); -1 not offered
    int adopt_preset[4] = {-1, -1, -1, -1};   // per unit as preset[]; -2 not known, -3 not offered (the host's value stays)
    uint32_t adopt_serial = 0;
    uint32_t load_gen = 0;
    int32_t meter[4] = {};              // per unit: GPR $BF of the unit's ESP (24 bits), the GainChange meter's source
    bool editing = false;               // edits not yet taken by the OS
    int edit_note = 0;                  // 1: SysEx is off on the unit's SYSTEM pages; 2: an edit was not taken
    uint32_t target_taken = 0, edits_taken = 0;   // the last target and edits the driver took (their post numbers)
};

class Engine {
public:
    static constexpr int kBattery = 0x8000;
    static constexpr int kTrailer = 16;   // battery(): "DP4S", version 1, configuration, presets A-D (signed), 7 zeros
    static constexpr int kKnobDown = 20, kKnobUp = 21;

    // ---- control thread ----
    // os: the OS EPROM (32 KB); data: the data/microcode EPROM (128 KB); battery: a saved image or "".
    // Allocates. Runs the OS's power-up here, to the end of the programs it loads at boot.
    bool boot(const std::vector<uint8_t>& os, const std::vector<uint8_t>& data, const std::string& battery) {
        if (os.size() != 0x8000 || data.size() != 0x20000) return false;
        m_ = std::make_unique<Machine>(os, data);
        m_->set_realtime(true);   // nothing grows on the run path
        m_->power_on(0x00);
        const bool trailer = battery.size() == size_t(kBattery + kTrailer) && !std::memcmp(battery.data() + kBattery, "DP4S", 4) &&
                             battery[kBattery + 4] == 1;
        if (battery.size() == size_t(kBattery) || trailer) m_->load_ram(reinterpret_cast<const uint8_t*>(battery.data()), size_t(kBattery));
        // logo, the battery RAM's check (a cold init when it fails), the configuration it loads
        const uint64_t most = uint64_t(25 * kFs);
        bool seen = false;
        uint64_t released = 0;
        while (m_->samples() < most && !m_->cpu_stopped()) {
            m_->run4(kTick, nullptr, nullptr);
            if (halted()) seen = true, released = 0;
            else if (seen && !released) released = m_->samples();
            if (released && settled(released)) break;
        }
        state_ = State::Idle;
        // the session's loads, if the OS came back on the same configuration (it keeps the units' programs,
        // edits and all, in the battery RAM)
        if (trailer) {
            const auto* t = reinterpret_cast<const uint8_t*>(battery.data() + kBattery);
            const int cfg = int8_t(t[5]);
            if (cfg >= 0 && cfg <= 51 && m_->peek(kConfigAddr) == cfg) {
                loaded_config_ = cfg;
                units_ = units_of(m_->peek(kArrangeAddr));
                for (int u = 0; u < 4; u++) loaded_preset_[u] = std::clamp(int(int8_t(t[6 + u])), -2, 99);
            }
        }
        load_gen_ = 1;
        snapshot_battery();
        publish();
        return !m_->cpu_stopped();
    }

    // The session's state: the battery RAM and the trailer (kTrailer).
    std::string battery() const {
        std::string out(size_t(kBattery + kTrailer), '\0');
        Loaded l;
        ram(reinterpret_cast<uint8_t*>(&out[0]), &l);
        char* t = &out[size_t(kBattery)];
        std::memcpy(t, "DP4S", 4);
        t[4] = 1;
        t[5] = char(int8_t(l.config));
        for (int u = 0; u < 4; u++) t[6 + u] = char(int8_t(l.preset[u]));
        return out;
    }
    // The latest RAM copy (32 KB, as Machine::ram_at gives it) and what was loaded then. Any thread.
    void ram(uint8_t* out, Loaded* l) const {
        for (;;) {
            uint32_t s0 = bseq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(out, bat_, size_t(kBattery));
            *l = bat_loaded_;
            std::atomic_thread_fence(std::memory_order_acquire);
            if (bseq_.load(std::memory_order_relaxed) == s0) return;
        }
    }
    // The serial of the latest copy (Loaded::serial), to tell whether ram() has something new.
    uint32_t ram_serial() const { return bseq_.load(std::memory_order_acquire) / 2; }

    // A panel key: raw codes 0-15 as the panel sends them, or kKnobDown / kKnobUp for one detent of the
    // data knob. From one control thread at a time.
    void panel_key(int id, bool down) { keyq_.push(id, down); }
    void prepare(int host_rate, int max_block) {
        // the bridge band-limits at the narrower Nyquist (it stands in for the input's M1 module too)
        bridge_.setup(host_rate, max_block, kRateNum, kRateDen, 0.0, 2);
        bridge_rate_ = host_rate;
        if (analog_) analog_->reset(kFs, 4, 4);
    }
    // The host's latency: the rate bridge, the dry path through the ESPs, and the analog model when on. The dry
    // path (check_machine section 4's dry setting: config 43, 1U 99 "No Effect" on every unit): input 2 reaches
    // output 2 one machine sample later (unit B: SER0 in, its program, SER1 to the DAC), input 1 output 1 two (unit
    // A's output reaches the DAC through B, over the A SER3 -> B SER2 link, a sample late in dp4.h's model). The
    // host is told the mean, so each side is within half a machine sample (14 us). Other configurations' dry paths
    // run 1 to 3 samples (r10 probe), the same order.
    static constexpr double kDryPath = 1.5;
    long latency() const {
        return bridge_.latency() + std::lround(kDryPath * bridge_rate_ / kFs) +
               (analog_ ? std::lround(analog_->latency() * bridge_rate_ / kFs) : 0);
    }
    // A target or edits the driver has not taken yet count as busy or editing in panel() at once (the driver
    // takes them at its next block), so nothing is worked out against a load or a value that is about to go.
    void set_target(const Target& t) {
        const uint32_t n = target_posted_.load(std::memory_order_relaxed) + 1;
        target_posted_.store(n, std::memory_order_relaxed);
        mailbox_.post(Posted{t, n});
    }
    void set_edits(const Edits& e) {
        Edits x = e;
        x.post = edits_posted_.load(std::memory_order_relaxed) + 1;
        edits_posted_.store(x.post, std::memory_order_relaxed);
        edits_mb_.post(x);
    }
    // The four input and four output pots as plain gains (1 = unity), channel k = input/output k + 1.
    void set_gains(const float in[4], const float out[4]) {
        for (int k = 0; k < 4; k++) {
            in_gain_[k].store(in[k], std::memory_order_relaxed);
            out_gain_[k].store(out[k], std::memory_order_relaxed);
        }
    }
    void set_io(bool in34, Outs outs) {
        in34_.store(in34, std::memory_order_relaxed);
        outs_.store(int(outs), std::memory_order_relaxed);
    }
    // The analog stages (ensoniq/analog.hpp, dp4/core/analog_stage.hpp); null = the converters alone.
    // Control thread, before prepare().
    void set_analog(ensoniq::AnalogStage* a) { analog_ = a; }

    // Not concurrent with process(): runs the driver on this thread (silent input, output dropped)
    // until it is idle, at most `max_seconds` of machine time.
    void run_until_idle(double max_seconds = 20.0) {
        if (!m_) return;
        take_target();
        take_edits();
        for (int k = 0; k < 4; k++) {   // no glide into the first block
            gin_[k] = in_gain_[k].load(std::memory_order_relaxed);
            gout_[k] = out_gain_[k].load(std::memory_order_relaxed);
        }
        const long n = long(max_seconds * kFs);
        for (long i = 0; i < n; i++) {
            step(nullptr, nullptr);
            if (m_->cpu_stopped() || idle()) break;
        }
        publish();
    }

    Shown panel() const {
        Shown p;
        for (;;) {
            uint32_t s0 = seq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(&p, &pub_, sizeof p);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == s0) break;
        }
        if (p.target_taken != target_posted_.load(std::memory_order_relaxed)) p.busy = true;
        if (p.edits_taken != edits_posted_.load(std::memory_order_relaxed)) p.editing = true;
        return p;
    }

    // ---- audio thread ----
    // stereo in; in and out may alias
    void process(const float* const* in, float* out_l, float* out_r, int n) {
        if (!bridge_.ready() || !m_) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        take_target();
        take_edits();
        const bool in34 = in34_.load(std::memory_order_relaxed);
        const Outs outs = Outs(outs_.load(std::memory_order_relaxed));
        float gi[4], go[4];
        for (int k = 0; k < 4; k++) gi[k] = in_gain_[k].load(std::memory_order_relaxed), go[k] = out_gain_[k].load(std::memory_order_relaxed);
        const float* ins[2] = {in[0], in[1] ? in[1] : in[0]};
        uint32_t lit[4][3] = {}, frames = 0;
        bridge_.process(ins, out_l, out_r, n, [&](const float* const* x, float* l, float* r, int count) {
            for (int i = 0; i < count; i++) {
                for (int k = 0; k < 4; k++) {
                    gin_[k] = std::fabs(gi[k] - gin_[k]) < 1e-6f ? gi[k] : gin_[k] + (gi[k] - gin_[k]) * kGlide;
                    gout_[k] = std::fabs(go[k] - gout_[k]) < 1e-6f ? go[k] : gout_[k] + (go[k] - gout_[k]) * kGlide;
                }
                // the host's pair on jacks 1/2, and on 3/4 too when it feeds them; each through its own pot
                const float s[4] = {x[0][i] * gin_[0], x[1][i] * gin_[1], in34 ? x[0][i] * gin_[2] : 0.0f,
                                    in34 ? x[1][i] * gin_[3] : 0.0f};
                int16_t c[4], o[4] = {0, 0, 0, 0};
                float y[4];
                if (analog_) analog_->adc(s, c);
                else for (int k = 0; k < 4; k++) c[k] = ensoniq::adc_plain(s[k]);
                // the Signal/Peak LEDs from the codes the gate array sees: green while a code reaches -30 dB,
                // yellow and red from a code reaching -12 / -6 dB until their RC hold runs out
                for (int k = 0; k < 4; k++) {
                    const int a = std::abs(int(c[k]));
                    for (int j = 0; j < 3; j++) {
                        int& h = level_hold_[k][j];
                        if (a >= kLevelCode[j]) h = kLevelHold[j];
                        else if (h > 0) h--;
                        lit[k][j] += h > 0;
                    }
                }
                frames++;
                step(c, o);
                if (analog_) analog_->dac(o, y);
                else for (int k = 0; k < 4; k++) y[k] = ensoniq::dac_plain(o[k]);
                for (int k = 0; k < 4; k++) y[k] *= gout_[k];
                if (outs == Outs::Out12) l[i] = y[0], r[i] = y[1];
                else if (outs == Outs::Out34) l[i] = y[2], r[i] = y[3];
                else l[i] = y[0] + y[2], r[i] = y[1] + y[3];   // the board's sum (4U: outputs 3/4 are 0)
            }
        });
        for (int k = 0; k < 4; k++)
            for (int j = 0; j < 3; j++) level_lit_[k][j].fetch_add(lit[k][j], std::memory_order_relaxed);
        level_frames_.fetch_add(frames, std::memory_order_release);
        publish();
    }
    // Control thread: the twelve Signal/Peak LEDs since the last call, input k's green, yellow, red at
    // out[3k + 0..2], each the share of machine samples it was lit (0-255). All 0 before audio has run.
    void take_level_leds(uint8_t out[12]) const {
        const uint32_t frames = level_frames_.exchange(0, std::memory_order_acquire);
        for (int k = 0; k < 4; k++)
            for (int j = 0; j < 3; j++) {
                const uint32_t n = level_lit_[k][j].exchange(0, std::memory_order_relaxed);
                out[3 * k + j] = frames ? uint8_t(std::min<uint64_t>(255, (uint64_t(n) * 255 + frames / 2) / frames)) : 0;
            }
    }
    // The LEDs' thresholds as converter codes (full scale 32768) and holds in machine samples, from the
    // DP/4+ schematics (core/SOURCE.md, "The Signal/Peak LEDs", which lists what is assumed):
    //   thresholds: the gate array's outputs CHn_30DB, CHn_12DB, CHn_6DB (digital board sheet 3), -30, -12, -6 dB
    //   green: CHn_30DB straight to its 74HC04 (keypad sheet 2): lit only while the line is
    //   yellow: CHn_12DB through a 1N914 onto 0.1 uF with 27k across it (R201-204 / C200-204), into the HC04:
    //     from about 4.3 V (5 V less the diode) down to the HC04's switching point, about 2.5 V:
    //     27k x 0.1 uF x ln(4.3 / 2.5) = 1.46 ms
    //   red: CHn_6DB through a 1N914 onto 0.1 uF (C1-C3, C32) and 27k (R1-R4) into a 2N3904's base, the LED
    //     from +5 V through 560R: saturated while the base current carries the LED's (5 - 1.9 - 0.1) / 560 R
    //     = 5.4 mA at a gain of 100, so down to 0.65 V + 54 uA x 27k = 2.11 V: 27k x 0.1 uF x
    //     ln((4.3 - 0.65) / (2.11 - 0.65)) = 2.47 ms
    static constexpr int kLevelCode[3] = {1036, 8231, 16423};   // 32768 x 10^(dB/20), dB = -30, -12, -6
    static constexpr int kLevelHold[3] = {1, 1 + int(1.46e-3 * kFs + 0.5), 1 + int(2.47e-3 * kFs + 0.5)};

private:
    enum class State { Idle, Sent, Released };
    static constexpr uint64_t kTick = 64;                  // driver and panel-key polling, in frames (1.8 ms)
    static constexpr uint64_t kSettle = frames_ms(300);    // no ESP writes this long after the HALT release: loaded
    static constexpr uint64_t kMaxRamp = frames_ms(1500);  // or this long after it
    static constexpr uint64_t kGiveUp = frames_ms(2500);   // no HALT this long after a program change: ignored
    static constexpr uint64_t kHold = frames_ms(50);       // a panel key's least hold
    static constexpr uint64_t kQuiet = frames_ms(800);     // keys quiet this long: adopt, and the driver may go on
    static constexpr uint64_t kBatteryEvery = frames_ms(500);
    static constexpr uint16_t kNumberAddr = 0x49A5;        // the number the digits show [M]
    static constexpr uint16_t kConfigAddr = 0x51FF;        // the configuration loaded [M]
    static constexpr uint16_t kArrangeAddr = 0x4979;       // the configuration's unit arrangement [M]
    static constexpr uint64_t kEditGiveUp = frames_ms(1000);   // a SysEx message not taken this long after it went
    static constexpr int kMostPresses = 4;                  // unit key presses for one bypass change
    static constexpr float kGlide = 0.0056f;                // level changes: a 5 ms glide at the machine's rate

    void take_target() {
        Posted t;
        if (!mailbox_.take(t)) return;
        target_taken_ = t.post, have_next_ = true, ignored_ = -1;
        // a value whose load came out as another (check_records) stands for what it came out as while the host
        // still asks for it (it has not adopted the record yet): offered again, not loaded again
        Target x = t.target;
        bool again = false;
        if (divert_from_[4] != kNoDivert) {
            if (x.config == divert_from_[4]) x.config = divert_to_[4], again = true;
            else divert_from_[4] = kNoDivert;
        }
        for (int u = 0; u < 4; u++) {
            if (divert_from_[u] == kNoDivert) continue;
            if (x.preset[u] == divert_from_[u]) x.preset[u] = divert_to_[u], again = true;
            else divert_from_[u] = kNoDivert;
        }
        if (again) adopt_serial_++;
        next_ = x;
    }
    void take_edits() {
        if (!edits_mb_.take(wants_)) return;
        if (wants_.load_gen != load_gen_) drop_edits();
    }
    // Edits from before the latest load (or panel key) are not sent.
    void drop_edits() {
        std::memcpy(done_serial_, wants_.serial, sizeof done_serial_);
        std::memcpy(bypass_done_, wants_.bypass_serial, sizeof bypass_done_);
        std::memcpy(mode_done_, wants_.mode_serial, sizeof mode_done_);
    }
    void new_load() {
        load_gen_++;
        drop_edits();
        ed_ = Ed::None;
    }
    bool edits_pending() const {
        if (ed_ != Ed::None) return true;
        for (int u = 0; u < 4; u++) {
            if (wants_.bypass_serial[u] != bypass_done_[u] || wants_.mode_serial[u] != mode_done_[u]) return true;
            for (int k = 0; k < kSlots; k++)
                if (wants_.serial[u][k] != done_serial_[u][k]) return true;
        }
        return false;
    }

    // One frame of the machine, and the driver between frames (whichever thread owns it).
    void step(const int16_t* in4, int16_t* out4) {
        if (!m_->cpu_stopped()) m_->run4(1, in4, out4);
        if (m_->samples() % kTick == 0) tick();
    }
    bool halted() const { return (m_->latch() & 0xF0) != 0; }
    bool settled(uint64_t released_at) const {
        const uint64_t now = m_->samples();
        return now - std::max(released_at, m_->last_transfer_sample) >= kSettle || now - released_at >= kMaxRamp;
    }

    // The units that take a preset of their own, from the arrangement ($920F [M]): 0 and 5 one 4U
    // preset on A; 1 and 4 2U presets on A and C; 2 1U on A and B and 2U on C; 3 1U on each unit.
    static int units_of(int arrangement) {
        switch (arrangement) {
        case 0: case 5: return 0x1;
        case 1: case 4: return 0x5;
        case 2: return 0x7;
        case 3: return 0xF;
        default: return 0;
        }
    }

    // The next program change the target needs, or false when the OS holds it all.
    bool next_step(uint8_t* status, uint8_t* program) const {
        if (loaded_config_ != next_.config) {
            *status = 0xC4, *program = uint8_t(next_.config);
            return true;
        }
        for (int u = 0; u < 4; u++) {
            if (!(units_ >> u & 1) || next_.preset[u] == loaded_preset_[u]) continue;
            if (next_.preset[u] < 0) *status = 0xC4, *program = uint8_t(next_.config);   // back to its own
            else *status = uint8_t(0xC0 | u), *program = uint8_t(next_.preset[u]);
            return true;
        }
        return false;
    }
    bool loads_idle() const {
        if (state_ != State::Idle) return false;
        uint8_t s, p;
        return !have_next_ || !next_step(&s, &p);
    }
    bool idle() const { return loads_idle() && !edits_pending(); }

    // ---- the SysEx path for edits ----
    uint16_t word(uint16_t a) const { return uint16_t(m_->peek(a) << 8 | m_->peek(uint16_t(a + 1))); }
    bool bypassed(int u) const { return (m_->peek(uint16_t(0x510d + u * 0x3c)) & 0x80) != 0; }
    void sysex(int sub, const uint8_t* bytes, int n, uint64_t now) {
        uint8_t m[24];
        int k = 0;
        m[k++] = 0xF0, m[k++] = 0x0F, m[k++] = 0x40, m[k++] = 0x00, m[k++] = m_->peek(0x49BE), m[k++] = 0x01;
        m[k++] = uint8_t(sub >> 4 & 15), m[k++] = uint8_t(sub & 15);
        for (int i = 0; i < n; i++) m[k++] = uint8_t(bytes[i] >> 4 & 15), m[k++] = uint8_t(bytes[i] & 15);
        m[k++] = 0xF7;
        m_->midi_in(m, size_t(k));
        ed_at_ = now;
        ed_min_ = frames_ms(0.32 * k + 3.0);   // the bytes at 31,250 baud, and a little
    }
    void send_key(int key, uint64_t now) {
        const uint8_t b[1] = {uint8_t(key)};
        sysex(2, b, 1, now);
    }
    // the OS has taken the message: the command buffer pointer back at its start, the panel ring empty
    bool sysex_taken(uint64_t now) const {
        return now - ed_at_ >= ed_min_ && word(0xD7) == 0x50D0 && word(0xA4) == word(0xA6);
    }
    void edit_tick(uint64_t now) {
        if (ed_ == Ed::None) {
            start_edit(now);
            return;
        }
        if (!sysex_taken(now)) {
            if (now - ed_at_ >= kEditGiveUp) {   // not taken: let it go
                if (ed_ == Ed::Param) done_serial_[ed_unit_][ed_slot_] = ed_serial_;
                else if (ed_ == Ed::Mode) mode_done_[ed_unit_] = ed_serial_;
                else bypass_done_[ed_unit_] = ed_serial_;
                ed_ = Ed::None;
                edit_note_ = 2;
            }
            return;
        }
        switch (ed_) {
        case Ed::Param:
            done_serial_[ed_unit_][ed_slot_] = ed_serial_;
            ed_ = Ed::None;
            edit_note_ = 0;
            snapshot_battery();
            break;
        case Ed::Mode:
            mode_done_[ed_unit_] = ed_serial_;
            ed_ = Ed::None;
            edit_note_ = 0;
            snapshot_battery();
            break;
        case Ed::KeyDown:
            send_key(ed_unit_ | 0x80, now);
            ed_ = Ed::KeyUp;
            break;
        case Ed::KeyUp:
            ed_ = Ed::None;
            presses_++;
            if (bypassed(ed_unit_) == (wants_.bypass[ed_unit_] != 0) || presses_ >= kMostPresses) {
                if (presses_ >= kMostPresses && bypassed(ed_unit_) != (wants_.bypass[ed_unit_] != 0)) edit_note_ = 2;
                bypass_done_[ed_unit_] = ed_serial_;
                presses_ = 0;
                snapshot_battery();
            }
            break;
        case Ed::None:
            break;
        }
    }
    void start_edit(uint64_t now) {
        // what a bypass does (the configuration's (b)ypass (k)ill field for the unit): a SysEx parameter change
        // on unit 4, the configuration; the OS applies it at once, to a unit bypassed now as well
        for (int u = 0; u < 4; u++) {
            if (wants_.mode_serial[u] == mode_done_[u]) continue;
            if (!own(u) || wants_.mode_field[u] < 0 || m_->peek(uint16_t(0x497E + u)) == wants_.mode[u]) {
                mode_done_[u] = wants_.mode_serial[u];
                continue;
            }
            if (!sysex_on()) return drop_edits();
            const uint8_t b[4] = {4, uint8_t(wants_.mode_field[u]), 0, wants_.mode[u]};
            sysex(1, b, 4, now);
            ed_unit_ = u, ed_serial_ = wants_.mode_serial[u];
            ed_ = Ed::Mode;
            return;
        }
        for (int u = 0; u < 4; u++) {
            if (wants_.bypass_serial[u] == bypass_done_[u]) continue;
            if (!own(u) || bypassed(u) == (wants_.bypass[u] != 0)) {
                bypass_done_[u] = wants_.bypass_serial[u];
                presses_ = 0;
                continue;
            }
            if (!sysex_on()) return drop_edits();
            ed_unit_ = u, ed_serial_ = wants_.bypass_serial[u];
            send_key(u, now);
            ed_ = Ed::KeyDown;
            return;
        }
        for (int u = 0; u < 4; u++)
            for (int k = 0; k < kSlots; k++) {
                if (wants_.serial[u][k] == done_serial_[u][k]) continue;
                if (!own(u)) {
                    done_serial_[u][k] = wants_.serial[u][k];
                    continue;
                }
                if (!sysex_on()) return drop_edits();
                const uint16_t v = wants_.word[u][k];
                const uint8_t b[4] = {uint8_t(u), uint8_t(k + 1), uint8_t(v >> 8), uint8_t(v)};
                sysex(1, b, 4, now);
                ed_unit_ = u, ed_slot_ = k, ed_serial_ = wants_.serial[u][k];
                ed_ = Ed::Param;
                return;
            }
    }
    // Unit u runs an algorithm of its own, with edit pages: its struct names fields (+$0B the last field number, the
    // field list at +$09). Not so for a unit ganged into the unit before it by a multi-unit algorithm: the OS gives
    // it that algorithm's second part, which has no fields (3.3 sec DDL 2U on C and D: 43 on C, 44 with no fields
    // on D), and its unit key in EDIT shows the first unit's pages [V: round-12 probe and the OS's EDIT pages]. The
    // parameters, bypass and bypass mode of every unit that runs its own algorithm are sent, whether or not it
    // takes a preset of its own (units_of).
    bool own(int u) const {
        const uint16_t s = uint16_t(0x510d + u * 0x3c);
        const int last = m_->peek(uint16_t(s + 0x0b));   // as PageReader::unit: ok and at least one field
        return word(uint16_t(s + 0x09)) >= 0x8000 && last > 0 && last < 64;
    }
    // SysEx reception on ($49BD, set at a cold start; the SYSTEM pages can turn it off) [V $BBE0]
    bool sysex_on() {
        if (m_->peek(0x49BD) != 0) return true;
        edit_note_ = 1;
        return false;
    }

    void tick() {
        const uint64_t now = m_->samples();
        const bool keyed = keyq_.poll(now, kHold, [this](int id, bool down) {
            if (id == kKnobDown || id == kKnobUp) {
                if (down) m_->knob(id == kKnobUp ? 1 : -1);
            } else if (id >= 0 && id <= 15) {
                m_->key(id, down);
            }
        });
        if (keyed) {   // the panel has the machine: forget the target until the host sends another
            keys_used_ = true;
            loaded_since_keys_ = false;
            have_next_ = false;
            state_ = State::Idle;
            new_load();   // and any edit worked out before the keys
            clear_divert();
        }
        if (keys_used_ && halted()) loaded_since_keys_ = true;
        const bool quiet = !keyq_.any_held() && now - keyq_.last_at() >= kQuiet;
        if (keys_used_ && quiet && !halted()) adopt_panel();
        switch (state_) {
        case State::Idle: {
            uint8_t s, p;
            const bool may = quiet || keyq_.events() == 0;
            if (ed_ != Ed::None) {   // a SysEx message in flight: see it through first
                edit_tick(now);
            } else if (have_next_ && may && next_step(&s, &p)) {
                const uint8_t msg[2] = {s, p};
                m_->midi_in(msg, 2);
                divert_unit_ = -1;   // the last load's note goes with the next load
                step_status_ = s, step_program_ = p;
                sent_at_ = now;
                state_ = State::Sent;
            } else if (may && !keys_used_ && !halted()) {
                edit_tick(now);
            }
            break;
        }
        case State::Sent:
            if (halted()) state_ = State::Released, released_at_ = 0;
            else if (now - sent_at_ >= kGiveUp) {   // the OS did not act on it: take the step as done
                ignored_ = (step_status_ & 0x0F) * 128 + step_program_;
                finish(false);
            }
            break;
        case State::Released:
            if (halted()) released_at_ = 0;   // a further unit loading
            else if (!released_at_) released_at_ = now;
            else if (settled(released_at_)) finish(true);
            break;
        }
        if (now - bat_at_ >= kBatteryEvery) snapshot_battery();
    }

    void finish(bool loaded) {
        state_ = State::Idle;
        new_load();
        if (step_status_ == 0xC4) {
            loaded_config_ = step_program_;
            for (int u = 0; u < 4; u++) loaded_preset_[u] = -1, unit_name_[u][0] = 0;
            units_ = units_of(m_->peek(kArrangeAddr));
            take_line(name_);
        } else {
            const int u = step_status_ & 0x0F;
            loaded_preset_[u] = step_program_;
            if (loaded) take_line(unit_name_[u]);
            else unit_name_[u][0] = 0;
        }
        if (loaded) check_records();
        snapshot_battery();
    }
    // After a load the driver made (the header comment): the configuration and every separate unit's record
    // against what the driver asked for and holds; what differs is taken from the records and offered to the
    // host, and the status says why.
    void check_records() {
        const int cfg = m_->peek(kConfigAddr);
        if (cfg > 51) return;
        const int arrangement = m_->peek(kArrangeAddr);
        const int units = units_of(arrangement);
        int rec[4];
        bool differ[5] = {cfg != loaded_config_, false, false, false, false};   // [4] the configuration, [u] unit u
        bool any = differ[0] || units != units_;
        for (int u = 0; u < 4; u++) {
            rec[u] = units >> u & 1 ? record(arrangement, u) : -1;
            differ[u + 1] = (units >> u & 1) && rec[u] != loaded_preset_[u];
            any = any || differ[u + 1];
        }
        if (!any) return;
        // the note: the slot the program change went to if that is what came out differently, else the first
        // other unit that did
        const int ch = step_status_ & 0x0F;   // 0-3 units A-D, 4 the configuration
        int who = -1;
        if (ch == 4 ? differ[0] : differ[ch + 1]) who = ch;
        for (int u = 0; u < 4 && who < 0; u++)
            if (differ[u + 1]) who = u;
        if (who < 0 && differ[0]) who = 4;
        if (who >= 0) {
            const uint16_t slot = uint16_t(0x49b1 + 2 * who);
            divert_unit_ = who;
            divert_asked_ = who == 4 ? loaded_config_ : loaded_preset_[who];
            divert_got_ = who == 4 ? cfg : rec[who];
            if (m_->peek(uint16_t(0x49c4 + who)) != 0) divert_cause_ = 1;
            else if (who == ch && (m_->peek(slot) != ch || m_->peek(uint16_t(slot + 1)) == 0)) divert_cause_ = 2;
            else if (who != ch && m_->peek(slot) == ch && m_->peek(uint16_t(slot + 1)) != 0) divert_cause_ = 3;
            else divert_cause_ = 0;
        }
        // take the records. Where the host still asks for what the driver had taken as loaded, the record is
        // offered to it and its asked value stands for the record (take_target) until it asks for another; where
        // it has asked for something else since, the driver loads that next and nothing is offered
        adopt_config_ = -1;
        if (differ[0]) {
            if (next_.config == loaded_config_) {
                divert_from_[4] = loaded_config_, divert_to_[4] = cfg;
                next_.config = cfg;
                adopt_config_ = cfg;
            }
            loaded_config_ = cfg;
        }
        units_ = units;
        for (int u = 0; u < 4; u++) {
            adopt_preset_[u] = kNoOffer;
            if (!differ[u + 1]) continue;
            if (next_.preset[u] == loaded_preset_[u]) {
                divert_from_[u] = loaded_preset_[u], divert_to_[u] = rec[u];
                next_.preset[u] = rec[u];
                adopt_preset_[u] = rec[u];
            }
            loaded_preset_[u] = rec[u];
            unit_name_[u][0] = 0;   // the LCD's line may be another unit's
        }
        adopt_serial_++;
    }
    void clear_divert() {
        divert_unit_ = -1;
        std::fill(divert_from_, divert_from_ + 5, kNoDivert);
    }
    // A separate unit's program as its struct names it: 0-99, -1 the configuration's own, -2 a kind its
    // arrangement does not take
    int record(int arrangement, int u) const {
        const uint16_t s = uint16_t(0x510d + u * 0x3c);
        const int number = m_->peek(uint16_t(s + 2)), kind = m_->peek(uint16_t(s + 3));
        if (kind == 3) return -1;
        return kind == unit_kind(arrangement, u) && number <= 99 ? number : -2;
    }
    void take_line(char* to) const {
        int n = 16;
        while (n > 0 && m_->panel().lcd[n - 1] == ' ') n--;
        std::memcpy(to, m_->panel().lcd, size_t(n));
        to[n] = 0;
    }
    void adopt_panel() {
        keys_used_ = false;
        if (!loaded_since_keys_) return;   // the keys moved about without loading anything
        const int cfg = m_->peek(kConfigAddr);
        if (cfg > 51) return;
        const int arrangement = m_->peek(kArrangeAddr);
        if (cfg != loaded_config_) {
            loaded_config_ = cfg;
            units_ = units_of(arrangement);
            take_line(name_);
        }
        // each separate unit's program, as its struct names it (the header comment)
        for (int u = 0; u < 4; u++) {
            const int p = units_ >> u & 1 ? record(arrangement, u) : -1;
            if (p != loaded_preset_[u] || p < 0) unit_name_[u][0] = 0;
            loaded_preset_[u] = p;
            adopt_preset_[u] = p;
        }
        adopt_config_ = cfg;
        adopt_serial_++;
        snapshot_battery();
    }
    // The preset table a separate unit loads from, as the struct's kind byte names it (0 1U, 1 2U, 2 4U), by
    // the configuration's arrangement (units_of); -1 for a joined unit.
    static int unit_kind(int arrangement, int u) {
        switch (arrangement) {
        case 0: case 5: return u == 0 ? 2 : -1;
        case 1: case 4: return u == 0 || u == 2 ? 1 : -1;
        case 2: return u < 2 ? 0 : u == 2 ? 1 : -1;
        case 3: return 0;
        default: return -1;
        }
    }

    void snapshot_battery() {
        bat_at_ = m_->samples();
        uint32_t s = bseq_.load(std::memory_order_relaxed);
        bseq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (uint32_t i = 0; i < uint32_t(kBattery); i++) bat_[i] = m_->ram_at(i);
        bat_loaded_.serial = s / 2 + 1;
        bat_loaded_.load_gen = load_gen_;
        bat_loaded_.config = loaded_config_;
        std::copy(loaded_preset_, loaded_preset_ + 4, bat_loaded_.preset);
        bat_loaded_.units = units_;
        bat_loaded_.arrangement = m_->peek(kArrangeAddr);
        bseq_.store(s + 2, std::memory_order_release);
    }

    void publish() {
        Shown p;
        p.valid = true;
        p.stopped = m_->cpu_stopped();
        p.busy = !loads_idle();
        std::memcpy(p.lcd, m_->panel().lcd, 32);
        p.led_on = m_->panel().led_on;
        p.led_blink = m_->panel().led_blink;
        p.number = m_->ram_at(kNumberAddr - 0x4000);
        p.config = loaded_config_;
        p.units = units_;
        std::copy(loaded_preset_, loaded_preset_ + 4, p.preset);
        std::memcpy(p.name, name_, sizeof name_);
        std::memcpy(p.unit_name, unit_name_, sizeof unit_name_);
        p.ignored = ignored_;
        p.divert_unit = divert_unit_, p.divert_asked = divert_asked_, p.divert_got = divert_got_, p.divert_cause = divert_cause_;
        p.adopt_config = adopt_config_;
        std::copy(adopt_preset_, adopt_preset_ + 4, p.adopt_preset);
        p.adopt_serial = adopt_serial_;
        p.load_gen = load_gen_;
        // the meters' register, from the ESP each unit's struct names (+$24: its host registers, $0800-$0E00)
        for (int u = 0; u < 4; u++) {
            const uint16_t base = word(uint16_t(0x510d + u * 0x3c + 0x24));
            p.meter[u] = base >= 0x0800 && base <= 0x0e00 && !(base & 0x1ff) ? m_->esp((base - 0x0800) >> 9).gpr_raw(0xbf) : 0;
        }
        p.editing = edits_pending();
        p.edit_note = edit_note_;
        p.target_taken = target_taken_;
        p.edits_taken = wants_.post;
        uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(&pub_, &p, sizeof p);
        seq_.store(s + 2, std::memory_order_release);
    }

    enum class Ed { None, Param, Mode, KeyDown, KeyUp };

    std::unique_ptr<Machine> m_;
    ensoniq::AnalogStage* analog_ = nullptr;
    Edits wants_;
    uint32_t done_serial_[4][kSlots] = {}, bypass_done_[4] = {}, mode_done_[4] = {};
    Ed ed_ = Ed::None;
    int ed_unit_ = 0, ed_slot_ = 0, presses_ = 0, edit_note_ = 0;
    uint32_t ed_serial_ = 0, load_gen_ = 0;
    uint64_t ed_at_ = 0, ed_min_ = 0;
    float gin_[4] = {1, 1, 1, 1}, gout_[4] = {1, 1, 1, 1};
    int bridge_rate_ = 48000;
    State state_ = State::Idle;
    Target next_;
    bool have_next_ = false, keys_used_ = false, loaded_since_keys_ = false;
    int loaded_config_ = -1, loaded_preset_[4] = {-2, -2, -2, -2}, units_ = 0;
    uint8_t step_status_ = 0, step_program_ = 0;
    int ignored_ = -1, adopt_config_ = -1, adopt_preset_[4] = {-1, -1, -1, -1};
    static constexpr int kNoOffer = -3, kNoDivert = -9;
    int divert_unit_ = -1, divert_asked_ = -1, divert_got_ = -1, divert_cause_ = 0;
    int divert_from_[5] = {kNoDivert, kNoDivert, kNoDivert, kNoDivert, kNoDivert};   // check_records: per unit, [4] the
    int divert_to_[5] = {};                                                           // configuration: asked, came out as
    uint32_t adopt_serial_ = 0;
    uint64_t sent_at_ = 0, released_at_ = 0, bat_at_ = 0;
    char name_[17] = {};
    char unit_name_[4][17] = {};
    struct Posted {
        Target target;
        uint32_t post = 0;
    };
    kit::Mailbox<Posted> mailbox_;
    std::atomic<uint32_t> target_posted_{0}, edits_posted_{0};   // control thread
    uint32_t target_taken_ = 0;
    kit::Mailbox<Edits> edits_mb_;
    std::atomic<float> in_gain_[4] = {1.0f, 1.0f, 1.0f, 1.0f}, out_gain_[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    // the Signal/Peak LEDs: audio thread holds; lit samples and frames since take_level_leds
    int level_hold_[4][3] = {};
    mutable std::atomic<uint32_t> level_lit_[4][3] = {};
    mutable std::atomic<uint32_t> level_frames_{0};
    kit::PanelKeyQueue<64> keyq_;
    kit::RateBridgeT<32> bridge_;
    std::atomic<bool> in34_{true};
    std::atomic<int> outs_{int(Outs::Mix)};
    uint8_t bat_[kBattery] = {};
    Loaded bat_loaded_;
    std::atomic<uint32_t> bseq_{0};
    std::atomic<uint32_t> seq_{0};
    Shown pub_;
};

}  // namespace dp4
