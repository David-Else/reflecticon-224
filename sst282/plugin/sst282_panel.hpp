// The SST-282 "Space Station" front panel for the kit's hardware mode (kit::PanelLayout), measured
// from a straight-on reference photo (the SST-282 project's
// photos/sst282_front_straight_sn20923B_soundgas.jpg, cross-checked against sn18672D and sn1658;
// local reference only: nothing of them is shipped, this is a vector drawing at their positions).
// 19" 3U (483 x 132.5), millimetres: 4.565 photo px per mm across (the 2205 px face over 483 mm)
// and 4.657 down (the 617 px face over 132.5 mm; the photo is ~2 % tall). The vertical scale puts
// the rack slots at 37.9 and 95.2 mm, against the EIA 38.1 and 95.25.
//
// The knob caps stand off their shafts in the photo (the camera's angle on tall knobs: up to 6 mm at
// the left end), so each knob is placed where its printed scale centres, as in the StarGate panel.
//
// The unit: no processor. The knobs are the plugin's parameters, except ECHO DELAY TIME, which the
// echo SAR (U37) converts only while PUSH TO SET is held: it is a panel input (kEchoPotInput). All the
// buttons are in one Schadow/Centralab bank: the eight AUDITION DELAY PROGRAMS buttons are interlocked
// (one in at a time); the row button (S1A), the REVERB PROGRAM button, MIXED/DRY (S1) and
// REVERB/ECHO (S2) push on / push off; PUSH TO SET is momentary. The legends say which position is
// which: the printed symbol above (a low step) is the button out, the one below (a tall step) the
// button in. So out = ROOMS/COMBS row, LONG, MIXED, REVERB; in = DELAY CLUSTERS/SPACE REPEATS,
// MEDIUM, DRY, ECHO.
//
// Ids:
//   keys     1-8 the program buttons, 9 the row button, 10 REVERB PROGRAM (one button: LONG out,
//            MEDIUM in; there is no 11 on the unit), 12 PUSH TO SET, 13 MIXED/DRY, 14 REVERB/ECHO
//            (both push buttons, so keys, not switches); POWER is drawn only (-1)
//   LEDs     0-3 PEAK LEVEL -30, -15, -6, 0 dB. That is all the unit has: no button lights, so 4-11
//            (programs), 12 (row), 13/14 (decay), 15 (mixed) and 16 (reverb) are not drawn. The red
//            pilot beside POWER is drawn dark (-1).
//   inputs   1 the echo delay pot (1-255 ms, as the SAR reads it)
//
// Legends: all read clearly in the photo. Judgement calls: the attenuator scales' infinity mark prints
// as a round "OO" and is drawn as the infinity sign; the input and feedback knobs hide one numeral
// each in every photo (the "2" and the "8"), drawn at their places in the 0-10 series; the LF / HF CUT
// scales' 9 o'clock numeral is hidden under the cap in every photo and is left off.
//
// Key caps: the sn20923B unit's (sn1750-2A, also photographed, has green program caps and teal knobs:
// an early variant, not drawn). Each colour is the median of the middle 60 % of the cap in the straight
// photo: the program buttons #1a4862 (a steel blue, the out caps 1-3 and 5-8 agree within 3 levels),
// MIXED/DRY a navy #01305a, REVERB/ECHO #c90101, REVERB PROGRAM and PUSH TO SET a lighter red #d5261c
// (#d8271d and #d2261a), POWER cream #ecdbaf. The row button samples darker (#0d405d), as does program
// 4 (#0d4260): most likely the two pushed in, sitting lower under the light, so the row button is drawn
// in the program buttons' blue. The kit draws a cap lighter at the top and darker at the bottom, its
// middle at 19.45 + 0.824 x the cap's value per channel (kit_panel.cpp: brighter(0.18) to darker(0.25)),
// so each cap's colour is (median - 19.45) / 0.824, clamped: drawn, its middle is the photo's median
// (the reds' and the navy's near-zero channels come out at 19). A cap the machine reports pushed in is
// drawn lower, darker (by about the 0.86 the photo's pushed-in caps show) and with the held-key outline.
// The PEAK LEVEL lenses and the pilot are flat rectangular bars; unlit in every photo (grey-green,
// grey-green, amber, dull red), so the lit colours are the usual green, amber and red.
#pragma once
#include "../../shared/core/panel.hpp"
#include <cmath>
#include <cstdio>
#include <string>

namespace sst282plug {

enum SstKey {
    KeyProgram1 = 1,   // ... 8, left to right
    KeyRow = 9,
    KeyDecayA = 10,    // REVERB PROGRAM: LONG (out) / MEDIUM (in)
    KeyDecayB = 11,    // a second decay button: not on this unit, so not drawn
    KeyPushToSet = 12,
    KeyMixed = 13,
    KeyMode = 14,
};
enum SstLed {
    LedPeak30 = 0, LedPeak15 = 1, LedPeak6 = 2, LedPeak0 = 3,
    LedProgram1 = 4,   // 4-11: no lights on the unit (not drawn)
    LedRow = 12, LedDecayA = 13, LedDecayB = 14, LedMixed = 15, LedReverb = 16,   // not on the unit
    NumSstLeds = 17,
};
constexpr int kEchoPotInput = 1;

inline kit::PanelLayout sst282_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 132.5f;
    L.face = 0xff151515;   // black brushed anodising
    L.ink = 0xffe6e2d2;    // the cream legends
    L.legend_face = kit::Grotesque, L.legend_weight = 700;   // Helvetica bold capitals
    L.leds = NumSstLeds;
    L.inputs.push_back(kit::PanelInput{kEchoPotInput, "Echo delay pot", 1.0f, 255.0f, 100.0f});
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 3.1f, int just = E::Centre) {
        E e;
        e.kind = E::Text;
        e.x = x, e.y = y, e.text = s, e.size = size, e.style = just;
        add(e);
    };
    // the section heads are letter-spaced on the unit (about 15 % wider than the same letters set solid)
    auto head = [&](float x, float y, const char* s, float size = 3.1f) {
        text(x, y, s, size);
        L.elements.back().tracking = 0.1f;
    };
    auto hole = [&](float cx, float cy, int style) {
        E e;
        e.kind = E::Hole;
        float w = style == 0 ? 8.0f : 5.4f, h = style == 0 ? 6.6f : w;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = style;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t col, float w = 8.0f, float h = 2.6f) {   // the flat rectangular lenses
        E e;
        e.kind = E::Led;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.colour = col, e.style = E::LedBar;
        add(e);
    };
    auto pot = [&](float cx, float cy, float d, const char* param, int id, uint32_t cap) {
        E e;
        e.kind = E::Pot;
        e.x = cx - d / 2, e.y = cy - d / 2, e.w = e.h = d, e.param = param, e.id = id, e.colour = cap, e.style = E::Dial300 | E::PotWideCap;
        add(e);
    };
    auto key = [&](float cx, float cy, float w, float h, int id, uint32_t cap, const char* hot) {   // a coloured cap
        E e;
        e.kind = E::Key;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.id = id, e.style = E::ColourSquare, e.colour = cap, e.hotkey = hot;
        add(e);
    };

    // printed artwork: each stroke its own filled Path (so overlaps never cancel)
    char buf[512];
    constexpr float lw = 0.6f;   // the printed line weight (~3 px in the photo)
    auto path = [&](float x0, float y0, float x1, float y1) {
        E e;
        e.kind = E::Path;
        e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.text = buf;
        add(e);
    };
    auto seg = [&](float x0, float y0, float x1, float y1) {   // a straight stroke with square ends
        const float len = std::hypot(x1 - x0, y1 - y0);
        if (len <= 0) return;
        const float dx = (x1 - x0) / len * lw / 2, dy = (y1 - y0) / len * lw / 2;
        const float ax = x0 - dx, ay = y0 - dy, bx = x1 + dx, by = y1 + dy;   // extended by half the weight
        std::snprintf(buf, sizeof buf, "M%.3f %.3f L%.3f %.3f L%.3f %.3f L%.3f %.3f Z", ax - dy, ay + dx, bx - dy, by + dx, bx + dy, by - dx,
                      ax + dy, ay - dx);
        path(std::fmin(x0, x1) - lw, std::fmin(y0, y1) - lw, std::fmax(x0, x1) + lw, std::fmax(y0, y1) + lw);
    };
    auto poly = [&](std::initializer_list<float> p) {   // x0 y0 x1 y1 ...
        const float* v = p.begin();
        for (size_t i = 0; i + 3 < p.size(); i += 2) seg(v[i], v[i + 1], v[i + 2], v[i + 3]);
    };
    auto arrow = [&](float tx, float ty, float ux, float uy) {   // a head with its tip at (tx, ty), pointing along (ux, uy)
        const float n = std::hypot(ux, uy);
        ux /= n, uy /= n;
        const float bx = tx - 1.7f * ux, by = ty - 1.7f * uy, hw = 0.75f;
        std::snprintf(buf, sizeof buf, "M%.3f %.3f L%.3f %.3f L%.3f %.3f Z", tx, ty, bx + uy * hw, by - ux * hw, bx - uy * hw, by + ux * hw);
        path(std::fmin(tx, bx) - hw, std::fmin(ty, by) - hw, std::fmax(tx, bx) + hw, std::fmax(ty, by) + hw);
    };
    auto disc = [&](float cx, float cy, float r) {
        std::snprintf(buf, sizeof buf, "M%.3f %.3f A%.3f %.3f 0 1 1 %.3f %.3f A%.3f %.3f 0 1 1 %.3f %.3f Z", cx + r, cy, r, r, cx - r, cy, r, r,
                      cx + r, cy);
        path(cx - r, cy - r, cx + r, cy + r);
    };
    auto ring = [&](float cx, float cy, float r) {   // outer clockwise, inner anticlockwise
        const float ro = r + lw / 2, ri = r - lw / 2;
        std::snprintf(buf, sizeof buf,
                      "M%.3f %.3f A%.3f %.3f 0 1 1 %.3f %.3f A%.3f %.3f 0 1 1 %.3f %.3f Z "
                      "M%.3f %.3f A%.3f %.3f 0 1 0 %.3f %.3f A%.3f %.3f 0 1 0 %.3f %.3f Z",
                      cx + ro, cy, ro, ro, cx - ro, cy, ro, ro, cx + ro, cy, cx + ri, cy, ri, ri, cx - ri, cy, ri, ri, cx + ri, cy);
        path(cx - ro, cy - ro, cx + ro, cy + ro);
    };
    auto rect = [&](float x0, float y0, float x1, float y1) { poly({x0, y0, x1, y0, x1, y1, x0, y1, x0, y0}); };
    auto summer = [&](float cx, float cy, float r) {   // the summing node: a ring with a plus
        ring(cx, cy, r);
        seg(cx - 0.62f * r, cy, cx + 0.62f * r, cy), seg(cx, cy - 0.62f * r, cx, cy + 0.62f * r);
    };
    auto varres = [&](float cx, float cy) {   // the variable-resistor symbol across a line: a zigzag and an arrow
        const float ux = 0.62f, uy = -0.78f, nx = 0.78f, ny = 0.62f;   // along the zigzag (up-right) and across it
        const float a[7] = {-4.4f, -3.0f, -1.5f, 0.0f, 1.5f, 3.0f, 4.4f}, o[7] = {0, 1.1f, -1.1f, 1.1f, -1.1f, 1.1f, 0};
        for (int i = 0; i < 6; i++)
            seg(cx + a[i] * ux + o[i] * nx, cy + a[i] * uy + o[i] * ny, cx + a[i + 1] * ux + o[i + 1] * nx, cy + a[i + 1] * uy + o[i + 1] * ny);
        seg(cx - 1.6f, cy - 0.4f, cx + 3.2f, cy - 3.8f);
        arrow(cx + 4.2f, cy - 4.5f, 4.8f, -3.4f);
    };
    // the position symbols beside the latching buttons: a baseline with a step (low: out, tall: in)
    auto step = [&](float x0, float x1, float hx0, float hx1, float base, float top) {
        poly({x0, base, hx0, base, hx0, top, hx1, top, hx1, base, x1, base});
    };

    // rack slots and the panel screws
    hole(8.9f, 37.9f, 0), hole(474.1f, 38.0f, 0), hole(9.0f, 95.2f, 0), hole(473.7f, 95.6f, 0);
    hole(33.5f, 18.3f, 1), hole(449.3f, 18.3f, 1), hole(33.1f, 105.5f, 1), hole(449.0f, 106.5f, 1);
    hole(114.6f, 110.4f, 1), hole(359.8f, 110.6f, 1);

    // ---- the block diagram across the top ----
    text(42.1f, 22.5f, "IN", 2.3f);
    seg(45.6f, 22.5f, 61.8f, 22.5f), arrow(63.5f, 22.5f, 1, 0);
    varres(56.1f, 22.5f);
    poly({58.5f, 22.5f, 58.5f, 31.9f, 67.0f, 31.9f}), arrow(68.7f, 31.9f, 1, 0);
    text(70.6f, 31.9f, "DIRECT", 2.3f, E::Left);
    summer(69.2f, 22.5f, 5.6f);
    poly({92.2f, 5.3f, 84.3f, 5.3f, 74.6f, 15.9f}), arrow(73.4f, 17.3f, -0.68f, 0.74f);
    text(94.0f, 5.3f, "REVERB/ECHO", 2.3f, E::Left);
    seg(74.8f, 22.5f, 78.7f, 22.5f), arrow(80.4f, 22.5f, 1, 0);
    // the equaliser box with its response curves
    rect(80.4f, 16.2f, 119.2f, 28.8f);
    text(84.6f, 18.9f, "60", 2.2f), text(94.4f, 18.9f, "300", 2.2f), text(104.9f, 18.9f, "2k", 2.2f), text(113.7f, 18.9f, "7kHz", 2.2f);
    seg(92.2f, 22.4f, 103.8f, 22.4f);
    poly({82.8f, 24.9f, 92.2f, 22.4f}), poly({82.8f, 26.6f, 92.2f, 23.6f});
    poly({103.8f, 22.4f, 117.2f, 23.9f}), poly({103.8f, 23.6f, 117.2f, 25.3f}), poly({103.8f, 24.6f, 117.2f, 26.8f});
    seg(119.2f, 22.5f, 183.4f, 22.5f), arrow(185.1f, 22.5f, 1, 0);
    // the processor, its tap arrows down to the mixer, and the feedback sum above it
    rect(185.1f, 18.0f, 324.6f, 29.6f);
    text(256.0f, 23.8f, "MULTI-TAP DIGITAL DELAY  REVERBERATION PROCESSOR", 2.9f);
    for (float x : {192.1f, 196.5f, 233.1f, 236.8f, 274.0f, 276.9f, 312.2f, 317.6f}) seg(x, 29.6f, x, 30.6f), arrow(x, 32.2f, 0, 1);
    summer(277.8f, 9.3f, 5.6f);
    poly({222.1f, 18.0f, 222.1f, 5.3f, 269.1f, 5.3f, 271.6f, 6.6f}), arrow(273.1f, 7.4f, 1.0f, 0.55f);
    poly({227.2f, 18.0f, 227.2f, 9.3f, 270.5f, 9.3f}), arrow(272.2f, 9.3f, 1, 0);
    disc(260.4f, 11.9f, 0.45f), disc(262.7f, 13.3f, 0.45f), disc(264.8f, 14.4f, 0.45f);
    seg(266.6f, 12.8f, 269.3f, 11.9f), arrow(270.9f, 11.4f, 1.0f, -0.35f);
    seg(273.6f, 14.8f, 272.0f, 16.6f), arrow(271.0f, 18.0f, -0.6f, 1.0f);
    seg(231.5f, 16.5f, 231.5f, 18.0f), seg(268.3f, 16.5f, 268.3f, 18.0f);
    // the REVERB / ECHO selector and the feedback pot, back round to the input
    poly({283.4f, 8.9f, 349.4f, 8.9f, 349.4f, 20.7f, 366.0f, 20.7f});
    poly({314.5f, 18.0f, 314.5f, 13.7f, 340.8f, 13.7f, 340.8f, 26.5f, 366.2f, 26.5f});
    disc(366.9f, 20.7f, 0.95f), disc(367.1f, 26.5f, 0.95f), disc(374.7f, 23.1f, 0.95f);
    seg(374.7f, 23.1f, 368.4f, 21.0f);
    text(357.9f, 18.4f, "REVERB", 2.3f), text(357.2f, 24.4f, "ECHO", 2.3f);
    poly({374.7f, 23.1f, 419.3f, 23.1f, 419.3f, 5.3f, 403.0f, 5.3f}), arrow(401.3f, 5.3f, -1, 0);
    varres(409.2f, 23.2f);

    // ---- input and equalisation ----
    const uint32_t black = 0xff1c1c1c, blue = 0xff2a6cc4, red = 0xffe0261c;
    // the key caps: the photo's medians (header) #1a4862, #01305a, #c90101, #d5261c, #ecdbaf, as cap colours
    const uint32_t capProgram = 0xff08405f, capMixed = 0xff002356, capReverb = 0xffdc0000, capRed = 0xffeb170a, capPower = 0xfffff2bd;
    struct Num { float dx, dy; const char* s; };
    auto scale = [&](float cx, float cy, std::initializer_list<Num> nums, float size) {
        for (const Num& n : nums) text(cx + n.dx, cy + n.dy, n.s, size);
    };
    const std::initializer_list<Num> zeroTen = {{-6.8f, 12.7f, "0"}, {-13.8f, -0.5f, "2"}, {-6.9f, -11.8f, "4"},
                                                {7.0f, -11.8f, "6"},  {13.8f, -0.5f, "8"},  {6.8f, 12.7f, "10"}};
    head(58.3f, 41.2f, "INPUT LEVEL");
    pot(56.0f, 58.8f, 21.5f, "inputLevel", -1, black);
    scale(56.0f, 58.8f, zeroTen, 2.0f);
    head(100.4f, 38.2f, "EQUALIZATION");
    text(85.8f, 43.4f, "LF CUT"), text(113.1f, 43.4f, "HF CUT");
    const std::initializer_list<Num> cut = {{-5.6f, -11.0f, "7"}, {5.6f, -11.0f, "5"}, {10.1f, 0.0f, "3"}, {-5.9f, 10.0f, "10"}, {5.9f, 10.0f, "0dB"}};
    pot(87.2f, 59.5f, 15.0f, "lfCut", -1, black);
    scale(87.2f, 59.5f, cut, 2.0f);
    pot(113.4f, 59.5f, 15.0f, "hfCut", -1, black);
    scale(113.4f, 59.5f, cut, 2.0f);

    // ---- direct and the audition delay mixer (attenuator scales in dB) ----
    const std::initializer_list<Num> atten = {{-4.4f, -16.3f, "9"}, {-13.1f, -10.5f, "12"}, {11.0f, -12.2f, "6"}, {-16.6f, 4.1f, "18"},
                                              {15.8f, 1.7f, "3"},   {-9.2f, 14.6f, "\xe2\x88\x9e"}, {9.6f, 14.6f, "0dB"}};
    const float kx[5] = {152.7f, 193.9f, 233.9f, 274.2f, 314.6f};
    const char* kparam[5] = {"direct", "taps12", "taps34", "taps56", "taps78"};
    const char* klabel[5] = {"DIRECT", "TAPS 1 & 2", "TAPS 3 & 4", "TAPS 5 & 6", "TAPS 7 & 8"};
    for (int i = 0; i < 5; i++) {
        text(kx[i], 38.2f, klabel[i]);
        pot(kx[i], 59.5f, 21.5f, kparam[i], -1, blue);
        scale(kx[i], 59.5f, atten, 2.7f);
    }
    poly({141.3f, 31.8f, 153.9f, 31.8f, 153.9f, 34.6f});   // the DIRECT path mark over its legend
    head(254.3f, 34.3f, "AUDITION DELAY MIXER");
    poly({194.1f, 36.0f, 194.1f, 34.0f, 223.4f, 34.0f});
    poly({285.4f, 34.0f, 315.2f, 34.0f, 315.2f, 36.1f});

    // ---- MIXED / DRY and REVERB / ECHO ----
    step(333.4f, 345.0f, 336.9f, 342.2f, 64.9f, 62.1f);
    step(333.4f, 344.6f, 335.8f, 342.6f, 84.4f, 78.4f);
    text(354.7f, 63.3f, "MIXED", 2.9f), text(370.3f, 63.3f, "REVERB", 2.9f);
    key(354.9f, 71.5f, 14.8f, 7.3f, KeyMixed, capMixed, "m");
    key(370.8f, 71.5f, 14.8f, 7.3f, KeyMode, capReverb, "e");
    text(354.6f, 81.2f, "DRY", 2.9f), text(370.3f, 81.2f, "ECHO", 2.9f);

    // ---- feedback ----
    text(407.9f, 36.1f, "REVERB/ECHO");
    text(407.6f, 41.2f, "FEEDBACK");
    pot(407.4f, 59.1f, 21.5f, "feedback", -1, red);
    scale(407.4f, 59.1f, zeroTen, 2.0f);

    // ---- the model legend (the maker's name above it is left off) and the peak meter ----
    text(37.3f, 94.2f, "SPACE STATION", 4.5f, E::Left);
    text(95.2f, 94.6f, "SST-282", 3.7f, E::Left);
    const float px[4] = {54.3f, 68.6f, 82.6f, 96.6f};
    const char* pn[4] = {"\xe2\x88\x92" "30", "\xe2\x88\x92" "15", "\xe2\x88\x92" "6", "0"};
    const uint32_t pc[4] = {0xff58e060, 0xff58e060, 0xffffb428, 0xffff3424};
    for (int i = 0; i < 4; i++) {
        text(px[i] - (i < 3 ? 0.8f : 0.0f), 109.5f, pn[i], 2.8f);
        led(px[i], 115.7f, LedPeak30 + i, pc[i]);
    }
    text(75.7f, 123.3f, "PEAK LEVEL-dB");

    // ---- the audition delay programs: the row button and the eight interlocked buttons ----
    head(222.4f, 88.9f, "AUDITION DELAY PROGRAMS");
    poly({140.6f, 103.4f, 140.6f, 99.1f, 148.7f, 99.1f});
    step(150.0f, 160.8f, 152.7f, 158.2f, 101.1f, 99.1f);
    key(139.3f, 109.8f, 14.0f, 6.9f, KeyRow, capProgram, "r");
    poly({140.3f, 115.9f, 140.3f, 124.6f, 149.0f, 124.6f});
    step(150.0f, 160.8f, 152.5f, 158.8f, 127.3f, 122.4f);
    const char* top[8] = {"1", "2", "3", "4", "6", "10", "22", "38"};
    const char* bottom[8] = {"FATTY", "CLOUD", "SLAP 1", "SLAP 2", "ECHO", "2", "3", "4"};
    const char* hot[8] = {"1", "2", "3", "4", "5", "6", "7", "8"};
    for (int i = 0; i < 8; i++) {
        const float x = 169.3f + 15.03f * float(i);
        text(x + 0.8f, 101.7f, top[i], 2.9f);
        key(x, 110.0f, 14.0f, 6.9f, KeyProgram1 + i, capProgram, hot[i]);
        text(x + (i < 5 ? 0.3f : 0.6f), 122.5f, bottom[i], 2.7f);
    }
    text(193.0f, 95.5f, "ROOMS", 3.2f);
    poly({169.7f, 98.3f, 169.7f, 95.1f, 184.0f, 95.1f}), poly({202.0f, 95.1f, 215.5f, 95.1f, 215.5f, 98.3f});
    text(252.5f, 95.6f, "COMBS", 3.2f);
    poly({229.6f, 98.3f, 229.6f, 95.1f, 242.5f, 95.1f}), poly({261.9f, 95.1f, 275.4f, 95.1f, 275.4f, 98.3f});
    text(199.7f, 128.4f, "DELAY CLUSTERS", 3.2f);
    poly({169.7f, 125.4f, 169.7f, 128.4f, 180.6f, 128.4f}), poly({218.6f, 128.4f, 230.2f, 128.4f, 230.2f, 126.0f});
    text(259.4f, 128.4f, "SPACE REPEATS", 3.2f);

    // ---- reverb program (one button: LONG out, MEDIUM in) and push to set ----
    head(304.8f, 89.3f, "REVERB");
    head(304.5f, 94.6f, "PROGRAM");
    text(304.7f, 101.7f, "LONG", 3.0f);
    key(304.8f, 110.3f, 14.7f, 7.9f, KeyDecayA, capRed, "l");
    text(304.7f, 122.4f, "MEDIUM", 3.0f);
    key(335.7f, 110.3f, 14.7f, 7.9f, KeyPushToSet, capRed, "p");
    text(334.3f, 122.8f, "PUSH TO SET", 3.0f);
    poly({335.1f, 126.3f, 335.1f, 130.0f, 388.6f, 130.0f, 388.6f, 128.5f});   // the bracket to the echo delay legend

    // ---- echo delay time (a panel input: the echo SAR reads it, not the host) ----
    pot(387.9f, 99.4f, 21.5f, "", kEchoPotInput, red);
    {
        const float ex[10] = {380.3f, 373.5f, 372.2f, 377.3f, 386.1f, 395.6f, 404.4f, 405.7f, 401.5f, 396.6f};
        const float ey[10] = {113.7f, 106.5f, 95.8f, 87.2f, 82.7f, 84.0f, 91.2f, 100.9f, 110.6f, 113.7f};
        const char* en[10] = {"0", "30", "60", "90", "120", "150", "180", "210", "240", "255"};
        for (int i = 0; i < 10; i++) text(ex[i], ey[i], en[i], 2.0f);
    }
    text(388.8f, 122.3f, "ECHO DELAY TIME (ms)", 3.2f);
    text(387.9f, 126.5f, "(ECHO MODE ONLY)", 2.3f);

    // ---- power ----
    head(430.9f, 100.2f, "POWER");
    key(431.2f, 111.2f, 16.9f, 7.7f, -1, capPower, "");
    led(412.0f, 115.9f, -1, 0xffff3424, 7.8f, 2.4f);   // the pilot lamp

    L.notes = "The knobs are the plugin's controls; ECHO DELAY TIME is read only while PUSH TO SET is held (computer key p). "
              "Programs 1-8 (keys 1-8) are interlocked; the row (r), REVERB PROGRAM LONG/MEDIUM (l), MIXED/DRY (m) and "
              "REVERB/ECHO (e) buttons push on and off. The unit has no button lights, so only the peak LEDs are driven; "
              "the power key and its pilot lamp are drawn only.";
    return L;
}

}  // namespace sst282plug
