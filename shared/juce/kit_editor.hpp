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
    struct Row;
    void timerCallback() override;
    void refreshPresets();
    void chooseRoms();
    void setMode(bool hardware);
    void layoutSize();
    void layoutNative();
    int easyHeight() const;   // the rows' part of the easy layout
    // Box columns: two when two boxes or a wide one are shown; with Info::hide_unused and no wide
    // box, three narrower ones where two would make the window taller than kMaxEditorH (kit_editor.cpp)
    int columns() const;
    int boxW() const;
    int chromeH() const;   // the window's height outside the rows (title, page buttons, presets, status)
    std::vector<int> groupCounts(int& shared) const;   // rows shown, per group
    std::vector<int> shownGroups() const;              // the groups with rows shown, in order
    std::vector<Row*> boxRows(int g) const;            // a box's rows shown, in order
    int boxBodyH(int g) const;                         // their height, sub-headings (Param::section) included
    bool isWide(int g) const { return g >= 0 && g < int(groupWide_.size()) && groupWide_[size_t(g)]; }
    // Info::wide_groups: where a wide box's rows go on to its right half (an index into boxRows), the
    // halves' heights chosen as even as the rows allow, the left one the taller
    size_t wideSplit(int g, int* leftH = nullptr, int* rightH = nullptr) const;
    int segmentH(const std::vector<Row*>& rows, size_t from, size_t to) const;   // rows [from, to) as one column
    // Info::hide_unused: boxes stacked in each column on their own (each to the shorter column), so
    // a short box leaves no gap beside a tall one; {group, column (-1: wide), y, height}, and the total height
    struct Placed {
        int group, col, y, h;
    };
    std::vector<Placed> stacked(int& height, int cols = 0) const;   // cols 0: columns()
    std::vector<std::vector<int>> gridRows() const;    // without hide_unused: boxes two to a row, a wide one alone
    bool groupOnPage(int g) const;
    bool pageHasRows(int page) const;                  // Info::hide_unused: a row of the page's own boxes is shown
    bool rowShown(const Row& r) const;
    void showRows();                                   // components' visibility from mode, page, hidden
    void setPage(int page);
    bool pagesShown() const { return !pageButtons_.empty() && haveShown_; }   // Info::pages, once a machine runs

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
        juce::String section;       // the sub-heading shown over it: Param::section, or the machine's (Readouts::Choice)
        juce::String baseSection;   // Param::section
        bool hidden = false;   // Info::hide_unused: the readout says it does nothing now
        bool soft = false;     // Param::soft: named by the machine (Readouts::label)
        bool meter = false;    // Readouts::Choice::meter: the readout alone, no control
        juce::String name0;    // the table's name, for a soft row the machine gives none
        // Readouts::choices: the machine's names for the values, a list in place of the slider while
        // it gives them; and the slider's range cut to what does anything now
        std::unique_ptr<juce::ComboBox> named;
        std::vector<std::string> namesShown;
        std::vector<float> valuesShown;   // Readouts::Choice::values: the plain value of each name, or empty
        bool useNamed = false;
        int topShown = -1;
        juce::NormalisableRange<double> fullRange;
        // drawn dimmed: the name (unused by the program), and the control that is (unused, or
        // tempo-synced); the control a row shows can change (slider or list), so it is kept by pointer
        bool nameDim = false;
        juce::Component* dimmed = nullptr;
        juce::Component* control() const {
            return useNamed && named ? (juce::Component*)named.get()
                   : slider ? (juce::Component*)slider.get()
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
    std::vector<std::pair<juce::Rectangle<int>, int>> boxes_;   // boxes shown and their group, in the native layout
    std::vector<std::pair<juce::Rectangle<int>, juce::String>> subheads_;   // sub-headings shown, in the native layout
    std::vector<int> groupPage_;                // per group: its page (Info::pages), or -1: every page
    std::vector<juce::String> groupTitle_;      // per group: the name shown (a page's prefix taken off)
    std::vector<bool> groupWide_;               // per group: Info::wide_groups
    std::vector<std::unique_ptr<juce::TextButton>> pageButtons_;
    int nativeW_ = 0, nativeH_ = 0;   // the layout's own size; the window shows it scaled
    uint64_t seenUpdates_ = ~0ull;
    bool haveShown_ = false;   // a machine was running at the last timer tick

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
};

}  // namespace kit
