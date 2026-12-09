// The Eventide H949 Harmonizer as a kit::Machine: h949::Unit (core/unit.hpp: the HD921 CPU running the
// unit's own micro-program from its ten PROMs, the HA931 control logic and analog path, the HP941 feedback
// loop) with the front panel's controls as parameters.
//
// The front panel is the whole user interface of the unit: knobs, push-on / push-off buttons and the
// PITCH RATIO display. Every control is a host parameter under its own name; the hardware panel
// (h949_panel.hpp) draws them, and its buttons ask for parameter changes (adopt_through_params).
//
// Mono in (the unit's one input), stereo out: MAIN OUTPUT and DELAY ONLY OUTPUT (left and right, or either
// on both, by the Outputs setting). Levels: host full scale at the input is the level that lights LIMIT with
// INPUT LEVEL fully clockwise; the output is scaled so that the unit passes a 1 kHz tone at its own level
// there (the compander's 2:1 and 1:2 cancel).
#pragma once
#include "../../shared/core/machine.hpp"

namespace h949plug {

const kit::MachineType& machine_type();

}  // namespace h949plug
