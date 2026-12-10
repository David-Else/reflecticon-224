// kit::PanelBaker: a PanelLayout rendered as one lit object. Every part gets a height and a material
// and the whole panel is lit once (one light from above and a little to the left, a softbox for the
// metal), so the parts agree about the light: soft shadows that lengthen with height, ambient
// occlusion in the gaps, matte plastic, turned and knurled metal, legends under the shadows the way
// print is. No part is painted with lighting of its own.
//
// JUCE-free. The front end draws the printed artwork (it has the fonts) into clear images, hands them
// over with the size, then tells the baker each moving part's state; update() redraws only the parts
// that moved and the panel around them (their shadows) and says which pixels changed. What it leaves
// to the front end: lit LEDs, the segment, dot-matrix and pixel displays, and any outlines.
#pragma once
#include "panel.hpp"
#include <cstdint>
#include <vector>

namespace kit {

class PanelBaker {
public:
    struct Rect {   // pixels, [x0, x1) x [y0, y1)
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        bool empty() const { return x1 <= x0 || y1 <= y0; }
    };
    struct Al {   // linear RGB
        float r, g, b;
    };
    static constexpr float kPressMm = 0.2f;   // how far down the panel a pressed key's cap moves in the picture
    static constexpr float kSunkMm = 1.6f;    // how far the face stands above a set-in plate (Frame style 2)
    struct Light {   // the one light, from above the panel; the defaults are the house look
        float elevation = 51.2f;   // degrees above the panel: lower throws longer shadows
        float azimuth = 11.3f;     // degrees left of straight up that it comes from
        float soft = 0.45f;        // how fast a shadow's edge blurs: mm of penumbra per mm from what throws it
        float ambient = 0.28f;     // the light filling the shadows, against
        float direct = 0.85f;      // the lamp's own on a surface facing it
        float aoMm = 1.1f;         // how far the darkening in the gaps round the parts reaches
    };

    // w x h pixels for the whole layout (its px per mm is w / L.width). print: the layout's printed
    // artwork over a clear image (legends, frames, plates, logos, dial numerals); caps: each key's
    // legend at the key's up position. Premultiplied 0xAARRGGBB, w * h, row by row; either may be null.
    // The layout must outlive the baker or the next bake.
    void bake(const PanelLayout& L, int w, int h, const uint32_t* print, const uint32_t* caps);
    // The light the next bake() uses.
    void setLight(const Light& l) { light_ = l; }
    const Light& light() const { return light_; }
    // A moving part's state, by element index: a key 1 when in (held or locked), a switch 1 when on, a
    // pot or fader its proportion of travel 0..1, an encoder its angle in turns. Takes effect at update().
    void set(int element, float v);
    // Redraws every part whose state changed and the panel around them; returns the pixels it changed.
    Rect update();

    int width() const { return W_; }
    int height() const { return H_; }
    float pxPerMm() const { return s_; }
    const uint32_t* pixels() const { return out_.data(); }   // opaque 0xffRRGGBB, width() * height()
    bool baked() const { return !out_.empty(); }
    int keyOf(int led) const;   // the key element an LED sits on (it moves with the key), else -1

private:
    struct Part {
        int el = -1;
        float shown = 0;   // the state drawn
        Rect foot;         // every pixel the part can cover in any state
    };
    void restoreStatic(const Rect& r);
    void drawStatic(const PanelElement& e, int index);
    void drawPart(const Part& p);
    void drawKey(const PanelElement& e, int index, bool down);
    void drawLens(const PanelElement& led, float oy, float base, bool onKey);
    void drawPot(const PanelElement& e, float p);
    void drawEncoder(const PanelElement& e, float turns);
    void drawSwitch(const PanelElement& e, bool on);
    void drawFader(const PanelElement& e, float p);
    void shade(const Rect& r);
    template <class F> void box(float x0, float y0, float x1, float y1, F&& fn);
    void put(size_t i, float h, Al a, uint8_t m, float c);
    Al albedo(size_t i) const;
    float cov(float d) const;
    Rect toPx(float x0, float y0, float x1, float y1, int pad) const;

    const PanelLayout* L_ = nullptr;
    Light light_;
    float s_ = 0, maxH_ = 0;
    int W_ = 0, H_ = 0;
    Rect clip_;
    std::vector<float> h_, hS_, hb_;
    std::vector<uint16_t> al_, alS_;   // linear RGB, 3 per pixel, 0..65535
    std::vector<uint8_t> mt_, mtS_;    // material
    std::vector<int8_t> rd_;           // spun metal: the radial direction (x, y) * 127
    std::vector<uint32_t> caps_, out_;
    std::vector<Part> parts_;
    std::vector<int> partOf_, keyOf_;
    std::vector<float> want_;   // by element: the state set() asked for
};

}  // namespace kit
