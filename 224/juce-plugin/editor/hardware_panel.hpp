// The hardware panel: the remote the running firmware talks to, drawn from
// photographs of the units and played key for key (no operator in between):
//   - the original 224's control head: cream face between black cheeks, the
//     headroom window with three digits, PROGRAM 1-8, IMMED SET CALL SHIFT
//     REG A-D, six slide pots and their select keys;
//   - the 224X's control head: the same scan and layout, with the 224X's
//     legends (PAGE, extended registers, select keys numbered 1-6);
//   - the LARC (224XL): its two display lines and bar meters, PROG REG, the
//     keypad, BANK VAR STO PARAM TAPE MUTE 2nd F PAGE, the fader-label strip,
//     six faders and six select keys.
// Vector drawings in millimetres (nothing of the photographs is shipped);
// the maker's name is left off. Keys are held while the mouse is down;
// shift-click or right-click latches one (for chords: CALL + PROGRAM, STO +
// REG). The displays and LEDs are what the firmware last wrote (UiPanel),
// read on the panel's own timer. After a program load or a page change the
// firmware ignores a slider until it reaches its stored value (soft pickup):
// in Follow the slider stands at the program's value and takes over when
// moved; in Hardware it stays where it is, a ghost of its cap where it will
// take over (setSliderMode).
#pragma once
#include "ui_interface.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace lexui {

class HardwarePanel : public juce::Component, private juce::Timer {
public:
    using PanelReader = std::function<UiPanel()>;

    HardwarePanel(PanelReader read, UiCommands &commands);
    ~HardwarePanel() override;

    // The remote shown now, and its size in millimetres (the editor scales it).
    UiRemote remote() const {
        return remote_;
    }
    static juce::Point<float> sizeMm(UiRemote remote);
    juce::Point<float> sizeMm() const {
        return sizeMm(remote_);
    }

    // Read the remote's state now (the timer does this at 30 Hz).
    void refresh();
    // Let go of every key this panel holds down (mouse or latch).
    void releaseAll();
    // How the sliders meet a program's values (UiPanel::armed, pickup,
    // programAt).
    void setSliderMode(UiSliderMode mode);
    UiSliderMode sliderMode() const {
        return mode_;
    }

    void paint(juce::Graphics &) override;
    void resized() override;
    void visibilityChanged() override;

    // --- for the panel's own keys and faders ---
    float pxPerMm() const;
    juce::Rectangle<float> mm(float x, float y, float w, float h) const;
    const UiPanel &state() const {
        return state_;
    }
    UiCommands &commands() {
        return commands_;
    }
    bool lit(int byte, int bit) const;

    class Key;
    class Fader;

private:
    void timerCallback() override;
    void rebuild();
    void paintFace(juce::Graphics &);
    void paintHead(juce::Graphics &, bool x);
    void paintLarc(juce::Graphics &);
    void paintHeadWindow(juce::Graphics &, bool x);
    void paintLarcDisplays(juce::Graphics &);
    juce::Rectangle<int> windowArea() const;   // what changes with the firmware's output

    PanelReader read_;
    UiCommands &commands_;
    UiPanel state_{};
    UiRemote remote_ = UiRemote::None;
    UiSliderMode mode_ = UiSliderMode::Follow;
    juce::Image face_;                         // the printed face, cached per size
    std::vector<std::unique_ptr<Key>> keys_;
    std::vector<std::unique_ptr<Fader>> faders_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HardwarePanel)
};

}  // namespace lexui
