# Where the DVP-1 core comes from

Copied on 2026-12-08 from the private DVP-1 project (`~/code/00-next-verilog-sim-explore/korg-dvp1`,
not a git repository):

| Here | There | Changes |
|---|---|---|
| `core/dvp1.hpp`, `dvp1.cpp` | `core/` | none (the board: µPD7811 host, two TMS320M10s, mailboxes, converters, keys, LEDs) |
| `core/tms32010.h`, `tms32010.cpp` | `core/` | none (our TMS32010 interpreter, see below) |
| `core/third_party/upd7810/*` + `LICENSE-mame-upd7810` | `core/third_party/upd7810/` | none (MAME's µPD7810 core as ported by Lemus; its README says from where) |
| `core/settings.hpp` | — | new: the program record, the knob law and the panel's edit rules, from the firmware |
| `core/keyplan.hpp`, `core/engine.hpp` | — | new: the timed key and knob plan, and the kit's rate bridge with the closed-loop panel driver |

The DVP-1 project stays the master copy: re-copy the files above if it changes.

## Code by others

- **µPD7810 CPU core**: MAME's `upd7810` (Juergen Buchmueller, BSD-3-Clause, `third_party/upd7810/LICENSE-mame-upd7810`),
  taken out of MAME by the Lemus project's port script, with that project's corrections marked "Lemus" in the code.
- **MAME's skeleton driver** `src/mame/korg/korgdvp1.cpp` (AJR, BSD-3-Clause): it already gave the chips, the clocks,
  the memory map (battery RAM 8000–87FF, LEDs at A000, DSP mailboxes at C000), the port B names (input select, MUTE,
  BUSY, DSP RES, ROM/RAM, INT0/1) and the ROM's name and checksum. Read as a reference; no code is copied from it.

The TMS32010 interpreter is ours, written from TI's *TMS32010 User's Guide* (1985); each instruction names the page it
follows. It is not derived from MAME's `tms32010.cpp`.

## The ROM and the documents

- **The ROM dump** (`850803`, MBM27256 at IC6, the same dump MAME lists as `850803.ic6`, CRC 1170db85): Edward of
  d-tech (www.dtech.lv). d-tech also first published that the DSPs run at about 22 kHz.
- **Korg's DVP-1 service manual** (1986), from polynominal.com's DVP-1 page, which credits the scan to Alfred Migs: the
  sample clock (12 MHz ÷ 552 = 21 739.13 Hz), the converters, the 10 kHz anti-alias and reconstruction filters, which
  analog input each pot drives.
- **Korg's DVP-1 owner's manual**: the parameter names and numbers, the panel's legends and the panel drawing the
  editor's layout is measured from.
- TI's *TMS32010 User's Guide* (1985) and *First-Generation TMS320 User's Guide* (1987), from bitsavers.org.
- NEC's *87AD-series µPD78C18 User's Manual* (Renesas): the timer and event counter chapters (no NMOS µPD7810 manual was found).

## What the emulation assumes

These are not from the hardware or the firmware; each is a gap left open, not a fitted number:

- **The DSPs' mask-ROM boot loader is reconstructed** ([H-BOOT], `build_mask_rom` in `dvp1.cpp`). The M10's internal
  ROM is undumped. Korg's manual says only the program-load sequence is masked; the loader here is the smallest one that
  fits what the host sends.
- **Levels**: ±1.0 in the plugin is the ADC's full scale. The analog stages around the converters (input amplifier,
  the level pots, the mixer) are not modelled: the DIRECT, EFFECT and OUTPUT pots are taken as linear gains.
- **The converter filters** are the kit's rate bridge at the service manual's 10 kHz, not a model of the actual
  filter circuits.
- **The DSP interrupt** comes at the CO1 sample clock edge rather than the converter's end-of-conversion.
- **TUNE**: the firmware's tune is 2·(curve(AN0) − curve(AN1))/256 semitone. AN1 is taken as the pot's centre tap at
  mid-scale, which gives about ±50 cents over the pot's travel. The plugin's −5 … +5 maps linearly onto that travel.
- **The plugin opens on factory program 15 (Harmonize)**, which sounds on any input. The unit itself starts cold on
  11 Vocoder, which is silent until MIDI notes arrive.

## Checked after the copy

`dvp1_check_machine` (2026-12-08): the cold start, settings typed on the panel in all four modes and read back from the
firmware's RAM, a MIDI note through the vocoder, the battery RAM across a reboot, and the kit's checks every machine
runs.
