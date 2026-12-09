// What a machine plugin provides to the kit, JUCE-free. One kit::Machine is one booted unit: the
// emulator behind a rate bridge, with its own control/audio hand-offs.
//
// Threads (kit::Host keeps to these):
//   control  boot (MachineType::boot), prepare(), set_params(), readouts(), presets(), state().
//            Never two at once (Host holds one mutex for all of them), never on the audio thread.
//            set_params() may run concurrently with process(): the machine hands its results to
//            the audio side itself (kit::Mailbox), and may take milliseconds (firmware runs).
//   audio    process(), and midi() before it for a machine that takes MIDI. Never blocks,
//            allocates or prints. Before the first prepare() it is not called.
// prepare() is never concurrent with process().
#pragma once
#include "panel.hpp"
#include "roms.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kit {

struct Param {
    enum Kind { Int, Choice, Bool, Float };
    std::string id, name;
    Kind kind = Int;
    float min = 0, max = 1, def = 0;
    std::vector<std::string> choices;   // Choice: the names (min = 0, max = size - 1)
    std::string unit;                   // Float/Int: shown after the value when no readout
    std::string help;                   // the editor's tooltip: what the control does (describe())
    std::string group, short_name;      // the editor's box for it, and its name there (group())
    int group_pos = 0;                  // its place in the box: the order group() lists them in
    std::string section;                // a sub-heading inside the box, drawn above the first of a run that shares it
    bool momentary = false;             // Bool: a push button, on while held (momentary())
    std::string button;                 // its label
    bool tempo_sync = false;            // a time (ms) or rate (Hz) the host tempo may set (tempo_sync())
    bool soft = false;                  // a slot the machine's setting gives its meaning (soft()): named by
                                        // Readouts::label
    bool hidden = false;                // a host parameter the editor never shows (one that does nothing on this computer)
    bool no_default = false;            // no value is a fitting default (a setting whose meaning is the loaded program's): double-click does not reset it
    bool listed = false;                // Int: its values are names the machine gives (Readouts::choices), such
                                        // as programs by name: a list, left out while there are none to show
};

// A box in the editor for related controls (a channel's), two boxes to a row in Info::groups order,
// the controls named shorter inside it, in the order listed: group(i.params, "Channel A", {{"delayA", "Delay"}, ...}).
inline void group(std::vector<Param>& params, const char* name,
                  std::initializer_list<std::pair<const char*, const char*>> members) {
    int pos = 0;
    for (auto& [id, short_name] : members) {
        for (auto& p : params)
            if (p.id == id) p.group = name, p.short_name = short_name, p.group_pos = pos;
        pos++;
    }
}

// Bool controls that are push buttons on the hardware, on while held: {{"id", "button label"}, ...}.
inline void momentary(std::vector<Param>& params, std::initializer_list<std::pair<const char*, const char*>> buttons) {
    for (auto& [id, label] : buttons)
        for (auto& p : params)
            if (p.id == id) p.momentary = true, p.button = label;
}

// Times in ms, or rates in Hz (one cycle per note), that may follow the host tempo: each gets a
// Sync menu (off or a note value).
inline void tempo_sync(std::vector<Param>& params, std::initializer_list<const char*> ids) {
    for (auto* id : ids)
        for (auto& p : params)
            if (p.id == id) p.tempo_sync = true;
}

// Soft parameters: slots whose meaning the machine's current setting gives (an algorithm's parameter
// list, as on a unit with one knob and a parameter number). The editor names each by its
// Readouts::label and gives its box a wider name column; the host shows "label value" as its text
// while the value is the current one. Its host name stays the table's, as hosts key automation by it.
// With Info::hide_unused the slots the setting does not use (readout "") leave the editor; a slot whose
// values are names gets a list through Readouts::choices (`values` maps them onto a Float slot).
inline void soft(std::vector<Param>& params, std::initializer_list<const char*> ids) {
    for (auto* id : ids)
        for (auto& p : params)
            if (p.id == id) p.soft = true;
}

// Tooltips by parameter id, after the table: describe(i.params, {{"decay", "..."}, ...}).
inline void describe(std::vector<Param>& params, std::initializer_list<std::pair<const char*, const char*>> help) {
    for (auto& [id, text] : help)
        for (auto& p : params)
            if (p.id == id) p.help = text;
}

struct Preset {
    std::string name;
    std::vector<float> values;   // plain values for the first values.size() params, in table order
    float mix = -1;              // the kit's wet/dry in % (e.g. 30 for an echo), < 0 = leave it
};

// What the machine shows besides its parameters, refreshed after each set_params().
struct Readouts {
    // per parameter, in table order: the machine's own text for the value (e.g. the firmware's
    // display digits), "" = the parameter does nothing in this setting; only spaces = it is in use and
    // its control says it all (a switch), so nothing is shown beside it
    std::vector<std::string> param;
    // per parameter, in table order: a soft parameter's name in the current setting ("Decay"), or "" =
    // the table's (Param::short_name or name). Read only for Param::soft; may be left empty.
    std::vector<std::string> label;
    std::string panel;    // the front panel's display as text, or "" (for tests and logs; the editor does not show it)
    std::string status;   // a line for the user (program, warnings), or ""
    // Optional, per parameter in table order: what the editor offers for it now, where the machine
    // knows better than the parameter's fixed range (a firmware whose settings change with its
    // program). The same pointer while nothing in it changes, so the editor rebuilds only then.
    struct Choice {
        int top = -1;                     // the highest plain value that does anything now; -1: the parameter's max
        std::vector<std::string> names;   // a name for each plain value from the parameter's min: shown as a list
        std::vector<float> values;        // or, as long as names, the plain value each name stands for (a Float
                                          // slot whose range the setting maps onto: soft parameters)
        std::optional<std::string> section;   // the sub-heading over it now, in place of Param::section
        bool meter = false;   // a value the unit measures (a compressor's gain change): its readout alone, no control
    };
    std::shared_ptr<const std::vector<Choice>> choices;
};

class Machine {
public:
    virtual ~Machine() = default;

    // ---- control thread ----
    // Allocates. host_rate in Hz, max_block the host's largest block.
    virtual void prepare(int host_rate, int max_block) = 0;
    // All parameter values (plain), in table order; called with the full set whenever any changes,
    // and once before the machine is first heard.
    virtual void set_params(const std::vector<float>& values) = 0;
    // Host samples from input to output (rounded); valid after prepare().
    virtual long latency() const = 0;
    virtual Readouts readouts() const { return {}; }
    // true if the readouts change on their own (a machine set by typing keys shows the result only
    // once the firmware has taken them): the host then refreshes them every ~50 ms, not only after
    // set_params().
    virtual bool live_readouts() const { return false; }
    // How long the machine rings on after its input stops, in seconds, in the settings it now holds
    // (infinity: for good, e.g. a freeze). The plugin tells the host, which uses it for bounces and
    // for when to stop processing. Negative: no figure of its own, Info::tail_seconds stands.
    virtual double tail_seconds() const { return -1; }
    // Factory presets known once booted (e.g. read from the firmware's own table).
    virtual std::vector<Preset> presets() const { return {}; }
    // Machine state for the session beyond the parameters (e.g. battery RAM), handed back to boot.
    virtual std::string state() const { return {}; }

    // ---- hardware panel (panel.hpp; only for a machine whose Info::panel has elements) ----
    // A panel key went down or up (PanelElement::id of a Key). Holds and chords are the caller's:
    // every down gets its up, in any order, any number held at once. The machine queues it for
    // whichever thread runs the emulation and keeps a press down long enough for the firmware's
    // scan to see it, however short the click. Control thread (Host's worker).
    virtual void panel_key(int /*id*/, bool /*down*/) {}
    // A panel pot or switch that is not a host parameter (PanelInput::id), in its min..max.
    // Called with every input's value once after boot, then on each change. Control thread.
    virtual void panel_input(int /*id*/, float /*value*/) {}
    // What the panel shows now. Control thread; the Host's worker polls it ~30 times a second.
    virtual PanelState panel() const { return {}; }
    // What PanelState::adopt means for this machine.
    //   false  the machine already holds those settings (its firmware took the keys): the host
    //          writes them into its parameters and does not send them back, so nothing is retyped.
    //   true   the panel only asks for them: the machine takes a setting when it comes back
    //          through set_params(), so the host calls set_params() once it has adopted them.
    virtual bool adopt_through_params() const { return false; }
    // With adopt_through_params() false: the host has written PanelState::adopt into its parameters
    // (`values`, all of them, in table order) and will not send them through set_params(). A machine
    // that compares set_params() with what the host last sent, to tell the host's own moves, takes
    // these as what the host last sent, or it would hear the adopted values as edits the next time
    // set_params() comes (a memory chosen after it would load with the old one's settings).
    virtual void adopted(const std::vector<float>& /*values*/) {}

    // ---- audio thread ----
    // in: Info::inputs channel pointers (the host's channels mixed down when inputs = 1).
    // in and out may alias.
    virtual void process(const float* const* in, float* out_l, float* out_r, int n) = 0;
    // MIDI from the host (only for a machine whose Info::midi_input is set): one event's raw bytes
    // (a message, or a SysEx as the host gave it), `offset` host samples after the start of the
    // next process() call, which follows. Any number per block, in time order. A machine behind a
    // rate bridge stamps it with RateBridgeT::internal_time(offset) and keeps it in a kit::MidiQueue
    // (midi.hpp) for its render. Never blocks or allocates.
    virtual void midi(const uint8_t* /*bytes*/, int /*n*/, int /*offset*/) {}
};

struct Info {
    std::string name;          // shown in the editor
    std::string state_tag;     // root of the saved state; never change it after release
    std::string settings_name; // folder/file for remembered ROM paths (Application Support)
    std::string rom_env;       // environment variable naming a ROM folder, e.g. "DN780_ROMPATH"
    int inputs = 2;            // 1 = the host's input mixed to mono
    double tail_seconds = 5;
    std::vector<Param> params;
    std::vector<RomSpec> roms;
    std::string about;         // one or two lines for the editor (what it is, non-affiliation)
    PanelLayout panel;         // the front panel for hardware mode; no elements = easy mode only
    std::vector<std::string> groups;   // the editor's boxes in order (Param::group), two to a row
    std::string mix_group;             // the box for the kit's Mix control, if any
    bool own_mix = false;   // the unit mixes direct and effect itself (its own knobs): no kit Mix, one wet/dry
    // The unit is played from MIDI (notes, controllers): the plugin takes MIDI from the host and hands
    // it to Machine::midi(). Needs MIDI_INPUT in add_machine_plugin(...) as well (kit.cmake).
    bool midi_input = false;
    // The editor leaves out the controls whose readout is "" (the machine's way of saying a control
    // does nothing now, e.g. a setting the running program lacks) and the boxes left empty, instead
    // of dimming them; the layout follows as that changes.
    bool hide_unused = false;
    // Pages of boxes: buttons at the top choose one; a box whose name starts with a page's prefix
    // shows only on that page (its name shown without the prefix), the other boxes always.
    // With hide_unused, a page none of whose boxes has a row shown leaves the bar (a unit joined to
    // another), and the first page with rows is shown in its place.
    struct Page {
        std::string label, prefix;
    };
    std::vector<Page> pages;
    // Boxes as wide as two (Param::group names, prefix included): their rows run down the left half,
    // then the right, so one long list (an algorithm's parameters) reads in order. Such a box goes
    // under everything before it, the boxes after it under it.
    std::vector<std::string> wide_groups;
};

struct MachineType {
    Info info;
    // A booted machine, or nullptr and *err. `state` is from a saved session (Machine::state), or "".
    std::unique_ptr<Machine> (*boot)(const RomSet& roms, const std::string& state, std::string* err) = nullptr;
};

}  // namespace kit
