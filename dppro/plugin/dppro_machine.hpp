// The DP Pro as a kit::Machine: dppro::Engine (core/engine.hpp), the unit's own OS 1.10 on an emulated MC68340 loading
// its two ESP2 effect chips, at the unit's 48 kHz behind the kit's rate bridge.
//
// The effect (the 134 in ROM) is recalled the way the Select Effect page recalls it; each chip's algorithm, variation,
// mixer and algorithm parameters, Set Tweak slots, Tweak knob and four modulation slots, and the two LFOs, are set
// through the OS's own routines, so the unit's display follows. Names, ranges and value texts come from the OS's own
// page drawer, run on a second CPU context (core/pages.hpp). Everything else (the user banks, saving, the System/MIDI
// pages, Find Effect, routing) is on the hardware panel, as on the unit, and is kept in the RAM with the session.
#pragma once
#include "../../shared/core/machine.hpp"

namespace dpproplug {

const kit::MachineType& machine_type();

}  // namespace dpproplug
