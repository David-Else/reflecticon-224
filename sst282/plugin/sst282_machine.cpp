#include "sst282_machine.hpp"
#include "sst282_panel.hpp"
#include "../core/sst282.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <sstream>

namespace sst282plug {
namespace {

// In the front panel's order, left to right, then the model's own options.
enum P { InputLevel, LfCut, HfCut, Direct, Taps12, Taps34, Taps56, Taps78, Feedback, Mixed, Mode, Program, Decay,
         EchoMs, Modulation, RefSag, NumParams };

const char* const kProgramNames[16] = {
    "Room 1", "Room 2", "Room 3", "Room 4", "Comb 6", "Comb 10", "Comb 22", "Comb 38",
    "Fatty", "Cloud", "Slap 1", "Slap 2", "Echo", "Space repeats 2", "Space repeats 3", "Space repeats 4",
};

constexpr double kRefSagOhms = 200.0;   // R12 as drawn (the 4052's on-resistance not added)

std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

// The PROM images: binary (256 / 32 bytes), or the text dumps they were first published as
// ("Memory Address: N Value (LSB-MSB) : [b0, ..., b7]"), which are turned into bytes here.
std::vector<uint8_t> prom_bytes(const std::vector<uint8_t>& file, size_t size) {
    if (file.size() == size) return file;
    std::vector<int> v(size, -1);
    std::string text(file.begin(), file.end());
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        unsigned addr = 0;
        int b[8];
        char close = 0;
        if (std::sscanf(line.c_str(), " Memory Address: %u Value (LSB-MSB) : [%d, %d, %d, %d, %d, %d, %d, %d%c", &addr,
                        &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7], &close) != 10 || close != ']' || addr >= size)
            continue;   // not a data line (a trailing carriage return after the bracket is fine)
        int x = 0;
        for (int k = 0; k < 8; k++) {
            if (b[k] != 0 && b[k] != 1) return {};   // a bit is 0 or 1: anything else is a damaged dump
            x |= b[k] << k;
        }
        if (v[addr] >= 0 && v[addr] != x) return {};   // conflicting reads
        v[addr] = x;
    }
    std::vector<uint8_t> out(size);
    for (size_t i = 0; i < size; i++) {
        if (v[i] < 0) return {};
        out[i] = uint8_t(v[i]);
    }
    return out;
}

const char* const kU35Sha = "b98fa41e0cc750fda1241df5135f657bdb09895a8248710af009d32c2aec56b5";
const char* const kU19Sha = "c01f6bb0ab105100418e33c28ff031a76408a3bcbb6eb8637cae83b48edfbfb5";

class Sst282Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, std::string* err) {
        proms_.u35 = prom_bytes(roms.bytes(0), 256);
        proms_.u19 = prom_bytes(roms.bytes(1), 32);
        if (!proms_.complete()) {
            *err = "PROM images of the wrong size, or text dumps that do not read";
            return false;
        }
        known_ = kit::Sha256::of(proms_.u35.data(), 256) == kU35Sha && kit::Sha256::of(proms_.u19.data(), 32) == kU19Sha;
        m_ = std::make_unique<sst282::Machine>(proms_);
        ctl_ = controls_for(defaults());
        m_->set(ctl_);
        for (const auto& e : sst282_layout().elements)
            if (e.kind == kit::PanelElement::Key && e.id == KeyDecayB) two_decay_keys_ = true;
        return true;
    }

    void prepare(int host_rate, int max_block) override {
        bridge_.setup(host_rate, max_block, sst282::FS_ANALOG, 1, 0.0, 1);
    }
    long latency() const override { return bridge_.latency(); }
    bool live_readouts() const override { return true; }   // the peak LEDs

    void set_params(const std::vector<float>& v) override {
        v_ = v;
        ctl_ = controls_for(v);
        ctls_.post(ctl_);
        panel_.host_set(v_);   // a panel setting the host has taken, or overridden
    }

    // ---- hardware panel (sst282_panel.hpp): the knobs are parameters; the keys set parameters ----
    void panel_key(int id, bool down) override {
        if (v_.size() < NumParams) return;
        if (id == KeyPushToSet) {   // the echo SAR samples the pot only while this is held (MOM-1 sheet 2)
            push_to_set_ = down;
            if (down) set_from_panel(EchoMs, echo_pot_);
            return;
        }
        if (!down) return;
        const int prog = int(std::lround(cur(Program)));
        if (id >= KeyProgram1 && id < KeyProgram1 + 8) set_from_panel(Program, float((prog & 8) | (id - KeyProgram1)));
        else if (id == KeyRow) set_from_panel(Program, float(prog ^ 8));
        else if (id == KeyDecayA) set_from_panel(Decay, two_decay_keys_ ? 0.0f : (cur(Decay) > 0.5f ? 0.0f : 1.0f));
        else if (id == KeyDecayB) set_from_panel(Decay, 1.0f);
        else if (id == KeyMixed) set_from_panel(Mixed, cur(Mixed) > 0.5f ? 0.0f : 1.0f);
        else if (id == KeyMode) set_from_panel(Mode, cur(Mode) > 0.5f ? 0.0f : 1.0f);
    }

    void panel_input(int id, float value) override {
        if (id != kEchoPotInput) return;
        echo_pot_ = std::clamp(std::round(value), 1.0f, 255.0f);
        if (push_to_set_ && v_.size() >= NumParams) set_from_panel(EchoMs, echo_pot_);
    }

    bool adopt_through_params() const override { return true; }   // a key's setting is taken in set_params()
    kit::PanelState panel() const override {
        kit::PanelState s;
        if (v_.size() < NumParams || !m_) return s;
        s.valid = true;
        s.leds.assign(17, 0);
        // the peak LEDs light from the converter's chord bits; held 150 ms so a short peak shows
        const auto now = Clock::now();
        const int peak = peak_.exchange(-1, std::memory_order_relaxed);
        for (int i = 0; i < 4; i++) {
            if (peak >= i + 1) peak_until_[i] = now + std::chrono::milliseconds(150);
            s.leds[size_t(LedPeak30 + i)] = now < peak_until_[i] ? 255 : 0;
        }
        const int prog = int(std::lround(cur(Program)));
        s.leds[size_t(LedProgram1 + (prog & 7))] = 255;
        s.leds[LedRow] = prog >= 8 ? 255 : 0;
        const bool long_set = cur(Decay) > 0.5f;
        if (two_decay_keys_) {
            s.leds[LedDecayA] = long_set ? 0 : 255;
            s.leds[LedDecayB] = long_set ? 255 : 0;
        } else {
            s.leds[LedDecayA] = long_set ? 255 : 0;
        }
        s.leds[LedMixed] = cur(Mixed) > 0.5f ? 255 : 0;
        s.leds[LedReverb] = cur(Mode) > 0.5f ? 0 : 255;
        // The unit's buttons latch (push on / push off, the eight programs interlocked) and have no
        // lights: the ones pushed in are reported as held, which the panel draws pressed.
        s.held.push_back(KeyProgram1 + (prog & 7));
        if (prog >= 8) s.held.push_back(KeyRow);
        if (!two_decay_keys_ && !long_set) s.held.push_back(KeyDecayA);   // MEDIUM is the button in
        if (cur(Mixed) < 0.5f) s.held.push_back(KeyMixed);                 // DRY: in
        if (cur(Mode) > 0.5f) s.held.push_back(KeyMode);                   // ECHO: in
        if (push_to_set_) s.held.push_back(KeyPushToSet);
        panel_.report(s, NumParams);
        return s;
    }

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        if (v_.size() < NumParams) return o;
        const sst282::Controls& c = ctl_;
        o.param[InputLevel] = fmt("%.0f %%", 100.0 * c.input_sensitivity);
        // RV2: a shelf, R8 / (R8 + Rv) below its corner; RV3: a one-pole cut, Rv + 200 ohm into C7
        const double rv2 = c.lf_cut * 50e3, rv3 = c.hf_cut * 50e3;
        o.param[LfCut] = rv2 < 100 ? std::string("flat") : fmt("%.1f dB lows", 20 * std::log10(24e3 / (24e3 + rv2)));
        const double hf_khz = 1.0 / (2 * M_PI * (rv3 + 200.0) * 1200e-12) / 1000.0;
        o.param[HfCut] = hf_khz > 20.0 ? std::string("flat") : fmt("cut above %.1f kHz", hf_khz);
        o.param[Direct] = fmt("%.0f %%", 100.0 * c.direct);
        for (int i = 0; i < 4; i++)
            o.param[size_t(Taps12 + i)] = c.delays[i] <= 0 ? std::string("off") : fmt("%.1f dB", 20 * std::log10(c.delays[i]));
        // the loop gain the wiper gives, R25 (or R26 + 47k) loading it, relative to full
        const double g = sst282::loaded_wiper(c.feedback, sst282::R_RV9, c.reverb ? sst282::R_LOAD_REVERB : sst282::R_LOAD_ECHO);
        o.param[Feedback] = c.feedback <= 0 ? std::string("off") : fmt("%.0f %%", 100.0 * c.feedback) + fmt(" (%.1f dB)", 20 * std::log10(g));
        o.param[Mixed] = c.mixed ? "mixed" : "dry";
        o.param[Mode] = c.reverb ? "reverb" : "echo";
        // the audition taps of the program, from U35
        // (odd taps A1, A3, A5, A7 left; even right)
        std::string taps;
        for (int side = 0; side < 2; side++) {
            taps += side ? ", R" : "L";
            for (int j = side; j < 8; j += 2) taps += " " + std::to_string(proms_.u35[size_t(0x80 + c.program * 8 + j)]);
        }
        o.param[Program] = std::string(kProgramNames[c.program]) + " (" + taps + " ms)";
        int lo = 255, hi = 0;
        for (int i = 0; i < 15; i++) {
            const int d = proms_.u35[size_t((c.decay ? 16 : 0) + i)];
            lo = std::min(lo, d), hi = std::max(hi, d);
        }
        o.param[Decay] = std::string(c.decay ? "long" : "medium") + " (taps " + std::to_string(lo) + "-" + std::to_string(hi) + " ms)";
        o.param[EchoMs] = c.reverb ? std::string("") : std::to_string(c.echo_ms) + " ms";
        o.param[Modulation] = c.modulation ? "on" : "off";
        o.param[RefSag] = c.ref_sag_ohms > 0 ? "R12 200 ohm" : "ideal";
        o.panel = std::string(kProgramNames[c.program]) + (c.decay ? "  LONG" : "  MEDIUM") + (c.reverb ? "  REVERB" : "  ECHO") +
                  (c.mixed ? "  MIXED" : "  DRY");
        if (!known_) o.status = "PROM images not the known dumps: running them anyway";
        return o;
    }

    // Ours (the unit has no memories). The first sixteen are the four rooms at the four feedback
    // settings a commercial IR set of a real unit was taken at, as fitted in the SST-282 project
    // (notes 2026-11-28-1941 and -2140): feedback 0.40 / 0.75 / 0.93 / 1.0, the medium decay set,
    // and that unit's tap pots (0, -6.2, -9, -11.5 dB). Direct 0: the reverb alone, as on an aux.
    std::vector<kit::Preset> presets() const override {
        struct Row {
            std::string name;
            int program, decay, mode;
            float fb, echo;
            float taps[4];
        };
        const char* const level[4] = {"short", "medium", "long", "very long"};
        const float fbs[4] = {0.40f, 0.75f, 0.93f, 1.0f};
        std::vector<Row> rows;
        for (int r = 0; r < 4; r++)
            for (int l = 0; l < 4; l++)
                rows.push_back({"Room " + std::to_string(r + 1) + ", " + level[l], r, 0, 0, fbs[l], 100, {1.0f, 0.49f, 0.355f, 0.266f}});
        rows.push_back({"Comb 10 metallic", 5, 0, 0, 0.6f, 100, {1, 1, 1, 1}});
        rows.push_back({"Fatty doubler", 8, 0, 0, 0.0f, 100, {1, 1, 1, 1}});
        rows.push_back({"Cloud", 9, 1, 0, 0.85f, 100, {1, 0.7f, 0.5f, 0.35f}});
        rows.push_back({"Slap 2", 11, 0, 0, 0.3f, 100, {1, 0.7f, 0.5f, 0.35f}});
        // echo: the echo tap feeds the memory; it is heard through the audition taps (Echo program)
        rows.push_back({"Echo 250 ms", 12, 0, 1, 0.7f, 250, {1, 0, 0, 0}});
        rows.push_back({"Space repeats 4", 15, 1, 0, 0.6f, 100, {1, 0.8f, 0.6f, 0.4f}});
        std::vector<kit::Preset> out;
        for (const Row& r : rows) {
            kit::Preset p;
            p.name = r.name;
            p.values = {1.0f, 0.0f, 0.0f, 0.0f, r.taps[0], r.taps[1], r.taps[2], r.taps[3], r.fb, 1.0f, float(r.mode),
                        float(r.program), float(r.decay), r.echo};
            out.push_back(std::move(p));
        }
        return out;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        if (!bridge_.ready() || !m_) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        if (ctls_.take(ctl_tmp_)) m_->set(ctl_tmp_);
        sst282::Machine* m = m_.get();
        bridge_.process(in, out_l, out_r, n, [m](const float* const* x, float* l, float* r, int count) {
            for (int i = 0; i < count; i++) {
                double yl, yr;
                m->step(x[0][i], yl, yr);
                l[i] = float(yl);
                r[i] = float(yr);
            }
        });
        const int p = m->take_peak();
        int was = peak_.load(std::memory_order_relaxed);
        while (p > was && !peak_.compare_exchange_weak(was, p, std::memory_order_relaxed)) {}
    }

private:
    static std::vector<float> defaults();
    static sst282::Controls controls_for(const std::vector<float>& v) {
        sst282::Controls c;
        c.input_sensitivity = std::clamp(double(v[InputLevel]), 0.0, 1.0);
        c.lf_cut = std::clamp(double(v[LfCut]), 0.0, 1.0);
        c.hf_cut = std::clamp(double(v[HfCut]), 0.0, 1.0);
        c.direct = std::clamp(double(v[Direct]), 0.0, 1.0);
        for (int i = 0; i < 4; i++) c.delays[i] = std::clamp(double(v[size_t(Taps12 + i)]), 0.0, 1.0);
        c.feedback = std::clamp(double(v[Feedback]), 0.0, 1.0);
        c.mixed = v[Mixed] > 0.5f;
        c.reverb = v[Mode] < 0.5f;
        c.program = std::clamp(int(std::lround(v[Program])), 0, 15);
        c.decay = v[Decay] > 0.5f ? 1 : 0;
        c.echo_ms = std::clamp(int(std::lround(v[EchoMs])), 1, 255);
        c.modulation = v[Modulation] > 0.5f;
        c.ref_sag_ohms = v[RefSag] > 0.5f ? kRefSagOhms : 0.0;
        return c;
    }

    sst282::Proms proms_;
    bool known_ = false;
    std::unique_ptr<sst282::Machine> m_;
    kit::RateBridgeT<32> bridge_;
    kit::Mailbox<sst282::Controls> ctls_;
    sst282::Controls ctl_tmp_;   // audio thread
    mutable std::atomic<int> peak_{-1};  // audio -> panel: the highest peak-LED level since the panel read it
    sst282::Controls ctl_;       // control thread
    std::vector<float> v_;

    // the panel (control thread; panel() is const but runs there too)
    using Clock = std::chrono::steady_clock;
    void set_from_panel(int param, float value) const { panel_.ask(param, value, v_); }
    float cur(int param) const { return panel_.cur(param, v_); }
    mutable kit::PanelSettings panel_;   // what the keys asked for (kit: panel.hpp)
    mutable Clock::time_point peak_until_[4];
    bool two_decay_keys_ = false;
    bool push_to_set_ = false;
    float echo_pot_ = 100.0f;
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string&, std::string* err) {
    if (!roms.complete()) {
        *err = "PROMs missing";
        return nullptr;
    }
    auto m = std::make_unique<Sst282Machine>();
    if (!m->boot(roms, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon SST-282";
    i.state_tag = "SST282KIT";
    i.settings_name = "ReflecticonSST282";
    i.rom_env = "SST282_ROMPATH";
    i.inputs = 1;
    i.tail_seconds = 10;
    i.own_mix = true;   // the unit mixes direct and the taps itself (DIRECT, the tap pots, MIXED/DRY)
    using K = kit::Param;
    std::vector<std::string> programs(std::begin(kProgramNames), std::end(kProgramNames));
    i.params = {
        {"inputLevel", "Input level", K::Float, 0, 1, 1, {}, ""},
        {"lfCut", "LF cut", K::Float, 0, 1, 0, {}, ""},
        {"hfCut", "HF cut", K::Float, 0, 1, 0, {}, ""},
        {"direct", "Direct", K::Float, 0, 1, 0, {}, ""},
        {"taps12", "Taps 1&2", K::Float, 0, 1, 1, {}, ""},
        {"taps34", "Taps 3&4", K::Float, 0, 1, 1, {}, ""},
        {"taps56", "Taps 5&6", K::Float, 0, 1, 1, {}, ""},
        {"taps78", "Taps 7&8", K::Float, 0, 1, 1, {}, ""},
        {"feedback", "Feedback", K::Float, 0, 1, 0.75f, {}, ""},
        {"mixed", "Mixed", K::Bool, 0, 1, 1, {}, ""},
        {"mode", "Feedback from", K::Choice, 0, 1, 0, {"Reverb", "Echo"}, ""},
        {"program", "Program", K::Choice, 0, 15, 0, programs, ""},
        {"decay", "Reverb program", K::Choice, 0, 1, 0, {"Medium", "Long"}, ""},
        {"echoMs", "Echo delay", K::Float, 1, 255, 100, {}, "ms"},
        {"modulation", "Modulation", K::Bool, 0, 1, 1, {}, ""},
        {"refSag", "Converter sag", K::Bool, 0, 1, 0, {}, ""},
    };
    kit::group(i.params, "Programs", {{"program", "Program"}, {"decay", "Reverb program"}, {"feedback", "Feedback"},
                                      {"mode", "Feedback from"}, {"echoMs", "Echo delay"}});
    kit::group(i.params, "Audition delay mixer", {{"taps12", "Taps 1&2"}, {"taps34", "Taps 3&4"}, {"taps56", "Taps 5&6"},
                                                  {"taps78", "Taps 7&8"}, {"mixed", "Mixed"}});
    kit::group(i.params, "In / Out", {{"inputLevel", "Input level"}, {"direct", "Direct"}, {"lfCut", "LF cut"}, {"hfCut", "HF cut"}});
    kit::group(i.params, "Unit", {{"modulation", "Modulation"}, {"refSag", "Converter sag"}});
    i.groups = {"Programs", "Audition delay mixer", "In / Out", "Unit"};
    kit::tempo_sync(i.params, {"echoMs"});
    i.panel = sst282_layout();
    kit::describe(i.params, {
        {"inputLevel", "Input level into the unit (the panel's INPUT LEVEL). Watch the peak LEDs: the converter clips above 0."},
        {"lfCut", "Cuts the lows, in the reverb loop as well: lower settings thin the tail out."},
        {"hfCut", "Cuts the highs, in the reverb loop as well: higher settings darken the tail."},
        {"direct", "The dry signal in the unit's own output mix. 0 for the effect alone, as on an aux send."},
        {"taps12", "Level of audition taps 1 and 2 (left and right): the program's early reflections, which also carry the reverb."},
        {"taps34", "Level of audition taps 3 and 4."},
        {"taps56", "Level of audition taps 5 and 6."},
        {"taps78", "Level of audition taps 7 and 8."},
        {"feedback", "Reverb or echo feedback: how long the tail lasts. Most of the range is in the top quarter of the knob, as on the unit (R25 loads the pot)."},
        {"mixed", "MIXED: the audition taps in the output with the direct signal. Off (DRY): the direct signal only."},
        {"mode", "Feedback from the 15-tap reverb, or from the single echo tap (Echo delay)."},
        {"program", "The audition delay program: where the eight taps you hear sit. Rooms and combs on the first row, delay clusters and space repeats on the second."},
        {"decay", "The reverb program button: one of two sets of 15 reverb taps. Which one the panel calls LONG is a guess."},
        {"echoMs", "Echo delay time in echo mode. On the unit it is set with the pot while PUSH TO SET is held."},
        {"modulation", "Slow delay modulation that smooths the reverb (a jumper inside the unit removes it)."},
        {"refSag", "The converter's reference sagging through R12 on the louder steps: likely real, slightly grittier."},
    });
    // MOM-1 U35 (74S471, tap delays) and ADS-1 U19 (74S288, modulation gating): the binary images, or
    // the text dumps they were published as (obsoletetechnology, 2017).
    i.roms = {
        // text dump sizes: as published (LF line ends), with CR LF, and each without the last line end
        {"U35 delay PROM (0012-1)", {256, 16018, 16274, 16017, 16272},
         {{kU35Sha, "0012-1"}, {"2073cae7268e495fc0269b3381a70e0969791ea4dec3e129d1d8f47ed9c205fb", "0012-1 (text dump)"}},
         {"U35", "12_1", "0012"}},
        {"U19 modulation PROM (0002-7)", {32, 1974, 2006, 1973, 2004},
         {{kU19Sha, "0002-7"}, {"bcd7e14a5b70b914c0cd2a17ce0ee50efbec2cf898407f8be60ab774a1e9ba40", "0002-7 (text dump)"}},
         {"U19", "2_7", "0002", "288"}},
    };
    i.about = "An emulation of a 1981 digital reverb and delay from its schematics and PROM tables. Bring your own "
              "PROM images (U35 and U19, binary or the published text dumps). Not affiliated with or endorsed by the maker.";
    return i;
}

std::vector<float> Sst282Machine::defaults() {
    std::vector<float> v;
    for (auto& p : make_info().params) v.push_back(p.def);
    return v;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace sst282plug
