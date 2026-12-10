// The DVP-1's front panel for the kit's hardware mode (kit::PanelLayout). Positions are measured
// from the front-panel drawing in the owner's manual ("Features & Basic Setup", pp. 6-7; scale taken
// from the 19" width, about 6.2 px/mm at 300 dpi). The look (colours, knobs and their printed scales,
// key caps, the display's legend strip, digit packages and MIDI grid, the slide switches, the XLR
// socket, the model-name lettering) and the display's measurements are from photos of the unit
// (polynominal.com's DVP-1 page, dealer listings; display scale from its 137.5 mm window). All are
// local references only: nothing of them is shipped, and this is a vector drawing. 19" 2U,
// millimetres. No maker's name or logo is drawn.
//
// Ids:
//   keys     the key matrix as the firmware scans it, 8 * row + bit (dvp1::Unit::set_key):
//            0-7 = number keys 1-8 (row 0); 8 CHORUS, 9 UNISON, 10 VOCODER, 11 HARMONIZE, 12 INT WAVE,
//            13 PITCH SHIFT, 14 DOWN, 15 UP (row 1); 16 WRITE, 17 PROGRAM, 18 PARAMETER, 19 BANK HOLD
//            (row 2)
//   LEDs     0-7 = LED latch A040 bits 0-7 (the key LEDs: chorus, unison, vocoder, harmonize, int
//            wave, pitch shift, PROGRAM, PARAMETER), 8-15 = latch A080 bits 0-7 (bit 0 = the MIDI
//            indicator), 16-19 = the INPUT LEVEL LEDs -10, 0, +3, +6 (the panel board's AN6887 driver on the
//            input after INPUT LEVEL; the firmware never sees them: dvp1_machine.cpp lights them)
//   digits   0-5 = latches A001-A020 left to right: PROGRAM NO., PARAMETER NO., VALUE
//   inputs   0 = the VALUE EDITOR knob (AN2, 0-255, read by the firmware), 1 = the WRITE switch
//            (1 = ENABLE)
// The TUNE knob is the "tune" parameter, INPUT LEVEL "input", DIRECT / EFFECT LEVEL "direct" /
// "effect", TOTAL LEVEL "output" (dvp1_machine.cpp).
#pragma once
#include "../../shared/core/panel.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace dvp1plug {

enum PanelIn { InEdit = 0, InWrite = 1 };
enum PanelLed { LedKeys = 0, LedMidi = 8, LedLevel = 16, NumLeds = 20 };
// The INPUT LEVEL LEDs' marks (-10, 0, +3, +6 dB) as levels re the ADC's full scale: the meter driver reads +10 dB
// at 10 Vpp, the ADC's limit (service manual, "Panel board (KLM-1004, 6, 8, 9)", p.29)
constexpr float kLevelDb[4] = {-20.0f, -10.0f, -7.0f, -4.0f};
enum PanelKey {
    KeyNum1 = 0,   // .. KeyNum1 + 7 = number key 8
    KeyChorus = 8, KeyUnison, KeyVocoder, KeyHarmonize, KeyIntWave, KeyPitchShift, KeyDown, KeyUp,
    KeyWrite = 16, KeyProgram, KeyParameter, KeyBankHold,
    NumKeys
};

// the printed section rules: greyer than the legends. At namespace scope, as hline and vline take it as
// a default argument, which may not name a local variable (MSVC refuses it: C2587)
constexpr uint32_t kRule = 0xff8a8e95;

inline kit::PanelLayout dvp1_layout() {
    using E = kit::PanelElement;
    using Poly = std::vector<std::pair<float, float>>;
    constexpr float pi = 3.14159265f;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = 0xff1e2025;   // charcoal with a faint blue cast (photos)
    L.ink = 0xfff0f0ec;
    L.legend_weight = 700;   // the legends are a bold grotesque (Helvetica Bold in the photos)
    L.legend_face = kit::Grotesque;
    L.leds = NumLeds;
    L.digits = 6;
    constexpr uint32_t kRed = 0xffff2a1a;
    constexpr uint32_t kBlue = 0xff48c0ee;    // VALUE, VALUE EDITOR and the model name
    constexpr uint32_t kCream = 0xffece3c4;   // the knob caps (black knurled skirts)
    constexpr float kKnob = 13.6f;            // the knobs' skirts (mm across; the VALUE EDITOR's is 14)
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const std::string& s, float size = 1.65f, int just = E::Centre, uint32_t col = 0) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just, e.colour = col;
        add(e);
    };
    char buf[256];
    auto path = [&](const std::string& d, float x0, float y0, float x1, float y1, uint32_t col = 0) {
        E e;
        e.kind = E::Path;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.text = d, e.colour = col;
        add(e);
    };
    auto seg = [&](float x0, float y0, float x1, float y1, float w, uint32_t col) {   // a straight printed line
        const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
        const float nx = -dy / len * w / 2, ny = dx / len * w / 2;
        std::snprintf(buf, sizeof buf, "M%.3f %.3f L%.3f %.3f L%.3f %.3f L%.3f %.3f Z", x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny,
                      x0 - nx, y0 - ny);
        path(buf, std::min(x0, x1) - w, std::min(y0, y1) - w, std::max(x0, x1) + w, std::max(y0, y1) + w, col);
    };
    constexpr float lw = 0.3f;   // printed line weight
    auto hline = [&](float x0, float x1, float y, uint32_t col = kRule) { seg(x0, y, x1, y, lw, col); };
    auto vline = [&](float x, float y0, float y1, uint32_t col = kRule) { seg(x, y0, x, y1, lw, col); };
    auto tri = [&](float cx, float cy, bool up) {   // the DOWN / UP arrows
        const float w = 1.7f, h = 1.4f, t = up ? cy - h / 2 : cy + h / 2, b = up ? cy + h / 2 : cy - h / 2;
        std::snprintf(buf, sizeof buf, "M%.3f %.3f L%.3f %.3f L%.3f %.3f Z", cx, t, cx + w / 2, b, cx - w / 2, b);
        path(buf, cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2);
    };
    auto plate = [&](float cx, float cy, float w, float h, uint32_t col, float radius) {   // a filled shape
        E e;
        e.kind = E::Frame;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = 1, e.colour = col, e.size = radius;
        add(e);
    };
    auto hole = [&](float cx, float cy, int style) {
        E e;
        e.kind = E::Hole;
        const float w = style == 0 ? 9.6f : 3.4f, h = style == 0 ? 6.2f : w;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = style;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t col, float d) {
        E e;
        e.kind = E::Led;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.id = id, e.colour = col;
        add(e);
    };
    auto key = [&](float cx, float cy, int id, const char* hot = "", int style = E::DarkSquare, uint32_t cap = 0) {
        constexpr float s = 9.2f;
        E e;
        e.kind = E::Key;
        e.x = cx - s / 2, e.y = cy - s / 2, e.w = e.h = s, e.id = id, e.style = style, e.colour = cap, e.hotkey = hot;
        add(e);
    };
    auto knob = [&](float cx, float cy, const char* param, int id, float d) {
        E e;
        e.kind = E::Pot;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.param = param, e.id = id, e.style = E::Dial300, e.colour = kCream;
        add(e);
    };
    auto angle = [&](int i, int n) { return (-150.0f + 300.0f * float(i) / float(n - 1)) * pi / 180.0f; };
    auto ticks = [&](float cx, float cy, int n, float r0, float r1) {   // a printed scale's ticks over the pot's 300 degrees
        for (int i = 0; i < n; i++) {
            const float a = angle(i, n), sa = std::sin(a), ca = -std::cos(a);
            seg(cx + sa * r0, cy + ca * r0, cx + sa * r1, cy + ca * r1, 0.26f, L.ink);
        }
    };
    auto scale10 = [&](float cx, float cy, float d) {   // the level knobs' 0-10 scales
        ticks(cx, cy, 11, d / 2 + 0.6f, d / 2 + 1.8f);
        for (int i = 0; i <= 10; i++) {
            const float a = angle(i, 11), r = d / 2 + 3.1f;
            text(cx + std::sin(a) * r, cy - std::cos(a) * r, std::to_string(i), 1.4f);
        }
    };
    auto jack = [&](float cx, float cy) {   // a 1/4" jack: a black nut round a dark hole (photos)
        plate(cx, cy, 10.4f, 10.4f, 0xff303135, 5.2f);
        plate(cx, cy, 8.8f, 8.8f, 0xff18191b, 4.4f);
        plate(cx, cy, 6.2f, 6.2f, 0xff040404, 3.1f);
    };
    auto slider = [&](float cx, float cy, float w, float h) {   // a slide switch's ribbed knob (drawn)
        plate(cx, cy, w, h, 0xff2b2c2f, 0.3f);
        plate(cx, cy - h * 0.3f, w - 0.4f, h * 0.25f, 0xff3d3e42, 0.2f);
        for (int i = 1; i < 7; i++) vline(cx - w / 2 + w * float(i) / 7.0f, cy - h * 0.32f, cy + h * 0.32f, 0xff0b0b0c);
    };

    // ---- rack ears (separate plates, a seam at the panel's edge) and the printed section rules
    plate(13.75f, 44.45f, 27.5f, 88.9f, 0xff26272c, 0.8f);
    plate(469.5f, 44.45f, 27.0f, 88.9f, 0xff26272c, 0.8f);
    for (float x : {27.5f, 456.0f}) seg(x, 0.0f, x, 88.9f, 0.6f, 0xff060607);
    seg(28.05f, 0.0f, 28.05f, 88.9f, 0.25f, 0xff3a3c42), seg(455.45f, 0.0f, 455.45f, 88.9f, 0.25f, 0xff3a3c42);
    hole(8.75f, 6.35f, 0), hole(474.25f, 6.35f, 0), hole(8.75f, 82.55f, 0), hole(474.25f, 82.55f, 0);   // EIA 2U spacing
    hline(27.5f, 456.0f, 34.3f);
    for (float x : {42.8f, 117.9f, 222.1f}) vline(x, 2.0f, 86.9f);
    vline(180.1f, 2.0f, 34.3f);
    for (float x : {155.1f, 360.4f, 405.5f, 441.0f}) vline(x, 34.3f, 86.9f);

    // ---- input: attenuator and input level (top); mic/line and level (bottom)
    text(80.4f, 4.4f, "INPUT", 2.3f);
    text(67.0f, 8.8f, "ATTENUATOR");
    text(67.0f, 12.4f, "\xe2\x88\x92" "10dB", 1.25f);
    text(58.6f, 15.1f, "\xe2\x88\x92" "50dB", 1.25f), text(75.4f, 15.1f, "+4dB", 1.25f);
    hline(54.4f, 62.6f, 16.9f, L.ink), hline(71.4f, 79.6f, 16.9f, L.ink), vline(67.0f, 13.5f, 16.9f, L.ink);
    plate(67.0f, 21.4f, 16.2f, 4.4f, 0xff050505, 0.4f);   // the attenuator (a level match the plugin's Input does): drawn at -10 dB
    slider(67.0f, 21.4f, 5.8f, 4.0f);
    text(97.7f, 8.8f, "LEVEL");
    text(97.7f, 12.2f, "(dB)", 1.25f);
    text(90.8f, 15.6f, "\xe2\x88\x92" "10", 1.25f), text(94.9f, 15.6f, "0", 1.25f), text(99.7f, 15.6f, "+3", 1.25f), text(104.9f, 15.6f, "+6", 1.25f);
    // the level LEDs: one strip of four bars (the owner's manual's drawing, p.8), two green, two red
    plate(97.6f, 19.6f, 19.2f, 2.9f, 0xff050505, 0.4f);
    for (int k = 0; k < 4; k++) {
        E e;
        e.kind = E::Led, e.style = E::LedBar, e.id = LedLevel + k, e.colour = k < 2 ? 0xff3ee07a : 0xffff3424;
        e.x = 88.5f + 4.8f * float(k), e.y = 18.5f, e.w = 4.2f, e.h = 2.2f;
        add(e);
    }
    text(67.0f, 37.8f, "MIC/LINE");
    plate(66.2f, 62.6f, 27.6f, 35.9f, 0xff77787b, 1.6f);   // the latching XLR socket: plate, ring, insert, pins
    plate(66.2f, 62.6f, 26.9f, 35.2f, 0xffc6c7c9, 1.3f);
    plate(66.2f, 64.8f, 18.0f, 18.0f, 0xff9c9da0, 9.0f);
    plate(66.2f, 64.8f, 16.2f, 16.2f, 0xff0b0b0c, 8.1f);
    plate(66.2f, 64.8f, 12.4f, 12.4f, 0xff2a2a2d, 6.2f);
    for (auto [px, py] : {std::pair{-3.0f, -1.7f}, std::pair{3.0f, -1.7f}, std::pair{0.0f, 3.0f}}) plate(66.2f + px, 64.8f + py, 2.3f, 2.3f, 0xff050505, 1.15f);
    plate(66.2f, 50.2f, 7.4f, 4.0f, 0xffe2e2e2, 0.5f);   // the latch
    text(66.2f, 50.2f, "PUSH", 1.0f, E::Centre, 0xff2a2a2a);
    hole(56.0f, 47.4f, 1), hole(76.4f, 77.8f, 1);
    hline(80.0f, 103.7f, 66.9f, L.ink);   // MIC/LINE takes in the jack too
    text(98.5f, 37.8f, "LEVEL");
    knob(98.5f, 52.3f, "input", -1, kKnob);
    scale10(98.5f, 52.3f, kKnob);
    jack(98.5f, 73.3f);

    // ---- output: direct / effect level (top), total level and phones (bottom)
    text(150.6f, 3.9f, "OUTPUT", 2.3f);
    text(136.2f, 7.4f, "DIRECT LEVEL");
    text(165.1f, 7.4f, "EFFECT LEVEL");
    knob(136.2f, 21.6f, "direct", -1, kKnob), scale10(136.2f, 21.6f, kKnob);
    knob(165.1f, 21.6f, "effect", -1, kKnob), scale10(165.1f, 21.6f, kKnob);
    text(136.2f, 37.8f, "TOTAL LEVEL");
    knob(136.2f, 51.5f, "output", -1, kKnob), scale10(136.2f, 51.5f, kKnob);
    text(136.2f, 65.4f, "PHONES");
    jack(136.2f, 73.6f);

    // ---- tune: ticks, a flat at the low end and a sharp at the high end
    text(201.1f, 3.9f, "TUNE", 2.3f);
    knob(201.1f, 21.6f, "tune", -1, kKnob);
    ticks(201.1f, 21.6f, 11, kKnob / 2 + 0.6f, kKnob / 2 + 2.6f);
    {
        const float r = kKnob / 2 + 3.9f, a0 = angle(0, 11), a1 = angle(10, 11);
        const float fx = 201.1f + std::sin(a0) * r, fy = 21.6f - std::cos(a0) * r;   // the flat
        seg(fx - 0.35f, fy - 1.05f, fx - 0.35f, fy + 0.75f, 0.24f, L.ink);
        seg(fx - 0.35f, fy - 0.05f, fx + 0.2f, fy - 0.3f, 0.22f, L.ink);
        seg(fx + 0.2f, fy - 0.3f, fx + 0.45f, fy + 0.05f, 0.22f, L.ink);
        seg(fx + 0.45f, fy + 0.05f, fx - 0.35f, fy + 0.75f, 0.22f, L.ink);
        const float sx = 201.1f + std::sin(a1) * r, sy = 21.6f - std::cos(a1) * r;   // the sharp
        seg(sx - 0.3f, sy - 0.85f, sx - 0.3f, sy + 0.95f, 0.18f, L.ink), seg(sx + 0.3f, sy - 0.95f, sx + 0.3f, sy + 0.85f, 0.18f, L.ink);
        seg(sx - 0.7f, sy - 0.15f, sx + 0.7f, sy - 0.45f, 0.3f, L.ink), seg(sx - 0.7f, sy + 0.45f, sx + 0.7f, sy + 0.15f, 0.3f, L.ink);
    }

    // ---- mode keys (black, an LED in each), chorus and unison (grey caps, an LED in each)
    text(186.6f, 37.8f, "MODE", 2.3f);
    struct K {
        float cx, cy;
        int id, led;
        const char* legend;
    };
    const K mode[6] = {{170.4f, 54.0f, KeyVocoder, 2, "VOCODER"},   {185.0f, 54.0f, KeyHarmonize, 3, "HARMONIZE"},
                       {207.6f, 54.0f, KeyChorus, 0, "CHORUS"},     {170.4f, 73.3f, KeyIntWave, 4, "INT WAVE"},
                       {185.0f, 73.3f, KeyPitchShift, 5, "PITCH SHIFT"}, {207.6f, 73.3f, KeyUnison, 1, "UNISON"}};
    for (auto& k : mode) {
        const bool grey = k.id == KeyChorus || k.id == KeyUnison;
        text(k.cx, k.cy - 7.4f, k.legend);
        key(k.cx, k.cy, k.id, "", grey ? E::ColourSquare : E::DarkSquare, grey ? 0xff96979a : 0);
        led(k.cx, k.cy, LedKeys + k.led, kRed, 1.25f);
    }

    // ---- the display: a grey legend strip over the smoked window, an LED package per digit pair
    // (positions and sizes measured from the photos)
    plate(291.65f, 6.55f, 137.5f, 3.7f, 0xff4f5561, 0.2f);
    text(240.8f, 6.55f, "MIDI INDICATOR", 1.6f);
    text(271.9f, 6.55f, "PROGRAM NO.", 1.6f);
    text(305.3f, 6.55f, "PARAMETER NO.", 1.6f);
    text(338.9f, 6.55f, "VALUE", 1.6f, E::Centre, kBlue);
    {
        E w;
        w.kind = E::Window;
        w.x = 222.9f, w.y = 11.2f, w.w = 137.5f, w.h = 18.4f, w.colour = 0xff170b0b;
        add(w);
    }
    led(241.7f, 20.9f, LedMidi, kRed, 1.3f);   // the MIDI indicator: an LED behind a printed grid
    for (int i = 0; i <= 7; i++) vline(232.75f + 17.9f * float(i) / 7.0f, 15.95f, 25.85f, 0xff857a7c);
    for (int j = 0; j <= 5; j++) hline(232.75f, 250.65f, 15.95f + 9.9f * float(j) / 5.0f, 0xff857a7c);
    {
        const float pc[3] = {272.5f, 305.9f, 339.4f};
        for (int k = 0; k < 3; k++) {
            plate(pc[k], 21.8f, 23.0f, 13.7f, 0xff261313, 0.3f);
            for (int j = 0; j < 2; j++) {
                E d;
                d.kind = E::Digit;
                d.w = 8.9f, d.h = 11.0f, d.x = pc[k] + (j ? 5.9f : -5.9f) - d.w / 2, d.y = 15.0f, d.id = 2 * k + j;
                d.style = E::Seven;
                d.colour = kRed;
                d.size = 1.6f;
                add(d);
            }
        }
    }

    // ---- the model name in the maker's italic outline lettering (the maker's logo above it is
    // left off). Drawn as outlines (each letter's edge and its counters' edges, o mm wide), not a font.
    {
        constexpr float H = 9.6f, slant = 0.32f, o = 0.42f, X0 = 372.9f, Y0 = 13.5f;
        auto arc = [](Poly& p, float cx, float cy, float r, float a0, float a1) {
            for (int i = 0; i <= 6; i++) {
                const float a = (a0 + (a1 - a0) * float(i) / 6.0f) * pi / 180.0f;
                const std::pair<float, float> v{cx + r * std::cos(a), cy + r * std::sin(a)};
                if (p.empty() || std::hypot(v.first - p.back().first, v.second - p.back().second) > 1e-3f) p.push_back(v);
            }
        };
        auto rrect = [&](float x0, float y0, float x1, float y1, float rtl, float rtr, float rbr, float rbl) {
            Poly p;
            arc(p, x0 + rtl, y0 + rtl, rtl, 180, 270), arc(p, x1 - rtr, y0 + rtr, rtr, 270, 360);
            arc(p, x1 - rbr, y1 - rbr, rbr, 0, 90), arc(p, x0 + rbl, y1 - rbl, rbl, 90, 180);
            return p;
        };
        auto area2 = [](const Poly& p) {
            float a = 0;
            for (size_t i = 0; i < p.size(); i++) {
                const auto &u = p[i], &v = p[(i + 1) % p.size()];
                a += u.first * v.second - v.first * u.second;
            }
            return a;
        };
        auto inset = [](const Poly& p, float d) {   // p clockwise on the page; d > 0 moves its edges inwards
            const size_t n = p.size();
            Poly q(n);
            for (size_t i = 0; i < n; i++) {
                const auto &a = p[(i + n - 1) % n], &b = p[i], &c = p[(i + 1) % n];
                const float l1 = std::hypot(b.first - a.first, b.second - a.second), l2 = std::hypot(c.first - b.first, c.second - b.second);
                const float n1x = -(b.second - a.second) / l1, n1y = (b.first - a.first) / l1;
                const float n2x = -(c.second - b.second) / l2, n2y = (c.first - b.first) / l2;
                const float m = d / std::max(0.25f, 1.0f + n1x * n2x + n1y * n2y);
                q[i] = {b.first + (n1x + n2x) * m, b.second + (n1y + n2y) * m};
            }
            return q;
        };
        std::string d;
        auto emit = [&](const Poly& p, bool reverse) {
            for (size_t i = 0; i < p.size(); i++) {
                const auto& v = reverse ? p[p.size() - 1 - i] : p[i];
                std::snprintf(buf, sizeof buf, "%c%.3f %.3f ", i ? 'L' : 'M', v.first, v.second);
                d += buf;
            }
            d += "Z ";
        };
        auto glyph = [&](float gx, const Poly& outer, const std::vector<Poly>& counters) {
            auto place = [&](Poly p) {   // upright glyph millimetres -> the panel, sheared to the italic
                for (auto& v : p) v = {X0 + gx + v.first + (H - v.second) * slant, Y0 + v.second};
                if (area2(p) < 0) std::reverse(p.begin(), p.end());
                return p;
            };
            const Poly P = place(outer);
            emit(P, false), emit(inset(P, o), true);   // non-zero winding: the ring between them fills
            for (auto& c : counters) {
                const Poly C = place(c);
                emit(inset(C, -o), false), emit(C, true);
            }
        };
        glyph(0.0f, rrect(0, 0, 6.4f, H, 0.3f, 2.6f, 2.6f, 0.3f), {rrect(2.0f, 2.0f, 4.4f, H - 2.0f, 0.15f, 0.6f, 0.6f, 0.15f)});   // D
        glyph(7.2f, {{0, 0}, {2.1f, 0}, {3.18f, 5.2f}, {3.42f, 5.2f}, {4.5f, 0}, {6.6f, 0}, {4.6f, H}, {2.0f, H}}, {});         // V
        {
            Poly p;   // P
            arc(p, 0.3f, 0.3f, 0.3f, 180, 270), arc(p, 3.8f, 2.4f, 2.4f, 270, 360), arc(p, 3.8f, 3.6f, 2.4f, 0, 90);
            p.push_back({2.0f, 6.0f}), p.push_back({2.0f, H}), p.push_back({0, H});
            glyph(14.6f, p, {rrect(2.0f, 2.0f, 4.2f, 4.0f, 0.1f, 0.4f, 0.4f, 0.1f)});
        }
        glyph(21.7f, rrect(0, 3.95f, 3.2f, 5.65f, 0.3f, 0.3f, 0.3f, 0.3f), {});                                               // -
        glyph(25.8f, {{1.0f, 0}, {3.8f, 0}, {3.8f, H}, {1.8f, H}, {1.8f, 2.5f}, {0, 2.5f}}, {});                                // 1
        path(d, X0, Y0, X0 + 29.6f + H * slant, Y0 + H, kBlue);
    }
    text(370.6f, 25.4f, "DIGITAL VOICE PROCESSOR", 1.75f, E::Left);

    // ---- programmer: write switch, PROGRAM / PARAMETER / WRITE / BANK HOLD, number keys
    text(290.8f, 37.6f, "PROGRAMMER", 2.3f);
    {
        E s;   // the slide switch (left = ENABLE)
        s.kind = E::Switch;
        s.x = 240.6f - 6.0f, s.y = 72.5f - 1.9f, s.w = 12.0f, s.h = 3.8f, s.id = InWrite, s.style = 2;
        add(s);
    }
    text(234.0f, 72.5f, "ENABLE", 1.5f, E::Right);
    text(247.4f, 72.5f, "DISABLE", 1.5f, E::Left);
    vline(241.9f, 65.1f, 70.6f, L.ink), hline(241.75f, 259.9f, 65.1f, L.ink);   // the switch belongs to WRITE
    const K prog[4] = {{265.8f, 53.6f, KeyProgram, 6, "PROGRAM"},
                       {280.0f, 53.6f, KeyParameter, 7, "PARAMETER"},
                       {265.8f, 72.5f, KeyWrite, -1, "WRITE"},
                       {280.0f, 72.5f, KeyBankHold, -1, "BANK HOLD"}};
    for (auto& k : prog) {
        text(k.cx, k.cy - 7.4f, k.legend);
        if (k.id == KeyWrite) key(k.cx, k.cy, k.id, "", E::ColourSquare, 0xffe23a2a);   // a red cap
        else key(k.cx, k.cy, k.id);
        if (k.led >= 0) led(k.cx, k.cy, LedKeys + k.led, kRed, 1.25f);
    }
    const float nx[4] = {299.4f, 314.6f, 329.8f, 345.4f};
    for (int i = 0; i < 8; i++) {
        const float cx = nx[i % 4], cy = i < 4 ? 72.5f : 53.6f;
        static const char* legend[8] = {"1", "2", "3", "4", "5", "6", "7", "8"};
        text(cx, cy - 7.4f, legend[i], 2.0f);
        key(cx, cy, KeyNum1 + i, legend[i]);
    }

    // ---- value editor (a blue legend): the knob and its ticks, DOWN / UP
    text(382.9f, 37.8f, "VALUE EDITOR", 2.2f, E::Centre, kBlue);
    knob(382.0f, 51.0f, "", InEdit, 14.0f);
    ticks(382.0f, 51.0f, 11, 7.9f, 9.9f);
    text(374.7f, 62.1f, "DOWN", 1.5f), text(390.0f, 62.1f, "UP", 1.5f);
    tri(374.7f, 65.3f, false), tri(390.0f, 65.3f, true);
    key(374.7f, 73.2f, KeyDown, "DOWN");
    key(390.0f, 73.2f, KeyUp, "UP");

    // ---- power (drawn; the unit is always on here): a black push button
    text(423.3f, 37.8f, "POWER", 2.3f);
    plate(423.3f, 64.6f, 13.6f, 7.9f, 0xff030303, 0.8f);    // the bezel
    plate(423.3f, 64.6f, 12.4f, 6.7f, 0xff2c2d31, 0.5f);    // the button's face
    plate(423.3f, 65.3f, 12.4f, 5.3f, 0xff222326, 0.5f);
    plate(423.3f, 61.6f, 11.8f, 0.6f, 0xff6e7076, 0.3f);    // its top edge catching the light

    L.inputs = {{InEdit, "value editor", 0, 255, 128}, {InWrite, "write switch", 0, 1, 0}};
    L.notes = "Keys go straight to the firmware's key scan (computer keys: 1-8, arrows for DOWN / UP). The "
              "VALUE EDITOR knob is the firmware's own pot. TUNE and the levels are host parameters. The INPUT "
              "LEVEL LEDs show the input after its level knob, with the ADC's full scale at +10 dB, as the panel's "
              "meter driver is set. Not modelled: the input attenuator (the plugin's Input does its job), the "
              "power switch.";
    return L;
}

}  // namespace dvp1plug
