// The DMX 15-80S front panel for the kit's hardware mode (kit::PanelLayout), measured from
// straight-on reference photos (the DMX project's photos/15-80s, local reference only: nothing of
// them is shipped; this is a vector drawing at their positions). 19" 2U, millimetres.
//
// The kit's core is the stereo machine, so this is the 15-80S panel. Its analog controls are the
// plugin's parameters (input A/B, regen A/B = F/B gain, output, VCO speed/depth, the sep/mix,
// norm/lock in, in phase/out and xtal/vco switches). The F/B filter pots of the drawn mono 15-80
// are not on this panel: easy mode only.
//
// Ids:
//   keys     dmx::Machine key codes: 0-9; A B C = 0xA-0xC; # = 0xD; the key printed D = 0xE (store);
//            * = 0xF (the point); nudge UP = 0x10, DOWN = 0x11
//   LEDs     see DmxLed below
//   digits   0-3 left to right
#pragma once
#include "../../shared/core/panel.hpp"

namespace dmx1580plug {

enum DmxLed {
    LedA, LedB, LedC,      // under the display: the channel (a/b) and pitch entry (c), from E6 PC6-4
    LedRate,               // the VCO section's rate LED (once per cycle)
    LedXtal, LedVco,       // beside the display: follow the XTAL/VCO switch
    LedStereo,             // between in sep./out sep.: lit with both switches at sep. (as the DMX plugin)
    LedA6, LedA12, LedA18, // ch.a h/room: 6, 12 (amber, threshold assumed) and 18 dB below clipping
    LedB6, LedB12, LedB18,
    LedPower,
    NumDmxLeds
};

inline kit::PanelLayout dmx1580_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = 0xff151515;
    L.ink = 0xffd6d6cf;
    L.legend_weight = 600, L.legend_tracking = 0.04f;   // the AMS lettering, as the RMX16's
    L.leds = NumDmxLeds;
    L.digits = 4;
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.6f, int just = E::Centre) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just;
        add(e);
    };
    auto frame = [&](float x0, float y0, float x1, float y1) {
        E e;
        e.kind = E::Frame;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t col, float d = 2.8f) {
        E e;
        e.kind = E::Led;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.id = id, e.colour = col;
        add(e);
    };
    auto key = [&](float cx, float cy, float w, float h, int id, const char* legend, int style, const char* hot = "") {
        E e;
        e.kind = E::Key;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.text = legend, e.style = style, e.hotkey = hot;
        add(e);
    };
    auto pot = [&](float cx, float cy, const char* param, float d = 13.5f) {
        E e;
        e.kind = E::Pot;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.param = param, e.text = "0123456789";
        add(e);
    };
    // style 0: the parameter is on with the lever down
    auto sw = [&](float cx, float cy, const char* param, int style = 0) {
        E e;
        e.kind = E::Switch;
        e.x = cx - 3.0f, e.y = cy - 5.5f, e.w = 6.0f, e.h = 11.0f, e.param = param, e.style = style;
        add(e);
    };
    auto hole = [&](float cx, float cy, int style) {
        E e;
        e.kind = E::Hole;
        float w = style == 0 ? 10.0f : 4.4f, h = style == 0 ? 6.4f : 4.4f;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = style;
        add(e);
    };
    const uint32_t red = 0xffff3020, amber = 0xffffa020, green = 0xff30d040;

    // The AMS grid, shared with the RMX16 panel (the same chassis and keypad; both units' retrogear photos
    // agree to 0.4 mm, measured with the rack slots as the ruler: their centres at the EIA 6.35 / 82.55 mm):
    // the sections from x 33.1 to 449.5 and y 2.9 to 75.4, the model strip 78.0-86.3, the keypad section
    // 357.8-426.8 and power 429.4-449.5. The rest of this panel was measured 1.3 mm high and is moved down.
    hole(9.5f, 6.35f, 0), hole(473.5f, 6.35f, 0), hole(9.5f, 82.55f, 0), hole(473.5f, 82.55f, 0);
    hole(25.5f, 9.2f, 1), hole(457.5f, 9.2f, 1), hole(25.5f, 79.7f, 1), hole(457.5f, 79.7f, 1);

    // the maker's plate: left empty (no maker's name or logo is drawn)
    frame(33.1f, 2.9f, 109.2f, 37.7f);

    // stereo: in sep./mix, out sep./mix, output
    frame(33.1f, 40.6f, 109.2f, 75.4f);
    text(54.0f, 43.9f, "stereo");
    led(54.0f, 49.6f, LedStereo, green);
    text(44.3f, 47.9f, "in");
    text(44.3f, 51.2f, "sep.");
    sw(43.6f, 59.7f, "monoIn");
    text(43.6f, 69.3f, "mix");
    text(63.6f, 47.9f, "out");
    text(63.6f, 51.2f, "sep.");
    sw(61.6f, 59.7f, "mixOut");
    text(62.6f, 69.3f, "mix");
    text(91.4f, 43.9f, "output");
    pot(89.3f, 61.3f, "out");

    // ch.a / ch.b: input, h/room LEDs, regen
    frame(111.7f, 2.9f, 188.0f, 75.4f);
    text(115.0f, 6.2f, "ch.a", 2.6f, E::Left);
    text(115.0f, 42.7f, "ch.b", 2.6f, E::Left);
    pot(129.6f, 21.9f, "inA");
    pot(170.1f, 21.9f, "fbGainA");
    pot(129.6f, 61.3f, "inB");
    pot(170.1f, 61.3f, "fbGainB");
    text(151.0f, 6.2f, "6dB", 2.3f);
    led(150.6f, 11.1f, LedA6, red, 2.6f);
    led(150.6f, 17.4f, LedA12, amber, 2.6f);
    led(150.6f, 23.9f, LedA18, green, 2.6f);
    text(151.0f, 29.3f, "18dB", 2.3f);
    text(151.0f, 47.9f, "6dB", 2.3f);
    led(150.6f, 52.7f, LedB6, red, 2.6f);
    led(150.6f, 59.3f, LedB12, amber, 2.6f);
    led(150.6f, 65.9f, LedB18, green, 2.6f);
    text(151.0f, 70.9f, "18dB", 2.3f);
    text(126.0f, 38.6f, "input");
    text(138.5f, 38.6f, "\xe2\x80\x94\xe2\x80\x94");
    text(152.0f, 38.6f, "h/room");
    text(162.6f, 38.6f, "\xe2\x80\x94\xe2\x80\x94");
    text(173.0f, 38.6f, "regen");
    text(184.3f, 38.6f, "\xe2\x80\x94\xe2\x80\x94");

    // vco speed / depth
    frame(190.5f, 2.9f, 226.8f, 75.4f);
    pot(209.0f, 17.3f, "vcoSpeed");
    text(209.0f, 33.9f, "speed");
    text(196.4f, 38.6f, "vco");
    led(220.5f, 38.1f, LedRate, amber, 2.6f);
    text(209.0f, 43.5f, "depth");
    pot(209.0f, 60.7f, "vcoDepth");

    // norm/lock in, chan. a in phase/out
    frame(228.9f, 2.9f, 256.6f, 75.4f);
    text(243.0f, 8.9f, "norm");
    sw(243.0f, 18.3f, "lockin");
    text(243.0f, 26.3f, "lock in");
    text(243.0f, 46.5f, "chan. a");
    text(243.0f, 51.2f, "in phase");
    sw(243.0f, 59.7f, "phaseA");
    text(243.0f, 68.9f, "out");

    // display
    frame(259.4f, 2.9f, 354.9f, 44.4f);
    text(265.7f, 6.9f, "xtal");
    led(265.7f, 13.1f, LedXtal, red);
    led(265.7f, 20.2f, -1, 0xffd8c060);   // a third LED here, never seen lit: drawn dark
    led(265.7f, 27.6f, LedVco, green);
    text(265.7f, 32.9f, "vco");
    text(306.6f, 5.9f, "delay \xc2\xb7 milliseconds", 2.2f);
    {
        E w;
        w.kind = E::Window;
        w.x = 272.4f, w.y = 8.7f, w.w = 69.3f, w.h = 24.6f;
        add(w);
    }
    const float dx[4] = {277.0f, 293.8f, 310.6f, 327.4f};
    for (int i = 0; i < 4; i++) {
        E d;
        d.kind = E::Digit;
        d.x = dx[i], d.y = 11.3f, d.w = 11.6f, d.h = 19.0f, d.id = i, d.colour = 0xffff2a1a;
        d.size = 2.25f;   // bold: ~13 % of the height (dim segments in the unlit photo; no lit photo)
        add(d);
    }
    text(349.2f, 6.9f, "\xe2\x88\xa7", 2.45f);   // the ^ / v arrows: their LEDs are not lit by this firmware
    led(349.2f, 13.1f, -1, red);
    led(349.2f, 20.2f, -1, 0xffd8c060);
    led(349.2f, 27.6f, -1, green);
    text(349.2f, 33.9f, "\xe2\x88\xa8", 2.45f);
    led(282.9f, 37.9f, LedA, amber);
    led(307.7f, 37.9f, LedB, green);
    led(332.2f, 37.9f, LedC, red);
    text(282.9f, 41.9f, "a");
    text(307.7f, 41.9f, "b");
    text(332.2f, 41.9f, "c");

    // xtal/vco, nudge
    frame(259.4f, 47.3f, 354.9f, 75.4f);
    text(268.8f, 50.3f, "xtal");
    sw(268.4f, 59.7f, "vco");
    text(268.8f, 68.7f, "vco");
    key(294.6f, 60.3f, 17.0f, 16.0f, 0x11, "", E::LightSquare, "DOWN");
    text(294.6f, 71.9f, "down");
    led(313.3f, 58.9f, -1, 0xff303030, 2.4f);   // the hole between the nudge keys: not identified
    text(313.3f, 65.7f, "nudge");
    key(332.9f, 60.3f, 17.0f, 16.0f, 0x10, "", E::LightSquare, "UP");
    text(332.9f, 71.9f, "up");

    // keypad
    frame(357.8f, 2.9f, 426.8f, 75.4f);
    {
        E b;
        b.kind = E::Frame;
        b.style = 1;
        b.colour = 0xff1a1a1a;   // the rubber bezel: dark grey, round corners
        b.size = 3.0f;
        b.x = 362.6f, b.y = 5.9f, b.w = 61.0f, b.h = 67.2f;
        add(b);
    }
    // the AMS keypad (the RMX16's part, at the same place on both panels): a 12.8 mm pitch both ways, 8.5 x 6.6 mm caps
    const float kx[4] = {374.1f, 386.9f, 399.7f, 412.5f}, ky[4] = {19.9f, 32.7f, 45.5f, 58.3f};
    const char* legend[4][4] = {{"1", "2", "3", "A"}, {"4", "5", "6", "B"}, {"7", "8", "9", "C"}, {"*", "0", "#", "D"}};
    const int code[4][4] = {{1, 2, 3, 0xA}, {4, 5, 6, 0xB}, {7, 8, 9, 0xC}, {0xF, 0, 0xD, 0xE}};
    const char* hot[4][4] = {{"1", "2", "3", "a"}, {"4", "5", "6", "b"}, {"7", "8", "9", "c"}, {"*.", "0", "#\r", "d"}};
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) key(kx[c], ky[r], 8.5f, 6.6f, code[r][c], legend[r][c], E::KeypadCream, hot[r][c]);

    // power, reset (drawn; not emulated: the core has no cold restart while streaming)
    frame(429.4f, 2.9f, 449.5f, 44.4f);
    text(439.3f, 8.9f, "on");
    sw(439.3f, 17.7f, "", 1);
    text(439.3f, 26.3f, "off");
    led(439.3f, 33.3f, LedPower, red);
    text(439.0f, 39.1f, "power");
    frame(429.4f, 47.3f, 449.5f, 75.4f);
    sw(439.3f, 60.1f, "", 1);
    text(439.0f, 69.1f, "reset");

    frame(33.1f, 78.0f, 449.5f, 86.3f);
    text(241.5f, 82.15f, "model dmx15-80S: computer controlled stereo digital delay", 2.9f);   // the maker's name and town left off

    L.notes = "Keys go straight to the firmware's keypad scan (shift-click latches a key down; computer keys: "
              "digits, . or * for *, Return or # for #, a b c d, arrows nudge). Knobs and switches are the "
              "plugin's parameters. Not driven: the ^/v LEDs (never lit by this firmware), the LED between the "
              "nudge keys, power and reset. The h/room amber threshold (12 dB) is assumed.";
    return L;
}

}  // namespace dmx1580plug
