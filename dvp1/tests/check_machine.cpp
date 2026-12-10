// check_machine ROM_DIR: the DVP-1 machine, JUCE-free.
//   1. boot from a cleared battery RAM: the firmware's cold start, the factory presets, the defaults
//      equal to what the firmware holds (nothing typed);
//   2. settings typed on the panel in all four modes, read back from the firmware's RAM, with the time
//      each took in audio;
//   3. MIDI: a note makes the vocoder sound, its note-off lets it go;
//   4. the battery RAM across a reboot (a written program survives; the session's edit buffer too);
//   5. the INPUT LEVEL LEDs against a sine, before and after INPUT LEVEL;
//   6. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks).
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/dvp1_machine.hpp"
#include "../plugin/dvp1_panel.hpp"
#include "../core/settings.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

const kit::MachineType& T() { return dvp1plug::machine_type(); }
int index_of(const std::string& id) {
    const auto& p = T().info.params;
    for (size_t i = 0; i < p.size(); i++)
        if (p[i].id == id) return int(i);
    std::fprintf(stderr, "no parameter %s\n", id.c_str());
    std::exit(2);
}
std::vector<float> defaults() {
    std::vector<float> v;
    for (auto& p : T().info.params) v.push_back(p.def);
    return v;
}
// Runs `seconds` of audio (a saw at 220 Hz, 0.3, or silence) through the machine at 48 kHz.
double run(kit::Machine& m, double seconds, bool saw = false, std::vector<float>* keep = nullptr) {
    const int B = 480;
    std::vector<float> in(B), l(B), r(B);
    static double ph = 0;
    double sum = 0;
    long n = 0;
    for (long k = 0; k < long(seconds * 48000 / B); k++) {
        for (auto& x : in) {
            x = saw ? float(0.3 * (2 * ph - 1)) : 0.0f;
            ph += 220.0 / 48000;
            if (ph >= 1) ph -= 1;
        }
        const float* ins[1] = {in.data()};
        m.process(ins, l.data(), r.data(), B);
        for (float y : l) sum += double(y) * y, n++;
        if (keep) keep->insert(keep->end(), l.begin(), l.end());
    }
    return n ? std::sqrt(sum / double(n)) : 0;
}
std::string readout(const kit::Machine& m, int i) { return m.readouts().param[size_t(i)]; }
// seconds of a 1 kHz sine at `amp` into the machine, its phase carried on from the last call (a jump would ring in
// the rate bridge's filter and read as a louder peak)
void run_sine(kit::Machine& m, double seconds, float amp) {
    const int B = 256;
    std::vector<float> in(B), l(B), r(B);
    static long at = 0;
    for (long k = 0; k < long(seconds * 48000 / B); k++) {
        for (auto& x : in) x = amp * float(std::sin(2.0 * 3.14159265358979 * 1000.0 * double(at++) / 48000.0));
        const float* ins[1] = {in.data()};
        m.process(ins, l.data(), r.data(), B);
    }
}
bool busy(const kit::Machine& m) { return m.readouts().status.find("typing") != std::string::npos; }
// Audio until the readouts stop saying "typing", at most `limit` seconds; returns the time taken.
double settle(kit::Machine& m, double limit = 12.0) {
    double t = 0;
    run(m, 0.05), t += 0.05;
    while (busy(m) && t < limit) run(m, 0.05), t += 0.05;
    return t;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s ROM_DIR\n", argv[0]);
        return 2;
    }
    const auto& t = T();
    auto roms = kit_test::load_roms(t, argv[1]);
    std::printf("ROMs: %s\n", roms.describe(t.info.roms).c_str());
    if (!roms.complete()) return 2;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };
    const int Program = index_of("program"), Mode = index_of("mode"), Chorus = index_of("chorus"),
              Unison = index_of("unison");

    std::printf("1. cold start\n");
    std::string err;
    auto m = t.boot(roms, "", &err);
    check(m != nullptr, "boots" + (m ? std::string() : ": " + err));
    if (!m) return 1;
    m->prepare(48000, 512);
    {
        auto pr = m->presets();
        check(pr.size() == 64, "64 factory presets (" + std::to_string(pr.size()) + ")");
        if (pr.size() == 64)
            check(pr[0].name == "11 Vocoder (factory)" && pr[22].name == "37 Internal Wave (factory)" &&
                      pr[4].name == "15 Harmonize (factory)" && pr[6].name == "17 Pitch Shift (factory)",
                  "named by number and mode: " + pr[0].name + ", " + pr[4].name + ", " + pr[6].name + ", " + pr[22].name);
        {
            // the unit starts cold on 11 Vocoder (its edit buffer = factory 11)
            const auto st = m->state();
            const auto* ram = reinterpret_cast<const uint8_t*>(st.data());
            const dvp1::Settings f0 = dvp1::settings_of_record(roms.bytes(0).data() + dvp1::kRomFactory, 0),
                                 s = dvp1::settings_of_record(ram + dvp1::kRamEdit, ram[dvp1::kRamSlot]);
            check(st.size() == 2048 && s.slot == 0 && dvp1::same(f0, s), "the firmware's cold start holds factory 11 Vocoder");
        }
        m->set_params(defaults());
        auto ro = m->readouts();
        check(!busy(*m), "the defaults are typed before the first block (PROGRAM 1 5)");
        check(ro.param[size_t(Program)] == "15 Harmonize", "program readout: " + ro.param[size_t(Program)]);
        check(ro.panel.rfind("15", 0) == 0, "display: " + ro.panel);
        check(ro.param[size_t(index_of("waveform"))].empty() && ro.param[size_t(index_of("formant_shift"))].empty() &&
                  !ro.param[size_t(index_of("note1"))].empty() && ro.param[size_t(index_of("coarse"))].empty(),
              "only harmonize's parameters are shown");
        {
            // the defaults are factory 15's record: the firmware offers nothing different back
            const auto st = m->panel();
            const auto d = defaults();
            int differ = 0;
            for (size_t i = 0; i < st.adopt.size(); i++)
                if (!std::isnan(st.adopt[i]) && std::abs(st.adopt[i] - d[i]) > 1e-4f) differ++;
            check(differ == 0, "the defaults equal factory 15 and the cold-start globals (" + std::to_string(differ) + " differ)");
        }
    }

    std::printf("2. typed settings\n");
    {
        auto v = defaults();
        struct Case {
            const char* what;
            std::vector<std::pair<std::string, float>> set;
        };
        const Case cases[] = {
            {"program 11 (vocoder)", {{"program", 0}}},
            {"formant shift -10, window 3 (vocoder)", {{"formant_shift", -10}, {"window_length", 3}}},
            {"formant shift +15 (knob, over the pickup)", {{"formant_shift", 15}}},
            {"chorus off, unison on, detune 1", {{"chorus", 0}, {"unison", 1}, {"unison_detune", 1}}},
            {"program 23 (internal wave)", {{"program", 10}}},
            {"waveform Male \"a\" 2 (a DSP reload)", {{"waveform", 3}}},
            // (a program change and edits in one go type only the edits that differ from the host's
            // last values: the rest are the new program's own, offered back to the host)
            {"program 15 (harmonize)", {{"program", 4}}},
            {"note 1 +7, note 2 off, key note G3", {{"note1", 20}, {"note2", 0}, {"key_note", 31}}},
            {"program 17 (pitch shift), coarse -5, fine 50", {{"program", 6}, {"coarse", -5}, {"fine", 50}}},
            {"fine 47 (UP / DOWN)", {{"fine", 47}}},
            {"mode vocoder on the same program", {{"mode", 0}}},
            {"MIDI channel 3, gate threshold 5 (globals)", {{"midi_channel", 3}, {"gate_threshold", 5}}},
            {"MIDI channel 1 again", {{"midi_channel", 1}}},
        };
        for (auto& c : cases) {
            for (auto& [id, val] : c.set) v[size_t(index_of(id))] = val;
            const bool prog = std::any_of(c.set.begin(), c.set.end(), [](auto& p) { return p.first == "program"; });
            m->set_params(v);
            const double took = settle(*m);
            // a program change brings its own settings back to the host (PanelState::adopt)
            auto st = m->panel();
            if (!st.adopt.empty()) {   // the host takes what the firmware offers
                for (size_t i = 0; i < st.adopt.size(); i++)
                    if (!std::isnan(st.adopt[i])) {
                        bool asked = false;
                        for (auto& [id, val] : c.set) asked |= size_t(index_of(id)) == i;
                        if (!asked) v[i] = st.adopt[i];
                    }
                m->adopted(v);
            }
            bool ok = true;
            std::string got;
            auto ro = m->readouts();
            for (auto& [id, val] : c.set) {
                const int i = index_of(id);
                const auto& p = t.info.params[size_t(i)];
                std::string want = p.kind == kit::Param::Choice ? p.choices[size_t(std::lround(val))]
                                   : p.kind == kit::Param::Int && p.listed ? ro.param[size_t(i)]
                                                                           : std::to_string(int(std::lround(val)));
                got += " " + id + "=" + ro.param[size_t(i)];
                ok &= ro.param[size_t(i)] == want;
            }
            if (prog) ok &= ro.param[size_t(Program)].rfind(std::to_string(int(v[size_t(Program)]) / 8 + 1) +
                                                           std::to_string(int(v[size_t(Program)]) % 8 + 1), 0) == 0;
            char b[64];
            std::snprintf(b, sizeof b, " (%.2f s; display %s)", took, ro.panel.c_str());
            check(ok, std::string(c.what) + ":" + got + b);
        }
        // hide_unused: what shows in pitch shift mode (program 18)
        v[size_t(Program)] = 7;
        m->set_params(v);
        settle(*m);
        auto ro = m->readouts();
        check(!ro.param[size_t(index_of("coarse"))].empty() && ro.param[size_t(index_of("formant_shift"))].empty() &&
                  ro.param[size_t(index_of("note1"))].empty(),
              "pitch shift shows Shift Level, not the vocoder's or harmonize's parameters");
        (void)Mode, (void)Chorus, (void)Unison;
    }

    std::printf("3. MIDI\n");
    {
        auto m2 = t.boot(roms, "", &err);
        m2->prepare(48000, 512);
        auto v = defaults();
        const auto p0 = m2->presets()[0];   // 11 Vocoder
        for (size_t i = 0; i < p0.values.size(); i++) v[i] = p0.values[i];
        m2->set_params(v);
        const double quiet = run(*m2, 1.0, true);
        const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0};
        m2->midi(on, 3, 0);
        run(*m2, 0.3, true);
        const double note = run(*m2, 1.0, true);
        m2->midi(off, 3, 0);
        run(*m2, 1.5, true);
        const double after = run(*m2, 1.0, true);
        char b[160];
        std::snprintf(b, sizeof b, "vocoder on a saw: rms %.4f without a note, %.4f with note 60, %.4f after its note-off", quiet,
                      note, after);
        check(note > 0.01 && note > 10 * quiet && after < note / 10, b);
    }

    std::printf("4. battery RAM across a reboot\n");
    {
        auto v = defaults();
        v[size_t(index_of("note2"))] = 22;   // +9
        m->set_params(v);
        settle(*m);
        run(*m, 0.6);   // the battery copy is taken every half second
        const std::string bat = m->state();
        check(bat.size() == 2048, "the state is the 2 KB battery RAM");
        auto m3 = t.boot(roms, bat, &err);
        check(m3 != nullptr, "boots with it");
        if (m3) {
            m3->prepare(48000, 512);
            m3->set_params(v);
            check(!busy(*m3), "the session's settings are back without typing: note 2 " + readout(*m3, index_of("note2")));
        }
    }

    std::printf("5. the INPUT LEVEL LEDs\n");
    {
        // -10, 0, +3, +6 on the panel = 20, 10, 7 and 4 dB below the ADC's full scale, after INPUT LEVEL
        auto lv = [&]() {
            const auto st = m->panel();
            std::string b;
            for (int k = 0; k < 4; k++) b += st.leds.size() > size_t(dvp1plug::LedLevel + k) && st.leds[size_t(dvp1plug::LedLevel + k)] ? '1' : '0';
            return b;
        };
        auto v = defaults();
        m->set_params(v);
        settle(*m);
        m->panel();
        run(*m, 0.3);
        check(lv() == "0000", "silence: dark [" + lv() + "]");
        v[size_t(index_of("input"))] = -12;
        m->set_params(v);
        run_sine(*m, 0.3, 0.53f);
        check(lv() == "1000", "a sine at -5.5 dB with INPUT LEVEL at -12 dB: -10 lit [" + lv() + "]");
        run(*m, 0.05);   // INPUT LEVEL acts after the rate bridge: let the louder sine out of it before the gain goes up
        v[size_t(index_of("input"))] = 0;
        m->set_params(v);
        run_sine(*m, 0.3, 0.376f);
        check(lv() == "1100", "-8.5 dB, INPUT LEVEL 0 dB: -10 and 0 [" + lv() + "]");
        run_sine(*m, 0.3, 0.53f);
        check(lv() == "1110", "-5.5 dB: -10, 0, +3 [" + lv() + "]");
        run_sine(*m, 0.3, 0.79f);
        check(lv() == "1111", "-2 dB: all four [" + lv() + "]");
    }

    std::printf("6. the kit's checks\n");
    {
        kit_test::Spec spec;
        spec.change_param = index_of("note1"), spec.change_to = 20, spec.settle_seconds = 1.0;   // +7
        spec.names_settle = 1.0;
        // PROGRAM 2 3: program 23 (internal wave), offered to the host
        spec.panel_key = {{dvp1plug::KeyProgram, dvp1plug::KeyNum1 + 1, dvp1plug::KeyNum1 + 2}, Program, 1.0};
        spec.panel_override = {{dvp1plug::KeyProgram, dvp1plug::KeyNum1 + 1, dvp1plug::KeyNum1 + 2}, Program, 6.0f, 1.0};
        auto dry = defaults();
        dry[size_t(index_of("direct"))] = 10;
        dry[size_t(index_of("effect"))] = 0;
        spec.dry = dry;
        fails += kit_test::run_standard_checks(t, roms, spec);
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
