// <target>_editor_shot OUT.png [param=value ...] [hardware] [press=K1,K2,...]: the editor on a booted
// machine, offscreen, then a saved-state round trip into a fresh instance (ROMs from $<rom_env> or
// the remembered paths). Not shipped. Values are plain (e.g. decay=20). `hardware` shows the
// hardware panel; `press=` presses panel keys (decimal or 0x ids) in turn, 150 ms each, 250 ms
// apart, with audio running, then lets 1.5 s pass and adopts what the panel set. `wait=3` plays 3 s more first; `bpm=120` plays as
// a host at that tempo (for the Sync menus, e.g. delayASync=6). `preset=3` applies the machine's third preset
// (1-based, after the other settings) and lists them all. `page=1` shows the editor's second page.
// `level=1` plays the test tone (left input) at full scale instead of 0.1, for the meters.
// `callback` acts as a host that takes the
// state from inside every parameter change (CallsBack). `momentary` clicks each push button in the
// easy controls and closes the editor at once: the parameter must be off again by then.
// Before the shot it adopts what the unit holds, as the plugin's timer does, so sliders show it.
//
// <target>_editor_shot fit[=1512x900] [presets[=N]] [sweep=PARAM:FROM:TO] [wait=1] [param=value ...]: no
// shot; instead every page with a button (Info::pages) and the hardware view, at scale 1, must fit WxH
// points; `fit` alone is 1512x900 (a 14" MacBook Pro's 1512 x 982 screen less its menu bar, Dock and a
// title bar; kit_editor.cpp, kMaxEditorH). It measures the editor as set; with `presets` each factory
// preset in turn as well (`presets=5`: every 5th), 2 s of audio after each; with `sweep` it steps PARAM
// through FROM..TO, 1 s of audio after each value (`wait` sets either time); an adopt before each
// measurement. Prints every size; exit 1 if any is larger. With no ROMs found (an empty
// CFFIXED_USER_HOME, say) it measures the editor a new user first sees.
#include "kit_processor.hpp"
#include <juce_audio_utils/juce_audio_utils.h>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

// `callback`: a host that takes the plugin's state on every parameter change and gesture end, from
// inside the plugin's own call (as REAPER is reported to for its undo). The panel's adopt writes
// parameters this way; on the old kit it hung here for good.
struct CallsBack : juce::AudioProcessorListener {
    juce::AudioProcessor& p;
    int calls = 0;
    explicit CallsBack(juce::AudioProcessor& a) : p(a) {}
    void take() {
        juce::MemoryBlock st;
        p.getStateInformation(st);
        calls++;
    }
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override { take(); }
    void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int) override { take(); }
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override {}
};

struct FixedTempo : juce::AudioPlayHead {
    double bpm = 0;
    juce::Optional<PositionInfo> getPosition() const override {
        PositionInfo p;
        if (bpm > 0) p.setBpm(bpm);
        return p;
    }
};

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    std::unique_ptr<kit::Processor> proc(dynamic_cast<kit::Processor*>(createPluginFilter()));
    proc->setPlayConfigDetails(2, 2, 48000, 512);
    proc->prepareToPlay(48000, 512);
    juce::StringArray presses;
    FixedTempo tempo;
    double wait = 0;   // `wait=3`: seconds more of audio before the snapshot
    int preset = 0;    // `preset=3`: 1-based
    int fitW = 0, fitH = 0;   // `fit=1512x900`
    int presetStep = 0;       // `presets` / `presets=5`: with `fit`, every n-th factory preset as well
    juce::String sweepId;     // `sweep=config:0:51`
    int sweepFrom = 0, sweepTo = -1;
    bool waitGiven = false;
    float level = 0.1f;       // `level=1`: the test tone's peak
    proc->setPlayHead(&tempo);
    std::unique_ptr<CallsBack> callsBack;
    bool momentary = false;
    // the first argument is the shot's file, or `fit`
    for (int i = argc > 1 && juce::String(argv[1]).startsWith("fit") ? 1 : 2; i < argc; i++) {
        juce::String a(argv[i]);
        if (a == "hardware") {
            proc->setHardwareMode(true);
            continue;
        }
        if (a.startsWith("page=")) {   // the editor's page (Info::pages), 0-based
            proc->editorPage = a.fromFirstOccurrenceOf("=", false, false).getIntValue();
            continue;
        }
        if (a == "momentary") {
            momentary = true;
            continue;
        }
        if (a == "callback") {
            callsBack = std::make_unique<CallsBack>(*proc);
            proc->addListener(callsBack.get());
            continue;
        }
        if (a.startsWith("level=")) {   // the test tone's peak (1 = full scale; left input only)
            level = a.fromFirstOccurrenceOf("=", false, false).getFloatValue();
            continue;
        }
        if (a.startsWith("wait=")) {
            wait = a.fromFirstOccurrenceOf("=", false, false).getDoubleValue();
            waitGiven = true;
            continue;
        }
        if (a == "fit" || a.startsWith("fit=")) {
            const auto wh = a.containsChar('=') ? a.fromFirstOccurrenceOf("=", false, false) : juce::String("1512x900");
            fitW = wh.upToFirstOccurrenceOf("x", false, false).getIntValue();
            fitH = wh.fromFirstOccurrenceOf("x", false, false).getIntValue();
            continue;
        }
        if (a.startsWith("sweep=")) {
            juce::StringArray t;
            t.addTokens(a.fromFirstOccurrenceOf("=", false, false), ":", "");
            if (t.size() == 3) sweepId = t[0], sweepFrom = t[1].getIntValue(), sweepTo = t[2].getIntValue();
            continue;
        }
        if (a == "presets" || a.startsWith("presets=")) {
            presetStep = a == "presets" ? 1 : std::max(1, a.fromFirstOccurrenceOf("=", false, false).getIntValue());
            continue;
        }
        if (a.startsWith("preset=")) {
            preset = a.fromFirstOccurrenceOf("=", false, false).getIntValue();
            continue;
        }
        if (a.startsWith("bpm=")) {
            tempo.bpm = a.fromFirstOccurrenceOf("=", false, false).getDoubleValue();
            continue;
        }
        if (a.startsWith("press=")) {
            presses.addTokens(a.fromFirstOccurrenceOf("=", false, false), ",", "");
            continue;
        }
        if (auto* p = proc->params.getParameter(a.upToFirstOccurrenceOf("=", false, false)))
            p->setValueNotifyingHost(p->convertTo0to1(a.fromFirstOccurrenceOf("=", false, false).getFloatValue()));
    }
    proc->updateSynced();
    proc->host().sync();
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    auto run = [&](double seconds) {
        for (int k = 0; k < int(seconds * 48000 / 512) + 1; k++) {
            for (int i = 0; i < 512; i++) buf.setSample(0, i, level * std::sin(float(i) * 0.05f)), buf.setSample(1, i, 0.f);
            proc->processBlock(buf, midi);
        }
    };
    run(0.43);
    if (preset > 0) {
        auto ps = proc->host().presets();
        for (size_t i = 0; i < ps.size(); i++) std::printf("  preset %zu: %s%s\n", i + 1, ps[i].name.c_str(), int(i) + 1 == preset ? "  <-" : "");
        if (preset <= int(ps.size())) proc->applyPreset(ps[size_t(preset - 1)]);
        proc->updateSynced();
        proc->host().sync();
        run(0.5);
    }
    for (auto& t : presses) {
        int id = t.trim().startsWithIgnoreCase("0x") ? t.trim().substring(2).getHexValue32() : t.trim().getIntValue();
        proc->host().panel_key(id, true);
        proc->host().refresh_panel();
        run(0.15);
        proc->host().panel_key(id, false);
        proc->host().refresh_panel();
        run(0.25);
    }
    if (!presses.isEmpty()) {
        run(1.5);
        proc->host().refresh_panel();
        proc->adoptPanelSettings();
        proc->host().sync();
        run(0.5);
    }
    run(wait);
    if (!presses.isEmpty() && wait > 0) {   // panels that time keys by the clock (a held reverb clear)
        juce::Thread::sleep(int(wait * 1000));
        proc->host().refresh_panel();
        proc->adoptPanelSettings();
        proc->host().sync();
        run(0.1);
    }
    proc->host().refresh_panel();
    proc->adoptPanelSettings();   // as the plugin's timer does: the sliders follow what the unit holds
    proc->host().sync();
    run(0.1);
    proc->host().refresh_panel();
    proc->host().refresh_readouts();
    if (fitW > 0 && fitH > 0) {
        auto* sp = sweepId.isEmpty() ? nullptr : proc->params.getParameter(sweepId);
        if (sweepId.isNotEmpty() && !sp) {
            std::printf("no parameter %s\n", sweepId.toRawUTF8());
            return 2;
        }
        const double settle = waitGiven ? wait : 1.0;
        int over = 0, measured = 0, tallest = 0, widest = 0;
        juce::String tallestAt;
        auto measure = [&](const juce::String& what) {
            auto one = [&](const juce::String& view) {
                proc->editorScale = 1.0f;
                std::unique_ptr<juce::AudioProcessorEditor> e(proc->createEditor());
                const int w = e->getWidth(), h = e->getHeight();
                const bool ok = w <= fitW && h <= fitH;
                std::printf("  %s %s, %s: %d x %d\n", ok ? "ok  " : "FAIL", what.toRawUTF8(), view.toRawUTF8(), w, h);
                over += !ok;
                measured++;
                widest = std::max(widest, w);
                if (h > tallest) tallest = h, tallestAt = what + ", " + view;
            };
            proc->setHardwareMode(false);
            const int pages = std::max(1, int(proc->info().pages.size()));
            for (int pg = 0; pg < pages; pg++) {
                proc->editorPage = pg;
                {
                    std::unique_ptr<juce::AudioProcessorEditor> probe(proc->createEditor());
                    if (proc->editorPage != pg) continue;   // nothing on it: the page has no button
                }
                one(proc->info().pages.empty() ? juce::String("easy controls")
                                               : "page " + juce::String(proc->info().pages[size_t(pg)].label));
            }
            if (proc->hasPanel()) {
                proc->setHardwareMode(true);
                one("hardware panel");
                proc->setHardwareMode(false);
            }
            proc->editorPage = 0;
        };
        if (!proc->host().has_machine()) std::printf("  (no machine running: %s)\n", proc->status().toRawUTF8());
        auto adopted = [&](double seconds) {   // audio, then what the unit holds, as the plugin's timer takes it
            proc->updateSynced();
            proc->host().sync();
            run(seconds);
            proc->host().refresh_panel();
            proc->adoptPanelSettings();
            proc->host().sync();
            run(0.1);
            proc->host().refresh_panel();
            proc->host().refresh_readouts();
        };
        if (!sp) measure("as set");
        for (int v = sweepFrom; sp && v <= sweepTo; v++) {
            sp->setValueNotifyingHost(sp->convertTo0to1(float(v)));
            adopted(settle);
            measure(sweepId + "=" + juce::String(v));
        }
        auto ps = proc->host().presets();
        if (presetStep <= 0) ps.clear();
        for (size_t i = 0; i < ps.size(); i += size_t(std::max(1, presetStep))) {
            proc->applyPreset(ps[i]);
            adopted(waitGiven ? wait : 2.0);
            measure("preset " + juce::String(int(i) + 1) + " " + juce::String::fromUTF8(ps[i].name.c_str()));
        }
        std::printf("%s: %d views measured, the tallest %d pt (%s), the widest %d pt; limit %d x %d\n",
                    over ? "FAIL" : "fit ok", measured, tallest, tallestAt.toRawUTF8(), widest, fitW, fitH);
        return over ? 1 : 0;
    }
    std::unique_ptr<juce::AudioProcessorEditor> ed(proc->createEditor());
    ed->setVisible(true);
    if (const char* sc = std::getenv("KIT_SHOT_SCALE"))   // the window resized by the user
        ed->setSize(int(ed->getWidth() * std::atof(sc)), int(ed->getHeight() * std::atof(sc)));
    auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 2.0f);
    juce::File out(juce::File::getCurrentWorkingDirectory().getChildFile(argc > 1 ? argv[1] : "editor.png"));
    out.deleteFile();
    {
        juce::FileOutputStream os(out);
        juce::PNGImageFormat().writeImageToStream(img, os);
    }
    auto before = proc->host().readouts();
    std::printf("%s, latency %d, status: %s\n  panel [%s]\n", out.getFullPathName().toRawUTF8(), proc->getLatencySamples(),
                proc->status().toRawUTF8(), before.panel.c_str());
    std::printf("  machine status [%s] readouts:", before.status.c_str());
    for (size_t i = 0; i < before.param.size() && i < proc->info().params.size(); i++)
        if (!before.param[i].empty()) std::printf(" %s=[%s]", proc->info().params[i].id.c_str(), before.param[i].c_str());
    std::printf("\n");
    if (proc->hasPanel()) {
        auto ps = proc->host().panel();
        std::printf("  hardware panel: valid %d, alpha [%s], LEDs lit:", int(ps.valid), ps.alpha.c_str());
        for (size_t i = 0; i < ps.leds.size(); i++)
            if (ps.leds[i]) std::printf(" %d", int(i));
        std::printf(", adopt serial %u\n  params:", ps.adopt_serial);
        for (auto& prm : proc->info().params)
            std::printf(" %s=%s", prm.id.c_str(), proc->params.getParameter(prm.id)->getCurrentValueAsText().toRawUTF8());
        std::printf("\n");
    }
    if (callsBack) {
        std::printf("  the host took the state %d times from inside parameter changes\n", callsBack->calls);
        proc->removeListener(callsBack.get());
    }
    ed.reset();
    bool momentaryOk = true;
    if (momentary) {   // each push button clicked, then the editor closed at once: the release is not left for later
        for (auto& prm : proc->info().params) {
            if (!prm.momentary) continue;
            const bool hw = proc->hardwareMode();
            proc->setHardwareMode(false);
            std::unique_ptr<juce::AudioProcessorEditor> e2(proc->createEditor());
            juce::TextButton* b = nullptr;
            for (auto* c : e2->getChildren())
                if (auto* t = dynamic_cast<juce::TextButton*>(c); t && t->getButtonText() == juce::String(prm.button.empty() ? prm.name : prm.button)) b = t;
            auto* param = proc->params.getParameter(prm.id);
            if (!b) {
                std::printf("  momentary %s: no button found\n", prm.id.c_str());
                momentaryOk = false;
                continue;
            }
            b->setState(juce::Button::buttonDown);
            const float held = param->getValue();
            b->setState(juce::Button::buttonNormal);
            const float clicked = param->getValue();   // on for half a second
            e2.reset();
            const float closed = param->getValue();
            const bool ok = held > 0.5f && clicked > 0.5f && closed < 0.5f;
            std::printf("  momentary %s: held %.0f, released %.0f, editor closed %.0f: %s\n", prm.id.c_str(), double(held), double(clicked),
                        double(closed), ok ? "ok" : "FAIL");
            momentaryOk = momentaryOk && ok;
            proc->setHardwareMode(hw);
        }
    }

    juce::MemoryBlock st;
    proc->getStateInformation(st);
    std::unique_ptr<kit::Processor> p2(dynamic_cast<kit::Processor*>(createPluginFilter()));
    p2->setStateInformation(st.getData(), int(st.getSize()));
    p2->setPlayConfigDetails(2, 2, 44100, 256);
    p2->prepareToPlay(44100, 256);
    auto after = p2->host().readouts();
    bool same = before.panel == after.panel && before.param == after.param;
    std::printf("state %d bytes; restored panel [%s]: %s\n", int(st.getSize()), after.panel.c_str(), same ? "same" : "DIFFERENT");
    if (!same)
        for (size_t i = 0; i < before.param.size() && i < after.param.size(); i++)
            if (before.param[i] != after.param[i])
                std::printf("  %s: [%s] -> [%s]\n", proc->info().params[i].id.c_str(), before.param[i].c_str(), after.param[i].c_str());
    p2.reset();
    proc.reset();
    return same && momentaryOk ? 0 : 1;
}
