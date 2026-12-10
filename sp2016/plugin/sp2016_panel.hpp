// The SP2016 front panel for the kit's hardware mode (kit::PanelLayout), measured from a straight-on
// reference photo (the SP2016 project's photos/sp2016_front_straight_lit-display, about 5.26 photo px
// per mm, with the lit-display photos for the meter and status legends; local reference only:
// nothing of them is shipped, this is a vector drawing at their positions). 19" 2U, millimetres.
// No maker's name or logo is drawn.
//
// The unit's processor is not emulated: the program ROMs' DSP code is, and the control keys, the
// ADJUST/SELECT slider and the display are driven by the plugin as the owner's manual describes them
// (sp2016_machine.cpp). The faders are host parameters; the slider is a panel input.
//
// Ids:
//   keys     1 SOFT KEY, 2 DEFINE, 3 EXECUTE, 4 COMMAND, 5 PROGRAM, 6 PARAMETER, 7 MONITOR (the plugin's
//            own: the meters); power drawn only (-1)
//   LEDs     0-9 meter channel 1 (bottom, -48 dB, to LIMIT), 10-19 channel 2, 20 STEREO, 21 MONO,
//            22 16 KHZ, 23 8 KHZ, 24 COMMAND, 25 PROGRAM, 26 PARAMETER, 27 the SOFT KEY triangle,
//            28 the DEFINE triangle, 29 slider -, 30 slider +, 31 OVERFLOW (behind the panel above the
//            meter: the manual's "where you can't see it until it flashes"; its exact place is a guess)
//   alpha    the display: 16 characters, a '.' after one lights its decimal point
//   inputs   1 ADJUST/SELECT (0-1, centre 0.5)
#pragma once
#include "../../shared/core/panel.hpp"
#include <cmath>
#include <string>

namespace sp2016plug {

enum SpKey { KeySoft = 1, KeyDefine = 2, KeyExecute = 3, KeyCommand = 4, KeyProgram = 5, KeyParameter = 6, KeyMonitor = 7 };
enum SpLed {
    LedMeter1 = 0, LedMeter2 = 10, NumMeterLeds = 10, LedStereo = 20, LedMono = 21, Led16k = 22, Led8k = 23,
    LedCommand = 24, LedProgram = 25, LedParameter = 26, LedSoftTri = 27, LedDefineTri = 28, LedMinus = 29, LedPlus = 30,
    LedOverflow = 31, NumSpLeds = 32
};
enum SpInput { InputAdjust = 1 };
constexpr int kDisplayChars = 16;
constexpr int kDisplayRoom = 32;   // the display string: 16 characters, each with its '.' (alpha style 1)
// the meter's segments, bottom to top, in dB under the converters' full scale (the top one is LIMIT)
constexpr float kMeterDb[NumMeterLeds] = {-48, -36, -24, -18, -12, -9, -6, -3, -1, 0};
constexpr double kMonitorSeconds = 10.0;   // MONITOR shows the outputs this long (manual 2/7)

inline kit::PanelLayout sp2016_layout() {
    using E = kit::PanelElement;
    kit::PanelLayout L;
    L.width = 483.0f;
    L.height = 88.9f;
    L.face = 0xff0e0e0e;
    L.ink = 0xffe6e6e0;
    L.legend_face = kit::Grotesque, L.legend_weight = 700;   // Helvetica: the section heads bold, SIGNAL PROCESSOR regular
    L.leds = NumSpLeds;
    L.alpha = kDisplayRoom;
    L.inputs = {{InputAdjust, "Adjust/select", 0.0f, 1.0f, 0.5f}};
    L.notes = "The control keys, slider and display follow the owner's manual; the unit's own control processor is not "
              "emulated. The status legends are drawn as lamps beside their names. MONITOR shows the outputs on the "
              "meters for 10 seconds (a second press goes back sooner). OVERFLOW, hidden above the meter until it "
              "lights, comes on when an input after its fader passes full scale, where the processor clips. Power is "
              "drawn only.";
    auto add = [&](E e) { L.elements.push_back(std::move(e)); };
    auto text = [&](float x, float y, const char* s, float size = 2.3f, int just = E::Centre, int font = 0) {
        E e;
        e.kind = E::Text, e.x = x, e.y = y, e.text = s, e.size = size, e.style = just, e.font = font;
        add(e);
    };
    auto frame = [&](float x0, float y0, float x1, float y1, const char* caption) {
        E e;
        e.kind = E::Frame, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.text = caption, e.size = 2.4f;
        add(e);
    };
    auto rule = [&](float x0, float x1, float y) {   // a printed line (a caption's dashes)
        E e;
        e.kind = E::Path, e.x = x0, e.y = y - 0.17f, e.w = x1 - x0, e.h = 0.34f;
        e.text = "M" + std::to_string(x0) + " " + std::to_string(y - 0.17f) + "H" + std::to_string(x1) + "V" +
                 std::to_string(y + 0.17f) + "H" + std::to_string(x0) + "Z";
        add(e);
    };
    auto hole = [&](float cx, float cy, int style) {
        E e;
        e.kind = E::Hole;
        const float w = style == 0 ? 9.0f : 4.4f, h = style == 0 ? 6.4f : w;
        e.x = cx - w / 2, e.y = cy - h / 2, e.w = w, e.h = h, e.style = style;
        add(e);
    };
    auto led = [&](float cx, float cy, int id, uint32_t colour = 0xffff2a1a, float d = 1.6f) {
        E e;
        e.kind = E::Led, e.x = cx - d / 2, e.y = cy - d / 2, e.w = d, e.h = d, e.id = id, e.colour = colour;
        add(e);
    };
    auto key = [&](float x0, float y0, float x1, float y1, int id, uint32_t colour, const char* hotkey) {
        E e;
        e.kind = E::Key, e.x = x0, e.y = y0, e.w = x1 - x0, e.h = y1 - y0, e.id = id, e.colour = colour;
        e.style = colour == 0xffe4e0d4 ? E::LightSquare : E::ColourSquare, e.hotkey = hotkey;
        add(e);
    };
    // a fader: its slot centre, the cap's travel (top and bottom of the cap), its width; and the
    // printed scale, ticks each side
    auto fader = [&](float cx, float y0, float y1, float w, const char* param, int ticks) {
        std::string d;
        for (int i = 0; i < ticks; i++) {
            const float y = y0 + 2.0f + (y1 - y0 - 4.0f) * float(i) / float(ticks - 1);
            for (float side : {-1.0f, 1.0f}) {
                const float xa = side < 0 ? cx - w * 0.85f : cx + w * 0.25f, xb = side < 0 ? cx - w * 0.25f : cx + w * 0.85f;
                d += "M" + std::to_string(xa) + " " + std::to_string(y - 0.17f) + "H" + std::to_string(xb) + "V" +
                     std::to_string(y + 0.17f) + "H" + std::to_string(xa) + "Z";
            }
        }
        E t;
        t.kind = E::Path, t.x = cx - w, t.y = y0, t.w = 2 * w, t.h = y1 - y0, t.text = d;
        add(t);
        E f;
        f.kind = E::Fader, f.x = cx - w / 2, f.y = y0, f.w = w, f.h = y1 - y0, f.param = param;
        add(f);
    };

    hole(5.7f, 4.4f, 0), hole(5.7f, 84.5f, 0), hole(477.3f, 4.4f, 0), hole(477.3f, 84.5f, 0);
    hole(25.7f, 17.3f, 1), hole(25.7f, 69.6f, 1), hole(457.4f, 18.1f, 1), hole(457.8f, 70.6f, 1);

    // INPUT LEVEL: two faders and the meter between them
    frame(37.6f, 11.5f, 121.3f, 82.1f, "INPUT LEVEL");
    fader(47.1f, 17.5f, 77.5f, 11.0f, "input1", 10);
    fader(111.4f, 17.5f, 77.5f, 11.0f, "input2", 10);
    text(54.6f, 20.2f, "MAX", 1.7f), text(103.2f, 20.4f, "MAX", 1.7f);
    text(54.6f, 74.6f, "OFF", 1.7f), text(103.2f, 74.6f, "OFF", 1.7f);
    text(47.1f, 82.1f, "1", 2.0f), text(111.4f, 82.1f, "2", 2.0f);
    {
        E w;
        w.kind = E::Window, w.x = 66.9f, w.y = 34.0f, w.w = 25.9f, w.h = 26.0f, w.colour = 0xff200606;
        add(w);
        const char* marks[] = {"48", "24", "12", "6", "0", "LIMIT"};
        const float my[] = {59.2f, 54.0f, 49.0f, 43.8f, 38.8f, 35.4f};
        for (int i = 0; i < 6; i++) text(79.85f, my[i], marks[i], i == 5 ? 1.5f : 1.7f);
        for (int i = 0; i < NumMeterLeds; i++) {
            const float y = 59.0f - 23.0f * float(i) / float(NumMeterLeds - 1);
            led(70.0f, y, LedMeter1 + i, 0xffff2a1a, 1.7f);
            led(89.7f, y, LedMeter2 + i, 0xffff2a1a, 1.7f);
        }
    }
    {   // OVERFLOW: a lamp behind the panel, centred over the meter
        E e;
        e.kind = E::Led, e.style = E::LedHidden, e.id = LedOverflow, e.colour = 0xffff2a1a;
        e.x = 79.85f - 1.0f, e.y = 31.4f - 1.0f, e.w = e.h = 2.0f;
        add(e);
    }
    text(79.8f, 74.2f, "MONITOR", 2.3f);
    led(90.3f, 72.8f, -1, 0xffff2a1a, 1.9f);   // the button's red cap (the manual gives it no lamp)
    {
        E e;
        e.kind = E::Key, e.style = E::Printed, e.id = KeyMonitor, e.hotkey = "m";
        e.x = 90.3f - 1.6f, e.y = 72.8f - 1.6f, e.w = e.h = 3.2f;
        add(e);
    }

    // OUTPUT: level and mix, channels 1 and 2
    frame(126.0f, 12.3f, 192.9f, 82.5f, "OUTPUT");
    text(143.9f, 17.4f, "LEVEL", 2.2f), text(174.5f, 17.4f, "MIX", 2.2f);
    rule(130.0f, 138.0f, 17.4f), rule(150.0f, 158.0f, 17.4f), rule(162.5f, 169.5f, 17.4f), rule(179.5f, 188.5f, 17.4f);
    text(143.9f, 21.2f, "MAX", 1.6f), text(174.5f, 21.2f, "EFFECT", 1.6f);
    text(143.9f, 75.0f, "OFF", 1.6f), text(174.5f, 75.0f, "DRY", 1.6f);
    fader(135.4f, 22.5f, 77.5f, 10.0f, "output1", 10);
    fader(151.9f, 22.5f, 77.5f, 10.0f, "output2", 10);
    fader(167.1f, 22.5f, 77.5f, 10.0f, "mix1", 10);
    fader(182.3f, 22.5f, 77.5f, 10.0f, "mix2", 10);
    text(135.4f, 82.5f, "1", 1.9f), text(151.9f, 82.5f, "2", 1.9f), text(167.1f, 82.5f, "1", 1.9f), text(182.3f, 82.5f, "2", 1.9f);

    // STATUS: lit legends, drawn as lamps beside their names
    frame(197.5f, 12.9f, 241.8f, 82.5f, "STATUS");
    text(219.6f, 17.6f, "INPUT MODE", 2.2f);
    led(208.5f, 24.0f, LedMono, 0xffffb020, 1.3f), text(210.5f, 24.0f, "MONO", 1.4f, E::Left);
    led(208.5f, 28.5f, LedStereo, 0xffffb020, 1.3f), text(210.5f, 28.5f, "STEREO", 1.4f, E::Left);
    text(219.6f, 39.8f, "BANDWIDTH", 2.2f);
    led(208.5f, 46.9f, Led8k, 0xffffb020, 1.3f), text(210.5f, 46.9f, "8 KHZ", 1.4f, E::Left);
    led(222.5f, 46.9f, Led16k, 0xffffb020, 1.3f), text(224.5f, 46.9f, "16 KHZ", 1.4f, E::Left);

    // PROCESSOR CONTROL
    frame(246.6f, 13.3f, 427.4f, 82.5f, "PROCESSOR CONTROL");
    text(261.6f, 17.9f, "SOFT KEY", 2.2f), text(411.8f, 17.9f, "DEFINE", 2.2f);
    key(252.9f, 22.7f, 270.3f, 40.2f, KeySoft, 0xffe4e0d4, "s");
    key(403.0f, 23.1f, 420.5f, 40.2f, KeyDefine, 0xffe4e0d4, "d");
    {
        E w;
        w.kind = E::Window, w.x = 282.0f, w.y = 27.6f, w.w = 108.0f, w.h = 10.6f;
        add(w);
        E a;
        a.kind = E::Alpha, a.x = 285.2f, a.y = 29.6f, a.w = 101.6f, a.h = 6.4f, a.id = 0, a.count = kDisplayChars, a.style = 1;
        add(a);
    }
    led(278.6f, 32.9f, LedSoftTri, 0xffff2a1a, 1.8f);
    led(395.2f, 32.9f, LedDefineTri, 0xffff2a1a, 1.8f);
    text(315.0f, 43.4f, "CONTROL MODE", 2.1f);
    rule(286.0f, 300.5f, 43.4f), rule(329.5f, 345.0f, 43.4f);
    text(261.8f, 49.0f, "EXECUTE", 2.2f);
    text(292.0f, 49.0f, "COMMAND", 2.2f), text(314.8f, 49.0f, "PROGRAM", 2.2f), text(337.6f, 49.0f, "PARAMETER", 2.2f);
    key(252.9f, 61.0f, 270.3f, 78.7f, KeyExecute, 0xffd8352a, "\r");
    key(283.3f, 61.5f, 300.8f, 78.7f, KeyCommand, 0xffe4e0d4, "c");
    key(306.1f, 61.5f, 323.6f, 78.7f, KeyProgram, 0xffe4e0d4, "p");
    key(328.9f, 61.5f, 346.4f, 78.7f, KeyParameter, 0xffe4e0d4, "a");
    led(292.0f, 57.4f, LedCommand), led(314.8f, 57.4f, LedProgram), led(337.6f, 57.4f, LedParameter);
    text(390.3f, 49.2f, "ADJUST/SELECT", 2.2f);
    rule(360.0f, 377.0f, 49.2f), rule(403.5f, 420.5f, 49.2f);
    led(364.6f, 57.4f, LedMinus), led(415.6f, 57.4f, LedPlus);
    text(364.6f, 54.2f, "\xe2\x88\x92", 2.4f), text(415.6f, 54.2f, "+", 2.4f);
    {
        // the slider's printed scale: ticks growing towards each end
        std::string d;
        for (int i = 0; i <= 10; i++) {
            if (i == 5) continue;
            const float x = 362.0f + 56.0f * float(i) / 10.0f, len = 1.5f + 3.0f * std::abs(float(i) - 5.0f) / 5.0f;
            const bool right = i > 5;
            const float y0 = right ? 68.2f - len : 73.0f, y1 = right ? 68.2f : 73.0f + len;
            d += "M" + std::to_string(x - 0.17f) + " " + std::to_string(y0) + "H" + std::to_string(x + 0.17f) + "V" +
                 std::to_string(y1) + "H" + std::to_string(x - 0.17f) + "Z";
        }
        E t;
        t.kind = E::Path, t.x = 361.0f, t.y = 63.0f, t.w = 58.0f, t.h = 15.0f, t.text = d;
        add(t);
        E f;
        f.kind = E::Fader, f.x = 357.0f, f.y = 64.6f, f.w = 66.0f, f.h = 12.0f, f.id = InputAdjust;
        add(f);
    }

    // the badge (no maker's name) and power
    text(436.0f, 39.0f, "SIGNAL", 4.0f, E::Left, kit::lettering(kit::Grotesque, 400));
    text(436.0f, 45.0f, "PROCESSOR", 4.0f, E::Left, kit::lettering(kit::Grotesque, 400));
    text(436.0f, 51.6f, "MODEL SP 2016", 2.7f, E::Left, kit::lettering(kit::Grotesque, 400));
    text(436.0f, 57.0f, "POWER", 2.2f, E::Left);
    {
        E p;
        p.kind = E::Key, p.x = 439.0f, p.y = 61.5f, p.w = 9.0f, p.h = 13.5f, p.id = -1, p.style = E::DarkSquare;
        add(p);
    }
    return L;
}

}  // namespace sp2016plug
