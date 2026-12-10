#include "panel_bake.hpp"
#include <algorithm>
#include <cmath>
#include <thread>

namespace kit {

namespace {

using E = PanelElement;
constexpr float kPi = 3.14159265358979f;

float hyp(float x, float y) { return std::sqrt(x * x + y * y); }
float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
float ss(float a, float b, float x) {   // smoothstep
    const float t = clamp01((x - a) / (b - a));
    return t * t * (3 - 2 * t);
}
// signed distance to a rounded rectangle (centre, half sizes, corner radius), all in mm
float sdRR(float x, float y, float cx, float cy, float hw, float hh, float r) {
    r = std::min(r, std::min(hw, hh));
    const float qx = std::abs(x - cx) - (hw - r), qy = std::abs(y - cy) - (hh - r);
    return hyp(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

struct Lut {
    float s2l[256];
    uint8_t l2s[4097];
    Lut() {
        for (int i = 0; i < 256; i++) {
            const float v = float(i) / 255.0f;
            s2l[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        for (int i = 0; i <= 4096; i++) {
            const float v = float(i) / 4096.0f;
            l2s[i] = uint8_t(std::lround(255.0f * (v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f)));
        }
    }
};
const Lut& lut() {
    static const Lut t;
    return t;
}
uint32_t toSrgb(float v) { return lut().l2s[v <= 0 ? 0 : v >= 1 ? 4096 : int(v * 4096.0f)]; }

// materials: specular strength and shininess for plastics; metals reflect a softbox instead (2 = spun)
// mSatin: bead-blasted or satin-chromed hardware (a toggle's nut and lever), lit like a light plastic with a broad sheen,
// as a mirror chrome facing away from the light would read black
enum Mat : uint8_t { mPanel, mHole, mBlack, mCream, mColour, mMetal, mSpun, mLens, mScrew, mGloss, mGlass, mSatin };
struct MatDef {
    float spec, shin;
    int metal;
};
constexpr MatDef kMat[] = {{0.02f, 40, 0}, {0, 1, 0},       {0.035f, 28, 0}, {0.05f, 24, 0},  {0.06f, 24, 0}, {0, 0, 1},
                           {0, 0, 2},      {0.35f, 140, 0}, {0, 0, 1},       {0.14f, 60, 0}, {0.25f, 220, 0}, {0.45f, 30, 0}};

struct V3 {
    float x, y, z;
};
V3 nrm(V3 v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return {v.x / l, v.y / l, v.z / l};
}
// toward the light (PanelBaker::Light: by default above and a little to the left); the softbox the metal
// reflects: straight above, tilted to the viewer
V3 lightDir(const PanelBaker::Light& l) {
    const float e = l.elevation * kPi / 180.0f, a = l.azimuth * kPi / 180.0f;
    return nrm({-std::sin(a) * std::cos(e), -std::cos(a) * std::cos(e), std::sin(e)});
}
const V3 kSB = nrm({0, -0.62f, 0.78f});
constexpr float kSpun[5] = {-0.26f, -0.13f, 0, 0.13f, 0.26f};   // a turned surface's normals tilt radially

float env(float nx, float ny, float nz) {   // the softbox seen in a mirror of normal n
    const float rx = 2 * nz * nx, ry = 2 * nz * ny, rz = 2 * nz * nz - 1;
    const float ca = std::max(0.0f, rx * kSB.x + ry * kSB.y + rz * kSB.z);
    const float c2 = ca * ca, c4 = c2 * c2, c12 = c4 * c4 * c4;
    return 0.05f + 1.1f * c12 + 0.16f * std::max(0.0f, -ry);
}

// brushed grain: long horizontal streaks plus a little speckle, about -1..1
std::vector<float> grain(int W, int H, float s) {
    std::vector<float> n(size_t(W) * size_t(H));
    uint64_t sd = 12345;
    auto rnd = [&] {
        sd = sd * 16807 % 2147483647;
        return float(double(sd) / 2147483647.0 * 2.0 - 1.0);
    };
    const int L = std::max(8, int(std::lround(4.7f * s)));
    std::vector<float> buf(size_t(W + L));
    const float k = std::sqrt(float(L)) / float(L);
    for (int y = 0; y < H; y++) {
        const float row = rnd();
        for (auto& b : buf) b = rnd();
        float acc = 0;
        for (int i = 0; i < L; i++) acc += buf[size_t(i)];
        for (int x = 0; x < W; x++) {
            n[size_t(y) * size_t(W) + size_t(x)] = 0.45f * row + 0.8f * acc * k + 0.2f * rnd();
            acc += buf[size_t(x + L)] - buf[size_t(x)];
        }
    }
    return n;
}

float dialStart(const E& e) { return (e.style & E::DialMask) == E::Dial300 ? -150.0f * kPi / 180.0f : -10.0f * kPi / 180.0f; }
float dialSpan(const E& e) { return (e.style & E::DialMask) == E::Dial300 ? 300.0f * kPi / 180.0f : 288.0f * kPi / 180.0f; }

struct KeyShape {
    float H, rad, bev, dish;
    uint32_t col;
    uint8_t m;
};
KeyShape keyShape(const E& e) {
    const float hh = e.h / 2 - 0.25f;
    switch (e.style) {
    case E::KeypadCream: return {3.2f, 0.9f, 0.9f, 0.35f, 0xe9e2c3, mCream};
    case E::LightSquare: return {2.8f, 0.6f, 0.6f, 0, 0xdcdcd8, mCream};
    case E::ColourSquare: return {2.8f, 0.6f, 0.55f, 0, e.colour ? e.colour : 0xdcdcd8, mColour};
    case E::DarkRound: return {2.4f, 0.9f * hh, 0.75f * hh, 0, 0x1e1c1c, mGloss};
    default: return {2.2f, 0.6f, 0.55f, 0, 0x222222, mBlack};
    }
}

// switch kinds: a slide switch (styles 2, 3) or a bat toggle thrown up / down (0, 1) or sideways (4, 5)
bool slideSwitch(const E& e) { return e.style == 2 || e.style == 3; }
bool sideways(const E& e) { return e.style >= 4; }

// a bat toggle as the panel shows it, in mm: a hex nut, the threaded bushing through it, and the chrome lever
// leaning out of the bushing toward its throw, flaring to its rounded end
struct Bat {
    float S;          // across the throw: the element's short side
    float F, nutT;    // the nut across its flats, and its height
    float Rb, bushT;  // the bushing's radius and the height of its top
    float Rh;         // the hole the lever comes out of
    float z0, Lp, Lz; // the lever's pivot height, and how far it reaches across the panel and out of it
    float r0, r1;     // its radius at the bushing and at its end
};
Bat bat(const E& e) {
    Bat b;
    b.S = sideways(e) ? e.h : e.w;
    const float along = sideways(e) ? e.w : e.h, lever = 0.7f * along, tilt = 25.0f * kPi / 180.0f;
    b.F = 0.95f * b.S, b.nutT = 1.1f;
    b.Rb = 0.36f * b.S, b.bushT = 2.7f;
    b.Rh = 0.42f * b.Rb;
    b.z0 = 2.2f, b.Lp = lever * std::sin(tilt), b.Lz = lever * std::cos(tilt);
    b.r0 = 0.11f * b.S, b.r1 = 0.2f * b.S;
    return b;
}

// the highest a moving part rises in any state (mm): how far the shadow march must look
float partTop(const E& e) {
    switch (e.kind) {
    case E::Key: return e.style == E::Printed ? 0.0f : keyShape(e).H + 0.65f;
    case E::Pot: return std::clamp(0.84f * (std::min(e.w, e.h) / 2 - 0.2f), 3.0f, 8.5f);
    case E::Encoder: return std::clamp(0.8f * std::min(e.w, e.h) / 2.2f, 3.0f, 8.0f);
    case E::Switch: {
        if (slideSwitch(e)) return 1.4f;
        const Bat b = bat(e);
        return b.z0 + b.Lz + b.r1;
    }
    case E::Fader: return std::clamp(0.5f * std::min(e.w, e.h), 2.5f, 6.0f);
    default: return 0.0f;
    }
}

}  // namespace

PanelBaker::Al lin(uint32_t c) {
    const auto& t = lut();
    return {t.s2l[c >> 16 & 255], t.s2l[c >> 8 & 255], t.s2l[c & 255]};
}
PanelBaker::Al mix(PanelBaker::Al a, PanelBaker::Al b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

int PanelBaker::keyOf(int led) const { return led >= 0 && led < int(keyOf_.size()) ? keyOf_[size_t(led)] : -1; }

float PanelBaker::cov(float d) const { return clamp01(0.5f - d * s_); }

PanelBaker::Rect PanelBaker::toPx(float x0, float y0, float x1, float y1, int pad) const {
    Rect r{int(std::floor(x0 * s_)) - pad, int(std::floor(y0 * s_)) - pad, int(std::ceil(x1 * s_)) + 1 + pad, int(std::ceil(y1 * s_)) + 1 + pad};
    r.x0 = std::max(0, r.x0), r.y0 = std::max(0, r.y0), r.x1 = std::min(W_, r.x1), r.y1 = std::min(H_, r.y1);
    return r;
}

template <class F> void PanelBaker::box(float x0, float y0, float x1, float y1, F&& fn) {
    const int X0 = std::max(clip_.x0, int(std::floor(x0 * s_))), X1 = std::min(clip_.x1 - 1, int(std::ceil(x1 * s_)));
    const int Y0 = std::max(clip_.y0, int(std::floor(y0 * s_))), Y1 = std::min(clip_.y1 - 1, int(std::ceil(y1 * s_)));
    for (int Y = Y0; Y <= Y1; Y++)
        for (int X = X0; X <= X1; X++) fn((float(X) + 0.5f) / s_, (float(Y) + 0.5f) / s_, size_t(Y) * size_t(W_) + size_t(X), X, Y);
}

PanelBaker::Al PanelBaker::albedo(size_t i) const { return {al_[3 * i] / 65535.0f, al_[3 * i + 1] / 65535.0f, al_[3 * i + 2] / 65535.0f}; }

void PanelBaker::put(size_t i, float h, Al a, uint8_t m, float c) {
    h_[i] = h_[i] * (1 - c) + h * c;
    const Al o = albedo(i);
    auto q = [](float v) { return uint16_t(clamp01(v) * 65535.0f + 0.5f); };
    al_[3 * i] = q(o.r + (a.r - o.r) * c);
    al_[3 * i + 1] = q(o.g + (a.g - o.g) * c);
    al_[3 * i + 2] = q(o.b + (a.b - o.b) * c);
    if (c > 0.5f) mt_[i] = m;
}

void PanelBaker::set(int element, float v) {
    if (element >= 0 && element < int(want_.size())) want_[size_t(element)] = v;
}

void PanelBaker::bake(const PanelLayout& L, int w, int h, const uint32_t* print, const uint32_t* caps) {
    const bool same = L_ == &L && want_.size() == L.elements.size();
    L_ = &L;
    W_ = std::max(1, w), H_ = std::max(1, h);
    s_ = float(W_) / std::max(1.0f, L.width);
    const size_t N = size_t(W_) * size_t(H_);
    if (!same) want_.assign(L.elements.size(), 0.0f);
    h_.assign(N, 0.0f);
    al_.assign(3 * N, 0);
    mt_.assign(N, mPanel);
    rd_.assign(2 * N, 0);
    caps_.assign(N, 0);
    if (caps) std::copy(caps, caps + N, caps_.begin());
    out_.assign(N, 0xff000000);
    clip_ = {0, 0, W_, H_};

    // the face, with a fine grain, and the print on it
    const auto& t = lut();
    const Al face = lin(L.face), outside = lin(0x0a0a0a);
    const auto nz = grain(W_, H_, s_);
    const float hw = L.width / 2, hh = L.height / 2;
    // the grain shows less on a light face: brushed aluminium's streaks are faint beside a dark anodising's
    const float amt = 0.12f - 0.07f * (0.2126f * float(L.face >> 16 & 255) + 0.7152f * float(L.face >> 8 & 255) + 0.0722f * float(L.face & 255)) / 255.0f;
    box(0, 0, L.width, L.height, [&](float x, float y, size_t i, int, int) {
        const float k = 1 + amt * nz[i];
        Al a{face.r * k, face.g * k, face.b * k};
        if (print && print[i] >> 24) {
            const uint32_t p = print[i];
            const float al = float(p >> 24) / 255.0f;
            auto un = [&](int sh) { return t.s2l[std::min(255, int(std::lround(float(p >> sh & 255) / al)))]; };
            a = mix(a, {un(16), un(8), un(0)}, al);
        }
        const float c = clamp01(0.5f + sdRR(x, y, hw, hh, hw, hh, 0.8f) * s_);   // outside the face's rounded corners
        put(i, 0.0f, a, mPanel, 1.0f);
        if (c > 0) put(i, -1.0f, outside, mHole, c);
    });

    // the parts that never move, and the moving parts' state-independent footprints
    partOf_.assign(L.elements.size(), -1);
    keyOf_.assign(L.elements.size(), -1);
    for (size_t j = 0; j < L.elements.size(); j++) {   // an LED whose centre is on a key moves with it (as kit_panel draws it)
        const E& l = L.elements[j];
        if (l.kind != E::Led) continue;
        const float cx = l.x + l.w / 2, cy = l.y + l.h / 2;
        for (size_t k = 0; k < L.elements.size(); k++) {
            const E& e = L.elements[k];
            if (e.kind == E::Key && cx > e.x && cx < e.x + e.w && cy > e.y && cy < e.y + e.h) keyOf_[j] = int(k);
        }
    }
    std::vector<Part> old = std::move(parts_);
    parts_.clear();
    for (size_t k = 0; k < L.elements.size(); k++) {
        const E& e = L.elements[k];
        drawStatic(e, int(k));
        Part p;
        p.el = int(k);
        const float cx = e.x + e.w / 2, cy = e.y + e.h / 2;
        switch (e.kind) {
        case E::Key: p.foot = toPx(e.x, e.y, e.x + e.w, e.y + e.h + kPressMm, 2); break;
        case E::Pot:
        case E::Encoder: {
            const float R = std::min(e.w, e.h) / 2;
            p.foot = toPx(cx - R, cy - R, cx + R, cy + R, 2);
            break;
        }
        case E::Switch:
            if (slideSwitch(e)) {
                p.foot = toPx(e.x, e.y, e.x + e.w, e.y + e.h, 2);
            } else {   // the lever either way
                const Bat b = bat(e);
                const float a = b.Lp + b.r1 + 0.3f, c = b.r1 + 0.3f;
                p.foot = sideways(e) ? toPx(cx - a, cy - c, cx + a, cy + c, 2) : toPx(cx - c, cy - a, cx + c, cy + a, 2);
            }
            break;
        case E::Fader: p.foot = toPx(e.x, e.y, e.x + e.w, e.y + e.h, 2); break;
        default: continue;
        }
        partOf_[k] = int(parts_.size());
        parts_.push_back(p);
    }
    hS_ = h_, alS_ = al_, mtS_ = mt_;
    maxH_ = 0;   // the highest anything gets in any state, so a part's state never changes how far the march looks
    for (float v : hS_) maxH_ = std::max(maxH_, v);
    for (auto& p : parts_) maxH_ = std::max(maxH_, partTop(L.elements[size_t(p.el)]));
    maxH_ += 0.3f;
    for (auto& p : parts_) {
        p.shown = want_[size_t(p.el)];
        drawPart(p);
    }
    shade({0, 0, W_, H_});
}

void PanelBaker::restoreStatic(const Rect& r) {
    for (int y = r.y0; y < r.y1; y++) {
        const size_t a = size_t(y) * size_t(W_) + size_t(r.x0), b = size_t(y) * size_t(W_) + size_t(r.x1);
        std::copy(hS_.begin() + long(a), hS_.begin() + long(b), h_.begin() + long(a));
        std::copy(alS_.begin() + long(3 * a), alS_.begin() + long(3 * b), al_.begin() + long(3 * a));
        std::copy(mtS_.begin() + long(a), mtS_.begin() + long(b), mt_.begin() + long(a));
        std::fill(rd_.begin() + long(2 * a), rd_.begin() + long(2 * b), int8_t(0));
    }
}

PanelBaker::Rect PanelBaker::update() {
    if (!baked()) return {};
    Rect R{W_, H_, 0, 0};
    for (auto& p : parts_)
        if (want_[size_t(p.el)] != p.shown && !p.foot.empty()) {
            R.x0 = std::min(R.x0, p.foot.x0), R.y0 = std::min(R.y0, p.foot.y0);
            R.x1 = std::max(R.x1, p.foot.x1), R.y1 = std::max(R.y1, p.foot.y1);
        }
    if (R.empty()) {
        for (auto& p : parts_) p.shown = want_[size_t(p.el)];
        return {};
    }
    restoreStatic(R);
    clip_ = R;
    for (auto& p : parts_) {
        p.shown = want_[size_t(p.el)];
        const Rect& f = p.foot;
        if (f.x0 < R.x1 && f.x1 > R.x0 && f.y0 < R.y1 && f.y1 > R.y0) drawPart(p);
    }
    clip_ = {0, 0, W_, H_};
    // what changed casts shadows away from the light, and its occlusion reaches a blur's width
    const int ao = 2 * std::max(2, int(std::lround(light_.aoMm * s_))) + 2;
    const V3 kL = lightDir(light_);
    const float lxy = hyp(kL.x, kL.y), reach = maxH_ / (kL.z / lxy) * s_;
    const int ex = int(std::ceil(-kL.x / lxy * reach)), ey = int(std::ceil(-kL.y / lxy * reach));
    Rect S{R.x0 - ao - std::max(0, -ex), R.y0 - ao - std::max(0, -ey), R.x1 + ao + std::max(0, ex), R.y1 + ao + std::max(0, ey)};
    S.x0 = std::max(0, S.x0), S.y0 = std::max(0, S.y0), S.x1 = std::min(W_, S.x1), S.y1 = std::min(H_, S.y1);
    shade(S);
    return S;
}

void PanelBaker::drawPart(const Part& p) {
    const E& e = L_->elements[size_t(p.el)];
    switch (e.kind) {
    case E::Key: drawKey(e, p.el, p.shown > 0.5f); break;
    case E::Pot: drawPot(e, p.shown); break;
    case E::Encoder: drawEncoder(e, p.shown); break;
    case E::Switch: drawSwitch(e, p.shown > 0.5f); break;
    case E::Fader: drawFader(e, p.shown); break;
    default: break;
    }
}

// ---- the parts that never move ----

void PanelBaker::drawStatic(const E& e, int index) {
    const Al hole = lin(0x050505);
    const float cx = e.x + e.w / 2, cy = e.y + e.h / 2, hw = e.w / 2, hh = e.h / 2;
    switch (e.kind) {
    case E::Hole:
        if (e.style == 0) {   // a slot
            box(e.x, e.y, e.x + e.w, e.y + e.h, [&](float x, float y, size_t i, int, int) {
                const float d = sdRR(x, y, cx, cy, hw, hh, hh), c = cov(d);
                if (c > 0) put(i, -1.2f * ss(0, 0.15f, -d), hole, mHole, c);
            });
        } else {   // a screw: a low dome with a hex socket
            const float R = hw, ri = R * 0.42f * std::cos(kPi / 6);
            const Al sc = lin(0x5c5c5a);
            box(cx - R, cy - R, cx + R, cy + R, [&](float x, float y, size_t i, int, int) {
                const float dx = x - cx, dy = y - cy, r = hyp(dx, dy), c = cov(r - R);
                if (c <= 0) return;
                float h = std::min(0.7f, 0.35f * R) * std::sqrt(std::max(0.0f, 1 - (r / R) * (r / R)));
                float hx = 0;
                for (float an : {0.0f, kPi / 3, 2 * kPi / 3}) hx = std::max(hx, std::abs(dx * std::cos(an) + dy * std::sin(an)));
                if (hx < ri) put(i, h - 0.5f, hole, mHole, c);
                else put(i, h, sc, mScrew, c);
            });
        }
        break;
    case E::Frame:
        if (e.style == 2) {   // a plate set into the face: the face round it stands proud, its lip rounded
            const float rad = e.size > 0 ? e.size : 0.5f;
            box(0, 0, L_->width, L_->height, [&](float x, float y, size_t i, int, int) {
                if (h_[i] < -0.5f) return;   // past the face's rounded corners
                h_[i] += kSunkMm * ss(0, 0.7f, sdRR(x, y, cx, cy, hw, hh, rad));
            });
        }
        break;
    case E::Window:
    case E::Pixels: {   // a cutout with the glass set back in it; the cutout's lower wall catches the light
        const bool lcd = e.kind == E::Pixels;
        const uint32_t tint = lcd ? (e.style ? uint32_t(e.style) : 0xff9ccc3c) : (e.colour ? e.colour : 0xff2a0a0a);
        const float rad = !lcd && e.style == 1 ? hh : 0.15f, bw = 0.6f, depth = 0.6f;
        const Al glass = lin(tint);
        const Al t = lin(tint & 0xffffff);
        const Al wall = lcd ? lin(0x111111) : Al{t.r * 0.18f, t.g * 0.18f, t.b * 0.18f};   // JUCE's darker(0.8) in light
        box(e.x - bw, e.y - bw, e.x + e.w + bw, e.y + e.h + bw, [&](float x, float y, size_t i, int, int) {
            const float dout = sdRR(x, y, cx, cy, hw + bw, hh + bw, rad + bw), co = cov(dout);
            if (co <= 0) return;
            put(i, -depth * ss(0, bw, -dout), wall, mBlack, co);
            const float ci = cov(sdRR(x, y, cx, cy, hw, hh, rad));
            if (ci > 0) put(i, -depth, glass, mGlass, ci);
        });
        break;
    }
    case E::Led:
        if (keyOf(index) < 0) drawLens(e, 0, 0, false);
        break;
    case E::Key:
        if (e.style != E::Printed) {   // the hole the cap moves in
            const KeyShape k = keyShape(e);
            const float chw = hw - 0.25f, chh = hh - 0.25f, rad = std::min(k.rad, std::min(chw, chh)) + 0.35f;
            box(e.x - 0.2f, e.y - 0.2f, e.x + e.w + 0.2f, e.y + e.h + 0.2f, [&](float x, float y, size_t i, int, int) {
                const float d = sdRR(x, y, cx, cy, chw + 0.35f, chh + 0.35f, rad), c = cov(d);
                if (c > 0) put(i, -1.4f * ss(0, 0.12f, -d), hole, mHole, c);
            });
        }
        break;
    case E::Switch:
        if (slideSwitch(e)) {   // a slide switch's slot
            box(e.x, e.y, e.x + e.w, e.y + e.h, [&](float x, float y, size_t i, int, int) {
                const float d = sdRR(x, y, cx, cy, hw, hh, 0.3f), c = cov(d);
                if (c > 0) put(i, -0.9f * ss(0, 0.2f, -d), hole, mHole, c);
            });
        } else {   // a toggle's hex nut (its top edges chamfered), the plated bushing through it and the lever's hole
            const Bat b = bat(e);
            const float hf = b.F / 2, R = hf / std::cos(kPi / 6);
            const Al nut = lin(0xc2c2bc), bush = lin(0xb4b4b0);
            box(cx - R, cy - R, cx + R, cy + R, [&](float x, float y, size_t i, int, int) {
                const float dx = x - cx, dy = y - cy, r = hyp(dx, dy);
                float hx = 0;
                for (float an : {kPi / 6, kPi / 2, 5 * kPi / 6}) hx = std::max(hx, std::abs(dx * std::cos(an) + dy * std::sin(an)));
                const float dn = hx - hf, cn = cov(dn);
                if (cn > 0) put(i, b.nutT - std::max(0.0f, dn + 0.35f), nut, mSatin, cn);
                const float db = r - b.Rb, cb = cov(db);
                if (cb > 0) put(i, b.bushT - std::max(0.0f, db + 0.3f) - (db > -0.6f && std::sin(r * 28.0f) > 0 ? 0.05f : 0.0f), bush, mScrew, cb);
                const float ch = cov(r - b.Rh);
                if (ch > 0) put(i, b.bushT - 1.2f, hole, mHole, ch);
            });
        }
        break;
    case E::Fader: {   // the slot the cap rides in
        const bool vert = e.h > e.w;
        const float shortS = vert ? e.w : e.h, capLen = shortS * 0.75f, sw = std::max(0.6f, shortS * 0.09f) / 2;
        const float len = (vert ? e.h : e.w) - capLen + capLen * 0.4f;
        const float shw = vert ? sw : len / 2, shh = vert ? len / 2 : sw;
        box(cx - shw, cy - shh, cx + shw, cy + shh, [&](float x, float y, size_t i, int, int) {
            const float d = sdRR(x, y, cx, cy, shw, shh, sw), c = cov(d);
            if (c > 0) put(i, -1.5f * ss(0, 0.15f, -d), hole, mHole, c);
        });
        break;
    }
    default: break;
    }
}

// an LED's lens: round (a dome in a dark bezel) or a bar; drawn unlit, as the front end draws it lit
void PanelBaker::drawLens(const E& l, float oy, float base, bool onKey) {
    if (l.style == E::LedHidden) return;   // a lamp behind the panel: nothing shows until it lights
    const uint32_t col = l.colour ? l.colour : 0xffff2a1a;
    const Al lens = l.style == E::LedClear ? lin(0x5e5e5a) : mix(lin(col), lin(0x0e0c0c), 0.85f);
    const Al bez = lin(onKey ? 0x1a0000 : 0x090909);
    const float cx = l.x + l.w / 2, cy = l.y + l.h / 2 + oy;
    if (l.style == E::LedBar) {
        const float hw = l.w / 2, hh = l.h / 2, b = onKey ? 0.2f : 0.25f;
        box(l.x - b, l.y + oy - b, l.x + l.w + b, l.y + l.h + oy + b, [&](float x, float y, size_t i, int, int) {
            const float d = sdRR(x, y, cx, cy, hw, hh, 0.25f), cb = cov(d - b);
            if (cb > 0) put(i, base + 0.1f, bez, mBlack, cb);
            const float c = cov(d);
            if (c > 0) put(i, base + 0.1f + 0.3f * ss(0, 0.4f, -d), lens, mLens, c);
        });
        return;
    }
    const float R = l.w / 2, b = onKey ? 0.25f : 0.35f, dome = std::min(onKey ? 0.4f : 0.6f, 0.45f * R);
    box(cx - R - b, cy - R - b, cx + R + b, cy + R + b, [&](float x, float y, size_t i, int, int) {
        const float r = hyp(x - cx, y - cy), cb = cov(r - R - b);
        if (cb > 0) put(i, base + 0.25f, bez, mBlack, cb);
        const float c = cov(r - R);
        if (c > 0) put(i, base + 0.25f + dome * std::sqrt(std::max(0.0f, 1 - (r / R) * (r / R))), lens, mLens, c);
    });
}

// ---- the moving parts ----

void PanelBaker::drawKey(const E& e, int index, bool down) {
    const auto& t = lut();
    const float cx = e.x + e.w / 2;
    if (e.style == E::Printed) {   // a membrane key: pressing dents it a little; its legend is print
        const float hw = e.w / 2, hh = e.h / 2, cy = e.y + hh;
        box(e.x, e.y, e.x + e.w, e.y + e.h, [&](float x, float y, size_t i, int, int) {
            const float d = sdRR(x, y, cx, cy, hw, hh, 0.5f), c = cov(d);
            if (c <= 0) return;
            Al a = albedo(i);
            if (caps_[i] >> 24) {
                const uint32_t p = caps_[i];
                const float al = float(p >> 24) / 255.0f;
                auto un = [&](int sh) { return t.s2l[std::min(255, int(std::lround(float(p >> sh & 255) / al)))]; };
                a = mix(a, {un(16), un(8), un(0)}, al);
            }
            if (down) a = {a.r * 0.6f, a.g * 0.6f, a.b * 0.6f};
            put(i, h_[i] - (down ? 0.25f * ss(0, 0.8f, -d) : 0.0f), a, mt_[i], c);
        });
        return;
    }
    const KeyShape k = keyShape(e);
    const float Ht = down ? std::max(0.5f, k.H - 1.2f) : k.H, oy = down ? kPressMm : 0.0f;
    const float hw = e.w / 2 - 0.25f, hh = e.h / 2 - 0.25f, cy = e.y + e.h / 2 + oy;
    const float rad = std::min(k.rad, std::min(hw, hh)), bev = std::min(k.bev, 0.45f * std::min(hw, hh));
    const int dyPx = int(std::lround(oy * s_));
    const Al cap = lin(k.col);
    box(cx - hw, cy - hh, cx + hw, cy + hh, [&](float x, float y, size_t i, int X, int Y) {
        const float dc = sdRR(x, y, cx, cy, hw, hh, rad), cc = cov(dc);
        if (cc <= 0) return;
        float top = Ht * ss(0, bev, -dc);
        if (k.dish > 0) {   // the keypad's caps are dished
            const float u = (x - cx) / hw, v = (y - cy) / hh;
            top -= k.dish * std::max(0.0f, 1 - u * u - v * v) * ss(0, bev, -dc);
        }
        Al a = cap;
        if (const int ys = Y - dyPx; ys >= 0 && ys < H_) {   // the legend rides on the cap
            const uint32_t p = caps_[size_t(ys) * size_t(W_) + size_t(X)];
            if (p >> 24) {
                const float al = float(p >> 24) / 255.0f;
                auto un = [&](int sh) { return t.s2l[std::min(255, int(std::lround(float(p >> sh & 255) / al)))]; };
                a = mix(a, {un(16), un(8), un(0)}, al);
            }
        }
        put(i, top, a, k.m, cc);
    });
    for (size_t j = 0; j < keyOf_.size(); j++)
        if (keyOf_[j] == index) drawLens(L_->elements[j], oy, Ht, true);
}

void PanelBaker::drawPot(const E& e, float p) {
    const float cx = e.x + e.w / 2, cy = e.y + e.h / 2, R = std::min(e.w, e.h) / 2 - 0.2f;
    const float a = dialStart(e) + clamp01(p) * dialSpan(e), ps = std::sin(a), pc = -std::cos(a);
    const float H = std::clamp(0.84f * R, 3.0f, 8.5f);
    const bool spun = (e.style & E::PotSpun) != 0, coloured = !spun && e.colour != 0;
    const Al black = lin(0x161616), silver = lin(0xc8c8c4), alu = lin(0xd6d6d2), groove = lin(0x141416);
    const Al capCol = coloured ? lin(e.colour) : alu;
    const float capLum = coloured ? 0.2126f * capCol.r + 0.7152f * capCol.g + 0.0722f * capCol.b : 0;
    const Al line = spun ? lin(0xf8f8f4) : capLum > 0.35f ? lin(0x2a2a2a) : lin(0xf4f4f0);
    // the skirt: knurled black (spun, coloured) or silver; the cap on it
    const int ridges = spun ? 60 : 48;
    const bool wide = coloured && (e.style & E::PotWideCap) != 0;
    const float capR = spun ? 0.9f * R : wide ? 0.88f * R : coloured ? 0.76f * R : 0.68f * R, knurl = std::max(0.12f, 0.028f * R);
    const float chamfer = std::max(0.25f, 0.08f * R), skirtH = spun ? 0.8f * H : 0.84f * H;
    box(cx - R, cy - R, cx + R, cy + R, [&](float x, float y, size_t i, int, int) {
        const float dx = x - cx, dy = y - cy, r = hyp(dx, dy);
        const float Rk = R - knurl * (0.5f + 0.5f * std::cos(float(ridges) * (std::atan2(dx, -dy) - a)));
        const float c = cov(r - Rk);
        if (c <= 0) return;
        float h;
        Al col;
        uint8_t m;
        const float along = dx * ps + dy * pc, across = std::abs(dx * pc - dy * ps);
        if (r < capR) {
            h = H - chamfer * ss(capR - chamfer, capR, r);
            col = capCol;
            m = coloured ? mColour : mSpun;
            if (m == mSpun) rd_[2 * i] = int8_t(std::lround(127 * dx / std::max(r, 1e-4f))), rd_[2 * i + 1] = int8_t(std::lround(127 * dy / std::max(r, 1e-4f)));
            if (spun || coloured) {   // a painted pointer line
                const float from = coloured ? 0.1f * R : 0.0f, to = spun ? 0.86f * R : capR - 0.04f * R, wd = 0.045f * R;
                const float cl = clamp01(0.5f - (across - wd) * s_) * ss(from - 0.1f, from, along) * (1 - ss(to, to + 0.1f, along));
                if (cl > 0) col = mix(col, line, cl), m = cl > 0.5f ? mCream : m;
            } else {   // the silver cap's pointer is a groove
                const float wd = 0.0425f * R;
                if (along > R * 0.08f && along < capR - 0.6f * chamfer && across < wd) {
                    const float gv = ss(wd, wd * 0.6f, across);
                    h -= 0.3f * gv;
                    if (gv > 0.5f) col = groove, m = mBlack;
                }
            }
        } else {
            h = skirtH * (1 - ss(Rk - std::max(0.3f, 0.094f * R), Rk, r));
            col = spun || coloured ? black : silver;
            m = spun || coloured ? mBlack : mMetal;
        }
        put(i, h, col, m, c);
    });
}

void PanelBaker::drawEncoder(const E& e, float turns) {
    const float cx = e.x + e.w / 2, cy = e.y + e.h / 2, R = std::min(e.w, e.h) / 2.2f;
    const float a = turns * 2 * kPi, H = std::clamp(0.8f * R, 3.0f, 8.0f);
    const Al col = lin(e.colour ? e.colour : 0x1c1c1c), dark = lin(0x1c1c1c), alu = lin(0xd6d6d2), white = lin(0xe8e8e4);
    if (e.style & E::EncoderDimple) {   // a smooth dome, its finger dimple going round
        const float da = a - kPi * 0.58f, dcx = cx + std::sin(da) * 0.42f * R, dcy = cy - std::cos(da) * 0.42f * R, dr = 0.38f * R;
        box(cx - R, cy - R, cx + R, cy + R, [&](float x, float y, size_t i, int, int) {
            const float r = hyp(x - cx, y - cy), c = cov(r - R);
            if (c <= 0) return;
            float h = H * (0.72f + 0.28f * std::sqrt(std::max(0.0f, 1 - (r / R) * (r / R)))) * ss(0, std::max(0.3f, 0.06f * R), R - r);
            const float rd = hyp(x - dcx, y - dcy);
            if (rd < dr) h -= 0.08f * R * (1 - (rd / dr) * (rd / dr));
            put(i, h, col, mGloss, c);
        });
        return;
    }
    const bool spun = e.style & E::EncoderSpun, flat = e.style & E::EncoderFlat;
    const int ridges = spun ? 120 : flat ? 20 : 36;
    const float topR = spun ? 0.944f * R : flat ? 0.78f * R : 0.0f, knurl = std::max(0.1f, (spun ? 0.015f : 0.03f) * R);
    box(cx - R, cy - R, cx + R, cy + R, [&](float x, float y, size_t i, int, int) {
        const float dx = x - cx, dy = y - cy, r = hyp(dx, dy);
        const float ph = std::cos(float(ridges) * (std::atan2(dx, -dy) - a));
        const float Rk = R - knurl * (flat ? float(ph > 0.8f) * 3 : 0.5f + 0.5f * ph);
        const float c = cov(r - Rk);
        if (c <= 0) return;
        if (r < topR) {   // the cap
            const float h = H - std::max(0.2f, 0.05f * R) * ss(topR - std::max(0.2f, 0.05f * R), topR, r);
            if (spun) {
                rd_[2 * i] = int8_t(std::lround(127 * dx / std::max(r, 1e-4f))), rd_[2 * i + 1] = int8_t(std::lround(127 * dy / std::max(r, 1e-4f)));
                put(i, h, alu, mSpun, c);
            } else {
                put(i, h, col, mBlack, c);
            }
            return;
        }
        float h = (topR > 0 ? 0.88f : 1.0f) * H * (1 - ss(Rk - std::max(0.3f, 0.08f * R), Rk, r));
        Al cl = spun || flat ? dark : col;
        uint8_t m = mBlack;
        if (!spun && !flat) {   // the plain knob's pointer line
            const float ps = std::sin(a), pc = -std::cos(a), along = dx * ps + dy * pc, across = std::abs(dx * pc - dy * ps);
            const float l = clamp01(0.5f - (across - 0.05f * R) * s_) * ss(0.34f * R, 0.36f * R, along) * (1 - ss(0.76f * R, 0.78f * R, along));
            if (l > 0) cl = mix(cl, white, l), m = l > 0.5f ? mCream : m;
        }
        put(i, h, cl, m, c);
    });
}

void PanelBaker::drawSwitch(const E& e, bool on) {
    const float cx = e.x + e.w / 2, cy = e.y + e.h / 2;
    if (slideSwitch(e)) {   // the ribbed slider at one end of its slot
        const bool left = on == (e.style == 2);
        const float sw = e.w * 0.52f, hw = sw / 2, hh = e.h * 0.45f, kx = left ? e.x + hw : e.x + e.w - hw;
        const Al col = lin(0x2a2b2e);
        box(kx - hw, cy - hh, kx + hw, cy + hh, [&](float x, float y, size_t i, int, int) {
            const float d = sdRR(x, y, kx, cy, hw, hh, 0.25f), c = cov(d);
            if (c <= 0) return;
            float h = 1.4f * ss(0, 0.25f, -d);
            const float u = (x - (kx - hw)) / sw * 7.0f, f = u - std::round(u);
            if (u > 0.5f && u < 6.5f && std::abs(y - cy) < hh * 0.7f) h -= 0.25f * ss(0.18f, 0.06f, std::abs(f));
            put(i, h, col, mBlack, c);
        });
        return;
    }
    // the bat lever: a sweep of spheres from the bushing's hole, leaning out toward the throw and flaring to its
    // rounded end. Seen from the front it is short; it stands well proud, so it throws a long shadow
    const Bat b = bat(e);
    const bool side = sideways(e), fwd = side ? on == (e.style == 4) : on == (e.style == 1);   // thrown up / right
    const float ux = side ? (fwd ? 1.0f : -1.0f) : 0.0f, uy = side ? 0.0f : (fwd ? -1.0f : 1.0f);
    constexpr int N = 28;
    float sx[N + 1], sy[N + 1], sz[N + 1], sr[N + 1];
    for (int k = 0; k <= N; k++) {
        const float t = float(k) / N;
        sx[k] = cx + ux * b.Lp * t, sy[k] = cy + uy * b.Lp * t, sz[k] = b.z0 + b.Lz * t;
        sr[k] = b.r0 + (b.r1 - b.r0) * std::pow(t, 1.6f);
    }
    const Al chrome = lin(0xe2e2de);
    const float ex = cx + ux * b.Lp, ey = cy + uy * b.Lp;
    box(std::min(cx, ex) - b.r1, std::min(cy, ey) - b.r1, std::max(cx, ex) + b.r1, std::max(cy, ey) + b.r1,
        [&](float x, float y, size_t i, int, int) {
            float h = -1e9f, dmin = 1e9f, edge = 0;
            for (int k = 0; k <= N; k++) {
                const float dx = x - sx[k], dy = y - sy[k], d2 = dx * dx + dy * dy, rr = sr[k] * sr[k];
                if (d2 < rr) h = std::max(h, sz[k] + std::sqrt(rr - d2));
                const float g = std::sqrt(d2) - sr[k];
                if (g < dmin) dmin = g, edge = sz[k];   // the silhouette is the nearest sphere's equator
            }
            const float c = cov(dmin);
            if (c > 0) put(i, h > -1e8f ? h : edge, chrome, mMetal, c);
        });
}

void PanelBaker::drawFader(const E& e, float p) {
    const bool vert = e.h > e.w;
    const float shortS = vert ? e.w : e.h, capLen = shortS * 0.75f;
    const float cx = vert ? e.x + e.w / 2 : e.x + capLen / 2 + clamp01(p) * (e.w - capLen);
    const float cy = vert ? e.y + e.h - capLen / 2 - clamp01(p) * (e.h - capLen) : e.y + e.h / 2;
    const float hw = vert ? shortS / 2 : capLen / 2, hh = vert ? capLen / 2 : shortS / 2, H = std::clamp(0.5f * shortS, 2.5f, 6.0f);
    const Al col = lin(0x2a2a2a);
    box(cx - hw, cy - hh, cx + hw, cy + hh, [&](float x, float y, size_t i, int, int) {
        const float d = sdRR(x, y, cx, cy, hw, hh, 0.06f * shortS), c = cov(d);
        if (c <= 0) return;
        float h = H * ss(0, std::min(0.5f, 0.2f * shortS), -d);
        const float along = vert ? y - cy : x - cx;   // grip ridges across the cap
        for (int k = -2; k <= 2; k++) h -= 0.3f * ss(capLen * 0.03f, 0.0f, std::abs(along - float(k) * capLen * 0.12f)) * ss(0, 0.4f, -d);
        put(i, h, col, mBlack, c);
    });
}

// ---- light ----

void PanelBaker::shade(const Rect& r) {
    if (r.empty()) return;
    // ambient occlusion from the height blurred (two box passes) over a window around r
    const int br = std::max(2, int(std::lround(light_.aoMm * s_)));
    const Rect w{std::max(0, r.x0 - 2 * br - 1), std::max(0, r.y0 - 2 * br - 1), std::min(W_, r.x1 + 2 * br + 1), std::min(H_, r.y1 + 2 * br + 1)};
    const int ww = w.x1 - w.x0, wh = w.y1 - w.y0, n = 2 * br + 1;
    std::vector<float> a(size_t(ww) * size_t(wh)), b(a.size());
    for (int y = 0; y < wh; y++)
        std::copy(h_.begin() + long(size_t(y + w.y0) * size_t(W_) + size_t(w.x0)), h_.begin() + long(size_t(y + w.y0) * size_t(W_) + size_t(w.x1)),
                  a.begin() + long(size_t(y) * size_t(ww)));
    auto cl = [](int v, int m) { return v < 0 ? 0 : v > m ? m : v; };
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < wh; y++) {
            const size_t o = size_t(y) * size_t(ww);
            float acc = 0;
            for (int x = -br; x <= br; x++) acc += a[o + size_t(cl(x, ww - 1))];
            for (int x = 0; x < ww; x++) {
                b[o + size_t(x)] = acc / float(n);
                acc += a[o + size_t(cl(x + br + 1, ww - 1))] - a[o + size_t(cl(x - br, ww - 1))];
            }
        }
        for (int x = 0; x < ww; x++) {
            float acc = 0;
            for (int y = -br; y <= br; y++) acc += b[size_t(cl(y, wh - 1)) * size_t(ww) + size_t(x)];
            for (int y = 0; y < wh; y++) {
                a[size_t(y) * size_t(ww) + size_t(x)] = acc / float(n);
                acc += b[size_t(cl(y + br + 1, wh - 1)) * size_t(ww) + size_t(x)] - b[size_t(cl(y - br, wh - 1)) * size_t(ww) + size_t(x)];
            }
        }
    }
    const V3 kL = lightDir(light_), kHv = nrm({kL.x, kL.y, kL.z + 1});
    const float lxy = hyp(kL.x, kL.y), ldx = kL.x / lxy, ldy = kL.y / lxy, tanE = kL.z / lxy;
    const float soft = light_.soft, amb = light_.ambient, dir = light_.direct;
    const float st = std::max(1.0f, 0.22f * s_), stm = st / s_;
    const int steps = std::min(600, int(std::ceil((maxH_ + 1.5f) / tanE / stm)) + 2);   // from the bottom of a key hole
    std::vector<float> inv(size_t(steps) + 1);   // the penumbra's width at each step
    for (int k = 1; k <= steps; k++) inv[size_t(k)] = 1.0f / (soft * float(k) * stm + 0.06f);
    // the highest point a ray from each 16 px tile can meet: past it the march can stop
    constexpr int T = 16;
    const int tw = (W_ + T - 1) / T, th = (H_ + T - 1) / T;
    std::vector<float> tmax(size_t(tw) * size_t(th), -1e9f), up(tmax.size(), -1e9f);
    {
        const int ty0 = r.y0 / T, ty1 = (r.y1 - 1) / T, tx0 = r.x0 / T, tx1 = (r.x1 - 1) / T;
        const float reach = float(steps) * st;
        const int ry = int(std::ceil(-ldy * reach / T)) + 1, rx = int(std::ceil(-ldx * reach / T)) + 1;
        const int sy0 = std::max(0, ty0 - (ldy < 0 ? ry : 1)), sy1 = std::min(th - 1, ty1 + (ldy > 0 ? ry : 1));
        const int sx0 = std::max(0, tx0 - (ldx < 0 ? rx : 1)), sx1 = std::min(tw - 1, tx1 + (ldx > 0 ? rx : 1));
        for (int ty = sy0; ty <= sy1; ty++)
            for (int tx = sx0; tx <= sx1; tx++) {
                float m = -1e9f;
                for (int y = ty * T; y < std::min(H_, ty * T + T); y++)
                    for (int x = tx * T; x < std::min(W_, tx * T + T); x++) m = std::max(m, h_[size_t(y) * size_t(W_) + size_t(x)]);
                tmax[size_t(ty) * size_t(tw) + size_t(tx)] = m;
            }
        for (int ty = ty0; ty <= ty1; ty++)
            for (int tx = tx0; tx <= tx1; tx++) {
                float m = -1e9f;
                const int ya = ldy < 0 ? ty - ry : ty - 1, yb = ldy < 0 ? ty + 1 : ty + ry, xa = ldx < 0 ? tx - rx : tx - 1, xb = ldx < 0 ? tx + 1 : tx + rx;
                for (int y = std::max(0, ya); y <= std::min(th - 1, yb); y++)
                    for (int x = std::max(0, xa); x <= std::min(tw - 1, xb); x++) m = std::max(m, tmax[size_t(y) * size_t(tw) + size_t(x)]);
                up[size_t(ty) * size_t(tw) + size_t(tx)] = m;
            }
    }
    auto rows = [&](int ya, int yb) {
    for (int y = ya; y < yb; y++)
        for (int x = r.x0; x < r.x1; x++) {
            const size_t i = size_t(y) * size_t(W_) + size_t(x);
            const float hc = h_[i];
            float nx = (h_[x > 0 ? i - 1 : i] - h_[x < W_ - 1 ? i + 1 : i]) * s_ * 0.5f;
            float ny = (h_[y > 0 ? i - size_t(W_) : i] - h_[y < H_ - 1 ? i + size_t(W_) : i]) * s_ * 0.5f;
            const float nl = 1.0f / std::sqrt(nx * nx + ny * ny + 1);
            nx *= nl, ny *= nl;
            const float nz = nl;
            float vis = 1;   // soft cast shadow: march toward the light; the penumbra widens with distance
            const float top = std::min(maxH_, up[size_t(y / T) * size_t(tw) + size_t(x / T)]);
            if (hc < top) {
                float fx = float(x) + 0.5f, fy = float(y) + 0.5f;
                for (int k = 1; k <= steps; k++) {
                    fx += ldx * st, fy += ldy * st;
                    if (fx < 0 || fy < 0 || fx >= float(W_) || fy >= float(H_)) break;
                    const float rh = hc + float(k) * stm * tanE;
                    if (rh > top) break;
                    const float v = 0.5f - (h_[size_t(fy) * size_t(W_) + size_t(fx)] - rh) * inv[size_t(k)];
                    if (v < vis) {
                        vis = v;
                        if (vis <= 0) {
                            vis = 0;
                            break;
                        }
                    }
                }
            }
            const float hb = a[size_t(y - w.y0) * size_t(ww) + size_t(x - w.x0)];
            const float ao = std::clamp(1 - 0.42f * std::max(0.0f, hb - hc), 0.32f, 1.0f);   // occlusion in the gaps
            const MatDef& P = kMat[mt_[i]];
            const float ndh = std::max(0.0f, nx * kHv.x + ny * kHv.y + nz * kHv.z);
            const float ndl = std::max(0.0f, nx * kL.x + ny * kL.y + nz * kL.z);
            float k, sp;
            if (P.metal) {
                float ev = 0;
                if (P.metal == 2) {   // turned: the rings spread the reflection radially
                    const float rx = rd_[2 * i] / 127.0f, ry = rd_[2 * i + 1] / 127.0f;
                    for (float t : kSpun) {
                        const float ax = nx + t * rx, ay = ny + t * ry, l = 1.0f / std::sqrt(ax * ax + ay * ay + nz * nz);
                        ev += env(ax * l, ay * l, nz * l);
                    }
                    ev /= 5.0f;
                } else {
                    ev = env(nx, ny, nz);
                }
                k = ev * ao * (0.45f + 0.55f * vis) + 0.3f * ndl * vis * ao;   // rough metal: some diffuse too
                sp = std::pow(ndh, 90.0f) * vis;
            } else {
                k = amb * ao + dir * ndl * vis;
                sp = P.spec > 0 ? P.spec * std::pow(ndh, P.shin) * vis * (0.4f + 0.6f * ao) : 0.0f;
            }
            const Al al = albedo(i);
            out_[i] = 0xff000000u | toSrgb(al.r * k + sp) << 16 | toSrgb(al.g * k + sp) << 8 | toSrgb(al.b * k + sp);
        }
    };
    const long px = long(r.x1 - r.x0) * long(r.y1 - r.y0);
    const int nt = px < 60000 ? 1 : int(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    if (nt == 1) {
        rows(r.y0, r.y1);
        return;
    }
    std::vector<std::thread> pool;
    const int band = (r.y1 - r.y0 + nt - 1) / nt;
    for (int t = 0; t < nt; t++) {
        const int ya = r.y0 + t * band, yb = std::min(r.y1, ya + band);
        if (ya < yb) pool.emplace_back(rows, ya, yb);
    }
    for (auto& t : pool) t.join();
}

}  // namespace kit
