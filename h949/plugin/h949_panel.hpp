// The H949's front panel (HP941), measured off photographs of a unit (about 4.1 px/mm across the 483 mm
// face; positions good to about half a millimetre) and laid out on a 19" 2U face. No maker's name or logo
// is drawn. Every control is the unit's own: knobs bound to host parameters, the push buttons as keys
// whose locked-in state the machine reports (PanelState::locked), the PITCH RATIO display, the INPUT
// LEVEL LEDs, the function switches' red / green LEDs and the CONTROL MODE LEDs.
//
// The printed artwork the kit has no element for (the rounded section outlines, the brackets, the pulse
// symbols, the extended lettering of HARMONIZER and MODEL H 949) is drawn as Path shapes built here.
#pragma once
#include "../../shared/core/panel.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace h949plug {

// Panel key ids (Machine::panel_key).
enum Key {
    KeyFunctionSelect = 1,
    KeyFunction1 = 2,   // .. KeyFunction1 + 3: the four function switches
    KeyAlgorithm = 6,
    KeyControl1 = 7,    // .. + 2: MANUAL, KEYBOARD, CV+MAN
    KeyRepeat = 10,
    KeyLine = 11,
    KeyDelayOnly1 = 20,   // .. + 5: DELAY ONLY OUTPUT 6.25 .. 200
    KeyMain1 = 30,        // .. + 5: MAIN OUTPUT 6.25 .. 200
};
// PanelState::leds
enum Led {
    LedLimit, LedNormal3, LedNormal2, LedNormal1, LedPresent,   // INPUT LEVEL, top to bottom
    LedFn1 = 5,        // .. + 7: each function switch's red / green LED, a pair (see led_fn_red / led_fn_green)
    LedControl1 = 13,  // .. + 2: CONTROL MODE
    NumLeds = 16
};
// Function switch k's LED: red when its lower function is on (FUNCTION SELECT in), green when its upper one is.
constexpr int led_fn_red(int k) { return LedFn1 + 2 * k; }
constexpr int led_fn_green(int k) { return LedFn1 + 2 * k + 1; }

namespace art {

using Pt = std::pair<float, float>;
struct Vtx {   // a polyline vertex; r = the radius its corner is rounded to
    float x, y, r = 0.0f;
};

// SVG path data in panel millimetres, with its bounds
struct Pen {
    std::string d;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    static std::string n(float v) {
        char b[24];
        std::snprintf(b, sizeof b, "%.3f", double(v));
        return b;
    }
    void pt(float x, float y) { x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y); }
    void M(float x, float y) { d += "M" + n(x) + " " + n(y) + " ", pt(x, y); }
    void L(float x, float y) { d += "L" + n(x) + " " + n(y) + " ", pt(x, y); }
    void A(float r, bool large, bool sweep, float x, float y) {
        d += "A" + n(r) + " " + n(r) + " 0 " + (large ? "1 " : "0 ") + (sweep ? "1 " : "0 ") + n(x) + " " + n(y) + " ", pt(x, y);
    }
    void Z() { d += "Z "; }
    // A rounded rectangle, corner radii clockwise from the top left. Solid shapes go clockwise (on
    // screen), holes counter-clockwise, so the renderers' non-zero fill unites the one and cuts the other.
    void rrect(float x, float y, float w, float h, float tl, float tr, float br, float bl, bool cw = true) {
        const float m = std::min(w, h) / 2;
        tl = std::min(tl, m), tr = std::min(tr, m), br = std::min(br, m), bl = std::min(bl, m);
        if (cw) {
            M(x + tl, y);
            L(x + w - tr, y);
            if (tr > 0) A(tr, false, true, x + w, y + tr);
            L(x + w, y + h - br);
            if (br > 0) A(br, false, true, x + w - br, y + h);
            L(x + bl, y + h);
            if (bl > 0) A(bl, false, true, x, y + h - bl);
            L(x, y + tl);
            if (tl > 0) A(tl, false, true, x + tl, y);
        } else {
            M(x + tl, y);
            if (tl > 0) A(tl, false, false, x, y + tl);
            L(x, y + h - bl);
            if (bl > 0) A(bl, false, false, x + bl, y + h);
            L(x + w - br, y + h);
            if (br > 0) A(br, false, false, x + w, y + h - br);
            L(x + w, y + tr);
            if (tr > 0) A(tr, false, false, x + w - tr, y);
        }
        Z();
    }
    void rect(float x, float y, float w, float h) { rrect(x, y, w, h, 0, 0, 0, 0); }
    void poly(std::initializer_list<Pt> p) {   // clockwise
        bool first = true;
        for (auto [x, y] : p) {
            if (first) M(x, y);
            else L(x, y);
            first = false;
        }
        Z();
    }
    void circle(float cx, float cy, float r) {
        M(cx - r, cy);
        A(r, true, true, cx + r, cy);
        A(r, true, true, cx - r, cy);
        Z();
        pt(cx, cy - r), pt(cx, cy + r);
    }
    // a line of width t along the vertices (butt ends, mitred joins, each corner rounded to its vertex's
    // r); closed: a ring
    void stroke(const std::vector<Vtx>& v, float t, bool closed = false) {
        std::vector<Pt> q;
        auto push = [&](float x, float y) {
            if (q.empty() || std::hypot(x - q.back().first, y - q.back().second) > 1e-4f) q.push_back({x, y});
        };
        const size_t nv = v.size();
        for (size_t i = 0; i < nv; i++) {
            const Vtx& b = v[i];
            if ((!closed && (i == 0 || i == nv - 1)) || b.r <= 0) {
                push(b.x, b.y);
                continue;
            }
            const Vtx& a = v[(i + nv - 1) % nv];
            const Vtx& c = v[(i + 1) % nv];
            float ux = b.x - a.x, uy = b.y - a.y, wx = c.x - b.x, wy = c.y - b.y;
            const float l1 = std::hypot(ux, uy), l2 = std::hypot(wx, wy);
            ux /= l1, uy /= l1, wx /= l2, wy /= l2;
            const float th = std::acos(std::clamp(ux * wx + uy * wy, -1.0f, 1.0f));
            if (th < 1e-3f) {
                push(b.x, b.y);
                continue;
            }
            const float d = std::min({b.r * std::tan(th / 2), l1 / 2, l2 / 2}), r = d / std::tan(th / 2);
            const float s = ux * wy - uy * wx > 0 ? 1.0f : -1.0f;   // the way the line turns
            const float tx = b.x - ux * d, ty = b.y - uy * d, cx = tx - s * uy * r, cy = ty + s * ux * r;
            const float a0 = std::atan2(ty - cy, tx - cx);
            const int steps = std::max(2, int(std::ceil(th / 0.2f)));
            for (int k = 0; k <= steps; k++) {
                const float an = a0 + s * th * float(k) / float(steps);
                push(cx + r * std::cos(an), cy + r * std::sin(an));
            }
        }
        if (closed && q.size() > 1 && std::hypot(q[0].first - q.back().first, q[0].second - q.back().second) < 1e-4f) q.pop_back();
        const size_t m = q.size();
        if (m < 2) return;
        auto normal = [&](size_t k) {   // of the segment from q[k] to the next
            const Pt &p0 = q[k], &p1 = q[(k + 1) % m];
            const float dx = p1.first - p0.first, dy = p1.second - p0.second, l = std::hypot(dx, dy);
            return Pt{-dy / l, dx / l};
        };
        std::vector<Pt> off(m);
        for (size_t i = 0; i < m; i++) {
            Pt nn;
            if (!closed && i == 0) nn = normal(0);
            else if (!closed && i == m - 1) nn = normal(m - 2);
            else {
                const Pt n1 = normal((i + m - 1) % m), n2 = normal(i);
                float mx = n1.first + n2.first, my = n1.second + n2.second;
                const float l = std::hypot(mx, my);
                if (l < 1e-4f) nn = n2;
                else {
                    mx /= l, my /= l;
                    const float k = 1.0f / std::max(0.5f, mx * n2.first + my * n2.second);   // the mitre, limited
                    nn = {mx * k, my * k};
                }
            }
            off[i] = {nn.first * t / 2, nn.second * t / 2};
        }
        M(q[0].first + off[0].first, q[0].second + off[0].second);
        for (size_t i = 1; i < m; i++) L(q[i].first + off[i].first, q[i].second + off[i].second);
        if (closed) {   // the inner edge as a second contour, the other way round
            Z();
            M(q[m - 1].first - off[m - 1].first, q[m - 1].second - off[m - 1].second);
        }
        for (size_t i = m; i-- > 0;) L(q[i].first - off[i].first, q[i].second - off[i].second);
        Z();
    }
};

// the horizontal width of a slanted stroke t thick whose outer edges run `run` across over `rise` down
inline float slant_width(float t, float run, float rise) {
    float tw = t;
    for (int i = 0; i < 3; i++) tw = t * std::hypot(run - tw, rise) / rise;
    return tw;
}

// A letter of HARMONIZER: a bold extended sans, solid shapes in the box (x, y, w, h), strokes t thick.
inline Pen bold_letter(char c, float x, float y, float w, float h, float t) {
    Pen p;
    const float xc = x + w / 2;
    switch (c) {
    case 'H':
        p.rect(x, y, t, h), p.rect(x + w - t, y, t, h), p.rect(x, y + h / 2 - t / 2, w, t);
        break;
    case 'I': p.rect(x, y, w, h); break;
    case 'E':
        p.rect(x, y, t, h), p.rect(x, y, w, t), p.rect(x, y + h / 2 - t / 2, w * 0.94f, t), p.rect(x, y + h - t, w, t);
        break;
    case 'O': {
        const float r = std::min(w, h) * 0.42f, ri = r - t * 0.75f;
        p.rrect(x, y, w, h, r, r, r, r);
        p.rrect(x + t, y + t, w - 2 * t, h - 2 * t, ri, ri, ri, ri, false);
        break;
    }
    case 'R': {
        const float hb = h / 2 + t / 2, r = hb * 0.48f, ri = std::max(0.15f, r - t * 0.8f);
        p.rect(x, y, t, h);
        p.rrect(x, y, w, hb, 0, r, r, 0);
        p.rrect(x + t, y + t, w - 2 * t, hb - 2 * t, 0, ri, ri, 0, false);
        const float xa = x + w * 0.36f, tw = slant_width(t, x + w - xa, h - hb + t);
        p.poly({{xa, y + hb - t}, {xa + tw, y + hb - t}, {x + w, y + h}, {x + w - tw, y + h}});
        break;
    }
    case 'A': {
        const float tw = slant_width(t, w / 2 + t / 2, h);
        p.poly({{x, y + h}, {xc - tw / 2, y}, {xc + tw / 2, y}, {x + tw, y + h}});
        p.poly({{x + w - tw, y + h}, {xc - tw / 2, y}, {xc + tw / 2, y}, {x + w, y + h}});
        auto cl = [&](float yy) { return x + tw / 2 + (y + h - yy) / h * (xc - x - tw / 2); };
        auto cr = [&](float yy) { return x + w - tw / 2 - (y + h - yy) / h * (x + w - tw / 2 - xc); };
        const float yb = y + h * 0.6f, tc = t * 0.85f;
        p.poly({{cl(yb), yb}, {cr(yb), yb}, {cr(yb + tc), yb + tc}, {cl(yb + tc), yb + tc}});
        break;
    }
    case 'M': {
        const float yv = y + h * 0.72f, tw = slant_width(t, w / 2 + t / 2, yv - y);
        p.rect(x, y, t, h), p.rect(x + w - t, y, t, h);
        p.poly({{x, y}, {x + tw, y}, {xc + tw / 2, yv}, {xc - tw / 2, yv}});
        p.poly({{x + w - tw, y}, {x + w, y}, {xc + tw / 2, yv}, {xc - tw / 2, yv}});
        break;
    }
    case 'N': {
        const float tw = slant_width(t, w, h);
        p.rect(x, y, t, h), p.rect(x + w - t, y, t, h);
        p.poly({{x, y}, {x + tw, y}, {x + w, y + h}, {x + w - tw, y + h}});
        break;
    }
    case 'Z': {
        const float tw = slant_width(t, w, h);
        p.rect(x, y, w, t), p.rect(x, y + h - t, w, t);
        p.poly({{x + w - tw, y}, {x + w, y}, {x + tw, y + h}, {x, y + h}});
        break;
    }
    default: break;
    }
    return p;
}

// A character of MODEL H 949: a light extended sans, lines t wide in the box (x, y, w, h); one Pen per line.
inline std::vector<Pen> light_char(char c, float x, float y, float w, float h, float t) {
    std::vector<Pen> out;
    const float a = t / 2, r = 0.95f;
    auto line = [&](std::vector<Vtx> v, bool closed = false) {
        Pen p;
        p.stroke(v, t, closed);
        out.push_back(p);
    };
    switch (c) {
    case 'M':
        line({{x + a, y + h}, {x + a, y + a}, {x + w / 2, y + h - t}, {x + w - a, y + a}, {x + w - a, y + h}});
        break;
    case 'O': line({{x + a, y + a, r}, {x + w - a, y + a, r}, {x + w - a, y + h - a, r}, {x + a, y + h - a, r}}, true); break;
    case 'D': line({{x + a, y + a}, {x + w - a, y + a, r}, {x + w - a, y + h - a, r}, {x + a, y + h - a}}, true); break;
    case 'E':
        line({{x + w, y + a}, {x + a, y + a}, {x + a, y + h - a}, {x + w, y + h - a}});
        line({{x + a, y + h / 2}, {x + w - 0.25f, y + h / 2}});
        break;
    case 'L': line({{x + a, y}, {x + a, y + h - a}, {x + w, y + h - a}}); break;
    case 'H':
        line({{x + a, y}, {x + a, y + h}});
        line({{x + w - a, y}, {x + w - a, y + h}});
        line({{x + a, y + h / 2}, {x + w - a, y + h / 2}});
        break;
    case '9': {
        const float hb = h * 0.58f;
        line({{x + a, y + a, r}, {x + w - a, y + a, r}, {x + w - a, y + hb, r}, {x + a, y + hb, r}}, true);
        line({{x + w - a, y + hb / 2}, {x + w - a, y + h - a, r}, {x + a, y + h - a}});
        break;
    }
    case '4': {
        const float xs = x + w * 0.7f, yb = y + h * 0.66f;
        line({{xs, y + a}, {x + a, yb}, {x + w, yb}});
        line({{xs, y + a}, {xs, y + h}});
        break;
    }
    default: break;
    }
    return out;
}

}  // namespace art

inline kit::PanelLayout h949_layout() {
    using E = kit::PanelElement;
    using art::Pen;
    using art::Vtx;
    kit::PanelLayout L;
    L.width = 483.0f, L.height = 88.9f;
    L.face = 0xff17181a, L.ink = 0xffe4e4de;
    L.legend_face = kit::Extended, L.legend_weight = 800;   // heavy, squarish extended capitals (Eurostile Bold Extended style)
    L.leds = NumLeds, L.digits = 4;
    const uint32_t red = 0xffe8402c, green = 0xff3fbf4a, yellow = 0xffe8c43a;
    const uint32_t printRed = 0xffd8452e, printGreen = 0xff2f9a5a;   // the red and green printing
    auto text = [&](float x, float y, const char* t, float size, int style = E::Centre, uint32_t colour = 0, int font = 0) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = t, e.size = size, e.style = style, e.colour = colour, e.font = font;
        L.elements.push_back(e);
    };
    // the small labels (the knobs' ends, the function names, FUNCTION / ALGORITHM SELECT, REMOTE) are a narrow
    // bold grotesque on the unit, not the extended capitals: Nimbus Sans Narrow Bold, at the photo's word widths
    const int narrow = kit::lettering(kit::Condensed, 700);
    auto shape = [&](const Pen& p, uint32_t colour = 0) {
        if (p.d.empty()) return;
        E e;
        e.kind = E::Path, e.text = p.d, e.colour = colour, e.x = p.x0, e.y = p.y0, e.w = p.x1 - p.x0, e.h = p.y1 - p.y0;
        L.elements.push_back(e);
    };
    auto line = [&](std::vector<Vtx> v, float t, uint32_t colour = 0) {
        Pen p;
        p.stroke(v, t);
        shape(p, colour);
    };
    // a section's outline: a rounded rectangle printed as a line
    auto outline = [&](float x, float y, float w, float h) {
        const float t = 0.55f, r = 3.5f;
        Pen p;
        p.rrect(x, y, w, h, r, r, r, r);
        p.rrect(x + t, y + t, w - 2 * t, h - 2 * t, r - t, r - t, r - t, r - t, false);
        shape(p);
    };
    // a bracket with its caption in a gap of the line at yLine, its ends at yEnd (below: under a row of
    // keys; above: over a pair of knobs); tw = the caption's width (Archivo Expanded ExtraBold at that size)
    auto bracket = [&](float x0, float x1, float yEnd, float yLine, const char* caption, float size, float tw, uint32_t colour = 0) {
        const float m = (x0 + x1) / 2, g = tw / 2 + 0.9f, t = 0.45f, r = 0.9f;
        line({{x0, yEnd}, {x0, yLine, r}, {m - g, yLine}}, t, colour);
        line({{m + g, yLine}, {x1, yLine, r}, {x1, yEnd}}, t, colour);
        text(m, yLine, caption, size, E::Centre, colour);
    };
    auto key = [&](int id, float cx, float cy, float w = 10.0f, float h = 6.2f) {
        E e;
        e.kind = E::Key, e.id = id, e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = E::KeypadCream;
        L.elements.push_back(e);
    };
    auto led = [&](int id, float cx, float cy, uint32_t colour, float d, int style = E::LedRound, uint32_t colour2 = 0) {
        E e;
        e.kind = E::Led, e.id = id, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.colour = colour, e.colour2 = colour2,
        e.style = style;
        L.elements.push_back(e);
    };
    // The unit's knobs are black, which vanishes on the black face, so they are drawn as the kit's
    // silver knob (as the web page draws every knob).
    auto pot = [&](const char* param, float cx, float cy, float d) {
        E e;
        e.kind = E::Pot, e.param = param, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.style = E::Dial300;
        L.elements.push_back(e);
    };
    auto screw = [&](float cx, float cy, float d) {   // a cross-head screw
        E e;
        e.kind = E::Hole, e.style = 1, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d;
        L.elements.push_back(e);
        Pen p;
        const float l = d * 0.34f, t = d * 0.13f;
        p.rect(cx - l, cy - t / 2, 2 * l, t);
        p.rect(cx - t / 2, cy - l, t, 2 * l);
        shape(p, 0xff0b0b0b);
    };
    // a pulse symbol (FUNCTION SELECT, ALGORITHM SELECT): a foot, the pulse, a foot
    auto pulse = [&](float x0, float x1, float yTop, float yBase, uint32_t colour) {
        const float f = (x1 - x0) * 0.24f;
        line({{x0, yBase}, {x0 + f, yBase}, {x0 + f, yTop}, {x1 - f, yTop}, {x1 - f, yBase}, {x1, yBase}}, 0.35f, colour);
    };

    // rack ears: square cut-outs
    for (float x : {10.5f, 472.5f})
        for (float y : {6.6f, 82.0f}) {
            E e;
            e.kind = E::Frame, e.style = 1, e.colour = 0xff3a3a3c, e.size = 0.6f, e.x = x - 5.25f, e.y = y - 3.2f, e.w = 10.5f, e.h = 6.4f;
            L.elements.push_back(e);
        }
    for (float x : {28.0f, 456.0f})
        for (float y : {19.0f, 69.0f}) screw(x, y, 6.0f);

    // The maker's name before HARMONIZER is left off, as on every kit panel, and HARMONIZER is centred on
    // the panel in its place. Its letters as measured (left and right edges in mm where the unit prints
    // them, after the name; 4.05 mm tall, strokes ~0.95 mm), moved over as one word.
    {
        struct Glyph {
            char c;
            float x0, x1;
        };
        const Glyph hz[] = {{'H', 245.36f, 249.95f}, {'A', 255.02f, 260.10f}, {'R', 264.68f, 269.27f}, {'M', 274.10f, 280.14f},
                            {'O', 284.73f, 289.80f}, {'N', 294.63f, 299.46f}, {'I', 304.30f, 305.25f}, {'Z', 310.09f, 314.43f},
                            {'E', 319.26f, 323.13f}, {'R', 327.96f, 332.55f}};
        const float shift = L.width / 2 - (hz[0].x0 + hz[9].x1) / 2;
        for (auto& g : hz) shape(art::bold_letter(g.c, g.x0 + shift, 3.95f, g.x1 - g.x0, 4.05f, 0.95f));
        const Glyph md[] = {{'M', 395.75f, 400.1f}, {'O', 400.5f, 404.9f},  {'D', 405.25f, 409.25f},
                            {'E', 409.6f, 412.4f},  {'L', 412.8f, 414.9f},  {'H', 416.25f, 419.9f},
                            {'9', 421.65f, 425.1f}, {'4', 425.4f, 428.3f},  {'9', 428.5f, 431.95f}};
        for (auto& g : md)
            for (auto& p : art::light_char(g.c, g.x0, 5.25f, g.x1 - g.x0, 3.0f, 0.5f)) shape(p);
    }

    // INPUT LEVEL: the five LEDs, the knob, REPEAT
    outline(39.0f, 9.8f, 77.2f, 44.4f);
    text(76.2f, 15.5f, "INPUT LEVEL", 2.7f);
    const float ly[5] = {23.5f, 29.75f, 36.0f, 42.25f, 48.5f};
    led(LedLimit, 65.5f, ly[0], red, 4.6f);
    led(LedNormal3, 65.5f, ly[1], green, 4.6f);
    led(LedNormal2, 65.5f, ly[2], green, 4.6f);
    led(LedNormal1, 65.5f, ly[3], green, 4.6f);
    led(LedPresent, 65.5f, ly[4], yellow, 4.6f);
    text(47.9f, 22.2f, "LIMIT", 1.9f, E::Centre, printRed);
    text(49.5f, 35.3f, "NORMAL", 1.9f, E::Centre, printGreen);
    line({{59.0f, 29.2f}, {49.2f, 29.2f, 0.9f}, {49.2f, 33.2f}}, 0.4f, printGreen);   // NORMAL's bracket, broken by the word
    line({{49.2f, 37.4f}, {49.2f, 41.8f, 0.9f}, {59.0f, 41.8f}}, 0.4f, printGreen);
    text(51.35f, 47.8f, "PRESENT", 1.9f);
    screw(79.5f, 23.0f, 3.0f);
    pot("inputLevel", 88.6f, 38.0f, 23.5f);
    {
        const float a = 2.57f;   // MAX: a tick at the end of the travel, about 5 o'clock
        line({{88.6f + std::sin(a) * 12.2f, 38.0f - std::cos(a) * 12.2f}, {88.6f + std::sin(a) * 14.0f, 38.0f - std::cos(a) * 14.0f}}, 0.4f);
        text(101.1f, 51.5f, "MAX", 1.8f, E::Centre, 0, narrow);
    }
    key(KeyRepeat, 108.2f, 24.2f, 9.9f, 5.9f);
    line({{108.2f, 32.2f}, {108.2f, 29.8f}}, 0.4f);   // the arrow up to it, then REPEAT downwards
    {
        Pen p;
        p.poly({{107.25f, 30.1f}, {108.2f, 28.6f}, {109.15f, 30.1f}});
        shape(p);
    }
    const char* const rep[6] = {"R", "E", "P", "E", "A", "T"};
    for (int k = 0; k < 6; k++) text(108.2f, 34.5f + 3.1f * float(k), rep[k], 1.9f);

    // FEEDBACK: LEVEL MAIN / DLY ONLY, EQ LOW / HIGH
    outline(122.5f, 10.0f, 114.5f, 44.2f);
    text(179.8f, 15.7f, "FEEDBACK", 2.7f);
    bracket(141.5f, 167.5f, 23.6f, 20.1f, "LEVEL", 2.3f, 13.87f);
    bracket(192.5f, 218.0f, 23.6f, 20.1f, "EQ", 2.3f, 6.29f);
    const float fx[4] = {141.5f, 167.3f, 192.3f, 218.0f};
    const char* const fl[4] = {"MAIN", "DLY ONLY", "LOW", "HIGH"};
    const char* const fp[4] = {"fbMain", "fbDelayOnly", "eqLow", "eqHigh"};
    for (int k = 0; k < 4; k++) {
        const float cx = fx[k], cy = 39.2f;
        text(cx, 27.2f, fl[k], 1.9f);
        pot(fp[k], cx, cy, 13.5f);
        for (float a : {-2.566f, 2.566f})   // ticks at the ends of the travel
            line({{cx + std::sin(a) * 7.0f, cy - std::cos(a) * 7.0f}, {cx + std::sin(a) * 9.9f, cy - std::cos(a) * 9.9f}}, 0.45f);
        text(cx - 4.6f, 49.3f, k < 2 ? "OFF" : "CUT", 1.8f, E::Right, 0, narrow);
        text(cx + 5.2f, 49.3f, k < 2 ? "MAX" : "BOOST", 1.8f, E::Left, 0, narrow);
    }

    // PITCH RATIO display, MANUAL, CONTROL MODE: one outline
    outline(243.2f, 10.2f, 201.0f, 44.1f);
    text(298.0f, 16.0f, "PITCH RATIO", 2.7f);
    {
        E w;
        w.kind = E::Window, w.x = 259.5f, w.y = 23.7f, w.w = 74.0f, w.h = 23.8f;
        L.elements.push_back(w);
        Pen p;   // the bezel's lighter edge
        p.rrect(259.5f, 23.7f, 74.0f, 23.8f, 0.3f, 0.3f, 0.3f, 0.3f);
        p.rrect(259.85f, 24.05f, 73.3f, 23.1f, 0, 0, 0, 0, false);
        shape(p, 0xff5e403a);
        for (int i = 0; i < 4; i++) {
            E d;
            d.kind = E::Digit, d.id = i, d.x = 273.05f + 12.2f * float(i), d.y = 29.4f, d.w = 11.4f, d.h = 14.0f, d.size = 1.3f, d.colour = red;
            L.elements.push_back(d);
        }
        screw(265.0f, 35.5f, 4.2f);
        screw(328.0f, 35.5f, 4.2f);
    }
    text(364.2f, 16.0f, "MANUAL", 2.7f);
    pot("manual", 364.25f, 36.0f, 29.0f);
    screw(380.5f, 25.5f, 3.0f);
    text(415.3f, 16.0f, "CONTROL MODE", 2.7f);
    const char* const cm[3] = {"MANUAL", "KEYBOARD", "CV + MAN"};
    for (int k = 0; k < 3; k++) {
        const float y = 25.8f + 9.8f * float(k);
        key(KeyControl1 + k, 396.0f, y, 10.5f, 6.2f);
        led(LedControl1 + k, 412.7f, y, red, 4.4f, E::LedClear);
        text(419.8f, y, cm[k], 1.9f, E::Left);
    }
    const char* const rem[6] = {"R", "E", "M", "O", "T", "E"};
    for (int k = 0; k < 6; k++) text(406.2f, 26.0f + 3.05f * float(k), rem[k], 1.6f, E::Centre, printGreen, narrow);

    // the lower row
    const float by = 70.5f, above = 63.8f;
    const char* const ms[6] = {"6.25", "12.5", "25", "50", "100", "200"};
    key(KeyLine, 45.5f, 69.5f);
    text(45.5f, 62.8f, "LINE", 2.0f);
    screw(65.0f, 71.0f, 3.6f);
    const float dx[6] = {95.5f, 111.0f, 126.3f, 141.3f, 156.0f, 171.2f};
    for (int k = 0; k < 6; k++) {
        key(KeyDelayOnly1 + k, dx[k], by);
        text(dx[k], above, ms[k], 2.0f);
    }
    bracket(91.0f, 176.0f, 78.0f, 82.7f, "DELAY ONLY OUTPUT (M SEC)", 2.0f, 56.44f);
    screw(185.0f, 71.2f, 3.6f);
    key(KeyFunctionSelect, 199.0f, by);
    pulse(193.8f, 197.5f, 61.6f, 64.4f, printRed);
    pulse(200.8f, 203.8f, 61.1f, 64.4f, printGreen);
    text(199.0f, 76.5f, "FUNCTION", 2.1f, E::Centre, 0, narrow);
    text(199.0f, 79.8f, "SELECT", 2.1f, E::Centre, 0, narrow);
    // The four function switches: the upper (green) names act with FUNCTION SELECT out, the lower (red)
    // ones with it in; one red / green LED each.
    const float fnx[4] = {220.8f, 236.0f, 250.3f, 265.3f};
    const char* const up[4] = {"DELAY", "RANDOM", "FLANGE", "REVERSE"};
    for (int k = 0; k < 4; k++) {
        key(KeyFunction1 + k, fnx[k], by);
        led(led_fn_red(k), fnx[k], 58.5f, red, 4.4f, E::LedClear, green);
        text(fnx[k], 63.5f, up[k], 2.05f, E::Centre, printGreen, narrow);
    }
    text(fnx[0], 75.9f, "NORM", 1.5f, E::Centre, printRed, narrow);
    text(fnx[1], 75.9f, "EXTEND", 1.5f, E::Centre, printRed, narrow);
    {
        const float x = fnx[2], y = 76.2f;   // sharp
        line({{x - 0.35f, y - 1.4f}, {x - 0.55f, y + 1.4f}}, 0.3f, printRed);
        line({{x + 0.55f, y - 1.4f}, {x + 0.35f, y + 1.4f}}, 0.3f, printRed);
        line({{x - 1.05f, y - 0.25f}, {x + 1.05f, y - 0.65f}}, 0.32f, printRed);
        line({{x - 1.05f, y + 0.65f}, {x + 1.05f, y + 0.25f}}, 0.32f, printRed);
    }
    {
        const float x = fnx[3], y = 76.2f;   // flat
        line({{x - 0.65f, y - 1.6f}, {x - 0.65f, y + 1.15f}}, 0.32f, printRed);
        Pen p;
        p.poly({{x - 0.8f, y - 0.2f}, {x + 0.15f, y - 0.6f}, {x + 0.75f, y - 0.25f}, {x + 0.6f, y + 0.3f}, {x - 0.8f, y + 1.15f}});
        shape(p, printRed);
    }
    bracket(215.5f, 240.7f, 77.6f, 81.1f, "PC", 1.8f, 4.73f, printRed);
    bracket(245.5f, 270.2f, 77.6f, 81.1f, "\xc2\xb5PC", 1.8f, 6.72f, printRed);
    key(KeyAlgorithm, 286.9f, by);
    pulse(281.5f, 285.0f, 62.0f, 64.6f, 0);
    pulse(288.2f, 292.0f, 61.0f, 64.6f, 0);
    text(290.1f, 63.0f, "2", 1.3f);
    text(286.8f, 76.3f, "ALGORITHM", 2.1f, E::Centre, 0, narrow);
    text(286.8f, 79.8f, "SELECT", 2.1f, E::Centre, 0, narrow);
    screw(301.0f, 70.8f, 3.6f);
    const float mx[6] = {314.5f, 329.5f, 344.7f, 359.7f, 374.5f, 389.3f};
    for (int k = 0; k < 6; k++) {
        key(KeyMain1 + k, mx[k], by);
        text(mx[k], above, ms[k], 2.0f);
    }
    bracket(309.3f, 349.7f, 74.0f, 76.8f, "DELAY MODE ONLY", 1.8f, 33.16f);
    bracket(309.3f, 394.2f, 79.3f, 82.9f, "MAIN OUTPUT (M SEC)", 2.0f, 42.05f);
    screw(418.0f, 71.5f, 3.6f);

    // POWER, drawn only (the plugin is on): a bat toggle thrown to ON
    text(437.0f, 63.3f, "POWER", 1.9f);
    text(430.0f, 70.3f, "OFF", 1.9f, E::Right);
    text(444.0f, 70.3f, "ON", 1.9f, E::Left);
    {
        const float cx = 436.5f, cy = 70.3f;
        Pen nut;
        nut.poly({{cx - 3.3f, cy}, {cx - 1.65f, cy - 2.86f}, {cx + 1.65f, cy - 2.86f}, {cx + 3.3f, cy}, {cx + 1.65f, cy + 2.86f}, {cx - 1.65f, cy + 2.86f}});
        shape(nut, 0xff9c9a90);
        Pen bush;
        bush.circle(cx, cy, 2.0f);
        shape(bush, 0xff57554f);
        line({{cx, cy}, {cx + 4.4f, cy + 1.0f}}, 1.3f, 0xffcfcfca);
        Pen tip;
        tip.circle(cx + 4.4f, cy + 1.0f, 0.95f);
        shape(tip, 0xffecece8);
    }
    L.notes = "Measured off photographs of a unit. POWER is drawn only. The three green NORMAL LEDs' levels are not "
              "printed (-18, -12, -6 dB below clipping assumed).";
    return L;
}

}  // namespace h949plug
