// Converter imperfections for the DMX 15-80's sampler/ADC3 and DAC3 (2026-11-30), seeded per unit.
// Sources and results: notes/2026-11-30-2300-converter-flaws-prototype.md (parts and datasheets,
// the ladder tolerance argued from the 0.035 % distortion spec).
//
// One set per unit (one ADC and one gain ladder serve both channels through the DG301 mux; one PCM53
// serves both through the dual DG303 track/hold):
//   - gain-ranging ladder (sampler DMX 15.3: R33 2K0, R32 1K0, R31 500, R30 500 into IC6, gains
//     x1/2/4/8 picked by HI-201s): each resistor drawn within +-tol, range gain = ladder total / the
//     part below the tap. The decode (DAC3's shifters) stays exact powers of 2, so a mismatch is a
//     level step where the signal changes range. HI-201 on-resistance is not modelled.
//   - AD562 inside ADC3 (12-bit, SAR with 2x 2503): per-bit weight errors, scaled so the worst DNL
//     is adc_dnl LSB (datasheet: +-1/2 LSB max, all grades). The SAR keeps a bit when the input
//     (plus 1/2 LSB, so it rounds like the ideal model) is at or above the trial level.
//   - PCM53 (DAC3, 16-bit, LSB grounded, so fed the 15-bit word << 1): per-bit weight errors,
//     scaled so the major-carry (bipolar-zero) DNL is dac_dnl_fsr of full scale (datasheet:
//     0.001 % typ, 0.005 % max of FSR). Gain and offset are trimmed out (the bipolar-zero pot).
// Seed 0 = ideal (every function returns the ideal model's value).
#pragma once
#include <cmath>
#include <cstdint>

namespace dmx {

struct ConvFlaws {
    double gain[4] = {1, 2, 4, 8};    // analog gain of range r (ideal 2^r)
    double adc_w[12] = {};            // AD562 bit weights, in ideal LSB (ideal 2^i)
    double dac_w[16] = {};            // PCM53 bit weights, in LSB16 (ideal 2^i)
    double dac_mid = 32768;           // PCM53 output at the ideal mid-scale code after offset trim

    // tol: ladder resistor tolerance (0.01 = 1 %); adc_dnl: worst AD562 DNL, LSB; dac_dnl_fsr: PCM53
    // major-carry DNL as a fraction of full scale (5e-5 = 0.005 %)
    void make(uint32_t seed, double tol = 0.01, double adc_dnl = 0.5, double dac_dnl_fsr = 5e-5) {
        for (int i = 0; i < 12; i++) adc_w[i] = double(1 << i);
        for (int i = 0; i < 16; i++) dac_w[i] = double(1 << i);
        gain[0] = 1; gain[1] = 2; gain[2] = 4; gain[3] = 8; dac_mid = 32768;
        if (!seed) return;
        uint32_t x = seed * 2654435761u + 0x9E3779B9u;
        auto uni = [&x] { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return (x >> 8) * (1.0 / 16777216.0); };
        auto gauss = [&] { double u = uni() + 1e-12, v = uni(); return std::sqrt(-2 * std::log(u)) * std::cos(2 * M_PI * v); };
        // ladder: uniform within +-tol (a 1 % part is usually well inside, so this is the pessimistic case)
        double r30 = 500 * (1 + tol * (2 * uni() - 1)), r31 = 500 * (1 + tol * (2 * uni() - 1));
        double r32 = 1000 * (1 + tol * (2 * uni() - 1)), r33 = 2000 * (1 + tol * (2 * uni() - 1));
        double tot = r30 + r31 + r32 + r33;
        gain[3] = tot / r30; gain[2] = tot / (r30 + r31); gain[1] = tot / (r30 + r31 + r32); gain[0] = 1;
        // bit-weight errors: random, larger for the larger (laser-trimmed) bits, then scaled to the spec
        auto bits = [&](double* w, int n, double target_lsb) {
            double e[16];
            for (int i = 0; i < n; i++) e[i] = gauss() * std::sqrt(double(1 << i));
            // DNL at each carry into bit k: weight_k - (sum of lower weights) - 1, in LSB
            double worst = 0;
            for (int k = 1; k < n; k++) {
                double d = e[k];
                for (int i = 0; i < k; i++) d -= e[i];
                worst = std::fmax(worst, std::fabs(d));
            }
            double s = worst > 0 ? target_lsb / worst : 0;
            for (int i = 0; i < n; i++) w[i] = double(1 << i) + s * e[i];
        };
        bits(adc_w, 12, adc_dnl);
        bits(dac_w, 16, dac_dnl_fsr * 65536);
        // offset trim: the bipolar-zero pot nulls the output at the mid-scale code
        dac_mid = dac_w[15];
    }

    // The unit presets offered to users: 0 = ideal; 1 = typical (a 0.15 % ladder, AD562 1/4 LSB, PCM53
    // at its typical 0.001 %: inside the 0.035 % spec); 2 = worn (1 % ladder, AD562 1/2 LSB, PCM53 at
    // its 0.005 % maximum: out of spec on loud echoes, gritty quiet trails). Fixed seeds, so a
    // setting always sounds the same.
    void preset(int level) {
        if (level == 1) make(1, 0.0015, 0.25, 1e-5);
        else if (level == 2) make(1, 0.01, 0.5, 5e-5);
        else make(0);
    }

    // sampler + ADC3: as AudioCore::adc (range from the window comparators, which see the input,
    // not the ladder), then the flawed gain and a SAR over the flawed AD562
    uint16_t adc(double v) const {
        const double vt = 15.0 * 100.0 / 3100.0;
        int r = (v > 8 * vt || v < -8 * vt) ? 0 : (v > 4 * vt || v < -4 * vt) ? 1 : (v > 2 * vt || v < -2 * vt) ? 2 : 3;
        double ain = v * gain[r];
        if (ain > 9.999) ain = 9.999;
        if (ain < -10.0) ain = -10.0;
        const double t = ain / (20.0 / 4096.0) + 2048.0 + 0.5;   // in LSB above -10 V, rounding
        double level = 0; int c = 0;
        for (int i = 11; i >= 0; i--)
            if (t >= level + adc_w[i]) { level += adc_w[i]; c |= 1 << i; }
        return (uint16_t)(r << 12 | c);
    }

    // DAC3: the 15-bit word (m - 2048) * 2^(3-R) + 16384 into the PCM53's top 15 bits; returns the
    // output in AudioCore units (10 V / 16384), as word2units would
    double dac_units(uint16_t w) const {
        int r = (w >> 12) & 3, m = (int)(w & 0xFFF) - 2048;
        int code15 = m * (1 << (3 - r)) + 16384;
        if (code15 < 0) code15 = 0;
        if (code15 > 32767) code15 = 32767;
        unsigned code16 = (unsigned)code15 << 1;
        double out = 0;
        for (int i = 1; i < 16; i++) if (code16 >> i & 1) out += dac_w[i];
        return (out - dac_mid) / 2.0;   // LSB16 -> 15-bit units
    }
};

}  // namespace dmx
