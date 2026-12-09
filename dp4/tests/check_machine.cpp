// check_machine ROM_DIR: the DP/4 machine, JUCE-free.
//   1. configurations and unit presets loaded through the OS by program change, read back from its display;
//   2. the four inputs and outputs on the host's pair: what feeds inputs 3/4, which outputs are heard;
//   3. an impulse through the host at 48 kHz: the reverb is heard, at what level, for how long;
//   4. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   5. live changes while audio runs: how long until the display shows them;
//   6. the hardware panel: > and SELECT load the next configuration and it is adopted; a unit's preset and its
//      bypass from the panel adopted, kept by a state() save and restore in a fresh instance (the unit runs it);
//      the same for unit C of configuration 43 with the knob up, the host moving it after; the battery RAM across a reboot; the Signal/Peak LEDs' brightness at six input levels;
//   7. the analog model switch: the latency told the same off and on; off the converters alone, delayed by the
//      model's latency; on, the midband level the same; switched while running, back to the off output exactly;
//   8. the preset menu, the units' parameter slots (named and read per preset as the catalog and the OS's pages
//      say, renamed at once on a program change, a change heard, adopted after a load, GainChange a meter row with
//      the OS's text),
//      bypass, the input and output levels, no allocation on the audio thread, and edits kept across a
//      session save and restore; configuration 14's units B and D (no preset of their own): their pages,
//      edits, bypass and session, a move back to the pre-adopt default sent, each unit's Mix and Volume heard.
//   9. every algorithm's fields before its modulation pages against the slots shown when it is loaded (the
//      table also to $DP4_ALG_TABLE, a TSV, when set); every configuration's units: a unit that runs its own
//      algorithm has bypass, bypass mode and slots, a ganged unit none, the Preset row only where one is
//      taken; the Configuration and Preset dropdowns' names; the units shown against the OS's own EDIT pages
//      on all 52 configurations and every 2U and 4U preset.
// check_machine ROM_DIR [SECTIONS]: SECTIONS (e.g. "18") runs only those.
//
// The editor's size is checked outside this program, with the kit's shot tool (from the build dir, DP4_ROMPATH
// set to the ROM folder, or the remembered paths). Every page with a button and the hardware view must fit
// 1512 x 900 pt; each command prints every size and exits 1 if any is over. Every configuration, then every
// preset (-1 is "the configuration's") on every unit that takes one under each arrangement (4U: config 50; 2U on
// A and C: 51; 1U on A and B, 2U on C: 41; 1U on each: 43), then the editor with no ROMs:
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 sweep=config:0:51
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=50 sweep=presetA:-1:99
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=51 sweep=presetA:-1:99
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=51 sweep=presetC:-1:99
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=41 sweep=presetA:-1:99
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=41 sweep=presetB:-1:99
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=41 sweep=presetC:-1:99
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=43 sweep=presetA:-1:99
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=43 sweep=presetB:-1:99
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=43 sweep=presetC:-1:99
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900 config=43 sweep=presetD:-1:99
//   d=$(mktemp -d); env -u DP4_ROMPATH CFFIXED_USER_HOME=$d HOME=$d dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot fit=1512x900
// The eight level pots are each their own parameter (input1-4, output1-4): the hardware panel with one turned,
// only that pot moved from its default:
//   dp4/dp4_editor_shot_artefacts/Release/dp4_editor_shot knob.png config=43 hardware output3=-30
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/dp4_machine.hpp"
#include "../plugin/dp4_panel.hpp"
#include "../core/analog_stage.hpp"
#include "../core/catalog.h"
#include "../core/engine.hpp"
#include "../core/pagereader.h"
#include "../../shared/tests/host_checks.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <thread>
#include <atomic>

namespace {

const kit::MachineType& T() { return dp4plug::machine_type(); }
enum { PConfig, PPresetA, PPresetB, PPresetC, PPresetD, PInputs34, POutputs, PInput1, PInput2, PInput3, PInput4, POutput1, POutput2,
       POutput3, POutput4, PBypassA };
int param(const char* id) {
    for (size_t i = 0; i < T().info.params.size(); i++)
        if (T().info.params[i].id == id) return int(i);
    std::fprintf(stderr, "no parameter %s\n", id);
    std::exit(2);
}
constexpr size_t kState = 32768 + 16;   // the battery RAM and the driver's trailer (Engine::battery)

struct Run {
    std::vector<float> l, r;
};

// A fresh host at 48 kHz on `values` (the first params), then `seconds` of input: an impulse (0.5,
// both inputs) at sample 100, or noise for the first second.
Run render_with(const kit::RomSet& roms, std::vector<float> values, double seconds, bool noise = false) {
    kit_test::Params p(T().info);
    for (size_t i = 0; i < values.size(); i++) p.v[i].store(values[i]);
    kit::Host* hp = nullptr;
    kit_test::render(T(), roms, p, 48000, 0.0, [](int) { return 512; }, &hp);
    std::unique_ptr<kit::Host> h(hp);
    const int total = int(seconds * 48000);
    std::vector<float> in(size_t(total), 0.0f);
    uint32_t x = 1;
    if (noise)
        for (int i = 0; i < 48000 && i < total; i++) x = x * 1664525u + 1013904223u, in[size_t(i)] = 0.1f * (float(x >> 8) / 8388608.0f - 1.0f);
    else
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

// Seconds until the output stays 60 dB under its peak, or under 4 LSB of the unit's 16-bit output,
// about its own steady level (the fixed-point loops can leave a few LSB of DC, which the unit's
// output coupling blocks).
double ring(const Run& o) {
    const float ref = std::max(peak(o.l), peak(o.r)), floor = std::max(ref * 1e-3f, 4.0f / 32768.0f);
    auto dc = [](const std::vector<float>& x) {
        const size_t from = x.size() - std::min(x.size(), size_t(48000));
        double s = 0;
        for (size_t i = from; i < x.size(); i++) s += x[i];
        return float(s / double(x.size() - from));
    };
    const float dl = dc(o.l), dr = dc(o.r);
    size_t last = 0;
    for (size_t i = 0; i < o.l.size(); i++)
        if (std::max(std::fabs(o.l[i] - dl), std::fabs(o.r[i] - dr)) > floor) last = i;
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
    const char* only = argc > 2 ? argv[2] : nullptr;
    auto want = [&](int n) { return !only || std::strchr(only, '0' + n); };
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };
    using namespace kit_test;

    std::printf("1. configurations and presets by program change, read back from the display\n");
    if (want(1)) {
        std::string err;
        auto m = t.boot(roms, "", &err);
        check(m != nullptr, "boots" + (m ? std::string() : ": " + err));
        if (!m) return 1;
        m->prepare(48000, 512);
        check(m->readouts().panel == "Select 4U Psets|cmp~pit~rev+ddl", "after a cold start: [" + m->readouts().panel + "]");
        struct Case {
            std::vector<float> v;   // config, preset A-D
            const char* want[5];
        };
        const char* own = "the configuration's";
        const char* inA = "";   // a unit joined to the one before it: its box goes (Info::hide_unused)
        const char* inC = "";
        const Case cases[] = {
            {{14, -1, -1, -1, -1}, {"14 Bloom Room", own, inA, own, inC}},
            {{0, -1, -1, -1, -1}, {"00 MonoInVocalSetup", own, inA, inA, inA}},
            {{21, -1, -1, -1, -1}, {"21 Rm1 Rm2 Hall", own, own, own, inC}},
            {{43, 54, 4, -1, -1}, {"43 4 Mono Reverbs", "54 Large Plate Rev", "04 Slam Plate", own, own}},
            {{43, -1, 4, -1, -1}, {"43 4 Mono Reverbs", own, "04 Slam Plate", own, own}},
            {{50, 3, 7, -1, -1}, {"50 Select 4U Psets", "03 PhaseFlange Verb", inA, inA, inA}},
            {{51, 5, -1, 7, -1}, {"51 Select 2U Psets", "05 Horn Verb", inA, "07 Phased Hall", inC}},
        };
        for (auto& c : cases) {
            std::vector<float> v(T().info.params.size());
            for (size_t i = 0; i < v.size(); i++) v[i] = T().info.params[i].def;
            for (int k = 0; k < 5; k++) v[size_t(k)] = c.v[k];
            m->set_params(v);
            auto r = m->readouts();
            bool ok = r.status.empty();
            std::string got;
            for (int k = 0; k < 5; k++) {
                ok = ok && r.param[size_t(k)] == c.want[k];
                got += (k ? " / " : "") + r.param[size_t(k)];
            }
            char what[48];
            std::snprintf(what, sizeof what, "config %g, presets %g %g %g %g: ", double(c.v[0]), double(c.v[1]), double(c.v[2]),
                          double(c.v[3]), double(c.v[4]));
            check(ok, what + got + " display [" + r.panel + "]" + (r.status.empty() ? "" : " (" + r.status + ")"));
        }
        check(m->state().size() == kState, "machine state = the 32 KB battery RAM and the driver's trailer");
    }

    std::printf("2. the four inputs and outputs on the host's pair (config 43, four mono reverbs, A>1 B>2 C>3 D>4)\n");
    if (want(2)) {
        auto level = [&](float in34, float outs) {
            Run o = render_with(roms, {43, -1, -1, -1, -1, in34, outs}, 2.0, true);
            return std::max(peak(o.l), peak(o.r));
        };
        const float o12 = level(0, 0), o34_silent = level(0, 1), o34_fed = level(1, 1), mix = level(1, 2);
        char b[160];
        std::snprintf(b, sizeof b, "outputs 1/2 %.3f; outputs 3/4 with inputs 3/4 silent %.5f, fed %.3f; both pairs %.3f", double(o12),
                      double(o34_silent), double(o34_fed), double(mix));
        check(o12 > 0.01f && o34_silent < 1e-4f && o34_fed > 0.01f && mix > 0.01f, b);
        // 4U (config 3, one source): outputs 1/2 carry the unit, 3/4 are muted as on the DP/4+ board, and
        // "1/2 and 3/4" hears outputs 1/2 at full level rather than half.
        auto level4u = [&](float outs) {
            Run o = render_with(roms, {3, -1, -1, -1, -1, 1, outs}, 2.0, true);
            return std::max(peak(o.l), peak(o.r));
        };
        const float u12 = level4u(0), u34 = level4u(1), umix = level4u(2);
        std::snprintf(b, sizeof b, "config 3 (4U): outputs 1/2 %.3f; outputs 3/4 %.5f; both pairs %.3f", double(u12), double(u34),
                      double(umix));
        check(u12 > 0.01f && u34 < 1e-4f && std::fabs(umix - u12) < 1e-6f, b);
        // "1/2 and 3/4" is the board's sum, each pair at unity (as with nothing in Output 3): sample by sample
        {
            const Run a = render_with(roms, {43, -1, -1, -1, -1, 1, 0}, 2.0, true), c = render_with(roms, {43, -1, -1, -1, -1, 1, 1}, 2.0, true),
                      sum = render_with(roms, {43, -1, -1, -1, -1, 1, 2}, 2.0, true);
            float worst = 0, top = 0;
            for (size_t i = 0; i < sum.l.size() && i < a.l.size() && i < c.l.size(); i++) {
                worst = std::max({worst, std::fabs(sum.l[i] - (a.l[i] + c.l[i])), std::fabs(sum.r[i] - (a.r[i] + c.r[i]))});
                top = std::max({top, std::fabs(sum.l[i]), std::fabs(sum.r[i])});
            }
            std::snprintf(b, sizeof b, "config 43, both pairs = outputs 1/2 + outputs 3/4: worst difference %.2g (peak %.3f)", double(worst), double(top));
            check(top > 0.01f && worst < 1e-6f, b);
        }
    }

    std::printf("3. an impulse through the host at 48 kHz\n");
    if (want(3)) {
        struct Case {
            int config;
            double min_ring, max_ring;
        };
        const Case cases[] = {{14, 0.5, 15.0}, {21, 0.3, 15.0}, {43, 0.3, 15.0}};
        for (auto& c : cases) {
            Run o = render_with(roms, {float(c.config)}, 16.0);
            const float pk = std::max(peak(o.l), peak(o.r));
            const double rg = ring(o);
            char b[200];
            std::snprintf(b, sizeof b, "config %d: peak %.3f (L %.3f R %.3f), rung out (60 dB down or 4 LSB) %.2f s after the impulse",
                          c.config, double(pk), double(peak(o.l)), double(peak(o.r)), rg - 100.0 / 48000.0);
            check(pk > 0.01f && rg > c.min_ring && rg < c.max_ring, b);
        }
    }

    std::printf("4. the kit's checks\n");
    if (want(4)) {
        Spec spec;
        spec.change_param = PConfig, spec.change_to = 21.0f, spec.settle_seconds = 3.0;   // Bloom Room -> Rm1 Rm2 Hall
        spec.panel_key = {{dp4plug::KeyRight, dp4plug::KeySelect}, PConfig, 3.0};     // > SELECT: configuration 15
        spec.panel_override = {{dp4plug::KeyRight, dp4plug::KeySelect}, PConfig, 21.0f, 3.0};   // the host sets 21 first
        // the longest decaying configuration (45 rings 11.2 s of the 30 s), and three that never stop; and the
        // two menu presets that never stop. The menu's 250 entries take about 45 minutes, so every tenth runs
        // (DP4_TAIL_EVERY=1 runs them all).
        spec.tail_settings = {{"config 45, The Pad Maker", {45}}, {"config 4, PitchSwept Chain", {4}},
                              {"config 40, DDL Plt Flanger", {40}}, {"config 49, Lunar Self-Gen", {49}},
                              {"4U 24, Vintage Tube Amp", {50, 24}}, {"2U 67, Blazing Phaser", {51, 67}}};
        spec.tail_preset_every = std::getenv("DP4_TAIL_EVERY") ? std::max(1, std::atoi(std::getenv("DP4_TAIL_EVERY"))) : 10;
        // the input alone: config 43 with 1U 99 (No Effect, Mix 00) on all four units, each passing its input dry
        spec.dry = std::vector<float>{43, 99, 99, 99, 99};
        fails += run_standard_checks(t, roms, spec);
        // DP4_TAIL_1U=1: the 100 1U presets (not in the menu) on unit A of config 43, about 15 minutes
        if (std::getenv("DP4_TAIL_1U")) {
            std::vector<Setting> u1;
            for (int n = 0; n < 100; n++) u1.push_back({"1U " + std::to_string(n) + " on A", {43, float(n)}});
            std::printf("-- the reported tail covers the ring: the 100 1U presets on config 43's unit A\n");
            fails += run_tail_check(t, roms, u1, spec.tail_settle, 1000);
        }
    }

    std::printf("5. live changes while audio runs\n");
    if (want(5)) {
        Params p(t.info);
        kit::Host* h = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        auto run_until = [&](int param, const std::string& want, double max_s) {
            std::vector<float> z(256, 0.0f), ol(256), orr(256);
            const float* zi[2] = {z.data(), z.data()};
            for (int k = 0; k < int(max_s * 48000 / 256); k++) {
                host->process(zi, ol.data(), orr.data(), 256);
                if (k % 4 == 0) {
                    host->refresh_readouts();
                    auto r = host->readouts();
                    if (r.param[size_t(param)] == want && r.status.empty()) return (k + 1) * 256 / 48000.0;
                }
            }
            return -1.0;
        };
        p.v[PConfig].store(21.0f);
        host->sync();
        double s1 = run_until(PConfig, "21 Rm1 Rm2 Hall", 6);
        check(s1 > 0, "configuration 14 -> 21 shown after " + std::to_string(s1) + " s of audio");
        p.v[PConfig].store(43.0f);
        p.v[PPresetA].store(54.0f);
        host->sync();
        double s2 = run_until(PPresetA, "54 Large Plate Rev", 8);
        check(s2 > 0, "configuration 43 with preset 54 on unit A shown after " + std::to_string(s2) + " s of audio");
    }

    std::printf("6. the hardware panel\n");
    if (want(6)) {
        Params p(t.info);
        kit::Host* h = nullptr;
        render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &h);
        std::unique_ptr<kit::Host> host(h);
        run_audio(*host, 0.3);
        auto ps = host->panel();
        check(ps.alpha.substr(0, 16) == "Bloom      Room ", "the LCD: [" + ps.alpha + "]");
        check(ps.digits.size() == 2 && ps.digits[0] == 0x06 && ps.digits[1] == 0x66, "the digits show 1 4");
        press(*host, {dp4plug::KeyRight});
        run_audio(*host, 0.3);
        const std::string next = host->panel().alpha;
        press(*host, {dp4plug::KeySelect});
        run_audio(*host, 3.0);
        check(next.substr(0, 16) == "Kik Snr  Toms   " && host->panel().alpha.substr(0, 16) == "Kik Snr  Toms   ",
              ">: [" + next + "], SELECT: [" + host->panel().alpha + "]");
        check(adopt(*host, p) && std::lround(p.v[PConfig].load()) == 15, "adopted as the configuration parameter: 15");
        host->sync();
        run_audio(*host, 1.0);
        check(host->readouts().param[PConfig] == "15 Kik Snr Toms" && host->readouts().status.empty(),
              "and not loaded again: [" + host->readouts().param[PConfig] + "]");
        // the LCD's line 1 as the dropdowns name a preset: trailing spaces gone, runs of spaces one
        auto lcd_name = [](const std::string& a) {
            std::string o;
            for (char ch : a.substr(0, 16))
                if (ch != ' ' || (!o.empty() && o.back() != ' ')) o += ch;
            while (!o.empty() && o.back() == ' ') o.pop_back();
            return o;
        };
        auto list_name = [](const kit::Readouts& r, int prm, int v) {
            const auto* c = r.choices && r.choices->size() > size_t(prm) ? &(*r.choices)[size_t(prm)] : nullptr;
            return c && v + 1 >= 0 && v + 1 < int(c->names.size()) ? c->names[size_t(v + 1)] : std::string("?");
        };
        // unit A, the data knob down two presets, SELECT: another preset on unit A from the panel. Once the keys are
        // quiet the unit's struct names it (Engine::adopt_panel): the host adopts it as Preset A, the readout and the
        // dropdown name it, and nothing is loaded again
        press(*host, {dp4plug::KeyA});
        press(*host, {dp4plug::KeyKnobDown, dp4plug::KeyKnobDown});
        run_audio(*host, 0.5);
        const std::string pick = host->panel().alpha;
        press(*host, {dp4plug::KeySelect});
        run_audio(*host, 3.0);
        const std::string loaded = host->panel().alpha;
        const bool took = adopt(*host, p);
        const int pa = int(std::lround(p.v[PPresetA].load()));
        host->sync();
        run_audio(*host, 1.0);
        const kit::Readouts ra = host->readouts();
        const std::string want_a = list_name(ra, PPresetA, pa);
        check(pick.substr(16, 2) == "A:" && took && pa >= 0 && ra.param[PPresetA] == want_a && want_a.size() > 3 &&
                  want_a.substr(3) == lcd_name(loaded) && ra.param[PConfig] == "15 Kik Snr Toms" && ra.status.empty() &&
                  host->panel().alpha == loaded,
              "A, knob down 2: [" + pick + "], SELECT: [" + loaded + "]; adopted as Preset A " + std::to_string(pa) + ", readout [" +
                  ra.param[PPresetA] + "] = its dropdown name [" + want_a + "] = the LCD's; configuration [" + ra.param[PConfig] +
                  "]; not loaded again (status [" + ra.status + "], LCD [" + host->panel().alpha + "])");
        // the rest the panel sets that has a host parameter: unit A's key again bypasses it, adopted as Bypass A
        press(*host, {dp4plug::KeyA});
        run_audio(*host, 1.5);
        if (host->readouts().param[PBypassA] == " ") press(*host, {dp4plug::KeyA}), run_audio(*host, 1.5);
        const bool byp_took = adopt(*host, p) && p.v[PBypassA].load() > 0.5f;
        host->sync();
        run_audio(*host, 1.0);
        const kit::Readouts rb = host->readouts();
        check(byp_took && rb.param[PBypassA] != " " && rb.param[PPresetA] == want_a && rb.status.empty(),
              "A's key again: bypassed on the panel, adopted as Bypass A (readout [" + rb.param[PBypassA] + "]), Preset A still [" +
                  rb.param[PPresetA] + "]");
        // a session saved now and opened in a fresh instance: the host's values (configuration, Preset A and Bypass A
        // all adopted from the panel) and the machine state. Nothing loads: the restored unit runs the preset chosen
        // on the panel (its struct says so, and its parameters read as on an instance that loaded that preset from
        // the host), still bypassed
        {
            run_audio(*host, 0.6);
            const std::string saved = host->machine_state();
            std::string err;
            Params p2(t.info);
            for (size_t i = 0; i < p.v.size(); i++) p2.v[i].store(p.v[i].load());
            auto h2 = std::make_unique<kit::Host>(t, p2.ptrs());
            h2->prepare(48000, 256);
            h2->install(t.boot(roms, saved, &err));
            run_audio(*h2, 0.1);
            const std::string st0 = h2->readouts().status;
            run_audio(*h2, 2.0);
            const kit::Readouts r2 = h2->readouts();
            Params pr(t.info);   // the reference: configuration 15 with that preset on A, from the host
            pr.v[PConfig].store(15.0f);
            pr.v[PPresetA].store(float(pa));
            auto hr = std::make_unique<kit::Host>(t, pr.ptrs());
            hr->prepare(48000, 256);
            hr->install(t.boot(roms, "", &err));
            run_audio(*hr, 2.0);
            const kit::Readouts rr = hr->readouts();
            auto unit_a = [&](const kit::Readouts& r) {
                std::string o;
                for (int k = 0; k < dp4::kSlots; k++) {
                    const size_t i = size_t(param("slotA01") + k);
                    o += r.label[i] + "=" + r.param[i] + ";";
                }
                return o;
            };
            // the OS's own record of what unit A runs, in the restored battery RAM: struct +$02 the preset, +$03 kind 0 (1U)
            dp4::Engine e;
            const bool booted = e.boot(roms.bytes(0), roms.bytes(1), saved);
            std::vector<uint8_t> ram(static_cast<size_t>(dp4::Engine::kBattery));
            dp4::Loaded l;
            e.ram(ram.data(), &l);
            const int s_num = ram[size_t(0x510f - 0x4000)], s_kind = ram[size_t(0x5110 - 0x4000)];
            const bool same = unit_a(r2) == unit_a(rr) && !unit_a(rr).empty();
            check(booted && st0.empty() && r2.status.empty() && r2.param[PPresetA] == want_a && r2.param[PConfig] == "15 Kik Snr Toms" &&
                      r2.param[PBypassA] == rb.param[PBypassA] && s_num == pa && s_kind == 0 && l.config == 15 && l.preset[0] == pa && same,
                  "state() saved, a fresh instance restored with the adopted values: configuration [" + r2.param[PConfig] + "], Preset A [" +
                      r2.param[PPresetA] + "], Bypass A [" + r2.param[PBypassA] + "], status [" + st0 + "] then [" + r2.status +
                      "] (nothing loaded); unit A's struct: preset " + std::to_string(s_num) + " kind " + std::to_string(s_kind) +
                      ", the trailer: configuration " + std::to_string(l.config) + " Preset A " + std::to_string(l.preset[0]) +
                      "; unit A's parameters " + (same ? "as" : "NOT as") + " on an instance that loaded it from the host (" +
                      r2.param[size_t(param("slotA01"))] + ", " + rr.label[size_t(param("slotA03"))] + " " + r2.param[size_t(param("slotA03"))] + ")");
        }
        // the kit's own form of it on a fresh instance: configuration 14, whose unit A takes 2U presets
        fails += run_panel_adopt_check(t, roms, {dp4plug::KeyA, dp4plug::KeyKnobDown, dp4plug::KeyKnobDown, dp4plug::KeySelect}, PPresetA, 3.0);
        // the review's sequence (unit C, the knob up): configuration 43, unit C's key, the knob up three, SELECT. The
        // host is offered Preset C as the panel's pick; a session saved then (the host's parameters, then the machine
        // state, as Processor::setStateInformation reopens it) runs that preset on C; the host can still move it after
        {
            std::string err;
            auto open = [&](Params& pp, const std::string& st) {
                auto hh = std::make_unique<kit::Host>(t, pp.ptrs());
                hh->prepare(48000, 512);
                hh->install(t.boot(roms, st, &err));
                hh->sync();
                return hh;
            };
            Params pc(t.info);
            pc.v[PConfig].store(43.0f);
            auto hc = open(pc, "");
            run_audio(*hc, 6.0);
            adopt(*hc, pc);
            run_audio(*hc, 1.0);
            press(*hc, {dp4plug::KeyC});
            press(*hc, {dp4plug::KeyKnobUp, dp4plug::KeyKnobUp, dp4plug::KeyKnobUp});
            run_audio(*hc, 0.5);
            const std::string pick_c = hc->panel().alpha;
            press(*hc, {dp4plug::KeySelect});
            run_audio(*hc, 3.0);
            const std::string loaded_c = hc->panel().alpha;
            const bool offered = adopt(*hc, pc);
            run_audio(*hc, 1.0);
            const int vc = int(std::lround(pc.v[PPresetC].load()));
            const kit::Readouts rc = hc->readouts();
            const std::string want_c = list_name(rc, PPresetC, vc);
            check(pick_c.substr(16, 2) == "C:" && offered && vc >= 0 && rc.param[PPresetC] == want_c && want_c.size() > 3 &&
                      want_c.substr(3) == lcd_name(loaded_c) && rc.param[PConfig] == "43 4 Mono Reverbs" && rc.status.empty(),
                  "config 43, C, knob up 3: [" + pick_c + "], SELECT: [" + loaded_c + "]; offered as Preset C " + std::to_string(vc) +
                      ", readout [" + rc.param[PPresetC] + "] = its dropdown name = the LCD's");
            const std::string st = hc->machine_state();
            Params qc(t.info);
            for (size_t i = 0; i < qc.v.size(); i++) qc.v[i].store(pc.v[i].load());
            auto gc = open(qc, st);
            run_audio(*gc, 6.0);
            adopt(*gc, qc);
            run_audio(*gc, 1.0);
            const kit::Readouts rg = gc->readouts();
            // the reference: configuration 43 with that preset on C, from the host; unit C's slots must read the same
            Params pr(t.info);
            pr.v[PConfig].store(43.0f);
            pr.v[PPresetC].store(float(vc));
            auto hr = open(pr, "");
            run_audio(*hr, 6.0);
            const kit::Readouts rr = hr->readouts();
            auto unit_c = [&](const kit::Readouts& r) {
                std::string o;
                for (int k = 0; k < dp4::kSlots; k++) {
                    const size_t i = size_t(param("slotC01") + k);
                    o += r.label[i] + "=" + r.param[i] + ";";
                }
                return o;
            };
            const bool same = unit_c(rg) == unit_c(rr) && !unit_c(rr).empty();
            // unit C's struct in the saved battery RAM: $510D + 2*$3C, +$02 the preset, +$03 kind 0 (1U)
            dp4::Engine e;
            const bool booted = e.boot(roms.bytes(0), roms.bytes(1), st);
            std::vector<uint8_t> ram(static_cast<size_t>(dp4::Engine::kBattery));
            dp4::Loaded l;
            e.ram(ram.data(), &l);
            const int s_num = ram[size_t(0x5187 - 0x4000)], s_kind = ram[size_t(0x5188 - 0x4000)];
            check(booted && rg.param[PPresetC] == want_c && std::lround(qc.v[PPresetC].load()) == vc && rg.param[PConfig] == rc.param[PConfig] &&
                      gc->panel().alpha == loaded_c && rg.status.empty() && s_num == vc && s_kind == 0 && l.config == 43 && l.preset[2] == vc && same,
                  "that session reopened: Preset C [" + rg.param[PPresetC] + "], LCD [" + gc->panel().alpha + "], unit C's struct: preset " +
                      std::to_string(s_num) + " kind " + std::to_string(s_kind) + ", the trailer: configuration " + std::to_string(l.config) +
                      " Preset C " + std::to_string(l.preset[2]) + "; unit C's parameters " + (same ? "as" : "NOT as") +
                      " on an instance that loaded it from the host (" + rg.label[size_t(param("slotC01"))] + " " + rg.param[size_t(param("slotC01"))] + ")");
            qc.v[PPresetC].store(10.0f);
            gc->sync();
            run_audio(*gc, 4.0);
            const std::string r10 = gc->readouts().param[PPresetC];
            check(r10 == list_name(gc->readouts(), PPresetC, 10) && r10.rfind("10 ", 0) == 0 && gc->panel().alpha.substr(0, 16) != loaded_c.substr(0, 16),
                  "and the host sets Preset C 10 after it: [" + r10 + "], LCD [" + gc->panel().alpha + "]");
        }
        // a load the unit's own MIDI settings turn into another program: unit A's Program Change Map on (the SYSTEM
        // pages' "Program Change Map": $49C4 + slot on, entry n at $49D3 + slot * $80 + n), entry 33 = preset 5, in a
        // session's battery RAM. The host's Preset A 33 loads 5 there: Preset A comes back as 5 with its readout
        // (Engine::check_records), the status names the map, asking for 33 again loads nothing, and a state() round
        // trip keeps 5
        {
            std::string err;
            auto open = [&](Params& pp, const std::string& st) {
                auto hh = std::make_unique<kit::Host>(t, pp.ptrs());
                hh->prepare(48000, 512);
                hh->install(t.boot(roms, st, &err));
                hh->sync();
                return hh;
            };
            Params pm(t.info);
            pm.v[PConfig].store(43.0f);
            auto h0 = open(pm, "");
            run_audio(*h0, 6.0);
            std::string st = h0->machine_state();
            st[size_t(0x49c4 - 0x4000)] = 1;
            st[size_t(0x49d3 - 0x4000 + 33)] = 5;
            auto hm = open(pm, st);
            run_audio(*hm, 6.0);
            const std::string st1 = hm->machine_state();
            const bool map_on = st1[size_t(0x49c4 - 0x4000)] == 1 && st1[size_t(0x49d3 - 0x4000 + 33)] == 5;
            pm.v[PPresetA].store(33.0f);
            hm->sync();
            run_audio(*hm, 5.0);
            const bool took = adopt(*hm, pm);
            run_audio(*hm, 1.0);
            const kit::Readouts rm = hm->readouts();
            const int va = int(std::lround(pm.v[PPresetA].load()));
            const std::string want5 = list_name(rm, PPresetA, 5);
            check(map_on && took && va == 5 && rm.param[PPresetA] == want5 && want5.rfind("05 ", 0) == 0 && want5.substr(3) == lcd_name(hm->panel().alpha) &&
                      rm.status.find("Program Change Map") != std::string::npos && rm.status.find("05 for 33") != std::string::npos,
                  "unit A's Program Change Map on in the battery RAM (" + std::string(map_on ? "kept by the boot" : "NOT kept by the boot") +
                      "), entry 33 = 5; the host sets Preset A 33: adopted as Preset A " + std::to_string(va) + ", readout [" + rm.param[PPresetA] +
                      "], LCD [" + hm->panel().alpha + "], status [" + rm.status + "]");
            // the host asks for 33 again before anything else: offered 5 again, nothing loaded
            pm.v[PPresetA].store(33.0f);
            hm->sync();
            run_audio(*hm, 0.3);
            const std::string busy = hm->readouts().status;
            run_audio(*hm, 1.0);
            const bool took2 = adopt(*hm, pm);
            run_audio(*hm, 0.5);
            check(busy.find("loading") == std::string::npos && took2 && std::lround(pm.v[PPresetA].load()) == 5 &&
                      hm->readouts().param[PPresetA] == want5,
                  "Preset A 33 asked again: status [" + busy + "] (not loaded again), adopted as " + std::to_string(std::lround(pm.v[PPresetA].load())) +
                      " [" + hm->readouts().param[PPresetA] + "]");
            run_audio(*hm, 0.6);
            const std::string st2 = hm->machine_state();
            Params pr(t.info);
            for (size_t i = 0; i < pr.v.size(); i++) pr.v[i].store(pm.v[i].load());
            auto hr = open(pr, st2);
            run_audio(*hr, 6.0);
            const kit::Readouts rr = hr->readouts();
            const int s_num = uint8_t(st2[size_t(0x510f - 0x4000)]), s_kind = uint8_t(st2[size_t(0x5110 - 0x4000)]);
            const int trailer_a = int8_t(st2[size_t(dp4::Engine::kBattery + 6)]);
            check(rr.param[PPresetA] == want5 && rr.status.empty() && s_num == 5 && s_kind == 0 && trailer_a == 5 &&
                      hr->panel().alpha == hm->panel().alpha,
                  "state() saved and reopened: Preset A [" + rr.param[PPresetA] + "], status [" + rr.status + "] (nothing loaded), unit A's struct: preset " +
                      std::to_string(s_num) + " kind " + std::to_string(s_kind) + ", the trailer's Preset A " + std::to_string(trailer_a) + ", LCD [" +
                      hr->panel().alpha + "]");
        }
        // the host's next setting loads what differs: preset B 4; unit A keeps the preset adopted from the panel
        p.v[PPresetB].store(4.0f);
        host->sync();
        run_audio(*host, 5.0);
        check(host->readouts().param[PPresetA] == want_a && host->readouts().param[PPresetB] == "04 Slam Plate",
              "the host sets preset B 4: A [" + host->readouts().param[PPresetA] + "], B [" + host->readouts().param[PPresetB] + "]");
        // the battery RAM as the session's machine state
        run_audio(*host, 0.6);
        std::string err;
        const std::string state = host->machine_state();
        check(state.size() == kState, "machine state = the 32 KB battery RAM and the driver's trailer");
        auto m2 = t.boot(roms, state, &err);
        check(m2 != nullptr, "boots from that state");
        if (m2) {
            m2->prepare(48000, 512);
            check(m2->readouts().panel.rfind("Kik Snr  Toms", 0) == 0 || m2->readouts().panel.rfind("Slam Plate", 0) == 0,
                  "after a reboot with that state: [" + m2->readouts().panel + "]");
            // the Signal/Peak LEDs, lit by the gate array from the converters' codes (Engine::take_level_leds), read from
            // the machine itself (a host's worker would take them in between): a sine on input 1, input 2 silent. Inputs
            // 3/4 are inputs 1/2 again (the default "Inputs 3/4": inputs 1/2), so input 3 lights as input 1. Green is lit
            // while a code reaches -30 dB, so its brightness is the sine's share of samples over that (1 - 2/pi asin(th/A));
            // yellow and red stay lit their RC hold (1.46 / 2.46 ms) after a code reaches -12 / -6 dB: at 382 Hz (half
            // cycles of 1.3 ms) they never go out, at 50 Hz (10 ms) each half cycle adds the hold to the share over
            auto share = [](double a, int j) {
                const double th = double(dp4::Engine::kLevelCode[j]) / 32768.0;
                return a > th ? 1.0 - 2.0 / M_PI * std::asin(th / a) : 0.0;
            };
            auto hold = [](int j) { return double(dp4::Engine::kLevelHold[j] - 1) / dp4::kFs; };
            std::string lv;
            bool lv_ok = true;
            const struct { double hz, amp; } steps[6] = {{382, 0.0}, {382, 0.1}, {382, 0.35}, {382, 0.7}, {50, 0.35}, {50, 0.7}};
            std::vector<float> sl(240), zr(240, 0.0f), ol(240), orr(240);
            const float* io[2] = {sl.data(), zr.data()};
            long n = 0;
            for (const auto& st : steps) {
                (void)m2->panel();   // what was lit so far taken
                for (int b = 0; b < 40; b++, n += 240) {   // 0.2 s: 20 half cycles at 50 Hz
                    for (int i = 0; i < 240; i++) sl[size_t(i)] = float(st.amp * std::sin(2.0 * M_PI * st.hz * double(n + i) / 48000.0));
                    m2->process(io, ol.data(), orr.data(), 240);
                }
                const kit::PanelState ps = m2->panel();
                auto at = [&](int j) { return ps.leds.size() > size_t(dp4plug::LedLevel + j) ? int(ps.leds[size_t(dp4plug::LedLevel + j)]) : -1; };
                char b[160];
                std::snprintf(b, sizeof b, "%g Hz %s: %d %d %d (want", st.hz,
                              st.amp > 0 ? (std::to_string(int(std::lround(20.0 * std::log10(st.amp)))) + " dB").c_str() : "silence", at(0), at(1), at(2));
                std::string w = b;
                for (int j = 0; j < 3; j++) {
                    // the share lit: over the threshold, plus the hold per half cycle where the gaps are longer than it
                    const double half = 0.5 / st.hz, over = share(st.amp, j);
                    const double lit = over <= 0 ? 0.0 : std::min(1.0, over + std::min(hold(j), half * (1.0 - over)) / half);
                    const int want = int(std::lround(255.0 * lit));
                    lv_ok = lv_ok && std::abs(at(j) - want) <= 6 && at(6 + j) == at(j) && at(3 + j) == 0 && at(9 + j) == 0;
                    w += " " + std::to_string(want);
                }
                lv += (lv.empty() ? "" : "; ") + w + ")";
                lv_ok = lv_ok && ps.leds.size() == size_t(dp4plug::kLeds);
            }
            check(lv_ok, "input 1's Signal/Peak LEDs, brightness green yellow red: " + lv + "; within 6; input 3 the same, inputs 2 and 4 dark");
        }
    }

    std::printf("7. the analog model switch\n");
    if (want(7)) {
        // the dry setting (config 43, 1U 99 "No Effect" on every unit). mode 0: no stage (the converters alone,
        // not delayed), 1: the stage switched off, 2: on. flip: on from 0.25 s to 0.5 s, off again after.
        const int kLen = 48000;
        std::vector<float> imp(size_t(kLen), 0.0f), noise(size_t(kLen), 0.0f);
        imp[2000] = 0.25f;
        uint32_t x = 7;
        for (auto& v : noise) x = x * 1664525u + 1013904223u, v = 0.1f * (float(x >> 8) / 8388608.0f - 1.0f);
        auto run = [&](int mode, bool flip, const std::vector<float>& in, long* lat, long* allocs) {
            dp4::Engine e;
            dp4::AnalogModel a;
            a.set_on(mode == 2);
            if (mode > 0) e.set_analog(&a);
            e.boot(roms.bytes(0), roms.bytes(1), "");
            e.prepare(48000, 512);
            dp4::Target tg;
            tg.config = 43;
            for (int u = 0; u < 4; u++) tg.preset[u] = 99;
            e.set_target(tg);
            e.run_until_idle();
            *lat = e.latency();
            Run o{std::vector<float>(size_t(kLen)), std::vector<float>(size_t(kLen))};
            const long before = allocations.load();
            counting = true;
            for (int k = 0; k < kLen; k += 512) {
                if (flip) a.set_on(k >= 12000 && k < 24000);
                const int n = std::min(512, kLen - k);
                const float* ins[2] = {in.data() + k, in.data() + k};
                e.process(ins, o.l.data() + k, o.r.data() + k, n);
            }
            counting = false;
            *allocs = allocations.load() - before;
            return o;
        };
        long lat0 = 0, lat1 = 0, lat2 = 0, lat3 = 0, al0 = 0, al1 = 0, al2 = 0, al3 = 0, al4 = 0, latn = 0;
        const Run plain = run(0, false, imp, &lat0, &al0), off = run(1, false, imp, &lat1, &al1), on = run(2, false, imp, &lat2, &al2);
        const Run off_n = run(1, false, noise, &latn, &al3), flip_n = run(1, true, noise, &lat3, &al4);
        auto at_peak = [](const std::vector<float>& v) {
            size_t m = 0;
            for (size_t i = 0; i < v.size(); i++)
                if (std::fabs(v[i]) > std::fabs(v[m])) m = i;
            return long(m);
        };
        auto energy = [](const std::vector<float>& v) {
            double e = 0;
            for (float y : v) e += double(y) * double(y);
            return e;
        };
        // the impulse response's level at f, from the output's 8192 samples after the impulse
        auto level_db = [](const std::vector<float>& v, double f) {
            double re = 0, im = 0;
            for (int i = 0; i < 8192; i++) {
                const double w = 2.0 * M_PI * f * double(i) / 48000.0;
                re += double(v[size_t(2000 + i)]) * std::cos(w), im -= double(v[size_t(2000 + i)]) * std::sin(w);
            }
            return 10.0 * std::log10(re * re + im * im + 1e-30);
        };
        const long want = std::lround(65.14 * 48000.0 / dp4::kFs);
        check(lat1 == lat2 && lat2 - lat0 == want,
              "the latency told, off and on: " + std::to_string(lat1) + " and " + std::to_string(lat2) + " host samples (" +
                  std::to_string(lat0) + " with no model, +" + std::to_string(want) + ": the model's 65.14 machine samples)");
        const long p0 = at_peak(plain.l), p1 = at_peak(off.l), p2 = at_peak(on.l);
        const double shift = 65.0 * 48000.0 / dp4::kFs, de = 10.0 * std::log10(energy(off.l) / energy(plain.l));
        check(std::fabs(double(p1 - p0) - shift) <= 1.0 && std::fabs(de) < 0.1,
              "off: the converters alone, delayed: the impulse peaks " + std::to_string(p1 - p0) + " host samples later than with no "
              "model (65 machine samples = " + std::to_string(shift).substr(0, 5) + "), energy " + std::to_string(de).substr(0, 6) + " dB");
        check(std::labs(p2 - p1) <= 2, "on: the impulse peaks within 2 samples of off (" + std::to_string(p2 - p1) + ")");
        std::string resp;
        double d1k = 0;
        for (double f : {100.0, 1000.0, 5000.0, 10000.0, 14000.0, 16000.0, 17000.0}) {
            const double d = level_db(on.l, f) - level_db(off.l, f);
            if (f == 1000.0) d1k = d;
            char b[48];
            std::snprintf(b, sizeof b, "%s%g kHz %+.2f", resp.empty() ? "" : ", ", f / 1000.0, d);
            resp += b;
        }
        bool differs = false, finite = true;
        for (size_t i = 0; i < on.l.size(); i++) differs = differs || on.l[i] != off.l[i], finite = finite && std::isfinite(on.l[i]);
        check(finite && differs && std::fabs(d1k) < 0.5, "on against off, dB: " + resp + " (midband the same, within 0.5 dB)");
        float after = 0;
        for (size_t i = 28800; i < size_t(kLen); i++) after = std::max(after, std::fabs(flip_n.l[i] - off_n.l[i]));
        check(after == 0.0f && lat3 == latn,
              "switched on at 0.25 s and off at 0.5 s while running: from 0.6 s the output is the off run's, sample for "
              "sample (largest difference " + std::to_string(after) + ")");
        check(al0 + al1 + al2 + al3 + al4 == 0, "no allocation on the audio thread, off, on or switching (" +
                                                    std::to_string(al0 + al1 + al2 + al3 + al4) + ")");
        // through the plugin: the switch's row is shown, and the host's latency does not move with it
        long hl[2] = {0, 0};
        std::string row[2];
        for (int on_ = 0; on_ < 2; on_++) {
            kit_test::Params pp(t.info);
            pp.v[size_t(param("analog"))].store(float(on_));
            auto h = std::make_unique<kit::Host>(t, pp.ptrs());
            std::string err;
            h->prepare(48000, 512);
            h->install(t.boot(roms, "", &err));
            std::vector<float> z(512, 0.0f), ol(512), orr(512);
            for (int k = 0; k < 40; k++) {
                const float* ins[2] = {z.data(), z.data()};
                h->process(ins, ol.data(), orr.data(), 512);
            }
            h->refresh_readouts();
            hl[on_] = h->latency();
            row[on_] = h->readouts().param[size_t(param("analog"))];
        }
        check(hl[0] == hl[1] && hl[0] > 0 && row[0] == " " && row[1] == " ",
              "the plugin's Analog model switch: shown, and the latency the host is told " + std::to_string(hl[0]) + " off, " +
                  std::to_string(hl[1]) + " on");
    }

    std::printf("8. the preset menu, the units' parameters, bypass and levels\n");
    if (want(8)) {
        const int a03 = param("slotA03"), b01 = param("slotB01"), byA = param("bypassA"), byB = param("bypassB"), moA = param("modeA");
        auto host_at = [&](Params& p, const std::string& state = "") {
            auto h = std::make_unique<kit::Host>(t, p.ptrs());
            std::string err;
            h->prepare(48000, 512);
            h->install(t.boot(roms, state, &err));
            return h;
        };
        long audio_allocs = 0;
        // audio with allocation counted on this (the audio) thread only: the host's control calls are not
        auto audio = [&](kit::Host& h, double seconds, const std::vector<float>* in = nullptr, Run* out = nullptr) {
            const int total = int(seconds * 48000);
            std::vector<float> z(512, 0.0f), ol(512), orr(512);
            if (out) out->l.assign(size_t(total), 0.0f), out->r.assign(size_t(total), 0.0f);
            for (int a = 0; a < total; a += 512) {
                const int n = std::min(512, total - a);
                const float* x = in ? in->data() + a : z.data();
                const float* ins[2] = {x, x};
                const long before = allocations.load();
                counting = true;
                h.process(ins, out ? out->l.data() + a : ol.data(), out ? out->r.data() + a : orr.data(), n);
                counting = false;
                audio_allocs += allocations.load() - before;
            }
            h.refresh_readouts();
            h.refresh_panel();
        };
        // audio until the readout of `prm` satisfies `ok`, at most `most` seconds; the seconds it took or -1
        auto until = [&](kit::Host& h, int prm, auto ok, double most = 6.0) {
            for (int k = 0; k < int(most / 0.05); k++) {
                audio(h, 0.05);
                auto r = h.readouts();
                if (ok(r.param[size_t(prm)]) && r.status.empty()) return (k + 1) * 0.05;
            }
            return -1.0;
        };
        auto impulse = [&](kit::Host& h, double seconds) {
            std::vector<float> in(size_t(seconds * 48000), 0.0f);
            in[100] = 0.5f;
            Run o;
            audio(h, seconds, &in, &o);
            return o;
        };
        auto rms = [](const std::vector<float>& x, size_t from, size_t to) {
            double e = 0;
            for (size_t i = from; i < to && i < x.size(); i++) e += double(x[i]) * x[i];
            return std::sqrt(e / double(std::max<size_t>(1, std::min(to, x.size()) - from)));
        };
        std::vector<float> noise(size_t(48000 * 2), 0.0f);
        {
            uint32_t x = 7;
            for (auto& v : noise) x = x * 1664525u + 1013904223u, v = 0.1f * (float(x >> 8) / 8388608.0f - 1.0f);
        }

        auto slot = [&](int u, int k) {
            char id[8];
            std::snprintf(id, sizeof id, "slot%c%02d", 'A' + u, k + 1);
            return param(id);
        };
        // the slots of all four units, labels and readouts, as one string
        auto slots_of = [&](const kit::Readouts& r) {
            std::string o;
            for (int u = 0; u < 4; u++)
                for (int k = 0; k < dp4::kSlots; k++) {
                    const size_t i = size_t(slot(u, k));
                    o += (i < r.label.size() ? r.label[i] : "?") + "=" + r.param[i] + ";";
                }
            return o;
        };

        int pick_preset = -1, pick_k = -1;   // a 1U preset whose unit A has a list on slot pick_k (for the live pick)
        // The slots per preset: every factory 1U preset (50-99, config 43's unit A, and a few on unit D), some
        // 2U (config 51, units A and C) and 4U (config 50, unit A). Each slot up to the last field before the
        // algorithm's modulation pages is named as the catalog names the field (built here on its own from the
        // OS's tables) and reads the value as the OS's page prints it (GainChange, a meter, reads "": hidden);
        // the slots after it, and those of a unit ganged into the unit before it (no fields of its own), are
        // hidden (readout ""). Every unit with fields has its slots, whether or not it takes the preset. Each
        // word of a name is on the field's own page.
        {
            std::string err;
            auto m = t.boot(roms, "", &err);
            const std::vector<uint8_t> os = roms.bytes(0), data = roms.bytes(1);
            dp4::PageReader pr(os.data(), data.data());
            dp4::Catalog cat;
            const std::string st0 = m ? m->state() : std::string();
            const bool built = m && st0.size() == kState && cat.build(pr, reinterpret_cast<const uint8_t*>(st0.data()));
            struct Case {
                int config, unit, preset;
            };
            std::vector<Case> cases;
            for (int n = 50; n < 100; n++) cases.push_back({43, 0, n});
            for (int n : {50, 63, 77, 99}) cases.push_back({43, 3, n});
            for (int n = 50; n < 100; n += 7) cases.push_back({51, 0, n}), cases.push_back({51, 2, n + 3 < 100 ? n + 3 : 50});
            for (int n = 50; n < 100; n += 6) cases.push_back({50, 0, n});
            int units = 0, named = 0, hidden = 0, bad = 0, meters = 0;
            size_t longest_label = 0, longest_value = 0;
            std::string first_bad, ll, lv;
            // lists: a slot is one when the test's own drawing prints a word (not a number, with or without a
            // unit) at every value of its range
            int list_slots = 0, list_bad = 0, io_bad = 0;
            std::set<std::pair<int, int>> lists_seen;   // (algorithm, field)
            std::string first_list_bad, first_io_bad;
            auto word = [](const char* x) {
                while (*x == ' ') x++;
                if (*x == '+' || *x == '-') x++;
                while (*x == ' ') x++;
                return *x && !std::isdigit(static_cast<unsigned char>(*x)) && *x != '.';
            };
            auto squash = [](const char* x) {
                std::string o;
                for (; *x; x++)
                    if (*x != ' ' && *x != '|') o += char(std::tolower(static_cast<unsigned char>(*x)));
                return o;
            };
            for (const Case& c : cases) {
                if (!built) break;
                std::vector<float> v(t.info.params.size());
                for (size_t i = 0; i < v.size(); i++) v[i] = t.info.params[i].def;
                v[0] = float(c.config);
                v[size_t(1 + c.unit)] = float(c.preset);
                m->set_params(v);
                const kit::Readouts r = m->readouts();
                const std::string st = m->state();
                pr.load(reinterpret_cast<const uint8_t*>(st.data()));
                char what[64];
                std::snprintf(what, sizeof what, "config %d unit %c preset %d", c.config, 'A' + c.unit, c.preset);
                // the I/O rows: outputs always shown; inputs 3/4 only with the separate-sources routing ($4978 = 2);
                // with the defaults (the host's pair on inputs 3/4 too, outputs 1/2 and 3/4) the level rows of inputs
                // 1/2 and outputs 1/2 always, inputs 3/4 with that routing, outputs 3/4 except in 4U (arrangements 0, 5)
                {
                    const int sel = static_cast<uint8_t>(st[size_t(0x4978 - 0x4000)]);
                    const int arr = dp4::Catalog::config_arrangement(reinterpret_cast<const uint8_t*>(st.data()), data.data(), c.config);
                    const bool four_u = arr == 0 || arr == 5;
                    const std::string want34 = sel == 2 ? " " : "";
                    const bool known = (c.config != 43 || sel == 2) && (c.config != 50 || sel != 2) && (c.config != 50 || four_u);
                    bool levels_ok = true;
                    for (int k = 0; k < 4; k++) {
                        levels_ok = levels_ok && r.param[size_t(PInput1 + k)].empty() == (k >= 2 && sel != 2);
                        levels_ok = levels_ok && r.param[size_t(POutput1 + k)].empty() == (k >= 2 && four_u);
                    }
                    if (r.param[PInputs34] != want34 || r.param[POutputs] != " " || !known || !levels_ok) {
                        if (!io_bad++)
                            first_io_bad = std::string(what) + ": select " + std::to_string(sel) + ", inputs 3/4 [" + r.param[PInputs34] +
                                           "], outputs [" + r.param[POutputs] + "], levels in [" + r.param[PInput1] + "|" +
                                           r.param[PInput3] + "] out [" + r.param[POutput1] + "|" + r.param[POutput3] + "]";
                    }
                }
                for (int u = 0; u < 4; u++) {
                    const auto un = pr.unit(u);
                    const dp4::Catalog::Algorithm* al = un.ok && un.last > 0 ? cat.algorithm(un.algorithm) : nullptr;
                    units += al != nullptr;
                    for (int k = 0; k < dp4::kSlots; k++) {
                        const size_t i = size_t(slot(u, k));
                        std::string want_label, want_value, why;
                        dp4::PageReader::Field f;
                        bool want_meter = false;   // GainChange: the readout is the OS's dB text for the meter now
                        if (al && k + 1 <= un.last && k + 1 <= al->before_modulation() && pr.field(u, k + 1, &f)) {
                            want_label = al->field[k + 1].label;
                            want_meter = f.read_only && pr.is_meter(u, k + 1);
                            want_value = want_meter ? "(a meter: [+-]NNdB)" : f.read_only ? "" : f.reading[0] ? f.reading : " ";
                            const std::string page = squash(f.lcd);
                            size_t a = 0;
                            while (a < want_label.size()) {
                                size_t b = want_label.find(' ', a);
                                if (b == std::string::npos) b = want_label.size();
                                const std::string w = want_label.substr(a, b - a);
                                const bool digits = w.find_first_not_of("0123456789") == std::string::npos;
                                if (!w.empty() && w[0] != '(' && !digits && page.find(squash(w.c_str())) == std::string::npos)
                                    why = " (\"" + w + "\" not on its page [" + f.lcd + "])";
                                a = b + 1;
                            }
                            named++;
                            if (want_label.size() > longest_label) longest_label = want_label.size(), ll = want_label;
                            if (!want_meter && want_value.size() > longest_value) longest_value = want_value.size(), lv = want_value;
                        } else {
                            hidden++;
                        }
                        // lists: the names == the drawer's texts over the range; each name's value lands on its raw;
                        // the readout is the name for the value held
                        const kit::Readouts::Choice* ch = r.choices && i < r.choices->size() ? &(*r.choices)[i] : nullptr;
                        const bool has_list = ch && !ch->names.empty();
                        bool is_list = false;
                        std::vector<std::string> texts;
                        if (!want_label.empty() && !f.read_only && f.max > f.min && f.max - f.min < 64) {
                            is_list = true;
                            for (int x = f.min; x <= f.max; x++) {
                                pr.set_value(u, k + 1, x);
                                dp4::PageReader::Field g;
                                pr.field(u, k + 1, &g);
                                texts.push_back(g.reading);
                                is_list = is_list && word(g.reading);
                            }
                            pr.set_value(u, k + 1, f.value);
                        }
                        std::string list_why;
                        if (is_list != has_list) list_why = is_list ? "a list without names" : "names on a slot that is not a list";
                        else if (has_list) {
                            list_slots++;
                            lists_seen.insert({un.algorithm, k + 1});
                            if (ch->names != texts) list_why = "names differ from the drawer's texts";
                            else if (ch->values.size() != ch->names.size()) list_why = "values and names differ in number";
                            else {
                                for (size_t n = 0; n < ch->values.size() && list_why.empty(); n++)
                                    if (std::lround(ch->values[n] * float(f.max - f.min)) != long(n) || (n && ch->values[n] <= ch->values[n - 1]))
                                        list_why = "name " + std::to_string(n) + "'s value " + std::to_string(ch->values[n]) + " is not raw " +
                                                   std::to_string(f.min + int(n));
                                if (list_why.empty() && r.param[i] != ch->names[size_t(f.value - f.min)]) list_why = "the readout is not the name for its value";
                            }
                            if (pick_preset < 0 && c.config == 43 && c.unit == 0 && u == 0 && ch->names.size() >= 3) pick_preset = c.preset, pick_k = k;
                        }
                        if (!list_why.empty() && !list_bad++)
                            first_list_bad = std::string(what) + ", unit " + char('A' + u) + " slot " + std::to_string(k + 1) + " [" + want_label + "]: " + list_why;
                        const std::string got_label = i < r.label.size() ? r.label[i] : "?";
                        const std::string& got = r.param[i];
                        const size_t d = got.find_first_of("0123456789");
                        const bool db_text = got.size() > 2 && got.compare(got.size() - 2, 2, "dB") == 0 && d != std::string::npos && d <= 1 &&
                                             got.find_first_not_of("0123456789", d) == got.size() - 2 && (d == 0 || got[0] == '+' || got[0] == '-');
                        const bool is_meter = ch && ch->meter;
                        meters += is_meter;
                        if (got_label != want_label || is_meter != want_meter || (want_meter ? !db_text : got != want_value) || !why.empty()) {
                            if (!bad++)
                                first_bad = std::string(what) + ", unit " + char('A' + u) + " slot " + std::to_string(k + 1) + ": [" + got_label +
                                            "] [" + r.param[i] + "], the catalog and the page [" + want_label + "] [" + want_value + "]" + why;
                        }
                    }
                }
            }
            // every algorithm, the fields before its modulation pages (one unit's box): each named, no two alike
            // (the kit's soft check asks it of the slots in use; this asks it of every algorithm a unit can run)
            // A name the catalog falls back to ("Field N", catalog.h: a field with no name, title or page to name it
            // by) fails: no row may show it.
            int algs = 0, dup = 0, fallback = 0;
            std::string dups, fallbacks;
            for (int a = 0; built && a < dp4::PageReader::kAlgorithms; a++) {
                const dp4::Catalog::Algorithm* al = cat.algorithm(a);
                if (!al) continue;
                algs++;
                for (int f = 1; f <= al->before_modulation(); f++)
                    if (!std::strncmp(al->field[f].label, "Field ", 6) && !fallback++)
                        fallbacks = std::string(al->name) + " field " + std::to_string(f) + " [" + al->field[f].label + "]";
                for (int f = 1; f <= al->before_modulation(); f++)
                    for (int g = 1; g < f; g++)
                        if (!al->field[f].label[0] || std::strcmp(al->field[f].label, al->field[g].label) == 0) {
                            if (!dup++) dups = std::string(al->name) + " fields " + std::to_string(g) + " and " + std::to_string(f) + " [" + al->field[f].label + "]";
                        }
            }
            check(algs == 62 && dup == 0 && fallback == 0,
                  std::to_string(algs) + " algorithms in the catalog, the fields before the modulation pages: every one named from the OS's "
                  "pages (no \"Field N\" fallback), none alike" + (dup ? " (" + std::to_string(dup) + " alike, first " + dups + ")" : "") +
                      (fallback ? " (" + std::to_string(fallback) + " fallback names, first " + fallbacks + ")" : ""));
            // (the modulation sources, two lists in most algorithms, are not slots: core/SOURCE.md)
            check(built && list_bad == 0 && list_slots > 30 && pick_preset >= 0,
                  std::to_string(list_slots) + " slots are lists (" + std::to_string(lists_seen.size()) + " of the catalog's lists, on the 79 presets): "
                  "their names the drawer's texts over the range, each name's value on its raw, the readout the name for the value held; "
                  "the other slots none" + (list_bad ? "; " + std::to_string(list_bad) + " wrong, first " + first_list_bad : ""));
            check(built && io_bad == 0, "inputs 3/4 shown only with the separate-sources routing ($4978 = 2: config 43 yes, 50 no), outputs always; "
                                        "levels: inputs 1/2 and outputs 1/2 always, inputs 3/4 with that routing, outputs 3/4 except in 4U" +
                                            (io_bad ? "; " + std::to_string(io_bad) + " wrong, first " + first_io_bad : ""));
            check(built && bad == 0 && units > int(cases.size()) && named > 16 * int(cases.size()) / 2,
                  std::to_string(cases.size()) + " presets (50 1U on A, 4 on D, 2U, 4U): " + std::to_string(named) + " slots named as the catalog "
                  "and read as the OS's pages (" + std::to_string(meters) + " of them GainChange, a meter row with a dB text), " + std::to_string(hidden) + " hidden; longest name " + std::to_string(longest_label) + " [" + ll +
                  "], value " + std::to_string(longest_value) + " [" + lv + "]" + (bad ? "; " + std::to_string(bad) + " wrong, first " + first_bad : ""));
        }

        // A list picked as the editor picks it, with audio running: the name's value goes to the slot, the unit
        // takes the raw it stands for, and the readout says the name. The list pointer stays the same while
        // nothing changes (the editor copies the readouts many times a second) and moves with the algorithm.
        if (pick_preset >= 0) {
            Params p(t.info);
            p.v[PConfig].store(43);
            p.v[PPresetA].store(float(pick_preset));
            auto h = host_at(p);
            h->sync();
            audio(*h, 0.5);
            char two[8];
            std::snprintf(two, sizeof two, "%02d ", pick_preset);
            until(*h, PPresetA, [&](const std::string& r) { return r.rfind(two, 0) == 0; });
            audio(*h, 0.3);
            adopt(*h, p);
            const size_t i = size_t(slot(0, pick_k));
            const kit::Readouts r0 = h->readouts();
            audio(*h, 1.2);   // two RAM copies later
            const kit::Readouts r1 = h->readouts();
            const bool same_ptr = r0.choices && r0.choices == r1.choices;
            const kit::Readouts::Choice ch = r1.choices && i < r1.choices->size() ? (*r1.choices)[i] : kit::Readouts::Choice();
            size_t cur = 0;
            while (cur < ch.names.size() && ch.names[cur] != r1.param[i]) cur++;
            const size_t n = ch.names.empty() ? 0 : (cur + 1) % ch.names.size();
            double s = -1;
            int raw = -1, lo = 0;
            if (cur < ch.names.size() && ch.values.size() == ch.names.size()) {
                p.v[i].store(ch.values[n]);
                h->sync();
                s = until(*h, int(i), [&](const std::string& x) { return x == ch.names[n]; });
                const std::string st = h->machine_state();
                const std::vector<uint8_t> os = roms.bytes(0), data = roms.bytes(1);
                dp4::PageReader pr(os.data(), data.data());
                pr.load(reinterpret_cast<const uint8_t*>(st.data()));
                dp4::PageReader::Field f;
                if (pr.field(0, pick_k + 1, &f)) raw = f.value, lo = f.min;
            }
            std::string names;
            for (const auto& x : ch.names) names += (names.empty() ? "" : " | ") + x;
            check(same_ptr && s > 0 && raw == lo + int(n),
                  "1U " + std::to_string(pick_preset) + " on A, " + r1.label[i] + " [" + names + "]: from [" + r1.param[i] + "] to [" +
                      (n < ch.names.size() ? ch.names[n] : "?") + "] (value " + (n < ch.values.size() ? std::to_string(ch.values[n]) : "?") +
                      ") after " + std::to_string(s) + " s, the unit holds raw " + std::to_string(raw) + " (min " + std::to_string(lo) +
                      "); the list pointer " + (same_ptr ? "the same" : "NOT the same") + " across two RAM copies");
            p.v[PPresetA].store(-1);
            h->sync();
            until(*h, PPresetA, [](const std::string& r) { return r == "the configuration's"; });
            const kit::Readouts r2 = h->readouts();
            const bool other = r2.label != r1.label;
            check(other && r2.choices && r2.choices != r1.choices, std::string("back to config 43's own preset (another algorithm on A): ") +
                                                                       (r2.choices != r1.choices ? "a new list pointer" : "the same list pointer"));
        }

        // the menu: names from the unit's tables
        {
            Params p(t.info);
            auto h = host_at(p);
            h->sync();
            const auto ps = h->presets();
            auto name = [&](size_t i) { return i < ps.size() ? ps[i].name : std::string("(none)"); };
            const bool values = ps.size() == 250 && ps[53].values == std::vector<float>{50, 3, -1, -1, -1} &&
                                ps[155].values == std::vector<float>{51, 5, -1, -1, -1} && ps[14].values == std::vector<float>{14, -1, -1, -1, -1};
            check(ps.size() == 250 && name(0) == "00 MonoInVocalSetup" && name(14) == "14 Bloom Room" && name(53) == "4U 03 PhaseFlange Verb" &&
                      name(155) == "2U 05 Horn Verb" && name(157) == "2U 07 Phased Hall" && values,
                  "the preset menu: " + std::to_string(ps.size()) + " (50 configurations, 4U and 2U presets 0-99): [" + name(0) + "] [" +
                      name(14) + "] [" + name(49) + "] [" + name(53) + "] [" + name(100) + "] [" + name(155) + "] [" + name(249) + "]");
            // chosen from the menu as the editor does (the first five parameters), with audio running
            audio(*h, 0.2);   // live: the menu's change comes while audio runs
            const std::string before_menu = slots_of(h->readouts());
            for (int k = 0; k < 5; k++) p.v[size_t(k)].store(ps[53].values[size_t(k)]);
            h->sync();
            // named at once, from the catalog and the records, before the driver has even taken the change
            h->refresh_readouts();
            const kit::Readouts r_at_once = h->readouts();
            const std::string at_once = slots_of(r_at_once);
            const double s = until(*h, PPresetA, [](const std::string& r) { return r == "03 PhaseFlange Verb"; });
            auto r = h->readouts();
            check(s > 0 && r.param[PConfig] == "50 Select 4U Psets" && r.label[size_t(a03)] == "Decay" && r.param[size_t(a03)] == "2.81 sec" &&
                      r.label[size_t(b01)] == "Mix" && !r.param[size_t(b01)].empty() && r.param[PPresetB].empty() && r.param[size_t(byB)] == " " &&
                      r.param[size_t(byA)] == " ",
                  "4U 03 from the menu, after " + std::to_string(s) + " s: [" + r.param[PConfig] + "] [" + r.param[PPresetA] +
                      "], A's parameter 3 [" + r.label[size_t(a03)] + "] [" + r.param[size_t(a03)] + "], B's parameter 1 [" + r.label[size_t(b01)] + "] [" +
                      r.param[size_t(b01)] + "] (B runs an algorithm of its own in the 4U preset, with no preset of its own: Preset B [" +
                      r.param[PPresetB] + "]), bypass A [" + r.param[size_t(byA)] + "] B [" + r.param[size_t(byB)] + "]");
            check(r_at_once.status == "loading..." && at_once == slots_of(r) && at_once != before_menu,
                  "named and read at once, " + std::string(r_at_once.status) + ": all " + std::to_string(4 * dp4::kSlots) + " slots as after the load " +
                      (at_once == slots_of(r) ? "(the same)" : "[" + at_once + "] against [" + slots_of(r) + "]"));
            // the loaded values offered to the host, as the editor adopts them
            audio(*h, 0.3);
            const bool adopted = adopt(*h, p);
            check(adopted && std::fabs(p.v[size_t(a03)].load() - 84.0f / 127.0f) < 1e-4f,
                  "the loaded values adopted: A's parameter 3 = " + std::to_string(p.v[size_t(a03)].load()) + " (84 of 0-127)");
            // and nothing is sent back: the readout stays
            h->sync();
            audio(*h, 0.5);
            check(h->readouts().param[size_t(a03)] == "2.81 sec", "after adopting, still [" + h->readouts().param[size_t(a03)] + "]");
        }

        // the slots follow the preset; a change is heard; bypass; save and restore
        {
            Params p(t.info);
            p.v[PConfig].store(43);
            p.v[PInputs34].store(0);
            p.v[POutputs].store(0);   // outputs 1/2: unit A on the left
            auto h = host_at(p);
            h->sync();
            audio(*h, 0.5);
            adopt(*h, p);
            const std::string r0 = h->readouts().param[size_t(a03)], l0 = h->readouts().label[size_t(a03)];
            const std::string slots43 = slots_of(h->readouts());
            p.v[PPresetA].store(54);
            h->sync();
            h->refresh_readouts();
            const std::string at_once54 = slots_of(h->readouts()), status54 = h->readouts().status;
            until(*h, PPresetA, [](const std::string& r) { return r == "54 Large Plate Rev"; });
            const std::string r54 = h->readouts().param[size_t(a03)], l54 = h->readouts().label[size_t(a03)];
            check(l0 == "Decay" && r0 == "0.75 sec" && l54 == "Decay" && r54.find(" sec") != std::string::npos &&
                      h->readouts().label[size_t(a03 - 2)] == "Mix" && h->readouts().label[size_t(a03 - 1)] == "Volume",
                  "A's parameter 3: config 43 [" + l0 + "] [" + r0 + "], with preset 54 on A [" + l54 + "] [" + r54 + "]; parameters 1-2 [" +
                      h->readouts().label[size_t(a03 - 2)] + "] [" + h->readouts().label[size_t(a03 - 1)] + "]");
            check(status54 == "loading..." && at_once54 == slots_of(h->readouts()) && at_once54 != slots43,
                  "preset 54 on A: its names and values at once (" + status54 + "), as after the load" +
                      (at_once54 == slots_of(h->readouts()) ? std::string() : " [" + at_once54 + "] against [" + slots_of(h->readouts()) + "]"));
            p.v[PPresetA].store(-1);
            h->sync();
            h->refresh_readouts();
            const std::string at_once43 = slots_of(h->readouts());
            // an adopt straight after the change, before the driver has even taken it: none of preset 54's
            // values may come with it, or they go out as edits with the next change (round 7: the host's
            // worker could adopt them before the next RAM copy, and Mix and Ref1 changed with the decay)
            {
                h->refresh_panel();
                const kit::PanelState ps = h->panel();
                int stale = 0;
                for (int k = 0; k < dp4::kSlots; k++) {
                    const size_t i = size_t(a03 - 2 + k);   // slotA01-slotA23
                    stale += i < ps.adopt.size() && !std::isnan(ps.adopt[i]);
                }
                check(stale == 0, "right after preset A back to the configuration's: " + std::to_string(stale) +
                                      " of unit A's slots still offered with preset 54's values");
                adopt(*h, p);
            }
            until(*h, PPresetA, [](const std::string& r) { return r == "the configuration's"; });
            check(at_once43 == slots43 && slots_of(h->readouts()) == slots43,
                  "back to the configuration's preset: config 43's names and values at once and after the load" +
                      (at_once43 == slots43 ? std::string() : " [" + at_once43 + "] against [" + slots43 + "]"));
            audio(*h, 0.3);
            adopt(*h, p);
            const Run before = impulse(*h, 6.0);
            const double ring0 = ring(Run{before.l, std::vector<float>(before.l.size(), 0.0f)});
            const double tail0 = h->tail();
            // Room Decay up: 0.75 s -> 3.44 s (100 of 0-127)
            const long allocs0 = audio_allocs;
            p.v[size_t(a03)].store(100.0f / 127.0f);
            h->sync();
            const double s = until(*h, a03, [&](const std::string& r) { return r != r0; });
            const std::string r1 = h->readouts().param[size_t(a03)];
            const Run after = impulse(*h, 6.0);
            const double ring1 = ring(Run{after.l, std::vector<float>(after.l.size(), 0.0f)});
            check(s > 0 && r1 == "3.44 sec" && ring1 > 2.0 * ring0 + 0.5,
                  "A's parameter 3 to 100/127: [" + r1 + "] after " + std::to_string(s) + " s; an impulse on output 1 rings " +
                      std::to_string(ring0) + " s before, " + std::to_string(ring1) + " s after");
            // the edited preset reports an endless tail (an edit can take a decay far past the fixed figure)
            const double tail1 = h->tail();
            check(tail0 < 0 && std::isinf(tail1), "the reported tail: " + std::to_string(tail0) + " before the edit (the fixed figure), " +
                                                      std::to_string(tail1) + " after (endless)");
            // bypass A: the key twice (select, bypass), as the panel would
            const Run on = [&] { Run o; audio(*h, 1.0, &noise, &o); return o; }();
            // config 43 kills all four units on a bypass (its (b)ypass (k)ill fields), adopted as the bypass mode
            audio(*h, 0.3);
            adopt(*h, p);
            check(p.v[size_t(moA)].load() == 1.0f && h->readouts().param[size_t(moA)] == " " && h->readouts().param[size_t(byA)] == " ",
                  "config 43's bypass mode for A adopted: " + std::to_string(p.v[size_t(moA)].load()) + " [" + h->readouts().param[size_t(moA)] +
                      "], bypass A [" + h->readouts().param[size_t(byA)] + "] (spaces: in use, nothing to add)");
            p.v[size_t(byA)].store(1);
            h->sync();
            const double sb = until(*h, byA, [](const std::string& r) { return r == "silent"; });
            const Run off = [&] { Run o; audio(*h, 1.0, &noise, &o); return o; }();
            const double lv_on = rms(on.l, 24000, 48000), lv_off = rms(off.l, 24000, 48000);
            // the mode to bypass while A is bypassed: the OS applies it at once, and only the dry signal passes
            p.v[size_t(moA)].store(0);
            h->sync();
            const double sm = until(*h, byA, [](const std::string& r) { return r == "dry"; });
            // a 1 kHz tone (white noise would lose what lies above the unit's 17.9 kHz Nyquist)
            std::vector<float> tone(48000);
            for (size_t i = 0; i < tone.size(); i++) tone[i] = 0.1f * float(std::sin(2.0 * M_PI * 1000.0 * double(i) / 48000.0));
            const Run dry = [&] { Run o; audio(*h, 1.0, &tone, &o); return o; }();
            const double lv_dry = rms(dry.l, 24000, 48000), lv_in = rms(tone, 24000, 48000);
            const std::string mode_r = h->readouts().param[size_t(moA)];
            p.v[size_t(byA)].store(0);
            h->sync();
            const double sb2 = until(*h, byA, [](const std::string& r) { return r == " "; });
            char b[320];
            std::snprintf(b, sizeof b, "bypass A: \"silent\" after %.2f s, output 1 %.3g against %.3g with unit A on; mode to bypass: "
                          "\"dry\" after %.2f s [%s], output 1 %.4g for %.4g in at 1 kHz (%+.2f dB); blank again after %.2f s",
                          sb, lv_off, lv_on, sm, mode_r.c_str(), lv_dry, lv_in, 20 * std::log10(lv_dry / lv_in), sb2);
            check(sb > 0 && sb2 > 0 && sm > 0 && lv_off < 0.01 * lv_on && mode_r == " " &&
                      std::fabs(20 * std::log10(lv_dry / lv_in)) < 0.1, b);
            check(audio_allocs == allocs0 && audio_allocs == 0,
                  "no allocation on the audio thread through loads, the edit and bypass (" + std::to_string(audio_allocs) + ")");
            // the session: saved and restored on the same settings, the edit is still there (not loaded again)
            audio(*h, 0.6);
            adopt(*h, p);
            const std::string state = h->machine_state();
            auto g = host_at(p, state);
            g->sync();
            audio(*g, 1.5);
            auto r = g->readouts();
            g->refresh_panel();
            const kit::PanelState gp = g->panel();
            const bool mode_kept = (size_t(moA) >= gp.adopt.size() || std::isnan(gp.adopt[size_t(moA)])) && p.v[size_t(moA)].load() == 0.0f;
            check(state.size() == kState && r.param[size_t(a03)] == r1 && r.label[size_t(a03)] == l0 && r.param[PConfig] == "43 4 Mono Reverbs" &&
                      mode_kept && r.param[size_t(moA)] == " " && r.status.empty(),
                  "saved and restored: A's parameter 3 [" + r.label[size_t(a03)] + "] [" + r.param[size_t(a03)] + "], A's bypass mode " +
                      (mode_kept ? "kept (nothing offered)" : "not kept") + ", [" + r.param[PConfig] + "]");
            // an edit on the panel: EDIT (unit A's page last edited: Room Decay), the data knob up twice; adopted
            press(*g, {dp4plug::KeyEdit});
            const std::string page = g->panel().alpha;
            press(*g, {dp4plug::KeyKnobUp, dp4plug::KeyKnobUp});
            audio(*g, 1.5);
            const bool offered = adopt(*g, p);
            const std::string r2 = g->readouts().param[size_t(a03)];
            check(offered && r2 != r1 && std::fabs(p.v[size_t(a03)].load() - 102.0f / 127.0f) < 1e-4f,
                  "EDIT [" + page + "], knob up 2: A's parameter 3 [" + r2 + "], adopted as " + std::to_string(p.v[size_t(a03)].load()));
        }

        // Units that run an algorithm of their own without a preset of their own: configuration 14 (the default,
        // "rev~rev rev+rev": A into B on outputs 1/2, C beside D on 3/4) takes presets on A and C only, while B
        // runs the configuration's Large Plate and D its Large Room Rev, each with its own EDIT pages. Each has
        // its page, its edits reach the OS and are kept by a session; and a move back to the value the host held
        // before an adopt (its default) is sent like any other.
        {
            Params p(t.info);
            p.v[PConfig].store(14);
            p.v[PInputs34].store(1);   // the host's pair on inputs 3/4 too: C and D hear it
            p.v[POutputs].store(0);
            auto h = host_at(p);
            h->sync();
            audio(*h, 0.5);
            adopt(*h, p);
            audio(*h, 0.6);
            const int mixA = slot(0, 0), mixB = slot(1, 0), byB = param("bypassB");
            const kit::Readouts r0 = h->readouts();
            std::string shown;
            bool pages = true;
            for (int u = 0; u < 4; u++) {
                const std::string uu(1, char('A' + u));
                int n = 0;
                for (int k = 0; k < dp4::kSlots; k++) n += !r0.param[size_t(slot(u, k))].empty();
                const bool takes = u == 0 || u == 2;
                pages = pages && n > 0 && r0.param[size_t(param(("bypass" + uu).c_str()))] == " " && r0.param[size_t(param(("mode" + uu).c_str()))] == " " &&
                        r0.param[size_t(PPresetA + u)].empty() == !takes;
                shown += (u ? ", " : "") + uu + " " + std::to_string(n) + " slots [" + r0.label[size_t(slot(u, 0))] + " " + r0.param[size_t(slot(u, 0))] + ", " +
                         r0.label[size_t(slot(u, 1))] + " " + r0.param[size_t(slot(u, 1))] + "]" + (takes ? " with a Preset row" : "");
            }
            check(pages, "config 14: every unit's page, bypass and bypass mode (" + shown + ")");
            // the host's Mix A and Mix B were adopted at 99; their default is 0. Moved back to it, the OS takes it.
            const float def_a = t.info.params[size_t(mixA)].def, adopted_a = p.v[size_t(mixA)].load(), adopted_b = p.v[size_t(mixB)].load();
            p.v[size_t(mixA)].store(def_a);
            h->sync();
            const double sa = until(*h, mixA, [](const std::string& r) { return r == "00"; }, 3.0);
            p.v[size_t(mixB)].store(t.info.params[size_t(mixB)].def);
            h->sync();
            const double sb = until(*h, mixB, [](const std::string& r) { return r == "00"; }, 3.0);
            check(adopted_a == 1.0f && adopted_b == 1.0f && sa > 0 && sb > 0,
                  "after the adopt (Mix A and B at 99, host values " + std::to_string(adopted_a) + " and " + std::to_string(adopted_b) +
                      "), each moved back to its default (0): A reads [" + h->readouts().param[size_t(mixA)] + "] after " + std::to_string(sa) +
                      " s, B (no preset of its own) [" + h->readouts().param[size_t(mixB)] + "] after " + std::to_string(sb) + " s");
            // B's bypass, sent and read back
            p.v[size_t(byB)].store(1);
            h->sync();
            const double bb = until(*h, byB, [](const std::string& r) { return r == "dry" || r == "silent"; }, 3.0);
            const std::string byp_r = h->readouts().param[size_t(byB)];
            p.v[size_t(byB)].store(0);
            h->sync();
            const double bb2 = until(*h, byB, [](const std::string& r) { return r == " "; }, 3.0);
            check(bb > 0 && bb2 > 0, "B's bypass: [" + byp_r + "] after " + std::to_string(bb) + " s, on again after " + std::to_string(bb2) + " s");
            // the session: B's edit kept by a save and restore on the same settings, nothing offered back
            audio(*h, 0.6);
            adopt(*h, p);
            {
                auto g = host_at(p, h->machine_state());
                g->sync();
                audio(*g, 1.5);
                g->refresh_panel();
                const kit::PanelState gp = g->panel();
                const bool none = size_t(mixB) >= gp.adopt.size() || std::isnan(gp.adopt[size_t(mixB)]);
                check(g->readouts().param[size_t(mixB)] == "00" && g->readouts().param[size_t(mixA)] == "00" && none,
                      "saved and restored: Mix B [" + g->readouts().param[size_t(mixB)] + "], Mix A [" + g->readouts().param[size_t(mixA)] + "], " +
                          (none ? "nothing offered" : "B offered again"));
            }
            // What each unit's Mix and Volume do to what the host hears. On each pair (A and B on outputs 1/2, C and
            // D on 3/4; the host hears that pair), with the pair's other unit at Mix 0: the unit at Mix 0 too gives
            // the input itself (its dry signal, at the best lag), with no tail after a burst; at its Mix top, its
            // reverb's tail; and with its Volume at 0, no tail: the unit is silent. A burst: 1 s of noise (both inputs
            // the same), then 1.5 s; the dry signal over the noise's second half, the tail 0.3-1.3 s after it.
            // (the noise smoothed by two 8-sample running means, nulls at multiples of 6 kHz: the unit runs at
            // 35.7 kHz, and what lies above its 17.9 kHz Nyquist never comes out)
            std::vector<float> burst(size_t(48000 * 5 / 2), 0.0f);
            {
                std::vector<float> a(48000, 0.0f);
                for (size_t i = 0; i < a.size(); i++)
                    for (size_t j = 0; j < 8 && j <= i; j++) a[i] += noise[i - j] / 8.0f;
                for (size_t i = 0; i < a.size(); i++)
                    for (size_t j = 0; j < 8 && j <= i; j++) burst[i] += 2.0f * a[i - j] / 8.0f;
            }
            struct M { double corr, during, tail; };
            auto measure = [&] {
                Run o;
                audio(*h, 2.5, &burst, &o);
                double best = 0;
                for (int lag = 0; lag < 400; lag++) {
                    double xy = 0, xx = 0, yy = 0;
                    for (size_t i = 24000; i < 48000; i++) {
                        const double x = burst[i - size_t(lag)], y = o.l[i];
                        xy += x * y, xx += x * x, yy += y * y;
                    }
                    if (xx > 0 && yy > 0) best = std::max(best, std::fabs(xy) / std::sqrt(xx * yy));
                }
                auto db = [](double x) { return x > 1e-10 ? 20 * std::log10(x) : -200.0; };
                return M{best, db(rms(o.l, 24000, 48000)), db(std::max(rms(o.l, 62400, 110400), rms(o.r, 62400, 110400)))};
            };
            auto set = [&](int prm, float x) {
                p.v[size_t(prm)].store(x);
                h->sync();
                audio(*h, 0.3);
            };
            for (int u = 0; u < 4; u++) set(slot(u, 0), 0.0f);   // every unit at Mix 0
            until(*h, slot(3, 0), [](const std::string& r) { return r == "00"; }, 3.0);
            audio(*h, 0.5);
            bool heard_ok = true;
            std::string heard;
            for (int pair = 0; pair < 2; pair++) {
                set(POutputs, float(pair));   // 1/2, then 3/4
                const M dry = measure();
                char b[160];
                std::snprintf(b, sizeof b, "%souts %s all dry: input %.3f, tail %.0f dB", pair ? "; " : "", pair ? "3/4" : "1/2", dry.corr, dry.tail);
                heard += b;
                heard_ok = heard_ok && dry.corr > 0.98 && dry.tail < -140;   // -140 dB: nothing (an exact 0 reads -200)
                for (int u = 2 * pair; u < 2 * pair + 2; u++) {
                    const int mix = slot(u, 0), vol = slot(u, 1);
                    const float vol0 = p.v[size_t(vol)].load();
                    set(mix, 1.0f);
                    until(*h, mix, [](const std::string& r) { return r == "99"; }, 3.0);
                    const M wet = measure();
                    set(vol, 0.0f);
                    until(*h, vol, [](const std::string& r) { return r == "00"; }, 3.0);
                    const M quiet = measure();
                    set(vol, vol0);
                    set(mix, 0.0f);
                    until(*h, mix, [](const std::string& r) { return r == "00"; }, 3.0);
                    audio(*h, 0.5);
                    std::snprintf(b, sizeof b, ", %c Mix 99: input %.2f, tail %.0f dB, Volume 0: tail %.0f dB", 'A' + u, wet.corr, wet.tail, quiet.tail);
                    heard += b;
                    heard_ok = heard_ok && wet.tail > -100 && quiet.tail < -140;
                }
            }
            check(heard_ok, "config 14, each unit on its pair: " + heard);
        }

        // the levels: plain gain around the converters, one pot per channel. Config 43 runs four mono units, input 1
        // on unit A to output 1 (the host's left with outputs 1/2), input 2 on B to output 2 (its right)
        {
            auto level = [&](float in1, float out1, float in2 = 0, float out2 = 0, double* right = nullptr) {
                Params p(t.info);
                p.v[PConfig].store(43);
                p.v[PInputs34].store(0);
                p.v[POutputs].store(0);
                p.v[PInput1].store(in1);
                p.v[POutput1].store(out1);
                p.v[PInput2].store(in2);
                p.v[POutput2].store(out2);
                auto h = host_at(p);
                h->sync();
                Run o;
                audio(*h, 2.0, &noise, &o);
                if (right) *right = rms(o.r, 48000, 96000);
                return rms(o.l, 48000, 96000);
            };
            double r0 = 0, r2 = 0;
            const double l0 = level(0, 0, 0, 0, &r0), lo = level(0, 6.0206f), li = level(6.0206f, 0), loff = level(-60, 0), ooff = level(0, -60);
            const double l2 = level(0, 0, -60, -60, &r2);   // channel 2's pots at their stops: channel 1 untouched, the right silent
            char b[320];
            std::snprintf(b, sizeof b, "output 1, noise in: output 1 +6.02 dB x%.4f, input 1 +6.02 dB x%.4f; input 1 at its stop %.2g, output 1 at "
                          "its stop %.2g (levels %.4f); input 2 and output 2 at their stops: output 1 x%.4f, output 2 %.2g (from %.4f); ranges "
                          "up to %+.2f / %+.2f dB", lo / l0, li / l0, loff, ooff, l0, l2 / l0, r2, r0, double(t.info.params[PInput1].max),
                          double(t.info.params[POutput1].max));
            // the input at its stop leaves the unit's own residue (a few LSB from its fixed-point loops, as in ring())
            check(std::fabs(lo / l0 - 2.0) < 0.002 && std::fabs(li / l0 - 2.0) < 0.05 && loff < 4.0 / 32768 && ooff == 0.0 &&
                      std::fabs(l2 / l0 - 1.0) < 0.002 && r0 > 1e-3 && r2 == 0.0,
                  b);
            // which level rows show, by what is heard (readouts "" leave the editor)
            std::string err, got;
            bool rows_ok = true;
            if (auto mm = t.boot(roms, "", &err)) {
                const struct { int config, in34, outs; const char* want; } rc[5] = {
                    {43, 1, 2, "in 1234 out 1234"}, {43, 0, 2, "in 12 out 1234"}, {43, 1, 0, "in 1234 out 12"},
                    {43, 1, 1, "in 1234 out 34"}, {50, 1, 2, "in 12 out 12"}};
                for (const auto& c : rc) {
                    std::vector<float> v(t.info.params.size());
                    for (size_t i = 0; i < v.size(); i++) v[i] = t.info.params[i].def;
                    v[PConfig] = float(c.config), v[PInputs34] = float(c.in34), v[POutputs] = float(c.outs);
                    mm->set_params(v);
                    const kit::Readouts r = mm->readouts();
                    std::string s = "in ";
                    for (int k = 0; k < 4; k++)
                        if (!r.param[size_t(PInput1 + k)].empty()) s += char('1' + k);
                    s += " out ";
                    for (int k = 0; k < 4; k++)
                        if (!r.param[size_t(POutput1 + k)].empty()) s += char('1' + k);
                    rows_ok = rows_ok && s == c.want;
                    got += (got.empty() ? "" : ", ") + std::string("config ") + std::to_string(c.config) + " inputs 3/4 " +
                           (c.in34 ? "fed" : "silent") + " outputs " + t.info.params[POutputs].choices[size_t(c.outs)] + ": " + s;
                }
            } else rows_ok = false;
            check(rows_ok, "level rows shown where heard: " + got);
            // each level's help names its own pot; Inputs 3/4 and Outputs keep their own
            bool help_ok = true;
            for (int k = 0; k < 4; k++) {
                const std::string n(1, char('1' + k));
                const std::string& hi = t.info.params[size_t(PInput1 + k)].help;
                const std::string& ho = t.info.params[size_t(POutput1 + k)].help;
                help_ok = help_ok && hi.rfind("The front panel's INPUT " + n + " pot, before converter " + n, 0) == 0 &&
                          ho.rfind("The front panel's OUTPUT " + n + " pot, after DAC " + n, 0) == 0;
            }
            for (int p : {int(PInputs34), int(POutputs)})
                help_ok = help_ok && !t.info.params[size_t(p)].help.empty() &&
                          t.info.params[size_t(p)].help.find("front panel's") == std::string::npos;
            check(help_ok, "help: input1-4 and output1-4 each name their own pot; inputs34 and outputs keep their own");
        }

        // GainChange: a meter row (Readouts::Choice::meter, its readout and no control) with the OS's own text. Config
        // 43 with 1U 40 (Snare Compressor, EQ-Compressor) on unit A, whose parameter 6 is GainChange. A sine on input 1
        // at two levels, then silence (the preset's gate closes): the readout is what the unit's GainChange page
        // prints for the unit's GPR $BF (PageReader::meter); with that page brought up on the panel (EDIT, > to it)
        // the OS's own LCD prints the same after its name. Only that slot is a meter
        {
            Params p(t.info);
            p.v[PConfig].store(43);
            p.v[PPresetA].store(40);
            auto h = host_at(p);
            h->sync();
            const int gc = param("slotA06");
            double ph = 0;
            auto sine = [&](double amp, double seconds) {
                std::vector<float> in(size_t(seconds * 48000));
                for (auto& x : in) x = float(amp * std::sin(ph)), ph += 2.0 * M_PI * 440.0 / 48000.0;
                audio(*h, seconds, &in);
            };
            sine(0.7, 1.0);
            const kit::Readouts r = h->readouts();
            int meters = 0;
            if (r.choices)
                for (const auto& c : *r.choices) meters += c.meter;
            const bool is_meter = r.choices && r.choices->size() > size_t(gc) && (*r.choices)[size_t(gc)].meter;
            const std::string first = r.param[size_t(gc)];
            press(*h, {dp4plug::KeyEdit});
            for (int i = 0; i < 30 && h->panel().alpha.rfind("GainChange", 0) != 0; i++) press(*h, {dp4plug::KeyRight});
            auto shown = [&] {   // the OS's text after the name, where its meter routine prints it ($0B-$0F)
                std::string o;
                for (char ch : h->panel().alpha.substr(11, 5))
                    if (ch != ' ') o += ch;
                return o;
            };
            std::string got, loud;
            bool same = true;
            std::set<std::string> texts;
            const struct { double amp, seconds; const char* what; } lv[3] = {{0.7, 5.0, "-3 dB"}, {0.1, 3.0, "-20 dB"}, {0.0, 3.0, "silence"}};
            for (const auto& l : lv) {
                sine(l.amp, l.seconds);   // the OS reads every fourth pass of its unit task, and prints every eighth read
                const std::string mine = h->readouts().param[size_t(gc)], os = shown();
                same = same && !mine.empty() && mine == os && h->panel().alpha.rfind("GainChange", 0) == 0;
                texts.insert(mine);
                if (loud.empty()) loud = mine;
                got += std::string(got.empty() ? "" : ", ") + l.what + ": [" + mine + "] / LCD [" + h->panel().alpha.substr(0, 16) + "]";
            }
            check(r.label[size_t(gc)] == "GainChange" && is_meter && meters == 1 && first == loud && same && texts.size() == 3,
                  "GainChange (config 43, 1U 40 on A, slotA06 [" + r.label[size_t(gc)] + "]): a meter row (" + std::to_string(meters) +
                      " meter of all the slots), readout [" + first + "] before its page is up; with it up, readout / the OS's LCD: " + got);
        }
    }

    std::printf("9. every algorithm's fields against the slots shown when it is loaded\n");
    if (want(9)) {
        std::string err;
        auto m = t.boot(roms, "", &err);
        const std::vector<uint8_t> os = roms.bytes(0), data = roms.bytes(1);
        dp4::PageReader pr(os.data(), data.data());
        auto cat = std::make_unique<dp4::Catalog>();
        const std::string st0 = m ? m->state() : std::string();
        const auto* ram0 = reinterpret_cast<const uint8_t*>(st0.data());
        const bool built = m && st0.size() == kState && cat->build(pr, ram0);
        auto slot = [&](int u, int k) {
            char id[8];
            std::snprintf(id, sizeof id, "slot%c%02d", 'A' + u, k + 1);
            return param(id);
        };
        int most = 0, most_before = 0, with_mod = 0;
        for (int a = 0; built && a < dp4::PageReader::kAlgorithms; a++)
            if (const auto* al = cat->algorithm(a))
                most = std::max(most, al->last), most_before = std::max(most_before, al->before_modulation()), with_mod += al->modulation > 0;
        check(built && most_before == dp4::kSlots,
              "the catalog: the most fields an algorithm has " + std::to_string(most) + ", the most before the modulation pages " +
                  std::to_string(most_before) + " (" + std::to_string(with_mod) + " algorithms have them) = the slots per unit, " +
                  std::to_string(dp4::kSlots));
        // what loads each algorithm: every configuration's units, then the presets on unit A (1U on config 43,
        // 2U on 51, 4U on 50), as the records say (catalog.h predict_*); the first found
        struct Way {
            int config = -1, preset = -1, unit = -1;
            std::string what;
        };
        std::vector<Way> way(static_cast<size_t>(dp4::PageReader::kAlgorithms));
        std::vector<uint8_t> img;
        for (int c = 0; built && c < 52; c++) {
            img.assign(st0.begin(), st0.begin() + 32768);
            if (!dp4::Catalog::predict_config(img.data(), data.data(), c)) continue;
            for (int u = 0; u < 4; u++) {   // every unit whose algorithm has fields (a ganged unit's has none)
                const int a = dp4::Catalog::area_algorithm(img.data(), u);
                const auto* al = a >= 0 && a < dp4::PageReader::kAlgorithms ? cat->algorithm(a) : nullptr;
                if (al && al->last > 0 && way[size_t(a)].config < 0)
                    way[size_t(a)] = {c, -1, u, "config " + std::to_string(c) + " unit " + char('A' + u)};
            }
        }
        const struct { int config; dp4::PresetKind k; const char* n; } kinds[3] = {
            {43, dp4::PresetKind::U1, "1U"}, {51, dp4::PresetKind::U2, "2U"}, {50, dp4::PresetKind::U4, "4U"}};
        for (const auto& kk : kinds)
            for (int n = 0; built && n < 100; n++) {
                img.assign(st0.begin(), st0.begin() + 32768);
                if (!dp4::Catalog::predict_config(img.data(), data.data(), kk.config) ||
                    !dp4::Catalog::predict_preset(img.data(), data.data(), 0, kk.k, n))
                    continue;
                const int a = dp4::Catalog::area_algorithm(img.data(), 0);
                char b[24];
                std::snprintf(b, sizeof b, "%s %02d on A", kk.n, n);
                if (a >= 0 && a < dp4::PageReader::kAlgorithms && way[size_t(a)].config < 0) way[size_t(a)] = {kk.config, n, 0, b};
            }
        auto load = [&](int config, int unit, int preset) {
            std::vector<float> v(t.info.params.size());
            for (size_t i = 0; i < v.size(); i++) v[i] = t.info.params[i].def;
            v[0] = float(config);
            if (preset >= 0) v[size_t(1 + unit)] = float(preset);
            m->set_params(v);
            return m->readouts();
        };
        // per algorithm: the fields before the modulation pages against the rows shown on the unit that runs it, each
        // named as the catalog names it; the meters (GainChange) shown as meter rows (Readouts::Choice::meter), no other
        std::string table = "algorithm\tname\tfields\tmodulation from\tbefore modulation\tmeters (meter rows)\tslots expected\tloaded by\tslots shown\tresult\n";
        std::printf("    %-3s %-16s %6s %8s %6s %6s %8s  %-18s %5s\n", "alg", "name", "fields", "mod from", "before", "meters", "expected", "loaded by", "shown");
        int loaded = 0, matched = 0, unloadable = 0, empty_unloadable = 0;
        std::string first_bad;
        for (int a = 0; built && a < dp4::PageReader::kAlgorithms; a++) {
            const auto* al = cat->algorithm(a);
            if (!al) continue;
            const int before = al->before_modulation();
            int meters = 0;
            for (int f = 1; f <= before; f++) meters += al->field[f].read_only;
            const int expect = before;
            const Way& w = way[size_t(a)];
            std::string result, why;
            int shown = -1;
            if (w.config < 0) {
                result = "not loadable: no ROM preset or configuration runs it";
                unloadable++;
                empty_unloadable += al->last <= 0;
            } else {
                const kit::Readouts r = load(w.config, w.unit, w.preset);
                const std::string st = m->state();
                pr.load(reinterpret_cast<const uint8_t*>(st.data()));
                const auto un = pr.unit(w.unit);
                shown = 0;
                if (!un.ok || un.algorithm != a) why = "unit " + std::string(1, char('A' + w.unit)) + " runs " + std::to_string(un.algorithm);
                for (int k = 0; k < dp4::kSlots; k++) {
                    const size_t i = size_t(slot(w.unit, k));
                    const bool on = !r.param[i].empty();
                    shown += on;
                    const bool want_on = k + 1 <= before;
                    const bool meter_row = r.choices && i < r.choices->size() && (*r.choices)[i].meter;
                    if (on != want_on && why.empty()) why = "slot " + std::to_string(k + 1) + (on ? " shown" : " hidden");
                    else if (meter_row != (want_on && al->field[k + 1].read_only) && why.empty())
                        why = "slot " + std::to_string(k + 1) + (meter_row ? " a meter row" : " not a meter row");
                    else if (on && r.label[i] != al->field[k + 1].label && why.empty())
                        why = "slot " + std::to_string(k + 1) + " [" + r.label[i] + "], the catalog [" + al->field[k + 1].label + "]";
                }
                loaded++;
                if (shown == expect && why.empty()) matched++, result = "ok";
                else {
                    result = "MISMATCH" + (why.empty() ? std::string() : ": " + why);
                    if (first_bad.empty()) first_bad = std::to_string(a) + " " + al->name + ": " + result;
                }
            }
            std::printf("    %-3d %-16s %6d %8d %6d %6d %8d  %-18s %5s  %s\n", a, al->name, al->last, al->modulation, before, meters, expect,
                        w.config < 0 ? "-" : w.what.c_str(), shown < 0 ? "-" : std::to_string(shown).c_str(), result.c_str());
            table += std::to_string(a) + "\t" + al->name + "\t" + std::to_string(al->last) + "\t" + std::to_string(al->modulation) + "\t" +
                     std::to_string(before) + "\t" + std::to_string(meters) + "\t" + std::to_string(expect) + "\t" +
                     (w.config < 0 ? "-" : w.what) + "\t" + (shown < 0 ? "-" : std::to_string(shown)) + "\t" + result + "\n";
        }
        if (const char* path = std::getenv("DP4_ALG_TABLE")) {
            if (FILE* f = std::fopen(path, "w")) {
                std::fputs(table.c_str(), f);
                std::fclose(f);
                std::printf("    (table written to %s)\n", path);
            }
        }
        check(built && loaded == matched && loaded + unloadable == 62 && loaded > 40,
              std::to_string(loaded) + " algorithms loaded, the slots shown = their fields before the modulation pages (the meters as meter "
              "rows, no other), named as the catalog: " + std::to_string(matched) + " of " + std::to_string(loaded) + "; " + std::to_string(unloadable) +
              " not loadable from the plugin (" + std::to_string(empty_unloadable) + " of them with no fields; the panel's algorithm select "
              "picks 1U presets)" + (first_bad.empty() ? "" : "; first " + first_bad));
        // every configuration: a unit that runs an algorithm of its own (fields: struct +$0B > 0) has its bypass,
        // bypass mode and slots shown whether or not it takes a preset of its own; only a unit ganged into the unit
        // before it (no fields) has none, so its box and page go; the Preset row only on a unit that takes one
        // (units_of). The dropdowns' readouts are their selected names. (Which units the OS gives pages to is
        // checked against its own EDIT pages below.)
        int cfg_ok = 0, cfg_n = 0, names_bad = 0, no_preset = 0, ganged = 0;
        std::string first_cfg_bad, first_names_bad, ganged_at, no_preset_at;
        uint32_t lit_any = 0;   // the OS's LEDs lit after any configuration load (the panel's input-configuration LEDs?)
        for (int c = 0; built && c < 52; c++) {
            const kit::Readouts r = load(c, 0, -1);
            const kit::PanelState ps = m->panel();
            for (size_t i = 0; i < ps.leds.size() && i < 32; i++)
                if (ps.leds[i]) lit_any |= 1u << i;
            const std::string st = m->state();
            pr.load(reinterpret_cast<const uint8_t*>(st.data()));
            const int units = dp4::Catalog::units_of(static_cast<uint8_t>(st[size_t(0x4979 - 0x4000)]));
            cfg_n++;
            std::string why;
            for (int u = 0; u < 4; u++) {
                const bool takes = units >> u & 1;
                const auto un = pr.unit(u);
                const bool own = un.ok && un.last > 0;
                const std::string uu(1, char('A' + u));
                const std::string pre = r.param[size_t(PPresetA + u)], byp = r.param[size_t(param(("bypass" + uu).c_str()))],
                                  mode = r.param[size_t(param(("mode" + uu).c_str()))];
                int slots = 0;
                for (int k = 0; k < dp4::kSlots; k++) slots += !r.param[size_t(slot(u, k))].empty();
                const std::string seen = "preset [" + pre + "] bypass [" + byp + "] mode [" + mode + "] " + std::to_string(slots) + " slots";
                // (a configuration may load a unit bypassed: 42 has unit B bypassed, "dry")
                if (own && ((byp != " " && byp != "dry" && byp != "silent") || mode != " " || slots == 0) && why.empty())
                    why = "unit " + uu + " runs its own algorithm: " + seen;
                if (!own && (!pre.empty() || !byp.empty() || !mode.empty() || slots) && why.empty())
                    why = "unit " + uu + " ganged: " + seen;
                if (pre.empty() == takes && why.empty()) why = "unit " + uu + (takes ? " takes a preset: " : " takes none: ") + seen;
                if (takes && !own && why.empty()) why = "unit " + uu + " takes a preset but has no fields";
                if (own && !takes && !no_preset++) no_preset_at = "config " + std::to_string(c) + " unit " + uu;
                if (!own && !ganged++) ganged_at = "config " + std::to_string(c) + " unit " + uu;
                const auto* ch = r.choices && size_t(PPresetA + u) < r.choices->size() ? &(*r.choices)[size_t(PPresetA + u)] : nullptr;
                if (takes && (!ch || ch->names.size() != 101 || ch->names[0] != pre) && !names_bad++)
                    first_names_bad = "config " + std::to_string(c) + " unit " + uu + ": preset [" + pre + "], " +
                                      std::to_string(ch ? ch->names.size() : 0) + " names";
                if (!takes && ch && !ch->names.empty() && !names_bad++)
                    first_names_bad = "config " + std::to_string(c) + " unit " + uu + " takes no preset, with names";
            }
            const auto* cc = r.choices && size_t(PConfig) < r.choices->size() ? &(*r.choices)[size_t(PConfig)] : nullptr;
            if ((!cc || cc->names.size() != 52 || cc->names[size_t(c)] != r.param[PConfig]) && !names_bad++)
                first_names_bad = "config " + std::to_string(c) + ": readout [" + r.param[PConfig] + "], " + std::to_string(cc ? cc->names.size() : 0) + " names";
            if (why.empty()) cfg_ok++;
            else if (first_cfg_bad.empty()) first_cfg_bad = "config " + std::to_string(c) + ": " + why;
        }
        check(built && cfg_ok == cfg_n && cfg_n == 52,
              std::to_string(cfg_ok) + " of " + std::to_string(cfg_n) + " configurations: every unit that runs its own algorithm has bypass "
              "(on, dry or silent), bypass mode and slots (" + std::to_string(no_preset) + " of them with no preset of their own, first " +
                  no_preset_at + "); a ganged unit none (" + std::to_string(ganged) + ", first " + ganged_at + "); the Preset row only on a unit "
              "that takes one" + (first_cfg_bad.empty() ? "" : "; first " + first_cfg_bad));
        // The DP/4+ manual's four input-configuration LEDs (Section 1, item 19) would be LED numbers 7, 8, 14 and
        // 15, the only ones OS 1.15 leaves unused: none is lit after any of the 52 loads (no call site or table in
        // the OS names them), so the panel does not draw them (dp4_panel.hpp).
        std::string lit;
        for (int i = 0; i < 16; i++)
            if (lit_any >> i & 1) lit += (lit.empty() ? "" : " ") + std::to_string(i);
        check(built && !(lit_any & ((1u << 7) | (1u << 8) | (1u << 14) | (1u << 15))),
              "over the 52 configuration loads the OS lit LEDs [" + lit + "] of 0-15 (the digits are 16-31): never 7, 8, 14 or 15");
        // the same pointer while nothing changes
        const kit::Readouts r1 = m->readouts(), r2 = m->readouts();
        check(built && names_bad == 0 && r1.choices == r2.choices,
              "dropdowns: Configuration 52 names (readout = the selected name on all 52), each Preset of a unit that takes one, 101 (\"the "
              "configuration's\" then 00-99 from its 1U/2U/4U table; readout = the selected name), none on a unit that takes no preset; the same pointer "
              "across two readouts" + (names_bad ? "; " + std::to_string(names_bad) + " wrong, first " + first_names_bad : ""));
        // a preset's name in its dropdown: 1U 54 on unit A of config 43
        {
            const kit::Readouts r = load(43, 0, 54);
            const auto* ch = r.choices ? &(*r.choices)[size_t(PPresetA)] : nullptr;
            check(ch && ch->names.size() == 101 && ch->names[55] == r.param[PPresetA] && r.param[PPresetA] == "54 Large Plate Rev",
                  "config 43, 1U 54 on A: readout [" + r.param[PPresetA] + "], the list's entry [" + (ch && ch->names.size() > 55 ? ch->names[55] : "?") + "]");
        }
        // The units against the OS's own EDIT pages: EDIT, then each unit key, after every configuration and every
        // 2U (config 51, on A and on C) and 4U (config 50, on A) preset. A unit key opens the unit's first page,
        // "X:<algorithm>" over "Mix=NN Volume=NN", where the unit runs an algorithm of its own; on a unit ganged
        // into the unit before it, it opens that unit's page (config 41: D's key shows "C:3.3 sec DDL 2U"). The
        // plugin shows a unit's bypass, bypass mode and slots exactly where the OS gives it a page of its own:
        // as many slots as the named algorithm has fields before its modulation pages, Mix and Volume reading as
        // the page prints them. A unit key on the unit the OS has selected bypasses it (the panel's second press);
        // it is then pressed again, which takes the bypass off. Several fresh instances at once, each taking the
        // next load.
        {
            struct Case {
                int config, unit, preset;
            };
            std::vector<Case> cases;
            for (int c = 0; c < 52; c++) cases.push_back({c, 0, -1});
            for (int n = 0; n < 100; n++) cases.push_back({51, 0, n});
            for (int n = 0; n < 100; n++) cases.push_back({51, 2, n});
            for (int n = 0; n < 100; n++) cases.push_back({50, 0, n});
            struct Got {
                bool loaded = false;
                std::string lcd[4];
                kit::Readouts r;
            };
            std::vector<Got> got(cases.size());
            const int workers = std::max(1, std::min(8, int(std::thread::hardware_concurrency()) - 2));
            std::vector<std::unique_ptr<Params>> ps;
            std::vector<std::unique_ptr<kit::Host>> hs;
            for (int w = 0; built && w < workers; w++) {
                ps.push_back(std::make_unique<Params>(t.info));
                auto h = std::make_unique<kit::Host>(t, ps.back()->ptrs());
                std::string err2;
                h->prepare(48000, 512);
                h->install(t.boot(roms, "", &err2));
                hs.push_back(std::move(h));
            }
            std::atomic<size_t> next{0};
            auto work = [&](size_t w) {
                kit::Host& h = *hs[w];
                Params& p = *ps[w];
                auto bits = [&] {   // the units' bypass flags (struct byte 0 bit 7)
                    const std::string st = h.machine_state();
                    int b = 0;
                    for (int u = 0; u < 4; u++) b |= (static_cast<uint8_t>(st[size_t(0x510d - 0x4000 + u * 0x3c)]) >> 7) << u;
                    return b;
                };
                const int key[4] = {dp4plug::KeyA, dp4plug::KeyB, dp4plug::KeyC, dp4plug::KeyD};
                for (size_t i; (i = next++) < cases.size();) {
                    const Case& c = cases[i];
                    for (size_t k = 0; k < p.v.size(); k++) p.v[k].store(t.info.params[k].def);
                    p.v[PConfig].store(float(c.config));
                    if (c.preset >= 0) p.v[size_t(PPresetA + c.unit)].store(float(c.preset));
                    h.sync();
                    kit_test::run_audio(h, 0.3);
                    for (int k = 0; k < 40 && !h.readouts().status.empty(); k++) kit_test::run_audio(h, 0.25);
                    kit_test::run_audio(h, 0.6);   // a RAM copy after the load
                    const std::string st = h.machine_state();
                    Got& g = got[i];
                    g.r = h.readouts();
                    g.loaded = g.r.status.empty() && st.size() == kState && static_cast<uint8_t>(st[size_t(0x51ff - 0x4000)]) == c.config &&
                               (c.preset < 0 || static_cast<uint8_t>(st[size_t(0x510d - 0x4000 + c.unit * 0x3c + 2)]) == c.preset);
                    press(h, {dp4plug::KeyEdit});
                    for (int u = 0; u < 4; u++) {
                        const int b0 = bits();
                        press(h, {key[u]});
                        g.lcd[u] = h.panel().alpha;
                        if (bits() != b0) press(h, {key[u]});
                    }
                    press(h, {dp4plug::KeyEdit});
                }
            };
            std::vector<std::thread> th;
            for (size_t w = 0; w < hs.size(); w++) th.emplace_back(work, w);
            for (auto& x : th) x.join();
            auto trim = [](std::string x) {
                const size_t a = x.find_first_not_of(' '), z = x.find_last_not_of(' ');
                return a == std::string::npos ? std::string() : x.substr(a, z - a + 1);
            };
            auto after = [](const std::string& line, const char* tag) {   // the number after "Mix=" or "Volume=", or -1
                const size_t at = line.find(tag);
                return at == std::string::npos ? -1 : std::atoi(line.c_str() + at + std::strlen(tag));
            };
            int ok = 0, own_n = 0, ganged_n = 0, no_preset_n = 0, values = 0, not_loaded = 0;
            std::string first_bad, ganged_list;
            for (size_t i = 0; built && i < cases.size(); i++) {
                const Case& c = cases[i];
                const Got& g = got[i];
                char what[48];
                if (c.preset < 0) std::snprintf(what, sizeof what, "config %d", c.config);
                else std::snprintf(what, sizeof what, "config %d, %s %02d on %c", c.config, c.config == 50 ? "4U" : "2U", c.preset, 'A' + c.unit);
                std::string why = g.loaded ? "" : "did not load";
                not_loaded += !g.loaded;
                for (int u = 0; u < 4 && why.empty(); u++) {
                    const std::string uu(1, char('A' + u)), lcd = g.lcd[u];
                    const std::string byp = g.r.param[size_t(param(("bypass" + uu).c_str()))], mode = g.r.param[size_t(param(("mode" + uu).c_str()))];
                    int n = 0;
                    for (int k = 0; k < dp4::kSlots; k++) n += !g.r.param[size_t(slot(u, k))].empty();
                    const bool shown = n > 0 && !byp.empty() && !mode.empty();
                    const bool os_own = lcd.size() >= 32 && lcd[0] == 'A' + u && lcd[1] == ':';
                    const std::string seen = "LCD [" + lcd.substr(0, 16) + "|" + (lcd.size() >= 32 ? lcd.substr(16, 16) : "") + "], shown: bypass [" + byp +
                                             "] mode [" + mode + "] " + std::to_string(n) + " slots";
                    if (os_own != shown) {
                        why = "unit " + uu + " " + seen;
                        break;
                    }
                    if (!os_own) {
                        if (lcd.size() < 2 || lcd[1] != ':' || lcd[0] < 'A' || lcd[0] >= 'A' + u || !g.r.param[size_t(PPresetA + u)].empty() || n || !byp.empty() || !mode.empty())
                            why = "unit " + uu + " neither its own page nor an earlier unit's: " + seen;
                        else if (ganged_n++ < 6)
                            ganged_list += (ganged_list.empty() ? "" : ", ") + std::string(what) + " " + uu + " (" + lcd.substr(0, 2) + ")";
                        continue;
                    }
                    own_n++;
                    no_preset_n += g.r.param[size_t(PPresetA + u)].empty();
                    // as many slots as the algorithm the page names has fields before its modulation pages
                    const std::string name = trim(lcd.substr(2, 14));
                    bool named = false, fits = false;
                    for (int a = 0; a < dp4::PageReader::kAlgorithms; a++) {
                        const auto* al = cat->algorithm(a);
                        if (!al || trim(std::string(al->name).substr(0, 14)) != name) continue;
                        named = true;
                        fits = fits || al->before_modulation() == n;
                    }
                    if (!named || !fits) {
                        why = "unit " + uu + (named ? " slots against the catalog's " : " no catalog algorithm named [") + name + (named ? "" : "]") + ": " + seen;
                        break;
                    }
                    const std::string line = lcd.substr(16, 16);
                    const int mix = after(line, "Mix="), vol = after(line, "Volume=");
                    if (mix < 0 || vol < 0) continue;   // a first page without both (the algorithm's own)
                    values++;
                    const std::string lm = g.r.label[size_t(slot(u, 0))], lv = g.r.label[size_t(slot(u, 1))];
                    const std::string rm = trim(g.r.param[size_t(slot(u, 0))]), rv = trim(g.r.param[size_t(slot(u, 1))]);
                    if (lm != "Mix" || lv != "Volume" || rm.empty() || rv.empty() || std::atoi(rm.c_str()) != mix || std::atoi(rv.c_str()) != vol)
                        why = "unit " + uu + " slots 1-2 [" + lm + " " + rm + ", " + lv + " " + rv + "]: " + seen;
                }
                if (why.empty()) ok++;
                else if (first_bad.empty()) first_bad = std::string(what) + ": " + why;
            }
            check(built && ok == int(cases.size()) && not_loaded == 0,
                  std::to_string(ok) + " of " + std::to_string(cases.size()) + " loads (52 configurations, 2U 00-99 on A and on C of config 51, 4U "
                  "00-99 on A of config 50; " + std::to_string(hs.size()) + " instances) against the OS's EDIT pages (EDIT, each unit key): " +
                  std::to_string(own_n) + " units with a page of their own, each shown with bypass, bypass mode and the named algorithm's "
                  "slots (" + std::to_string(no_preset_n) + " of them taking no preset of their own; Mix and Volume as the page prints them on " +
                  std::to_string(values) + "); " + std::to_string(ganged_n) + " ganged (the key opens an earlier unit's page), nothing shown: " +
                  ganged_list + (ganged_n > 6 ? " ..." : "") + (first_bad.empty() ? "" : "; first " + first_bad));
        }
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
