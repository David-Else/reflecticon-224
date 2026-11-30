// The SST-282 at the level of one 16 kHz frame, sample by sample at the 96 kHz analog rate.
// A real-time C++ port of sst282/machine.py, by way of its streaming JavaScript port
// (web/page/sst282.js); tools/cpp_compare.py checks it against the Python model sample by sample.
//
// Per frame (62.5 us = 6 analog samples):
//   1. 24 taps are read from the 4096-word memory at delay 16*DA + AB and held:
//      R1..R15 (summed into the reverb return), ECHO, A1..A8.
//   2. Each analog sample: mix the pre-emphasised direct signal with the reverb or echo
//      feedback, then LPF-1, x-2, LF/HF EQ, input coupling.
//   3. The first analog sample of the frame is quantized and written at WC.
// Outputs: odd audition taps -> LPF-2 -> left, even -> LPF-3 -> right, plus direct.
//
// PROM data comes from the caller (Proms: U35 delays, U19 modulation gating); nothing here holds it.
// Header-only, no allocation after construction, no JUCE.
#pragma once
#include "sst282_consts.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sst282 {

// Second-order sections, transposed direct form II (as scipy.signal.sosfilt).
template <int N>
struct Sos {
    double s[N][6] = {};
    double z[N][2] = {};
    void set(const double (&c)[N][6]) {
        for (int i = 0; i < N; i++)
            for (int j = 0; j < 6; j++) s[i][j] = c[i][j];
    }
    void reset() {
        for (auto& r : z) r[0] = r[1] = 0;
    }
    double step(double x) {
        for (int i = 0; i < N; i++) {
            const double b0 = s[i][0], b1 = s[i][1], b2 = s[i][2], a1 = s[i][4], a2 = s[i][5];
            const double y = b0 * x + z[i][0];
            z[i][0] = b1 * x - a1 * y + z[i][1];
            z[i][1] = b2 * x - a2 * y;
            x = y;
        }
        return x;
    }
};

// First-order analog (b0 s + b1)/(a0 s + a1) -> one section, bilinear prewarped at fw.
inline void bilinear1(const double b[2], const double a[2], double fs, double fw, double (&out)[1][6]) {
    const double k = 2 * M_PI * fw / std::tan(M_PI * fw / fs);
    const double n0 = b[0] * k + b[1], n1 = b[1] - b[0] * k, d0 = a[0] * k + a[1], d1 = a[1] - a[0] * k;
    out[0][0] = n0 / d0, out[0][1] = n1 / d0, out[0][2] = 0, out[0][3] = 1, out[0][4] = d1 / d0, out[0][5] = 0;
}
// RV2 LF cut (amount 0 = flat, 1 = -9.8 dB shelf) and RV3 HF cut (1 = corner 2.64 kHz), as
// sst282/analog.py lf_eq / hf_eq.
inline void lf_eq(double fs, double amount, double (&out)[1][6]) {
    const double rv = std::max(amount, 1e-6) * 50e3, r8 = 24e3, c6 = 0.047e-6;
    const double b[2] = {r8 * rv * c6, r8}, a[2] = {rv * r8 * c6, r8 + rv};
    bilinear1(b, a, fs, 300, out);
}
inline void hf_eq(double fs, double amount, double (&out)[1][6]) {
    const double rv = amount * 50e3, r9 = 100, r10 = 100, c7 = 1200e-12;
    const double b[2] = {r10 * c7, 1}, a[2] = {(rv + r9 + r10) * c7, 1};
    bilinear1(b, a, fs, 5000, out);
}

// RV9 wiper at fraction x, loaded to virtual ground by r_load (R25, or R26 + 47k): machine.loaded_wiper.
inline double loaded_wiper(double x, double r_pot, double r_load) {
    return x * r_load / (r_load + x * (1 - x) * r_pot);
}

// ADA-1 floating-point law: sign, 2-bit chord, 8-bit mantissa (sst282/converter.py).
struct Converter {
    double ped[4] = {}, step[4] = {}, full_scale = 0;
    void set(double r_sag) {
        for (int k = 0; k < 4; k++) {
            const double rp = CONV_R_PED[k], rm = CONV_R_MANT[k];
            const double inv_rp = rp > 0 ? 1 / rp : 0.0;   // chord 0: no pedestal
            const double rpar = 1 / (inv_rp + 1 / rm);
            const double vref = CONV_VREF * rpar / (rpar + r_sag);
            ped[k] = CONV_RO * vref * (255.0 / 256.0) * inv_rp;
            step[k] = CONV_RO * vref / 256 / rm;
        }
        full_scale = ped[3] + 255 * step[3];
    }
    // The decoded voltage; chord and mantissa through the pointers.
    double quantize(double x, int* chord, int* mant) const {
        const double mag = std::fabs(x);
        int k = 3;
        while (k > 0 && mag < ped[k]) k--;
        const int m = int(std::min(255.0, std::max(0.0, std::floor((mag - ped[k]) / step[k]))));
        const double v = ped[k] + m * step[k];
        *chord = k, *mant = m;
        return x < 0 ? -v : v;
    }
};

struct Proms {
    std::vector<uint8_t> u35;   // MOM-1 U35, 74S471, 256 bytes: tap delays in ms
    std::vector<uint8_t> u19;   // ADS-1 U19, 74S288, 32 bytes: modulation step gating
    bool complete() const { return u35.size() == 256 && u19.size() == 32; }
};

struct Controls {
    double input_sensitivity = 1;     // RV1
    double direct = 1;                // RV4
    double delays[4] = {1, 1, 1, 1};  // RV5..RV8: tap pairs 1&2, 3&4, 5&6, 7&8
    double feedback = 0.5;            // RV9 wiper position (loaded by R25 / R26)
    bool reverb = true;               // S2: reverb or echo feedback
    bool mixed = true;                // S1: MIXED (taps in the output) or DRY
    double lf_cut = 0, hf_cut = 0;    // RV2, RV3: 0 = flat
    int program = 0;                  // 0..15
    int decay = 1;                    // the reverb decay button: U35 reverb set R0
    int echo_ms = 100;                // 1..255
    bool modulation = true;           // MOM-1 jumper 1
    double input_volts = 1;           // volts at the XLR input for a full-scale sample
    double output_volts = 4;          // volts at the XLR output for a full-scale sample
    double ref_sag_ohms = 0;          // converter reference series resistance (0 = ideal)
};

class Machine {
public:
    explicit Machine(const Proms& p) : u35_(p.u35), u19_(p.u19) {
        hp_in_.set(SOS_HP_3_4);
        sk_.set(SOS_SALLEN_KEY);
        lpf_loop_.set(SOS_LPF);
        hp_loop_.set(SOS_HP_3_4);
        rev_ret_.set(SOS_REVERB_RETURN);
        lpf_l_.set(SOS_LPF);
        lpf_r_.set(SOS_LPF);
        set(Controls{});
    }

    // Any thread that owns the machine; no allocation.
    void set(const Controls& c) {
        c_ = c;
        c_.program = std::clamp(c_.program, 0, 15);
        double s[1][6];
        lf_eq(FS_ANALOG, c_.lf_cut, s);
        lf_eq_.set(s);
        hf_eq(FS_ANALOG, c_.hf_cut, s);
        hf_eq_.set(s);
        conv_.set(c_.ref_sag_ohms);
        g_rev_ = G_REVERB_FB * loaded_wiper(c_.feedback, R_RV9, R_LOAD_REVERB);
        g_echo_ = G_ECHO_FB * loaded_wiper(c_.feedback, R_RV9, R_LOAD_ECHO);
    }
    const Controls& controls() const { return c_; }

    // Empties the memory (as at power-up; the filters keep their state).
    void clear_memory() { mem_.fill(0.0); }

    // One analog sample in (volts at the XLR input / input_volts) -> left, right (/ output_volts).
    void step(double x, double& out_l, double& out_r) {
        if (sub_ == 0) start_frame();
        const double vin = hp_in_.step(x * c_.input_volts);
        const double direct = G_INPUT * c_.input_sensitivity * vin;
        const double to_mix = G_SK_TO_MIX * sk_.step(direct);

        double fb;
        if (c_.reverb) {
            double sum = 0;
            for (int i = 0; i < 15; i++) sum += taps_[i];
            fb = g_rev_ * rev_ret_.step(G_REVERB_SUM * sum);
        } else {
            fb = g_echo_ * taps_[15];
        }
        double v = clip(-(to_mix + fb));
        v = lpf_loop_.step(v);
        v = clip(G_LPF_OUT * v);
        v = hp_loop_.step(hf_eq_.step(lf_eq_.step(v)));
        if (sub_ == 0) {
            int k, mant;
            mem_[size_t(frame_ & 4095)] = conv_.quantize(v, &k, &mant);
            // peak LEDs (-30/-15/-6/0) light from the chord bits: level = chord, 4 = near the top of chord 3
            const int level = k + (k == 3 && mant >= 248 ? 1 : 0);
            if (level > peak_) peak_ = level;
        }

        // outputs: odd audition taps left, even right, each scaled by its pair's pot
        const double* t = taps_.data();
        const double* lv = c_.delays;
        const double sum_l = t[16] * lv[0] + t[18] * lv[1] + t[20] * lv[2] + t[22] * lv[3];
        const double sum_r = t[17] * lv[0] + t[19] * lv[1] + t[21] * lv[2] + t[23] * lv[3];
        const double wet_l = lpf_l_.step(G_AUDITION_SUM * sum_l);
        const double wet_r = lpf_r_.step(G_AUDITION_SUM * sum_r);
        const double dir = G_DIRECT_OUT * c_.direct * direct;
        const double yl = clip(dir + (c_.mixed ? G_AUDITION_OUT * wet_l : 0.0));
        const double yr = clip(dir + (c_.mixed ? G_AUDITION_OUT * wet_r : 0.0));

        if (++sub_ == OS) {
            sub_ = 0;
            frame_++;
        }
        out_l = yl / c_.output_volts;
        out_r = yr / c_.output_volts;
    }

    // The highest peak-LED level (0..4) reached since the last call; the caller resets it.
    int take_peak() {
        const int p = peak_;
        peak_ = -1;
        return p;
    }

private:
    static double clip(double v) { return std::min(RAIL, std::max(-RAIL, v)); }

    // Modulation (sst282/modulation.py): 8 triangle counters in the LS189 RAM, stepped in frames
    // where WC[4:0] == 31 if U19 allows; pair 0 is used one frame late.
    void modulate(int64_t n, int (&m)[8]) {
        const int wc = int((-1 - n) & 0xfff);
        const int pair0 = mod_val_[0];
        if ((wc & 0x1f) == 0x1f) {
            const int bits = u19_[size_t((wc >> 5) & 0x1f)];
            for (int k = 0; k < 8; k++) {
                if (mod_up_[k] && mod_val_[k] == 127) mod_up_[k] = false;
                else if (!mod_up_[k] && mod_val_[k] == 0) mod_up_[k] = true;
                if ((bits >> k) & 1) mod_val_[k] += mod_up_[k] ? 1 : -1;
            }
        }
        for (int k = 0; k < 8; k++) m[k] = mod_val_[k];
        m[0] = pair0;
    }

    void start_frame() {
        const int64_t n = frame_;
        int m[8];
        modulate(n, m);
        const int r0 = c_.decay ? 1 : 0;
        int d[24];
        for (int i = 0; i < 15; i++) {
            const int off = c_.modulation ? ((i & 1) ? 127 - m[i >> 1] : m[i >> 1]) : 0;
            d[i] = (16 * u35_[size_t(r0 * 16 + i)] + off) & 0xfff;
        }
        d[15] = 16 * std::clamp(c_.echo_ms, 1, 255);
        for (int j = 0; j < 8; j++) d[16 + j] = (16 * u35_[size_t(0x80 + c_.program * 8 + j)]) & 0xfff;
        for (int t = 0; t < 24; t++) {
            const int64_t idx = n - d[t];
            taps_[size_t(t)] = idx >= 0 ? mem_[size_t(idx & 4095)] : 0.0;
        }
    }

    std::vector<uint8_t> u35_, u19_;
    Controls c_;
    Converter conv_;
    double g_rev_ = 0, g_echo_ = 0;
    Sos<1> hp_in_, sk_, hp_loop_, rev_ret_, lf_eq_, hf_eq_;
    Sos<4> lpf_loop_, lpf_l_, lpf_r_;
    std::array<double, 4096> mem_{};
    std::array<double, 24> taps_{};
    int64_t frame_ = 0;
    int sub_ = 0;
    int mod_val_[8] = {};
    bool mod_up_[8] = {true, true, true, true, true, true, true, true};
    int peak_ = -1;
};

}  // namespace sst282
