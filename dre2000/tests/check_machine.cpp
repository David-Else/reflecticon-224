// check_machine ROM_DIR [REF_FILE]: the DRE-2000 machine, JUCE-free.
//   1. the firmware boots and loads the four microcode banks; the presets are the eight programs;
//   2. with REF_FILE (written by the reverb-80 project's tools/sony/dre_refgen.py): for each panel
//      state in it, the register file the firmware writes and the datapath's impulse response must
//      equal the Python model's, number for number;
//   3. delays heard where the firmware puts them (32 N + 1 frames for N ms; DELAY-1 and the reverbs'
//      PRE DLY), through the host, and the output's polarity (non-inverting overall);
//   4. a live delay change slews to the new time; the readouts follow; unused keys read "";
//   5. what is heard: the E.RFL and SUB REV levels and an echo's K change the sound;
//   6. the remote (the hardware panel): its power-up state against a photo of a lit remote, a
//      program key, a typed value, WRITE / READ of a memory, the memories kept by a session and
//      across a host's program change, each heard and adopted;
//   7. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks).
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/dre2000_machine.hpp"
#include "../core/dre2000.hpp"
#include "../plugin/dre2000_panel.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>

enum { Program, ReverbTime, ErflLevel, SubLevel, K1, K2, ErflDelay, PreDelay, SubDelay, T1, T2, RtLow, RtHigh };

namespace {

constexpr int kRate = 48000;

// A fresh host at 48 kHz with the given parameters; an impulse (0.5) at `at`, then `seconds` of audio.
// Returns both channels.
struct Run {
    std::vector<float> l, r;
    long latency = 0;
};
Run impulse(const kit::MachineType& t, const kit::RomSet& roms, kit_test::Params& p, double seconds, int at = 100) {
    auto host = std::make_unique<kit::Host>(t, p.ptrs());
    std::string err;
    auto m = t.boot(roms, "", &err);
    if (!m) {
        std::fprintf(stderr, "boot failed: %s\n", err.c_str());
        std::exit(1);
    }
    host->prepare(kRate, 512);
    host->install(std::move(m));
    Run o;
    o.latency = host->latency();
    const int total = int(seconds * kRate);
    std::vector<float> in(size_t(total), 0.0f);
    o.l.assign(size_t(total), 0.0f), o.r.assign(size_t(total), 0.0f);
    if (at >= 0) in[size_t(at)] = 0.5f;
    for (int i = 0; i < total; i += 512) {
        const int n = std::min(512, total - i);
        const float* ins[2] = {in.data() + i, in.data() + i};
        host->process(ins, o.l.data() + i, o.r.data() + i, n);
    }
    return o;
}
// index of the largest |x| in [from, to)
size_t peak_at(const std::vector<float>& x, size_t from, size_t to) {
    size_t k = from;
    for (size_t i = from; i < std::min(to, x.size()); i++)
        if (std::fabs(x[i]) > std::fabs(x[k])) k = i;
    return k;
}
size_t first_above(const std::vector<float>& x, float thr, size_t from = 0) {
    for (size_t i = from; i < x.size(); i++)
        if (std::fabs(x[i]) > thr) return i;
    return x.size();
}

// 2. the core against the Python model's numbers
int check_reference(const kit::RomSet& roms, const char* path) {
    using namespace dre2000;
    const uint8_t* chips[NumChips];
    for (int c = 0; c < NumChips; c++) chips[c] = roms.bytes(size_t(c)).data();
    Firmware booted;
    if (booted.boot(chips)) return 1;
    std::ifstream ref(path);
    if (!ref) {
        std::printf("  FAIL cannot read %s\n", path);
        return 1;
    }
    int fails = 0, cases = 0;
    std::string line;
    while (std::getline(ref, line)) {
        if (line.rfind("case", 0) != 0) continue;
        std::string lset, lregs, l0, l1;
        std::getline(ref, lset), std::getline(ref, lregs), std::getline(ref, l0), std::getline(ref, l1);
        // "set mode rt lev1 lev2 d1 d2 d3 lf hf" (-1 = left at power-up)
        int k[9];
        {
            std::istringstream s(lset.substr(4));
            for (int& x : k) s >> x;
        }
        Firmware fw = booted;
        fw.take_writes();
        fw.key(uint8_t(Firmware::KeyProgram + k[0]));
        auto step = [&](uint8_t fn, uint16_t addr, int want, bool wide) {
            const int cur = wide ? fw.ram16(addr) : fw.ram(addr);
            if (want < 0 || want == cur) return;
            fw.key(fn);
            const int from = want > cur ? want - 1 : want + 1;
            if (wide) fw.poke16(addr, uint16_t(from));
            else fw.poke(addr, uint8_t(from));
            fw.key(want > cur ? Firmware::KeyUp : Firmware::KeyDown);
        };
        if (k[7] >= 0 && k[7] != (fw.ram(Firmware::RamFilters) & 3)) fw.key(uint8_t(Firmware::KeyRtLow + k[7]));
        if (k[8] >= 0 && k[8] != ((fw.ram(Firmware::RamFilters) >> 2) & 3)) fw.key(uint8_t(Firmware::KeyRtHigh + k[8]));
        step(Firmware::KeyRt, Firmware::RamRt, k[1], false);
        step(Firmware::KeyLevel1, Firmware::RamLevel1, k[2], false);
        step(Firmware::KeyLevel2, Firmware::RamLevel2, k[3], false);
        step(Firmware::KeyDelay1, Firmware::RamDelay1, k[4], true);
        step(Firmware::KeyDelay2, Firmware::RamDelay2, k[5], true);
        step(Firmware::KeyDelay3, Firmware::RamDelay3, k[6], false);
        std::map<int, int> py;
        {
            std::istringstream s(lregs.substr(5));
            std::string tok;
            while (s >> tok) py[std::stoi(tok.substr(0, 2), nullptr, 16)] = std::stoi(tok.substr(3), nullptr, 16);
        }
        int regdiff = 0;
        for (auto& [r, v] : py) regdiff += fw.reg(r) != v;
        Dsp d;
        std::string err;
        if (!d.load(fw.bank(bank_of(k[0])), &err)) {
            std::printf("  FAIL bank %d: %s\n", bank_of(k[0]), err.c_str());
            return fails + 1;
        }
        for (int r = 0; r < 256; r++) d.rf[r] = fw.reg(r);
        d.clear();
        auto w = fw.take_writes();
        for (size_t i = 0; i + 1 < w.size(); i++) {   // the slews, through the microcode
            if (w[i + 1].reg != w[i].reg || w[i + 1].value != 1 || (w[i].value != 0 && w[i].value != 2)) continue;
            double a, b;
            d.rf[w[i].reg] = w[i].value, d.frame(0, a, b);
            d.rf[w[i].reg] = 1, d.frame(0, a, b);
            i++;
        }
        d.clear();
        std::vector<double> h[2];
        for (int c = 0; c < 2; c++) {
            std::istringstream s((c ? l1 : l0).substr(3));
            double x;
            while (s >> x) h[c].push_back(x);
        }
        double maxdiff = 0, peak = 0;
        for (size_t i = 0; i < h[0].size(); i++) {
            double a, b;
            d.frame(i == 0 ? 16384.0 : 0.0, a, b);
            maxdiff = std::max({maxdiff, std::fabs(a - h[0][i]), std::fabs(b - h[1][i])});
            peak = std::max({peak, std::fabs(h[0][i]), std::fabs(h[1][i])});
        }
        const bool ok = regdiff == 0 && maxdiff == 0 && peak > 0;
        std::printf("  %s %s: %d of %zu registers differ; impulse %zu frames (peak %.0f LSB), largest difference %g\n", ok ? "ok  " : "FAIL",
                    line.c_str(), regdiff, py.size(), h[0].size(), peak, maxdiff);
        fails += !ok;
        cases++;
    }
    if (!cases) {
        std::printf("  FAIL no cases in %s\n", path);
        fails++;
    }
    return fails;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s ROM_DIR [REF_FILE]\n", argv[0]);
        return 2;
    }
    const auto& t = dre2000plug::machine_type();
    auto roms = kit_test::load_roms(t, argv[1]);
    std::printf("EPROMs: %s\n", roms.describe(t.info.roms).c_str());
    if (!roms.complete()) return 2;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };
    auto param = [&](const char* id) {
        for (size_t i = 0; i < t.info.params.size(); i++)
            if (t.info.params[i].id == id) return int(i);
        std::fprintf(stderr, "no parameter %s\n", id);
        std::exit(2);
    };
    (void)param;

    std::printf("1. boot and presets\n");
    {
        std::string err;
        auto m = t.boot(roms, "", &err);
        check(m != nullptr, "boots" + (err.empty() ? std::string() : " (" + err + ")"));
        if (!m) return 1;
        auto ps = m->presets();
        std::string names;
        for (auto& p : ps) names += (names.empty() ? "" : ", ") + p.name;
        check(ps.size() == 8, "presets: " + names);
        check(ps.size() == 8 && ps[2].values[ReverbTime] == 30 && ps[2].values[ErflDelay] == 22 && ps[2].values[PreDelay] == 38 &&
                  ps[2].values[SubDelay] == 25,
              "C REVERB at power-up: RT 3.0 s, delays 22 / 38 / 25 ms (the firmware's own, as the 2026-12-08 notes found)");
    }

    std::printf("2. the core against the Python model\n");
    if (argc >= 3) fails += check_reference(roms, argv[2]);
    else std::printf("  skip: no REF_FILE (reverb-80 tools/sony/dre_refgen.py writes one)\n");

    std::printf("3. delays heard at the firmware's times\n");
    {
        // DELAY-1: one repeat, T1 = 100 ms -> 32 * 100 + 1 frames (reverb-80 notes 2026-12-08 0155)
        kit_test::Params p(t.info);
        p.v[Program].store(6);
        p.v[T1].store(100);
        auto a = impulse(t, roms, p, 0.5);
        const size_t k = peak_at(a.l, 0, a.l.size());
        p.v[T1].store(300);
        auto b = impulse(t, roms, p, 0.8);
        const size_t k2 = peak_at(b.l, 0, b.l.size());
        const double per_ms = double(k2 - k) / 200.0;   // host samples per ms of T1
        const double want = 32.0 * kRate / dre2000::kFs;
        char msg[200];
        std::snprintf(msg, sizeof msg, "DELAY-1: T1 100 -> 300 ms moves the repeat %.4f host samples per ms (32 frames at 31,468.75 Hz = %.4f)",
                      per_ms, want);
        check(std::fabs(per_ms - want) < 0.01, msg);
        // the unit's "ms" is 32 frames: 1.0169 ms at 31,468.75 Hz
        const double got_ms = (double(k) - 100 - double(a.latency)) * 1000.0 / kRate, want_ms = (32.0 * 100 + 1) * 1000.0 / dre2000::kFs;
        std::snprintf(msg, sizeof msg, "DELAY-1 at 100: the repeat %.3f ms after the input beyond the latency (32 x 100 + 1 frames = %.3f ms); L = R: %s",
                      got_ms, want_ms, std::fabs(a.l[k] - a.r[k]) < 1e-6f ? "yes" : "no");
        check(std::fabs(got_ms - want_ms) < 0.1 && std::fabs(a.l[k] - a.r[k]) < 1e-6f, msg);
        // v.02's microcode gives the delay x -1 and the unit's output is the negative of that (as
        // measured on a DRE-2000A): a positive impulse comes back positive
        std::snprintf(msg, sizeof msg, "DELAY-1: the repeat of a +0.5 impulse is %+.4f (non-inverting overall)", double(a.l[k]));
        check(a.l[k] > 0.0f, msg);
        // A REVERB: PRE DLY 10 -> 110 ms moves the reverb onset by 100 ms (E.RFL level 0, SUB REV 0)
        kit_test::Params q(t.info);
        q.v[ErflLevel].store(0);
        q.v[SubLevel].store(0);
        q.v[ErflDelay].store(0);
        q.v[PreDelay].store(10);
        auto c = impulse(t, roms, q, 0.5);
        q.v[PreDelay].store(110);
        auto d = impulse(t, roms, q, 0.5);
        const size_t o1 = first_above(c.l, 1e-3f), o2 = first_above(d.l, 1e-3f);
        std::snprintf(msg, sizeof msg, "A REVERB: PRE DLY 10 -> 110 moves the onset %.2f ms (3200 frames = %.2f ms)", double(o2 - o1) * 1000.0 / kRate,
                      3200.0 * 1000.0 / dre2000::kFs);
        check(std::fabs(double(o2 - o1) * 1000.0 / kRate - 3200.0 * 1000.0 / dre2000::kFs) < 0.1, msg);
    }

    std::printf("4. live changes\n");
    {
        // a running host: DELAY-1 at T1 50 ms, then T1 150 ms while it runs; the repeat must end up at
        // 150 ms after the slew (2 frames per sample of change at the commit slot: 3200 samples = 0.2 s)
        kit_test::Params p(t.info);
        p.v[Program].store(6);
        p.v[T1].store(50);
        auto host = std::make_unique<kit::Host>(t, p.ptrs());
        std::string err;
        host->prepare(kRate, 256);
        host->install(t.boot(roms, "", &err));
        std::vector<float> in(256, 0.0f), l(256), r(256);
        auto run = [&](double secs, std::vector<float>* keep, int impulse_at) {
            const int blocks = int(secs * kRate / 256);
            for (int b = 0; b < blocks; b++) {
                std::fill(in.begin(), in.end(), 0.0f);
                if (impulse_at >= 0 && b == 0) in[size_t(impulse_at)] = 0.5f;
                const float* ins[2] = {in.data(), in.data()};
                host->process(ins, l.data(), r.data(), 256);
                if (keep) keep->insert(keep->end(), l.begin(), l.end());
            }
        };
        run(0.3, nullptr, -1);
        p.v[T1].store(150);
        host->sync();
        run(1.0, nullptr, -1);   // the firmware types it, the DSP slews (0.2 s)
        std::vector<float> after;
        run(0.5, &after, 10);
        const size_t k = peak_at(after, 0, after.size());
        const double ms = (double(k) - 10 - double(host->latency())) * 1000.0 / kRate;
        char msg[160];
        std::snprintf(msg, sizeof msg, "DELAY-1: T1 50 -> 150 ms while running: the repeat now %.2f ms after the input (32 frames per ms: %.2f)", ms,
                      (32.0 * 150 + 1) * 1000.0 / dre2000::kFs);
        check(std::fabs(ms - (32.0 * 150 + 1) * 1000.0 / dre2000::kFs) < 0.5, msg);
        auto ro = host->readouts();
        check(ro.param.size() > T1 && ro.param[T1] == "150 ms", "readout T1: \"" + (ro.param.size() > T1 ? ro.param[T1] : std::string()) + "\"");
        check(ro.param.size() > ReverbTime && ro.param[ReverbTime].empty() && ro.param[K1].empty(), "DELAY-1 hides REVERB TIME and K1");
    }

    std::printf("5. what is heard: each level and feedback key changes the sound\n");
    {
        // energy (both channels) in [a, b) seconds of an impulse run
        auto energy = [](const Run& r, double a, double b) {
            double e = 0;
            for (size_t i = size_t(a * kRate); i < std::min(r.l.size(), size_t(b * kRate)); i++)
                e += double(r.l[i]) * r.l[i] + double(r.r[i]) * r.r[i];
            return e;
        };
        auto db = [](double a, double b) { return 10.0 * std::log10((a + 1e-30) / (b + 1e-30)); };
        char msg[200];
        kit_test::Params p(t.info);   // A REVERB at its power-up values (E.RFL level 0.5, SUB REV 0)
        const auto base = impulse(t, roms, p, 0.6);
        p.v[ErflLevel].store(0);
        const auto noer = impulse(t, roms, p, 0.6);
        double d = 0;
        for (size_t i = 0; i < base.l.size(); i++) d += std::pow(double(base.l[i]) - noer.l[i], 2) + std::pow(double(base.r[i]) - noer.r[i], 2);
        std::snprintf(msg, sizeof msg, "A REVERB: E.RFL level 0.5 -> 0: the difference is %.1f dB against the first 0.6 s", db(d, energy(base, 0, 0.6)));
        check(db(d, energy(base, 0, 0.6)) > -30.0, msg);
        kit_test::Params q(t.info);
        q.v[SubLevel].store(9);
        const auto sub = impulse(t, roms, q, 0.6);
        d = 0;
        for (size_t i = 0; i < base.l.size(); i++) d += std::pow(double(base.l[i]) - sub.l[i], 2) + std::pow(double(base.r[i]) - sub.r[i], 2);
        std::snprintf(msg, sizeof msg, "A REVERB: SUB REV level 0 -> 0.9: the difference is %.1f dB against the first 0.6 s", db(d, energy(base, 0, 0.6)));
        check(db(d, energy(base, 0, 0.6)) > -30.0, msg);
        // ECHO-1 at T1 150 ms: K1 0 leaves one repeat, K1 0.7 a train
        kit_test::Params e(t.info);
        e.v[Program].store(4);
        e.v[T1].store(150);
        e.v[K1].store(7);
        const auto train = impulse(t, roms, e, 1.5);
        e.v[K1].store(0);
        const auto one = impulse(t, roms, e, 1.5);
        std::snprintf(msg, sizeof msg, "ECHO-1: after the first repeat (0.4-1.5 s) K1 0.7 gives %.1f dB, K1 0 %.1f dB (against the first repeat)",
                      db(energy(train, 0.4, 1.5), energy(train, 0, 0.4)), db(energy(one, 0.4, 1.5), energy(one, 0, 0.4)));
        check(db(energy(one, 0.4, 1.5), energy(one, 0, 0.4)) < -60.0 && db(energy(train, 0.4, 1.5), energy(train, 0, 0.4)) > -20.0, msg);
    }

    std::printf("6. the remote (the hardware panel)\n");
    {
        using namespace dre2000plug;
        auto make = [&](kit_test::Params& p, const std::string& state) {
            auto h = std::make_unique<kit::Host>(t, p.ptrs());
            std::string err;
            h->prepare(kRate, 256);
            h->install(t.boot(roms, state, &err));
            kit_test::run_audio(*h, 0.2);
            return h;
        };
        // an impulse through a running host: the sample (after the latency) its loudest output comes at
        auto repeat_ms = [&](kit::Host& h) {
            std::vector<float> in(256, 0.0f), l(256), r(256), all;
            for (int b = 0; b < int(0.6 * kRate / 256); b++) {
                std::fill(in.begin(), in.end(), 0.0f);
                if (b == 0) in[10] = 0.5f;
                const float* ins[2] = {in.data(), in.data()};
                h.process(ins, l.data(), r.data(), 256);
                all.insert(all.end(), l.begin(), l.end());
            }
            return (double(peak_at(all, 0, all.size())) - 10 - double(h.latency())) * 1000.0 / kRate;
        };
        auto frames_ms = [](int n) { return (32.0 * n + 1) * 1000.0 / dre2000::kFs; };
        kit_test::Params p(t.info);
        auto h = make(p, "");
        auto ps = h->panel();
        // the photo of a lit remote at the power-up values: 3.0 / 0.5 / 45; lit: 100 Hz, 10k, x1.5,
        // x0.33, REVERB TIME, the E.RFL level and delay keys, A REVERB, BUZZER
        const std::vector<uint8_t> want_digits = {0xCF, 0x3F, 0xBF, 0x6D, 0x00, 0x66, 0x6D};
        std::vector<int> lit, want_lit = {LedLowCut + 2, LedHighCut + 2, LedRtLow + 2, LedRtHigh + 1, LedBlue, LedBlue + 1, LedBlue + 3,
                                          LedProgram, LedBuzzer};
        for (size_t i = 0; i < ps.leds.size(); i++)
            if (ps.leds[i]) lit.push_back(int(i));
        std::string ls;
        for (int i : lit) ls += std::to_string(i) + " ";
        check(ps.valid && ps.digits == want_digits && lit == want_lit, "power-up: displays 3.0 / 0.5 / 45 and the LEDs a photo of a lit remote shows (lit: " + ls + ")");
        // HEADROOM (the plugin's meter of the input): 30, 20, 10 dB below the ADC's full scale and full scale
        auto headroom = [&]() {
            const auto s = h->panel();
            std::string b;
            for (int k = 0; k < 4; k++) b += s.leds.size() > size_t(LedHeadroom + k) && s.leds[size_t(LedHeadroom + k)] ? '1' : '0';
            return b;
        };
        kit_test::run_sine(*h, 0.3, 0.178f);
        check(headroom() == "1100", "a sine at -15 dB: HEADROOM 30 and 20 lit [" + headroom() + "]");
        kit_test::run_sine(*h, 0.3, 0.56f);
        check(headroom() == "1110", "-5 dB: 30, 20, 10 [" + headroom() + "]");
        kit_test::run_sine(*h, 0.3, 1.2f);
        check(headroom() == "1111", "over full scale: all four [" + headroom() + "]");
        // ECHO-1 on its key
        kit_test::press(*h, {0x44});
        bool got = kit_test::adopt(*h, p);
        h->sync();
        kit_test::run_audio(*h, 0.3);
        char msg[240];
        double ms = repeat_ms(*h);
        std::snprintf(msg, sizeof msg, "ECHO-1 key: adopted program %g, K1 %g, T1 %g; the first repeat %.2f ms after the input (%.2f)",
                      double(p.v[Program].load()), double(p.v[K1].load()), double(p.v[T1].load()), ms, frames_ms(150));
        check(got && p.v[Program].load() == 4 && p.v[K1].load() == 7 && p.v[T1].load() == 150 && std::fabs(ms - frames_ms(150)) < 0.5, msg);
        // T1 typed: T1, 2 0 0, ENTER
        kit_test::press(*h, {0x33, 0x52, 0x50, 0x50, 0x3F});
        got = kit_test::adopt(*h, p);
        h->sync();
        kit_test::run_audio(*h, 1.0);   // the slew: 50 ms of change at two frames a sample
        ms = repeat_ms(*h);
        const auto ro = h->readouts();
        std::snprintf(msg, sizeof msg, "T1 typed (T1 2 0 0 ENTER): adopted T1 %g, readout \"%s\", the repeat %.2f ms (%.2f)", double(p.v[T1].load()),
                      ro.param[T1].c_str(), ms, frames_ms(200));
        check(got && p.v[T1].load() == 200 && ro.param[T1] == "200 ms" && std::fabs(ms - frames_ms(200)) < 0.5, msg);
        // a memory: A REVERB, REVERB TIME 5.0 typed, WRITE 3; B REVERB; READ 3
        kit_test::press(*h, {0x40, 0x30, 0x55, 0x5A, 0x50, 0x3F, 0x36, 0x53, 0x41});
        kit_test::adopt(*h, p);
        h->sync();
        const float rt_b = p.v[ReverbTime].load(), prog_b = p.v[Program].load();
        kit_test::press(*h, {0x37, 0x53});
        got = kit_test::adopt(*h, p);
        h->sync();
        kit_test::run_audio(*h, 0.3);
        std::snprintf(msg, sizeof msg, "WRITE 3 on A at RT 5.0, B (program %g, RT %g), READ 3: program %g, RT %g, readout \"%s\"", double(prog_b),
                      double(rt_b), double(p.v[Program].load()), double(p.v[ReverbTime].load()), h->readouts().param[ReverbTime].c_str());
        check(got && prog_b == 1 && p.v[Program].load() == 0 && p.v[ReverbTime].load() == 50 && h->readouts().param[ReverbTime] == "5.0 s", msg);
        // the memory survives a program the host chooses, and a session
        p.v[Program].store(2);
        h->sync();
        kit_test::run_audio(*h, 0.3);
        kit_test::press(*h, {0x37, 0x53});
        kit_test::adopt(*h, p);
        h->sync();
        std::snprintf(msg, sizeof msg, "the host chooses C, then READ 3: program %g, RT %g", double(p.v[Program].load()), double(p.v[ReverbTime].load()));
        check(p.v[Program].load() == 0 && p.v[ReverbTime].load() == 50, msg);
        const std::string st = h->machine_state();
        kit_test::Params q(t.info);
        auto g = make(q, st);
        kit_test::press(*g, {0x37, 0x53});
        kit_test::adopt(*g, q);
        g->sync();
        std::snprintf(msg, sizeof msg, "a session (state %zu bytes) opened afresh, READ 3: program %g, RT %g", st.size(), double(q.v[Program].load()),
                      double(q.v[ReverbTime].load()));
        check(st.size() == size_t(dre2000::Firmware::kBatteryEnd - dre2000::Firmware::kBattery) && q.v[Program].load() == 0 &&
                  q.v[ReverbTime].load() == 50,
              msg);
        // a key the host has not adopted yet is not undone by the host moving something else
        kit_test::press(*g, {0x30, 0x70});
        q.v[ErflLevel].store(8);
        g->sync();
        kit_test::run_audio(*g, 0.3);
        const auto ro2 = g->readouts();
        std::snprintf(msg, sizeof msg, "REVERB TIME UP on the remote, then the host moves E.RFL level to 0.8: RT \"%s\", E.RFL \"%s\"",
                      ro2.param[ReverbTime].c_str(), ro2.param[ErflLevel].c_str());
        check(ro2.param[ReverbTime] == "5.1 s" && ro2.param[ErflLevel] == "0.8", msg);
    }

    std::printf("7. the kit's checks\n");
    {
        kit_test::Spec spec;
        spec.change_param = ReverbTime, spec.change_to = 50;
        spec.settle_seconds = 0.3;
        // the longest settings: each reverb at 9.9 s with the low-frequency range x2.0 and the delays
        // longest; the echoes at T 999 / 499 ms with K 0.9
        std::vector<kit::Preset> dummy;
        for (int m = 0; m < 4; m++)
            spec.tail_settings.push_back({std::string("reverb ") + char('A' + m) + ", longest",
                                          {float(m), 99, 9, 9, 7, 5, 255, 255, 255, 150, 218, 3, 3}});
        spec.tail_settings.push_back({"ECHO-1, longest", {4, 30, 5, 0, 9, 5, 45, 67, 0, 999, 218, 2, 1}});
        spec.tail_settings.push_back({"ECHO-2, longest", {5, 30, 5, 0, 9, 9, 45, 67, 0, 999, 499, 2, 1}});
        spec.tail_settle = 0.5;
        spec.panel_key = kit_test::Spec::Key{{0x30, 0x70}, ReverbTime, 0.0};                  // REVERB TIME, UP
        spec.panel_override = kit_test::Spec::Override{{0x30, 0x70}, ReverbTime, 50.0f, 0.0};
        spec.skip["latency"] = "no setting passes the input straight through: even DELAY-1 at T1 0 holds it 1 frame "
                               "(32 N + 1); the kit's Mix adds the dry, delayed by the same latency";
        fails += kit_test::run_standard_checks(t, roms, spec);
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
