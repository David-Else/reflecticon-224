#define DRE2000_IMPLEMENTATION
#include "dre2000_machine.hpp"
#include "../core/dre2000.hpp"
#include "dre2000_panel.hpp"
#include "../../shared/core/meter.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dre2000plug {
namespace {

// The program keys as the remote labels them.
const char* const kPrograms[8] = {"A REVERB", "B REVERB", "C REVERB", "D REVERB", "ECHO-1", "ECHO-2", "DELAY-1", "DELAY-2"};
const char* const kRtLow[4] = {"x0.5", "x1.0", "x1.5", "x2.0"};      // RT LOW FREQ RANGE
const char* const kRtHigh[4] = {"x0.25", "x0.33", "x0.5", "x1.0"};   // RT HIGH FREQ RANGE
constexpr double kRtLowFactor[4] = {0.5, 1.0, 1.5, 2.0};

// Host parameters: never reorder (hosts keep sessions and automation by id and position).
enum P { Program, ReverbTime, ErflLevel, SubLevel, K1, K2, ErflDelay, PreDelay, SubDelay, T1, T2, RtLow, RtHigh, NumParams };

std::string fmt(const char* f, double v) {
    char b[48];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

class DreMachine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
        const uint8_t* chips[dre2000::NumChips];
        for (int c = 0; c < dre2000::NumChips; c++) {
            if (roms.bytes(size_t(c)).size() != dre2000::kChipSize) {
                *err = "each EPROM image must be 2048 bytes";
                return false;
            }
            chips[c] = roms.bytes(size_t(c)).data();
        }
        if (!engine_.boot(chips, err)) return false;
        if (state.size() == size_t(dre2000::Firmware::kBatteryEnd - dre2000::Firmware::kBattery))
            engine_.set_battery(std::vector<uint8_t>(state.begin(), state.end()));
        // each program's power-up values, from the firmware: the presets
        dre2000::Firmware fw0;
        fw0.boot(chips);
        for (int m = 0; m < 8; m++) {
            dre2000::Firmware fw = fw0;
            fw.key(uint8_t(dre2000::Firmware::KeyProgram + m));
            auto& s = power_up_[m];
            s.mode = m;
            s.rt = fw.ram(dre2000::Firmware::RamRt);
            s.level1 = fw.ram(dre2000::Firmware::RamLevel1);
            s.level2 = fw.ram(dre2000::Firmware::RamLevel2);
            s.delay1 = fw.ram16(dre2000::Firmware::RamDelay1);
            s.delay2 = fw.ram16(dre2000::Firmware::RamDelay2);
            s.delay3 = fw.ram(dre2000::Firmware::RamDelay3);
            s.rt_low = fw.ram(dre2000::Firmware::RamFilters) & 3;
            s.rt_high = (fw.ram(dre2000::Firmware::RamFilters) >> 2) & 3;
        }
        return true;
    }

    void prepare(int host_rate, int max_block) override { engine_.prepare(host_rate, max_block); }
    long latency() const override { return engine_.latency(); }

    void set_params(const std::vector<float>& host) override {
        // Only what the host itself moved since it last sent (or adopted) its values is typed; the
        // rest stays as the unit holds it, so a panel edit the host has not adopted yet survives.
        std::vector<float> v = host;
        if (last_host_.size() == host.size() && booted_once_) {
            const auto unit = unit_values();
            for (size_t i = 0; i < v.size(); i++)
                if (v[i] == last_host_[i] && !std::isnan(unit[i])) v[i] = unit[i];
        }
        last_host_ = host;
        booted_once_ = true;
        auto at = [&](int i) { return i < int(v.size()) ? int(std::lround(v[size_t(i)])) : 0; };
        dre2000::Settings s;
        s.mode = std::clamp(at(Program), 0, 7);
        s.rt = at(ReverbTime);
        s.rt_low = at(RtLow);
        s.rt_high = at(RtHigh);
        if (dre2000::is_reverb(s.mode)) {
            s.level1 = at(ErflLevel), s.level2 = at(SubLevel);
            s.delay1 = at(ErflDelay), s.delay2 = at(PreDelay), s.delay3 = at(SubDelay);
        } else {   // the same keys carry K1 / K2 and T1 / T2 (the remote's green legends)
            s.level1 = at(K1), s.level2 = at(K2);
            s.delay1 = at(T1), s.delay2 = at(T2), s.delay3 = 0;
        }
        if (!engine_.apply(s)) status_ = "the firmware stopped answering";
        else status_.clear();
        if (!adopt_.empty()) adopt_ = unit_values();   // what the panel offered gives way to the host's values
    }
    void adopted(const std::vector<float>& v) override { last_host_ = v; }
    bool live_readouts() const override { return true; }

    // ---- the remote as the hardware panel (dre2000_panel.hpp) ----
    void panel_key(int id, bool down) override {
        if (!down || id < 0) return;   // the remote sends one byte per press
        const int code = id & 0xFF;     // a two-colour key's lower half is id 0x100 + its byte
        if (code == 0 || code > 0x71) return;
        if (!engine_.press(uint8_t(code))) {
            status_ = "the firmware stopped answering";
            return;
        }
        adopt_ = unit_values();
        adopt_serial_++;
    }
    kit::PanelState panel() const override {
        kit::PanelState p = dre2000_panel_state(engine_.firmware(), adopt_, adopt_serial_);
        const float db = meter_.level_db();   // HEADROOM (dre2000_panel.hpp)
        for (int k = 0; k < 4; k++) p.leds[size_t(LedHeadroom + k)] = db >= kHeadroomDb[k] ? 255 : 0;
        return p;
    }

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        const auto& s = engine_.settings();
        const auto u = dre2000::uses(s.mode);
        const bool rev = dre2000::is_reverb(s.mode);
        o.param[Program] = " ";
        if (u.rt) o.param[ReverbTime] = fmt("%.1f s", s.rt / 10.0);
        auto level = [](int d) { return fmt("0.%.0f", double(d)); };
        auto ms = [](int d) { return fmt("%.0f ms", double(d)); };
        if (rev) {
            o.param[ErflLevel] = level(s.level1);
            o.param[SubLevel] = level(s.level2);
            o.param[ErflDelay] = ms(s.delay1);
            o.param[PreDelay] = ms(s.delay2);
            o.param[SubDelay] = ms(s.delay3);
            o.param[RtLow] = o.param[RtHigh] = " ";
        } else {
            if (u.level1) o.param[K1] = level(s.level1);
            if (u.level2) o.param[K2] = level(s.level2);
            if (u.delay1) o.param[T1] = ms(s.delay1);
            if (u.delay2) o.param[T2] = ms(s.delay2);
        }
        // the remote's three displays, as the firmware last drew them (for logs and tests)
        const auto& fw = engine_.firmware();
        auto digit = [&](int addr) {
            // the firmware's own digit table (e12:0053; its 7 has the top-left segment too)
            static const uint8_t font[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x27, 0x7F, 0x6F};
            const uint8_t b = fw.remote(addr);
            std::string d = " ";
            for (int k = 0; k < 10; k++)
                if ((b & 0x7F) == font[k]) d = char('0' + k);
            if (b & 0x80) d += '.';
            return d;
        };
        o.panel = kPrograms[s.mode] + std::string("  ") + digit(8) + digit(9) + "  " + digit(10) + "  " + digit(11) + digit(12) + digit(13);
        o.status = status_;
        return o;
    }

    double tail_seconds() const override {
        // from the panel's own definitions: REVERB TIME is the decay to -60 dB, the RT LOW key
        // multiplies it at low frequencies; an echo repeats every T with each repeat K times the last
        const auto& s = engine_.settings();
        if (dre2000::is_reverb(s.mode))
            return s.rt / 10.0 * kRtLowFactor[s.rt_low & 3] + (std::max(s.delay1, s.delay3) + s.delay2) / 1000.0 + 1.0;
        auto echo = [](int t_ms, int k) {
            const double t = t_ms / 1000.0;
            return k <= 0 ? t : t * std::log(1000.0) / std::log(10.0 / k);
        };
        const auto u = dre2000::uses(s.mode);
        double r = echo(s.delay1, u.level1 ? s.level1 : 0);
        if (u.delay2) r = std::max(r, echo(s.delay2, u.level2 ? s.level2 : 0));
        return r + 1.0;
    }

    std::vector<kit::Preset> presets() const override {
        std::vector<kit::Preset> out;
        for (int m = 0; m < 8; m++) {
            const auto& s = power_up_[m];
            kit::Preset p;
            p.name = kPrograms[m];
            p.values = defaults();
            p.values[Program] = float(m);
            if (dre2000::is_reverb(m)) {
                p.values[ReverbTime] = float(s.rt);
                p.values[ErflLevel] = float(s.level1);
                p.values[SubLevel] = float(s.level2);
                p.values[ErflDelay] = float(s.delay1);
                p.values[PreDelay] = float(s.delay2);
                p.values[SubDelay] = float(s.delay3);
                p.values[RtLow] = float(s.rt_low);
                p.values[RtHigh] = float(s.rt_high);
            } else {
                p.values[K1] = float(s.level1);
                p.values[K2] = float(s.level2);
                p.values[T1] = float(s.delay1);
                p.values[T2] = float(s.delay2);
            }
            out.push_back(std::move(p));
        }
        return out;
    }

    // The battery RAM: the ten memories and the programs' stored power-up values (WRITE on the remote).
    std::string state() const override {
        const auto b = engine_.battery();
        return std::string(b.begin(), b.end());
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        meter_.note(in[0], n);   // before the engine: in and out may alias
        engine_.process(in[0], out_l, out_r, n);
    }

    static std::vector<float> defaults();

private:
    // The unit's settings as host values: the running program's keys, NaN for the keys it does not take.
    std::vector<float> unit_values() const {
        std::vector<float> o(NumParams, NAN);
        const auto& s = engine_.settings();
        const auto u = dre2000::uses(s.mode);
        o[Program] = float(s.mode);
        if (u.rt) o[ReverbTime] = float(s.rt);
        if (u.filters) o[RtLow] = float(s.rt_low), o[RtHigh] = float(s.rt_high);
        const bool rev = dre2000::is_reverb(s.mode);
        if (u.level1) o[rev ? ErflLevel : K1] = float(s.level1);
        if (u.level2) o[rev ? SubLevel : K2] = float(s.level2);
        if (u.delay1) o[rev ? ErflDelay : T1] = float(s.delay1);
        if (u.delay2) o[rev ? PreDelay : T2] = float(s.delay2);
        if (u.delay3) o[SubDelay] = float(s.delay3);
        return o;
    }

    dre2000::Engine engine_;
    kit::PeakMeter meter_;   // HEADROOM: the input at the ADC (1.0 = its full scale)
    dre2000::Settings power_up_[8];
    std::string status_;
    std::vector<float> last_host_, adopt_;
    uint32_t adopt_serial_ = 0;
    bool booted_once_ = false;
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string& state, std::string* err) {
    if (!roms.complete()) {
        *err = "the six EPROM images are needed";
        return nullptr;
    }
    auto m = std::make_unique<DreMachine>();
    if (!m->boot(roms, state, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon DRE-2000";
    i.state_tag = "DRE2000KIT";
    i.settings_name = "ReflecticonDRE2000";
    i.rom_env = "DRE2000_ROMPATH";
    i.inputs = 1;   // one ADC word per sample frame
    i.tail_seconds = 25;
    using K = kit::Param;
    std::vector<std::string> progs(kPrograms, kPrograms + 8), lows(kRtLow, kRtLow + 4), highs(kRtHigh, kRtHigh + 4);
    // defaults: A REVERB at power-up (the firmware's own values); K and T: ECHO-1 / ECHO-2 at power-up
    i.params = {
        {"program", "Program", K::Choice, 0, 7, 0, progs, ""},
        {"reverbTime", "Reverb Time", K::Int, 0, 99, 30, {}, ""},
        {"erflLevel", "E.RFL Level", K::Int, 0, 9, 5, {}, ""},
        {"subRevLevel", "SUB REV Level", K::Int, 0, 9, 0, {}, ""},
        {"k1", "K1", K::Int, 0, 9, 7, {}, ""},
        {"k2", "K2", K::Int, 0, 9, 5, {}, ""},
        {"erflDelay", "E.RFL Delay", K::Int, 0, 255, 45, {}, "ms"},
        {"preDelay", "PRE DLY", K::Int, 0, 255, 67, {}, "ms"},
        {"subRevDelay", "SUB REV Delay", K::Int, 0, 255, 0, {}, "ms"},
        {"t1", "T1", K::Int, 0, 999, 150, {}, "ms"},
        {"t2", "T2", K::Int, 0, 499, 218, {}, "ms"},
        {"rtLow", "RT Low Freq Range", K::Choice, 0, 3, 2, lows, ""},
        {"rtHigh", "RT High Freq Range", K::Choice, 0, 3, 1, highs, ""},
    };
    // the boxes follow the remote's own brackets and keys
    kit::group(i.params, "Program", {{"program", "Program"}});
    kit::group(i.params, "Reverb Time", {{"reverbTime", "REVERB TIME"}, {"rtLow", "RT LOW FREQ RANGE"}, {"rtHigh", "RT HIGH FREQ RANGE"}});
    kit::group(i.params, "Level", {{"erflLevel", "E.RFL"}, {"subRevLevel", "SUB REV"}, {"k1", "K1"}, {"k2", "K2"}});
    kit::group(i.params, "Delay Time", {{"erflDelay", "E.RFL"}, {"preDelay", "PRE DLY"}, {"subRevDelay", "SUB REV"}, {"t1", "T1"}, {"t2", "T2"}});
    i.groups = {"Program", "Reverb Time", "Level", "Delay Time"};
    i.panel = dre2000_layout();
    i.mix_group = "Program";
    i.hide_unused = true;   // each program shows only the keys it takes
    kit::describe(i.params, {
        {"program", "The program keys: four reverbs (A-D), two echoes and two delays, each run by the unit's own firmware and microcode."},
        {"reverbTime", "REVERB TIME, 0 to 9.9 seconds: the reverb's decay time at middle frequencies."},
        {"erflLevel", "LEVEL E.RFL, 0 to 0.9: the early reflections' level."},
        {"subRevLevel", "LEVEL SUB REV, 0 to 0.9: the level of the sub reverb, a second, delayed reverb onset."},
        {"k1", "K1, 0 to 0.9: the first echo's feedback (each repeat K1 times the last)."},
        {"k2", "K2, 0 to 0.9: the second echo's feedback."},
        {"erflDelay", "DELAY TIME E.RFL, 0 to 255 ms: when the early reflections start."},
        {"preDelay", "DELAY TIME PRE DLY, 0 to 255 ms: the delay before the reverb."},
        {"subRevDelay", "DELAY TIME SUB REV, 0 to 255 ms: when the sub reverb starts."},
        {"t1", "T1, 0 to 999 ms: the first echo's or delay's time."},
        {"t2", "T2, 0 to 499 ms: the second echo's or delay's time."},
        {"rtLow", "RT LOW FREQ RANGE: the reverb time at low frequencies, as a multiple of REVERB TIME."},
        {"rtHigh", "RT HIGH FREQ RANGE: the reverb time at high frequencies, as a multiple of REVERB TIME."},
    });
    // The v.02 EPROM set (DBWBP's dump), in address order. Names as that dump has them.
    i.roms = {
        {"E12 (0000)", {2048}, {{"44eebf6f08f3b6adf73e1e4cdef58b7bead4ca1506f016c365232eb73b296d86", "v.02"}}, {"e12"}},
        {"E11 (0800)", {2048}, {{"86f0480e0e54137aa74c4e84c132e1ad9199b1fa6c57bfbcca0e68fce549fcbb", "v.02"}}, {"e11"}},
        {"E09 (1000)", {2048}, {{"db7644a850988f4c4867ff98eec43941069c25aa1490d44e38d513e44f3c1c35", "v.02"}}, {"e09"}},
        {"E08 (1800)", {2048}, {{"bfe49b2a05e58746951e018dc85f85decb401d0f5a987ea60ee712f9785dd19a", "v.02"}}, {"e08"}},
        {"E06 (2000)", {2048}, {{"e431ef946195e4c1e8df113827fc0e58839853b6f9310851591d1587fbdaaaf4", "v.02"}}, {"e06"}},
        {"E05 (2800)", {2048}, {{"f703e17a6348db8c33b1c5b131e5240a30e6bfda3cf88abb05bb17d984a693e1", "v.02"}}, {"e05"}},
    };
    i.about = "An emulation of a 1980s digital reverb from its firmware and microcode. "
              "Bring your own v.02 EPROM images. Not affiliated with or endorsed by the maker.";
    return i;
}

}  // namespace

std::vector<float> DreMachine::defaults() {
    static const kit::Info info = make_info();
    std::vector<float> v;
    for (auto& p : info.params) v.push_back(p.def);
    return v;
}

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace dre2000plug
