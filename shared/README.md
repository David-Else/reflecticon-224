# Shared code

The plugin and web framework every machine folder is built on (a folder at the repository root with
`core/`, `plugin/` and a `CMakeLists.txt`; `machines.cmake` finds them). Imported 2026-11-20 from the private gear-plugins repo, where it was
`shared/plugin-kit/`; the code still calls itself the kit (`kit::`, `kit_*.cpp`,
`add_machine_plugin`). Their plugin names and codes are listed in the top-level README. The 224's own plugin (`224/juce-plugin/`) is not built on this yet.

Bring your own ROMs: no ROM or firmware bytes are in this repository or in the binaries. The
plugins read the user's files at run time and remember only their paths.

## Layout

```
shared/
  core/    JUCE-free: Machine interface, Host (thread hand-offs), rate bridge + resampler,
           mailbox, seqlock (panel and battery RAM out of the audio thread), ROM recognition
           (SHA-256 / file name), the hardware panel layout (panel.hpp) and the baker that lights
           it as one object for the editor (panel_bake)
  juce/    kit::Processor and kit::Editor (generic, built from the machine's parameter table),
           kit.cmake (add_machine_plugin), ad-hoc signing, the editor-shot tool
  tests/   host_checks.hpp: checks every machine must pass (run_standard_checks)
           check_kit.cpp + stub/: the kit's own check on a test machine that needs no ROMs
  chips/   CPU and peripheral cores that more than one machine runs: one copy of each, with its
           licence and where it comes from (chips/README.md)
  machines.cmake  finds the machine folders and writes <build>/machines.tsv, the machine list the
           release workflow and web/build.sh read
<name>/                  one folder per machine, at the repository root
  CMakeLists.txt         the plugin and the check tool
  core/                  the emulator (copied from its research project; core/SOURCE.md says from where)
  plugin/<name>_machine.cpp  the kit::MachineType: parameters, ROM table, boot, readouts, presets
  plugin/<name>_panel.hpp    the hardware panel layout, if it has one
  plugin/<name>_plugin.cpp   KIT_DEFINE_PLUGIN(...)
  tests/check_machine.cpp
ensoniq/                 cores two machines share (dp4/ and dp2/): the ES5510 and the 6801/6303 CPU
```

## Adding a machine

1. Put the emulator's core under `<name>/core/`.
2. Write a `kit::Machine` (prepare, set_params, process, latency; optionally readouts, presets,
   state) and a `kit::MachineType` (parameter table, ROM specs, boot function).
3. `add_machine_plugin(...)` in `<name>/CMakeLists.txt`, with `RELEASE_ROMS` (the ROMs a user needs,
   for the release notes) and `WEB` if it goes on the web page (`WEB_SOURCES` and `WEB_FLAGS` for what
   its web module needs besides `plugin/<name>_machine.cpp`). That is all the registering there is: the
   root project adds every machine folder, the release workflow and `web/build.sh` read the list CMake
   writes (`machines.cmake`), and a product, bundle ID or plugin code another machine has is an error.
   A CPU or chip core another machine already runs is included from `shared/chips/`, not copied.
4. A test, `tests/check_machine.cpp`, that loads the ROMs (`kit_test::load_roms`), calls
   `kit_test::run_standard_checks(type, roms, spec)` and then runs the machine's own checks. The
   `kit_test::Spec` gives what only the machine knows: a parameter to change, its longest settings
   for the tail, a panel key and what it sets, a dry setting for the latency. A check the machine
   cannot take is skipped by name with the reason (`spec.skip["latency"] = "..."`), which is printed;
   one left without either fails. So every check reaches every machine, including ones added later.

The kit does the rest: host parameters, the worker thread that applies them, machine swaps
without locking the audio thread, mono/stereo input, latency reporting, finding and remembering
ROMs, saved state, and the editor. An input sample that is not a number reaches no machine: the
host passes silence in its place.

Optional parts of `kit::Machine`, each with what goes wrong if it is left out:
- `tail_seconds()`: the ring in the current settings, where it follows from the unit itself (see
  "Tails" below). Without it the host is told `Info::tail_seconds`, one figure for every setting.
- `Info::hide_unused` and `Info::pages`: for a machine with far more parameters than any one
  setting uses. With `hide_unused` the editor hides a parameter whose readout is blank (instead of
  dimming it) and packs the groups into two columns, each under the last in its column in the
  groups' order, choosing columns that make the page shortest (the first two groups head the
  columns; groups titled alike but for a trailing number, "Delay 1" and "Delay 2", stay in reading
  order: a later one never left of an earlier one); `pages` puts groups whose title starts with a
  page's prefix behind that page's button, with the prefix left off. With no machine running
  (no ROMs yet) nothing says what is used, so `hide_unused` hides the paged groups and the page
  buttons; a page whose groups are all hidden (a unit joined to another) loses its button, and the
  first page with something on it shows instead. Left out, every parameter shows. Where two columns
  would make the window taller than 900 points (a 14-inch MacBook Pro's 982-point screen less the
  menu bar and a plugin window's title bar), it uses three narrower ones, the first three groups
  heading them, within 1512 points wide (not on a page with a wide group, below).
- `Info::wide_groups`: groups drawn as wide as two columns, their rows running down the left half
  and then the right, for one long list that should read in order (an algorithm's parameters). A
  wide group goes under everything before it. Left out, a long list is one tall column.
- A setting whose values are names is a list, never a slider: a mode or a type ("PEAK", "RMS1" ...
  "RMS20", "HALLWY"), and a program, preset or configuration selector ("02 Versatile Hall").
  `run_standard_checks` holds every machine to it with two checks: "word sliders" sets each slider
  with a readout to six values across its range and fails where four or more readouts are words (no
  digit, or letters then digits alone); "names" sets each to twelve, the soft slots in use among
  them, and fails where the readouts are words or numbers carrying names.
- `Readouts::choices`: per parameter, what the editor offers now, where the machine knows better
  than the fixed range: `names` (a name per value from the parameter's minimum) turns a slider into
  a list of them, and `top` cuts the slider to the values that do anything now. The host parameter
  stays a stepped number. Return the same pointer while nothing in it changes (readouts are copied
  for the editor many times a second); the editor refills a list only when its names differ. Mark a
  parameter whose values are always names (a program selector) `Param::listed`: the editor leaves it
  out while there are no names to show (no ROMs yet) instead of drawing its number, and the "names"
  check fails it if the machine gives none while it is in use.
- `Param::section`: a sub-heading inside the parameter's box, drawn above the first of a run of
  parameters that share it (a reverb's "Bass" pair). Left empty, a box is plain rows. A machine
  whose controls change meaning with its program can give a different one now through
  `Readouts::Choice::section` (set, even to "", it replaces `Param::section`).
- `Readouts::Choice::meter`: the parameter now shows a value the unit measures (a compressor's gain
  change), so the editor shows its readout alone, without a control. Left false, a meter gets a
  slider that does nothing.
- `adopt_through_params()`: return true if panel keys only ask for a setting and the machine takes
  it in `set_params()` (use `kit::PanelSettings` in `core/panel.hpp` for those). A machine whose
  firmware takes the keys itself leaves it false. Wrong either way and a key changes the host's
  parameter without the machine following, or the firmware gets its own setting typed back.
- `PanelState::locked`: keys the panel draws pressed in, for push-on / push-off buttons and the
  pressed one of an interlocked row (the H949's), which the machine knows from its settings.
- `PanelElement::colour2`: a two-colour LED (the H949's function LEDs), lit in `colour` by `leds[id]`
  and in `colour2` by `leds[id + 1]`; `LedClear` draws its lens clear, grey when unlit.
- Soft parameters (`kit::soft()`, `Readouts::label`): for a unit whose parameter list depends on the
  loaded algorithm, a fixed set of slots that the machine names and fills per setting, as the
  224 plugin's slider_k are. The editor gives each slot the machine's name, and the host shows the
  name with the value. With `hide_unused` the slots the setting does not use leave the editor, and
  `Readouts::choices` turns a slot whose values are names into a list (its `values` give the Float
  slot's value for each name). With `hide_unused` a slot is also hidden while the machine gives it
  no name, and whenever no machine runs, so the table's placeholder name never shows. Without them,
  every slot carries one fixed name ("Param 3") with the real name pushed into the readout.
- `Info::midi_input` and `Machine::midi()`: for a unit played from MIDI (a vocoder's notes). The
  plugin then takes MIDI (`MIDI_INPUT` in `add_machine_plugin(...)`, which also makes the AU a music
  effect, `aumf`: Logic sends MIDI only to effects of that type) and hands each event's bytes to `midi()` on the
  audio thread, before the `process()` call whose block holds it, with its offset there. A machine
  behind a rate bridge stamps it with `RateBridgeT::internal_time(offset)` and keeps it in a
  `kit::MidiQueue` (`core/midi.hpp`) until its render reaches that sample (`RateBridgeT::rendered()`),
  so a note lands with the input audio it came with whatever the block sizes; the "midi" check holds
  every such machine to that (bit for bit at random block sizes) and to no allocation. Left out, the
  host's MIDI goes nowhere: the plugin shows no MIDI input and an AU host offers it none.
- A panel may read `std::chrono::steady_clock` (meter fall, key holds). In the browser the worklet
  supplies that clock from audio time (`web/page/worklet.mjs`).

What the audio thread publishes for other threads (the panel, a copy of the battery RAM) goes through
`kit::Seqlock` (`core/seqlock.hpp`): a seqlock over a plain struct copied with `memcpy` is a data race
even though its torn copies are thrown away, and ThreadSanitizer reports it.

Outside its folder a new machine is named only in two documents: the root `README.md` (the machine
list and both folder lines) and the status table below.

## Building

```
cmake -S . -B build -G Ninja   # from the repository root -DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE
cmake --build build
build/<name>/<name>_check_machine <folder with its ROMs>   # which ROMs: RELEASE_ROMS in <name>/CMakeLists.txt,
                                                          # or build/machines.tsv for every machine
```

The editor must fit the screen: every page and the hardware view at most 1512 x 900 points (a 14"
MacBook Pro's screen less its menu bar, Dock and the window's title bar). `<target>_editor_shot fit`
measures them as set, on each factory preset as well with `presets` (`presets=5`: every 5th), and on
each value of a setting that changes the layout with `sweep=program:0:99`; it exits 1 if any is
larger. Under an empty `CFFIXED_USER_HOME` it measures the editor with no ROMs. A machine whose
layout follows its program gives its sweeps at the top of `tests/check_machine.cpp`.

## Checks on a pull request

`.github/workflows/checks.yml` runs what needs no ROMs: every machine's check tool compiles, the
kit's own check runs on its test machine (`shared/tests/stub`, a feedback delay with a 16-byte table
the test writes itself), also built with the sanitizers (below), every web module builds, and the
test machine runs in Node set up as the page's AudioWorklet is. The same, locally:

```
cmake -S . -B build-checks -G Ninja -DKIT_CHECKS_ONLY=ON   # no JUCE
cmake --build build-checks && ctest --test-dir build-checks --output-on-failure
sh web/build.sh stub && build-checks/shared/tests/check_kit --write-rom /tmp/stubrom   # an existing folder
node web/tests/node_check.mjs stub /tmp/stubrom
```

A machine's own check tool still needs that machine's ROMs, so it runs only on your computer: run
it before opening a pull request that touches the machine or the kit.

## Sanitizers

`-DKIT_SANITIZE=address,undefined` or `-DKIT_SANITIZE=thread` builds every target with clang's
sanitizers: reads and writes out of bounds, use after free and undefined behaviour (signed overflow,
shifts past the width), or data races between the audio thread, the Host's worker and the thread
driving it. The kit's allocation check sees only `operator new`; these see what it cannot. One
command builds both and runs the kit's check and every machine's check tool under them:

```
sh shared/tests/sanitize.sh                  # or: --only tsan, --jobs 2, dp4 sg323
```

A machine's ROMs are read from `<ID>_ROMPATH` (`DP4_ROMPATH`, as the plugin reads it), else from
`roms/` in its settings folder (`~/Library/Application Support/ReflecticonDP4/roms` on macOS); a
machine with neither is skipped and named. Each tool's output is in `build/sanitize-*/logs/`. A run
fails if the tool fails or its log holds a sanitizer report. Run it with the machine's own check
before a pull request that touches a machine's core or the kit's threads.

## In the browser

`web/` builds every machine into one static page (wasm in an AudioWorklet, bring your own ROMs,
kept in the browser). See `web/README.md`.

## Machines

| Machine | Status |
|---|---|
| DN780 (v2.2 firmware) | plugin builds, kit checks and readout checks pass. Programs: the 4 reverbs, Alive, Non-Linear, Reverse, Delay, ADT, Multitap Echo. Not yet: v1.5, Sound-on-Sound, Infinite |
| RMX16 (v3.2 firmware) | plugin builds; kit checks, typed-settings checks on all 17 programs and pluginval (strictness 10) pass. The whole machine runs live (32x real time); settings are typed on its keys and read back from its display. Hardware panel (2026-11-18): a vector front panel whose keys, pots and power switch go straight to the firmware, with what they set adopted as parameters; stores live in the battery RAM, saved with the session; the level LEDs light at the sampler's range comparators and o/flo at the DSP's clamps (`check_machine`). Not yet: ECHO's B side, the input/output level stage; the plugin's name and the output labelling (A/B) are open |
| DMX 15-80 (DMX23-3 + SHL-406 extender) | plugin builds; kit checks, typed-settings checks (delay and pitch per channel, clamps, RAM fits, one pitch board), delays heard at the typed times and pluginval (strictness 10) pass. The core matches the DMX project's engine byte for byte. The whole machine runs live (8-11x real time); delay and pitch are typed on its keypad and read back from its display; the knobs and switches apply directly (regen as the drawn F/B GAIN and F/B FILTER pots, 2026-11-18); a machine-option change builds a new machine with the settings typed in. Hardware panel (2026-11-18): a vector front panel whose keypad and nudge keys go straight to the firmware (delay/pitch typed there are adopted as parameters), knobs and switches bound to the parameters, h/room LEDs from the output level. Not yet: stores saved with the session, loop mode, power/reset; the plugin's name is open |
| StarGate 323 (PROMs 0803-0808) | plugin builds; kit checks, readout checks (all 16 predelay times from the PROMs), an impulse heard at the set predelay and pluginval (strictness 10) pass. The core is the StarGate project's C++ port of its Python model, byte for byte with the same float flags. Runs at 192 kHz inside (45x real time). Panel labels and order, with Input mute (2026-11-18). Not yet: clock drift and source level are not modelled; the plugin's name is open |
| QRS (PROMs MY U426, SIP U508, DY U633) | plugin builds; kit checks, readout checks, the factory programs' reverb times (within 6 % of the QRS project's measurements), an impulse through the host (delays, FREEZE, MUTE), panel checks, ROM handling (near-miss SIP repair, swapped slots, page-level diffs), changes while a tail rings, extremes, 44.1-192 kHz, blocks 1-4096, auval and pluginval (strictness 10) pass. The core is the QRS project's C++ port, bit-exact with its gate-checked model from ADC words to DAC words; the converters run at 80 kHz inside (68x real time). The known SIP dump's seven rotted bytes are repaired by masks. Hardware panel (2026-11-26) drawn from the manual. Not yet: compared with a real unit (8 kHz -5.9 dB against the spec's -3, the RT offset); ENHANCE, copying and the user memories |
| SST-282 (PROMs U35, U19) | plugin builds; kit checks, readout checks (audition taps and reverb tap sets from the PROMs), Room 1's taps heard at their PROM times, the panel keys (PUSH TO SET with the echo pot) and pluginval (strictness 10) pass. The core is the SST-282 project's C++ port of its Python model, byte for byte with the same float flags; runs at 96 kHz inside (~180x real time). Takes the binary images or the published text dumps. Not yet: the pot tapers and which decay state is LONG are guesses; the tail is shorter above 1 kHz than one commercial IR set of a real unit (no hardware cause found) |
| SP2016 (seven program ROMs) | plugin builds; kit checks, readout checks (decay as the unit's display shows it, pre-delay in ms), an impulse heard in every program, pre-delay moving the reverb by the set time, live knob changes without allocation, and pluginval (strictness 10) pass. The core is the SP2016 project's C++ port of its Python model, bit for bit; each knob change re-runs the program's own ROM handlers on the control thread and hands the result to the audio thread. Runs at 39,051 Hz inside (30x real time). Programs: Room, Plate, Hi Density Plate, Stereo Room, Gated Reverb (its gate decoded from the ROM's host loop; tick rate and level scale assumed), RMX Simulation + (REVERSE, NONLIN, NATURAL), Multi Tap Delay (taps, last tap from 300 ms, envelope, spacing, pre-delays; feedback at zero), Generic Reverb (no recording to compare). Hardware panel: the 16-character display with the unit's own wording, PROGRAM / PARAMETER / COMMAND / DEFINE / EXECUTE / SOFT KEY, the adjust slider (by rate on wide ranges), input, output and mix faders, meters (MONITOR shows the outputs for 10 s) and the OVERFLOW lamp, and status lamps. Stereo Room's room size is left out: it is in the ROM's table, but its value is never read and the manual lists no such control for the program. Not yet: one parameter list for all programs (the others' knobs read blank); commands limited to the softkeys (input off, reverb clear); all seven ROMs are needed |
| V-Verb (REV2496 v1.2 flash image) | plugin builds; kit checks, power-on, memories and combis by MIDI, delay memories run 10 s, the front panel, interpreter = translator (bit for bit), auval (strict) and pluginval (strictness 10, AU and VST3) pass on macOS with the flash image (CI runs pluginval at strictness 5 on Windows and Linux, without it); not yet played in a host. The whole unit runs live: the ARM control firmware on SkyEmu's ARM7TDMI core in a Triscend A7S model, and the SHARC DSP program on an ADSP-21161 interpreter with an AArch64 translator, the SHARC booted from the stream the ARM sends it. Memories and combis are chosen by MIDI into the emulated UART; each engine's settings (130 each, one per NRPN number the firmware takes, blank where the running algorithm has none) are sent as NRPN on that engine's channel and read back from its RAM, so memory loads and panel edits come back to the host and a session keeps them, and their readouts are the display's own text ("3.71 s", "4.28 kHz"), made by the firmware's drawing code; the editor shows only the running algorithm's settings, one engine at a time, within 1512 x 900 points on every memory and combi (`vverb_editor_shot fit presets`), settings whose values are words as lists (`check_machine` 2c: every value of every setting); each engine's DRY and FX LEVEL are the unit's own, and the kit's Mix is the one wet/dry over both engines; the presets menu lists the flash image's memories and combis. Hardware panel: the firmware's own LCD (two KS0108-style controllers), keys, encoders and LEDs through its panel chain, so editing works as on the unit; a memory chosen there is adopted. Windows builds with portable fallbacks (interpreter only). Checked through `kit::Host` as the plugin drives it: a memory or combi chosen after an adoption, edits under a combi, a session saved under one; the latency told is where a dry impulse comes out (memories 1-10, 44.1/48/96 kHz); a flash image whose program is not v1.2's is refused. Not yet: the clock rate setting; STORE, the unit's setup and a routing changed on the panel are not kept with the session (only the memories and each engine's settings are); POWER and LIMITER LEDs not driven, and the 44.1/48/88.2 kHz and EXTERNAL LEDs' bits are inferred (never lit at the fixed 96 kHz clock); SHARC code first reached while audio runs is interpreted, not translated (about 60 % of a core instead of 36 %); a host's own reset-to-default on a setting sends its lowest step (the settings have no default of their own: `Param::no_default` only stops the editor's double-click); boot blocks the message thread about 2.5 s (twice when a session restores: the kit boots every machine on the thread that opens it or restores its state); the web page, which it cannot run: built for wasm (interpreter only, `SH_SOFT_FLOAT`, as wasm has no rounding-mode control) it runs at 0.74-0.83 x real time on the default memories and 0.61-0.70 x with V-Verb on both engines (Node, 48 kHz; the RMX16 21-24 x in the same harness), 92 % of the time in the SHARC interpreter, booting in 6.7-8.2 s. `vverb/core/SOURCE.md` |
| DRE-2000 (v.02 firmware) | plugin builds; kit checks, the core against reverb-80's Python model (twelve panel states: the register files and 40,000-frame impulses on both outputs, bit for bit; needs that project's reference file), delays heard at the firmware's 32 N + 1 frames, a live T1 change, auval (strict) and pluginval (strictness 10, AU and VST3) pass on macOS; played in a host by the user. Programs: A, B, C and D REVERB, ECHO-1, ECHO-2, DELAY-1, DELAY-2; settings are typed on the remote's keys and the firmware computes every coefficient. Hardware panel: the remote, drawn with flat printed keys as on the unit (keys, the three displays, LEDs), driven by the firmware, so typed values, WRITE / READ of the ten memories and the cut keys work as on the unit and come back to the host; the battery RAM is kept with the session (`check_machine` 6: a program key, a typed T1, a memory written and read back, after a host program change and in a new session, each heard). The HEADROOM meter is the plugin's, from the input (which bits of the status byte v.02 sends carry it is not known). Not yet: LOW CUT / HIGH CUT (analog; the keys only light), the buzzer's sound, v.01; which byte ENTER sends is a guess (v.02 has none of its own). The arithmetic is exact, as the multiplier's rounding and the DAC's clipping are not known (`dre2000/core/SOURCE.md`) |
| DP/4 (1.15 OS and data EPROMs) | plugin builds; kit checks (settings whose values are names are lists, soft parameters named, the latency the host is told, the dry path included, at 44.1, 48 and 96 kHz, the tail on every tenth preset), readout checks (configurations and 1U/2U/4U presets named as the unit's display shows them, the units' parameters as its edit pages show them), every algorithm a preset or configuration loads showing all its fields before the modulation pages (46 of 46), the units shown against the OS's own EDIT pages over all 52 configurations and every 2U and 4U preset (352 loads), each unit's Mix and Volume heard on configuration 14, a parameter change heard (a room's decay), bypass and kill (the dry signal at unity), the eight level pots, the four inputs and outputs on the host's pair, impulses, live changes without allocation, the analog model switch (the latency told the same either way, off the converters alone delayed, switched while running back to the off output exactly), the hardware panel, a session's edits kept in the battery RAM, every editor page within 1512 x 900 points over all configurations and presets (`dp4_editor_shot fit`, the runs at the top of `dp4/tests/check_machine.cpp`) and pluginval (strictness 10) pass. The whole machine runs live (3.5x real time): the unit's OS on a 6803 core loads its four ES5510s (`ensoniq/`). Controls: Configuration, a list of the 52 names the unit holds, loaded the way a MIDI program change on channel 5 loads it, and per unit that takes a preset a Preset list (the configuration's, or 00-99 of the 1U, 2U or 4U table the configuration takes) on channels 1-4; the preset menu with the 50 configurations, the 100 4U presets and the 100 2U presets; one page per unit that runs an algorithm of its own, whether or not it takes a preset (only a unit ganged into the unit before it by a multi-unit algorithm, as D under 3.3 sec DDL 2U, has none, as on the unit's own EDIT pages); per unit Bypass (the unit's key), Bypass mode (the configuration's (b)ypass (k)ill setting: only the dry signal passes, or none) and 23 slots, every field of the loaded algorithm before its modulation pages in its edit pages' order, named and shown as the unit draws them ("Decay" 3.44 sec) from a catalog of all 62 algorithms built at boot from the ROMs, a list where the values are names, set through the OS's SysEx parameter change and offered back to the host after each load; the expanders' and gates' GainChange a meter row with the OS's own text ("-5dB", printed by the OS's routine run on the register it reads); each unit's own Mix and Volume, and the plugin's Mix (the kit's wet/dry for the whole machine, its dry delayed by the latency told, since in a 2U or 4U chain no one unit's Mix takes the sound from dry to wet); Inputs 3/4 and Host hears (1/2 and 3/4 is the sum the unit makes with nothing in Output 3, each pair at unity as on the DP/4+ board); Input 1-4 and Output 1-4, the front-panel pots as gains around each converter (the DP/4+ keypad board: up to +24.6 and +8.2 dB), each row shown where that channel is heard; Analog model, a switch (off by default): the DP/4+ analog board around the converters, modelled from its schematic (`dp4/core/analog.h`), at the same latency either way. Hardware panel drawn by function from the DP/4+ Reference Manual's front-panel section (no photograph): keys, the DATA ENTRY knob, the LCD as dots (the module's characters, the OS's own glyphs and cursor), digits, the units' yellow active and red bypassed LEDs from the OS, the inputs' Signal/Peak LEDs from the converter levels as the DP/4+ gate array and its holds light them, the eight level pots; a configuration, a unit's preset, its bypass and parameter edits made there are adopted, and a saved session reopens with them. A host load that the unit's own SYSTEM settings divert (its Program Change Map, a unit's MIDI channel) is adopted as the unit loaded it, the status naming the cause. Not yet: the modulation pages (their sources are MIDI controllers, the rear CV input and footswitch 1, none of which the plugin has, so a routing could do nothing; `dp4/core/SOURCE.md`); GainChange's text follows the gain at each refresh, without the unit's hold of the most over eight reads; 16 algorithms that no ROM preset or configuration uses cannot be loaded from the host's controls; a unit program the host's lists cannot name is shown as set on the panel; the DP/4+'s input-configuration LEDs not drawn (OS 1.15 never lights them); the Signal/Peak thresholds and holds partly assumed (the gate array's levels and the diode, transistor and LED figures, `dp4/core/SOURCE.md`); endless tails keyed by entry number (a rewritten user entry keeps its figure); the classic DP/4's own analog board and 4U output routing (no schematic); the driver's timings assumed (`dp4/core/SOURCE.md`). Where OS 1.15 differs from the DP/4+ manual (OS 2.0, the only manual found): a killed unit's LED is solid, not flashing, and there is no System #60 to mix outputs 3/4 into 1/2 |
| DP/2 (1.02 U28 and U27 EPROMs) | plugin builds; kit checks (settings whose values are names are lists, soft parameters named, the tail over the 200 2-Unit Presets), the latency the host is told, the dry path included (its own check, section 6 of `dp2/tests/check_machine.cpp`, with both units bypassed by the host after the boot, in place of the kit's, since no program is dry by itself), readout checks (the 200 2-Unit Presets, 200 configurations and 200 1-Unit Presets named as the unit holds them, the units' parameters as its edit pages show them, all 1044 entries of the 83 algorithms named from the OS's words), every entry of every algorithm given a slot (the most is 24, FuzzBox), every 2-Unit Preset and every configuration loaded through the OS and shown, 1-Unit Presets loaded on both units, a parameter change heard (a hall's decay), bypass and kill, the pots, impulses, live changes without allocation, the hardware panel, its footswitch contacts and the inputs' signal/peak LEDs, the GainChange meters, a session's selection and edits kept in the battery RAM (a configuration or 1-Unit Preset picked on the panel included), every editor page within 1512 x 900 points over all 200 2-Unit Presets, all 200 configurations and all 200 1-Unit Presets on each unit (`dp2_editor_shot fit`, the runs at the top of `dp2/tests/check_machine.cpp`) and pluginval (strictness 10) pass. The whole machine runs live (6.4x real time): the unit's OS on a 6303 core loads its two ES5510s (`ensoniq/`), the same chip model as the DP/4's with this board's 64K-word delay memory. Controls, named as the User's Guide names them: 2-Unit Preset, a list of the 200 under the names the unit holds (0-49 and 100-149 in the battery RAM, 50-99 and 150-199 in ROM), loaded as a MIDI program change on channel 1 loads it (CC 32 picks the bank); Configuration, a list of the 200 (the same banks), loaded by a program change on channel 3; both always shown, the one not running reading "the configuration's" or "the program's", choosing either setting the other to -1; per unit a 1-Unit Preset, a list of the 200, shown while one of the 92 2-source configurations runs and loaded by a program change on channel 1 or 2 (one chosen in another configuration loads 52 "Select 1U Preset" first, as the guide does); the preset menu with the 200 2-Unit Presets; one page per unit, unit B having none while one 2U algorithm runs on both; per unit Bypass (the unit's key), Bypass mode (the "(b)ypass (k)ill" setting: the input passes dry, or nothing passes) and 24 slots, the loaded algorithm's entries in its edit pages' order, named and shown as the unit draws them ("Decay" 2.15 sec) from a catalog of every algorithm built at boot from the ROMs, a list where the values are names, GainChange a meter row with the OS's dB text, set through the OS's SysEx parameter change and offered back to the host after each load; each unit's own Mix, and the plugin's Mix (the kit's wet/dry for the whole machine, its dry delayed by the latency told, since with the two units in series no one unit's Mix takes the sound from dry to wet); Input 1, Input 2 and Output, the front-panel pots as gains around the converters (the DP/4+ circuit, assumed). Hardware panel drawn by function from the DP/2 User's Guide (pp. 7, 8, 11, 13; no photograph): keys, the data knob, the LCD as dots (the module's characters, the OS's own glyphs and cursor), digits, the units' and sources' LEDs from the OS, the inputs' signal and peak LEDs (the DP/4+ board's -30 and -6 dB level lines, assumed), the three pots; what is set there is adopted, a configuration or 1-Unit Preset included, and a saved session reopens on what ran. Not yet: the tails of the configurations and 1-Unit Presets not measured (told 30 s); the tuners' Note row shows the OS's idle text, not the live note (the hardware panel shows it); a user preset rewritten with an endless one reports a 30 s tail; the input LEDs' 2.7 ms stretch not modelled; the rear footswitch jacks not drawn; the driver timings assumed (each measured against the running OS, `dp2/core/SOURCE.md`); the delay addressing assumed, in both machines; an analog model (the hook is there) |
| DP/Pro (1.10 high and low EPROMs) | plugin builds; kit checks (settings whose values are names are lists, soft parameters named, the tail on every 8th ROM effect (all 134 in a separate run, Tails below), the latency the host is told on 3005 Stereo Mix Template, dry by itself: 94, 100 and 184 samples told against 93, 100 and 184 measured at 44.1, 48 and 96 kHz), readout checks (the 134 ROM effects named as the OS holds them, recalled from the host and read back from the display; the running algorithms' entries named and shown as the Params pages print them), an impulse heard on three effects, edits through the OS (a parameter, an algorithm and a variation, Set Tweak, a Tweak knob, a modulation slot both Absolute and Additive, an LFO), each offered back after a load, with no allocation on the audio thread, each chip's Out Level at its bottom cutting the output (-72 and -290 dB on 2000 DepTh oF SpaCe, its DC hold aside), the hardware panel (key LEDs, the sample-rate LED, the auxiliary digits; Select, the Value knob and Enter recall an effect the host adopts), a session's effect and edits across a reboot, every editor page within 1512 x 900 points over all 134 effects and all 42 algorithms on each chip (`dppro_editor_shot fit`), and pluginval (strictness 10, on the VST3) pass. The whole machine runs live (1.4-1.8x real time on one core): OS 1.10 on a Musashi 68000-family core with an MC68340 model loads its two ESP2s (ES5511) through the OS's own routines, called at its main loop as the panel's keys call them. Controls, named as the unit names them: Effect, a list of the 134 ROM effects, with the two Tweak knobs under the effect's own names and the kit's Mix (the two chips run in series or in parallel, so no one chip's mix takes the sound from dry to wet), on every page; per chip a page of Algorithm (42), Variation (the algorithm's list, or "the effect's own") and the mixer's rows over the algorithm's first 24 entries, a page of the rest where it has them, and a page of its four modulation slots (source, source range, map, destination, method, the destination's Min and Max or Range); a page of LFO 1 and 2 and both chips' Set Tweak slots. Every value is the OS's own text, read from the ROM by the OS's page drawer on a second CPU context. Hardware panel drawn from photographs of a unit: keys, the Value knob, the LCD as dots in a 5 x 7 font after the module's character set, the auxiliary digits, the key LEDs (Find's included) and the sample-rate LED from the OS, the Headroom meter and Meter Function key (the plugin's: the panel's own circuit on the unit); what is set there is adopted, and a session reopens on what ran (the OS's Wake Up set aside for it, `dppro/core/SOURCE.md`). Not yet: the user banks (the OS keeps them in the session's RAM, but no host control or preset lists them, and Save and user effects on the panel are not checked); MIDI; the analog stages, Input Level knob and digital I/O; not on the web page (1.4-1.8x real time natively leaves no margin for wasm; not tried) |
| DVP-1 (program EPROM 850803) | plugin builds; kit checks (with MIDI), settings typed on the panel in all four modes and read back from the firmware's RAM, a MIDI note through the vocoder, the battery RAM across a reboot, auval (strict, as a music effect) and pluginval (strictness 10, AU and VST3) pass; every editor view on the 64 factory programs fits. The whole unit runs live: the µPD7811 host and both TMS320M10 DSPs. The INPUT LEVEL LEDs show the input after its level control, with the converter's full scale at +10 dB. Not yet: the web page (it sends no MIDI), SysEx program dumps |
| H949 (ten PROMs IC43, IC46-IC52, IC60, IC61) | plugin builds; kit checks, the core against the H949 project's Python model (eight front-panel settings, every sampled output within 6e-10 V, the CPU's FIFO counts equal), DELAY's switches heard at their times (the 200 switch is 8192 samples, 199.73 ms), an octave up and down heard (ALGORITHM 1) and the PITCH RATIO display reading them, LINE OUT passing the input at the latency told, unity at 1 kHz, the function changed while it runs (every one to every other: MAIN and DELAY ONLY keep sounding), the hardware panel's buttons (push-on / push-off, FUNCTION SELECT's two labels) and LEDs, and the editor within 1512 x 900 points on every preset (702 pt at most) auval and pluginval (strictness 10, AU and VST3) pass on macOS. The core runs the unit's own micro-program from its ten PROMs on a model of the HD921 board, with the HA931 control logic and the analog path (compander cards, Cauer filters, feedback EQ) solved from the schematic values at 4 x fs (164 kHz inside, 14x real time). Every control is the front panel's own, under its own name; the PITCH RATIO display shows the read clock (live in RANDOM and FLANGE); the hardware panel is measured off photographs of a unit, with each function switch's one red / green LED. Presets: the owner's manual's interval table, its REVERSE and DELAY ONLY examples and the alignment's feedback test; micro pitch, RANDOM and FLANGE at settings of the plugin's choosing (the manual gives none). Not yet: the calibration targets, pot tapers, op-amp swing, the data PROM's bit order, the READ handshake and the NORMAL LEDs' levels are assumptions and the compander's averaging time a placeholder (`h949/core/SOURCE.md`); ALGORITHM 2 near a ratio of 2 gives a sideband at the input's pitch as loud as the shifted tone (the Python model does too; whether the unit does is not known); KEYBOARD without the HK940 holds 1.000; not compared with recordings of a unit; the user's playtest in a host under way |

Planned: the others.

Machines set by typing keys (the RMX16, the DMX 15-80 and the DVP-1) return `live_readouts() = true`: the
host then refreshes their readouts every ~50 ms, since the display changes only once the
firmware has taken the keys. Such a machine types its settings on the control thread before
audio starts (so a session's first block hears them), and on the audio thread after.

## Tails

The tail is the one figure a plugin gives the host for how long it sounds after the input stops.
The units have no such figure. It matters for offline work (a bounce, a freeze, render in place)
and for hosts that stop running a plugin on a silent track; during playback it does nothing, and
many hosts let the user set the bounce tail anyway. So the rule here (decided 2026-11-29) is to
keep it simple and not to fit numbers:

- **A fixed, generous figure per machine** (`Info::tail_seconds`).
- **Computed only where the unit's own design gives it.** The DMX 15-80's repeats: delay and the
  F/B GAIN pot's loop gain from the schematic.
- **Endless only where the unit is holding:** a freeze (QRS FREEZE, RMX16 FREEZE), a locked-in
  loop or a feedback loop gain of 1 or more (DMX 15-80).
- **"Rung out" means 60 dB under the loudest block, not digital silence.** The RMX16 and DN780
  never return to silence once they have had a signal: their fixed-point loops settle into a steady
  noise near -85 dBFS (silent before the first input). The StarGate's input hiss is modelled, so it
  is never silent. `run_tail_check` does not count either as ring.

What the fixed figures do not cover, and what is not known:

| Machine | Tail | Not covered / open |
|---|---|---|
| RMX16 | 15 s; FREEZE endless | A decay near the top of a program's range rings for minutes. This is the firmware: it scales one loop coefficient with the decay number and stops at 63/64 (HALL A1: 36, 44, 52, 60, 63 of 64 at decay 4, 5, 7, 8, 9 and up; ROOM A0: 20, 60, 63 at 1.0, 3.0, 3.5 and up; LF +9 raises it too), and AMBIENCE at 9.9 is 64/64, the manual's unity. The factory programs ring 5.5 s at most. A per-setting tail would need each program's decay coefficient read from the live microcode. |
| DMX 15-80 | delays and F/B gains, plus 1 s | The 1 s is a margin over a measurement, not derived: the analog stages leave 0.1-0.95 s after a burst (with them off the ring is the delay alone), from the coupling high-passes (input 0.72 Hz, sampler 5.30 Hz, output 23.5 uF). |
| QRS | 60 s; FREEZE endless | The factory programs ring 46 s at most (Large dome). REVERB TIME goes to 100 s in the largest room, which 60 s does not cover. Open: the rooms ring up to about 27 % longer than their REVERB TIME labels, with a slower second slope in the large rooms. The ROM's gain table is built for the labelled times (20 steps per decade), so the cause is not known; the project's notes have the real-unit clips matching the model's decays, which suggests the unit does it too. |
| DN780 | 20 s | Every program on its longest settings rings 18.2 s at most. |
| StarGate 323 | 10 s | Every room on its longest decay rings 7.8 s at most. |
| SP2016 | 60 s | Every program's every decay step rings 32 s at most (Hi Density Plate at 50 s), except Hi Density Plate at 100 s, which decays over about 100 s until the fixed-point loop's noise stops it, 41 dB down, at 47 s. The rings follow the decay the unit's display shows. |
| V-Verb | 30 s; endless at full feedback (FEEDB or the chorus's at -100 % or +100 %) and at the phaser's top resonance | All 301 factory memories and combis, each with its own routing, ring 12.2 s at most (memory 130 WIDE SPACE) in the kit's tail check with no residue allowance doing the work (`check_machine --preset-tails`; the full check runs every 25th). Settings at their extremes ring longer: Cathedral 162.8 s, V-Verb 142.3 s (the low crossover at its top), Gold Plate 56.5 s, Chorus at 99 % feedback 54.5 s, Phaser at resonance 99 25.2 s, Delay at 99 % feedback 34.0 s, Xover at 99 % still not 60 dB down at 400 s; extend the arrangement for those. They were found by a search (each algorithm on engine A, each slot at its lowest and highest value, twice round; not values between, combinations, the routings or engine B), so others may ring longer still. |
| DP/Pro | 30 s; 2040 ThE BooMer, the Signal Generator effects 2088, 2089 and 2127, and any edited or user effect, endless | The other ROM effects ring 10.1 s at most (2051 SpAtiaL DelaYs; then 2058 TimE ModuLatoR 9.8 s, 2086 DeeP Sea EcHo 7.9 s). 2040 holds a sub-bass limit cycle. 2088 InStanT AntiQue, 2089 TabLe RaDio and 2127 ToNe Generator! sound with no input (about -74, -28 and -33 dBFS), as the DP/4's Lunar Self-Gen does. An effect edited since its load (the OS's mark) can ring far longer, so it counts as endless. Open: 2060 LusH and 2061 WilD Multi-ChoRus and 2076 SloW TreMoLo fail `run_tail_check` on some runs. After an input they hold a DC that their LFOs move about at -80 to -98 dBFS, on the check's -60 dB line; the sound under it is 66 dB or more down within 3 s. The user banks are not measured. All 134 ROM effects measured with `dppro_check_machine <ROMs> tails`. |
| DVP-1 | 10 s; endless in Internal Wave with HOLD on (the unit holds the note) | Nothing in it is a reverb: the Harmonize and Pitch Shift factory programs ring 0.4 s at most after the input stops in the kit's tail check. The Vocoder and Internal Wave programs sound only while MIDI notes play, so that check does not judge them; a note's release (DCA EG) is not measured. |
| SST-282 | 10 s | Full feedback with the longest echo rings 8.5 s. |
| DRE-2000 | from the settings: REVERB TIME x RT LOW plus the delays plus 1 s (21 s at most); an echo T ln 1000 / ln(10 / K) plus 1 s (66 s at K 0.9, T1 999 ms) | The formulas follow the panel's own definitions (REVERB TIME is the decay to -60 dB), not a measurement; the 1 s is a margin. The kit's tail check covers 15 settings (the defaults, the eight presets, which are the programs at power-up, and the four reverbs and both echoes at their longest); ECHO-1 has the least to spare (0.86 s). No setting rings endlessly: K stops at 0.9. |
| DP/4 | 30 s; configurations 4, 40 and 49 (with the configuration's own presets), the presets 4U 24 and 2U 67, and any edited preset, endless | The other factory configurations ring 11.2 s at most (45, The Pad Maker), and the other presets in the menu 21.9 s (2U 76, Delay & Reverb 2). 4 (PitchSwept Chain) and 40 (DDL Plt Flanger) still sound 115 s after a burst, and 49 (Lunar Self-Gen) sounds with no input. 4U 24 (Vintage Tube Amp) and 2U 67 (Blazing Phaser) still sound 32 s after a burst. A preset edited since its load (the unit's edited mark) can ring far longer, so it counts as endless. A user preset written over in the battery RAM is not measured. |
| DP/2 | 30 s; 2-Unit Presets 56 and 90, and any edited preset, endless | The other factory 2-Unit Presets ring 21.3 s at most (69, Delay & Reverb 2; in bank 2, 109 Harmonized Echos, 20.4 s). 56 (30th St. Station) and 90 (Blazing Phaser) do not die away. 198 and 199 (the tuners) pass only idle noise. A preset edited since its load (the digits show --) can ring far longer (Versatile Hall's decay goes to 250 s). The configurations' and 1-Unit Presets' tails are not measured (told 30 s). A user preset in battery RAM is not measured. |
| H949 | computed from the design: the delays round the feedback loops and their gain, plus 1 s; endless with REPEAT or a loop gain of 1 or more | The loop's gain at 1 kHz is the calibration's (0.9 with both EQ fully cut, a HYPOTHESIS), times the loop filters' peak over frequency; the ring then slows as it falls, by the compander pair's net exponent (2 / 2.0129, the record card's OA2A gain), and settles about 66 dB down where the model stops falling. The alignment's feedback test (DELAY 200 ms) rings 25 s against 33 s told; all six MAIN switches 49 s against 65 s. |

An alternative considered and not built: each machine timing its own ring on an impulse whenever a
setting changes. Exact, but it needs CPU on every change and threading in the kit, for a figure
hosts barely use.
