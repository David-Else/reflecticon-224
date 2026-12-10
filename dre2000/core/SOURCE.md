# Where the DRE-2000 core comes from

`core/dre2000.hpp` is a C++ port, made on 2026-12-08, of two Python tools in the private `reverb-80`
project (`~/code/reverb-80/tools/sony/`, not under version control there yet):

| Here | There | Changes |
|---|---|---|
| `dre2000::Firmware` | `dre_emu.py` (the Z80, the v.02 memory map, the INT board's ports as stubs) | floooh's z80.h for the CPU; the panel keys sent through the serial link as the remote sends them; the remote's display bytes kept |
| `dre2000::Dsp` | `dre_dp.py`, class `DP` with its compiled semantics (the corrected ring rule: a ring has TL - BL cells) | none in arithmetic: the same operations in the same order, on doubles |
| `dre2000::Engine` | `dre_dp.py`'s helpers that run the firmware and the datapath together | streaming: the firmware on the control thread, its register writes handed to the datapath one per frame |
| `shared/chips/z80/z80.h` | the DN780's copy (this repository) | none (floooh, zlib licence; the notice is in the file and in `LICENSE-floooh-chips` beside it). One copy, shared with the DN780 |

The evidence for what the model does, and how it compares with a real unit, stays in the reverb-80
notes (`notes/opus-5.5/2026-11-11-*-sony-dre2000*.md` and `2026-12-08-*-sony-dre2000*.md`).

## Checked after the port (2026-12-08)

`check_machine ROM_DIR REF_FILE` (section 2) compares the core with the Python model on twelve panel
states: all eight programs at power-up, four reverb states with other reverb times, levels, delays and
filter keys (three of them moving delay taps), and the echo and delay programs with other K and T.
Per state: the register file the firmware leaves, and 40,000 frames of impulse response on both DAC
words. All twelve are equal: 0 registers differ, largest sample difference 0. The reference file
comes from `reverb-80/tools/sony/dre_refgen.py` (`python3 -I tools/sony/dre_refgen.py 40000 OUT`),
which runs `dre_emu.py` and `dre_dp.py` themselves. It holds no ROM bytes, but it is not in this
repository either; without it, section 2 is skipped.

Section 3 times delays at the plugin's output, as a host hears them: DELAY-1's repeat moves 32 frames
per step of T1, and lands 32 N + 1 frames after the input. PRE DLY 10 -> 110 moves the reverb onset by
3,200 frames. These are the firmware's delay law (reverb-80 notes 2026-12-08 0155), checked through
the plugin.

## What is CONFIRMED and what is not

- **Sample rate: 31,468.75 Hz** (8.056 MHz / 256). The divider 256 is CONFIRMED against a real
  DRE-2000A recording (reverb-80 notes 2026-12-08 0340 and 0345). That recording measures
  31,477.6 ± 1 Hz, 280 ppm above nominal; the excess is unexplained. The core runs at the nominal
  rate. A commercial plugin of this unit also states 31,468.75 Hz. That figure was treated as a
  hint only, and nothing here comes from that product.
- **The arithmetic is exact** (doubles in units of the datapath's least significant bit). Which
  product bits the multiplier hands on, and whether the DAC clips, are not known (HYPOTHESIS:
  16-bit converters, full scale 32,768 LSB; the output is not clipped).
- **Output polarity:** the plugin gives the negative of the DAC words. v.02's microcode inverts every
  path (CONFIRMED from the firmware; v.01's does not). A real DRE-2000A's output is the negative of
  the DAC words against its input (CONFIRMED as measured). Why (an inverting analog stage) is
  HYPOTHESIS.
- **Channels:** OUT-1 (the first DAC word of a frame) is the left output. This follows the rear-panel
  label and the firmware. The one recording found had the channels the other way round
  (HYPOTHESIS: that setup's wiring was crossed).
- **Slews:** a delay change moves its tap one sample per firmware pulse, and the pulses reach the
  datapath one write per frame. The unit's real Z80 clock and interrupt rate are not known, so how
  fast a slew runs in real time is HYPOTHESIS. A program change fades over 10 ms, a choice of ours;
  the unit stops its DSP while it loads.
- **The remote** (the hardware panel, `plugin/dre2000_panel.hpp`). Each key sends the firmware the
  byte the remote sends, and the displays and LEDs show what the firmware sent back. These were found
  by driving the v.02 firmware with every byte and reading its key dispatch at 019A (CONFIRMED for
  what each byte does). The power-up state matches a photo of a lit remote: 3.0 / 0.5 / 45, and
  the LEDs. Two things are HYPOTHESIS. Which byte ENTER sends: v.02 has no byte that only ends a
  typed entry, so ENTER sends 3F, which commits a typed value as READ does. And that bit 7 of the
  LEVEL byte lights the leading "0." (the photo agrees). The battery RAM (3917-39FF: the memories and
  the programs' stored power-up values; the boot clears only 3800-3916) is kept across program
  changes and with the session.
- **Not modelled:** the analog LOW CUT / HIGH CUT filters (their keys only light), the buzzer's sound, and
  the v.01 firmware. The HEADROOM meter is lit by the plugin from the input (`dre2000_machine.cpp`), not
  through the status byte, whose bits for it are not known.
- **The panel drawing** is a vector drawing from two reference photos of a remote, kept locally (nothing
  of them is shipped): the positions across from one taken at an angle, rectified with the four
  corners of its key field; the height against the width from one taken nearly straight on (the keys
  are about square; LEDs and digits there are round and of normal proportions, so that frame is not
  squashed). The width (170 mm) is assumed. The maker's name is left off the logo strip.

## Documents, dumps and thanks

- **DBWBP** (https://dbwbp.com/index.php/9-misc/37-synth-eprom-dumps) keeps the DRE-2000 EPROM dumps:
  `SONY DRE2000 v.02 EPROMS CZ.zip` (used here) and `SONY DRE2000 v.01 EPROMS GM.zip`. The hashes in
  `dre2000_machine.cpp` are for the v.02 dump; none of its bytes are here. The 7-segment digit table
  the panel text decodes with is the firmware's own (E12 at 0053).
- **Amazona.de**, "Zeitmaschine: Sony DRE-2000", for the unit's history, controls and ranges.
- **Sony's patents**: US4511966A (a microprogrammed DSP with host-written coefficients) and JPS58-75314
  (the delay ring's addressing, which the real-unit check matches) are background only.
- **floooh** (Andre Weissflog) for `z80.h`, zlib licence (`shared/chips/z80/LICENSE-floooh-chips`).
- The real-unit comparison used the audio of a public comparison video ("AMS RMX 16 vs SONY DRE 2000A
  vs LEXICON 224", foleytronics). No audio from it is here.
