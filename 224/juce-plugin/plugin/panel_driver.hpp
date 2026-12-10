// The hardware panel's way into the machine: the editor's key presses and
// fader moves go straight to the emulated remote, with no operator in
// between, and its displays and LEDs come back as the firmware wrote them.
//
// Which remote: the set's catalog says (lexcat::Remote); an unrecognized set
// gets the LARC if the firmware opened its link, else a control head.
//   Control head (224, 224X): the 8255 scan of the 224X service manual's
//     table 3.2. Written bytes (Engine::panel_digits, active low): 0-2 the
//     three 7-segment digits (2 leftmost; bit 0 = segment a .. 6 = g, 7 =
//     DP), 3 the PROGRAM 1-8 LEDs, 4 IMED/PAGE SET CALL SHIFT REG A-D, 5 the
//     unit LEDs SEC MS Hz KHz (bits 0-3) and OVFL (bit 4), 6 and 7 the left
//     and right headroom LEDs (bit 0 = 0 dB .. bit 4 = 24 dB) and the select
//     LEDs 1-3 and 4-6 (bits 5-7). Read: three button banks (PROGRAM 1-8;
//     IMED SET CALL SHIFT REG A-D; select 1-6), a pressed button reading 0,
//     and six pots 0-255. Key id = bank * 8 + bit; a bank is written whole
//     (Engine::button), so chords go through.
//   LARC (224XL): its serial link. A key is a make byte 0x20-0x3F and its
//     break (Engine::key sends make & ~0x20); a fader a slot and a value
//     2-254 (Engine::fader). Key id = the make byte. The firmware sends 48
//     characters (two display lines of 12, then the fader-label strip, 6 x
//     4) and four indicator bytes (the bar meters).
// The tables are the web page's hardware mode (web-demo hardware.js, drawn
// from the same service manual table and read off the running firmware).
//
// Each publish also says which sliders wait for their soft pickup, where
// they take over and where the program's values put them (pickup.hpp). A
// fader pushed with `takeOver` (the panel's "Follow the program") first makes
// its parameter live, so a waiting slider moves the value from where it is.
//
// Threads: push_key / push_fader on the message thread; service() and
// publish() on the audio thread (no allocation, no locks); read() anywhere.
//
// A key is held at least kMinHold of machine time (the control head is
// scanned, and a click shorter than a scan pass would be missed); quick taps
// reach the firmware as separate presses (kit::PanelKeyQueue). Nothing is
// applied while an operator task runs: the keys wait for it. While the
// panel is in use (a key held, or played in the last kHoldSeconds) the
// operator starts no task (MachineSink::holding), the scheduler re-reads
// the machine every kRefreshSeconds so the host parameters follow it, and
// the operator resyncs from RAM before its next task (panelUsed).
#pragma once
#include "live_machine.hpp"
#include "pickup.hpp"
#include "../editor/ui_interface.hpp"
#include "../source/params/scheduler.hpp"
#include "../source/params/seqlock.hpp"
#include "../../../shared/core/panel.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace lexplug {

class PanelDriver {
public:
    static constexpr double kRate = 48000.0;
    static constexpr double kMinHoldHead = 0.06;     // seconds (hardware.js MIN_HOLD)
    static constexpr double kMinHoldLarc = 0.03;     // a serial key needs only its make and break apart
    static constexpr double kHoldSeconds = 1.5;      // no operator task this long after the last panel input
    static constexpr double kRefreshSeconds = 0.25;  // re-read the machine this often while in use
    static constexpr double kFaderSeconds = 0.01;    // a fader's latest position at most this often

    // --- message thread -------------------------------------------------
    void push_key(int id, bool down) {
        keys_.push(id, down);
    }
    void push_fader(int slot, int value, bool takeOver) {
        if (slot < 0 || slot >= 6) {
            return;
        }
        // The value and the take-over travel together (kTakeOver).
        faders_[size_t(slot)].store(std::clamp(value, 0, 255) | (takeOver ? kTakeOver : 0), std::memory_order_relaxed);
        dirty_.fetch_or(1u << slot, std::memory_order_release);
    }

    // --- any thread ------------------------------------------------------
    lexui::UiPanel read() const {
        return channel_.read();
    }

    // --- audio thread ------------------------------------------------------
    // A new machine: forget the old one's buttons (its banks are its own).
    void attach(LiveMachine *machine) {
        machine_ = machine;
        masks_.fill(0);
        remote_ = machine == nullptr ? lexui::UiRemote::None : remote_of(*machine);
        active_ = false;
    }

    // At the start of each rendered chunk (at least every scheduler quantum).
    // Applies what is due; tells the sink whether to hold off the operator.
    void service(MachineSink &sink, lexparams::Scheduler &scheduler) {
        if (machine_ == nullptr) {
            return;
        }
        LiveMachine &m = *machine_;
        if (remote_ == lexui::UiRemote::None || (remote_ == lexui::UiRemote::Head224X && m.session.engine.larc_connected())) {
            remote_ = remote_of(m);
        }
        const uint64_t now = m.session.frame();
        bool applied = false;
        if (!m.port->busy()) {
            Engine &engine = m.session.engine;
            const bool larc = remote_ == lexui::UiRemote::Larc;
            const auto hold = uint64_t((larc ? kMinHoldLarc : kMinHoldHead) * kRate);
            applied = keys_.poll(now, hold, [&](int id, bool down) {
                if (larc) {
                    if (id >= 0x20 && id < 0x40) {
                        engine.key(unsigned(id), down);
                    }
                    return;
                }
                if (id < 0 || id >= 24) {
                    return;
                }
                const unsigned bank = unsigned(id) / 8, bit = 1u << (unsigned(id) % 8);
                masks_[bank] = uint8_t(down ? masks_[bank] | bit : masks_[bank] & ~bit);
                engine.button(bank, masks_[bank]);
            });
            if (dirty_.load(std::memory_order_acquire) != 0 && now - fader_at_ >= uint64_t(kFaderSeconds * kRate)) {
                const unsigned dirty = dirty_.exchange(0, std::memory_order_acq_rel);
                for (unsigned slot = 0; slot < 6; slot++) {
                    if ((dirty & (1u << slot)) == 0) {
                        continue;
                    }
                    const int pushed = faders_[slot].load(std::memory_order_relaxed);
                    const int v = pushed & 0xff;
                    if ((pushed & kTakeOver) != 0) {
                        pickup::takeOver(engine, m.reader, remote_, slot);
                    }
                    if (larc) {
                        engine.fader(slot, unsigned(std::clamp(v, 2, 254)));
                    } else {
                        engine.pot(slot, unsigned(v));
                    }
                }
                fader_at_ = now;
                applied = true;
            }
        }
        if (applied) {
            m.port->panelUsed();
            last_input_ = now;
            if (!active_) {
                active_ = true;
                refresh_at_ = now;   // the first change shows at once
            }
        }
        if (active_) {
            const bool keyDown = keys_.any_held();
            if (now >= refresh_at_) {
                scheduler.requestRefresh();
                refresh_at_ = now + uint64_t(kRefreshSeconds * kRate);
            }
            if (!keyDown && now - last_input_ >= uint64_t(kHoldSeconds * kRate)) {
                active_ = false;
                scheduler.requestRefresh();   // the final state
            }
        }
        sink.set_holding(active_);
    }

    // After each host block: what the panel shows now. `machine`: the
    // scheduler's last reading (where the easy controls put the sliders).
    void publish(bool operating, const lexparams::MachineState &machine) {
        lexui::UiPanel p{};
        p.serial = ++serial_;
        p.remote = remote_;
        p.operating = operating;
        p.inUse = active_;
        if (machine_ != nullptr) {
            Engine &engine = machine_->session.engine;
            p.valid = true;
            const uint8_t *digits = engine.panel_digits();
            for (int i = 0; i < 9; i++) {
                p.leds[i] = uint8_t(~digits[i]);
            }
            std::memcpy(p.text, engine.larc_text(), sizeof p.text);
            std::memcpy(p.indicators, engine.larc_indicators(), sizeof p.indicators);
            for (unsigned slot = 0; slot < 6; slot++) {
                if (remote_ == lexui::UiRemote::Larc) {
                    p.positions[slot] = engine.peek(uint16_t(0x3c00 + slot));   // larc.js PHYSICAL
                } else {
                    p.positions[slot] = engine.host().panel.pots[slot];
                }
            }
            const pickup::Points points = pickup::read(engine, machine_->reader, remote_, &machine);
            p.armed = points.armed;
            std::memcpy(p.pickup, points.at, sizeof p.pickup);
            std::memcpy(p.programAt, points.programAt, sizeof p.programAt);
        }
        channel_.write(p);
    }

private:
    static constexpr int kTakeOver = 0x100;   // in faders_: take the slot over first

    static lexui::UiRemote remote_of(LiveMachine &m) {
        if (m.catalog != nullptr) {
            switch (m.catalog->remote) {
                case lexcat::Remote::Larc: return lexui::UiRemote::Larc;
                case lexcat::Remote::Panel: return lexui::UiRemote::Head224X;
                case lexcat::Remote::Panel224: return lexui::UiRemote::Head224;
            }
        }
        if (m.session.engine.larc_connected()) {
            return lexui::UiRemote::Larc;
        }
        return m.model == 1 ? lexui::UiRemote::Head224 : lexui::UiRemote::Head224X;
    }

    LiveMachine *machine_ = nullptr;
    lexui::UiRemote remote_ = lexui::UiRemote::None;
    kit::PanelKeyQueue<64> keys_;
    std::array<std::atomic<int>, 6> faders_{};
    std::atomic<unsigned> dirty_{0};
    std::array<uint8_t, 3> masks_{};
    uint64_t fader_at_ = 0, last_input_ = 0, refresh_at_ = 0;
    bool active_ = false;
    uint32_t serial_ = 0;
    lexparams::Seqlock<lexui::UiPanel> channel_;
};

}  // namespace lexplug
