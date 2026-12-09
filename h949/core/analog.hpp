// Eventide H949 analog stages, from the component values on the HA931 / HD921 / HP941 sheets.
//
// A C++ port of the H949 research project's eventide-h949/emu/analog.py, statement for statement (the
// complex arithmetic follows CPython's, so that coefficients agree with the Python model to rounding).
// Each stage is an exact s-domain transfer function of the drawn circuit (ideal op amps), discretised by
// the bilinear transform at the oversampled rate. Values not printed on the sheets are marked HYPOTHESIS
// here and in core/SOURCE.md.
//
// Coefficient design (Chain::design, DbxCard::design, eq_network) allocates and runs on the control
// thread; Chain::operator() and DbxCard::operator() run on the audio thread and neither allocate nor lock.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace h949 {
namespace an {

constexpr double kPi = 3.141592653589793;
using Poly = std::vector<double>;   // coefficients, lowest power first

// ---- complex numbers as CPython computes them ------------------------------------------------------
struct Cx {
    double re = 0, im = 0;
    Cx() = default;
    constexpr Cx(double r, double i = 0) : re(r), im(i) {}
};
inline Cx operator+(Cx a, Cx b) { return {a.re + b.re, a.im + b.im}; }
inline Cx operator-(Cx a, Cx b) { return {a.re - b.re, a.im - b.im}; }
inline Cx operator*(Cx a, Cx b) { return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }
inline Cx operator*(double c, Cx b) { return {c * b.re, c * b.im}; }
inline Cx operator/(Cx a, Cx b) {   // CPython's c_quot (Smith's method)
    const double abr = std::fabs(b.re), abi = std::fabs(b.im);
    if (abr >= abi) {
        if (abr == 0) return {NAN, NAN};
        const double ratio = b.im / b.re, denom = b.re + b.im * ratio;
        return {(a.re + a.im * ratio) / denom, (a.im - a.re * ratio) / denom};
    }
    const double ratio = b.re / b.im, denom = b.re * ratio + b.im;
    return {(a.re * ratio + a.im) / denom, (a.im * ratio - a.re) / denom};
}
inline double cabs(Cx a) { return std::hypot(a.re, a.im); }
inline Cx conj(Cx a) { return {a.re, -a.im}; }
inline Cx cpow(Cx x, int n) {   // CPython's c_powu (integer exponents)
    Cx r(1, 0), p = x;
    for (long mask = 1; mask > 0 && n >= mask; mask <<= 1) {
        if (n & mask) r = r * p;
        p = p * p;
    }
    return r;
}

// ---- polynomials -------------------------------------------------------------------------------------
inline Poly pmul(const Poly& a, const Poly& b) {
    Poly out(a.size() + b.size() - 1, 0.0);
    for (size_t i = 0; i < a.size(); i++)
        for (size_t j = 0; j < b.size(); j++) out[i + j] += a[i] * b[j];
    return out;
}
inline Poly ppow(const Poly& a, int n) {
    Poly out{1.0};
    for (int i = 0; i < n; i++) out = pmul(out, a);
    return out;
}
inline Cx polyval(const Poly& p, Cx s) {   // sum(c * s ** i), as the Python sums it
    Cx acc(0, 0);
    for (size_t i = 0; i < p.size(); i++) acc = acc + p[i] * cpow(s, int(i));
    return acc;
}
inline Cx freqz_s(const Poly& num, const Poly& den, double f) {
    const Cx s(0, 2 * kPi * f);
    return polyval(num, s) / polyval(den, s);
}
using Section = std::pair<Poly, Poly>;
inline Cx chain_response(const std::vector<Section>& secs, double f) {
    Cx h(1, 0);
    for (auto& [n, d] : secs) h = h * freqz_s(n, d, f);
    return h;
}

// s-domain num/den -> z-domain (b, a) in powers of z^-1, a[0] = 1; prewarped at f_warp when > 0.
inline std::pair<Poly, Poly> bilinear(const Poly& num, const Poly& den, double fs, double f_warp = 0) {
    const int m = int(std::max(num.size(), den.size())) - 1;
    const double k = f_warp > 0 ? 2 * kPi * f_warp / std::tan(kPi * f_warp / fs) : 2 * fs;
    const Poly zm{1.0, -1.0}, zp{1.0, 1.0};
    auto conv = [&](const Poly& p) {
        Poly out(size_t(m + 1), 0.0);
        for (size_t i = 0; i < p.size(); i++) {
            if (p[i] == 0.0) continue;
            const Poly term = pmul(ppow(zm, int(i)), ppow(zp, m - int(i)));
            for (size_t j = 0; j < term.size(); j++) out[j] += p[i] * std::pow(k, double(i)) * term[j];
        }
        return out;
    };
    Poly b = conv(num), a = conv(den);
    const double a0 = a[0];
    for (auto& x : b) x /= a0;
    for (auto& x : a) x /= a0;
    return {b, a};
}

// Direct form II transposed, up to order kMaxOrder; fixed storage (audio thread).
struct Iir {
    static constexpr int kMax = 8;
    int nb = 1, na = 1, n = 1;
    double b[kMax] = {1}, a[kMax] = {1}, z[kMax] = {0};
    void set(const Poly& bb, const Poly& aa) {
        nb = int(std::min<size_t>(bb.size(), kMax));
        na = int(std::min<size_t>(aa.size(), kMax));
        n = std::max(nb, na);
        for (int i = 0; i < kMax; i++) b[i] = i < nb ? bb[size_t(i)] : 0.0, a[i] = i < na ? aa[size_t(i)] : 0.0;
    }
    void clear() { std::fill(z, z + kMax, 0.0); }
    double operator()(double x) {
        const double y = b[0] * x + z[0];
        for (int i = 1; i < n; i++) z[i - 1] = (i < nb ? b[i] : 0.0) * x - (i < na ? a[i] : 0.0) * y + (i < n - 1 ? z[i] : 0.0);
        return y;
    }
};

// A cascade of sections, each discretised on its own (2nd-order ones warped at their pole frequency so
// the notch / peak land where the analog ones are).
struct Chain {
    static constexpr int kMaxSec = 8;
    int ns = 0;
    Iir f[kMaxSec];
    double gain = 1.0;
    void design(const std::vector<Section>& secs, double fs, double g = 1.0) {
        ns = int(std::min<size_t>(secs.size(), kMaxSec));
        for (int i = 0; i < ns; i++) {
            const auto& [num, den] = secs[size_t(i)];
            double fp = 0;
            if (den.size() == 3 && den[2] != 0 && den[0] > 0) fp = std::sqrt(den[0] / den[2]) / (2 * kPi);
            if (fp >= 0.45 * fs) fp = 0;
            auto [b, a] = bilinear(num, den, fs, fp);
            f[i].set(b, a);
        }
        gain = g;
    }
    // new coefficients, the filter states kept (a knob turned while audio runs)
    void take_coefficients(const Chain& o) {
        for (int i = 0; i < kMaxSec; i++) {
            double z[Iir::kMax];
            std::copy(f[i].z, f[i].z + Iir::kMax, z);
            f[i] = o.f[i];
            std::copy(z, z + Iir::kMax, f[i].z);
        }
        ns = o.ns;
        gain = o.gain;
    }
    void clear() {
        for (auto& s : f) s.clear();
    }
    double operator()(double x) {
        x *= gain;
        for (int i = 0; i < ns; i++) x = f[i](x);
        return x;
    }
};

// ---- HA931 Cauer low-pass sections (sheets 1-2) ------------------------------------------------------
constexpr double C0033 = 0.0033e-6;
// GIC low-pass-notch biquad; rs / ths = Thevenin source resistance / ratio of a divider feeding it.
inline Section gic_lpn(double r1, double r2, double r3, double r4, double r5, double c1, double c2, double rs = 0.0, double ths = 1.0) {
    const double r3e = r3 * r4 / r5, k = c1 * c2 * r2 * r3e;
    if (rs == 0.0) return {{1 + r2 / r1, 0.0, k}, {1.0, c2 * r2 * r3e / r1, k}};
    return {{ths * (r1 + r2), 0.0, ths * r1 * k}, {r1, c2 * r2 * (r3e + rs), (r1 + rs) * k}};
}
inline Section rc_sallen_key(double ra, double cp, double rb, double cf, double rc, double cg) {
    return {{1.0}, {1.0, ra * cp + cg * (ra + rb + rc), cg * cf * rc * (ra + rb) + ra * cp * cg * (rb + rc), ra * rb * rc * cp * cg * cf}};
}
inline std::vector<Section> input_lpf_sections() {
    const double rs = 976.0 * 140.0 / (976.0 + 140.0);
    return {gic_lpn(15e3, 8.66e3, 976.0, 976.0, 976.0, C0033, C0033),
            gic_lpn(2.94e3, 24.9e3, 464.0, 576.0, 576.0, C0033, C0033, rs, 140.0 / (976.0 + 140.0)),
            rc_sallen_key(1.5e3, 0.01e-6, 1.5e3, 0.044e-6, 1.5e3, 500e-12)};
}
// HD921 MDAC / DDAC -> HA931 sheet 2: the 576 / 576 divider, the same two GIC sections and RC +
// Sallen-Key, 510 pF (input: 500 pF) in the Sallen-Key.
inline std::vector<Section> output_lpf_sections() {
    const double rs = 976.0 * 140.0 / (976.0 + 140.0);
    return {gic_lpn(15e3, 8.66e3, 976.0, 976.0, 976.0, C0033, C0033, 288.0, 0.5),
            gic_lpn(2.94e3, 24.9e3, 464.0, 576.0, 576.0, C0033, C0033, rs, 140.0 / (976.0 + 140.0)),
            rc_sallen_key(1.5e3, 0.01e-6, 1.5e3, 0.044e-6, 1.5e3, 510e-12)};
}

// ---- factoring into first- and second-order sections -------------------------------------------------
// Roots of a real polynomial by Durand-Kerner, in a scaled variable for conditioning.
inline std::vector<Cx> poly_roots(Poly p) {
    while (p.size() > 1 && p.back() == 0.0) p.pop_back();
    const int n = int(p.size()) - 1;
    if (n < 1) return {};
    size_t nz = 0;
    while (p[nz] == 0.0) nz++;
    Poly q(p.begin() + long(nz), p.end());
    const int m = int(q.size()) - 1;
    std::vector<Cx> roots(nz, Cx(0, 0));
    if (m < 1) return roots;
    const double sc = std::pow(std::fabs(q[0] / q.back()), 1.0 / m);
    Poly qs(q.size());
    for (size_t i = 0; i < q.size(); i++) qs[i] = q[i] * std::pow(sc, double(i));
    const double top = qs.back();
    for (auto& c : qs) c = c / top;
    std::vector<Cx> z(static_cast<size_t>(m)), nz_(static_cast<size_t>(m));
    for (int k = 0; k < m; k++) z[size_t(k)] = cpow(Cx(0.4, 0.9), k);
    for (int it = 0; it < 500; it++) {
        double worst = 0;
        for (int i = 0; i < m; i++) {
            const Cx num = polyval(qs, z[size_t(i)]);
            Cx den(1, 0);
            for (int j = 0; j < m; j++)
                if (j != i) den = den * (z[size_t(i)] - z[size_t(j)]);
            nz_[size_t(i)] = z[size_t(i)] - num / den;
            worst = std::max(worst, cabs(nz_[size_t(i)] - z[size_t(i)]));
        }
        z = nz_;
        if (worst < 1e-14) break;
    }
    for (auto& r : z) roots.push_back(sc * r);
    return roots;
}

// num / den -> real first- and second-order sections, poles paired with the nearest zeros by size.
inline std::vector<Section> to_sections(const Poly& num, const Poly& den) {
    auto group = [](std::vector<Cx> rs) {
        std::stable_sort(rs.begin(), rs.end(), [](Cx a, Cx b) { return cabs(a) < cabs(b); });
        std::vector<Poly> out;
        std::vector<bool> used(rs.size(), false);
        for (size_t i = 0; i < rs.size(); i++) {
            if (used[i]) continue;
            used[i] = true;
            const Cx r = rs[i];
            if (std::fabs(r.im) > 1e-9 * std::max(1.0, cabs(r))) {
                size_t best = rs.size();
                double bd = 0;
                for (size_t j = 0; j < rs.size(); j++)
                    if (!used[j]) {
                        const double d = cabs(rs[j] - conj(r));
                        if (best == rs.size() || d < bd) best = j, bd = d;
                    }
                if (best < rs.size()) used[best] = true;
                out.push_back({(r * conj(r)).re, -2 * r.re, 1.0});
            } else {
                out.push_back({-r.re, 1.0});
            }
        }
        return out;
    };
    const auto zs = group(poly_roots(num)), ps = group(poly_roots(den));
    std::vector<Section> secs;
    for (size_t i = 0; i < ps.size(); i++) secs.push_back({i < zs.size() ? zs[i] : Poly{1.0}, ps[i]});
    for (size_t i = ps.size(); i < zs.size(); i++) secs.push_back({zs[i], Poly{1.0}});
    // the overall gain (sections are monic in s): match the original at 1 kHz
    const Cx h0 = freqz_s(num, den, 1000.0);
    Cx h1(1, 0);
    for (auto& [n, d] : secs) h1 = h1 * freqz_s(n, d, 1000.0);
    const double g = (h0 / h1).re;
    for (auto& c : secs[0].first) c *= g;
    return secs;
}

// ---- dbx 303C TYPE II card (PDF p32) -----------------------------------------------------------------
// Signal path (CONFIRMED values): input admittance [C6 -> R26] || [Cp -> R27] into the VCA virtual ground,
// output transimpedance R20 || C4 || (R19 + Cx). Record (the H949 input compressor): pin 3 strapped
// (Cp = C7 + C8), pin 5 open (Cx = C3). Playback (the expanders): pin 3 open, pin 5 strapped (Cx = C2 + C3).
namespace dbx {
constexpr double R26 = 100e3, R27 = 30.1e3, R20 = 100e3, R19 = 30.1e3, C6 = 0.33e-6, C7 = 68e-12, C8 = 3.3e-9, C2 = 3.3e-9,
                 C3 = 68e-12, C4 = 10e-12, R22 = 4.7e3, C10 = 3.3e-9, R29 = 15e3, R30 = 15e3, C11 = 3.3e-9, C9 = 330e-12,
                 C12 = 0.1e-6, R42 = 30.1e3, C13 = 0.012e-6, R41 = 3.01e3;
}
inline Section dbx_signal(bool record) {
    using namespace dbx;
    const double cp = record ? C7 + C8 : C7, cx = record ? C3 : C2 + C3;
    const Poly num_in{0.0, C6 + cp, C6 * cp * (R27 + R26)};
    const Poly den_in = pmul({1.0, C6 * R26}, {1.0, cp * R27});
    const Poly yf_num{1.0 / R20, C4 + cx * R19 / R20 + cx, C4 * cx * R19};
    return {pmul(num_in, {1.0, cx * R19}), pmul(den_in, yf_num)};
}
// Detector weighting into the RMS cell (scale irrelevant): the internal 3rd-order low-pass and the C12 -
// (R42 || C13) - R41 V-to-I network; the record card adds the H949's external Sallen-Key high-pass (2 x
// 0.1 uF, 2 x 100k) from the card output (HA931 sheet 1). Its loading of the card's input network is
// ignored (HYPOTHESIS-level approximation, about 0.6 dB mid-band).
inline std::vector<Section> dbx_detector(bool record) {
    using namespace dbx;
    const Poly dlp{1.0, (R29 + R30) * C9 + R22 * C10 + R22 * C9,
                   R29 * R30 * C9 * C11 + (R29 + R30) * C9 * R22 * C10 + R22 * C9 * R30 * C11, R29 * R30 * C9 * C11 * R22 * C10};
    const Poly yv_num{0.0, C12, C12 * R42 * C13};
    const Poly yv_den{1.0, R42 * C13 + C12 * R41 + C12 * R42, R42 * C13 * C12 * R41};
    std::vector<Section> secs{{{1.0}, dlp}, {yv_num, yv_den}};
    if (record) {
        const double r = 100e3, c = 0.1e-6;
        secs.insert(secs.begin(), Section{{0.0, 0.0, r * r * c * c}, {1.0, r * 2 * c, r * r * c * c}});
    }
    return secs;
}

// Behavioural dbx 303C: the exact linear networks above around an exponential VCA driven by an RMS detector.
//   record:   feedback compressor, VCA gain = (rms_w(out) / ref) ^ -1.0129 (OA2A gain 1 + 0.0129, sheet values)
//   playback: feed-forward expander, VCA gain = (rms_w(in) / ref) ^ +1
// The detector constant is taken as exactly the one that makes 2:1 / 1:2 (QA2's internals are not drawn:
// HYPOTHESIS). The RMS averaging time is set by C15 / R33, "select per spec", values not printed: tau is a
// PLACEHOLDER. ref comes from the alignment procedure (unit.hpp, calibrate).
struct DbxCard {
    bool record = true;
    Chain sig, det;
    double a = 0, expo = 1, ref = 1, ms = 0, gmax = 100, g = 1;
    void design(bool rec, double fs, double tau, double r, double gmax_db = 40.0) {
        record = rec;
        sig.design(to_sections(dbx_signal(rec).first, dbx_signal(rec).second), fs);
        std::vector<Section> d;
        for (auto& sec : dbx_detector(rec))
            for (auto& q : to_sections(sec.first, sec.second)) d.push_back(q);
        det.design(d, fs);
        det.gain = 1.0 / cabs(chain_response(dbx_detector(rec), 1000.0));   // weighting 0 dB at 1 kHz
        a = std::exp(-1.0 / (tau * fs));
        expo = rec ? -1.0129 : 1.0;
        ref = r;
        ms = 0;
        gmax = std::pow(10.0, gmax_db / 20);
        g = 1;
    }
    void clear() {
        sig.clear();
        det.clear();
        ms = 0;
        g = 1;
    }
    double gain_now() const {
        const double lvl = ms > 0 ? std::sqrt(ms) : 0.0;
        if (lvl <= 0.0) return record ? gmax : 1.0 / gmax;
        const double gg = std::pow(lvl / ref, expo);
        return std::min(gmax, std::max(1.0 / gmax, gg));
    }
    double operator()(double x) {
        const double v = sig(x);
        if (record) {
            const double gg = gain_now();   // the detector state from the previous output sample
            const double y = gg * v;
            const double w = det(y);
            ms = w * w + (ms - w * w) * a;
            g = gg;
            return y;
        }
        const double w = det(x);
        ms = w * w + (ms - w * w) * a;
        g = gain_now();
        return g * v;
    }
};

// The steady-state ref that maps a sine of x_peak at the card input to y_peak at its output.
inline double dbx_ref_for(bool record, double x_peak, double y_peak, double f = 1000.0) {
    const auto s = dbx_signal(record);
    const double h = cabs(freqz_s(s.first, s.second, f));
    const double g = y_peak / (h * x_peak);
    const double lvl = (record ? y_peak : x_peak) / std::sqrt(2.0);
    const double expo = record ? -1.0129 : 1.0;
    return lvl / std::pow(g, 1.0 / expo);
}

// ---- HP941 feedback summer and EQ (PDF p34) ------------------------------------------------------------
// Audio taper: fraction of resistance from the CCW end at rotation 0..1, `mid` at half rotation.
// HYPOTHESIS: the pots are marked LOG; the curve is not printed. 10 % at mid is the common A taper.
inline double a_taper(double rot, double mid = 0.1) {
    const double a = std::pow((1 - mid) / mid, 2.0);
    return (std::pow(a, rot) - 1) / (a - 1);
}
// MAIN FB / DLY FB: 10k linear pot (top = the output, bottom = ground), wiper into 10k at IC9A's virtual
// ground, 4.7k feedback (CONFIRMED values): the voltage gain to IC9A's output (inverting).
inline double fb_pot_gain(double x) { return -4.7e3 * x / (10e3 + 10e3 * x * (1 - x)); }

inline Cx cdet(std::vector<std::vector<Cx>> m) {
    const size_t n = m.size();
    Cx d(1, 0);
    for (size_t k = 0; k < n; k++) {
        size_t piv = k;
        for (size_t i = k + 1; i < n; i++)
            if (cabs(m[i][k]) > cabs(m[piv][k])) piv = i;
        if (cabs(m[piv][k]) == 0) return Cx(0, 0);
        if (piv != k) {
            std::swap(m[k], m[piv]);
            d = Cx(-d.re, -d.im);
        }
        d = d * m[k][k];
        for (size_t i = k + 1; i < n; i++) {
            const Cx f = m[i][k] / m[k][k];
            if (f.re != 0 || f.im != 0)
                for (size_t j = k; j < n; j++) m[i][j] = m[i][j] - f * m[k][j];
        }
    }
    return d;
}

struct Elem {
    int a, c;   // node indices; -1 = ground, -2 = the source
    bool cap;
    double v;
};
// Exact V(out) / V(src) of an R / C network as polynomials in s, by evaluating the nodal determinants on
// a circle in s / w0 and transforming back (the degree is at most the number of capacitors).
inline std::pair<Poly, Poly> nodal_poly(const std::vector<Elem>& elems, int nodes, int out, double w0 = 2 * kPi * 1000.0, int npts = 32) {
    std::vector<Cx> dn, nn;
    for (int i = 0; i < npts; i++) {
        const Cx z(std::cos(2 * kPi * i / npts), std::sin(2 * kPi * i / npts));
        const Cx s = w0 * z;
        std::vector<std::vector<Cx>> y(size_t(nodes), std::vector<Cx>(size_t(nodes), Cx(0, 0)));
        std::vector<Cx> b(size_t(nodes), Cx(0, 0));
        for (auto& e : elems) {
            const Cx g = e.cap ? e.v * s : Cx(1.0 / e.v, 0);
            const int ends[2][2] = {{e.a, e.c}, {e.c, e.a}};
            for (auto& pq : ends) {
                const int p = pq[0], q = pq[1];
                if (p < 0) continue;
                y[size_t(p)][size_t(p)] = y[size_t(p)][size_t(p)] + g;
                if (q >= 0) y[size_t(p)][size_t(q)] = y[size_t(p)][size_t(q)] - g;
                else if (q == -2) b[size_t(p)] = b[size_t(p)] + g;
            }
        }
        dn.push_back(cdet(y));
        auto yk = y;
        for (int r = 0; r < nodes; r++) yk[size_t(r)][size_t(out)] = b[size_t(r)];
        nn.push_back(cdet(yk));
    }
    auto coeffs = [&](const std::vector<Cx>& vals) {
        Poly oc;
        for (int j = 0; j < npts / 2; j++) {
            Cx acc(0, 0);
            for (int i = 0; i < npts; i++) acc = acc + vals[size_t(i)] * Cx(std::cos(-2 * kPi * i * j / npts), std::sin(-2 * kPi * i * j / npts));
            acc = acc / Cx(double(npts), 0);
            oc.push_back(acc.re / std::pow(w0, double(j)));
        }
        for (;;) {
            if (oc.size() <= 1) break;
            double mx = 0;
            for (size_t i = 0; i < oc.size(); i++) mx = std::max(mx, std::fabs(oc[i]) * std::pow(w0, double(i)));
            if (std::fabs(oc.back()) < 1e-12 * mx / std::pow(w0, double(oc.size() - 1))) oc.pop_back();
            else break;
        }
        return oc;
    };
    return {coeffs(nn), coeffs(dn)};
}

// EQ OUT / IC9A output for EQ LOW / EQ HIGH rotations 0 (CCW, cut) .. 1 (CW, boost). CW = wiper to the top
// (from the owner's manual: CCW cuts, CW boosts). Pot law a_taper from the CCW (bottom) end.
inline Section eq_network(double low_rot, double high_rot, double c_low = 0.033e-6) {
    const double eps = 1.0, P = 100e3;
    const double bl = 1.0 - a_taper(low_rot), th = 1.0 - a_taper(high_rot);
    enum { T, BLt, W1, BLb, M, TH, K, B, N };
    constexpr int G = -1, S = -2;
    const std::vector<Elem> e = {
        {S, T, true, 0.1e-6},        {T, BLt, false, 10e3},
        {BLt, W1, true, c_low},      {BLt, W1, false, std::max(eps, P * bl)},
        {W1, BLb, true, 0.33e-6},    {W1, BLb, false, std::max(eps, P * (1 - bl))},
        {BLb, G, false, 1e3},        {W1, M, false, 1e3},
        {T, TH, true, 0.015e-6},     {TH, K, false, 10e3},
        {K, M, false, 10e3},         {TH, M, false, std::max(eps, P * th)},
        {M, B, false, 1e3},          {M, B, false, std::max(eps, P * (1 - th))},
        {B, G, true, 0.1e-6},        {M, G, false, 1e3},
    };
    auto [num, den] = nodal_poly(e, N, M);
    // IC9B: -10k || 0.001 uF over the 1k from M: EQ OUT = -10 V(M) / (1 + s 1e-5)
    for (auto& c : num) c *= -10.0;
    return {num, pmul(den, {1.0, 1e-5})};
}

}  // namespace an
}  // namespace h949
