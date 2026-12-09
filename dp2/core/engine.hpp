// dp2::Engine: the whole DP/2 (core/dp2.hpp: the HD6303 running the unit's own OS, the two ES5510s it
// loads, the front-panel link, MIDI, the battery RAM) as a streaming effect at the host's rate.
// JUCE-free, so tests drive it the way the plugin does.
//
// As on the RMX16, the machine runs whole on the audio thread: the OS keeps writing the ESPs while it
// runs (a program load halts a unit, loads it and ramps its mix back in; edits change coefficients),
// so there is no "compute the program, then play it" split. Settings go in the way a player's do, and
// come back from the OS's own RAM and display:
//
//   control thread   set_target() posts the wanted settings: a configuration (0-199) with its own units, or
//                    in one whose units take them per unit a 1U preset (0-199); or the program (a 2U
//                    preset, 0-199); and per unit A and B the bypass and the parameters the host has set
//                    (each 0..1 across its range).
//   audio thread     process() runs the machine. Between jobs its driver compares the newest target
//                    with what the OS holds and does one job at a time, in this order:
//                    - a configuration: the target's, when it is not running (not loaded, or a 2U preset
//                      loaded over its units, or a unit set back to its own beside the other's 1U preset);
//                      for the program, a configuration that takes 2U presets when the one running takes
//                      1U presets ($5AF7 = 1: the 2-source ones, 33, 52, 100-139, 150-199), the one last
//                      seen, else 50, the cold start's; for a 1U preset with no configuration, 52 "Select 1U
//                      Preset", as the User's Guide selects 1-Unit Presets. CC 32 (the bank) and a program
//                      change on channel 3 load configuration 0-199 [M: private project round 12];
//                    - a program: a program change on channel 1. In a configuration with $5AF7 = 0 a
//                      program change on channel 1 or 2 loads a 2U preset, on channel 3 a configuration
//                      (the slot table at $5B2B-$5B37, the handler at $B30D; $8FEA picks the list by
//                      $5AF7). A load is over when the ESPs' HALT bits have been set and released and the
//                      OS has written no ESP for 300 ms (1.5 s after the release at most); with no load
//                      after 4 s the driver gives that target up;
//                    - a unit's 1U preset: in a configuration with $5AF7 = 1 a program change on channel 1
//                      loads a 1U preset into unit A, on channel 2 into B [M: private project round 11].
//                      Each program change goes after CC 32 on its channel, 0 for 0-99 and 1 for
//                      100-199: the OS keeps that bank per channel ($5DB5 bit 4, handler at $B597) and a
//                      program change adds 100 while it is set, so a bank left set by the panel's MIDI
//                      or an earlier load would load the wrong preset;
//                    - a bypass mode: the configuration's "(b)ypass (k)ill" page, set with the SysEx
//                      parameter change below on the configuration (unit 2; entry 4 for A, 5 for B,
//                      value 0 b or 1 k). It is bit 6 of the unit's first byte; a program load leaves
//                      it alone (it belongs to the configuration). The OS then shows the configuration's
//                      edit page with the configuration selected, so SELECT and the unit selected
//                      before take the panel back [M: private project round 7];
//                    - a bypass: the unit's key, as on the panel. Pressing the selected unit's key
//                      toggles its bypass and pressing the other unit's selects it; the state is bit 7
//                      of the unit's first byte ($51C6 A, $5204 B) [M: private project round 6]. A
//                      bypassed unit passes its input dry in mode b, nothing in mode k (its LED
//                      blinks) [M: private project round 7];
//                    - a parameter: the OS's own SysEx parameter change, F0 0F 40 02 <$5B34> 01 and
//                      19 data bytes as nibble pairs, high first (command 1, unit, entry, value high,
//                      value low), which the parser at $B804 takes when $5B33 is not 0, checking the
//                      value by the entry's type (code bank $17, $2A54) [V: private project round 6].
//                      One at a time: a message that arrives while the last is still being handled is
//                      refused ("Receive Error 03"). The OS shows the entry's edit page, then takes
//                      the value 100-200 ms later; the job is over once the value is in RAM and the
//                      OS has drawn the page after it: it has sent the panel everything (its queue
//                      count, $A9, at 0) and the link has been quiet for 12 ms.
//   either           panel(): the LCD, LEDs, the units' parameters and the driver's state, published by
//                    the audio side through a seqlock (the audio side never waits).
//
// The parameters' names and value text are not read from the panel: the plugin draws each entry's page
// with the OS's own code on a copy of the battery RAM (pagereader.h, catalog.h).
//
// The units' parameters come from the OS's own tables, read at run time: each unit's algorithm, entry
// list and count (unit bytes $06, $09-$0A, $0B), each entry's record in the OS EPROM (flags, type,
// range, offset in the value block) and the value block the unit points at (bytes $20-$21; an edit
// moves it to an edit buffer). Entry 0 is the algorithm, 1 and 2 Mix and Volume, then the algorithm's
// own. Every list with more than a few entries ends in the same eight: two modulators' source,
// destination and range, from MIDI controllers, the pedal or CV, none of which the plugin has. The
// slots stop before those: 24 at most (FuzzBox, algorithm 82; 23 for algorithms 4, 46 and 59).
//
// Before audio starts, run_until_idle() runs the driver on the calling thread instead, so a session's
// settings, and the readouts, are in place before its first block.
//
// Hardware mode: panel_key() queues a raw key (1-15) or a data-knob detent for the thread running the
// machine. A key stops the driver at once: it forgets its target and waits until the keys have been
// quiet for kQuiet and a new target arrives, so it never sets anything over the player. Once the keys
// are quiet, what the OS holds is published as an adopt (adopt_serial counts them), from each unit's
// struct (+$02 the number, +$03 the list: 0 a 1U preset, 1 a 2U preset, 2 the configuration's own unit)
// and $5244 (the configuration): the 2U preset, or the configuration with each unit's 1U preset; with
// the units' parameters and bypass [M: private project rounds 5, 11]. ($5B20 and $5B25, the number on
// the digits and its list, are not enough: after the power-up they show the 2U list with a
// configuration's own units running, and a 2U preset that takes the display over, 199's tuner, leaves
// $5B20 as it was.)
//
// The battery RAM (32 KB: user presets, configurations, MIDI settings, the last selection and its
// edits, the units' state) is copied out every half second, after each job and whenever a unit's
// algorithm, values or bypass change (battery(), battery_serial()): for the session, which boot() can
// restore, and for the plugin's page drawing.
//
// The front panel's INPUT and OUTPUT pots are plain gains around the converters (set_levels()). The
// input converters' peaks since the last take_input_peak() light the signal and peak LEDs (dp2_panel.hpp).
// Each unit's GainChange meter is GPR $BF of its ESP, published as meter[] (see Shown).
#pragma once
#include "dp2.hpp"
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

namespace dp2 {

// fs = 73.728 MHz / 2064 = 1,536,000 / 43 Hz, as a ratio for the kit's rate bridge
constexpr long kRateNum = 1536000, kRateDen = 43;
// milliseconds of machine time in frames
constexpr uint64_t frames_ms(double t) { return uint64_t(t * kFs / 1000.0); }

// Parameter slots per unit: list entries 1-24 (see above).
constexpr int kSlots = 24;

// What runs is the configuration (with per unit a 1U preset, in one whose units take them), else the
// program; with neither, and no 1U preset, what the unit runs is held (nothing is loaded).
struct Target {
    int program = 2;                 // a 2U preset 0-199 on both units, or -1 (a configuration runs)
    int config = -1;                 // a configuration 0-199, or -1 (the program runs)
    int16_t preset[2] = {-1, -1};    // per unit: a 1U preset 0-199, or -1 (the configuration's own unit)
    int8_t bypass[2] = {-1, -1};     // per unit: 1 bypassed, 0 not, -1 leave it
    int8_t kill[2] = {-1, -1};       // per unit, what bypassing does: 1 kill (silence), 0 bypass (dry), -1 leave it
    uint8_t set[2][kSlots] = {};     // 1: the OS is to hold value[][]
    float value[2][kSlots] = {};     // 0..1 across the entry's range
    uint32_t adopt = 0;              // counts the host's program changes: offer each one's values once loaded
};

// One parameter slot of a unit, as the OS has it.
struct Slot {
    int32_t raw = 0, lo = 0, hi = 0;   // the value and its range, as the SysEx parameter change takes them
    uint8_t ok = 0;                    // 1: an entry of the loaded algorithm; 2: and the OS takes values for it
    uint8_t meter = 0;                 // 1: a meter the OS draws live (GainChange, type $49): no value to set or keep
};
struct UnitShown {
    int alg = -1;
    int number = -1, list = -1;        // what it runs: +$02 the number, +$03 the list (0 1U preset, 1 2U, 2 configuration)
    int used = 0;                      // slots with an entry
    bool bypass = false;
    bool kill = false;                 // bypassing silences the unit (k) instead of passing it dry (b)
    bool edited = false;               // changed since its program was loaded (the digits show "--")
    Slot slot[kSlots];
};

// What the machine's thread publishes (trivially copyable: it goes through a seqlock).
struct Shown {
    bool valid = false, stopped = false, gave_up = false;
    bool busy = false;                 // the driver has work left
    bool loading = false, setting = false;
    bool sysex_off = false;            // the OS takes no SysEx ($5B33 = 0, a MIDI setting on its SYS pages)
    char lcd[32] = {};
    uint32_t led_on = 0, led_blink = 0;
    int number = -1, list = 0;         // $5B20, $5B25
    int loaded = -1;                   // the 2U preset the units run (unit A's struct), or -1 (a configuration's)
    char name[17] = {};                // the name on the preset screen's first line, as last seen
    int config = -1;                   // the configuration loaded ($5244)
    bool two_src = false;              // its units take 1U presets ($5AF7 = 1), else one 2U preset
    int load_kind = -1;                // what is loading (Engine::LoadKind), or -1
    int loading_number = -1;
    int failed = -1;                   // what the driver gave up on (failed_kind says which kind), or -1
    int failed_kind = -1;
    int refused = -1;                  // unit * 100 + slot of the last value the OS did not take, or -1
    UnitShown unit[2];
    uint16_t meter[2] = {};            // per unit, the top 16 bits of GPR $BF of its ESP: its GainChange meter
    // the last adopt: what the OS holds after the panel was used, or once the host's selection is loaded
    bool adopt_panel = false;          // from the panel (selection, parameters, bypass), else the host's load (parameters)
    int adopt_program = -1;            // from the panel: the 2U preset, or -1 (a configuration)
    int adopt_config = -1;             // from the panel: the configuration, or -1 (a 2U preset)
    int adopt_preset[2] = {-2, -2};    // from the panel: each unit's 1U preset, -1 none, -2 not adopted
    uint32_t adopt_serial = 0;
};

class Engine {
public:
    static constexpr int kBattery = 0x8000;

    // ---- control thread ----
    // u28: the OS EPROM (32 KB); u27: the code EPROM (256 KB). battery: a saved image (battery()) or
    // "" for a cold start. Allocates. Runs the OS's own power-up (about 9 s of machine time) here.
    bool boot(const std::vector<uint8_t>& u28, const std::vector<uint8_t>& u27, const std::string& battery) {
        m_ = std::make_unique<Machine>();
        if (!m_->load(u28, u27)) return false;
        m_->record_midi_out = false;   // nothing on the audio thread may allocate
        m_->record_unmapped = false;
        m_->on_write = [this](const Write& w) { last_write_ = w.frame; };
        m_->on_halt = [this](int, bool h) { if (h) halt_seen_ = true; };
        restored_ = battery.size() == size_t(kBattery);
        if (restored_) std::memcpy(m_->ram, battery.data(), size_t(kBattery));
        m_->power_on();
        // the power-up: logo, the battery RAM's signature check (a cold init copies the factory
        // presets when it fails), the boot programs; over when the mute is off and the ESPs are quiet
        booting_ = true;
        const long most = long(20 * kFs), least = long(2 * kFs);
        for (long i = 0; i < most && !m_->cpu.stopped; i++) {
            step(0, 0);
            if (i > least && (i & 1023) == 0 && m_->latch0600 == 0 && m_->frames - last_write_ > kSettle) break;
        }
        booting_ = false;
        // a saved session's battery RAM brings its selection back, with its edits. The units say what runs:
        // after the power-up the digits show the 2U list ($5B25 = 1) with a configuration's own units too
        // [M: private project round 11, a session saved on configuration 11 reopened]
        note_config();
        take_name();
        read_units();
        snapshot_battery();
        publish();
        return !m_->cpu.stopped;
    }

    // The newest copy of the battery RAM (control thread; the copy is made by the machine's thread).
    std::string battery() const {
        std::string out(size_t(kBattery), '\0');
        for (;;) {
            uint32_t s0 = bseq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(out.data(), bat_, size_t(kBattery));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (bseq_.load(std::memory_order_relaxed) == s0) return out;
        }
    }

    // The serial of the newest battery() copy: it changes with each copy.
    uint32_t battery_serial() const { return bseq_.load(std::memory_order_acquire) / 2; }
    // Booted from a saved battery RAM image (a session), not a cold start.
    bool restored() const { return restored_; }

    // The preset tables, as the OS loads from them: user presets in the battery RAM, the rest in the code
    // EPROM, a record each with a length byte, the 16-character name, then the value blocks (kBlock bytes,
    // byte 0 the algorithm: one for a 1U preset, A's then B's for a 2U preset) [M: private project rounds 6
    // and 11, by marking each copy and loading the preset]:
    //            1U presets ($33 a record)             2U presets ($57 a record)
    //   0-49     battery RAM $2000                     battery RAM $29F6
    //   50-99    code EPROM bank $18 from $0000        code EPROM bank $18 from $09F6
    //   100-149  battery RAM $4000                     battery RAM $49F6
    //   150-199  code EPROM bank $19 from $0000        code EPROM bank $19 from $09F6
    // (battery RAM offsets: the image battery() gives; the user tables are the second and third 8 KB pages.)
    static constexpr int kBlock = 0x22;
    const uint8_t* record(const std::string& bat, bool two_unit, int n) const {
        if (n < 0 || n > 199 || bat.size() != size_t(kBattery) || !m_) return nullptr;
        const int size = two_unit ? 0x57 : 0x33, from = two_unit ? 0x09F6 : 0;
        const int bank = n / 100, k = n % 100;
        return k < 50 ? reinterpret_cast<const uint8_t*>(bat.data()) + 0x2000 * (1 + bank) + from + size * k
                      : m_->u27.data() + (0x18 + bank) * 0x2000 + from + size * (k - 50);
    }
    // Program n's (2U preset 0-199) value block for unit u (0 A, 1 B), as a load copies it to the unit. bat: a
    // battery() copy. False if n or u is out of range.
    bool program_block(const std::string& bat, int n, int u, uint8_t* out) const {
        const uint8_t* r = u >= 0 && u <= 1 ? record(bat, true, n) : nullptr;
        if (!r) return false;
        std::memcpy(out, r + 17 + kBlock * u, size_t(kBlock));
        return true;
    }
    // The configurations' records ($5B bytes: a length, the name, unit A's and B's value blocks as in a 2U preset,
    // then the configuration's own settings), 200 of them in two banks as the presets are: 0-49 in the battery RAM
    // at $6000 and 100-149 at $0000 (factory copies, from the code EPROM's banks $1E and $1F, after a cold start,
    // until rewritten on the panel), 50-99 in the code EPROM's bank $1A and 150-199 in bank $1B. Byte $57 is 1 in
    // the 92 whose units take 1U presets (the 2-source ones: 33 "Stereo Grunge CV", 52 "Select 1U Preset",
    // 100-139 and 150-199, "2 Src:Stereo Out" and on), which set $5AF7 to 1 when loaded, and 0 in the other 108
    // [M: private project round 12, each of the 200 loaded by CC 32 and a program change on channel 3, its name
    // found in both images, $5244 and $5AF7 read].
    static constexpr int kConfigs = 200, kConfigRecord = 0x5B;
    const uint8_t* config_record(const std::string& bat, int c) const {
        if (c < 0 || c >= kConfigs || bat.size() != size_t(kBattery) || !m_) return nullptr;
        const int k = c % 100;
        return k < 50 ? reinterpret_cast<const uint8_t*>(bat.data()) + (c < 100 ? 0x6000 : 0x0000) + kConfigRecord * k
                      : m_->u27.data() + (c < 100 ? 0x1A : 0x1B) * 0x2000 + kConfigRecord * (k - 50);
    }
    bool config_block(const std::string& bat, int c, int u, uint8_t* out) const {
        const uint8_t* r = u >= 0 && u <= 1 ? config_record(bat, c) : nullptr;
        if (!r) return false;
        std::memcpy(out, r + 17 + kBlock * u, size_t(kBlock));
        return true;
    }
    // Configuration c's units take 1U presets (per unit, by program change on channels 1 and 2).
    bool config_two_src(const std::string& bat, int c) const {
        const uint8_t* r = config_record(bat, c);
        return r && r[0x57] == 1;
    }
    // 1U preset n's (0-199) value block.
    bool preset_block(const std::string& bat, int n, uint8_t* out) const {
        const uint8_t* r = record(bat, false, n);
        if (!r) return false;
        std::memcpy(out, r + 17, size_t(kBlock));
        return true;
    }
    // Names as the OS would load them now (control thread): the 200 programs (2U presets), the 200 1U presets
    // and the 200 configurations. With `bat`, from that battery() copy.
    std::vector<std::string> program_names(const std::string& bat) const { return names(bat, true, 200); }
    std::vector<std::string> program_names() const { return program_names(battery()); }
    std::vector<std::string> preset_names(const std::string& bat) const { return names(bat, false, 200); }
    std::vector<std::string> preset_names() const { return preset_names(battery()); }
    std::vector<std::string> config_names(const std::string& bat) const {
        std::vector<std::string> out;
        for (int c = 0; c < kConfigs; c++) out.push_back(name_of(config_record(bat, c)));
        return out;
    }
    std::vector<std::string> config_names() const { return config_names(battery()); }

    // A panel key: raw codes 1-15 as the panel sends them, or kKnobDown / kKnobUp for one detent of the
    // data knob. From one control thread at a time.
    static constexpr int kKnobDown = 20, kKnobUp = 21;
    void panel_key(int id, bool down) { keyq_.push(id, down); }

    void prepare(int host_rate, int max_block) {
        // no converter filter modelled: the bridge band-limits at the narrower Nyquist
        bridge_.setup(host_rate, max_block, kRateNum, kRateDen, 0.0, 2);
        bridge_rate_ = host_rate;
        if (analog_) analog_->reset(kFs, 2, 2);
    }
    // The host's latency: the rate bridge, the dry path through the ESPs, and the analog model when on. The dry
    // path (both units bypassed by the host, an impulse on input 1, all 100 programs, r10 probe): 1, 2 or 3
    // machine samples by configuration (13, 19 and 68 programs), the same on both outputs. The host is told the
    // mean, as the DP/4's engine does, so every configuration is within 1.5 machine samples (42 us), most within 0.5.
    static constexpr double kDryPath = 2.5;
    long latency() const {
        return std::lround(bridge_.latency_exact() + kDryPath * bridge_rate_ / kFs) +
               (analog_ ? std::lround(analog_->latency() * bridge_rate_ / kFs) : 0);
    }
    void set_target(const Target& t) { mailbox_.post(t); }
    // The analog stages (ensoniq/analog.hpp); null = the converters alone. Control thread, before prepare().
    void set_analog(ensoniq::AnalogStage* a) { analog_ = a; }
    // The input 1, input 2 and outputs pots: linear gains before each input converter and after the
    // output ones.
    void set_levels(float in1, float in2, float out) {
        gain_in_[0].store(in1, std::memory_order_relaxed);
        gain_in_[1].store(in2, std::memory_order_relaxed);
        gain_out_.store(out, std::memory_order_relaxed);
    }

    // Not concurrent with process(): runs the driver on this thread (silent input, output dropped)
    // until it is idle, at most `max_seconds` of machine time.
    void run_until_idle(double max_seconds = 30.0) {
        if (!m_) return;
        take_target();
        const long n = long(max_seconds * kFs);
        for (long i = 0; i < n; i++) {
            step(0, 0);
            if (m_->cpu.stopped || (m_->frames % kTick == 0 && idle())) break;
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
            if (seq_.load(std::memory_order_relaxed) == s0) return p;
        }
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
        const float g1 = gain_in_[0].load(std::memory_order_relaxed), g2 = gain_in_[1].load(std::memory_order_relaxed);
        const float go = gain_out_.load(std::memory_order_relaxed);
        const float* ins[2] = {in[0], in[1] ? in[1] : in[0]};
        int pk[2] = {0, 0};
        bridge_.process(ins, out_l, out_r, n, [this, g1, g2, go, &pk](const float* const* x, float* l, float* r, int count) {
            for (int i = 0; i < count; i++) {
                const float s[2] = {x[0][i] * g1, x[1][i] * g2};
                int16_t c[2], o[2] = {0, 0};
                if (analog_) analog_->adc(s, c);
                else c[0] = ensoniq::adc_plain(s[0]), c[1] = ensoniq::adc_plain(s[1]);
                for (int k = 0; k < 2; k++) pk[k] = std::max(pk[k], std::abs(int(c[k])));
                step(c[0], c[1], &o[0], &o[1]);
                if (analog_) {
                    float y[2];
                    analog_->dac(o, y);
                    l[i] = y[0] * go, r[i] = y[1] * go;
                } else {
                    l[i] = ensoniq::dac_plain(o[0]) * go, r[i] = ensoniq::dac_plain(o[1]) * go;
                }
            }
        });
        for (int k = 0; k < 2; k++) {
            int cur = in_peak_[k].load(std::memory_order_relaxed);
            while (pk[k] > cur && !in_peak_[k].compare_exchange_weak(cur, pk[k], std::memory_order_relaxed)) {}
        }
        in_blocks_.fetch_add(1, std::memory_order_release);
        publish();
    }
    // Control thread (one caller): input k's (0, 1) largest converter output since the last call, as a
    // fraction of its full scale (32767): the signal and peak LEDs. With no audio since the last call the
    // machine has not run, and the last answer stands (as its display does), however often it is asked.
    float take_input_peak(int k) const {
        if (k < 0 || k > 1) return 0.0f;
        const uint32_t blocks = in_blocks_.load(std::memory_order_acquire);
        if (blocks != peak_blocks_[k])
            peak_blocks_[k] = blocks, last_peak_[k] = float(in_peak_[k].exchange(0, std::memory_order_relaxed)) / 32767.0f;
        return last_peak_[k];
    }

private:
    std::vector<std::string> names(const std::string& bat, bool two_unit, int count) const {
        std::vector<std::string> out;
        for (int n = 0; n < count; n++) out.push_back(name_of(record(bat, two_unit, n)));
        return out;
    }
    // a record's 16-character name (bytes 1-16), trailing spaces dropped
    static std::string name_of(const uint8_t* r) {
        std::string s;
        for (int i = 1; r && i <= 16; i++) s += r[i] >= 0x20 && r[i] < 0x7F ? char(r[i]) : '?';
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    }

    enum class Job { None, Load, Edit, Mode, Bypass };
public:
    enum LoadKind { LoadProgram, LoadConfig, LoadUnitA, LoadUnitB };
    static constexpr int kSelect1U = 52, kColdConfig = 50;   // "Select 1U Preset"; "1 Src: Mono In", a cold start's
private:
    static constexpr uint64_t kTick = 64;                   // driver and panel-key polling, in frames (1.8 ms)
    static constexpr uint64_t kSettle = frames_ms(300);     // no ESP writes for this long: a load is over
    static constexpr uint64_t kMaxRamp = frames_ms(1500);   // or this long after the HALT release
    static constexpr uint64_t kGiveUp = frames_ms(4000);    // no load this long after the program change
    static constexpr uint64_t kHold = frames_ms(50);        // a panel key's least hold
    static constexpr uint64_t kQuiet = frames_ms(800);      // keys quiet this long: adopt, and the driver may run
    static constexpr uint64_t kKnobPulse = frames_ms(5);
    static constexpr uint64_t kBatteryEvery = frames_ms(500);
    static constexpr uint64_t kReadEvery = frames_ms(50);   // the units' RAM, between jobs
    static constexpr uint64_t kStepMin = frames_ms(25);     // a driver key or message: the least wait before reading
    static constexpr uint64_t kLinkQuiet = frames_ms(12);   // the panel link quiet this long: the page is drawn
    static constexpr uint64_t kNoAnswer = frames_ms(250);   // a key the OS sends the panel nothing for: drawn anyway
    static constexpr uint64_t kStepMax = frames_ms(800);    // a key the OS answers nothing to (a bypass)
    static constexpr uint64_t kEditMax = frames_ms(1500);   // a SysEx change the OS answers nothing to
    static constexpr double kKeyDown = 20.0;                // a driver key's hold, ms
    // raw panel keys the driver presses [M: private project rounds 5-6]
    static constexpr int kKeyConfig = 1, kKeyB = 3, kKeyA = 4, kKeySelect = 13;
    // OS RAM the driver reads [M: private project round 6]
    static constexpr uint16_t kUnitBase[2] = {0x51C6, 0x5204};
    static constexpr int kConfigUnit = 2;   // the SysEx parameter change's unit number for the configuration
    static constexpr uint16_t kSelected = 0x5D76, kEditMode = 0x5F43, kEntry = 0x00BE, kTxCount = 0x00A9;
    static constexpr uint16_t kSysexBusy = 0x00C1, kSysexOn = 0x5B33, kSysexId = 0x5B34;

    // One frame of the machine, and the driver between frames (whichever thread owns it).
    void step(int16_t in_l, int16_t in_r, int16_t* out_l = nullptr, int16_t* out_r = nullptr) {
        int16_t l = 0, r = 0;
        if (!m_->cpu.stopped) m_->frame(in_l, in_r, l, r);
        if (out_l) *out_l = l, *out_r = r;
        if (m_->frames % kTick == 0) tick();
    }
    void take_target() {
        if (mailbox_.take(next_)) have_next_ = true;
    }

    // ---- reading the OS ----
    uint8_t rom(uint32_t a) const { return a >= 0x8000 && a <= 0xFFFF ? m_->u28[a - 0x8000] : 0; }
    uint16_t rom16(uint32_t a) const { return uint16_t(rom(a) << 8 | rom(a + 1)); }
    uint16_t peek16(uint32_t a) const { return uint16_t(m_->peek(uint16_t(a)) << 8 | m_->peek(uint16_t(a + 1))); }
    bool halted() const { return (m_->latch0600 & 0x30) != 0; }
    bool edit_mode() const { return m_->peek(kEditMode) == 1; }
    int selected() const { return m_->peek(kSelected); }   // 0 unit A, 1 unit B, 2 the configuration
    bool bypassed(int u) const { return (m_->peek(kUnitBase[u]) & 0x80) != 0; }
    bool killing(int u) const { return (m_->peek(kUnitBase[u]) & 0x40) != 0; }
    bool sysex_off() const { return m_->peek(kSysexOn) == 0; }
    // the configuration loaded, and whether its units take 1U presets (two sources) or one 2U preset
    // [M: private project round 11: every configuration loaded by program change, $5244 and $5AF7 read]
    int config_now() const { return m_->peek(0x5244); }
    bool two_src() const { return m_->peek(0x5AF7) == 1; }
    // what unit u runs: its number and list (0 1U preset, 1 2U preset, 2 the configuration's own)
    int unit_number(int u) const { return m_->peek(uint16_t(kUnitBase[u] + 0x02)); }
    int unit_list(int u) const { return m_->peek(uint16_t(kUnitBase[u] + 0x03)); }
    bool unit_runs(int u, int n) const { return unit_list(u) == 0 && unit_number(u) == n; }
    // the 2U preset the units run (unit A's struct; B's names the same), or -1
    int program_now() const { return unit_list(0) == 1 ? unit_number(0) : -1; }
    // configuration c runs: loaded, and no 2U preset loaded over its units since
    bool config_runs(int c) const { return config_now() == c && unit_list(0) != 1 && unit_list(1) != 1; }
    // the 1-source configuration a 2U preset goes back to: the last one seen
    void note_config() {
        if (!two_src() && config_now() < kConfigs) one_src_cfg_ = config_now();
    }

    // The values a SysEx parameter change takes for an entry, by its record's type byte: the checks
    // in code bank $17 at $2A54, one per type, against the value's low byte for 8-bit types (signed
    // for 1 and 3) and against both bytes for 6 and $12. Types 5, 9, B, C, those with bit 6 set and
    // those from $16 up are refused whatever the value [V]. False: the OS takes no value for it.
    bool range_of(uint16_t rec, int32_t& lo, int32_t& hi, bool& wide, bool& sign) const {
        const uint8_t t = rom(rec + 1u);
        lo = hi = 0, wide = sign = false;
        if ((t & 0x40) || t >= 0x16) return false;
        switch (t) {
            case 0x00: case 0x02: case 0x07: case 0x0A: case 0x0E: case 0x10: case 0x13: case 0x14:
                hi = rom(rec + 3u);
                break;
            case 0x01: case 0x03:
                lo = int8_t(rom(rec + 2u)), hi = int8_t(rom(rec + 3u)), sign = true;
                break;
            case 0x04: case 0x11: case 0x15:
                hi = rom(rom16(rec + 2u) + 3u);
                break;
            case 0x06:
                hi = rom16(rec + 2u), wide = true;
                break;
            case 0x12: {
                const uint16_t p = rom16(rec + 2u);
                lo = rom16(p + 1u), hi = rom16(p + 3u), wide = true;
                break;
            }
            case 0x08: hi = 1; break;
            case 0x0D: hi = 0x8D; break;
            case 0x0F: hi = 0xCB; break;
            default: return false;
        }
        return hi > lo;
    }

    // Both units' algorithm, entries and values, from the OS's RAM and its EPROM records; a copy of the
    // battery RAM when any of them changed.
    void read_units() {
        UnitShown before[2];
        std::memcpy(before, units_, sizeof units_);
        for (int u = 0; u < 2; u++) {
            UnitShown& U = units_[u];
            const uint16_t base = kUnitBase[u];
            const int alg = m_->peek(uint16_t(base + 0x06));
            const uint16_t list = peek16(base + 0x09u), block = peek16(base + 0x20u);
            const int count = list >= 0x8000 ? m_->peek(uint16_t(base + 0x0B)) : 0;
            U.alg = alg;
            U.number = unit_number(u), U.list = unit_list(u);
            U.bypass = bypassed(u);
            U.kill = killing(u);
            U.edited = (m_->peek(base) & 0x04) != 0;
            auto entry = [&](int e) { return rom16(list + 2u * unsigned(e)); };
            // the eight modulator entries a longer list ends with (types 11 14 2 2 11 14 2 2)
            int used = count;
            static const uint8_t kMod[8] = {0x11, 0x14, 0x02, 0x02, 0x11, 0x14, 0x02, 0x02};
            if (count >= 9) {
                bool mod = true;
                for (int k = 0; k < 8; k++) mod = mod && rom(entry(count - 7 + k) + 1u) == kMod[k];
                if (mod) used = count - 8;
            }
            U.used = std::clamp(used, 0, kSlots);
            for (int s = 0; s < kSlots; s++) {
                Slot& S = U.slot[s];
                if (s >= U.used) {
                    S = Slot{};
                    continue;
                }
                const int e = s + 1;
                const uint16_t rec = entry(e);
                bool wide, sign;
                S.ok = range_of(rec, S.lo, S.hi, wide, sign) ? 2 : 1;
                // GainChange's record (type $49) holds no offset in the value block: its page draws the
                // gain change live (dB, and a bar on the second line), so it has no value here
                S.meter = rom(rec + 1u) == 0x49;
                const uint32_t at = uint32_t(block) + rom16(rec + 4u);
                S.raw = S.meter ? 0 : wide ? int32_t(peek16(at)) : sign ? int32_t(int8_t(m_->peek(uint16_t(at)))) : int32_t(m_->peek(uint16_t(at)));
            }
        }
        if (std::memcmp(before, units_, sizeof units_) != 0 && !booting_) snapshot_battery();
    }
    // ---- the driver ----
    int want_raw(int u, int s) const {
        const Slot& S = units_[u].slot[s];
        const double v = std::clamp(double(next_.value[u][s]), 0.0, 1.0);
        return S.lo + int(std::lround(v * double(S.hi - S.lo)));
    }
    // What the target selects: a configuration (with 1U presets), 1U presets alone (in 52), the program; or
    // nothing, and what runs is held.
    bool one_u() const { return next_.preset[0] >= 0 || next_.preset[1] >= 0; }
    bool want_config() const { return next_.config >= 0; }
    bool want_units() const { return !want_config() && next_.program < 0 && one_u(); }
    bool want_program() const { return !want_config() && !want_units() && next_.program >= 0; }
    // in a configuration whose units take 1U presets, each unit runs its 1U preset or its own
    bool units_match() const {
        for (int u = 0; u < 2; u++)
            if (next_.preset[u] >= 0 ? !unit_runs(u, next_.preset[u]) : unit_list(u) == 0) return false;
        return true;
    }
    int need_config() const {   // the configuration to load first, or -1
        if (!have_next_) return -1;
        int want = -1;
        if (want_config()) want = !config_runs(next_.config) ? next_.config : -1;
        else if (want_units()) want = !two_src() ? kSelect1U : -1;
        else if (want_program()) want = two_src() && program_now() != next_.program ? one_src_cfg_ : -1;
        // a unit whose 1U preset goes (-1 beside the other's, or both) gets the configuration's own back: the
        // configuration again, then the other unit's preset
        if (want < 0 && (want_config() || want_units()) && two_src())
            for (int u = 0; u < 2; u++)
                if (next_.preset[u] < 0 && unit_list(u) == 0) want = config_now();
        return want != config_failed_ ? want : -1;
    }
    bool need_load() const {
        return have_next_ && want_program() && !two_src() && program_now() != next_.program && next_.program != failed_;
    }
    int need_unit() const {   // the unit whose 1U preset is to load, or -1
        if (!have_next_ || !(want_config() || want_units()) || !two_src()) return -1;
        if (want_config() && !config_runs(next_.config)) return -1;
        for (int u = 0; u < 2; u++)
            if (next_.preset[u] >= 0 && !unit_runs(u, next_.preset[u]) && unit_failed_[u] != next_.preset[u]) return u;
        return -1;
    }
    // The unit runs what the target selects (or holds what it has): its parameters, bypass and mode may go.
    bool settled() const {
        if (!have_next_) return false;
        if (want_config()) return config_runs(next_.config) && (!two_src() || units_match());
        if (want_units()) return two_src() && units_match();
        if (want_program()) return program_now() == next_.program;
        return true;
    }
    bool need_offer() const { return have_next_ && next_.adopt != offered_for_ && settled(); }
    // One 2U algorithm on both units: unit B has no entries of its own, and either unit's key bypasses
    // the pair (both bypass LEDs light), so B's bypass is A's.
    bool joined() const { return units_[0].used > 0 && units_[1].used == 0; }
    int need_bypass() const {   // the unit whose bypass is to change, or -1
        if (!settled()) return -1;
        for (int u = 0; u < 2; u++)
            if (!(u == 1 && joined()) && next_.bypass[u] >= 0 && bypassed(u) != (next_.bypass[u] > 0) && bypass_refused_[u] != next_.bypass[u]) return u;
        return -1;
    }
    int need_mode() const {   // the unit whose bypass mode is to change, or -1
        if (!settled() || sysex_off()) return -1;
        for (int u = 0; u < 2; u++)
            if (next_.kill[u] >= 0 && killing(u) != (next_.kill[u] > 0) && mode_refused_[u] != next_.kill[u]) return u;
        return -1;
    }
    int need_edit() const {   // unit * 100 + slot of a value to set, or -1
        if (!settled() || sysex_off()) return -1;
        for (int u = 0; u < 2; u++)
            for (int s = 0; s < units_[u].used; s++) {
                if (!next_.set[u][s] || units_[u].slot[s].ok < 2) continue;
                const int w = want_raw(u, s);
                if (w != units_[u].slot[s].raw && !(refused_ == u * 100 + s && refused_value_ == w)) return u * 100 + s;
            }
        return -1;
    }
    bool idle() const {
        if (job_ != Job::None) return false;
        return need_config() < 0 && !need_load() && need_unit() < 0 && !need_offer() && need_mode() < 0 && need_bypass() < 0 &&
               need_edit() < 0;
    }

    void tick() {
        const uint64_t now = m_->frames;
        if (knob_off_ && now >= knob_off_) m_->p2_pins = 0xFF, knob_off_ = 0;
        if (m_->panel.bytes_in != link_bytes_) link_bytes_ = m_->panel.bytes_in, link_at_ = now;
        if (now - bat_at_ >= kBatteryEvery) snapshot_battery();
        if (booting_) return;
        const bool keyed = keyq_.poll(now, kHold, [this, now](int id, bool down) {
            if (id == kKnobDown || id == kKnobUp) {
                if (down) {   // one detent: an edge on P20 (input capture) with the direction on P21
                    m_->p2_pins = id == kKnobUp ? 0xFF : 0xFD;
                    m_->cpu.input_capture();
                    knob_off_ = now + kKnobPulse;
                }
            } else if (id >= 1 && id <= 15) {
                m_->key(uint8_t(id), down);
            }
        });
        if (keyed) {   // the player has the panel: forget the target, set nothing over them
            keys_used_ = true;
            have_next_ = false;
            job_ = Job::None;
            failed_ = config_failed_ = unit_failed_[0] = unit_failed_[1] = failed_kind_ = failed_number_ = -1;
        }
        const bool quiet = !keyq_.any_held() && now - keyq_.last_at() >= kQuiet;
        if (keys_used_ && quiet && !halted() && now - last_write_ >= kSettle) adopt_panel();
        if (quiet || keyq_.events() == 0) drive(now);
        if (job_ == Job::None && now - read_at_ >= kReadEvery) read_units(), read_at_ = now;
    }

    void drive(uint64_t now) {
        switch (job_) {
        case Job::None:
            pick(now);
            break;
        case Job::Load:
            if (!released_) {
                if (halt_seen_ && !halted()) {
                    released_ = true;
                    released_at_ = now;
                } else if (now - sent_at_ >= kGiveUp) {
                    // a program change for what is loaded already may load nothing: done if the OS shows it
                    if (shows_loading()) finish_load();
                    else fail_load();
                }
            } else if (halted()) {
                released_ = false;   // a second load (a 2U pair loads its units in turn)
            } else if (now - last_write_ >= kSettle || now - released_at_ >= kMaxRamp) {
                finish_load();
            }
            break;
        case Job::Edit: {
            // the OS draws the entry's page with the old value first, then sets the new one (100-200 ms
            // later) and draws that: done once the value is in RAM and the page drawn after it
            const int u = edit_ / 100, s = edit_ % 100;
            read_units();
            if (!edit_seen_ && units_[u].slot[s].raw == edit_value_) edit_seen_ = now;
            const bool shown = edit_seen_ && now - edit_seen_ >= kStepMin && m_->peek(kSysexBusy) == 0 && selected() == u &&
                               edit_mode() && m_->peek(kEntry) == s + 1 && page_drawn(now);
            if (shown) {
                job_ = Job::None;
                snapshot_battery();
            } else if (now - step_at_ >= kEditMax) {
                refused_ = edit_, refused_value_ = edit_value_;
                job_ = Job::None;
            }
            break;
        }
        case Job::Mode: {
            // the OS draws the configuration's page, then sets the bit and draws it again; then the
            // driver takes the panel back to where it was: SELECT, and the unit (or configuration)
            // selected before
            const int u = mode_unit_;
            if (!mode_seen_) {
                if (killing(u) == mode_value_) mode_seen_ = now;
                else if (now - step_at_ >= kEditMax) mode_refused_[u] = mode_value_ ? 1 : 0, job_ = Job::None;
                break;
            }
            if (now - mode_seen_ < kStepMin || m_->peek(kSysexBusy) != 0 || !page_drawn(now)) {
                if (now - step_at_ >= kEditMax + kStepMax) job_ = Job::None;
                break;
            }
            units_[u].kill = killing(u);
            if (++mode_presses_ > 4) job_ = Job::None;
            else if (edit_mode()) press(kKeySelect, now);
            else if (selected() != mode_before_) press(mode_before_ == 2 ? kKeyConfig : mode_before_ ? kKeyB : kKeyA, now);
            else job_ = Job::None;
            if (job_ == Job::None) snapshot_battery();
            break;
        }
        case Job::Bypass: {
            if (!page_drawn(now)) {
                if (now - step_at_ >= kStepMax) bypass_refused_[bypass_unit_] = next_.bypass[bypass_unit_], job_ = Job::None;
                break;
            }
            const int u = bypass_unit_;
            if (!have_next_ || next_.bypass[u] < 0 || bypassed(u) == (next_.bypass[u] > 0)) {
                units_[u].bypass = bypassed(u);
                job_ = Job::None;
                snapshot_battery();
            } else if (++bypass_presses_ > 4) {
                bypass_refused_[u] = next_.bypass[u];
                job_ = Job::None;
            } else if (edit_mode()) {
                press(kKeySelect, now);   // out of the edit pages first, where the unit keys switch the page
            } else {
                press(u ? kKeyB : kKeyA, now);   // selects the unit, or toggles its bypass once selected
            }
            break;
        }
        }
    }

    // A driver key: down now, up kKeyDown later.
    void press(int code, uint64_t now) {
        m_->key(uint8_t(code), true);
        m_->key(uint8_t(code), false, kKeyDown);
        step_at_ = now;
        awaiting_ = true;
    }
    // The OS has drawn what the last key or message asked for: the keys are delivered, it has sent the
    // panel something since (a busy OS, ramping a unit's mix, can take longer than kStepMin to take a
    // key: without this a second key would go before the first was handled), its panel queue is empty
    // and the link has been quiet for kLinkQuiet.
    bool page_drawn(uint64_t now) const {
        if (now - step_at_ < kStepMin || !m_->keys.empty() || !m_->cpu.sci_rxq.empty() || m_->peek(kTxCount) != 0 ||
            now - link_at_ < kLinkQuiet)
            return false;
        return !awaiting_ || link_at_ > step_at_ || now - step_at_ >= kNoAnswer;
    }

    // A load: CC 32 (the bank) and a program change on the kind's channel (1 a program or unit A's 1U preset,
    // 2 unit B's, 3 a configuration).
    void start_load(LoadKind kind, int n, uint64_t now) {
        load_kind_ = kind, loading_ = n;
        const int ch = kind == LoadConfig ? 2 : kind == LoadUnitB ? 1 : 0;
        const uint8_t msg[5] = {uint8_t(0xB0 | ch), 0x20, uint8_t(n >= 100 ? 1 : 0), uint8_t(0xC0 | ch), uint8_t(n % 100)};
        m_->midi_in(msg, 5);
        halt_seen_ = released_ = false;
        sent_at_ = now;
        job_ = Job::Load;
    }
    // The OS shows what is loading: the digits' list and number for a program or configuration ($5244 too),
    // the unit's struct for a 1U preset.
    bool shows_loading() const {
        switch (load_kind_) {
        case LoadProgram: return program_now() == loading_;
        case LoadConfig: return m_->peek(0x5B25) == 2 && config_now() == loading_;
        default: return unit_runs(load_kind_ == LoadUnitB ? 1 : 0, loading_);
        }
    }
    void fail_load() {
        job_ = Job::None;
        failed_kind_ = load_kind_, failed_number_ = loading_;
        if (load_kind_ == LoadProgram) failed_ = loading_;
        else if (load_kind_ == LoadConfig) config_failed_ = loading_;
        else unit_failed_[load_kind_ == LoadUnitB ? 1 : 0] = loading_;
    }

    void pick(uint64_t now) {
        if (const int c = need_config(); c >= 0) {
            start_load(LoadConfig, c, now);
            return;
        }
        if (need_load()) {
            start_load(LoadProgram, std::clamp(next_.program, 0, 199), now);
            return;
        }
        if (const int u = need_unit(); u >= 0) {
            start_load(u ? LoadUnitB : LoadUnitA, next_.preset[u], now);
            return;
        }
        if (need_offer()) {   // the host's program was loaded already: offer its values now
            offer(false);
            return;
        }
        if (const int u = need_mode(); u >= 0) {   // before the bypass: a unit bypassed at once goes the new way
            mode_unit_ = u;
            mode_value_ = next_.kill[u] > 0;
            mode_seen_ = 0;
            mode_presses_ = 0;
            mode_before_ = std::clamp(selected(), 0, 2);
            send_parameter(kConfigUnit, 4 + u, mode_value_ ? 1 : 0);
            step_at_ = now;
            awaiting_ = true;
            job_ = Job::Mode;
            return;
        }
        if (const int u = need_bypass(); u >= 0) {
            bypass_unit_ = u;
            bypass_presses_ = 0;
            job_ = Job::Bypass;
            step_at_ = now - kStepMin;   // nothing pressed yet: the job's first step decides
            awaiting_ = false;
            return;
        }
        if (const int e = need_edit(); e >= 0) {
            const int u = e / 100, s = e % 100;
            edit_ = e;
            edit_value_ = want_raw(u, s);
            send_parameter(u, s + 1, edit_value_);
            step_at_ = now;
            awaiting_ = true;
            edit_seen_ = 0;
            job_ = Job::Edit;
            return;
        }
    }

    // The OS's SysEx parameter change: command 1, unit, entry, value (16 bits, high byte first) in a
    // 19-byte data block sent as nibble pairs.
    void send_parameter(int u, int entry, int value) {
        const uint8_t data[19] = {1, uint8_t(u), uint8_t(entry), uint8_t((value >> 8) & 0xFF), uint8_t(value & 0xFF)};
        uint8_t msg[6 + 38 + 1] = {0xF0, 0x0F, 0x40, 0x02, uint8_t(m_->peek(kSysexId) & 0x7F), 0x01};
        for (int i = 0; i < 19; i++) msg[6 + 2 * i] = uint8_t(data[i] >> 4), msg[7 + 2 * i] = uint8_t(data[i] & 0x0F);
        msg[44] = 0xF7;
        m_->midi_in(msg, int(sizeof msg));
    }

    void finish_load() {
        failed_ = config_failed_ = unit_failed_[0] = unit_failed_[1] = refused_ = failed_kind_ = failed_number_ = -1;
        bypass_refused_[0] = bypass_refused_[1] = mode_refused_[0] = mode_refused_[1] = -1;
        job_ = Job::None;
        note_config();
        take_name();
        read_units();
        snapshot_battery();
        if (need_offer()) offer(false);
    }
    // Offer what the OS holds to the host: after the panel was used (the selection: the 2U preset, or the
    // configuration and each unit's 1U preset; the parameters, the bypass), or once the host's own selection
    // is loaded (the parameters).
    void offer(bool from_panel) {
        if (!from_panel) offered_for_ = next_.adopt;
        adopt_panel_ = from_panel;
        adopt_serial_++;
    }

    // The preset screen: the name on line 1, "A:<effect> <routing> B:<effect>" on line 2. With the
    // configuration selected the same screen shows the configuration's name.
    bool preset_screen() const {
        const char* l = m_->panel.lcd;
        return l[16] == 'A' && l[17] == ':' && l[24] == 'B' && l[25] == ':';
    }
    // The name on line 1 of a preset's screen. With `config`, a configuration's (chosen on the panel): its
    // own view, the configuration selected, line 2 the units ("A:dry ~ B:dry") or one 2U algorithm on
    // both ("AB:3.6 Sec Delay").
    void take_name(bool config = false) {
        const char* l = m_->panel.lcd;
        const bool joined_line = l[16] == 'A' && l[17] == 'B' && l[18] == ':';
        if (config ? !(preset_screen() || joined_line) : !preset_screen() || selected() == 2) return;
        int n = 16;
        while (n > 0 && m_->panel.lcd[n - 1] == ' ') n--;
        std::memcpy(name_, m_->panel.lcd, size_t(n));
        name_[n] = 0;
    }
    void adopt_panel() {
        keys_used_ = false;
        take_name(m_->peek(0x5B25) != 1);   // a configuration's too
        note_config();
        // the 2U preset the units run; else the configuration, with each unit's 1U preset when its units take
        // them (-1: the configuration's own unit)
        adopt_program_ = program_now();
        adopt_config_ = adopt_program_ < 0 ? config_now() : -1;
        for (int u = 0; u < 2; u++) adopt_preset_[u] = adopt_program_ < 0 && two_src() && unit_list(u) == 0 ? unit_number(u) : -1;
        read_units();
        snapshot_battery();
        offer(true);
    }

    void snapshot_battery() {
        bat_at_ = m_->frames;
        uint32_t s = bseq_.load(std::memory_order_relaxed);
        bseq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(bat_, m_->ram, size_t(kBattery));
        bseq_.store(s + 2, std::memory_order_release);
    }

    void publish() {
        Shown& p = shown_;
        p.valid = true;
        p.stopped = m_->cpu.stopped;
        p.busy = !idle();
        p.loading = job_ == Job::Load || need_config() >= 0 || need_load() || need_unit() >= 0;
        p.load_kind = job_ == Job::Load ? load_kind_ : -1;
        p.loading_number = job_ == Job::Load ? loading_ : -1;
        p.setting = !p.loading && (job_ == Job::Edit || job_ == Job::Mode || job_ == Job::Bypass || need_edit() >= 0 ||
                                   need_mode() >= 0 || need_bypass() >= 0);
        p.sysex_off = sysex_off();
        p.gave_up = failed_number_ >= 0;
        p.failed = failed_number_;
        p.failed_kind = failed_kind_;
        p.config = config_now();
        p.two_src = two_src();
        // GainChange: GPR $BF of each unit's ESP (unit struct +$26 holds the chip's base, $0800 or $0A00), read
        // as the OS reads it for the meter ($C84A, through $C30B): the top 16 bits
        for (int u = 0; u < 2; u++) {
            const int chip = (peek16(kUnitBase[u] + 0x26u) >> 9) & 1;
            p.meter[u] = uint16_t((uint32_t(m_->esp[chip].gpr_raw(0xBF)) >> 8) & 0xFFFF);
        }
        p.refused = refused_;
        std::memcpy(p.lcd, m_->panel.lcd, 32);
        p.led_on = m_->panel.led_on;
        p.led_blink = m_->panel.led_blink;
        p.number = m_->peek(0x5B20);
        p.list = m_->peek(0x5B25);
        p.loaded = program_now();
        std::memcpy(p.name, name_, sizeof name_);
        std::memcpy(p.unit, units_, sizeof units_);
        p.adopt_panel = adopt_panel_;
        p.adopt_program = adopt_panel_ ? adopt_program_ : -1;
        p.adopt_config = adopt_panel_ ? adopt_config_ : -1;
        for (int u = 0; u < 2; u++) p.adopt_preset[u] = adopt_panel_ ? adopt_preset_[u] : -2;
        p.adopt_serial = adopt_serial_;
        uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(&pub_, &p, sizeof p);
        seq_.store(s + 2, std::memory_order_release);
    }

    std::unique_ptr<Machine> m_;
    ensoniq::AnalogStage* analog_ = nullptr;
    int bridge_rate_ = 48000;
    std::atomic<float> gain_in_[2] = {1.0f, 1.0f}, gain_out_{1.0f};
    mutable std::atomic<int> in_peak_[2] = {};   // the input converters' largest |code| since take_input_peak
    std::atomic<uint32_t> in_blocks_{0};          // process() calls, so take_input_peak knows whether audio ran
    mutable uint32_t peak_blocks_[2] = {0, 0};    // take_input_peak's (control thread)
    mutable float last_peak_[2] = {0.0f, 0.0f};
    // the machine's thread
    Job job_ = Job::None;
    Target next_;
    bool booting_ = false, have_next_ = false, halt_seen_ = false, released_ = false, keys_used_ = false;
    bool restored_ = false;
    int failed_ = -1, loading_ = -1;
    LoadKind load_kind_ = LoadProgram;
    int config_failed_ = -1, unit_failed_[2] = {-1, -1}, failed_kind_ = -1, failed_number_ = -1;
    int one_src_cfg_ = kColdConfig;
    int adopt_preset_[2] = {-1, -1};
    int adopt_config_ = -1;
    int edit_ = -1, edit_value_ = 0, refused_ = -1, refused_value_ = 0;
    int bypass_unit_ = 0, bypass_presses_ = 0, bypass_refused_[2] = {-1, -1};
    int mode_unit_ = 0, mode_presses_ = 0, mode_before_ = 0, mode_refused_[2] = {-1, -1};
    bool mode_value_ = false, awaiting_ = false;
    bool adopt_panel_ = false;
    int adopt_program_ = -1;
    uint32_t adopt_serial_ = 0, offered_for_ = 0;
    uint64_t last_write_ = 0, sent_at_ = 0, released_at_ = 0, knob_off_ = 0, bat_at_ = 0, step_at_ = 0;
    uint64_t link_bytes_ = 0, link_at_ = 0, read_at_ = 0, edit_seen_ = 0, mode_seen_ = 0;
    char name_[17] = {};
    UnitShown units_[2];
    Shown shown_;
    // hand-offs
    kit::Mailbox<Target> mailbox_;
    kit::PanelKeyQueue<64> keyq_;
    kit::RateBridgeT<32> bridge_;
    uint8_t bat_[kBattery] = {};
    std::atomic<uint32_t> bseq_{0};
    std::atomic<uint32_t> seq_{0};
    Shown pub_;
};

}  // namespace dp2
