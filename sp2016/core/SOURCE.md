# Where the SP2016 core comes from

Copied on 2026-11-29 from the private SP2016 project (`~/code/00-next-verilog-sim-explore/sp2016`,
`emu/`; that project is not under version control, so there is no commit to name):

| Here | There | Changes |
|---|---|---|
| `core/sp2016.hpp`, `core/sp2016.cpp` | `emu/sp2016.hpp`, `emu/sp2016.cpp` | none: the C++ port of the project's Python model (`tools/sim9.py`, the datapath; `tools/bcvm2.py`, the ROM's control bytecode) |
| `plugin/sp2016_machine.cpp` | — | new: the kit adapter (the rate bridge at 39,051 Hz, the program and knob parameters, readouts, the ROM table) |

The plugin holds no ROM bytes: only sizes and SHA-256 hashes of the 4 KB program ROM dumps (seven since Generic Reverb was added). The
decay readouts are what the unit's display shows for each step, decoded from the ROMs' own lookup
by the project's `tools/decay_display.py` (note `2026-11-29-1932-decay-display-decoded.md` there):
facts about the ROMs, no bytes.

Before the copy, the project's core gained a real-time-safe hand-over for the plugin, done there
so the two stay identical:
- `sp::Setup` and `sp::build()`: a program at given knob settings, built off the audio thread
  (running the ROM's handlers and laying the words out allocates);
- `Machine::use(setup, reset)`: the audio thread switches to a setup without allocating (the delay
  memory and registers are sized once, in the constructor, for up to `MAX_ROWS` microcode rows);
- `load_rom`, `select` and `set_knob` are unchanged for the project's CLI and web page.

Checked after the change (2026-11-29):
- the project's `emu/check.sh`: run-time words and impulse responses of all 7 programs still match
  the Python model bit for bit;
- the old and new core, built side by side, give identical impulse responses with knobs moved in
  five programs (Stereo Room decay, pre-delay, room size and high rolloff; Room decay and position;
  Gated decay; RMX decay and diffusion; Hi Density Plate decay);
- `sp2016_check_machine`: the plugin's path (`build`, `use`) gives the same output as
  `select` for every program.

What the programs model and what they do not (the gate of Gated Reverb is held open; RMX
Simulation + runs REVERSE only; Multi Tap Delay has fixed settings; Generic Reverb has no tail and
is left out) is in the project's `emu/README.md` and notes.

Later the same day, in the project first and then copied here (the two are again identical):
- Stereo Room's knob ranges now follow the ROM's own step counts, which the manual's table agrees
  with: position 0-13, room size 0-7, low rolloff 0-9, high rolloff 0-14 (note
  `2026-11-29-2008-stereo-room-size-vestigial.md` there). `emu/check.sh` still matches everywhere.
- Room size is vestigial in this ROM: its handler computes a value that no code reads, and sizes 0,
  3 and 7 give identical run-time words. The plugin leaves the knob out (it stays at its default); the core keeps it.

Then (2026-11-29/30), again in the project first (note `2026-11-29-2230-gate-rmx-modes-multitap-knobs.md`
there), and copied:
- the bytecode VM: FOR bounds signed, GOSUB offsets signed, compare `e3` = equality. `emu/check.sh`
  matches all seven programs after each;
- Gated Reverb's gate: the host's loop modelled (`Setup::Gate`, `Machine::set_gate`); threshold,
  attack, release knobs; the ROM's ranges; decay to step 23;
- RMX Simulation +: the ROM's mono ranges and a Program knob (REVERSE, NONLIN, NATURAL);
- Multi Tap Delay: taps, last tap, envelope, spacing and the two pre-delays as knobs.
- then: Gated Reverb's decay (a handler segment ended one statement early), three Stereo Room
  segment ends, Generic Reverb (an unrun handler, and XPROD rows scaled 128x too hard).

## Documents, dumps and thanks

- **Eventide**: Hoge and Agnello, "A Low-Cost Development System for Digital Audio Signal
  Processing", ICMC 1985 (on Eventide's SP2016 page as the "SP2016 Conference Sheet"). Its ALU opcode table
  and instruction fields are what the datapath in `sp2016.cpp` (from the project's `tools/sim9.py`) decodes
  the program ROMs' microcode with. The owner's manual is Eventide's too.
- **oldgearguy.com** (https://oldgearguy.com/Eventide/SP2016_programs.html) keeps the program ROM dumps and
  program sheets the machine was developed with, some credited there to WF Santana; DBWBP's archive holds the
  same set. None of their bytes are here.
