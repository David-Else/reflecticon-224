// A level meter for a hardware panel's LEDs, where the unit meters a signal the emulation has but the
// firmware never sees (an analog level detector, a circuit of the panel): the audio thread notes the
// peaks it passes, the control thread reads the level to light the LEDs by.
//
// What it shows is the peak since the last look, or, if that is lower, the level last shown falling
// 20 dB a second (wall clock): a short peak lights its LEDs for at least one look, and the meter
// drains when the audio stops. The kit's other panel meters (DN780, SG323, SP2016) fall the same way.
// Levels are in dB relative to 1.0, the full scale of the host's samples.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>

namespace kit {

class PeakMeter {
public:
    // audio thread: the largest |sample| of a block (a NaN is ignored)
    void note(const float* x, int n) noexcept {
        float pk = 0.0f;
        for (int i = 0; i < n; i++) pk = std::max(pk, std::fabs(x[i]));
        note(pk);
    }
    void note(float peak) noexcept {
        float was = peak_.load(std::memory_order_relaxed);
        while (peak > was && !peak_.compare_exchange_weak(was, peak, std::memory_order_relaxed)) {}
    }

    // control thread (one reader): the level to show now, in dB re 1.0 (-120 for silence)
    float level_db() const {
        const float pk = peak_.exchange(0.0f, std::memory_order_relaxed);
        const float db = pk > 0.0f ? 20.0f * std::log10(pk) : kFloor;
        const auto now = std::chrono::steady_clock::now();
        const float dt = at_ == std::chrono::steady_clock::time_point{} ? 0.0f : std::chrono::duration<float>(now - at_).count();
        at_ = now;
        shown_ = std::max({db, shown_ - kFallDbPerSecond * dt, kFloor});
        return shown_;
    }

    static constexpr float kFloor = -120.0f, kFallDbPerSecond = 20.0f;

private:
    mutable std::atomic<float> peak_{0.0f};
    mutable float shown_ = kFloor;
    mutable std::chrono::steady_clock::time_point at_{};
};

}  // namespace kit
