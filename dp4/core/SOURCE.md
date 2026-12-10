# Where the DP/4 core comes from

Copied on 2026-12-01 from the private Ensoniq project (`~/code/00-next-verilog-sim-explore/ensoniq/dp4`,
`emu/`; that project is not under version control, so there is no commit to name):

| Here | There | Changes |
|---|---|---|
| `core/dp4.h`, `core/dp4.cpp`, `core/panel.h` | `emu/dp4.h`, `emu/dp4.cpp`, `emu/panel.h` (panel.h 2026-12-03, round 11: a comment corrected) | the include paths only (`../../ensoniq/` for the shared cores, `common/` there) |
| `core/pagereader.h` | `emu/pagereader.h` (2026-12-03, round 11: `meter()`) | the include path only. A unit's edit pages as the OS draws them, run on a side 6303 over a copy of the RAM; checked there against the real OS on every settable field of the 50 ROM 1U presets and six 2U/4U presets, and on the configuration's own fields of seven configurations (`check.py pages`). `meter()` (GainChange, below) checked against the OS's own LCD at eight input levels |
| `core/catalog.h` | `emu/catalog.h` (2026-12-02, round 10) | none. Every algorithm's fields named from the OS's tables at boot, their lists, where the modulation pages start, and what a load will put in the units; checked there against the real OS's loads (`check.py pages`: 4033 fields, 131 lists, 55 algorithms with modulation pages) |
| `core/analog.h`, `core/analog.cpp`, `core/analog_data.h` | the same in `emu/` | none. `analog_data.h` is generated there by `tools/gen_analog.py` from the DP/4+ analog board schematic (401025101 Rev D): filter taps and coupling poles, no ROM bytes |
| `core/analog_stage.hpp` | — | new: the analog model as an `ensoniq::AnalogStage` (`../../ensoniq/analog.hpp`), with the plugin's on/off switch: off, the converters alone, delayed to the model's latency; a 10 ms crossfade between the two |
| `core/engine.hpp` | — | new: the machine as a streaming effect (the driver that loads configurations and presets by MIDI program change, the four inputs and outputs on the host's pair, hardware-panel keys and adopt, the battery RAM, the rate bridge) |
| `plugin/` | — | new: the kit adapter (parameters, readouts, the ROM table, the front panel) |

The shared cores (the ES5510 and the 6303) are in `../../ensoniq/` (see `SOURCE.md` there). The plugin
holds no ROM bytes: only sizes and SHA-256 hashes of the 1.15 OS and data EPROM images. Configuration
and preset names in the checks and readouts are what the unit's display shows, read at run time.

**The private project's copies stay canonical**: its checks (`emu/check.sh`: the ES5510 core against
the earlier ports and MAME, the OS boot, routing, the panel, the analog model's responses, and
allocation in real-time mode) need the ROMs and live there. Fixes are made there and copied here whole.

Before the copy, the project's machine gained what the kit needs to run it on the audio thread:
`set_realtime(true)` turns off the snapshots, MIDI-out log and unmapped-access counts that grow; the
key and knob queues are fixed rings; `midi_in(bytes, n)` takes a pointer; `load_ram()` restores a saved
battery image; `last_transfer_sample` tells when the OS has stopped writing to the ESPs. The project's
`rtcheck` counts no allocation from power-on through boot, loads, keys and audio in real-time mode,
with audio identical to the logging mode.

RAM addresses the wrapper reads, found by RAM diffs in both projects (not traced in the OS code):
`$51FF` (= `$520B`) the configuration loaded, `$49A5` the number on the digits (the configuration, or
the preset last loaded), `$4979` the configuration's unit arrangement; the name tables in
`core/pagereader.h` (configurations and the user's presets in RAM, the ROM presets in the data EPROM).
Round 11: in each unit's struct (`$510D + u*$3C`), `+$02` the number of the program last loaded into the unit
and `+$03` its kind, 0, 1 or 2 a 1U, 2U or 4U preset and 3 the configuration's own (the number then the
configuration's); `+$0E`/`+$0F` repeat them. Seen after configuration loads, MIDI preset loads and presets
chosen on the panel, in configurations 14 (2U on A and C), 41 (1U, 1U, 2U), 43 (1U each) and 50 (4U).

Traced in the OS code (2026-12-02): the SysEx parser (`$BBE0`; parameter change through `$B5F8`, virtual
keys), the unit structs at `$510D + u*$3C` (field list, values, bypass bit), the field records and the
page drawer (`$A7B6`) that `pagereader.h` runs. The configuration's own struct is the fifth, at `$51FD`
(SysEx unit 4). Its fields include the units' "(b)ypass (k)ill" flags at `$497E-$4981` (0 = b, 1 = k). They
are fields 07-10 in 1 and 2 Source configurations, 05-08 in 3 Source and 03-06 in 4 Source, as the DP/4+
Reference Manual (OS 2.0, Section 3) lists them. On a bypass the OS fades the unit's dry and effect levels
(ESP GPRs `$7D`, `$7C` in config 43's routing code): to unity and 0 in b, both to 0 in k. It applies a
change of the flag to a unit that is bypassed already.

**The panel's settings and the host (round 11).** In hardware mode a key stops the driver. Once the keys have
been quiet for `kQuiet`, if the OS loaded something since them, the engine publishes what the OS holds
(`Engine::adopt_panel`): the configuration (`$51FF`) and, per unit that takes a preset of its own, the program its struct names
(`+$02`, `+$03` above). The machine offers them to the host as Configuration and Preset A-D
(`PanelState::adopt`), so the host's target becomes what the OS holds and nothing is loaded over it, and
`battery()`'s trailer names it, so a saved session restores it: the battery RAM brings the unit back running
the program, edits and all, and the restored target matches the trailer. A unit whose struct names a kind its
arrangement does not take (not seen) is marked as set on the panel (preset −2), as before round 11, until the
host's target loads over it. The panel's other settings with a host parameter already came back through the
RAM copy: a unit's bypass (its byte 0 bit 7), its bypass mode (`$497E + u`) and its parameters (the slots).
`check_machine` section 6 checks a preset chosen on the panel (unit A, the knob, SELECT) and the bypass from
unit A's key: both adopted, then a `state()` save restored in a fresh instance, which loads nothing and whose
unit A runs that preset (its struct, the trailer, and its parameters against an instance that loaded the
preset from the host).

**The panel LEDs (round 11).** Every LED the plugin draws lights from its real source:
- From the OS's LED commands (`$8D` on, `$8E` off, `$8F` blink, `core/panel.h`): CONFIG 0, the units' active
  LEDs 1-4, SYSTEM 5, EDIT 6, the units' bypassed LEDs 9-12, SELECT 13, the digits 16-31 (the right digit's
  point, 24, is the MIDI LED). Every call site in OS 1.15 sends an immediate number (0, 4, 5, 6, 13), a number
  from a table (`$CE00` the units' active LEDs, `$CDFC` their bypassed LEDs, `$CDEC` the configurations' masks
  shown on the active LEDs) or a digit segment (the loop at `$B580`, 16-23 and 24-31). None sends 7, 8, 14
  or 15.
- The DP/4+ manual's four input-configuration LEDs (item 19, "1 source" .. "4 source"; keypad-display board
  401024101 Rev D, sheet 4: 1SRC-4SRC, green L5-L8, on the matrix's AN1 row beside the bypass LEDs) are the
  matrix's other cells, so they would be four of 7, 8, 14 and 15. OS 1.15 never lights them (above, and none
  lit after any of the 52 configuration loads, `check_machine` section 9). On the classic unit the keypad
  board's digital ribbon carries only the display supply, KNOB, DISPIN and DISPOUT (DP/4 Diagnostics and
  Troubleshooting Guide, 1993, Figure 10), so nothing but the panel link could light them. They are not drawn.
- The Signal/Peak LEDs are not the OS's: the gate array lights them (below).

**The LCD (2026-12-10).** The hardware panel draws the 2 x 16 LCD as dots (`plugin/dp4_panel.hpp`, `kLcdGlass`): the
module's ROM characters as code A00, after the table in Hitachi's HD44780U datasheet (`shared/core/hd44780.hpp`;
no character ROM is read), the OS's own glyphs as its `$93` downloads define them (`$0D` the feedback arrow, a
right arrow over a left one, and `$0E` a block; bitmaps `$CE97`/`$CE9F`), and the controller's underline cursor
while `<86 02>` has it on (name editing). That `$86`'s bit 1 is the cursor is a guess from the HD44780's
display-control bits (`core/panel.h`). The module is a negative one, its characters lit through dark glass, in five
of six photographs of powered units; the sixth, dark characters on bright glass, may be a replacement. The colours
are sampled from them. The panel still reports the text (`PanelState::alpha`) for the checks and readouts.

**The Signal/Peak LEDs (round 11).** Three per input, from the converter's codes, through the DP/4+ schematics:
- Digital board 401024201 Rev C, sheet 3: the gate array (U45) has three outputs per channel, CHn_30DB,
  CHn_12DB and CHn_6DB (pins 76, 37, 49 / 75, 50, 60 / 74, 72, 77 / 73, 86, 1 for channels 1-4).
  - CHn_30DB goes to the keypad board as it is.
  - CHn_12DB goes through a 1N914 (CR200-CR203) onto 0.1 uF (C200-C204) with 27k across it (R201-R204): CHn12DBH.
  - CHn_6DB goes through a 1N914 (CR3-CR6) onto 0.1 uF (C1, C2, C3, C32) and through 27k (R1-R4) into the base
    of a 2N3904 (Q16-Q19), whose collector is CHn_6DB/.
- Keypad-display board 401024101 Rev D, sheet 2: green L19/L22/L25/L28 on CHn_30DB and yellow L18/L21/L24/L27 on
  CHn12DBH, each through a 74HC04 (U13, U14); red L17/L20/L23/L26 from +5 V through 560R (R12, R15, R18, R21)
  into CHn_6DB/.
- The engine (`Engine::take_level_leds`) tests each converter code against the nets' levels, −30, −12 and
  −6 dB below full scale (`kLevelCode`: 1036, 8231, 16423 of 32768). Green is lit for a sample whose code
  reaches −30 dB. Yellow and red are lit from a code reaching −12 / −6 dB until their hold runs out
  (`kLevelHold`). An LED's brightness is the share of machine samples it was lit since the last poll.
  The panel polls every 24 ms, more often than a host with long blocks runs the audio (2048 samples is
  43 ms), so a poll with no new samples keeps the last reading; after 250 ms with none they go dark
  (`dp4_machine.cpp`, `kLevelKeep`).

| What | Value | Guards | Source |
|---|---|---|---|
| a gate-array output is high for a sample whose code reaches its level | — | what lights at all, and green's brightness (the share of samples over −30 dB) | **assumed**: the gate array's logic is not known. The nets' names give the levels. A gate array testing the code's top bits would give −30.1, −12.04 and −6.02 dB, within 0.1 dB of them |
| yellow's hold | 1.46 ms | how long the yellow LED stays lit after a peak | derived: the capacitor charges to about 4.3 V (5 V less the 1N914's **assumed** 0.7 V) and decays through 27k x 0.1 uF = 2.7 ms to the 74HC04's switching point, **assumed** 2.5 V (half its supply): 2.7 ms x ln(4.3 / 2.5) |
| red's hold | 2.47 ms | how long the red LED stays lit after a peak | derived: the 2N3904 stays saturated while its base current carries the LED's (5 V − 1.9 V − 0.1 V) / 560R = 5.4 mA at a gain of 100, so down to 0.65 V + 54 uA x 27k = 2.11 V: 2.7 ms x ln((4.3 − 0.65) / (2.11 − 0.65)). **Assumed**: the LED's 1.9 V, Vce(sat) 0.1 V, Vbe 0.65 V, the gain of 100. After that the LED dims as the transistor leaves saturation; it is drawn off |

`check_machine` section 6 checks the brightness at six levels and two frequencies against the share these give.

**GainChange (round 11).** The read-only field of the expanders, gates and compressors (algorithms 17, 19, 20,
41, 42, 50, 58) is a type-9 field: its record (`$E8C3` or `$E8CE`) holds a routine, `$A618`, and no value in
RAM. While its page is up the OS's unit task (`$CA0E`) calls `$CB37` once a pass. Every fourth pass, it does
a host read of GPR `$BF` from the ESP the unit's struct names (`+$24`, at `$C65A`), and the microcode keeps
the gain it applies in that register. It turns the register's top two bytes into a step through a data-ROM
table (bank 10: `$2FD7` for `$E8C3`; `$3057` or `$3097` for `$E8CE`, `$CB58-$CB82`) into `$5039`, and calls
`$A621`. `$A621` prints a bar of the step on line 2 and, after the name, the most steps since its last print,
in dB. It prints every eighth read (`$509E` counts down, `$509F` holds the most).

The plugin's row is a meter (`Readouts::Choice::meter`: its readout, no control). The engine publishes GPR
`$BF` of each unit's ESP (`Shown::meter`). The machine's readouts run `PageReader::meter()` on it, which is
the OS's own `$CB58-$CB82` and `$A621` on the side 6303, so the text is the OS's ("−20dB", "+24dB" on an
expander, "−42dB" with the gate shut). One difference: the plugin's text is the register's value at each
refresh (20 a second), where the OS holds the most over its eight reads. In the private project, with the
page up and steady sines at eight levels on 1U 40 (EQ-Compressor), `meter()` on the register printed what the
OS's LCD printed at every level. `check_machine` section 8 checks it through the plugin against the LCD at
three levels.

**The modulation pages are not slots.** 55 of the 62 algorithms end in two modulation routings, their last
8 fields: Mod1/Mod2 Src, Destination Parameter, Param Range Min and Max (`core/catalog.h`, `modulation`: the
first list field named "Mod..." whose names are the controllers). The OS's names for the sources, the same in
every algorithm, are "Off" and "Cntrl-1 MIDI Control#004", "Cntrl-2 MIDI Control#071", "Cntrl-3 MIDI Pitch
Bend", "Cntrl-4 MIDI Aftertouch", "Cntrl-5 MIDI Note Veloc", "Cntrl-6 DP4 Analog CV In", "Cntrl-7 DP4 Ftsw1
Toggle", "Cntrl-8 Mod Wheel #001": MIDI controllers, the rear CV input and footswitch 1. There is no internal
LFO or envelope among them. The plugin passes no MIDI to the unit, has no CV input and draws no footswitch, so
no source can move and a routing does nothing. The slots therefore stop at the last field before those pages:
23 per unit, the most any algorithm has (NonLin Reverb 1-3; `check_machine` section 9 prints the figure from the
catalog and checks every loadable algorithm). A few fields before them also pick a controller (3.3 sec DDL's
DelaySet, Tempo Delay's "FtSw 1 Tapping"); they stay, and do nothing for the same reason.

**Which units have a page (round 12).** A unit gets its page, its bypass and bypass mode rows and its slots
whenever it runs an algorithm of its own, whether or not it takes a preset of its own. The Preset row and its
list appear only on a unit that takes a preset (`units_of`, from the arrangement, `$920F`). The test is the OS's
unit struct: a unit running its own algorithm has a field list (`+$09`) and a last field number (`+$0B`) above
0. A unit ganged into the unit before it by a multi-unit algorithm runs that algorithm's second part, which has
no fields. In configuration 41 ("rev rev ddl\*ddl"), 3.3 sec DDL 2U runs as algorithm 43 on C and as 44, with
no fields, on D.

The OS's panel agrees. In EDIT, a unit key opens "X:<algorithm>" over "Mix=NN Volume=NN" for a unit with
fields, and the earlier unit's page for a ganged one: D's key in configuration 41 shows "C:3.3 sec DDL 2U", and
pressed again it bypasses C and D together. In configurations 14, 50 and 51, each unit's key bypasses that unit
alone, B and D included, and the configuration's (b)ypass (k)ill field exists for all four units.

So the engine sends parameters, bypass and bypass mode to every unit with fields (`Engine::own`), and the
plugin shows those units (`own_units`, the same test on its RAM copy and on its predictions).

Configuration 14, the default, showed the bug. B (Large Plate, Mix 99 Volume 70, Decay 5.04 s) and D (Large
Room Rev, Decay 0.92 s) take no preset of their own, so they were hidden. A's Mix at 0 still gave B's plate,
and C's Volume at 0 left D sounding.

`check_machine` section 9 holds the plugin's units to the OS's EDIT pages on all 52 configurations and every 2U
and 4U preset. Section 8 checks configuration 14's four units on their outputs.

**What the host adopted is what it last sent (round 12).** The host writes adopted values (`PanelState::adopt`)
into its parameters without a `set_params`, and tells the machine through the kit's `Machine::adopted`. The
machine now takes those as the host's last values. Before, it kept the host's values from before the adopt: its
defaults, right after boot. A move back to such a value then looked like no move, and nothing was sent; for
example, unit A's Mix at 0 right after boot left the OS at 99. `check_machine` section 8 adopts, moves Mix A and
Mix B back to their defaults, and the units take them.

**The plugin's Mix (round 12).** Besides each unit's own Mix and Volume, the plugin has the kit's Mix
(`Info::mix_group` "Configuration"), one wet/dry for the whole machine. Two or four units run in serial and
parallel routings, so no one unit's Mix takes the sound from dry to wet: in a 2U chain the second unit follows
the first, and each pair of outputs carries its own units. The kit's Mix defaults to 100 % wet (the unit as it
is) and delays its dry by the latency the host is told, so the latency check covers its alignment.

**The driver's timings (`core/engine.hpp`) are assumed, not derived from the OS.** Each guards one wait. All
of them held on every load the checks and shots make: the 52 configurations, the 300 1U/2U/4U presets
(round 10's editor sweep, 416 loads, none reported "did not take" or still loading) and `check_machine`.

| constant | value | what it guards | basis |
|---|---|---|---|
| `kTick` | 64 frames (1.8 ms) | how often the driver and the panel-key queue are polled | assumed: fine against the waits below |
| `kSettle` | 300 ms | a load counts as done once the ESPs see no host write for this long after the OS releases HALT: slots read, or edits sent, before that would see a half-loaded unit | assumed |
| `kMaxRamp` | 1.5 s | ... or this long after the HALT release, for a load whose writes never pause (the OS keeps writing while it ramps), so the driver is not held forever | assumed |
| `kGiveUp` | 2.5 s | a program change with no HALT this long after it was not taken (the unit's MIDI settings changed on the SYSTEM pages): the status says so and the driver goes on | assumed |
| `kHold` | 50 ms | a panel key's least time down, so the OS's key scan sees each press | assumed |
| `kQuiet` | 800 ms | panel keys quiet this long: the host adopts what the panel set, and the driver may send again, rather than typing over a key sequence the user is in | assumed |
| `kBatteryEvery` | 500 ms | how often the RAM is copied for the readouts and the session | a rate, not a timeout |
| `kEditGiveUp` | 1 s | a SysEx parameter change the RAM does not show this long after it went was not taken: the status says so | assumed |
| `ed_min_` | 0.32 ms a byte + 3 ms | the least gap before the next SysEx message | the bytes at MIDI's 31,250 baud (10 bits a byte, 0.32 ms: derived) and 3 ms more (assumed) |
| `kGlide` | 5 ms | level changes glide, no zipper noise | assumed |

**What a program change loads: the unit's MIDI settings (round 11 follow-up).** The driver sends plain program
changes on channels 1-5 and assumes the SYSTEM pages' cold-start MIDI settings. Read from OS 1.15 (the receive
loop at `$B96B`; status `$Bn` and `$Cn` through the table at `$BAA2`) and checked on the emulated board (scratch
probe `r11/midi/pcmap.cpp`):
- **No bank state.** The controller handler `$B9C8` keeps two things. CC 7 goes to a volume byte per channel,
  `$4F44 + n`. On the modulation channel (the sixth slot, `$49BB`, channel 7 after a cold start), every
  controller's value goes to the modulation sources' table, `$4F54 + 9 + cc`. Nothing in the program-change
  path reads either, so CC 0 / CC 32 change nothing: after CC 0 = 1 and CC 32 = 1 (and 127), program changes
  31 and 32 on channel 1 loaded unit A's programs 31 and 32 (struct +$02). The DP/2's per-channel bank bit has
  no counterpart here, and the driver sends no CC 32.
- **The program-change map.** `$BA49` hands the raw program byte to `$B7B4`. It matches the channel against the
  slots at `$49B1` (A-D, configuration, modulation: channel and enable; cold start 1-5 and 7, all on). When
  the slot's map is on (`$49C4 + slot` non-zero), it loads entry `$49D3 + slot × $80 + n` in place of `n`
  (entries 100-102 are specials for the unit's bypass: 100 and 102 write its (b)ypass (k)ill mode, `$497E + u`,
  as 0 and 1, `$B85B`-`$B8C5`; 101 goes to `$B83F`). Otherwise 0-99 load as sent, and
  anything above 99 becomes 103, which does nothing (`$B80D`). The map is the SYSTEM pages'
  "Program Change Map" (data ROM strings at `$E39F`/`$E3CF`), kept in the battery RAM. After a cold start every
  map is off and the table is the identity for 0-99. With unit A's map on and entry 33 set to 5, program change
  33 loaded preset 5.
- The unit does what its settings say, and the plugin follows it (`Engine::check_records`). Once a load the
  driver made has settled, the configuration (`$51FF`) and the record (`+$02`, `+$03`) of every unit that takes a preset are
  compared with what the driver asked for and holds. What differs is taken from the records and offered to the
  host through the same path as a preset chosen on the panel, with only the values that differ. The status
  names the cause: the slot's map on ("unit A's Program Change Map (SYSTEM pages) loaded 05 for 33"), the
  slot's channel or enable not the cold start's ("unit A's MIDI channel is not 1 ..."), or another unit on the
  same channel. Checking every unit's record also catches a program change landing on another unit, without
  the driver reading the channels. Until the host asks for something else, its asked value counts as the one
  the load came out as, so asking again loads nothing. The note stays until the next load or panel key.
- A program change the OS ignores (no HALT within `kGiveUp`; the receive switch `$4C53`, "MIDI Prog Change
  MasterSwitch", off, or no slot on the channel) keeps its own status. The driver takes the step as done.
- `check_machine` section 6: unit A's map on in a session's battery RAM, entry 33 = 5. The host's Preset A 33
  comes back as 5, readout "05 Multi Plate", the status names the map, asking for 33 again loads nothing, and a
  `state()` round trip keeps 5 (struct, trailer, nothing loaded).

**The latency the host is told (`Engine::latency`)** is the rate bridge, plus the dry path through the ESPs (1.5
machine samples), plus the analog model's 65.14 machine samples, whether the plugin's "Analog model" switch
is on or off: the model runs all the time, and off, the converters alone run through delays as long (65 machine
samples, `core/analog_stage.hpp`), so switching changes neither the timing nor what the host is told. The dry path was measured on the emulated board with config
43 and 1U 99 "No Effect" on every unit. Input 2 reaches output 2 one sample later: unit B, SER0 in, its program,
SER1 out to the DAC. Input 1 reaches output 1 two samples later: unit A's output goes to the DAC through B, over
the A SER3 -> B SER2 link, which `core/dp4.h` models a sample late after the DP/4+ digital sheets 5-8. The figure
is the mean of the two. Other configurations' dry paths run 1 to 3 samples.

The kit's latency check runs with that setting (`spec.dry`) and nothing skipped:
| host rate | the dry impulse peaks | told |
|---|---|---|
| 44.1 kHz | 117 | 117 |
| 48 kHz | 126 | 126 |
| 96 kHz | 235 | 235 |

Before round 10 the dry path was not counted, and the check was skipped.

**Endless tails (`Dp4Machine::tail_seconds`) are a list of entries, found by running them.**
- **The configurations:** all 52 were run with a burst. Three still sounded at 115 s, each while the unit that
  rings runs the configuration's own preset: 4 (PitchSwept Chain, unit A), 40 (DDL Plt Flanger, units C/D),
  49 (Lunar Self-Gen, units C/D; it sounds at about -35 dBFS with no input at all).
- **The menu's presets:** all 250 menu entries went through the kit's tail check, in slices
  (`DP4_TAIL_PRESETS`, round 6). Two never die away: 4U 24 (Vintage Tube Amp) and 2U 67 (Blazing Phaser). They
  count as endless on whatever unit they are set. Every other entry rang 21.9 s at most, within the fixed 30 s.
- **The 1U presets** are not in the menu. Round 10 ran all 100 on config 43's unit A (`DP4_TAIL_1U=1`):
  none is endless, and all die away within the fixed 30 s. The longest is 1U 49, with 14.74 s to spare.
- **What other settings get:**
  - An edited unit (the OS's mark, unit byte 0 bit 2) counts as endless, since an edit can take a decay far
    past 30 s.
  - Anything else gets the fixed 30 s, the longest decaying configuration (45) rounded up.
- **The list is keyed by entry number, not by content.** A user preset or configuration (0-49) rewritten on
  the panel keeps its entry's figure. So a rewritten 4U 24 still reports endless (over-reporting, harmless).
  An endless program written into another user entry reports 30 s unless the unit marks it edited, which
  under-reports; that case is a known gap.
- The rings depend on the presets' feedback settings, not on the algorithm alone. So the loaded algorithm
  cannot stand in for the list.

**The ES5510 model (`../../ensoniq/es5510/`, `ES5510Options::dp4()`, taken by `core/dp4.h`).** One chip, one
behaviour: the switches that describe the chip should be the same in the DP/2 and the DP/4, and only
`dram_words` belongs to the board. The switch table with the spec references is in
`../../ensoniq/es5510/README.md`. Here is each switch's reason. The DP/2 (`dp2/core/dp2.hpp`, `esp_options()`)
now takes the same `dp4()` with `dram_words` 64K; it used `dp2()` (MAME's arithmetic plus four host switches
and the skip timing), whose values are in the "DP/2 before" column:

| switch | DP/4 and DP/2 | DP/2 before | kind | reason |
|---|---|---|---|---|
| `dram_words` | 64K | 1M | board | one 64K x 16 DRAM (V53C664) per ESP on the DP/4(+) boards; the OS sets MEMSIZ $0000FF. The DP/2 OS also writes MEMSIZ $0000FF (and DLENGTH = DBASE = $FFFFFF) to both ESPs, so 64K words there too (its board's chip count is not checked: no DP/2 schematic). 1M is MAME's figure (the chip's whole address range), not a board's. |
| `skip_after_alu_write`, `host_transfer_at_end`, `host_status_real`, `host_pc_real`, `halt_dram_timed`, `dol_round` | as the DP/2 | | chip | already the same in both |
| `dil_alu_sign_extend` | false | true | chip | the ES5510's ALU is 24 bits wide. MAME's `int16 << 8` sets bits above 23 that the chip does not have, and so changes the carry of ADD/SUB/CMP for a negative DIL. |
| `spr_readback_low_ones` | true | false | chip | the DP/4 OS ORs $0F into the value it expects back from exactly DLENGTH, ABASE, BBASE and SIGREG before it compares (`esp_write_gpr`, $C5CB). So the chip returns those four bits as 1s. The DP/2 OS (U28 1.02) has the same routine at $C255-$C2D2 (ORAA #$0F at $C28A for $F5, $F6, $F7, $F9); it retries on a mismatch and raises error $32 past its limit, so under MAME's read-back it retried those four writes. |
| `delay_addr` | Masked | Mame | chip | **assumed**. Neither form is checked against a chip. Masked masks DBASE, the offset and DLENGTH to the MEMSIZ address bits and then adds. MAME adds first, so bits of DBASE below the address LSB can carry into the address. They differ only where those bits are set (the DP/4 OS sets DBASE = $FFFFFF) and the offset has fraction bits. Masked keeps a delay tap where the program put it whatever the unused DBASE bits hold. |

So the one model is `dp4()`'s chip switches, with `dram_words` set per board. **Agreed with the DP/2
session on 2026-12-02**: both machines now take `dp4()`, 64K each. Its regression (impulse renders of the
DP/2's 100 programs at 48 kHz, old against new): 87 bit-identical; 13 differ within ±0.3 dB of energy and 0.1 s
of the −60 dB point, except program 58 (2.61 -> 3.12 s). `dil_alu_sign_extend` and `dram_words` change none of
them; `spr_readback_low_ones` alone accounts for 5 (through the OS's retry timing), and `delay_addr` with the
read-back the other 8. So the DP/2 gives no evidence for or against masked addressing either: it stays
assumed. `ES5510Options::dp2()` was removed from this repository (2026-12-03); the private DP/2 emu keeps its
own copy.

**OS 1.15 against the DP/4+ manual (OS 2.0).** No classic DP/4 musician's manual was found, so the DP/4+
Reference Manual is the reference, and these differences are known:
- A killed unit's red LED: the manual says it flashes, but 1.15 lights it solid in both modes (no blink
  command, no toggling).
- 1.15 has no System parameter #60, "Mix Outputs 3/4 into 1/2" (no such string in either EPROM).
- The plugin's "1/2 and 3/4" is the jack switching the manual describes (nothing in Output 3: outputs 3/4
  summed with 1/2), at the DP/4+ board's gain: POSTOUT3/4 through R374/R386 84.5k into outputs 1/2's summing
  nodes, against R394 84.5k feedback, so each pair at unity.

**Levels, confirmed by the DP/4+ manual** (Section 1, the front panel). The plugin's eight levels are the
keypad-display board's pots (sheet 3; `plugin/dp4_machine.cpp`), one per channel as on the unit: Input 1-4
(`input1`-`input4`) before each channel's converter, Output 1-4 (`output1`-`output4`) after each DAC, the
same pot model on each. Input 3/4's pots act on what feeds inputs 3/4 (inputs 1/2 when Inputs 3/4 is
"inputs 1/2"). The editor shows a channel's row only when it can be heard: inputs 3/4 only in a
configuration whose units hear them, outputs 3/4 only when Host hears includes them and not in a 4U
configuration (which mutes them).
- Maximum output, +19 dBu. The analog board's full scale at POSTIN is 7.45 Vpp, which is +10.6 dBu at
  unity; the output pot's +8.25 dB on top gives +18.9 dBu.
- Lowest input, −34.6 dBV. That is the −10 dBV nominal level less the input pot's +24.6 dB. From the
  board's labelled levels: full scale is +4 dBu in the +4 position at the labelled −0.55 dB pot setting
  (3.474 Vpp → 4.1 → 3.85 → 10.2 Vpp at the ADC). The −10 position has 11.76 dB more gain, so full scale
  there is −9.98 dBV, and with the pot at top (25.2 dB above the labelled setting) −35.1 dBV, within the
  0.55 dB of the labelled setting.
- The manual's highest input, +22 dBu, is not derived here.
