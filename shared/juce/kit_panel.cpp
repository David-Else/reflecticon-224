#include "kit_panel.hpp"
#include <KitFonts.h>
#include <cmath>
#include <map>

namespace kit {

namespace {

using E = PanelElement;
juce::Colour argb(uint32_t c, uint32_t fallback) { return juce::Colour(c ? c : fallback); }

// The baked finish's lit LED, over the lens the baker drew dark: a hot core going to the lens's own
// colour at its edge, and a soft bloom around it. Nothing when dark (the baked lens is the dark LED).
void paintLit(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour col, float lv, bool bar) {
    if (lv <= 0) return;
    lv = std::min(1.0f, lv);
    const auto c = r.getCentre();
    if (bar) {
        const float gl = std::min(r.getWidth(), r.getHeight()) * 0.3f;   // a bloom in fine steps, so it shows no rings
        for (int i = 8; i >= 1; i--) {
            g.setColour(col.withAlpha(0.035f * lv));
            g.fillRoundedRectangle(r.expanded(gl * float(i)), gl * float(i));
        }
        g.setColour(col.interpolatedWith(juce::Colours::white, 0.2f).withAlpha(lv));
        g.fillRoundedRectangle(r, std::min(r.getWidth(), r.getHeight()) * 0.2f);
        g.setColour(col.interpolatedWith(juce::Colours::white, 0.6f).withAlpha(0.8f * lv));
        g.fillRoundedRectangle(r.reduced(r.getWidth() * 0.15f, r.getHeight() * 0.28f), std::min(r.getWidth(), r.getHeight()) * 0.15f);
        return;
    }
    const float R = r.getWidth() / 2;
    juce::ColourGradient bloom(col.withAlpha(0.4f * lv), c.x, c.y, col.withAlpha(0.0f), c.x + R * 3.4f, c.y, true);
    bloom.addColour(0.24, col.withAlpha(0.4f * lv));
    g.setGradientFill(bloom);
    g.fillEllipse(juce::Rectangle<float>(R * 6.8f, R * 6.8f).withCentre(c));
    juce::ColourGradient core(col.interpolatedWith(juce::Colours::white, 0.65f).withAlpha(lv), c.x, c.y, col.darker(0.4f).withAlpha(lv), c.x + R, c.y, true);
    core.addColour(0.5, col.withAlpha(lv));
    g.setGradientFill(core);
    g.fillEllipse(r);
}

// ---- the lettering's faces (shared/fonts/README.md), loaded from the plugin's own data on every platform ----
struct Cut {
    int face, weight;
    const char* data;
    int size;
    float cap;   // cap height / em (each file's OS/2 sCapHeight), so a legend's size is its cap height
};
const Cut kCuts[] = {
    {Geometric, 500, KitFonts::JostMedium_ttf, KitFonts::JostMedium_ttfSize, 0.700f},
    {Geometric, 600, KitFonts::JostSemiBold_ttf, KitFonts::JostSemiBold_ttfSize, 0.700f},
    {Geometric, 700, KitFonts::JostBold_ttf, KitFonts::JostBold_ttfSize, 0.700f},
    {Grotesque, 400, KitFonts::NimbusSansRegular_ttf, KitFonts::NimbusSansRegular_ttfSize, 0.729f},
    {Grotesque, 700, KitFonts::NimbusSansBold_ttf, KitFonts::NimbusSansBold_ttfSize, 0.729f},
    {Extended, 700, KitFonts::ArchivoExpandedBold_ttf, KitFonts::ArchivoExpandedBold_ttfSize, 0.686f},
    {Extended, 800, KitFonts::ArchivoExpandedExtraBold_ttf, KitFonts::ArchivoExpandedExtraBold_ttfSize, 0.686f},
    {Condensed, 700, KitFonts::NimbusSansNarrowBold_ttf, KitFonts::NimbusSansNarrowBold_ttfSize, 0.718f},
};
// a lettering code (kit::lettering) -> the face's nearest cut by weight, the heavier on a tie
const Cut& cutFor(int code) {
    const int face = juce::jlimit(0, 3, code / 1000), weight = code % 1000;
    const Cut* best = nullptr;
    for (const auto& c : kCuts)
        if (c.face == face && (best == nullptr || std::abs(c.weight - weight) <= std::abs(best->weight - weight))) best = &c;
    return *best;
}
// the loaded faces, freed when JUCE shuts down (DeletedAtShutdown), not at static destruction, after JUCE's own
// statics have gone (a typeface's destructor takes a lock of JUCE's)
struct LoadedFaces : juce::DeletedAtShutdown {
    std::map<const Cut*, juce::Typeface::Ptr> faces;
    ~LoadedFaces() override { instance() = nullptr; }
    static LoadedFaces*& instance() {
        static LoadedFaces* p = nullptr;
        return p;
    }
};
juce::Typeface::Ptr typeface(const Cut& c) {   // message thread only
    auto*& loaded = LoadedFaces::instance();
    if (loaded == nullptr) loaded = new LoadedFaces();
    auto& tf = loaded->faces[&c];
    if (tf == nullptr) tf = juce::Typeface::createSystemTypefaceFor(c.data, size_t(c.size));
    return tf;
}

// Dial: 0 just left of 12 o'clock, 9 at about 10 o'clock, clockwise (the AMS knobs' printed scale).
constexpr float kDialStart = -10.0f * juce::MathConstants<float>::pi / 180.0f;
constexpr float kDialSpan = 288.0f * juce::MathConstants<float>::pi / 180.0f;
// a dial's start angle and span (radians, clockwise from 12 o'clock) for its DialStyle
float dialStart(const E& e) { return (e.style & E::DialMask) == E::Dial300 ? -150.0f * juce::MathConstants<float>::pi / 180.0f : kDialStart; }
float dialSpan(const E& e) { return (e.style & E::DialMask) == E::Dial300 ? 300.0f * juce::MathConstants<float>::pi / 180.0f : kDialSpan; }

// ---- spun aluminium: a cap turned on a lathe, its fine rings catching the light in a bow tie
// (the DP/4 photos: bright from upper right to lower left, softer across). It looks the same at
// any angle, so it is drawn once per size (in physical pixels) and kept.
void drawSpunCap(juce::Graphics& g, juce::Rectangle<float> r) {
    static std::map<int, juce::Image> cache;   // message thread only
    const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    const int px = std::max(4, juce::roundToInt(r.getWidth() * scale));
    auto it = cache.find(px);
    if (it == cache.end()) {
        juce::Image img(juce::Image::ARGB, px, px, true);
        juce::Graphics ig(img);
        const float d = float(px), c = d / 2;
        const auto disc = juce::Rectangle<float>(d, d);
        constexpr int n = 144;
        const float step = juce::MathConstants<float>::twoPi / float(n), q = juce::MathConstants<float>::pi / 4;
        for (int i = 0; i < n; i++) {   // the shade by angle, in overlapping wedges
            const float a = step * (float(i) + 0.5f);
            const float b = 0.95f * std::pow(std::abs(std::cos(a - q)), 6.0f) + 0.3f * std::pow(std::abs(std::cos(a + q)), 6.0f);
            const float v = 0.40f + 0.56f * juce::jlimit(0.0f, 1.0f, b);
            juce::Path w;
            w.addPieSegment(disc, step * float(i), step * (float(i) + 1.6f), 0.0f);
            ig.setColour(juce::Colour::fromFloatRGBA(v, v * 0.99f, v * 0.97f, 1.0f));
            ig.fillPath(w);
        }
        const float ring = std::max(1.0f, d * 0.011f);   // the turning's rings
        int k = 0;
        for (float rr = d * 0.05f; rr < d * 0.48f; rr += ring * 1.4f, k++) {
            ig.setColour((k & 1) ? juce::Colours::white.withAlpha(0.02f) : juce::Colours::black.withAlpha(0.025f));
            ig.drawEllipse(juce::Rectangle<float>(2 * rr, 2 * rr).withCentre({c, c}), ring * 0.7f);
        }
        juce::ColourGradient rim(juce::Colours::white.withAlpha(0.8f), d * 0.15f, d * 0.15f, juce::Colours::white.withAlpha(0.25f), d * 0.85f, d * 0.85f, false);
        ig.setGradientFill(rim);   // the chamfered edge
        ig.drawEllipse(disc.reduced(d * 0.018f), std::max(1.0f, d * 0.03f));
        ig.setColour(juce::Colours::black.withAlpha(0.55f));
        ig.drawEllipse(disc.reduced(0.5f), std::max(0.8f, d * 0.008f));
        it = cache.emplace(px, std::move(img)).first;
    }
    g.drawImage(it->second, r, juce::RectanglePlacement::stretchToFit);
}

// ---- 14-segment font for the alphanumerics (ASCII 32-95; DL1414-style upper case) ----
// bits: 0 A top, 1 B, 2 C, 3 D bottom, 4 E, 5 F, 6 G1, 7 G2, 8 H, 9 J, 10 K, 11 L, 12 M, 13 N
const uint16_t kAlpha14[64] = {
    0x0000, 0x0006, 0x0202, 0x12CE, 0x12ED, 0x0C24, 0x2359, 0x0400, 0x2400, 0x0900, 0x3FC0, 0x12C0, 0x0800, 0x00C0, 0x0000, 0x0C00,
    0x0C3F, 0x0006, 0x00DB, 0x008F, 0x00E6, 0x2069, 0x00FD, 0x0007, 0x00FF, 0x00EF, 0x1200, 0x0A00, 0x2400, 0x00C8, 0x0900, 0x1083,
    0x02BB, 0x00F7, 0x128F, 0x0039, 0x120F, 0x00F9, 0x0071, 0x00BD, 0x00F6, 0x1209, 0x001E, 0x2470, 0x0038, 0x0536, 0x2136, 0x003F,
    0x00F3, 0x203F, 0x20F3, 0x00ED, 0x1201, 0x003E, 0x0C30, 0x2836, 0x2D00, 0x1500, 0x0C09, 0x0039, 0x2100, 0x000F, 0x0C03, 0x0008,
};

// ---- the knobs: a silver knurled skirt and cap with a pointer line ----
class KnobLook : public juce::LookAndFeel_V4 {
public:
    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& sl) override {
        auto r = juce::Rectangle<float>(float(x), float(y), float(w), float(h)).reduced(1.0f);
        const float d = std::min(r.getWidth(), r.getHeight());
        r = r.withSizeKeepingCentre(d, d);
        const auto c = r.getCentre();
        const float ang = a0 + pos * (a1 - a0);
        if (bool(sl.getProperties()["baked"])) return;   // the baked panel draws it
        if (bool(sl.getProperties()["spun"])) {   // a spun-aluminium cap on a black knurled skirt, a white line from its centre
            g.setColour(juce::Colours::black.withAlpha(0.45f));   // shadow
            g.fillEllipse(r.translated(0.0f, d * 0.04f));
            juce::ColourGradient body(juce::Colour(0xff2a2a2a), c.x, r.getY(), juce::Colour(0xff080808), c.x, r.getBottom(), false);
            g.setGradientFill(body);
            g.fillEllipse(r);
            g.setColour(juce::Colour(0xff505050).withAlpha(0.6f));   // knurling, fixed to the body
            for (int i = 0; i < 60; i++) {
                const float a = float(i) * juce::MathConstants<float>::twoPi / 60.0f + ang;
                const float s = std::sin(a), co = -std::cos(a);
                g.drawLine(c.x + s * d * 0.455f, c.y + co * d * 0.455f, c.x + s * d * 0.495f, c.y + co * d * 0.495f, std::max(0.5f, d * 0.01f));
            }
            drawSpunCap(g, r.reduced(d * 0.05f));
            const float s = std::sin(ang), co = -std::cos(ang);
            g.setColour(juce::Colours::black.withAlpha(0.3f));
            g.drawLine(c.x, c.y, c.x + s * d * 0.43f, c.y + co * d * 0.43f, std::max(1.6f, d * 0.075f));
            g.setColour(juce::Colour(0xfff8f8f4));
            g.drawLine(c.x, c.y, c.x + s * d * 0.43f, c.y + co * d * 0.43f, std::max(1.0f, d * 0.045f));
            return;
        }
        if (const int capArgb = int(sl.getProperties()["cap"]); capArgb != 0) {   // a coloured cap on a black body
            // Matte, as the photos show it: a flat coloured disc in a finely fluted black body, lit
            // softly from above; no sheen, no deep shading (which read as glossy plastic).
            const auto col = juce::Colour(uint32_t(capArgb));
            g.setColour(juce::Colours::black.withAlpha(0.35f));   // shadow
            g.fillEllipse(r.translated(0.0f, d * 0.04f));
            juce::ColourGradient body(juce::Colour(0xff262626), c.x, r.getY(), juce::Colour(0xff0c0c0c), c.x, r.getBottom(), false);
            g.setGradientFill(body);
            g.fillEllipse(r);
            g.setColour(juce::Colour(0xff3a3a3a).withAlpha(0.5f));   // flutes, fixed to the body
            for (int i = 0; i < 48; i++) {
                const float a = float(i) * juce::MathConstants<float>::twoPi / 48.0f + ang;
                const float s = std::sin(a), co = -std::cos(a);
                g.drawLine(c.x + s * d * 0.45f, c.y + co * d * 0.45f, c.x + s * d * 0.49f, c.y + co * d * 0.49f, std::max(0.5f, d * 0.01f));
            }
            auto cap = r.reduced(d * 0.12f);
            juce::ColourGradient cg(col.brighter(0.06f), cap.getX(), cap.getY(), col.darker(0.12f), cap.getX(), cap.getBottom(), false);
            g.setGradientFill(cg);
            g.fillEllipse(cap);
            g.setColour(juce::Colours::black.withAlpha(0.35f));   // the cap's edge
            g.drawEllipse(cap, std::max(0.5f, d * 0.012f));
            g.setColour(col.getPerceivedBrightness() > 0.6f ? juce::Colour(0xff2a2a2a) : juce::Colour(0xfff4f4f0));
            const float s = std::sin(ang), co = -std::cos(ang);
            g.drawLine(c.x + s * d * 0.05f, c.y + co * d * 0.05f, c.x + s * d * 0.36f, c.y + co * d * 0.36f, std::max(1.0f, d * 0.045f));
            return;
        }
        g.setColour(juce::Colours::black.withAlpha(0.45f));   // shadow
        g.fillEllipse(r.translated(0.0f, d * 0.05f));
        juce::ColourGradient skirt(juce::Colour(0xffe6e6e2), c.x - d * 0.4f, c.y - d * 0.4f, juce::Colour(0xff6c6d6e), c.x + d * 0.4f,
                                   c.y + d * 0.45f, true);
        g.setGradientFill(skirt);
        g.fillEllipse(r);
        g.setColour(juce::Colour(0xff4a4b4c).withAlpha(0.55f));   // knurling
        for (int i = 0; i < 48; i++) {
            const float a = float(i) * juce::MathConstants<float>::twoPi / 48.0f + ang;
            const float s = std::sin(a), co = -std::cos(a);
            g.drawLine(c.x + s * d * 0.40f, c.y + co * d * 0.40f, c.x + s * d * 0.49f, c.y + co * d * 0.49f, std::max(0.6f, d * 0.012f));
        }
        auto cap = r.reduced(d * 0.17f);
        juce::ColourGradient cg(juce::Colour(0xfff4f4f2), cap.getX(), cap.getY(), juce::Colour(0xff9a9b9c), cap.getRight(), cap.getBottom(), false);
        g.setGradientFill(cg);
        g.fillEllipse(cap);
        g.setColour(juce::Colour(0xff58595a));
        g.drawEllipse(cap, std::max(0.6f, d * 0.015f));
        g.setColour(juce::Colour(0xff202020));
        const float s = std::sin(ang), co = -std::cos(ang);
        g.drawLine(c.x + s * d * 0.08f, c.y + co * d * 0.08f, c.x + s * d * 0.33f, c.y + co * d * 0.33f, std::max(1.0f, d * 0.04f));
    }
};

// ---- a momentary key; draws the LEDs inside it that the layout puts there ----
class KeyCap : public juce::Component, public juce::SettableTooltipClient {
public:
    KeyCap(PanelView& v, const E& e, std::vector<const E*> leds) : v_(v), e_(e), leds_(std::move(leds)) {
        setRepaintsOnMouseActivity(false);
        if (!e.hotkey.empty()) setTooltip(juce::String("key: ") + juce::String(e.hotkey).replace("\r", "Return"));
    }
    void mouseDown(const juce::MouseEvent& ev) override {
        v_.grabKeyboardFocus();
        if (ev.mods.isShiftDown() || latched_) {   // shift-click latches (for chords); any click unlatches
            latched_ = !latched_;
            v_.press(e_.id, latched_);
        } else {
            mouse_ = true;
            v_.press(e_.id, true);
        }
        repaint();
    }
    void mouseUp(const juce::MouseEvent&) override {
        if (mouse_) {
            mouse_ = false;
            v_.press(e_.id, false);
        }
        repaint();
    }
    void unlatch() { latched_ = mouse_ = false; }
    void paint(juce::Graphics& g) override {
        const float s = v_.pxPerMm();
        const bool down = v_.holds(e_.id) || v_.lockedIn(e_.id), driver = v_.driverHolds(e_.id);
        const bool printed = e_.style == E::Printed;   // a flat membrane key over the layout's artwork
        auto r = getLocalBounds().toFloat().reduced(printed ? 0.0f : 0.25f * s);
        const float corner = e_.style == E::DarkRound ? r.getHeight() * 0.45f : 0.5f * s;
        if (v_.bakedFinish()) {   // the baked panel draws the cap and its legend; here only lit LEDs and outlines
            const float dy = (down || driver) && !printed ? PanelBaker::kPressMm * s : 0.0f;
            r = r.translated(0.0f, dy);
            for (const E* led : leds_) {
                uint8_t level = v_.ledLevel(led->id);
                auto col = argb(led->colour, 0xffff2a1a);
                if (led->colour2 != 0 && led->id >= 0)
                    if (const uint8_t l2 = v_.ledLevel(led->id + 1); l2 > level) col = argb(led->colour2, 0xff3fbf4a), level = l2;
                const auto lr = juce::Rectangle<float>((led->x - e_.x) * s, (led->y - e_.y) * s + dy, led->w * s, led->h * s);
                paintLit(g, led->style == E::LedBar ? lr : lr.withHeight(lr.getWidth()), col, level / 255.0f, led->style == E::LedBar);
            }
            if (driver || latched_) {
                g.setColour(latched_ ? juce::Colour(0xff60c0ff) : juce::Colour(0xffffb040).withAlpha(0.85f));
                g.drawRoundedRectangle(r.expanded(0.2f * s), corner, std::max(1.2f, 0.35f * s));
            }
            return;
        }
        if ((down || driver) && !printed) r = r.translated(0.0f, 0.35f * s);
        juce::Colour body, edge = juce::Colour(0xff050505);
        if (printed) {
            if (down) {
                g.setColour(juce::Colours::black.withAlpha(0.25f));
                g.fillRoundedRectangle(r, corner);
            }
        } else {
            switch (e_.style) {
            case E::DarkRound: body = juce::Colour(down ? 0xff0c0b0b : 0xff1e1c1c); break;
            case E::KeypadCream: body = juce::Colour(down ? 0xffc9c2a2 : 0xffe9e2c3); edge = juce::Colour(0xff8f8a70); break;
            case E::LightSquare: body = juce::Colour(down ? 0xffb8b8b4 : 0xffdcdcd8); edge = juce::Colour(0xff8a8a86); break;
            // a coloured cap the machine holds in (the SST-282's latching buttons) darkens as a pressed one does: in the
            // SST-282 photo the caps pushed in read ~0.86 of the others' luminance, which darker(0.15) gives
            case E::ColourSquare: body = argb(e_.colour, 0xffdcdcd8).darker(down || driver ? 0.15f : 0.0f); edge = body.darker(0.45f); break;
            default: body = juce::Colour(down ? 0xff0e0e0e : 0xff222222); break;
            }
            g.setColour(juce::Colours::black.withAlpha(0.6f));
            g.fillRoundedRectangle(r.translated(0.0f, 0.4f * s), corner);
            juce::ColourGradient grad(body.brighter(0.18f), r.getX(), r.getY(), body.darker(0.25f), r.getX(), r.getBottom(), false);
            g.setGradientFill(grad);
            g.fillRoundedRectangle(r, corner);
            if (e_.style == E::DarkSquare) {   // the sloped upper face of the AMS function keys
                g.setColour(juce::Colours::white.withAlpha(0.05f));
                g.fillRoundedRectangle(r.withHeight(r.getHeight() * 0.42f), corner);
            }
            if (e_.style == E::DarkRound) {   // the glossy cap's upper edge catches the light (the DP Pro photos)
                const auto hl = r.reduced(r.getHeight() * 0.3f, r.getHeight() * 0.1f).withHeight(r.getHeight() * 0.2f);
                g.setColour(juce::Colours::white.withAlpha(down ? 0.05f : 0.12f));
                g.fillRoundedRectangle(hl, hl.getHeight() / 2);
            }
            g.setColour(edge);
            g.drawRoundedRectangle(r, corner, std::max(0.8f, 0.15f * s));
        }
        if (driver) {   // easy mode's driver is typing this key
            g.setColour(juce::Colour(0xffffb040).withAlpha(0.85f));
            g.drawRoundedRectangle(r.expanded(0.2f * s), corner, std::max(1.2f, 0.35f * s));
        }
        if (latched_) {
            g.setColour(juce::Colour(0xff60c0ff));
            g.drawRoundedRectangle(r.expanded(0.2f * s), corner, std::max(1.2f, 0.35f * s));
        }
        if (!e_.text.empty()) {
            g.setColour(e_.style == E::ColourSquare ? juce::Colour(0xff151515) : argb(e_.colour, 0xff151515));   // colour: the legend's (white on dark caps)
            // the keypad's printed caps carry big legends (the RMX16 photos: ~60 % of the cap)
            g.setFont(v_.keyFont(e_.size > 0 ? e_.size : e_.h * (e_.style == E::KeypadCream ? 0.58f : 0.35f), e_.font));
            g.drawText(juce::String::fromUTF8(e_.text.c_str()), r, juce::Justification::centred, false);
        }
        for (const E* led : leds_) paintLed(g, *led, (down || driver) && !printed ? 0.35f * s : 0.0f);
    }

private:
    void paintLed(juce::Graphics& g, const E& led, float dy) {
        const float s = v_.pxPerMm();
        const float d = led.w * s;
        const float cx = (led.x + led.w / 2 - e_.x) * s, cy = (led.y + led.h / 2 - e_.y) * s + dy;
        auto lr = juce::Rectangle<float>(d, led.style == E::LedBar ? led.h * s : d).withCentre({cx, cy});
        if (led.style == E::LedBar) {   // a bar set into the cap
            const float lvb = v_.ledLevel(led.id) / 255.0f;
            const auto colb = argb(led.colour, 0xffff2a1a);
            g.setColour(juce::Colour(0xff050505));
            g.fillRoundedRectangle(lr.expanded(0.2f * s), 0.2f * s);
            g.setColour(colb.withMultipliedBrightness(0.2f + 0.8f * lvb).withMultipliedSaturation(0.6f + 0.4f * lvb));
            g.fillRoundedRectangle(lr, 0.2f * s);
            if (lvb > 0) {
                g.setColour(colb.withAlpha(0.25f * lvb));
                const float glow = std::min(lr.getWidth(), lr.getHeight()) * 0.6f;   // a tall lens glows as much as a wide one
                g.fillRoundedRectangle(lr.expanded(glow), glow);
            }
            return;
        }
        uint8_t level = v_.ledLevel(led.id);
        auto col = argb(led.colour, 0xffff2a1a);
        if (led.colour2 != 0 && led.id >= 0) {   // a two-colour LED: the brighter of its two shows
            if (const uint8_t l2 = v_.ledLevel(led.id + 1); l2 > level) col = argb(led.colour2, 0xff3fbf4a), level = l2;
        }
        const float lv = level / 255.0f;
        g.setColour(juce::Colour(0xff1a0000));
        g.fillEllipse(lr.expanded(0.25f * s));
        g.setColour(col.withMultipliedBrightness(0.18f + 0.82f * lv).withMultipliedSaturation(0.6f + 0.4f * lv));
        g.fillEllipse(lr);
        if (lv > 0) {
            g.setColour(col.withAlpha(0.35f * lv));
            g.fillEllipse(lr.expanded(d * 0.6f));
            g.setColour(juce::Colours::white.withAlpha(0.5f * lv));
            g.fillEllipse(lr.reduced(d * 0.3f).translated(-d * 0.1f, -d * 0.1f));
        }
    }
    PanelView& v_;
    const E& e_;
    std::vector<const E*> leds_;
    bool mouse_ = false, latched_ = false;
};

// ---- a knob: a host parameter or a panel input ----
class Knob : public juce::Slider {
public:
    Knob(PanelView& v, const E& e) : juce::Slider(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox), v_(v), e_(e) {
        setRotaryParameters(dialStart(e) + juce::MathConstants<float>::twoPi, dialStart(e) + juce::MathConstants<float>::twoPi + dialSpan(e), true);
        setMouseDragSensitivity(220);
        getProperties().set("cap", int(e.colour));
        getProperties().set("spun", (e.style & E::PotSpun) != 0);
        auto& proc = v.processor();
        if (!e.param.empty()) {
            if (auto* prm = dynamic_cast<juce::RangedAudioParameter*>(proc.params.getParameter(e.param))) {
                attachment_ = std::make_unique<juce::SliderParameterAttachment>(*prm, *this);
                setTooltip(prm->getName(64));
            }
        } else {
            for (auto& in : v.layout().inputs)
                if (in.id == e.id) {
                    setRange(in.min, in.max, 0.0);
                    setDoubleClickReturnValue(true, in.def);
                    setTooltip(in.name);
                }
            setValue(proc.host().panel_input_value(e.id), juce::dontSendNotification);
            onValueChange = [this] { v_.processor().host().panel_input(e_.id, float(getValue())); };
        }
    }

private:
    PanelView& v_;
    const E& e_;
    std::unique_ptr<juce::SliderParameterAttachment> attachment_;
};

// ---- a toggle switch: a Bool host parameter, a panel input, or drawn only ----
// ---- a slide pot: a dark slot and a black cap with grip ridges; drags from where the cap is ----
class FaderLook : public juce::LookAndFeel_V4 {
public:
    void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float, float, juce::Slider::SliderStyle st,
                          juce::Slider& sl) override {
        if (bool(sl.getProperties()["baked"])) return;   // the baked panel draws it
        const bool vert = st == juce::Slider::LinearVertical;
        const auto r = juce::Rectangle<float>(float(x), float(y), float(w), float(h));
        const float shortSide = vert ? r.getWidth() : r.getHeight();
        const float capLen = shortSide * 0.75f, slot = std::max(1.0f, shortSide * 0.09f);
        // the slot, over the travel of the cap's centre (x/y/w/h: the component less half a cap at each end)
        g.setColour(juce::Colour(0xff050505));
        if (vert) g.fillRoundedRectangle(r.getCentreX() - slot / 2, r.getY() - capLen * 0.2f, slot, r.getHeight() + capLen * 0.4f, slot / 2);
        else g.fillRoundedRectangle(r.getX() - capLen * 0.2f, r.getCentreY() - slot / 2, r.getWidth() + capLen * 0.4f, slot, slot / 2);
        // the cap (JUCE gives pos in pixels along the slider)
        juce::Rectangle<float> cap = vert ? juce::Rectangle<float>(r.getWidth(), capLen).withCentre({r.getCentreX(), pos})
                                          : juce::Rectangle<float>(capLen, r.getHeight()).withCentre({pos, r.getCentreY()});
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.fillRoundedRectangle(cap.translated(0, shortSide * 0.06f), shortSide * 0.06f);
        juce::ColourGradient cg(juce::Colour(0xff3a3a3a), cap.getX(), cap.getY(), juce::Colour(0xff101010), cap.getX(), cap.getBottom(), false);
        g.setGradientFill(cg);
        g.fillRoundedRectangle(cap, shortSide * 0.06f);
        g.setColour(juce::Colour(0xff4a4a4a));
        g.drawRoundedRectangle(cap, shortSide * 0.06f, std::max(0.5f, shortSide * 0.015f));
        g.setColour(juce::Colour(0xff050505).withAlpha(0.8f));   // grip ridges across the cap
        for (int i = -2; i <= 2; i++) {
            const float t = float(i) * capLen * 0.12f;
            if (vert) g.drawLine(cap.getX() + 1, cap.getCentreY() + t, cap.getRight() - 1, cap.getCentreY() + t, std::max(0.5f, capLen * 0.03f));
            else g.drawLine(cap.getCentreX() + t, cap.getY() + 1, cap.getCentreX() + t, cap.getBottom() - 1, std::max(0.5f, capLen * 0.03f));
        }
    }
    // the cap's centre stops half a cap from each end of the element
    int getSliderThumbRadius(juce::Slider& sl) override {
        return int(std::lround(std::min(sl.getWidth(), sl.getHeight()) * 0.75f * 0.5f));
    }
};

class Fader : public juce::Slider {
public:
    Fader(PanelView& v, const E& e)
        : juce::Slider(e.h > e.w ? juce::Slider::LinearVertical : juce::Slider::LinearHorizontal, juce::Slider::NoTextBox), v_(v), e_(e) {
        setSliderSnapsToMousePosition(false);
        auto& proc = v.processor();
        if (!e.param.empty()) {
            if (auto* prm = dynamic_cast<juce::RangedAudioParameter*>(proc.params.getParameter(e.param))) {
                attachment_ = std::make_unique<juce::SliderParameterAttachment>(*prm, *this);
                setTooltip(prm->getName(64));
            }
        } else {
            for (auto& in : v.layout().inputs)
                if (in.id == e.id) {
                    setRange(in.min, in.max, 0.0);
                    setDoubleClickReturnValue(true, in.def);
                    setTooltip(in.name);
                }
            setValue(proc.host().panel_input_value(e.id), juce::dontSendNotification);
            onValueChange = [this] { v_.processor().host().panel_input(e_.id, float(getValue())); };
        }
    }
private:
    PanelView& v_;
    const E& e_;
    std::unique_ptr<juce::SliderParameterAttachment> attachment_;
};

class Toggle : public juce::Component, public juce::SettableTooltipClient {
public:
    Toggle(PanelView& v, const E& e) : v_(v), e_(e) {
        auto& proc = v.processor();
        if (!e.param.empty()) {
            if (auto* prm = proc.params.getParameter(e.param)) {
                attachment_ = std::make_unique<juce::ParameterAttachment>(*prm, [this](float x) {
                    on_ = x > 0.5f;
                    repaint();
                    v_.partChanged();
                });
                attachment_->sendInitialUpdate();
                setTooltip(prm->getName(64));
            }
        } else if (e.id >= 0) {
            on_ = proc.host().panel_input_value(e.id) > 0.5f;
        } else {
            on_ = e.style == 1 || e.style == 4;   // not emulated: shown in its normal position
            setMouseCursor(juce::MouseCursor::NormalCursor);
        }
        if (e.id >= 0 || attachment_) setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    void mouseDown(const juce::MouseEvent&) override {
        if (attachment_) {
            attachment_->setValueAsCompleteGesture(on_ ? 0.0f : 1.0f);
        } else if (e_.id >= 0) {
            on_ = !on_;
            v_.processor().host().panel_input(e_.id, on_ ? 1.0f : 0.0f);
            repaint();
            v_.partChanged();
        }
    }
    bool isOn() const { return on_; }
    void paint(juce::Graphics& g) override {
        if (v_.bakedFinish()) return;   // the baked panel draws it
        const float s = v_.pxPerMm();
        auto r = getLocalBounds().toFloat();
        const auto c = r.getCentre();
        if (e_.style == 2 || e_.style == 3) {   // a slide switch: a dark slot, the ribbed slider at one end
            const bool left = on_ == (e_.style == 2);
            g.setColour(juce::Colour(0xff050505));
            g.fillRoundedRectangle(r, 0.3f * s);
            g.setColour(juce::Colour(0xff34363a));
            g.drawRoundedRectangle(r.reduced(0.3f), 0.3f * s, std::max(0.6f, 0.12f * s));
            const float sw = r.getWidth() * 0.52f;
            const auto k = juce::Rectangle<float>(sw, r.getHeight() * 0.9f).withCentre({left ? r.getX() + sw / 2 : r.getRight() - sw / 2, c.y});
            juce::ColourGradient kg(juce::Colour(0xff4a4b4e), 0, k.getY(), juce::Colour(0xff17181a), 0, k.getBottom(), false);
            g.setGradientFill(kg);
            g.fillRoundedRectangle(k, 0.25f * s);
            for (int i = 1; i < 7; i++) {   // the ribs
                const float x = k.getX() + k.getWidth() * float(i) / 7.0f;
                g.setColour(juce::Colour(0xff0a0a0b));
                g.drawLine(x, k.getY() + k.getHeight() * 0.15f, x, k.getBottom() - k.getHeight() * 0.15f, std::max(0.7f, 0.12f * s));
                g.setColour(juce::Colour(0xff5c5d60).withAlpha(0.7f));
                g.drawLine(x + std::max(0.7f, 0.12f * s), k.getY() + k.getHeight() * 0.15f, x + std::max(0.7f, 0.12f * s),
                           k.getBottom() - k.getHeight() * 0.15f, std::max(0.5f, 0.06f * s));
            }
            return;
        }
        // a sideways toggle (styles 4, 5) is the upright one turned a quarter clockwise: its up is right
        const bool side = e_.style >= 4, up = on_ == (e_.style == 1 || e_.style == 4);
        if (side) g.addTransform(juce::AffineTransform::rotation(juce::MathConstants<float>::halfPi, c.x, c.y));
        // the nut and bushing (sized from the element: about 0.6 and 0.37 of its short side)
        const float W = (side ? e_.h : e_.w) * s;
        juce::ColourGradient ng(juce::Colour(0xffc8c8c4), c.x - W * 0.3f, c.y - W * 0.3f, juce::Colour(0xff5a5a58), c.x + W * 0.3f, c.y + W * 0.3f, false);
        g.setGradientFill(ng);
        g.fillEllipse(juce::Rectangle<float>(W * 0.6f, W * 0.6f).withCentre(c));
        g.setColour(juce::Colour(0xff3a3a38));
        g.fillEllipse(juce::Rectangle<float>(W * 0.37f, W * 0.37f).withCentre(c));
        // the bat lever, seen nearly end-on: a short chrome stub up or down
        const float len = (side ? e_.w : e_.h) * 0.4f * s, wid = W * 0.24f;
        auto lever = juce::Rectangle<float>(wid, len).withCentre({c.x, up ? c.y - len * 0.45f : c.y + len * 0.45f});
        juce::ColourGradient cg(juce::Colour(0xfff0f0ee), lever.getX(), 0, juce::Colour(0xff7a7a78), lever.getRight(), 0, false);
        g.setGradientFill(cg);
        g.fillRoundedRectangle(lever, wid * 0.45f);
        g.setColour(juce::Colour(0xfff8f8f6));
        g.fillEllipse(juce::Rectangle<float>(wid * 1.25f, wid * 1.25f).withCentre({c.x, up ? lever.getY() + wid * 0.5f : lever.getBottom() - wid * 0.5f}));
    }

private:
    PanelView& v_;
    const E& e_;
    bool on_ = false;
    std::unique_ptr<juce::ParameterAttachment> attachment_;
};

// ---- an endless encoder: a detent is a press of key id (counter-clockwise) or id + 1; a click
// without turning pushes it (id + 2) when it can be pushed ----
class EncoderKnob : public juce::Component, public juce::SettableTooltipClient {
public:
    EncoderKnob(PanelView& v, const E& e) : v_(v), e_(e) {
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        setTooltip(juce::String::fromUTF8(e.text.c_str()) + ((e.style & E::EncoderPush) ? ": drag or scroll to turn, click to push" : ": drag or scroll to turn"));
    }
    void mouseDown(const juce::MouseEvent&) override {
        v_.grabKeyboardFocus();
        turned_ = false;
        acc_ = 0;
    }
    void mouseDrag(const juce::MouseEvent& ev) override {
        const float px = float(-ev.getDistanceFromDragStartY()) - acc_ * kPxPerDetent;
        if (std::abs(px) < kPxPerDetent) return;
        const int n = int(px / kPxPerDetent);
        acc_ += float(n);
        turned_ = true;
        turn(n);
    }
    void mouseUp(const juce::MouseEvent& ev) override {
        if (!turned_ && (e_.style & E::EncoderPush) && ev.getDistanceFromDragStart() < 4) {
            v_.press(e_.id + 2, true);
            v_.press(e_.id + 2, false);
        }
    }
    // A wheel's notch is one detent, as a detented knob's click; a trackpad's smooth scroll turns by
    // the pixels it reports (JUCE gives them as deltaY 0.5/256 each on macOS) at the drag's rate.
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) override {
        const float d = w.isReversed ? -w.deltaY : w.deltaY;
        if (!w.isSmooth) {
            if (d != 0.0f) turn(d > 0 ? 1 : -1);
            return;
        }
        wheel_ += d * (256.0f / 0.5f) / kPxPerDetent;
        const int n = int(wheel_);
        wheel_ -= float(n);
        turn(n);
    }
    int position() const { return pos_; }   // detents turned, clockwise
    void paint(juce::Graphics& g) override {
        if (v_.bakedFinish()) return;   // the baked panel draws it
        auto r = getLocalBounds().toFloat().reduced(1.0f);
        const float d = std::min(r.getWidth(), r.getHeight()) / 1.1f;   // room for the shadow under it
        r = r.withSizeKeepingCentre(d, d);
        const auto c = r.getCentre();
        const auto col = argb(e_.colour, 0xff1c1c1c);
        const float ang = float(pos_) * juce::MathConstants<float>::twoPi / 24.0f;   // drawn with 24 detents a turn
        if (e_.style & E::EncoderSpun) {   // a spun-aluminium cap on a dark knurled skirt; the knurling shows the turn
            g.setColour(juce::Colours::black.withAlpha(0.5f));
            g.fillEllipse(r.translated(0.0f, d * 0.035f));
            juce::ColourGradient body(juce::Colour(0xff2e2e2e), c.x, r.getY(), juce::Colour(0xff0a0a0a), c.x, r.getBottom(), false);
            g.setGradientFill(body);
            g.fillEllipse(r);
            g.setColour(juce::Colour(0xff585858).withAlpha(0.6f));
            for (int i = 0; i < 120; i++) {
                const float a = float(i) * juce::MathConstants<float>::twoPi / 120.0f + ang;
                g.drawLine(c.x + std::sin(a) * d * 0.47f, c.y - std::cos(a) * d * 0.47f, c.x + std::sin(a) * d * 0.497f, c.y - std::cos(a) * d * 0.497f,
                           std::max(0.5f, d * 0.006f));
            }
            drawSpunCap(g, r.reduced(d * 0.028f));
            return;
        }
        if (e_.style & E::EncoderFlat) {   // a smooth flat cap on a ribbed skirt; the ribs show the turn
            g.setColour(juce::Colours::black.withAlpha(0.5f));
            g.fillEllipse(r.translated(0.0f, d * 0.035f));
            juce::ColourGradient body(juce::Colour(0xff2c2a2c), c.x, r.getY(), juce::Colour(0xff121112), c.x, r.getBottom(), false);
            g.setGradientFill(body);
            g.fillEllipse(r);
            for (int i = 0; i < 20; i++) {   // grip ribs: a dark groove with a lit edge
                const float a = float(i) * juce::MathConstants<float>::twoPi / 20.0f + ang;
                const float sa = std::sin(a), ca = -std::cos(a), sb = std::sin(a + 0.05f), cb = -std::cos(a + 0.05f);
                g.setColour(juce::Colours::black.withAlpha(0.55f));
                g.drawLine(c.x + sa * d * 0.39f, c.y + ca * d * 0.39f, c.x + sa * d * 0.495f, c.y + ca * d * 0.495f, std::max(0.6f, d * 0.02f));
                g.setColour(juce::Colours::white.withAlpha(0.06f));
                g.drawLine(c.x + sb * d * 0.39f, c.y + cb * d * 0.39f, c.x + sb * d * 0.495f, c.y + cb * d * 0.495f, std::max(0.5f, d * 0.012f));
            }
            const auto top = r.reduced(d * 0.11f);
            g.setColour(juce::Colours::black.withAlpha(0.5f));
            g.fillEllipse(top.expanded(d * 0.012f).translated(0.0f, d * 0.012f));
            juce::ColourGradient cg(col.brighter(0.1f), top.getX(), top.getY(), col.darker(0.2f), top.getRight(), top.getBottom(), false);
            g.setGradientFill(cg);
            g.fillEllipse(top);
            g.setColour(juce::Colours::white.withAlpha(0.1f));   // the cap's edge catches the light
            g.drawEllipse(top.reduced(d * 0.006f), std::max(0.6f, d * 0.01f));
            return;
        }
        if (e_.style & E::EncoderDimple) {   // a smooth dome, its finger dimple going round as it turns
            g.setColour(juce::Colours::black.withAlpha(0.5f));
            g.fillEllipse(r.translated(0.0f, d * 0.03f));
            juce::ColourGradient rim(col.brighter(0.7f), r.getX(), r.getY(), col.darker(0.6f), r.getRight(), r.getBottom(), false);
            g.setGradientFill(rim);
            g.fillEllipse(r);
            const auto top = r.reduced(d * 0.045f);
            juce::ColourGradient dome(col.brighter(0.15f), c.x, top.getY(), col.darker(0.45f), c.x, top.getBottom(), false);
            g.setGradientFill(dome);
            g.fillEllipse(top);
            const float a = ang - juce::MathConstants<float>::pi * 0.58f;   // at rest left of centre, a little low
            const juce::Point<float> dc(c.x + std::sin(a) * d * 0.21f, c.y - std::cos(a) * d * 0.21f);
            const auto dim = juce::Rectangle<float>(d * 0.38f, d * 0.38f).withCentre(dc);
            juce::ColourGradient dg(col.darker(0.8f), dc.x, dim.getY(), col.brighter(0.4f), dc.x, dim.getBottom(), false);   // concave
            g.setGradientFill(dg);
            g.fillEllipse(dim);
            g.setColour(juce::Colours::white.withAlpha(0.07f));
            g.drawEllipse(dim, std::max(0.6f, d * 0.008f));
            return;
        }
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.fillEllipse(r.translated(0.0f, d * 0.05f));
        juce::ColourGradient body(col.brighter(0.25f), c.x, r.getY(), col.darker(0.5f), c.x, r.getBottom(), false);
        g.setGradientFill(body);
        g.fillEllipse(r);
        g.setColour(juce::Colours::black.withAlpha(0.35f));
        for (int i = 0; i < 36; i++) {
            const float a = float(i) * juce::MathConstants<float>::twoPi / 36.0f + ang;
            g.drawLine(c.x + std::sin(a) * d * 0.43f, c.y - std::cos(a) * d * 0.43f, c.x + std::sin(a) * d * 0.49f, c.y - std::cos(a) * d * 0.49f,
                       std::max(0.6f, d * 0.015f));
        }
        g.setColour(juce::Colour(0xffe8e8e4));
        g.drawLine(c.x + std::sin(ang) * d * 0.18f, c.y - std::cos(ang) * d * 0.18f, c.x + std::sin(ang) * d * 0.38f, c.y - std::cos(ang) * d * 0.38f,
                   std::max(1.0f, d * 0.05f));
    }

private:
    static constexpr float kPxPerDetent = 8.0f;
    void turn(int n) {
        for (int i = 0; i < std::abs(n); i++) {
            const int id = e_.id + (n > 0 ? 1 : 0);
            v_.press(id, true);
            v_.press(id, false);
        }
        pos_ += n;
        repaint();
        v_.partChanged();
    }
    PanelView& v_;
    const E& e_;
    bool turned_ = false;
    float acc_ = 0, wheel_ = 0;
    int pos_ = 0;
};

}  // namespace

PanelView::PanelView(Processor& p) : proc_(p), layout_(p.info().panel) {
    setWantsKeyboardFocus(true);
    setOpaque(true);
    baked_ = juce::SystemStats::getEnvironmentVariable("KIT_PANEL", "baked") != "classic";
    // KIT_LIGHT tries another light on the baked panel, e.g. "soft=0.9 elevation=40 ambient=0.32": any of
    // elevation, azimuth (degrees), soft, ambient, direct, ao (mm); see PanelBaker::Light
    if (baked_) {
        auto l = baker_.light();
        for (auto& kv : juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("KIT_LIGHT", {}), " ,;", "")) {
            const auto k = kv.upToFirstOccurrenceOf("=", false, false).trim();
            const float v = kv.fromFirstOccurrenceOf("=", false, false).getFloatValue();
            if (k == "elevation") l.elevation = v;
            else if (k == "azimuth") l.azimuth = v;
            else if (k == "soft") l.soft = v;
            else if (k == "ambient") l.ambient = v;
            else if (k == "direct") l.direct = v;
            else if (k == "ao") l.aoMm = v;
        }
        baker_.setLight(l);
    }
    knobLook_ = std::make_unique<KnobLook>();
    faderLook_ = std::make_unique<FaderLook>();
    ledInKey_.assign(layout_.elements.size(), false);
    art_.resize(layout_.elements.size());
    for (size_t i = 0; i < layout_.elements.size(); i++)
        if (layout_.elements[i].kind == E::Path) art_[i] = juce::Drawable::parseSVGPath(juce::String(layout_.elements[i].text));
    for (size_t i = 0; i < layout_.elements.size(); i++) {
        const E& e = layout_.elements[i];
        std::unique_ptr<juce::Component> c;
        if (e.kind == E::Key) {
            std::vector<const E*> leds;   // the LEDs whose centres are on this key
            for (size_t j = 0; j < layout_.elements.size(); j++) {
                const E& l = layout_.elements[j];
                const float cx = l.x + l.w / 2, cy = l.y + l.h / 2;
                if (l.kind == E::Led && cx > e.x && cx < e.x + e.w && cy > e.y && cy < e.y + e.h) {
                    leds.push_back(&l);
                    ledInKey_[j] = true;
                }
            }
            c = std::make_unique<KeyCap>(*this, e, std::move(leds));
        } else if (e.kind == E::Pot) {
            auto k = std::make_unique<Knob>(*this, e);
            k->setLookAndFeel(knobLook_.get());
            k->getProperties().set("baked", baked_);
            k->addListener(this);
            c = std::move(k);
        } else if (e.kind == E::Fader) {
            auto k = std::make_unique<Fader>(*this, e);
            k->setLookAndFeel(faderLook_.get());
            k->getProperties().set("baked", baked_);
            k->addListener(this);
            c = std::move(k);
        } else if (e.kind == E::Switch) {
            c = std::make_unique<Toggle>(*this, e);
        } else if (e.kind == E::Encoder) {
            c = std::make_unique<EncoderKnob>(*this, e);
        }
        if (c) {
            c->getProperties().set("element", int(i));
            addAndMakeVisible(*c);
            controls_.push_back(std::move(c));
        }
    }
    refresh();
}

PanelView::~PanelView() {
    releaseAll();
    for (auto& c : controls_)
        if (auto* k = dynamic_cast<juce::Slider*>(c.get())) {
            k->removeListener(this);
            k->setLookAndFeel(nullptr);
        }
}

void PanelView::resized() {
    for (auto& c : controls_) {
        const E& e = layout_.elements[size_t(int(c->getProperties()["element"]))];
        c->setBounds(mm(e.x, e.y, e.w, e.h).getSmallestIntegerContainer());
    }
}

juce::Font PanelView::legendFont(float capMm, int code, float tracking) const {
    // code: kit::lettering(face, weight); 0 = the layout's printed lettering. The em is set as a point height
    // (not JUCE's ascent + descent height) so capMm is the face's cap height, as the web page draws it. The panels
    // were lettered without ligatures (the RMX16's "o/flo" and "filter": separate f, l and i).
    if (code == 0) code = lettering(layout_.legend_face, layout_.legend_weight);
    const Cut& c = cutFor(code);
    const float em = capMm * pxPerMm() / c.cap;
    juce::Font f(juce::FontOptions(typeface(c)).withPointHeight(em).withFeatureDisabled(juce::FontFeatureTag("liga")));
    if (const float t = layout_.legend_tracking + tracking; t != 0.0f) f.setExtraKerningFactor(t * em / f.getHeight());
    return f;
}

juce::Font PanelView::keyFont(float capMm, int code) const {
    if (code == 0) code = layout_.key_lettering != 0 ? layout_.key_lettering : lettering(layout_.legend_face, 500);
    return legendFont(capMm, code);
}

void PanelView::press(int keyId, bool down) {
    auto it = std::find(down_.begin(), down_.end(), keyId);
    if (down == (it != down_.end())) return;
    if (down) down_.push_back(keyId);
    else down_.erase(it);
    proc_.host().panel_key(keyId, down);
    repaint();
    partChanged();
}

void PanelView::releaseAll() {
    for (int id : down_) proc_.host().panel_key(id, false);
    down_.clear();
    keyboard_.clear();
    for (auto& c : controls_)
        if (auto* k = dynamic_cast<KeyCap*>(c.get())) k->unlatch();
}

bool PanelView::holds(int keyId) const { return std::find(down_.begin(), down_.end(), keyId) != down_.end(); }

bool PanelView::lockedIn(int keyId) const {
    return std::find(state_.locked.begin(), state_.locked.end(), keyId) != state_.locked.end();
}

bool PanelView::driverHolds(int keyId) const {
    return std::find(state_.held.begin(), state_.held.end(), keyId) != state_.held.end();
}

uint8_t PanelView::ledLevel(int ledId) const {
    if (!state_.valid || ledId < 0 || ledId >= int(state_.leds.size())) return 0;
    return state_.leds[size_t(ledId)];
}

void PanelView::refresh() {
    PanelState s = proc_.host().panel();
    const bool same = s.valid == state_.valid && s.digits == state_.digits && s.leds == state_.leds && s.alpha == state_.alpha &&
                      s.held == state_.held && s.locked == state_.locked && s.pixels == state_.pixels;
    const bool parts = s.held != state_.held || s.locked != state_.locked;
    state_ = std::move(s);
    if (!same) repaint();
    if (parts) partChanged();
}

void PanelView::focusLost(FocusChangeType) {
    for (auto& k : keyboard_) press(k.second, false);
    keyboard_.clear();
}

void PanelView::visibilityChanged() {
    if (!isVisible()) releaseAll();
}

bool PanelView::keyPressed(const juce::KeyPress& k) {
    const int kc = k.getKeyCode();
    const juce::juce_wchar ch = k.getTextCharacter();
    for (auto& e : layout_.elements) {
        if (e.kind != E::Key || e.hotkey.empty()) continue;
        bool hit = false;
        if (e.hotkey == "UP") hit = kc == juce::KeyPress::upKey;
        else if (e.hotkey == "DOWN") hit = kc == juce::KeyPress::downKey;
        else
            for (char t : e.hotkey) {
                if (t == '\r') hit = hit || kc == juce::KeyPress::returnKey;
                else hit = hit || (ch != 0 && juce::CharacterFunctions::toLowerCase(ch) == juce::juce_wchar(t)) ||
                           (kc < 128 && juce::CharacterFunctions::toLowerCase(juce::juce_wchar(kc)) == juce::juce_wchar(t));
            }
        if (!hit) continue;
        for (auto& h : keyboard_)
            if (h.first == kc) return true;   // auto-repeat
        keyboard_.push_back({kc, e.id});
        press(e.id, true);
        return true;
    }
    return false;
}

bool PanelView::keyStateChanged(bool) {
    for (size_t i = 0; i < keyboard_.size();) {
        if (!juce::KeyPress::isKeyCurrentlyDown(keyboard_[i].first)) {
            const int id = keyboard_[i].second;
            keyboard_.erase(keyboard_.begin() + long(i));
            bool still = false;   // another computer key may hold the same panel key
            for (auto& h : keyboard_) still = still || h.second == id;
            if (!still) press(id, false);
        } else {
            i++;
        }
    }
    return false;
}

// ---- painting ----

bool PanelView::paintPrinted(juce::Graphics& g, size_t i) {
    const float s = pxPerMm();
    const auto ink = juce::Colour(layout_.ink);
    const E& e = layout_.elements[i];
    const auto r = mm(e.x, e.y, e.w, e.h);
    switch (e.kind) {
    case E::Frame:
        if (e.style == 1 || e.style == 2) {   // a filled plate; size = its corner radius in mm (default 0.5)
            const auto col = argb(e.colour, 0xffb0b0b0);
            const float rad = (e.size > 0 ? e.size : 0.5f) * s;
            if (e.style == 2 && !baked_) {   // set into the face: the baked finish lights the step, flat ones draw its shadowed rim
                g.setColour(col.withMultipliedBrightness(0.75f));
                g.fillRoundedRectangle(r.expanded(0.4f * s), rad + 0.3f * s);
            }
            g.setColour(col);
            g.fillRoundedRectangle(r, rad);
        } else if (e.text.empty()) {
            g.setColour(ink.withAlpha(0.9f));
            g.drawRoundedRectangle(r, 0.4f * s, std::max(1.0f, 0.32f * s));
        } else {   // the caption sits in a gap in the top edge
            auto f = legendFont(e.size > 0 ? e.size : 2.1f, e.font, e.tracking);
            const auto cap = juce::String::fromUTF8(e.text.c_str());
            const float tw = juce::GlyphArrangement::getStringWidth(f, cap) + 1.6f * s;
            const float rad = 0.8f * s, cx = r.getCentreX();
            juce::Path p;
            p.startNewSubPath(cx + tw / 2, r.getY());
            p.lineTo(r.getRight() - rad, r.getY());
            p.quadraticTo(r.getRight(), r.getY(), r.getRight(), r.getY() + rad);
            p.lineTo(r.getRight(), r.getBottom() - rad);
            p.quadraticTo(r.getRight(), r.getBottom(), r.getRight() - rad, r.getBottom());
            p.lineTo(r.getX() + rad, r.getBottom());
            p.quadraticTo(r.getX(), r.getBottom(), r.getX(), r.getBottom() - rad);
            p.lineTo(r.getX(), r.getY() + rad);
            p.quadraticTo(r.getX(), r.getY(), r.getX() + rad, r.getY());
            p.lineTo(cx - tw / 2, r.getY());
            const auto col = argb(e.colour, layout_.ink).withAlpha(0.85f);
            g.setColour(col);
            g.strokePath(p, juce::PathStrokeType(std::max(1.0f, 0.25f * s)));
            g.setFont(f);
            g.drawText(cap, juce::Rectangle<float>(tw, f.getHeight()).withCentre({cx, r.getY()}), juce::Justification::centred, false);
        }
        break;
    case E::Path:
        g.setColour(argb(e.colour, layout_.ink));
        g.fillPath(art_[i], juce::AffineTransform::scale(s));
        break;
    case E::Text: {
        const auto col = argb(e.colour, layout_.ink);
        g.setColour(col);
        auto f = legendFont(e.size > 0 ? e.size : 2.1f, e.font, e.tracking);
        g.setFont(f);
        const float h = f.getHeight();
        const float w = 400.0f * s;
        juce::Rectangle<float> tr;
        juce::Justification j = juce::Justification::centred;
        if (e.style == E::Left) tr = {e.x * s, e.y * s - h / 2, w, h}, j = juce::Justification::centredLeft;
        else if (e.style == E::Right) tr = {e.x * s - w, e.y * s - h / 2, w, h}, j = juce::Justification::centredRight;
        else tr = {e.x * s - w / 2, e.y * s - h / 2, w, h};
        g.drawText(juce::String::fromUTF8(e.text.c_str()), tr, j, false);
        break;
    }
    default: return false;
    }
    return true;
}

void PanelView::paintCaps(juce::Graphics& g) {
    const float s = pxPerMm();
    for (const E& e : layout_.elements) {
        if (e.kind != E::Key || e.text.empty()) continue;
        const bool printed = e.style == E::Printed;
        const auto r = mm(e.x, e.y, e.w, e.h).reduced(printed ? 0.0f : 0.25f * s);
        g.setColour(e.style == E::ColourSquare ? juce::Colour(0xff151515) : argb(e.colour, 0xff151515));
        g.setFont(keyFont(e.size > 0 ? e.size : e.h * (e.style == E::KeypadCream ? 0.58f : 0.35f), e.font));
        g.drawText(juce::String::fromUTF8(e.text.c_str()), r, juce::Justification::centred, false);
    }
}

// The printed artwork and the key legends drawn at the physical scale w x h, then the baker lights it all.
void PanelView::rebake(int w, int h) {
    const float sc = float(w) / float(std::max(1, getWidth()));
    juce::Image print(juce::Image::ARGB, w, h, true), caps(juce::Image::ARGB, w, h, true);
    {
        juce::Graphics pg(print);
        pg.addTransform(juce::AffineTransform::scale(sc));
        for (size_t i = 0; i < layout_.elements.size(); i++) {
            if (!paintPrinted(pg, i) && layout_.elements[i].kind == E::Pot) paintDial(pg, layout_.elements[i]);
        }
    }
    {
        juce::Graphics cg(caps);
        cg.addTransform(juce::AffineTransform::scale(sc));
        paintCaps(cg);
    }
    auto pixels = [&](const juce::Image& img) {   // JUCE's ARGB: premultiplied 0xAARRGGBB words
        std::vector<uint32_t> v(size_t(w) * size_t(h));
        const juce::Image::BitmapData bd(img, juce::Image::BitmapData::readOnly);
        for (int y = 0; y < h; y++) {
            const auto* line = bd.getLinePointer(y);
            for (int x = 0; x < w; x++) v[size_t(y) * size_t(w) + size_t(x)] = reinterpret_cast<const juce::PixelARGB*>(line + x * bd.pixelStride)->getNativeARGB();
        }
        return v;
    };
    const auto pp = pixels(print), cp = pixels(caps);
    baker_.bake(layout_, w, h, pp.data(), cp.data());
    bakedImg_ = juce::Image(juce::Image::ARGB, w, h, false);
    {
        juce::Image::BitmapData bd(bakedImg_, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                reinterpret_cast<juce::PixelARGB*>(bd.getLinePointer(y) + x * bd.pixelStride)->setARGB(0xff, uint8_t(baker_.pixels()[size_t(y) * size_t(w) + size_t(x)] >> 16),
                                                                                                  uint8_t(baker_.pixels()[size_t(y) * size_t(w) + size_t(x)] >> 8),
                                                                                                  uint8_t(baker_.pixels()[size_t(y) * size_t(w) + size_t(x)]));
    }
    syncParts();
}

PanelBaker::Rect PanelView::syncParts() {
    if (!baker_.baked()) return {};
    for (auto& c : controls_) {
        const int i = int(c->getProperties()["element"]);
        const E& e = layout_.elements[size_t(i)];
        float v = 0;
        if (dynamic_cast<KeyCap*>(c.get())) v = holds(e.id) || lockedIn(e.id) || driverHolds(e.id) ? 1.0f : 0.0f;
        else if (auto* t = dynamic_cast<Toggle*>(c.get())) v = t->isOn() ? 1.0f : 0.0f;
        else if (auto* en = dynamic_cast<EncoderKnob*>(c.get())) v = float(en->position()) / 24.0f;
        else if (auto* sl = dynamic_cast<juce::Slider*>(c.get())) v = float(sl->valueToProportionOfLength(sl->getValue()));
        baker_.set(i, v);
    }
    const auto r = baker_.update();
    if (r.empty() || !bakedImg_.isValid()) return r;
    juce::Image::BitmapData bd(bakedImg_, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, juce::Image::BitmapData::writeOnly);
    const int W = baker_.width();
    for (int y = r.y0; y < r.y1; y++)
        for (int x = r.x0; x < r.x1; x++) {
            const uint32_t p = baker_.pixels()[size_t(y) * size_t(W) + size_t(x)];
            reinterpret_cast<juce::PixelARGB*>(bd.getLinePointer(y - r.y0) + (x - r.x0) * bd.pixelStride)->setARGB(0xff, uint8_t(p >> 16), uint8_t(p >> 8), uint8_t(p));
        }
    return r;
}

void PanelView::partChanged() {
    if (!baked_) return;
    const auto r = syncParts();
    if (r.empty() || baker_.width() <= 0) return;
    const float k = float(getWidth()) / float(baker_.width());
    repaint(juce::Rectangle<float>(float(r.x0) * k, float(r.y0) * k, float(r.x1 - r.x0) * k, float(r.y1 - r.y0) * k).getSmallestIntegerContainer().expanded(1));
}

void PanelView::paint(juce::Graphics& g) {
    const float s = pxPerMm();
    if (baked_) {
        const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
        const int w = juce::roundToInt(float(getWidth()) * scale), h = juce::roundToInt(float(getHeight()) * scale);
        if (w > 0 && h > 0 && (!baker_.baked() || w != baker_.width() || h != baker_.height())) rebake(w, h);
        g.drawImageTransformed(bakedImg_, juce::AffineTransform::scale(float(getWidth()) / float(std::max(1, bakedImg_.getWidth()))));
        for (size_t i = 0; i < layout_.elements.size(); i++) {   // the live parts
            const E& e = layout_.elements[i];
            if (e.kind == E::Led && !ledInKey_[i]) {
                uint8_t level = ledLevel(e.id);
                auto col = argb(e.colour, 0xffff2a1a);
                if (e.colour2 != 0 && e.id >= 0)
                    if (const uint8_t l2 = ledLevel(e.id + 1); l2 > level) col = argb(e.colour2, 0xff3fbf4a), level = l2;
                const auto r = mm(e.x, e.y, e.w, e.h);
                paintLit(g, e.style == E::LedBar ? r : r.withHeight(r.getWidth()), col, level / 255.0f, e.style == E::LedBar);
            } else if (e.kind == E::Digit) {
                uint8_t segs = 0;
                if (state_.valid && e.id >= 0 && e.id < int(state_.digits.size())) segs = state_.digits[size_t(e.id)];
                paintDigit(g, e, segs);
            } else if (e.kind == E::Alpha) {
                paintAlpha(g, e);
            } else if (e.kind == E::Pixels) {
                paintPixels(g, e, false);
            }
        }
        if (!state_.valid) {
            g.setColour(juce::Colours::white.withAlpha(0.55f));
            g.setFont(juce::FontOptions(14.0f));
            g.drawText(proc_.host().has_machine() ? "the firmware has stopped" : "no machine: load the ROMs", getLocalBounds().removeFromBottom(int(10 * s)),
                       juce::Justification::centred);
        }
        return;
    }
    g.fillAll(juce::Colour(0xff0a0a0a));
    auto face = getLocalBounds().toFloat();
    juce::ColourGradient fg(juce::Colour(layout_.face).brighter(0.08f), 0, 0, juce::Colour(layout_.face).darker(0.2f), 0, face.getBottom(), false);
    g.setGradientFill(fg);
    g.fillRoundedRectangle(face, 0.8f * s);

    for (size_t i = 0; i < layout_.elements.size(); i++) {
        const E& e = layout_.elements[i];
        const auto r = mm(e.x, e.y, e.w, e.h);
        switch (e.kind) {
        case E::Hole:
            if (e.style == 0) {
                g.setColour(juce::Colour(0xff050505));
                g.fillRoundedRectangle(r, r.getHeight() / 2);
                g.setColour(juce::Colour(0xff3a3a3a));
                g.drawRoundedRectangle(r, r.getHeight() / 2, std::max(0.8f, 0.2f * s));
            } else {
                juce::ColourGradient sg(juce::Colour(0xff4a4a4a), r.getX(), r.getY(), juce::Colour(0xff121212), r.getRight(), r.getBottom(), false);
                g.setGradientFill(sg);
                g.fillEllipse(r);
                g.setColour(juce::Colour(0xff060606));   // hex socket
                juce::Path hex;
                hex.addPolygon(r.getCentre(), 6, r.getWidth() * 0.22f);
                g.fillPath(hex);
            }
            break;
        case E::Frame:
        case E::Path:
        case E::Text: paintPrinted(g, i); break;
        case E::Window: {
            const auto tint = argb(e.colour, 0xff2a0a0a);
            const float rad = e.style == 1 ? r.getHeight() / 2 : 0.0f;
            g.setColour(tint.darker(0.8f));
            g.fillRoundedRectangle(r.expanded(0.6f * s), rad > 0 ? rad + 0.6f * s : 0.4f * s);
            juce::ColourGradient wg(tint, r.getX(), r.getY(), tint.darker(0.55f), r.getX(), r.getBottom(), false);
            g.setGradientFill(wg);
            g.fillRoundedRectangle(r, rad);
            if (rad == 0.0f) {   // the filter's sheen (a smoked pill window has none in the photos)
                g.setColour(juce::Colours::white.withAlpha(0.035f));
                g.fillRoundedRectangle(r.withHeight(r.getHeight() * 0.35f), 0.0f);
            }
            break;
        }
        case E::Led:
            if (!ledInKey_[i]) paintLed(g, e, ledLevel(e.id));
            break;
        case E::Digit: {
            uint8_t segs = 0;
            if (state_.valid && e.id >= 0 && e.id < int(state_.digits.size())) segs = state_.digits[size_t(e.id)];
            paintDigit(g, e, segs);
            break;
        }
        case E::Alpha: paintAlpha(g, e); break;
        case E::Pot: paintDial(g, e); break;
        case E::Pixels: paintPixels(g, e); break;
        default: break;
        }
    }
    if (!state_.valid) {
        g.setColour(juce::Colours::white.withAlpha(0.55f));
        g.setFont(juce::FontOptions(14.0f));
        g.drawText(proc_.host().has_machine() ? "the firmware has stopped" : "no machine: load the ROMs", getLocalBounds().removeFromBottom(int(10 * s)),
                   juce::Justification::centred);
    }
}

void PanelView::paintPixels(juce::Graphics& g, const E& e, bool fillGlass) {
    const auto r = mm(e.x, e.y, e.w, e.h);
    const auto glass = argb(uint32_t(e.style), 0xff9ccc3c);
    if (fillGlass) {   // (the baked finish lights its own glass, set back in the cutout)
        juce::ColourGradient gg(glass.brighter(0.12f), r.getX(), r.getY(), glass.darker(0.18f), r.getX(), r.getBottom(), false);
        g.setGradientFill(gg);
        g.fillRect(r);
    }
    const int W = layout_.pixel_w, H = layout_.pixel_h;
    if (!state_.valid || W <= 0 || H <= 0 || state_.pixels.size() < size_t(W) * size_t(H)) return;
    // Every dot on its own, with a gap round it both ways, as on the glass (`size`: a dot's share of its pitch,
    // 0 = 0.84). A dot brighter than the glass is a negative LCD's, the backlight shining through it: a glow spreads
    // a little into the glass round it. A darker one is a positive LCD's: not quite opaque, with a faint shadow
    // on the reflector behind it, below and to the right.
    const auto dot = argb(e.colour, 0xff1a2410);
    const bool lit = dot.getPerceivedBrightness() > glass.getPerceivedBrightness();
    const float fill = e.size > 0 ? e.size : 0.84f;
    const float dx = r.getWidth() / float(W), dy = r.getHeight() / float(H), w = dx * fill, h = dy * fill;
    const float ox = r.getX() + dx * (1.0f - fill) / 2, oy = r.getY() + dy * (1.0f - fill) / 2;
    juce::RectangleList<float> dots, near, far;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            if (!state_.pixels[size_t(y) * size_t(W) + size_t(x)]) continue;
            const juce::Rectangle<float> d(ox + float(x) * dx, oy + float(y) * dy, w, h);
            dots.addWithoutMerging(d);
            if (lit) {
                near.addWithoutMerging(d.expanded(dx * 0.3f, dy * 0.3f));
                far.addWithoutMerging(d.expanded(dx * 0.8f, dy * 0.8f));
            } else {
                near.addWithoutMerging(d.translated(dx * 0.2f, dy * 0.2f));
            }
        }
    if (lit) {
        g.setColour(dot.withAlpha(0.09f));
        g.fillRectList(far);
        g.setColour(dot.withAlpha(0.16f));
        g.fillRectList(near);
        g.setColour(dot);
    } else {
        g.setColour(juce::Colours::black.withAlpha(0.14f));
        g.fillRectList(near);
        g.setColour(dot.withAlpha(0.9f));
    }
    g.fillRectList(dots);
}

void PanelView::paintLed(juce::Graphics& g, const E& e, uint8_t level) {
    const float s = pxPerMm();
    auto r = mm(e.x, e.y, e.w, e.h);
    auto col = argb(e.colour, 0xffff2a1a);
    if (e.colour2 != 0 && e.id >= 0) {   // a two-colour LED: the brighter of its two shows
        if (const uint8_t l2 = ledLevel(e.id + 1); l2 > level) col = argb(e.colour2, 0xff3fbf4a), level = l2;
    }
    const float lv = level / 255.0f;
    if (e.style == E::LedBar) {   // a bar: its lens fills the rectangle
        const float c = 0.25f * s;
        g.setColour(juce::Colour(0xff080808));
        g.fillRoundedRectangle(r.expanded(0.25f * s), c);
        g.setColour(col.withMultipliedBrightness(0.22f + 0.78f * lv).withMultipliedSaturation(0.6f + 0.4f * lv));
        g.fillRoundedRectangle(r, c);
        if (lv > 0) {
            g.setColour(col.withAlpha(0.22f * lv));
            g.fillRoundedRectangle(r.expanded(r.getHeight() * 0.6f), r.getHeight() * 0.6f);
            g.setColour(juce::Colours::white.withAlpha(0.35f * lv));
            g.fillRoundedRectangle(r.reduced(r.getWidth() * 0.12f, r.getHeight() * 0.3f).translated(0.0f, -r.getHeight() * 0.12f), c);
        }
        return;
    }
    if (e.style == E::LedHidden) {   // behind the panel: only its light shows
        if (lv <= 0) return;
        g.setColour(col.withAlpha(0.35f * lv));
        g.fillEllipse(r.expanded(r.getWidth() * 0.6f));
        g.setColour(col.withAlpha(lv));
        g.fillEllipse(r);
        g.setColour(juce::Colours::white.withAlpha(0.45f * lv));
        g.fillEllipse(r.reduced(r.getWidth() * 0.3f));
        return;
    }
    g.setColour(juce::Colour(0xff080808));
    g.fillEllipse(r.expanded(0.35f * s));
    // unlit: the coloured lens, dim (a clear lens: grey); lit: bright, with a glow and a highlight
    if (e.style == E::LedClear) {
        const auto grey = juce::Colour(0xff7c7c78);
        juce::ColourGradient lg(grey.interpolatedWith(col, lv).brighter(0.25f), r.getX(), r.getY(), grey.interpolatedWith(col, lv).darker(0.35f),
                                r.getRight(), r.getBottom(), false);
        g.setGradientFill(lg);
    } else {
        g.setColour(col.withMultipliedBrightness(0.32f + 0.68f * lv).withMultipliedSaturation(0.6f + 0.4f * lv));
    }
    g.fillEllipse(r);
    if (lv > 0) {
        g.setColour(col.withAlpha(0.3f * lv));
        g.fillEllipse(r.expanded(r.getWidth() * 0.7f));
    }
    g.setColour(juce::Colours::white.withAlpha(0.15f + 0.45f * lv));
    g.fillEllipse(r.reduced(r.getWidth() * 0.32f).translated(-r.getWidth() * 0.12f, -r.getWidth() * 0.12f));
}

void PanelView::paintDigit(juce::Graphics& g, const E& e, uint8_t segs) {
    const auto r = mm(e.x, e.y, e.w, e.h);
    const auto col = argb(e.colour, 0xffff2a1a);
    // a 12 x 18 cell: the digit in 0..10, the point at 10.8; slanted ~7 degrees
    // the segment width in cell units: `size` per display (the photos), else 1.55 (~9 % of the height)
    const float sx = r.getWidth() / 12.0f, sy = r.getHeight() / 18.0f, t = e.size > 0 ? e.size : 1.55f, gp = 0.28f, slant = 0.12f;
    auto P = [&](float x, float y) { return juce::Point<float>(r.getX() + (x + (18.0f - y) * slant) * sx, r.getY() + y * sy); };
    auto hseg = [&](float x0, float x1, float y) {
        juce::Path p;
        p.startNewSubPath(P(x0, y));
        p.lineTo(P(x0 + t / 2, y - t / 2));
        p.lineTo(P(x1 - t / 2, y - t / 2));
        p.lineTo(P(x1, y));
        p.lineTo(P(x1 - t / 2, y + t / 2));
        p.lineTo(P(x0 + t / 2, y + t / 2));
        p.closeSubPath();
        return p;
    };
    auto vseg = [&](float x, float y0, float y1) {
        juce::Path p;
        p.startNewSubPath(P(x, y0));
        p.lineTo(P(x + t / 2, y0 + t / 2));
        p.lineTo(P(x + t / 2, y1 - t / 2));
        p.lineTo(P(x, y1));
        p.lineTo(P(x - t / 2, y1 - t / 2));
        p.lineTo(P(x - t / 2, y0 + t / 2));
        p.closeSubPath();
        return p;
    };
    auto draw = [&](const juce::Path& p, bool on) {
        if (on) {
            g.setColour(col.withAlpha(0.28f));
            g.strokePath(p, juce::PathStrokeType(std::max(1.0f, sx * 0.9f)));
            g.setColour(col.brighter(0.15f));
        } else {
            g.setColour(col.withAlpha(0.05f));
        }
        g.fillPath(p);
    };
    const float L = 1.0f, R = 9.0f, T = 1.0f, M = 9.0f, B = 17.0f;
    if (e.style == E::Sign) {   // g = minus bar, b = vertical bar (with the minus, a plus)
        draw(hseg(0.6f, 9.4f, M), segs & 0x40);
        draw(vseg(5.0f, 3.2f, M - gp), segs & 0x02);
        draw(vseg(5.0f, M + gp, 14.8f), segs & 0x02);
        return;
    }
    draw(hseg(L + gp, R - gp, T), segs & 0x01);       // a
    draw(vseg(R, T + gp, M - gp), segs & 0x02);       // b
    draw(vseg(R, M + gp, B - gp), segs & 0x04);       // c
    draw(hseg(L + gp, R - gp, B), segs & 0x08);       // d
    draw(vseg(L, M + gp, B - gp), segs & 0x10);       // e
    draw(vseg(L, T + gp, M - gp), segs & 0x20);       // f
    draw(hseg(L + gp, R - gp, M), segs & 0x40);       // g
    juce::Path dp;
    const auto c = P(10.9f, 17.0f);
    dp.addEllipse(c.x - 0.85f * sx, c.y - 0.85f * sx, 1.7f * sx, 1.7f * sx);
    draw(dp, segs & 0x80);
}

void PanelView::paintAlpha(juce::Graphics& g, const E& e) {
    const auto r = mm(e.x, e.y, e.w, e.h);
    const auto col = argb(e.colour, 0xffff2a1a);
    const int n = std::max(1, e.count);
    const float cw = r.getWidth() / float(n);
    const bool dots = (e.style & E::AlphaDots) != 0;   // a '.' after a character lights its cell's decimal point
    size_t at = size_t(std::max(0, e.id));
    for (int i = 0; i < n; i++) {
        char ch = ' ';
        bool dp = false;
        if (state_.valid && at < state_.alpha.size()) {
            ch = state_.alpha[at++];
            if (dots && ch == '.') ch = ' ', dp = true;   // a dot with no character before it
            else if (dots && at < state_.alpha.size() && state_.alpha[at] == '.') dp = true, at++;
        }
        if (ch >= 'a' && ch <= 'z') ch = char(ch - 32);
        const uint16_t bits = (ch >= 32 && ch < 96) ? kAlpha14[ch - 32] : 0;
        // a 10 x 14 cell, slanted a little
        auto cell = juce::Rectangle<float>(r.getX() + cw * float(i), r.getY(), cw, r.getHeight()).reduced(cw * 0.12f, 0.0f);
        const float sx = cell.getWidth() / 10.0f, sy = cell.getHeight() / 14.0f;
        auto P = [&](float x, float y) { return juce::Point<float>(cell.getX() + (x + (14.0f - y) * 0.1f) * sx, cell.getY() + y * sy); };
        struct Seg {
            float x0, y0, x1, y1;
        };
        const Seg seg[14] = {{1.3f, 1, 8.7f, 1}, {9, 1.4f, 9, 6.6f}, {9, 7.4f, 9, 12.6f}, {1.3f, 13, 8.7f, 13}, {1, 7.4f, 1, 12.6f},
                             {1, 1.4f, 1, 6.6f}, {1.4f, 7, 4.6f, 7}, {5.4f, 7, 8.6f, 7}, {1.6f, 1.8f, 4.5f, 6.3f}, {5, 1.5f, 5, 6.5f},
                             {8.4f, 1.8f, 5.5f, 6.3f}, {4.5f, 7.7f, 1.6f, 12.2f}, {5, 7.5f, 5, 12.5f}, {5.5f, 7.7f, 8.4f, 12.2f}};
        const float th = std::max(0.9f, sx * 1.05f);
        for (int k = 0; k < 14; k++) {
            const bool on = bits >> k & 1;
            g.setColour(on ? col.brighter(0.2f) : col.withAlpha(0.06f));
            g.drawLine(juce::Line<float>(P(seg[k].x0, seg[k].y0), P(seg[k].x1, seg[k].y1)), th);
        }
        if (dots) {
            g.setColour(dp ? col.brighter(0.2f) : col.withAlpha(0.06f));
            const auto c = P(10.6f, 13.0f);
            g.fillEllipse(juce::Rectangle<float>(th * 1.3f, th * 1.3f).withCentre(c));
        }
    }
}

void PanelView::paintDial(juce::Graphics& g, const E& e) {
    const auto r = mm(e.x, e.y, e.w, e.h);
    const auto c = r.getCentre();
    const float s = pxPerMm();
    const float cap = e.size > 0 ? e.size : 2.2f;   // numeral cap height
    g.setColour(juce::Colour(layout_.ink));
    auto f = legendFont(cap, e.font, e.tracking);
    g.setFont(f);
    if (auto bar = e.text.find('|'); bar != std::string::npos) {   // a label at each end of the travel
        const float R = r.getWidth() / 2 + (0.6f * cap + 1.0f) * s;
        const std::string ends[2] = {e.text.substr(0, bar), e.text.substr(bar + 1)};
        for (int i = 0; i < 2; i++) {
            const float a = dialStart(e) + dialSpan(e) * float(i);
            const juce::Point<float> p(c.x + std::sin(a) * R, c.y - std::cos(a) * R);
            const auto t = juce::String::fromUTF8(ends[i].c_str());
            const float tw = juce::GlyphArrangement::getStringWidth(f, t) + 1.0f * s;
            g.drawText(t, juce::Rectangle<float>(tw, f.getHeight()).withCentre(p.translated(i ? tw * 0.3f : -tw * 0.3f, 0.0f)),
                       juce::Justification::centred, false);
        }
        return;
    }
    const int n = int(e.text.size());
    if (n < 2) return;
    const float R = r.getWidth() / 2 + (0.75f * cap + 0.8f) * s;
    for (int i = 0; i < n; i++) {
        const float a = dialStart(e) + dialSpan(e) * float(i) / float(n - 1);
        const juce::Point<float> p(c.x + std::sin(a) * R, c.y - std::cos(a) * R);
        g.drawText(juce::String::charToString(juce::juce_wchar(e.text[size_t(i)])), juce::Rectangle<float>(4 * s, 4 * s).withCentre(p),
                   juce::Justification::centred, false);
    }
}

}  // namespace kit
