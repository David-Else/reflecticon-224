// The DP/4 front panel for the kit's hardware mode (kit::PanelLayout). 19" 2U, millimetres.
//
// Drawn from photographs of a classic DP/4: one of the whole front by daylight, unpowered, straightened to the
// 483 x 88.9 mm face, and two of powered units for the lit display, digits and LEDs. Positions are measured off
// the straightened photograph (to about 0.3 mm; the knobs from the centres of their printed tick rings, as their
// caps stand out of the face); colours are sampled from the photographs. The two-digit module and the keys are
// the DP/2's (dp2_panel.hpp), drawn alike. The maker's name and logo are left off.
//
// Every LED drawn lights from its real source: the OS's LED commands (core/panel.h: the key LEDs, the units'
// active and bypassed LEDs, the digits and the MIDI point, which is the right digit's point) or, for the
// Signal and Peak LEDs, the gate array's level outputs (core/SOURCE.md, "The Signal/Peak LEDs"). The classic
// face has two of them per input, "signal" and "peak"; the DP/4+ keypad board's third, yellow LED (the 12DB
// line, id LedLevel + 3k + 1) is still reported but not drawn. The routing diagrams carry no LEDs on the
// classic unit (the DP/4+'s four input-configuration LEDs, 1SRC-4SRC, which OS 1.15 never lights: they would
// be LED numbers 7, 8, 14 and 15, which no call site or table in it names, and none lights after any of the
// 52 configuration loads, check_machine section 9).
//
// Drawn but not driven (artwork): the front input 1 jack and the power switch. The handles are left off. The
// DP/4+'s Phones jack, Mic Gain and Mute Outputs buttons are not on the classic face (its button test has neither
// button).
//
// The panel's own controller is not emulated (its ROM is not dumped): the OS talks to it over the 6850
// ACIA, whose commands are decoded (core/panel.h), so the display, digits and LEDs are what the OS
// writes, and a key here is the byte the panel would send.
//
// Ids:
//   keys     the panel's raw key codes: 0 CONFIG, 1-4 units D C B A, 5 SYSTEM, 6 EDIT, 8 CANCEL,
//            10 WRITE, 11 right, 12 left, 13 SELECT; the data entry knob (an Encoder) as two keys, 20 one
//            detent counter-clockwise (down), 21 one clockwise (up). 7 and 15 are the footswitches (rear
//            jacks, not drawn); 9 and 14 are invalid codes.
//   LEDs     the OS's LED numbers 0-31: 0 CONFIG, 1-4 unit D C B A active (yellow), 5 SYSTEM, 6 EDIT, 13 SELECT,
//            9-12 unit D C B A bypassed (red), 16-23 the left digit, 24-31 the right (as digits);
//            32-43 the level LEDs of inputs 1-4, three each (green, yellow, red), from the converters'
//            codes as the gate array tests them (Engine::take_level_leds): its outputs, not the OS's. The
//            face shows each input's green as "signal" and red as "peak"
//   digits   0 left, 1 right: the number of the configuration or preset shown
//   alpha    the 2 x 16 LCD, line 1 then line 2 (as text, for checks and the readouts)
//   pixels   the same LCD as dots (kLcdGlass): the module's A00 characters, the OS's own glyphs ($0D, the
//            feedback arrow; $0E, a block) and its underline cursor, as the hardware panel draws them
//   pots     the input and output knobs, each its own channel's level: "input1".."input4" (before converters
//            1-4) over "output1".."output4" (after DACs 1-4)
#pragma once
#include "../../shared/core/hd44780.hpp"
#include "../../shared/core/panel.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace dp4plug {

enum Dp4Key {
    KeyConfig = 0, KeyD = 1, KeyC = 2, KeyB = 3, KeyA = 4, KeySystem = 5, KeyEdit = 6, KeyCancel = 8, KeyWrite = 10,
    KeyRight = 11, KeyLeft = 12, KeySelect = 13, KeyKnobDown = 20, KeyKnobUp = 21
};
constexpr int kOsLeds = 32, kLevelLeds = 12, kLeds = kOsLeds + kLevelLeds, kDigits = 2, kLcd = 32;
// The LCD's glass in dot pitches: 16 cells of 5 x 8 dots, a dot's pitch between them, the lines 9 dot rows apart, two
// dots of margin; over the 58.2 x 13.2 mm glass that is a 0.59 x 0.66 mm pitch, characters 3.5 mm apart and lines
// 5.9 mm apart, as in the photographs.
constexpr kit::hd44780::Glass kLcdGlass{16, 2, 2, 2, 9, 99, 20};
enum Dp4Led {
    LedConfig = 0, LedSelD = 1, LedSelC = 2, LedSelB = 3, LedSelA = 4, LedSystem = 5, LedEdit = 6, LedBypD = 9,
    LedBypC = 10, LedBypB = 11, LedBypA = 12, LedSelect = 13,
    LedLevel = 32   // input k's Signal (green), middle (yellow), Peak (red): LedLevel + 3k + 0..2
};

inline kit::PanelLayout dp4_layout() {
    using E = kit::PanelElement;
    // the photographs' colours; the lit LEDs and LCD from a straight photo of a powered unit by neutral light
    constexpr uint32_t kFace = 0xff1c1d1e, kWhite = 0xfff0f0ee, kGrey = 0xffa0a1a2, kTick = 0xffc4c5c6,
                       kYellow = 0xfff8d43c, kRed = 0xffff2040, kGreen = 0xffb0d828, kDigitRed = 0xffff2a50;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = kFace;
    L.ink = kWhite;
    L.legend_face = kit::Grotesque, L.legend_weight = 400;   // Helvetica, lower case
    L.leds = kLeds;
    L.digits = kDigits;
    L.alpha = kLcd;
    L.pixel_w = kLcdGlass.w;
    L.pixel_h = kLcdGlass.h;
    L.notes = "Drawn from photographs of a classic DP/4. Each level knob is its own channel's: inputs 1-4 on the top "
              "row, outputs 1-4 below. The panel's own controller is not emulated; the display, digits and key LEDs "
              "are what the OS sends it; the signal and peak LEDs light from the converters' levels, as the gate "
              "array lights them. Drawn but not driven: the input 1 jack and the power switch. The maker's name and "
              "logo are left off.";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, uint32_t colour, float size, int just = E::Centre) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = s, e.colour = colour, e.size = size, e.style = just;
        add(e);
    };
    // a rectangular LED lens w x h centred on (cx, cy)
    auto led = [&](float cx, float cy, int id, uint32_t colour, float w = 3.0f, float h = 2.2f) {
        E e;
        e.kind = E::Led, e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.colour = colour, e.style = E::LedBar;
        add(e);
    };
    auto path = [&](float x0, float y0, float x1, float y1, const std::string& d, uint32_t colour) {
        E e;
        e.kind = E::Path, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.text = d, e.colour = colour;
        add(e);
    };
    auto fmt = [](const char* f, auto... v) {
        char b[512];
        std::snprintf(b, sizeof b, f, double(v)...);
        return std::string(b);
    };
    auto rect = [&](float x0, float y0, float x1, float y1) { return fmt("M %.3f %.3f H %.3f V %.3f H %.3f Z ", x0, y0, x1, y1, x0); };
    // a printed outline t wide: the rectangle, less its inside (wound the other way)
    auto outline = [&](float x0, float y0, float x1, float y1, float t) {
        return rect(x0, y0, x1, y1) + fmt("M %.3f %.3f V %.3f H %.3f V %.3f Z ", x0 + t, y0 + t, y1 - t, x1 - t, y0 + t);
    };
    auto round_rect = [&](float x0, float y0, float x1, float y1, float r) {
        return fmt("M %.3f %.3f H %.3f A %.3f %.3f 0 0 1 %.3f %.3f V %.3f A %.3f %.3f 0 0 1 %.3f %.3f H %.3f A %.3f %.3f 0 0 1 "
                   "%.3f %.3f V %.3f A %.3f %.3f 0 0 1 %.3f %.3f Z ",
                   x0 + r, y0, x1 - r, r, r, x1, y0 + r, y1 - r, r, r, x1 - r, y1, x0 + r, r, r, x0, y1 - r, y0 + r, r, r, x0 + r, y0);
    };
    auto circle = [&](float cx, float cy, float r) {
        return fmt("M %.3f %.3f A %.3f %.3f 0 1 1 %.3f %.3f A %.3f %.3f 0 1 1 %.3f %.3f Z ", cx - r, cy, r, r, cx + r, cy, r, r, cx - r, cy);
    };
    // a bar of width t from (x0, y0) to (x1, y1)
    auto bar = [&](float x0, float y0, float x1, float y1, float t) {
        const float l = std::hypot(x1 - x0, y1 - y0), nx = -(y1 - y0) / l * t / 2, ny = (x1 - x0) / l * t / 2;
        return fmt("M %.3f %.3f L %.3f %.3f L %.3f %.3f L %.3f %.3f Z ", x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny);
    };
    constexpr float kLine = 0.35f;   // the printed lines
    // the model's lettering, traced from the photographs: strokes t wide along centrelines, every piece wound the
    // same way (anticlockwise, as bar() is) so that where they overlap they still fill
    auto ring = [&](float cx, float cy, float r, float t, float a0, float a1) {   // a quarter round, a0 < a1 (degrees, clockwise from 3 o'clock)
        const float o = r + t / 2, i = r - t / 2, b0 = a0 * 3.14159265f / 180.0f, b1 = a1 * 3.14159265f / 180.0f;
        return fmt("M %.3f %.3f A %.3f %.3f 0 0 0 %.3f %.3f L %.3f %.3f A %.3f %.3f 0 0 1 %.3f %.3f Z ", cx + o * std::cos(b1), cy + o * std::sin(b1), o,
                   o, cx + o * std::cos(b0), cy + o * std::sin(b0), cx + i * std::cos(b0), cy + i * std::sin(b0), i, i, cx + i * std::cos(b1),
                   cy + i * std::sin(b1));
    };
    auto dot = [&](float cx, float cy, float r) {
        return fmt("M %.3f %.3f A %.3f %.3f 0 1 0 %.3f %.3f A %.3f %.3f 0 1 0 %.3f %.3f Z ", cx - r, cy, r, r, cx + r, cy, r, r, cx - r, cy);
    };
    // D and P: a stem, and a bowl with round corners at the right (outer radius r) from y0 to y1
    auto bowl = [&](float x0, float x1, float y0, float y1, float r, float t) {
        const float h = t / 2, c = x1 - r;
        return bar(x0 + h, y0 + h, c, y0 + h, t) + bar(x0 + h, y1 - h, c, y1 - h, t) + bar(x1 - h, y0 + r, x1 - h, y1 - r, t) +
               ring(c, y0 + r, r - h, t, 270.0f, 360.0f) + ring(c, y1 - r, r - h, t, 0.0f, 90.0f);
    };

    // the rack ears' slots
    for (const float x : {7.0f, 476.0f})
        for (const float y : {6.5f, 82.4f}) {
            E h;
            h.kind = E::Hole, h.x = x - 4.5f, h.y = y - 3.25f, h.w = 9.0f, h.h = 6.5f;
            add(h);
        }
    // the features, printed in grey under where the logo is
    text(27.8f, 28.7f, "24 bit dynamic effects", kGrey, 2.6f, E::Left);
    text(27.8f, 34.4f, "16 bit A/D - D/A", kGrey, 2.6f, E::Left);
    text(27.8f, 40.1f, "4 channel processing", kGrey, 2.6f, E::Left);
    text(27.8f, 45.8f, "modular architecture", kGrey, 2.6f, E::Left);

    // the front input 1 jack: its nut and socket (artwork)
    path(37.8f, 63.3f, 46.2f, 71.7f, circle(42.0f, 67.5f, 4.2f), 0xff0a0a0a);
    path(37.8f, 63.3f, 46.2f, 71.7f, circle(42.0f, 67.5f, 3.9f), 0xff3a3a3c);
    path(37.8f, 63.3f, 46.2f, 71.7f, circle(42.0f, 67.5f, 3.2f), 0xff1a1a1b);
    path(37.8f, 63.3f, 46.2f, 71.7f, circle(42.0f, 67.5f, 1.9f), 0xff020202);
    text(42.3f, 76.2f, "input 1", kWhite, 2.4f);

    // the level knobs: inputs over outputs, channels 1-4; spun caps on knurled skirts, 11 ticks round each,
    // the signal and peak LEDs over each input
    static const char* const kNum[4] = {"1", "2", "3", "4"};
    for (int k = 0; k < 4; k++) {
        const float x = 84.0f + 26.73f * float(k);
        for (const float y : {34.5f, 58.6f}) {
            std::string ticks;
            for (int i = 0; i <= 10; i++) {
                const float a = (-150.0f + 30.0f * float(i)) * 3.14159265f / 180.0f, s = std::sin(a), c = std::cos(a);
                ticks += bar(x + s * 7.3f, y - c * 7.3f, x + s * 8.6f, y - c * 8.6f, 0.45f);
            }
            path(x - 8.8f, y - 8.8f, x + 8.8f, y + 8.8f, ticks, kTick);
            E e;
            e.kind = E::Pot, e.x = x - 6.8f, e.y = y - 6.8f, e.w = e.h = 13.6f;
            e.param = std::string(y < 40.0f ? "input" : "output") + kNum[k];
            e.style = int(E::Dial300) | int(E::PotSpun);   // the usual pot: full level at 5 o'clock (the 1993 guide's level settings)
            add(e);
        }
        text(x, 44.6f, "input", kWhite, 2.5f);
        text(x, 69.2f, "output", kWhite, 2.5f);
        text(x, 77.3f, kNum[k], kWhite, 4.0f);
        text(x - 5.7f, 14.2f, "peak", kWhite, 2.3f, E::Left);
        text(x - 5.7f, 20.2f, "signal", kWhite, 2.3f, E::Left);
        led(x + 5.8f, 14.5f, LedLevel + 3 * k + 2, kRed, 4.0f, 2.4f);
        led(x + 5.8f, 20.5f, LedLevel + 3 * k + 0, kGreen, 4.0f, 2.4f);
    }

    // the model name, traced, and the line beside it
    {
        constexpr float t = 0.95f, y0 = 7.5f, y1 = 14.1f, h = t / 2;
        path(193.9f, y0, 202.0f, y1, bar(193.9f + h, y0, 193.9f + h, y1, t) + bowl(193.9f, 202.0f, y0, y1, 2.0f, t), kWhite);    // D
        path(203.0f, y0, 210.3f, y1, bar(203.0f + h, y0, 203.0f + h, y1, t) + bowl(203.0f, 210.3f, y0, 11.6f, 1.5f, t), kWhite);  // P
        path(209.7f, y0, 213.9f, y1, fmt("M 209.7 %.3f H 210.6 L 213.9 %.3f H 213.0 Z", y1, y0), kWhite);                      // /
        path(213.5f, y0, 221.1f, y1,                                                                                           // 4
             bar(219.6f, y0, 219.6f, y1, t) + bar(219.15f, y0 + h, 213.5f + h, 12.35f, t) + dot(219.15f, y0 + h, h) +
                 dot(213.5f + h, 12.35f, h) + bar(213.5f + h, 12.35f, 221.1f, 12.35f, t),
             kWhite);
    }
    text(229.1f, 11.4f, "parallel effects processor", kWhite, 4.4f, E::Left), L.elements.back().font = kit::lettering(kit::Grotesque, 700);   // bold on the unit

    // the display window: the two red digits (the configuration or preset number; the right one's point is MIDI)
    // and the 2 x 16 LCD, a negative one: yellow-green characters lit through dark olive glass
    path(193.6f, 19.0f, 305.5f, 44.9f, round_rect(193.6f, 19.0f, 305.5f, 44.9f, 0.5f), 0xff0a0a0b);
    path(193.8f, 19.0f, 305.3f, 19.45f, rect(193.8f, 19.0f, 305.3f, 19.45f), 0xff6c6c6e);   // its top edge catches the light
    {
        E w;
        w.kind = E::Window, w.x = 198.85f, w.y = 23.4f, w.w = 25.2f, w.h = 16.6f, w.colour = 0xff430b0e;
        add(w);
        for (int d = 0; d < kDigits; d++) {
            E g;
            g.kind = E::Digit, g.x = 199.65f + 13.0f * float(d), g.y = 24.15f, g.w = 10.55f, g.h = 15.1f, g.id = d;
            g.colour = kDigitRed, g.size = 1.9f;
            add(g);
        }
    }
    {
        E w;
        // the colours sampled from photographs of five powered units (the glass #353c03 in the best-lit one, the
        // characters #59d234 to #e5db85 with the cameras' white balance)
        constexpr uint32_t kGlass = 0xff3d4612, kLit = 0xffe6ec64;
        w.kind = E::Window, w.x = 242.3f, w.y = 25.8f, w.w = 58.2f, w.h = 13.2f, w.colour = kGlass;
        add(w);
        E p;
        p.kind = E::Pixels, p.x = w.x, p.y = w.y, p.w = w.w, p.h = w.h, p.colour = kLit, p.style = int(kGlass);
        add(p);
    }
    path(222.1f, 46.5f, 227.7f, 48.7f, rect(222.1f, 46.5f, 222.45f, 48.7f) + rect(222.1f, 48.35f, 227.7f, 48.7f), kWhite);
    text(228.6f, 48.5f, "MIDI", kWhite, 1.8f, E::Left);

    // the keys: black caps 15 x 10, their legends printed under them, second functions in grey
    constexpr float kKeyTop = 64.3f, kKeyW = 15.0f, kKeyH = 10.0f, kLegend = 77.2f, kSecond = 81.3f;
    auto key = [&](float x0, int id, const char* hotkey) {
        E e;
        e.kind = E::Key, e.x = x0, e.y = kKeyTop, e.w = kKeyW, e.h = kKeyH, e.id = id, e.style = E::DarkSquare, e.hotkey = hotkey;
        add(e);
        return x0 + kKeyW / 2;
    };
    {
        float c = key(193.6f, KeyWrite, "w");
        text(c, kLegend, "Write", kWhite, 2.8f), text(c, kSecond, "Copy", kGrey, 2.8f);
        c = key(209.7f, KeyCancel, "x");
        text(c, kLegend, "Cancel", kWhite, 2.8f), text(c, kSecond, "Undo", kGrey, 2.8f);
        c = key(231.3f, KeyLeft, "[");
        path(c - 3.4f, 75.5f, c + 3.4f, 78.5f, fmt("M %.3f %.3f L %.3f %.3f V %.3f Z", c - 3.4f, 77.0f, c + 3.4f, 75.5f, 78.5f), kWhite);
        c = key(247.3f, KeyRight, "]");
        path(c - 3.4f, 75.5f, c + 3.4f, 78.5f, fmt("M %.3f %.3f L %.3f %.3f V %.3f Z", c + 3.4f, 77.0f, c - 3.4f, 75.5f, 78.5f), kWhite);
        c = key(268.3f, KeySelect, "\r");
        text(c, kLegend, "Select", kWhite, 2.8f), led(c, 57.5f, LedSelect, kYellow);
        c = key(284.3f, KeyEdit, "e");
        text(c, kLegend, "Edit", kWhite, 2.8f), text(c, kSecond, "Compare", kGrey, 2.8f), led(c, 57.5f, LedEdit, kYellow);
        c = key(300.3f, KeySystem, "m");
        text(c, kLegend, "System", kWhite, 2.8f), text(c, kSecond, "MIDI", kGrey, 2.8f), led(c, 57.5f, LedSystem, kYellow);
    }
    // the units: each key's active LED (yellow: the unit the keys and knob act on) over it, its bypassed LED
    // (red) to the left; a second press bypasses. Config's LED, and a second press bypasses all four
    {
        const struct {
            float x0;
            int key, on, byp;
            const char *legend, *hotkey;
        } units[4] = {{322.4f, KeyA, LedSelA, LedBypA, "A", "a"}, {338.4f, KeyB, LedSelB, LedBypB, "B", "b"},
                      {354.4f, KeyC, LedSelC, LedBypC, "C", "c"}, {370.4f, KeyD, LedSelD, LedBypD, "D", "d"}};
        std::string brackets = rect(323.6f, 53.1f - kLine / 2, 406.75f, 53.1f + kLine / 2) + rect(329.7f, 61.6f - kLine / 2, 406.75f, 61.6f + kLine / 2);
        for (const auto& u : units) {
            const float c = key(u.x0, u.key, u.hotkey);
            text(c, 77.5f, u.legend, kWhite, 4.2f);
            led(c, 57.5f, u.on, kYellow);
            led(c - 6.1f, 57.5f, u.byp, kRed);
            brackets += rect(c - 6.1f - kLine / 2, 53.1f, c - 6.1f + kLine / 2, 54.6f) + rect(c - kLine / 2, 59.6f, c + kLine / 2, 61.6f);
        }
        const float c = key(386.4f, KeyConfig, "g");
        text(c, 77.0f, "Config", kWhite, 2.8f);
        led(c, 57.5f, LedConfig, kYellow);
        brackets += rect(c - kLine / 2, 59.6f, c + kLine / 2, 61.6f) + rect(403.4f, 68.7f - kLine / 2, 406.75f, 68.7f + kLine / 2);
        path(323.4f, 52.9f, 406.8f, 68.9f, brackets, kWhite);
        text(408.0f, 53.3f, "bypassed", kWhite, 2.4f, E::Left);
        text(408.0f, 61.5f, "active", kWhite, 2.4f, E::Left);
        text(408.0f, 68.7f, "bypass all", kWhite, 2.4f, E::Left);
    }

    // the data entry knob: a large spun cap, no pointer; one detent a key press, counter-clockwise down
    {
        constexpr float cx = 335.0f, cy = 31.5f, d = 33.5f * 1.1f;   // the skirt 33.5 mm, with room for its shadow
        E e;
        e.kind = E::Encoder, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.id = KeyKnobDown, e.style = E::EncoderSpun;
        e.text = "Data Entry";
        add(e);
    }

    // the input configurations: the units in boxes, the inputs going in at the left, the outputs at the right
    {
        std::string art;
        auto box = [&](float x0, float y0, float x1, float y1) { art += outline(x0, y0, x1, y1, kLine); };
        auto in = [&](float x, float y, const char* n) {   // "n>" ending at the box's edge x
            art += bar(x - 2.0f, y - 0.9f, x - 0.4f, y, kLine) + bar(x - 0.4f, y, x - 2.0f, y + 0.9f, kLine);
            text(x - 2.3f, y, n, kWhite, 2.0f, E::Right);
        };
        auto out = [&](float x, float y, const char* n) {   // "-n" from the box's edge x
            art += rect(x, y - kLine / 2, x + 1.8f, y + kLine / 2);
            text(x + 2.2f, y, n, kWhite, 2.0f, E::Left);
        };
        auto letter = [&](float x, float y, const char* s) { text(x, y, s, kWhite, 2.0f); };
        text(407.3f, 8.0f, "input configurations", kWhite, 2.4f);
        // 1 source: A-D in one box, input 1, outputs 1 and 2
        box(371.0f, 11.8f, 380.8f, 33.6f);
        letter(375.9f, 16.8f, "A"), letter(375.9f, 20.8f, "B"), letter(375.9f, 24.8f, "C"), letter(375.9f, 28.8f, "D");
        in(371.0f, 23.0f, "1"), out(380.8f, 21.0f, "1"), out(380.8f, 25.0f, "2");
        // 2 source: A B and C D
        box(392.0f, 11.8f, 401.7f, 21.6f), box(392.0f, 23.8f, 401.7f, 33.6f);
        letter(396.85f, 14.8f, "A"), letter(396.85f, 18.8f, "B"), letter(396.85f, 26.8f, "C"), letter(396.85f, 30.8f, "D");
        in(392.0f, 16.9f, "1"), in(392.0f, 29.0f, "3");
        out(401.7f, 14.8f, "1"), out(401.7f, 18.8f, "2"), out(401.7f, 26.8f, "3"), out(401.7f, 30.8f, "4");
        // 3 source: A, B and C D
        box(413.2f, 12.0f, 422.8f, 15.4f), box(413.2f, 18.0f, 422.8f, 21.4f), box(413.2f, 23.8f, 422.8f, 33.6f);
        letter(418.0f, 13.7f, "A"), letter(418.0f, 19.7f, "B"), letter(418.0f, 26.8f, "C"), letter(418.0f, 30.8f, "D");
        in(413.2f, 13.7f, "1"), in(413.2f, 19.7f, "2"), in(413.2f, 28.7f, "3");
        out(422.8f, 13.7f, "1"), out(422.8f, 19.7f, "2"), out(422.8f, 26.8f, "3"), out(422.8f, 30.8f, "4");
        // 4 source: one box each
        static const char* const kUnit[4] = {"A", "B", "C", "D"};
        for (int u = 0; u < 4; u++) {
            const float y0 = 12.0f + 6.0f * float(u), yc = y0 + 1.7f;
            box(434.2f, y0, 443.8f, y0 + 3.4f);
            letter(439.0f, yc, kUnit[u]);
            in(434.2f, yc, kNum[u]), out(443.8f, yc, kNum[u]);
        }
        path(366.0f, 11.6f, 448.5f, 33.8f, art, kWhite);
        text(376.3f, 36.5f, "1 source", kWhite, 2.3f), text(397.0f, 36.5f, "2 source", kWhite, 2.3f);
        text(418.0f, 36.5f, "3 source", kWhite, 2.3f), text(439.2f, 36.5f, "4 source", kWhite, 2.3f);
    }

    // the power switch (artwork), measured off the daylight photograph: a black bezel lit along its top and left
    // edges, the rocker in its dark opening, pressed in at the bottom ("on" is the top): its upper end tilts out
    // to the light as a lit facet with a bright lower edge, the face below it nearly black
    path(427.0f, 53.1f, 442.2f, 75.6f, round_rect(427.0f, 53.1f, 442.2f, 75.6f, 0.8f), 0xff080809);          // the bezel's shadow
    path(427.3f, 53.4f, 441.9f, 75.3f, round_rect(427.3f, 53.4f, 441.9f, 75.3f, 0.6f), 0xff161618);          // its face
    path(427.7f, 53.5f, 441.5f, 53.9f, round_rect(427.7f, 53.5f, 441.5f, 53.9f, 0.2f), 0x70ffffff);          // its lit top edge
    path(427.4f, 53.8f, 427.75f, 75.0f, rect(427.4f, 53.8f, 427.75f, 75.0f), 0x26ffffff);                    // and left edge
    path(430.2f, 56.5f, 440.6f, 73.0f, round_rect(430.2f, 56.5f, 440.6f, 73.0f, 0.9f), 0xff030304);          // the opening
    path(430.8f, 57.3f, 440.0f, 72.4f, round_rect(430.8f, 57.3f, 440.0f, 72.4f, 1.0f), 0xff141416);          // the rocker
    path(430.85f, 60.6f, 431.15f, 71.6f, rect(430.85f, 60.6f, 431.15f, 71.6f), 0x16ffffff);                  // its left side
    path(431.4f, 71.95f, 439.4f, 72.3f, round_rect(431.4f, 71.95f, 439.4f, 72.3f, 0.15f), 0x14ffffff);       // its bottom edge
    path(431.0f, 57.5f, 439.8f, 60.4f,
         "M 431.900 57.500 H 438.900 Q 439.300 57.500 439.400 57.900 L 439.800 60.400 H 431.000 L 431.400 57.900 Q 431.500 57.500 "
         "431.900 57.500 Z",
         0xff38383b);                                                                                       // the lit facet
    path(431.0f, 60.05f, 439.8f, 60.4f, rect(431.0f, 60.05f, 439.8f, 60.4f), 0x60ffffff);                    // its lower edge
    path(431.1f, 57.6f, 431.45f, 60.3f, "M 431.450 57.900 L 431.100 60.300 H 431.400 L 431.700 57.700 Z", 0x30ffffff);   // its left edge
    text(434.5f, 50.2f, "on", kWhite, 2.4f);
    text(434.5f, 81.2f, "power", kWhite, 2.4f);
    return L;
}

}  // namespace dp4plug
