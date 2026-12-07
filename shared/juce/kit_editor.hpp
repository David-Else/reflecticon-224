// kit::Editor: a plain, software-native editor built from the machine's parameter table, the same
// for every machine. One row per parameter (slider, menu or switch) with the machine's own readout
// beside it; the front panel's display as a strip when the machine has one; factory presets; the
// ROM chooser (or drop files on the window) and a status line.
//
// A machine with a hardware panel (Info::panel) gets a toggle between that panel (kit::PanelView,
// photo-faithful, raw keys) and these easy controls; both play the same machine.
#pragma once
#include "kit_panel.hpp"
#include "kit_processor.hpp"
#include <juce_gui_basics/juce_gui_basics.h>

namespace kit {

class Editor : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget, private juce::Timer {
public:
    explicit Editor(Processor& p);
    ~Editor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    bool isInterestedInFileDrag(const juce::StringArray&) override { return true; }
    void filesDropped(const juce::StringArray& files, int, int) override;

private:
    void timerCallback() override;
    void refreshPresets();
    void chooseRoms();
    void setMode(bool hardware);
    void layoutSize();
    void layoutNative();
    int easyHeight() const;   // the rows' part of the easy layout
    int columns() const { return std::min(2, int(groups_.size())); }
    std::vector<int> groupCounts(int& shared) const;

    // A momentary parameter's button: on while held, and for at least half a second (a click still
    // does the job). The release is owned here, so one still due, or a button still held, when the
    // editor closes happens then: not later, on a parameter that may be gone with the plugin.
    struct Momentary : juce::Timer {
        juce::AudioProcessorParameter* param = nullptr;
        juce::uint32 pressedAt = 0;   // while held
        bool on = false;              // its change gesture is open
        void down() {
            if (on || param->getValue() >= 0.5f) return;
            on = true;
            pressedAt = juce::jmax(juce::uint32(1), juce::Time::getMillisecondCounter());
            param->beginChangeGesture();
            param->setValueNotifyingHost(1.0f);
        }
        void up() {
            if (!on || !pressedAt) return;
            const auto held = juce::Time::getMillisecondCounter() - pressedAt;
            pressedAt = 0;
            if (held >= 500) finish();
            else startTimer(int(500 - held));
        }
        void finish() {
            stopTimer();
            if (!on) return;
            on = false;
            pressedAt = 0;
            param->setValueNotifyingHost(0.0f);
            param->endChangeGesture();
        }
        void timerCallback() override { finish(); }
        ~Momentary() override { finish(); }
    };

    struct Row {
        juce::Label name, readout;
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::ComboBox> combo;
        std::unique_ptr<juce::ToggleButton> toggle;
        std::unique_ptr<Momentary> momentary;     // push's parameter (outlives push, whose callback uses it)
        std::unique_ptr<juce::TextButton> push;   // Param::momentary
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> sa;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> ca;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> ba;
        std::unique_ptr<juce::ComboBox> sync;   // Param::tempo_sync: off or a note value
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> syncA;
        int group = -1;   // index in groups_, or -1: the shared controls under the boxes
        int pos = 0;      // order in its box (Param::group_pos)
        bool nameDim = false, controlDim = false;   // drawn dimmed: unused by the program, or tempo-synced
        juce::Component* control() const {
            return slider ? (juce::Component*)slider.get()
                   : combo ? (juce::Component*)combo.get()
                   : push  ? (juce::Component*)push.get()
                           : toggle.get();
        }
    };

    Processor& proc_;
    juce::Label title_, status_;
    juce::ComboBox presets_;
    juce::TextButton romsButton_{"Choose ROMs..."};
    juce::TextButton modeButton_;
    std::unique_ptr<PanelView> panelView_;
    juce::TooltipWindow tooltips_{this, 600};
    std::vector<std::unique_ptr<Row>> rows_;
    // the kit's Mix row (the last row, after the machine's), or null when the unit mixes itself
    Row* mixRow() const;
    std::vector<Preset> presetList_;
    std::unique_ptr<juce::FileChooser> chooser_;
    bool romsShown_ = true;                     // the ROM button, while the ROMs need attention
    static constexpr int kChooseRomsItem = 100000;   // the presets menu's last item
    std::vector<juce::String> groups_;          // Param::group names, in order
    std::vector<juce::Rectangle<int>> boxes_;   // their boxes, in the native layout
    int nativeW_ = 0, nativeH_ = 0;   // the layout's own size; the window shows it scaled
    uint64_t seenUpdates_ = ~0ull;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
};

}  // namespace kit
