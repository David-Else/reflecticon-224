// The DP/2 front panel for the kit's hardware mode (kit::PanelLayout). 19" 1U, millimetres.
//
// Compared against the DP/2 User's Guide v1.0 (Ensoniq part 9310 0188 01-A), which draws the panel in
// pieces, not whole: the keys and their legends on pages 7 and 8 (Select / Edit / System with
// "Compare" and "MIDI" printed under the last two; A / B / Config; the arrows; Write / Cancel with
// "Copy" and "Undo" under them), each key with its yellow LED in the cap and A and B with a red one
// too (drawn here just under the cap: the kit's key cap holds one LED); the two-digit display beside
// the 2 x 16 LCD on pages 7-8 (lit as the DP/4's, dark characters); the large data entry knob (page 8);
// the "1 src" and "2 src" diagrams with a green LED each in the upper right (page 13); the outputs
// knob left of the input 1 and input 2 knobs, each input with a green signal and a red peak LED
// above it, and the power switch, input 1 jack and phones jack at the lower left (page 11). No
// photograph was to hand, so the positions are schematic. No maker's name or logo is drawn.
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
//            keys' yellow LEDs); 15 A and 14 B bypassed (red); 11 "1 src", 10 "2 src" (green; 11 lit on
//            every 1-source configuration, 10 lit and 11 dark once configuration 52, "Select 1U Preset",
//            A and B apart, is loaded). 16-23 and 24-31 are the two digits' segments. 32-35 are the inputs'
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
//   alpha    the 2 x 16 LCD, line 1 then line 2
//   pots     outputs, input 1, input 2: the host parameters "output", "input1", "input2"
#pragma once
#include "../../shared/core/panel.hpp"
#include <string>

namespace dp2plug {

enum Dp2Key {
    KeyConfig = 1, KeyCancel = 2, KeyB = 3, KeyA = 4, KeySystem = 5, KeyEdit = 9, KeyWrite = 10, KeyRight = 11,
    KeyLeft = 12, KeySelect = 13, KeyKnobDown = 20, KeyKnobUp = 21,
    // the rear panel's footswitch contacts (not drawn)
    Footswitch1L = 14, Footswitch1R = 6, Footswitch2L = 15, Footswitch2R = 7
};
constexpr int kOsLeds = 32, kLeds = 36, kDigits = 2, kLcd = 32;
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
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 44.45f;
    L.face = 0xff1c1d20;
    L.ink = 0xffe8e8e0;
    L.legend_weight = 700;
    L.leds = kLeds;
    L.digits = kDigits;
    L.alpha = kLcd;
    L.notes = "Compared against the DP/2 User's Guide v1.0 (pages 7, 8, 11 and 13), which draws the panel in pieces; "
              "no photograph was to hand, so positions are schematic. The panel's own controller is not emulated; the "
              "display, digits and LEDs are what the OS sends it. The inputs' signal and peak LEDs light at 30 and 6 dB "
              "below the converter's full scale (the DP/4+ board's level lines, assumed). The rear panel's footswitch contacts (codes 14, 6, 15, 7: 1-L, 1-R, 2-L, 2-R) are not drawn.";
    constexpr uint32_t kYellow = 0xffffd030, kRed = 0xffff3020, kGreen = 0xff40e060;
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.0f, int just = E::Centre) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = s, e.size = size, e.style = just;
        add(e);
    };
    auto hole = [&](float cx, float cy, float w, float h, int style) {
        E e;
        e.kind = E::Hole, e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = style;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t colour) {
        E e;
        e.kind = E::Led, e.x = cx - 0.9f, e.y = cy - 0.9f, e.w = 1.8f, e.h = 1.8f, e.id = id, e.colour = colour;
        add(e);
    };
    auto frame = [&](float x, float y, float w, float h) {
        E e;
        e.kind = E::Frame, e.x = x, e.y = y, e.w = w, e.h = h;
        add(e);
    };
    // a key: its legend printed above, a second function printed under, its yellow LED in the cap
    constexpr float kw = 12.0f, kh = 7.5f, ky = 14.0f;   // caps 14 mm apart, so the legends stand clear
    auto key = [&](float x, int id, const char* above, const char* under, int led_id, const char* hotkey) {
        E e;
        e.kind = E::Key, e.x = x, e.y = ky, e.w = kw, e.h = kh, e.id = id, e.style = E::LightSquare, e.hotkey = hotkey;
        add(e);
        if (led_id >= 0) led(x + kw / 2, ky + 2.4f, led_id, kYellow);
        if (above[0]) text(x + kw / 2, ky - 3.0f, above, 2.7f);
        if (under[0]) text(x + kw / 2, ky + kh + 3.4f, under, 2.4f);
    };
    auto pot = [&](float cx, float cy, const char* param, float d = 9.0f) {
        E e;
        e.kind = E::Pot, e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.param = param, e.style = E::Dial300;
        add(e);
    };

    hole(5.7f, 9.0f, 9.0f, 6.4f, 0), hole(5.7f, 35.4f, 9.0f, 6.4f, 0), hole(477.3f, 9.0f, 9.0f, 6.4f, 0),
        hole(477.3f, 35.4f, 9.0f, 6.4f, 0);
    text(16.0f, 12.0f, "DP/2", 4.2f, E::Left);
    text(16.0f, 17.8f, "PARALLEL EFFECTS PROCESSOR", 1.8f, E::Left);
    // the lower left: the power switch, the front input 1 jack and the phones jack (not controls here)
    frame(14.0f, 26.0f, 7.0f, 7.0f);
    text(17.5f, 37.5f, "power", 2.2f);
    hole(31.0f, 29.5f, 6.0f, 6.0f, 1);
    text(31.0f, 37.5f, "input 1", 2.2f);
    hole(45.0f, 29.5f, 6.0f, 6.0f, 1);
    text(45.0f, 37.5f, "phones", 2.2f);
    // the pots: outputs, then input 1 and input 2 with their signal (green) and peak (red) LEDs
    pot(60.0f, 27.0f, "output");
    text(60.0f, 37.5f, "outputs", 2.2f);
    pot(74.0f, 27.0f, "input1");
    pot(86.0f, 27.0f, "input2");
    text(74.0f, 37.5f, "1", 2.2f), text(86.0f, 37.5f, "2", 2.2f), text(80.0f, 41.0f, "inputs", 2.2f);
    for (int k = 0; k < 2; k++) {
        const float cx = k ? 86.0f : 74.0f;
        led(cx - 2.2f, 18.5f, LedSignal1 + 2 * k, kGreen), led(cx + 2.2f, 18.5f, LedPeak1 + 2 * k, kRed);
    }
    text(80.0f, 14.2f, "signal  peak", 1.9f);
    // the two digits and the LCD
    {
        E w;
        w.kind = E::Window, w.x = 96.0f, w.y = 11.0f, w.w = 21.0f, w.h = 17.0f;
        add(w);
        for (int d = 0; d < kDigits; d++) {
            E g;
            g.kind = E::Digit, g.x = 98.5f + 8.5f * float(d), g.y = 13.0f, g.w = 7.5f, g.h = 13.0f, g.id = d;
            add(g);
        }
    }
    {
        E w;
        w.kind = E::Window, w.x = 121.0f, w.y = 10.0f, w.w = 104.0f, w.h = 19.0f, w.colour = 0xffc8b838;   // the LCD, lit (as the DP/4's)
        add(w);
        for (int line = 0; line < 2; line++) {
            E a;
            a.kind = E::Alpha, a.x = 125.0f, a.y = 12.0f + 8.0f * float(line), a.w = 96.0f, a.h = 6.0f;
            a.id = 16 * line, a.count = 16, a.colour = 0xff202008;
            add(a);
        }
    }
    // the keys
    key(229.0f, KeySelect, "Select", "", LedSelect, "\r");
    key(243.0f, KeyEdit, "Edit", "Compare", LedEdit, "e");
    key(257.0f, KeySystem, "System", "MIDI", LedSystem, "m");
    key(275.0f, KeyA, "A", "", LedUnitA, "a");
    key(289.0f, KeyB, "B", "", LedUnitB, "b");
    key(303.0f, KeyConfig, "Config", "", LedConfig, "c");
    // the guide draws A and B with two LEDs in the cap, yellow and red; the kit's key cap draws one, so the
    // red (bypassed) LED sits just under it
    led(275.0f + kw / 2, ky + kh + 2.6f, LedBypassA, kRed), led(289.0f + kw / 2, ky + kh + 2.6f, LedBypassB, kRed);
    key(321.0f, KeyLeft, "<", "", -1, "[");
    key(335.0f, KeyRight, ">", "", -1, "]");
    key(353.0f, KeyWrite, "Write", "Copy", -1, "w");
    key(367.0f, KeyCancel, "Cancel", "Undo", -1, "x");
    // the data entry knob: one detent down is key 20, one up key 21
    {
        E e;
        e.kind = E::Encoder, e.x = 386.0f, e.y = 10.0f, e.w = 20.0f, e.h = 20.0f, e.id = KeyKnobDown, e.text = "data entry";
        add(e);
        text(396.0f, 37.5f, "data entry", 2.4f);
    }
    // the upper right: the source diagrams, A and B in one box (1 src) or one each (2 src), a green LED under each
    frame(420.0f, 8.0f, 18.0f, 9.0f);
    text(429.0f, 14.0f, "A  B", 2.4f);
    text(429.0f, 21.5f, "1 src", 2.3f);
    led(429.0f, 25.0f, LedOneSrc, kGreen);
    frame(444.0f, 8.0f, 8.0f, 9.0f), frame(454.0f, 8.0f, 8.0f, 9.0f);
    text(448.0f, 14.0f, "A", 2.4f), text(458.0f, 14.0f, "B", 2.4f);
    text(453.0f, 21.5f, "2 src", 2.3f);
    led(453.0f, 25.0f, LedTwoSrc, kGreen);
    return L;
}

}  // namespace dp2plug
