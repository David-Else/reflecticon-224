// dppro::Engine: the whole DP Pro (core/unit.hpp: the 68340 running the unit's own OS 1.10, the two ESP2s it
// loads, the front panel) as a streaming effect at the host's rate. JUCE-free, so tests drive it the way the
// plugin does.
//
// The machine runs whole on the audio thread, as the DP/4's does (dp4/core/engine.hpp). Settings go in through
// the OS's own routines, called at its main loop's safe point (Unit::load_effect, set_param and the others), and
// come back from the OS's edit buffer and its own page drawer (core/pages.hpp, on the control thread).
//
//   control thread   set_wants() posts the whole wanted setting (Wants): the effect to recall, each chip's
//                    algorithm and variation, parameter values, Set Tweak slots, the Tweak knobs, modulation
//                    slots, the LFOs. What moved has a new serial.
//   audio thread     process() runs the machine. Every 64 frames its driver takes the newest Wants and sends
//                    what moved: a recall first (it reloads both chips), then each chip's algorithm and
//                    variation, and once the OS's load task is idle again, the edits. An edit carries the
//                    load generation of its chip it was worked out against (Shown::gen); one from before a load
//                    or a panel key is dropped. Only a few OS calls wait in the unit's queue at a time, so a
//                    knob drag sends its newest value, not a backlog.
//   either           panel(): the LCD, LEDs, the edit buffer (the effect as the OS holds it now) and the
//                    driver's state, through a seqlock. ram(): the OS's RAM, copied out every quarter second
//                    and when the driver goes idle.
//
// Before audio starts, run_until_idle() runs the driver on the calling thread instead.
//
// The panel (Machine::panel_key): a key or a Value knob detent goes to the unit as the panel's serial line
// sends it. A key moves both chips' load generations (the panel may load or edit anything), and the driver
// sends nothing of the host's until the keys have been quiet for kQuiet; the host then adopts what the OS holds
// (the machine offers it, plugin/dppro_machine.cpp).
//
// The RAM: the OS uses $200000-$21FFFF only (128 KB; notes 2026-12-07-1545 §4). A session saves it, so the
// effect, its edits and the user banks come back. The OS counts power-ons in $200001 and clears the count 2 s
// after a warm boot (4 s after a cold one); an image whose count is not yet cleared would boot cold, and seven
// such in a row wipe the user banks (§5). state() therefore saves a copy only once the count is cleared, and
// the image it booted from (or nothing) before then.
#pragma once
#include "unit.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/panel.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace dppro {

constexpr long kRate = 48000;           // the OS's internal clock default (clock code 4), Unit::fs
constexpr int kEntries = 49;            // the most entries in an algorithm descriptor (Multi-Pitch Shift)
constexpr int kMixEntries = 8;          // mixer descriptor entries (codes 1-8 as modulation destinations)
constexpr uint32_t kEditBuf = 0x204828; // the edit buffer: the effect as the OS holds it now (a 340-byte preset)
constexpr int kEditLen = 340;
constexpr uint32_t kRamBase = 0x200000;
constexpr int kRam = 0x20000;           // what the OS uses of its RAM
// System/MIDI parameter 69, System Wake Up: 0 Restart (the default: power up on DepTh oF SpaCe), 1 Restore (on the
// last-selected effect). Found by setting it on the panel and diffing the RAM, then confirmed by a warm boot of a
// patched image (research notes 2026-12-07-2205).
constexpr uint32_t kWakeUp = 0x2027AB;

// preset offsets (notes 2026-12-07-1915 §2-4)
constexpr int kPresetRouting = 0x15;
constexpr int kPresetLfo = 0x1A;                        // +2 * lfo: rate, then phase << 4 | shape
constexpr int kPresetIds[2] = {0x1E, 0x21};             // per chip: family, index, variation
constexpr int kPresetMixer[2] = {0x24, 0xBC};           // the mixer section of the edit buffer
constexpr int kPresetAlgo[2] = {0x2E, 0xC6};            // the algorithm section
constexpr int kPresetTweak[2] = {0x86, 0x11E};          // Set Tweak: 8 parameter numbers ($FF Undefined)
constexpr int kPresetMod[2] = {0x8E, 0x126};            // modulation block: knob value, knob name, 4 slots of 8

struct ModSlot {
    uint8_t source = 12, map = 0, dest = 0, absolute = 0, src_min = 0, src_max = 127;
    uint16_t dest_min = 0, dest_max = 0;
    bool operator==(const ModSlot& o) const {
        return source == o.source && map == o.map && dest == o.dest && absolute == o.absolute && src_min == o.src_min &&
               src_max == o.src_max && dest_min == o.dest_min && dest_max == o.dest_max;
    }
};

// What the host wants sent to the OS (Engine::set_wants): the whole set each time; what moved has a new serial.
struct Wants {
    uint32_t post = 0;                 // Engine::set_wants numbers each set (Shown::wants_taken)
    int effect = 2000;                 // bank * 1000 + index, as Unit::load_effect
    uint32_t effect_serial = 0;
    struct Chip {
        uint32_t gen = 0;              // the chip's load generation the edits below were worked out against
        int family = 0, index = 0;     // the algorithm (descriptor ids +6/+8), Unit::load_algorithm
        uint32_t algo_serial = 0;
        int var = 0;                   // Unit::load_variation
        uint32_t var_serial = 0;
        int16_t mix[kMixEntries] = {};         // raw values (signed, as the records' ranges), mixer descriptor entry k
                                               // (Unit::set_param section 0)
        uint32_t mix_serial[kMixEntries] = {};
        int16_t param[kEntries] = {};          // raw values, algorithm descriptor entry k (section 1)
        uint32_t param_serial[kEntries] = {};
        int8_t tweak[8] = {};                  // Set Tweak: descriptor entry, -1 Undefined
        uint32_t tweak_serial[8] = {};
        uint8_t knob = 0;                      // the chip's Tweak knob (Knob1 in A's block, Knob2 in B's)
        uint32_t knob_serial = 0;
        ModSlot mod[4];
        uint32_t mod_serial[4] = {};
    } chip[2];
    uint32_t fx_gen = 0;               // the recall generation the LFO edits were worked out against
    uint8_t lfo_rate[2] = {}, lfo_shape[2] = {}, lfo_phase[2] = {};
    uint32_t lfo_serial[2] = {};
};

struct Shown {
    bool valid = false;
    char lcd[48] = {};                 // the 2 x 24 LCD
    uint32_t led_on = 0, led_blink = 0;
    uint8_t digits[4] = {};            // the auxiliary display, left to right (Machine::mux 1-4: bit 0 a .. 6 g, 7 dp)
    uint8_t ebuf[kEditLen] = {};       // the edit buffer now
    int effect = -1;                   // the effect last recalled ($200E2C: bank * 1000 + index)
    bool edited = false;               // the OS's edited mark ($2003F6)
    bool busy = false;                 // something of the host's not yet sent, or the OS loading
    uint32_t gen[2] = {};              // per chip: moves with each load on it, each recall and each panel key
    uint32_t fx_gen = 0;               // moves with each recall and each panel key
    uint32_t keys = 0;                 // moves with each panel key
    uint32_t wants_taken = 0;          // the post number of the newest Wants the driver took
    uint64_t frames = 0;
};

class Engine {
public:
    static constexpr int kKnobDown = 30, kKnobUp = 31;   // panel_key ids for a Value knob detent
    static constexpr int kStateHeader = 8;                // "DPPS", version 1, 3 zeros
    static constexpr size_t kStateLen = size_t(kStateHeader + kRam);

    // ---- control thread ----
    // image: the 1 MB OS image (the 27C040 pair interleaved, high = even bytes); state: a saved state() or "".
    // Allocates. Runs the OS's power-up here (with the ESPs held, 0.5 s of CPU) to its main screen.
    bool boot(const std::vector<uint8_t>& image, const std::string& state) {
        u_ = std::make_unique<Unit>();
        u_->set_realtime(true);
        u_->knob_spacing = kKnobSpacing;
        if (!u_->load_rom(image)) return false;
        loaded_.clear();
        if (state.size() == kStateLen && !std::memcmp(state.data(), "DPPS", 4) && state[4] == 1) {
            loaded_.assign(state.begin() + kStateHeader, state.end());
            // a session comes back on its effect whatever the unit's Wake Up says: the boot runs as Restore, and the
            // user's own setting is put back once the OS has read it (below)
            std::vector<uint8_t> img = loaded_;
            img[kWakeUp - kRamBase] = 1;
            u_->load_ram(img);
        }
        u_->power_on();
        // The ESPs are held while the OS starts (notes 2026-12-07-1545 §6: its main screen comes at 5.9-6.0 s), except
        // while its load task works: an effect loaded with them held can come out wrong for good. 2121 MuLtiBand
        // CoMpresS (3-Band Comp/Lim on ESP-B) loaded so stays silent; loaded with them running it plays (research
        // notes 2026-12-07-2245). The load runs 0-1.1 s into a cold boot and 0.2-1.4 s into a session's.
        for (const uint64_t end = u_->frames() + uint64_t(kBootSeconds * kRate); u_->frames() < end;) {
            u_->dsp = os_loading();
            u_->run(size_t(std::min<uint64_t>(kTick, end - u_->frames())), nullptr, nullptr);
        }
        u_->dsp = true;
        if (!loaded_.empty()) u_->m.w8(kWakeUp, loaded_[kWakeUp - kRamBase]);
        ram_buf_.assign(size_t(kRam), 0);
        snapshot();
        publish();
        return u_->m.r8(kRamBase) != 0;   // the OS's RAM-valid flag, set once its start-up is done
    }
    // The session's state: "DPPS", 1, then the RAM (kRam bytes), under the boot-counter rule above; "" for none.
    std::string state() const {
        std::vector<uint8_t> r(static_cast<size_t>(kRam), 0);
        ram(r.data());
        const bool cleared = r[0] != 0 && r[1] == 0;
        const std::vector<uint8_t>& img = cleared ? r : loaded_;
        if (img.size() != size_t(kRam)) return {};
        std::string out(kStateLen, '\0');
        std::memcpy(&out[0], "DPPS", 4);
        out[4] = 1;
        std::memcpy(&out[kStateHeader], img.data(), size_t(kRam));
        return out;
    }
    // The latest RAM copy (kRam bytes from $200000). Any thread.
    uint32_t ram(uint8_t* out) const {
        for (;;) {
            const uint32_t s0 = rseq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(out, ram_buf_.data(), size_t(kRam));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (rseq_.load(std::memory_order_relaxed) == s0) return s0 / 2;
        }
    }
    uint32_t ram_serial() const { return rseq_.load(std::memory_order_acquire) / 2; }
    // The unit itself, for a SideCpu copy (SideCpu::copy_from): only while nothing runs it (after boot, before
    // audio starts).
    const Unit& unit() const { return *u_; }

    void panel_key(int id, bool down) { keyq_.push(id, down); }
    void prepare(int host_rate, int max_block) {
        bridge_.setup(host_rate, max_block, kRate, 1, 0.0, 2);
        bridge_rate_ = host_rate;
    }
    // The host's latency: the rate bridge and the converters' path through the machine (kDryPath frames at the
    // machine's rate: an input sample reaches the output that many frames later on a dry setting).
    long latency() const { return bridge_.latency() + std::lround(kDryPath * double(bridge_rate_) / double(kRate)); }
    static constexpr double kDryPath = 4.0;   // measured: 93, 100 and 184 samples at 44.1, 48 and 96 kHz

    // Wants not yet taken count as busy in panel() at once (the driver takes them at its next tick), so nothing
    // is worked out against a value that is about to go.
    void set_wants(const Wants& w) {
        Wants x = w;
        x.post = posted_.load(std::memory_order_relaxed) + 1;
        posted_.store(x.post, std::memory_order_relaxed);
        mailbox_.post(x);
    }
    Shown panel() const {
        Shown p;
        for (;;) {
            const uint32_t s0 = seq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(&p, &pub_, sizeof p);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == s0) break;
        }
        if (p.wants_taken != posted_.load(std::memory_order_relaxed)) p.busy = true;
        return p;
    }

    // Not concurrent with process(): runs the driver on this thread (silent input, output dropped) until it
    // is idle, at most max_seconds of machine time. The ESPs run meanwhile, as on the unit: a load needs them (boot).
    void run_until_idle(double max_seconds = 20.0) {
        if (!u_) return;
        const uint64_t until = u_->frames() + uint64_t(max_seconds * double(kRate));
        take_wants();
        while (u_->frames() < until) {
            u_->run(size_t(kTick - u_->frames() % kTick), nullptr, nullptr);
            tick();
            if (!busy()) break;
        }
        snapshot();
        publish();
    }

    // ---- audio thread ----
    // stereo in; in and out may alias
    void process(const float* const* in, float* out_l, float* out_r, int n) {
        if (!bridge_.ready() || !u_) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
            return;
        }
        const float* ins[2] = {in[0], in[1] ? in[1] : in[0]};
        bridge_.process(ins, out_l, out_r, n, [this](const float* const* x, float* l, float* r, int count) {
            int i = 0;
            while (i < count) {
                const int to_tick = int(kTick - u_->frames() % kTick);
                const int k = std::min(count - i, to_tick);
                float iv[2 * kTick], ov[2 * kTick];
                for (int j = 0; j < k; j++) iv[2 * j] = x[0][i + j], iv[2 * j + 1] = x[1][i + j];
                u_->run(size_t(k), iv, ov);
                for (int j = 0; j < k; j++) l[i + j] = ov[2 * j], r[i + j] = ov[2 * j + 1];
                i += k;
                if (u_->frames() % kTick == 0) tick();
            }
        });
        publish();
    }

private:
    static constexpr uint64_t kTick = 64;                            // driver and key polling, frames (1.3 ms)
    static constexpr uint64_t kHold = uint64_t(0.05 * kRate);       // a panel key's least hold
    static constexpr uint64_t kQuiet = uint64_t(0.8 * kRate);       // keys quiet this long: the host's edits go on
    static constexpr uint64_t kSnapEvery = uint64_t(0.25 * kRate);  // RAM copies
    static constexpr int kMaxQueued = 4;                             // OS calls waiting before the driver sends more
    static constexpr double kKnobSpacing = 0.03;                     // panel knob detents, s apart (no acceleration)
    static constexpr double kBootSeconds = 6.1;

    void take_wants() {
        Wants w;
        if (!mailbox_.take(w)) return;
        taken_ = w.post;
        // edits worked out against an earlier load (or before a panel key) are not sent
        for (int c = 0; c < 2; c++)
            if (w.chip[c].gen != gen_[c]) drop_chip(w, c);
        if (w.fx_gen != fx_gen_) std::memcpy(done_.lfo_serial, w.lfo_serial, sizeof done_.lfo_serial);
        want_ = w;
        have_want_ = true;
    }
    // marks every edit of chip c in w as sent (the loads stay)
    void drop_chip(const Wants& w, int c) {
        const Wants::Chip& s = w.chip[c];
        Wants::Chip& d = done_.chip[c];
        std::memcpy(d.mix_serial, s.mix_serial, sizeof d.mix_serial);
        std::memcpy(d.param_serial, s.param_serial, sizeof d.param_serial);
        std::memcpy(d.tweak_serial, s.tweak_serial, sizeof d.tweak_serial);
        std::memcpy(d.mod_serial, s.mod_serial, sizeof d.mod_serial);
        d.knob_serial = s.knob_serial;
    }
    void new_load(int c) {
        gen_[c]++;
        if (have_want_) drop_chip(want_, c);
    }
    bool loads_pending() const {
        if (!have_want_) return false;
        if (want_.effect_serial != done_.effect_serial) return true;
        for (int c = 0; c < 2; c++)
            if (want_.chip[c].algo_serial != done_.chip[c].algo_serial || want_.chip[c].var_serial != done_.chip[c].var_serial)
                return true;
        return false;
    }
    bool edits_pending() const {
        if (!have_want_) return false;
        for (int l = 0; l < 2; l++)
            if (want_.lfo_serial[l] != done_.lfo_serial[l]) return true;
        for (int c = 0; c < 2; c++) {
            const Wants::Chip &w = want_.chip[c], &d = done_.chip[c];
            if (w.knob_serial != d.knob_serial) return true;
            if (std::memcmp(w.mix_serial, d.mix_serial, sizeof w.mix_serial) || std::memcmp(w.param_serial, d.param_serial, sizeof w.param_serial) ||
                std::memcmp(w.tweak_serial, d.tweak_serial, sizeof w.tweak_serial) || std::memcmp(w.mod_serial, d.mod_serial, sizeof w.mod_serial))
                return true;
        }
        return false;
    }
    bool busy() const { return loads_pending() || edits_pending() || u_->os_call_busy() || os_loading(); }
    // the OS's load task not idle (Unit::loading without its lock: this thread owns the unit)
    bool os_loading() const { return u_->m.r32(0x2034B0) != 0xC; }

    void tick() {
        const uint64_t now = u_->frames();
        const bool keyed = keyq_.poll(now, kHold, [this](int id, bool down) {
            if (id == kKnobDown || id == kKnobUp) {
                if (down) u_->knob(id == kKnobUp ? 1 : -1);
            } else if (id >= 0 && id < 32) {
                u_->key(id, down);
            }
        });
        if (keyed) {   // the panel has the machine: what the host worked out before is stale
            keys_++;
            fx_gen_++;
            new_load(0);
            new_load(1);
            if (have_want_) std::memcpy(done_.lfo_serial, want_.lfo_serial, sizeof done_.lfo_serial);
        }
        take_wants();
        const bool quiet = !keyq_.any_held() && (keyq_.events() == 0 || now - keyq_.last_at() >= kQuiet);
        if (quiet && have_want_) send(now);
        const bool b = busy();
        if ((was_busy_ && !b) || now - snap_at_ >= kSnapEvery) snapshot();
        was_busy_ = b;
    }

    // The next thing the host wants, if the unit's call queue has room: loads first, then (once the OS's load
    // task is idle) the edits, chip A's then chip B's.
    void send(uint64_t) {
        Unit& u = *u_;
        if (u.os_calls_queued() > kMaxQueued) return;
        if (want_.effect_serial != done_.effect_serial) {
            if (u.load_effect(want_.effect) || !valid_effect(want_.effect)) {
                done_.effect_serial = want_.effect_serial;
                fx_gen_++;
                new_load(0);
                new_load(1);
                // a recall loads both chips: their algorithm and variation wants as of now are what it brings
                for (int c = 0; c < 2; c++)
                    done_.chip[c].algo_serial = want_.chip[c].algo_serial, done_.chip[c].var_serial = want_.chip[c].var_serial;
                std::memcpy(done_.lfo_serial, want_.lfo_serial, sizeof done_.lfo_serial);
            }
            return;
        }
        for (int c = 0; c < 2; c++) {
            Wants::Chip &w = want_.chip[c], &d = done_.chip[c];
            if (w.algo_serial != d.algo_serial) {
                if (u.load_algorithm(c, w.family, w.index, std::clamp(w.var, 0, 254))) {
                    d.algo_serial = w.algo_serial;
                    d.var_serial = w.var_serial;   // the load takes the variation along
                    new_load(c);
                }
                return;
            }
            if (w.var_serial != d.var_serial) {
                if (u.load_variation(c, std::clamp(w.var, 0, 254))) {
                    d.var_serial = w.var_serial;
                    new_load(c);
                }
                return;
            }
        }
        if (os_loading() || u.loading()) return;
        for (int l = 0; l < 2; l++)
            if (want_.lfo_serial[l] != done_.lfo_serial[l]) {
                if (u.set_lfo(l, want_.lfo_rate[l], want_.lfo_shape[l], want_.lfo_phase[l]) ||
                    want_.lfo_rate[l] > 52 || want_.lfo_shape[l] > 15 || want_.lfo_phase[l] > 15)
                    done_.lfo_serial[l] = want_.lfo_serial[l];
                return;
            }
        for (int c = 0; c < 2; c++) {
            Wants::Chip &w = want_.chip[c], &d = done_.chip[c];
            for (int k = 0; k < kMixEntries; k++)
                if (w.mix_serial[k] != d.mix_serial[k]) {
                    if (u.set_param(c, 0, k, w.mix[k])) d.mix_serial[k] = w.mix_serial[k];
                    return;
                }
            for (int k = 0; k < kEntries; k++)
                if (w.param_serial[k] != d.param_serial[k]) {
                    if (u.set_param(c, 1, k, w.param[k])) d.param_serial[k] = w.param_serial[k];
                    return;
                }
            for (int k = 0; k < 8; k++)
                if (w.tweak_serial[k] != d.tweak_serial[k]) {
                    if (u.set_tweak(c, k, w.tweak[k]) || w.tweak[k] < -1) d.tweak_serial[k] = w.tweak_serial[k];
                    return;
                }
            if (w.knob_serial != d.knob_serial) {
                if (u.set_mod_knob(c, std::min<int>(w.knob, 127))) d.knob_serial = w.knob_serial;
                return;
            }
            for (int s = 0; s < 4; s++)
                if (w.mod_serial[s] != d.mod_serial[s]) {
                    const ModSlot& m = w.mod[s];
                    if (u.set_mod_slot(c, s, m.source & 15, m.map & 15, m.dest & 0x7f, m.absolute != 0, m.src_min & 0x7f,
                                       m.src_max & 0x7f, m.dest_min, m.dest_max))
                        d.mod_serial[s] = w.mod_serial[s];
                    return;
                }
        }
    }
    static bool valid_effect(int number) {
        const int bank = number / 1000, index = number % 1000;
        return number >= 0 && bank <= 3 && index <= 127 && !(bank == 3 && index > 5);
    }

    void snapshot() {
        snap_at_ = u_->frames();
        const uint32_t s = rseq_.load(std::memory_order_relaxed);
        rseq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(ram_buf_.data(), u_->m.ram.data(), size_t(kRam));
        rseq_.store(s + 2, std::memory_order_release);
    }

    void publish() {
        Shown p;
        p.valid = true;
        std::memcpy(p.lcd, u_->panel.text, sizeof p.lcd);
        p.led_on = u_->panel.led_on;
        p.led_blink = u_->panel.led_blink;
        std::memcpy(p.digits, u_->m.mux + 1, sizeof p.digits);
        std::memcpy(p.ebuf, u_->m.ram.data() + (kEditBuf - kRamBase), size_t(kEditLen));
        p.effect = u_->m.r16(0x200E2C);
        p.edited = u_->m.r8(0x2003F6) != 0;
        p.busy = busy();
        p.gen[0] = gen_[0], p.gen[1] = gen_[1];
        p.fx_gen = fx_gen_;
        p.keys = keys_;
        p.wants_taken = taken_;
        p.frames = u_->frames();
        const uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(&pub_, &p, sizeof p);
        seq_.store(s + 2, std::memory_order_release);
    }

    std::unique_ptr<Unit> u_;
    std::vector<uint8_t> loaded_;   // the RAM image the unit booted from (state), or empty
    kit::RateBridgeT<32> bridge_;
    int bridge_rate_ = int(kRate);
    kit::PanelKeyQueue<64> keyq_;
    kit::Mailbox<Wants> mailbox_;
    std::atomic<uint32_t> posted_{0};
    // audio thread (or the control thread before audio starts)
    Wants want_, done_;
    bool have_want_ = false, was_busy_ = false;
    uint32_t taken_ = 0, gen_[2] = {1, 1}, fx_gen_ = 1, keys_ = 0;
    uint64_t snap_at_ = 0;
    // published
    std::vector<uint8_t> ram_buf_;
    std::atomic<uint32_t> rseq_{0}, seq_{0};
    Shown pub_;
};

}  // namespace dppro
