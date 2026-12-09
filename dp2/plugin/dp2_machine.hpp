// The DP/2 as a kit::Machine: dp2::Engine (core/engine.hpp), the unit's own OS on an emulated HD6303
// loading its two ES5510s, at the unit's 35,720.9 Hz behind the kit's rate bridge.
//
// The selection is loaded the way a MIDI controller loads it, as the User's Guide names it: the 2-Unit
// Preset (0-199, a program change on channel 1, CC 32 for the bank) or the Configuration (0-199, channel 3),
// each a menu of the names the unit holds after -1 (the other kind's), choosing one setting the other to
// -1; the preset menu lists the 200 2-Unit Presets. Per unit A and B: a 1-Unit Preset (0-199, a menu of
// the 200 names) in a configuration whose units take them (the 2-source ones), by a program change on the unit's
// channel (52 is loaded first when another runs, as the User's Guide selects 1-Unit Presets); the
// bypass, as the unit's key on the panel; its mode (bypass passes the input dry, kill passes nothing),
// the configuration's "(b)ypass (k)ill" page; and 24 parameter slots, the loaded algorithm's own entries
// in the order of its edit pages, each set through the OS's SysEx parameter change. The slots are soft:
// each row is named for its entry ("Decay", "LFO Rate") from a catalog of every algorithm made at boot,
// and shows its value ("2.15 sec"), both drawn by the OS's own page code on a side CPU
// (core/pagereader.h, core/catalog.h); an entry whose values are names ("Out-of-Phase" / "In-Phase") is a
// menu of them; a load offers its values back to the host; GainChange, a meter, is its readout alone.
// INPUT 1, INPUT 2 and OUTPUTS are the front-panel pots around the converters; the inputs' signal and peak
// LEDs follow the converters. Stereo in, stereo out. What is chosen on the panel comes back to the host
// (the 2-Unit Preset, or the configuration and each unit's 1-Unit Preset; the parameters, the bypass), and
// a saved session reopens on it. Everything else (writing presets, the MIDI settings) is on the hardware
// panel, as on the unit, and is kept in the battery RAM with the session, edits included.
#pragma once
#include "../../shared/core/machine.hpp"

namespace dp2plug {

const kit::MachineType& machine_type();

}  // namespace dp2plug
