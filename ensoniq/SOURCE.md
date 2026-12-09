# The Ensoniq cores the DP/4 and DP/2 share

Two emulator cores used by both `dp4/` and `dp2/`. No machine-specific code is here, and no ROM bytes.

| Here | What | Licence |
|---|---|---|
| `es5510/es5510.h`, `es5510/es5510.cpp` | the ES5510 (ESP) DSP, ported from MAME's `src/devices/cpu/es5510/`, which includes David Löwenfels' host DRAM fix (MAME PR #16705); its DOL rounding is Giulio Zausa's measurement of a real chip, and David Löwenfels reported the skip timing first (credits in `es5510/README.md`) | BSD-3 (Christian Brunschen), `es5510/LICENSE-mame-es5510` |
| `cpu6303/hd6303.hpp` | the HD6303 / MC6801-6803 host CPU, written after MAME's `src/devices/cpu/m6800/` | BSD-3 (Aaron Giles), `cpu6303/LICENSE-mame-cpu6303` |
| `analog.hpp` | new: the hook for an analog model around the converters (`dp4/core/analog_stage.hpp` plugs the DP/4's in); none set means the converters alone | the repository's |

Each folder's `README.md` is the core's own documentation, copied with it: the switches in
`ES5510::Options` and the evidence for each, and the 6303 core's model and checks. Where a README
names a "session" or a path such as `ensoniq/dp4/`, it means the private project the core comes from.

## Where they come from, and which copy is canonical

Copied on 2026-12-01 from the private Ensoniq project (`~/code/00-next-verilog-sim-explore/ensoniq/common/`),
byte for byte:

| Here | There |
|---|---|
| `es5510/` | `common/es5510/` (`es5510.h`, `es5510.cpp`, `README.md`) |
| `cpu6303/` | `common/cpu6303/` (`hd6303.hpp`, `README.md`) |

The MAME files behind the port are `es5510.cpp` and `es5510.h` as of MAME commit `4d572136a619`
(2026-11-18), fetched on 2026-12-01; the project's reference copies match that commit's blobs. The 6303
core was written against MAME's master of the same day (`m6800.cpp`, `m6801.cpp`, `6800ops.hxx`); the
commit was not noted.

**The private project's copies stay canonical.** The checks that hold these cores to their references
need the units' ROMs and live there: the 6303 core is traced instruction by instruction against a
second, independent core (`common/cpu6303/check.sh`), and the ES5510 core renders the DP/4 and DP/2
programs against the earlier ports and MAME (`dp4/emu/check.sh`). Fixes are made there, checked, and
copied here whole; nothing is edited here first. A copy here that differs from the canonical one is a
mistake (a byte compare of the two folders shows it).

Changes made for the kit before this copy, in the canonical files:

- `hd6303.hpp`: the SCI receive queue is a fixed ring (`RxRing`, 1024 bytes) instead of a `std::deque`,
  so a machine can run on the audio thread without allocating. Same members as before; the 6303
  peripheral checks pass unchanged.

## Documents, firmware and thanks

Neither machine could have been done without what other people published and kept:

- **Jon Dattorro**, who designed most of the DP/4's algorithms, hosts Ensoniq's own "ESP Specification
  Rev. 2.4" (https://ccrma.stanford.edu/~dattorro/es5510searchable.pdf) and the DP/4+ schematics
  (https://convexoptimization.com/EnsoniqDP4/). Every "Spec" section the ES5510 README cites is that
  document, and the DP/4's analog model, pots, LEDs and board wiring are read from those schematics
  (Analog Board 401025101 Rev D, Digital Board 401024201 Rev C, Keypad-Display Board 401024101 Rev D).
- **The MAME project**: Christian Brunschen's ES5510 core, Aaron Giles' m6800 family, and the people who
  have corrected the ES5510 since (David Löwenfels, Giulio Zausa; `es5510/README.md`, Credits).
- **DBWBP** (dbwbp.com) keeps the EPROM dumps the machines were developed and checked with (DP/4 1.15,
  DP/2 1.02). None of their bytes are in this repository; the plugins run the user's own images.
- **The Internet Archive** has the DP/4+ Reference Manual v2.0 and the DP/2 User's Guide v1.0, which settled
  the bypass modes, the output switching and the levels; the 1993 DP/4 diagnostics guide came from
  zaptechnic.free.fr.
- **Owners' repair threads** on GroupDIY (78087, 85147) and the Music Electronics Forum (35340) first gave the
  clock crystals: 8 MHz by the 6803 and 73.728 MHz by the converters, which set the DP/4's 35,720.9 Hz. The
  DP/4+ schematics bear them out: an 8 MHz CPU crystal, and 75.4426 MHz (73.728 x 88/86), the same rate for
  its 88-step programs.

Other people were working on these machines before this code existed: David Löwenfels reported two ES5510
faults to MAME on 2026-11-03 (issue #16704), found while running the DP/4 1.15 firmware in a standalone
emulator, a month before this work began.
