// check_machine ROM_DIR: the SP2016 machine, JUCE-free.
//   1. the core through the plugin's path: every program's impulse response at its defaults, from the
//      machine directly at 39,051 Hz, equals sp::Machine's own (load_rom, select);
//   2. readouts: the decay display for every step of every program;
//   3. an impulse through the host at 48 kHz in every program: the reverb is heard, at what level;
//      a longer decay rings longer; a program change starts from silence;
//   4. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   5. knob changes while audio runs take no allocation on the audio thread, and keep the tail;
//   6. the front panel's keys, slider and display as the manual describes them;
//   7. the meters, MONITOR and OVERFLOW against a sine.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/sp2016_machine.hpp"
#include "../plugin/sp2016_panel.hpp"
#include "../core/sp2016.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <thread>

namespace {

const kit::MachineType& T() { return sp2016plug::machine_type(); }

int param(const std::string& id) {
    const auto& ps = T().info.params;
    for (size_t i = 0; i < ps.size(); i++)
        if (ps[i].id == id) return int(i);
    std::fprintf(stderr, "no parameter %s\n", id.c_str());
    std::exit(2);
}

struct Run {
    std::vector<float> l, r;
};

// An impulse (0.5, both inputs) at sample 100 through a fresh host at 48 kHz.
Run impulse(const kit::RomSet& roms, kit_test::Params& p, double seconds) {
    kit::Host* hp = nullptr;
    kit_test::render(T(), roms, p, 48000, 0.0, [](int) { return 512; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    const int total = int(seconds * 48000);
    std::vector<float> in(size_t(total), 0.0f);
    in[100] = 0.5f;
    Run o{std::vector<float>(size_t(total)), std::vector<float>(size_t(total))};
    for (int a = 0; a < total; a += 512) {
        const int n = std::min(512, total - a);
        const float* ins[2] = {in.data() + a, in.data() + a};
        h->process(ins, o.l.data() + a, o.r.data() + a, n);
    }
    return o;
}

float peak(const std::vector<float>& x, size_t from = 0, size_t to = SIZE_MAX) {
    float m = 0;
    for (size_t i = from; i < std::min(to, x.size()); i++) m = std::max(m, std::fabs(x[i]));
    return m;
}

// Seconds until the output stays 60 dB under its peak (10 ms windows).
double ring(const Run& o) {
    const float ref = std::max(peak(o.l), peak(o.r));
    size_t last = 0;
    for (size_t i = 0; i < o.l.size(); i++)
        if (std::max(std::fabs(o.l[i]), std::fabs(o.r[i])) > ref * 1e-3f) last = i;
    return double(last) / 48000.0;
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
    const auto& P = sp::programs();

    std::printf("1. the core: the plugin's path (build, use) against sp::Machine's own\n");
    for (size_t p = 0; p < P.size(); p++) {
        size_t slot = 0;
        for (; slot < t.info.roms.size(); slot++)
            if (t.info.roms[slot].known[0].label == P[p].rom) break;
        sp::Machine a, b;
        a.load_rom(roms.bytes(slot));
        a.select(int(p));
        sp::Rom rom;
        rom.parse(roms.bytes(slot));
        sp::Setup s;
        std::string err;
        const bool built = sp::build(rom, int(p), sp::default_knobs(int(p)), s, err);
        b.use(&s, true);
        const int n = 20000;
        std::vector<float> in(n, 0.0f), al(n), ar(n), bl(n), br(n);
        in[0] = 0.5f;
        a.process(in.data(), in.data(), al.data(), ar.data(), n);
        b.process(in.data(), in.data(), bl.data(), br.data(), n);
        check(built && al == bl && ar == br && peak(al) > 0, std::string(P[p].name) + ": identical, peak " + std::to_string(peak(al)));
    }

    std::printf("2. readouts\n");
    {
        kit_test::Params p(t.info);
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.05, [](int) { return 512; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        const int prog = param("program");
        struct D {
            int program;
            const char* id;
            int step;
            const char* shown;
        };
        const D ds[] = {{0, "roomDecay", 0, "0.2 s"},     {0, "roomDecay", 11, "10 s"},   {1, "plateDecay", 3, "1.5 s"},
                        {2, "hdPlateDecay", 17, "100 s"}, {3, "stRoomDecay", 9, "1.2 s"}, {3, "stRoomDecay", 33, "30 s"},
                        {4, "gatedDecay", 20, "3.4 s"},   {5, "rmxDecay", 6, "200 ms"},   {3, "stRoomPredelay", 24, "25 ms"},
                        {0, "roomPredelay", 3905, "100 ms"}};
        for (const D& d : ds) {
            p.v[size_t(prog)].store(float(d.program));
            p.v[size_t(param(d.id))].store(float(d.step));
            h->sync();
            const auto o = h->readouts();
            const std::string got = o.param[size_t(param(d.id))];
            check(got == d.shown, std::string(d.id) + " " + std::to_string(d.step) + ": " + got);
        }
        p.v[size_t(prog)].store(0.0f);
        h->sync();
        check(h->readouts().param[size_t(param("plateDecay"))].empty(), "another program's knob reads blank");
        p.v[size_t(prog)].store(4.0f);
        h->sync();
        std::printf("       Gated Reverb: %s | %s\n", h->readouts().panel.c_str(), h->readouts().status.c_str());
    }

    std::printf("3. an impulse through the host at 48 kHz\n");
    {
        long lat = 0;
        {
            kit_test::Params p(t.info);
            kit::Host* hp = nullptr;
            kit_test::render(t, roms, p, 48000, 0.0, [](int) { return 512; }, &hp);
            lat = std::unique_ptr<kit::Host>(hp)->latency();
        }
        std::printf("       latency %ld samples (the rate bridge)\n", lat);
        for (size_t pi = 0; pi < P.size(); pi++) {
            kit_test::Params p(t.info);
            p.v[size_t(param("program"))].store(float(pi));
            const Run o = impulse(roms, p, 4.0);
            const float pk = std::max(peak(o.l), peak(o.r));
            check(pk > 0.02f && pk < 1.0f, std::string(P[pi].name) + ": peak " + std::to_string(pk) + " for 0.5 in, rings " +
                                                std::to_string(ring(o)) + " s");
        }
        // decay 3 (1.5 s) against decay 8 (4 s) in the room
        kit_test::Params p(t.info);
        p.v[size_t(param("roomDecay"))].store(3.0f);
        const double r3 = ring(impulse(roms, p, 8.0));
        p.v[size_t(param("roomDecay"))].store(8.0f);
        const double r8 = ring(impulse(roms, p, 8.0));
        check(r8 > r3 * 1.6, "Room Reverb decay 1.5 s then 4 s: rings " + std::to_string(r3) + " s then " + std::to_string(r8) + " s");
        // pre-delay 100 ms moves the reverb's start by 100 ms
        p.v[size_t(param("roomDecay"))].store(3.0f);
        auto first = [&](const Run& o) {
            const float ref = std::max(peak(o.l), peak(o.r));
            for (size_t i = 0; i < o.l.size(); i++)
                if (std::max(std::fabs(o.l[i]), std::fabs(o.r[i])) > ref * 0.05f) return double(i);
            return -1.0;
        };
        const double f0 = first(impulse(roms, p, 1.0));
        p.v[size_t(param("roomPredelay"))].store(3905.0f);
        const double f1 = first(impulse(roms, p, 1.0));
        check(std::fabs((f1 - f0) / 48.0 - 100.0) < 1.0, "pre-delay 100 ms moves the reverb by " + std::to_string((f1 - f0) / 48.0) + " ms");
    }

    std::printf("4. ");
    {
        kit_test::Spec spec;
        spec.change_param = param("roomDecay"), spec.change_to = 11.0f;
        auto at = [&](int program, std::vector<std::pair<const char*, float>> kv, const char* name) {
            kit_test::Setting s{name, {}};
            for (auto& q : t.info.params) s.values.push_back(q.def);
            s.values[size_t(param("program"))] = float(program);
            for (auto& [id, v] : kv) s.values[size_t(param(id))] = v;
            return s;
        };
        spec.tail_settings = {   // every program's longest decay
            at(0, {{"roomDecay", 11}, {"roomPredelay", 19500}}, "Room 10 s, pre-delay 500 ms"),
            at(1, {{"plateDecay", 11}}, "Plate 10 s"),
            at(2, {{"hdPlateDecay", 16}}, "Hi Density Plate 50 s"),   // 100 s rings past the 60 s tail (shared/README.md, Tails)
            at(3, {{"stRoomDecay", 33}, {"stRoomPredelay", 249}}, "Stereo Room 30 s, pre-delay 250 ms"),
            at(4, {{"gatedDecay", 31}, {"gatedThreshold", 0}, {"gatedPredelay", 249}}, "Gated Reverb 9.9 s, gate open, pre-delay 250 ms"),
            at(5, {{"rmxDecay", 28}, {"rmxPredelay", 31200}}, "RMX 750 ms, pre-delay 800 ms"),
            at(6, {{"multiTapLastTap", 238}, {"multiTapPredelay1", 40}, {"multiTapPredelay2", 40}}, "Multi Tap 1200 ms, pre-delays 200 ms"),
            at(7, {{"genericDecay", 16}, {"genericLowFactor", 12}, {"genericHighFactor", 8}, {"genericRoomSize", 9}, {"genericPredelay", 50}},
               "Generic 10 s, flat-to-boosted EQ, size 10, pre-delay 100 ms"),
        };
        spec.tail_settle = 0.2;
        {   // both MIX faders at DRY: the input, delayed only by the latency
            std::vector<float> dry;
            for (auto& q : t.info.params) dry.push_back(q.def);
            dry[size_t(param("mix1"))] = dry[size_t(param("mix2"))] = 0.0f;
            spec.dry = dry;
        }
        // PROGRAM, PROGRAM (the next program shown), EXECUTE: the program changes
        spec.panel_key = {{sp2016plug::KeyProgram, sp2016plug::KeyProgram, sp2016plug::KeyExecute}, param("program"), 0.0};
        spec.panel_override = {{sp2016plug::KeyProgram, sp2016plug::KeyProgram, sp2016plug::KeyExecute}, param("program"), 3.0f, 0.0};
        fails += kit_test::run_standard_checks(t, roms, spec);
    }

    std::printf("5. knob changes while audio runs\n");
    {
        kit_test::Params p(t.info);
        p.v[size_t(param("program"))].store(3.0f);
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        std::vector<float> in(256, 0.0f), l(256), r(256);
        const float* ins[2] = {in.data(), in.data()};
        in[0] = 0.5f;
        h->process(ins, l.data(), r.data(), 256);
        in[0] = 0.0f;
        for (int i = 0; i < 40; i++) h->process(ins, l.data(), r.data(), 256);
        float after = 0;
        long allocs = 0;
        for (int step = 0; step < 20; step++) {
            p.v[size_t(param("stRoomDecay"))].store(float(5 + step));
            p.v[size_t(param("stRoomHighRolloff"))].store(float(step % 16));
            h->sync();   // the control thread builds the program's words
            kit_test::allocations = 0;
            kit_test::counting = true;
            h->process(ins, l.data(), r.data(), 256);
            kit_test::counting = false;
            allocs += kit_test::allocations.load();
            after = std::max(after, peak(l));
        }
        check(allocs == 0, "taking 20 knob changes allocated " + std::to_string(allocs) + " times on the audio thread");
        check(after > 1e-4f, "the tail rings on through 20 knob changes: peak " + std::to_string(after));
    }

    std::printf("6. the front panel, as the manual describes it\n");
    {
        using namespace sp2016plug;
        kit_test::Params p(t.info);
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        auto shows = [&]() { h->refresh_panel(); auto a = h->panel().alpha; while (!a.empty() && a.back() == ' ') a.pop_back(); return a; };
        auto led = [&](int i) { h->refresh_panel(); return h->panel().leds[size_t(i)] > 0; };
        auto take = [&]() { kit_test::adopt(*h, p); h->sync(); };
        check(shows() == "ROOM REVERB", "at boot the display shows the active program: \"" + shows() + "\"");
        kit_test::press(*h, {KeyParameter});
        check(shows() == "DECAY TIME   2.5S" && led(LedParameter), "PARAMETER: the first parameter and its value: \"" + shows() + "\"");
        h->panel_input(InputAdjust, 1.0f);   // a short range follows the slider
        h->refresh_panel();
        take();
        check(std::lround(p.v[size_t(param("roomDecay"))].load()) == 11 && shows() == "DECAY TIME   10S",
              "the slider to + sets decay to its last step: \"" + shows() + "\"");
        h->panel_input(InputAdjust, 0.5f);
        h->refresh_panel();
        take();
        check(std::lround(p.v[size_t(param("roomDecay"))].load()) == 6, "and the centre to the middle step (" +
                                                                           std::to_string(std::lround(p.v[size_t(param("roomDecay"))].load())) + ")");
        kit_test::press(*h, {KeyParameter});   // pre-delay: 19500 steps, set by rate
        h->panel_input(InputAdjust, 0.95f);
        bool plus = false;
        for (int i = 0; i < 12; i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            plus = plus || led(LedPlus);
            take();
        }
        h->panel_input(InputAdjust, 0.5f);
        h->refresh_panel();
        take();
        const long pre = std::lround(p.v[size_t(param("roomPredelay"))].load());
        check(plus && pre > 1000 && pre < 19500, "a wide range counts up while the slider is past the dead band, + lit: pre-delay " +
                                                     std::to_string(pre) + " samples, \"" + shows() + "\"");
        const long pre2 = std::lround(p.v[size_t(param("roomPredelay"))].load());
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        take();
        check(std::lround(p.v[size_t(param("roomPredelay"))].load()) == pre2 && !led(LedPlus) && !led(LedMinus), "and stops in the dead band");
        kit_test::press(*h, {KeySoft});
        take();
        check(p.v[size_t(param("inputOff"))].load() > 0.5f && shows() == "ENABLE INPUT" && led(LedCommand),
              "SOFT KEY disables the input and shows the pair's other command: \"" + shows() + "\"");
        kit_test::press(*h, {KeySoft});
        take();
        check(p.v[size_t(param("inputOff"))].load() < 0.5f && shows() == "DISABLE INPUT", "and again enables it");
        kit_test::press(*h, {KeyProgram, KeyProgram, KeyProgram, KeyProgram});
        check(shows() == "STEREO ROOM" && std::lround(p.v[0].load()) == 0, "PROGRAM steps the list without changing the program");
        h->panel_key(KeyDefine, true);
        check(shows() == "PROGRAM NAME F08" && led(LedDefineTri), "DEFINE held: the manual's program code: \"" + shows() + "\"");
        h->panel_key(KeyDefine, false);
        kit_test::press(*h, {KeyExecute});
        take();
        check(std::lround(p.v[0].load()) == 3, "EXECUTE makes it the active program");
        kit_test::press(*h, {KeyParameter, KeyParameter});
        check(shows() == "F         *    R", "Stereo Room's position: F * R at step 10 of 14: \"" + shows() + "\"");
        kit_test::press(*h, {KeyParameter});
        check(shows().rfind("PRE-DELAY", 0) == 0, "Stereo Room: PARAMETER goes from position to pre-delay (room size left out): \"" + shows() + "\"");
        kit_test::press(*h, {KeyParameter, KeyParameter, KeyParameter, KeyParameter, KeyParameter, KeyParameter, KeyParameter});
        check(shows().rfind("DECAY", 0) == 0, "Stereo Room: nine parameters, round to decay: \"" + shows() + "\"");
        kit_test::press(*h, {KeyCommand});
        h->panel_input(InputAdjust, 0.9f);   // the second softkey pair
        h->refresh_panel();
        kit_test::press(*h, {KeyExecute, KeySoft});
        take();
        check(p.v[size_t(param("reverbClear"))].load() > 0.5f && shows() == "RESUME REVERB",
              "COMMAND, the slider and EXECUTE ready CLEAR REVERB; SOFT KEY does it: \"" + shows() + "\"");
    }

    std::printf("7. the meters, MONITOR and OVERFLOW\n");
    {
        using namespace sp2016plug;
        kit_test::Params p(t.info);
        p.v[size_t(param("output1"))].store(0.0f), p.v[size_t(param("output2"))].store(0.0f);   // the outputs silent
        // no audio until the faders are in (render's noise would reach the outputs at the default level, and the
        // meter would hold that), then silence while the step to 0 is ramped
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.0, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        h->sync();
        kit_test::run_audio(*h, 0.3);
        auto bars = [&]() {
            const auto st = h->panel();
            std::string b;
            for (int i = 0; i < NumMeterLeds; i++) b += st.leds[size_t(LedMeter1 + i)] ? '1' : '0';
            b += ' ';
            for (int i = 0; i < NumMeterLeds; i++) b += st.leds[size_t(LedMeter2 + i)] ? '1' : '0';
            return b;
        };
        auto over = [&]() { return h->panel().leds[size_t(LedOverflow)] > 0; };
        kit_test::run_sine(*h, 0.3, 0.316f);   // -10 dB: -48 to -12 lit, -9 not
        check(bars() == "1111100000 1111100000" && !over(), "a sine at -10 dB: the inputs to the -12 dB segment, no OVERFLOW [" + bars() + "]");
        kit_test::press(*h, {KeyMonitor});
        kit_test::run_sine(*h, 0.3, 0.316f);
        check(bars() == "0000000000 0000000000", "MONITOR: the meters show the outputs, faded out [" + bars() + "]");
        kit_test::press(*h, {KeyMonitor});
        kit_test::run_sine(*h, 0.3, 0.316f);
        check(bars() == "1111100000 1111100000", "MONITOR again: back to the inputs [" + bars() + "]");
        kit_test::run_sine(*h, 0.3, 1.2f);
        check(bars() == "1111111111 1111111111" && over(), "over full scale: LIMIT and OVERFLOW lit [" + bars() + "]");
        std::this_thread::sleep_for(std::chrono::milliseconds(700));   // the meters fall 20 dB/s, OVERFLOW holds 150 ms
        kit_test::run_sine(*h, 0.3, 0.316f);
        check(bars() == "1111100000 1111100000" && !over(), "back to -10 dB: OVERFLOW out, the meters fallen [" + bars() + "]");
    }

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
