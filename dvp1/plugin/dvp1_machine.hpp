// The DVP-1 as a kit::Machine: dvp1::Unit (core/dvp1.hpp), the whole unit (the uPD7811 host and its
// firmware, both TMS320M10 DSPs, the converters at the unit's own 21 739.13 Hz) running live behind
// the kit's rate bridge, played from MIDI as the unit is.
//
// Settings go in the way a user's do, as key presses typed by the machine's driver on the unit's
// own keys (PROGRAM / PARAMETER and the number keys, the mode, CHORUS and UNISON keys, UP / DOWN),
// and come back from the firmware's own state. The hardware panel (dvp1_panel.hpp) reaches every
// key, the VALUE EDITOR knob and the WRITE switch; the battery RAM (the 64 programs and the
// unit's last settings) is the machine state saved with the session.
#pragma once
#include "../../shared/core/machine.hpp"

namespace dvp1plug {

const kit::MachineType& machine_type();

}  // namespace dvp1plug
