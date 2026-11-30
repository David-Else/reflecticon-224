// The SST-282 Space Station as a kit::Machine: sst282::Machine (core/sst282.hpp) at its 96 kHz analog
// rate behind the kit's rate bridge. No firmware: fixed logic driven by two PROM tables, the user's
// images (MOM-1 U35, the tap delays; ADS-1 U19, the modulation gating).
//
// Parameters: the front panel (input level, LF and HF cut, direct, the four audition tap pots,
// reverb/echo feedback, MIXED/DRY, REVERB/ECHO, the 16 programs, the decay button, the echo time),
// then the model's options (delay modulation, the converter reference sag).
//
// Mono in, as on the unit; stereo out (odd audition taps left, even right).
#pragma once
#include "../../shared/core/machine.hpp"

namespace sst282plug {

const kit::MachineType& machine_type();

}  // namespace sst282plug
