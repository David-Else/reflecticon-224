#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "embedded.hpp"

PluginEditor::PluginEditor(PluginProcessor &processor)
    : AudioProcessorEditor(processor),
      view_(lexplug::embeddedCatalogs(), lexplug::embeddedHelp(),
            [&processor](lexui::UiSnapshot &s) { processor.readUiSnapshot(s); }, processor.uiCommands(),
            [&processor] { return processor.readPanel(); }) {
    addAndMakeVisible(view_);
    setResizable(true, true);
    setResizeLimits(560, 360, 2400, 2000);
    view_.onPreferredSize = [this](int width, int height) { setSize(width, height); };
    setSize(view_.preferredSize().x, view_.preferredSize().y);
}

PluginEditor::~PluginEditor() = default;

void PluginEditor::resized() {
    view_.setBounds(getLocalBounds());
}
