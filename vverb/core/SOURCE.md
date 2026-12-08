# Where the V-Verb core comes from

Copied on 2026-11-30 from the private V-Verb research project (`00-v-verb/`, branch `arm-interp`,
commit `0b1a5b7`): files only, no history. Only code written for that project, the two vendored
libraries below and one table from MAME (below the list) came over; its Ghidra translation of the ARM firmware and its reference models
built from the firmware's contents stay there.

| Here | There | Changes |
|---|---|---|
| `arm7/arm7_core.c/.h` | `model/arm7/` | the core's state and i-cycle count readable, for skipping (below) |
| `arm7/vv_system.cpp/.hpp` | `model/arm7/` | fixed-size UART queues (nothing allocates while running); the LCD's two KS0108-style controllers and the LED word on the panel chain, new; skipping pure loops, new |
| `arm7/vendor/skyemu/` | `model/arm7/vendor/skyemu/` | none: SkyEmu's `arm7.h` and `sb_types.h` (MIT), with its `LICENSE` (as `LICENSE-skyemu`), `README.md` (source, commit) and `SHA256SUMS` |
| `sharc/sharc*.cpp/.hpp` | `model/sharc/` | fixed audio and SPI buffers; no snapshot or poke loaders; the translator can be switched off while running and falls back to the interpreter without executable memory; decoding allocates nothing once running; A6 and A7 below; `sharc_port.hpp` (new): portable fallbacks for MSVC |
| `sharc/vendor/` | `model/sharc/third_party/` | none: AsmJit 1.21.0 (zlib licence), core and AArch64 only (its `README.md`) |
| `../tests/float_check.cpp` | `model/sharc/test/` | none; in `ctest`, and run by the Windows CI job under MSVC |
| `vverb_unit.cpp/.hpp` | `model/arm7/test/unit_sharc.cpp` | the coupled unit of the research project's stage-4 check, without its audit code; the front panel, new |

The SHARC core's semantics come from ADI's ADSP-2116x/2136x manuals, with one exception: RECIPS
(`sharc/sharc_arith.hpp`, its 128-entry seed table and exponent range test) is MAME's, from
`adsp21062_device` in `src/devices/cpu/sharc/compute.hxx` (copyright Ville Linde, BSD 3-Clause,
`sharc/LICENSE-mame-sharc`). The manuals do not give the table.

Checked there against the reference models before the copy: interpreter and translator bit-exact
on 414 runs (all 200 memories on both engines, four rates); the ARM system bit-exact for every
memory, MIDI program changes and combis; the whole unit bit-exact against the reference DSP model
over 151 675 DSP blocks.

How it runs. The ARM boots from the flash image and boots the SHARC over the host link from the
stream it sends. Then, block by block: the ARM runs for a DSP block's time (16 frames at 96 kHz),
the SHARC runs one block, the DSP flag toggles. Memories and combis are Bank Select + Program
Change on the firmware's own MIDI channels into the emulated UART (320 us a byte); the front
panel's keys and encoders are bits in the firmware's panel chain, the LCD is what it writes to
its controllers, the LEDs the word it shifts out. Nothing writes the firmware's or the DSP's
memory to drive the unit; the one exception, the readouts' calls (below), sets a value and
c0200810 for the call and puts back everything it changed. Power-on runs before the plugin plays: the firmware's own loads end at about 6.7 s of unit
time, then 2 s without a DSP write; about 2.5 s on an M2 Pro.

Settings (`plugin/vverb_machine.cpp`). Each engine's settings are host parameters, one per NRPN
number the firmware takes [S], sent on that engine's MIDI channel: its MIDI code (`c00105fc`) takes CC 99/98 as the number and CC 6
then 38 as a 14-bit value, and passes it to the running algorithm's own handler (`c0012fd8`), which
clamps it to that algorithm's maximum and applies it as an edit on the panel would. The numbers are
global (DECAY is 16 wherever there is one), so a parameter keeps its meaning across memories; 130
in all over the 14 algorithms, and a parameter the running algorithm lacks reads blank. The values
are read back from the firmware's RAM: after a memory load or a panel edit they are offered to the
host, and `state()` keeps them with the session, sent again once that memory is loaded (under a
combi too). One NRPN goes out per 4 ms of unit time (12 bytes on the wire at 320 us a byte), none
during a load. What the host sends is told apart from what it took from the firmware: a setting,
memory or combi is sent only when the host moves it (each move counted, so moving back to a value
sent before sends it again); values the plugin adopts from the firmware (`Machine::adopted`) are
where the host stands, not moves, so a memory chosen afterwards loads as the flash holds it. A load
drops the edits not yet sent to its engine. A sent setting is in flight, not offered back to the
host, until the firmware's value for it moves (the firmware takes an NRPN anywhere from a few ms to
over a second after it arrives, below); no timeout.

Loads. A memory or combi load is done when the firmware's current-memory words hold what was asked
(a combi: its record's two memories), so the readouts are made from then on. `check_machine` 2b
times loads on the unit: memories 1-14 and every 7th to 200 are shown within 9 ms, their DSP
writes end within 945 ms and pause at most 69 ms inside a load. So the machine's two
bounds have a measured margin: a load that never shows (a combi number with no record) stops
counting as a load after 4000 ms (`kLoadMs`), and before audio starts (a session opening) a load is
run until 500 ms pass without a DSP write (`kLoadQuietMs`). Each setting's help names the algorithms
that take it, from the v1.2 tables (a fixed list in the source; the machine reads the tables at run time).

Readouts. A setting's readout is the display's text for it, made by the firmware's own code
[S]: each algorithm has a routine that draws one slot's value on the edit page (column, row,
slot, style; addresses in `vverb_machine.cpp`). It formats c0213d3c[c0200810 * 30 + slot] and
draws the number and its units through `c000055c` (x, y, text, length, style). `System::call`
(`vv_system.cpp`) runs that routine on the unit's own ARM core between DSP blocks: in System mode
with interrupts masked, below the current stack pointer, no devices running and no time passing.
Each call to `c000055c` is caught (its text kept) instead of run, and the core, the LCD, the
glue registers and the 4 KB of RAM below the stack pointer are then put back. The value and
c0200810 are set for the call and put back. The stack must be put back too: the firmware reads
stack it has not written, and with the call's stack writes left, memory loads stopped taking
effect [E]. `check_machine` 6b calls every slot of both engines at about 56 000 stopping points
(idle, during and after loads on all 14 algorithms, while the EDIT page redraws) and finds no RAM byte
changed (the calls write at most 832 bytes below the pointer), and runs two units on the same
input, one making the calls and one not, to the same audio, LCD, MIDI out, core and RAM. A text
can depend on the engine's other settings (a decay time on the size) and on state the firmware
works out after it has taken a value: DECAY's text (algorithms 0-7) ignores the value written for
the call and follows a decay the firmware derives about 1.5 ms after the table changes, and after
a load [E]. So any change to an engine's values makes all of its texts again, then once more 30 ms
later, and one text is made again every 4 ms of unit time round both engines; at most 4 per
`process()` call (1-75 us each). `check_machine` 7b loads memories 1-14 (one per algorithm) and
changes DECAY at 32- and 64-sample host blocks, and compares every readout with what a unit at
rest draws. After a load (by MIDI or on the panel) an engine's texts wait until the link has
carried no DSP write for 100 ms (`kLoadPauseMs`), or 2000 ms after the load shows
(`kLoadWritesMs`), whichever comes first: over every memory and stored combi a load's writes end
1808 ms after it shows at most and pause 69 ms at most inside it (`check_machine` 2b with
`VVERB_ALL_LOADS`). Without the wait DECAY's text made earlier follows the previous memory's derived
decay ("400 ms" for memory 2's "1.91 s") [E: `check_machine` 9]. Only a load starts the wait, and
writes that keep coming (automation on either engine) end it at 2000 ms at most (`check_machine` 9: memory 3 on A while B's DECAY moves every 64 ms, A's
readouts are text from 2.3 s on). A readout whose text is not made yet shows "…", never the step
number; `check_machine` 9 checks memories 2-14 and a combi show only the old text, "…" and then
the new text (final within 1.4 s and 2.5 s). The firmware takes an NRPN anywhere from a few ms to over a second after it arrives. The host's own
display of a value (an automation lane) is still the step number. Texts are made once at boot
too, with the core settled first, so the editor shows them before audio runs.

Editor. The plugin's editor shows only the settings the running algorithm takes (`Info::hide_unused`:
a setting with a blank readout is hidden, and the layout redraws when a load changes the algorithm),
one engine at a time behind Engine A / Engine B buttons (`Info::pages`, by the "A: " and "B: "
group prefixes). All 260 stay host parameters. With no flash image loaded only the memories and
In / Out show, above the ROM button. The boxes follow the firmware's own runs where it has them
(the compressor's slots in fours, Xover's three delay lines then its crossover, the envelope's
four), and the firmware's own EDIT tabs elsewhere: Gold Plate's four taps are its early
reflections (tabs ER1 and ER2, with ER diffusion), the delay and chorus have an input EQ (MIX tab)
and a feedback EQ (FDB tab, with the chorus's feedback, cross-feedback and its LFO modulation)
[E: every slot set by NRPN and the EDIT pages read back]. Bass, modulation and the V-Verb bands
are sub-headings inside their box. Low cut, high frequency and high gain filter the early
reflections' input on V-Verb (its ER tab; the reverb has three of its own) and the effect's input
in the other reverbs, so their sub-heading follows the algorithm. Numbered boxes stay in reading order
(Delay 1 before Delay 2, Taps 1-4 in turn). Every memory's and combi's pages fit 1512 x 900 points, the 14-inch MacBook Pro's screen less the
menu bar and a window title bar (`vverb_editor_shot fit presets`; three columns on a page where two would be taller). The memories and combis are lists of their stored names. The
settings whose every value the display names (ER type, material, modulation type, the crossover
slopes, chorus mode, pan, the side-chain filter, the compressor's mode, X-mode) are lists too, of the running algorithm's
names, made by the same drawing routine at each value up to the slot's own maximum in the
firmware's table (past it the routine reads a neighbouring table: Hall's ER type 4 and 5 draw
LINEAR and RAND) [E]. `check_machine` 2c draws every value of every setting in all 14 algorithms:
each setting whose texts are mostly words is a list (the crossover slopes, "6 dB" to "18 dB", are a
list of three steps too). ER/Rev reads "53" on V-Verb and "65%" on Hall because that is what each
algorithm's own routine draws (V-Verb's at c001dd60 passes no glyph 15; Hall's at c001ad10 does).
Each engine has its own DRY and FX LEVEL, and with the inputs on A and B and the output A + B (the
plugin's defaults, the parallel routings and the combis) both engines are heard, so no one setting of
the unit takes the sound from dry to wet. The kit's Mix does that, after the unit, in the In / Out box;
the engines' DRY and FX LEVEL stay as the unit's own. Each slider ends at its slot's maximum in the running algorithm (pre-delay
150 of the parameter's 200 on V-Verb). The display's glyph 15 is a percent sign and 10 11
an infinity sign (a level at its bottom reads "-∞ dB"), as the LCD draws them [E].

Skipping. Most of the ARM's steps go to loops that wait: the firmware's scheduler finding no task
ready, and waits on the DSP flag. `vv_system.cpp` (`run_until`) finds such a loop while running,
from nothing but the core: a state that comes back after P steps with RAM as it was, no I/O
written and nothing time-dependent read. It then jumps whole periods up to the next event (timer,
MIDI byte, end of the DSP block). The result is the state that running every step gives;
`check_machine` 6 compares the two through power-on, loads, MIDI and panel use. It skips about 60 %
of the ARM's steps; the ARM's share of a core went from about 12 % to 4 %.

Tags: [S] from the firmware's code, [D] datasheet, [E] measured, [I] inferred, [?] assumed.
- A1 ARM speed: 16 steps per us (32 MHz bus from the UART divisor [D]). Only pacing depends on it.
- A2 the DSP flag (`0x1000101C` bit 3) toggles once per DSP block. The firmware waits on it after
  each link word [S]; nothing in the SHARC program drives it [E]. The real rate, and so the real
  load times, are unknown.
- A3 link bytes complete at once; SPI words reach the SHARC at block boundaries, 8 per block at most.
- A4 the converter status inputs read 0 (internal clock); A5 the clock setting in the flash image
  is used, never changed while running.
- A6 the delay memories (9, 10, 160 among them) build an external DMA address as
  (base + offset) AND 0x040FFFFF; once a line has gone round, 0x03FFFFF0 gives 0x000FFFF0, outside
  the SDRAM [S, E]. The model keeps the SDRAM's 20 address bits (0x040FFFF0, the line's last word).
  The research models stopped there.
- A7 the chorus reads each voice from a 4096-word delay line in internal memory, through a circular
  DAG register. Within a few dozen steps of its LFO's peak, the position's fixed-point add wraps
  negative, a logical shift turns that into an offset near 0x20000 words, and the DAG wraps once
  only (the manual asks for a modify value smaller than the length; this one is about 32 times
  it), so the read lands at about 0x6D000-0x72000 [S, E]. The ADSP-21161 manual documents only
  0x40000-0x43FFF and 0x50000-0x53FFF of the normal-word space, not what a read between or past
  them returns [?]. Reads from 0x44000-0x4FFFF and 0x54000-0x7FFFF give 0 here, so the DSP keeps
  running; until 2026-12-08 it stopped there and the machine went silent (`check_machine` 2d:
  memory 77 got there 68 s after it was chosen). Measured in the research project's reference
  models, engine A [E]:
  - How often: all 18 chorus memories, 10 min each of music, noise and a sine. Memory 77 does it
    five times in each (at the same moments whatever the input) and 182 five to eight times; 80,
    81, 82 and 178 at most once; the other 12 never. Each time it is one sample of one voice.
  - What it does: compared with a chorus whose add does not overflow, one output sample is
    wrong and nothing follows (the feedback does not carry it on). At the louder events the error
    was -32 and -26 dBFS against music at -28 dBFS RMS. Wrapping inside the delay line instead
    (index mod 4096) was within 2 dB of reading 0, either way.
  - If the part decodes only the address bits it needs (block = bit 16, word = bits 13-0), the
    reads mirror onto small integers in low data memory (denormals, read as 0) and onto empty
    program memory: the output was the same as with 0, bit for bit. On engine B a read can
    mirror into engine A's delay line instead (not measured).
- Inputs keep their top 24 bits (the unit's converters are 24-bit). Firmware RAM read: `c02004d8`
  rate, `c020079c/7a0/7a4` MIDI channels, `c0200680/684` current memories, `c020081c` routing,
  `c0200814/818` each engine's algorithm, `c0213d3c` their setting values (30 per engine), and each algorithm's table of
  {maximum, NRPN number, ...} per slot (addresses in `vverb_machine.cpp`) (v1.2 only; `power_on`
  refuses values out of range).
- Panel [E]: each key found by pressing its bit where it does something; encoders are quadrature
  pairs at bits 22-31 [S]; LED bits from what lights with each key and mode, the meters with the
  input: eight steps a side, lit from -38, -28, -22, -16, -10, -5 and -2 dB and on clipping (a 1 kHz
  tone), the unit's -40 to -3 and CLIP; CLIP needs a peak at full scale. MIDI IN, 96 kHz and LIMITER
  (a tone 12 dB over full scale) are seen lit [E]; 48 kHz, 44.1 kHz and EXTERNAL take the bits
  between them in the order of the unit's column [I]. The unit
  has no 88.2 kHz LED (the firmware has that rate).
- The panel's drawing (`plugin/vverb_panel.hpp`) is scaled from front-on photographs of the unit: a
  1U silver face, the black window (meter, LCD, status LEDs), EDIT A-D, three rows of four keys, the
  wheel, POWER. The LCD is drawn as the photographs show it, lit dots on dark glass. The meter LEDs'
  colours are assumed (the photographs show only green ones lit). The maker's name, logo and the
  24/96 badge are left off.

CPU, one M2 Pro core, `process()` only (`check_machine` 6; the unit runs at its 96 kHz, so the
host rate changes only the resampling): translated 35-37 %, interpreted 58-60 % at 48 and 96 kHz.
The translator is built for arm64 only. Elsewhere (x86-64, Windows) the interpreter runs alone;
under MSVC with `sharc_port.hpp`'s fallbacks (forced on macOS with `SH_PORTABLE`: the same output
bit for bit as the native build on seven settings) it took 64-65 % here.

Latency. A block's input comes out of the DSP program two blocks later (32 frames at 96 kHz): the
host is told that plus the rate bridge's delay and the block of silence the machine keeps ahead.
`check_machine` 4 runs the kit's latency check on a dry path (memory 1, DRY 0 dB, FX LEVEL off,
input A to output A: 75, 80 and 144 samples at 44.1, 48 and 96 kHz) and the same at 48 kHz on
memories 1-10, one per algorithm with a dry level [E].

Tail. The unit has no tail figure, so the machine tells one fixed figure, 30 s, covering the
factory memories and combis as they are: the kit's tail check (one second of noise, then until the
louder channel's 512-sample RMS stays 60 dB under its loudest block, after 3 s of settle) run on all
301 memories and combis of the flash image, each with its own routing, rings 12.2 s at most (memory
130 WIDE SPACE; 117 ALLU CAN GET 11.5 s, the rest under 8.4 s) [E: `check_machine --preset-tails`],
and the figure is that rounded up to 10 s, or 30 s if under it. The full check runs every 25th of
them (`VVERB_ALL_TAILS` runs all). Settings pushed to their extremes ring longer, and the
arrangement is extended for those rather than every bounce carrying minutes of silence: measured
the same way to 400 s with no allowance for standing residue (`check_machine --ring`), Cathedral at
162.8 s, V-Verb 142.3 s (the low crossover at its top; the same with all three crossovers at their
tops), Gold Plate 56.5 s, Chorus at 99 % feedback 54.5 s, Phaser at resonance 99 25.2 s, Delay at 99 %
feedback 34.0 s, Xover at 99 % feedback still not 60 dB down at 400 s. Those settings were found by `check_machine --tail-search`:
each algorithm on engine A alone with DRY off, from SIZE, DECAY, DAMPING, BASS and V-Verb's band
decays at their tops, each other slot tried at its lowest and highest value and kept where the ring
grew, twice round; it did not try values between the ends, combinations of slots, FX LEVEL, the
routings or engine B (`check_machine --extremes` prints them). Endless only where the unit holds:
FEEDB at -100 % or +100 % on Delay and Xover, the chorus's feedback at its ends, and the phaser's
resonance at its top (no decay in 400 s) [E: `check_machine` 10].

Version. The machine reads v1.2's RAM and calls its routines by address, so it refuses a flash
image whose program (its first 320 KB: the ARM code, its tables and the DSP's boot stream) is not
v1.2's, by SHA-256. Above that the image holds the unit's own setup, combis and memories, which
differ from unit to unit and are accepted (`check_machine` 1).

Trade-offs. Translating SHARC code allocates and takes milliseconds, so it is done only while the
control thread owns the unit (power-on, and a session's loads before audio starts); code first
reached while audio runs is interpreted (`Core::jit_compile` off), about 60 % of a core against 36 %
translated. `check_machine` 2 and the kit's allocation check change to memory 160 (an algorithm
the power-on memories do not run) and count no allocation. The interpreter's first run of new code
can take more CPU than real time for a block (up to about 14 ms for 10.7 ms of audio).

`../tests/check_machine.cpp` checks all of the above that can be checked against the flash image.
