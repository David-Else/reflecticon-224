#include "stub_machine.hpp"
#include "../../../core/mailbox.hpp"
#include "../../../core/rate_bridge.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>

namespace stubplug {
namespace {

constexpr long kRate = 32000;       // the machine's own rate
constexpr int kLine = 16384;        // delay line (a power of two): 512 ms at 32 kHz

struct Ctl {
    float gain = 0.5f, feedback = 0.5f;
    int delay = 320;   // samples at kRate
    bool mute = false;
};

std::string fmt(const char* f, double x) {
    char b[64];
    std::snprintf(b, sizeof b, f, x);
    return b;
}

class StubMachine : public kit::Machine {
public:
    explicit StubMachine(std::vector<uint8_t> table) : table_(std::move(table)) {
        for (auto& l : line_) l.assign(kLine, 0.0f);
    }

    void prepare(int host_rate, int max_block) override { bridge_.setup(host_rate, max_block, kRate, 1, 0.0, 2); }
    long latency() const override { return bridge_.latency(); }

    void set_params(const std::vector<float>& v) override {
        if (v.size() < NumParams) return;
        v_ = v;
        ctl_ = ctl_for(v);
        ctls_.post(ctl_);
        panel_.host_set(v_);   // a panel setting the host has taken, or overridden
    }

    // the feedback delay falls 60 dB in 3 / -log10(feedback) passes; mute stops the input, not the ring
    double tail_seconds() const override {
        if (ctl_.feedback <= 0.0f) return double(ctl_.delay) / kRate;
        return double(ctl_.delay) / kRate * (1.0 + 3.0 / -std::log10(double(ctl_.feedback)));
    }
    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        if (v_.size() < NumParams) return o;
        o.param[Gain] = fmt("%.0f %%", ctl_.gain * 100.0);
        o.param[Time] = fmt("%.0f ms", ctl_.delay * 1000.0 / kRate);
        o.param[Feedback] = fmt("%.0f %%", ctl_.feedback * 100.0);
        o.param[Mute] = ctl_.mute ? "muted" : "off";
        o.panel = o.param[Time] + (ctl_.mute ? "  MUTE" : "");
        return o;
    }

    // ---- hardware panel: the key asks for a setting; set_params() takes it ----
    bool adopt_through_params() const override { return true; }
    void panel_key(int id, bool down) override {
        if (v_.size() < NumParams) return;
        if (id == KeyMute && down) set_from_panel(Mute, cur(Mute) > 0.5f ? 0.0f : 1.0f);
        if (id == KeyTime && down) set_from_panel(Time, float((int(std::lround(cur(Time))) + 1) & 3));
    }
    kit::PanelState panel() const override {
        kit::PanelState s;
        if (v_.size() < NumParams) return s;
        s.valid = true;
        s.leds.assign(NumLeds, 0);
        s.leds[LedMute] = cur(Mute) > 0.5f ? 255 : 0;
        // twice a second, by the wall clock (in the web worklet: the clock worklet.mjs supplies)
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        s.leds[LedClock] = (ms / 250) % 2 ? 255 : 0;
        panel_.report(s, NumParams);
        return s;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        if (!bridge_.ready()) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        ctls_.take(cur_);
        const Ctl c = cur_;
        bridge_.process(in, out_l, out_r, n, [&](const float* const* x, float* l, float* r, int count) {
            float* out[2] = {l, r};
            for (int i = 0; i < count; i++) {
                for (int ch = 0; ch < 2; ch++) {
                    const float y = (c.mute ? 0.0f : x[ch][i] * c.gain) +
                                    c.feedback * line_[ch][size_t((at_ - c.delay) & (kLine - 1))];
                    line_[ch][size_t(at_ & (kLine - 1))] = y;
                    out[ch][i] = y;
                }
                at_++;
            }
        });
    }

private:
    Ctl ctl_for(const std::vector<float>& v) const {
        Ctl c;
        c.gain = std::clamp(v[Gain], 0.0f, 1.0f);
        c.feedback = std::clamp(v[Feedback], 0.0f, 0.9f);
        const int ms = table_[size_t(std::clamp(int(std::lround(v[Time])), 0, 3))];
        c.delay = std::clamp(int(ms * kRate / 1000), 1, kLine - 1);
        c.mute = v[Mute] > 0.5f;
        return c;
    }
    void set_from_panel(int param, float value) const { panel_.ask(param, value, v_); }
    float cur(int param) const { return panel_.cur(param, v_); }

    std::vector<uint8_t> table_;
    kit::RateBridgeT<32> bridge_;
    kit::Mailbox<Ctl> ctls_;
    Ctl ctl_, cur_;   // control thread / audio thread
    std::vector<float> v_;
    std::vector<float> line_[2];
    long at_ = 0;
    mutable kit::PanelSettings panel_;   // what the keys asked for (kit: panel.hpp)
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string&, std::string* err) {
    if (!roms.complete() || roms.bytes(0).size() != 16) {
        *err = "the delay table is missing";
        return nullptr;
    }
    return std::make_unique<StubMachine>(roms.bytes(0));
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Kit test machine";
    i.state_tag = "KITSTUB";
    i.settings_name = "ReflecticonKitStub";
    i.rom_env = "KITSTUB_ROMPATH";
    i.inputs = 2;
    i.tail_seconds = 2;
    using K = kit::Param;
    i.params = {
        {"gain", "Gain", K::Float, 0, 1, 0.5f, {}, ""},
        {"time", "Time", K::Choice, 0, 3, 1, {"A", "B", "C", "D"}, ""},
        {"feedback", "Feedback", K::Float, 0, 0.9f, 0.5f, {}, ""},
        {"mute", "Mute", K::Bool, 0, 1, 0, {}, ""},
    };
    i.roms = {{"delay table", {16}, {}, {"stub"}}};
    i.about = "The kit's test machine: a feedback delay. Not a real unit.";
    using E = kit::PanelElement;
    auto& L = i.panel;
    L.width = 120, L.height = 44;
    L.leds = NumLeds;
    auto add = [&](E::Kind kind, float x, float y, float w, float h) -> E& {
        E e;
        e.kind = kind, e.x = x, e.y = y, e.w = w, e.h = h;
        L.elements.push_back(e);
        return L.elements.back();
    };
    add(E::Frame, 4, 4, 112, 36).text = "KIT TEST";
    add(E::Pot, 14, 14, 16, 16).param = "gain";
    {
        E& k = add(E::Key, 60, 16, 12, 12);
        k.id = KeyMute, k.text = "MUTE", k.hotkey = "m";
    }
    {
        E& k = add(E::Key, 44, 16, 12, 12);
        k.id = KeyTime, k.text = "TIME", k.hotkey = "t";
    }
    add(E::Led, 80, 20, 3, 3).id = LedMute;
    add(E::Led, 90, 20, 3, 3).id = LedClock;
    return i;
}

}  // namespace

std::vector<uint8_t> rom_bytes() { return {10, 20, 40, 80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}; }

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace stubplug
