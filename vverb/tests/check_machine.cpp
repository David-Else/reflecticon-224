// check_machine FIRMWARE_DIR [--quick]: the V-Verb machine, JUCE-free. FIRMWARE_DIR holds the
// REV2496 v1.2 flash image (rev2496_1-2.bin, 512 KB). The firmware stays on your computer: this
// runs only there, never in CI.
//   1. power-on: the ARM boots from the flash image and boots the SHARC from the stream it sends;
//      the firmware's own power-on memories and routing, read back from its RAM;
//   2. memories and combis chosen by MIDI, before audio starts and while it runs: what the
//      firmware then holds, against the flash image's records; allocation while a load runs;
//   3. the interpreter against the translator (JIT): bit for bit, also when switched while running;
//   4. the kit's checks every machine runs (shared/tests/host_checks.hpp run_standard_checks);
//   5. the front panel: the LCD and LEDs the firmware drives, keys and encoders into its panel
//      chain, a memory chosen on the panel offered back to the host;
//   6. skipping the ARM's waiting loops (vv_system.cpp run_until) against running every step: the
//      same outputs, link words, LEDs, LCD, MIDI out, ARM state and RAM through power-on, loads,
//      MIDI and panel use;
//   7. engine A's settings by NRPN: read back from the firmware, set from the host, clamped by the
//      algorithm, adopted after a memory load and a panel edit, kept through a session, heard;
//   8. CPU use at 48 and 96 kHz, translated and interpreted.
// --quick leaves out 4; --host-flow runs 9 alone; --loads 2b alone; --overrun 2d alone; --latency the kit's latency check alone.
//   9. through kit::Host as the plugin drives it: a memory chosen after an adoption, a combi's loads,
//      an edit under a combi, a session saved under a combi.
#define KIT_COUNT_ALLOCATIONS
#include "../plugin/vverb_machine.hpp"
#include "../plugin/vverb_panel.hpp"
#include "../../shared/tests/host_checks.hpp"
#include "../core/vverb_unit.hpp"
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <ctime>

namespace {

enum P { ProgA, ProgB, Combi, Inputs, Output, NumParams };

double thread_cpu() {
    timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
}

std::vector<float> defaults(const kit::MachineType& t) {
    std::vector<float> v;
    for (auto& p : t.info.params) v.push_back(p.def);
    return v;
}

// A machine driven directly (no Host): prepared at `rate`, given `v`, then `seconds` of noise in
// 512-sample blocks. at(k, m, v): called before block k, may change v (then set_params is called).
template <class At>
std::vector<float> run(const kit::MachineType& t, const kit::RomSet& roms, int rate, std::vector<float> v, double seconds,
                       At at, double* cpu = nullptr, long* allocs = nullptr) {
    std::string err;
    auto m = t.boot(roms, "", &err);
    if (!m) {
        std::printf("  FAIL boot: %s\n", err.c_str());
        std::exit(1);
    }
    m->prepare(rate, 512);
    m->set_params(v);
    const int n = 512, blocks = int(seconds * rate / n);
    std::vector<float> in(n), out;
    std::mt19937 rng(11);
    std::normal_distribution<float> nd(0, 0.05f);
    std::vector<float> ol(n), orr(n);
    double c = 0;
    long a = 0;
    for (int k = 0; k < blocks; k++) {
        if (at(k, *m, v)) m->set_params(v);
        for (auto& x : in) x = nd(rng);
        const float* ins[2] = {in.data(), in.data()};
        kit_test::allocations = 0;
        kit_test::counting = true;
        const double c0 = thread_cpu();
        m->process(ins, ol.data(), orr.data(), n);
        c += thread_cpu() - c0;
        kit_test::counting = false;
        a += kit_test::allocations;
        out.insert(out.end(), ol.begin(), ol.end());
        out.insert(out.end(), orr.begin(), orr.end());
    }
    if (cpu) *cpu = c / seconds;
    if (allocs) *allocs = a;
    return out;
}

auto none = [](int, kit::Machine&, std::vector<float>&) { return false; };

// a setting's host parameter index by id
int param_index(const kit::MachineType& t, const char* id) {
    for (size_t i = 0; i < t.info.params.size(); i++)
        if (t.info.params[i].id == id) return int(i);
    std::printf("  FAIL no parameter %s\n", id);
    std::exit(1);
}

// the firmware's own numbers for each setting parameter, from the machine's state ("vv2 A B 16=84 ...
// b16=73 ..."), by parameter index; the parameter's NRPN number is in its help text
std::map<size_t, int> fw_of(const kit::MachineType& t, const std::string& state) {
    std::map<std::pair<int, int>, size_t> idx;   // (engine, nrpn) -> parameter
    for (size_t i = 0; i < t.info.params.size(); i++) {
        const std::string& h = t.info.params[i].help;
        const size_t at = h.find("as NRPN ");
        if (at == std::string::npos) continue;
        idx[{h.rfind("Engine B", 0) == 0 ? 1 : 0, std::atoi(h.c_str() + at + 8)}] = i;
    }
    std::map<size_t, int> out;
    std::istringstream in(state);
    std::string tok;
    in >> tok >> tok >> tok;
    while (in >> tok) {
        const int e = tok[0] == 'b' ? 1 : 0;
        const size_t eq = tok.find('=');
        const auto it = idx.find({e, std::atoi(tok.c_str() + e)});
        if (eq != std::string::npos && it != idx.end()) out[it->second] = std::atoi(tok.c_str() + eq + 1);
    }
    return out;
}
std::map<size_t, int> fw_values(const kit::MachineType& t, kit::Machine& m) { return fw_of(t, m.state()); }
std::string fw_str(const kit::MachineType& t, kit::Machine& m, int i) {
    const auto v = fw_values(t, m);
    const auto it = v.find(size_t(i));
    return it == v.end() ? std::string() : std::to_string(it->second);
}

// the host taking what the panel offers: adopted values written into v
bool take_offer(const kit::PanelState& p, std::vector<float>& v) {
    bool any = false;
    for (size_t i = 0; i < p.adopt.size() && i < v.size(); i++)
        if (!std::isnan(p.adopt[i])) v[i] = p.adopt[i], any = true;
    return any;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s FIRMWARE_DIR [--quick | --host-flow]\n", argv[0]);
        return 2;
    }
    const bool quick = argc > 2 && !std::strcmp(argv[2], "--quick");
    const auto& t = vverbplug::machine_type();
    auto roms = kit_test::load_roms(t, argv[1]);
    std::printf("firmware: %s\n", roms.describe(t.info.roms).c_str());
    if (!roms.complete()) return 2;
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };

    // 2b, also alone with --loads
    auto loads = [&] {
        std::printf("2b. memory loads by MIDI, timed on the unit (the machine's load timing rests on these)\n");
        {
            // per load: when the firmware shows the memory (its current-memory word), the longest pause
            // between two DSP writes on the link, and when the writes end; run until 3 s without a write
            vverb::Unit u;
            std::string err;
            check(u.power_on(roms.bytes(0), false, &err, 2000), "power-on" + err);
            std::printf("       the firmware's timer tick: %.3f ms of unit time (an encoder's quadrature state lasts one)\n",
                        double(u.sys.timer0.load + 1) * u.sys.steps_per_timer_count() / 16000.0);
            double worst_shown = 0, worst_gap = 0, worst_end = 0, worst_after = 0;
            bool shown_after = true;
            std::string slow, late;
            // VVERB_ALL_LOADS: every memory and every stored combi (else memories 1-14 and every 7th)
            const bool all = std::getenv("VVERB_ALL_LOADS") != nullptr;
            std::vector<std::pair<int, int>> loads;   // (engine or 2 for a combi, number)
            for (int prog = 1; prog <= 200; prog += (all || prog < 14 ? 1 : 7)) loads.push_back({0, prog});
            for (int c = 1; all && c <= 200; c++)
                if (!u.combi_name(c).empty()) loads.push_back({2, c});
            for (auto [eng, prog] : loads) {
                const double t0 = u.ms();
                const uint32_t want_a = eng == 0 ? uint32_t(prog) : 0;
                const uint32_t a0 = u.sys.r32(0xC0200680), b0 = u.sys.r32(0xC0200684);
                u.program(eng, prog);
                double shown = -1, last = t0, gap = 0;
                uint64_t n = u.link.write_cmds;
                u.board.in_n = 0;
                while (u.ms() - last < 3000 && u.ms() - t0 < 20000) {
                    u.board.in_pos = u.board.out_n = 0;
                    u.run_block();
                    if (shown < 0 && (eng == 0 ? u.sys.r32(0xC0200680) == want_a   // kSingleA
                                               : (u.sys.r32(0xC0200680) != a0 || u.sys.r32(0xC0200684) != b0 || u.ms() - t0 > 50)))
                        shown = u.ms() - t0;
                    if (u.link.write_cmds != n) {
                        n = u.link.write_cmds;
                        if (u.ms() - t0 > 1) gap = std::max(gap, u.ms() - last);
                        last = u.ms();
                    }
                }
                const double end = last - t0;
                if (shown >= 0 && end - shown > worst_after) worst_after = end - shown, late = (eng == 2 ? "combi " : "memory ") + std::to_string(prog);
                if (shown > worst_shown) slow = std::to_string(prog);
                worst_shown = std::max(worst_shown, shown), worst_gap = std::max(worst_gap, gap), worst_end = std::max(worst_end, end);
                shown_after = shown_after && shown >= 0;
            }
            char b[400];
            std::snprintf(b, sizeof b, "%s: shown after %.0f ms at most (memory %s), "
                                       "DSP writes end %.0f ms after the change at most and %.0f ms after the load shows (%s), longest pause inside a load %.0f ms",
                          all ? "all 200 memories on engine A and every stored combi" : "memories 1-14 and every 7th to 200 on engine A",
                          worst_shown, slow.c_str(), worst_end, worst_after, late.c_str(), worst_gap);
            check(shown_after && worst_shown < 4000 && worst_after < 2000 && worst_gap < 100,
                  std::string(b) + " (the machine: a load not shown is given up after 4000 ms; its texts wait for its writes to end, "
                                   "a pause of 100 ms or 2000 ms after it shows; before audio, 500 ms without a write ends it)");
        }
    };
    // 2c, also alone with --names: every setting of every algorithm, every value's display text
    // (the firmware's own drawing code); a setting whose texts are mostly words must be a list in
    // the editor, not a slider
    auto word_lists = [&] {
        std::printf("2c. settings whose values are words are lists: every value of every setting, memories 1-14\n");
        vverb::Unit u;
        std::string err;
        check(u.power_on(roms.bytes(0), false, &err, 2000), "power-on" + err);
        auto word = [](const char* x) { return kit_test::readout_is_word(x); };   // the kit's rule
        std::map<int, std::string> wrong;   // NRPN -> why
        int settings = 0, lists = 0;
        std::set<int> seen;
        for (int prog = 1; prog <= 14; prog++) {
            u.program(0, prog);
            for (double t0 = u.ms(); u.ms() - t0 < 1500;) {
                u.board.in_n = 0, u.board.in_pos = u.board.out_n = 0;
                u.run_block();
            }
            while (!vv_arm7_settled(u.sys.cpu())) u.sys.run(1);
            for (int slot = 0, n = vverbplug::display_slots(u, 0); slot < n; slot++) {
                const int nrpn = vverbplug::display_slot_nrpn(u, 0, slot), top = vverbplug::display_slot_max(u, 0, slot);
                if (nrpn < 0 || top < 0) continue;
                int words = 0, drawn = 0;
                std::string first, last;
                for (int v = 0; v <= top; v++) {
                    char b[24];
                    if (!vverbplug::display_text(u, 0, slot, v, b)) continue;
                    drawn++;
                    words += word(b);
                    (first.empty() ? first : last) = b;
                }
                if (!drawn) continue;
                settings++;
                seen.insert(nrpn);
                const bool named = words * 2 > drawn, list = vverbplug::setting_named(nrpn);
                lists += named;
                if (named && !list)
                    wrong[nrpn] = "memory " + std::to_string(prog) + " NRPN " + std::to_string(nrpn) + " (" + std::to_string(words) + " of " +
                                  std::to_string(drawn) + " words, \"" + first + "\" .. \"" + last + "\") is a " + (list ? "list" : "slider");
            }
        }
        std::string why;
        for (auto& [k, w] : wrong) why += "; " + w;
        check(wrong.empty(), std::to_string(settings) + " settings over 14 algorithms (" + std::to_string(seen.size()) + " NRPN numbers), " +
                                 std::to_string(lists) + " of them mostly words: every one of those is a list (a few stepped numbers, Xover's slopes, are lists too)" + why);
    };
    // 2d, also alone with --overrun: the chorus (77 and 182 most often) reads past its delay line at
    // its LFO's peak, at addresses the manual leaves undefined (core/SOURCE.md A7). Here memory 77
    // does so 68 s after it is chosen (before A7 the DSP stopped there, silent from then on). 75 s
    // of noise on A translated and on B interpreted: the DSP keeps running and the output is not silent.
    auto overrun = [&] {
        std::printf("2d. the chorus's read past its delay line (A7): the DSP keeps running\n");
        std::string got;
        bool all = true;
        const double sec = 75.0;
        for (int engine = 0; engine < 2; engine++) {
            const bool interp = engine == 1;
            vverbplug::set_interpreted(interp);
            auto v = defaults(t);
            v[engine ? ProgB : ProgA] = 77;
            std::string status;
            double stopped = -1;
            auto out = run(t, roms, 48000, v, sec, [&](int k, kit::Machine& mm, std::vector<float>&) {
                if (k % 94 == 0 || k == int(sec * 48000 / 512) - 1) {   // about once a second
                    status = mm.readouts().status;
                    if (!status.empty() && stopped < 0) stopped = k * 512.0 / 48000;
                }
                return false;
            });
            double e = 0;
            for (size_t i = out.size() / 2; i < out.size(); i++) e += double(out[i]) * out[i];
            all = all && status.empty() && e > 1e-6;
            char at[40] = "";
            if (stopped >= 0) std::snprintf(at, sizeof at, " (at %.0f s)", stopped);
            got += std::string("\n         ") + (engine ? "B 77 interpreted" : "A 77 translated") +
                   (status.empty() ? ": running" : at + std::string(": ") + status) + (e > 1e-6 ? "" : ", silent");
        }
        vverbplug::set_interpreted(false);
        check(all, "memory 77 (chorus), 75 s of noise: the DSP keeps running" + got);
    };
    // 9, also alone with --host-flow
    auto host_flow = [&] {
        std::printf("9. through kit::Host as the plugin drives it: its timer adopts what the firmware offers\n");
        std::printf("   (Host::adopt, no set_params), and a parameter change goes out through the worker's set_params\n");
        {
            using kit_test::Params;
            auto open = [&](Params& p, const std::string& state) {
                auto h = std::make_unique<kit::Host>(t, p.ptrs());
                h->prepare(48000, 512);
                std::string err;
                auto mm = t.boot(roms, state, &err);
                if (!mm) {
                    std::printf("  FAIL boot: %s\n", err.c_str());
                    std::exit(1);
                }
                h->install(std::move(mm));
                return h;
            };
            std::mt19937 rng(3);
            std::normal_distribution<float> nd(0, 0.05f);
            // noise in 10 ms blocks; each block's output RMS into `rms` if given
            auto play = [&](kit::Host& h, double sec, std::vector<double>* rms = nullptr) {
                const int n = 480;
                std::vector<float> in(n), l(n), r(n);
                for (int k = 0; k < int(sec * 100 + 0.5); k++) {
                    for (auto& x : in) x = nd(rng);
                    const float* ins[2] = {in.data(), in.data()};
                    h.process(ins, l.data(), r.data(), n);
                    if (rms) {
                        double e = 0;
                        for (int i = 0; i < n; i++) e += double(l[size_t(i)]) * l[size_t(i)] + double(r[size_t(i)]) * r[size_t(i)];
                        rms->push_back(std::sqrt(e / (2 * n)));
                    }
                }
                h.refresh_readouts();
                h.refresh_panel();
            };
            auto engine_a = [&](const std::map<size_t, int>& f) {
                std::map<size_t, int> a;
                for (auto& [i, x] : f)
                    if (t.info.params[i].help.rfind("Engine A", 0) == 0) a[i] = x;
                return a;
            };
            {
                // a memory chosen from the host after the plugin has adopted the firmware's values: the
                // memory as the flash holds it, not with the previous memory's settings sent over it
                auto choose = [&](bool adopt_first, int prog) {
                    Params p(t.info);
                    auto h = open(p, "");
                    play(*h, 0.5);
                    if (adopt_first) check(kit_test::adopt(*h, p), "  the plugin adopts the power-on memories' settings");
                    p.v[ProgA].store(float(prog));
                    h->sync();
                    play(*h, 5.0);
                    return std::make_pair(engine_a(fw_of(t, h->machine_state())), h->readouts());
                };
                const auto clean = choose(false, 50), after = choose(true, 50);
                int differ = 0;
                std::string d;
                for (auto& [i, x] : clean.first) {
                    const auto it = after.first.find(i);
                    if (it == after.first.end() || it->second != x)
                        differ++, d += " " + t.info.params[i].id + " " + std::to_string(x) + "->" + (it == after.first.end() ? "?" : std::to_string(it->second));
                }
                check(!clean.first.empty() && differ == 0, "memory 50 chosen after an adoption: engine A holds memory 50's " +
                                                            std::to_string(clean.first.size()) + " settings as a clean load does (" +
                                                            std::to_string(differ) + " differ" + d + ")");
                const auto two = choose(true, 2);
                const size_t decay = size_t(param_index(t, "decay")), bdecay = size_t(param_index(t, "bDecay"));
                check(!two.second.param[decay].empty() && two.second.param[decay] == two.second.param[bdecay],
                      "memory 2 chosen on A after an adoption: DECAY reads '" + two.second.param[decay] + "', as engine B's memory 2 ('" +
                          two.second.param[bdecay] + "')");
            }
            {
                // a memory change on engine A, memories 2-14 (each a different algorithm) in turn: while
                // the new texts are made a readout shows the old text or busy ("\u2026"), then the
                // new text; never anything else (a step number in no unit, "53" before "3.71 s")
                Params p(t.info);
                auto h = open(p, "");
                play(*h, 0.5);
                kit_test::adopt(*h, p);
                double worst = 0;
                int other = 0;
                std::string other_at;
                auto before = h->readouts().param;
                for (int prog = 2; prog <= 14; prog++) {
                    p.v[ProgA].store(float(prog));
                    h->sync();
                    std::vector<std::vector<std::string>> seen;
                    double final_at = 0;
                    for (int k = 0; k < 4.0 / 0.0213; k++) {   // 1024-frame steps over 4 s
                        play(*h, 1024 / 48000.0);
                        seen.push_back(h->readouts().param);
                        if (seen.size() < 2 || seen.back() != seen[seen.size() - 2]) final_at = (k + 1) * 1024 / 48000.0;
                    }
                    const auto& fin = seen.back();
                    for (auto& r : seen)
                        for (size_t i = NumParams; i < r.size(); i++)
                            if (r[i] != fin[i] && r[i] != before[i] && r[i] != "\u2026" && !r[i].empty())
                                other++, other_at = " (memory " + std::to_string(prog) + ": " + t.info.params[i].id + " \"" + r[i] + "\" before \"" + fin[i] + "\")";
                    worst = std::max(worst, final_at);
                    before = fin;
                }
                char b[240];
                std::snprintf(b, sizeof b, "memories 2-14 chosen in turn on A: each readout shows its old text or busy, then the new text, nothing between (%d other%s); final after %.2f s at most",
                              other, other_at.c_str(), worst);
                check(other == 0, b);
            }
            {
                // engine A loads memory 3 while engine B's DECAY is automated every 64 ms for 6 s: each of
                // A's readouts is text again within the load's own write time (kLoadWritesMs), and stays
                // text however B's setting moves
                Params p(t.info);
                auto h = open(p, "");
                play(*h, 0.5);
                kit_test::adopt(*h, p);
                const size_t bdecay = size_t(param_index(t, "bDecay"));
                p.v[ProgA].store(3.0f);
                h->sync();
                const double hold = 2.0;   // the machine's kLoadWritesMs
                int busy_late = 0, shown = 0;
                std::string late_at;
                for (int k = 0; k < int(6.0 / (1024 / 48000.0)); k++) {
                    if (k % 3 == 0) {   // every 64 ms
                        p.v[bdecay].store(float(20 + (k / 3) % 60));
                        h->sync();
                    }
                    play(*h, 1024 / 48000.0);
                    const double at = (k + 1) * 1024 / 48000.0;
                    if (at < hold + 0.3) continue;   // the load (shown within about 10 ms), then its texts made (4 a block)
                    const auto r = h->readouts().param;
                    for (size_t i = NumParams; i < NumParams + (r.size() - NumParams) / 2; i++)   // engine A's
                        if (!r[i].empty()) {
                            shown++;
                            if (r[i] == "\u2026") busy_late++, late_at = " (" + t.info.params[i].id + " at " + std::to_string(at) + " s)";
                        }
                }
                check(shown > 0 && busy_late == 0, "memory 3 on A while B's DECAY moves every 64 ms: A's readouts are text from " + std::to_string(hold + 0.3).substr(0, 4) +
                                                       " s on (" + std::to_string(busy_late) + " busy of " + std::to_string(shown) + late_at + ")");
            }
            {
                // a combi: its loads done when the firmware holds the combi's memories; a change after it
                // is an edit, not a reload; a session under it keeps its edits
                Params p(t.info);
                auto h = open(p, "");
                play(*h, 0.5);
                kit_test::adopt(*h, p);
                const auto before_combi = h->readouts().param;
                p.v[Combi].store(2);
                h->sync();
                std::vector<std::vector<std::string>> seen;
                double final_at = 0;
                for (int k = 0; k < 6.0 / 0.0213; k++) {   // 1024-frame steps over 6 s
                    play(*h, 1024 / 48000.0);
                    seen.push_back(h->readouts().param);
                    if (seen.size() < 2 || seen.back() != seen[seen.size() - 2]) final_at = (k + 1) * 1024 / 48000.0;
                }
                const auto& at6 = seen.back();
                int texts = 0, other = 0;
                std::string other_at;
                for (size_t i = NumParams; i < at6.size(); i++) texts += !at6[i].empty();
                for (auto& r : seen)
                    for (size_t i = NumParams; i < r.size(); i++)
                        if (r[i] != at6[i] && r[i] != before_combi[i] && r[i] != "\u2026" && !r[i].empty())
                            other++, other_at = " (" + t.info.params[i].id + " \"" + r[i] + "\" before \"" + at6[i] + "\")";
                char cb[200];
                std::snprintf(cb, sizeof cb, "combi 2 chosen: its %d readouts show the old text or busy, then the display's text, nothing between (%d other%s); final after %.2f s",
                              texts, other, other_at.c_str(), final_at);
                check(texts > 20 && other == 0 && final_at < 4.0, cb);
                check(kit_test::adopt(*h, p) && std::lround(p.v[ProgA].load()) == 98 && std::lround(p.v[ProgB].load()) == 16,
                      "  and its memories are offered (A 98, B 16)");
                play(*h, 0.3);
                // the first of engine A's settings the combi's memory has, with room to move
                int dry = -1, was = 0;
                for (auto& [i, x] : engine_a(fw_of(t, h->machine_state())))
                    if (dry < 0 && t.info.params[i].max >= 10) dry = int(i), was = x;
                check(dry >= 0, "  engine A's memory 98 has settings (" + (dry >= 0 ? t.info.params[size_t(dry)].id : std::string("none")) + ")");
                if (dry < 0) return;
                const int want = was > int(t.info.params[size_t(dry)].max) / 2 ? was - 5 : was + 5;
                std::vector<double> before, after;
                play(*h, 0.5, &before);
                p.v[size_t(dry)].store(float(want));
                h->sync();
                double landed = -1;
                for (int k = 0; k < 300; k++) {
                    play(*h, 0.01, &after);
                    if (landed < 0 && fw_of(t, h->machine_state())[size_t(dry)] == want) landed = (k + 1) * 0.01;
                }
                double mean = 0, low = 1e9;
                for (double x : before) mean += x / double(before.size());
                for (double x : after) low = std::min(low, x);
                const double drop = 20 * std::log10(std::max(low, 1e-12) / std::max(mean, 1e-12));
                char b[200];
                std::snprintf(b, sizeof b, "under combi 2, %s %d -> %d from the host: the firmware holds it after %.0f ms, the quietest 10 ms is %.1f dB",
                              t.info.params[size_t(dry)].id.c_str(), was, want, landed * 1e3, drop);
                check(landed > 0 && landed < 0.5 && drop > -20, std::string(b) + " (an edit, not a reload of both engines)");
                const std::string st = h->machine_state();
                Params p2(t.info);
                for (size_t i = 0; i < p.v.size(); i++) p2.v[i].store(p.v[i].load());
                auto h2 = open(p2, st);
                play(*h2, 3.0);
                const int got = fw_of(t, h2->machine_state())[size_t(dry)];
                check(got == want, "a session saved under combi 2 reopens with " + t.info.params[size_t(dry)].id + " " + std::to_string(got) + " (saved " + std::to_string(want) + ")");
            }
        }
    };
    // the DSP program's two blocks hold for every algorithm with a dry path (memories 1-10 are
    // algorithms 0-9), 48 kHz
    auto latency_all = [&] {
        std::string got;
        bool all = true;
        for (int prog = 1; prog <= 10; prog++) {
            kit_test::Params p(t.info);
            auto dry = defaults(t);
            dry[ProgA] = float(prog), dry[Inputs] = 0, dry[Output] = 0;
            for (size_t i = 0; i < dry.size(); i++) p.v[i].store(dry[i]);
            kit::Host host(t, p.ptrs());
            std::string err;
            host.prepare(48000, 512);
            host.install(t.boot(roms, "vv2 " + std::to_string(prog) + " 2 0=71 1=0", &err));
            const int total = 24000, at = 4800;
            std::vector<float> in(size_t(total), 0.0f), l(size_t(total), 0.0f), r(size_t(total), 0.0f);
            in[size_t(at)] = 0.5f;
            for (int a = 0; a < total; a += 512) {
                const float* ins[2] = {in.data() + a, in.data() + a};
                host.process(ins, l.data() + a, r.data() + a, std::min(512, total - a));
            }
            int pk = 0;
            for (int i = 0; i < total; i++)
                if (std::fabs(l[size_t(i)]) > std::fabs(l[size_t(pk)])) pk = i;
            all = all && pk - at == int(host.latency());
            got += " " + std::to_string(prog) + ":" + std::to_string(pk - at);
        }
        check(all, "48 kHz, memories 1-10 (algorithms 0-9) with DRY 0 dB and FX LEVEL off: the impulse peaks at the latency told (80) on each:" + got);
    };
    // each algorithm on its longest settings (memories 1-14 are algorithms 0-13), engine A alone,
    // booted with them as a session (the host's first values only note where it stands)
    // A ring on engine A alone (memory `prog`, booted with `state`, 3 s of silence first): from the
    // end of one second of noise to the last 512-sample block whose louder channel's RMS is above
    // 60 dB under its loudest block, run for `limit` seconds; a ring reaching the last 2 s of that is
    // taken along the last 8 s's slope (exact = false). No allowance for standing residue.
    auto ring_of = [&](int prog, const std::string& state, double limit, bool* exact) {
        kit_test::Params p(t.info);
        auto d = defaults(t);
        d[ProgA] = float(prog), d[Inputs] = 0, d[Output] = 0;
        for (size_t i = 0; i < d.size(); i++) p.v[i].store(d[i]);
        kit::Host h(t, p.ptrs());
        std::string err;
        h.prepare(48000, 512);
        h.install(t.boot(roms, state, &err));
        const int n = 512;
        std::vector<float> in(n, 0.0f), ol(n), orr(n);
        const float* ins[2] = {in.data(), in.data()};
        const double settle = std::getenv("VVERB_RING_SETTLE") ? std::atof(std::getenv("VVERB_RING_SETTLE")) : 3.0;   // as the kit's tail check
        for (int k = 0; k < int(settle * 48000 / n); k++) h.process(ins, ol.data(), orr.data(), n);
        std::mt19937 rng(5);
        std::normal_distribution<float> nd(0, 0.1f);
        const int burst = 48000 / n;
        const double per = double(n) / 48000;
        std::vector<double> db;
        double peak = -300;
        const int total = burst + int(limit / per) + 1;
        for (int k = 0; k < total; k++) {
            for (auto& x : in) x = k < burst ? nd(rng) : 0.0f;
            h.process(ins, ol.data(), orr.data(), n);
            double el = 0, er = 0;
            for (int i = 0; i < n; i++) el += double(ol[size_t(i)]) * ol[size_t(i)], er += double(orr[size_t(i)]) * orr[size_t(i)];
            const double L = 10 * std::log10(std::max(el, er) / n + 1e-30);
            db.push_back(L);
            peak = std::max(peak, L);
        }
        if (peak < -120) {   // nothing comes out
            *exact = true;
            return 0.0;
        }
        // the last block above the line, as the kit's tail check takes it (a modulated tail dips
        // under the line and comes back)
        int last = -1;
        for (int k = burst; k < total; k++)
            if (db[size_t(k)] > peak - 60) last = k;
        const double ring = last < 0 ? 0.0 : (last + 1 - burst) * per;
        if (ring < limit - 2.0) {
            *exact = true;
            return ring;
        }
        *exact = false;
        const size_t m = size_t(8.0 / per), e = db.size();
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (size_t i = e - m; i < e; i++) {
            const double x = double(i) * per, y = db[i];
            sx += x, sy += y, sxx += x * x, sxy += x * y;
        }
        const double slope = (double(m) * sxy - sx * sy) / (double(m) * sxx - sx * sx);
        if (slope > -0.01) return 1e4;
        return limit + std::max(0.0, db.back() - (peak - 60)) / -slope;
    };
    // --preset-tails FIRST STEP: the kit's tail check on factory presets FIRST, FIRST+STEP, ... (to
    // run all 301 in several processes; with KIT_TAIL_MEASURE and KIT_TAIL_VERBOSE it prints each ring)
    if (argc > 4 && !std::strcmp(argv[2], "--preset-tails")) {
        std::vector<kit_test::Setting> part;
        {
            kit_test::Params p(t.info);
            kit::Host h(t, p.ptrs());
            std::string err;
            h.prepare(48000, 512);
            h.install(t.boot(roms, "", &err));
            const auto presets = h.presets();
            for (size_t i = size_t(std::atoi(argv[3])); i < presets.size(); i += size_t(std::max(1, std::atoi(argv[4]))))
                part.push_back({presets[i].name, presets[i].values});
        }
        return kit_test::run_tail_check(t, roms, part, 3.0, 1 << 30);
    }
    // --ring P "vv2 P 2 n=v ..." [limit]: one ring, as ring_of measures it
    if (argc > 4 && !std::strcmp(argv[2], "--ring")) {
        bool ex = false;
        const double r = ring_of(std::atoi(argv[3]), argv[4], argc > 5 ? std::atof(argv[5]) : 400, &ex);
        std::printf("memory %s, %s: %s%.1f s\n", argv[3], argv[4], ex ? "" : "over (along the slope) ", r);
        return 0;
    }
    // each algorithm on the longest settings --tail-search found (engine A alone, DRY off), and Delay
    // and Xover at 99 % feedback (their tail told from the settings)
    const char* kLongestFound[14] = {
        "vv2 1 2 0=0 1=51 2=100 3=0 4=0 5=90 6=78 7=3 8=24 9=29 10=86 11=63 12=0 13=0 14=0 15=99 16=100 18=29 27=1 28=33 29=16 30=0 31=0 32=40 33=100 34=100 35=100 36=400 37=280 38=362",
        "vv2 2 2 0=0 1=55 2=65 3=0 4=200 7=0 8=53 9=29 10=0 11=0 12=0 15=99 16=100 17=130 18=29 19=49 25=100 26=200 27=0 28=0 29=38",
        "vv2 3 2 0=0 1=57 2=100 3=33 4=0 7=0 8=86 9=29 10=0 11=0 12=0 15=99 16=100 17=0 18=29 25=100 26=200 27=0 28=35 29=28",
        "vv2 4 2 0=0 1=62 2=100 3=9 4=200 7=0 8=42 9=17 10=0 11=0 12=0 15=99 16=100 17=0 18=29 19=38 20=12 25=100 27=0 28=27 29=27",
        "vv2 5 2 0=0 1=53 2=82 4=200 9=29 10=0 11=0 12=0 15=99 16=100 17=0 18=0 25=100 27=0 28=9 29=67 40=100 41=61 42=49 43=42 44=46 45=10 46=91 47=33 48=31 49=67 50=108 51=156",
        "vv2 6 2 0=0 1=55 4=200 10=122 11=0 12=0 15=99 16=100 18=29 19=34",
        "vv2 7 2 0=0 1=53 4=200 10=111 11=66 12=0 15=99 16=100 18=29 20=5 21=24 25=100 26=154",
        "vv2 8 2 0=0 1=49 4=200 10=100 11=82 12=0 15=99 16=100 18=29 22=39 25=100 26=150",
        "vv2 9 2 0=0 1=54 52=94 53=0 54=64 55=0 60=350 61=500 62=100 63=72 67=0 68=74 69=500 70=100 71=72 75=100 109=147 110=0 111=34 112=0",
        "vv2 10 2 0=0 1=55 56=0 57=2 58=66 59=1 60=300 61=600 62=100 63=100 64=44 65=3 66=0 67=17 68=43 69=600 70=100 71=88 72=0 73=58 74=0 75=50 76=44 77=600 78=100 79=55 80=0 81=0 82=55 83=77",
        "vv2 11 2 52=0 53=0 54=0 55=0 84=100 85=8 86=100 87=0 95=0 96=160 97=50 98=100 99=2 100=0 103=18 105=50 106=199 107=0 108=0 109=0 110=40 111=0 112=40 113=100 114=0 115=0 116=0",
        "vv2 12 2 84=55 85=4 88=8 89=99 90=99 91=100 92=0 93=0 94=130 95=99 101=0 102=99 103=36 104=100 105=40 113=31 114=62 115=290 116=192",
        "vv2 13 2 84=69 85=12 95=74 103=36 105=50 113=26 114=105 115=259 116=169",
        "vv2 14 2 117=84 118=6 119=0 120=4 121=150 122=99 123=137 124=10 125=0 126=183 127=34 128=0 129=0 130=0 131=0 132=334",
    };
    const char* kAlgNames[14] = {"V-VERB", "HALL", "CATHEDRAL", "THEATER", "GOLD PLATE", "AMBIENCE", "GATED",
                                 "REVERSE", "DELAY", "XOVER", "CHORUS", "PHASER", "TREMOLO", "COMPRESSOR"};
    // --extremes: each algorithm on the longest settings --tail-search found, and Delay and Xover at
    // 99 % feedback, measured as ring_of measures them (to 400 s, no residue allowance). Printed, not
    // judged: the tail told covers the factory memories and combis, and these ring longer.
    auto extremes = [&] {
        std::printf("each algorithm on its longest settings found (printed, not judged against the tail told, %.0f s)\n",
                    t.info.tail_seconds);
        auto one = [&](const std::string& name, int prog, const char* state) {
            bool ex = false;
            const double r = ring_of(prog, state, 400, &ex);
            std::printf("       %-26s rings %s%.1f s\n", name.c_str(), ex ? "" : "over ", r);
            std::fflush(stdout);
        };
        for (int prog = 1; prog <= 14; prog++)
            one(std::to_string(prog) + " " + kAlgNames[prog - 1], prog, kLongestFound[prog - 1]);
        one("9 DELAY, feedback 99 %", 9, "vv2 9 2 0=0 61=600 62=199 69=600 70=199");
        one("10 XOVER, feedback 99 %", 10, "vv2 10 2 0=0 61=600 62=199 69=600 70=199 77=600 78=199");
    };
    // 10: where the unit holds, the tail told is endless: FEEDB at +100 % on Delay and Xover, the
    // chorus's feedback at +100 %, the phaser's resonance at its top
    auto endless_tails = [&] {
        std::printf("10. where the unit holds, the tail told is endless\n");
        auto told = [&](int prog, const char* state) {
            kit_test::Params p(t.info);
            auto d = defaults(t);
            d[ProgA] = float(prog), d[Inputs] = 0, d[Output] = 0;
            for (size_t i = 0; i < d.size(); i++) p.v[i].store(d[i]);
            kit::Host h(t, p.ptrs());
            std::string err;
            h.prepare(48000, 512);
            h.install(t.boot(roms, state, &err));
            std::vector<float> z(512, 0.0f), l(512), r(512);
            const float* zi[2] = {z.data(), z.data()};
            for (int k = 0; k < 200; k++) h.process(zi, l.data(), r.data(), 512);
            h.sync();
            return h.tail();
        };
        const double off = told(9, "vv2 9 2 62=150");
        check(off >= 0 && std::isfinite(off), "9 DELAY at FEEDB +50 %: the fixed tail (" + std::to_string(off) + " s)");
        for (auto [name, prog, state] : {std::tuple{"9 DELAY at FEEDB +100 %", 9, "vv2 9 2 62=200"},
                                          {"10 XOVER at FEEDB -100 %", 10, "vv2 10 2 70=0"},
                                          {"11 CHORUS at feedback +100 %", 11, "vv2 11 2 106=200"},
                                          {"12 PHASER at its top resonance", 12, "vv2 12 2 89=100"}}) {
            const double x = told(prog, state);
            check(std::isinf(x), std::string(name) + ": endless (" + std::to_string(x) + ")");
        }
    };
    // --tail-search P: memory P's algorithm (1-14) on engine A alone, its longest ring searched for:
    // from the longest settings found so far (kLongestFound; the first search started from SIZE,
    // DECAY, DAMPING, BASS and V-Verb's band decays at their tops), each slot set to its lowest and
    // its highest value in turn, kept where the ring grows, twice round. DRY off; FX LEVEL fixed;
    // Delay and Xover with FEEDB at 0 % (their lines' feedback is measured apart: --extremes) and the
    // chorus at 99 % feedback; the phaser's resonance one below its top (at the top it
    // holds). Rings as ring_of measures them, to 15 s while searching, then the best to its end.
    if (argc > 3 && !std::strcmp(argv[2], "--tail-search")) {
        const int prog = std::atoi(argv[3]);
        std::map<int, int> val, top;   // NRPN -> value, highest
        {
            vverb::Unit u;
            std::string err;
            if (!u.power_on(roms.bytes(0), false, &err, 2000)) return 1;
            u.program(0, prog);
            for (double t0 = u.ms(); u.ms() - t0 < 1500;) {
                u.board.in_n = 0, u.board.in_pos = u.board.out_n = 0;
                u.run_block();
            }
            while (!vv_arm7_settled(u.sys.cpu())) u.sys.run(1);
            for (int slot = 0, n = vverbplug::display_slots(u, 0); slot < n; slot++) {
                const int nrpn = vverbplug::display_slot_nrpn(u, 0, slot);
                if (nrpn < 0) continue;
                top[nrpn] = vverbplug::display_slot_max(u, 0, slot);
                val[nrpn] = int(u.sys.r32(0xC0213D3C + 4 * uint32_t(slot)));
            }
        }
        {   // from the longest settings found so far (kLongestFound) over the memory's own
            std::istringstream is(std::string(kLongestFound[prog - 1]).substr(4));
            int p0, eng;
            is >> p0 >> eng;
            std::string kv;
            while (is >> kv) {
                const auto eq = kv.find('=');
                const int n = std::atoi(kv.c_str()), v = std::atoi(kv.c_str() + eq + 1);
                if (val.count(n)) val[n] = std::min(v, top[n]);
            }
        }
        // the levels only scale: DRY off (the dry path in the loudest block would shorten the ring),
        // FX LEVEL as the memory has it
        if (val.count(0)) val[0] = 0;
        // Delay and Xover: the lines' feedback off (FEEDB 0 %, step 100; --extremes measures 99 %)
        for (int fb : {62, 70, 78})
            if (val.count(fb) && (prog == 9 || prog == 10)) val[fb] = 100;
        // Phaser: resonance one below its top (at the top the loop holds: told as endless)
        if (prog == 12 && val.count(89)) val[89] = top[89] - 1;
        const std::set<int> fixed = {0, 1, 62, 70, 78, 89, 106};
        auto state_of = [&](const std::map<int, int>& v) {
            std::string st = "vv2 " + std::to_string(prog) + " 2";
            for (auto& [n, x] : v) st += " " + std::to_string(n) + "=" + std::to_string(x);
            return st;
        };
        auto ring = [&](const std::map<int, int>& v, double limit, bool* exact) { return ring_of(prog, state_of(v), limit, exact); };
        bool ex = false;
        double best = ring(val, 15, &ex);
        std::printf("memory %d, from its longest settings: %.1f s%s\n", prog, best, ex ? "" : " (along the slope)");
        std::fflush(stdout);
        for (int pass = 0; pass < 2; pass++) {
            bool moved = false;
            for (auto& [nrpn, x] : val) {
                if (fixed.count(nrpn)) continue;
                for (int tryv : {0, top[nrpn]}) {
                    if (tryv == x) continue;
                    auto v2 = val;
                    v2[nrpn] = tryv;
                    const double r = ring(v2, 15, &ex);
                    if (r > best * 1.02) {
                        std::printf("  NRPN %d %d -> %d: %.1f s%s\n", nrpn, x, tryv, r, ex ? "" : " (along the slope)");
                        std::fflush(stdout);
                        best = r, x = tryv, moved = true;
                    }
                }
            }
            if (!moved) break;
        }
        double measured = ring(val, std::min(400.0, std::max(30.0, 2 * best + 10)), &ex);
        if (!ex) measured = ring(val, 400, &ex);
        std::printf("memory %d longest: %s rings %.1f s%s\n  state: %s\n", prog, ex ? "" : "over", measured,
                    ex ? "" : " (not down 60 dB by 400 s)", state_of(val).c_str());
        return 0;
    }
    if (argc > 2 && !std::strcmp(argv[2], "--extremes")) {
        extremes();
        return 0;
    }
    if (argc > 2 && !std::strcmp(argv[2], "--endless-tails")) {
        endless_tails();
        std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
        return fails ? 1 : 0;
    }
    if (argc > 2 && !std::strcmp(argv[2], "--latency")) {   // the kit's latency check alone, as section 4 runs it
        auto dry = defaults(t);
        dry[ProgA] = 1, dry[Inputs] = 0, dry[Output] = 0;
        fails += kit_test::run_latency_check(t, roms, dry, "vv2 1 2 0=71 1=0");
        latency_all();
        std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
        return fails ? 1 : 0;
    }
    if (argc > 2 && !std::strcmp(argv[2], "--loads")) {
        loads();
        std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
        return fails ? 1 : 0;
    }
    if (argc > 2 && !std::strcmp(argv[2], "--overrun")) {
        overrun();
        std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
        return fails ? 1 : 0;
    }
    if (argc > 2 && !std::strcmp(argv[2], "--names")) {
        word_lists();
        std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
        return fails ? 1 : 0;
    }
    if (argc > 2 && !std::strcmp(argv[2], "--host-flow")) {
        host_flow();
        std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
        return fails ? 1 : 0;
    }

    std::printf("1. power-on\n");
    std::unique_ptr<kit::Machine> m;
    {
        std::string err;
        const auto t0 = std::chrono::steady_clock::now();
        m = t.boot(roms, "", &err);
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        check(m != nullptr, "boots from the flash image" + (m ? std::string() : ": " + err));
        if (!m) return 1;
        std::printf("       boot, DSP boot and the power-on loads took %.2f s here\n", sec);
        m->prepare(48000, 512);
        m->set_params(defaults(t));
        auto r = m->readouts();
        std::printf("       %s\n", r.panel.c_str());
        check(r.param[ProgA] == "1 V-VERB" && r.param[ProgB] == "2 CONCERT HALL",
              "the firmware restored memory 1 on A and 2 on B (read from its RAM; names from the flash)");
        check(r.panel.find("routing 0") != std::string::npos && r.panel.find("96000 Hz") != std::string::npos,
              "routing 0 and the 96 kHz clock, the settings v1.2's flash image holds");
    }

    {
        // another program than v1.2's is refused, a unit's own memories are not (they differ from unit to unit)
        auto boot_with = [&](size_t at) {
            kit::RomSet r = roms;
            r.slots[0].file.bytes[at] ^= 0x01;
            std::string err;
            auto mm = t.boot(r, "", &err);
            return std::make_pair(mm != nullptr, err);
        };
        const auto code = boot_with(0x1000), memory = boot_with(0x60000 + 0x10);
        check(!code.first && code.second.find("not the REV2496's v1.2 firmware") != std::string::npos,
              "a flash image whose program differs from v1.2's is refused: \"" + code.second + "\"");
        check(memory.first, "one that differs only in its stored memories boots");
    }

    std::printf("2. memories and combis by MIDI\n");
    {
        auto v = defaults(t);
        v[ProgA] = 50;
        v[ProgB] = 120;
        m->set_params(v);   // before audio: loaded here, on this thread
        auto r = m->readouts();
        check(r.param[ProgA] == "50 VINTAGE 250" && r.param[ProgB] == "120 EXCITINGHALL",
              "before audio: A 50 and B 120 are loaded when set_params returns (" + r.param[ProgA] + ", " + r.param[ProgB] + ")");
        v[Combi] = 2;
        m->set_params(v);
        r = m->readouts();
        std::printf("       combi: %s\n       firmware: %s\n", r.param[Combi].c_str(), r.panel.c_str());
        check(r.param[ProgA].rfind("98 ", 0) == 0 && r.param[ProgB].rfind("16 ", 0) == 0 && r.panel.find("routing 6") != std::string::npos,
              "combi 2: the firmware holds the combi record's memories (A 98, B 16) and routing (6)");
        v[Combi] = 0;
        m->set_params(v);
        r = m->readouts();
        check(r.param[ProgA].rfind("50 ", 0) == 0 && r.param[ProgB].rfind("120 ", 0) == 0,
              "combi back to 0: A 50 and B 120 again (" + r.panel + ")");
    }
    {
        // while audio runs: the audio thread sends the MIDI; the firmware takes it in audio time.
        // Memories with other algorithms than the power-on ones run SHARC code not run before.
        for (int interp = 0; interp < 2; interp++) {
            auto v = defaults(t);
            vverbplug::set_interpreted(interp != 0);
            std::string err;
            auto mm = t.boot(roms, "", &err);
            mm->prepare(48000, 512);
            mm->set_params(v);
            std::vector<float> z(512, 0.0f), ol(512), orr(512);
            const float* zi[2] = {z.data(), z.data()};
            for (int k = 0; k < 20; k++) mm->process(zi, ol.data(), orr.data(), 512);
            std::string got;
            long total = 0;
            bool all = true;
            for (int prog : {50, 120, 160, 200, 30}) {
                v[ProgA] = float(prog);
                mm->set_params(v);
                long allocs = 0;
                double worst = 0;
                for (int k = 0; k < int(3.0 * 48000 / 512); k++) {
                    kit_test::allocations = 0;
                    kit_test::counting = true;
                    const double c0 = thread_cpu();
                    mm->process(zi, ol.data(), orr.data(), 512);
                    worst = std::max(worst, thread_cpu() - c0);
                    kit_test::counting = false;
                    allocs += kit_test::allocations;
                }
                const auto ro = mm->readouts();
                const std::string r = ro.param[ProgA] + (ro.status.empty() ? "" : " [" + ro.status + "]");
                all = all && ro.status.empty() && r.rfind(std::to_string(prog) + " ", 0) == 0;
                char line[160];
                std::snprintf(line, sizeof line, "\n         %-18s %5ld allocations, slowest 512-sample block %.1f ms CPU (%.1f ms of audio)", r.c_str(),
                              allocs, worst * 1e3, 512 * 1e3 / 48000);
                got += line;
                total += allocs;
            }
            check(all, std::string(interp ? "interpreted" : "translated") + ": A 50, 120, 160, 200, 30 by MIDI while audio runs, "
                                                                        "3 s each; the firmware holds each" + got);
            check(total == 0, std::string("  and the audio thread allocated nothing") +
                                  (interp ? "" : " (code first reached while audio runs is interpreted, not compiled there)"));
        }
        vverbplug::set_interpreted(false);
    }

    {
        // the delay algorithms (memories 9, 10, 160 among them) run their delay lines in the SDRAM
        // through DMA; once a line has gone round, a tap's address is made outside the SDRAM
        // (core/SOURCE.md A6). 10 s each, on A and on B: the DSP keeps running and the output is not silent.
        std::string got;
        bool all = true;
        for (int engine = 0; engine < 2; engine++)
            for (int prog : {9, 10, 160}) {
                auto v = defaults(t);
                v[engine ? ProgB : ProgA] = float(prog);
                std::string status;
                auto out = run(t, roms, 48000, v, 10.0, [&](int k, kit::Machine& mm, std::vector<float>&) {
                    if (k == int(10.0 * 48000 / 512) - 1) status = mm.readouts().status;
                    return false;
                });
                double e = 0;
                for (size_t i = out.size() / 2; i < out.size(); i++) e += double(out[i]) * out[i];
                all = all && status.empty() && e > 1e-6;
                got += std::string("\n         ") + (engine ? "B " : "A ") + std::to_string(prog) + (status.empty() ? ": running" : ": " + status) +
                       (e > 1e-6 ? "" : ", silent");
            }
        check(all, "delay memories 9, 10 and 160 on each engine, 10 s of noise: the DSP keeps running" + got);
    }

    loads();
    word_lists();
    overrun();

    std::printf("3. interpreter = translator\n");
    {
        auto v = defaults(t);
        v[ProgA] = 50;   // not the power-on memory: code translated while running
        auto jit = run(t, roms, 48000, v, 3.0, none);
        vverbplug::set_interpreted(true);
        auto ip = run(t, roms, 48000, v, 3.0, none);
        double e = 0;
        for (float x : jit) e += double(x) * x;
        check(e > 1e-6, "the output is not silent");
        check(jit == ip, "3 s of noise through A 50 / B 2: translated and interpreted outputs equal, bit for bit");
        vverbplug::set_interpreted(false);
        auto sw = run(t, roms, 48000, v, 3.0, [](int k, kit::Machine&, std::vector<float>&) {
            if (k == 100 || k == 200) { vverbplug::set_interpreted(k == 100); return true; }
            return false;
        });
        vverbplug::set_interpreted(false);
        check(sw == ip, "switched to the interpreter and back while running: the same output");
    }

    if (!quick) {
        kit_test::Spec s;
        s.change_param = ProgA;
        s.change_to = 160;   // an algorithm the power-on memories do not run: SHARC code first reached while audio runs
        s.settle_seconds = 3.0;   // the firmware loads the memory in about a second of unit time
        s.names_settle = 0.3;     // one setting, as "word sliders" waits: 270 of them, the memory lists not stepped
        s.tail_preset_every = std::getenv("VVERB_ALL_TAILS") ? 1 : 25;   // 300-odd memories and combis
        // PRESET one detent clockwise, then OK: engine A loads memory 2, offered to the host
        s.panel_key = {{vverbplug::kEncoderIds + 1, vverbplug::KeyOk}, ProgA, 1.5};
        s.panel_override = {{vverbplug::kEncoderIds + 1, vverbplug::KeyOk}, ProgA, 50.0f, 1.5};
        // a dry path through the unit: engine A memory 1 with DRY at 0 dB and FX LEVEL off, input A to
        // output A (the settings come with the session: the host's first values only note where it stands)
        s.dry = defaults(t);
        (*s.dry)[ProgA] = 1;
        (*s.dry)[Inputs] = 0;   // A
        (*s.dry)[Output] = 0;   // A
        s.dry_state = "vv2 1 2 0=71 1=0";
        fails += kit_test::run_standard_checks(t, roms, s);
        latency_all();
    }

    std::printf("5. front panel\n");
    {
        using namespace vverbplug;
        auto v = defaults(t);
        set_interpreted(true);   // the translator would allocate compiling memory 3's code (2.)
        std::string err;
        auto mm = t.boot(roms, "", &err);
        mm->prepare(48000, 512);
        mm->set_params(v);
        std::vector<float> z(512, 0.0f), ol(512), orr(512);
        const float* zi[2] = {z.data(), z.data()};
        long allocs = 0;
        auto play = [&](double sec) {
            for (int k = 0; k < int(sec * 48000 / 512); k++) {
                kit_test::allocations = 0;
                kit_test::counting = true;
                mm->process(zi, ol.data(), orr.data(), 512);
                kit_test::counting = false;
                allocs += kit_test::allocations;
            }
        };
        auto tap = [&](int id) {
            mm->panel_key(id, true);
            play(0.15);
            mm->panel_key(id, false);
            play(0.8);
        };
        auto dots = [](const kit::PanelState& p) {
            long n = 0;
            for (auto d : p.pixels) n += d;
            return n;
        };
        play(0.5);
        auto p0 = mm->panel();
        check(p0.valid && p0.pixels.size() == 128 * 64 && dots(p0) > 500 && dots(p0) < 128 * 64 - 500,
              "the LCD shows what the firmware drew (" + std::to_string(dots(p0)) + " dark dots of 8192)");
        check(p0.leds[LedEngineA] && !p0.leds[LedEngineB] && p0.leds[Led96], "LEDs: ENGINE A and 96 kHz lit, ENGINE B dark");
        tap(KeyEngineB);
        auto p1 = mm->panel();
        check(p1.leds[LedEngineB] && !p1.leds[LedEngineA] && p1.pixels != p0.pixels, "ENGINE B: its LED lights and the LCD changes");
        // PRESET one detent clockwise, then OK: engine B loads memory 3, and the panel offers it
        mm->panel_key(kEncoderIds + 1, true);
        mm->panel_key(kEncoderIds + 1, false);
        bool ok_lit = false;
        for (int k = 0; k < 20; k++) {
            play(0.05);
            ok_lit = ok_lit || mm->panel().leds[LedOk] != 0;
        }
        check(ok_lit, "a turned PRESET wheel lights OK / TAP (the memory waits for OK)");
        tap(KeyOk);
        play(1.5);
        auto r = mm->readouts();
        auto p2 = mm->panel();
        check(r.param[ProgB].rfind("3 ", 0) == 0, "PRESET + OK on engine B: the firmware holds memory 3 (" + r.param[ProgB] + ")");
        check(p2.adopt.size() >= 2 && p2.adopt[ProgB] == 3.0f && p2.adopt[ProgA] == 1.0f && p2.adopt_serial != 0,
              "and offers it to the host (memory B = 3)");
        take_offer(p2, v);   // the host takes it (memory B = 3, and engine A's settings as the firmware holds them)
        mm->set_params(v);
        play(0.3);
        check(mm->panel().adopt.empty(), "taken: nothing more offered");
        auto before = mm->panel().pixels;
        mm->panel_key(kEncoderIds + 40 + 1, true);   // EDIT A, two detents
        mm->panel_key(kEncoderIds + 40 + 1, false);
        mm->panel_key(kEncoderIds + 40 + 1, true);
        mm->panel_key(kEncoderIds + 40 + 1, false);
        play(0.5);
        check(mm->panel().pixels != before, "EDIT A turned: the LCD shows the new value");
        tap(KeyEdit);
        auto p3 = mm->panel();
        check(p3.leds[LedEdit] != 0, "EDIT: its LED lights");
        check(allocs == 0, "the audio thread allocated nothing for the panel (" + std::to_string(allocs) + ")");
        check(mm->readouts().status.empty(), "the DSP kept running");
        set_interpreted(false);
    }

    std::printf("6. skipping the ARM's waiting loops changes nothing\n");
    {
        using vverb::Unit;
        const auto& flash = roms.bytes(0);
        Unit a, b;   // a skips, b runs every step
        b.sys.set_skip_idle(false);
        std::string err;
        const bool up = a.power_on(flash, true, &err) && b.power_on(flash, true, &err);
        check(up, "both units power on" + (up ? std::string() : ": " + err));
        auto same = [](Unit& x, Unit& y, bool full) {
            if (x.sys.now() != y.sys.now() || x.sys.link_words != y.sys.link_words || x.board.out_n != y.board.out_n ||
                x.board.spi_tx_count != y.board.spi_tx_count || x.sys.glue.leds != y.sys.glue.leds ||
                x.sys.lcd.writes != y.sys.lcd.writes || x.sys.uart_tx != y.sys.uart_tx)
                return false;
            for (size_t i = 0; i < x.board.out_n; i++)
                if (x.board.out_a[i] != y.board.out_a[i] || x.board.out_b[i] != y.board.out_b[i]) return false;
            if (!full) return true;
            vv_arm7_state sx, sy;
            vv_arm7_get_state(x.sys.cpu(), &sx);
            vv_arm7_get_state(y.sys.cpu(), &sy);
            return !std::memcmp(&sx, &sy, sizeof sx) && vv_arm7_icycles(x.sys.cpu()) == vv_arm7_icycles(y.sys.cpu()) &&
                   x.sys.sdram == y.sys.sdram && x.sys.sram == y.sys.sram && !std::memcmp(&x.sys.lcd, &y.sys.lcd, sizeof x.sys.lcd) &&
                   x.sys.log == y.sys.log;
        };
        long blocks = 0, differ = 0;
        uint32_t seed = 1;
        auto run2 = [&](double sec) {
            const int fpb = a.frames_per_block();
            for (int k = 0, n = int(sec * a.rate_hz() / fpb); k < n; k++) {
                a.board.in_n = b.board.in_n = size_t(fpb);
                for (int i = 0; i < fpb; i++) {
                    seed = seed * 1664525u + 1013904223u;
                    const uint32_t l = seed & 0xFFFFFF00u;
                    seed = seed * 1664525u + 1013904223u;
                    a.board.in_a[size_t(i)] = b.board.in_a[size_t(i)] = {l, seed & 0xFFFFFF00u};
                }
                a.board.in_pos = a.board.out_n = b.board.in_pos = b.board.out_n = 0;
                a.run_block();
                b.run_block();
                blocks++;
                if (!same(a, b, k % 512 == 0)) differ++;
            }
        };
        auto both = [&](auto f) { f(a), f(b); };
        if (up) {
            const bool boot_same = same(a, b, true);
            const uint64_t s0 = a.sys.skipped_steps, t0 = a.sys.now();
            run2(2);
            const double idle = 100.0 * double(a.sys.skipped_steps - s0) / double(a.sys.now() - t0);
            both([](Unit& u) { u.program(0, 160); });
            run2(3);
            both([](Unit& u) { u.program(1, 9); });
            run2(3);
            const uint8_t pc[] = {0xB0, 0, 0, 0xC0, 41};
            both([&](Unit& u) { u.midi(pc, sizeof pc); });
            run2(3);
            auto tap = [&](int key) {
                both([&](Unit& u) { u.key(key, true); });
                run2(0.1);
                both([&](Unit& u) { u.key(key, false); });
                run2(0.5);
            };
            tap(vverbplug::KeyEngineB);
            both([](Unit& u) { u.turn(0, 3); });
            run2(0.5);
            tap(vverbplug::KeyOk);
            run2(2);
            tap(vverbplug::KeyEdit);
            both([](Unit& u) { u.turn(4, 5); });
            run2(1);
            both([](Unit& u) { u.turn(4, -7); });
            run2(1);
            check(boot_same, "after power-on: the same ARM state, RAM, LCD and link words");
            check(differ == 0 && same(a, b, true),
                  "loads A 160 and B 9, a MIDI program change, ENGINE B, PRESET + 3, OK, EDIT, EDIT A turned: " +
                      std::to_string(blocks) + " DSP blocks, " + std::to_string(differ) + " differing");
            std::printf("       skipped %.0f %% of the ARM's steps with the unit idle, %.0f %% overall\n", idle,
                        100.0 * double(a.sys.skipped_steps) / double(a.sys.now()));
        }
    }

    std::printf("6b. the display-text call leaves the unit as it was\n");
    {
        using vverb::Unit;
        const auto& flash = roms.bytes(0);
        constexpr uint32_t kValuesAt = 0xC0213D3C;
        // every slot of the algorithm each engine runs, at its current value; then any RAM byte that
        // changed, the core, the LCD, MIDI out and time compared with before (mask: changed bytes marked)
        struct Tally {
            long probes = 0, calls = 0, texts = 0, outside = 0, other = 0;
            uint32_t deepest = 0, sp_lo = ~0u, sp_hi = 0;
            std::string first;   // the first write outside the window, or other change
        };
        std::vector<uint8_t> sd, sr;
        auto call_all = [&](Unit& u, Tally& t, std::vector<uint8_t>* mask) {
            vv7::System& sys = u.sys;
            sd = sys.sdram, sr = sys.sram;
            vv_arm7_state c0, c1;
            vv_arm7_get_state(sys.cpu(), &c0);
            const auto lcd0 = sys.lcd;
            const auto tx0 = sys.uart_tx;
            const uint64_t now0 = sys.now(), links0 = sys.link_words;
            uint32_t sp = 0;
            for (int e = 0; e < 2; e++)
                for (int slot = 0, n = vverbplug::display_slots(u, e); slot < n; slot++) {
                    char b[24];
                    t.calls++;
                    if (vverbplug::display_text(u, e, slot, int(sys.r32(kValuesAt + 4 * uint32_t(e * 30 + slot))), b)) t.texts++;
                    sp = sys.call_sp;
                    t.deepest = std::max(t.deepest, sys.call_depth);
                }
            t.probes++;
            t.sp_lo = std::min(t.sp_lo, sp), t.sp_hi = std::max(t.sp_hi, sp);
            vv_arm7_get_state(sys.cpu(), &c1);
            if (std::memcmp(&c0, &c1, sizeof c0) || std::memcmp(&lcd0, &sys.lcd, sizeof lcd0) || tx0 != sys.uart_tx ||
                now0 != sys.now() || links0 != sys.link_words) {
                if (t.first.empty()) t.first = "the core, LCD, MIDI out or time changed";
                t.other++;
            }
            auto diff = [&](const std::vector<uint8_t>& was, const std::vector<uint8_t>& is, uint32_t base, size_t off) {
                for (size_t c = 0; c < is.size(); c += 4096) {
                    const size_t n = std::min<size_t>(4096, is.size() - c);
                    if (!std::memcmp(&was[c], &is[c], n)) continue;
                    for (size_t i = c; i < c + n; i++) {
                        if (was[i] == is[i]) continue;
                        const uint32_t a = base + uint32_t(i);
                        if (mask) (*mask)[off + i] = 1;
                        t.outside++;
                        if (t.first.empty()) {
                            char m[96];
                            std::snprintf(m, sizeof m, "%08x changed (stack pointer %08x)", a, sp);
                            t.first = m;
                        }
                    }
                }
            };
            diff(sd, sys.sdram, vv7::System::SDRAM_BASE, 0);
            diff(sr, sys.sram, vv7::System::SRAM_BASE, sys.sdram.size());        };
        auto block = [](Unit& u) {
            const int fpb = u.frames_per_block();
            u.board.in_n = size_t(fpb);
            u.board.in_pos = u.board.out_n = 0;
            u.run_block();
        };

        // 1. one unit, the calls at many stopping points: idle, during and after loads on several
        // algorithms (both engines), and while the EDIT page is redrawn after encoder turns
        {
            Unit u;
            std::string err;
            const bool up = u.power_on(flash, true, &err);
            check(up, "a unit powers on" + (up ? std::string() : ": " + err));
            Tally t;
            std::set<uint32_t> algs;
            auto run = [&](double sec, int every) {
                for (int k = 0, n = int(sec * u.rate_hz() / u.frames_per_block()); k < n; k++) {
                    block(u);
                    if (every && k % every == 0) {
                        while (!vv_arm7_settled(u.sys.cpu())) u.sys.run(1);
                        call_all(u, t, nullptr);
                        algs.insert(u.sys.r32(0xC0200814)), algs.insert(u.sys.r32(0xC0200818));
                    }
                }
            };
            auto tap = [&](int key) {
                u.key(key, true);
                run(0.1, 1);
                u.key(key, false);
                run(0.4, 1);
            };
            if (up) {
                run(1, 3);
                for (int prog = 2; prog <= 14; prog++) u.program(0, prog), run(1.5, 6);   // memories 1-14: one per algorithm
                for (int prog : {30, 100, 150}) u.program(1, prog), run(1.5, 6);
                tap(vverbplug::KeyEdit);
                for (int enc : {4, 1, 2, 3, 4}) {
                    for (int d : {1, 1, -1, 2}) u.turn(enc, d), run(0.15, 1);
                }
                tap(vverbplug::KeyEngineB);
                tap(vverbplug::KeyEdit);
                for (int d : {1, -1, 1}) u.turn(4, d), run(0.15, 1);
                char line[300];
                std::snprintf(line, sizeof line,
                              "%ld stopping points over %zu algorithms, %ld calls (%ld drew a text): %ld RAM bytes changed, %ld other "
                              "changes%s%s",
                              t.probes, algs.size(), t.calls, t.texts, t.outside, t.other, t.first.empty() ? "" : "; first: ",
                              t.first.c_str());
                check(t.outside == 0 && t.other == 0 && t.texts == t.calls && algs.size() == 14, line);
                std::printf("       the calls wrote at most %u of the %u bytes below the stack pointer (put back after); it was at "
                            "%08x-%08x\n", t.deepest, vv7::System::kCallWindow, t.sp_lo, t.sp_hi);
            }
        }

        // 2. two units on the same input, one making the calls after every third block (when the
        // core is between instructions, as the machine does) and one not: the same audio, LCD, MIDI
        // out, core and RAM, but for the bytes the calls wrote
        {
            Unit a, b;
            std::string err;
            const bool up = a.power_on(flash, true, &err) && b.power_on(flash, true, &err);
            check(up, "two units power on" + (up ? std::string() : ": " + err));
            if (up) {
                Tally t;
                std::vector<uint8_t> mask(a.sys.sdram.size() + a.sys.sram.size(), 0);
                long blocks = 0, differ = 0;
                uint32_t seed = 7;
                auto run2 = [&](double sec) {
                    const int fpb = a.frames_per_block();
                    for (int k = 0, n = int(sec * a.rate_hz() / fpb); k < n; k++) {
                        a.board.in_n = b.board.in_n = size_t(fpb);
                        for (int i = 0; i < fpb; i++) {
                            seed = seed * 1664525u + 1013904223u;
                            a.board.in_a[size_t(i)] = b.board.in_a[size_t(i)] = {seed & 0xFFFFFF00u, (seed * 3u) & 0xFFFFFF00u};
                        }
                        a.board.in_pos = a.board.out_n = b.board.in_pos = b.board.out_n = 0;
                        a.run_block();
                        b.run_block();
                        blocks++;
                        bool ok = a.board.out_n == b.board.out_n && a.sys.now() == b.sys.now() &&
                                  a.sys.lcd.writes == b.sys.lcd.writes && a.sys.uart_tx == b.sys.uart_tx &&
                                  a.sys.link_words == b.sys.link_words;
                        for (size_t i = 0; ok && i < a.board.out_n; i++)
                            ok = a.board.out_a[i] == b.board.out_a[i] && a.board.out_b[i] == b.board.out_b[i];
                        if (!ok) differ++;
                        if (k % 3 == 0 && vv_arm7_settled(a.sys.cpu())) call_all(a, t, &mask);
                    }
                };
                auto both = [&](auto f) { f(a), f(b); };
                run2(1);
                both([](Unit& u) { u.program(0, 160); });
                run2(2.5);
                both([](Unit& u) { u.program(1, 41); });
                run2(2.5);
                both([](Unit& u) { u.key(vverbplug::KeyEdit, true); });
                run2(0.1);
                both([](Unit& u) { u.key(vverbplug::KeyEdit, false); });
                run2(0.4);
                both([](Unit& u) { u.turn(4, 3); });
                run2(1);
                vv_arm7_state sa, sb;
                vv_arm7_get_state(a.sys.cpu(), &sa);
                vv_arm7_get_state(b.sys.cpu(), &sb);
                long ram = 0;
                const size_t nd = a.sys.sdram.size();
                for (size_t i = 0; i < mask.size(); i++) {
                    const uint8_t x = i < nd ? a.sys.sdram[i] : a.sys.sram[i - nd], y = i < nd ? b.sys.sdram[i] : b.sys.sram[i - nd];
                    if (x != y && !mask[i]) ram++;
                }
                long masked = 0;
                for (uint8_t m : mask) masked += m;
                const bool same_end = !std::memcmp(&sa, &sb, sizeof sa) && !std::memcmp(&a.sys.lcd, &b.sys.lcd, sizeof a.sys.lcd);
                check(differ == 0 && same_end && ram == 0 && masked == 0,
                      "with and without the calls (" + std::to_string(t.probes) + " rounds, a load on each engine, EDIT, EDIT A turned): " +
                          std::to_string(blocks) + " DSP blocks, " + std::to_string(differ) +
                          " differing in audio, LCD writes, MIDI out or time; at the end the core and LCD " +
                          (same_end ? "equal" : "DIFFER") + ", " + std::to_string(ram + masked) + " RAM bytes differ");
            }
        }
    }

    std::printf("7. each engine's settings by NRPN\n");
    {
        using namespace vverbplug;
        const int decay = param_index(t, "decay"), density = param_index(t, "density"), spread = param_index(t, "spread"),
                  predelay = param_index(t, "predelay"), bdecay = param_index(t, "bDecay");
        auto v = defaults(t);
        set_interpreted(true);   // so allocation counts mean the settings path
        std::string err;
        auto mm = t.boot(roms, "", &err);
        mm->prepare(48000, 512);
        mm->set_params(v);
        std::vector<float> z(512, 0.0f), ol(512), orr(512);
        const float* zi[2] = {z.data(), z.data()};
        long allocs = 0;
        auto play = [&](double sec) {
            for (int k = 0; k < int(sec * 48000 / 512); k++) {
                kit_test::allocations = 0;
                kit_test::counting = true;
                mm->process(zi, ol.data(), orr.data(), 512);
                kit_test::counting = false;
                allocs += kit_test::allocations;
            }
        };
        play(0.3);
        auto r = mm->readouts();
        {
            std::string all;
            for (size_t i = NumParams; i < r.param.size(); i++)
                if (!r.param[i].empty()) all += " " + t.info.params[i].id + "=" + r.param[i] + ";";
            std::printf("  readouts:%s\n", all.c_str());
        }
        check(fw_str(t, *mm, decay) == "84" && r.param[size_t(density)].empty(),
              "memory 1 (V-VERB): DECAY is 84 in the firmware, DENSITY (not in this algorithm) blank (" +
                  fw_str(t, *mm, decay) + ", '" + r.param[size_t(density)] + "')");
        check(r.param[size_t(decay)] == "3.71 s" && r.param[size_t(param_index(t, "hiFreq"))] == "4.28 kHz" &&
                  r.param[size_t(param_index(t, "erType"))] == "HALLWY" && r.param[size_t(param_index(t, "dry"))] == "-5.0 dB",
              "readouts are the display's text, from the firmware's own drawing code: DECAY '" + r.param[size_t(decay)] +
                  "', HI FREQ '" + r.param[size_t(param_index(t, "hiFreq"))] + "', ER TYPE '" +
                  r.param[size_t(param_index(t, "erType"))] + "', DRY '" + r.param[size_t(param_index(t, "dry"))] + "'");
        {   // what the editor offers (Readouts::choices)
            auto names = [&](const char* id) {
                std::string j;
                if (r.choices)
                    for (auto& n : (*r.choices)[size_t(param_index(t, id))].names) j += (j.empty() ? "" : "|") + n;
                return j;
            };
            auto top = [&](const char* id) { return r.choices ? (*r.choices)[size_t(param_index(t, id))].top : -9; };
            const std::string er = names("erType"), mat = names("material"), mod = names("modType");
            check(er == "AUDITO|CATHED|CONCER|HALLWY|HANGAR|CHAMBE|STADIU|STAGE" && std::count(mat.begin(), mat.end(), '|') == 11 &&
                      mod == "LINEAR|RAND" && names("decay").empty() && top("predelay") == 150 && top("erDelay") == 150 &&
                      top("density") == -1 && r.choices && (*r.choices)[ProgA].names.size() == 200 &&
                      (*r.choices)[ProgA].names[0] == "1 V-VERB" && (*r.choices)[Combi].names[0] == "none",
                  "the editor's lists, from the drawing code up to each slot's own maximum: ER TYPE " + er + "; MATERIAL " + mat +
                      "; MOD TYPE " + mod + "; PRE-DELAY and ER DELAY to " + std::to_string(top("predelay")) + "/" +
                      std::to_string(top("erDelay")) + " (the parameter's 200); the memories by name");
        }
        const std::string b0 = fw_str(t, *mm, bdecay);
        auto p = mm->panel();
        check(p.adopt.size() == t.info.params.size() && p.adopt[size_t(decay)] == 84.0f && std::isnan(p.adopt[size_t(density)]),
              "the firmware's values are offered to the host (DECAY 84; DENSITY left alone)");
        check(!b0.empty() && p.adopt[size_t(bdecay)] == std::stof(b0),
              "engine B (memory 2): its DECAY is " + b0 + " in the firmware (reads '" + r.param[size_t(bdecay)] + "') and is offered");
        take_offer(p, v);
        mm->set_params(v);
        play(0.3);
        check(mm->panel().adopt.empty(), "taken: nothing more offered, and nothing sent back");
        check(fw_str(t, *mm, decay) == "84", "  DECAY still 84");
        v[size_t(decay)] = 40;
        mm->set_params(v);
        play(0.3);
        check(fw_str(t, *mm, decay) == "40" && mm->panel().adopt.empty(),
              "the host sets DECAY 40: the firmware holds 40 (NRPN 16 on engine A's channel), and does not offer it back");
        {
            const size_t dry = size_t(param_index(t, "dry"));
            const float was = v[dry];
            v[dry] = 0;
            mm->set_params(v);
            play(0.5);
            const std::string d = mm->readouts().param[dry];
            check(d == "-\xE2\x88\x9E dB", "DRY 0 reads '" + d + "' (the display's 10 11 glyph after the minus)");
            v[dry] = was;
            mm->set_params(v);
            play(0.5);
        }
        v[size_t(predelay)] = 200;
        mm->set_params(v);
        play(0.5);
        p = mm->panel();
        check(fw_str(t, *mm, predelay) == "150" && p.adopt.size() > size_t(predelay) && p.adopt[size_t(predelay)] == 150.0f,
              "PRE-DELAY 200 on V-VERB (REV DLY, at most 150): the firmware clamps to 150, offered back");
        take_offer(p, v);
        mm->set_params(v);
        v[ProgA] = 2;
        mm->set_params(v);
        play(2.0);
        r = mm->readouts();
        p = mm->panel();
        check(r.param[ProgA].rfind("2 ", 0) == 0 && !r.param[size_t(spread)].empty() && r.param[size_t(density)].empty(),
              "memory 2 (CONCERT HALL) loaded: SPREAD reads " + r.param[size_t(spread)] + ", DENSITY blank");
        check(p.adopt.size() > size_t(decay) && fw_str(t, *mm, decay) != "" && p.adopt[size_t(decay)] == std::stof(fw_str(t, *mm, decay)) &&
                  r.param[size_t(decay)] == mm->readouts().param[size_t(bdecay)],
              "the memory's DECAY (" + fw_str(t, *mm, decay) + ", '" + r.param[size_t(decay)] + "') is offered, replacing the host's 40; it reads as engine B's, the same memory");
        take_offer(p, v);
        mm->set_params(v);
        play(0.3);
        // a panel edit on engine A: EDIT A two detents
        auto before = fw_values(t, *mm);
        mm->panel_key(kEncoderIds + 40 + 1, true);
        mm->panel_key(kEncoderIds + 40 + 1, false);
        mm->panel_key(kEncoderIds + 40 + 1, true);
        mm->panel_key(kEncoderIds + 40 + 1, false);
        play(0.8);
        auto after = fw_values(t, *mm);
        p = mm->panel();
        std::string moved;
        bool offered = false;
        for (auto& [i, a] : after)
            if (before.count(i) && before[i] != a) {
                moved += " " + t.info.params[i].id + " " + std::to_string(before[i]) + "->" + std::to_string(a) + " ('" +
                         mm->readouts().param[i] + "')";
                offered = offered || (i < p.adopt.size() && !std::isnan(p.adopt[i]) && p.adopt[i] == float(a));
            }
        check(!moved.empty() && offered, "EDIT A turned on engine A: the setting it moves is read back and offered:" + moved);
        take_offer(p, v);
        mm->set_params(v);
        v[size_t(decay)] = 33;
        mm->set_params(v);
        play(0.5);
        v[size_t(bdecay)] = 20;
        mm->set_params(v);
        play(0.5);
        r = mm->readouts();
        check(fw_str(t, *mm, bdecay) == "20" && fw_str(t, *mm, decay) == "33" && mm->panel().adopt.empty(),
              "the host sets engine B's DECAY 20 (NRPN 16 on engine B's channel): B holds 20, A keeps 33 (" +
                  fw_str(t, *mm, bdecay) + ", " + fw_str(t, *mm, decay) + "; '" + r.param[size_t(bdecay)] + "')");
        const std::string st = mm->state();
        auto m2 = t.boot(roms, st, &err);
        m2->prepare(48000, 512);
        m2->set_params(v);   // the session's host values, as a host restores them
        r = m2->readouts();
        check(fw_str(t, *m2, decay) == "33" && r.param[ProgA].rfind("2 ", 0) == 0 && fw_str(t, *m2, bdecay) == "20" &&
                  r.param[size_t(decay)].find(' ') != std::string::npos,
              "the session reopens with memory 2, DECAY 33 ('" + r.param[size_t(decay)] + "') and engine B's DECAY 20 before audio starts (state " +
                  std::to_string(st.size()) + " chars)");
        check(allocs == 0, "the audio thread allocated nothing for the settings (" + std::to_string(allocs) + ")");
        check(mm->readouts().status.empty(), "the DSP kept running");
        {   // another algorithm's lists: XOVER DELAY (memory 10)
            auto v2 = v;
            v2[ProgA] = 10;
            m2->set_params(v2);
            for (int k = 0; k < int(2.5 * 48000 / 512); k++) m2->process(zi, ol.data(), orr.data(), 512);
            const auto r2 = m2->readouts();
            std::string lo, er;
            if (r2.choices) {
                for (auto& n : (*r2.choices)[size_t(param_index(t, "xoLoType"))].names) lo += (lo.empty() ? "" : "|") + n;
                er = std::to_string((*r2.choices)[size_t(param_index(t, "erType"))].names.size());
            }
            check(r2.param[ProgA].rfind("10 ", 0) == 0 && lo == "6 dB|12 dB|18 dB" && er == "0",
                  "memory 10 (" + r2.param[ProgA] + "): X-OVER LOW TYPE lists " + lo + "; ER TYPE, not in it, lists " + er);
        }

        set_interpreted(false);
        // heard: DECAY 10 against 100 on memory 1 (set before audio): 1 s of noise, then the tail
        // from 0.5 to 2.5 s after the input stops
        auto tail = [&](float d) {
            auto vv = defaults(t);
            auto m3 = t.boot(roms, "", &err);
            m3->prepare(48000, 512);
            m3->set_params(vv);
            vv[size_t(decay)] = d;
            m3->set_params(vv);
            std::mt19937 rng(5);
            std::normal_distribution<float> nd(0, 0.1f);
            std::vector<float> in(512);
            double e = 0;
            for (int k = 0; k < int(4.0 * 48000 / 512); k++) {
                const bool noise = k < int(48000 / 512);
                for (auto& x : in) x = noise ? nd(rng) : 0.0f;
                const float* ins[2] = {in.data(), in.data()};
                m3->process(ins, ol.data(), orr.data(), 512);
                if (k >= int(1.5 * 48000 / 512) && k < int(3.5 * 48000 / 512))
                    for (int i = 0; i < 512; i++) e += double(ol[size_t(i)]) * ol[size_t(i)] + double(orr[size_t(i)]) * orr[size_t(i)];
            }
            return e;
        };
        const double e10 = tail(10), e100 = tail(100);
        char line[140];
        std::snprintf(line, sizeof line, "DECAY 100 against 10 on memory 1: the tail 0.5-2.5 s after the input stops is %.1f dB louder",
                      10 * std::log10(e100 / std::max(e10, 1e-30)));
        check(e100 > e10 * 2, line);   // at least 3 dB
    }

    std::printf("7b. readouts are what the display shows, after loads and after DECAY changes\n");
    {
        using namespace vverbplug;
        std::string err;
        // the parameter for (engine, NRPN number), from its help text
        auto param_of = [&](int e, int nrpn) {
            for (size_t i = 0; i < t.info.params.size(); i++) {
                const std::string& h = t.info.params[i].help;
                const size_t at = h.find("as NRPN ");
                if (at != std::string::npos && (h.rfind("Engine B", 0) == 0) == (e == 1) && std::atoi(h.c_str() + at + 8) == nrpn)
                    return int(i);
            }
            return -1;
        };
        // a unit at rest: engine e's texts for every slot, by parameter index
        auto rest_texts = [&](vverb::Unit& u, int e) {
            std::map<int, std::string> out;
            while (!vv_arm7_settled(u.sys.cpu())) u.sys.run(1);
            for (int slot = 0, n = display_slots(u, e); slot < n; slot++) {
                char b[24];
                const int v = int(u.sys.r32(0xC0213D3C + 4 * uint32_t(e * 30 + slot)));
                if (display_text(u, e, slot, v, b)) out[param_of(e, display_slot_nrpn(u, e, slot))] = b;
            }
            return out;
        };
        auto run_unit = [](vverb::Unit& u, double sec) {
            for (int k = 0, n = int(sec * u.rate_hz() / u.frames_per_block()); k < n; k++) {
                u.board.in_n = size_t(u.frames_per_block());
                u.board.in_pos = u.board.out_n = 0;
                u.run_block();
            }
        };
        auto play = [](kit::Machine& m, double sec, int block) {
            std::vector<float> z(size_t(block), 0.0f), l(size_t(block), 0.0f), r(size_t(block), 0.0f);
            const float* in[2] = {z.data(), z.data()};
            for (int k = 0; k < int(sec * 48000 / block); k++) m.process(in, l.data(), r.data(), block);
        };
        vverb::Unit ref;
        const bool up = ref.power_on(roms.bytes(0), true, &err);
        check(up, "a reference unit powers on" + (up ? std::string() : ": " + err));
        if (up) {
            // memories 1-14 (one per algorithm) on engine A, nothing edited first, 512-sample blocks
            auto m = t.boot(roms, "", &err);
            m->prepare(48000, 512);
            auto v = defaults(t);
            m->set_params(v);
            play(*m, 0.5, 512);
            int wrong = 0, compared = 0;
            std::string first;
            for (int n = 1; n <= 14; n++) {
                v[ProgA] = float(n);
                m->set_params(v);
                play(*m, 1.5, 512);
                ref.program(0, n);
                run_unit(ref, 2.5);
                const auto want = rest_texts(ref, 0);
                const auto got = m->readouts().param;
                for (auto& [i, txt] : want) {
                    compared++;
                    if (i >= 0 && got[size_t(i)] != txt) {
                        wrong++;
                        if (first.empty()) first = "; first: memory " + std::to_string(n) + " " + t.info.params[size_t(i)].id + " '" + got[size_t(i)] + "', at rest '" + txt + "'";
                    }
                }
            }
            check(wrong == 0 && compared > 100, "memories 1-14 loaded on engine A: " + std::to_string(compared) +
                                                    " readouts compared with a unit at rest, " + std::to_string(wrong) + " differ" + first);

            // DECAY changed by the host on memory 1, read 0.5 s after the firmware holds it, at 32- and
            // 64-sample blocks
            vverb::Unit r2;
            r2.power_on(roms.bytes(0), true, &err);
            const int decay = param_index(t, "decay");
            const int vals[] = {40, 100, 10, 84, 85, 86};
            std::map<int, std::string> want;
            const uint8_t st = uint8_t(0xB0 | r2.midi_channel(0));
            for (int x : vals) {
                const uint8_t msg[12] = {st, 99, 0, st, 98, 16, st, 6, uint8_t(x >> 7), st, 38, uint8_t(x & 127)};
                r2.midi(msg, sizeof msg);
                // the firmware takes an NRPN anywhere from a few ms to over a second later: wait for
                // it to hold the value, then a little longer
                for (int w = 0; w < 300 && r2.sys.r32(0xC0213D3C + 4 * 15) != uint32_t(x); w++) run_unit(r2, 0.01);
                run_unit(r2, 0.3);
                want[x] = rest_texts(r2, 0)[decay];
            }
            for (int block : {32, 64}) {
                auto m2 = t.boot(roms, "", &err);
                m2->prepare(48000, block);
                auto v2 = defaults(t);
                m2->set_params(v2);
                play(*m2, 0.5, block);
                int bad = 0;
                std::string seen;
                for (int x : vals) {
                    v2[size_t(decay)] = float(x);
                    m2->set_params(v2);
                    for (int w = 0; w < 300 && fw_str(t, *m2, decay) != std::to_string(x); w++) play(*m2, 0.01, block);
                    play(*m2, 0.5, block);
                    const std::string got = m2->readouts().param[size_t(decay)];
                    if (got != want[x]) bad++;
                    seen += " " + std::to_string(x) + "='" + got + "'" + (got == want[x] ? "" : "(at rest '" + want[x] + "')");
                }
                check(bad == 0, "DECAY changed six times at " + std::to_string(block) + "-sample blocks, read 0.5 s after the firmware holds it:" + seen);
            }
        }
    }

    host_flow();
    endless_tails();

    std::printf("8. CPU use (one thread, process() only, 10 s of noise, 512-sample blocks)\n");
    for (int rate : {48000, 96000})
        for (int interp = 0; interp < 2; interp++) {
            auto v = defaults(t);
            vverbplug::set_interpreted(interp != 0);
            double cpu = 0;
            run(t, roms, rate, v, 10.0, none, &cpu);
            std::printf("       host %d Hz, %s: %.1f %% of one core (the unit runs at its own 96 kHz)\n", rate,
                        interp ? "interpreted" : "translated ", 100 * cpu);
        }
    vverbplug::set_interpreted(false);

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
