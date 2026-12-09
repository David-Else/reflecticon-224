// Eventide H949 Harmonizer: the whole unit, streamed at kOs x fs one sub-sample at a time, so that the
// feedback loop closes sample by sample.
//
// A C++ port of the H949 research project's eventide-h949/emu/panel.py (front panel, HA931 control logic,
// HD921 output mix) and eventide-h949/emu/unit.py (the analog path and its calibration), statement for
// statement. core/SOURCE.md says which values are read off the service manual and which are assumed.
//
//   input (volts at LEVEL OUT) -> HA931 summer, Cauer low-pass, dbx compressor, bias stage -> S/H + ADC
//   -> HD921 CPU (hd921.hpp) with the HA931 read clock, FLANGE / RANDOM comparators and PRN
//   -> HD921 output mix -> HA931 output low-pass, dbx expander -> MAIN / DELAY ONLY outputs (volts, + phase)
//   -> HP941 MAIN FB / DLY FB pots -> feedback EQ -> back into the input summer.
#pragma once
#include "analog.hpp"
#include "hd921.hpp"
#include <algorithm>
#include <cmath>

namespace h949 {

constexpr int kOs = 4;                      // analog sub-samples per CPU sample
constexpr double kFsys = 2 * kFs;           // 82031.25 Hz: PC2 / 10 / 2 (CONFIRMED)
constexpr int kShftDiv = 50;                // SHFT = FSYS / 100 = one tick per 50 samples (CONFIRMED, T11)
constexpr double kVfs = 5.07;               // ADC full scale, volts at the S/H (derived from sheet 1)
constexpr double kVrail = 13.5;             // op-amp swing on +/-15 V: HYPOTHESIS (TL08x typical)

enum Function { NORM, EXTEND, UPC_SHARP, UPC_FLAT, DELAY, RANDOM, FLANGE, REVERSE, NumFunctions };

// The PWM that chops the SSB oscillator's resistors (HA931 sheets 4-5, drawn values; panel.pwm_duty): TRANG =
// FSYS / 2, 0 / 12 V (10k pull-up) through 100k into 220 pF, IC22 AC gain 2.5 about the triangle's mean, against
// the control voltage cv. The fraction of the time the switches are on.
inline double pwm_duty(double cv) {
    const double T = 2.0 / kFsys, H = T / 2, th = 110e3 * 220e-12, tl = 100e3 * 220e-12;
    const double ah = std::exp(-H / th), al = std::exp(-H / tl);
    const double vb = (12 - 12 * ah) / (1 - ah * al), va = vb * al;   // the triangle's steady-state extremes
    const double mean = (12 * H - (12 - va) * th * (1 - ah) + vb * tl * (1 - al)) / T;
    const double c = mean + (cv - mean) / 2.5;
    if (c <= va) return 0.0;
    if (c >= vb) return 1.0;
    const double t_up = th * std::log((12 - va) / (12 - c)), t_down = tl * std::log(vb / c);
    return (t_up + H - t_down) / T;
}
enum ControlMode { MANUAL, KEYBOARD, CV_MAN };
inline bool is_ssb(int f) { return f == UPC_SHARP || f == UPC_FLAT || f == RANDOM || f == FLANGE; }

// The front panel (and the rear-panel CV), as the engine takes it.
struct Settings {
    int function = NORM;
    int algorithm = 2;        // ALGORITHM SELECT 1 or 2
    double manual = 3.0 / 7;  // MANUAL knob 0..1 (3/7: ratio 1.000 in NORM)
    double cv = 0;            // CV IN (rear panel), volts, added in CV+MAN
    int control = MANUAL;
    int main_ms = 0;          // MAIN OUTPUT (MSEC) switches pressed, bit k = 6.25 * 2^k ms
    int dly_ms = 0;           // DELAY ONLY OUTPUT (MSEC) switches pressed
    bool repeat = false;
    double main_fb = 0, dly_fb = 0;        // FEEDBACK LEVEL MAIN / DLY ONLY, 0..1 (10k linear)
    double eq_low = 0.5, eq_high = 0.5;    // FEEDBACK EQ LOW / HIGH rotation 0 (CCW, cut) .. 1 (CW, boost)
};

// The alignment-section calibration (T1-T2) and its stated hypotheses (unit.py CAL and calibrate()).
struct Calibration {
    double limit_db = -1.0;      // LIMIT lights 1 dB below ADC full scale (owner's manual: "within 1dB")
    double top_green_db = -6.0;  // HYPOTHESIS: the top green LED is 6 dB below clipping
    double out_peak = 5.0;       // HYPOTHESIS: the 20 V p-p of the alignment is across the balanced output
    double fb_loop = 0.9;        // HYPOTHESIS: "output decays gradually" read as loop gain 0.9 at 1 kHz
    double tau = 0.010;          // dbx RMS time: C15 / R33 not printed; PLACEHOLDER
    // results
    double ref_c = 1, ref_e = 1, r_fb = 0, b = 1;
};
inline void calibrate(Calibration& c) {
    using namespace an;
    const double x_c = kVrail * std::pow(10.0, -3.0 / 20);   // 3 dB below clipping at the compressor input
    const double y_c = kVfs * std::pow(10.0, c.limit_db / 20);
    c.ref_c = dbx_ref_for(true, x_c, y_c);
    const double adc = kVfs * std::pow(10.0, c.top_green_db / 20);
    const double h_out = cabs(chain_response(output_lpf_sections(), 1000.0));
    const double v_e = adc * 255 / 256 * 1.8 * h_out;
    c.ref_e = dbx_ref_for(false, v_e, c.out_peak);
    const auto sig = dbx_signal(true);
    const double h_c = cabs(freqz_s(sig.first, sig.second, 1000.0));
    const double g = std::pow(adc / std::sqrt(2.0) / c.ref_c, -1.0129);
    const double x_in = adc / (h_c * g);
    c.b = c.out_peak / x_in;   // compressor input -> MAIN OUT at 1 kHz
    const auto eq = eq_network(0.0, 0.0);
    const double h_eq = cabs(freqz_s(eq.first, eq.second, 1000.0));
    const double h_in = cabs(chain_response(input_lpf_sections(), 1000.0));
    const double k = std::fabs(fb_pot_gain(1.0)) * h_eq * h_in * c.b;
    c.r_fb = std::min(50e3, std::max(0.0, 51e3 * k / c.fb_loop - 4.7e3));
}

// Comparator reference voltages (upper, lower) from the HA931 sheet 4 divider (REV D: 22k shunt).
inline void thresholds(bool random, double& vh, double& vl) {
    const double r_mid = random ? 68e3 : 68e3 * 22e3 / (68e3 + 22e3);
    const double i = 12.0 / (22e3 + r_mid + 10e3);
    vh = 12.0 - i * 22e3;
    vl = i * 10e3;
}

// First-order high-pass (a coupling capacitor into a resistor), bilinear.
struct Hpf {
    double b = 1, a1 = 0, x1 = 0, y1 = 0;
    void design(double rc, double fs) {
        const double k = 2 * fs * rc;
        b = k / (1 + k);
        a1 = (1 - k) / (1 + k);
        x1 = y1 = 0;
    }
    double operator()(double x) {
        const double y = b * (x - x1) - a1 * y1;
        x1 = x, y1 = y;
        return y;
    }
};

// Everything set_params() computes away from the audio thread: the settings and the EQ's coefficients.
struct Prepared {
    Settings s;
    an::Chain eq;
};
inline Prepared prepare_settings(const Settings& s) {
    Prepared p;
    p.s = s;
    const auto e = an::eq_network(s.eq_low, s.eq_high);
    p.eq.design(an::to_sections(e.first, e.second), kFs * kOs);
    return p;
}

class Unit {
public:
    // Allocates (the CPU's RAM, the filter designs): not on the audio thread.
    void reset(const std::array<Step, kSteps>& steps, const Prepared& p, const Calibration& cal) {
        cal_ = cal;
        cpu_.reset(steps);
        const double fs = kFs * kOs;
        hx_.design(1e-6 * 10e3, fs);    // X path: 1 uF into the 10k input resistor
        hy_.design(1e-6 * 28e3, fs);    // Y path: 1 uF into 10k + 18k
        hd_.design(1e-6 * 10e3, fs);    // DDAC amp: AC coupled into 10k, 18k feedback
        hf_flange_.design(21e-6 * 3.9e3, fs);
        hf_delay_.design(21e-6 * 2.2e3, fs);
        {   // the FLANGE phase-shift stage H(s) = (sRC - a) / (1 + sRC), a = 10k / 18k, RC = 47k * 0.01 uF
            const double rc = 47e3 * 0.01e-6, a = 10.0 / 18.0, wp = 1.0 / rc;
            const double k = wp / std::tan(wp / (2 * fs)), d = 1 + k * rc;
            ps_b0_ = (k * rc - a) / d, ps_b1_ = (-k * rc - a) / d, ps_a1_ = (1 - k * rc) / d;
            ps_x1_ = ps_y1_ = 0;
        }
        in_lpf_.design(an::input_lpf_sections(), fs);
        out_lpf_m_.design(an::output_lpf_sections(), fs);
        out_lpf_d_.design(an::output_lpf_sections(), fs);
        bias_hpf_.design(1e-6 * 10e3, fs);
        compressor_.design(true, fs, cal.tau, cal.ref_c);
        exp_main_.design(false, fs, cal.tau, cal.ref_e);
        exp_dly_.design(false, fs, cal.tau, cal.ref_e);
        fb_gain_ = 51e3 / (4.7e3 + cal.r_fb);
        eq_ = p.eq;
        eq_.clear();
        eq_out_ = 0;
        for (int k = 0; k < 17; k++) prn_[k] = (0x1FFFF >> k) & 1;
        zcount_ = 0;
        ptr_v_ = 0;
        ptr_a_ = std::exp(-1.0 / (kFs * 10e3 * 0.01e-6));
        n_ = 0;
        dir_ = 1;
        source_ = -1;
        box_main_ = {{0, 0}, 0, 1};
        box_fx_ = {{1024, 0}, 1024.0, 255 / 256.0 / 1024.0};
        box_dl_ = box_fx_;
        j_ = 0;
        peak_adc_ = 0;
        apply(p);
    }

    // New settings (audio thread; no allocation): the panel's control lines, the read clock, the EQ.
    void apply(const Prepared& p) {
        const Settings& s = p.s;
        s_ = s;
        eq_.take_coefficients(p.eq);
        fb_m_ = an::fb_pot_gain(s.main_fb);
        fb_d_ = an::fb_pot_gain(s.dly_fb);
        set_function();
    }
    const Settings& settings() const { return s_; }

    // One analog sub-sample: x = volts at LEVEL OUT; returns MAIN and DELAY ONLY (volts, + phase).
    void process(double x, double& main, double& dly) {
        // input path (HA931 sheet 1)
        double v = clip(-5.1 * x - fb_gain_ * eq_out_);   // IC1 summer
        v = clip(in_lpf_(v));                              // Cauer, compressor input
        v = clip(compressor_(v));
        v = -bias_hpf_(v);
        if (j_ == 0) {   // the S/H at the start of the period, then the CPU's 80 steps
            peak_adc_ = std::max(peak_adc_, std::fabs(v) / kVfs);
            cpu_.sample(v / kVfs, ev_main_, ev_fx_, ev_dl_);
            after_sample();
            box_main_.means(ev_main_, oa_);
            box_fx_.means(ev_fx_, fd_);
            box_dl_.means(ev_dl_, dl_);
        }
        // output path (HD921 sheets 6-7, HA931 sheet 2)
        double m = mix_main(oa_[j_][0], oa_[j_][1], fd_[j_][0]);
        double d = -1.8 * hd_(dl_[j_][0]);
        m = clip(exp_main_(clip(out_lpf_m_(m * kVfs))));
        d = clip(exp_dly_(clip(out_lpf_d_(d * kVfs))));
        eq_out_ = clip(eq_(clip(fb_m_ * m + fb_d_ * d)));
        main = m, dly = d;
        j_ = (j_ + 1) % kOs;
    }

    // What the front panel shows.
    double ratio() const { return cpu_.ratio(); }   // the read clock as a ratio; the PITCH RATIO readout
    double take_peak_adc() {                        // the largest |ADC input| / full scale since the last call
        const double p = peak_adc_;
        peak_adc_ = 0;
        return p;
    }
    const Cpu& cpu() const { return cpu_; }
    const Calibration& calibration() const { return cal_; }
    // Loop gain of the feedback path at 1 kHz through the main or delay-only output (the calibration's
    // steady state): for the tail.
    double loop_gain(bool via_main) const {
        const double pot = std::fabs(via_main ? fb_m_ : fb_d_);
        return pot * eq_gain_1k_ * h_in_1k_ * cal_.b * fb_gain_;
    }
    void set_loop_constants(double eq_gain_1k, double h_in_1k) { eq_gain_1k_ = eq_gain_1k, h_in_1k_ = h_in_1k; }

    // The control law (panel.H949Unit): MANUAL (+ CV IN) to volts, the VCO's ratio, the SSB clock's frequency.
    static double control_volts(const Settings& s) {
        double v = 10.0 * std::min(1.0, std::max(0.0, s.manual));
        if (s.control == CV_MAN) v += s.cv;
        return v;
    }
    static double vco_ratio(const Settings& s) {
        if (s.control == KEYBOARD) return 1.0;   // no keyboard: the read clock is FSYS (see SOURCE.md)
        const double v = 1.0 + 0.9 * std::min(10.0, std::max(0.0, control_volts(s)));   // pot scaled to +1..+10 V
        return 0.25 * (1.0 + 7.0 * (v - 1.0) / 9.0);   // 10.25 kHz at +1 V .. 82 kHz at +10 V, linear
    }
    // T11's "approx." end points, linear in the PWM duty (a switch-level simulation of the drawn oscillator
    // agrees within 2 %). The duty takes the VCO's +1..+10 V: 0 for the bottom tenth of MANUAL, 1 for the top 5 %.
    static double f_q(const Settings& s) {
        const bool upc = s.function == UPC_SHARP || s.function == UPC_FLAT;
        const double lo = 20.0, hi = upc ? 6000.0 : 600.0;
        const double cv = 1.0 + 0.9 * std::min(10.0, std::max(0.0, control_volts(s)));   // the VCO's +1..+10 V
        return lo + (hi - lo) * pwm_duty(cv);
    }
    // Whether the read clock moves on its own in this function (RANDOM and FLANGE sweep it).
    static bool ratio_moves(int function) { return function == RANDOM || function == FLANGE; }
    // The read clock's ratio in a function that holds it steady (all but RANDOM and FLANGE), as update_ratio
    // sets it: what the PITCH RATIO display shows before any audio has run.
    static double steady_ratio(const Settings& s) {
        if (s.control == KEYBOARD) return 1.0;   // no keyboard signal: FSYS in every function (see update_ratio)
        if (!is_ssb(s.function)) return vco_ratio(s);
        return 1.0 + (s.function == UPC_FLAT ? -f_q(s) : f_q(s)) / kFsys;
    }

    // The MAIN / DELAY ONLY switch words the CPU sees (main_bits in panel.py).
    static int main_bits(int function, int pressed) {
        int b = pressed & 0x3F;
        if (function == DELAY) return b;
        b &= 0x38;   // the 6.25 / 12.5 / 25 commons are switched by DLY (HP941)
        if (function == EXTEND || function == REVERSE) {   // owner's manual p 6: 100 needs 200, 50 needs 100
            if (!(b & 0x20)) b &= ~0x10;
            if (!(b & 0x10)) b &= ~0x08;
        }
        return b;
    }

private:
    static double clip(double v) { return v > kVrail ? kVrail : v < -kVrail ? -kVrail : v; }

    // A piecewise-constant signal given as change points, integrated over each sub-sample period
    // (panel.BoxReader): offset / scale map RAM codes to S/H fractions.
    struct Box {
        double cur[2];
        double offset, scale;
        void means(const Events& e, double out[kOs][2]) {
            constexpr double sub = double(kSteps) / kOs;
            int k = 0;
            for (int j = 0; j < kOs; j++) {
                const double t0 = j * sub, t1 = (j + 1) * sub;
                double tt = t0, acc0 = 0, acc1 = 0;
                while (k < e.n && e.t[k] < t1) {
                    const double dt = e.t[k] - tt;
                    if (dt > 0) {
                        acc0 += cur[0] * dt, acc1 += cur[1] * dt;
                        tt = e.t[k];
                    }
                    cur[0] = e.v[k][0], cur[1] = e.v[k][1];
                    k++;
                }
                acc0 += cur[0] * (t1 - tt), acc1 += cur[1] * (t1 - tt);
                out[j][0] = (acc0 / (t1 - t0) - offset) * scale;
                out[j][1] = (acc1 / (t1 - t0) - offset) * scale;
            }
            for (; k < e.n; k++) cur[0] = e.v[k][0], cur[1] = e.v[k][1];   // at the period's end: the next one's start
        }
    };

    // ---- front panel and HA931 sheet 4/5 logic (panel.H949Unit) ----
    void set_function() {
        const int f = s_.function;
        cpu_.alg1 = s_.algorithm == 1 ? 0 : 1;   // the ALG1 net: 0 = ALGORITHM 1
        cpu_.rvf_n = (f == RANDOM || f == FLANGE) ? 0 : 1;
        cpu_.extd = (f == EXTEND || f == REVERSE) ? 1 : 0;
        cpu_.rev_n = f == REVERSE ? 0 : 1;
        cpu_.repeat = s_.repeat ? 1 : 0;
        cpu_.pop_enable = f == DELAY ? 0 : 1;
        cpu_.sw_a = s_.dly_ms & 0x3F;
        cpu_.sw_b = main_bits(f, s_.main_ms);
        const int src = is_ssb(f) ? 1 : 0;
        if (source_ >= 0 && src != source_) cpu_.clear_fifo();   // RSTFIFO on a SELVCO change
        source_ = src;
        if (f == UPC_SHARP) dir_ = 1;
        else if (f == UPC_FLAT) dir_ = 0;
        thresholds(f == RANDOM, vh_, vl_);
        update_ratio();
    }
    double vco_ratio() const { return vco_ratio(s_); }
    double f_q() const { return f_q(s_); }
    // KEYBOARD with no keyboard signal: IC31 picks FSYS after the VCO / SSB choice (HA931 sheet 3), so the ratio
    // is 1 and FLANGE, RANDOM and uPC freeze too (T7, owner's manual p 4).
    void update_ratio() {
        if (s_.control == KEYBOARD) cpu_.set_ratio(1.0);
        else if (source_ == 0) cpu_.set_ratio(vco_ratio());
        else {
            const double fq = f_q();
            cpu_.set_ratio(1.0 + (dir_ ? fq : -fq) / kFsys);
        }
    }
    void shift_prn() {
        auto& s = prn_;
        const int fb = s[16] ^ s[13];   // 74C86: stage 17 xor the 74C74 (stage 14)
        for (int k = 16; k > 0; k--) s[k] = s[k - 1];
        s[0] = fb;
    }
    void after_sample() {
        const double vp = cpu_.pointer() * 10.0 / 256.0;   // POINTER: 0..10 V over 0..25 ms
        ptr_v_ = vp + (ptr_v_ - vp) * ptr_a_;              // 10k / 0.01 uF input filter
        const int f = s_.function;
        if (n_ == 0) {
            if (f == RANDOM) {
                const int prn_before = prn_[12];   // stage 13 = PRN
                shift_prn();
                dir_ = prn_before;                 // IC46a D = PRN, clocked by SHFT
                // 4024: reset while PRN is high, counts SHFT otherwise; Q5 (16) presets the stage-14 flip-flop
                if (prn_[12]) zcount_ = 0;
                else if (++zcount_ >= 16) prn_[13] = 1;
            } else {
                shift_prn();   // the 4006 clock runs in every mode (only SHFT is gated)
            }
        }
        if (f == RANDOM || f == FLANGE) {
            if (ptr_v_ > vh_) dir_ = 1;
            else if (ptr_v_ < vl_) dir_ = 0;
        }
        n_ = (n_ + 1) % kShftDiv;
        if (source_ == 1) update_ratio();
    }

    // HD921 sheets 6-7: MDAC amp = -1.8 * (g * OUTA + OUTB + FD term) (panel.Mix)
    double mix_main(double oa, double ob, double fd) {
        const int f = s_.function;
        double fdi = 0;
        if (f == FLANGE) {
            const double xin = fd;
            const double y = ps_b0_ * xin + ps_b1_ * ps_x1_ - ps_a1_ * ps_y1_;
            ps_x1_ = xin, ps_y1_ = y;
            fdi = hf_flange_(y) * (2.2 / 3.9);
        } else if (f == DELAY) {
            fdi = hf_delay_(fd) * 1.0;
        }
        const double g = f == FLANGE ? 18.0 / 28.0 : 1.0;
        return -1.8 * (hx_(g * oa) + hy_(ob + fdi));
    }

    Settings s_;
    Calibration cal_;
    Cpu cpu_;
    Events ev_main_, ev_fx_, ev_dl_;
    Box box_main_{}, box_fx_{}, box_dl_{};
    double oa_[kOs][2] = {}, fd_[kOs][2] = {}, dl_[kOs][2] = {};
    int j_ = 0;
    // panel state
    int dir_ = 1, source_ = -1, prn_[17] = {}, zcount_ = 0, n_ = 0;
    double ptr_v_ = 0, ptr_a_ = 0, vh_ = 0, vl_ = 0;
    // mix
    Hpf hx_, hy_, hd_, hf_flange_, hf_delay_;
    double ps_b0_ = 0, ps_b1_ = 0, ps_a1_ = 0, ps_x1_ = 0, ps_y1_ = 0;
    // analog
    an::Chain in_lpf_, out_lpf_m_, out_lpf_d_, eq_;
    Hpf bias_hpf_;
    an::DbxCard compressor_, exp_main_, exp_dly_;
    double fb_m_ = 0, fb_d_ = 0, fb_gain_ = 1, eq_out_ = 0;
    double eq_gain_1k_ = 1, h_in_1k_ = 1;
    double peak_adc_ = 0;
};

}  // namespace h949
