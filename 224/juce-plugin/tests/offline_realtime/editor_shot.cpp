// A picture of the plugin's editor on a booted machine, without a host or a
// window: the processor boots the set, renders a few seconds of noise (so the
// meters light), optionally loads a program through the operator, then the
// editor is drawn offscreen to PNG files.
//
//   editor_shot ROM_DIR OUT_DIR [--set NAME] [--program N] [--seconds S]
//               [--hardware] [--keys "K K ..."] [--fader SLOT:VALUE]...
//               [--click "C C ..."] [--hold C] [--sliders follow|hardware]
//     OUT_DIR/editor-window.png   the editor at its default size (what a host shows)
//     OUT_DIR/editor-full.png     the whole scrolled content
//     OUT_DIR/panel.png           with --hardware: the panel alone, at twice the size
//
// --set picks the first firmware whose name contains NAME. --keys plays the
// hardware panel's keys after the program (ids as UiCommands::panelKey has
// them, decimal or 0x..): K is a press of 0.1 s, +K holds it down and -K lets
// it go (chords: "+0x2a 0x25 -0x2a"), fSLOT:VALUE moves a fader or pot
// (after a page change, say); each step is followed by 0.4 s of running.
// --fader moves a fader or pot before the keys. --click (with
// --hardware) clicks the panel's own components once the editor is open, by
// child index (the faders first, then the keys in the order the panel makes
// them): a mouse down, 0.1 s, a mouse up, 0.4 s. --hold keeps the mouse
// down on one of them while the pictures are taken. --sliders picks how the
// panel's sliders meet a program (default: follow).
#include "PluginProcessor.h"
#include "../../editor/editor_view.hpp"
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

void save(const juce::Image &image, const juce::File &file) {
    file.deleteFile();
    juce::FileOutputStream out(file);
    juce::PNGImageFormat png;
    if (out.openedOk() && png.writeImageToStream(image, out)) {
        std::printf("wrote %s (%d x %d)\n", file.getFullPathName().toRawUTF8(), image.getWidth(), image.getHeight());
    } else {
        std::printf("could not write %s\n", file.getFullPathName().toRawUTF8());
    }
}

lexui::EditorView *findView(juce::Component &editor) {
    for (int i = 0; i < editor.getNumChildComponents(); i++) {
        auto *view = dynamic_cast<lexui::EditorView *>(editor.getChildComponent(i));
        if (view != nullptr) {
            return view;
        }
    }
    return nullptr;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: editor_shot ROM_DIR OUT_DIR [--program N] [--seconds S]\n");
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI gui;
    setenv("LEXICON224_ROMPATH", argv[1], 1);
    juce::File support = juce::File::createTempFile("lexplug-support");
    support.createDirectory();
    setenv("LEXICON224_SUPPORT_DIR", support.getFullPathName().toRawUTF8(), 1);
    juce::File outDir(juce::String::fromUTF8(argv[2]));
    outDir.createDirectory();
    int program = -1;
    double seconds = 3.0;
    std::string setName;
    bool hardware = false;
    std::string keys, clicks;
    int hold = -1;
    std::string sliders;
    std::vector<std::pair<int, int>> faders;
    for (int i = 3; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--hardware") {
            hardware = true;
        } else if (i + 1 >= argc) {
            break;
        } else if (arg == "--program") {
            program = std::atoi(argv[++i]);
        } else if (arg == "--seconds") {
            seconds = std::atof(argv[++i]);
        } else if (arg == "--set") {
            setName = argv[++i];
        } else if (arg == "--keys") {
            keys = argv[++i];
        } else if (arg == "--click") {
            clicks = argv[++i];
        } else if (arg == "--sliders") {
            sliders = argv[++i];
        } else if (arg == "--hold") {
            hold = std::atoi(argv[++i]);
        } else if (arg == "--fader") {
            std::string spec = argv[++i];
            size_t colon = spec.find(':');
            if (colon != std::string::npos) {
                faders.emplace_back(std::atoi(spec.substr(0, colon).c_str()), std::atoi(spec.substr(colon + 1).c_str()));
            }
        }
    }

    auto processor = std::make_unique<PluginProcessor>();
    // Before any fader move: in Follow a move takes its slider over.
    if (!sliders.empty()) {
        if (sliders != "follow" && sliders != "hardware") {
            std::printf("--sliders: follow or hardware\n");
            return 2;
        }
        processor->uiCommands().setSliderMode(sliders == "follow" ? lexui::UiSliderMode::Follow : lexui::UiSliderMode::Hardware);
    }
    processor->setPlayConfigDetails(2, 2, 48000.0, 512);
    processor->prepareToPlay(48000.0, 512);
    if (!processor->wait_for_boot(300.0)) {
        std::printf("boot did not finish\n");
        return 1;
    }
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    juce::Random random(1);
    auto block = [&]() {
        for (int c = 0; c < 2; c++) {
            for (int i = 0; i < 512; i++) {
                buffer.setSample(c, i, (random.nextFloat() * 2.0f - 1.0f) * 0.3f);
            }
        }
        processor->processBlock(buffer, midi);
        processor->service_message_thread();
    };
    block();
    auto run = [&](double s) {
        for (int b = 0, n = int(s * 48000.0 / 512.0); b < n; b++) {
            block();
        }
    };
    if (!setName.empty()) {
        lexui::UiSnapshot sets;
        processor->readUiSnapshot(sets);
        int found = -1;
        for (int i = 0; i < int(sets.romSetCount) && found < 0; i++) {
            if (juce::String(sets.romSets[i].name).containsIgnoreCase(juce::String(setName))) {
                found = i;
            }
        }
        if (found < 0) {
            std::printf("no firmware matches '%s'; there are:\n", setName.c_str());
            for (int i = 0; i < int(sets.romSetCount); i++) {
                std::printf("  %s\n", sets.romSets[i].name);
            }
            return 1;
        }
        std::printf("firmware %s\n", sets.romSets[found].name);
        processor->uiCommands().selectRomSet(found);
        run(0.05);
        if (!processor->wait_for_boot(300.0)) {
            std::printf("boot did not finish\n");
            return 1;
        }
        run(0.5);
    }
    if (program >= 0) {
        processor->uiCommands().selectProgram(program);
    }
    int blocks = int(seconds * 48000.0 / 512.0);
    int lastBusy = -2;
    for (int b = 0; b < blocks; b++) {
        block();
        int busy = processor->scheduler().busyParam();
        if (busy != lastBusy) {
            std::printf("  %.2f s: busy on parameter %d", double(b) * 512.0 / 48000.0, busy);
            if (busy >= lexparams::kSlider1 && busy < lexparams::kSlider1 + lexparams::kSliders) {
                const lexparams::MachineState &m = processor->scheduler().machine();
                float host = processor->param(busy)->getValue();
                std::printf(" (host %.6f -> raw %d; machine position %d stored %d, range %d..%d)", double(host),
                            lexparams::toInt(busy, host, m.range()), int(m.sliders[busy - lexparams::kSlider1]),
                            int(m.stored[busy - lexparams::kSlider1]), m.rangeMin, m.rangeMax);
            }
            std::printf("\n");
            lastBusy = busy;
        }
    }
    for (auto [slot, value] : faders) {
        processor->uiCommands().panelSlider(slot, value);
        run(0.4);
    }
    {
        std::istringstream in(keys);
        std::string token;
        while (in >> token) {
            if (token[0] == 'f' && token.find(':') != std::string::npos) {
                const size_t colon = token.find(':');
                processor->uiCommands().panelSlider(std::atoi(token.substr(1, colon - 1).c_str()), std::atoi(token.substr(colon + 1).c_str()));
                run(0.4);
                continue;
            }
            int mode = 0;   // 0 press, 1 hold, 2 release
            if (token[0] == '+' || token[0] == '-') {
                mode = token[0] == '+' ? 1 : 2;
                token = token.substr(1);
            }
            int id = int(std::strtol(token.c_str(), nullptr, 0));
            if (mode != 2) {
                processor->uiCommands().panelKey(id, true);
            }
            if (mode == 0) {
                run(0.1);
            }
            if (mode != 1) {
                processor->uiCommands().panelKey(id, false);
            }
            run(0.4);
        }
        if (!keys.empty() || !faders.empty()) {
            run(2.0);   // the panel's hold ends, the operator re-reads the machine
        }
    }
    lexui::UiPanel panel = processor->readPanel();
    std::printf("panel: remote %d valid %d leds", int(panel.remote), int(panel.valid));
    for (uint8_t b : panel.leds) {
        std::printf(" %02x", b);
    }
    std::printf(" indicators %02x %02x %02x %02x", panel.indicators[0], panel.indicators[1], panel.indicators[2], panel.indicators[3]);
    std::printf(" text '%.12s' '%.12s' labels '%.24s' positions", panel.text, panel.text + 12, panel.text + 24);
    for (uint8_t p : panel.positions) {
        std::printf(" %d", p);
    }
    std::printf(" pickup");
    for (int i = 0; i < 6; i++) {
        if ((panel.armed >> i) & 1) {
            std::printf(" %d", panel.pickup[i]);
        } else {
            std::printf(" live");
        }
    }
    std::printf(" program");
    for (int i = 0; i < 6; i++) {
        if ((panel.armed >> i) & 1) {
            std::printf(" %d", panel.programAt[i]);
        } else {
            std::printf(" live");
        }
    }
    std::printf("\n");
    if (hardware) {
        processor->uiCommands().setHardwareView(true);
    }
    lexui::UiSnapshot snapshot;
    processor->readUiSnapshot(snapshot);
    {
        const lexparams::MachineState &m = processor->scheduler().machine();
        std::printf("host: program %d variation %d; stored",
                    lexparams::toInt(lexparams::kProgram, processor->param(lexparams::kProgram)->getValue(), m.range()),
                    lexparams::toInt(lexparams::kVariation, processor->param(lexparams::kVariation)->getValue(), m.range()));
        for (int k = 0; k < m.sliderCount; k++) {
            std::printf(" %d", int(m.stored[k]));
        }
        std::printf("; positions");
        for (int k = 0; k < m.sliderCount; k++) {
            std::printf(" %d", int(m.sliders[k]));
        }
        std::printf("\n");
    }
    std::printf("status %d, program %d, variation %d, text '%s'; tasks dispatched %llu, rejected %llu, busy on %d\n",
                int(snapshot.status), snapshot.program, snapshot.variation, snapshot.statusText,
                (unsigned long long)processor->scheduler().dispatchedCount(),
                (unsigned long long)processor->scheduler().rejectedCount(), processor->scheduler().busyParam());

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor->createEditor());
    lexui::EditorView *view = findView(*editor);
    if (view == nullptr) {
        std::printf("no EditorView in the editor\n");
        return 1;
    }
    view->refresh();
    if (view->panel() != nullptr) {
        view->panel()->refresh();
    }
    if (!clicks.empty() && view->panel() != nullptr) {
        lexui::HardwarePanel &p = *view->panel();
        std::istringstream in(clicks);
        int index;
        while (in >> index) {
            if (index < 0 || index >= p.getNumChildComponents()) {
                std::printf("no panel child %d\n", index);
                return 1;
            }
            juce::Component &c = *p.getChildComponent(index);
            const juce::Point<float> at = c.getLocalBounds().getCentre().toFloat();
            auto event = [&](bool down) {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at,
                                        down ? juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier) : juce::ModifierKeys(),
                                        1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c, now, at, now, 1, false);
            };
            c.mouseDown(event(true));
            run(0.1);
            c.mouseUp(event(false));
            run(0.4);
        }
        run(2.0);
        lexui::UiPanel after = processor->readPanel();
        lexui::UiSnapshot s2;
        processor->readUiSnapshot(s2);
        std::printf("after clicks: text '%.12s' '%.12s' leds %02x %02x %02x %02x; program %d variation %d\n", after.text,
                    after.text + 12, after.leds[0], after.leds[1], after.leds[2], after.leds[3], s2.program, s2.variation);
        view->refresh();
        p.refresh();
    }
    juce::Component *held = nullptr;
    auto mouse = [](juce::Component &c, bool down) {
        const juce::Point<float> at = c.getLocalBounds().getCentre().toFloat();
        const auto now = juce::Time::getCurrentTime();
        juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), at,
                           down ? juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier) : juce::ModifierKeys(), 1.0f, 0.0f,
                           0.0f, 0.0f, 0.0f, &c, &c, now, at, now, 1, false);
        if (down) {
            c.mouseDown(e);
        } else {
            c.mouseUp(e);
        }
    };
    if (hold >= 0 && view->panel() != nullptr && hold < view->panel()->getNumChildComponents()) {
        held = view->panel()->getChildComponent(hold);
        mouse(*held, true);
    }
    save(editor->createComponentSnapshot(editor->getLocalBounds()), outDir.getChildFile("editor-window.png"));
    if (hardware && view->panel() != nullptr) {
        lexui::HardwarePanel &p = *view->panel();
        save(p.createComponentSnapshot(p.getLocalBounds(), true, 2.0f), outDir.getChildFile("panel.png"));
    }
    if (held != nullptr) {
        mouse(*held, false);
    }
    juce::Component &content = view->content();
    content.setSize(content.getWidth(), view->contentHeight());
    view->refresh();
    save(content.createComponentSnapshot(content.getLocalBounds()), outDir.getChildFile("editor-full.png"));
    editor.reset();
    processor.reset();
    support.deleteRecursively();
    return 0;
}
