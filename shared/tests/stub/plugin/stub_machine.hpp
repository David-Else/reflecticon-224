// The kit's test machine: not a real unit. A small machine with everything the kit handles, so the
// kit's checks (shared/tests/check_kit.cpp, web/tests/node_check.mjs) run with no ROMs of anyone's:
//   - its own rate (32 kHz) behind the rate bridge, stereo in and out;
//   - one "ROM" of 16 bytes, a table of delay times the test writes itself (stub::rom_bytes());
//   - parameters of each kind, readouts, a control-to-audio mailbox;
//   - a hardware panel with a pot, an LED and a key that sets a parameter the way the StarGate's
//     keys do (asked for on the panel, taken in set_params: Machine::adopt_through_params);
//   - an LED blinked from std::chrono::steady_clock, as real panels time their meters and holds:
//     the web worklet has to supply that clock (web/page/worklet.mjs).
// The sound is a feedback delay per channel.
#pragma once
#include "../../../core/machine.hpp"
#include <cstdint>
#include <vector>

namespace stubplug {

enum Param { Gain, Time, Feedback, Mute, NumParams };
enum Key { KeyMute = 1, KeyTime = 2 };   // MUTE toggles; TIME steps to the next of the four, round
enum Led { LedMute = 0, LedClock = 1, NumLeds = 2 };

// The 16-byte table a test supplies as the machine's ROM: delay times in ms, four used.
std::vector<uint8_t> rom_bytes();

const kit::MachineType& machine_type();

}  // namespace stubplug
