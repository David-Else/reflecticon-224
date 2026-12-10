# Where the DP/2 core comes from

Copied on 2026-12-01 from the private Ensoniq project (`~/code/00-next-verilog-sim-explore/ensoniq/dp2`,
`emu/`; that project is not under version control, so there is no commit to name):

| Here | There | Changes |
|---|---|---|
| `core/dp2.hpp`, `core/panel.h` | `emu/dp2.hpp`, `emu/panel.h` | the include paths only (`../../ensoniq/` for the shared cores, `common/` there) |
| `core/engine.hpp` | — | new: the machine as a streaming effect (the driver that loads presets by MIDI program change, hardware-panel keys and adopt, the battery RAM, the rate bridge) |
| `core/pagereader.h` | — | new (2026-12-02): a unit's edit pages as the 1.02 OS draws them (`$A441`), run on a side 6303 over a copy of the battery RAM; on the model of the DP/4's. Checked against the panel's own pages (the round-7 stepping through the edit pages, now retired) on program 2 and by `dp2_check_machine` |
| `core/catalog.h` | — | new (2026-12-02): every algorithm's entries, drawn at boot with `pagereader.h`, as the editor's names for the slots, and which of them are lists of names (menus) |
| `plugin/` | — | new: the kit adapter (parameters, readouts, the ROM table, the front panel: its key codes and LED numbers found by pressing each in the emulator and reading the display, its layout compared against the DP/2 User's Guide v1.0, pages 7, 8, 11 and 13; see `dp2_panel.hpp`) |

The shared cores (the ES5510 and the 6303) are in `../../ensoniq/` (see `SOURCE.md` there). The plugin
holds no ROM bytes: only sizes and SHA-256 hashes of the 1.02 OS (U28) and code (U27) EPROM images.
Preset names in the checks and readouts are what the unit's display shows, read at run time.

**The private project's copies stay canonical**: its checks (`emu/check.sh`: the OS boot, the panel
protocol, the program loads against images captured from the OS, the 6303 core's peripherals) need
the ROMs and live there. Fixes are made there and copied here whole.

Before the copy, the project's machine gained what the kit needs to run it on the audio thread:
- `record_midi_out` and `record_unmapped` (both true by default) turn off the logs that grow;
- the key queue is a fixed ring (`hd6303::RxRing`), and `midi_in(bytes, n)` takes a pointer;
- `Panel` reserves its list of unknown commands when it is built.
With the logs off, nothing allocates after the machine is built (`dp2_check_machine`, the kit's
allocation checks). The project's `emu/check.sh` passes unchanged.

## Model choices

**The ES5510 model (`../../ensoniq/es5510/`, `ES5510Options::dp4()`, taken by `core/dp2.hpp` `esp_options()`).**
One chip, one behaviour: the DP/2 uses the DP/4's chip switches (the table and each switch's reason are in
`../../dp4/core/SOURCE.md`, "The ES5510 model", and `../../ensoniq/es5510/README.md`). Only `dram_words` belongs
to the board, and it is the same here:
- `dram_words` = 64K. The DP/2 OS writes MEMSIZ = $0000FF and DLENGTH = DBASE = $FFFFFF to both ESPs: 16 address
  bits, so 64K words of delay DRAM each (65536 / 35720.93 Hz = 1.83 s; 3.6 Sec Delay 2U uses both). No DP/2
  schematic is to hand, so the DRAM chips on the board are not checked.
- `spr_readback_low_ones` has the DP/2's own evidence too: the 1.02 OS's GPR write ($C255-$C2D2 in U28) writes the
  select twice ($A0), then for $F5, $F6, $F7 and $F9 alone ORs $0F into the low byte it expects ($C28A,
  `ORAA #$0F`), reads the register back ($80) and compares all three bytes. On a mismatch it writes again, up to a
  limit ($5D58), and past it reports error $32. The DP/4 OS does the same at $C5CB.
- `delay_addr` = Masked is assumed, as for the DP/4: nothing in the DP/2 decides between the two forms.
- Before 2026-12-02 the plugin used `ES5510Options::dp2()` (MAME's arithmetic and 1M words, kept for bit-identity
  with the private project's round-2 renders; the private project keeps it for that). The switch changed 13 of
  the 100 programs' impulse responses (48 kHz, 4 s after a 1 s settle; the other 87 are bit-identical): 36, 40,
  46, 58, 59, 74, 77, 81, 83, 86, 87, 92 and 98, each within 0.3 dB in energy, the -60 dB point within 0.1 s
  except 58 (2.61 to 3.12 s). Set back one at a time: `dil_alu_sign_extend` and `dram_words` change nothing;
  `spr_readback_low_ones` alone accounts for 40, 74, 77, 83 and 98 (the OS no longer writes those four registers
  again); in the other eight it and `delay_addr` both play a part.

**The plugin's Mix (2026-12-03).** Besides each unit's own Mix entry, the plugin has the kit's Mix
(`Info::mix_group` "In / Out"), one wet/dry for the whole machine: with the two units in series no one unit's
Mix takes the sound from dry to wet. It defaults to 100 % wet (the unit as it is) and delays its dry by the
latency the host is told, which section 6 of `tests/check_machine.cpp` checks.

**Endless tails (`plugin/dp2_machine.cpp`, `tail_seconds()`, `kEndless`).** Infinity for 2-Unit Presets 56
(30th St. Station) and 90 (Blazing Phaser), and for anything while a unit's edited flag is set. Every other
2-Unit Preset reports `Info::tail_seconds`, 30 s. So do the configurations and the 1-Unit Presets: none of the
200 1U presets nor the 200 configurations' own units was measured, and a fixed figure is told rather than an
endless one (`shared/README.md`, Tails: endless only where the unit is known to hold).
- How the list was made: the kit's tail procedure (`run_tail_check` with `KIT_TAIL_MEASURE=40`) on every 2-Unit
  Preset as the unit holds them after a cold start, 40 s each, then 115 s on the ones that rang to the end.
  Bank 1 (0-99, private project, round 5): 56 settles into a steady cycle at -65 dBFS and 90 keeps feeding back
  near -27 dBFS; both still sound at 115 s; of the rest the longest is 69, Delay & Reverb 2, 21.3 s. Bank 2
  (100-199, round 12, the same procedure, 25 presets a run in four runs): none rang to the end, so none needed
  the 115 s run and none is endless; the longest are 109 Harmonized Echos 20.4 s, 115 Ambient Flange 18.2 s,
  195 Pink Like Floyd 7.8 s and 106 Slap Happy 7.1 s; 198 Bass Tuner and 199 Guitar Tuner give no more than the
  idle noise (not judged). `dp2_check_machine` runs the kit's tail check on all 200 (the preset menu) and on
  69, 109, 56 and 90 by name.
- Why by number: 50-99 and 150-199 are in ROM, so 56 and 90 are always the programs measured. A ring depends on
  the preset's feedback values, not on its algorithm alone (Versatile Hall's decay goes up to 250 s), so the
  algorithm cannot stand in for the list.
- An edited program reports no end, since its values can ring longer than any fixed figure. A user program
  (0-49, 100-149, battery RAM) rewritten with an endless preset reports 30 s once written (the edited flag
  clears): a known gap that under-reports.

**The latency the host is told (`core/engine.hpp`, `latency()`).** The rate bridge plus the dry path through
the ESPs, 2.5 machine samples: with both units bypassed by the host, an impulse on input 1 comes out 1, 2 or 3
machine samples after the bridge, by configuration (13, 19 and 68 of the 100 programs; input 2 is unheard in all
100, which are 1 Src: Mono In). 2.5 is the mean, as the DP/4 tells its own; every configuration is within 1.5
machine samples (42 us), most within 0.5. `dp2_check_machine` section 6 checks it on program 69 at 44.1, 48 and
96 kHz. The kit's own latency check (section 3) is skipped: its dry setting goes in at the boot, where the DP/2
keeps the OS's bypass and Mix, and no program is dry by itself.

**The footswitch contacts (`plugin/dp2_panel.hpp`).** Panel codes 14, 6, 15 and 7 are the rear panel's
footswitch contacts 1-L, 1-R, 2-L and 2-R, found on the SYSTEM/MIDI pages "Footswitch 1-L =" to "2-R =" (31-34) by
setting each to Increment Preset in turn; `dp2_check_machine` section 5 checks them. Not drawn (rear panel).

**Configurations, 2U and 1U presets (`core/engine.hpp`, the driver; `plugin/dp2_machine.cpp`, the 2-Unit
Preset, Configuration and 1-Unit Preset A and B).** Found in the 1.02 OS (U28) and checked by loading every
configuration and preset in the private project (rounds 11 and 12); `dp2_check_machine` sections 5 and 6 check
what the plugin does with them.
- The program-change handler ($B30D) takes the channel's slot from the table at $5B2B (channel 1 unit A,
  2 unit B, 3 the configuration). $8FEA picks the list: channel 3 the configurations (0-199, CC 32 for the
  bank), channels 1 and 2 the 2U presets when $5AF7 = 0, the 1U presets when $5AF7 = 1. $5244 holds the
  configuration. (Round 11 read channel 3's list as 0-53; wrong: round 12's check of the panel's configuration
  menu reached 57, "3.6 Sec Delay 2U", and every number 0-199 loads by CC 32 and a program change.)
- The configurations' records ($5B bytes: a length, the 16-character name, unit A's and B's value blocks as in a
  2U preset, then the configuration's own settings) are 200, in two banks as the presets are: user
  configurations 0-49 in the battery RAM at $6000 and 100-149 at $0000 (factory copies after a cold start, from
  the code EPROM's banks $1E and $1F: "Mono Vocal Setup" .. "Science Lab", "Basic Mixdown" .. 143, then six
  " * Available *"), and ROM ones in the code EPROM, 50-99 in bank $1A ("1 Src: Mono In", "1 Src: Stereo In",
  "Select 1U Preset", "Vocoder 2U", "Vocal Remover" .. "Gobi Desert") and 150-199 in bank $1B ("2 Src:Stereo
  Out", "2 Src:2 Mono Out", "Chorus + Delay" .. "2 Parametric EQs"). Found by loading each of the 200 by CC 32
  and a program change on channel 3, then its name in both images: each loads its record's units, named by
  list 2 in the unit structs (below). Byte $57 of the record is 1 in exactly the 92 configurations that set
  $5AF7 to 1: 33 "Stereo Grunge CV", 52 "Select 1U Preset", 100-139 and 150-199 (the 2-source ones, whose units
  the display shows apart, "A:rev   B:ddl", with no routing sign between them); the plugin reads it to know
  which configurations' units take 1U presets.
- CC 32 on a channel sets a bank bit ($5DB5 bit 4, handler $B597) that adds 100 to the next program changes
  on that channel, and stays set. Each load sends CC 32 first (0 for 0-99, 1 for 100-199): before round 11
  the driver sent the program change alone, so a bank left set (by the MIDI the panel sends, or a host's CC)
  would have loaded preset n + 100. 2U presets 100-199 (bank 2) load the same way in a configuration with
  $5AF7 = 0 (105 "Rhythmic Panner", 150 "Clean Amp 3", 199 the tuner, whose own screen takes the display over
  and leaves $5B20 at the number before it).
- What a unit runs is in its struct ($51C6 A, $5204 B): +$02 the number, +$03 the list (0 a 1U preset, 1 a 2U
  preset, 2 the configuration's own unit). The digits' list ($5B25) is not enough: after the power-up it is 1
  with a configuration's own units running. The driver and the panel's adopt read the structs.
- The 1U presets' records ($33 bytes: a length, the name, the value block) are in the battery RAM for 0-49 and
  100-149 (second and third 8 KB pages, from 0) and in the code EPROM for 50-99 and 150-199 (banks $18 and $19,
  from 0); the 2U presets' ($57 bytes) follow each table at $9F6.
- The host's selection (round 12, from the audit of round 11): the 2-Unit Preset (`program`, -1..199) and the
  Configuration (`config`, -1..199) are both always shown, each a list of the names the unit holds after -1;
  the one not running reads -1 ("the configuration's" / "the program's"). Choosing an entry in either loads it
  and sets the other to -1; -1 chosen on the 2-Unit Preset loads the configuration it runs in ($5244), with
  that configuration's own units; -1 on the Configuration goes back to the 2-Unit Preset last chosen. The
  2-Unit Preset runs in the 1-source configuration last loaded (50, the cold start's, at first); one whose
  units take 1U presets is left for it first. 1-Unit Preset A and B (`presetA`, `presetB`, -1..199, -1 the
  configuration's own unit) are shown while a configuration whose units take them runs; one set while another
  runs (automation) chooses 52 first, as the User's Guide selects 1-Unit Presets. The rows are named as the
  User's Guide names them (2-Unit Presets, Configurations, 1-Unit Presets); the ids stay `program` (the
  parameter since round 1), `presetA`/`presetB` and `config` (the DP/4's ids for the same settings).
- The panel's selection is offered to the host from the unit structs: the 2U preset the units run (0-199), or
  the configuration ($5244) with each unit's 1U preset. A saved session reopens on what ran: the battery RAM
  brings it back, and the host's value that names it wins over the other's stale one.
- Why the audit's reopened session showed "Vocal Plate 2 / A:Large Plate" (round 10, before this): the round-10
  driver loaded the host's program 2 by a program change on channel 1 without reading $5AF7. After a panel
  configuration 52, $5AF7 = 1, so the OS took it as 1U preset 2 ("Vocal Plate 2", Large Plate) for unit A.
  Since round 11 the driver loads a 1-source configuration before a 2U preset when $5AF7 = 1.

**The driver's timings (`core/engine.hpp`) are assumed: none is read from the OS.** Each guards one wait. A
probe on the running 1.02 OS (private project, round 12, `out/r12/probes/timing.cpp`, `timing_cfg.cpp` and `boot.cpp`) measured
what each waits for: 612 loads by program change, each after CC 32 (configurations 0-199, a few again; 2U
presets 0-199 and 2 again; 1U presets 0-199 on unit A in configuration 52 and 5 and 150 in 152, 0, 7, 99, 150
and 199 on unit B; `timing_cfg.cpp` has configurations 54-199), 12 SysEx parameter changes, 11 panel keys
(held 20 ms), 3 knob detents (5 ms pulses), and the power-up from a cold and a saved battery RAM. Every value holds against what was measured; the narrowest is `kLinkQuiet` (12 ms
against 9.01 ms). No value was changed for the table.

| constant | value | what it guards | basis |
|---|---|---|---|
| `kTick` | 64 frames (1.8 ms) | how often the driver and the panel-key queue run | a rate, not a timeout |
| `kSettle` | 300 ms | a load is over once the ESPs see no write for this long after the OS releases HALT (slots read, or edits sent, before that would see a half-loaded unit); the panel adopt waits for it too, and the power-up (with the mute off) | assumed; measured: the longest pause between writes inside a load 6.0 ms (2U 70; configurations 3.7 ms, 1U presets 0.5 ms), 36.4 ms on the tuner (2U 198), whose writes never stop |
| `kMaxRamp` | 1.5 s | ... or this long after the HALT release, for a load whose writes never pause, so the driver is not held forever | assumed; measured: the writes of 610 loads end at most 338 ms after the release; the tuners (2U 198 Bass Tuner, 199 Guitar Tuner) write on and end by this cap |
| `kGiveUp` | 4 s | a program change with no HALT this long after it was not taken (the MIDI settings changed on the SYSTEM pages): the status says so, unless the OS shows that number already running | assumed; measured: HALT 171-485 ms after the program change on all 612 loads (1U 171-172 ms, 2U 241-286 ms, configurations 243-334 ms, 482 and 485 ms the first after a power-up) |
| `kHold` | 50 ms | a host-panel key's least time down before its release goes to the OS | assumed; measured: the OS answers a key on the panel link at most 1.7 ms after it |
| `kQuiet` | 800 ms | host-panel keys quiet this long: the host adopts what the panel set and the driver may send again, rather than typing over a key sequence the player is in | assumed (a user-interface choice) |
| `kKnobPulse` | 5 ms | one knob detent: the edge on P20 (input capture, the direction on P21) held this long | assumed; measured: the OS took each 5 ms detent (its page at most 1.7 ms after) |
| `kBatteryEvery` | 500 ms | how often the battery RAM is copied for the readouts and the session | a rate, not a timeout |
| `kReadEvery` | 50 ms | how often the units' RAM is read between jobs | a rate, not a timeout |
| `kStepMin` | 25 ms | the least wait after a driver key, or after a SysEx value shows in RAM, before its page counts as drawn | assumed; measured: the first panel byte at most 4.5 ms after a key or message |
| `kLinkQuiet` | 12 ms | the panel link quiet this long: the OS has drawn the page, and the next key may go | measured: the longest pause inside a page 9.01 ms (SysEx pages; 1.12 ms after a key); the 3 ms margin is assumed |
| `kNoAnswer` | 250 ms | a key the OS sends the panel nothing for counts as drawn after this | assumed; measured: a SELECT after CONFIG got no answer; every answered key or message began at most 4.5 ms after |
| `kStepMax` | 800 ms | a bypass key with no page drawn this long after it: the bypass is reported refused (with `kEditMax`, the kill mode's limit) | assumed; measured: the answered keys' pages ended at most 63 ms after the key |
| `kEditMax` | 1.5 s | a SysEx parameter change (or the kill mode's) the RAM does not show this long after it went was not taken: the status says so | assumed; measured: the value in RAM 122-419 ms after the message (419 ms the first after a load), the page's last byte at most 448 ms after |
| `kKeyDown` | 20 ms | a driver key's hold | assumed; measured: the OS took each 20 ms key (its page at most 1.7 ms after) |
| power-up `least`, `most` | 2 s, 20 s | the engine's power-up runs at least `least`, then ends at the mute off and `kSettle` with no write, or at `most` regardless | assumed; measured: the last power-up write 9.21 s after power-on from a cold battery RAM (the factory copy), 8.15 s from a saved one |

**GainChange (`core/pagereader.h`, `plugin/dp2_machine.cpp`).** A read-only entry (type $49, records $E122 and
$E12D) in the compressors, expanders and gates of seven algorithms. Its page printer ($A266) draws a bar of
$5E94 and the held peak as dB; while the page is up the OS fills $5E94 every fourth pass of $C84A from GPR $BF
of the unit's ESP (read through $C30B, high byte first; the unit's struct +$26 gives the chip, $0800 or
$0A00), looked up in code bank $0A ($2F03 + the top byte for $E122; for $E12D, $2F83 + half the top byte when
it is 4 or more, else $2FC3 + the top 12 bits). The plugin does the same lookup on GPR $BF as the engine
publishes it and has the page drawer draw the page with that value, so the row shows the OS's own text
("-42dB" .. "0dB", line 1 only: the bar is line 2). From the 1.02 code and a traced page draw on program 26.

**The LCD (2026-12-10, `plugin/dp2_panel.hpp`, `kLcdGlass`).** The hardware panel draws the 2 x 16 LCD as dots: the
module's ROM characters as code A00, after the table in Hitachi's HD44780U datasheet (`shared/core/hd44780.hpp`;
no character ROM is read), the OS's own glyphs as its `$93` downloads define them, and the controller's underline
cursor while `$86` has it on (bit 1, a guess from the HD44780's display-control bits). Dark characters on
yellow-green glass, colours and line pitch (10 dot rows) from a photograph of a powered unit. The panel still
reports the text (`PanelState::alpha`) for the checks and readouts.

**The inputs' signal and peak LEDs (`plugin/dp2_panel.hpp`, `kSignalDb`, `kPeakDb`).** Not the OS's: with a
1 kHz sine at -40 to +6 dB below full scale on either input the 1.02 OS changes none of the LEDs it sends
(private project, round 11). There is no DP/2 schematic, so the DP/4+ one stands in for it, as it already
does for the pots (assumed the same circuit): on the Digital Board 401024201 Rev C, sheet 3, the gate array U45
drives each channel's level lines CH1_30DB, CH1_12DB and CH1_6DB (to CH4_*), stretched by a diode, 27K and
0.1 uF each (CR200-203, R201-204, C200-204 on the 12DB lines; CR3-6, R1-4, C1-3, Q16-19 on the 6DB lines), out
on J12 to the Keypad-Display Board 401024101 Rev D, sheet 2 (P4 "CHANNEL LEVEL LED'S", inverters U13/U14, LEDs
L17-L28). They are neither analog comparators nor an OS latch but the gate array's reading of the converter
data, and the thresholds are the nets' names: 30, 12 and 6 dB below full scale. Assumed for the DP/2, which
has two LEDs an input: green signal on the 30DB line, red peak (the guide: it warns the input is near too
loud) on the 6DB line. Lit from each input converter's largest code since the panel was last drawn
(`Engine::take_input_peak()`), which stands in for the stretching (with no audio in between the machine has
not run, and they keep their state); the 27K/0.1 uF time constant (2.7 ms) is not modelled. `dp2_check_machine` section 5 checks the levels (-40 dB dark, -20 dB signal, -3 dB both).
