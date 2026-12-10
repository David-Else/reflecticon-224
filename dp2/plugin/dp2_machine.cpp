#include "dp2_machine.hpp"
#include "dp2_panel.hpp"
#include "../core/catalog.h"
#include "../core/engine.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace dp2plug {
namespace {

constexpr int kSlots = dp2::kSlots, kFirstSlots = 23;
static_assert(kSlots == kFirstSlots + 1, "entry 24 has its own parameters, after the rest");
// The host's parameters. Their ids and order are permanent: anything new goes at the end.
enum P {
    Program,
    BypassA,
    BypassB,
    SlotA,                       // unit A's list entries 1-23
    SlotB = SlotA + kFirstSlots, // unit B's
    Input1 = SlotB + kFirstSlots,   // the front panel's input 1 and input 2 pots, then its outputs pot
    Input2,
    Output,
    ModeA,                       // per unit, what its bypass does: b (dry) or k (silence)
    ModeB,
    SlotA24,                     // unit A's and B's entry 24 (only FuzzBox has one: Gate Release Time)
    SlotB24,
    PresetA,                     // per unit, a 1U preset 0-199, or -1 (the configuration's own unit)
    PresetB,
    Config,                      // the configuration 0-199, or -1 (the program, a 2U preset, runs)
    NumParams
};
// The 2U presets that hold what they are given for good (tail_seconds(); core/SOURCE.md, "Endless tails").
constexpr int kEndless[] = {56, 90};

constexpr int slot_param(int u, int s) { return s < kFirstSlots ? (u ? SlotB : SlotA) + s : u ? SlotB24 : SlotA24; }
constexpr int bypass_param(int u) { return u ? BypassB : BypassA; }
constexpr int mode_param(int u) { return u ? ModeB : ModeA; }
constexpr int preset_param(int u) { return u ? PresetB : PresetA; }

// The front panel's INPUT and OUTPUT pots, taken as on the DP/4+ keypad-display board 401024101 Rev D,
// sheet 3 (the DP/2 has no schematic; assumed the same), computed as dp4_machine.cpp does: a 50k pot in an
// inverting stage, the wiper splitting it into Ra, in series with the stage's input resistor, and Rb, in its
// feedback with 1M across. Full up (Ra 0, Rb 50k):
//   input   (50k || 1M) / 2.80k                                   = 17.0  (+24.6 dB)
//   output  1.27k / 2.80k divider (0.688 from 0.874k), then 11.8k:
//           0.688 * (50k || 1M) / (0.874k + 11.8k)                = 2.58  (+8.2 dB)
// The parameters are that gain in dB (0 dB = unity); fully down (Rb 0) silences the stage.
double par(double a, double b) { return a * b / (a + b); }
const float kInMax = float(20.0 * std::log10(par(50e3, 1e6) / 2.80e3));
const float kOutMax = float(20.0 * std::log10(2.80 / (1.27 + 2.80) * par(50e3, 1e6) / (par(1.27e3, 2.80e3) + 11.8e3)));
constexpr float kInMin = -60.0f, kOutMin = -60.0f;
float pot_gain(float db, float lo) { return db <= lo + 1e-3f ? 0.0f : std::pow(10.0f, db / 20.0f); }

std::string trim(const char* s, size_t n) {
    std::string t(s, n);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}

class Dp2Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        if (!engine_.boot(roms.bytes(0), roms.bytes(1), state)) {
            *err = "the OS did not start (not the DP/2 1.02 ROMs?)";
            return false;
        }
        host_.assign(NumParams, 0.0f);
        offered_.assign(NumParams, std::nanf(""));
        // the catalog: every algorithm's entries, drawn by the OS's own page code (about 40 ms)
        u28_ = roms.bytes(0), u27_ = roms.bytes(1);
        reader_ = std::make_unique<dp2::PageReader>(u28_.data(), u27_.data());
        const std::string bat = engine_.battery();
        catalog_.build(*reader_, reinterpret_cast<const uint8_t*>(bat.data()));
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }
    bool live_readouts() const override { return true; }
    // Some ROM programs hold what they are given for good (kEndless): 56 (30th St. Station) settles into a
    // steady -65 dBFS cycle 35 dB under a burst, 90 (Blazing Phaser) feeds back at a loop gain of 1 or more
    // and keeps sounding near -27 dBFS (both measured to 115 s); bank 2's are in core/SOURCE.md. An edited
    // program can ring longer than any fixed figure (Versatile Hall's decay goes to 250 s), so it reports no
    // end either. Every other program reports Info::tail_seconds (see "Tails" in shared/README.md). How the
    // list was made (all 200 programs at 40 s, then 115 s on those that rang to the end) and the gap it
    // leaves: core/SOURCE.md, "Endless tails". The 200 1U presets and the configurations' own units were not
    // measured: they report the fixed figure (endless only where a program is known to hold).
    double tail_seconds() const override {
        const dp2::Shown p = engine_.panel();
        const bool edited = p.valid && (p.unit[0].edited || p.unit[1].edited);
        const bool endless = std::find(std::begin(kEndless), std::end(kEndless), target_.program) != std::end(kEndless);
        return edited || endless ? std::numeric_limits<double>::infinity() : -1.0;
    }

    // The selection is the host's: the program (a 2U preset) on both units, or a configuration with its own
    // units, in which (the 2-source ones) each unit may run a 1U preset instead. Choosing one kind sets the other to -1
    // (offered back to the host once loaded): a program, the Configuration; a configuration, the Program and
    // the 1U presets; a 1U preset, the Program (and, in a configuration whose units take none, 52 is chosen,
    // as the User's Guide selects 1-Unit Presets). -1 chosen on the Program loads the configuration it runs
    // in, with its own units; -1 on the Configuration goes back to the program last chosen. A session opens
    // on what ran (the battery RAM brings it back). A unit's parameters, bypass and bypass mode go to the OS
    // once the host has moved them. What the host has not moved is the OS's: after each load, and when a
    // session opens (the battery RAM holds its edits), the OS's own values are offered back to the host
    // (panel()), as are the panel's selection and values after it was used.
    void set_params(const std::vector<float>& v) override {
        offer_.host_set(v);
        // The pots are the analog stage's, not the OS's: a move of them alone posts nothing to the OS (after a
        // configuration chosen on the panel a new target would load the host's program over it).
        engine_.set_levels(pot_gain(v[Input1], kInMin), pot_gain(v[Input2], kInMin), pot_gain(v[Output], kOutMin));
        bool pots_only = !first_ && v.size() == host_.size();
        for (int i = 0; i < NumParams && pots_only; i++)
            pots_only = i == Input1 || i == Input2 || i == Output || std::abs(v[size_t(i)] - host_[size_t(i)]) <= 1e-6f;
        if (pots_only) {
            host_[Input1] = v[Input1], host_[Input2] = v[Input2], host_[Output] = v[Output];
            return;
        }
        // The host adopts an offer without sending it back (adopt_through_params() is false); kit::Host
        // says what it then holds (adopted(), which closes the offer). For a host that adopts without
        // saying so, the first values to show it (an offered value arriving where the host held another)
        // stand for the whole offer: from then on the host holds the offered values, and a move back to
        // what it held before (a menu's other name) is a move.
        if (offer_open_) {
            bool seen = false;
            for (int i = 0; i < NumParams && !seen; i++) {
                const float o = offered_[size_t(i)];
                seen = !std::isnan(o) && std::abs(o - host_[size_t(i)]) > 1e-6f && std::abs(v[size_t(i)] - o) <= 1e-6f;
            }
            if (seen) {
                offer_open_ = false;
                for (int i = 0; i < NumParams; i++)
                    if (!std::isnan(offered_[size_t(i)])) host_[size_t(i)] = offered_[size_t(i)];
            }
        }
        auto moved = [&](int i) {
            return std::abs(v[size_t(i)] - host_[size_t(i)]) > 1e-6f &&
                   !(std::abs(v[size_t(i)] - offered_[size_t(i)]) <= 1e-6f);   // NaN: not offered
        };
        auto value = [&](int i, int lo, int hi) { return std::clamp(int(std::lround(v[size_t(i)])), lo, hi); };
        const int prog = value(Program, -1, 199), cfg = value(Config, -1, dp2::Engine::kConfigs - 1);
        const int16_t pre[2] = {int16_t(value(PresetA, -1, 199)), int16_t(value(PresetB, -1, 199))};
        const std::string bat = engine_.battery();
        const int16_t none[2] = {-1, -1};
        dp2::Target t = target_;
        auto program = [&](int n) { t.program = n, t.config = -1, t.preset[0] = t.preset[1] = -1; };
        auto config = [&](int c, const int16_t* p) {   // its units' 1U presets only where it takes them
            const bool units = engine_.config_two_src(bat, c);
            t.config = c, t.program = -1, t.preset[0] = units ? p[0] : -1, t.preset[1] = units ? p[1] : -1;
        };
        const dp2::Shown now = engine_.panel();
        bool fresh_selection = first_;
        if (first_) {
            // a session opens on what ran, as the host's values name it; else the Configuration, the 1U presets
            // (in 52), the program, in that order; nothing named: what runs (the cold start's configuration 50)
            const bool restored = engine_.restored() && now.valid;
            if (restored && now.loaded >= 0 && prog == now.loaded) program(prog);
            else if (restored && now.loaded < 0 && cfg == now.config) config(cfg, pre);
            else if (cfg >= 0) config(cfg, pre);
            else if (pre[0] >= 0 || pre[1] >= 0) config(dp2::Engine::kSelect1U, pre);
            else if (prog >= 0) program(prog);
            else if (now.valid && now.loaded >= 0) program(now.loaded);
            else config(now.valid ? std::clamp(now.config, 0, dp2::Engine::kConfigs - 1) : dp2::Engine::kColdConfig, none);
        } else {
            // what the host moved (a value it held still, while the offer of -1 is on its way, is no move)
            const bool mc = moved(Config) && cfg != t.config, mp = moved(Program) && prog != t.program;
            const bool mu[2] = {moved(PresetA) && pre[0] != t.preset[0], moved(PresetB) && pre[1] != t.preset[1]};
            if (mc && cfg >= 0) config(cfg, mu[0] || mu[1] ? pre : none);
            else if (mc) program(mp && prog >= 0 ? prog : last_program_);   // "the program's": back to it
            else if (mu[0] || mu[1]) {
                const int16_t p[2] = {mu[0] ? pre[0] : t.preset[0], mu[1] ? pre[1] : t.preset[1]};
                config(t.config >= 0 && engine_.config_two_src(bat, t.config) ? t.config : dp2::Engine::kSelect1U, p);
            } else if (mp && prog >= 0) program(prog);
            else if (mp)   // "the configuration's": the one the program runs in, with its own units
                config(now.valid ? std::clamp(now.config, 0, dp2::Engine::kConfigs - 1) : dp2::Engine::kColdConfig, none);
            fresh_selection = mc || mp || mu[0] || mu[1];
        }
        for (int u = 0; u < 2; u++) {
            // a new selection for this unit brings its own values
            const bool fresh = !first_ && (t.program != target_.program || t.config != target_.config || t.preset[u] != target_.preset[u]);
            for (int s = 0; s < kSlots; s++) {
                const int i = slot_param(u, s);
                if (fresh) target_.set[u][s] = 0;
                else if (!first_ && moved(i)) target_.set[u][s] = 1;
                target_.value[u][s] = v[size_t(i)];
            }
            if (!first_ && moved(bypass_param(u))) bypass_set_[u] = true;   // the bypass outlasts a load
            target_.bypass[u] = int8_t(bypass_set_[u] ? (v[size_t(bypass_param(u))] > 0.5f ? 1 : 0) : -1);
            if (!first_ && moved(mode_param(u))) mode_set_[u] = true;       // so does the mode (the configuration's)
            target_.kill[u] = int8_t(mode_set_[u] ? (v[size_t(mode_param(u))] > 0.5f ? 1 : 0) : -1);
        }
        if (fresh_selection) {
            target_.adopt++;   // offer the OS's values once it is loaded
            want_load_ = true;
        }
        target_.program = t.program, target_.config = t.config;
        target_.preset[0] = t.preset[0], target_.preset[1] = t.preset[1];
        if (t.program >= 0) last_program_ = t.program;
        first_ = false;
        host_ = v;
        engine_.set_target(target_);
        // before audio starts, load it here so the first block hears it (a session load, an offline
        // render); once audio runs, the audio thread's driver loads it
        if (!audio_started_.load(std::memory_order_acquire)) {
            int free = 0;
            if (owner_.compare_exchange_strong(free, 1, std::memory_order_acq_rel)) {
                if (!audio_started_.load(std::memory_order_acquire)) engine_.run_until_idle();
                owner_.store(0, std::memory_order_release);
            }
        }
    }

    // The host has written an offer into its parameters (kit::Host::adopt) and will not send it back:
    // `values` is all it holds now, so a move from them is the host's own, a move back to what it held
    // before the offer included (a Mix set on the panel, then back to its old value on the host). Without
    // this the comparison is with values from before the offer, where such a move is no move.
    void adopted(const std::vector<float>& values) override {
        if (values.size() != host_.size()) return;
        host_ = values;
        offer_open_ = false;
        std::fill(offered_.begin(), offered_.end(), std::nanf(""));
    }

    // Each slot's row is named from the catalog (catalog.h) by the unit's algorithm, and shows the value
    // as the OS's own page code draws it ("2.15 sec", "-75dB", "Out-of-Phase") on the newest copy of the
    // battery RAM. Until the host's selection is loaded, both come from its record (the 2U preset's, the
    // configuration's units, a unit's 1U preset), so a change shows its names and values at once. A slot whose
    // entry is a list (the catalog tells which) gets its names (Readouts::choices), each at the slot's value
    // for it, drawn the same way, so the readout is always one of them. The 2-Unit Preset (Program) is a list
    // of the 200 names the unit holds after -1, "the configuration's"; the Configuration of the 200 after -1,
    // "the program's"; each unit's 1-Unit Preset of the 200 after -1, "the configuration's". Each reads its
    // -1 entry while the other kind runs. GainChange (in the compressors, expanders and gates of seven
    // algorithms) is a live meter: a readout with no control (Readouts::Choice::meter), the OS's own text
    // for it ("-12dB"), drawn by the page drawer with the unit's ESP's GPR $BF as the OS reads it for the meter
    // (pagereader.h, set_meter()). Rows with a readout of "" leave the editor (Info::hide_unused): the slots
    // past the algorithm's entries; the 1-Unit Presets unless the configuration's units take them (2-source);
    // and unit B's bypass and preset rows while one 2U algorithm runs on both units (A's rows then bypass the
    // pair), so unit B's page leaves. The 2-Unit Preset, the Configuration, unit A's rows and the pots
    // always have one.
    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        o.label.assign(NumParams, "");
        auto db = [](float x, float lo) {
            if (x <= lo + 1e-3f) return std::string("off");
            char b[24];
            std::snprintf(b, sizeof b, "%+.1f dB", double(x));
            return std::string(b);
        };
        auto num2 = [](int n) {
            char b[8];
            std::snprintf(b, sizeof b, "%02d", n);
            return std::string(b);
        };
        const dp2::Target& T = target_;
        // the rows every setting has: never hidden
        o.param[Program] = T.program >= 0 ? num2(T.program) : std::string(" ");
        o.param[Config] = T.config >= 0 ? num2(T.config) : std::string(" ");
        for (int u = 0; u < 2; u++) o.param[size_t(bypass_param(u))] = o.param[size_t(mode_param(u))] = " ";
        o.param[Input1] = db(host_[Input1], kInMin);
        o.param[Input2] = db(host_[Input2], kInMin);
        o.param[Output] = db(host_[Output], kOutMin);
        const dp2::Shown p = engine_.panel();
        if (!p.valid) return o;
        o.panel = trim(p.lcd, 16) + "|" + trim(p.lcd + 16, 16);
        if (p.stopped) {
            o.status = "the OS stopped";
            return o;
        }
        using E = dp2::Engine;
        lists();
        const bool units = T.config >= 0 && drawn_.units_take[size_t(T.config)];   // its units take 1U presets
        const bool config_failed = p.gave_up && p.failed_kind == E::LoadConfig && p.failed == T.config;
        const bool program_failed = p.gave_up && p.failed_kind == E::LoadProgram && p.failed == T.program;
        bool unit_failed[2], unit_runs[2];
        for (int u = 0; u < 2; u++) {
            unit_failed[u] = p.gave_up && p.failed_kind == E::LoadUnitA + u && p.failed == T.preset[u];
            unit_runs[u] = T.preset[u] >= 0 ? p.two_src && p.unit[u].list == 0 && p.unit[u].number == T.preset[u] : p.unit[u].list != 0;
        }
        const bool config_runs = T.config >= 0 && p.config == T.config && p.unit[0].list != 1 && p.unit[1].list != 1;
        const bool runs = T.config >= 0 ? config_runs && (!units || (unit_runs[0] && unit_runs[1]))
                          : T.program >= 0 ? p.loaded == T.program : true;
        if (want_load_ && (runs || config_failed || program_failed || unit_failed[0] || unit_failed[1])) want_load_ = false;
        // what is on its way, drawn from its record: the 2U preset, a configuration's own units, a unit's 1U preset
        Pending pend;
        if (want_load_) {
            if (T.config < 0 && T.program >= 0 && p.loaded != T.program) pend.program = T.program;
            for (int u = 0; u < 2 && T.config >= 0 && !config_failed; u++) {
                if (units && T.preset[u] >= 0 && !unit_runs[u] && !unit_failed[u]) pend.preset[u] = T.preset[u];
                else if (T.preset[u] < 0 && (!config_runs || !unit_runs[u])) pend.config_unit[u] = T.config;
            }
        }
        draw(pend);
        const bool pending = pend.program >= 0 || pend.preset[0] >= 0 || pend.preset[1] >= 0 || pend.config_unit[0] >= 0 ||
                             pend.config_unit[1] >= 0;
        o.choices = drawn_.choices;
        auto entry = [](const std::vector<std::string>& l, int v) { return v + 1 >= 0 && v + 1 < int(l.size()) ? l[size_t(v + 1)] : std::string(" "); };
        o.param[Program] = entry(drawn_.program_list, T.program);
        o.param[Config] = entry(drawn_.config_list, T.config);
        for (int u = 0; u < 2; u++) {
            const dp2::UnitShown& U = p.unit[u];
            for (int s = 0; s < kSlots; s++) {
                o.param[size_t(slot_param(u, s))] = drawn_.text[u][s];
                o.label[size_t(slot_param(u, s))] = drawn_.label[u][s];
            }
            o.param[size_t(bypass_param(u))] = !U.bypass ? " " : U.kill ? "silent" : "dry";
            o.param[size_t(preset_param(u))] = units ? entry(drawn_.preset_list, T.preset[u]) : std::string();
        }
        if (drawn_.joined)
            o.param[size_t(bypass_param(1))] = o.param[size_t(mode_param(1))] = o.param[size_t(preset_param(1))] = "";
        if (!pending) meters(p, o);
        if (p.loading || pending) {
            const int n = p.loading_number;
            if (p.load_kind == E::LoadConfig) o.status = "loading configuration " + num2(n) + "...";
            else if (p.load_kind == E::LoadUnitA || p.load_kind == E::LoadUnitB)
                o.status = "loading 1-Unit Preset " + num2(n) + " on unit " + (p.load_kind == E::LoadUnitB ? "B" : "A") + "...";
            else if (p.load_kind == E::LoadProgram) o.status = "loading 2-Unit Preset " + num2(n) + "...";
            else if (T.config >= 0) o.status = "loading configuration " + num2(T.config) + "...";
            else o.status = "loading 2-Unit Preset " + num2(T.program) + "...";
        } else if (p.setting)
            o.status = "setting parameters on the unit...";
        else if (p.gave_up) {
            const std::string why = " (its MIDI settings, on the SYS/MIDI pages, may have changed)";
            const int n = p.failed;
            if (p.failed_kind == E::LoadConfig) o.status = "the unit did not take configuration " + num2(n) + why;
            else if (p.failed_kind == E::LoadUnitA || p.failed_kind == E::LoadUnitB)
                o.status = "the unit did not take 1-Unit Preset " + num2(n) + " on unit " +
                           (p.failed_kind == E::LoadUnitB ? "B" : "A") + why;
            else o.status = "the unit did not take 2-Unit Preset " + num2(n) + why;
        } else if (p.sysex_off)
            o.status = "the unit's SysEx is off (SYS/MIDI pages): parameter changes cannot reach it";
        else if (p.refused >= 0)
            o.status = std::string("the unit did not take the value for ") + (p.refused / 100 ? "B" : "A") + " " +
                       drawn_.label[p.refused / 100][p.refused % 100];
        return o;
    }

    // The 200 2U presets as the unit holds them: 0-49 and 100-149 in the battery RAM (factory copies after a
    // cold start, until rewritten on the panel), 50-99 and 150-199 in ROM. Each sets the 2-Unit Preset alone
    // (a configuration running goes to -1 as when the host chooses one).
    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        const auto names = engine_.program_names();
        for (int n = 0; n < int(names.size()); n++) {
            char b[40];
            std::snprintf(b, sizeof b, "%02d %s", n, names[size_t(n)].c_str());
            out.push_back({b, {float(n)}});
        }
        return out;
    }

    // The battery RAM: user presets, configurations, the MIDI settings, the last selection and its edits.
    std::string state() const override { return engine_.battery(); }

    void panel_key(int id, bool down) override { engine_.panel_key(id, down); }
    kit::PanelState panel() const override {
        kit::PanelState s;
        const dp2::Shown p = engine_.panel();
        if (!p.valid) return s;
        s.valid = !p.stopped;
        const bool blink_on =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() %
                500 < 250;
        const uint32_t lit = (p.led_on & ~p.led_blink) | (blink_on ? p.led_blink : 0u);
        s.leds.assign(kLeds, 0);
        for (int i = 0; i < kOsLeds; i++) s.leds[size_t(i)] = (lit >> i & 1) ? 255 : 0;
        // the inputs' signal and peak LEDs: each input converter's peak since the last look, against the
        // thresholds below its full scale (dp2_panel.hpp)
        for (int k = 0; k < 2; k++) {
            const float pk = engine_.take_input_peak(k);
            const float lvl = pk > 0.0f ? 20.0f * std::log10(pk) : -200.0f;
            s.leds[size_t(LedSignal1 + 2 * k)] = lvl >= kSignalDb ? 255 : 0;
            s.leds[size_t(LedPeak1 + 2 * k)] = lvl >= kPeakDb ? 255 : 0;
        }
        // the digits: LED 23 - k (left) and 31 - k (right) are segments a..g, 16 and 24 the points
        s.digits.assign(kDigits, 0);
        for (int d = 0; d < kDigits; d++) {
            const int top = d ? 31 : 23;
            uint8_t g = 0;
            for (int k = 0; k < 7; k++) g |= uint8_t(((lit >> (top - k)) & 1) << k);
            g |= uint8_t(((lit >> (top - 7)) & 1) << 7);
            s.digits[size_t(d)] = g;
        }
        s.alpha.assign(p.lcd, size_t(kLcd));
        s.pixels.resize(kLcdGlass.dots());   // the glass as the hardware panel draws it, the OS's own glyphs included
        kit::hd44780::draw(kLcdGlass, p.lcd_raw, p.glyph, p.cursor, s.pixels.data());
        if (p.adopt_serial) {
            const float nan = std::nanf("");
            s.adopt.assign(NumParams, nan);
            // The selection: the panel's (the 2U preset, or the configuration and each unit's 1U preset); after
            // a load, the target's where the host holds another (the other kind sent to -1, 52 for a 1U preset).
            // After a load or when a session opens: what the host has set since stays the host's, and what
            // it holds already (its value gives the unit's) is left alone, so nothing moves for nothing.
            // After the panel: all of it (the host's values may be older than set_params() has seen).
            const struct { int param, panel, target; } sel[] = {
                {Program, p.adopt_program, target_.program},
                {Config, p.adopt_config, target_.config},
                {PresetA, p.adopt_preset[0], target_.preset[0]},
                {PresetB, p.adopt_preset[1], target_.preset[1]}};
            for (const auto& e : sel) {
                if (p.adopt_panel && e.panel >= -1) s.adopt[size_t(e.param)] = float(e.panel);
                else if (!p.adopt_panel && std::abs(host_[size_t(e.param)] - float(e.target)) > 0.5f)
                    s.adopt[size_t(e.param)] = float(e.target);
            }
            for (int u = 0; u < 2; u++) {
                const int bi = bypass_param(u);
                if (p.adopt_panel || (!bypass_set_[u] && (host_[size_t(bi)] > 0.5f) != p.unit[u].bypass))
                    s.adopt[size_t(bi)] = p.unit[u].bypass ? 1.0f : 0.0f;
                const int mi = mode_param(u);
                if (p.adopt_panel || (!mode_set_[u] && (host_[size_t(mi)] > 0.5f) != p.unit[u].kill))
                    s.adopt[size_t(mi)] = p.unit[u].kill ? 1.0f : 0.0f;
                const dp2::UnitShown& U = p.unit[u];
                for (int sl = 0; sl < U.used; sl++) {
                    const dp2::Slot& S = U.slot[sl];
                    const int i = slot_param(u, sl);
                    if (S.ok < 2) continue;
                    if (!p.adopt_panel) {
                        const double h = std::clamp(double(host_[size_t(i)]), 0.0, 1.0);
                        if (target_.set[u][sl] || S.lo + int(std::lround(h * double(S.hi - S.lo))) == S.raw) continue;
                    }
                    s.adopt[size_t(i)] = float(double(S.raw - S.lo) / double(S.hi - S.lo));
                }
            }
            s.adopt_serial = p.adopt_serial;
            if (p.adopt_serial != seen_serial_) {   // a new offer: note it; after the panel, its values stand
                seen_serial_ = p.adopt_serial;
                offer_open_ = true;
                for (int i = 0; i < NumParams; i++) offered_[size_t(i)] = i < int(s.adopt.size()) ? s.adopt[size_t(i)] : nan;
                if (p.adopt_panel) {
                    // what the panel selected is the target now: the host taking the offer moves nothing
                    target_.program = p.adopt_program, target_.config = p.adopt_config;
                    for (int u = 0; u < 2; u++) target_.preset[u] = int16_t(std::max(-1, p.adopt_preset[u]));
                    if (target_.program >= 0) last_program_ = target_.program;
                    want_load_ = false;
                }
                if (p.adopt_panel)
                    for (int u = 0; u < 2; u++) {
                        bypass_set_[u] = mode_set_[u] = false;
                        for (int sl = 0; sl < kSlots; sl++)
                            if (!std::isnan(s.adopt[size_t(slot_param(u, sl))])) target_.set[u][sl] = 0;
                    }
            }
        }
        offer_.report(s);   // withdrawn if the host has moved what the keys set
        return s;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        int free = 0;
        if (!owner_.compare_exchange_strong(free, 2, std::memory_order_acq_rel)) {   // the control side is loading
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        audio_started_.store(true, std::memory_order_release);
        engine_.process(in, out_l, out_r, n);
        owner_.store(0, std::memory_order_release);
    }

private:
    // What is on its way to the unit, drawn from its record until the OS has it: the program (a 2U preset),
    // or per unit a 1U preset or the configuration's own unit.
    struct Pending {
        int program = -1;
        int preset[2] = {-1, -1};
        int config_unit[2] = {-1, -1};   // the configuration whose own unit it is
        bool operator==(const Pending& o) const {
            return program == o.program && preset[0] == o.preset[0] && preset[1] == o.preset[1] &&
                   config_unit[0] == o.config_unit[0] && config_unit[1] == o.config_unit[1];
        }
    };

    // The selection lists as the unit holds them, and which configurations' units take 1U presets: read again
    // from each new battery RAM copy.
    void lists() const {
        const uint32_t serial = engine_.battery_serial();
        if (drawn_.lists_serial == serial && !drawn_.program_list.empty()) return;
        drawn_.lists_serial = serial;
        const std::string bat = engine_.battery();
        auto listing = [](const char* none, const std::vector<std::string>& pn) {
            std::vector<std::string> n{none};
            for (size_t k = 0; k < pn.size(); k++) {
                char b[40];
                std::snprintf(b, sizeof b, "%02d %s", int(k), pn[k].c_str());
                n.push_back(b);
            }
            return n;
        };
        drawn_.program_list = listing("the configuration's", engine_.program_names(bat));
        drawn_.config_list = listing("the program's", engine_.config_names(bat));
        drawn_.preset_list = listing("the configuration's", engine_.preset_names(bat));
        drawn_.units_take.assign(size_t(dp2::Engine::kConfigs), false);
        for (int c = 0; c < dp2::Engine::kConfigs; c++) drawn_.units_take[size_t(c)] = engine_.config_two_src(bat, c);
    }

    // The meters' readouts (GainChange): each drawn by its page as the unit's display would, with the
    // reading of the unit's ESP the OS takes for it (Shown::meter).
    void meters(const dp2::Shown& p, kit::Readouts& o) const {
        bool any = false;
        for (int u = 0; u < 2; u++)
            for (int s = 0; s < kSlots; s++) any |= drawn_.meter[u][s];
        if (!any) return;
        const std::string bat = engine_.battery();
        dp2::PageReader& r = *reader_;
        r.load(reinterpret_cast<const uint8_t*>(bat.data()));
        for (int u = 0; u < 2; u++)
            for (int s = 0; s < kSlots; s++) {
                if (!drawn_.meter[u][s]) continue;
                r.set_meter(r.meter_index(r.record(u, s + 1), p.meter[u]));
                dp2::PageReader::Field f;
                std::string t = r.field(u, s + 1, &f) ? std::string(f.value) : std::string();
                t = t.substr(0, t.find(' '));   // line 1's dB text; the value runs on into line 2's bar
                o.param[size_t(slot_param(u, s))] = t.empty() ? std::string(" ") : t;
            }
        r.set_meter(-1);
    }

    // The slots' labels and value text, drawn again when the battery RAM copy or what is pending changes:
    // from the units as the copy has them, or from the record of what is on its way. A slot past the
    // algorithm's entries is "" (hidden); a meter (GainChange) gets its label, its text from meters().
    void draw(const Pending& pend) const {
        const uint32_t serial = engine_.battery_serial();
        if (drawn_.serial == serial && drawn_.pend == pend) return;
        drawn_.serial = serial, drawn_.pend = pend;
        const std::string bat = engine_.battery();
        dp2::PageReader& r = *reader_;
        uint8_t block[2][dp2::Engine::kBlock];
        bool have[2] = {false, false};
        for (int u = 0; u < 2; u++)
            have[u] = pend.program >= 0          ? engine_.program_block(bat, pend.program, u, block[u])
                      : pend.preset[u] >= 0      ? engine_.preset_block(bat, pend.preset[u], block[u])
                      : pend.config_unit[u] >= 0 ? engine_.config_block(bat, pend.config_unit[u], u, block[u])
                                                 : false;
        // the battery copy as the page drawer is to see it: what is pending, its value blocks in its units
        auto prepare = [&] {
            r.load(reinterpret_cast<const uint8_t*>(bat.data()));
            for (int u = 0; u < 2; u++)
                if (have[u]) r.use_block(u, block[u]);
        };
        prepare();
        const dp2::CatalogAlgorithm* alg[2] = {nullptr, nullptr};
        int last[2] = {0, 0};
        for (int u = 0; u < 2; u++) {
            const dp2::PageReader::Unit un = r.unit(u);
            const dp2::CatalogAlgorithm* A = un.ok ? catalog_.algorithm(un.algorithm) : nullptr;
            alg[u] = A, last[u] = un.last;
            for (int s = 0; s < kSlots; s++) {
                const int e = s + 1;
                std::string& text = drawn_.text[u][s];
                drawn_.label[u][s] = A && e <= A->used ? A->entry[size_t(e)].label : std::string();
                drawn_.meter[u][s] = false;
                text.clear();
                if (!A || e > A->used || e > un.last) continue;
                dp2::PageReader::Field f;
                if (A->entry[size_t(e)].kind == dp2::CatalogEntry::Meter) drawn_.meter[u][s] = true, text = " ";   // meters()
                else if (r.field(u, e, &f) && f.value[0]) text = f.value;
                else text = " ";   // drawn as nothing: in use, nothing to show
            }
        }
        // one 2U algorithm on both units: unit B has no entries of its own (its algorithm's list is empty;
        // "dry" has Mix and Volume)
        drawn_.joined = alg[0] && alg[0]->used > 0 && (!alg[1] || alg[1]->used == 0);
        // The lists (the entries the catalog found whose values are names): each drawn as its page draws
        // every value now, as a name can depend on more than the algorithm (3.6 sec DDL 2U's DelaySet
        // names the controllers as the system pages assign them). A new pointer only when they change.
        std::vector<std::vector<std::string>> names(static_cast<size_t>(NumParams));
        bool fresh = true;
        for (int u = 0; u < 2; u++)
            for (int s = 0; alg[u] && s < kSlots && s + 1 <= alg[u]->used && s + 1 <= last[u]; s++) {
                const dp2::CatalogEntry& c = alg[u]->entry[size_t(s + 1)];
                if (c.names.empty() || c.max <= c.min) continue;
                if (!fresh) prepare();   // the value the last list left is the program's again
                fresh = false;
                auto& n = names[size_t(slot_param(u, s))];
                for (int32_t v = c.min; v <= c.max; v++) {
                    dp2::PageReader::Field f;
                    n.push_back(r.use_value(u, s + 1, v) && r.field(u, s + 1, &f) ? f.value : "");
                }
            }
        // the selection lists, as lists() read them: each after what -1 stands for
        names[size_t(Program)] = drawn_.program_list;
        names[size_t(Config)] = drawn_.config_list;
        for (int u = 0; u < 2; u++) names[size_t(preset_param(u))] = drawn_.preset_list;
        bool meter[NumParams] = {};
        for (int u = 0; u < 2; u++)
            for (int s = 0; s < kSlots; s++) meter[slot_param(u, s)] = drawn_.meter[u][s];
        bool same = drawn_.choices != nullptr;
        for (size_t i = 0; same && i < names.size(); i++)
            same = (*drawn_.choices)[i].names == names[i] && (*drawn_.choices)[i].meter == meter[i];
        if (same) return;
        auto ch = std::make_shared<std::vector<kit::Readouts::Choice>>(size_t(NumParams));
        for (size_t i = 0; i < names.size(); i++) {
            (*ch)[i].meter = meter[i];   // the readout alone, no control
            if (names[i].empty()) continue;
            if (i == size_t(Program) || i == size_t(Config) || i == size_t(PresetA) || i == size_t(PresetB)) {   // Ints: name k is value min + k
                (*ch)[i].names = std::move(names[i]);
                continue;
            }
            // name k is the OS's value min + k: the slot's plain value for it, as Engine::want_raw maps it
            kit::Readouts::Choice& x = (*ch)[i];
            for (size_t k = 0; k < names[i].size(); k++) x.values.push_back(float(k) / float(names[i].size() - 1));
            x.names = std::move(names[i]);
        }
        drawn_.choices = ch;
    }

    dp2::Engine engine_;
    std::vector<uint8_t> u28_, u27_;          // the ROMs the page reader runs
    std::unique_ptr<dp2::PageReader> reader_;
    dp2::Catalog catalog_;
    struct Drawn {
        uint32_t serial = ~0u;
        Pending pend{-2, {-2, -2}, {-2, -2}};   // none drawn yet
        std::string text[2][kSlots], label[2][kSlots];
        bool meter[2][kSlots] = {};            // a meter: its text comes from meters()
        uint32_t lists_serial = ~0u;           // lists():
        std::vector<std::string> program_list, config_list, preset_list;   // the names from -1
        std::vector<bool> units_take;          // per configuration: its units take 1U presets
        bool joined = false;                   // a 2U algorithm on both units: unit B's rows are A's
        std::shared_ptr<const std::vector<kit::Readouts::Choice>> choices;
    };
    mutable Drawn drawn_;
    mutable bool want_load_ = false;           // the host has asked for a selection the OS has not loaded yet
    mutable int last_program_ = 2;             // the 2U preset -1 on the Configuration goes back to
    std::atomic<int> owner_{0};   // 0 free, 1 control (loading before audio), 2 audio
    std::atomic<bool> audio_started_{false};
    // control thread
    bool first_ = true;
    mutable dp2::Target target_;               // what the host asks for (panel() clears what the panel took over)
    mutable bool bypass_set_[2] = {false, false};
    mutable bool mode_set_[2] = {false, false};
    std::vector<float> host_;                  // the values set_params() last had
    mutable std::vector<float> offered_;       // the last offer, NaN where none
    mutable bool offer_open_ = false;          // set_params() has not yet shown the host adopting it
    mutable uint32_t seen_serial_ = 0;
    mutable kit::FirmwareOffer offer_;         // what the keys set, offered to the host
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
    if (!roms.complete()) {
        *err = "ROMs missing";
        return nullptr;
    }
    auto m = std::make_unique<Dp2Machine>();
    if (!m->boot(roms, state, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon DP2";
    i.state_tag = "DP2KIT";
    i.settings_name = "ReflecticonDP2";
    i.rom_env = "DP2_ROMPATH";
    i.inputs = 2;
    i.tail_seconds = 30;   // fixed (shared/README.md, Tails): the longest decaying program, 69, rings 21.3 s
    using K = kit::Param;
    i.params.resize(NumParams);
    // named as the User's Guide names them: 2-Unit Presets, Configurations, 1-Unit Presets
    i.params[Program] = {"program", "2-Unit Preset", K::Int, -1, 199, 2, {}, ""};
    i.params[Program].listed = true;   // the 200 names the unit holds after -1 (readouts()): no row while there are none
    i.params[Config] = {"config", "Configuration", K::Int, -1, dp2::Engine::kConfigs - 1, -1, {}, ""};
    i.params[Config].listed = true;    // the 200 names the unit holds after -1
    for (int u = 0; u < 2; u++) {
        const std::string U(1, char('A' + u)), id(1, char('a' + u)), box = U + ": Unit " + U;   // on page "Unit A"
        K& b = i.params[size_t(bypass_param(u))];
        b = {id + "Bypass", U + " Bypass", K::Bool, 0, 1, 0, {}, ""};
        b.group = box, b.short_name = "Bypass", b.group_pos = 0;
        b.help = "Unit " + U + "'s key on the panel, pressed with the unit selected: the unit bypassed, or back. "
                               "What bypassing does is the Bypass mode: its input passes dry (b), or nothing passes (k). "
                               "A program load leaves it as it is. While one 2U algorithm runs on both units, unit A's "
                               "Bypass bypasses the pair (either key does on the unit) and unit B's rows are hidden.";
        K& pr = i.params[size_t(preset_param(u))];
        pr = {"preset" + U, "1-Unit Preset " + U, K::Int, -1, 199, -1, {}, ""};
        pr.listed = true;   // the 200 names the unit holds, after -1 (readouts())
        pr.group = box, pr.short_name = "1-Unit Preset", pr.group_pos = -1;   // first in the box
        K& md = i.params[size_t(mode_param(u))];
        md = {id + "Mode", U + " Bypass mode", K::Choice, 0, 1, 0, {"bypass (dry)", "kill (silent)"}, ""};
        md.group = box, md.short_name = "Bypass mode", md.group_pos = 1;
        md.help = "What bypassing unit " + U + " does, the configuration's \"(b)ypass (k)ill\" page: bypass passes the "
                  "unit's input dry (as with its Mix at 00), kill passes nothing (as with its Volume at 00; the unit's "
                  "red LED blinks). It belongs to the configuration, not the program: a program load leaves it as it is. "
                  "Set through the OS as a SysEx parameter change.";
        for (int s = 0; s < kSlots; s++) {
            char pid[8];
            std::snprintf(pid, sizeof pid, "%s%02d", id.c_str(), s + 1);
            const std::string what = s == 0 ? "Mix" : s == 1 ? "Volume" : "Param " + std::to_string(s + 1);
            K& p = i.params[size_t(slot_param(u, s))];
            p = {pid, U + " " + what, K::Float, 0, 1, 0, {}, ""};
            p.group = box, p.short_name = what, p.group_pos = s + 2;
            p.help = (s == 0 ? std::string("The unit's own mix of effect and input")
                      : s == 1 ? std::string("The unit's output volume")
                               : "A parameter of the algorithm on unit " + U + ", in its edit pages' order, named as its page names it") +
                     ", across the range the OS allows. The value is as the unit's display shows it. Set through the OS as a "
                     "SysEx parameter change; a new program brings its own values." +
                     (s >= 2 ? " Hidden when the algorithm has fewer parameters. A menu when its values are names "
                               "(Left/Right LFO: Out-of-Phase, In-Phase). GainChange (in the compressors, expanders "
                               "and gates of seven algorithms) is a live meter, read-only on the unit too: shown as "
                               "the unit's display shows it on its page (\"-12dB\"), with no control."
                             : "");
        }
    }
    std::vector<std::string> soft;
    for (int u = 0; u < 2; u++)
        for (int s = 0; s < kSlots; s++) soft.push_back(i.params[size_t(slot_param(u, s))].id);
    for (auto& p : i.params)
        if (std::find(soft.begin(), soft.end(), p.id) != soft.end()) p.soft = true;   // kit::soft(), for 46 ids
    i.params[Input1] = {"input1", "Input 1", K::Float, kInMin, kInMax, 0, {}, "dB"};
    i.params[Input2] = {"input2", "Input 2", K::Float, kInMin, kInMax, 0, {}, "dB"};
    i.params[Output] = {"output", "Outputs", K::Float, kOutMin, kOutMax, 0, {}, "dB"};
    kit::group(i.params, "Presets", {{"program", "2-Unit Preset"}, {"config", "Configuration"}});
    kit::group(i.params, "In / Out", {{"input1", "Input 1"}, {"input2", "Input 2"}, {"output", "Outputs"}});
    // A page per unit, its box as wide as two so its rows (up to 26) read in order down two columns; the
    // 2-Unit Preset, the Configuration and the pots on both. A unit whose box has no rows (B under a 2U
    // algorithm) leaves the bar.
    i.groups = {"Presets", "In / Out", "A: Unit A", "B: Unit B"};
    i.pages = {{"Unit A", "A: "}, {"Unit B", "B: "}};
    i.wide_groups = {"A: Unit A", "B: Unit B"};
    // The kit's Mix, one wet/dry for the whole machine, beside each unit's own Mix entry: the two units run in
    // series or in parallel, so no one unit's Mix takes the sound from dry to wet. It defaults to 100 % wet;
    // its dry is delayed by the latency told.
    i.mix_group = "In / Out";
    kit::describe(i.params, {
        {"program",
         "The 2-Unit Preset, 0-199, loaded by the unit's own OS as a MIDI program change on channel 1 loads it (CC 32 "
         "picks the bank: 100-199 are bank 2, shown on the unit's digits with a dot, 50.). It runs in the 1-source "
         "configuration last loaded (50 \"1 Src: Mono In\", the cold start's, at first). 0-49 and 100-149 are user "
         "presets in the battery RAM (factory copies until rewritten on the panel); 50-99 and 150-199 are in ROM. "
         "A menu of the 200 names as the unit holds them, after -1, \"the configuration's\", which it reads while a "
         "configuration runs; the units' parameters then show what it loaded. Choosing a preset sets the "
         "Configuration to -1; choosing -1 loads the configuration it runs in, with that configuration's own units."},
        {"config",
         "The Configuration, 0-199: how the two units are wired, with an effect of its own on each, loaded as a MIDI "
         "program change on channel 3 loads it (CC 32 picks the bank: 100-199 are bank 2). 0-49 and 100-149 are user "
         "configurations in the battery RAM (factory copies until rewritten on the panel); 50-99 and 150-199 are in "
         "ROM (50 \"1 Src: Mono In\" and 51 \"1 Src: Stereo In\" with dry units, 52 \"Select 1U Preset\", 150 \"2 Src:"
         "Stereo Out\" and on). In the 2-source ones (33, 52, 100-139 and 150-199) each unit can run a 1-Unit "
         "Preset. A menu of the 200 names as the unit holds them, after -1, \"the program's\", which it reads while "
         "a 2-Unit Preset runs. Choosing one sets the 2-Unit Preset to -1; choosing -1 goes back to the 2-Unit "
         "Preset last chosen."},
        {"presetA",
         "A 1-Unit Preset for unit A, 0-199, or -1 for the configuration's own unit. Shown while a configuration "
         "whose units take 1-Unit Presets runs (the 2-source ones: 33, 52, 100-139 and 150-199; byte $57 of its "
         "record says so). The unit's OS loads it as a MIDI program change on channel 1 loads it (CC 32 picks "
         "100-199). Set while another configuration or a 2-Unit Preset runs, it loads 52 first, as the User's Guide "
         "selects 1-Unit Presets on the panel. A menu of the 200 names as the unit holds them (0-49 and 100-149 "
         "are user presets in the battery RAM; 50-99 and 150-199 in ROM)."},
        {"presetB",
         "A 1-Unit Preset for unit B, 0-199, or -1: as unit A's, on channel 2. Configuration 52 loads with unit B "
         "bypassed in kill mode, as the OS has it, so a preset there is silent until B's Bypass is off. Hidden "
         "while one 2U algorithm runs on both units."},
        {"input1",
         "The front panel's input 1 pot, before the converter (the host's left channel, the unit's input 1): unity "
         "at 0 dB, up to +24.6 dB, off at the bottom. Its circuit is taken from the DP/4+ (assumed the same)."},
        {"input2",
         "The front panel's input 2 pot, before the converter (the host's right channel, the unit's input 2): "
         "unity at 0 dB, up to +24.6 dB, off at the bottom. A \"1 Src: Mono In\" configuration hears input 1 alone, so "
         "this pot does nothing there. Its circuit is taken from the DP/4+ (assumed the same)."},
        {"output",
         "The front panel's outputs pot, after the converters (both outputs): unity at 0 dB, up to +8.2 dB, off at "
         "the bottom. Its circuit is taken from the DP/4+ (assumed the same)."},
    });
    i.roms = {
        {"OS EPROM U28", {32768}, {{"564a38bda5c6829f4160751d10ee6f5f1905db9a29e1b6864f873678ea5bf6a6", "1.02"}}, {"u28", "os"}},
        {"code EPROM U27", {262144}, {{"31c6e37f90182e7b627eeebeb3405b300ceae0f4941e8dc7f6e636ac1634c86e", "1.02"}}, {"u27", "code"}},
    };
    i.about = "An emulation of a 1990s dual-processor effects unit running its own OS and effect programs. "
              "Bring your own 1.02 ROM images (OS U28, code U27). Not affiliated with or endorsed by the maker.";
    i.panel = dp2_layout();
    i.hide_unused = true;   // rows whose readout is "" leave the editor (readouts(): past the entries, B when joined)
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace dp2plug
