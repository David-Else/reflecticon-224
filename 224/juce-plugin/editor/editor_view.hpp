// The plugin's skeletal editor: plain JUCE widgets generated from the
// catalog model, laid out like the web page (web/index.html): "Machine and
// firmware", "Audio" (Input, Output), "Program" with the program's pages as
// labelled columns of horizontal sliders. Given a panel reader it also has
// the hardware view: only the remote the firmware talks to
// (hardware_panel.hpp), under one line naming the firmware, with how its
// sliders meet a program and the button back to these controls.
//
// It never touches the machine: a timer copies the published UiSnapshot
// (ui_interface.hpp) through `read`, and every user action is a UiCommands
// call. The integrator wraps an EditorView in its AudioProcessorEditor:
//
//   view = std::make_unique<lexui::EditorView>(catalogs, help,
//       [&](lexui::UiSnapshot &s) { processor.readUiSnapshot(s); }, processor.uiCommands(),
//       [&] { return processor.readPanel(); });
//   view->onPreferredSize = [&](int w, int h) { setSize(w, h); };
//   addAndMakeVisible(*view); setResizable(true, true); setSize(view->preferredSize());
#pragma once
#include "ui_interface.hpp"
#include "hardware_panel.hpp"
#include "../source/catalog/catalog.hpp"
#include "../source/catalog/help.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lexui {

class EditorView : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer {
public:
    using SnapshotReader = std::function<void(UiSnapshot &)>;
    using PanelReader = HardwarePanel::PanelReader;

    // `catalogs`, `help` and `commands` must outlive the view. Without `panel`
    // there is no hardware view.
    EditorView(const lexcat::CatalogLibrary &catalogs, const lexcat::ParamHelp &help, SnapshotReader read,
               UiCommands &commands, PanelReader panel = {});
    ~EditorView() override;

    // The hardware view or the easy controls (UiCommands::setHardwareView keeps
    // the choice for the next editor). Switching asks for the mode's window
    // size through onPreferredSize.
    void setHardwareView(bool hardware);
    bool hardwareView() const {
        return hardware_;
    }
    juce::Point<int> preferredSize() const;
    std::function<void(int width, int height)> onPreferredSize;
    // The panel (null without a panel reader), e.g. for snapshots.
    HardwarePanel *panel() {
        return panel_.get();
    }

    // Read the snapshot now and update every widget (the timer does this at 20 Hz).
    void refresh();

    // The height the content wants at the current width (for snapshots/tests).
    int contentHeight() const;
    // The scrolled content, e.g. for createComponentSnapshot of everything.
    juce::Component &content();

    void resized() override;
    void paint(juce::Graphics &g) override;

    bool isInterestedInFileDrag(const juce::StringArray &files) override;
    void filesDropped(const juce::StringArray &files, int x, int y) override;

private:
    void timerCallback() override;
    void applyPanelStatus(const UiSnapshot &s);

    class Content;
    const lexcat::CatalogLibrary &catalogs_;
    const lexcat::ParamHelp &help_;
    SnapshotReader read_;
    UiCommands &commands_;
    juce::TooltipWindow tooltips_{this, 600};
    juce::Viewport viewport_;
    std::unique_ptr<Content> content_;
    std::unique_ptr<HardwarePanel> panel_;
    juce::TextButton modeButton_;
    juce::Label panelStatus_;
    juce::Label slidersLabel_;
    juce::ComboBox sliders_;   // how the panel's sliders meet a program (UiSliderMode + 1)
    bool hardware_ = false;
    juce::Point<int> sizes_[2] = {{1040, 820}, {560, 860}};   // per mode: easy, hardware
};

}  // namespace lexui
