// The V-Verb's front panel for the kit's hardware mode (kit::PanelLayout): a 19" 1U face in
// millimetres (483 x 44.45), brushed silver with black legends. Sections left to right as on the
// unit: the black display window (the input meter, the 128 x 64 LCD, the status LEDs), EDIT A-D,
// the three rows of four keys, the PRESET wheel, POWER.
// Positions are scaled from front-on photographs of the unit (a product photograph and owners'
// photographs), to about a millimetre; not measured from a unit. The model name is printed; the
// maker's name, logo and the 24/96 badge are left off.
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
#include <cstdio>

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
    LedMidi, Led441, Led48, Led96, LedExternal, LedLimiter,
    LedMeterL,                    // 8 steps up: -40, -30, -24, -18, -12, -6, -3, CLIP
    LedMeterR = LedMeterL + 8,
    NumLeds = LedMeterR + 8,
};
// Each LED's bit in the LED word. The word follows the panel: the odd bits are the keys' LEDs in
// reading order (15 ENGINE A, 13 EDIT, 11 ENGINE B ... 1 STORE, then 19 SETUP, 17 OK/TAP) [E: lit
// with their key or mode], the even bits the meters, 16-30 left and 0-14 right, bottom step first
// [E: a 1 kHz tone on one input lights 1 step from -38 dB, 2 from -28, 3 from -22, 4 from -16, 5
// from -10, 6 from -5, 7 from -2 and all 8 when it clips: the unit's -40 / -30 / -24 / -18 / -12 /
// -6 / -3 / CLIP; CLIP needs a peak at full scale, 0 dBFS at the plugin's input]. MIDI IN is 21
// [E: lit on a byte], 96 kHz is 29 [E: lit at the power-on clock] and LIMITER is 31 [E: lit by a
// tone 12 dB over full scale, dark at 3.5 dB over]. The status LEDs run down the unit's column
// from bit 31: LIMITER 31, 96 kHz 29, 48 kHz 27, 44.1 kHz 25, EXTERNAL 23, MIDI IN 21; 48 kHz,
// 44.1 kHz and EXTERNAL are placed by that order [I: none of the three has been seen lit].
constexpr int kLedBit[NumLeds] = {
    15, 11, 3, 13, 9, 1, 7, 19, 5, 17,
    21, 25, 27, 29, 23, 31,
    16, 18, 20, 22, 24, 26, 28, 30,
    0, 2, 4, 6, 8, 10, 12, 14,
};

inline kit::PanelLayout vverb_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 44.45f;
    L.px_per_mm = 3.05f;   // a 1U face: drawn larger than the 2U and 3U panels, so the LCD can be read; the widest that fits a 1512-point screen
    L.face = 0xffc6c6c2;
    L.ink = 0xff1a1a1a;
    L.leds = NumLeds;
    L.pixel_w = 128;
    L.pixel_h = 64;
    L.notes = "Keys, encoders, LCD and LEDs go through the firmware's own panel chain. Not driven: POWER. The 48 kHz, "
              "44.1 kHz and EXTERNAL LEDs' bits are inferred from the order of the others. CLIP lights at full scale. Drag or scroll a knob "
              "to turn it; click EDIT A-D to push.";
    const uint32_t kLight = 0xffd8d8d4, kAmber = 0xffffb020, kGreen = 0xff40e040, kBlack = 0xff0c0d0c;
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size, int just = E::Centre, uint32_t col = 0) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just, e.colour = col;
        add(e);
    };
    auto bar = [&](float cx, float cy, int id, uint32_t col, float w, float h) {   // the unit's LEDs are bars
        E e;
        e.kind = E::Led;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.colour = col, e.style = E::LedBar;
        add(e);
    };
    auto plate = [&](float x, float y, float w, float h, uint32_t col, float radius = 0.6f) {
        E e;
        e.kind = E::Frame;
        e.x = x, e.y = y, e.w = w, e.h = h, e.style = 1, e.colour = col, e.size = radius;
        add(e);
    };
    auto hole = [&](float cx, float cy) {
        E e;
        e.kind = E::Hole;
        e.x = cx - 4.5f, e.y = cy - 3.0f, e.w = 9.0f, e.h = 6.0f, e.style = 0;
        add(e);
    };
    // the engraved lines between the sections lean to the right, as on the unit
    auto divider = [&](float x) {
        E e;
        e.kind = E::Path;
        char d[96];
        std::snprintf(d, sizeof d, "M%.2f 5 L%.2f 5 L%.2f 37 L%.2f 37 Z", double(x + 1.3f), double(x + 1.6f), double(x - 1.3f), double(x - 1.6f));
        e.text = d, e.colour = 0xff6a6a66;
        e.x = x - 1.6f, e.y = 5.0f, e.w = 3.2f, e.h = 32.0f;
        add(e);
    };

    // rack ears
    hole(8.0f, 9.5f), hole(8.0f, 35.0f), hole(475.0f, 9.5f), hole(475.0f, 35.0f);

    // the model name, left of the window
    text(16.0f, 13.5f, "V-VERB PRO", 2.3f, E::Left);
    text(16.0f, 17.6f, "MODEL REV2496", 1.25f, E::Left);
    text(16.0f, 23.0f, "ULTRA HIGH-", 1.05f, E::Left);
    text(16.0f, 25.2f, "PERFORMANCE", 1.05f, E::Left);
    text(16.0f, 27.4f, "DUAL-ENGINE", 1.05f, E::Left);
    text(16.0f, 29.6f, "REVERB MODELER", 1.05f, E::Left);

    // the black window: the input meter, the LCD, the status LEDs
    {
        E w;
        w.kind = E::Window;
        w.x = 38.0f, w.y = 3.5f, w.w = 136.0f, w.h = 38.5f, w.colour = kBlack;
        add(w);
    }
    {
        static const char* step[8] = {"-40", "-30", "-24", "-18", "-12", "-6", "-3", "CLIP"};
        const float xl = 43.5f, xr = 57.5f, top = 8.5f, dy = 3.45f;
        for (int s = 0; s < 8; s++) {
            const float y = top + float(7 - s) * dy;
            const uint32_t col = s == 7 ? 0xffff2a1a : s >= 5 ? 0xffffc020 : kGreen;   // [I: the colours; the photographs show only the green ones lit]
            bar(xl, y, LedMeterL + s, col, 4.6f, 1.5f);
            bar(xr, y, LedMeterR + s, col, 4.6f, 1.5f);
            text((xl + xr) / 2, y, step[s], 1.35f, E::Centre, kLight);
        }
        text(xl, 38.0f, "L", 1.5f, E::Centre, kLight);
        text((xl + xr) / 2, 38.0f, "dB", 1.35f, E::Centre, kLight);
        text(xr, 38.0f, "R", 1.5f, E::Centre, kLight);
    }
    const float lx = 72.0f, ly = 5.5f, lw = 64.0f, lh = 32.0f;
    {
        // a negative LCD: lit dots on dark glass [the photographs]
        E p;
        p.kind = E::Pixels;
        p.x = lx, p.y = ly, p.w = lw, p.h = lh;
        p.colour = 0xffc4e23c, p.style = int(0xff141a0c);
        p.size = 0.92f;   // a graphic LCD's finer grid: its dots nearly touch
        add(p);
        static const char* col[4] = {"A", "B", "C", "D"};   // the four columns EDIT A-D turn
        for (int c = 0; c < 4; c++) text(lx + lw / 8 + float(c) * lw / 4, 39.8f, col[c], 1.3f, E::Centre, kLight);
    }
    {
        const float tx = 160.0f, bx = 166.0f;
        auto status = [&](float y, int id, const char* s) {
            text(tx, y, s, 1.4f, E::Right, kLight);
            bar(bx, y, id, kAmber, 4.6f, 1.5f);
        };
        auto rule = [&](float y) { plate(142.0f, y - 0.12f, 27.0f, 0.24f, 0xff8a8a86, 0.0f); };
        status(9.0f, LedLimiter, "LIMITER");
        rule(12.6f);
        status(16.2f, Led96, "96 kHz");
        status(20.2f, Led48, "48 kHz");
        status(24.2f, Led441, "44.1 kHz");
        status(28.2f, LedExternal, "EXTERNAL");
        rule(31.8f);
        status(35.4f, LedMidi, "MIDI IN");
    }

    // EDIT A-D, each in its own section
    for (float x : {180.0f, 206.0f, 232.0f, 258.0f, 284.0f}) divider(x);
    static const char* letter[4] = {"A", "B", "C", "D"};
    static const char* edit[4] = {"EDIT A", "EDIT B", "EDIT C", "EDIT D"};
    for (int c = 0; c < 4; c++) {
        const float cx = 194.0f + 26.0f * float(c);
        plate(cx - 10.0f, 5.6f, 4.4f, 4.0f, 0xff141414);
        text(cx - 7.8f, 7.6f, letter[c], 2.0f, E::Centre, kLight);
        text(cx - 0.5f, 7.6f, "EDIT", 1.4f, E::Left);
        E e;
        e.kind = E::Encoder;
        e.x = cx - 7.0f, e.y = 26.0f - 7.0f, e.w = e.h = 14.0f, e.id = kEncoderIds + 10 * (4 - c), e.style = 1, e.text = edit[c];
        add(e);
    }
    text(232.0f, 40.6f, "TURN \xe2\x80\x93 PUSH", 1.35f);

    // the keys: three rows of four, legends over them, an LED in each cap's left end
    {
        const float x0 = 300.0f, dx = 19.5f, y0 = 12.2f, dy = 12.0f, w = 15.5f, h = 6.4f;
        auto key = [&](int col, int row, int id, const char* legend, int led_id, const char* hot) {
            const float cx = x0 + float(col) * dx, cy = y0 + float(row) * dy;
            E e;
            e.kind = E::Key;
            e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.style = E::DarkSquare, e.hotkey = hot;
            add(e);
            if (led_id >= 0) bar(cx - 4.6f, cy, led_id, kAmber, 3.0f, 1.2f);
            if (legend[0]) text(cx, cy - 5.3f, legend, 1.4f);
        };
        key(0, 0, KeyEngineA, "ENGINE A", LedEngineA, "a");
        key(1, 0, KeyEdit, "EDIT", LedEdit, "e");
        key(2, 0, KeyPageBack, "", -1, "[");
        key(3, 0, KeyPageFwd, "", -1, "]");
        text(x0 + 2.5f * dx, y0 - 5.3f, "\xe2\x97\x80  PAGE  \xe2\x96\xb6", 1.4f);
        key(0, 1, KeyEngineB, "ENGINE B", LedEngineB, "b");
        key(1, 1, KeyGraph, "GRAPH", LedGraph, "g");
        key(2, 1, KeyCompare, "COMPARE", LedCompare, "m");
        key(3, 1, KeyBypass, "BYPASS", LedBypass, "y");
        key(0, 2, KeyCombi, "COMBI.", LedCombi, "c");
        key(1, 2, KeyStore, "STORE", LedStore, "s");
        key(2, 2, KeySetup, "SETUP", LedSetup, "u");
        key(3, 2, KeyOk, "OK / TAP", LedOk, "\r");
    }

    // the PRESET wheel (no legend on the unit)
    divider(373.0f);
    {
        E e;
        e.kind = E::Encoder;
        e.x = 400.0f - 15.0f, e.y = 22.5f - 15.0f, e.w = e.h = 30.0f, e.id = kEncoderIds, e.style = 0, e.text = "PRESET";
        add(e);
    }

    // POWER: a rocker in its bezel (drawn only)
    divider(427.0f);
    plate(433.0f, 8.5f, 17.0f, 25.0f, 0xff101010, 1.0f);
    plate(435.5f, 11.0f, 12.0f, 20.0f, 0xff242424, 0.8f);
    plate(435.5f, 11.0f, 12.0f, 9.5f, 0xff2e2e2e, 0.8f);
    text(441.5f, 38.6f, "POWER", 1.4f);
    divider(456.0f);
    return L;
}

}  // namespace vverbplug
