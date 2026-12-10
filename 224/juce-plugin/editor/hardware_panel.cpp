#include "hardware_panel.hpp"
#include "LexplugData.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>

namespace lexui {

namespace {

using juce::Colour;
using juce::Graphics;
using juce::Path;
using juce::Rectangle;

double nowSeconds() {
    return juce::Time::getMillisecondCounterHiRes() / 1000.0;
}

// ---------------------------------------------------------------------------
// Geometry, in millimetres from each remote's top-left corner. Measured from
// straight-on photographs of 224 and 224X control heads and of a LARC, scaled
// to an assumed width (150 mm for the heads' printed face, 170 mm for the
// LARC); good to about a millimetre.
// ---------------------------------------------------------------------------
namespace head {
constexpr float kCheek = 5.0f;                  // the black side cheeks
constexpr float kOver = 1.5f;                   // ... standing proud of the face top and bottom
constexpr float kFaceW = 150.0f, kFaceH = 247.0f;
constexpr float kW = kFaceW + 2 * kCheek, kH = kFaceH + 2 * kOver;
// From here on, from the face's top-left corner.
// the display window
constexpr float kWinX = 16.7f, kWinY = 23.4f, kWinW = 117.0f, kWinH = 21.4f;
constexpr float kFilterX = 80.0f, kFilterW224 = 52.6f, kFilterW224X = 35.4f;   // the red filter (224: digits and units)
// headroom LEDs: columns 24, 18, 12, 6, 0 dB; rows L and R; the figures between
constexpr float kHrX0 = 29.0f, kHrDx = 8.5f, kHrL = 30.4f, kHrScale = 34.3f, kHrR = 38.3f;
constexpr float kOvflX = 73.4f, kOvflY = 41.8f;
// the three digits and the unit legends (an LED left of each)
constexpr float kDigitX0 = 83.0f, kDigitDx = 11.5f, kDigitW = 5.6f, kDigitY = 30.0f, kDigitH = 10.0f;   // the lit part
constexpr float kUnitX = 117.2f, kUnitY0 = 27.3f, kUnitDy = 4.5f;
// PROGRAM row and the function/register row: eight keys in a black bezel
constexpr float kRowX = 16.7f, kRowW = 117.0f;
constexpr float kRow1Y = 63.6f, kRow2Y = 92.8f, kRowH = 21.4f;
// the slide pots
constexpr float kPotX[6] = {24.8f, 45.0f, 65.1f, 85.3f, 105.4f, 125.4f};
constexpr float kSlotTop = 132.3f, kSlotBottom = 196.8f;
constexpr float kCapW = 16.5f, kCapH = 9.2f;
constexpr float kTickY[4] = {138.3f, 151.6f, 164.7f, 178.0f};
// the select keys
constexpr float kSelY = 207.7f, kSelH = 22.3f, kSelX = 13.2f, kSelW = 123.5f;
}  // namespace head

namespace larc {
// Measured from a straight-on photograph (170 mm across).
constexpr float kW = 170.0f, kH = 265.0f;
constexpr float kSeam = 63.6f;                       // where the display housing meets the face
constexpr float kWinX = 9.5f, kWinY = 7.0f, kWinW = 151.0f, kWinH = 53.5f, kWinR = 4.6f;
// the two 12-character lines: upright, near-square characters
constexpr float kLineX = 18.0f, kLine1C = 23.0f, kLine2C = 45.8f;   // first cell's left, line centres
constexpr float kCharW = 4.0f, kCharH = 5.0f, kCharPitch = 5.2f;
// the bar meters: 16 LEDs a row (two per 6 dB), the left row level with line 1
// and the right with line 2; the printed scale between them
constexpr float kBarX0 = 98.6f, kBarDx = 3.1f;      // LED k at kBarX0 + k * kBarDx (the last two: kOvldX -/+ 1.5)
constexpr float kOvldX = 143.2f;
constexpr float kBarLC = 24.3f, kBarRC = 44.9f, kBarW = 1.05f, kBarH = 3.4f;
constexpr float kScaleC = 34.3f;
constexpr float kInsetX = 5.0f, kInsetY = 66.5f, kInsetW = 158.0f, kInsetH = 193.0f;
constexpr float kPadX0 = 66.8f, kPadDx = 18.0f;     // the keypad: 1-5 over 6-0
constexpr float kPadW = 17.0f, kPadY1 = 76.2f, kPadY2 = 89.9f, kPadH = 12.8f;
constexpr float kModeX[2] = {12.0f, 29.6f}, kModeW = 17.4f;   // PROG REG, a touching pair
constexpr float kFnX0 = 10.8f, kFnDx = 18.35f, kFnW = 17.3f, kFnY = 110.8f, kFnH = 13.3f;
constexpr float kStripX = 9.6f, kStripY = 131.7f, kStripW = 147.9f, kStripH = 19.5f;
constexpr float kLabelW = 4.2f, kLabelH = 5.6f, kLabelPitch = 4.9f;
constexpr float kFaderX[6] = {25.7f, 48.97f, 72.24f, 95.51f, 118.78f, 142.05f};
constexpr float kSlotTop = 162.0f, kSlotBottom = 222.5f;
constexpr float kCapW = 19.0f, kCapH = 10.6f;
constexpr float kTick0 = 167.2f, kTickDy = 6.47f;   // nine printed lines beside each fader
constexpr float kSelY = 235.0f, kSelW = 18.6f, kSelH = 15.6f;
}  // namespace larc

// ---------------------------------------------------------------------------
// Colours
// ---------------------------------------------------------------------------
const Colour kCream{0xffece5cf}, kCreamDark{0xffe1d9bf}, kInk{0xff23211d};
const Colour kBlue{0xff2c6dbd}, kBlueDark{0xff2461ab}, kWhiteInk{0xfff2f3f5};
const Colour kLarcBody{0xffece8de}, kLarcFace{0xffe7e2d6}, kLarcLine{0xffc7bfae};
const Colour kLedRed{0xffff2a1c}, kSegRed{0xffff2f38}, kLarcRed{0xffff3255};

// ---------------------------------------------------------------------------
// Fonts. The legends are Helvetica on all three remotes; the 224's "Digital
// Reverb" is a Times-style italic. `cap` is the cap height in pixels. The
// faces are the plugin's own (shared/fonts/README.md), so every platform draws
// the same letters: Nimbus Sans (Regular, Bold, Italic) for Helvetica, Nimbus
// Roman Bold Italic for Times. The em is a point height, cap / the face's cap
// height, and ligatures are off (the panels were lettered without them).
// ---------------------------------------------------------------------------
// The loaded faces are freed when JUCE shuts down (DeletedAtShutdown), not at
// static destruction, after JUCE's own statics have gone (a typeface's
// destructor takes a lock of JUCE's).
struct LoadedFaces : juce::DeletedAtShutdown {
    std::map<const char *, juce::Typeface::Ptr> faces;
    ~LoadedFaces() override { instance() = nullptr; }
    static LoadedFaces *&instance() {
        static LoadedFaces *p = nullptr;
        return p;
    }
};
juce::Font bundled(const char *data, int size, float capRatio, float cap) {
    auto *&loaded = LoadedFaces::instance();   // message thread only
    if (loaded == nullptr) loaded = new LoadedFaces();
    auto &tf = loaded->faces[data];
    if (tf == nullptr) tf = juce::Typeface::createSystemTypefaceFor(data, size_t(size));
    return juce::Font(juce::FontOptions(tf).withPointHeight(cap / capRatio).withFeatureDisabled(juce::FontFeatureTag("liga")));
}
// style: "Bold", "Italic", or the regular weight ("Roman"; Helvetica's Medium
// has no cut here and is drawn regular)
juce::Font sans(float cap, const char *style = "Roman") {
    using namespace LexplugData;
    if (std::strcmp(style, "Bold") == 0) return bundled(NimbusSansBold_ttf, NimbusSansBold_ttfSize, 0.729f, cap);
    if (std::strcmp(style, "Italic") == 0) return bundled(NimbusSansItalic_ttf, NimbusSansItalic_ttfSize, 0.729f, cap);
    return bundled(NimbusSansRegular_ttf, NimbusSansRegular_ttfSize, 0.729f, cap);
}
juce::Font serifItalic(float cap) {
    return bundled(LexplugData::NimbusRomanBoldItalic_ttf, LexplugData::NimbusRomanBoldItalic_ttfSize, 0.669f, cap);
}

void text(Graphics &g, const juce::String &s, Rectangle<float> r, const juce::Font &f, juce::Justification j = juce::Justification::centred) {
    g.setFont(f);
    g.drawText(s, r, j, false);
}

// ---------------------------------------------------------------------------
// Segment displays
// ---------------------------------------------------------------------------
// 7-segment digit in a 12 x 20 cell (hardware.js SEG7), a .. g then DP.
const float kSeg7[7][12] = {
    {2.6f, 1, 9.4f, 1, 8.2f, 2.4f, 3.8f, 2.4f, 0, 0, 0, 0},                // a
    {10, 1.6f, 10, 9.2f, 8.8f, 8.4f, 8.8f, 2.8f, 0, 0, 0, 0},              // b
    {10, 10.8f, 10, 18.4f, 8.8f, 17.2f, 8.8f, 11.6f, 0, 0, 0, 0},          // c
    {2.6f, 19, 9.4f, 19, 8.2f, 17.6f, 3.8f, 17.6f, 0, 0, 0, 0},            // d
    {2, 10.8f, 3.2f, 11.6f, 3.2f, 17.2f, 2, 18.4f, 0, 0, 0, 0},            // e
    {2, 1.6f, 3.2f, 2.8f, 3.2f, 8.4f, 2, 9.2f, 0, 0, 0, 0},                // f
    {2.6f, 10, 3.8f, 9.2f, 8.2f, 9.2f, 9.4f, 10, 8.2f, 10.8f, 3.8f, 10.8f}, // g (six points)
};

// One digit: the 12 x 20 font stretched to `cell`; `segs` bit 0 = a .. 6 = g, 7 = DP.
void paintSeg7(Graphics &g, Rectangle<float> cell, uint8_t segs, Colour on) {
    const float ux = cell.getWidth() / 12.0f, uy = cell.getHeight() / 20.0f;
    const auto place = juce::AffineTransform::scale(ux, uy)
                           .followedBy(juce::AffineTransform::shear(-0.09f, 0.0f))
                           .translated(cell.getX() + 0.09f * cell.getHeight(), cell.getY());
    for (int s = 0; s <= 7; s++) {
        Path p;
        if (s < 7) {
            const int n = s == 6 ? 6 : 4;
            p.startNewSubPath(kSeg7[s][0], kSeg7[s][1]);
            for (int i = 1; i < n; i++) {
                p.lineTo(kSeg7[s][2 * i], kSeg7[s][2 * i + 1]);
            }
            p.closeSubPath();
        } else {
            p.addEllipse(10.7f, 17.9f, 1.6f * uy / ux, 1.6f);
        }
        p.applyTransform(place);
        const bool lit = (segs >> s) & 1;
        if (lit) {
            g.setColour(on.withAlpha(0.2f));
            g.strokePath(p, juce::PathStrokeType(1.6f * uy, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour(on);
            g.fillPath(p);
            g.setColour(Colour(0xffffb0a0).withAlpha(0.35f));   // the hot core
            g.fillPath(p);
            g.setColour(on.withAlpha(0.6f));
            g.strokePath(p, juce::PathStrokeType(0.35f * uy));
        } else {
            g.setColour(on.withAlpha(0.06f));
            g.fillPath(p);
        }
    }
}

// 16-segment character in a 10 x 16 cell (hardware.js SEG16): a1 a2 b c d1 d2
// e f g1 g2 h i j k l m, as strokes from (x1, y1) to (x2, y2).
const float kSeg16[16][4] = {
    {1.7f, 1, 4.6f, 1}, {5.4f, 1, 8.3f, 1}, {9, 1.7f, 9, 7.4f}, {9, 8.6f, 9, 14.3f},
    {1.7f, 15, 4.6f, 15}, {5.4f, 15, 8.3f, 15}, {1, 8.6f, 1, 14.3f}, {1, 1.7f, 1, 7.4f},
    {1.7f, 8, 4.6f, 8}, {5.4f, 8, 8.3f, 8}, {1.8f, 1.9f, 4.4f, 7.1f}, {5, 1.7f, 5, 7.4f},
    {8.2f, 1.9f, 5.6f, 7.1f}, {4.4f, 8.9f, 1.8f, 14.1f}, {5, 8.6f, 5, 14.3f}, {5.6f, 8.9f, 8.2f, 14.1f},
};
enum Seg16 : uint16_t {
    A1 = 1 << 0, A2 = 1 << 1, B = 1 << 2, C = 1 << 3, D1 = 1 << 4, D2 = 1 << 5, E = 1 << 6, F = 1 << 7,
    G1 = 1 << 8, G2 = 1 << 9, H = 1 << 10, I = 1 << 11, J = 1 << 12, K = 1 << 13, L = 1 << 14, M = 1 << 15,
};
// ASCII 0x20-0x5F (hardware.js SEG16_FONT); lower case shows as upper case.
uint16_t seg16(char c) {
    if (c >= 'a' && c <= 'z') {
        c = char(c - 'a' + 'A');
    }
    switch (c) {
        case '!': return I | L;
        case '"': return F | I;
        case '#': return B | C | D1 | D2 | G1 | G2 | I | L;
        case '$': return A1 | A2 | F | G1 | G2 | C | D1 | D2 | I | L;
        case '%': return A1 | F | I | G1 | J | K | G2 | C | D2 | L;
        case '&': return A1 | H | I | J | G1 | E | D1 | D2 | M;
        case '\'': return J;
        case '(': return J | M;
        case ')': return H | K;
        case '*': return G1 | G2 | H | I | J | K | L | M;
        case '+': return G1 | G2 | I | L;
        case ',': return K;
        case '-': return G1 | G2;
        case '.': return D1;
        case '/': return J | K;
        case '0': return A1 | A2 | B | C | D1 | D2 | E | F | J | K;
        case '1': return B | C | J;
        case '2': return A1 | A2 | B | G1 | G2 | E | D1 | D2;
        case '3': return A1 | A2 | B | G2 | C | D1 | D2;
        case '4': return F | G1 | G2 | B | C;
        case '5': return A1 | A2 | F | G1 | G2 | C | D1 | D2;
        case '6': return A1 | A2 | F | G1 | G2 | E | C | D1 | D2;
        case '7': return A1 | A2 | B | C;
        case '8': return A1 | A2 | B | C | D1 | D2 | E | F | G1 | G2;
        case '9': return A1 | A2 | B | C | D1 | D2 | F | G1 | G2;
        case ':': return I | L;
        case ';': return I | K;
        case '<': return J | M;
        case '=': return G1 | G2 | D1 | D2;
        case '>': return H | K;
        case '?': return A1 | A2 | B | G2 | L;
        case '@': return A1 | A2 | B | C | D1 | D2 | E | I | G2;
        case 'A': return A1 | A2 | B | C | E | F | G1 | G2;
        case 'B': return A1 | A2 | B | C | D1 | D2 | G2 | I | L;
        case 'C': return A1 | A2 | F | E | D1 | D2;
        case 'D': return A1 | A2 | B | C | D1 | D2 | I | L;
        case 'E': return A1 | A2 | F | E | D1 | D2 | G1;
        case 'F': return A1 | A2 | F | E | G1;
        case 'G': return A1 | A2 | F | E | D1 | D2 | C | G2;
        case 'H': return F | E | B | C | G1 | G2;
        case 'I': return A1 | A2 | D1 | D2 | I | L;
        case 'J': return B | C | D1 | D2 | E;
        case 'K': return F | E | G1 | J | M;
        case 'L': return F | E | D1 | D2;
        case 'M': return F | E | B | C | H | J;
        case 'N': return F | E | B | C | H | M;
        case 'O': return A1 | A2 | B | C | D1 | D2 | E | F;
        case 'P': return A1 | A2 | B | F | E | G1 | G2;
        case 'Q': return A1 | A2 | B | C | D1 | D2 | E | F | M;
        case 'R': return A1 | A2 | B | F | E | G1 | G2 | M;
        case 'S': return A1 | A2 | F | G1 | G2 | C | D1 | D2;
        case 'T': return A1 | A2 | I | L;
        case 'U': return B | C | D1 | D2 | E | F;
        case 'V': return F | E | K | J;
        case 'W': return F | E | B | C | K | M;
        case 'X': return H | J | K | M;
        case 'Y': return H | J | L;
        case 'Z': return A1 | A2 | J | K | D1 | D2;
        case '[': return A2 | I | L | D2;
        case '\\': return H | M;
        case ']': return A1 | I | L | D1;
        case '^': return K | M;
        case '_': return D1 | D2;
        default: return 0;
    }
}

// One character in `cell` (the 10 x 16 font stretched to it), leaning by
// `slant` (run over rise). Unlit segments show at `ghost`.
void paintSeg16(Graphics &g, Rectangle<float> cell, char c, Colour on, float slant = 0.0f, float ghost = 0.0f) {
    const uint16_t lit = seg16(c);
    const float ux = cell.getWidth() / 10.0f, uy = cell.getHeight() / 16.0f;
    auto pt = [&](float x, float y) {
        return juce::Point<float>(cell.getX() + x * ux + slant * (16.0f - y) * uy, cell.getY() + y * uy);
    };
    Path dark, bright;
    for (int s = 0; s < 16; s++) {
        Path &p = (lit >> s) & 1 ? bright : dark;
        p.startNewSubPath(pt(kSeg16[s][0], kSeg16[s][1]));
        p.lineTo(pt(kSeg16[s][2], kSeg16[s][3]));
    }
    const float w = 0.155f * cell.getWidth();
    const juce::PathStrokeType core(w, juce::PathStrokeType::mitered, juce::PathStrokeType::butt);
    if (ghost > 0.0f) {
        g.setColour(on.withAlpha(ghost));
        g.strokePath(dark, core);
    }
    if (!bright.isEmpty()) {
        g.setColour(on.withAlpha(0.16f));
        g.strokePath(bright, juce::PathStrokeType(2.6f * w, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
        g.setColour(on.withAlpha(0.3f));
        g.strokePath(bright, juce::PathStrokeType(1.6f * w, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
        g.setColour(on);
        g.strokePath(bright, core);
        g.setColour(Colour(0xffffc8d0).withAlpha(0.45f));
        g.strokePath(bright, juce::PathStrokeType(0.4f * w, juce::PathStrokeType::mitered, juce::PathStrokeType::butt));
    }
}

// An LED lens. `d` is the diameter in pixels.
void paintLed(Graphics &g, juce::Point<float> c, float d, bool on) {
    auto r = Rectangle<float>(d, d).withCentre(c);
    g.setColour(Colour(0xff070303));
    g.fillEllipse(r.expanded(d * 0.18f));
    if (on) {
        g.setColour(kLedRed.withAlpha(0.28f));
        g.fillEllipse(r.expanded(d * 0.9f));
        g.setColour(kLedRed.withAlpha(0.35f));
        g.fillEllipse(r.expanded(d * 0.35f));
        juce::ColourGradient lens(Colour(0xffffd2c4), c.x - d * 0.15f, c.y - d * 0.2f, Colour(0xffe01408), c.x + d * 0.5f, c.y + d * 0.5f, true);
        g.setGradientFill(lens);
        g.fillEllipse(r);
    } else {
        juce::ColourGradient lens(Colour(0xff7a1d16), c.x - d * 0.2f, c.y - d * 0.25f, Colour(0xff2a0805), c.x + d * 0.5f, c.y + d * 0.5f, true);
        g.setGradientFill(lens);
        g.fillEllipse(r);
        g.setColour(juce::Colours::white.withAlpha(0.28f));
        g.fillEllipse(Rectangle<float>(d * 0.3f, d * 0.22f).withCentre({c.x - d * 0.14f, c.y - d * 0.2f}));
    }
}

// A rectangular LED behind a filter (the headroom bars, the LARC's meters).
// Unlit, it shows at `offAlpha`.
void paintBarLed(Graphics &g, Rectangle<float> r, bool on, Colour colour, float offAlpha = 0.13f) {
    const float m = std::min(r.getWidth(), r.getHeight());
    if (on) {
        g.setColour(colour.withAlpha(0.22f));
        g.fillRoundedRectangle(r.expanded(m * 0.9f), m);
        g.setColour(colour);
        g.fillRoundedRectangle(r, m * 0.25f);
        g.setColour(Colour(0xffffc0b4).withAlpha(0.6f));
        g.fillRoundedRectangle(r.reduced(r.getWidth() * 0.22f, r.getHeight() * 0.22f), m * 0.2f);
    } else {
        g.setColour(colour.withAlpha(offAlpha));
        g.fillRoundedRectangle(r, m * 0.25f);
    }
}

// A fine grain over a printed face, so a large flat area does not read as a
// screen fill (fixed seed: the same face every time).
void grain(Graphics &g, Rectangle<float> r, float alpha) {
    juce::Random rnd(224);
    const int n = int(r.getWidth() * r.getHeight() / 9.0f);
    for (int i = 0; i < n; i++) {
        const float x = r.getX() + rnd.nextFloat() * r.getWidth();
        const float y = r.getY() + rnd.nextFloat() * r.getHeight();
        g.setColour((rnd.nextBool() ? juce::Colours::black : juce::Colours::white).withAlpha(alpha * rnd.nextFloat()));
        g.fillRect(x, y, 1.0f, 1.0f);
    }
}

}  // namespace

// ===========================================================================
// Keys
// ===========================================================================
class HardwarePanel::Key : public juce::Component, public juce::SettableTooltipClient {
public:
    enum Style {
        HeadKey,      // the control heads: one black cap, its LED in the top lip, a dish below
        LarcCream,    // the LARC's sculpted cream keys (keypad, functions, select)
        LarcSlate,    // PROG and REG
    };

    Key(HardwarePanel &panel, int id, Style style, juce::String legend, Rectangle<float> boundsMm, int ledByte = -1,
        int ledBit = 0, float legendCapMm = 0)
        : panel_(panel), id_(id), style_(style), legend_(std::move(legend)), boundsMm_(boundsMm), ledByte_(ledByte),
          ledBit_(ledBit), legendCap_(legendCapMm) {
        setRepaintsOnMouseActivity(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    Rectangle<float> boundsMm() const {
        return boundsMm_;
    }

    void mouseDown(const juce::MouseEvent &e) override {
        if (e.mods.isShiftDown() || e.mods.isPopupMenu() || latched_) {   // latch for chords; any click unlatches
            latched_ = !latched_;
            send(latched_);
            return;
        }
        mouse_ = true;
        send(true);
    }
    void mouseUp(const juce::MouseEvent &) override {
        if (mouse_) {
            mouse_ = false;
            send(false);
        }
    }
    void release() {
        mouse_ = latched_ = false;
        send(false);
    }

    // Repaint if the LED changed. Returns nothing; called on the panel's timer.
    void update() {
        const bool led = ledByte_ >= 0 && panel_.lit(ledByte_, ledBit_);
        if (led != led_) {
            led_ = led;
            repaint();
        }
    }

    void paint(Graphics &g) override {
        switch (style_) {
            case HeadKey: paintHeadKey(g); break;
            case LarcCream:
            case LarcSlate: paintLarcKey(g); break;
        }
    }

private:
    void send(bool down) {
        if (down == down_) {
            return;
        }
        down_ = down;
        panel_.commands().panelKey(id_, down);
        repaint();
    }

    // The control heads' key: a black square housing whose upper part
    // carries the red LED, the black cap below it; pressed, the cap drops.
    void paintHeadKey(Graphics &g) {
        const float s = panel_.pxPerMm();
        auto r = getLocalBounds().toFloat();
        paintHeadKeyDished(g, r, s);
        if (latched_) {
            g.setColour(Colour(0xffffcf4a).withAlpha(0.9f));
            g.drawRoundedRectangle(r.reduced(0.3f * s), 0.6f * s, std::max(1.2f, 0.3f * s));
        }
    }

    // The LED in its round seat in the key's top lip.
    void paintSeatedLed(Graphics &g, juce::Point<float> c, float s) {
        const float d = 2.0f * s;
        g.setColour(Colour(0xff050505));
        g.fillEllipse(Rectangle<float>(d * 1.45f, d * 1.45f).withCentre(c));
        g.setColour(juce::Colours::white.withAlpha(0.07f));
        g.drawEllipse(Rectangle<float>(d * 1.45f, d * 1.45f).withCentre(c.translated(0, 0.12f * s)), std::max(0.6f, 0.08f * s));
        paintLed(g, c, d, led_);
    }

    // As photographed: one black cap, a flat lip carrying the LED, and below
    // it a square dish with chamfered walls; a satin finish, so the lip has a
    // soft sheen and the dish's lower wall catches the light. Pressed, the cap
    // sinks and darkens.
    void paintHeadKeyDished(Graphics &g, Rectangle<float> r, float s) {
        const float press = down_ ? 0.35f * s : 0.0f;
        const float dim = down_ ? 0.78f : 1.0f;
        auto shade = [&](uint32_t argb) { return Colour(argb).withMultipliedBrightness(dim); };
        auto cap = r.translated(0, press);
        // the body
        juce::ColourGradient body(shade(0xff2a2c31), 0, cap.getY(), shade(0xff131417), 0, cap.getBottom(), false);
        g.setGradientFill(body);
        g.fillRoundedRectangle(cap, 0.45f * s);
        g.setColour(juce::Colours::white.withAlpha(0.16f));
        g.drawHorizontalLine(int(cap.getY() + 0.5f), cap.getX() + 0.5f * s, cap.getRight() - 0.5f * s);
        // the lip, its sheen and its LED
        const float lipH = cap.getHeight() * 0.36f;
        juce::ColourGradient sheen(juce::Colours::white.withAlpha(0.07f), 0, cap.getY(), juce::Colours::white.withAlpha(0.0f), 0,
                                   cap.getY() + lipH, false);
        g.setGradientFill(sheen);
        g.fillRect(cap.withHeight(lipH).reduced(0.4f * s, 0));
        if (ledByte_ >= 0) {
            paintSeatedLed(g, {cap.getCentreX(), cap.getY() + lipH * 0.52f}, s);
        }
        // the dish: outer edge O, floor I, four chamfered walls between
        const auto O = cap.withTrimmedTop(lipH).reduced(0.75f * s, 0).withTrimmedBottom(0.75f * s);
        const float cs = 1.35f * s, ct = 0.8f * s, cb = (down_ ? 1.2f : 1.6f) * s;
        const auto I = Rectangle<float>(O.getX() + cs, O.getY() + ct, O.getWidth() - 2 * cs, O.getHeight() - ct - cb);
        auto quad = [&](juce::Point<float> a, juce::Point<float> b, juce::Point<float> c, juce::Point<float> d, Colour col) {
            Path p;
            p.startNewSubPath(a);
            p.lineTo(b);
            p.lineTo(c);
            p.lineTo(d);
            p.closeSubPath();
            g.setColour(col);
            g.fillPath(p);
        };
        quad(O.getTopLeft(), O.getTopRight(), I.getTopRight(), I.getTopLeft(), shade(0xff070708));                    // top wall: in shadow
        quad(O.getTopLeft(), I.getTopLeft(), I.getBottomLeft(), O.getBottomLeft(), shade(0xff1e2024));   // left
        quad(I.getTopRight(), O.getTopRight(), O.getBottomRight(), I.getBottomRight(), shade(0xff17181b)); // right
        {
            Path p;
            p.startNewSubPath(I.getBottomLeft());
            p.lineTo(I.getBottomRight());
            p.lineTo(O.getBottomRight());
            p.lineTo(O.getBottomLeft());
            p.closeSubPath();
            juce::ColourGradient lit(shade(0xff3e4148), 0, I.getBottom(), shade(0xff2a2c31), 0,
                                     O.getBottom(), false);
            g.setGradientFill(lit);
            g.fillPath(p);
            if (!down_) {
                g.setColour(juce::Colours::white.withAlpha(0.12f));
                g.drawLine(I.getX() + 0.6f * s, I.getBottom() + 0.35f * s, I.getRight() - 0.6f * s, I.getBottom() + 0.35f * s, 0.25f * s);
            }
        }
        juce::ColourGradient floor(shade(0xff15161a), 0, I.getY(), shade(0xff1d1f23), 0,
                                   I.getBottom(), false);
        g.setGradientFill(floor);
        g.fillRect(I);
        // the hard edge where the lip drops into the dish
        g.setColour(Colour(0xff000000).withAlpha(0.9f));
        g.fillRect(O.withHeight(std::max(1.0f, 0.22f * s)));
    }

    // The LARC's keys: sculpted caps, a darker skirt round a lighter top face;
    // pressed, the cap sinks and its skirt narrows.
    void paintLarcKey(Graphics &g) {
        const float s = panel_.pxPerMm();
        auto r = getLocalBounds().toFloat();
        const bool slate = style_ == LarcSlate;
        const Colour body = slate ? Colour(0xff35505c) : Colour(0xffe9e0c2);
        const Colour topHi = slate ? Colour(0xff4c6875) : Colour(0xfff7f1dd);
        const Colour topLo = slate ? Colour(0xff3d5864) : Colour(0xffeae1c5);
        // the hole's shadow
        g.setColour(Colour(0x55000000));
        g.fillRoundedRectangle(r.reduced(0.1f * s).translated(0, 0.5f * s), 1.3f * s);
        auto cap = r.reduced(0.35f * s).withTrimmedBottom(0.5f * s);
        if (down_) {
            cap = cap.translated(0, 0.45f * s);
        }
        juce::ColourGradient skirt(body.brighter(0.04f), 0, cap.getY(), body.darker(slate ? 0.35f : 0.2f), 0, cap.getBottom(), false);
        g.setGradientFill(skirt);
        g.fillRoundedRectangle(cap, 1.3f * s);
        g.setColour(body.darker(0.45f).withAlpha(0.7f));
        g.drawRoundedRectangle(cap, 1.3f * s, std::max(0.6f, 0.12f * s));
        auto top = cap.reduced(1.0f * s, 0).withTrimmedTop(0.55f * s).withTrimmedBottom((down_ ? 1.2f : 1.9f) * s);
        juce::ColourGradient face(topHi, 0, top.getY(), topLo, 0, top.getBottom(), false);
        g.setGradientFill(face);
        g.fillRoundedRectangle(top, 1.0f * s);
        g.setColour(juce::Colours::white.withAlpha(slate ? 0.12f : 0.5f));
        g.drawHorizontalLine(int(top.getY() + 1), top.getX() + 1.0f * s, top.getRight() - 1.0f * s);
        if (legend_.isNotEmpty()) {
            g.setColour(slate ? Colour(0xffd6dde0) : Colour(0xff26241f));
            const float cap = legendCap_ > 0 ? legendCap_ : 2.6f;
            const auto f = sans(cap * s, "Bold");   // the LARC's key legends are heavier than the panel's
            text(g, legend_, top.translated(0, -0.1f * s), f);
        }
        if (latched_) {
            g.setColour(Colour(0xffffb020).withAlpha(0.95f));
            g.drawRoundedRectangle(cap.expanded(0.2f * s), 1.4f * s, std::max(1.2f, 0.3f * s));
        }
    }

    HardwarePanel &panel_;
    int id_;
    Style style_;
    juce::String legend_;
    Rectangle<float> boundsMm_;
    int ledByte_, ledBit_;
    float legendCap_;
    bool mouse_ = false, latched_ = false, down_ = false, led_ = false;
};

// ===========================================================================
// Faders (the heads' slide pots, the LARC's faders)
// ===========================================================================
class HardwarePanel::Fader : public juce::Component {
public:
    // `x` the slot's centre, the travel of the cap's centre from `top` to
    // `bottom` (mm); values min (bottom) .. max (top).
    Fader(HardwarePanel &panel, int slot, bool larc, float x, float top, float bottom, float capW, float capH, int min, int max)
        : panel_(panel), slot_(slot), larc_(larc), x_(x), top_(top), bottom_(bottom), capW_(capW), capH_(capH), min_(min), max_(max) {
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        value_ = min;   // at the bottom until the machine says otherwise
    }

    Rectangle<float> boundsMm() const {
        return {x_ - capW_ / 2 - 1.0f, top_ - capH_ / 2 - 1.0f, capW_ + 2.0f, bottom_ - top_ + capH_ + 3.0f};
    }

    // The machine's position, unless the user has the fader now.
    void follow(int position) {
        if (dragging_ || nowSeconds() < userUntil_) {
            return;
        }
        position = std::clamp(position, min_, max_);
        if (position != value_) {
            value_ = position;
            repaint();
        }
    }

    // Soft pickup, as the unit has it: whether the firmware ignores this
    // slider until it reaches or crosses `at` (in the slider's units), where
    // a ghost of the cap shows.
    void setPickup(bool armed, int at) {
        at = std::clamp(at, min_, max_);
        if (armed != armed_ || (armed && at != pickup_)) {
            armed_ = armed;
            pickup_ = at;
            repaint();
        }
    }

    void mouseDown(const juce::MouseEvent &e) override {
        dragging_ = true;
        startValue_ = value_;
        startY_ = e.position.y;
    }
    void mouseDrag(const juce::MouseEvent &e) override {
        const float travel = (bottom_ - top_) * panel_.pxPerMm();
        const float fine = e.mods.isShiftDown() ? 0.25f : 1.0f;
        const int v = std::clamp(int(std::lround(startValue_ - (e.position.y - startY_) / travel * float(max_ - min_) * fine)), min_, max_);
        set(v);
    }
    void mouseUp(const juce::MouseEvent &) override {
        dragging_ = false;
        userUntil_ = nowSeconds() + 0.6;
    }
    void mouseWheelMove(const juce::MouseEvent &, const juce::MouseWheelDetails &w) override {
        const float d = (std::abs(w.deltaY) > std::abs(w.deltaX) ? w.deltaY : -w.deltaX) * (w.isReversed ? -1.0f : 1.0f);
        if (d == 0) {
            return;
        }
        set(std::clamp(value_ + (d > 0 ? 1 : -1) * std::max(1, (max_ - min_) / 64), min_, max_));
        userUntil_ = nowSeconds() + 0.6;
    }

    void paint(Graphics &g) override {
        const float s = panel_.pxPerMm();
        if (armed_) {
            paintPickup(g, s);
        }
        auto cap = capAt(value_, s);
        // the shadow it throws on the face
        g.setColour(Colour(0x40000000));
        g.fillRoundedRectangle(cap.translated(0, 1.1f * s).expanded(0.2f * s), 1.0f * s);
        g.setColour(Colour(0x30000000));
        g.fillRoundedRectangle(cap.translated(0, 2.0f * s).expanded(0.5f * s), 1.4f * s);
        if (larc_) {
            paintLarcCap(g, cap, s);
        } else {
            paintHeadCap(g, cap, s);
        }
    }

private:
    // The cap's rectangle (component pixels) at value `v`.
    Rectangle<float> capAt(int v, float s) const {
        const float t = float(v - min_) / float(max_ - min_);
        const float cy = (bottom_ + (top_ - bottom_) * t - (top_ - capH_ / 2 - 1.0f)) * s;
        return Rectangle<float>(capW_ * s, capH_ * s).withCentre({getWidth() / 2.0f, cy});
    }

    // Where a waiting slider takes over: a faint dashed outline of its cap
    // there, under the real cap.
    void paintPickup(Graphics &g, float s) const {
        const auto ghost = capAt(pickup_, s);
        const float r = (larc_ ? 1.2f : 0.7f) * s;
        const Colour ink = larc_ ? Colour(0xff6f6650) : Colour(0xff050505);
        g.setColour(ink.withAlpha(larc_ ? 0.16f : 0.22f));
        g.fillRoundedRectangle(ghost, r);
        juce::Path outline, dashed;
        outline.addRoundedRectangle(ghost.reduced(0.15f * s), r);
        const float dash[2] = {1.3f * s, 0.8f * s};
        juce::PathStrokeType(std::max(1.0f, 0.24f * s)).createDashedStroke(dashed, outline, dash, 2);
        g.setColour(ink.withAlpha(0.75f));
        g.fillPath(dashed);
    }

    void set(int v) {
        if (v == value_) {
            return;
        }
        value_ = v;
        panel_.commands().panelSlider(slot_, v);
        repaint();
    }

    // The heads' cap: a plain black block, its top face lit from above (the
    // photographed caps carry no line or groove).
    static void paintHeadCap(Graphics &g, Rectangle<float> cap, float s) {
        g.setColour(Colour(0xff050505));
        g.fillRoundedRectangle(cap, 0.7f * s);
        auto top = cap.reduced(0.35f * s).withTrimmedBottom(1.3f * s);
        juce::ColourGradient grad(Colour(0xff444444), 0, top.getY(), Colour(0xff1d1d1d), 0, top.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(top, 0.5f * s);
        g.setColour(juce::Colours::white.withAlpha(0.16f));
        g.drawHorizontalLine(int(top.getY() + 1), top.getX() + 0.6f * s, top.getRight() - 0.6f * s);
    }

    // The LARC's cap: a plain cream block, like its keys.
    static void paintLarcCap(Graphics &g, Rectangle<float> cap, float s) {
        juce::ColourGradient body(Colour(0xffe6dcbc), 0, cap.getY(), Colour(0xffc9bd98), 0, cap.getBottom(), false);
        g.setGradientFill(body);
        g.fillRoundedRectangle(cap, 1.2f * s);
        g.setColour(Colour(0xff8f8566).withAlpha(0.8f));
        g.drawRoundedRectangle(cap, 1.2f * s, std::max(0.6f, 0.12f * s));
        auto top = cap.reduced(0.8f * s, 0.5f * s).withTrimmedBottom(1.4f * s);
        juce::ColourGradient face(Colour(0xfff8f2df), 0, top.getY(), Colour(0xffebe2c6), 0, top.getBottom(), false);
        g.setGradientFill(face);
        g.fillRoundedRectangle(top, 0.9f * s);
    }

    HardwarePanel &panel_;
    int slot_;
    bool larc_;
    float x_, top_, bottom_, capW_, capH_;
    int min_, max_;
    int value_ = 0, startValue_ = 0;
    int pickup_ = 0;
    bool armed_ = false;
    float startY_ = 0;
    bool dragging_ = false;
    double userUntil_ = 0;
};

// ===========================================================================
// The panel
// ===========================================================================
HardwarePanel::HardwarePanel(PanelReader read, UiCommands &commands) : read_(std::move(read)), commands_(commands) {
    setOpaque(false);
    mode_ = commands_.sliderMode();
    refresh();
}

HardwarePanel::~HardwarePanel() {
    stopTimer();
    releaseAll();
}

juce::Point<float> HardwarePanel::sizeMm(UiRemote remote) {
    if (remote == UiRemote::Larc) {
        return {larc::kW, larc::kH};
    }
    return {head::kW, head::kH};
}

float HardwarePanel::pxPerMm() const {
    return float(getWidth()) / sizeMm().x;
}

Rectangle<float> HardwarePanel::mm(float x, float y, float w, float h) const {
    const float s = pxPerMm();
    return {x * s, y * s, w * s, h * s};
}

bool HardwarePanel::lit(int byte, int bit) const {
    return state_.valid && byte >= 0 && byte < 9 && ((state_.leds[byte] >> bit) & 1) != 0;
}

void HardwarePanel::visibilityChanged() {
    if (isShowing()) {
        startTimerHz(30);
        refresh();
    } else {
        stopTimer();
        releaseAll();
    }
}

void HardwarePanel::timerCallback() {
    refresh();
}

void HardwarePanel::releaseAll() {
    for (auto &k : keys_) {
        k->release();
    }
}

void HardwarePanel::refresh() {
    const UiPanel next = read_ ? read_() : UiPanel{};
    // Before the first machine (no ROMs yet) the 224's head stands in, dark.
    UiRemote remote = next.remote == UiRemote::None ? (remote_ == UiRemote::None ? UiRemote::Head224 : remote_) : next.remote;
    const bool changed = std::memcmp(next.leds, state_.leds, sizeof next.leds) != 0 ||
                         std::memcmp(next.text, state_.text, sizeof next.text) != 0 ||
                         std::memcmp(next.indicators, state_.indicators, sizeof next.indicators) != 0 || next.valid != state_.valid;
    state_ = next;
    if (remote != remote_) {
        remote_ = remote;
        rebuild();
        if (auto *parent = getParentComponent()) {
            parent->resized();   // a different remote has other proportions
        }
        repaint();
    } else if (changed) {
        repaint(windowArea());
    }
    for (auto &k : keys_) {
        k->update();
    }
    // A waiting slider: in Follow at the program's value (a drag takes it
    // over from there), in Hardware where it is, with its ghost.
    const bool follow = mode_ == UiSliderMode::Follow;
    for (size_t i = 0; i < faders_.size() && i < 6; i++) {
        const bool waiting = state_.valid && ((state_.armed >> i) & 1) != 0;
        if (state_.valid) {
            faders_[i]->follow(waiting && follow ? state_.programAt[i] : state_.positions[i]);
        }
        faders_[i]->setPickup(waiting && !follow, state_.pickup[i]);
    }
}

void HardwarePanel::setSliderMode(UiSliderMode mode) {
    if (mode == mode_) {
        return;
    }
    mode_ = mode;
    refresh();
}

juce::Rectangle<int> HardwarePanel::windowArea() const {
    if (remote_ == UiRemote::Larc) {
        return mm(larc::kWinX, larc::kWinY, larc::kWinW, larc::kStripY + larc::kStripH - larc::kWinY).getSmallestIntegerContainer().expanded(2);
    }
    return mm(head::kCheek + head::kWinX, head::kOver + head::kWinY, head::kWinW, head::kWinH).getSmallestIntegerContainer().expanded(2);
}

// The keys and faders for the remote shown (ids: see UiCommands::panelKey).
void HardwarePanel::rebuild() {
    releaseAll();
    keys_.clear();
    faders_.clear();
    if (remote_ == UiRemote::Larc) {
        using namespace larc;
        static constexpr int kDigit[10] = {0x3d, 0x2c, 0x30, 0x34, 0x38, 0x3c, 0x2d, 0x31, 0x35, 0x39};
        for (int i = 0; i < 10; i++) {
            const int n = i < 5 ? i + 1 : (i == 9 ? 0 : i + 1);
            const float y = i < 5 ? kPadY1 : kPadY2;
            keys_.push_back(std::make_unique<Key>(*this, kDigit[n], Key::LarcCream, juce::String(n), Rectangle<float>(kPadX0 + kPadDx * float(i % 5), y, kPadW, kPadH),
                                                  -1, 0, 4.0f));
        }
        keys_.push_back(std::make_unique<Key>(*this, 0x21, Key::LarcSlate, "PROG", Rectangle<float>(kModeX[0], kPadY2, kModeW, kPadH), -1, 0, 2.5f));
        keys_.push_back(std::make_unique<Key>(*this, 0x25, Key::LarcSlate, "REG", Rectangle<float>(kModeX[1], kPadY2, kModeW, kPadH), -1, 0, 2.5f));
        static const char *const kFn[8] = {"BANK", "VAR", "STO", "PARAM", "TAPE", "MUTE", "2nd F", "PAGE"};
        static constexpr int kFnCode[8] = {0x22, 0x26, 0x2a, 0x2e, 0x32, 0x36, 0x3a, 0x3e};
        for (int i = 0; i < 8; i++) {
            keys_.push_back(std::make_unique<Key>(*this, kFnCode[i], Key::LarcCream, kFn[i],
                                                  Rectangle<float>(kFnX0 + kFnDx * float(i), kFnY, kFnW, kFnH), -1, 0, 2.35f));
        }
        for (int i = 0; i < 6; i++) {
            auto key = std::make_unique<Key>(*this, 0x23 + 4 * i, Key::LarcCream, juce::String(),
                                             Rectangle<float>(kFaderX[i] - kSelW / 2, kSelY, kSelW, kSelH));
            key->setTooltip("Show fader " + juce::String(i + 1) + "'s parameter and value");
            keys_.push_back(std::move(key));
            faders_.push_back(std::make_unique<Fader>(*this, i, true, kFaderX[i], kSlotTop + kCapH / 2 - 1.0f, kSlotBottom - kCapH / 2 + 4.0f,
                                                      kCapW, kCapH, 2, 254));
        }
    } else {
        using namespace head;
        const bool x = remote_ == UiRemote::Head224X;
        const float keyW = (kRowW - 2.0f - 7 * 1.0f) / 8.0f;
        for (int bank = 0; bank < 2; bank++) {
            for (int bit = 0; bit < 8; bit++) {
                const float kx = kCheek + kRowX + 1.0f + float(bit) * (keyW + 1.0f);
                const float ky = kOver + (bank == 0 ? kRow1Y : kRow2Y) + 1.0f;
                auto key = std::make_unique<Key>(*this, bank * 8 + bit, Key::HeadKey, juce::String(), Rectangle<float>(kx, ky, keyW, kRowH - 2.0f),
                                                 3 + bank, bit);
                static const char *const kFunc224[8] = {"IMMED", "SET", "CALL", "SHIFT", "REGISTER A", "REGISTER B", "REGISTER C", "REGISTER D"};
                static const char *const kFunc224X[8] = {"PAGE (immediate)", "SET", "CALL", "SHIFT", "REGISTER A", "REGISTER B", "REGISTER C", "REGISTER D"};
                key->setTooltip(bank == 0 ? "PROGRAM " + juce::String(bit + 1) : juce::String(x ? kFunc224X[bit] : kFunc224[bit]));
                keys_.push_back(std::move(key));
            }
        }
        const float selW = (kSelW - 2.0f - 5 * 1.0f) / 6.0f;
        for (int i = 0; i < 6; i++) {
            const float kx = kCheek + kSelX + 1.0f + float(i) * (selW + 1.0f);
            // select LEDs: byte 6 bits 5-7 for 1-3, byte 7 bits 5-7 for 4-6
            auto key = std::make_unique<Key>(*this, 16 + i, Key::HeadKey, juce::String(), Rectangle<float>(kx, kOver + kSelY + 1.0f, selW, kSelH - 2.0f),
                                             i < 3 ? 6 : 7, 5 + i % 3);
            key->setTooltip("Show pot " + juce::String(i + 1) + "'s parameter and value");
            keys_.push_back(std::move(key));
            faders_.push_back(std::make_unique<Fader>(*this, i, false, kCheek + kPotX[i], kOver + kSlotTop + kCapH / 2 - 0.5f,
                                                      kOver + kSlotBottom - kCapH / 2 + 0.6f, kCapW, kCapH, 0, 255));
        }
    }
    for (auto &f : faders_) {
        addAndMakeVisible(*f);
    }
    for (auto &k : keys_) {
        addAndMakeVisible(*k);
    }
    resized();
}

void HardwarePanel::resized() {
    face_ = juce::Image();
    for (auto &k : keys_) {
        k->setBounds(mm(k->boundsMm().getX(), k->boundsMm().getY(), k->boundsMm().getWidth(), k->boundsMm().getHeight()).toNearestInt());
    }
    for (auto &f : faders_) {
        const auto b = f->boundsMm();
        f->setBounds(mm(b.getX(), b.getY(), b.getWidth(), b.getHeight()).toNearestInt());
    }
}

void HardwarePanel::paint(Graphics &g) {
    if (getWidth() <= 0 || getHeight() <= 0) {
        return;
    }
    const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    if (!face_.isValid()) {
        face_ = juce::Image(juce::Image::ARGB, std::max(1, int(getWidth() * scale)), std::max(1, int(getHeight() * scale)), true);
        Graphics fg(face_);
        fg.addTransform(juce::AffineTransform::scale(scale));
        paintFace(fg);
    }
    g.drawImage(face_, getLocalBounds().toFloat());
    if (remote_ == UiRemote::Larc) {
        paintLarcDisplays(g);
    } else {
        paintHeadWindow(g, remote_ == UiRemote::Head224X);
    }
}

void HardwarePanel::paintFace(Graphics &g) {
    if (remote_ == UiRemote::Larc) {
        paintLarc(g);
    } else {
        paintHead(g, remote_ == UiRemote::Head224X);
    }
}

// ---------------------------------------------------------------------------
// The control heads (224: cream; 224X: blue)
// ---------------------------------------------------------------------------
void HardwarePanel::paintHead(Graphics &g, bool x) {
    using namespace head;
    const float s = pxPerMm();
    auto F = [&](float fx, float fy, float w, float h) { return mm(kCheek + fx, kOver + fy, w, h); };
    const Colour face = x ? kBlue : kCream, faceLo = x ? kBlueDark : kCreamDark, ink = x ? kWhiteInk : kInk;

    // the case: the face between two black cheeks standing slightly proud of it
    auto faceR = F(0, 0, kFaceW, kFaceH);
    g.setColour(Colour(0x50000000));
    g.fillRoundedRectangle(mm(0.6f, 1.2f, kW - 1.2f, kH).withTrimmedBottom(-1.0f * s), 1.2f * s);
    juce::ColourGradient fg(face.brighter(0.03f), 0, faceR.getY(), faceLo, 0, faceR.getBottom(), false);
    g.setGradientFill(fg);
    g.fillRect(faceR);
    grain(g, faceR, x ? 0.05f : 0.035f);
    for (int side = 0; side < 2; side++) {
        auto cheek = mm(side == 0 ? 0.0f : kW - kCheek, 0, kCheek, kH);
        juce::ColourGradient cg(Colour(0xff262626), cheek.getX(), 0, Colour(0xff0d0d0d), cheek.getRight(), 0, false);
        if (side == 1) {
            cg = juce::ColourGradient(Colour(0xff0d0d0d), cheek.getX(), 0, Colour(0xff232323), cheek.getRight(), 0, false);
        }
        g.setGradientFill(cg);
        g.fillRoundedRectangle(cheek, 0.8f * s);
        g.setColour(juce::Colours::white.withAlpha(0.08f));
        g.drawVerticalLine(int(side == 0 ? cheek.getX() + 1.0f : cheek.getRight() - 2.0f), cheek.getY() + 1.0f * s, cheek.getBottom() - 1.0f * s);
        // the shadow each cheek throws onto the face
        auto shade = side == 0 ? faceR.withWidth(1.6f * s) : faceR.withTrimmedLeft(faceR.getWidth() - 1.6f * s);
        juce::ColourGradient sg(Colour(0x30000000), side == 0 ? shade.getX() : shade.getRight(), 0, Colour(0x00000000),
                                side == 0 ? shade.getRight() : shade.getX(), 0, false);
        g.setGradientFill(sg);
        g.fillRect(shade);
    }

    // the name plate (the maker's name left off)
    g.setColour(ink);
    if (x) {
        // "224X Digital Reverb" in one line, where it stands on the unit
        const auto bold = sans(6.2f * s, "Bold"), italic = sans(5.6f * s, "Italic");
        const float w1 = juce::GlyphArrangement::getStringWidth(bold, "224X");
        const float w2 = juce::GlyphArrangement::getStringWidth(italic, "Digital Reverb");
        const auto line = F(kWinX + kWinW - (w1 + w2) / s - 2.0f, 7.0f, (w1 + w2) / s + 2.0f, 10.0f);
        text(g, "224X", line.withWidth(w1), bold, juce::Justification::centredLeft);
        // (a millimetre spare on the right: drawText drops a last glyph that overhangs its box by a rounding error)
        text(g, "Digital Reverb", line.withTrimmedLeft(w1 + 2.0f * s).withWidth(w2 + 1.0f * s), italic, juce::Justification::centredLeft);
    } else {
        text(g, "224", F(kWinX - 0.6f, 4.0f, 40, 12.0f), sans(8.9f * s, "Bold"), juce::Justification::centredLeft);
        text(g, "Digital Reverb", F(70.0f, 4.6f, kWinX + kWinW + 3.0f - 70.0f, 12.0f), serifItalic(6.7f * s),
             juce::Justification::centredRight);
    }

    // the display window's frame (its contents are live: paintHeadWindow)
    auto win = F(kWinX, kWinY, kWinW, kWinH);
    g.setColour(face.darker(0.35f));
    g.fillRoundedRectangle(win.expanded(0.5f * s), 1.1f * s);
    g.setColour(Colour(0xff070506));
    g.fillRoundedRectangle(win, 0.8f * s);
    g.setColour(ink);
    text(g, "HEADROOM-dB", F(kHrX0 + 2 * kHrDx - 12.0f, 48.3f, 24.0f, 3.0f), sans(2.1f * s));
    text(g, "PROGRAM", F(kRowX + kRowW / 2 - 20.0f, 52.3f, 40.0f, 3.6f), sans(3.0f * s));
    const float keyW = (kRowW - 2.0f - 7 * 1.0f) / 8.0f;
    auto keyX = [&](int i) { return kRowX + 1.0f + float(i) * (keyW + 1.0f); };
    for (int i = 0; i < 8; i++) {
        text(g, juce::String(i + 1), F(keyX(i), 57.6f, keyW, 4.0f), sans(3.2f * s, "Roman"));
    }
    // the key rows' black bezels
    for (float y : {kRow1Y, kRow2Y}) {
        g.setColour(Colour(0x40000000));
        g.fillRoundedRectangle(F(kRowX, y, kRowW, kRowH).translated(0, 0.4f * s), 0.8f * s);
        g.setColour(Colour(0xff080808));
        g.fillRoundedRectangle(F(kRowX, y, kRowW, kRowH), 0.8f * s);
    }
    // the second row's legends and the group rules beneath
    static const char *const k224[8] = {"IMMED", "SET", "CALL", "SHIFT", "A", "B", "C", "D"};
    static const char *const k224X[8] = {"PAGE", "SET", "CALL", "SHIFT", "A", "B", "C", "D"};
    const float legendY = x ? 117.0f : 117.9f;
    for (int i = 0; i < 8; i++) {
        text(g, x ? k224X[i] : k224[i], F(keyX(i) - 2.0f, legendY, keyW + 4.0f, 3.6f), sans(3.1f * s, "Roman"));
    }
    auto rule = [&](float x0, float x1, float y, const juce::String &label, float cap) {
        const auto f = sans(cap * s, "Roman");
        const float w = juce::GlyphArrangement::getStringWidth(f, label) / s + 2.6f;
        const float mid = (x0 + x1) / 2;
        g.setColour(ink);
        g.fillRect(F(x0, y - 0.14f, mid - w / 2 - x0, 0.28f));
        g.fillRect(F(mid + w / 2, y - 0.14f, x1 - mid - w / 2, 0.28f));
        text(g, label, F(mid - w / 2, y - 2.0f, w, 4.0f), f);
    };
    if (x) {
        text(g, "immed.", F(keyX(0) - 2.0f, 121.4f, keyW + 4.0f, 2.6f), sans(1.9f * s));
        // SET and CALL joined by a bracket: "extended"
        const float x0 = keyX(1) + keyW * 0.5f, x1 = keyX(2) + keyW * 0.5f;
        Path br;
        br.startNewSubPath(F(x0, 121.2f, 0, 0).getPosition());
        br.quadraticTo(F(x0, 122.9f, 0, 0).getPosition(), F(x0 + 1.6f, 122.9f, 0, 0).getPosition());
        br.lineTo(F(x1 - 1.6f, 122.9f, 0, 0).getPosition());
        br.quadraticTo(F(x1, 122.9f, 0, 0).getPosition(), F(x1, 121.2f, 0, 0).getPosition());
        g.setColour(ink);
        g.strokePath(br, juce::PathStrokeType(0.3f * s));
        text(g, "extended", F(x1 + 0.8f, 121.6f, 20.0f, 2.8f), sans(1.9f * s), juce::Justification::centredLeft);
        rule(keyX(4), kRowX + kRowW, 123.0f, "REGISTER", 2.9f);
        // the brace at the right of the rows: the extended registers
        const float bx = kRowX + kRowW + 1.6f, top = kRow1Y + kRowH * 0.5f, bottom = kRow2Y + kRowH * 0.5f, mid = (top + bottom) / 2;
        Path brace;
        brace.startNewSubPath(F(bx, top, 0, 0).getPosition());
        brace.quadraticTo(F(bx + 1.3f, top, 0, 0).getPosition(), F(bx + 1.3f, top + 2.0f, 0, 0).getPosition());
        brace.lineTo(F(bx + 1.3f, mid - 1.6f, 0, 0).getPosition());
        brace.quadraticTo(F(bx + 1.3f, mid, 0, 0).getPosition(), F(bx + 2.4f, mid, 0, 0).getPosition());
        brace.quadraticTo(F(bx + 1.3f, mid, 0, 0).getPosition(), F(bx + 1.3f, mid + 1.6f, 0, 0).getPosition());
        brace.lineTo(F(bx + 1.3f, bottom - 2.0f, 0, 0).getPosition());
        brace.quadraticTo(F(bx + 1.3f, bottom, 0, 0).getPosition(), F(bx, bottom, 0, 0).getPosition());
        g.strokePath(brace, juce::PathStrokeType(0.3f * s));
        text(g, "ext'd", F(bx + 2.6f, mid - 2.6f, 9.0f, 2.6f), sans(1.8f * s), juce::Justification::centredLeft);
        text(g, "reg.", F(bx + 2.6f, mid + 0.1f, 9.0f, 2.6f), sans(1.8f * s), juce::Justification::centredLeft);
    } else {
        rule(kRowX, keyX(4) - 1.0f, 124.6f, "FUNCTION", 3.0f);
        rule(keyX(4), kRowX + kRowW, 124.6f, "REGISTER", 3.0f);
    }

    // the slide pots: slots and the printed lines beside them
    for (int i = 0; i < 6; i++) {
        auto slot = F(kPotX[i] - 0.75f, kSlotTop, 1.5f, kSlotBottom - kSlotTop);
        g.setColour(Colour(0xff050505));
        g.fillRoundedRectangle(slot, 0.75f * s);
        g.setColour(face.brighter(0.25f).withAlpha(0.5f));
        g.drawVerticalLine(int(slot.getRight() + 0.5f), slot.getY() + 0.6f * s, slot.getBottom() - 0.6f * s);
        if (i < 5) {
            g.setColour(ink);
            for (float ty : kTickY) {
                g.fillRect(F(kPotX[i] + 3.0f, ty - 0.2f, kPotX[i + 1] - kPotX[i] - 6.0f, 0.4f));
            }
        }
    }
    // the pots' legends
    struct Legend {
        const char *top, *bottom;
    };
    static const Legend k224Pots[6] = {{"", "BASS"}, {"", "MID"}, {"CROSS", "OVER"}, {"TREBLE", "DECAY"}, {"", "DEPTH"}, {"PRE-", "DELAY"}};
    static const Legend k224XPots[6] = {{"", "BASS"}, {"", "MID"}, {"CROSS-", "OVER"}, {"TREBLE", "DECAY"}, {"", "DEPTH"}, {"PRE-", "DELAY"}};
    g.setColour(ink);
    for (int i = 0; i < 6; i++) {
        const Legend &l = x ? k224XPots[i] : k224Pots[i];
        text(g, l.top, F(kPotX[i] - 10.0f, 198.6f, 20.0f, 3.6f), sans(3.0f * s, "Roman"));
        text(g, l.bottom, F(kPotX[i] - 10.0f, 202.5f, 20.0f, 3.6f), sans(3.0f * s, "Roman"));
    }
    if (x) {
        text(g, "REVERB-TIME", F(kPotX[0] - 4.0f, 198.6f, kPotX[1] - kPotX[0] + 8.0f, 3.6f), sans(3.0f * s, "Roman"));
    }
    // the select keys' bezel
    g.setColour(Colour(0x40000000));
    g.fillRoundedRectangle(F(kSelX, kSelY, kSelW, kSelH).translated(0, 0.4f * s), 0.8f * s);
    g.setColour(Colour(0xff080808));
    g.fillRoundedRectangle(F(kSelX, kSelY, kSelW, kSelH), 0.8f * s);
    const float selW = (kSelW - 2.0f - 5 * 1.0f) / 6.0f;
    if (x) {
        for (int i = 0; i < 6; i++) {
            text(g, juce::String(i + 1), F(kSelX + 1.0f + float(i) * (selW + 1.0f), 234.0f, selW, 4.0f), sans(2.9f * s, "Roman"));
        }
    } else {
        rule(kSelX + 1.0f, kSelX + 1.0f + 2 * selW + 1.0f, 236.3f, "REVERB-TIME", 2.9f);
    }
}

// The head's window: headroom LEDs, OVFL, the three digits, the unit LEDs,
// over their printed legends.
void HardwarePanel::paintHeadWindow(Graphics &g, bool x) {
    using namespace head;
    const float s = pxPerMm();
    auto F = [&](float fx, float fy, float w, float h) { return mm(kCheek + fx, kOver + fy, w, h); };
    auto win = F(kWinX, kWinY, kWinW, kWinH);
    g.saveState();
    g.reduceClipRegion(win.toNearestInt());
    g.setColour(Colour(0xff080506));
    g.fillRect(win);
    // the red filter over the digits (the 224's runs on over the units)
    auto filter = F(kFilterX, kWinY, x ? kFilterW224X : kFilterW224, kWinH);
    juce::ColourGradient fg(Colour(0xff250607), filter.getX(), 0, Colour(0xff34090b), filter.getRight(), 0, false);
    g.setGradientFill(fg);
    g.fillRect(filter);

    const Colour legend(0xffeeebe4);
    g.setColour(legend);
    text(g, "L", F(kWinX + 2.4f, kHrL - 1.6f, 3.4f, 3.2f), sans(2.6f * s, "Bold"));
    text(g, "R", F(kWinX + 2.4f, kHrR - 1.6f, 3.4f, 3.2f), sans(2.6f * s, "Bold"));
    static const char *const kScale[5] = {"24", "18", "12", "6", "0"};
    for (int k = 0; k < 5; k++) {
        text(g, kScale[k], F(kHrX0 + kHrDx * float(k) - 4.0f, kHrScale - 1.8f, 8.0f, 3.6f), sans(2.8f * s, "Bold"));
    }
    const auto zeroW = juce::GlyphArrangement::getStringWidth(sans(2.8f * s, "Bold"), "0") / s;
    text(g, "dB", F(kHrX0 + kHrDx * 4 + zeroW / 2 + 0.3f, kHrScale - 1.8f, 8.0f, 3.6f), sans(2.8f * s, "Bold"),
         juce::Justification::centredLeft);
    text(g, "ovfl", F(kOvflX - 4.0f, kOvflY - 1.7f, 8.0f, 3.4f), sans(2.6f * s, "Bold"));
    static const char *const kUnits[4] = {"sec", "ms", "Hz", "kHz"};
    for (int u = 0; u < 4; u++) {
        text(g, kUnits[u], F(kUnitX, kUnitY0 + kUnitDy * float(u) - 1.6f, 10.0f, 3.2f), sans(2.4f * s, "Bold"),
             juce::Justification::centredLeft);
    }

    // headroom: byte 6 (L) and 7 (R), bit 4 = 24 dB below clipping .. bit 0 = 0 dB
    for (int ch = 0; ch < 2; ch++) {
        for (int k = 0; k < 5; k++) {
            const auto r = F(kHrX0 + kHrDx * float(k) - 1.3f, (ch == 0 ? kHrL : kHrR) - 0.6f, 2.6f, 1.2f);
            paintBarLed(g, r, lit(6 + ch, 4 - k), kLedRed, 0.1f);
        }
    }
    paintBarLed(g, F(kOvflX - 1.3f, kHrScale - 0.6f, 2.6f, 1.2f), lit(5, 4), kLedRed, 0.1f);
    for (int u = 0; u < 4; u++) {
        const auto c = F(kUnitX - 1.5f, kUnitY0 + kUnitDy * float(u) - 0.1f, 0, 0).getPosition();
        paintBarLed(g, Rectangle<float>(1.2f * s, 1.2f * s).withCentre(c), lit(5, u), kLedRed, 0.1f);
    }
    // the digits: byte 2 is the leftmost
    for (int d = 0; d < 3; d++) {
        const auto cell = F(kDigitX0 + kDigitDx * float(d), kDigitY - kDigitH / 18.0f, kDigitW * 12.0f / 8.0f, kDigitH * 20.0f / 18.0f);
        paintSeg7(g, cell, state_.valid ? state_.leds[2 - d] : 0, kSegRed);
    }
    // the glass
    juce::ColourGradient glass(juce::Colours::white.withAlpha(0.07f), win.getX(), win.getY(), juce::Colours::white.withAlpha(0.0f), win.getX(),
                               win.getY() + win.getHeight() * 0.45f, false);
    g.setGradientFill(glass);
    g.fillRect(win);
    g.restoreState();
    g.setColour(Colour(0x90000000));
    g.drawRoundedRectangle(win, 0.8f * s, std::max(1.0f, 0.25f * s));
}

// ---------------------------------------------------------------------------
// The LARC
// ---------------------------------------------------------------------------
void HardwarePanel::paintLarc(Graphics &g) {
    using namespace larc;
    const float s = pxPerMm();
    auto body = mm(0, 0, kW, kH).reduced(0.4f * s);
    // the body and its shadow
    g.setColour(Colour(0x55000000));
    g.fillRoundedRectangle(body.translated(0, 1.2f * s), 5.0f * s);
    juce::ColourGradient bg(kLarcBody.brighter(0.03f), 0, body.getY(), kLarcBody.darker(0.04f), 0, body.getBottom(), false);
    g.setGradientFill(bg);
    g.fillRoundedRectangle(body, 5.0f * s);
    grain(g, body, 0.03f);
    g.setColour(Colour(0xffb9b1a0));
    g.drawRoundedRectangle(body, 5.0f * s, std::max(0.8f, 0.2f * s));
    // the display housing above the face: lit a little brighter, and the seam
    auto housing = mm(0.4f, 0.4f, kW - 0.8f, kSeam - 0.4f);
    g.setColour(juce::Colours::white.withAlpha(0.18f));
    g.fillRoundedRectangle(housing.withTrimmedBottom(housing.getHeight() * 0.4f), 5.0f * s);
    g.setColour(Colour(0x30000000));
    g.fillRect(mm(2.0f, kSeam, kW - 4.0f, 0.5f));
    g.setColour(juce::Colours::white.withAlpha(0.5f));
    g.fillRect(mm(2.0f, kSeam + 0.5f, kW - 4.0f, 0.3f));
    // the display window's bezel (contents: paintLarcDisplays)
    auto win = mm(kWinX, kWinY, kWinW, kWinH);
    g.setColour(Colour(0xff9c9586));
    g.fillRoundedRectangle(win.expanded(0.6f * s), (kWinR + 0.6f) * s);
    g.setColour(Colour(0xff12060a));
    g.fillRoundedRectangle(win, kWinR * s);
    // the face: a slightly sunken panel
    auto inset = mm(kInsetX, kInsetY, kInsetW, kInsetH);
    juce::ColourGradient ig(kLarcFace, 0, inset.getY(), kLarcFace.darker(0.03f), 0, inset.getBottom(), false);
    g.setGradientFill(ig);
    g.fillRoundedRectangle(inset, 3.6f * s);
    g.setColour(kLarcLine);
    g.drawRoundedRectangle(inset, 3.6f * s, std::max(0.7f, 0.16f * s));
    g.setColour(juce::Colours::white.withAlpha(0.55f));
    g.drawRoundedRectangle(inset.translated(0, 0.3f * s), 3.6f * s, std::max(0.5f, 0.1f * s));
    // the fader-label strip's frame
    auto strip = mm(kStripX, kStripY, kStripW, kStripH);
    g.setColour(Colour(0xffa9a292));
    g.fillRoundedRectangle(strip.expanded(0.5f * s), 2.2f * s);
    g.setColour(Colour(0xff0d0607));
    g.fillRoundedRectangle(strip, 1.8f * s);
    // fader slots and their printed lines
    for (int i = 0; i < 6; i++) {
        auto slot = mm(kFaderX[i] - 0.9f, kSlotTop, 1.8f, kSlotBottom - kSlotTop);
        g.setColour(Colour(0xff0b0a09));
        g.fillRoundedRectangle(slot, 0.9f * s);
        g.setColour(juce::Colours::white.withAlpha(0.7f));
        g.drawVerticalLine(int(slot.getRight() + 0.5f), slot.getY() + 0.8f * s, slot.getBottom() - 0.8f * s);
        if (i < 5) {
            g.setColour(Colour(0xff2b2925));
            for (int t = 0; t < 9; t++) {
                g.fillRect(mm(kFaderX[i] + 3.6f, kTick0 + kTickDy * float(t) - 0.25f, kFaderX[i + 1] - kFaderX[i] - 7.2f, 0.5f));
            }
        }
    }
}

// The LARC's live displays: the two lines, the bar meters, the label strip.
void HardwarePanel::paintLarcDisplays(Graphics &g) {
    using namespace larc;
    const float s = pxPerMm();
    auto win = mm(kWinX, kWinY, kWinW, kWinH);
    g.saveState();
    {
        Path clip;
        clip.addRoundedRectangle(win, kWinR * s);
        g.reduceClipRegion(clip);
        juce::ColourGradient wg(Colour(0xff2a0c11), win.getX(), win.getY(), Colour(0xff120507), win.getRight(), win.getBottom(), false);
        g.setGradientFill(wg);
        g.fillRect(win);
        const char *text48 = state_.text;
        for (int line = 0; line < 2; line++) {
            const float centre = line == 0 ? kLine1C : kLine2C;
            for (int c = 0; c < 12; c++) {
                const char ch = state_.valid ? text48[line * 12 + c] : ' ';
                paintSeg16(g, mm(kLineX + kCharPitch * float(c), centre - kCharH / 2, kCharW, kCharH), ch, kLarcRed);
            }
        }
        // the bar meters' printed scale: figures in a row, a tick above (left
        // channel) and below (right) each; long ticks at -24 12 0 +12
        const Colour print(0xffe4e0d8);
        g.setColour(print.withAlpha(0.88f));
        static const char *const kScale[8] = {"-24", "18", "12", "6", "0", "6", "+12", "ovld"};
        for (int k = 0; k < 8; k++) {
            const float x = k == 7 ? kOvldX : kBarX0 + kBarDx * 2.0f * float(k);
            text(g, kScale[k], mm(x - 4.5f, kScaleC - 1.6f, 9.0f, 3.2f), sans(2.1f * s, "Bold"));
            const bool tall = k % 2 == 0 && k < 7;
            const float w = 0.55f;
            if (k == 7) {
                g.fillRect(mm(x - w / 2, 29.0f, w, 0.9f));
                g.fillRect(mm(x - w / 2, 37.6f, w, 3.2f));
            } else if (tall) {
                g.fillRect(mm(x - w / 2, 26.9f, w, 5.0f));
                g.fillRect(mm(x - w / 2, 36.4f, w, 5.2f));
            } else {
                g.fillRect(mm(x - w / 2, 27.5f, w, 3.0f));
                g.fillRect(mm(x - w / 2, 37.6f, w, 4.0f));
            }
        }
        text(g, "dB", mm(149.6f, kScaleC - 1.6f, 6.4f, 3.2f), sans(2.1f * s, "Bold"));
        text(g, "R", mm(151.4f, kBarRC - 1.6f, 3.4f, 3.2f), sans(2.1f * s, "Bold"));
        // the LEDs: bits 0-15 of each channel's word, low byte first
        for (int ch = 0; ch < 2; ch++) {
            const unsigned word = state_.valid ? unsigned(state_.indicators[2 * ch] | state_.indicators[2 * ch + 1] << 8) : 0u;
            for (int k = 0; k < 16; k++) {
                const float x = k < 14 ? kBarX0 + kBarDx * float(k) : kOvldX + (k == 14 ? -1.5f : 1.5f);
                const float c = ch == 0 ? kBarLC : kBarRC;
                paintBarLed(g, mm(x - kBarW / 2, c - kBarH / 2, kBarW, kBarH), ((word >> k) & 1) != 0, kLarcRed, 0.05f);
            }
        }
        juce::ColourGradient glass(juce::Colours::white.withAlpha(0.09f), win.getX(), win.getY(), juce::Colours::white.withAlpha(0.0f),
                                   win.getX() + win.getWidth() * 0.35f, win.getY() + win.getHeight() * 0.8f, false);
        g.setGradientFill(glass);
        g.fillRect(win);
    }
    g.restoreState();

    // the fader-label strip: six labels of four, each over its fader
    auto strip = mm(kStripX, kStripY, kStripW, kStripH);
    g.saveState();
    {
        Path clip;
        clip.addRoundedRectangle(strip, 1.8f * s);
        g.reduceClipRegion(clip);
        juce::ColourGradient sg(Colour(0xff2a0c11), strip.getX(), strip.getY(), Colour(0xff120507), strip.getRight(), strip.getBottom(), false);
        g.setGradientFill(sg);
        g.fillRect(strip);
        for (int f = 0; f < 6; f++) {
            for (int c = 0; c < 4; c++) {
                const char ch = state_.valid ? state_.text[24 + f * 4 + c] : ' ';
                const float x0 = kFaderX[f] - kLabelPitch * 2.0f + (kLabelPitch - kLabelW) / 2;
                paintSeg16(g, mm(x0 + kLabelPitch * float(c), kStripY + (kStripH - kLabelH) / 2, kLabelW, kLabelH), ch, kLarcRed);
            }
        }
        juce::ColourGradient glass(juce::Colours::white.withAlpha(0.07f), strip.getX(), strip.getY(), juce::Colours::white.withAlpha(0.0f),
                                   strip.getX(), strip.getBottom(), false);
        g.setGradientFill(glass);
        g.fillRect(strip);
    }
    g.restoreState();
}

}  // namespace lexui
