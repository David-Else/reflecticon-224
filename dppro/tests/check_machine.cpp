// check_machine ROM_DIR: the DP Pro machine, JUCE-free.
//
// The editor's size is checked by the kit's shot tool, not here (it needs JUCE): every page must fit 1512 x 900 pt.
//
//   1. the boot, the effect list, effects recalled from the host and read back from the readouts and the display;
//   2. an impulse through the host at 48 kHz: the effect is heard, for how long;
//   3. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   4. the edits through the OS: an algorithm and a variation, mixer and algorithm parameters (read back as the
//      Params page prints them), Set Tweak, the Tweak knob, a modulation slot and an LFO, each offered back after a
//      load; no allocation on the audio thread meanwhile; each chip's Out Level at its bottom silences the effect (its DC
//      hold aside);
//   5. the hardware panel: Select, the Value knob and Enter recall an effect the host adopts, the LEDs and digits; the
//      Headroom meter on the input and, with Meter Function pushed in, on the output;
//   6. a session: the RAM and the edits across a reboot (the OS's Wake Up set to Restart, its default), back on the
//      main screen.
//
// check_machine ROM_DIR 456 runs only sections 4, 5 and 6; check_machine ROM_DIR tails measures every effect's tail.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/dppro_machine.hpp"
#include "../plugin/dppro_panel.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>

namespace {

const kit::MachineType& T() { return dpproplug::machine_type(); }

int param(const char* id) {
    const auto& ps = T().info.params;
    for (size_t i = 0; i < ps.size(); i++)
        if (ps[i].id == id) return int(i);
    std::fprintf(stderr, "no parameter %s\n", id);
    std::exit(2);
}
std::vector<float> defaults() {
    std::vector<float> v;
    for (auto& p : T().info.params) v.push_back(p.def);
    return v;
}
// what the machine offers taken into v, as a host adopts it (Machine::adopted)
bool adopt(kit::Machine& m, std::vector<float>& v) {
    const auto s = m.panel();
    bool any = false;
    for (size_t i = 0; i < s.adopt.size() && i < v.size(); i++)
        if (!std::isnan(s.adopt[i])) v[i] = s.adopt[i], any = true;
    if (any) m.adopted(v);
    return any;
}
// seconds of input through the machine, 256-frame blocks; returns the output (L then R)
std::vector<float> run(kit::Machine& m, double seconds, float impulse = 0.0f) {
    const int n = int(seconds * 48000), blk = 256;
    std::vector<float> out(2 * static_cast<size_t>(n), 0.0f), in(static_cast<size_t>(blk), 0.0f);
    for (int at = 0; at < n; at += blk) {
        const int k = std::min(blk, n - at);
        std::fill(in.begin(), in.end(), 0.0f);
        if (at == 0) in[0] = impulse;
        const float* ins[2] = {in.data(), in.data()};
        m.process(ins, out.data() + at, out.data() + n + at, k);
    }
    return out;
}
// seconds of a 1 kHz sine at `amp` on both inputs, its phase carried on from the last call (a jump would ring in the
// rate bridge's filter); returns each output channel's largest |sample|
std::array<float, 2> run_sine(kit::Machine& m, double seconds, float amp) {
    const int n = int(seconds * 48000), blk = 256;
    static long phase = 0;
    std::vector<float> in(static_cast<size_t>(blk)), l(static_cast<size_t>(blk)), r(static_cast<size_t>(blk));
    std::array<float, 2> pk = {0.0f, 0.0f};
    for (int at = 0; at < n; at += blk) {
        const int k = std::min(blk, n - at);
        for (int j = 0; j < k; j++) in[size_t(j)] = amp * float(std::sin(2.0 * 3.14159265358979 * 1000.0 * double(phase++) / 48000.0));
        const float* ins[2] = {in.data(), in.data()};
        m.process(ins, l.data(), r.data(), k);
        for (int j = 0; j < k; j++) pk[0] = std::max(pk[0], std::fabs(l[size_t(j)])), pk[1] = std::max(pk[1], std::fabs(r[size_t(j)]));
    }
    return pk;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s ROM_DIR [tails [FROM [TO]] | SECTIONS]\n", argv[0]);
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const auto& t = T();
    auto roms = kit_test::load_roms(t, argv[1]);
    std::printf("ROMs: %s\n", roms.describe(t.info.roms).c_str());
    if (!roms.complete()) return 2;
    // `tails`: only the kit's tail check, over all 134 ROM effects (section 3 runs every 8th); KIT_TAIL_VERBOSE=1
    // prints each effect's ring (shared/README.md, Tails)
    // `tails FROM [TO]`: only the effects from list index FROM (to TO, inclusive; the defaults and effect 0 too), to
    // split the sweep; KIT_TAIL_MEASURE=60 runs each 60 s instead of its tail
    if (argc > 2 && std::string(argv[2]) == "tails") {
        const int from = argc > 3 ? std::atoi(argv[3]) : 0, to = argc > 4 ? std::atoi(argv[4]) : 1 << 20;
        if (from <= 0) return kit_test::run_tail_check(t, roms, {}, 3.0, 1) ? 1 : 0;
        std::string err;
        auto m = t.boot(roms, "", &err);
        std::vector<kit_test::Setting> extra;
        const auto ps = m ? m->presets() : std::vector<kit::Preset>{};
        for (size_t k = size_t(from); k < ps.size() && int(k) <= to; k++) extra.push_back({ps[k].name, ps[k].values});
        return kit_test::run_tail_check(t, roms, extra, 3.0, 1 << 20) ? 1 : 0;
    }
    // a second argument of section digits ("456") runs only those
    const char* only = argc > 2 ? argv[2] : nullptr;
    auto want = [&](int n) { return !only || std::strchr(only, '0' + n); };
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };
    using namespace kit_test;
    const int kEffect = param("effect");

    std::printf("1. the boot and effects recalled from the host\n");
    if (want(1)) {
        std::string err;
        auto m = t.boot(roms, "", &err);
        check(m != nullptr, "boots" + (m ? std::string() : ": " + err));
        if (!m) return 1;
        m->prepare(48000, 512);
        auto v = defaults();
        m->set_params(v);
        auto r = m->readouts();
        check(r.param[size_t(kEffect)] == "2000 DepTh oF SpaCe", "after a cold start: [" + r.param[size_t(kEffect)] + "] display [" + r.panel + "]");
        check(m->presets().size() == 134, "the menu: " + std::to_string(m->presets().size()) + " ROM effects");
        const int cases[] = {5, 1, 127, 128, 133, 0};
        for (int k : cases) {
            v[size_t(kEffect)] = float(k);
            m->set_params(v);
            r = m->readouts();
            const std::string want = m->presets()[size_t(k)].name;
            check(r.param[size_t(kEffect)] == want, "effect " + std::to_string(k) + ": [" + r.param[size_t(kEffect)] + "] display [" + r.panel + "] status [" + r.status + "]");
            adopt(*m, v);
        }
        check(m->state().size() == 8 + 0x20000, "machine state = a header and the 128 KB the OS uses (" + std::to_string(m->state().size()) + ")");
    }

    std::printf("2. an impulse through the host at 48 kHz\n");
    if (want(2)) {
        for (int k : {0, 1, 5}) {
            std::string err;
            auto m = t.boot(roms, "", &err);
            m->prepare(48000, 512);
            auto v = defaults();
            v[size_t(kEffect)] = float(k);
            m->set_params(v);
            const auto o = run(*m, 8.0, 0.5f);
            const size_t n = o.size() / 2;
            float pk = 0;
            size_t last = 0;
            for (size_t i = 0; i < n; i++) {
                const float a = std::max(std::fabs(o[i]), std::fabs(o[n + i]));
                pk = std::max(pk, a);
                if (a > 1e-4f) last = i;
            }
            char b[160];
            std::snprintf(b, sizeof b, "effect %d: peak %.3f, above -80 dB until %.2f s", k, double(pk), double(last) / 48000.0);
            check(pk > 0.01f && last > 24000, b);
        }
    }

    std::printf("3. the kit's checks\n");
    if (want(3)) {
        Spec spec;
        spec.change_param = kEffect, spec.change_to = 5.0f, spec.settle_seconds = 1.0;
        spec.panel_key = {{dpproplug::KeySelect, dpproplug::KeyKnobUp, dpproplug::KeyEnter}, kEffect, 1.5};
        spec.panel_override = {{dpproplug::KeySelect, dpproplug::KeyKnobUp, dpproplug::KeyEnter}, kEffect, 5.0f, 1.5};
        auto dry = defaults();
        dry[size_t(kEffect)] = 133.0f;   // 3005 Stereo Mix Template
        spec.dry = dry;
        spec.tail_preset_every = 8;   // every 8th of the 134 effects (each rings for tens of seconds at about 3x real time)
        fails += run_standard_checks(t, roms, spec);
    }

    std::printf("4. the edits through the OS, read back and offered back\n");
    if (want(4)) {
        std::string err;
        auto m = t.boot(roms, "", &err);
        m->prepare(48000, 512);
        auto v = defaults();
        m->set_params(v);
        adopt(*m, v);
        auto r = m->readouts();
        const int algoA = param("algoA"), varA = param("varA"), knob1 = param("knob1");
        std::printf("    effect 0: ESP-A [%s] variation [%s], ESP-B [%s]\n", r.param[size_t(algoA)].c_str(), r.param[size_t(varA)].c_str(),
                    r.param[size_t(param("algoB"))].c_str());
        // every row the chip shows carries the unit's own name; rows past the algorithm's entries are hidden
        auto rows = [&](const kit::Readouts& x, const char* prefix, int n) {
            int shown = 0, named = 0;
            for (int k = 1; k <= n; k++) {
                char id[16];
                std::snprintf(id, sizeof id, "%s%02d", prefix, k);
                const size_t i = size_t(param(id));
                if (x.param[i].empty()) continue;
                shown++;
                named += !x.label[i].empty() && x.label[i].find("Parameter") == std::string::npos;
            }
            return std::make_pair(shown, named);
        };
        auto [shown, named] = rows(r, "parA", 49);
        check(shown > 0 && named == shown, "ESP-A's parameters: " + std::to_string(shown) + " shown, " + std::to_string(named) + " named by the unit");
        // a parameter set from the host: its first shown number parameter to the bottom and the top of its range
        int k0 = -1;
        for (int k = 1; k <= 49 && k0 < 0; k++) {
            char id[16];
            std::snprintf(id, sizeof id, "parA%02d", k);
            const size_t i = size_t(param(id));
            if (!r.param[i].empty() && !(r.choices && !(*r.choices)[i].names.empty())) k0 = int(i);
        }
        check(k0 >= 0, "a number parameter on ESP-A");
        if (k0 >= 0) {
            // bottom, middle and top: a signed range can read the same at both ends (Mix: "Full Wet" at -100 % and +100 %)
            std::string at[3];
            for (int j = 0; j < 3; j++) {
                v[size_t(k0)] = 0.5f * float(j);
                m->set_params(v);
                at[j] = m->readouts().param[size_t(k0)];
            }
            check(!at[0].empty() && !at[1].empty() && !at[2].empty() && (at[0] != at[1] || at[1] != at[2]),
                  "[" + r.label[size_t(k0)] + "] from the host: bottom [" + at[0] + "], middle [" + at[1] + "], top [" + at[2] + "], display [" + m->readouts().panel + "]");
            check(!adopt(*m, v), "nothing offered back for what the host set");
        }
        // the Tweak knob, Set Tweak, an LFO
        v[size_t(knob1)] = 100;
        v[size_t(param("tweakA1"))] = 2;
        v[size_t(param("lfo1Rate"))] = 25;
        m->set_params(v);
        r = m->readouts();
        check(r.param[size_t(knob1)] == "100", "Tweak Knob 1 [" + r.label[size_t(knob1)] + "] = [" + r.param[size_t(knob1)] + "]");
        check(r.param[size_t(param("tweakA1"))] == r.label[size_t(param("parA03"))] && !r.label[size_t(param("parA03"))].empty(),
              "Set Tweak A1 = entry 3 [" + r.param[size_t(param("tweakA1"))] + "]");
        check(r.choices && r.param[size_t(param("lfo1Rate"))] == (*r.choices)[size_t(param("lfo1Rate"))].names[25],
              "LFO 1 Rate 25 [" + r.param[size_t(param("lfo1Rate"))] + "]");
        // a modulation slot: LFO 1, Absolute, onto ESP-A's first algorithm destination over its whole range
        // a copy: r is read again below, and the list it held is freed with it
        const kit::Readouts::Choice dest = (*r.choices)[size_t(param("modA1Dest"))];
        int di = -1;
        for (size_t j = 0; j < dest.values.size() && di < 0; j++)
            if (std::lround(dest.values[j] * 127) >= 20) di = int(j);
        check(di >= 0, "ESP-A's destinations listed (" + std::to_string(dest.names.size()) + ")");
        if (di >= 0) {
            v[size_t(param("modA1Src"))] = 2;
            v[size_t(param("modA1Dest"))] = dest.values[size_t(di)];
            v[size_t(param("modA1Method"))] = 1;
            v[size_t(param("modA1DestMin"))] = 0.0f;
            v[size_t(param("modA1DestMax"))] = 1.0f;
            m->set_params(v);
            r = m->readouts();
            check(r.param[size_t(param("modA1Src"))].find("LFO 1") != std::string::npos && r.param[size_t(param("modA1Dest"))] == dest.names[size_t(di)] &&
                      !r.param[size_t(param("modA1DestMin"))].empty() && !r.param[size_t(param("modA1DestMax"))].empty(),
                  "Mod A1: [" + r.param[size_t(param("modA1Src"))] + "] to [" + r.param[size_t(param("modA1Dest"))] + "] " +
                      r.param[size_t(param("modA1Method"))] + " [" + r.param[size_t(param("modA1DestMin"))] + "]..[" +
                      r.param[size_t(param("modA1DestMax"))] + "]");
            v[size_t(param("modA1Method"))] = 0;
            v[size_t(param("modA1DestMax"))] = 0.75f;   // Additive, Range +500 %
            m->set_params(v);
            r = m->readouts();
            check(r.param[size_t(param("modA1DestMin"))].empty() && r.label[size_t(param("modA1DestMax"))] == "Range" &&
                      r.param[size_t(param("modA1DestMax"))] == "500%",
                  "Additive: Range [" + r.param[size_t(param("modA1DestMax"))] + "], Dest Min hidden");
        }
        // an algorithm and a variation from the host, then what the OS loaded offered back
        const int d = 7;
        v[size_t(algoA)] = float(d);
        m->set_params(v);
        r = m->readouts();
        check(r.param[size_t(algoA)] == (*r.choices)[size_t(algoA)].names[size_t(d)], "ESP-A algorithm " + std::to_string(d) + " [" + r.param[size_t(algoA)] + "] display [" + r.panel + "]");
        check(adopt(*m, v) && v[size_t(varA)] == 0.0f, "its parameters and variation 0 offered back");
        auto pr = rows(m->readouts(), "parA", 49);
        check(pr.first > 0 && pr.second == pr.first, "its parameters: " + std::to_string(pr.first) + " shown, all named");
        const int nv = int((*r.choices)[size_t(varA)].names.size());
        if (nv > 1) {
            v[size_t(varA)] = float(nv - 1);
            m->set_params(v);
            r = m->readouts();
            check(r.param[size_t(varA)] == (*r.choices)[size_t(varA)].names[size_t(nv - 1)], "its last variation [" + r.param[size_t(varA)] + "]");
            adopt(*m, v);
        }
        // the same edits while audio runs: sent by the audio thread's driver, no allocation there
        run(*m, 0.2);
        const long before = kit_test::allocations.load();
        kit_test::counting = true;
        v[size_t(knob1)] = 20;
        m->set_params(v);
        kit_test::counting = false;
        const std::vector<float> in(256, 0.0f);
        std::vector<float> ol(256), orr(256);
        const float* ins[2] = {in.data(), in.data()};
        long during = 0;
        for (int b = 0; b < 200; b++) {
            const long a0 = kit_test::allocations.load();
            kit_test::counting = true;
            m->process(ins, ol.data(), orr.data(), 256);
            kit_test::counting = false;
            during += kit_test::allocations.load() - a0;
        }
        (void)before;
        r = m->readouts();
        check(r.param[size_t(knob1)] == "20" && during == 0, "Tweak Knob 1 while audio runs: [" + r.param[size_t(knob1)] + "], " + std::to_string(during) + " allocations in process()");
        // a heard chip's level at its bottom changes what is heard (effect 0 runs ESP-A into ESP-B): an impulse's
        // energy over 2 s with each Out Level as the effect has it, then at the bottom of its range. Each channel's
        // mean is taken out first: the effects hold a DC after any input (research notes 2026-12-04-1457, the DC
        // hold), which no level setting is asked to remove.
        for (const char* id : {"mixA7", "mixB7"}) {
            auto m3 = t.boot(roms, "", &err);
            m3->prepare(48000, 512);
            auto w = defaults();
            m3->set_params(w);
            adopt(*m3, w);
            auto energy = [&] {
                const std::vector<float> o = run(*m3, 2.0, 0.5f);
                const size_t n = o.size() / 2;
                double e = 0;
                for (size_t c = 0; c < 2; c++) {
                    double mean = 0;
                    for (size_t i = 0; i < n; i++) mean += o[c * n + i];
                    mean /= double(n);
                    for (size_t i = 0; i < n; i++) e += (o[c * n + i] - mean) * (o[c * n + i] - mean);
                }
                return e;
            };
            const double on = energy();
            w[size_t(param(id))] = 0.0f;
            m3->set_params(w);
            run(*m3, 10.0);   // the first impulse's ring dies away (2000 rings 6.4 s to -60 dB)
            const double off = energy();
            const auto x = m3->readouts();
            char b[64];
            std::snprintf(b, sizeof b, "%.1f", 10 * std::log10(std::max(off, 1e-30) / std::max(on, 1e-30)));
            check(on > 0 && off < on * 1e-3, "[" + x.label[size_t(param(id))] + "] at [" + x.param[size_t(param(id))] + "]: an impulse's output " + b + " dB");
        }
    }

    std::printf("5. the hardware panel\n");
    if (want(5)) {
        std::string err;
        auto m = t.boot(roms, "", &err);
        m->prepare(48000, 512);
        auto v = defaults();
        m->set_params(v);
        run(*m, 0.3);
        auto s = m->panel();
        auto lit = [&](int led) { return s.leds.size() > size_t(led) && s.leds[size_t(led)] > 0; };
        check(lit(dpproplug::LedSelect) && lit(dpproplug::Led48k), "after the boot: Select and 48k lit");
        check(s.digits.size() == 4 && s.digits[0] == 0x5B && s.digits[1] == 0x3F && s.digits[2] == 0x3F && s.digits[3] == 0x3F,
              "the digits show 2000");
        auto press = [&](int id) {
            m->panel_key(id, true);
            run(*m, 0.12);
            m->panel_key(id, false);
            run(*m, 0.3);
        };
        press(dpproplug::KeyParamsA);
        s = m->panel();
        check(lit(dpproplug::LedParamsA) && s.digits[0] == 0x73 && s.digits[3] == 0x06, "Params A: its LED, the digits show P  1; display [" + m->readouts().panel + "]");
        // the OS takes the first two Value knob detents after power-up only to arm the knob ($2031C8), then each moves one effect
        press(dpproplug::KeySelect);
        for (int k = 0; k < 3; k++) press(dpproplug::KeyKnobUp);
        press(dpproplug::KeyEnter);
        run(*m, 1.5);
        check(adopt(*m, v) && v[size_t(kEffect)] == 1.0f, "Select, the Value knob up three detents, Enter: effect 1 offered [" + m->readouts().param[size_t(kEffect)] + "]");
        m->set_params(v);
        run(*m, 0.5);
        check(m->readouts().param[size_t(kEffect)] == "2001 MaJestiC HaLL", "adopted, nothing loaded over it [" + m->readouts().param[size_t(kEffect)] + "]");

        // the Headroom meter (the panel's own): six LEDs a channel at 0, 3, 6, 12, 20 and 30 dB below full scale
        auto headroom = [&](int led0) {
            std::string b;
            for (int k = 0; k < 6; k++) b += lit(led0 + k) ? '1' : '0';
            return b;
        };
        auto expect = [](float peak) {
            std::string b;
            for (int k = 0; k < 6; k++) b += 20.0f * std::log10(std::max(peak, 1e-9f)) >= dpproplug::kHeadroomDb[k] ? '1' : '0';
            return b;
        };
        m->panel();   // what the session so far fed it is shown and gone
        const float amp = std::pow(10.0f, -4.5f / 20.0f);
        std::array<float, 2> out_pk = run_sine(*m, 0.3, amp);
        s = m->panel();
        check(headroom(dpproplug::LedHeadroomL) == "001111" && headroom(dpproplug::LedHeadroomR) == "001111" && lit(dpproplug::LedMeterFunction),
              "a sine at -4.5 dB: Headroom 6-30 lit, 0 and 3 dark, the Meter Function LED lit [" + headroom(dpproplug::LedHeadroomL) + " " +
                  headroom(dpproplug::LedHeadroomR) + "]");
        m->panel_key(dpproplug::KeyMeterFunction, true);
        m->panel_key(dpproplug::KeyMeterFunction, false);
        const auto pk2 = run_sine(*m, 0.3, amp);   // the output meter still shows the first run's peak, barely fallen
        out_pk = {std::max(out_pk[0], pk2[0]), std::max(out_pk[1], pk2[1])};
        s = m->panel();
        const std::string want_l = expect(out_pk[0]), want_r = expect(out_pk[1]);
        check(headroom(dpproplug::LedHeadroomL) == want_l && headroom(dpproplug::LedHeadroomR) == want_r,
              "Meter Function in: the output's peaks " + std::to_string(20.0f * std::log10(std::max(out_pk[0], 1e-9f))) + " / " +
                  std::to_string(20.0f * std::log10(std::max(out_pk[1], 1e-9f))) + " dB show [" + headroom(dpproplug::LedHeadroomL) + " " +
                  headroom(dpproplug::LedHeadroomR) + ", want " + want_l + " " + want_r + "]");
        int blinks = 0;
        for (int k = 0; k < 8; k++) {
            blinks += !m->panel().leds[size_t(dpproplug::LedMeterFunction)];
            std::this_thread::sleep_for(std::chrono::milliseconds(70));
        }
        check(blinks > 0 && blinks < 8, "Meter Function in: its LED blinks (" + std::to_string(blinks) + " of 8 looks dark)");
        m->panel_key(dpproplug::KeyMeterFunction, true);
        m->panel_key(dpproplug::KeyMeterFunction, false);
        run_sine(*m, 0.3, amp);
        s = m->panel();
        check(headroom(dpproplug::LedHeadroomL) == "001111", "Meter Function out again: the input [" + headroom(dpproplug::LedHeadroomL) + "]");
    }

    std::printf("6. a session: the RAM and the edits across a reboot\n");
    if (want(6)) {
        std::string err;
        auto m = t.boot(roms, "", &err);
        m->prepare(48000, 512);
        auto v = defaults();
        v[size_t(kEffect)] = 5;
        m->set_params(v);
        adopt(*m, v);
        v[size_t(param("knob1"))] = 77;
        m->set_params(v);
        run(*m, 5.0);   // past the OS's boot-counter clear (Engine::state)
        const std::string state = m->state();
        const auto before = m->readouts();
        // what the saved RAM holds: the OS's valid flag and power-on count ($200000/1), the current effect ($200E2C)
        const auto ram = [&](size_t a) { return state.size() > 8 + a ? unsigned(uint8_t(state[8 + a])) : 999u; };
        std::printf("    saved: %zu bytes, valid %u, count %u, effect %u\n", state.size(), ram(0), ram(1), ram(0xE2C) << 8 | ram(0xE2D));
        auto m2 = t.boot(roms, state, &err);
        check(m2 != nullptr, "boots from the saved state");
        if (m2) {
            m2->prepare(48000, 512);
            m2->set_params(v);
            const auto after = m2->readouts();
            check(after.param[size_t(kEffect)] == before.param[size_t(kEffect)] && after.param[size_t(param("knob1"))] == "77",
                  "the effect and its edit come back: [" + after.param[size_t(kEffect)] + "] knob [" + after.param[size_t(param("knob1"))] + "]");
            int differ = 0;
            for (size_t i = 0; i < before.param.size(); i++) differ += before.param[i] != after.param[i];
            check(differ == 0, "every readout the same (" + std::to_string(differ) + " differ)");
            // a session's boot loads its effect before the splash, so its main screen can come later than a cold boot's
            // (Engine::boot waits for it): on OpeninG NitE at 6.34 s
            check(after.panel == before.panel, "the display the same, on the main screen: [" + after.panel + "]");
        }
    }

    std::printf("%s (%d failed)\n", fails ? "FAIL" : "ok", fails);
    return fails ? 1 : 0;
}
