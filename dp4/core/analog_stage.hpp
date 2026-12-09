// The DP/4's analog model (analog.h, from the DP/4+ analog board schematic) as an ensoniq::AnalogStage,
// for dp4::Engine::set_analog(). Four channels at the machine rate, oversample 1 (its 4x output keeps the
// images above fs/2, which would need a second resampler to the host's rate).
//
// It can be switched while running (set_on: the plugin's "Analog model", off by default). The model runs all the
// time, so its filters already hold the signal when it comes on. Off, the converters alone run instead, through
// delays as long as the model's: round(latency_in()) before the ADC, round(latency_out()) after the DAC. So the
// machine's timing and the latency the host is told (latency(), the model's) are the same either way, within
// the rounding (65 of the model's 65.14 machine samples); the kit reads a machine's latency only when it is
// prepared. A switch crossfades the two over 10 ms, the ADC codes and the outputs alike.
#pragma once
#include "analog.h"
#include "../../ensoniq/analog.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>

namespace dp4 {

class AnalogModel final : public ensoniq::AnalogStage {
public:
    explicit AnalogModel(Analog::Level level = Analog::Level::Minus10) : level_(level) {}
    // Any thread: the model on, or the converters alone, delayed. Takes effect over the next 10 ms.
    void set_on(bool on) { on_.store(on, std::memory_order_relaxed); }
    bool on() const { return on_.load(std::memory_order_relaxed); }
    // The machine samples the plain path is delayed by before the ADC and after the DAC (after reset()).
    int delay_in() const { return din_; }
    int delay_out() const { return dout_; }

    void reset(double, int, int) override {
        a_.setup(level_, 1, true);
        din_ = std::clamp(int(std::lround(a_.latency_in())), 0, kRing - 1);
        dout_ = std::clamp(int(std::lround(a_.latency_out())), 0, kRing - 1);
        for (auto& ch : in_ring_) std::fill(std::begin(ch), std::end(ch), 0.0f);
        for (auto& ch : out_ring_) std::fill(std::begin(ch), std::end(ch), int16_t(0));
        pos_ = 0;
        g_ = on() ? 1.0f : 0.0f;
        step_ = float(1.0 / (0.010 * Analog::fs()));
    }
    void adc(const float* in, int16_t* codes) override {
        const float target = on() ? 1.0f : 0.0f;
        g_ = g_ < target ? std::min(target, g_ + step_) : std::max(target, g_ - step_);
        int16_t m[4];
        a_.adc_interleaved(in, 1, m);
        const int rd = (pos_ - din_ + kRing) % kRing;
        for (int k = 0; k < 4; k++) {
            in_ring_[k][pos_] = in[k];
            const int16_t p = ensoniq::adc_plain(in_ring_[k][rd]);
            if (g_ >= 1.0f) codes[k] = m[k];
            else if (g_ <= 0.0f) codes[k] = p;
            else codes[k] = int16_t(std::clamp(std::lrint(g_ * float(m[k]) + (1.0f - g_) * float(p)), -32768L, 32767L));
        }
    }
    void dac(const int16_t* codes, float* out) override {
        float m[4];
        a_.dac_interleaved(codes, 1, m);
        const int rd = (pos_ - dout_ + kRing) % kRing;
        for (int k = 0; k < 4; k++) {
            out_ring_[k][pos_] = codes[k];
            const float p = ensoniq::dac_plain(out_ring_[k][rd]);
            out[k] = g_ >= 1.0f ? m[k] : g_ <= 0.0f ? p : g_ * m[k] + (1.0f - g_) * p;
        }
        pos_ = (pos_ + 1) % kRing;
    }
    double latency() const override { return a_.latency_in() + a_.latency_out(); }

private:
    static constexpr int kRing = 128;   // more than either delay (about 31 and 34 machine samples)
    Analog::Level level_;
    Analog a_;
    std::atomic<bool> on_{false};
    float g_ = 0.0f, step_ = 0.0f;      // the model's share, 0 (off) to 1 (on), and its step per frame
    int din_ = 0, dout_ = 0, pos_ = 0;
    float in_ring_[4][kRing] = {};
    int16_t out_ring_[4][kRing] = {};
};

}  // namespace dp4
