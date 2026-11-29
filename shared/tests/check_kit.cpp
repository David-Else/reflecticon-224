// check_kit: the kit itself, on its test machine (stub/), with no ROMs of anyone's. Runs on every
// pull request (.github/workflows/checks.yml).
//   check_kit                   the checks below; exit 0 = all passed
//   check_kit --write-rom DIR   write the test machine's 16-byte delay table to DIR/stub.bin (for
//                               web/tests/node_check.mjs stub DIR)
//   1. ROM recognition by name; a missing ROM is refused;
//   2. the kit's host checks: block sizes bit for bit, no allocation in process(), a parameter
//      change reaches the readouts and the output, two instances;
//   3. the panel: the layout against the state, and a key that sets a parameter reaches the machine;
//   4. the latency the host reports is where an impulse comes out.
#define KIT_COUNT_ALLOCATIONS
#include "stub/plugin/stub_machine.hpp"
#include "host_checks.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

int main(int argc, char** argv) {
    using namespace stubplug;
    const kit::MachineType& t = machine_type();
    if (argc == 3 && !std::strcmp(argv[1], "--write-rom")) {
        const auto b = rom_bytes();
        std::ofstream f(std::string(argv[2]) + "/stub.bin", std::ios::binary);
        f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
        return f.good() ? 0 : 1;
    }
    int fails = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) fails++;
    };

    std::printf("1. ROM recognition\n");
    kit::RomFile file;
    file.name = "stub.bin", file.path = "(made by the test)", file.bytes = rom_bytes();
    const kit::RomSet roms = kit::recognise(t.info.roms, {file});
    check(roms.complete() && !roms.slots[0].known, "a 16-byte file named stub.bin fills the slot, by name");
    {
        kit::RomFile other = file;
        other.name = "other.bin";
        check(!kit::recognise(t.info.roms, {other}).complete(), "another name does not");
        other = file;
        other.bytes.push_back(0);
        check(!kit::recognise(t.info.roms, {other}).complete(), "nor another size");
        std::string err;
        check(!t.boot(kit::recognise(t.info.roms, {}), "", &err) && !err.empty(), "no ROM: boot refuses, with a reason");
    }

    std::printf("2. host checks\n");
    fails += kit_test::run_host_checks(t, roms, Time, 3.0f, 0.0);

    std::printf("3. the panel\n");
    fails += kit_test::run_panel_layout_checks(t, roms);
    fails += kit_test::run_panel_adopt_check(t, roms, KeyMute, Mute);
    fails += kit_test::run_panel_override_check(t, roms, KeyTime, Time, 0.0f);
    fails += kit_test::run_tail_check(t, roms);
    fails += kit_test::run_session_start_check(t, roms, Time, 3.0f);

    {
        // A key's setting the host has not taken yet, then the host moves that parameter itself
        // (automation): the host's value stands, and the next key press starts from it.
        kit_test::Params p(t.info);
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        kit_test::press(*h, {KeyTime});              // asks for C (2), from the default B (1); not adopted
        p.v[Time].store(3.0f);                       // the host: D
        h->sync();
        kit_test::run_audio(*h, 0.1);
        auto s = h->panel();
        check(s.adopt.size() <= size_t(Time) || std::isnan(s.adopt[Time]), "a key's setting the host overrode is no longer offered");
        check(h->readouts().param[Time] == "80 ms", "the host's value stands: " + h->readouts().param[Time]);
        kit_test::press(*h, {KeyTime});              // D + 1 = A (0); from the stale C it would be D
        kit_test::adopt(*h, p);
        check(std::lround(p.v[Time].load()) == 0, "the next press starts from the host's value: time " +
                                                      std::to_string(std::lround(p.v[Time].load())));
    }

    std::printf("   the tail\n");
    {
        // The machine's own tail for its settings reaches the host, follows a change, and covers the ring.
        kit_test::Params p(t.info);
        p.v[Time].store(3.0f);   // 80 ms
        p.v[Feedback].store(0.5f);
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        const double t5 = h->tail();
        p.v[Feedback].store(0.9f);
        h->sync();
        const double t9 = h->tail();
        check(t5 > 0.5 && t5 < 1.5 && t9 > 4 && t9 < 6.5,
              "feedback 50 % then 90 % at 80 ms: tail " + std::to_string(t5) + " s then " + std::to_string(t9) + " s");
        // a click, then silence: 60 dB down by the tail's end
        const int n = int((t9 + 0.5) * 48000);
        std::vector<float> in(size_t(n), 0.0f), l(size_t(n), 0.0f), r(size_t(n), 0.0f);
        in[0] = 0.5f;
        for (int a = 0; a < n; a += 256) {
            const float* ins[2] = {in.data() + a, in.data() + a};
            h->process(ins, l.data() + a, r.data() + a, std::min(256, n - a));
        }
        float first = 0, late = 0;
        for (int i = 0; i < 9600; i++) first = std::max(first, std::fabs(l[size_t(i)]));              // the first 0.2 s
        for (int i = int(t9 * 48000); i < n; i++) late = std::max(late, std::fabs(l[size_t(i)]));    // past the tail
        check(first > 0 && late < first * 1.5e-3f, "after the tail the ring is 60 dB down (" +
                                                         std::to_string(20 * std::log10(std::max(late, 1e-12f) / first)) + " dB)");
    }

    std::printf("4. latency\n");
    for (int rate : {44100, 48000, 96000}) {
        // feedback 0 and gain 1: the output is the input, delayed by the bridge alone
        kit_test::Params p(t.info);
        p.v[Feedback].store(0.0f);
        p.v[Gain].store(1.0f);
        auto host = std::make_unique<kit::Host>(t, p.ptrs());
        std::string err;
        host->prepare(rate, 512);
        host->install(t.boot(roms, "", &err));
        const int total = rate / 4, at = 1000;
        const size_t len = size_t(total);
        std::vector<float> in(len, 0.0f), l(len, 0.0f), r(len, 0.0f);
        in[size_t(at)] = 0.5f;
        for (int a = 0; a < total; a += 512) {
            const int n = std::min(512, total - a);
            const float* ins[2] = {in.data() + a, in.data() + a};
            host->process(ins, l.data() + a, r.data() + a, n);
        }
        int pk = 0;
        for (int i = 0; i < total; i++)
            if (std::fabs(l[size_t(i)]) > std::fabs(l[size_t(pk)])) pk = i;
        check(std::abs(pk - at - int(host->latency())) <= 1,
              std::to_string(rate) + " Hz: an impulse peaks " + std::to_string(pk - at) + " samples later, latency " +
                  std::to_string(host->latency()));
    }

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
