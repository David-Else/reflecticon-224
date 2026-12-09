// A sequence of actions on the DVP-1's panel for the engine's driver: key presses (down for `hold`,
// then `gap` before the next action), pot moves (set, then wait) and plain waits. Fixed capacity,
// never allocates; times are internal samples.
#pragma once
#include "dvp1.hpp"
#include <cstdint>

namespace dvp1 {

class KeyPlan {
public:
    static constexpr int kMax = 192;

    void clear() { n_ = i_ = 0, phase_ = 0, settle_ = 0; }
    bool active() const { return i_ < n_; }
    bool full() const { return n_ >= kMax; }
    // the key the plan holds down now (only while holding())
    bool holding() const { return active() && s_[i_].kind == Key && phase_ == 1; }
    int held_key() const { return s_[i_].id; }
    // how long the engine waits after the last action before it reads the firmware back
    int settle() const { return settle_; }
    void set_settle(int samples) { settle_ = samples; }

    void key(int id, int hold, int gap) { add({Key, id, 0, hold, gap}); }
    void pot(int an, int value, int wait) { add({Pot, an, value, 0, wait}); }
    void wait(int samples) { add({Wait, 0, 0, 0, samples}); }

    // Run the current action at time t (the engine calls this every chunk).
    void step(Unit& u, uint64_t t) {
        if (!active()) return;
        const S& s = s_[i_];
        switch (s.kind) {
        case Key:
            if (phase_ == 0) {
                u.set_key(s.id >> 3, s.id & 7, true);
                phase_ = 1, at_ = t;
            } else if (phase_ == 1 && t - at_ >= uint64_t(s.hold)) {
                u.set_key(s.id >> 3, s.id & 7, false);
                phase_ = 2, at_ = t;
            } else if (phase_ == 2 && t - at_ >= uint64_t(s.gap)) {
                next();
            }
            break;
        case Pot:
            if (phase_ == 0) {
                u.set_pot(s.id, uint8_t(s.value));
                phase_ = 2, at_ = t;
            } else if (t - at_ >= uint64_t(s.gap)) {
                next();
            }
            break;
        case Wait:
            if (phase_ == 0) phase_ = 2, at_ = t;
            else if (t - at_ >= uint64_t(s.gap)) next();
            break;
        }
    }

private:
    enum Kind : uint8_t { Key, Pot, Wait };
    struct S {
        Kind kind;
        int id, value, hold, gap;
    };
    void add(const S& s) {
        if (n_ < kMax) s_[n_++] = s;
    }
    void next() { i_++, phase_ = 0; }
    S s_[kMax] = {};
    int n_ = 0, i_ = 0, phase_ = 0, settle_ = 0;
    uint64_t at_ = 0;
};

}  // namespace dvp1
