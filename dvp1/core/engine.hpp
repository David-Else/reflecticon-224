// dvp1::Engine: the whole DVP-1 (core/dvp1.hpp) as a streaming effect at the host's rate, played
// from MIDI. JUCE-free, so tests drive it the way the plugin does.
//
// The unit runs whole on the audio thread, as the RMX16 does: the host CPU sends the DSPs a new
// parameter packet every few milliseconds, reloads them on a mode or program change, and plays
// notes from MIDI, so nothing can be computed ahead. Settings go in the way a user's do, on the
// unit's own keys and VALUE EDITOR knob, and come back from the firmware's own RAM (settings.hpp):
//
//   control thread   set_target() posts the wanted settings (only the fields the host changed,
//                    Settings::want) with a serial number.
//   audio thread     process() runs the unit. Between actions its driver reads the firmware's
//                    settings and makes the next one move towards the target, in this order:
//                    program (PROGRAM, bank, number), mode key, CHORUS, UNISON, then each
//                    parameter (PARAMETER and its two digits unless it is selected; then UP / DOWN
//                    for a few steps, else the knob, minding the firmware's 15-step pickup). Keys
//                    are held 40 ms with 40 ms between them (25-30 ms is reliable, 20 ms not:
//                    korg-dvp1 notes 2026-12-08-0338). A step that makes no progress in four tries
//                    gives up on that target. Once the firmware holds the target (or gave up), the
//                    target's serial is reported done.
//   either           snapshot(): the display, LEDs and firmware settings, published by the audio side
//                    through a seqlock (the audio side never waits).
//
// Whenever nothing is pending, the firmware's settings are published as Snapshot::adopt
// (adopt_serial counts changes) for the host's parameters: a program change, a MIDI program change
// or SysEx from the host's track, and the panel used directly all come back to the host this way.
//
// Before audio starts, run_until_idle() runs the driver on the calling thread instead (the machine
// decides when that is safe), so a session's settings are in place before its first block.
//
// Hardware mode: panel_key() queues a raw key for the thread running the unit, held at least
// kMinHold. A panel key stops the driver at once (a key it holds is released) and drops its target.
//
// MIDI: midi() stamps each event with the internal sample it lands on (kit::RateBridgeT::
// internal_time) and the render hands its bytes to the host's serial port at that sample
// (dvp1::Unit::midi_in, which paces them at the MIDI rate, 320 us a byte).
//
// The battery RAM (the 64 programs, the edit buffer and the globals) is copied out every half
// second for the session (battery()), and boot() can restore it.
//
// Converters: the plugin's +-1.0 is taken as the ADC's full scale (an assumption); the output is the
// DAC word / 32768, muted while the firmware holds MUTE (PB2). The service manual gives both
// converter filters a 10 kHz corner, which the rate bridge's cutoff stands in for.
#pragma once
#include "dvp1.hpp"
#include "keyplan.hpp"
#include "settings.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/midi.hpp"
#include "../../shared/core/panel.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace dvp1 {

// 21 739.13 Hz exactly: 12 MHz / 552 (CO1 = 2 us x 23). Given to the rate bridge as 500000 / 23.
constexpr long kRateNum = 500000, kRateDen = 23;
constexpr double kFilterHz = 10000.0;   // the converter filters' corner (service manual, KLM-1000)
// milliseconds of machine time in internal samples
constexpr int ms(double v) { return int(v * double(kRateNum) / double(kRateDen) / 1000.0 + 0.5); }

struct Target {
    Settings s;
    uint32_t serial = 0;
};

// What the panel shows and the firmware holds, from the thread that runs the unit.
struct Snapshot {
    bool valid = false;
    uint8_t seg[6] = {};       // the six digits' latches (bit 0 a .. bit 6 g, bit 7 dp)
    uint8_t led40 = 0, led80 = 0;
    bool muted = false;
    Settings now;              // the firmware's settings
    bool now_ok = false;
    bool busy = false;         // the driver is working on a target
    int driver_key = -1;       // the panel key id the driver holds now, -1 = none
    uint32_t done_serial = 0;  // the newest target the driver has finished with
    bool gave_up = false;      // ... and whether it gave up on it
    Settings adopt;            // the firmware's settings, for the host
    uint32_t adopt_serial = 0;
    uint64_t midi_dropped = 0;
};

class Engine {
public:
    Engine() : u_(std::make_unique<Unit>()) {
        for (auto& d : u_->dsp) d.record_boot = false;   // it allocates; logging only
        for (int i = 0; i < 8; i++) pots_[i].store(0x80, std::memory_order_relaxed);
    }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    static constexpr double kRate = double(kRateNum) / double(kRateDen);
    static constexpr int kBattery = kRamSize;

    // ---- control thread ----
    // rom: the 32 KB program EPROM. battery: a saved RAM image (battery()) or nullptr for a cleared
    // one (the firmware then loads its 64 factory programs: "PrLoAd"). Runs the power-up (2.6 s of
    // machine time; MUTE lifts at 2.16 s) here.
    bool boot(const uint8_t* rom, size_t n, const uint8_t* battery = nullptr, size_t battery_len = 0) {
        if (!u_->set_rom(rom, n)) return false;
        if (battery && battery_len == size_t(kBattery)) std::memcpy(u_->ram, battery, size_t(kBattery));
        if (!u_->power_on()) return false;
        t_ = 0;
        const long n_boot = long(2.6 * kRate);
        for (long i = 0; i < n_boot; i += kChunk) render_chunk(nullptr, nullptr, int(std::min<long>(kChunk, n_boot - i)));
        snapshot_battery();
        publish();
        Settings s;
        return read_settings(*u_, s) && !u_->muted();
    }

    // The newest copy of the battery RAM (control thread; the copy is made by the unit's thread).
    std::string battery() const {
        std::string out(size_t(kBattery), '\0');
        for (;;) {
            uint32_t s0 = bseq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(&out[0], bat_, size_t(kBattery));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (bseq_.load(std::memory_order_relaxed) == s0) return out;
        }
    }

    // A raw panel key (panel ids: 8 * row + bit), from one control thread at a time.
    void panel_key(int id, bool down) { keyq_.push(id, down); }
    // The pots the firmware reads: 0 = AN0 TUNE, 2 = AN2 VALUE EDITOR; 0-255.
    void set_pot(int an, int value) {
        if (an >= 0 && an < 8) pots_[an].store(std::clamp(value, 0, 255), std::memory_order_relaxed);
    }
    void set_write_switch(bool enable) { write_enable_.store(enable, std::memory_order_relaxed); }
    void set_input_gain(float g) { in_gain_.store(g, std::memory_order_relaxed); }

    void prepare(int host_rate, int max_block) { bridge_.setup(host_rate, max_block, kRateNum, kRateDen, kFilterHz, 1); }
    long latency() const { return bridge_.latency(); }

    void set_target(const Target& t) { mailbox_.post(t); }

    // Not concurrent with process(): runs the driver on this thread (silent input, output dropped)
    // until it is idle, at most `max_seconds` of machine time.
    void run_until_idle(double max_seconds = 30.0) {
        take_target();
        const long n = long(max_seconds * kRate);
        for (long i = 0; i < n; i += kChunk) {
            render_chunk(nullptr, nullptr, kChunk);
            if (!have_next_ && !drv_.active() && !verify_pending_) break;
        }
        snapshot_battery();
        publish();
    }

    Snapshot snapshot() const {
        Snapshot p;
        for (;;) {
            uint32_t s0 = seq_.load(std::memory_order_acquire);
            if (s0 & 1) continue;
            std::memcpy(static_cast<void*>(&p), &pub_, sizeof p);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == s0) return p;
        }
    }

    // ---- audio thread ----
    // One MIDI event, `offset` host samples into the next process() call.
    void midi(const uint8_t* bytes, int n, int offset) { midiq_.push(bridge_.internal_time(offset), bytes, n); }

    // mono in, mono out (the unit's DAC); in and out may alias
    void process(const float* in, float* out, int n) {
        if (!bridge_.ready()) {
            std::fill(out, out + n, 0.0f);
            return;
        }
        take_target();
        const float* ins[1] = {in};
        bridge_.process(ins, out, out, n, [this](const float* const* x, float* l, float* r, int count) {
            const float gi = in_gain_.load(std::memory_order_relaxed);
            const double t0 = double(bridge_.rendered());
            int done = 0;
            midiq_.pop_before(t0 + count, [&](double t, const uint8_t* b, int nb) {
                const int at = std::clamp(int(std::lround(t - t0)), done, count);
                while (done < at) {
                    const int m = std::min(at - done, kChunk);
                    render_chunk(x[0] + done, l + done, m, gi);
                    done += m;
                }
                for (int i = 0; i < nb; i++) u_->midi_in(b[i]);
            });
            while (done < count) {
                const int m = std::min(count - done, kChunk);
                render_chunk(x[0] + done, l + done, m, gi);
                done += m;
            }
            std::copy(l, l + count, r);
        });
        publish();
    }

    // For tests: the unit itself (only from the thread that runs it).
    Unit& unit() { return *u_; }
    uint64_t samples() const { return t_; }

private:
    static constexpr int kChunk = 32;   // internal samples between driver ticks (1.47 ms)
    static constexpr int kHold = ms(40), kGap = ms(40);
    static constexpr int kMinHold = ms(80), kQuiet = ms(400);
    static constexpr int kPotStep = 96, kPotWait = ms(12);   // knob moves: < 128 counts per ADC scan
    static constexpr int kMaxTries = 4;

    void take_target() {
        Target t;
        if (mailbox_.take(t)) {
            next_ = t.s;
            next_serial_ = t.serial;
            have_next_ = true;
            give_up_ = false;
            tries_ = 0;
            last_step_ = -1;
        }
    }

    // ---- one chunk of the unit (whichever thread owns it) ----
    void render_chunk(const float* in, float* out, int m, float gain = 1.0f) {
        tick();
        if (in) {
            for (int i = 0; i < m; i++) inbuf_[i] = in[i] * gain;
        } else {
            std::fill(inbuf_, inbuf_ + m, 0.0f);
        }
        u_->process(inbuf_, out ? out : outbuf_, m);
        t_ += uint64_t(m);
    }

    void apply_inputs() {
        for (int i = 0; i < 8; i++) {
            const int v = pots_[i].load(std::memory_order_relaxed);
            if (v != pot_set_[i]) u_->set_pot(i, uint8_t(v)), pot_set_[i] = v;
        }
        settings_write_switch(*u_, write_enable_.load(std::memory_order_relaxed));
    }

    // ---- the panel's own keys, the pots and the driver: every chunk ----
    bool manual_quiet() const { return !keyq_.any_held() && t_ - keyq_.last_at() >= uint64_t(kQuiet); }
    void tick() {
        apply_inputs();
        const bool any = keyq_.poll(t_, kMinHold, [this](int id, bool down) { u_->set_key(id >> 3, id & 7, down); });
        if (any) {   // the user has the panel: stop typing and drop the target
            if (drv_.holding()) u_->set_key(drv_.held_key() >> 3, drv_.held_key() & 7, false);
            drv_.clear();
            verify_pending_ = false;
            if (have_next_) finish(false, false);
        }
        if ((t_ % uint64_t(ms(500))) < uint64_t(kChunk)) snapshot_battery();
        drive();
        // the firmware's settings for the host, whenever nothing is pending
        if ((t_ & 1023) < uint64_t(kChunk) && !have_next_ && !drv_.active() && !verify_pending_ && manual_quiet())
            offer_settings();
    }

    void snapshot_battery() {
        uint32_t s = bseq_.load(std::memory_order_relaxed);
        bseq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(bat_, u_->ram, size_t(kBattery));
        bseq_.store(s + 2, std::memory_order_release);
    }

    void finish(bool gave_up, bool offer = true) {
        have_next_ = false;
        done_serial_ = next_serial_;
        gave_up_last_ = gave_up;
        // what the firmware now holds goes to the host and the session at once
        snapshot_battery();
        if (offer) offer_settings();
    }
    void offer_settings() {
        Settings got;
        if (read_settings(*u_, got) && !(got == adopt_)) {
            adopt_ = got;
            adopt_serial_++;
        }
    }

    // ---- the key driver: one step at a time, reading the firmware back between steps ----
    void drive() {
        if (drv_.active()) {
            drv_.step(*u_, t_);
            if (!drv_.active()) {
                verify_pending_ = true;
                verify_at_ = t_ + uint64_t(drv_.settle());
            }
            return;
        }
        if (verify_pending_) {
            if (t_ < verify_at_) return;
            verify_pending_ = false;
        }
        if (!have_next_) return;
        Settings cur;
        if (!read_settings(*u_, cur)) return;
        if (same(next_, cur)) {
            finish(false);
            return;
        }
        drv_.clear();
        const int step = plan_step(cur);
        if (step == last_step_) {
            if (++tries_ >= kMaxTries) {
                drv_.clear();
                finish(true);
                return;
            }
        } else {
            last_step_ = step;
            tries_ = 0;
        }
        if (!drv_.active()) finish(true);   // nothing the keys can do
    }

    void press(int key, int hold = kHold, int gap = kGap) { drv_.key(key, hold, gap); }

    bool bank_hold_on() const { return u_->leds[1] & 0x80; }   // the dot on the program's bank digit

    bool selected(int number) const {
        const int bcd = (number / 10) << 4 | (number % 10);
        return u_->ram[kRamSelected] == bcd && (u_->leds[0x08] & 0x7F) != 0x40;   // digit 3 not "-"
    }

    // Plans the next step towards next_ from cur; returns an id for the step (for the tries count).
    int plan_step(const Settings& cur) {
        const Settings& w = next_;
        if (w.slot >= 0 && w.slot != cur.slot) {
            const bool hold = bank_hold_on();
            if (hold) press(KBankHold);
            press(KProgram);
            press(KNum1 + w.slot / 8);
            press(KNum1 + w.slot % 8);
            if (hold) press(KBankHold);
            drv_.set_settle(ms(250));   // the record copy (~20 ms) and the DSP reload (up to ~71 ms)
            return 1;
        }
        if (w.mode >= 0 && w.mode != cur.mode) {
            press(mode_key(w.mode));
            drv_.set_settle(ms(250));
            return 2;
        }
        if (w.chorus >= 0 && w.chorus != cur.chorus) {
            press(KChorus);
            drv_.set_settle(ms(80));
            return 3;
        }
        if (w.unison >= 0 && w.unison != cur.unison) {
            press(KUnison);
            drv_.set_settle(ms(80));
            return 4;
        }
        for (int i = 0; i < kNumParams; i++) {
            const ParamDef& d = kParams[i];
            if (!(w.want >> i & 1) || !editable(d, cur.mode) || w.val[i] == cur.val[i]) continue;
            if (!selected(d.number)) {
                press(KParameter);
                press(KNum1 + d.number / 10 - 1);
                press(KNum1 + d.number % 10 - 1);
                drv_.set_settle(ms(80));
                return 100 + i;
            }
            plan_value(d, cur.val[i], w.val[i]);
            drv_.set_settle(ms(80));
            return 200 + i;
        }
        return 0;
    }

    // From value cv to tv of the selected parameter: UP / DOWN for a few steps, else the knob.
    void plan_value(const ParamDef& d, int cv, int tv) {
        int pc, pt;
        if (d.off_rule && (cv == kOff || tv == kOff)) {
            if (cv == kOff && tv == kOff) return;
            if (cv == kOff) pc = tv >= 0 ? 13 : -13, pt = tv;
            else pt = cv >= 0 ? 13 : -13, pc = cv;
        } else {
            pc = cv, pt = tv;
        }
        const int n = std::abs(pt - pc);
        if (n <= 4) {
            for (int k = 0; k < n; k++) press(pt > pc ? KUp : KDown);
            return;
        }
        // the knob: a pot position whose K stores tv, more than 15 from the K at selection
        const uint8_t* curve = u_->rom + kRomCurve;
        const int ksel = u_->ram[kRamKSel];
        // the middle of the longest run of pot positions that store `value` (off, for notes 1-5,
        // is two runs, one at each end of the knob)
        auto pick = [&](int value, bool far) {
            int best = -1, best_len = 0, start = -1;
            for (int p = 0; p <= 256; p++) {
                bool hit = false;
                if (p < 256) {
                    const int K = curve[p];
                    hit = knob_value(d, K) == value && (!far || std::abs(K - ksel) > 15);
                }
                if (hit && start < 0) start = p;
                if (!hit && start >= 0) {
                    if (p - start > best_len) best_len = p - start, best = (start + p - 1) / 2;
                    start = -1;
                }
            }
            return best;
        };
        int p = pick(tv, true);
        if (p < 0) {   // all of tv lies near the pickup point: first move away (keeping cv if possible)
            int away = pick(cv, true);
            if (away < 0) away = ksel >= 64 ? 0 : 255;
            move_pot(away);
            p = pick(tv, false);
            if (p < 0) return;
        }
        move_pot(p);
    }
    void move_pot(int to) {
        int at = planned_pot_ >= 0 ? planned_pot_ : u_->pots[2];
        if (!drv_.active()) at = u_->pots[2];
        while (at != to) {
            at = to > at ? std::min(to, at + kPotStep) : std::max(to, at - kPotStep);
            drv_.pot(2, at, kPotWait);
        }
        planned_pot_ = at;
    }

    void publish() {
        Snapshot& p = scratch_;
        p.valid = true;
        for (int g = 0; g < 6; g++) p.seg[g] = u_->leds[1 << g];
        p.led40 = u_->leds[0x40];
        p.led80 = u_->leds[0x80];
        p.muted = u_->muted();
        p.now_ok = read_settings(*u_, p.now);
        p.busy = have_next_ || drv_.active() || verify_pending_;
        p.driver_key = drv_.holding() ? drv_.held_key() : -1;
        p.done_serial = done_serial_;
        p.gave_up = gave_up_last_;
        p.adopt = adopt_;
        p.adopt_serial = adopt_serial_;
        p.midi_dropped = midiq_.dropped();
        uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(static_cast<void*>(&pub_), &p, sizeof p);
        seq_.store(s + 2, std::memory_order_release);
    }

    std::unique_ptr<Unit> u_;
    kit::RateBridge bridge_;
    kit::MidiQueue midiq_;
    kit::Mailbox<Target> mailbox_;
    kit::PanelKeyQueue<64> keyq_;
    std::atomic<int> pots_[8];
    int pot_set_[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    std::atomic<bool> write_enable_{false};
    std::atomic<float> in_gain_{1.0f};
    float inbuf_[kChunk] = {}, outbuf_[kChunk] = {};
    uint64_t t_ = 0;

    // driver state (the unit's thread)
    KeyPlan drv_;
    Settings next_;
    uint32_t next_serial_ = 0, done_serial_ = 0;
    bool have_next_ = false, verify_pending_ = false, give_up_ = false, gave_up_last_ = false;
    uint64_t verify_at_ = 0;
    int tries_ = 0, last_step_ = -1, planned_pot_ = -1;
    Settings adopt_;
    uint32_t adopt_serial_ = 0;

    // publication
    Snapshot scratch_, pub_;
    std::atomic<uint32_t> seq_{0};
    uint8_t bat_[kBattery] = {};
    std::atomic<uint32_t> bseq_{0};
};

}  // namespace dvp1
