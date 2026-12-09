# Where the H949 core comes from

Ported on 2026-12-09 from the private H949 research project (`~/code/00-next-verilog-sim-explore/eventide-h949`),
whose Python model was built from the service manual's schematics and the unit's ten PROMs. The C++ follows the
Python statement for statement (CPython's complex arithmetic included), so the two give the same numbers:

| Here | There | What it is |
|---|---|---|
| `core/hd921.hpp` | `emu/h949uc.py`, `emu/h949.py` | the HD921 board: the PROM decode (micro-instruction, timing and data PROMs) and the CPU running the micro-program, its RAM and the read-clock FIFO |
| `core/analog.hpp` | `emu/analog.py` | the analog path: input and output Cauer filters, the dbx 303C compander cards, the HP941 feedback EQ, solved from the schematic values (nodal analysis, bilinear transform at 4 x fs) |
| `core/unit.hpp` | `emu/panel.py`, `emu/unit.py` | the HA931 control logic (VCO, single-sideband clock, RANDOM's shift register, FLANGE's comparators), the MAIN mix, the feedback loop and the alignment's calibration |

No PROM bytes are here: the machine reads the user's files and checks their SHA-256.

Checked after the port (2026-12-09, `h949_check_machine ROM_DIR REF_FILE`, the reference written by the project's
`emu/refgen.py`): in nine front-panel settings (NORM in both algorithms, EXTEND, µPC SHARP, FLANGE in MANUAL and in
KEYBOARD, RANDOM, REVERSE, DELAY with both feedback loops and EQ), every sampled output within 6e-10 V of the Python
model, the sums of squares equal to 9 digits, and the CPU's FIFO counts equal (in REVERSE one read-clock pop that
lands exactly on a sample boundary is counted in the next sample: the outputs are the same).

## What is read off the pages, and what is assumed

**CONFIRMED** (read off the service manual's pages or the PROM bytes):
- the clocks: 105 MHz / 16 / 2 = 3.28125 MHz, 80 steps a sample, fs = 41,015.625 Hz; FSYS = 2 fs; SHFT every
  50 samples (T11);
- the micro-program: the PROM decode follows the HD921 schematic's pin wiring, checked against the T19 timing
  diagram for every timing-PROM output; the delays the switches give come out of it (the 200 switch is 8192
  samples, 199.73 ms; "6.25" is 256 samples, 6.24 ms);
- the FIFO between the read clock and the CPU (two 40105s in series, 32 deep);
- the VCO law (10.25 kHz at +1 V to 82 kHz at +10 V, linear), the single-sideband clock's range ("approx." 20 to
  600 Hz, 20 to 6000 Hz in µPC, T11), RANDOM's 17-stage shift register and FLANGE's comparator divider (REV D);
- KEYBOARD with no keyboard signal holds the read clock at FSYS in every function, so FLANGE, RANDOM and µPC
  freeze too: IC31 picks FSYS after the VCO / SSB choice (HA931 sheet 3), as T7 and the owner's manual p 4 say,
  and the alignment's RANDOM + KEYBOARD step reads 1.000;
- the MANUAL pot is linear (HP941 sheet 2 "10k LIN", T7); the PWM that sets the single-sideband clock (HA931
  sheets 4-5: TRANG at FSYS / 2, 100k into 220 pF, IC22's 15k / 10k, the comparator); the knob law is computed
  from these values;
- every resistor and capacitor of the filters, compander networks and feedback EQ that the sheets print;
- the front panel's controls, their functions and restrictions (owner's manual, in the same PDF).

**HYPOTHESIS** (not printed; each is marked where it is used):
- the data PROM's output order ('masks': every program constant becomes 2^n - 1);
- the READ handshake's polarity and its latch at step 48; REPEAT simply masking the RAM write; the unconnected
  LS-TTL inputs reading 1; the inter-slice shift links;
- RSTFIFO (a change between the VCO and SSB read clocks) clearing IC13b as well as the FIFO: IC13b's clock is
  the output side's DIR and its D the input side's DOR (sheet 6), and a 40105 master reset is taken to raise DIR
  (not checked against a data sheet). Without it the model locked READ low after such a change and MAIN went
  silent for good;
- op-amp swing 13.5 V on +-15 V;
- the single-sideband knob law (µPC, FLANGE, RANDOM): f_q is linear in the PWM's duty between T11's end points.
  The duty comes from the drawn triangle, with IC22's undotted junction read as a crossing. A switch-level
  simulation of the drawn oscillator agrees within 2 %. The PWM is taken to see the VCO's +1..+10 V, so the
  bottom tenth of MANUAL holds f_q at 20 Hz and the top 5 % at its maximum; µPC reaches 1.010 at about 2 on the
  dial. The owner's manual says µPC is finer near 1:1 (p 6). The drawing does not do that, and the model follows
  the drawing;
- the alignment's calibration targets: the top green LED 6 dB below clipping, the alignment's 20 V p-p across
  the balanced output, "output decays gradually" read as a loop gain of 0.9 at 1 kHz with both EQ fully cut;
- the INPUT LEVEL and EQ pots' taper (marked LOG; the common 10 % A taper);
- the three green NORMAL LEDs at -18, -12 and -6 dB (the plugin's panel only);
- the model's outputs come out inverted (the compander cards' inversions are not tracked); the plugin flips
  the sign so that it does not invert.

**PLACEHOLDER**: the dbx RMS detectors' averaging time (C15 / R33 "select per spec", not printed): 10 ms.

**Not emulated**: the HK940 keyboard (KEYBOARD mode acts as with no keyboard connected: ratio 1.000, every
function frozen);
POWER; the rear panel's remote functions other than CV IN.

## Known behaviour to look into

ALGORITHM 2 near a ratio of 2 puts a sideband at the input's own pitch about as loud as the shifted tone (a
500 Hz tone at 2.000 gives 1000 Hz and 500 Hz at about the same level; at 1.5 it is 34 dB down). The Python
model does the same, so it is the model's reading of the micro-program's splices, not the port; whether the
unit does it is not known. The octave-up preset uses ALGORITHM 1.

## Documents, dumps and thanks

- **Eventide**: the Model H949 service manual, with the owner's manual (SynthXL keeps a scan,
  https://www.synthxl.com/offwp/Eventide_Model_H949_Service_Manual.pdf). Eventide's copyright; not copied here.
  Eventide makes its own H949 plug-in; this is not it, and nothing of it was used.
- **DBWBP** (https://dbwbp.com/synthbin/) keeps the dump of the ten PROMs (`Eventide H949 Roms.zip`; the dumper
  is not named there). The hashes in `plugin/h949_machine.cpp` are for that dump; none of its bytes are here.
