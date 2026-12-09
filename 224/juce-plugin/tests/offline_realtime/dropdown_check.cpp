// The editor's dropdowns against a booted machine, without a host or a
// window (issue #11: picks from the program, variation and firmware boxes
// were lost, or rebooted the running firmware).
//
//   dropdown_check ROM_DIR
//
// A pick is made the way the box's popup makes it (the box takes the id, and
// JUCE delivers onChange later), and the checks put a snapshot refresh in
// between where a 20 Hz editor timer can:
//   1. a program picked, onChange first: the box shows the pick (not the old
//      program) while it loads, is never blank, the pages stay, and the
//      machine loads the pick;
//   2. a program picked, a refresh before onChange: the machine loads the pick;
//   3. a firmware set picked, a refresh before onChange: the picked set boots,
//      not the running one again, and the box shows it while it boots;
//   4. the machine stops naming its program (a 224 left in CALL by a load that
//      did not finish; the scheduler reads the machine only between tasks, so
//      a normal load never shows it): the box keeps the program, the pages stay.
// Exit status 0 when every check passes.
#include "PluginProcessor.h"
#include "embedded.hpp"
#include "../../editor/editor_view.hpp"
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace {

lexui::EditorView *findView(juce::Component &editor) {
    for (int i = 0; i < editor.getNumChildComponents(); i++) {
        auto *view = dynamic_cast<lexui::EditorView *>(editor.getChildComponent(i));
        if (view != nullptr) {
            return view;
        }
    }
    return nullptr;
}

struct Boxes {
    juce::ComboBox *firmware = nullptr;
    juce::ComboBox *program = nullptr;
    juce::ComboBox *variation = nullptr;
    int sliders = 0;   // slider widgets on the program's pages
};

Boxes findBoxes(juce::Component &content) {
    Boxes b;
    std::vector<juce::ComboBox *> others;
    for (int i = 0; i < content.getNumChildComponents(); i++) {
        juce::Component *child = content.getChildComponent(i);
        if (auto *box = dynamic_cast<juce::ComboBox *>(child)) {
            if (box->getTextWhenNothingSelected() == "(no firmware yet)") {
                b.firmware = box;
            } else if (box->getTextWhenNoChoicesAvailable() == "(no catalog for this firmware)") {
                b.program = box;
            } else if (!box->getTooltip().startsWith("Which of the machine's four outputs")) {
                others.push_back(box);
            }
        } else if (auto *slider = dynamic_cast<juce::Slider *>(child)) {
            if (slider->getSliderStyle() == juce::Slider::LinearHorizontal &&
                slider->getTextBoxPosition() == juce::Slider::NoTextBox) {
                b.sliders++;
            }
        }
    }
    if (others.size() == 1) {
        b.variation = others[0];
    }
    return b;
}

int failures = 0;

void report(bool ok, const std::string &what) {
    std::printf("  %s  %s\n", ok ? "pass" : "FAIL", what.c_str());
    if (!ok) {
        failures++;
    }
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: dropdown_check ROM_DIR\n");
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI gui;
    setenv("LEXICON224_ROMPATH", argv[1], 1);
    juce::File support = juce::File::createTempFile("lexplug-support");
    support.createDirectory();
    setenv("LEXICON224_SUPPORT_DIR", support.getFullPathName().toRawUTF8(), 1);

    auto processor = std::make_unique<PluginProcessor>();
    processor->setPlayConfigDetails(2, 2, 48000.0, 512);
    processor->prepareToPlay(48000.0, 512);
    if (!processor->wait_for_boot(300.0)) {
        std::printf("boot did not finish\n");
        return 1;
    }
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor->createEditor());
    lexui::EditorView *view = findView(*editor);
    if (view == nullptr) {
        std::printf("no EditorView in the editor\n");
        return 1;
    }

    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    juce::Random random(1);
    // One host block of noise, then the message thread's turn (processor
    // timer, editor timer), as the timers would interleave them.
    auto block = [&]() {
        for (int c = 0; c < 2; c++) {
            for (int i = 0; i < 512; i++) {
                buffer.setSample(c, i, (random.nextFloat() * 2.0f - 1.0f) * 0.1f);
            }
        }
        processor->processBlock(buffer, midi);
        processor->service_message_thread();
        view->refresh();
    };
    auto snapshot = [&]() {
        lexui::UiSnapshot s = lexui::defaultSnapshot();
        processor->readUiSnapshot(s);
        return s;
    };
    // Run until the operator is idle with nothing pending (or `seconds` of
    // machine time); `each` sees every block.
    auto settle = [&](double seconds, const std::function<void()> &each) {
        int blocks = int(seconds * 48000.0 / 512.0);
        int quiet = 0;
        for (int b = 0; b < blocks && quiet < 20; b++) {
            block();
            if (each) {
                each();
            }
            lexparams::Published pub = processor->scheduler().channel().read();
            bool idle = pub.ready != 0 && pub.busyParam < 0 && pub.pendingMask == 0;
            quiet = idle ? quiet + 1 : 0;
        }
    };
    auto boxes = [&]() { return findBoxes(view->content()); };
    // An enabled item of `box` other than the one shown (0 = none).
    auto anotherItem = [](juce::ComboBox &box) {
        for (int i = 0; i < box.getNumItems(); i++) {
            int id = box.getItemId(i);
            if (id > 0 && id != box.getSelectedId() && box.isItemEnabled(id)) {
                return id;
            }
        }
        return 0;
    };

    settle(5.0, nullptr);
    // The original 224 (v4.4) first: its program loads pass through CALL, where
    // the machine names no program.
    {
        Boxes b = boxes();
        for (int i = 0; b.firmware != nullptr && i < b.firmware->getNumItems(); i++) {
            int id = b.firmware->getItemId(i);
            if (b.firmware->getItemText(i).startsWith("224 v4.4") && b.firmware->isItemEnabled(id)) {
                if (snapshot().selectedRomSet != id - 1) {
                    processor->uiCommands().selectRomSet(id - 1);
                    processor->wait_for_boot(300.0);
                    settle(5.0, nullptr);
                }
                break;
            }
        }
    }
    {
        lexui::UiSnapshot s = snapshot();
        Boxes b = boxes();
        std::printf("booted: set %d of %d, program %d, status %d; boxes firmware %d program %d variation %d, %d sliders\n",
                    s.selectedRomSet, s.romSetCount, s.program, int(s.status), b.firmware != nullptr,
                    b.program != nullptr, b.variation != nullptr, b.sliders);
        if (b.firmware == nullptr || b.program == nullptr || s.program < 0) {
            std::printf("the editor or the machine is not as expected\n");
            return 1;
        }
    }

    // A pick as the box's popup makes it: the box takes the id at once, and
    // JUCE calls onChange later (ComboBox notifies asynchronously). `before`
    // runs in between, as a timer tick can.
    auto pick = [&](juce::ComboBox &box, int id, const std::function<void()> &before) {
        box.setSelectedId(id, juce::dontSendNotification);
        if (before) {
            before();
        }
        if (box.onChange) {
            box.onChange();
        }
    };
    auto tick = [&]() {
        processor->service_message_thread();
        view->refresh();
    };

    // 1. A program pick, onChange delivered first (the first load the plugin makes).
    {
        std::printf("1. program picked, onChange first\n");
        Boxes b = boxes();
        int id = anotherItem(*b.program);
        pick(*b.program, id, nullptr);
        int shownOther = 0, blank = 0, noPages = 0, unknown = 0, samples = 0;
        settle(30.0, [&]() {
            Boxes now = boxes();
            lexui::UiSnapshot s = snapshot();
            samples++;
            if (s.program < 0) {
                unknown++;
            }
            if (now.program->getSelectedId() == 0) {
                blank++;
            } else if (now.program->getSelectedId() != id && s.program != id - 1) {
                shownOther++;
            }
            if (now.sliders == 0) {
                noPages++;
            }
        });
        lexui::UiSnapshot s = snapshot();
        std::printf("   %d refreshes during the load, the machine naming no program in %d\n", samples, unknown);
        report(s.program == id - 1, "the machine loaded the pick (" + std::to_string(id - 1) + "; it has " +
                                        std::to_string(s.program) + ")");
        report(shownOther == 0, "the box showed the pick while it loaded (another program in " +
                                    std::to_string(shownOther) + " refreshes)");
        report(blank == 0, "the box was never blank (" + std::to_string(blank) + " refreshes)");
        report(noPages == 0, "the pages stayed (none in " + std::to_string(noPages) + " refreshes)");
    }

    // 2. A program pick, a refresh before onChange.
    {
        std::printf("2. program picked, a refresh before onChange\n");
        Boxes b = boxes();
        int id = anotherItem(*b.program);
        pick(*b.program, id, tick);
        settle(30.0, nullptr);
        lexui::UiSnapshot s = snapshot();
        report(s.program == id - 1, "the machine loaded the pick (" + std::to_string(id - 1) + "; it has " +
                                        std::to_string(s.program) + ")");
    }

    // 3. A firmware pick, a refresh before onChange.
    {
        std::printf("3. firmware set picked, a refresh before onChange\n");
        Boxes b = boxes();
        int running = snapshot().selectedRomSet;
        int id = anotherItem(*b.firmware);
        std::printf("   running set %d, picking %d (%s)\n", running, id - 1,
                    b.firmware->getItemText(b.firmware->indexOfItemId(id)).toRawUTF8());
        pick(*b.firmware, id, tick);
        int shownOther = 0, samples = 0;
        while (!processor->wait_for_boot(0.05)) {
            tick();
            samples++;
            if (boxes().firmware->getSelectedId() != id) {
                shownOther++;
            }
        }
        settle(5.0, nullptr);
        lexui::UiSnapshot s = snapshot();
        report(s.selectedRomSet == id - 1, "the picked set runs (" + std::to_string(id - 1) + "; running " +
                                               std::to_string(s.selectedRomSet) + ")");
        report(samples > 0 && shownOther == 0, "the box showed the picked set while it booted (another in " +
                                                   std::to_string(shownOther) + " of " + std::to_string(samples) +
                                                   " refreshes)");
    }

    // 4. The machine stops naming its program: an editor fed the live
    //    snapshot with the program hidden.
    {
        std::printf("4. the machine stops naming its program\n");
        bool hide = false;
        lexui::EditorView hidden(
            lexplug::embeddedCatalogs(), lexplug::embeddedHelp(),
            [&](lexui::UiSnapshot &s) {
                processor->readUiSnapshot(s);
                if (hide) {
                    s.program = -1;
                }
            },
            processor->uiCommands());
        hidden.setSize(1040, 820);
        hidden.refresh();
        Boxes before = findBoxes(hidden.content());
        int was = before.program->getSelectedId();
        hide = true;
        processor->service_message_thread();
        hidden.refresh();
        Boxes after = findBoxes(hidden.content());
        int is = after.program->getSelectedId();
        report(was > 0 && is == was,
               "the box keeps the program (" + std::to_string(was - 1) + " -> " + std::to_string(is - 1) + ")");
        report(before.sliders > 0 && after.sliders == before.sliders,
               "the pages stay (" + std::to_string(before.sliders) + " -> " + std::to_string(after.sliders) +
                   " sliders)");
    }

    editor.reset();
    processor.reset();
    support.deleteRecursively();
    std::printf("%s\n", failures == 0 ? "all checks pass" : "some checks FAIL");
    return failures == 0 ? 0 : 1;
}
