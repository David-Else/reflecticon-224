// The Behringer REV2496 V-Verb as a kit::Machine: vverb::Unit (core/vverb_unit.hpp), the whole unit
// running live from the user's flash image, the ARM control firmware and the SHARC DSP program both.
//
// Parameters: engine A's and engine B's memory (1-200), a combi (0 = none, 1-200), which DSP serial
// ports the plugin's audio goes in and out of. The SHARC program runs translated to native code (JIT)
// wherever the translator is built (arm64) and the host allows it, interpreted elsewhere: the same
// output bit for bit, so it is not a setting. Memories and combis are chosen as the unit chooses them from MIDI: Bank Select and
// Program Change on the firmware's own channel for each engine and for the combis, played into the
// emulated UART at MIDI speed. The firmware then loads the DSP over its host link as it does on the
// hardware (about a second of unit time per change, with the unit's own mute).
//
// The front panel (vverb_panel.hpp) plays the unit's own keys, encoders, LCD and LEDs through the
// firmware's panel chain; a memory chosen there is offered back to the host's parameters.
//
// Not offered yet (core/SOURCE.md): the clock rate (the firmware's own setting from the flash image
// is used), the web page.
#pragma once
#include "../../shared/core/machine.hpp"

namespace vverb {
class Unit;
}

namespace vverbplug {

const kit::MachineType& machine_type();

// The display's text for value v in slot `slot` of the algorithm engine e is running, made by the
// firmware's own drawing code on the unit's ARM core (vv7::System::call); out holds 24 chars. false
// if it cannot be had now (the core mid-instruction) or nothing was drawn. The machine uses it
// between DSP blocks; the checks call it directly.
bool display_text(vverb::Unit& u, int engine, int slot, int v, char* out);
// how many slots the algorithm engine e is running has (0: not known)
int display_slots(vverb::Unit& u, int engine);
// the NRPN number of that slot (-1: none)
int display_slot_nrpn(vverb::Unit& u, int engine, int slot);
// that slot's highest value in the running algorithm (-1: none)
int display_slot_max(vverb::Unit& u, int engine, int slot);
// whether the editor offers the setting with this NRPN number as a list of the display's names
bool setting_named(int nrpn);
// For the checks: machines run the SHARC program interpreted (on) or translated where they can (off,
// the default) from their next set_params(). check_machine compares the two bit for bit.
void set_interpreted(bool on);

}  // namespace vverbplug
