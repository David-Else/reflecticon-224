// Checks every machine on the kit must pass, JUCE-free, through kit::Host as a plugin drives it.
// A machine's check tool runs them all with one call, run_standard_checks(type, roms, spec): the
// Spec gives what only the machine knows (a parameter to change, its longest settings, a panel key,
// a dry setting), and a check the machine cannot take is skipped by name with a reason, which is
// printed. Nothing is left out silently, so a check added here reaches every machine.
//   1. block-size invariance: random block sizes 1..1500, and zero-length blocks, give exactly the
//      output of 512-blocks;
//   2. no allocation on the audio thread (the test's operator new hook counts during process()),
//      also just after a live parameter change;
//   3. a parameter change reaches the machine (the readouts change, the output changes);
//   4. NaN and infinite input samples count as silence;
//   5. two instances at once give identical output (no shared state);
//   6. the reported tail covers the ring (run_tail_check);
//   7. a session's first second is the machine on its settings (run_session_start_check);
//   8. the latency the host is told is where a dry impulse comes out;
//   9. the hardware panel: layout against state, a key that sets a parameter reaches the machine,
//      and the host's own value wins over a key's;
//  10. what it costs (printed, not judged).
// Also helpers for a machine's own checks: ROM loading from a folder, rendering, panel keys.
// The including test must define KIT_COUNT_ALLOCATIONS once (it installs the operator new hook).
#pragma once
#include "../core/host.hpp"
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>

namespace kit_test {
inline thread_local bool counting = false;   // per thread: the host's worker may allocate
inline std::atomic<long> allocations{0};
}  // namespace kit_test

// ThreadSanitizer's runtime on Linux is linked in statically and defines every form of new and delete
// itself, so ours would be second definitions. There the hook is left out and the allocation checks count
// nothing; the plain and AddressSanitizer builds keep them (TSan is there for the races).
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define KIT_TSAN_BUILD 1
#endif
#endif
#if defined(__SANITIZE_THREAD__)
#define KIT_TSAN_BUILD 1
#endif

#if defined(KIT_COUNT_ALLOCATIONS) && !(defined(KIT_TSAN_BUILD) && defined(__linux__))
// Every form of new and delete but the over-aligned ones, so each allocation is counted and each new meets
// its own delete. A sanitizer's runtime has its own of every form, and one of its news freed by one of our
// deletes is reported as a mismatch (libstdc++'s stable_sort takes its buffer from new(nothrow)).
namespace kit_test {
inline void* counted_malloc(size_t n) noexcept {
    if (counting) allocations++;
    return std::malloc(n ? n : 1);
}
}  // namespace kit_test
void* operator new(size_t n) {
    if (void* p = kit_test::counted_malloc(n)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n) {
    if (void* p = kit_test::counted_malloc(n)) return p;
    throw std::bad_alloc();
}
void* operator new(size_t n, const std::nothrow_t&) noexcept { return kit_test::counted_malloc(n); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return kit_test::counted_malloc(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
#endif

namespace kit_test {

struct Params {
    std::vector<std::atomic<float>> v;
    explicit Params(const kit::Info& info) : v(info.params.size()) {
        for (size_t i = 0; i < v.size(); i++) v[i].store(info.params[i].def);
    }
    std::vector<const std::atomic<float>*> ptrs() const {
        std::vector<const std::atomic<float>*> p;
        for (auto& a : v) p.push_back(&a);
        return p;
    }
};

// Every regular file in `dir` whose size fits one of the machine's ROM slots.
inline std::vector<kit::RomFile> read_rom_files(const kit::MachineType& t, const std::string& dir) {
    std::vector<kit::RomFile> files;
    for (auto& e : std::filesystem::directory_iterator(dir)) {
        if (!e.is_regular_file() || !kit::any_size_fits(t.info.roms, size_t(e.file_size()))) continue;
        std::ifstream f(e.path(), std::ios::binary);
        files.push_back({e.path().filename().string(), e.path().string(),
                         std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {})});
    }
    return files;
}
// The ROM set a check tool runs on, from a folder (as the plugin recognises a ROM folder).
inline kit::RomSet load_roms(const kit::MachineType& t, const std::string& dir) {
    return kit::recognise(t.info.roms, read_rom_files(t, dir));
}

// Render `seconds` of noise through a fresh host at `rate`, in blocks from `block_of(k)`.
template <class BlockOf>
std::vector<float> render(const kit::MachineType& t, const kit::RomSet& roms, Params& p, int rate, double seconds,
                          BlockOf block_of, kit::Host** keep = nullptr, int max_block = 1500) {
    auto host = std::make_unique<kit::Host>(t, p.ptrs());
    std::string err;
    auto m = t.boot(roms, "", &err);
    if (!m) {
        std::fprintf(stderr, "boot failed: %s\n", err.c_str());
        std::exit(1);
    }
    host->prepare(rate, max_block);
    host->install(std::move(m));
    int total = int(seconds * rate), nin = t.info.inputs;
    std::vector<float> in[2], out(2 * size_t(total));
    std::mt19937 rng(1);
    std::normal_distribution<float> nd(0, 0.05f);
    for (int c = 0; c < nin; c++) {
        in[c].resize(size_t(total));
        for (auto& x : in[c]) x = nd(rng);
    }
    int at = 0, k = 0;
    while (at < total) {
        int n = std::min(total - at, block_of(k++));
        const float* ins[2] = {in[0].data() + at, nin > 1 ? in[1].data() + at : nullptr};
        counting = true;
        host->process(ins, out.data() + at, out.data() + total + at, n);
        counting = false;
        at += n;
    }
    if (keep) *keep = host.release();
    return out;
}

// 0 = all passed. settle_seconds: audio to run after the change before reading the readouts (a
// machine set by typing keys takes them in audio time).
inline int run_host_checks(const kit::MachineType& t, const kit::RomSet& roms, int change_param, float change_to,
                           double settle_seconds = 0) {
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok) fails++;
    };
    for (int rate : {44100, 48000, 96000}) {
        std::printf("%d Hz\n", rate);
        Params pa(t.info), pb(t.info);
        allocations = 0;
        auto a = render(t, roms, pa, rate, 2.0, [](int) { return 512; });
        std::mt19937 bs(7);
        auto b = render(t, roms, pb, rate, 2.0, [&](int) { return int(bs() % 1500) + 1; });
        check(a == b, "random block sizes = 512-sample blocks, bit for bit");
        check(allocations == 0, "no allocation in process()");
        if (rate == 48000) {
            Params pc(t.info);   // a host may call with no samples at all (some do between transport moves)
            auto c = render(t, roms, pc, rate, 2.0, [](int k) { return k % 3 == 1 ? 0 : 512; });
            check(a == c, "zero-length blocks between them change nothing");
        }
        double e = 0;
        for (float x : a) e += double(x) * x;
        check(e > 1e-6, "output is not silent");
    }
    {
        Params p(t.info);
        kit::Host* h = nullptr;
        auto a = render(t, roms, p, 48000, 0.5, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        auto r0 = host->readouts();
        p.v[size_t(change_param)].store(change_to);
        host->sync();
        {
            // the audio thread takes the change (new coefficients, a new machine): without allocating
            std::vector<float> z(256, 0.0f), ol(256), orr(256);
            const float* zi[2] = {z.data(), z.data()};
            allocations = 0;
            counting = true;
            for (int k = 0; k < 20; k++) host->process(zi, ol.data(), orr.data(), 256);
            counting = false;
            check(allocations == 0, "taking a live parameter change does not allocate");
        }
        if (settle_seconds > 0) {
            std::vector<float> z(256, 0.0f), ol(256), orr(256);
            const float* zi[2] = {z.data(), z.data()};
            for (int k = 0; k < int(settle_seconds * 48000 / 256); k++) host->process(zi, ol.data(), orr.data(), 256);
            host->refresh_readouts();
        }
        auto r1 = host->readouts();
        check(r0.param != r1.param || r0.panel != r1.panel, "a parameter change changes the readouts");
        std::printf("    before: %s\n    after:  %s\n", r0.panel.c_str(), r1.panel.c_str());
        Params q(t.info);
        q.v[size_t(change_param)].store(change_to);
        auto b = render(t, roms, q, 48000, 0.5, [](int) { return 256; });
        check(a != b, "and the output");
    }
    {
        // An input sample that is not a number (a host or an upstream plugin gone wrong) counts as
        // silence: the output is what zeros in its place give, and the machine is not left stuck.
        auto run = [&](bool bad) {
            Params p(t.info);
            auto host = std::make_unique<kit::Host>(t, p.ptrs());
            std::string err;
            host->prepare(48000, 256);
            host->install(t.boot(roms, "", &err));
            const int total = 48000, nin = t.info.inputs;
            std::vector<float> in[2], out(2 * size_t(total));
            std::mt19937 rng(3);
            std::normal_distribution<float> nd(0, 0.05f);
            for (int c = 0; c < 2; c++) {
                in[c].resize(size_t(total));
                for (auto& x : in[c]) x = nd(rng);
            }
            for (int c = 0; c < nin; c++) {
                in[c][5000] = bad ? std::numeric_limits<float>::quiet_NaN() : 0.0f;
                in[c][9000] = bad ? std::numeric_limits<float>::infinity() : 0.0f;
                in[c][9001] = bad ? -std::numeric_limits<float>::infinity() : 0.0f;
            }
            for (int at = 0; at < total; at += 256) {
                const float* ins[2] = {in[0].data() + at, nin > 1 ? in[1].data() + at : nullptr};
                host->process(ins, out.data() + at, out.data() + total + at, std::min(256, total - at));
            }
            return out;
        };
        const auto good = run(false), bad = run(true);
        bool finite = true;
        for (float x : bad) finite = finite && std::isfinite(x);
        check(finite, "NaN and infinite input samples: the output stays finite");
        check(good == bad, "and is what silence in their place gives, bit for bit");
    }
    {
        Params p1(t.info), p2(t.info);
        kit::Host *h1 = nullptr, *h2 = nullptr;
        auto a = render(t, roms, p1, 48000, 0.5, [](int) { return 300; }, &h1);
        auto b = render(t, roms, p2, 48000, 0.5, [](int) { return 300; }, &h2);
        delete h1;
        delete h2;
        check(a == b, "two instances alive at once: identical output");
    }
    return fails;
}

// ---- the tail ----
// Named settings for run_tail_check beside the factory presets (a machine's longest, say).
struct Setting {
    std::string name;
    std::vector<float> values;   // plain values for the first values.size() params
    std::string state = "";      // the machine state to boot with (Machine::state), for settings the parameters do not carry at boot
};
// The tail the plugin reports to the host (Machine::tail_seconds, else Info::tail_seconds) covers
// the ring: on the defaults, every factory preset and `extra`, one second of noise then silence,
// and once the tail has passed the output stays 60 dB under its loudest block (or at the
// machine's own idle noise or standing residue, where that is louder). A bounce or a
// host that stops processing after the tail then cuts nothing audible. `settle`: silence run
// first, for a machine that takes its settings in audio time. An endless tail (a freeze) is not run.
inline int run_tail_check(const kit::MachineType& t, const kit::RomSet& roms, std::vector<Setting> extra = {},
                          double settle = 3.0, int preset_every = 1) {
    int fails = 0;
    std::vector<Setting> cases;
    cases.push_back({"the defaults", {}});
    {
        Params p(t.info);
        kit::Host h(t, p.ptrs());
        std::string err;
        h.prepare(48000, 512);
        h.install(t.boot(roms, "", &err));
        const auto presets = h.presets();
        for (size_t i = 0; i < presets.size(); i += size_t(std::max(1, preset_every)))
            cases.push_back({presets[i].name, presets[i].values});
        if (preset_every > 1)
            std::printf("       every %d of the %zu factory presets\n", preset_every, presets.size());
    }
    for (auto& e : extra) cases.push_back(e);
    double worst = -1e9;
    std::string worst_name;
    int run = 0;
    for (auto& c : cases) {
        Params p(t.info);
        for (size_t i = 0; i < c.values.size() && i < p.v.size(); i++) p.v[i].store(c.values[i]);
        kit::Host h(t, p.ptrs());
        std::string err;
        h.prepare(48000, 512);
        h.install(t.boot(roms, c.state, &err));
        const int n = 512, nin = t.info.inputs;
        const size_t len = size_t(n);
        std::vector<float> in(len, 0.0f), ol(len), orr(len);
        const float* ins[2] = {in.data(), nin > 1 ? in.data() : nullptr};
        float idle = 0;   // the machine's own noise with nothing ever put in: no tail covers that
        auto rms = [&] {
            double el = 0, er = 0;
            for (int i = 0; i < n; i++) el += double(ol[size_t(i)]) * ol[size_t(i)], er += double(orr[size_t(i)]) * orr[size_t(i)];
            return float(std::sqrt(std::max(el, er) / n));
        };
        const int settle_blocks = int(settle * 48000 / n);
        for (int k = 0; k < settle_blocks; k++) {
            h.process(ins, ol.data(), orr.data(), n);
            if (k >= settle_blocks / 2) idle = std::max(idle, rms());
        }
        h.sync();
        double tail = h.tail() >= 0 ? h.tail() : t.info.tail_seconds;
        if (const char* m = std::getenv("KIT_TAIL_MEASURE")) tail = std::atof(m);   // run this long instead, to measure a ring
        if (!std::isfinite(tail) || tail > 120) {
            std::printf("  --   %-28s tail %g s: endless, not run\n", c.name.c_str(), tail);
            continue;
        }
        std::mt19937 rng(5);
        std::normal_distribution<float> nd(0, 0.1f);
        const int burst = 48000 / n, total = burst + int((tail + 2.0) * 48000 / n) + 1;
        const long lat = h.latency();
        std::vector<float> level;   // per block, the louder channel's RMS
        for (int k = 0; k < total; k++) {
            for (auto& x : in) x = k < burst ? nd(rng) : 0.0f;
            h.process(ins, ol.data(), orr.data(), n);
            level.push_back(rms());
        }
        const float ref = *std::max_element(level.begin(), level.end());
        if (ref <= idle * 2) {
            std::printf("  --   %-28s gives no more than its idle noise: not judged\n", c.name.c_str());
            continue;
        }
        // What is left standing, neither rising nor falling over the last two seconds and 40 dB or
        // more down, is not ring: fixed-point loops settle into a few steps of noise that never
        // dies away (the unit's own; -85 dBFS on the RMX16 and DN780), and no tail covers that.
        const size_t sec = size_t(48000 / n);
        const float rest_a = *std::max_element(level.end() - long(2 * sec), level.end() - long(sec));
        const float rest_b = *std::max_element(level.end() - long(sec), level.end());
        const bool standing = rest_b < ref * 1e-2f && rest_a < rest_b * 1.12f && rest_b < rest_a * 1.12f;
        const float floor = std::max({ref * 1e-3f, idle * 2, standing ? rest_b * 1.5f : 0.0f});
        int last = -1;
        for (int k = burst; k < total; k++)
            if (level[size_t(k)] > floor) last = k;
        // the ring, from the end of the burst as the host hears it (the latency is the host's to add)
        const double ring = last < 0 ? 0.0 : (double(last + 1 - burst) * n - double(lat)) / 48000.0;
        const bool ok = ring <= tail;
        if (std::getenv("KIT_TAIL_VERBOSE"))
            std::printf("       %-28s tail %.2f s, ring %.2f s; under the burst: idle %.0f dB, left standing %.0f dB\n",
                        c.name.c_str(), tail, ring, idle > 0 ? 20 * std::log10(ref / idle) : 999.0,
                        standing && rest_b > 0 ? 20 * std::log10(ref / rest_b) : 999.0);
        if (!ok || ring - tail > worst) worst = ring - tail, worst_name = c.name;
        if (!ok)
            std::printf("  FAIL %-28s rings %.2f s past its %.2f s tail%s\n", c.name.c_str(), ring - tail, tail,
                        ring >= tail + 1.9 ? " (and further: the run ends there)" : "");
        fails += !ok;
        run++;
    }
    std::printf("  %s the reported tail covers the ring on %d settings (closest: %s, %.2f s to spare)\n", fails ? "FAIL" : "ok  ",
                run, worst_name.c_str(), -worst);
    return fails;
}

// ---- the start of a session ----
// A session opens with its settings already in place: the parameters hold their saved values
// before the machine is installed, and audio starts at once. What the first second sounds like
// must be the machine on those settings, not a mute or the defaults while they arrive. The same
// noise goes through a machine just installed and through one given `settled` seconds of silence
// first; the first 0.4 s of output (after the latency) must be within 6 dB of each other, and
// the readouts must not change after the first block.
inline int run_session_start_check(const kit::MachineType& t, const kit::RomSet& roms, int param, float value,
                                   double settled = 5.0) {
    struct Out {
        double early = 0, late = 0, readouts_at = 0;
    };
    auto run = [&](double wait) {
        Params p(t.info);
        p.v[size_t(param)].store(value);
        kit::Host h(t, p.ptrs());
        std::string err;
        h.prepare(48000, 256);
        h.install(t.boot(roms, "", &err));
        const int n = 256, nin = t.info.inputs;
        const size_t len = size_t(n);
        std::vector<float> in(len, 0.0f), ol(len), orr(len);
        const float* ins[2] = {in.data(), nin > 1 ? in.data() : nullptr};
        for (int k = 0; k < int(wait * 48000 / n); k++) h.process(ins, ol.data(), orr.data(), n);
        std::mt19937 rng(9);
        std::normal_distribution<float> nd(0, 0.1f);
        const long lat = h.latency();
        const int total = int(3.0 * 48000 / n);
        std::vector<std::vector<std::string>> seen;
        Out o;
        for (int k = 0; k < total; k++) {
            if (k % 8 == 0) {
                h.refresh_readouts();
                auto r = h.readouts();
                r.param.push_back(r.panel);
                r.param.push_back(r.status);
                seen.push_back(r.param);
            }
            for (auto& x : in) x = nd(rng);
            h.process(ins, ol.data(), orr.data(), n);
            for (int i = 0; i < n; i++) {
                const double at = (double(k) * n + i - double(lat)) / 48000.0;
                const double e = double(ol[size_t(i)]) * ol[size_t(i)] + double(orr[size_t(i)]) * orr[size_t(i)];
                if (at >= 0 && at < 0.4) o.early += e;
                if (at >= 2.5 && at < 2.9) o.late += e;
            }
        }
        size_t first = seen.size() - 1;
        while (first > 0 && seen[first - 1] == seen.back()) first--;
        o.readouts_at = double(first) * 8 * n / 48000.0;
        return o;
    };
    const Out cold = run(0), warm = run(settled);
    const double db = 10 * std::log10((cold.early + 1e-12) / (warm.early + 1e-12));
    const double db_late = 10 * std::log10((cold.late + 1e-12) / (warm.late + 1e-12));
    int fails = 0;
    const bool heard = warm.early > 1e-6 * (warm.late + 1e-12);   // else these settings give nothing that early
    const bool ok_level = !heard || std::fabs(db) < 6;
    std::printf("  %s a session's first 0.4 s on %s = %g is %+.1f dB against the settled machine (%+.1f dB at 2.5 s)%s\n",
                ok_level ? "ok  " : "FAIL", t.info.params[size_t(param)].id.c_str(), double(value), db, db_late,
                heard ? "" : " (nothing is heard that early on these settings)");
    fails += !ok_level;
    const bool ok_read = cold.readouts_at == 0;
    std::printf("  %s and its readouts are final from the first block%s\n", ok_read ? "ok  " : "FAIL",
                ok_read ? "" : (" (they change until " + std::to_string(cold.readouts_at) + " s)").c_str());
    fails += !ok_read;
    return fails;
}

// ---- hardware panel ----
// `seconds` of silence through the host (256-sample blocks), then fresh readouts and panel.
inline void run_audio(kit::Host& h, double seconds) {
    std::vector<float> z(256, 0.0f), ol(256), orr(256);
    const float* zi[2] = {z.data(), z.data()};
    for (int k = 0; k < int(seconds * 48000 / 256) + 1; k++) h.process(zi, ol.data(), orr.data(), 256);
    h.refresh_readouts();
    h.refresh_panel();
}
// `seconds` of a sine (`amp` x full scale, both inputs) through a host prepared at 48 kHz (256-sample blocks),
// then fresh readouts and panel: for checking a panel's level meter. The phase carries on from the last call: a
// jump would ring in a machine's rate bridge and read as a louder peak.
inline void run_sine(kit::Host& h, double seconds, float amp, double hz = 1000.0) {
    std::vector<float> x(256), ol(256), orr(256);
    const float* xi[2] = {x.data(), x.data()};
    static double phase = 0.0;
    for (int k = 0; k < int(seconds * 48000 / 256) + 1; k++) {
        for (auto& v : x) {
            v = amp * float(std::sin(2.0 * 3.14159265358979323846 * phase));
            phase = std::fmod(phase + hz / 48000.0, 1.0);
        }
        h.process(xi, ol.data(), orr.data(), 256);
    }
    h.refresh_readouts();
    h.refresh_panel();
}
// Press panel keys one after another: each down `hold` seconds, then `gap` seconds of audio.
inline void press(kit::Host& h, const std::vector<int>& ids, double hold = 0.15, double gap = 0.25) {
    for (int id : ids) {
        h.panel_key(id, true);
        h.refresh_panel();
        run_audio(h, hold);
        h.panel_key(id, false);
        h.refresh_panel();
        run_audio(h, gap);
    }
}
// What the plugin does with PanelState::adopt: write the values without having them typed back.
inline bool adopt(kit::Host& h, Params& p) {
    auto ps = h.panel();
    if (ps.adopt.empty()) return false;
    h.adopt([&] {
        for (size_t i = 0; i < ps.adopt.size() && i < p.v.size(); i++)
            if (!std::isnan(ps.adopt[i])) p.v[i].store(ps.adopt[i]);
    });
    return true;
}
// ---- word-valued sliders ----
// A setting whose values are names (a mode, a type, "PEAK", "RMS1" ... "RMS20": a name with a digit
// in it is still a name) is a list in the editor, not a slider. On the machine's first settings,
// each Int or Float parameter that has a readout and is not offered as a list (Param::Choice, or
// Readouts::choices names) is set to six values across its range (to Readouts::choices top where
// given), `settle` seconds of audio each; it fails where four or more of the readouts are words.
// A word: a readout with no digit in it ("PEAK", "THEAT."), or letters and then digits alone
// ("RMS20", "A1"); a number with words around it ("low cut 482 Hz", "off (1.000)", "x0.57") is not.
inline bool readout_is_word(const std::string& r) {
    const size_t a = r.find_first_not_of(' '), z = r.find_last_not_of(' ');
    if (a == std::string::npos) return false;
    const std::string w = r.substr(a, z - a + 1);
    if (w.find_first_of("0123456789") == std::string::npos) return w != "\u2026" && w != "-" && w != "--";
    size_t i = 0;
    while (i < w.size() && std::isalpha((unsigned char)w[i])) i++;
    if (i == 0) return false;
    while (i < w.size() && std::isdigit((unsigned char)w[i])) i++;
    return i == w.size();
}
inline int run_word_slider_check(const kit::MachineType& t, const kit::RomSet& roms, double settle = 0.3) {
    Params p(t.info);
    kit::Host* hp = nullptr;
    render(t, roms, p, 48000, 0.3, [](int) { return 256; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    run_audio(*h, 1.0);
    const auto r0 = h->readouts();
    std::string bad;
    int tried = 0;
    for (size_t i = 0; i < t.info.params.size() && i < r0.param.size(); i++) {
        const auto& prm = t.info.params[i];
        if ((prm.kind != kit::Param::Int && prm.kind != kit::Param::Float) || prm.hidden || r0.param[i].empty()) continue;
        float top = prm.max;
        if (r0.choices && i < r0.choices->size()) {
            const auto& c = (*r0.choices)[i];
            if (!c.names.empty()) continue;   // offered as a list
            if (c.top >= 0) top = float(c.top);
        }
        const float was = p.v[i].load();
        int words = 0;
        std::string seen;
        for (int k = 0; k < 6; k++) {
            float v = prm.min + (top - prm.min) * float(k) / 5.0f;
            if (prm.kind == kit::Param::Int) v = std::round(v);
            p.v[i].store(v);
            h->sync();
            run_audio(*h, settle);
            const std::string r = h->readouts().param[i];
            words += readout_is_word(r);
            if (k == 0 || k == 5) seen += (k ? " .. \"" : "\"") + r + "\"";
        }
        p.v[i].store(was);
        h->sync();
        run_audio(*h, settle);
        tried++;
        if (words >= 4) bad += " " + prm.id + " (" + seen + ")";
    }
    std::printf("  %s no slider whose values are words: %d sliders with a readout tried at six values each%s\n", bad.empty() ? "ok  " : "FAIL",
                tried, bad.empty() ? "" : (", words on:" + bad).c_str());
    return bad.empty() ? 0 : 1;
}

// A panel key that sets a parameter must reach the machine, not only the host's parameter: press
// `keys` (one key, or a sequence such as PROGRAM 5 #), run `settle` seconds of audio, adopt as the
// plugin does, and the parameter's value and its readout have both changed. (A machine that takes
// panel settings through set_params() and does not say so, Machine::adopt_through_params, fails
// here: the value moves and the machine does not.)
inline std::string key_names(const std::vector<int>& keys) {
    std::string s;
    for (int k : keys) s += (s.empty() ? "" : " ") + std::to_string(k);
    return keys.size() == 1 ? "key " + s : "keys " + s;
}
inline int run_panel_adopt_check(const kit::MachineType& t, const kit::RomSet& roms, const std::vector<int>& keys, int param,
                                 double settle = 0) {
    Params p(t.info);
    kit::Host* hp = nullptr;
    render(t, roms, p, 48000, 0.3, [](int) { return 256; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    run_audio(*h, 0.1);
    const float v0 = p.v[size_t(param)].load();
    const std::string r0 = h->readouts().param[size_t(param)];
    press(*h, keys);
    if (settle > 0) run_audio(*h, settle);
    const bool adopted = adopt(*h, p);
    h->sync();
    run_audio(*h, 0.5);
    const float v1 = p.v[size_t(param)].load();
    const std::string r1 = h->readouts().param[size_t(param)];
    const bool ok = adopted && v1 != v0 && r1 != r0;
    std::printf("  %s a panel key reaches the machine: %s, %s %g -> %g, readout \"%s\" -> \"%s\"%s\n", ok ? "ok  " : "FAIL",
                key_names(keys).c_str(), t.info.params[size_t(param)].id.c_str(), double(v0), double(v1), r0.c_str(), r1.c_str(),
                adopted ? "" : " [nothing offered to adopt]");
    return ok ? 0 : 1;
}
inline int run_panel_adopt_check(const kit::MachineType& t, const kit::RomSet& roms, int key, int param) {
    return run_panel_adopt_check(t, roms, std::vector<int>{key}, param);
}
// The host's own value wins over a key's: `key` pressed (it asks for a new `param` value), then
// before the plugin has taken it the host moves `param` to `host_value` (automation, a preset).
// The machine goes to the host's value and no longer offers the key's, so adopting changes nothing.
inline int run_panel_override_check(const kit::MachineType& t, const kit::RomSet& roms, const std::vector<int>& keys, int param,
                                    float host_value, double settle = 0) {
    Params p(t.info), q(t.info);
    kit::Host *hp = nullptr, *hq = nullptr;
    render(t, roms, p, 48000, 0.3, [](int) { return 256; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    run_audio(*h, 0.1);
    press(*h, keys);
    if (settle > 0) run_audio(*h, settle);
    const auto offered = h->panel().adopt;
    const bool asked = offered.size() > size_t(param) && !std::isnan(offered[size_t(param)]) && offered[size_t(param)] != host_value;
    p.v[size_t(param)].store(host_value);
    h->sync();
    run_audio(*h, 0.5 + settle);
    const auto after = h->panel().adopt;
    // no longer offered, or offered as the host's own value (a firmware that reads back what the
    // host's value typed): adopting it changes nothing
    const bool dropped = after.size() <= size_t(param) || std::isnan(after[size_t(param)]) ||
                         std::abs(after[size_t(param)] - host_value) < 1e-4f;
    adopt(*h, p);
    run_audio(*h, 0.5 + settle);
    // the same machine set to the host's value with no key pressed: the readout to expect
    q.v[size_t(param)].store(host_value);
    render(t, roms, q, 48000, 0.3, [](int) { return 256; }, &hq);
    std::unique_ptr<kit::Host> g(hq);
    run_audio(*g, 0.6 + settle);
    const std::string got = h->readouts().param[size_t(param)], want = g->readouts().param[size_t(param)];
    const bool ok = asked && dropped && p.v[size_t(param)].load() == host_value && got == want;
    std::printf("  %s the host's value wins over a key's: %s asked %g by the key, host sets %g, readout \"%s\" (want \"%s\")%s\n",
                ok ? "ok  " : "FAIL", t.info.params[size_t(param)].id.c_str(),
                asked ? double(offered[size_t(param)]) : double(NAN), double(host_value), got.c_str(), want.c_str(),
                !asked ? " [the key asked for nothing]" : !dropped ? " [the key's value is still offered]" : "");
    return ok ? 0 : 1;
}
inline int run_panel_override_check(const kit::MachineType& t, const kit::RomSet& roms, int key, int param, float host_value) {
    return run_panel_override_check(t, roms, std::vector<int>{key}, param, host_value);
}
// The layout against the state the machine reports: sizes, ids in range, unique key ids.
inline int run_panel_layout_checks(const kit::MachineType& t, const kit::RomSet& roms) {
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };
    const auto& L = t.info.panel;
    Params p(t.info);
    kit::Host* hp = nullptr;
    render(t, roms, p, 48000, 0.3, [](int) { return 256; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    h->refresh_panel();
    auto s = h->panel();
    check(s.valid, "the panel state is valid once booted");
    check(int(s.digits.size()) == L.digits && int(s.leds.size()) == L.leds && int(s.alpha.size()) == L.alpha,
          "digits/LEDs/alpha sizes match the layout (" + std::to_string(s.digits.size()) + "/" + std::to_string(s.leds.size()) + "/" +
              std::to_string(s.alpha.size()) + ")");
    check(s.pixels.size() == size_t(L.pixel_w) * size_t(L.pixel_h),
          "the dot-matrix display's size matches the layout (" + std::to_string(s.pixels.size()) + " dots)");
    std::vector<int> keys;
    bool in_range = true, params_ok = true;
    for (auto& e : L.elements) {
        if (e.kind == kit::PanelElement::Key) keys.push_back(e.id);
        if (e.kind == kit::PanelElement::Encoder)
            for (int k = 0; k < ((e.style & kit::PanelElement::EncoderPush) ? 3 : 2); k++) keys.push_back(e.id + k);
        if (e.kind == kit::PanelElement::Led && e.id + (e.colour2 ? 1 : 0) >= L.leds) in_range = false;
        if (e.kind == kit::PanelElement::Digit && (e.id < 0 || e.id >= L.digits)) in_range = false;
        if ((e.kind == kit::PanelElement::Pot || e.kind == kit::PanelElement::Switch || e.kind == kit::PanelElement::Fader) &&
            !e.param.empty()) {
            bool found = false;
            for (auto& prm : t.info.params) found = found || prm.id == e.param;
            params_ok = params_ok && found;
        }
    }
    std::sort(keys.begin(), keys.end());
    check(std::adjacent_find(keys.begin(), keys.end()) == keys.end(), std::to_string(keys.size()) + " keys (encoders' detents and pushes too), ids unique");
    check(in_range, "LED and digit ids in range");
    check(params_ok, "every bound knob, fader and switch names a parameter");
    h->panel_key(keys.empty() ? 0 : keys[0], false);   // an up with no down is harmless
    run_audio(*h, 0.1);
    check(h->panel().valid, "a stray key-up is harmless");
    return fails;
}

// ---- latency ----
// In `dry` settings (plain values for the first params) the output is the input, delayed only by
// the latency the host is told (Machine::latency): an impulse must come out there, at each rate,
// or the host's delay compensation puts the machine out of time with the other tracks.
inline int run_latency_check(const kit::MachineType& t, const kit::RomSet& roms, const std::vector<float>& dry,
                             const std::string& state = "") {
    int fails = 0;
    for (int rate : {44100, 48000, 96000}) {
        Params p(t.info);
        for (size_t i = 0; i < dry.size() && i < p.v.size(); i++) p.v[i].store(dry[i]);
        kit::Host host(t, p.ptrs());
        std::string err;
        host.prepare(rate, 512);
        host.install(t.boot(roms, state, &err));
        const int total = rate / 2, at = rate / 10;
        const size_t len = size_t(total);
        std::vector<float> in(len, 0.0f), l(len, 0.0f), r(len, 0.0f);
        in[size_t(at)] = 0.5f;
        const float* ins[2] = {nullptr, nullptr};
        for (int a = 0; a < total; a += 512) {
            ins[0] = ins[1] = in.data() + a;
            host.process(ins, l.data() + a, r.data() + a, std::min(512, total - a));
        }
        int pk = 0;
        for (int i = 0; i < total; i++)
            if (std::fabs(l[size_t(i)]) + std::fabs(r[size_t(i)]) > std::fabs(l[size_t(pk)]) + std::fabs(r[size_t(pk)])) pk = i;
        const bool ok = std::abs(pk - at - int(host.latency())) <= 1;
        std::printf("  %s %d Hz: a dry impulse peaks %d samples later, the host is told %ld\n", ok ? "ok  " : "FAIL", rate, pk - at,
                    host.latency());
        fails += !ok;
    }
    return fails;
}

// ---- soft parameters ----
// A machine with Param::soft slots names every slot its setting uses (Readouts::label), so the editor
// never shows a used slot under the table's placeholder name; labels go to soft slots only, one per
// parameter or none at all; within a box no two slots in use share a name; and the defaults use at
// least one. `settle`: audio run before the readouts are read.
inline int run_soft_check(const kit::MachineType& t, const kit::RomSet& roms, double settle) {
    std::vector<size_t> soft;
    for (size_t i = 0; i < t.info.params.size(); i++)
        if (t.info.params[i].soft) soft.push_back(i);
    if (soft.empty()) {
        std::printf("  --   no soft parameters\n");
        return 0;
    }
    Params p(t.info);
    kit::Host* hp = nullptr;
    render(t, roms, p, 48000, 0.3, [](int) { return 256; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    run_audio(*h, settle);
    if (adopt(*h, p)) run_audio(*h, settle);   // the values the machine holds, as the plugin takes them
    const auto r = h->readouts();
    int fails = 0;
    auto fail = [&](const std::string& what) {
        std::printf("  FAIL soft parameters: %s\n", what.c_str());
        fails++;
    };
    if (!r.label.empty() && r.label.size() != t.info.params.size())
        fail(std::to_string(r.label.size()) + " labels for " + std::to_string(t.info.params.size()) + " parameters");
    for (size_t i = 0; i < r.label.size() && i < t.info.params.size(); i++)
        if (!r.label[i].empty() && !t.info.params[i].soft) fail(t.info.params[i].id + " is not soft but is labelled \"" + r.label[i] + "\"");
    std::map<std::string, std::string> seen;   // group + label -> id
    std::string some;
    int used = 0;
    for (size_t i : soft) {
        const std::string text = i < r.param.size() ? r.param[i] : "";
        if (text.empty()) continue;
        used++;
        const std::string label = i < r.label.size() ? r.label[i] : "";
        const auto& prm = t.info.params[i];
        if (label.empty()) {
            fail(prm.id + " is in use (\"" + text + "\") with no label: the editor shows it as \"" +
                 (prm.short_name.empty() ? prm.name : prm.short_name) + "\"");
            continue;
        }
        auto [at, fresh] = seen.emplace(prm.group + "\n" + label, prm.id);
        if (!fresh) fail(prm.id + " and " + at->second + " are both \"" + label + "\" in " + (prm.group.empty() ? "the editor" : prm.group));
        if (used <= 4) some += (some.empty() ? "\"" : ", \"") + label + " " + text + "\"";
    }
    if (!used) fail("none of the " + std::to_string(soft.size()) + " is in use in the default settings");
    // a soft slot shown as a list (Readouts::choices): a value per name, in its range, rising; the list
    // selects the name nearest the slot's value, and that name is what the readout says
    int lists = 0;
    for (size_t i : soft) {
        if (!r.choices || i >= r.choices->size()) break;
        const auto& ch = (*r.choices)[i];
        if (ch.names.empty()) continue;
        lists++;
        const auto& prm = t.info.params[i];
        if (ch.values.empty() && prm.kind == kit::Param::Float) {
            fail(prm.id + " lists names but no values, and a Float slot's names need them");
            continue;
        }
        if (ch.values.empty()) continue;
        if (ch.values.size() != ch.names.size()) {
            fail(prm.id + ": " + std::to_string(ch.names.size()) + " names, " + std::to_string(ch.values.size()) + " values");
            continue;
        }
        bool rising = true;
        for (size_t k = 0; k < ch.values.size(); k++)
            rising = rising && ch.values[k] >= prm.min && ch.values[k] <= prm.max && (k == 0 || ch.values[k] > ch.values[k - 1]);
        if (!rising) fail(prm.id + ": its values are not rising inside its range");
        const float v = p.v[i].load();
        size_t sel = 0;
        for (size_t k = 1; k < ch.values.size(); k++)
            if (std::abs(ch.values[k] - v) < std::abs(ch.values[sel] - v)) sel = k;
        const std::string text = i < r.param.size() ? r.param[i] : "";
        if (!text.empty() && text != ch.names[sel])
            fail(prm.id + " reads \"" + text + "\" but its list would select \"" + ch.names[sel] + "\" for " + std::to_string(v));
    }
    if (!fails && lists) std::printf("  ok   %d soft slots are lists, each selecting what it reads\n", lists);
    // any other parameter the machine lists names for (Readouts::choices: a program's name for each
    // number): no more names than values, and the readout ends with the name its value selects
    int named = 0;
    for (size_t i = 0; r.choices && i < r.choices->size() && i < t.info.params.size(); i++) {
        const auto& ch = (*r.choices)[i];
        const auto& prm = t.info.params[i];
        if (prm.soft || ch.names.empty()) continue;
        named++;
        if (!ch.values.empty()) {
            fail(prm.id + " is not soft but lists values");
            continue;
        }
        if (prm.kind == kit::Param::Choice || prm.kind == kit::Param::Bool ||
            int(ch.names.size()) > int(std::lround(prm.max - prm.min)) + 1) {
            fail(prm.id + ": " + std::to_string(ch.names.size()) + " names for its range");
            continue;
        }
        const long k = std::lround(p.v[i].load() - prm.min);
        const std::string text = i < r.param.size() ? r.param[i] : "";
        const std::string name = k >= 0 && k < long(ch.names.size()) ? ch.names[size_t(k)] : "";
        const bool ends = !name.empty() && text.size() >= name.size() && text.compare(text.size() - name.size(), name.size(), name) == 0;
        if (!text.empty() && text.find_first_not_of(' ') != std::string::npos && !ends)
            fail(prm.id + " reads \"" + text + "\" but its list would select \"" + name + "\"");
    }
    if (!fails && named) std::printf("  ok   %d other parameters are lists, each selecting what it reads\n", named);
    if (!fails)
        std::printf("  ok   soft parameters: %d of %zu in use, each named (%s%s)\n", used, soft.size(), some.c_str(), used > 4 ? ", ..." : "");
    return fails;
}

// ---- names are lists ----
// A setting whose values are names is a list, never a slider, on every machine: program,
// configuration and preset selectors included. Readouts that are names: words ("Off", "On": two or
// more different readouts without a digit, and at least half of them), or numbers carrying names
// ("02 Versatile Hall": five or more different words beside the digits, where a number's units,
// "ms" and "sec", are few).
inline bool readouts_are_names(const std::vector<std::string>& texts) {
    std::set<std::string> distinct, words, letters;
    for (auto& t : texts) {
        const auto a = t.find_first_not_of(' '), b = t.find_last_not_of(' ');
        if (a == std::string::npos) continue;
        const std::string s = t.substr(a, b - a + 1);
        distinct.insert(s);
        bool digit = false;
        std::string l;
        for (unsigned char c : s) {
            if (std::isdigit(c)) digit = true;
            else if (std::isalpha(c)) l += char(std::tolower(c));
            else if (!l.empty() && l.back() != ' ') l += ' ';
        }
        while (!l.empty() && l.back() == ' ') l.pop_back();
        if (!digit) words.insert(s);
        if (!l.empty()) letters.insert(l);
    }
    return (words.size() >= 2 && words.size() * 2 >= distinct.size()) || letters.size() >= 5;
}

// Each parameter the editor draws as a slider (Int or Float, with no Readouts::choices names for it)
// is set to values across its range and its readouts read; names FAIL. Parameters one at a time from
// the values the machine holds (the selectors among them), then the soft slots in use, together.
// `settle`: audio run after each change.
inline int run_names_check(const kit::MachineType& t, const kit::RomSet& roms, double settle) {
    Params p(t.info);
    kit::Host* hp = nullptr;
    render(t, roms, p, 48000, 0.3, [](int) { return 256; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    run_audio(*h, settle);
    if (adopt(*h, p)) run_audio(*h, settle);
    const size_t n = t.info.params.size();
    auto listed = [](const kit::Readouts& r, size_t i) { return r.choices && i < r.choices->size() && !(*r.choices)[i].names.empty(); };
    auto slider = [&](size_t i) {
        const auto& prm = t.info.params[i];
        return prm.kind == kit::Param::Int || prm.kind == kit::Param::Float;
    };
    auto samples = [](const kit::Param& prm) {   // 12 across the range, or every value of a short one
        std::vector<float> v;
        constexpr int kN = 12;
        if (prm.kind == kit::Param::Int && prm.max - prm.min + 1 <= kN)
            for (int k = int(prm.min); k <= int(prm.max); k++) v.push_back(float(k));
        else
            for (int k = 0; k < kN; k++) {
                const float x = prm.min + (prm.max - prm.min) * float(k) / float(kN - 1);
                v.push_back(prm.kind == kit::Param::Int ? std::round(x) : x);
            }
        return v;
    };
    std::vector<std::vector<std::string>> seen(n);
    std::vector<char> list(n, 0);
    int sliders = 0, fails = 0;
    const auto r0 = h->readouts();
    for (size_t i = 0; i < n; i++)   // Param::listed: names whenever it is in use
        if (t.info.params[i].listed && i < r0.param.size() && !r0.param[i].empty() && !listed(r0, i)) {
            std::printf("  FAIL %s is listed but the machine gives no names for it (it reads \"%s\")\n", t.info.params[i].id.c_str(),
                        r0.param[i].c_str());
            fails++;
        }
    for (size_t i = 0; i < n; i++) {
        if (!slider(i) || t.info.params[i].soft) continue;
        if (listed(r0, i)) {
            list[i] = 1;
            continue;
        }
        sliders++;
        const float was = p.v[i].load();
        for (float x : samples(t.info.params[i])) {
            p.v[i].store(x);
            h->sync();
            run_audio(*h, settle);
            const auto r = h->readouts();
            if (listed(r, i)) list[i] = 1;
            else if (i < r.param.size() && !r.param[i].empty()) seen[i].push_back(r.param[i]);
        }
        p.v[i].store(was);
        h->sync();
        run_audio(*h, settle);
        if (adopt(*h, p)) run_audio(*h, settle);
    }
    std::vector<size_t> soft;   // the soft slots in use and drawn as sliders now
    {
        const auto r = h->readouts();
        for (size_t i = 0; i < n; i++)
            if (slider(i) && t.info.params[i].soft && i < r.param.size() && !r.param[i].empty() && !listed(r, i)) soft.push_back(i);
    }
    for (int k = 0; k < 12 && !soft.empty(); k++) {
        for (size_t i : soft) {
            const auto& prm = t.info.params[i];
            const float x = prm.min + (prm.max - prm.min) * float(k) / 11.0f;
            p.v[i].store(prm.kind == kit::Param::Int ? std::round(x) : x);
        }
        h->sync();
        run_audio(*h, settle);
        const auto r = h->readouts();
        for (size_t i : soft) {
            if (listed(r, i)) list[i] = 1;
            else if (i < r.param.size() && !r.param[i].empty()) seen[i].push_back(r.param[i]);
        }
    }
    for (size_t i = 0; i < n; i++) {
        if (list[i] || seen[i].empty() || !readouts_are_names(seen[i])) continue;
        std::string some;
        for (size_t k = 0; k < seen[i].size() && k < 4; k++) some += (k ? "\", \"" : "\"") + seen[i][k];
        std::printf("  FAIL %s is a slider but its values are names (%s\", ...): a list\n", t.info.params[i].id.c_str(), some.c_str());
        fails++;
    }
    if (!fails)
        std::printf("  ok   %d sliders and %zu soft slots in use read as numbers across their range; every list is a list\n", sliders,
                    soft.size());
    return fails;
}

// ---- MIDI (Info::midi_input) ----
// One MIDI event at host sample `at` (from the start of the render).
struct MidiEv {
    long at;
    uint8_t b[3];
    int n;
};
// Like render(), with MIDI: each event goes to the host just before the block that holds its sample,
// at its offset in that block, as kit::Processor hands them over.
template <class BlockOf>
std::vector<float> render_midi(const kit::MachineType& t, const kit::RomSet& roms, int rate, double seconds,
                               const std::vector<MidiEv>& ev, BlockOf block_of, int max_block = 1500) {
    Params p(t.info);
    auto host = std::make_unique<kit::Host>(t, p.ptrs());
    std::string err;
    auto m = t.boot(roms, "", &err);
    if (!m) {
        std::fprintf(stderr, "boot failed: %s\n", err.c_str());
        std::exit(1);
    }
    host->prepare(rate, max_block);
    host->install(std::move(m));
    int total = int(seconds * rate), nin = t.info.inputs;
    std::vector<float> in[2], out(2 * size_t(total));
    std::mt19937 rng(1);
    std::normal_distribution<float> nd(0, 0.05f);
    for (int c = 0; c < nin; c++) {
        in[c].resize(size_t(total));
        for (auto& x : in[c]) x = nd(rng);
    }
    int at = 0, k = 0;
    size_t e = 0;
    while (at < total) {
        int n = std::min(total - at, block_of(k++));
        const float* ins[2] = {in[0].data() + at, nin > 1 ? in[1].data() + at : nullptr};
        counting = true;
        for (; e < ev.size() && ev[e].at < long(at) + n; e++) host->midi(ev[e].b, ev[e].n, int(ev[e].at - at));
        host->process(ins, out.data() + at, out.data() + total + at, n);
        counting = false;
        at += n;
    }
    return out;
}
// Notes, a controller and a bend through the host: what the machine makes of them must not depend
// on how the host cuts its blocks, and the audio thread must not allocate. A machine that takes no
// MIDI passes with a line saying so.
inline int run_midi_check(const kit::MachineType& t, const kit::RomSet& roms) {
    if (!t.info.midi_input) {
        std::printf("  --   the machine takes no MIDI (Info::midi_input)\n");
        return 0;
    }
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok) fails++;
    };
    for (int rate : {44100, 48000}) {
        std::printf("%d Hz\n", rate);
        std::vector<MidiEv> ev;
        for (int i = 0; i < 9; i++) {   // a note every 0.2 s from 0.1 s, each held 0.15 s
            const uint8_t note = uint8_t(48 + (i * 7) % 24);
            ev.push_back({long((0.1 + 0.2 * i) * rate) + i, {0x90, note, 100}, 3});
            ev.push_back({long((0.25 + 0.2 * i) * rate) + 3 * i, {0x80, note, 0}, 3});
        }
        ev.push_back({long(0.5 * rate) + 5, {0xB0, 1, 64}, 3});    // modulation wheel
        ev.push_back({long(0.9 * rate) + 9, {0xE0, 0, 80}, 3});    // pitch bend up
        std::stable_sort(ev.begin(), ev.end(), [](const MidiEv& a, const MidiEv& b) { return a.at < b.at; });
        allocations = 0;
        auto a = render_midi(t, roms, rate, 2.0, ev, [](int) { return 512; });
        std::mt19937 bs(11);
        auto b = render_midi(t, roms, rate, 2.0, ev, [&](int) { return int(bs() % 1500) + 1; });
        check(a == b, "notes at random block sizes = at 512-sample blocks, bit for bit");
        check(allocations == 0, "no allocation in midi() or process()");
    }
    return fails;
}

// ---- every check, in one call ----
// What only the machine knows, for run_standard_checks. Every check runs unless `skip` names it
// with a reason; a check that needs something here and gets neither that nor a reason FAILS, so a
// new machine (or a new check) cannot leave a gap unnoticed.
struct Spec {
    // A parameter change the readouts and the output both show ("host"). settle_seconds: audio
    // run after it before the readouts are read (a machine that types its settings on its keys).
    int change_param = -1;
    float change_to = 0;
    double settle_seconds = 0;
    // Audio run after each step of "names"; < 0 = settle_seconds. For a machine whose settle_seconds
    // is a program load's while a single setting lands sooner (its selectors are lists, not stepped).
    double names_settle = -1;
    // The setting a session opens with ("session start"); -1 = change_param, change_to.
    int session_param = -1;
    float session_value = 0;
    // Settings beside the defaults and the factory presets for "tail" (a machine's longest), and
    // the silence run first (a machine that takes its settings in audio time).
    std::vector<Setting> tail_settings;
    double tail_settle = 3.0;
    // Every how many factory presets "tail" runs (1 = all; more for a machine with hundreds).
    int tail_preset_every = 1;
    // "panel key": keys (one, or a sequence such as PROGRAM 5 #) that set `param`, and the audio
    // the machine needs after them before it offers the setting (run_panel_adopt_check). Needed
    // when the panel has keys.
    struct Key {
        std::vector<int> keys;
        int param = -1;
        double settle = 0;
    };
    std::optional<Key> panel_key;
    // "panel override": keys that ask for a new `param`, then the host moves `param` to
    // `host_value` before the plugin takes it (run_panel_override_check). Needed when the panel has keys.
    struct Override {
        std::vector<int> keys;
        int param = -1;
        float host_value = 0;
        double settle = 0;
    };
    std::optional<Override> panel_override;
    // "latency": settings in which the output is the input, delayed only by the latency.
    std::optional<std::vector<float>> dry;
    std::string dry_state;   // and the machine state booted with them (Machine::state), for settings the parameters do not carry at boot
    // Checks not run, by name ("host", "tail", "session start", "word sliders", "latency", "soft",
    // "names", "midi", "panel layout", "panel key", "panel override"), each with the reason, which is printed.
    std::map<std::string, std::string> skip;
};

// All the checks above on one machine, in order, then its cost; 0 = all passed.
inline int run_standard_checks(const kit::MachineType& t, const kit::RomSet& roms, const Spec& s) {
    int fails = 0;
    std::map<std::string, bool> known;   // every name `skip` may use
    auto section = [&](const char* name, const char* title) {
        known[name] = true;
        std::printf("-- %s\n", title);
        auto it = s.skip.find(name);
        if (it == s.skip.end()) return true;
        std::printf("  skip %s: %s\n", name, it->second.c_str());
        return false;
    };
    auto missing = [&](const char* name, const char* what) {
        std::printf("  FAIL %s: the Spec gives no %s, and no reason to skip it\n", name, what);
        fails++;
    };
    bool has_keys = false;
    for (auto& e : t.info.panel.elements) has_keys = has_keys || e.kind == kit::PanelElement::Key;
    const bool has_panel = !t.info.panel.elements.empty();

    std::printf("== the kit's checks every machine runs (shared/tests/host_checks.hpp)\n");
    {
        // the plugin's parameter ids: the machine's, its tempo-sync choices (<id>Sync) and the
        // kit's own wet/dry (mix) must all differ, or a host mixes two of them up
        std::map<std::string, int> seen;
        seen["mix"]++;
        for (auto& p : t.info.params) {
            seen[p.id]++;
            if (p.tempo_sync) seen[p.id + "Sync"]++;
        }
        std::string dup;
        for (auto& [id, n] : seen)
            if (n > 1) dup += " " + id;
        std::printf("  %s parameter ids distinct, none the kit's own (mix)%s\n", dup.empty() ? "ok  " : "FAIL",
                    dup.empty() ? "" : (": " + dup).c_str());
        if (!dup.empty()) fails++;
    }
    if (section("host", "host: block sizes, allocation, a parameter change, bad input, two instances")) {
        if (s.change_param < 0) missing("host", "parameter to change");
        else fails += run_host_checks(t, roms, s.change_param, s.change_to, s.settle_seconds);
    }
    if (section("tail", "the reported tail covers the ring")) fails += run_tail_check(t, roms, s.tail_settings, s.tail_settle, s.tail_preset_every);
    if (section("session start", "a session's first second")) {
        const int prm = s.session_param >= 0 ? s.session_param : s.change_param;
        const float val = s.session_param >= 0 ? s.session_value : s.change_to;
        if (prm < 0) missing("session start", "setting to open with");
        else fails += run_session_start_check(t, roms, prm, val);
    }
    if (section("word sliders", "settings whose values are words are lists")) fails += run_word_slider_check(t, roms);
    if (section("latency", "the latency the host is told")) {
        if (!s.dry) missing("latency", "dry setting");
        else fails += run_latency_check(t, roms, *s.dry, s.dry_state);
    }
    if (section("soft", "soft parameters are named")) fails += run_soft_check(t, roms, std::max(1.0, s.settle_seconds));
    if (section("names", "settings whose values are names are lists")) fails += run_names_check(t, roms, std::max(0.05, s.names_settle >= 0 ? s.names_settle : s.settle_seconds));
    if (section("midi", "MIDI reaches the machine at its place in the block")) fails += run_midi_check(t, roms);
    if (section("panel layout", "the hardware panel's layout")) {
        if (!has_panel) std::printf("  --   no hardware panel\n");
        else fails += run_panel_layout_checks(t, roms);
    }
    if (section("panel key", "a panel key reaches the machine")) {
        if (!has_keys) std::printf("  --   no panel keys\n");
        else if (!s.panel_key) missing("panel key", "key that sets a parameter");
        else fails += run_panel_adopt_check(t, roms, s.panel_key->keys, s.panel_key->param, s.panel_key->settle);
    }
    if (section("panel override", "the host's value wins over a key's")) {
        if (!has_keys) std::printf("  --   no panel keys\n");
        else if (!s.panel_override) missing("panel override", "key and host value");
        else
            fails += run_panel_override_check(t, roms, s.panel_override->keys, s.panel_override->param, s.panel_override->host_value,
                                              s.panel_override->settle);
    }
    for (auto& [name, why] : s.skip)
        if (!known.count(name)) {
            std::printf("  FAIL the Spec skips \"%s\", which is no check's name\n", name.c_str());
            fails++;
        }
    {
        Params p(t.info);
        const auto t0 = std::chrono::steady_clock::now();
        render(t, roms, p, 48000, 10.0, [](int) { return 512; });
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("-- cost: 10 s of audio at 48 kHz in 512-sample blocks took %.2f s on one thread, %.1fx real time\n"
                    "   (boot and the first settings included)\n", sec, 10.0 / sec);
    }
    std::printf(fails ? "== the kit's checks: %d FAILED\n" : "== the kit's checks: all passed\n", fails);
    return fails;
}

}  // namespace kit_test
