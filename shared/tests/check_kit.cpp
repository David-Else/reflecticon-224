// check_kit: the kit itself, on its test machine (stub/), with no ROMs of anyone's. Runs on every
// pull request (.github/workflows/checks.yml).
//   check_kit                   the checks below; exit 0 = all passed
//   check_kit --write-rom DIR   write the test machine's 16-byte delay table to DIR/stub.bin (for
//                               web/tests/node_check.mjs stub DIR)
//   1. ROM recognition by name; a missing ROM is refused;
//   2. the kit's checks every machine runs (host_checks.hpp run_standard_checks), on the test machine;
//   3. what only the test machine shows: a key's setting the host overrode, a host that calls back
//      into the plugin while it adopts a panel setting, and its own tail following a change;
//   4. MIDI (Info::midi_input), on a second test machine here: an event reaches the machine on the
//      internal sample its host sample lands on, at any block size, and a machine that takes no MIDI
//      gets none.
//   5. kit::Seqlock, what the machines publish their panel and battery RAM through: a reader on another
//      thread never gets a torn copy, and the writer never allocates (built with -fsanitize=thread,
//      it also shows the hand-off is free of data races).
//   6. kit::PanelBaker, the baked panel finish: after parts move, its update draws what a fresh bake
//      of the same states draws, and a key pressed and let go leaves the panel as it was.
#define KIT_COUNT_ALLOCATIONS
#include "stub/plugin/stub_machine.hpp"
#include "host_checks.hpp"
#include "../core/midi.hpp"
#include "../core/panel_bake.hpp"
#include "../core/rate_bridge.hpp"
#include "../core/seqlock.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <thread>
#include <vector>

// The MIDI test machine: mono in, its own rate 500000/23 = 21,739.13 Hz (12 MHz / 552, a ratio to
// every host rate that is not a whole number; given exactly, so the bridge's phase tables stay
// small: 2173913/100 would mean 4.4 million phases at 44.1 kHz) behind the rate bridge, events through a
// kit::MidiQueue. It passes its input through at half level, at full level while a note is held, and
// records where each event and the input's loudest sample fell. Not a real unit.
namespace midiprobe {
class Probe : public kit::Machine {
public:
    void prepare(int rate, int block) override {
        bridge_.setup(rate, block, 500000, 23, 0.0, 1);
        midi_.clear();
    }
    long latency() const override { return bridge_.latency(); }
    void set_params(const std::vector<float>&) override {}
    void midi(const uint8_t* b, int n, int offset) override { midi_.push(bridge_.internal_time(offset), b, n); }
    void process(const float* const* in, float* l, float* r, int n) override {
        bridge_.process(in, l, r, n, [&](const float* const* x, float* ol, float* orr, int count) {
            const double t0 = double(bridge_.rendered());
            int i = 0;
            auto emit = [&](int to) {
                for (; i < to; i++) {
                    const float a = std::fabs(x[0][i]);
                    if (a > peak) peak = a, peak_at = t0 + i;
                    ol[i] = orr[i] = x[0][i] * (held > 0 ? 1.0f : 0.5f);
                }
            };
            midi_.pop_before(t0 + count, [&](double t, const uint8_t* b, int nb) {
                const int at = std::clamp(int(std::lround(t - t0)), 0, count);
                emit(at);
                if (got_n < int(got.size())) got[size_t(got_n++)] = {t, t0 + at, b[0], nb};
                if (nb >= 3 && (b[0] & 0xF0) == 0x90 && b[2] > 0) held++;
                else if (nb >= 3 && ((b[0] & 0xF0) == 0x80 || ((b[0] & 0xF0) == 0x90 && b[2] == 0))) held = std::max(0, held - 1);
            });
            emit(count);
        });
    }
    struct Got {
        double time, at;   // the internal sample it was stamped with, and the one it was played on
        uint8_t status;
        int n;
    };
    std::array<Got, 64> got{};   // read by the test once the audio has run, on the same thread
    int got_n = 0;
    float peak = 0;
    double peak_at = -1;

private:
    kit::RateBridgeT<32> bridge_;
    kit::MidiQueue midi_;
    int held = 0;
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet&, const std::string&, std::string*) { return std::make_unique<Probe>(); }

const kit::MachineType& type(bool midi) {
    static const kit::MachineType with = [] {
        kit::MachineType t;
        t.info.name = "Kit MIDI test machine", t.info.state_tag = "KITMIDI", t.info.inputs = 1;
        t.info.midi_input = true;
        t.boot = &boot;
        return t;
    }();
    static const kit::MachineType without = [] {
        kit::MachineType t = with;
        t.info.midi_input = false;
        return t;
    }();
    return midi ? with : without;
}
}  // namespace midiprobe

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

    std::printf("2. the kit's checks\n");
    {
        kit_test::Spec spec;
        spec.change_param = Time, spec.change_to = 3.0f;
        spec.panel_key = {{KeyMute}, Mute};
        spec.panel_override = {{KeyTime}, Time, 0.0f};
        spec.dry = std::vector<float>{1.0f, 1.0f, 0.0f, 0.0f};   // gain 1, feedback 0: the input, delayed by the bridge alone
        fails += kit_test::run_standard_checks(t, roms, spec);
    }

    std::printf("3. the test machine's own\n");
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

    std::printf("   adopting with a host that calls back\n");
    {
        // The plugin adopts a panel setting by writing the parameters through the host
        // (setValueNotifyingHost, change gestures), and a host may call straight back into the
        // plugin from there, e.g. for its state (REAPER is reported to take it on parameter changes,
        // for its undo), which reaches Host::machine_state(). That must not wait for adopt() itself
        // (it hung for good on the old code). Nor may the worker take a half-written set meanwhile.
        kit_test::Params p(t.info);
        kit::Host* hp = nullptr;
        kit_test::render(t, roms, p, 48000, 0.2, [](int) { return 256; }, &hp);
        std::unique_ptr<kit::Host> h(hp);
        kit_test::press(*h, {KeyMute});
        auto done = std::make_shared<std::atomic<int>>(0);
        uint64_t during = 0;
        std::thread msg([&, done] {
            const auto ps = h->panel();
            h->adopt([&] {
                const uint64_t u0 = h->param_updates();
                for (size_t i = 0; i < ps.adopt.size() && i < p.v.size(); i++) {
                    if (std::isnan(ps.adopt[i])) continue;
                    p.v[i].store(ps.adopt[i]);
                    // the host, called back on this thread
                    (void)h->machine_state();
                    (void)h->presets();
                    (void)h->has_machine();
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));   // ten worker polls
                }
                during = h->param_updates() - u0;
            });
            done->store(1);
        });
        for (int i = 0; i < 300 && !done->load(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!done->load()) {
            check(false, "a host calling back into the plugin while it adopts a panel setting: still stuck after 3 s");
            std::printf("%d FAILED\n", fails);
            std::fflush(stdout);
            std::_Exit(1);   // the stuck thread cannot be joined
        }
        msg.join();
        check(true, "a host calling back into the plugin while it adopts a panel setting does not hang it");
        check(during == 0, "the worker takes nothing while the parameters are being written (" + std::to_string(during) +
                               " updates)");
        kit_test::run_audio(*h, 0.1);
        check(h->readouts().param[Mute] == "muted", "and the setting is taken once written: mute " + h->readouts().param[Mute]);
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

    std::printf("4. MIDI\n");
    {
        // A click and a note-on at the same host sample: the note must reach the machine on the
        // internal sample where the click's peak lands (within one), in the render call that makes
        // that sample, and on the same sample whatever the block size.
        double first_time = -1;
        bool same = true;
        for (int rate : {44100, 48000, 96000}) {
            for (int pattern = 0; pattern < 4; pattern++) {
                kit::Host h(midiprobe::type(true), {});
                h.prepare(rate, 1500);
                auto m = midiprobe::type(true).boot({}, "", nullptr);
                auto* probe = static_cast<midiprobe::Probe*>(m.get());
                h.install(std::move(m));
                const long click = long(0.3 * rate) + 17, total = long(0.6 * rate);
                std::vector<float> in(static_cast<size_t>(total), 0.0f), l(in.size()), r(in.size());
                in[size_t(click)] = 0.5f;
                std::mt19937 bs(3);
                const uint8_t on[3] = {0x90, 60, 100};
                for (long at = 0; at < total;) {
                    const int n = int(std::min<long>(total - at, pattern == 0 ? 1 : pattern == 1 ? 64 : pattern == 2 ? 1500 : int(bs() % 1500) + 1));
                    if (click >= at && click < at + n) h.midi(on, 3, int(click - at));
                    const float* ins[2] = {in.data() + at, in.data() + at};
                    h.process(ins, l.data() + at, r.data() + at, n);
                    at += n;
                }
                const auto g = probe->got[0];
                const bool one = probe->got_n == 1 && g.status == 0x90 && g.n == 3;
                const bool where = std::fabs(g.time - probe->peak_at) <= 1.0 && g.at == std::max(0.0, double(std::lround(g.time)));
                if (pattern == 0 && rate == 48000) first_time = g.time;
                if (rate == 48000 && g.time != first_time) same = false;
                const char* pat[] = {"1", "64", "1500", "random"};
                char what[200];
                std::snprintf(what, sizeof what, "%d Hz, %s-sample blocks: the note on internal sample %.2f (played on %.0f), the click's peak on %.0f",
                              rate, pat[pattern], g.time, g.at, probe->peak_at);
                check(one && where, what);
            }
        }
        check(same, "at 48 kHz the note's internal time is the same for every block size");

        // Three events in one block: their times keep their spacing, scaled to the internal rate.
        {
            kit::Host h(midiprobe::type(true), {});
            h.prepare(48000, 1500);
            auto m = midiprobe::type(true).boot({}, "", nullptr);
            auto* probe = static_cast<midiprobe::Probe*>(m.get());
            h.install(std::move(m));
            std::vector<float> z(1024, 0.0f), l(1024), r(1024);
            const float* zi[2] = {z.data(), z.data()};
            h.process(zi, l.data(), r.data(), 1024);
            const uint8_t a[3] = {0x90, 60, 100}, b[3] = {0x90, 64, 100}, c[3] = {0x80, 60, 0};
            h.midi(a, 3, 10);
            h.midi(b, 3, 110);
            h.midi(c, 3, 1000);
            for (int k = 0; k < 8; k++) h.process(zi, l.data(), r.data(), 1024);
            const double ratio = (500000.0 / 23.0) / 48000.0;
            bool ok = probe->got_n == 3 && std::fabs((probe->got[1].time - probe->got[0].time) - 100 * ratio) < 1e-6 &&
                      std::fabs((probe->got[2].time - probe->got[0].time) - 990 * ratio) < 1e-6 && probe->got[2].status == 0x80;
            check(ok, "three events in one block keep their spacing at the internal rate (" + std::to_string(probe->got_n) + " came)");
        }
        // A machine without Info::midi_input gets nothing, though the host is handed events.
        {
            kit::Host h(midiprobe::type(false), {});
            h.prepare(48000, 512);
            auto m = midiprobe::type(false).boot({}, "", nullptr);
            auto* probe = static_cast<midiprobe::Probe*>(m.get());
            h.install(std::move(m));
            std::vector<float> z(512, 0.0f), l(512), r(512);
            const float* zi[2] = {z.data(), z.data()};
            const uint8_t on[3] = {0x90, 60, 100};
            for (int k = 0; k < 20; k++) {
                h.midi(on, 3, k);
                h.process(zi, l.data(), r.data(), 512);
            }
            check(probe->got_n == 0, "a machine that takes no MIDI gets none (" + std::to_string(probe->got_n) + " came)");
        }
        // The check every machine that takes MIDI runs (run_standard_checks "midi"), on this one.
        fails += kit_test::run_midi_check(midiprobe::type(true), {});
    }

    {
        std::printf("-- what reads as names (the \"names\" check)\n");
        using kit_test::readouts_are_names;
        check(readouts_are_names({"00 Large Hall", "02 Versatile Hall", "14 Rock Gtr Setup", "37 Small Room", "51 Gated Snare"}),
              "programs with their numbers in front are names");
        check(readouts_are_names({"Off", "On"}) && readouts_are_names({"Sine", "Triangle", "Square"}), "words are names");
        check(!readouts_are_names({"Off", "1 ms", "120 ms", "900 ms", "1.2 sec", "2.5 sec"}), "times with an Off are numbers");
        check(!readouts_are_names({"-60.0 dB", "-12.5 dB", "0.0 dB", "+8.2 dB"}) && !readouts_are_names({"20 Hz", "1.2 kHz", "16 kHz"}),
              "levels and frequencies are numbers");
        check(!readouts_are_names({"L30", "C", "R30"}) && !readouts_are_names({"1/4", "1/8 dotted", "1/8 triplet"}),
              "pans and note values are numbers");
    }

    std::printf("5. kit::Seqlock\n");
    {
        // 155 bytes of fields (156 with the padding): not a whole number of 8-byte words
        struct Probe {
            uint32_t n = 7;
            uint32_t copy[37] = {};
            char tail[3] = {'a', 'b', 'c'};
        };
        kit::Seqlock<Probe> lock;
        const Probe first = lock.read();
        check(first.n == 7 && first.copy[36] == 0 && first.tail[2] == 'c' && lock.serial() == 0,
              "before the first write: the struct's defaults, serial 0");

        // write k: every field k, so a copy is whole when its fields agree, and its serial is k. The writer
        // starts once the reader runs, and after each write waits a moment for a read (a writer that never
        // stops starves the reader: it retries while a write is going on).
        constexpr uint32_t kWrites = 100000;
        std::atomic<bool> started{false}, done{false};
        std::atomic<long> reads{0};
        long torn = 0, behind = 0;
        std::thread reader([&] {
            uint32_t last = 0;
            started.store(true, std::memory_order_release);
            while (!done.load(std::memory_order_acquire)) {
                Probe p;
                const uint32_t serial = lock.read(p);
                // serial 0: the defaults, read before the first write
                bool whole = p.n == (serial ? serial : 7);
                for (int i = 0; i < 37; i++) whole = whole && p.copy[i] == serial;
                whole = whole && (serial ? p.tail[0] == char(serial) && p.tail[1] == char(serial + 1) && p.tail[2] == char(serial + 2)
                                         : p.tail[0] == 'a' && p.tail[1] == 'b' && p.tail[2] == 'c');
                torn += !whole;
                behind += serial < last;
                last = serial;
                reads.fetch_add(1, std::memory_order_relaxed);
            }
        });
        while (!started.load(std::memory_order_acquire)) std::this_thread::yield();
        const long allocated = kit_test::allocations.load();
        kit_test::counting = true;
        Probe w;
        for (uint32_t k = 1; k <= kWrites; k++) {
            w.n = k;
            std::fill(std::begin(w.copy), std::end(w.copy), k);
            w.tail[0] = char(k), w.tail[1] = char(k + 1), w.tail[2] = char(k + 2);
            lock.write(w);
            const long r = reads.load(std::memory_order_relaxed);
            for (int spin = 0; spin < 2000 && reads.load(std::memory_order_relaxed) == r; spin++) {}
        }
        kit_test::counting = false;
        done.store(true, std::memory_order_release);
        reader.join();
        const Probe last = lock.read();
        check(torn == 0 && behind == 0 && reads.load() > 0,
              std::to_string(kWrites) + " writes against " + std::to_string(reads.load()) + " reads on another thread: " +
                  std::to_string(torn) + " torn copies, " + std::to_string(behind) + " serials going back");
        check(last.n == kWrites && lock.serial() == kWrites, "the last write is what is read, serial " + std::to_string(lock.serial()));
        const long writer_allocated = kit_test::allocations.load() - allocated;
        check(writer_allocated == 0, "the writer allocates nothing (" + std::to_string(writer_allocated) + ")");

        // a RAM image: write_bytes() from the machine's memory, read_bytes() out
        std::vector<uint8_t> ram(1001), out(1001);
        for (size_t i = 0; i < ram.size(); i++) ram[i] = uint8_t(i * 37 + 11);
        kit::SeqlockBytes<1001> bytes;
        bytes.write_bytes(ram.data());
        const uint32_t serial = bytes.read_bytes(out.data());
        check(out == ram && serial == 1, "1001 bytes of memory in and out whole, serial 1");
    }

    // 6. the baked panel: one of each moving part, and the parts that never move around them
    {
        using E = kit::PanelElement;
        kit::PanelLayout L;
        L.width = 100, L.height = 30, L.face = 0xff161616, L.ink = 0xffd6d6cf;
        auto add = [&](E::Kind k, float x, float y, float w, float h, int style) {
            E e;
            e.kind = k, e.x = x, e.y = y, e.w = w, e.h = h, e.style = style, e.id = int(L.elements.size());
            L.elements.push_back(e);
            return int(L.elements.size()) - 1;
        };
        add(E::Hole, 2, 2, 3, 3, 1);
        L.elements[size_t(add(E::Frame, 6, 14, 21, 12, 2))].colour = 0xffbcbdb9;   // a plate set into the face, the keys on it
        add(E::Window, 30, 3, 20, 8, 0);
        const int key = add(E::Key, 8, 16, 8, 8, E::DarkSquare);
        add(E::Led, 11, 17, 2, 2, E::LedRound);   // on the key
        const int cream = add(E::Key, 18, 16, 7, 7, E::KeypadCream);
        const int pot = add(E::Pot, 30, 15, 12, 12, E::Dial300);
        const int enc = add(E::Encoder, 46, 15, 12, 12, E::EncoderSpun);
        const int sw = add(E::Switch, 62, 15, 6, 10, 0);
        const int fader = add(E::Fader, 74, 3, 5, 25, 0);
        const int side = add(E::Switch, 84, 5, 11, 6, 4);   // a toggle thrown sideways
        const int w = int(L.width * 6), h = int(L.height * 6);
        const size_t n = size_t(w) * size_t(h);
        auto worst = [&](const uint32_t* x, const uint32_t* y) {
            int d = 0;
            for (size_t i = 0; i < n; i++)
                for (int sh : {0, 8, 16}) d = std::max(d, std::abs(int(x[i] >> sh & 255) - int(y[i] >> sh & 255)));
            return d;
        };
        const std::pair<int, float> moves[] = {{key, 1}, {cream, 1}, {pot, 0.8f}, {enc, 0.3f}, {sw, 1}, {fader, 0.7f}, {side, 1}};
        kit::PanelBaker::Light low;   // a lower, softer light: longer shadows reach further from what moved
        low.elevation = 35, low.azimuth = 25, low.soft = 0.9f, low.ambient = 0.33f, low.aoMm = 1.6f;
        std::vector<uint32_t> before;
        kit::PanelBaker::Light house;
        for (const auto* lp : {&house, &low}) {
            const auto& light = *lp;
            kit::PanelBaker a, b;
            a.setLight(light), b.setLight(light);
            a.bake(L, w, h, nullptr, nullptr);
            const std::vector<uint32_t> was(a.pixels(), a.pixels() + n);
            if (before.empty()) before = was;
            for (auto [el, v] : moves) a.set(el, v);
            const auto r = a.update();
            b.bake(L, w, h, nullptr, nullptr);
            for (auto [el, v] : moves) b.set(el, v);
            b.bake(L, w, h, nullptr, nullptr);   // the same layout again keeps the states: a fresh bake of them
            const int d1 = worst(a.pixels(), b.pixels()), moved = worst(a.pixels(), was.data());
            check(!r.empty() && moved > 16 && d1 <= 1, std::string("the baked panel") + (lp == &low ? ", lit low and soft" : "") +
                                                           ": after seven parts move, the update draws what a fresh bake does (worst " +
                                                           std::to_string(d1) + "/255; " + std::to_string(moved) + " from before)");
        }
        kit::PanelBaker c;
        c.bake(L, w, h, nullptr, nullptr);
        c.set(key, 1);
        c.update();
        c.set(key, 0);
        c.update();
        const int d2 = worst(c.pixels(), before.data());
        check(d2 <= 1, "a key pressed and let go leaves the panel as it was (worst " + std::to_string(d2) + "/255)");
    }

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
