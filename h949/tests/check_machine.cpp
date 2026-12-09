// check_machine ROM_DIR [REF_FILE]: the H949 machine, JUCE-free.
//   1. the ten PROMs decode and the machine boots; the presets;
//   2. with REF_FILE (written by the H949 research project's emu/refgen.py): the core (h949::Unit: the
//      micro-program, the control logic and the analog path at 4 x fs) against the Python model, sample for
//      sample, in eight front-panel settings;
//   3. what is heard: DELAY's MAIN switches delay by what they add up to; pitch ratios of 2 and 0.5 move a
//      tone an octave; the PITCH RATIO display shows the ratio; LINE OUT passes the input untouched;
//   4. the front panel: its buttons ask for the settings, and the LEDs and the buttons drawn in follow;
//   5. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks).
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/h949_machine.hpp"
#include "../core/unit.hpp"
#include "../plugin/h949_panel.hpp"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <sstream>

enum {
    Function, Algorithm, Manual, ControlMode, CvIn,
    Main625, Main125, Main25, Main50, Main100, Main200,
    Dly625, Dly125, Dly25, Dly50, Dly100, Dly200,
    Repeat, FbMain, FbDly, EqLow, EqHigh, InputLevel, Line, Outputs, NumParams
};

namespace {

constexpr int kRate = 48000;
int fails = 0;

void check(bool ok, const std::string& what) {
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) fails++;
}

std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
    char b[400];
    va_list a;
    va_start(a, f);
    std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    return b;
}

// A fresh host at 48 kHz with `p`; `in` (mono) through it; both outputs.
struct Run {
    std::vector<float> l, r;
    long latency = 0;
    std::unique_ptr<kit::Host> host;
};
Run run(const kit::MachineType& t, const kit::RomSet& roms, kit_test::Params& p, const std::vector<float>& in) {
    Run o;
    o.host = std::make_unique<kit::Host>(t, p.ptrs());
    std::string err;
    auto m = t.boot(roms, "", &err);
    if (!m) {
        std::fprintf(stderr, "boot failed: %s\n", err.c_str());
        std::exit(1);
    }
    o.host->prepare(kRate, 512);
    o.host->install(std::move(m));
    o.latency = o.host->latency();
    const size_t total = in.size();
    o.l.assign(total, 0.0f), o.r.assign(total, 0.0f);
    for (size_t i = 0; i < total; i += 512) {
        const int n = int(std::min<size_t>(512, total - i));
        const float* ins[2] = {in.data() + i, in.data() + i};
        o.host->process(ins, o.l.data() + i, o.r.data() + i, n);
    }
    return o;
}

// power of x[a..b) at f Hz (Goertzel)
double tone_power(const std::vector<float>& x, size_t a, size_t b, double f) {
    const double w = 2 * M_PI * f / kRate, c = 2 * std::cos(w);
    double s1 = 0, s2 = 0;
    for (size_t i = a; i < b; i++) {
        const double s0 = x[i] + c * s1 - s2;
        s2 = s1, s1 = s0;
    }
    return (s1 * s1 + s2 * s2 - c * s1 * s2) / double(b - a) / double(b - a);
}

// ---- 2. the core against the Python model ----
int check_reference(const kit::RomSet& roms, const char* path) {
    std::ifstream f(path);
    if (!f) {
        check(false, std::string("cannot read ") + path);
        return 1;
    }
    const uint8_t* chips[h949::NumChips];
    for (int c = 0; c < h949::NumChips; c++) chips[c] = roms.bytes(size_t(c)).data();
    std::array<h949::Step, h949::kSteps> steps;
    std::string err;
    if (!h949::decode(chips, steps, &err)) {
        check(false, "decode: " + err);
        return 1;
    }
    h949::Calibration cal;
    h949::calibrate(cal);
    struct Case {
        std::string name;
        h949::Settings s;
        double ss_main = 0, ss_dly = 0, ratio = 0;
        long push = 0, drop = 0, pop = 0, underflow = 0;
        std::vector<double> main, dly;
    };
    std::vector<Case> cases;
    int n = 0, every = 0, first = 0, version = 0;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream in(line);
        std::string tag;
        in >> tag;
        if (tag == "h949-ref") in >> version >> n >> every >> first;
        else if (tag == "case") {
            Case c;
            in >> c.name >> c.s.function >> c.s.algorithm >> c.s.manual >> c.s.main_ms >> c.s.dly_ms >> c.s.main_fb >> c.s.dly_fb >> c.s.eq_low >>
                c.s.eq_high;
            if (int control; in >> control) c.s.control = control;   // CONTROL MODE; older files end before it
            cases.push_back(c);
        } else if (cases.empty()) continue;
        else if (tag == "ss") in >> cases.back().ss_main >> cases.back().ss_dly;
        else if (tag == "fifo") in >> cases.back().push >> cases.back().drop >> cases.back().pop >> cases.back().underflow;
        else if (tag == "ratio") in >> cases.back().ratio;
        else if (tag == "main" || tag == "dly")
            for (double v; in >> v;) (tag == "main" ? cases.back().main : cases.back().dly).push_back(v);
    }
    if (version != 1 || n <= 0 || every <= 0 || cases.empty()) {
        check(false, std::string(path) + " is not an h949-ref 1 file");
        return 1;
    }
    int bad = 0;
    const double fs = h949::kFs * h949::kOs;
    for (auto& c : cases) {
        h949::Unit u;
        u.reset(steps, h949::prepare_settings(c.s), cal);
        double ssm = 0, ssd = 0, worst = 0;
        size_t k = 0;
        for (int i = 0; i < n; i++) {
            const double x = 0.2 * std::sin(2 * h949::an::kPi * 440 * i / fs) + 0.12 * std::sin(2 * h949::an::kPi * 3150 * i / fs) +
                             (i == 1000 ? 0.5 : 0.0);
            double m, d;
            u.process(x, m, d);
            ssm += m * m, ssd += d * d;
            if (i >= first && (i - first) % every == 0 && k < c.main.size() && k < c.dly.size()) {
                worst = std::max({worst, std::fabs(m - c.main[k]), std::fabs(d - c.dly[k])});
                k++;
            }
        }
        const auto& cpu = u.cpu();
        // a pop exactly on a sample boundary may fall in the next period here (times kept per sample, not
        // absolute as in Python): the count may differ by one with the same output
        const bool ok = k == c.main.size() && worst < 1e-6 && std::fabs(ssm - c.ss_main) <= 1e-6 * c.ss_main &&
                        std::fabs(ssd - c.ss_dly) <= 1e-6 * c.ss_dly && long(cpu.pushes) == c.push && long(cpu.drops) == c.drop &&
                        std::labs(long(cpu.pops) - c.pop) <= 1 && long(cpu.underflows) == c.underflow &&
                        std::fabs(u.ratio() - c.ratio) < 1e-9;
        bad += !ok;
        check(ok, fmt("%-10s %zu samples within %.1e V of the Python model, sums of squares %.9g / %.9g (its %.9g / %.9g), "
                      "FIFO %llu / %llu / %llu / %llu (its %ld / %ld / %ld / %ld)",
                      c.name.c_str(), k, worst, ssm, ssd, c.ss_main, c.ss_dly, (unsigned long long)cpu.pushes, (unsigned long long)cpu.drops,
                      (unsigned long long)cpu.pops, (unsigned long long)cpu.underflows, c.push, c.drop, c.pop, c.underflow));
    }
    return bad;
}

// a deterministic noise burst: `len` samples of +-amp from `at` in `total`
std::vector<float> burst(size_t total, size_t at, size_t len, float amp) {
    std::vector<float> x(total, 0.0f);
    uint32_t s = 12345;
    for (size_t i = at; i < at + len && i < total; i++) {
        s = s * 1664525u + 1013904223u;
        x[i] = amp * (float(s >> 8) / float(1 << 24) * 2.0f - 1.0f);
    }
    return x;
}
// the lag (0..max) at which y best matches x, by cross-correlation
long best_lag(const std::vector<float>& x, const std::vector<float>& y, size_t at, size_t len, long max) {
    long best = 0;
    double bv = -1;
    for (long lag = 0; lag <= max; lag++) {
        double acc = 0;
        for (size_t i = at; i < at + len && i + size_t(lag) < y.size(); i++) acc += double(x[i]) * y[i + size_t(lag)];
        if (acc > bv) bv = acc, best = lag;
    }
    return best;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s ROM_DIR [REF_FILE]\n", argv[0]);
        return 2;
    }
    const auto& t = h949plug::machine_type();
    if (int(t.info.params.size()) != NumParams || t.info.params[Outputs].id != "outputs" || t.info.params[Line].id != "line") {
        std::fprintf(stderr, "the parameter table and this check's enum differ\n");
        return 2;
    }
    auto roms = kit_test::load_roms(t, argv[1]);
    std::printf("PROMs: %s\n", roms.describe(t.info.roms).c_str());
    if (!roms.complete()) return 2;

    std::printf("1. boot and presets\n");
    {
        std::string err;
        auto m = t.boot(roms, "", &err);
        check(m != nullptr, "boots" + (err.empty() ? std::string() : " (" + err + ")"));
        if (!m) return 1;
        auto ps = m->presets();
        std::string names;
        for (auto& p : ps) names += (names.empty() ? "" : ", ") + p.name;
        check(ps.size() == 18, fmt("%zu presets: %s", ps.size(), names.c_str()));
    }

    std::printf("2. the core against the Python model\n");
    if (argc >= 3) check_reference(roms, argv[2]);   // each case counted by check()
    else std::printf("  skip: no REF_FILE (the H949 research project's emu/refgen.py writes one)\n");

    std::printf("3. what is heard\n");
    {
        // DELAY: MAIN 100 then 100 + 200; the repeat moves by 200 switch-milliseconds
        const size_t total = size_t(0.7 * kRate), at = 2000, len = 2400;
        const auto x = burst(total, at, len, 0.3f);
        long lag[2];
        for (int k = 0; k < 2; k++) {
            kit_test::Params p(t.info);
            p.v[Function].store(h949::DELAY);
            p.v[Main100].store(1);
            if (k) p.v[Main200].store(1);
            auto o = run(t, roms, p, x);
            lag[k] = best_lag(x, o.l, at, len, long(0.5 * kRate)) - o.latency;
        }
        const double ms0 = lag[0] * 1000.0 / kRate, ms1 = lag[1] * 1000.0 / kRate;
        check(std::fabs(ms1 - ms0 - 200.0) < 1.0,
              fmt("DELAY: MAIN 100 heard %.2f ms after the input, 100 + 200 %.2f ms: the 200 switch adds %.2f ms (200 printed; "
                  "8192 samples at fs = %.2f ms)",
                  ms0, ms1, ms1 - ms0, 8192 * 1000.0 / h949::kFs));
        check(std::fabs(ms0 - 100.0) < 3.0, fmt("DELAY: MAIN 100 is %.2f ms (100 printed, within 3 ms)", ms0));
    }
    {
        // NORM, ALGORITHM 1: a 500 Hz tone at ratio 2 and 0.5 (ALGORITHM 2's splices near 2 put a sideband at
        // the input's pitch as loud as the shifted tone, in the Python model too: tried at 1.5 below)
        const size_t total = size_t(1.0 * kRate);
        std::vector<float> x(total);
        for (size_t i = 0; i < total; i++) x[i] = 0.3f * float(std::sin(2 * M_PI * 500.0 * double(i) / kRate));
        for (double ratio : {2.0, 0.5, 1.5}) {
            kit_test::Params p(t.info);
            p.v[Manual].store(float(10.0 * (ratio - 0.25) / 1.75));
            p.v[Algorithm].store(ratio == 1.5 ? 1 : 0);
            auto o = run(t, roms, p, x);
            const size_t a = total / 2, b = total;
            const double want = tone_power(o.l, a, b, 500.0 * ratio), orig = tone_power(o.l, a, b, 500.0);
            check(want > 10 * orig, fmt("NORM, ALGORITHM %d, ratio %.1f: a 500 Hz tone comes out at %.0f Hz (%.1f dB over 500 Hz)",
                                        ratio == 1.5 ? 2 : 1, ratio, 500.0 * ratio, 10 * std::log10(want / std::max(orig, 1e-30))));
            o.host->refresh_readouts();
            const auto r = o.host->readouts();
            const std::string want_disp = fmt("%.3f", ratio);
            check(r.param[Manual] == want_disp, "the PITCH RATIO display reads " + r.param[Manual] + " (" + want_disp + ")");
        }
    }
    {
        // LINE OUT: the input on both outputs, delayed by the latency only
        const size_t total = size_t(0.3 * kRate);
        std::vector<float> x(total);   // tones well inside the rate bridge's passband
        for (size_t i = 0; i < total; i++)
            x[i] = float(0.3 * std::sin(2 * M_PI * 300.0 * double(i) / kRate) + 0.2 * std::sin(2 * M_PI * 1100.0 * double(i) / kRate));
        kit_test::Params p(t.info);
        p.v[Line].store(0);
        auto o = run(t, roms, p, x);
        double err = 0, peak = 0;
        for (size_t i = 2000; i + size_t(o.latency) < total; i++) {
            err = std::max({err, std::fabs(double(o.l[i + size_t(o.latency)]) - x[i]), std::fabs(double(o.r[i + size_t(o.latency)]) - x[i])});
            peak = std::max(peak, std::fabs(double(x[i])));
        }
        // within what the latency's rounding to a whole sample allows (half a sample of the 1.1 kHz tone: 0.014)
        check(err < 0.05 * peak, fmt("LINE OUT: both outputs are the input %ld samples later, within %.4f of a %.2f peak", o.latency, err, peak));
    }
    {
        // the outputs' level: a 1 kHz tone at -20 dB passes NORM at unison near its own level
        const size_t total = size_t(1.0 * kRate);
        std::vector<float> x(total);
        for (size_t i = 0; i < total; i++) x[i] = 0.1f * float(std::sin(2 * M_PI * 1000.0 * double(i) / kRate));
        kit_test::Params p(t.info);
        auto o = run(t, roms, p, x);
        double si = 0, so = 0;
        for (size_t i = total / 2; i < total; i++) si += double(x[i]) * x[i], so += double(o.r[i]) * o.r[i];
        const double db = 10 * std::log10(so / si);
        check(std::fabs(db) < 1.5, fmt("unison at -20 dB: DELAY ONLY OUTPUT %+.2f dB from the input (within 1.5 dB)", db));
    }

    {
        // controls changed while it runs: every function to every other one in one run, each change at a different
        // point (segment lengths differ); MAIN and DELAY ONLY must keep sounding after each. A change between the
        // VCO and SSB read clocks resets the FIFO (RSTFIFO); with IC13b left set there READ stayed low and MAIN
        // went silent for good.
        std::vector<int> order;   // an Euler circuit of the 8 functions: each ordered pair once
        {
            std::vector<std::vector<int>> left(8);
            for (int a = 0; a < 8; a++)
                for (int b = 7; b >= 0; b--)
                    if (b != a) left[size_t(a)].push_back(b);
            std::vector<int> stack{0};
            while (!stack.empty()) {
                const int v = stack.back();
                if (left[size_t(v)].empty()) {
                    order.push_back(v);
                    stack.pop_back();
                } else {
                    stack.push_back(left[size_t(v)].back());
                    left[size_t(v)].pop_back();
                }
            }
            std::reverse(order.begin(), order.end());
        }
        static const char* const kFn[8] = {"NORM", "EXTEND", "uPC SHARP", "uPC FLAT", "DELAY", "RANDOM", "FLANGE", "REVERSE"};
        kit_test::Params p(t.info);
        kit::Host h(t, p.ptrs());
        std::string err;
        h.prepare(kRate, 512);
        h.install(t.boot(roms, "", &err));
        std::vector<float> in(512), l(512), r(512);
        long ph = 0;
        int quiet = 0;
        double worst_m = 1e9, worst_d = 1e9;
        std::string where_m;
        for (size_t k = 0; k < order.size(); k++) {
            p.v[Function].store(float(order[k]));
            h.sync();   // now, not at the worker's next poll: the same blocks every run
            const long len = 4800 + 131 * long(k % 13);
            double si = 0, sl = 0, sr = 0;
            for (long done = 0; done < len;) {
                const int n = int(std::min<long>(512, len - done));
                for (int i = 0; i < n; i++, ph++) {   // three tones, so FLANGE's notches cannot take a single one out
                    const double tt = double(ph) / kRate;
                    in[size_t(i)] = float(0.15 * (std::sin(2 * M_PI * 220.0 * tt) + std::sin(2 * M_PI * 650.0 * tt) + std::sin(2 * M_PI * 1730.0 * tt)));
                }
                const float* ins[2] = {in.data(), in.data()};
                h.process(ins, l.data(), r.data(), n);
                if (done >= len / 2)
                    for (int i = 0; i < n; i++)
                        si += double(in[size_t(i)]) * in[size_t(i)], sl += double(l[size_t(i)]) * l[size_t(i)], sr += double(r[size_t(i)]) * r[size_t(i)];
                done += n;
            }
            const double dm = 10 * std::log10(sl / si + 1e-30), dd = 10 * std::log10(sr / si + 1e-30);
            if (k == 0) continue;
            if (dm < -30 || dd < -30) quiet++;
            if (dm < worst_m) worst_m = dm, where_m = std::string(kFn[order[k - 1]]) + " -> " + kFn[order[k]];
            worst_d = std::min(worst_d, dd);
        }
        check(quiet == 0 && order.size() == 57,
              fmt("function changed while running, every one to every other (%zu changes): %d left an output under -30 dB; "
                  "quietest MAIN %+.1f dB (after %s), quietest DELAY ONLY %+.1f dB",
                  order.size() - 1, quiet, worst_m, where_m.c_str(), worst_d));
    }

    std::printf("4. the front panel\n");
    {
        kit_test::Params p(t.info);
        kit::Host* hp = nullptr;
        std::vector<float> silence(size_t(0.2 * kRate), 0.0f);
        auto o = run(t, roms, p, silence);
        auto& h = *o.host;
        auto state = [&] {
            h.refresh_panel();
            return h.panel();
        };
        auto has = [](const std::vector<int>& v, int k) { return std::find(v.begin(), v.end(), k) != v.end(); };
        auto s = state();
        check(s.valid && s.digits.size() == 4 && s.digits[0] == (0x06 | 0x80) && s.digits[1] == 0x3F,
              "power-up: PITCH RATIO shows 1.000 (MANUAL at unison)");
        check(s.leds[h949plug::led_fn_red(0)] == 255 && s.leds[h949plug::LedControl1] == 255 && has(s.locked, h949plug::KeyFunctionSelect) &&
                  has(s.locked, h949plug::KeyFunction1) && has(s.locked, h949plug::KeyControl1) && has(s.locked, h949plug::KeyLine) &&
                  !has(s.locked, h949plug::KeyAlgorithm),
              "NORM's red LED and MANUAL's LED lit; FUNCTION SELECT, NORM, MANUAL and LINE in; ALGORITHM out (2)");
        // FUNCTION SELECT out: the same switch now means its green label (NORM -> DELAY)
        kit_test::press(h, {h949plug::KeyFunctionSelect});
        kit_test::adopt(h, p);
        kit_test::run_audio(h, 0.1);
        check(std::lround(p.v[Function].load()) == h949::DELAY, "FUNCTION SELECT out: NORM becomes DELAY (the first switch's green label)");
        kit_test::press(h, {h949plug::KeyFunction1 + 2});
        kit_test::adopt(h, p);
        kit_test::run_audio(h, 0.1);
        s = state();
        check(std::lround(p.v[Function].load()) == h949::FLANGE && s.leds[h949plug::led_fn_green(2)] == 255 &&
                  s.leds[h949plug::led_fn_red(0)] == 0 && !has(s.locked, h949plug::KeyFunctionSelect) && has(s.locked, h949plug::KeyFunction1 + 2),
              "the third switch: FLANGE, its green LED lit, FUNCTION SELECT drawn out");
        kit_test::press(h, {h949plug::KeyMain1 + 5});
        kit_test::press(h, {h949plug::KeyDelayOnly1 + 3});
        kit_test::adopt(h, p);
        kit_test::run_audio(h, 0.1);
        s = state();
        check(p.v[Main200].load() > 0.5f && p.v[Dly50].load() > 0.5f && has(s.locked, h949plug::KeyMain1 + 5) &&
                  has(s.locked, h949plug::KeyDelayOnly1 + 3),
              "MAIN 200 and DELAY ONLY 50 push on, and are drawn in");
        kit_test::press(h, {h949plug::KeyMain1 + 5});
        kit_test::adopt(h, p);
        kit_test::run_audio(h, 0.1);
        check(p.v[Main200].load() < 0.5f, "MAIN 200 pushed again is off (push-on / push-off)");
        kit_test::press(h, {h949plug::KeyRepeat});
        kit_test::adopt(h, p);
        kit_test::run_audio(h, 0.1);
        s = state();
        check(p.v[Repeat].load() > 0.5f && s.leds[h949plug::LedPresent] == 255 && s.leds[h949plug::LedLimit] == 255,
              "REPEAT on: in silence the LEVEL LEDs read reversed (all lit)");
        (void)hp;
    }

    std::printf("5. the kit's checks\n");
    {
        kit_test::Spec spec;
        spec.change_param = Manual, spec.change_to = 7.0f;   // ratio 1.475
        spec.settle_seconds = 0.2;
        std::vector<float> longest(NumParams);
        for (int i = 0; i < NumParams; i++) longest[size_t(i)] = t.info.params[size_t(i)].def;
        auto dly_all = longest;
        dly_all[Function] = h949::DELAY;
        for (int k = 0; k < 6; k++) dly_all[size_t(Main625 + k)] = 1;
        dly_all[FbMain] = 10, dly_all[EqLow] = -5, dly_all[EqHigh] = -5;   // the alignment's feedback test, all six switches
        spec.tail_settings.push_back({"DELAY 393.75 ms, MAIN feedback full, EQ full cut", dly_all});
        auto dly_only = longest;
        for (int k = 0; k < 6; k++) dly_only[size_t(Dly625 + k)] = 1;
        dly_only[FbDly] = 7;
        spec.tail_settings.push_back({"DELAY ONLY 393.75 ms, its feedback at 7", dly_only});
        spec.tail_settle = 0.3;
        spec.panel_key = kit_test::Spec::Key{{h949plug::KeyFunction1 + 1}, Function, 0.0};   // EXTEND
        spec.panel_override = kit_test::Spec::Override{{h949plug::KeyFunction1 + 1}, Function, float(h949::REVERSE), 0.0};
        auto dry = longest;
        dry[Line] = 0;
        spec.dry = dry;
        spec.skip["soft"] = "no soft parameters: every control is the panel's own";
        fails += kit_test::run_standard_checks(t, roms, spec);
    }
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
