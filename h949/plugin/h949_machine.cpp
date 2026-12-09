#include "h949_machine.hpp"
#include "../../shared/core/mailbox.hpp"
#include "../../shared/core/rate_bridge.hpp"
#include "../core/unit.hpp"
#include "h949_panel.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>

namespace h949plug {
namespace {

// Host parameters: never reorder (hosts keep sessions and automation by id and position).
enum P {
    Function, Algorithm, Manual, ControlMode, CvIn,
    Main625, Main125, Main25, Main50, Main100, Main200,
    Dly625, Dly125, Dly25, Dly50, Dly100, Dly200,
    Repeat, FbMain, FbDly, EqLow, EqHigh, InputLevel, Line, Outputs, NumParams
};

const char* const kFunctions[8] = {"NORM", "EXTEND", "\xc2\xb5PC SHARP", "\xc2\xb5PC FLAT", "DELAY", "RANDOM", "FLANGE", "REVERSE"};
const char* const kControl[3] = {"MANUAL", "KEYBOARD", "CV+MAN"};
const char* const kOutputs[3] = {"MAIN left, DELAY ONLY right", "MAIN on both", "DELAY ONLY on both"};
constexpr double kSwitchMs[6] = {6.25, 12.5, 25, 50, 100, 200};

std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

// The read clock's ratio as the PITCH RATIO display shows it: a frequency counter, three decimals.
std::string display_text(double ratio) { return fmt("%.3f", std::round(ratio * 1000.0) / 1000.0); }

// The analog path's constants for the level scaling (core/unit.hpp, calibrate).
struct Levels {
    h949::Calibration cal;
    double h_in = 1;    // |input Cauer| at 1 kHz
    double k_in = 1;    // LEVEL OUT volts per host unit with INPUT LEVEL fully clockwise
    double k_out = 1;   // host units per MAIN / DELAY OUT volt
};
const Levels& levels() {
    static const Levels L = [] {
        Levels l;
        h949::calibrate(l.cal);
        l.h_in = h949::an::cabs(h949::an::chain_response(h949::an::input_lpf_sections(), 1000.0));
        // host full scale: the compressor input that lights LIMIT (calibrate's x_c), back through the summer
        // (-5.1) and the input Cauer; the output: unity through the unit at that scale
        const double x_c = h949::kVrail * std::pow(10.0, -3.0 / 20);
        l.k_in = x_c / (5.1 * l.h_in);
        // the model's outputs come out inverted (its dbx cards' inversions are not tracked; SOURCE.md): the sign
        // makes the plugin non-inverting
        l.k_out = -1.0 / (5.1 * l.h_in * l.cal.b);
        return l;
    }();
    return L;
}

struct Pending {
    h949::Prepared p;
    double in_gain = 1;   // host -> volts at LEVEL OUT (INPUT LEVEL)
    int outputs = 0;
    bool line_in = true;
};

class H949Machine final : public kit::Machine {
public:
    bool boot(const kit::RomSet& roms, std::string* err) {
        const uint8_t* chips[h949::NumChips];
        for (int c = 0; c < h949::NumChips; c++) {
            if (roms.bytes(size_t(c)).size() != size_t(h949::kPromSize)) {
                *err = std::string(h949::chip_name(c)) + " must be 32 bytes";
                return false;
            }
            chips[c] = roms.bytes(size_t(c)).data();
        }
        if (!h949::decode(chips, steps_, err)) return false;
        host_ = defaults();
        pend_ = pending(host_);
        settings_ = pend_.p.s;
        eq_1k_ = eq_gain_1k(settings_);
        eq_peak_ = loop_filter_peak(settings_);
        steady_ = h949::Unit::steady_ratio(settings_);
        unit_.reset(steps_, pend_.p, levels().cal);
        unit_.set_loop_constants(eq_gain_1k(pend_.p.s), levels().h_in);
        ratio_.store(unit_.ratio());
        return true;
    }

    void prepare(int host_rate, int max_block) override { bridge_.setup(host_rate, max_block, 328125, 2, 0, 1); }   // 4 x fs = 164,062.5 Hz
    long latency() const override { return bridge_.latency(); }

    void set_params(const std::vector<float>& v) override {
        host_ = v;
        panel_.host_set(host_);
        const Pending p = pending(v);
        settings_ = p.p.s;
        eq_1k_ = eq_gain_1k(settings_);
        eq_peak_ = loop_filter_peak(settings_);
        steady_ = h949::Unit::steady_ratio(settings_);
        mail_.post(p);
    }
    bool live_readouts() const override { return true; }   // the PITCH RATIO display moves in FLANGE / RANDOM

    kit::Readouts readouts() const override {
        kit::Readouts o;
        o.param.assign(NumParams, "");
        const auto& s = settings_;
        const std::string disp = display_text(shown_ratio());
        o.param[Function] = main_text(s);
        o.param[Algorithm] = o.param[ControlMode] = " ";
        o.param[Manual] = disp;
        if (s.control == h949::CV_MAN) o.param[CvIn] = fmt("%.2f V", s.cv);
        for (int k = 0; k < 6; k++) {
            // DELAY uses all six MAIN switches, every other function 50 / 100 / 200 (owner's manual p 8)
            if (s.function == h949::DELAY || k >= 3) o.param[size_t(Main625 + k)] = " ";
            o.param[size_t(Dly625 + k)] = " ";
        }
        o.param[Repeat] = o.param[Line] = o.param[Outputs] = " ";
        o.param[FbMain] = fmt("%.1f", double(host_[FbMain]));
        o.param[FbDly] = fmt("%.1f", double(host_[FbDly]));
        o.param[EqLow] = fmt("%+.1f", double(host_[EqLow]));
        o.param[EqHigh] = fmt("%+.1f", double(host_[EqHigh]));
        o.param[InputLevel] = fmt("%.1f", double(host_[InputLevel]));
        o.panel = disp;
        o.status = status(s);
        return o;
    }

    double tail_seconds() const override {
        // From the unit's own design. REPEAT holds the memory for good. Otherwise each pass round a feedback
        // loop changes the level by a(L) dB: the loop's gain at 1 kHz (the calibration's steady state,
        // core/unit.hpp) times the peak over frequency of its filters (EQ, input and output Cauers), which the
        // ring narrows to, plus EPS dB for every dB the ring has fallen: the companders' exponents (dbx 303C
        // record VCA (rms / ref) ^ -1.0129 in a feedback loop, play ^ 1: net level ^ (2 / 2.0129)) make the
        // loop gain rise as the level drops. Passes to fall 60 dB: dL/dn = |a0| - EPS L.
        const auto& s = settings_;
        if (s.repeat) return std::numeric_limits<double>::infinity();
        const auto& L = levels();
        const double fb_gain = 51e3 / (4.7e3 + L.cal.r_fb);
        constexpr double kEps = 1.0 - 2.0 / 2.0129;
        double d_main = 0, d_dly = 0;
        const int mb = h949::Unit::main_bits(s.function, s.main_ms);
        for (int k = 0; k < 6; k++) {
            if (mb >> k & 1) d_main += kSwitchMs[k] / 1000.0;
            if (s.dly_ms >> k & 1) d_dly += kSwitchMs[k] / 1000.0;
        }
        if (s.function == h949::EXTEND || s.function == h949::REVERSE) d_main += 0.4;   // the segment, up to the whole memory
        else if (s.function != h949::DELAY) d_main += 0.025;
        double t = std::max(d_main, d_dly);
        for (auto [pot, d] : {std::pair<double, double>{s.main_fb, d_main}, {s.dly_fb, d_dly}}) {
            const double g = std::fabs(h949::an::fb_pot_gain(pot)) * eq_1k_ * L.h_in * L.cal.b * fb_gain * eq_peak_;
            if (g <= 0) continue;
            const double a0 = -20 * std::log10(g);   // dB lost per pass at the ring's start
            if (a0 <= 0 || 60 * kEps >= a0) return std::numeric_limits<double>::infinity();
            const double passes = -std::log(1 - 60 * kEps / a0) / kEps;
            t = std::max(t, std::max(d, 0.001) * (1 + passes));
        }
        return t + 1.0;   // the companders' and coupling filters' settling
    }

    std::vector<kit::Preset> presets() const override;

    // ---- the front panel (h949_panel.hpp) ----
    bool adopt_through_params() const override { return true; }
    void panel_key(int id, bool down) override {
        if (!down || host_.size() != NumParams) return;
        auto cur = [&](int p) { return panel_.cur(p, host_); };
        auto toggle = [&](int p) { panel_.ask(p, cur(p) > 0.5f ? 0.0f : 1.0f, host_); };
        const int f = int(std::lround(cur(Function)));
        if (id == KeyFunctionSelect) panel_.ask(Function, float((f + 4) % 8), host_);   // the same switch, the other label
        else if (id >= KeyFunction1 && id < KeyFunction1 + 4) panel_.ask(Function, float((f < 4 ? 0 : 4) + id - KeyFunction1), host_);
        else if (id == KeyAlgorithm) toggle(Algorithm);
        else if (id >= KeyControl1 && id < KeyControl1 + 3) panel_.ask(ControlMode, float(id - KeyControl1), host_);
        else if (id == KeyRepeat) toggle(Repeat);
        else if (id == KeyLine) toggle(Line);
        else if (id >= KeyDelayOnly1 && id < KeyDelayOnly1 + 6) toggle(Dly625 + id - KeyDelayOnly1);
        else if (id >= KeyMain1 && id < KeyMain1 + 6) toggle(Main625 + id - KeyMain1);
    }
    kit::PanelState panel() const override {
        kit::PanelState s;
        if (host_.size() != NumParams) return s;
        s.valid = true;
        std::vector<float> v = host_;
        panel_.overlay(v);
        auto on = [&](int p) { return v[size_t(p)] > 0.5f; };
        // PITCH RATIO: four digits, the point after the first
        static const uint8_t font[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
        const long r = std::lround(shown_ratio() * 1000.0);
        s.digits.assign(4, 0);
        for (int i = 3; i >= 0; i--) {
            const long p10 = i == 3 ? 1 : i == 2 ? 10 : i == 1 ? 100 : 1000;
            s.digits[size_t(i)] = font[(r / p10) % 10];
        }
        s.digits[0] |= 0x80;
        // INPUT LEVEL: peak-responsive LEDs; reversed in REPEAT (owner's manual p 3)
        double peak = peak_.exchange(0.0);
        hold_ = std::max(peak, hold_ * 0.5);
        const double db = hold_ > 0 ? 20 * std::log10(hold_) : -200;
        const auto& L = levels();
        const double thr[5] = {L.cal.limit_db, -6.0, -12.0, -18.0, -40.0};   // LIMIT, NORMAL x3 (assumed), PRESENT (p 3)
        s.leds.assign(NumLeds, 0);
        for (int k = 0; k < 5; k++) {
            const bool lit = db >= thr[k];
            s.leds[size_t(LedLimit + k)] = (lit != on(Repeat)) ? 255 : 0;
        }
        const int f = std::clamp(int(std::lround(v[Function])), 0, 7);
        s.leds[size_t(f < 4 ? led_fn_red(f % 4) : led_fn_green(f % 4))] = 255;
        const int cm = std::clamp(int(std::lround(v[ControlMode])), 0, 2);
        s.leds[size_t(LedControl1 + cm)] = 255;
        // the buttons that are in
        if (f < 4) s.locked.push_back(KeyFunctionSelect);
        s.locked.push_back(KeyFunction1 + f % 4);
        if (std::lround(v[Algorithm]) == 0) s.locked.push_back(KeyAlgorithm);   // ALGORITHM 1 is the button in
        s.locked.push_back(KeyControl1 + cm);
        if (on(Repeat)) s.locked.push_back(KeyRepeat);
        if (on(Line)) s.locked.push_back(KeyLine);
        for (int k = 0; k < 6; k++) {
            if (on(Dly625 + k)) s.locked.push_back(KeyDelayOnly1 + k);
            if (on(Main625 + k)) s.locked.push_back(KeyMain1 + k);
        }
        panel_.report(s, NumParams);
        return s;
    }

    void process(const float* const* in, float* out_l, float* out_r, int n) override {
        if (mail_.take(pend_)) unit_.apply(pend_.p);
        const auto& L = levels();
        const double gin = pend_.in_gain, gout = L.k_out;
        const int routing = pend_.outputs;
        const bool line_in = pend_.line_in;
        bridge_.process(in, out_l, out_r, n, [&](const float* const* rin, float* l, float* r, int count) {
            for (int i = 0; i < count; i++) {
                double m, d;
                // LINE OUT: the input goes straight to both outputs and the circuitry gets none (p 2)
                unit_.process(line_in ? rin[0][i] * gin : 0.0, m, d);
                if (!line_in) {
                    l[i] = r[i] = rin[0][i];
                    continue;
                }
                const float fm = float(m * gout), fd = float(d * gout);
                l[i] = routing == 2 ? fd : fm;
                r[i] = routing == 1 ? fm : fd;
            }
        });
        ratio_.store(unit_.ratio());
        const double pk = unit_.take_peak_adc();
        double cur = peak_.load();
        while (pk > cur && !peak_.compare_exchange_weak(cur, pk)) {
        }
    }

    static std::vector<float> defaults();

private:
    static Pending pending(const std::vector<float>& v) {
        auto at = [&](int i) { return i < int(v.size()) ? double(v[size_t(i)]) : 0.0; };
        Pending p;
        h949::Settings s;
        s.function = std::clamp(int(std::lround(at(Function))), 0, 7);
        s.algorithm = std::lround(at(Algorithm)) == 0 ? 1 : 2;
        s.manual = std::clamp(at(Manual) / 10.0, 0.0, 1.0);
        s.control = std::clamp(int(std::lround(at(ControlMode))), 0, 2);
        s.cv = at(CvIn);
        for (int k = 0; k < 6; k++) {
            if (at(Main625 + k) > 0.5) s.main_ms |= 1 << k;
            if (at(Dly625 + k) > 0.5) s.dly_ms |= 1 << k;
        }
        s.repeat = at(Repeat) > 0.5;
        s.main_fb = std::clamp(at(FbMain) / 10.0, 0.0, 1.0);
        s.dly_fb = std::clamp(at(FbDly) / 10.0, 0.0, 1.0);
        s.eq_low = std::clamp((at(EqLow) + 5.0) / 10.0, 0.0, 1.0);
        s.eq_high = std::clamp((at(EqHigh) + 5.0) / 10.0, 0.0, 1.0);
        p.p = h949::prepare_settings(s);
        // INPUT LEVEL: 10k LOG pot (HYPOTHESIS: the common 10 % A taper)
        p.in_gain = levels().k_in * h949::an::a_taper(std::clamp(at(InputLevel) / 10.0, 0.0, 1.0));
        p.outputs = std::clamp(int(std::lround(at(Outputs))), 0, 2);
        p.line_in = at(Line) > 0.5;
        return p;
    }
    static double eq_gain_1k(const h949::Settings& s) {
        const auto e = h949::an::eq_network(s.eq_low, s.eq_high);
        return h949::an::cabs(h949::an::freqz_s(e.first, e.second, 1000.0));
    }
    static std::string num(double x) { return fmt(x == std::floor(x) ? "%.0f" : "%.2f", x); }
    // What the MAIN OUTPUT switches do in this function (owner's manual pp 6-8): the delay itself in DELAY,
    // the length of the segment in EXTEND and REVERSE, a delay added to the pitch change otherwise.
    static std::string main_text(const h949::Settings& s) {
        const int mb = h949::Unit::main_bits(s.function, s.main_ms);
        double ms = 0;
        for (int k = 0; k < 6; k++)
            if (mb >> k & 1) ms += kSwitchMs[k];
        if (s.function == h949::DELAY) return "MAIN " + num(ms) + " ms";
        if (s.function == h949::EXTEND || s.function == h949::REVERSE) return "segment " + num(400 - ms) + " ms";
        return "MAIN +" + num(ms) + " ms";
    }
    // The PITCH RATIO display: the read clock's ratio, live where it moves (RANDOM, FLANGE), else the one
    // the setting holds (so the readout is right before any audio has run).
    double shown_ratio() const { return h949::Unit::ratio_moves(settings_.function) ? ratio_.load() : steady_; }
    // The peak over frequency of the feedback loop's filters, relative to 1 kHz: the EQ and the input and
    // output Cauers (for the tail).
    static double loop_filter_peak(const h949::Settings& s) {
        using namespace h949::an;
        static const std::vector<std::pair<double, double>> cauers = [] {
            std::vector<std::pair<double, double>> v;
            const auto in = input_lpf_sections(), out = output_lpf_sections();
            for (double f = 30; f < 16000; f *= 1.02) v.push_back({f, cabs(chain_response(in, f)) * cabs(chain_response(out, f))});
            return v;
        }();
        static const double at_1k = cabs(chain_response(input_lpf_sections(), 1000.0)) * cabs(chain_response(output_lpf_sections(), 1000.0));
        const auto e = eq_network(s.eq_low, s.eq_high);
        const double e1k = cabs(freqz_s(e.first, e.second, 1000.0));
        double peak = 1;
        for (auto& [f, h] : cauers) peak = std::max(peak, cabs(freqz_s(e.first, e.second, f)) * h / (e1k * at_1k));
        return peak;
    }
    static std::string status(const h949::Settings& s) {
        double dms = 0;
        for (int k = 0; k < 6; k++)
            if (s.dly_ms >> k & 1) dms += kSwitchMs[k];
        std::string o = "DELAY ONLY " + num(dms) + " ms";
        if ((s.function == h949::RANDOM || s.function == h949::FLANGE) && s.algorithm == 1)
            o += "; RANDOM and FLANGE need ALGORITHM 2 (p 7)";
        if (s.repeat) o += "; REPEAT";
        return o;
    }

    std::array<h949::Step, h949::kSteps> steps_{};
    h949::Unit unit_;
    kit::RateBridge bridge_;
    kit::Mailbox<Pending> mail_;
    Pending pend_;                 // audio thread's copy
    std::vector<float> host_;      // control thread
    h949::Settings settings_;      // control thread: what set_params last sent
    double eq_1k_ = 1, eq_peak_ = 1, steady_ = 1;
    kit::PanelSettings panel_;
    std::atomic<double> ratio_{1.0};
    mutable std::atomic<double> peak_{0.0};
    mutable double hold_ = 0;
};

std::unique_ptr<kit::Machine> boot(const kit::RomSet& roms, const std::string&, std::string* err) {
    if (!roms.complete()) {
        *err = "the ten PROM images are needed";
        return nullptr;
    }
    auto m = std::make_unique<H949Machine>();
    if (!m->boot(roms, err)) return nullptr;
    return m;
}

kit::Info make_info() {
    kit::Info i;
    i.name = "Reflecticon H949";
    i.state_tag = "H949KIT";
    i.settings_name = "ReflecticonH949";
    i.rom_env = "H949_ROMPATH";
    i.inputs = 1;   // the unit's one input
    i.midi_input = true;   // an AU music effect (h949/CMakeLists.txt); notes do nothing yet (no HK940 keyboard)
    i.tail_seconds = 5;
    using K = kit::Param;
    const std::vector<std::string> fns(kFunctions, kFunctions + 8), ctl(kControl, kControl + 3), outs(kOutputs, kOutputs + 3);
    i.params = {
        {"function", "Function", K::Choice, 0, 7, 0, fns, ""},
        {"algorithm", "Algorithm Select", K::Choice, 0, 1, 1, {"1", "2"}, ""},
        {"manual", "Manual", K::Float, 0, 10, float(30.0 / 7.0), {}, ""},
        {"controlMode", "Control Mode", K::Choice, 0, 2, 0, ctl, ""},
        {"cvIn", "CV In", K::Float, 0, 10, 0, {}, "V"},
        {"main625", "Main Output 6.25 ms", K::Bool, 0, 1, 0, {}, ""},
        {"main125", "Main Output 12.5 ms", K::Bool, 0, 1, 0, {}, ""},
        {"main25", "Main Output 25 ms", K::Bool, 0, 1, 0, {}, ""},
        {"main50", "Main Output 50 ms", K::Bool, 0, 1, 0, {}, ""},
        {"main100", "Main Output 100 ms", K::Bool, 0, 1, 0, {}, ""},
        {"main200", "Main Output 200 ms", K::Bool, 0, 1, 0, {}, ""},
        {"dly625", "Delay Only Output 6.25 ms", K::Bool, 0, 1, 0, {}, ""},
        {"dly125", "Delay Only Output 12.5 ms", K::Bool, 0, 1, 0, {}, ""},
        {"dly25", "Delay Only Output 25 ms", K::Bool, 0, 1, 0, {}, ""},
        {"dly50", "Delay Only Output 50 ms", K::Bool, 0, 1, 0, {}, ""},
        {"dly100", "Delay Only Output 100 ms", K::Bool, 0, 1, 0, {}, ""},
        {"dly200", "Delay Only Output 200 ms", K::Bool, 0, 1, 0, {}, ""},
        {"repeat", "Repeat", K::Bool, 0, 1, 0, {}, ""},
        {"fbMain", "Feedback Level Main", K::Float, 0, 10, 0, {}, ""},
        {"fbDelayOnly", "Feedback Level Dly Only", K::Float, 0, 10, 0, {}, ""},
        {"eqLow", "Feedback EQ Low", K::Float, -5, 5, 0, {}, ""},
        {"eqHigh", "Feedback EQ High", K::Float, -5, 5, 0, {}, ""},
        {"inputLevel", "Input Level", K::Float, 0, 10, 10, {}, ""},
        {"line", "Line In/Out", K::Bool, 0, 1, 1, {}, ""},
        {"outputs", "Outputs", K::Choice, 0, 2, 0, outs, ""},
    };
    kit::group(i.params, "Function Select", {{"function", "FUNCTION"}, {"algorithm", "ALGORITHM SELECT"}});
    kit::group(i.params, "Pitch Ratio", {{"manual", "MANUAL"}, {"controlMode", "CONTROL MODE"}, {"cvIn", "CV IN (rear)"}});
    kit::group(i.params, "Input Level", {{"inputLevel", "INPUT LEVEL"}, {"repeat", "REPEAT"}, {"line", "LINE IN"}});
    kit::group(i.params, "Feedback", {{"fbMain", "LEVEL MAIN"}, {"fbDelayOnly", "LEVEL DLY ONLY"}, {"eqLow", "EQ LOW"}, {"eqHigh", "EQ HIGH"}});
    kit::group(i.params, "Main Output (msec)",
               {{"main625", "6.25"}, {"main125", "12.5"}, {"main25", "25"}, {"main50", "50"}, {"main100", "100"}, {"main200", "200"}});
    kit::group(i.params, "Delay Only Output (msec)",
               {{"dly625", "6.25"}, {"dly125", "12.5"}, {"dly25", "25"}, {"dly50", "50"}, {"dly100", "100"}, {"dly200", "200"}});
    kit::group(i.params, "Outputs", {{"outputs", "OUTPUTS"}});
    i.groups = {"Function Select", "Pitch Ratio", "Input Level", "Feedback", "Main Output (msec)", "Delay Only Output (msec)", "Outputs"};
    i.mix_group = "Outputs";
    i.hide_unused = true;   // CV IN only in CV+MAN; MAIN 6.25 / 12.5 / 25 only in DELAY
    i.panel = h949_layout();
    kit::describe(i.params, {
        {"function", "FUNCTION SELECT and the four function switches: NORM, EXTEND, \xc2\xb5PC SHARP and FLAT (pitch change, "
                     "FUNCTION SELECT in) or DELAY, RANDOM, FLANGE, REVERSE (FUNCTION SELECT out)."},
        {"algorithm", "ALGORITHM SELECT: 1 crossfades two read heads (no glitches, some colouring), 2 splices like the H910 "
                      "(glitches as the ratio leaves 1). RANDOM and FLANGE want 2."},
        {"manual", "MANUAL: the pitch ratio (NORM, EXTEND, REVERSE: 0.25 to 2; \xc2\xb5PC: 1 to about 1.07 or 0.93, the bottom tenth stays at 1), or the "
                   "rate of RANDOM and FLANGE. The readout is the PITCH RATIO display."},
        {"controlMode", "CONTROL MODE: MANUAL, KEYBOARD (no keyboard connected: the ratio holds at 1.000, which freezes "
                        "FLANGE and RANDOM where they are) or CV+MAN (CV IN added to MANUAL)."},
        {"cvIn", "The rear panel's control voltage, 0 to 10 V, added to MANUAL in CV+MAN."},
        {"repeat", "REPEAT: the memory stops recording and repeats what it holds; the LEVEL LEDs read reversed."},
        {"fbMain", "FEEDBACK LEVEL MAIN: the MAIN output back to the input, OFF to MAX (about unity loop gain)."},
        {"fbDelayOnly", "FEEDBACK LEVEL DLY ONLY: the DELAY ONLY output back to the input."},
        {"eqLow", "FEEDBACK EQ LOW: cuts (counter-clockwise) or boosts the feedback's lows."},
        {"eqHigh", "FEEDBACK EQ HIGH: cuts or boosts the feedback's highs."},
        {"inputLevel", "INPUT LEVEL: fully clockwise, a full-scale input lights LIMIT."},
        {"line", "LINE IN/OUT: out passes the input straight to both outputs."},
        {"outputs", "Where the unit's two outputs go: MAIN OUTPUT and DELAY ONLY OUTPUT (not a control on the unit)."},
    });
    // The dump of the ten PROMs (82S123, 32 bytes each), names as that dump has them.
    i.roms = {
        {"IC43 data PROM", {32}, {{"32a29c9162d1c81f2154844c44864de409c7db723eaf6a1098f2ff3f78f5c574", "H949"}}, {"ic43"}},
        {"IC46 timing PROM", {32}, {{"d48a453d212ca333cb7ecb4ff4dce29bdb6407056f031ccfde83cd6f5ad637d6", "H949"}}, {"ic46"}},
        {"IC47 uINST PROM", {32}, {{"47d1d339d7777cb5e5c2d7860c8c6fedc216ded160714df3649861cd77fe4cf9", "H949"}}, {"ic47"}},
        {"IC48 uINST PROM", {32}, {{"5e29c7ea303bdc0fc030eca289f4ae1cfc2d6a281f7b10294dcdce47b5f89274", "H949"}}, {"ic48"}},
        {"IC49 uINST PROM", {32}, {{"2374abbb2a007fd33765ba10a1109dbdf5d57bfcbc80f33735df180fe02a2cfc", "H949"}}, {"ic49"}},
        {"IC50 uINST PROM", {32}, {{"2df8e585a87ea7b44422cdb6b8b74d23f3402e512f42d01917b3b53ca5ad7b03", "H949"}}, {"ic50"}},
        {"IC51 uINST PROM", {32}, {{"63b3ef50e800513097063646f298216b29ffd1a49e078310adef58b5e3d3f7c5", "H949"}}, {"ic51"}},
        {"IC52 uINST PROM", {32}, {{"b07b51600c6e16b16e0e3682651845b5ef15e4e7cc6e669260d1f3a2d4514a50", "H949"}}, {"ic52"}},
        {"IC60 uINST PROM", {32}, {{"6853dcb75f936025474363f97a8fb8389a0180338dc0e8bfffab082f3321c90d", "H949"}}, {"ic60"}},
        {"IC61 uINST PROM", {32}, {{"25c0fbabd680fa17240122cb9bd444f43c2d5e196321a9a3639260f896b78929", "H949"}}, {"ic61"}},
    };
    i.about = "An emulation of a 1970s pitch changer from its micro-program PROMs and schematics. "
              "Bring your own PROM images. Not affiliated with or endorsed by the maker.";
    return i;
}

// MANUAL knob (0..10) for a NORM ratio, by the VCO law (core/unit.hpp: ratio = 0.25 + 1.75 * knob)
float knob_for(double ratio) { return float(10.0 * (ratio - 0.25) / 1.75); }
// MANUAL knob for a uPC ratio, by the f_q law (core/unit.hpp Unit::f_q), found by bisection: f_q rises with MANUAL.
float upc_knob_for(double ratio) {
    h949::Settings s;
    s.function = ratio < 1 ? h949::UPC_FLAT : h949::UPC_SHARP;
    double lo = 0, hi = 1;
    for (int i = 0; i < 60; ++i) {
        s.manual = 0.5 * (lo + hi);
        (std::fabs(h949::Unit::steady_ratio(s) - 1.0) < std::fabs(ratio - 1.0) ? lo : hi) = s.manual;
    }
    return float(10.0 * 0.5 * (lo + hi));
}

}  // namespace

std::vector<float> H949Machine::defaults() {
    static const kit::Info info = make_info();
    std::vector<float> v;
    for (auto& p : info.params) v.push_back(p.def);
    return v;
}

// From the owner's manual: the musical intervals of its PITCH RATIO table (p 57), REVERSE over the whole
// memory or cut by the 200 ms switch (pp 62, 64), its DELAY ONLY example (6.25 + 12.5 + 200 = 218.75 ms, p 66),
// and the alignment's feedback test (DELAY, MAIN 200 ms, MAIN feedback, both EQ full cut). The functions of
// the others are the manual's (micro pitch, RANDOM for double tracking, FLANGE) but it gives no setting for
// them: 1.010 / 0.990 and the MANUAL positions 3 and 2 are this plugin's choice.
std::vector<kit::Preset> H949Machine::presets() const {
    std::vector<kit::Preset> out;
    auto add = [&](const char* name, std::initializer_list<std::pair<int, float>> set) {
        kit::Preset p;
        p.name = name;
        p.values = defaults();
        for (auto [k, v] : set) p.values[size_t(k)] = v;
        out.push_back(std::move(p));
    };
    add("Unison 1.000", {});
    add("Octave down 0.500", {{Manual, knob_for(0.5)}});
    add("Fifth down 0.667", {{Manual, knob_for(0.6674)}});
    add("Fourth down 0.749", {{Manual, knob_for(0.7492)}});
    add("Minor third up 1.189", {{Manual, knob_for(1.1892)}});
    add("Major third up 1.260", {{Manual, knob_for(1.2599)}});
    add("Fourth up 1.335", {{Manual, knob_for(1.3348)}});
    add("Fifth up 1.498", {{Manual, knob_for(1.4983)}});
    add("Octave up 2.000", {{Manual, knob_for(2.0)}, {Algorithm, 0}});
    add("Two octaves down 0.250", {{Manual, knob_for(0.25)}, {Algorithm, 0}});
    add("Micro pitch sharp 1.010", {{Function, h949::UPC_SHARP}, {Manual, upc_knob_for(1.010)}});
    add("Micro pitch flat 0.990", {{Function, h949::UPC_FLAT}, {Manual, upc_knob_for(0.990)}});
    add("Double tracking (RANDOM)", {{Function, h949::RANDOM}, {Manual, 3.0f}});
    add("Flanging (FLANGE)", {{Function, h949::FLANGE}, {Manual, 2.0f}});
    add("Reverse 400 ms", {{Function, h949::REVERSE}});
    add("Reverse 200 ms", {{Function, h949::REVERSE}, {Main200, 1}});
    add("Delay only 218.75 ms", {{Dly625, 1}, {Dly125, 1}, {Dly200, 1}});
    add("Feedback test: delay 200 ms", {{Function, h949::DELAY}, {Main200, 1}, {FbMain, 10}, {EqLow, -5}, {EqHigh, -5}});
    return out;
}

const kit::MachineType& machine_type() {
    static const kit::MachineType t{make_info(), &boot};
    return t;
}

}  // namespace h949plug
