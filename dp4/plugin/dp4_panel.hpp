// The DP/4 front panel for the kit's hardware mode (kit::PanelLayout). 19" 1U, millimetres.
//
// Laid out after the front-panel drawing in the DP/4+ Reference Manual v2.0, Section 1 "Controls & Basic
// Functions", "Front Panel Controls" (items 1-19), with the classic DP/4's controls as the DP/4 Diagnostics
// and Troubleshooting Guide (1993) lists them in its display/keypad test (section 3): the fourteen buttons
// with their two-word legends (Write/Copy, Cancel/Undo, Edit/Compare, System/MIDI), the data entry knob
// (the guide's "BIG knob"), and four input and four output level knobs. Positions are schematic (drawn from
// the manual's line drawing, not a photograph). No maker's name or logo is drawn.
//
// Every LED drawn lights from its real source: the OS's LED commands (core/panel.h: the key LEDs, the units'
// active and bypassed LEDs, the digits and the MIDI point) or, for the Signal/Peak LEDs, the gate array's
// level outputs (core/SOURCE.md, "The Signal/Peak LEDs"). The DP/4+'s four input-configuration LEDs over the
// routing diagram (item 19: "1 source" .. "4 source"; keypad sheet 4, 1SRC-4SRC on the AN1 row) are not drawn:
// OS 1.15 sends no command for them (they would be LED numbers 7, 8, 14 and 15, which no call site or table in
// it names, and none lights after any of the 52 configuration loads, check_machine section 9); on the classic
// unit the keypad board's LEDs come over the panel link alone (core/SOURCE.md, "The panel LEDs").
//
// Left out: the DP/4+'s front Phones jack, Input 1 (inst/mic) jack and its Mic Gain and Mute Outputs buttons
// (items 1-4: the classic unit's button test has neither button), and the power switch.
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
//            32-43 the Signal/Peak LEDs over input knobs 1-4, three each (green, yellow, red), from the
//            converters' codes as the gate array tests them (Engine::take_level_leds): its outputs, not the OS's
//   digits   0 left, 1 right: the number of the configuration or preset shown
//   alpha    the 2 x 16 LCD, line 1 then line 2
//   pots     the input and output knobs, each its own channel's level: "input1".."input4" (before converters
//            1-4) over "output1".."output4" (after DACs 1-4), as the manual's items 5 and 6 have them
#pragma once
#include "../../shared/core/panel.hpp"
#include <string>

namespace dp4plug {

enum Dp4Key {
    KeyConfig = 0, KeyD = 1, KeyC = 2, KeyB = 3, KeyA = 4, KeySystem = 5, KeyEdit = 6, KeyCancel = 8, KeyWrite = 10,
    KeyRight = 11, KeyLeft = 12, KeySelect = 13, KeyKnobDown = 20, KeyKnobUp = 21
};
constexpr int kOsLeds = 32, kLevelLeds = 12, kLeds = kOsLeds + kLevelLeds, kDigits = 2, kLcd = 32;
enum Dp4Led {
    LedConfig = 0, LedSelD = 1, LedSelC = 2, LedSelB = 3, LedSelA = 4, LedSystem = 5, LedEdit = 6, LedBypD = 9,
    LedBypC = 10, LedBypB = 11, LedBypA = 12, LedSelect = 13,
    LedLevel = 32   // input k's Signal (green), middle (yellow), Peak (red): LedLevel + 3k + 0..2
};

inline kit::PanelLayout dp4_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 44.45f;
    L.face = 0xff1c1d20;
    L.ink = 0xffe4e4dc;
    L.leds = kLeds;
    L.digits = kDigits;
    L.alpha = kLcd;
    L.notes = "Laid out after the DP/4+ Reference Manual's front-panel drawing (Section 1), with the classic DP/4's "
              "controls; positions are schematic. Each level knob is its own channel's: inputs 1-4 on the top row, "
              "outputs 1-4 below. The panel's own controller is not emulated; the display, digits and key LEDs are "
              "what the OS sends it; the Signal/Peak LEDs light from the converters' levels, as the gate array lights "
              "them. Not drawn: the DP/4+'s input configuration LEDs (OS 1.15 never lights them), front jacks, Mic "
              "Gain and Mute Outputs, the power switch and the rear footswitch jacks.";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 1.6f, int just = E::Centre) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = s, e.size = size, e.style = just;
        add(e);
    };
    auto hole = [&](float cx, float cy) {
        E e;
        e.kind = E::Hole, e.x = cx - 4.5f, e.y = cy - 3.2f, e.w = 9.0f, e.h = 6.4f, e.style = 0;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t colour, float d = 1.8f) {
        E e;
        e.kind = E::Led, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.id = id, e.colour = colour;
        add(e);
    };
    // dark caps with light legends (the cap's legend colour; the kit's default is dark ink)
    auto key = [&](float x, float y, int id, const char* legend, const char* hotkey, float w = 11.0f) {
        E e;
        e.kind = E::Key, e.x = x, e.y = y, e.w = w, e.h = 8.0f, e.id = id, e.text = legend, e.size = 1.9f;
        e.style = E::DarkSquare, e.hotkey = hotkey, e.colour = 0xffeeeee6;
        add(e);
    };
    auto pot = [&](float cx, float cy, const std::string& param) {
        E e;
        e.kind = E::Pot, e.x = cx - 3.8f, e.y = cy - 3.8f, e.w = 7.6f, e.h = 7.6f, e.param = param;
        e.style = E::Dial300;   // the usual pot: full level at 5 o'clock (the 1993 guide's level settings)
        add(e);
    };
    constexpr uint32_t kYellow = 0xffffd23a, kRed = 0xffff3020, kGreen = 0xff3ee05a;

    hole(5.7f, 9.0f), hole(5.7f, 35.4f), hole(477.3f, 9.0f), hole(477.3f, 35.4f);
    text(13.0f, 15.0f, "DP/4", 4.2f, E::Left);
    text(13.0f, 20.5f, "PARALLEL EFFECTS PROCESSOR", 1.3f, E::Left);

    // the level knobs (items 5-7): inputs over outputs, channels 1-4, the Signal/Peak LEDs over each input
    text(47.0f, 11.5f, "SIGNAL/PEAK", 1.2f, E::Right);
    text(47.0f, 20.0f, "INPUT", 1.6f, E::Right);
    text(47.0f, 36.0f, "OUTPUT", 1.6f, E::Right);
    static const char* const kNum[4] = {"1", "2", "3", "4"};
    for (int k = 0; k < 4; k++) {
        const float x = 54.0f + 11.0f * float(k);
        led(x - 2.4f, 11.5f, LedLevel + 3 * k + 0, kGreen, 1.4f);
        led(x, 11.5f, LedLevel + 3 * k + 1, kYellow, 1.4f);
        led(x + 2.4f, 11.5f, LedLevel + 3 * k + 2, kRed, 1.4f);
        pot(x, 20.0f, std::string("input") + kNum[k]);
        text(x, 28.3f, kNum[k], 1.6f);
        pot(x, 36.0f, std::string("output") + kNum[k]);
    }
    // the displays (item 11): the two red digits, the configuration or preset number; the 2 x 16 LCD
    {
        E w;
        w.kind = E::Window, w.x = 124.0f, w.y = 14.0f, w.w = 21.0f, w.h = 17.0f;
        add(w);
        for (int d = 0; d < kDigits; d++) {
            E g;
            g.kind = E::Digit, g.x = 126.5f + 8.5f * float(d), g.y = 16.0f, g.w = 7.5f, g.h = 13.0f, g.id = d;
            add(g);
        }
    }
    {
        E w;
        // the yellow LCD (item 11): dark characters on its yellow backlight
        w.kind = E::Window, w.x = 151.0f, w.y = 13.0f, w.w = 104.0f, w.h = 19.0f, w.colour = 0xffc8b838;
        add(w);
        for (int line = 0; line < 2; line++) {
            E a;
            a.kind = E::Alpha, a.x = 155.0f, a.y = 15.0f + 8.0f * float(line), a.w = 96.0f, a.h = 6.0f;
            a.id = 16 * line, a.count = 16, a.colour = 0xff202008;
            add(a);
        }
    }

    // the modes (items 12-14), each with its yellow LED over it
    constexpr float kRow = 19.0f, kUnder = 30.6f, kLedOn = 15.0f;
    key(262.0f, kRow, KeySelect, "SELECT", "\r", 13.0f);
    led(268.5f, kLedOn, LedSelect, kYellow);
    key(277.0f, kRow, KeyEdit, "EDIT", "e");
    led(282.5f, kLedOn, LedEdit, kYellow);
    text(282.5f, kUnder, "COMPARE", 1.3f);
    key(290.0f, kRow, KeySystem, "SYSTEM", "m", 13.0f);
    led(296.5f, kLedOn, LedSystem, kYellow);
    text(296.5f, kUnder, "MIDI", 1.3f);
    // the actions and moving about (items 8-10)
    key(309.0f, kRow, KeyWrite, "WRITE", "w", 12.0f);
    text(315.0f, kUnder, "COPY", 1.3f);
    key(323.0f, kRow, KeyCancel, "CANCEL", "x", 13.0f);
    text(329.5f, kUnder, "UNDO", 1.3f);
    key(338.0f, kRow, KeyLeft, "<", "[");
    key(351.0f, kRow, KeyRight, ">", "]");
    // the data entry knob (item 15): one detent a key press, counter-clockwise down, clockwise up
    {
        E e;
        e.kind = E::Encoder, e.x = 367.0f, e.y = 14.5f, e.w = 13.0f, e.h = 13.0f, e.id = KeyKnobDown, e.text = "DATA ENTRY";
        add(e);
        text(373.5f, kUnder + 1.5f, "DATA ENTRY", 1.3f);
    }
    // the units (item 16): "active" (yellow: the unit the keys and knob act on) and bypassed (red) LEDs over each
    // key; a second press bypasses
    text(390.0f, 9.0f, "ACTIVE", 1.2f, E::Right);
    text(390.0f, 13.5f, "BYPASSED", 1.2f, E::Right);
    const struct {
        int key, on, byp;
        const char *legend, *hotkey;
    } units[4] = {{KeyA, LedSelA, LedBypA, "A", "a"}, {KeyB, LedSelB, LedBypB, "B", "b"},
                  {KeyC, LedSelC, LedBypC, "C", "c"}, {KeyD, LedSelD, LedBypD, "D", "d"}};
    for (int u = 0; u < 4; u++) {
        const float x = 393.0f + 13.0f * float(u);
        led(x + 5.5f, 9.0f, units[u].on, kYellow);
        led(x + 5.5f, 13.5f, units[u].byp, kRed);
        key(x, kRow, units[u].key, units[u].legend, units[u].hotkey);
    }
    text(418.5f, kUnder, "UNITS", 1.3f);
    // the configuration (item 17): its yellow LED; a second press bypasses all four units
    key(447.0f, kRow, KeyConfig, "CONFIG", "g", 13.0f);
    led(453.5f, kLedOn, LedConfig, kYellow);
    return L;
}

}  // namespace dp4plug
