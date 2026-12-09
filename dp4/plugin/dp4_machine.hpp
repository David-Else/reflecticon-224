// The DP/4 as a kit::Machine: dp4::Engine (core/engine.hpp), the unit's own OS on an emulated 6803
// loading its four ES5510s, at the unit's 35,720.9 Hz behind the kit's rate bridge.
//
// The configuration (0-51) and each unit's preset, loaded the way a MIDI controller loads them:
// program changes on channel 5 and channels 1-4. Their readouts are the names the unit's display
// shows. The DP/4's four inputs and four outputs meet the host's stereo pair through two choices:
// what feeds inputs 3/4, and which outputs the host hears. Each configuration holds its own mix of
// effect and direct sound. Everything else (editing, writing, the MIDI settings) is on the hardware
// panel, as on the unit, and is kept in the battery RAM with the session.
#pragma once
#include "../../shared/core/machine.hpp"

namespace dp4plug {

const kit::MachineType& machine_type();

}  // namespace dp4plug
