// The DP Pro front panel for the kit's hardware mode (kit::PanelLayout). 19" 1U, millimetres.
//
// Drawn from three photographs of a unit: one of the whole front, powered, straightened to the 483 x 44.45 mm face,
// and two of its halves by daylight, unpowered. Positions are measured off the straightened photograph (to about
// 0.3 mm); colours are sampled from the photographs, white-balanced against the Meter Function key's grey cap. The
// item numbers are the "Front and Rear Panel Key" of the DP/Pro Reference Manual v1.10. The maker's name and logo
// are left off; the model name is printed where the logo is, in its colours and on its purple block.
//
// What the emulation drives (core/panel.hpp, core/machine.hpp):
//   the LCD          the 2 x 24 display (item 9) as the OS writes it over the panel link, drawn as dots in a 5 x 7
//                    font after the module's character set (dppro_lcd.hpp)
//   the digits       the 4-digit auxiliary display (item 6: "shows effect, algo and parameter numbers"), from the
//                    68340's LED multiplex at $C40000/1 (Machine::mux): "2005" with an effect, "P  1" on a Params
//                    page. The multiplex has a fifth select line, which OS 1.10 keeps dark; it is not drawn
//   the key LEDs     the OS's LED commands: 0 Select, 1 Find (blinks while Find's list is up), 2/3/4 Algo/Params/
//                    Mod A, 5 Bypass A, 6 Tweak, 7 Routing, 8/9/10 Algo/Params/Mod B, 11 Bypass B, 12 Enter (blinks
//                    after a selection), 13 Compare (lit while the effect is edited), 14 System/MIDI, each in its key
//   sample rate      48k = LED 19 and 44.1k = LED 18 (the OS's test menu lights them with "WCLK at 48.0KHz" / "44.1KHz";
//                    research notes 2026-12-01-0345). The unit runs at 48 kHz, so 48k is lit
//   keys             the panel's raw key codes (the serial ISR $1976): 0 Select, 1 Find, 2 Algo A, 3 Params A,
//                    4 Mod A, 5 Bypass A, 8 Tweak, 9 Tap, 10 Algo B, 11 Params B, 12 Mod B, 13 Bypass B,
//                    16 Previous, 17 Next, 18 Compare, 19 Cancel, 20 Save, 21 System/MIDI, 24 Routing, 25 Enter
//   the Value knob   an Encoder: id 30 one detent counter-clockwise (down), 31 clockwise (up); the unit takes a
//                    detent through IRQ3 (Unit::knob)
//   Headroom         the plugin's (items 2-4): the meter is a circuit of the panel, which the OS never reads. Out (as
//                    after power-up) Meter Function meters the analog input, its LED steady; pushed in, the digital
//                    output, its LED blinking (the manual's items 2-4 and its "Input Level" page; the legend under the
//                    key). The six LEDs a channel light at their printed headroom (0, 3, 6, 12, 20, 30 dB) below the
//                    converters' full scale: the peak since the panel last looked, falling 20 dB/s (kit::PeakMeter).
//                    The analog input is the plugin's input, which meets the converter at full scale (no Input Level
//                    knob); where the real meter taps the analog path, and how fast it falls, the manual does not say
// Drawn but not driven (LEDs id -1, the rest artwork): the Input Level knob (item 1: the plugin's input meets the
// converter at its full scale), the 32k LED (no OS source found; it can light only with a 32 kHz digital
// input, which the plugin has not), the MIDI In and Digital In LEDs (the plugin sends the unit no MIDI and no digital
// input), the Tap key's LED (no OS command for it found) and the power switch (item 27).
#pragma once
#include "../../shared/core/panel.hpp"
#include "dppro_lcd.hpp"
#include <cmath>
#include <cstdio>
#include <string>

namespace dpproplug {

enum DpproKey {
    KeySelect = 0, KeyFind = 1, KeyAlgoA = 2, KeyParamsA = 3, KeyModA = 4, KeyBypassA = 5, KeyTweak = 8, KeyTap = 9,
    KeyAlgoB = 10, KeyParamsB = 11, KeyModB = 12, KeyBypassB = 13, KeyPrevious = 16, KeyNext = 17, KeyCompare = 18,
    KeyCancel = 19, KeySave = 20, KeySystem = 21, KeyRouting = 24, KeyEnter = 25, KeyKnobDown = 30, KeyKnobUp = 31,
    KeyMeterFunction = 40   // the panel's own: never reaches the OS
};
enum DpproLed {
    LedSelect = 0, LedFind = 1, LedAlgoA = 2, LedParamsA = 3, LedModA = 4, LedBypassA = 5, LedTweak = 6, LedRouting = 7,
    LedAlgoB = 8, LedParamsB = 9, LedModB = 10, LedBypassB = 11, LedEnter = 12, LedCompare = 13, LedSystem = 14,
    Led44k = 18, Led48k = 19,
    // after the OS's 32: the panel's own Headroom meter, each channel's six from the top (0 dB) down, and the Meter
    // Function LED
    LedHeadroomL = 32, LedHeadroomR = 38, LedMeterFunction = 44
};
constexpr int kOsLeds = 32, kLeds = 45, kDigits = 4, kLcd = 48;
// the Headroom LEDs' printed marks, top first, as levels re the converters' full scale
constexpr float kHeadroomDb[6] = {0.0f, -3.0f, -6.0f, -12.0f, -20.0f, -30.0f};

inline kit::PanelLayout dppro_layout() {
    using E = kit::PanelElement;
    // the photographs' colours
    constexpr uint32_t kFace = 0xff1f1e21, kOrange = 0xffe08a52, kWhite = 0xffdedbd6, kGrey = 0xff96959c,
                       kNumeral = 0xffc8c7cc, kPurple = 0xff7259b4, kLavender = 0xff9c8fd0, kPage = 0xff9d9bb2,
                       kRed = 0xffff2a1e, kAmber = 0xffff8c1a, kGreen = 0xff2fe05a, kKeyLed = 0xffff3048;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 44.45f;
    L.face = kFace;
    L.ink = kGrey;
    L.legend_face = kit::Grotesque, L.legend_weight = 400;   // Helvetica, lower case
    L.leds = kLeds;
    L.digits = kDigits;
    L.alpha = kLcd;
    L.pixel_w = kLcdDotsW;
    L.pixel_h = kLcdDotsH;
    L.notes = "Drawn from photographs of a unit. The display, the four digits and the key LEDs are what the OS sends "
              "the panel, and the 48k LED is the OS's sample-rate LED. The Headroom meter is the plugin's own (a circuit "
              "of the panel on the unit): with Meter Function out (computer key h) it shows the input, its LED steady; "
              "pushed in, the output, its LED blinking; 0 dB is the converters' full scale. Drawn but not driven: the "
              "Input Level knob, the 32k, MIDI In, Digital In and Tap LEDs, and the power switch. The maker's name and "
              "logo are left off.";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, uint32_t colour, float size, int just = E::Centre) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = s, e.colour = colour, e.size = size, e.style = just;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t colour, float d = 2.5f) {
        E e;
        e.kind = E::Led, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.id = id, e.colour = colour;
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
    // a key x0..x1, y0..y1; its LED (when the cap has one) left of centre, as the caps' lenses are
    auto key = [&](float x0, float x1, float y0, float y1, int id, bool lens, int led_id, const char* hotkey) {
        E e;
        e.kind = E::Key, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.id = id, e.style = E::DarkRound, e.hotkey = hotkey;
        add(e);
        if (lens) led((x0 + x1) / 2 - 2.7f, (y0 + y1) / 2, led_id, kKeyLed, 1.6f);
    };

    // the rack ears' slots
    for (const float x : {2.5f, 468.5f})
        for (const float y : {2.5f, 35.2f}) {
            E h;
            h.kind = E::Hole, h.x = x, h.y = y, h.w = 12.0f, h.h = 7.0f;
            add(h);
        }

    // the model name, where the logo is and in its colours: "DP" on a purple block whose right side is cut away by
    // the oval around "PRO". Measured off the straightened photograph at the colour's half-way edge: the block
    // spans x 0.9 mm to the oval and y 13.6-31.1 mm. The oval is the ellipse fitted to 136 points of the cut
    // (centre 29.70, 22.19; semi-axes 20.84 x 9.90 mm; every point within 0.27 mm of it), and only its cut is
    // printed: it meets the block's top and bottom edges at x 19.34 and 20.62 mm, the block's two points.
    {
        constexpr float kX0 = 0.9f, kTop = 13.6f, kBottom = 31.1f, kCx = 29.70f, kCy = 22.19f, kRx = 20.84f, kRy = 9.90f;
        auto meet = [&](float y) { const float d = (y - kCy) / kRy; return kCx - kRx * std::sqrt(1.0f - d * d); };
        const float xt = meet(kTop), xb = meet(kBottom);
        path(kX0, kTop, xt > xb ? xt : xb, kBottom,
             fmt("M %.3f %.3f H %.3f A %.3f %.3f 0 0 0 %.3f %.3f H %.3f Z", kX0, kTop, xt, kRx, kRy, xb, kBottom, kX0), kPurple);
    }
    text(2.0f, 16.9f, "DP", 0xffb9b0e8, 4.0f, E::Left);
    text(12.6f, 22.6f, "PRO", 0xffc9ced3, 8.6f, E::Left);

    // the Input Level knob (item 1): a black knurled knob, its pointer at 8 o'clock; artwork, not driven
    {
        const float cx = 46.0f, cy = 25.0f;
        path(cx - 7, cy - 7, cx + 7, cy + 7, circle(cx, cy, 7.0f), 0xff070707);
        path(cx - 7, cy - 7, cx + 7, cy + 7, circle(cx, cy, 6.5f), 0xff1c1c1e);
        std::string knurl;
        for (int i = 0; i < 40; i++) {
            const float a = float(i) * 6.2831853f / 40.0f, s = std::sin(a), c = std::cos(a);
            knurl += bar(cx + s * 5.5f, cy - c * 5.5f, cx + s * 6.5f, cy - c * 6.5f, 0.42f);
        }
        path(cx - 7, cy - 7, cx + 7, cy + 7, knurl, 0xff0b0b0c);
        path(cx - 7, cy - 7, cx + 7, cy + 7, circle(cx, cy, 5.0f), 0xff252528);
        const float px = -0.866f, py = 0.5f;   // 8 o'clock
        path(cx - 7, cy - 7, cx + 7, cy + 7, bar(cx + px * 1.6f, cy + py * 1.6f, cx + px * 6.2f, cy + py * 6.2f, 0.75f), 0xffe6e6e6);
        text(cx, 37.5f, "Input Level", kGrey, 2.3f);
        text(cx, 40.6f, "(Stereo)", kGrey, 2.3f);
    }

    // the Headroom meter (item 2): six LEDs a channel (the panel's own circuit; the plugin drives them)
    text(65.0f, 6.0f, "Headroom", kGrey, 2.1f);
    {
        static const char* const kDb[6] = {"0", "3", "6", "12", "20", "30"};
        const float rows[6] = {10.7f, 15.9f, 21.2f, 26.4f, 31.7f, 37.0f};
        for (int k = 0; k < 6; k++) {
            const uint32_t c = k == 0 ? kRed : k < 3 ? kAmber : kGreen;
            led(60.6f, rows[k], LedHeadroomL + k, c, 2.6f);
            led(69.0f, rows[k], LedHeadroomR + k, c, 2.6f);
            text(64.9f, rows[k] + 0.1f, kDb[k], kNumeral, 1.7f);
        }
        text(61.5f, 42.4f, "L", kGrey, 2.3f), text(69.8f, 42.4f, "R", kGrey, 2.3f);
        path(59.5f, 39.6f, 120.5f, 40.0f, rect(59.5f, 39.6f, 120.5f, 40.0f), kGrey);
    }

    // Meter Function (items 3-4): a grey square key and its LED; the LED steady meters the analog input, blinking
    // the digital output
    {
        E e;
        e.kind = E::Key, e.x = 74.3f, e.y = 27.5f, e.w = 6.2f, e.h = 6.5f, e.id = KeyMeterFunction, e.style = E::ColourSquare;
        e.colour = 0xffc4c2bd, e.hotkey = "h";
        add(e);
    }
    led(77.5f, 37.3f, LedMeterFunction, kRed);
    text(82.3f, 34.3f, "Meter", kGrey, 2.0f, E::Left), text(82.3f, 37.2f, "Function", kGrey, 2.0f, E::Left);
    path(77.3f, 41.1f, 79.3f, 43.5f, circle(78.3f, 42.3f, 0.95f), kGrey);
    text(80.0f, 42.3f, "Analog Input", kGrey, 2.2f, E::Left);
    {
        std::string blink = circle(100.6f, 42.3f, 0.75f);
        for (int i = 0; i < 8; i++) {
            const float a = float(i) * 6.2831853f / 8.0f, s = std::sin(a), c = std::cos(a);
            blink += bar(100.6f + s * 1.15f, 42.3f - c * 1.15f, 100.6f + s * 1.6f, 42.3f - c * 1.6f, 0.32f);
        }
        path(98.9f, 40.6f, 102.3f, 44.0f, blink, kGrey);
        text(102.3f, 42.3f, "Digital Output", kGrey, 2.2f, E::Left);
    }

    // the sample rate LEDs (item 5) over the auxiliary display (item 6), MIDI In and Digital In (items 7-8)
    text(98.3f, 7.0f, "48k", kOrange, 2.1f), text(109.8f, 7.0f, "44.1k", kOrange, 2.1f), text(121.6f, 7.0f, "32k", kOrange, 2.1f);
    text(124.5f, 6.9f, "Sample", kOrange, 2.6f, E::Left), text(124.5f, 10.6f, "Rate", kOrange, 2.6f, E::Left);
    led(98.0f, 10.6f, Led48k, kRed, 2.6f);
    led(109.5f, 10.7f, Led44k, kRed, 2.6f);
    led(121.2f, 10.7f, -1, kRed, 2.6f);
    path(101.3f, 10.5f, 118.4f, 10.9f, rect(101.3f, 10.5f, 106.8f, 10.9f) + rect(112.8f, 10.5f, 118.4f, 10.9f), kGrey);
    path(87.4f, 14.0f, 133.1f, 30.4f, round_rect(87.4f, 14.0f, 133.1f, 30.4f, 4.0f), 0xff0d0809);
    path(88.0f, 14.6f, 132.5f, 29.8f, round_rect(88.0f, 14.6f, 132.5f, 29.8f, 3.5f), 0xff2a080d);
    for (int d = 0; d < kDigits; d++) {
        E g;
        g.kind = E::Digit, g.x = 99.4f + 7.2f * float(d), g.y = 16.7f, g.w = 6.36f, g.h = 9.22f, g.id = d, g.colour = 0xffff3a50;
        add(g);
    }
    led(99.6f, 34.3f, -1, kRed), text(101.9f, 34.3f, "MIDI In", kOrange, 2.4f, E::Left);
    led(122.3f, 34.1f, -1, kRed), text(124.6f, 34.1f, "Digital In", kOrange, 2.4f, E::Left);

    // the main display (item 9): the 2 x 24 LCD, a negative one: yellow dots lit through olive glass, in a black bezel
    // (the colours sampled from a photograph: the glass #657029 to #6e7a2a, the characters #ebeb69)
    path(149.5f, 9.5f, 261.5f, 37.5f, round_rect(149.5f, 9.5f, 261.5f, 37.5f, 1.2f), 0xff38363a);
    path(150.0f, 10.0f, 261.0f, 37.0f, round_rect(150.0f, 10.0f, 261.0f, 37.0f, 1.0f), 0xff0c0b0d);
    {
        E p;
        p.kind = E::Pixels, p.x = 159.5f, p.y = 15.0f, p.w = kLcdPitchX * float(kLcdDotsW), p.h = kLcdPitchY * float(kLcdDotsH);
        p.colour = 0xffefed6a, p.style = int(0xff66712a);
        add(p);
    }
    text(210.3f, 41.2f, "professional 24 bit effects processor", kGrey, 2.8f);

    // the Value knob (item 10): a smooth dome with a finger dimple; one detent a key press, counter-clockwise down
    {
        E e;
        e.kind = E::Encoder, e.x = 273.5f, e.y = 7.0f, e.w = 34.0f, e.h = 34.0f, e.id = KeyKnobDown, e.style = E::EncoderDimple;
        e.colour = 0xff171717, e.text = "Value";
        add(e);
        text(283.0f, 4.5f, "Value", kGrey, 2.2f);
    }

    // the purple artwork of the Edit section: a line with "Edit" over it, and the bands behind the A and B rows
    // that meet in a chevron at the Routing key
    path(349.5f, 4.15f, 429.4f, 4.65f, rect(349.5f, 4.15f, 386.0f, 4.65f) + rect(393.8f, 4.15f, 429.4f, 4.65f), kPurple);
    text(389.9f, 4.0f, "Edit", kLavender, 2.0f);
    // Each band is 4 mm deep, centred on its row of keys, and ends behind Bypass (short of the key's rounded end, so
    // none of it shows past the key). In the straightened photograph both bands sit about 1 mm below the keys' centres,
    // but the key caps stand off the panel and the photographs are off axis: a camera 10 degrees below the axis moves
    // them that far against the print, so they are drawn centred. The chevron's tip is behind the Routing key, midway
    // between the bands (the key's centre); its arms are as thick as the bands and reach them behind the Algo keys'
    // left ends, clear of the Algo B legend.
    {
        constexpr float kTipX = 361.6f, kNotchX = 365.8f, kOuterX = 367.5f, kInnerX = 368.7f, kEndX = 427.0f;
        constexpr float kRowA = (9.4f + 15.3f) / 2, kRowB = (21.1f + 27.2f) / 2;   // the A and B keys' rows (kA0-kB1 below)
        constexpr float kATop = kRowA - 2.0f, kABottom = kRowA + 2.0f, kBTop = kRowB - 2.0f, kBBottom = kRowB + 2.0f;
        constexpr float kMidY = (kATop + kBBottom) / 2;
        path(kTipX, kATop, kEndX, kBBottom,
             fmt("M %.3f %.3f L %.3f %.3f H %.3f V %.3f H %.3f L %.3f %.3f L %.3f %.3f H %.3f V %.3f H %.3f Z", kTipX, kMidY, kOuterX,
                 kATop, kEndX, kABottom, kInnerX, kNotchX, kMidY, kInnerX, kBTop, kEndX, kBBottom, kOuterX),
             kPurple);
    }

    // Effect (items 11-16): Select, Find, Tweak, Tap, Previous, Next
    text(331.5f, 4.3f, "Effect", kWhite, 2.6f);
    constexpr float kA0 = 9.4f, kA1 = 15.3f, kB0 = 21.1f, kB1 = 27.2f, kC0 = 32.4f, kC1 = 38.7f;
    constexpr float kL0 = 315.6f, kL1 = 329.3f, kR0 = 332.7f, kR1 = 345.8f;
    text(322.5f, 7.6f, "Select", kWhite, 2.2f), key(kL0, kL1, kA0, kA1, KeySelect, true, LedSelect, "s");
    text(339.3f, 7.6f, "Find", kWhite, 2.2f), key(kR0, kR1, kA0, kA1, KeyFind, true, LedFind, "f");
    text(322.5f, 19.0f, "Tweak", kOrange, 2.2f), key(kL0, kL1, kB0, kB1, KeyTweak, true, LedTweak, "t");
    text(339.3f, 19.0f, "Tap", kOrange, 2.2f), key(kR0, kR1, kB0, kB1, KeyTap, true, -1, "p");
    text(322.5f, 30.4f, "Previous", kOrange, 2.2f), key(kL0, kL1, kC0, kC1, KeyPrevious, false, -1, "[");
    text(339.3f, 30.4f, "Next", kOrange, 2.2f), key(kR0, kR1, kC0, kC1, KeyNext, false, -1, "]");
    text(330.9f, 41.4f, "Page", kPage, 2.0f);
    path(318.6f, 40.2f, 342.9f, 42.6f,
         fmt("M %.3f %.3f L %.3f %.3f V %.3f Z M %.3f %.3f L %.3f %.3f V %.3f Z", 318.6f, 41.4f, 325.6f, 40.2f, 42.6f, 342.9f, 41.4f,
             335.9f, 40.2f, 42.6f),
         kPage);

    // Routing and Enter (items 17, 22)
    text(356.0f, 13.2f, "Routing", kOrange, 2.2f), key(349.5f, 362.6f, 15.1f, 21.4f, KeyRouting, true, LedRouting, "r");
    text(356.0f, 30.8f, "Enter", kWhite, 2.2f), key(349.5f, 362.6f, kC0, kC1, KeyEnter, true, LedEnter, "\r");

    // Edit (items 18-21, 23-26): Algo, Params, Mod and Bypass, ESP-A's row over ESP-B's; Compare, Cancel, Save, System
    const struct {
        float x0, x1;
        const char *a, *b, *c;
        int key_a, key_b, key_c, led_a, led_b, led_c;
        const char *hot_a, *hot_b, *hot_c;
    } cols[4] = {{366.7f, 379.9f, "Algo A", "Algo B", "Compare", KeyAlgoA, KeyAlgoB, KeyCompare, LedAlgoA, LedAlgoB, LedCompare, "1", "5", "c"},
                 {383.2f, 396.4f, "Params A", "Params B", "Cancel", KeyParamsA, KeyParamsB, KeyCancel, LedParamsA, LedParamsB, -1, "2", "6", "x"},
                 {399.7f, 412.9f, "Mod A", "Mod B", "Save", KeyModA, KeyModB, KeySave, LedModA, LedModB, -1, "3", "7", "w"},
                 {416.2f, 429.4f, "Bypass A", "Bypass B", "System", KeyBypassA, KeyBypassB, KeySystem, LedBypassA, LedBypassB, LedSystem, "4", "8", "m"}};
    for (const auto& c : cols) {
        const float cx = (c.x0 + c.x1) / 2;
        text(cx, 7.4f, c.a, kOrange, 2.2f), key(c.x0, c.x1, kA0, kA1, c.key_a, true, c.led_a, c.hot_a);
        text(cx, 19.4f, c.b, kOrange, 2.2f), key(c.x0, c.x1, kB0, kB1, c.key_b, true, c.led_b, c.hot_b);
        text(cx, 30.5f, c.c, kOrange, 2.2f), key(c.x0, c.x1, kC0, kC1, c.key_c, c.led_c >= 0, c.led_c, c.hot_c);
    }
    text(422.8f, 41.9f, "MIDI", kLavender, 2.0f);

    // the power switch (item 27): a black rocker in its bezel; artwork, not driven
    path(434.5f, 8.5f, 453.0f, 31.5f, round_rect(434.5f, 8.5f, 453.0f, 31.5f, 0.6f), 0xff38363a);
    path(435.0f, 9.0f, 452.5f, 31.0f, round_rect(435.0f, 9.0f, 452.5f, 31.0f, 0.5f), 0xff0b0b0c);
    path(439.5f, 12.8f, 451.0f, 25.5f, rect(439.5f, 12.8f, 451.0f, 25.5f), 0xff272629);
    path(439.5f, 12.8f, 451.0f, 13.4f, rect(439.5f, 12.8f, 451.0f, 13.4f), 0xff4c4a4e);
    path(439.5f, 25.5f, 451.0f, 29.0f, rect(439.5f, 25.5f, 451.0f, 29.0f), 0xff131214);
    text(443.6f, 42.4f, "Power", kGrey, 2.0f);
    return L;
}

}  // namespace dpproplug
