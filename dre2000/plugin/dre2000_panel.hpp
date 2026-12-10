// The DRE-2000's remote controller as the kit's hardware panel (kit::PanelLayout). The mainframe
// has no controls; the remote is the unit's front panel. A vector drawing (nothing of the photos is
// shipped) from two reference photos of a remote, kept locally: one at an angle, rectified with the
// four corners of its key field, for the positions across; one nearly straight on, for the height
// against the width (the keys are about square). Millimetres; the width (170) is assumed, and the
// maker's name is left off the logo strip. The keys are printed membrane keys (kit Printed): their
// faces and legends are the plates and text drawn before each key.
//
// The panel is the firmware's own. A key sends the byte the remote sends for it into the Z80's
// serial port, and the firmware does the rest (Engine::press). The displays and LEDs are the bytes
// the firmware last sent the remote for each of its addresses (Firmware::remote). The key bytes,
// the addresses and their bits were found by driving the v.02 firmware with every byte and reading
// its key dispatch at 019A (CONFIRMED for what each byte does; which byte the remote's ENTER key
// sends is not known, below):
//   01-0F   BUZZER ON/OFF (all toggle 380E)        10-13 / 14-17  LOW CUT 30-200 Hz / HIGH CUT 2.5k-13k
//   20-23   RT LOW FREQ RANGE x0.5-x2.0            24-27          RT HIGH FREQ RANGE x0.25-x1.0
//   30      REVERB TIME                            31-35          E.RFL / SUB REV levels, E.RFL / PRE DLY / SUB REV delays
//                                                                 (K1, K2, T1, T2 in the echo and delay programs)
//   36      WRITE                                  37-3F          READ (each commits a typed value first)
//   40-47   the program keys                       50-59, 5A      the digits, the point
//   70, 71  UP, DOWN                               72-FF          ignored by the firmware
// v.02 has no byte that only ends a typed entry: the next function key, UP or DOWN, WRITE or READ
// does. ENTER sends 3F here (HYPOTHESIS), which commits as READ does and leaves READ armed.
//
// Remote addresses (segment bits a..g = 0..6, point 7): 03 the green key LEDs (K1, K2, T1, T2),
// 04 the blue ones (REVERB TIME, E.RFL and SUB REV levels, E.RFL / PRE DLY / SUB REV delays),
// 05 RT LOW (bits 0-3) and RT HIGH (4-7), 06 LOW CUT (0-3) and HIGH CUT (4-7), 07 the programs,
// 08-09 REVERB TIME, 0A LEVEL (bit 7 lights the leading "0.", as the photo of a lit remote at the
// power-up values shows: 3.0 / 0.5 / 45), 0B-0D DELAY TIME.
//
// HEADROOM is lit by the plugin (dre2000_machine.cpp): the input's peak at the 16-bit ADC, the LEDs at 30, 20 and 10 dB
// below its full scale and at full scale (0 dB), falling 20 dB/s (kit::PeakMeter). On the unit the mainframe measures
// the level: when the serial line is idle, v.02 sends the remote 10 | buzzer << 7 | (IN 21 & 0F) (0850-085C), so the
// four lamps are most likely port 21's low nibble. What drives that nibble (a detector, the converter's range bits)
// and which bit is which lamp are not known (no mainframe schematics), so the plugin lights them itself. Lenses green,
// green, green, red (the photo of a lit remote).
#pragma once
#include "../../shared/core/panel.hpp"
#include "../core/dre2000.hpp"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace dre2000plug {

enum DreLed {
    LedLowCut = 0,     // 4: LOW CUT FREQ 30, 50, 100, 200 Hz
    LedHighCut = 4,    // 4: HIGH CUT FREQ 2.5k, 5k, 10k, 13 kHz
    LedRtLow = 8,      // 4: RT LOW FREQ RANGE
    LedRtHigh = 12,    // 4: RT HIGH FREQ RANGE
    LedBlue = 16,      // 6: REVERB TIME, then the blue halves of the five LEVEL / DELAY TIME keys
    LedGreen = 22,     // 4: the green halves: K1, K2, T1, T2
    LedProgram = 26,   // 8: A-D REVERB, ECHO-1, ECHO-2, DELAY-1, DELAY-2
    LedBuzzer = 34,
    LedHeadroom = 35,  // 4: HEADROOM 30, 20, 10, 0 dB (the plugin's: not the firmware's)
    NumDreLeds = 39,
};
// the HEADROOM LEDs' levels re the ADC's full scale
constexpr float kHeadroomDb[4] = {-30.0f, -20.0f, -10.0f, 0.0f};
constexpr int kGreenHalf = 0x100;   // a two-colour key's lower (green) half: its id, plus the key's byte

inline kit::PanelLayout dre2000_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 170.0f;
    L.height = 328.0f;
    L.face = 0xffd4d4d1;   // the silver case
    L.ink = 0xff333333;
    L.legend_face = kit::Grotesque, L.legend_weight = 400;   // Helvetica Regular
    L.px_per_mm = 2.3f;
    L.leds = NumDreLeds;
    L.digits = 7;
    L.notes = "The remote, keys and displays as the firmware drives them. HEADROOM is the plugin's own meter of the "
              "input (0 dB = the converter's full scale; on the unit the mainframe's level, which the firmware passes on). "
              "LOW CUT / HIGH CUT light their keys only (the analog filters are not modelled); the buzzer is silent. "
              "ENTER sends the byte READ does (v.02 has no separate one).";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.0f, int just = E::Centre, uint32_t col = 0) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just, e.colour = col;
        add(e);
    };
    auto rect = [](std::string& d, float x0, float y0, float x1, float y1) {
        char b[96];
        std::snprintf(b, sizeof b, "M%.2f %.2f H%.2f V%.2f H%.2f Z", x0, y0, x1, y1, x0);
        d += b;
    };
    auto path = [&](const std::string& d, float x0, float y0, float x1, float y1, uint32_t col) {
        E e;
        e.kind = E::Path;
        e.text = d;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.colour = col;
        add(e);
    };
    auto plate = [&](float x, float y, float w, float h, uint32_t col, float corner = 0.7f) {
        E e;
        e.kind = E::Frame;
        e.style = 1;
        e.x = x, e.y = y, e.w = w, e.h = h, e.colour = col, e.size = corner;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, float d = 1.8f, uint32_t colour = 0) {
        E e;
        e.kind = E::Led;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.id = id, e.colour = colour;
        add(e);
    };
    // a membrane key: its printed face is the plate and legends drawn before it
    auto key = [&](float x, float y, float w, float h, int id, const char* hotkey = "") {
        E e;
        e.kind = E::Key;
        e.x = x, e.y = y, e.w = w, e.h = h, e.id = id, e.style = E::Printed, e.hotkey = hotkey;
        add(e);
    };
    auto digit = [&](float x, float y, int id) {
        E e;
        e.kind = E::Digit;
        e.x = x, e.y = y, e.w = 9.3f, e.h = 14.0f, e.id = id, e.size = 1.3f;
        add(e);
    };
    // a caption over a group: a printed bracket (a rule with its ends turned down) broken by the caption
    auto bracket = [&](float x0, float x1, float y, const char* cap) {
        const float capH = 2.7f, em = capH / 0.729f;   // the remote's legends are large (both reference remotes)
        // the caption's width from Nimbus Sans Regular's capital advances (em; shared/fonts)
        static const float adv[26] = {0.667f, 0.667f, 0.722f, 0.722f, 0.667f, 0.611f, 0.778f, 0.722f, 0.278f, 0.500f, 0.667f, 0.556f, 0.833f,
                                      0.722f, 0.778f, 0.667f, 0.778f, 0.722f, 0.667f, 0.611f, 0.722f, 0.667f, 0.944f, 0.667f, 0.667f, 0.611f};
        float tw = 0;
        for (const char* c = cap; *c; c++) tw += (*c >= 'A' && *c <= 'Z' ? adv[*c - 'A'] : 0.278f) * em;
        const float cx = (x0 + x1) / 2, gap = tw / 2 + 1.5f, t = 0.3f, drop = 2.4f;
        std::string d;
        rect(d, x0, y - t / 2, cx - gap, y + t / 2);
        rect(d, cx + gap, y - t / 2, x1, y + t / 2);
        rect(d, x0, y - t / 2, x0 + t, y + drop);
        rect(d, x1 - t, y - t / 2, x1, y + drop);
        path(d, x0, y - t / 2, x1, y + drop, 0xff3a3a3a);
        text(cx, y, cap, capH);
    };
    const uint32_t dark = 0xff3d3e3d, blue = 0xff3170d6, green = 0xff2fae4c, orange = 0xffee6a25, grey = 0xff767775,
                   white = 0xfff2f2f0, darkInk = 0xff2a2a2a;

    // ---- the case: the logo strip (the maker's name left off), the recessed key field, DIGITAL ----
    plate(8.6f, 29.6f, 152.8f, 266.8f, 0xff8e8f8c, 3.3f);   // the recess's shadowed edge
    plate(9.0f, 30.0f, 152.0f, 266.0f, 0xffbcbdb9, 3.0f);   // the membrane
    text(14.0f, 21.0f, "DIGITAL REVERBERATOR", 2.3f, E::Left, 0xff303030);
    {
        std::string d;
        rect(d, 52.0f, 20.85f, 100.4f, 21.15f);
        path(d, 52.0f, 20.85f, 100.4f, 21.15f, 0xff303030);
    }
    plate(101.4f, 17.3f, 53.0f, 7.3f, 0xff3a66c8, 0.2f);
    {
        // "DRE 2000" in the badge's squared outline letters: white strokes, hollowed in the badge's blue.
        // Each glyph is axis-aligned centre lines in a 1 x 1 box.
        struct Seg { float x0, y0, x1, y1; };
        const std::vector<Seg> D = {{0, 0, 0.78f, 0}, {1, 0.22f, 1, 0.78f}, {0, 1, 0.78f, 1}, {0, 0, 0, 1}};
        const std::vector<Seg> R = {{0, 0, 0, 1}, {0, 0, 1, 0}, {1, 0, 1, 0.5f}, {0, 0.5f, 1, 0.5f}, {0.45f, 0.5f, 1, 1}};
        const std::vector<Seg> Ee = {{0, 0, 0, 1}, {0, 0, 1, 0}, {0, 0.5f, 0.85f, 0.5f}, {0, 1, 1, 1}};
        const std::vector<Seg> Two = {{0, 0, 1, 0}, {1, 0, 1, 0.5f}, {0, 0.5f, 1, 0.5f}, {0, 0.5f, 0, 1}, {0, 1, 1, 1}};
        const std::vector<Seg> Zero = {{0, 0, 1, 0}, {1, 0, 1, 1}, {0, 1, 1, 1}, {0, 0, 0, 1}};
        const std::vector<const std::vector<Seg>*> word = {&D, &R, &Ee, nullptr, &Two, &Zero, &Zero, &Zero};
        const float gw = 4.3f, gh = 4.4f, pitch = 5.8f, space = 2.6f, y0 = 18.75f;
        float x = 101.4f + (53.0f - (7 * pitch + space - (pitch - gw))) / 2;
        std::string outer, inner;
        for (auto* g : word) {
            if (!g) { x += space; continue; }
            for (const auto& sg : *g) {
                const float ax = x + sg.x0 * gw, ay = y0 + sg.y0 * gh, bx = x + sg.x1 * gw, by = y0 + sg.y1 * gh;
                if (ax != bx && ay != by) {   // a diagonal: a parallelogram, its thickness across
                    auto para = [&](std::string& d, float t) {
                        char b[160];
                        std::snprintf(b, sizeof b, "M%.2f %.2f L%.2f %.2f L%.2f %.2f L%.2f %.2f Z", ax - t, ay, ax + t, ay, bx + t, by + t,
                                      bx - t, by + t);
                        d += b;
                    };
                    para(outer, 0.5f);
                    para(inner, 0.18f);
                    continue;
                }
                rect(outer, ax - 0.45f, ay - 0.45f, bx + 0.45f, by + 0.45f);
                rect(inner, ax - 0.16f, ay - 0.16f, bx + 0.16f, by + 0.16f);
            }
            x += pitch;
        }
        path(outer, 101.4f, 17.3f, 154.4f, 24.6f, 0xfff0f2f8);
        path(inner, 101.4f, 17.3f, 154.4f, 24.6f, 0xff3a66c8);
    }
    {
        // DIGITAL on the case below the key field: a squared bold face printed as a dot screen
        const char* glyphs[7][11] = {
            {"######.", "#######", "##...##", "##...##", "##...##", "##...##", "##...##", "##...##", "##...##", "#######", "######."},
            {"##", "##", "##", "##", "##", "##", "##", "##", "##", "##", "##"},
            {".######", "#######", "##.....", "##.....", "##.....", "##..###", "##..###", "##...##", "##...##", "#######", ".######"},
            {"##", "##", "##", "##", "##", "##", "##", "##", "##", "##", "##"},
            {"######", "######", "..##..", "..##..", "..##..", "..##..", "..##..", "..##..", "..##..", "..##..", "..##.."},
            {".#####.", "#######", "##...##", "##...##", "##...##", "#######", "#######", "##...##", "##...##", "##...##", "##...##"},
            {"##....", "##....", "##....", "##....", "##....", "##....", "##....", "##....", "##....", "######", "######"},
        };
        const float pitch = 0.855f, dot = 0.56f, x0 = 13.7f, y0 = 304.3f;
        std::string d;
        float x = x0;
        for (auto& g : glyphs) {
            const int w = int(std::string(g[0]).size());
            for (int r = 0; r < 11; r++)
                for (int c = 0; c < w; c++)
                    if (g[r][c] == '#') rect(d, x + c * pitch, y0 + r * pitch, x + c * pitch + dot, y0 + r * pitch + dot);
            x += (w + 2) * pitch;
        }
        path(d, x0, y0, x, y0 + 11 * pitch, 0xff27306b);
    }

    // ---- HEADROOM (lit by the plugin from the input level) and BUZZER ON/OFF ----
    bracket(14.3f, 81.4f, 43.8f, "HEADROOM");
    plate(14.3f, 47.4f, 67.1f, 12.2f, 0xff313231, 0.6f);
    const char* hr[4] = {"30", "20", "10", "0dB"};
    for (int k = 0; k < 4; k++) {
        led(19.6f + 17.1f * k, 51.0f, LedHeadroom + k, 1.8f, k < 3 ? 0xff38d048 : 0xffff3020);
        text(19.6f + 17.1f * k, 57.0f, hr[k], 2.3f, E::Centre, white);
    }
    text(136.6f, 57.0f, "BUZZER", 2.2f, E::Right);
    plate(138.1f, 45.0f, 15.2f, 14.5f, dark);
    text(145.7f, 57.0f, "ON/OFF", 2.0f, E::Centre, white);
    key(138.1f, 45.0f, 15.2f, 14.5f, 0x01);
    led(141.1f, 48.2f, LedBuzzer);

    // ---- four rows of four keys under brackets: the cut filters, then the RT ranges ----
    const float kw = 15.2f, kh = 15.6f, kp = 17.6f, xl = 14.0f, xr = 85.4f;
    auto keyRow = [&](float y, const char* capL, const char* capR, int idL, int idR, int ledL, int ledR, const char* const* legends) {
        bracket(xl, xl + 3 * kp + kw, y - 4.9f, capL);
        bracket(xr, xr + 3 * kp + kw, y - 4.9f, capR);
        for (int k = 0; k < 8; k++) {
            const float x = (k < 4 ? xl : xr) + kp * float(k & 3);
            plate(x, y, kw, kh, dark);
            text(x + 1.3f, y + kh - 2.4f, legends[k], 2.8f, E::Left, white);
            key(x, y, kw, kh, (k < 4 ? idL : idR) + (k & 3));
            led(x + 3.0f, y + 3.2f, (k < 4 ? ledL : ledR) + (k & 3));
        }
    };
    const char* cuts[8] = {"30", "50", "100", "200Hz", "2.5k", "5k", "10k", "13kHz"};
    const char* ranges[8] = {"\xc3\x97" "0.5", "\xc3\x97" "1.0", "\xc3\x97" "1.5", "\xc3\x97" "2.0",
                             "\xc3\x97" "0.25", "\xc3\x97" "0.33", "\xc3\x97" "0.5", "\xc3\x97" "1.0"};
    keyRow(70.7f, "LOW CUT FREQ", "HIGH CUT FREQ", 0x10, 0x14, LedLowCut, LedHighCut, cuts);
    keyRow(97.3f, "RT LOW FREQ RANGE", "RT HIGH FREQ RANGE", 0x20, 0x24, LedRtLow, LedRtHigh, ranges);

    // ---- the three displays: REVERB TIME (s), LEVEL, DELAY TIME (ms), one LED module per digit ----
    const float wy = 123.3f, wh = 23.2f;
    bracket(48.8f, 89.1f, 118.5f, "LEVEL");
    bracket(91.6f, 152.9f, 118.5f, "DELAY TIME");
    auto window = [&](float x0, float x1) {
        E e;
        e.kind = E::Window;
        e.x = x0, e.y = wy, e.w = x1 - x0, e.h = wh, e.colour = 0xff2a2a2a;
        add(e);
    };
    window(14.0f, 46.1f);
    window(48.8f, 89.1f);
    window(91.6f, 152.9f);
    const float mods[7] = {15.6f, 30.4f, 51.0f, 65.8f, 98.8f, 113.6f, 128.4f};
    for (int k = 0; k < 7; k++) {
        plate(mods[k], wy + 1.5f, 14.8f, 17.4f, 0xff1c1616, 0.3f);
        digit(mods[k] + 2.4f, wy + 3.2f, k);
    }
    text(45.3f, wy + wh - 1.9f, "SEC", 1.9f, E::Right, white);
    text(152.1f, wy + wh - 1.9f, "m SEC", 1.9f, E::Right, white);

    // ---- the function keys: REVERB TIME, then five two-colour keys (the blue half names the
    // reverb programs' setting, the green half the echo and delay programs'; one key, one byte) ----
    const float fy = 148.0f, fh = 21.2f, half = fh / 2;
    plate(14.0f, fy, 32.1f, fh, blue);
    text(15.8f, fy + 14.2f, "REVERB", 2.7f, E::Left, white);
    text(15.8f, fy + 17.6f, "TIME", 2.7f, E::Left, white);
    text(44.4f, fy + 15.4f, "0-9.9", 2.0f, E::Right, white);
    key(14.0f, fy, 32.1f, fh, 0x30);
    led(17.0f, fy + 3.0f, LedBlue);
    const float fx[5] = {48.8f, 69.8f, 91.6f, 112.6f, 133.6f}, fw = 19.3f;
    const char* top[5] = {"E.RFL", "SUB REV", "E.RFL", "PRE DLY", "SUB REV"};
    const char* topr[5] = {"0-0.9", "0-0.9", "0-255", "0-255", "0-255"};
    const char* low[5] = {"K1", "K2", "T1", "T2", ""};
    const char* lowr[5] = {"0-0.9", "0-0.9", "0-999", "0-499", ""};
    for (int k = 0; k < 5; k++) {
        const float x = fx[k];
        plate(x, fy, fw, fh, green);
        plate(x, fy, fw, half, blue);
        {
            std::string d;   // square off the blue half's lower corners
            rect(d, x, fy + half - 1.0f, x + fw, fy + half);
            path(d, x, fy + half - 1.0f, x + fw, fy + half, blue);
        }
        text(x + 4.6f, fy + 2.7f, topr[k], 2.0f, E::Left, white);
        text(x + 1.6f, fy + 7.9f, top[k], 2.7f, E::Left, white);
        if (low[k][0]) {
            text(x + 4.6f, fy + half + 2.7f, lowr[k], 2.0f, E::Left, white);
            text(x + 1.6f, fy + half + 7.9f, low[k], 2.7f, E::Left, white);
        }
        key(x, fy, fw, half, 0x31 + k);
        led(x + 2.6f, fy + 2.7f, LedBlue + 1 + k);
        key(x, fy + half, fw, half, kGreenHalf + 0x31 + k);
        if (low[k][0]) led(x + 2.6f, fy + half + 2.7f, LedGreen + k);
    }

    // ---- the programs, two columns of four ----
    const float row[5] = {180.4f, 201.4f, 222.4f, 243.4f, 264.4f}, ph = 19.3f, pw = 19.6f;
    const char* letters[4] = {"A", "B", "C", "D"};
    const char* greens[4] = {"ECHO-1", "ECHO-2", "DELAY-1", "DELAY-2"};
    for (int k = 0; k < 8; k++) {
        const bool rev = k < 4;
        const float x = rev ? 14.0f : 34.6f, y = row[k & 3];
        plate(x, y, pw, ph, rev ? blue : green);
        if (rev) {
            text(x + 1.6f, y + 11.9f, letters[k], 4.2f, E::Left, white);
            text(x + 1.6f, y + 16.5f, "REVERB", 2.8f, E::Left, white);
        } else {
            text(x + 1.8f, y + 16.2f, greens[k & 3], 2.8f, E::Left, white);
        }
        key(x, y, pw, ph, 0x40 + k);
        led(x + 3.0f, y + 3.0f, LedProgram + k);
    }

    // ---- WRITE / READ / UP / DOWN and the keypad ----
    auto plain = [&](float x, float y, float w, uint32_t col, const char* legend, float cap, int id, const char* hotkey = "") {
        plate(x, y, w, ph, col);
        text(x + w / 2, y + ph / 2, legend, cap, E::Centre, darkInk);
        key(x, y, w, ph, id, hotkey);
    };
    const float c0 = 69.8f, c1 = 91.6f, c2 = 112.6f, c3 = 133.6f, cw = 19.3f;
    plain(c0, row[0], cw, orange, "WRITE", 3.2f, 0x36);
    plain(c0, row[1], cw, grey, "READ", 3.2f, 0x37);
    plain(c0, row[3], cw, grey, "UP", 3.2f, 0x70, "UP");
    plain(c0, row[4], cw, grey, "DOWN", 3.2f, 0x71, "DOWN");
    const char* pad = "789456123";
    static const char* labs[10] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
    for (int k = 0; k < 9; k++) {
        const int n = pad[k] - '0';
        const float x = k % 3 == 0 ? c1 : k % 3 == 1 ? c2 : c3;
        plain(x, row[k / 3], cw, grey, labs[n], 5.2f, 0x50 + n, labs[n]);
    }
    plain(c1, row[3], c3 - c1 - 1.7f, grey, "0", 5.2f, 0x50, "0");
    plain(c3, row[3], cw, grey, ".", 5.2f, 0x5A, ".");
    plain(c1, row[4], c3 + cw - c1, orange, "ENTER", 3.5f, 0x3F, "\\r");
    return L;
}

// What the remote shows now: the bytes the firmware last sent it. adopt/serial: the machine's offer.
inline kit::PanelState dre2000_panel_state(const dre2000::Firmware& fw, const std::vector<float>& adopt, uint32_t serial) {
    kit::PanelState p;
    p.valid = true;
    auto r = [&](int a) { return fw.remote(a); };
    const uint8_t lv = r(0x0A);
    p.digits = {r(0x08), r(0x09), uint8_t(lv & 0x80 ? 0xBF : 0x00), uint8_t(lv & 0x7F), r(0x0B), r(0x0C), r(0x0D)};
    p.leds.assign(NumDreLeds, 0);
    auto bit = [&](int a, int b) { return uint8_t((r(a) >> b & 1) ? 255 : 0); };
    for (int k = 0; k < 4; k++) {
        p.leds[size_t(LedLowCut + k)] = bit(0x06, k);
        p.leds[size_t(LedHighCut + k)] = bit(0x06, 4 + k);
        p.leds[size_t(LedRtLow + k)] = bit(0x05, k);
        p.leds[size_t(LedRtHigh + k)] = bit(0x05, 4 + k);
        p.leds[size_t(LedGreen + k)] = bit(0x03, k);
    }
    for (int k = 0; k < 6; k++) p.leds[size_t(LedBlue + k)] = bit(0x04, k);
    for (int k = 0; k < 8; k++) p.leds[size_t(LedProgram + k)] = bit(0x07, k);
    p.leds[LedBuzzer] = fw.buzzer() ? 255 : 0;
    p.adopt = adopt;
    p.adopt_serial = serial;
    return p;
}

}  // namespace dre2000plug
