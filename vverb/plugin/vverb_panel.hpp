// The V-Verb's front panel for the kit's hardware mode (kit::PanelLayout): a 19" 2U face in
// millimetres, with the controls the unit's manual lists (section 2.1) in its groups: the LED meter
// and status LEDs, the 128 x 64 LCD with EDIT A-D under it, the function keys, the PRESET wheel.
// Positions are a drawing after the manual's description, not measured from the unit; no maker's
// artwork.
//
// Everything goes through the firmware's own panel chain (core/vverb_unit.hpp): keys and encoders
// are the bits the firmware scans, the LCD is what it wrote to its two controllers, the LEDs are
// the word it shifts out.
//
// Ids:
//   keys      the key's bit in the chain word (Key below)
//   encoders  100 + 10 i: i = 0 PRESET, 1..4 EDIT D..A; + 0 a detent anticlockwise, + 1 clockwise,
//             + 2 a push (EDIT A-D only; the push is the key bit TapA..TapD)
//   LEDs      Led below, each a bit of the LED word (LedBit)
#pragma once
#include "../../shared/core/panel.hpp"
#include <cstdint>

namespace vverbplug {

// keys: their bits in the chain word [E: each pressed alone, in the context where it does something]
enum Key {
    KeyEdit = 0, KeyEngineA = 1, KeyPageBack = 2, KeyPageFwd = 4, KeyEngineB = 6, KeyGraph = 8, KeyCompare = 10,
    KeyBypass = 12, KeyCombi = 14, TapD = 15, KeyStore = 16, TapC = 17, KeySetup = 18, TapB = 19, KeyOk = 20, TapA = 21,
};
constexpr int kEncoderIds = 100;   // + 10 i (+ 0 anticlockwise, + 1 clockwise, + 2 push)
constexpr int kTap[5] = {-1, TapD, TapC, TapB, TapA};

enum Led {
    LedEngineA, LedEngineB, LedCombi, LedEdit, LedGraph, LedStore, LedCompare, LedSetup, LedBypass, LedOk,
    LedMidi, Led441, Led48, Led882, Led96, LedExternal,
    LedMeterL,                    // 6 segments up, then CLIP
    LedMeterR = LedMeterL + 7,
    NumLeds = LedMeterR + 7,
};
// each LED's bit in the LED word: the key LEDs and MIDI IN [E: lit with their key or mode, MIDI on
// a byte]; the meters (6 segments rising with the input, CLIP at full scale) [E]; the sample-rate
// LEDs and EXTERNAL [I: 96 kHz is the one lit at the power-on clock; the other three and EXTERNAL
// take the remaining bits in order, not seen lit]
constexpr int kLedBit[NumLeds] = {
    15, 11, 3, 13, 9, 1, 7, 19, 5, 17,
    21, 23, 25, 27, 29, 31,
    16, 18, 20, 22, 24, 26, 28,   // left: lit by a left-only input [E]
    0, 2, 4, 6, 8, 10, 12,
};

inline kit::PanelLayout vverb_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = 0xff1b1c1e;
    L.ink = 0xffd8d8d4;
    L.leds = NumLeds;
    L.pixel_w = 128;
    L.pixel_h = 64;
    L.notes = "Keys, encoders, LCD and LEDs go through the firmware's own panel chain. Not driven: POWER, the LIMITER LED "
              "(its bit is not known). The sample-rate and EXTERNAL LEDs' bits are inferred. Drag or scroll a knob to turn it; "
              "click EDIT A-D to push.";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.2f, int just = E::Centre) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t col, float d = 2.4f) {
        E e;
        e.kind = E::Led;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.id = id, e.colour = col;
        add(e);
    };
    auto key = [&](float cx, float cy, int id, const char* legend, int led_id, const char* hot = "") {
        const float w = 15.0f, h = 9.0f;
        E e;
        e.kind = E::Key;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.style = E::DarkSquare, e.colour = 0xffe8e8e4, e.hotkey = hot;
        add(e);
        if (led_id >= 0) led(cx + 5.0f, cy - 2.4f, led_id, 0xffff3020, 1.8f);
        text(cx, cy + 7.6f, legend, 2.0f);
    };
    auto hole = [&](float cx, float cy) {
        E e;
        e.kind = E::Hole;
        e.x = cx - 5.0f, e.y = cy - 3.2f, e.w = 10.0f, e.h = 6.4f, e.style = 0;
        add(e);
    };
    auto encoder = [&](float cx, float cy, float d, int i, const char* legend, bool push) {
        E e;
        e.kind = E::Encoder;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.id = kEncoderIds + 10 * i, e.style = push ? 1 : 0, e.text = legend;
        add(e);
        text(cx, cy + d / 2 + 3.0f, legend, 2.1f);
    };

    // rack ears
    hole(8.0f, 13.0f), hole(8.0f, 75.9f), hole(475.0f, 13.0f), hole(475.0f, 75.9f);

    // power (drawn only)
    {
        E e;
        e.kind = E::Switch;
        e.x = 25.0f, e.y = 36.0f, e.w = 8.0f, e.h = 12.0f, e.id = -1, e.style = 1;
        add(e);
        text(29.0f, 54.0f, "POWER", 2.0f);
    }

    // the LED meter: two columns of six and CLIP, and the status LEDs
    {
        const float x0 = 47.0f, x1 = 53.0f, top = 17.0f, step = 5.0f;
        text((x0 + x1) / 2, 12.5f, "CLIP", 1.8f);
        for (int s = 0; s < 7; s++) {
            const float y = top + float(6 - s) * step;
            const uint32_t col = s == 6 ? 0xffff2a1a : s >= 4 ? 0xffffc020 : 0xff40e040;
            led(x0, y, LedMeterL + s, col);
            led(x1, y, LedMeterR + s, col);
        }
        text(x0, top + 6 * step + 5.0f, "L", 1.9f);
        text(x1, top + 6 * step + 5.0f, "R", 1.9f);
        text((x0 + x1) / 2, top + 6 * step + 9.5f, "INPUT", 1.8f);
        const float sx = 63.0f;
        auto status = [&](float y, int id, const char* s, uint32_t col) {
            led(sx, y, id, col, 2.0f);
            text(sx + 2.6f, y, s, 1.8f, E::Left);
        };
        status(16.0f, LedMidi, "MIDI IN", 0xff40e040);
        status(22.0f, -1, "LIMITER", 0xffff2a1a);
        status(30.0f, Led441, "44.1", 0xff40e040);
        status(35.0f, Led48, "48", 0xff40e040);
        status(40.0f, Led882, "88.2", 0xff40e040);
        status(45.0f, Led96, "96 kHz", 0xff40e040);
        status(53.0f, LedExternal, "EXTERNAL", 0xffffc020);
    }

    // the LCD and EDIT A-D under its four columns
    const float lx = 92.0f, ly = 11.0f, lw = 84.0f, lh = 42.0f;
    {
        E w;
        w.kind = E::Window;
        w.x = lx - 2.0f, w.y = ly - 2.0f, w.w = lw + 4.0f, w.h = lh + 4.0f, w.colour = 0xff101410;
        add(w);
        E p;
        p.kind = E::Pixels;
        p.x = lx, p.y = ly, p.w = lw, p.h = lh;
        add(p);
    }
    static const char* edit[4] = {"EDIT A", "EDIT B", "EDIT C", "EDIT D"};
    for (int c = 0; c < 4; c++) encoder(lx + lw / 8 + float(c) * lw / 4, 68.0f, 11.0f, 4 - c, edit[c], true);

    // the function keys
    {
        const float x0 = 205.0f, dx = 21.0f, y0 = 24.0f, y1 = 52.0f;
        key(x0 + 0 * dx, y0, KeyEngineA, "ENGINE A", LedEngineA, "a");
        key(x0 + 1 * dx, y0, KeyEngineB, "ENGINE B", LedEngineB, "b");
        key(x0 + 2 * dx, y0, KeyCombi, "COMBI.", LedCombi, "c");
        key(x0 + 3 * dx, y0, KeyEdit, "EDIT", LedEdit, "e");
        key(x0 + 4 * dx, y0, KeyGraph, "GRAPH", LedGraph, "g");
        key(x0 + 5 * dx, y0, KeyStore, "STORE", LedStore, "s");
        key(x0 + 0 * dx, y1, KeyPageBack, "PAGE \xe2\x97\x80", -1, "[");
        key(x0 + 1 * dx, y1, KeyPageFwd, "PAGE \xe2\x96\xb6", -1, "]");
        key(x0 + 2 * dx, y1, KeyCompare, "COMPARE", LedCompare, "m");
        key(x0 + 3 * dx, y1, KeySetup, "SETUP", LedSetup, "u");
        key(x0 + 4 * dx, y1, KeyBypass, "BYPASS", LedBypass, "y");
        key(x0 + 5 * dx, y1, KeyOk, "OK / TAP", LedOk, "\r");
    }

    // the PRESET wheel
    encoder(385.0f, 42.0f, 34.0f, 0, "PRESET", false);
    return L;
}

}  // namespace vverbplug
