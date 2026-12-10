#include "sp2016_machine.hpp"
#include "../core/sp2016.hpp"
#include "sp2016_panel.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/meter.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <memory>

namespace sp2016plug {
namespace {

// The program ROMs, one slot each, in this order; a program names its ROM file (ProgramDef::rom).
struct RomRow {
    const char* file;    // the name the core's program table uses
    const char* role;
    const char* sha256;
    const char* hint;    // a substring of the file name
};
const RomRow kRoms[] = {
    {"Room Reverb Plate Reverb.bin", "Room / Plate Reverb ROM",
     "4b60d774290b68ece9398647b7e0c5bb8fbfc73347a058c5b0aff615056b6a1a", "plate reverb"},
    {"Hi density plate.bin", "Hi Density Plate ROM",
     "4e3fdaf76ba65559ee43b9644adc05ab54c32322d82a93706b2bdc411173d5fe", "density"},
    {"Stereo Room.bin", "Stereo Room ROM",
     "ce18259e9add25ffbb5d08f7eb48fd8c32bb1eb6cbad63dba8c10f1a8a495f59", "stereo room"},
    {"Gated Reverb.bin", "Gated Reverb ROM",
     "5fbd6eb57c61be7885eda74a77900dc13a236e81e4227e98643182db802ecfab", "gated"},
    {"RMX Simulation plus.bin", "RMX Simulation + ROM",
     "b0f09935ed97535d8bf3df664dcc5b55c179072a9326f8400dc7261e7c079a7c", "rmx"},
    {"Multi tap delay.bin", "Multi Tap Delay ROM",
     "0f8327f64c034fbcb7718930a3e69e622de1da64d10d0910c7cc550033ed536a", "multi tap"},
    {"Generic Reverb General Programs.bin", "Generic Reverb ROM",
     "e4d09f97944067fa9dcfbb19cfd52597621dbecaace83e7ad1a9a1663b6d6c3c", "generic"},
};
constexpr int kNumRoms = int(sizeof kRoms / sizeof kRoms[0]);

// Parameter id prefixes, one per program in sp::programs() order.
const char* const kPrefix[] = {"room", "plate", "hdPlate", "stRoom", "gated", "rmx", "multiTap", "generic"};

// What the unit's display shows for each decay step, in seconds (the ROM's own lookup, decoded by
// the SP2016 project's tools/decay_display.py; note 2026-11-29-1932 there). Indexed by program.
const std::vector<double> kDecayShown[] = {
    {0.2, 0.6, 1, 1.5, 2, 2.5, 3, 3.5, 4, 5, 7, 10},
    {0.2, 0.6, 1, 1.5, 2, 2.5, 3, 3.5, 4, 5, 7, 10},
    {0.2, 0.4, 0.6, 0.8, 1, 1.5, 2, 2.5, 3, 3.5, 4, 5, 7, 10, 15, 25, 50, 100},
    {0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1, 1.2, 1.4, 1.6, 1.8, 2, 2.2, 2.4, 2.6,
     2.8, 3, 3.2, 3.4, 3.6, 3.8, 4, 4, 4.5, 5, 6, 7, 8, 9, 10, 15, 30},
    {0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8, 0.9, 1, 1.2, 1.4, 1.6, 1.8, 2, 2.2, 2.4, 2.6,
     2.8, 3, 3.2, 3.4, 3.6, 3.8, 4, 4, 4.5, 5, 6, 7, 8, 9, 9.9},
    {},
    {},
    // Generic Reverb: its table at 0x99f read as tenths of a second (its display call is not decoded)
    {0.1, 0.2, 0.3, 0.4, 0.6, 0.8, 1, 1.5, 2, 2.5, 3, 3.5, 4, 5, 6, 8, 10},
};

// The wet output is quiet (peaks about 0.2 for a 0.7 input): this brings it near the input's level
// with the output faders at unity.
constexpr double kMakeup = 4.0;
// The faders: 0 = OFF, 1 = MAX. Their taper is unknown; gain = (position / 0.75)^2, so 0.75 is unity
// and MAX is +5 dB.
constexpr float kUnity = 0.75f;
inline float fader_gain(float v) {
    const float x = std::clamp(v, 0.0f, 1.0f) / kUnity;
    return x * x;
}

// The factory program codes the owner's manual gives (DEFINE on a program name); -1 = not listed.
const char* const kCode[] = {"F10", "F20", "", "F08", "F06", "", "F24", "F26"};   // Gated: its program sheet
// The STATUS lamp's input mode per program (the manual and Gated Reverb's sheet; Stereo Room follows its knob,
// Multi Tap runs with stereo input).
const bool kMonoLamp[] = {true, true, true, false, true, true, false, false};

std::string camel(const char* name) {
    std::string s;
    bool up = true;
    for (const char* c = name; *c; c++) {
        if (*c == '-') continue;   // "Pre-delay" -> Predelay
        if (*c == ' ') { up = true; continue; }
        s += up ? char(std::toupper(*c)) : *c;
        up = false;
    }
    return s;
}

std::string fmt(const char* f, double v) {
    char b[48];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

std::string upper(std::string s) {
    for (auto& c : s) c = char(std::toupper(c));
    return s;
}

// Display cells a string takes: a '.' after a character lights its decimal point and takes none.
int cells(const std::string& s) {
    int n = 0;
    for (size_t i = 0; i < s.size(); i++)
        if (!(s[i] == '.' && i > 0 && s[i - 1] != '.')) n++;
    return n;
}
// The first `n` cells of a string, padded with spaces to n cells.
std::string fit(const std::string& s, int n) {
    std::string o;
    int c = 0;
    for (size_t i = 0; i < s.size(); i++) {
        const bool dot = s[i] == '.' && i > 0 && s[i - 1] != '.';
        if (!dot && c == n) break;
        o += s[i];
        if (!dot) c++;
    }
    return o + std::string(size_t(n - c), ' ');
}

// Where everything is in the parameter table: the program, every program's knobs, then the unit's
// own mix (input, output and mix faders per channel) and the softkey functions.
enum Tail { In1, In2, Out1, Out2, Mix1, Mix2, InputOff, ReverbClear, NumTail };

// Knobs the plugin leaves out: Stereo Room's room size is in the ROM's table, but its handler's value
// is never read and the manual lists no such parameter for the program (it belongs to Generic Reverb,
// whose parameters the manual gives as Stereo Room's plus ROOM SIZE). It stays at its default.
bool hidden(int p, int j) {
    return p == 3 && std::string(sp::programs()[size_t(p)].knobs[size_t(j)].name) == "Room size";
}

struct Table {
    std::vector<std::vector<int>> slot;   // per program, per knob: its parameter index, or -1 (hidden)
    int tail = 0;                         // index of In1
    int count = 0;
    Table() {
        int i = 1;   // 0 = program
        const auto& P = sp::programs();
        for (size_t p = 0; p < P.size(); p++) {
            slot.emplace_back();
            for (size_t j = 0; j < P[p].knobs.size(); j++) slot.back().push_back(hidden(int(p), int(j)) ? -1 : i++);
        }
        tail = i;
        count = i + NumTail;
    }
    int at(Tail t) const { return tail + int(t); }
    int knob(int p, int j) const { return slot[size_t(p)][size_t(j)]; }
};
const Table& table() {
    static const Table t;
    return t;
}

int rom_slot(const sp::ProgramDef& d) {
    for (int i = 0; i < kNumRoms; i++)
        if (std::string(kRoms[i].file) == d.rom) return i;
    return -1;
}

// A softkey's pair of commands: the one shown while the setting is off, and while it is on.
struct Softkey {
    Tail param;
    const char* off_cmd;   // available (and shown) while the setting is off
    const char* on_cmd;
};
std::vector<Softkey> softkeys(int program) {
    std::vector<Softkey> k = {{InputOff, "DISABLE INPUT", "ENABLE INPUT"}};
    if (program == 3 || program == 4)   // Stereo Room (the manual), Gated Reverb (its sheet)
        k.push_back({ReverbClear, "CLEAR REVERB", "RESUME REVERB"});
    return k;
}

class Sp2016Machine final : public kit::Machine {
public:
    ~Sp2016Machine() override {
        delete pending_.load();
        delete retired_.load();
        delete cur_;
    }

    bool boot(const kit::RomSet& roms, std::string* err) {
        for (int i = 0; i < kNumRoms; i++)
            if (!roms_[i].parse(roms.bytes(size_t(i)))) {
                *err = std::string(kRoms[i].role) + ": not an SP2016 program ROM";
                return false;
            }
        m_ = std::make_unique<sp::Machine>();
        auto s = build(0, sp::default_knobs(0), err);
        if (!s) return false;
        cur_ = s.release();
        m_->use(cur_, true);
        prog_ = 0, knobs_ = cur_->knobs;
        return true;
    }

    void prepare(int host_rate, int max_block) override {
        bridge_.setup(host_rate, max_block, long(sp::FS), 1, 0.0, 2);
        block_ = std::max(1, max_block);
        for (auto& b : in_) b.assign(size_t(block_), 0.0f);
        for (auto& b : wet_) b.assign(size_t(block_), 0.0f);
        // the dry signal, delayed as the wet one is, so the MIX faders blend them in time
        dry_len_ = int(bridge_.latency()) + 1;
        for (auto& d : dry_) d.assign(size_t(dry_len_), 0.0f);
        dry_at_ = 0;
    }
    long latency() const override { return bridge_.latency(); }
    bool live_readouts() const override { return false; }

    void set_params(const std::vector<float>& v) override {
        const Table& t = table();
        if (int(v.size()) < t.count) return;
        v_ = v;
        panel_.host_set(v_);
        const auto& P = sp::programs();
        const int p = std::clamp(int(std::lround(v[0])), 0, int(P.size()) - 1);
        std::vector<int> k;
        for (size_t j = 0; j < P[size_t(p)].knobs.size(); j++) {
            const int at = t.knob(p, int(j));
            k.push_back(at < 0 ? P[size_t(p)].knobs[j].def : int(std::lround(v[size_t(at)])));
        }
        Levels lv;
        for (int c = 0; c < 2; c++) {
            lv.in[c] = fader_gain(v[size_t(t.at(Tail(In1 + c)))]);
            lv.out[c] = fader_gain(v[size_t(t.at(Tail(Out1 + c)))]);
            lv.mix[c] = std::clamp(v[size_t(t.at(Tail(Mix1 + c)))], 0.0f, 1.0f);
        }
        lv.input_off = v[size_t(t.at(InputOff))] > 0.5f;
        lv.clear = v[size_t(t.at(ReverbClear))] > 0.5f && (p == 3 || p == 4);
        levels_.post(lv);
        if (p != prog_) pidx_ = 0;
        if (p == prog_ && k == knobs_) return;
        std::string err;
        auto s = build(p, k, &err);
        if (!s) return;   // keeps the last setup (a ROM handler failing is not expected for in-range knobs)
        prog_ = p, knobs_ = s->knobs;
        post(std::move(s));
    }

    kit::Readouts readouts() const override {
        const Table& t = table();
        kit::Readouts o;
        o.param.assign(size_t(t.count), "");
        if (prog_ < 0 || int(v_.size()) < t.count) return o;
        const sp::ProgramDef& d = sp::programs()[size_t(prog_)];
        o.param[0] = d.name;
        for (size_t j = 0; j < d.knobs.size(); j++)
            if (t.knob(prog_, int(j)) >= 0) o.param[size_t(t.knob(prog_, int(j)))] = knob_text(prog_, int(j), knobs_[j]);
        for (int c = 0; c < 2; c++) {
            auto db = [](float g) { return g <= 1e-6f ? std::string("off") : fmt("%+.1f dB", 20.0 * std::log10(g)); };
            o.param[size_t(t.at(Tail(In1 + c)))] = db(fader_gain(v_[size_t(t.at(Tail(In1 + c)))]));
            o.param[size_t(t.at(Tail(Out1 + c)))] = db(fader_gain(v_[size_t(t.at(Tail(Out1 + c)))]));
            o.param[size_t(t.at(Tail(Mix1 + c)))] = fmt("%.0f%% effect", 100.0 * std::clamp(double(v_[size_t(t.at(Tail(Mix1 + c)))]), 0.0, 1.0));
        }
        o.param[size_t(t.at(InputOff))] = v_[size_t(t.at(InputOff))] > 0.5f ? "input disabled" : "input enabled";
        if (prog_ == 3 || prog_ == 4) o.param[size_t(t.at(ReverbClear))] = v_[size_t(t.at(ReverbClear))] > 0.5f ? "cleared (held)" : "running";
        o.status = status(prog_);
        o.panel = std::string(d.name);
        for (size_t j = 0; j < d.knobs.size(); j++)
            if (t.knob(prog_, int(j)) >= 0) o.panel += std::string("   ") + d.knobs[j].name + " " + knob_text(prog_, int(j), knobs_[j]);
        return o;
    }

    // The unit's programs at settings picked off their decay displays (ours: the unit's own memories
    // are not modelled). Each sets the program, its knobs and the effect share of both MIX faders;
    // the rest stay at their defaults.
    std::vector<kit::Preset> presets() const override {
        struct Row {
            const char* name;
            int program;
            std::vector<int> knobs;   // that program's, in the ROM's order (hidden ones skipped when set)
            float mix;                // effect, %
        };
        const std::vector<Row> rows = {
            {"Small room 0.6 s", 0, {1, 0, 4}, 25},
            {"Room 2 s", 0, {4, 390, 4}, 25},
            {"Plate 1.5 s", 1, {3, 0}, 25},
            {"Plate 3 s", 1, {6, 780}, 25},
            {"Dense plate 4 s", 2, {10, 400}, 25},
            {"Huge plate 15 s", 2, {14, 0}, 30},
            {"Stereo room 1.4 s", 3, {10, 9, 4, 12, 4, 4, 4, 8, 2, 0}, 25},
            {"Stereo hall 3.4 s", 3, {20, 9, 4, 40, 4, 4, 4, 8, 2, 0}, 25},
            {"Dark hall 5 s", 3, {26, 9, 4, 30, 2, 4, 2, 4, 2, 0}, 25},
            {"Gated snare 4 s", 4, {50, 75, 50, 23, 1, 4, 4, 6, 14}, 30},   // the program sheet's defaults
            {"Long gate 2.6 s", 4, {35, 75, 30, 16, 1, 4, 4, 4, 8}, 30},
            {"Generic hall 4 s", 7, {12, 5, 6, 10, 4, 5, 2, 14}, 25},
            {"RMX reverse", 5, {6, 0, 39, 0}, 30},
            {"RMX nonlin", 5, {12, 0, 39, 1}, 30},
            {"RMX natural", 5, {16, 0, 39, 2}, 30},
            {"Multi tap", 6, {}, 30},
        };
        const Table& t = table();
        std::vector<float> def;
        for (auto& p : make_info_params()) def.push_back(p.def);
        std::vector<kit::Preset> out;
        for (const Row& r : rows) {
            kit::Preset p;
            p.name = r.name;
            p.values = def;
            p.values[0] = float(r.program);
            for (size_t j = 0; j < r.knobs.size(); j++)
                if (t.knob(r.program, int(j)) >= 0) p.values[size_t(t.knob(r.program, int(j)))] = float(r.knobs[j]);
            p.values[size_t(t.at(Mix1))] = p.values[size_t(t.at(Mix2))] = r.mix / 100.0f;
            out.push_back(std::move(p));
        }
        return out;
    }

    // ---- hardware panel (sp2016_panel.hpp): the keys, slider and display as the manual describes ----
    bool adopt_through_params() const override { return true; }

    void panel_key(int id, bool down) override {
        if (id == KeyMonitor) {   // the meters to the outputs for 10 s; a second press goes back
            if (down) {
                const auto now = Clock::now();
                monitor_until_ = now < monitor_until_ ? Clock::time_point{}
                                                      : now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kMonitorSeconds));
            }
            return;
        }
        if (int(v_.size()) < table().count) return;
        if (id == KeyDefine) {
            define_ = down;
            return;
        }
        if (!down) return;
        const int N = int(sp::programs().size()), active = active_program();
        const int step = define_ ? -1 : 1;   // DEFINE + a mode key steps backwards
        switch (id) {
        case KeyProgram:
            if (mode_ != Mode::Program) mode_ = Mode::Program, browse_ = active;
            else browse_ = (browse_ + step + N) % N;
            break;
        case KeyParameter: {
            const int n = int(sp::programs()[size_t(active)].knobs.size());
            if (mode_ != Mode::Parameter) mode_ = Mode::Parameter;
            else if (n > 0) pidx_ = (pidx_ + step + n) % n;
            if (n > 0) pidx_ = std::clamp(pidx_, 0, n - 1);
            for (int tries = 0; n > 0 && tries < n && hidden(active, pidx_); tries++) pidx_ = (pidx_ + step + n) % n;
            break;
        }
        case KeyCommand: {
            const int n = int(softkeys(active).size());
            if (mode_ != Mode::Command) mode_ = Mode::Command, cmd_ = std::min(ready_, n - 1);
            else cmd_ = (cmd_ + step + n) % n;
            break;
        }
        case KeyExecute:
            if (mode_ == Mode::Program && browse_ != active) {
                ask(0, float(browse_));
                pidx_ = 0, ready_ = 0;
            } else if (mode_ == Mode::Command) {
                ready_ = cmd_;
            }
            break;
        case KeySoft: {   // the ready command happens, and its pair's other command is shown, ready next
            const auto ks = softkeys(active);
            const Softkey& k = ks[size_t(std::clamp(ready_, 0, int(ks.size()) - 1))];
            const int prm = table().at(k.param);
            ask(prm, cur(prm) > 0.5f ? 0.0f : 1.0f);
            mode_ = Mode::Command, cmd_ = ready_;
            break;
        }
        default: break;
        }
    }

    void panel_input(int id, float value) override {
        if (id != InputAdjust) return;
        const bool first = !adjust_seen_;
        adjust_seen_ = true;
        adjust_ = std::clamp(value, 0.0f, 1.0f);
        if (first || int(v_.size()) < table().count) return;   // the value at boot: no move yet
        const int active = active_program();
        if (mode_ == Mode::Program) {
            browse_ = int(std::lround(adjust_ * float(sp::programs().size() - 1)));
        } else if (mode_ == Mode::Command) {
            const int n = int(softkeys(active).size());
            cmd_ = std::clamp(int(adjust_ * float(n)), 0, n - 1);
        } else if (mode_ == Mode::Parameter) {
            const sp::ProgramDef& d = sp::programs()[size_t(active)];
            if (d.knobs.empty()) return;
            const sp::Knob& k = d.knobs[size_t(pidx_)];
            if (k.hi - k.lo <= kAbsoluteSteps)   // a short range follows the slider one for one
                ask(table().knob(active, pidx_), float(k.lo + std::lround(adjust_ * float(k.hi - k.lo))));
        }
    }

    kit::PanelState panel() const override {
        kit::PanelState s;
        const Table& t = table();
        if (int(v_.size()) < t.count || !m_) return s;
        s.valid = true;
        const auto now = Clock::now();
        const double dt = tick_ == Clock::time_point{} ? 0.0 : std::min(0.2, std::chrono::duration<double>(now - tick_).count());
        tick_ = now;
        const bool blink = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 500 < 250;
        const int active = active_program();
        const sp::ProgramDef& d = sp::programs()[size_t(active)];
        s.leds.assign(NumSpLeds, 0);
        // the slider on a wide range: outside the middle third it counts, faster further out
        int dir = 0;
        if (mode_ == Mode::Parameter && !d.knobs.empty()) {
            const sp::Knob& k = d.knobs[size_t(pidx_)];
            const float off = adjust_ - 0.5f;
            if (k.hi - k.lo > kAbsoluteSteps && std::fabs(off) > 1.0f / 6.0f) {
                dir = off > 0 ? 1 : -1;
                const double x = (std::fabs(off) - 1.0 / 6.0) / (1.0 / 3.0);   // 0 at the dead band's edge, 1 at the end
                const double rate = std::max(2.0, x * x * double(k.hi - k.lo) / 1.5);   // steps per second
                count_ += dir * rate * dt;
                const int whole = int(count_);
                if (whole != 0) {
                    count_ -= whole;
                    const int prm = t.knob(active, pidx_);
                    ask(prm, float(std::clamp(int(std::lround(cur(prm))) + whole, k.lo, k.hi)));
                }
            } else {
                count_ = 0;
            }
        }
        s.leds[LedMinus] = dir < 0 ? 255 : 0;
        s.leds[LedPlus] = dir > 0 ? 255 : 0;
        // the display
        std::string text;
        if (define_) text = define_text(active);
        else if (mode_ == Mode::Program) text = upper(sp::programs()[size_t(browse_)].name);
        else if (mode_ == Mode::Parameter) text = d.knobs.empty() ? std::string("NO PARAMETERS") : param_display(active, pidx_, int(std::lround(cur(t.knob(active, pidx_)))));
        else {
            const auto ks = softkeys(active);
            const Softkey& k = ks[size_t(std::clamp(cmd_, 0, int(ks.size()) - 1))];
            text = cur(t.at(k.param)) > 0.5f ? k.on_cmd : k.off_cmd;
        }
        s.alpha = fit(text, kDisplayChars);
        s.alpha.resize(kDisplayRoom, ' ');
        // the mode lights: PROGRAM flashes while the display shows a program that is not the active one
        s.leds[LedCommand] = mode_ == Mode::Command ? 255 : 0;
        s.leds[LedProgram] = mode_ == Mode::Program ? (browse_ != active && !blink ? 0 : 255) : 0;
        s.leds[LedParameter] = mode_ == Mode::Parameter ? 255 : 0;
        // the SOFT KEY triangle: flashing while the command shown is the one the key will do
        if (mode_ == Mode::Command) s.leds[LedSoftTri] = cmd_ == ready_ ? (blink ? 255 : 0) : 255;
        s.leds[LedDefineTri] = define_ ? 255 : 0;
        // status: the input mode and bandwidth
        bool mono = kMonoLamp[size_t(active)];
        for (size_t j = 0; j < d.knobs.size(); j++)
            if (std::string(d.knobs[j].name) == "Mono input" && t.knob(active, int(j)) >= 0 && cur(t.knob(active, int(j))) > 0.5f) mono = true;
        s.leds[mono ? LedMono : LedStereo] = 255;
        s.leds[Led16k] = 255;
        // the meters: each input's peak after its fader (or for 10 s after MONITOR the output's), falling 20 dB/s
        const bool monitor = now < monitor_until_;
        for (int c = 0; c < 2; c++) {
            const float in_db = meter_in_[c].level_db(), out_db = meter_out_[c].level_db();   // both looked at: both current
            const float db = monitor ? out_db : in_db;
            for (int i = 0; i < NumMeterLeds; i++) s.leds[size_t((c ? LedMeter2 : LedMeter1) + i)] = db >= kMeterDb[i] ? 255 : 0;
        }
        // OVERFLOW: an input past full scale, where the bus saturates; held 150 ms so a single over shows
        const uint32_t ov = overs_.load(std::memory_order_relaxed);
        if (ov != overs_seen_) overs_seen_ = ov, over_at_ = now;
        s.leds[LedOverflow] = over_at_ != Clock::time_point{} && now - over_at_ < std::chrono::milliseconds(150) ? 255 : 0;
        panel_.report(s, size_t(t.count));
        return s;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        if (!bridge_.ready() || !m_ || in_[0].empty()) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        // a new setup from the control thread, once the last one it replaced has been collected
        if (!retired_.load(std::memory_order_acquire)) {
            if (sp::Setup* s = pending_.exchange(nullptr, std::memory_order_acq_rel)) {
                m_->use(s, s->program != cur_->program);   // a program change starts from silence
                retired_.store(cur_, std::memory_order_release);
                cur_ = s;
            }
        }
        Levels lv;
        if (levels_.take(lv)) target_ = lv;
        if (target_.clear && !cleared_) m_->clear();   // CLEAR REVERB: the memory silenced, the input held off
        cleared_ = target_.clear;
        const bool mute_in = target_.input_off || target_.clear;
        sp::Machine* m = m_.get();
        for (int at = 0; at < n; at += block_) {
            const int k = std::min(block_, n - at);
            float peak[2] = {0, 0};
            for (int c = 0; c < 2; c++) {
                const float* src = in[c] ? in[c] + at : nullptr;
                const float g0 = now_.in[c], g1 = target_.in[c];
                for (int i = 0; i < k; i++) {
                    const float x = (src ? src[i] : 0.0f) * (g0 + (g1 - g0) * float(i + 1) / float(k));
                    in_[c][size_t(i)] = x;
                    peak[c] = std::max(peak[c], std::fabs(x));
                }
            }
            for (int c = 0; c < 2; c++) meter_in_[c].note(peak[c]);
            if (peak[0] >= 1.0f || peak[1] >= 1.0f) overs_.fetch_add(1, std::memory_order_relaxed);
            // the processor's input (DISABLE INPUT and CLEAR REVERB shut it; the dry path stays)
            if (mute_in) {
                std::fill(wet_[0].begin(), wet_[0].begin() + k, 0.0f);
                const float* z[2] = {wet_[0].data(), wet_[0].data()};
                bridge_.process(z, wet_[0].data(), wet_[1].data(), k, [m](const float* const* x, float* l, float* r, int count) {
                    m->process(x[0], x[1], l, r, count);
                });
            } else {
                const float* x2[2] = {in_[0].data(), in_[1].data()};
                bridge_.process(x2, wet_[0].data(), wet_[1].data(), k, [m](const float* const* x, float* l, float* r, int count) {
                    m->process(x[0], x[1], l, r, count);
                });
            }
            float* out[2] = {out_l + at, out_r + at};
            for (int c = 0; c < 2; c++) {
                const float o0 = now_.out[c], o1 = target_.out[c], m0 = now_.mix[c], m1 = target_.mix[c];
                for (int i = 0; i < k; i++) {
                    const float f = float(i + 1) / float(k);
                    const int w = (dry_at_ + i) % dry_len_;
                    const float dry = dry_[c][size_t(w)];
                    dry_[c][size_t(w)] = in_[c][size_t(i)];
                    const float mix = m0 + (m1 - m0) * f, g = o0 + (o1 - o0) * f;
                    out[c][i] = g * (mix * float(kMakeup) * wet_[c][size_t(i)] + (1.0f - mix) * dry);
                }
                meter_out_[c].note(out[c], k);
            }
            dry_at_ = (dry_at_ + k) % dry_len_;
            now_ = target_;
        }
    }

    static std::vector<kit::Param> make_info_params();

private:
    enum class Mode { Program, Parameter, Command };
    static constexpr int kAbsoluteSteps = 40;   // a wider range is set by rate, as the manual's pre-delay
    using Clock = std::chrono::steady_clock;

    struct Levels {   // control -> audio
        float in[2] = {1, 1}, out[2] = {1, 1}, mix[2] = {1, 1};
        bool input_off = false, clear = false;
    };
    std::unique_ptr<sp::Setup> build(int p, const std::vector<int>& knobs, std::string* err) const {
        const int slot = rom_slot(sp::programs()[size_t(p)]);
        if (slot < 0) {
            *err = "no ROM for this program";
            return nullptr;
        }
        auto s = std::make_unique<sp::Setup>();
        if (!sp::build(roms_[slot], p, knobs, *s, *err)) return nullptr;
        return s;
    }

    // Control thread: hand a setup to the audio thread. Frees the one the audio thread last retired,
    // and one posted earlier that it never took.
    void post(std::unique_ptr<sp::Setup> s) {
        delete retired_.exchange(nullptr, std::memory_order_acq_rel);
        delete pending_.exchange(s.release(), std::memory_order_acq_rel);
    }

    // the panel's settings (kit::PanelSettings): asked by the keys and slider, taken back in set_params()
    void ask(int param, float value) const { panel_.ask(param, value, v_); }
    float cur(int param) const { return panel_.cur(param, v_); }
    int active_program() const { return std::clamp(int(std::lround(cur(0))), 0, int(sp::programs().size()) - 1); }

    static double decay_shown(int p, int v) {
        const auto& t = kDecayShown[p];
        return t.empty() ? 0.0 : t[size_t(std::clamp(v, 0, int(t.size()) - 1))];
    }

    // Pre-delay in ms, by the knob's unit: samples at the machine rate, or steps of 40 samples.
    static double predelay_ms(const sp::Knob& k, int v) {
        const std::string u = k.unit;
        if (u == "samples") return v * 1000.0 / sp::FS;
        if (u == "ms") return v * 40 * 1000.0 / sp::FS;
        return 0;
    }

    // The value in the units the unit shows. Stereo Room's from its manual page (note 2026-11-29-2008
    // in the SP2016 project): its ranges are the ROM's own step counts.
    static std::string knob_text(int p, int j, int v) {
        const sp::Knob& k = sp::programs()[size_t(p)].knobs[size_t(j)];
        const std::string name = k.name, unit = k.unit;
        if (name == "Decay" && unit == "rmx") return fmt("%.0f ms", (v + 2) * 25.0);
        if (name == "Decay") return fmt("%g s", decay_shown(p, v));
        if (p == 7 && name == "Pre-delay") return fmt("%.0f ms", 2.0 * v);   // Generic: 2 ms steps (the manual)
        if (p == 7 && name == "Room size") return fmt("%.0f", v + 1.0);       // 1-10 (the manual)
        if (p == 3 || p == 4 || p == 7) {   // Stereo Room, Gated and Generic share these displays (their ROMs' handlers)
            if (name == "Pre-delay") return fmt("%.0f ms", v + 1);
            if (name == "Low factor" || name == "High factor") return fmt("%+.0f", v - 8);
            if (name == "Low rolloff") return fmt("%.0f Hz", 50.0 + 50.0 * v);
            if (name == "High rolloff") return fmt("%.1f kHz", 1.0 + 0.5 * v);
            if (name == "Diffusion") return v == 0 ? "low" : v == 1 ? "medium" : "high";
            if (name == "Position") return fmt("step %.0f of 14 (front to rear)", v + 1);
        }
        if (p == 5 && name == "Diffusion") return fmt("%.0f", 2.0 * v);   // shown 0-98
        if (p == 5 && name == "Pre-delay") return fmt("%.0f ms", double(v / 39));   // the ROM: samples / 39
        if (p == 5 && name == "Program") return v == 0 ? "reverse" : v == 1 ? "nonlin" : "natural";
        if (p == 6) {   // Multi Tap Delay, as its ROM's handlers display them
            static const char* const env[] = {"exp decrease", "lin decrease", "flat", "lin increase", "exp increase", "triangular"};
            if (name == "Taps") return fmt("%.0f per channel", v + 1);
            if (name == "Last tap") return fmt("%.0f ms", (v + 2) * 5.0);
            if (name == "Envelope") return env[std::clamp(v, 0, 5)];
            if (name == "Spacing") return v == 5 ? "constant" : v < 5 ? fmt("decreasing %.0f", 5.0 - v) : fmt("increasing %.0f", v - 5.0);
            if (name.rfind("Pre-delay", 0) == 0) return fmt("%.0f ms", v * 5.0);
        }
        if (unit == "samples" || unit == "ms") return fmt("%.0f ms", predelay_ms(k, v));
        if (name == "Mono input") return v ? "mono (ch 1)" : "stereo";
        return fmt("%.0f", v);
    }

    // What the 16-character display shows for a parameter: its name and value, or for room
    // position the F * R line.
    static std::string param_display(int p, int j, int v) {
        const sp::Knob& k = sp::programs()[size_t(p)].knobs[size_t(j)];
        const std::string name = k.name;
        if (name == "Position") {
            std::string s = "F              R";
            const int span = std::max(1, k.hi - k.lo);
            s[size_t(1 + std::lround(13.0 * double(v - k.lo) / double(span)))] = '*';
            return s;
        }
        std::string label = name == "Decay"        ? "DECAY TIME"
                            : name == "High rolloff" ? "HI ROLLOFF"
                            : name == "Low rolloff"  ? "LO ROLLOFF"
                            : name == "Mono input"   ? "INPUT"
                                                     : upper(name);
        std::string val = upper(knob_text(p, j, v));
        if (name == "Decay" && std::string(k.unit) != "rmx") {
            const double sec = decay_shown(p, v);
            val = sec < 10 ? fmt("%.1fS", sec) : fmt("%.0fS", sec);
        }
        if (name == "Mono input") val = v ? "MONO" : "STEREO";
        for (size_t i = val.find(' '); i != std::string::npos; i = val.find(' ')) val.erase(i, 1);
        const int room = std::max(0, kDisplayChars - cells(val) - 1);
        if (cells(label) > room) label = fit(label, room);
        return label + std::string(size_t(std::max(0, kDisplayChars - cells(label) - cells(val))), ' ') + val;
    }

    // DEFINE: what the display holds, explained (the manual's wording where it gives one)
    std::string define_text(int active) const {
        if (mode_ == Mode::Program) {
            const std::string code = kCode[browse_];
            return code.empty() ? "PROGRAM NAME" : "PROGRAM NAME " + code;
        }
        if (mode_ == Mode::Command) return "SOFTKEY COMMAND";
        const auto& d = sp::programs()[size_t(active)];
        if (d.knobs.empty()) return "NO PARAMETERS";
        const std::string name = d.knobs[size_t(pidx_)].name, unit = d.knobs[size_t(pidx_)].unit;
        if (name == "Decay") return unit == "rmx" ? "DECAY IN MS" : "RT60 IN SECONDS";
        if (name == "Pre-delay") return "DELAY BEFORE REV";
        if (name == "Position") return "ROOM POSITION";
        if (name == "Low factor") return "LO FREQ SCALING";
        if (name == "High factor") return "HI FREQ SCALING";
        if (name == "Low rolloff" || name == "High rolloff") return "ROLLOFF POINT";
        if (name == "Diffusion") return "WALL TEXTURE";
        if (name == "Mono input") return "STEREO OR MONO";
        // the ROMs' own legends
        if (name == "Gate attack" || name == "Gate release") return "0<SLOW---FAST>99";
        if (name == "Threshold") return "GATE THRESHOLD";
        if (name == "Taps") return "TAPS PER CHANNEL";
        if (name == "Envelope") return "ENVELOPE SHAPE";
        if (name == "Spacing") return "TYPE OF SPACING";
        if (name == "Pre-delay 1") return "1 PRE DELAY";
        if (name == "Pre-delay 2") return "2 PRE DELAY";
        return upper(name);
    }

    static std::string status(int p) {
        switch (p) {
        case 3: return "Room size is left out: it is in the ROM's table but its value is never read, and the manual lists no such control for this program.";
        case 4: return "The gate follows the ROM's own loop; how fast it steps and its level scale are assumed (no recording of the unit's gate exists).";
        case 7: return "No recording of this program exists to compare with; it runs the ROM's handlers. Decay labels read from its table.";
        case 6: return "Feedback stays at zero, and the last tap starts at 300 ms (shorter settings misbehave in this model).";
        default: return "";
        }
    }

    sp::Rom roms_[kNumRoms];
    std::unique_ptr<sp::Machine> m_;
    kit::RateBridgeT<32> bridge_;
    // the setup the audio thread runs (cur_), one waiting for it, and one it has finished with
    sp::Setup* cur_ = nullptr;                    // audio thread
    std::atomic<sp::Setup*> pending_{nullptr};    // control -> audio
    std::atomic<sp::Setup*> retired_{nullptr};    // audio -> control
    kit::Mailbox<Levels> levels_;
    // audio thread
    Levels target_, now_;
    bool cleared_ = false;
    int block_ = 0, dry_len_ = 1, dry_at_ = 0;
    std::array<std::vector<float>, 2> in_, wet_, dry_;
    kit::PeakMeter meter_in_[2], meter_out_[2];   // the meters: the inputs after their faders, the outputs
    std::atomic<uint32_t> overs_{0};               // blocks with an input past full scale (OVERFLOW)
    // control thread
    int prog_ = -1;
    std::vector<int> knobs_;
    std::vector<float> v_;
    mutable kit::PanelSettings panel_;
    Mode mode_ = Mode::Program;
    int browse_ = 0, pidx_ = 0, cmd_ = 0, ready_ = 0;
    bool define_ = false, adjust_seen_ = false;
    float adjust_ = 0.5f;
    mutable double count_ = 0;
    mutable Clock::time_point tick_;
    Clock::time_point monitor_until_{};   // MONITOR: the meters show the outputs until then
    mutable uint32_t overs_seen_ = 0;
    mutable Clock::time_point over_at_{};
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string&, std::string* err) {
    if (!roms.complete()) {
        *err = "program ROMs missing";
        return nullptr;
    }
    auto m = std::make_unique<Sp2016Machine>();
    if (!m->boot(roms, err)) return nullptr;
    return m;
}

std::vector<kit::Param> Sp2016Machine::make_info_params() {
    using K = kit::Param;
    const auto& P = sp::programs();
    std::vector<std::string> names;
    for (auto& p : P) names.push_back(p.name);
    std::vector<kit::Param> ps;
    ps.push_back({"program", "Program", K::Choice, 0, float(P.size() - 1), 0, names, ""});
    for (size_t i = 0; i < P.size(); i++)
        for (size_t j = 0; j < P[i].knobs.size(); j++) {
            if (hidden(int(i), int(j))) continue;
            const sp::Knob& k = P[i].knobs[j];
            const std::string name = k.name;
            K p{kPrefix[i] + camel(k.name), std::string(P[i].name) + " " + name, name == "Mono input" ? K::Bool : K::Int,
                float(k.lo), float(k.hi), float(k.def), {}, ""};
            ps.push_back(p);
        }
    ps.push_back({"input1", "Input level 1", K::Float, 0, 1, kUnity, {}, ""});
    ps.push_back({"input2", "Input level 2", K::Float, 0, 1, kUnity, {}, ""});
    ps.push_back({"output1", "Output level 1", K::Float, 0, 1, kUnity, {}, ""});
    ps.push_back({"output2", "Output level 2", K::Float, 0, 1, kUnity, {}, ""});
    ps.push_back({"mix1", "Mix 1", K::Float, 0, 1, 1, {}, ""});
    ps.push_back({"mix2", "Mix 2", K::Float, 0, 1, 1, {}, ""});
    ps.push_back({"inputOff", "Input disabled", K::Bool, 0, 1, 0, {}, ""});
    ps.push_back({"reverbClear", "Reverb cleared", K::Bool, 0, 1, 0, {}, ""});
    return ps;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon SP2016";
    i.state_tag = "SP2016KIT";
    i.settings_name = "ReflecticonSP2016";
    i.rom_env = "SP2016_ROMPATH";
    i.inputs = 2;
    i.hide_unused = true;   // the editor shows the running program's settings only
    i.tail_seconds = 60;   // fixed (shared/README.md, Tails): covers every decay step but the 100 s plate
    i.own_mix = true;      // the unit's own MIX faders blend effect and dry, per channel
    i.params = Sp2016Machine::make_info_params();
    // one box per program, its knobs under their own names
    const auto& P = sp::programs();
    for (auto& p : i.params) {
        for (size_t k = 0; k < P.size(); k++) {
            const std::string pre = kPrefix[k];
            if (p.id.compare(0, pre.size(), pre) == 0 && p.id.size() > pre.size() && std::isupper(p.id[pre.size()])) {
                p.group = P[k].name;
                p.short_name = p.name.substr(std::string(P[k].name).size() + 1);
                p.short_name[0] = char(std::toupper(p.short_name[0]));
            }
        }
    }
    int pos = 0;
    for (auto& p : i.params)
        if (!p.group.empty()) p.group_pos = pos++;
    kit::group(i.params, "Program", {{"program", "Program"}, {"inputOff", "Input disabled"}, {"reverbClear", "Reverb cleared"}});
    kit::group(i.params, "Levels", {{"input1", "Input 1"}, {"input2", "Input 2"}, {"output1", "Output 1"}, {"output2", "Output 2"},
                                    {"mix1", "Mix 1"}, {"mix2", "Mix 2"}});
    i.groups = {"Program", "Levels"};
    for (auto& p : P)
        if (!p.knobs.empty()) i.groups.push_back(p.name);
    for (auto& p : i.params) {
        if (p.id == "program")
            p.help = "The program: the unit ran one program ROM at a time. Changing it starts from silence.";
        else if (p.id == "input1" || p.id == "input2")
            p.help = "The input fader, before the converter (unity at three quarters, as drawn here; the taper is unknown).";
        else if (p.id == "output1" || p.id == "output2")
            p.help = "The output fader (unity at three quarters).";
        else if (p.id == "mix1" || p.id == "mix2")
            p.help = "The channel's blend: effect at the top, the dry input at the bottom.";
        else if (p.id == "inputOff")
            p.help = "The SOFT KEY's DISABLE INPUT: the processor hears nothing and the reverb rings out. The dry path stays.";
        else if (p.id == "reverbClear")
            p.help = "Stereo Room's CLEAR REVERB: the reverb memory silenced and held so until RESUME REVERB.";
        else if (p.short_name == "Decay")
            p.help = "Reverb time, in the steps the unit offers; the readout is what its display showed.";
        else if (p.short_name == "Pre-delay")
            p.help = "Delay before the reverb starts.";
        else if (p.short_name == "Mono input")
            p.help = "Mono: the processor hears channel 1 only.";
        else if (!p.group.empty())
            p.help = "The program's own control, in the unit's steps. Only the selected program's controls do anything.";
    }
    i.panel = sp2016_layout();
    for (int r = 0; r < kNumRoms; r++)
        i.roms.push_back({kRoms[r].role, {4096}, {{kRoms[r].sha256, kRoms[r].file}}, {kRoms[r].hint}});
    i.about = "An emulation of a 1980s digital effects processor, running its own program ROMs. Bring your own "
              "program ROM images (4 KB, binary). Not affiliated with or endorsed by the maker.";
    return i;
}

}  // namespace

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace sp2016plug
