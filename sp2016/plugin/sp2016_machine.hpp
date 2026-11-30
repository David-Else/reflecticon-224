// The SP2016 as a kit::Machine: sp::Machine (core/sp2016.hpp) at the unit's 39,051 Hz behind the
// kit's rate bridge. Each program is the unit's own ROM code: a knob change re-runs that program's
// handlers to make the microcode words, then the datapath runs them.
//
// Parameters: the program, then every program's knobs in one flat list (a knob of another program
// reads blank), then the output level. Stereo in (some programs sum to mono, as on the unit), stereo
// out, the reverb only: the kit's Mix blends in the dry signal.
#pragma once
#include "../../shared/core/machine.hpp"

namespace sp2016plug {

const kit::MachineType& machine_type();

}  // namespace sp2016plug
