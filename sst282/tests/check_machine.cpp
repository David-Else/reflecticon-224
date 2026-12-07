// check_machine ROM_DIR [RAW_IN RAW_OUT]: the SST-282 machine, JUCE-free.
//   1. the core: RAW_IN (mono float64 at 96 kHz) through sst282::Machine with the core's default
//      controls, written to RAW_OUT as stereo interleaved float64 (compare with the SST-282
//      project's cpp/run.cpp on the same file);
//   2. the PROMs: the binary images, and the same bytes as the text dumps they were published as;
//   3. readouts for the defaults and a few settings;
//   4. an impulse through the host: the program's audition taps heard at their PROM times, the
//      feedback's tail, direct only;
//   5. the kit's host checks (block sizes, no allocation, a change reaches the machine, instances);
//   6. the panel keys: programs, row, decay, MIXED/DRY, REVERB/ECHO, PUSH TO SET with the echo pot;
//   7. a live change while audio runs;
//   8. what it costs (real-time factor).
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/sst282_machine.hpp"
#include "../plugin/sst282_panel.hpp"
#include "../core/sst282.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

static kit::RomSet load_roms(const kit::MachineType& t, const std::string& dir) {
    std::vector<kit::RomFile> files;
    for (auto& e : std::filesystem::directory_iterator(dir)) {
        if (!e.is_regular_file() || !kit::any_size_fits(t.info.roms, size_t(e.file_size()))) continue;
        std::ifstream f(e.path(), std::ios::binary);
        files.push_back({e.path().filename().string(), e.path().string(),
                         std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {})});
    }
    return kit::recognise(t.info.roms, files);
}

// The text format the dumps were published in, from bytes.
static std::vector<uint8_t> as_text_dump(const std::vector<uint8_t>& b) {
    std::string s;
    for (size_t a = 0; a < b.size(); a++) {
        s += "Memory Address: " + std::to_string(a) + " Value (LSB-MSB) : [";
        for (int k = 0; k < 8; k++) s += std::string(k ? ", " : "") + char('0' + ((b[a] >> k) & 1));
        s += "]\n";
    }
    return {s.begin(), s.end()};
}

enum { InputLevel, LfCut, HfCut, Direct, Taps12, Taps34, Taps56, Taps78, Feedback, Mixed, Mode, Program, Decay, EchoMs,
       Modulation, RefSag, NumParams };

// An impulse (0.5 full scale) through a fresh host at 48 kHz; returns left and right.
static void impulse(const kit::MachineType& t, const kit::RomSet& roms, kit_test::Params& p, double seconds,
                    std::vector<float>& ol, std::vector<float>& orr, long* latency = nullptr, int at_sample = 100) {
    auto host = std::make_unique<kit::Host>(t, p.ptrs());
    std::string err;
    auto m = t.boot(roms, "", &err);
    if (!m) {
        std::fprintf(stderr, "boot failed: %s\n", err.c_str());
        std::exit(1);
    }
    host->prepare(48000, 512);
    host->install(std::move(m));
    if (latency) *latency = host->latency();
    int total = int(seconds * 48000);
    std::vector<float> in(size_t(total), 0.0f);
    ol.assign(size_t(total), 0.0f);
    orr.assign(size_t(total), 0.0f);
    if (at_sample >= 0) in[size_t(at_sample)] = 0.5f;
    for (int at = 0; at < total; at += 512) {
        int n = std::min(512, total - at);
        const float* ins[1] = {in.data() + at};
        host->process(ins, ol.data() + at, orr.data() + at, n);
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s ROM_DIR [RAW_IN RAW_OUT]\n", argv[0]);
        return 2;
    }
    const auto& t = sst282plug::machine_type();
    auto roms = load_roms(t, argv[1]);
    std::printf("PROMs: %s\n", roms.describe(t.info.roms).c_str());
    if (!roms.complete()) return 2;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };
    check(t.info.params.size() == NumParams, "the parameter table has the enum's size");

    if (argc >= 4) {
        std::printf("1. the core on %s\n", argv[2]);
        sst282::Proms pr{roms.bytes(0), roms.bytes(1)};
        std::ifstream f(argv[2], std::ios::binary | std::ios::ate);
        size_t n = size_t(f.tellg()) / 8;
        f.seekg(0);
        std::vector<double> x(n), y(2 * n);
        f.read(reinterpret_cast<char*>(x.data()), std::streamsize(8 * n));
        sst282::Machine mach(pr);
        for (size_t i = 0; i < n; i++) mach.step(x[i], y[2 * i], y[2 * i + 1]);
        std::ofstream(argv[3], std::ios::binary).write(reinterpret_cast<const char*>(y.data()), std::streamsize(16 * n));
        std::printf("  wrote %zu frames to %s\n", n, argv[3]);
    }

    std::printf("2. the PROMs as text dumps\n");
    {
        std::vector<kit::RomFile> files = {{"romMemory_DM74S471_12_1_MOM1_U35_2.txt", "mem:u35", as_text_dump(roms.bytes(0))},
                                           {"romMemory_DM74S288_2_7_ADS1_32byte.txt", "mem:u19", as_text_dump(roms.bytes(1))}};
        check(files[0].bytes.size() == 16018 && files[1].bytes.size() == 1974, "the text dumps have the published sizes");
        auto tr = kit::recognise(t.info.roms, files);
        std::printf("  recognised: %s\n", tr.describe(t.info.roms).c_str());
        check(tr.complete() && tr.slots[0].known && tr.slots[1].known, "both recognised as the known text dumps");
        std::string err;
        auto mt = t.boot(tr, "", &err), mb = t.boot(roms, "", &err);
        check(mt && mb, "boots from the text dumps and from the binaries");
        if (mt && mb) {
            // the same output from both
            std::vector<float> v(t.info.params.size());
            for (size_t i = 0; i < v.size(); i++) v[i] = t.info.params[i].def;
            mt->prepare(48000, 512), mb->prepare(48000, 512);
            mt->set_params(v), mb->set_params(v);
            std::vector<float> in(4800, 0.0f), al(4800), ar(4800), bl(4800), br(4800);
            in[10] = 0.5f;
            const float* ins[1] = {in.data()};
            float d = 0;
            for (int k = 0; k < 10; k++) {
                mt->process(ins, al.data(), ar.data(), 4800);
                mb->process(ins, bl.data(), br.data(), 4800);
                for (int i = 0; i < 4800; i++) d = std::max({d, std::fabs(al[i] - bl[i]), std::fabs(ar[i] - br[i])});
                in[10] = 0.0f;
            }
            check(d == 0.0f, "text dumps and binaries give the same output");
        }
        // the same dumps as a Windows editor or a download may leave them: CR LF line ends, no last line end
        auto variant = [&](bool crlf, bool no_last) {
            std::vector<kit::RomFile> fs = files;
            for (auto& f : fs) {
                std::vector<uint8_t> o;
                for (uint8_t c : f.bytes) {
                    if (c == '\n' && crlf) o.push_back('\r');
                    o.push_back(c);
                }
                if (no_last) o.resize(o.size() - (crlf ? 2 : 1));
                f.bytes = o;
            }
            auto r = kit::recognise(t.info.roms, fs);
            std::string e;
            auto m = r.complete() ? t.boot(r, "", &e) : nullptr;
            if (!m) return false;
            std::vector<float> v(t.info.params.size());
            for (size_t i = 0; i < v.size(); i++) v[i] = t.info.params[i].def;
            m->set_params(v);
            return m->readouts().status.empty();   // the known PROMs, by their bytes
        };
        check(variant(true, false), "text dumps with CR LF line ends: taken, and known");
        check(variant(false, true) && variant(true, true), "and without the last line end");
        {   // a damaged dump is refused, not run on a guess
            auto bad = files;
            std::string s(bad[1].bytes.begin(), bad[1].bytes.end());
            const size_t at = s.find("[0");
            s[at + 1] = '2';   // same size, a bit that is neither 0 nor 1
            bad[1].bytes.assign(s.begin(), s.end());
            std::string e;
            check(at != std::string::npos && !t.boot(kit::recognise(t.info.roms, bad), "", &e) && !e.empty(),
                  "a text dump with a bit that is not 0 or 1 is refused: " + e);
        }
    }

    std::printf("3. readouts\n");
    {
        kit_test::Params p(t.info);
        kit::Host host(t, p.ptrs());
        std::string err;
        host.prepare(48000, 512);
        host.install(t.boot(roms, "", &err));
        auto show = [&](const char* what) {
            auto r = host.readouts();
            std::printf("  %s: panel \"%s\"\n   ", what, r.panel.c_str());
            for (size_t i = 0; i < r.param.size(); i++) std::printf(" %s=%s;", t.info.params[i].id.c_str(), r.param[i].c_str());
            std::printf("\n");
            return r;
        };
        auto r = show("defaults");
        check(r.param[Program] == "Room 1 (L 15 39 76 80, R 35 22 55 97 ms)", "Room 1's audition taps from U35: " + r.param[Program]);
        check(r.param[Decay] == "medium (taps 18-247 ms)", "decay medium = reverb tap set 0: " + r.param[Decay]);
        check(r.param[EchoMs].empty(), "the echo time does nothing in reverb mode");
        check(r.status.empty(), "the known dumps: no warning");
        p.v[Program].store(4.0f);
        p.v[Decay].store(1.0f);
        p.v[Mode].store(1.0f);
        p.v[Feedback].store(0.5f);
        p.v[HfCut].store(1.0f);
        host.sync();
        r = show("Comb 6, long, echo, feedback 0.5, HF cut max");
        check(r.param[Program] == "Comb 6 (L 24 30 36 42, R 27 33 39 45 ms)", "Comb 6 matches the panel legend's 6 ms spacing");
        check(r.param[Decay] == "long (taps 47-247 ms)", "decay long = reverb tap set 1: " + r.param[Decay]);
        check(r.param[EchoMs] == "100 ms", "echo time shown in echo mode");
        check(r.param[HfCut].find("2.6 kHz") != std::string::npos, "HF cut max: corner 2.6 kHz (" + r.param[HfCut] + ")");
        check(r.param[Feedback] == "50 % (-7.9 dB)", "echo feedback at half: R26 + 47k loading, -7.9 dB re full (" + r.param[Feedback] + ")");
        p.v[Mode].store(0.0f);
        host.sync();
        r = host.readouts();
        check(r.param[Feedback] == "50 % (-12.1 dB)", "reverb feedback at half: R25 loading, -12.1 dB re full (" + r.param[Feedback] + ")");
    }

    std::printf("4. an impulse through the host at 48 kHz\n");
    {
        long lat = 0;
        kit_test::Params p0(t.info), pfb(t.info), pdir(t.info);
        p0.v[Feedback].store(0.0f);
        pdir.v[Mixed].store(0.0f);
        pdir.v[Direct].store(1.0f);
        std::vector<float> l0, r0, lf, rf, ld, rd;
        impulse(t, roms, p0, 2.0, l0, r0, &lat);
        impulse(t, roms, pfb, 2.0, lf, rf);
        impulse(t, roms, pdir, 0.5, ld, rd);
        auto first = [&](const std::vector<float>& v) {
            float pk = 0;
            for (float x : v) pk = std::max(pk, std::fabs(x));
            for (size_t i = 0; i < v.size(); i++)
                if (std::fabs(v[i]) > 0.3f * pk) return (double(i) - 100 - lat) / 48.0;
            return -1.0;
        };
        // the first audition tap: Room 1 A1 = 15 ms (left), A2 = 22 ms (right); LPF-2/3 add ~0.1 ms
        double fl = first(l0), fr = first(r0);
        check(std::fabs(fl - 15.0) < 0.7 && std::fabs(fr - 22.0) < 0.7,
              "Room 1: first taps at " + std::to_string(fl) + " ms (L, 15) and " + std::to_string(fr) + " ms (R, 22)");
        auto energy = [](const std::vector<float>& v, double from_s) {
            double e = 0;
            for (size_t i = size_t(from_s * 48000); i < v.size(); i++) e += double(v[i]) * v[i];
            return e;
        };
        double e0 = energy(l0, 0.4), ef = energy(lf, 0.4);
        check(ef > 1e4 * std::max(e0, 1e-30), "feedback 0.75 vs 0: tail energy after 0.4 s " + std::to_string(ef) + " vs " +
                                                    std::to_string(e0));
        int od = int(std::max_element(ld.begin(), ld.end(), [](float x, float y) { return std::fabs(x) < std::fabs(y); }) - ld.begin());
        check(std::abs(od - (100 + int(lat))) <= 2, "direct only: the impulse peaks at " + std::to_string(od - 100) +
                                                        " samples (latency " + std::to_string(lat) + ")");
    }

    {
        // How long the unit rings at full FEEDBACK: a 0.2 s noise burst, then the time for the output
        // to fall 60 dB. The plugin's tail (Info::tail_seconds) has to cover the longest.
        auto ring = [&](std::vector<std::pair<int, float>> set) {
            std::string err;
            auto m = t.boot(roms, "", &err);
            std::vector<float> v(t.info.params.size());
            for (size_t i = 0; i < v.size(); i++) v[i] = t.info.params[i].def;
            for (auto& [i, x] : set) v[size_t(i)] = x;
            m->prepare(48000, 480);
            m->set_params(v);
            std::mt19937 rng(1);
            std::normal_distribution<float> nd(0, 0.1f);
            std::vector<float> in(480), l(480), r(480);
            const float* ins[1] = {in.data()};
            double ref = 0;
            for (int k = 0; k < 3000; k++) {   // 30 s at most
                for (auto& x : in) x = k < 20 ? nd(rng) : 0.0f;
                m->process(ins, l.data(), r.data(), 480);
                double e = 0;
                for (int i = 0; i < 480; i++) e += double(l[i]) * l[i] + double(r[i]) * r[i];
                if (k >= 20 && k < 30) ref = std::max(ref, e);
                if (k >= 30 && e < ref * 1e-6) return (k - 20) * 0.01;
            }
            return 30.0;
        };
        const double half = ring({{Feedback, 0.5f}}), full = ring({{Feedback, 1.0f}, {Decay, 1.0f}, {Program, 3.0f}}),
                     echo = ring({{Feedback, 1.0f}, {Mode, 1.0f}, {EchoMs, 255.0f}});
        std::printf("  60 dB down: feedback 50 %% %.2f s; full, Room 4 %.2f s; full, echo 255 ms %.2f s\n", half, full, echo);
        check(full > 2.5 && full < 4.5, "full FEEDBACK rings 3 to 4 s in a room (the project's fit to a real unit: 3.2-5.2 s)");
        check(half < 0.6 * full, "and half as much feedback much less");
        check(std::max(full, echo) < t.info.tail_seconds, "the longest ring is inside the plugin's tail (" +
                                                              std::to_string(int(t.info.tail_seconds)) + " s)");
    }

    std::printf("5. host checks\n");
    fails += kit_test::run_host_checks(t, roms, Program, 6.0f, 0.0);
    fails += kit_test::run_names_check(t, roms, 0.05);   // settings whose values are names are lists
    fails += kit_test::run_panel_adopt_check(t, roms, sst282plug::KeyProgram1 + 2, Program);
    fails += kit_test::run_panel_override_check(t, roms, sst282plug::KeyProgram1 + 2, Program, 9.0f);
    fails += kit_test::run_tail_check(t, roms, {{"full feedback, a room", {1, 0, 0, 0, 1, 1, 1, 1, 1.0f}},
                                                 {"full feedback, echo 255 ms", {1, 0, 0, 0, 1, 1, 1, 1, 1.0f, 1, 1, 0, 0, 255}},
                                                 {"full feedback, long program", {1, 0, 0, 0, 1, 1, 1, 1, 1.0f, 1, 0, 3, 1}}});
    fails += kit_test::run_session_start_check(t, roms, Program, 6.0f);

    std::printf("6. panel keys\n");
    {
        std::string err;
        auto m = t.boot(roms, "", &err);
        std::vector<float> v(t.info.params.size());
        for (size_t i = 0; i < v.size(); i++) v[i] = t.info.params[i].def;
        m->prepare(48000, 512);
        m->set_params(v);
        auto adopt = [&](int param) {
            auto s = m->panel();
            return s.adopt.size() > size_t(param) ? s.adopt[size_t(param)] : NAN;
        };
        auto press = [&](int key) {
            m->panel_key(key, true);
            m->panel_key(key, false);
        };
        using namespace sst282plug;
        press(KeyProgram1 + 2);
        check(adopt(Program) == 2.0f, "program key 3 on row 1: Room 3");
        press(KeyRow);
        check(adopt(Program) == 10.0f, "row key: Slap 1 (row 2, key 3)");
        press(KeyMixed);
        check(adopt(Mixed) == 0.0f, "MIXED/DRY key: dry");
        press(KeyMode);
        check(adopt(Mode) == 1.0f, "REVERB/ECHO key: echo");
        const float decay0 = t.info.params[Decay].def;
        press(KeyDecayA);
        check(adopt(Decay) == 1.0f - decay0, "the decay key switches the reverb program");
        v[Decay] = 1.0f - decay0;   // the host takes it
        m->set_params(v);
        press(KeyDecayA);
        check(adopt(Decay) == decay0, "and back");
        m->panel_input(kEchoPotInput, 180.0f);
        check(std::isnan(adopt(EchoMs)), "the echo pot alone does nothing (PUSH TO SET not held)");
        m->panel_key(KeyPushToSet, true);
        m->panel_input(kEchoPotInput, 200.0f);
        m->panel_key(KeyPushToSet, false);
        m->panel_input(kEchoPotInput, 30.0f);
        check(adopt(EchoMs) == 200.0f, "PUSH TO SET held: the echo time follows the pot, and keeps it when let go");
        auto s = m->panel();
        check(s.leds.size() == size_t(t.info.panel.leds), "the panel state has the layout's LED count");
    }

    std::printf("7. live changes while audio runs\n");
    {
        kit_test::Params p(t.info);
        kit::Host* h = nullptr;
        auto a = kit_test::render(t, roms, p, 48000, 1.0, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        p.v[HfCut].store(0.5f);
        p.v[Program].store(12.0f);
        p.v[Mode].store(1.0f);
        host->sync();
        auto r = host->readouts();
        check(r.param[Program].rfind("Echo", 0) == 0, "program Room 1 -> Echo shown at once (" + r.param[Program] + ")");
        std::vector<float> z(256, 0.0f), ol(256), orr(256);
        const float* zi[1] = {z.data()};
        kit_test::allocations = 0;
        kit_test::counting = true;
        for (int k = 0; k < 40; k++) host->process(zi, ol.data(), orr.data(), 256);
        kit_test::counting = false;
        check(kit_test::allocations == 0, "taking the new controls does not allocate");
    }

    std::printf("8. cost: 20 s of audio at 48 kHz in 512-sample blocks\n");
    {
        kit_test::Params p(t.info);
        auto t0 = std::chrono::steady_clock::now();
        kit_test::render(t, roms, p, 48000, 20.0, [](int) { return 512; });
        double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("  %.2f s of CPU on one thread: %.1fx real time\n", s, 20.0 / s);
    }

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
