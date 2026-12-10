// The DP/2 front panel for the kit's hardware mode (kit::PanelLayout). 19" 1U, millimetres.
//
// Drawn from photographs of a unit: one of the whole front by daylight, unpowered, straightened to the
// 483 x 44.45 mm face, and one of a powered unit for the lit display and colours. Positions are measured off the
// straightened photograph (to about 0.3 mm; the knobs from the centres of their printed tick rings, as their caps
// stand out of the face); colours are sampled from the photographs. The two-digit module, the keys and the LEDs'
// colours are the DP/4's (dp4_panel.hpp), drawn alike. The keys' LEDs are lenses in the caps: one in each, amber, and in A and B a
// red bypassed lens beside it, as the DP/2 User's Guide v1.0 (Ensoniq part 9310 0188 01-A) draws them on pages 7
// and 8. The maker's name and logo are left off.
//
// Drawn but not driven (artwork): the power switch, the input 1 and phones jacks.
//
// The panel's own controller is not emulated (its ROM is not dumped): the OS talks to it over a serial
// link whose commands are decoded (core/panel.h), so the display, digits and LEDs are what the OS
// writes, and a key here is the byte the panel would send.
//
// Ids:
//   keys     the panel's raw key codes, found by pressing each in the emulator and reading the display:
//            13 Select, 9 Edit, 5 System/MIDI, 4 A, 3 B, 1 Config, 12 left, 11 right, 10 Write (Copy),
//            2 Cancel (Undo: it leaves the copy page, and puts back a unit's 1U preset just dialled in).
//            The data entry knob is an encoder: 20 one detent down, 21 one up.
//            Codes 14, 6, 15 and 7 are the rear panel's footswitch contacts 1-L, 1-R, 2-L and 2-R (the
//            guide's "Using Foot Switches": an SW-10 on the Foot Switch 1 jack, 1-L and 1-R). Found by
//            setting the SYSTEM/MIDI pages "Footswitch 1-L =" .. "2-R =" (pages 31-34) to Increment Preset
//            one at a time and pressing each code: only that contact's code steps the preset. With the
//            pages as the OS sets them (1-L DP2 Controller, 1-R Increment Preset, 2-L Decrement Song, 2-R
//            Increment Song, song 1 = preset 00) 6 steps to the next 2U preset, 7 and 15 load preset 00 and
//            14 shows nothing. Rear-panel jacks: not drawn.
//   LEDs     the OS's LED numbers: 2 Select, 1 Edit, 4 System/MIDI, 7 unit A, 6 unit B, 3 Config (the
//            keys' amber lenses; A's and B's are "active"); 15 A and 14 B bypassed (red); 11 "1src", 10 "2src"
//            (green; 11 lit on every 1-source configuration, 10 lit and 11 dark once configuration 52, "Select
//            1U Preset", A and B apart, is loaded). 16-23 and 24-31 are the two digits' segments (the left
//            digit's point is MIDI, the right one's Bank 2). 32-35 are the inputs'
//            signal and peak LEDs (32/33 input 1, 34/35 input 2), which are not the OS's: the 1.02 OS lights
//            no LED from the input level [M: private project round 11: a 1 kHz sine at -40 to +6 dB below full
//            scale on either input changes none of the LEDs it sends]. The DP/2 has no schematic. On the
//            DP/4+ (Digital Board 401024201 Rev C, sheet 3) the gate array U45 drives each input channel's
//            three level lines, CH1_30DB, CH1_12DB and CH1_6DB .. CH4_*: no comparator and no OS latch, the
//            gate array's own reading of the converter data. Each
//            line is stretched by a diode, 27K and 0.1 uF (CR200-203, R201-204, C200-204 on the 12DB lines;
//            CR3-6, R1-4, C1-3 and Q16-19 on the 6DB lines) and goes out on J12 to the Keypad-Display Board
//            401024101 Rev D (sheet 2, P4 "CHANNEL LEVEL LED'S", inverters U13/U14, LEDs L17-L28). The
//            thresholds are the nets' names: 30, 12 and 6 dB below the converter's full scale. Assumed for
//            the DP/2, as its pots are taken from the same board: the green signal LED on the 30DB line, the
//            red peak LED, which the User's Guide says warns that the input "is approaching the point where
//            it will be too loud", on the 6DB line (kSignalDb, kPeakDb), lit from each input converter's largest code
//            since the panel was last drawn (Engine::take_input_peak()), which stands in for the stretching;
//            with no audio in between (the machine stopped) they keep their state.
//   digits   0 left, 1 right: the number of the preset or configuration shown
//   alpha    the 2 x 16 LCD, line 1 then line 2 (as text, for checks and the readouts)
//   pixels   the same LCD as dots (kLcdGlass): the module's A00 characters, the OS's own glyphs and its
//            underline cursor, as the hardware panel draws them
//   pots     outputs, input 1, input 2: the host parameters "output", "input1", "input2"
#pragma once
#include "../../shared/core/hd44780.hpp"
#include "../../shared/core/panel.hpp"
#include <cmath>
#include <cstdio>
#include <string>

namespace dp2plug {

enum Dp2Key {
    KeyConfig = 1, KeyCancel = 2, KeyB = 3, KeyA = 4, KeySystem = 5, KeyEdit = 9, KeyWrite = 10, KeyRight = 11,
    KeyLeft = 12, KeySelect = 13, KeyKnobDown = 20, KeyKnobUp = 21,
    // the rear panel's footswitch contacts (not drawn)
    Footswitch1L = 14, Footswitch1R = 6, Footswitch2L = 15, Footswitch2R = 7
};
constexpr int kOsLeds = 32, kLeds = 36, kDigits = 2, kLcd = 32;
// The LCD's glass in dot pitches: 16 cells of 5 x 8 dots, a dot's pitch between them, the lines 10 dot rows apart
// (as in the photograph), two dots of margin; over the 58.7 x 14.5 mm glass that is a 0.59 x 0.69 mm pitch.
constexpr kit::hd44780::Glass kLcdGlass{16, 2, 2, 2, 10, 99, 21};
enum Dp2Led {
    LedEdit = 1, LedSelect = 2, LedConfig = 3, LedSystem = 4, LedUnitB = 6, LedUnitA = 7, LedTwoSrc = 10, LedOneSrc = 11,
    LedBypassB = 14, LedBypassA = 15,
    // the inputs' (not the OS's): see above
    LedSignal1 = 32, LedPeak1 = 33, LedSignal2 = 34, LedPeak2 = 35
};
// the inputs' LEDs light at these levels below the converter's full scale (the DP/4+ gate array's 30DB and
// 6DB lines, assumed for the DP/2: see above)
constexpr float kSignalDb = -30.0f, kPeakDb = -6.0f;

inline kit::PanelLayout dp2_layout() {
    using E = kit::PanelElement;
    // the photographs' colours; the LEDs' yellow, green and red and the digits' red as the DP/4's (the same parts)
    constexpr uint32_t kFace = 0xff1c1d1e, kWhite = 0xffe8e8e4, kName = 0xffc6667a, kTick = 0xffc4c5c6,
                       kAmber = 0xfff8d43c, kRed = 0xffff2040, kGreen = 0xffb0d828, kDigitRed = 0xffff2a50;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 44.45f;
    L.face = kFace;
    L.ink = kWhite;
    L.legend_face = kit::Grotesque, L.legend_weight = 400;   // Helvetica, lower case
    L.leds = kLeds;
    L.digits = kDigits;
    L.alpha = kLcd;
    L.pixel_w = kLcdGlass.w;
    L.pixel_h = kLcdGlass.h;
    L.notes = "Drawn from photographs of a unit. The panel's own controller is not emulated; the display, digits and "
              "LEDs are what the OS sends it. The inputs' signal and peak LEDs light at 30 and 6 dB below the "
              "converter's full scale (the DP/4+ board's level lines, assumed). Drawn but not driven: the power "
              "switch and the jacks. The rear panel's footswitch contacts (codes 14, 6, 15, 7: 1-L, 1-R, 2-L, 2-R) "
              "are not drawn. The maker's name and logo are left off.";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size, int just = E::Centre, uint32_t colour = 0) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = s, e.colour = colour, e.size = size, e.style = just;
        add(e);
    };
    // a rectangular LED lens w x h centred on (cx, cy)
    auto led = [&](float cx, float cy, int id, uint32_t colour, float w, float h) {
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
    constexpr float kLine = 0.3f;   // the printed lines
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
    for (const float x : {9.0f, 474.0f})
        for (const float y : {6.35f, 38.1f}) {
            E h;
            h.kind = E::Hole, h.x = x - 5.5f, h.y = y - 3.25f, h.w = 11.0f, h.h = 6.5f;
            add(h);
        }

    // the model name, traced, pink-red, and the line beside it
    {
        constexpr float t = 1.25f, y0 = 4.6f, y1 = 13.9f, h = t / 2;
        path(23.9f, y0, 35.2f, y1, bar(23.9f + h, y0, 23.9f + h, y1, t) + bowl(23.9f, 35.2f, y0, y1, 3.0f, t), kName);     // D
        path(37.2f, y0, 47.4f, y1, bar(37.2f + h, y0, 37.2f + h, y1, t) + bowl(37.2f, 47.4f, y0, 10.3f, 2.0f, t), kName);  // P
        path(47.25f, y0, 53.2f, y1, fmt("M 47.25 %.3f H 48.45 L 53.2 %.3f H 51.9 Z", y1, y0), kName);                      // /
        // 2: a hook, round corners into the top, the right side, a middle bar, the left side and the foot
        const float l = 53.4f + h, r = 63.6f - h, top = y0 + h, mid = 9.955f, foot = y1 - h;
        path(53.4f, y0, 63.7f, y1,
             bar(l, 8.6f, l, 6.65f, t) + ring(55.4f, 6.65f, 2.0f - h, t, 180.0f, 270.0f) + bar(55.4f, top, 61.1f, top, t) +
                 ring(61.1f, 7.15f, 2.5f - h, t, 270.0f, 360.0f) + bar(r, 7.15f, r, 8.08f, t) + ring(61.1f, 8.08f, 2.5f - h, t, 0.0f, 90.0f) +
                 bar(61.1f, mid, 55.4f, mid, t) + ring(55.4f, 11.33f, 2.0f - h, t, 180.0f, 270.0f) + bar(l, 11.33f, l, y1, t) +
                 bar(53.4f, foot, 63.7f, foot, t),
             kName);
    }
    text(67.0f, 4.8f, "parallel", 2.9f, E::Left), L.elements.back().font = kit::lettering(kit::Grotesque, 700);   // bold on the unit
    text(67.0f, 8.8f, "effects", 2.9f, E::Left), L.elements.back().font = kit::lettering(kit::Grotesque, 700);
    text(67.0f, 12.8f, "processor", 2.9f, E::Left), L.elements.back().font = kit::lettering(kit::Grotesque, 700);

    // the power switch: a square push button, and its "on" (pushed in: a low box) and "off" (out: a tall box) marks
    // (artwork)
    path(36.6f, 23.4f, 44.0f, 33.1f, round_rect(36.6f, 23.4f, 44.0f, 33.1f, 0.4f), 0xff060606);
    path(37.1f, 23.9f, 43.5f, 32.6f, round_rect(37.1f, 23.9f, 43.5f, 32.6f, 0.3f), 0xff3e4247);
    path(37.4f, 23.9f, 43.2f, 24.5f, rect(37.4f, 23.9f, 43.2f, 24.5f), 0xff565a60);
    text(30.1f, 23.3f, "on", 2.4f, E::Right);
    text(30.1f, 32.6f, "off", 2.4f, E::Right);
    path(32.0f, 22.9f, 36.1f, 24.05f, outline(32.8f, 22.9f, 35.3f, 23.9f, kLine) + rect(32.0f, 23.7f, 36.1f, 24.05f), kWhite);
    path(32.0f, 31.2f, 36.1f, 33.7f, outline(32.8f, 31.2f, 35.3f, 33.5f, kLine) + rect(32.0f, 33.35f, 36.1f, 33.7f), kWhite);
    text(41.6f, 37.7f, "power", 2.6f);

    // the input 1 and phones jacks: a thin bright ring round a dark socket (artwork)
    for (const float x : {58.1f, 75.2f}) {
        path(x - 5.3f, 22.8f, x + 5.3f, 33.4f, circle(x, 28.1f, 5.3f), 0xff5c656b);
        path(x - 5.3f, 22.8f, x + 5.3f, 33.4f, circle(x, 28.1f, 4.8f), 0xff24292a);
        path(x - 5.3f, 22.8f, x + 5.3f, 33.4f, circle(x, 28.1f, 4.2f), 0xff070707);
    }
    text(58.2f, 37.7f, "input 1", 2.6f);
    text(75.5f, 37.7f, "phones", 2.6f);

    // the level knobs: black knurled skirts, flat caps, white pointers, 11 ticks round each; the inputs' signal
    // (green) and peak (red) LEDs over them
    const struct {
        float x;
        const char* param;
        int signal, peak;
    } knobs[3] = {{95.9f, "output", -1, -1}, {118.0f, "input1", LedSignal1, LedPeak1}, {138.5f, "input2", LedSignal2, LedPeak2}};
    for (const auto& k : knobs) {
        constexpr float y = 24.4f, d = 13.5f;
        std::string ticks;
        for (int i = 0; i <= 10; i++) {
            const float a = (-150.0f + 30.0f * float(i)) * 3.14159265f / 180.0f, s = std::sin(a), c = std::cos(a);
            ticks += bar(k.x + s * 6.9f, y - c * 6.9f, k.x + s * 8.1f, y - c * 8.1f, 0.45f);
        }
        path(k.x - 8.3f, y - 8.3f, k.x + 8.3f, y + 8.3f, ticks, kTick);
        E e;
        e.kind = E::Pot, e.x = k.x - d / 2, e.y = y - d / 2, e.w = e.h = d, e.param = k.param, e.colour = 0xff34373c;
        e.style = E::Dial300;
        add(e);
        if (k.signal >= 0) {
            led(k.x - 2.6f, 10.7f, k.signal, kGreen, 2.8f, 2.0f);
            led(k.x + 2.6f, 10.7f, k.peak, kRed, 2.8f, 2.0f);
            text(k.x - 0.95f, 6.9f, "signal", 2.3f, E::Right);
            text(k.x + 0.9f, 6.9f, "peak", 2.3f, E::Left);
        }
    }
    text(96.0f, 37.8f, "outputs", 2.6f);
    text(118.0f, 37.6f, "1", 3.0f), text(128.3f, 37.8f, "inputs", 2.6f), text(138.5f, 37.6f, "2", 3.0f);

    // the display window: the two red digits (the preset or configuration number; the left one's point is MIDI,
    // the right one's Bank 2) and the 2 x 16 LCD, lit: dark characters on yellow-green
    path(165.0f, 10.0f, 275.1f, 36.0f, rect(165.0f, 10.0f, 275.1f, 36.0f), 0xff0c0b0c);
    path(165.0f, 10.0f, 275.1f, 36.0f, rect(165.0f, 10.0f, 165.35f, 36.0f) + rect(274.75f, 10.0f, 275.1f, 36.0f), 0xff9a9a9a);
    {
        E w;
        w.kind = E::Window, w.x = 170.25f, w.y = 14.25f, w.w = 25.2f, w.h = 16.6f, w.colour = 0xff430b0e;
        add(w);
        for (int d = 0; d < kDigits; d++) {
            E g;
            g.kind = E::Digit, g.x = 171.05f + 13.0f * float(d), g.y = 15.0f, g.w = 10.55f, g.h = 15.1f, g.id = d;
            g.colour = kDigitRed, g.size = 1.9f;
            add(g);
        }
    }
    {
        E w;
        // the colours sampled from a photograph of a powered unit (the glass #8bd441 to #92dc43)
        constexpr uint32_t kGlass = 0xff93d845, kDot = 0xff1c3610;
        w.kind = E::Window, w.x = 211.0f, w.y = 16.0f, w.w = 58.7f, w.h = 14.5f, w.colour = kGlass;
        add(w);
        E p;
        p.kind = E::Pixels, p.x = w.x, p.y = w.y, p.w = w.w, p.h = w.h, p.colour = kDot, p.style = int(kGlass);
        add(p);
    }
    text(173.1f, 39.3f, "MIDI", 2.3f);
    path(177.1f, 37.8f, 179.9f, 39.8f, rect(177.1f, 39.8f - kLine, 179.9f, 39.8f) + rect(179.9f - kLine, 37.8f, 179.9f, 39.8f), kWhite);
    path(193.1f, 37.8f, 196.0f, 39.8f, rect(193.1f, 37.8f, 193.1f + kLine, 39.8f) + rect(193.1f, 39.8f - kLine, 196.0f, 39.8f), kWhite);
    text(197.1f, 39.3f, "Bank 2", 2.3f, E::Left);

    // the data entry knob: a smooth flat cap on a ribbed skirt, no pointer; one detent down is key 20, one up key 21
    {
        constexpr float cx = 305.0f, cy = 23.0f, d = 16.0f * 1.1f;   // the skirt 16 mm, with room for its shadow
        E e;
        e.kind = E::Encoder, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.id = KeyKnobDown, e.style = E::EncoderFlat;
        e.colour = 0xff3a4149, e.text = "data entry";
        add(e);
        text(303.2f, 40.0f, "data entry", 2.4f);
    }

    // the keys: black caps, the DP/4's; legends printed over and under them; each mode key's LED a lens in its cap
    auto key = [&](float x0, float x1, float y0, float y1, int id, const char* hotkey) {
        E e;
        e.kind = E::Key, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.id = id, e.style = E::DarkSquare, e.hotkey = hotkey;
        add(e);
    };
    auto lens = [&](float cx, int id, uint32_t colour) { led(cx, 28.7f, id, colour, 1.8f, 5.6f); };
    constexpr float kTop0 = 8.4f, kTop1 = 15.9f, kBot0 = 25.6f, kBot1 = 37.5f;
    key(325.9f, 342.8f, kTop0, kTop1, KeyLeft, "[");
    path(331.3f, 4.35f, 338.1f, 6.85f, fmt("M %.3f %.3f L %.3f %.3f V %.3f Z", 331.3f, 5.6f, 338.1f, 4.35f, 6.85f), kWhite);
    key(343.1f, 359.7f, kTop0, kTop1, KeyRight, "]");
    path(347.5f, 4.35f, 354.3f, 6.85f, fmt("M %.3f %.3f L %.3f %.3f V %.3f Z", 354.3f, 5.6f, 347.5f, 4.35f, 6.85f), kWhite);
    key(370.0f, 387.2f, kTop0, kTop1, KeyWrite, "w");
    text(378.8f, 5.6f, "Write", 2.6f), text(378.5f, 18.25f, "Copy", 2.2f);
    key(387.2f, 403.3f, kTop0, kTop1, KeyCancel, "x");
    text(395.4f, 5.6f, "Cancel", 2.6f), text(394.9f, 18.25f, "Undo", 2.2f);
    key(325.6f, 342.4f, kBot0, kBot1, KeySelect, "\r");
    text(334.4f, 23.0f, "Select", 2.6f), lens(334.0f, LedSelect, kAmber);
    key(342.4f, 359.1f, kBot0, kBot1, KeyEdit, "e");
    text(350.7f, 23.0f, "Edit", 2.6f), text(350.4f, 39.8f, "Compare", 2.2f), lens(350.75f, LedEdit, kAmber);
    key(359.1f, 375.6f, kBot0, kBot1, KeySystem, "m");
    text(367.0f, 23.0f, "System", 2.6f), text(366.7f, 39.8f, "MIDI", 2.2f), lens(367.35f, LedSystem, kAmber);
    // the units: A and B, each with its active (amber) lens and its bypassed (red) one to the left; a second press
    // bypasses. Config's lens, and a second press bypasses both
    key(378.1f, 395.0f, kBot0, kBot1, KeyA, "a");
    text(386.1f, 40.2f, "A", 3.0f), lens(386.4f, LedUnitA, kAmber), lens(381.4f, LedBypassA, kRed);
    key(395.0f, 411.2f, kBot0, kBot1, KeyB, "b");
    text(402.4f, 40.2f, "B", 3.0f), lens(402.9f, LedUnitB, kAmber), lens(397.8f, LedBypassB, kRed);
    key(411.2f, 427.8f, kBot0, kBot1, KeyConfig, "c");
    text(418.7f, 40.2f, "Config", 2.8f), lens(419.1f, LedConfig, kAmber);
    path(381.2f, 20.2f, 427.4f, 24.1f,
         rect(386.4f, 20.4f - kLine / 2, 427.4f, 20.4f + kLine / 2) + rect(386.4f - kLine / 2, 20.4f, 386.4f + kLine / 2, 21.9f) +
             rect(402.9f - kLine / 2, 20.4f, 402.9f + kLine / 2, 21.9f) + rect(419.1f - kLine / 2, 20.4f, 419.1f + kLine / 2, 21.9f) +
             rect(381.4f, 22.7f - kLine / 2, 427.4f, 22.7f + kLine / 2) + rect(381.4f - kLine / 2, 22.7f, 381.4f + kLine / 2, 24.1f) +
             rect(397.8f - kLine / 2, 22.7f, 397.8f + kLine / 2, 24.1f),
         kWhite);
    text(428.8f, 19.8f, "active", 2.3f, E::Left), text(428.8f, 22.55f, "bypassed", 2.3f, E::Left);
    text(428.8f, 29.7f, "bypass", 2.3f, E::Left), text(428.8f, 33.2f, "all", 2.3f, E::Left);

    // the input configurations: A and B in one box (1src) or one each (2src), a green LED under each
    {
        std::string art;
        auto in = [&](float x, float y, const char* n) {   // "n" and a small arrowhead touching the box's edge x
            art += fmt("M %.3f %.3f L %.3f %.3f L %.3f %.3f Z ", x - 1.3f, y - 0.75f, x, y, x - 1.3f, y + 0.75f);
            text(x - 1.5f, y, n, 2.2f, E::Right);
        };
        auto out = [&](float x, float y, const char* n) {   // "-n" from the box's edge x
            art += rect(x, y - kLine / 2, x + 0.9f, y + kLine / 2);
            text(x + 1.1f, y, n, 2.2f, E::Left);
        };
        text(411.9f, 3.45f, "1src", 2.2f);
        art += outline(409.3f, 5.2f, 413.3f, 14.1f, kLine);
        text(411.4f, 7.1f, "A", 2.2f), text(411.4f, 12.4f, "B", 2.2f);
        in(409.3f, 7.9f, "1"), in(409.3f, 11.9f, "2"), out(413.3f, 7.0f, "1"), out(413.3f, 12.4f, "2");
        led(411.4f, 17.0f, LedOneSrc, kGreen, 2.4f, 2.1f);
        text(423.4f, 3.45f, "2src", 2.2f);
        art += outline(421.4f, 5.2f, 425.2f, 9.0f, kLine) + outline(421.4f, 10.0f, 425.2f, 14.1f, kLine);
        text(423.3f, 7.1f, "A", 2.2f), text(423.3f, 12.05f, "B", 2.2f);
        in(421.4f, 7.1f, "1"), in(421.4f, 12.05f, "2"), out(425.2f, 7.1f, "1"), out(425.2f, 12.05f, "2");
        led(423.6f, 17.0f, LedTwoSrc, kGreen, 2.4f, 2.1f);
        path(408.0f, 5.2f, 426.1f, 14.1f, art, kWhite);
        text(429.5f, 9.65f, "input configurations", 2.5f, E::Left);
    }
    return L;
}

}  // namespace dp2plug
