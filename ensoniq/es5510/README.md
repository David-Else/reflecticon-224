# ES5510 (ESP) core, shared

One C++17 core for the Ensoniq ES5510, ported from MAME's `src/devices/cpu/es5510/` (Christian Brunschen,
BSD-3-Clause; the header is kept in both files). Plain C++, no framework, no logging. Owner: the DP/4 session
(`ensoniq/dp4/`). Merged 2026-12-01 from the DP/4 port (`ensoniq/dp4/core/`, kept unchanged as the reference)
and the DP/2 port (`ensoniq/dp2/emu/es5510.*`).

```cpp
#include "es5510.h"
ensoniq::ES5510 esp(ensoniq::ES5510::Options::dp4());   // or ::mame(), or set fields
esp.host_w(0x80, 0x22);  esp.host_r(0x12);              // the chip's host bus
esp.set_halt_line(true); esp.run_frame(86);             // one sample period; idle(86) while halted
esp.ser_w(0, l); esp.ser_w(1, r); /* run */ esp.ser_r(6);
```

## Credits

- **Christian Brunschen**: MAME's ES5510 core (2013 on), which this is a port of (BSD-3-Clause,
  `LICENSE-mame-es5510` in the Reflecticon copy).
- **David Löwenfels** (dfl): MAME PR #16705 (2026-11-03) maps host DRAM accesses through DADR via MEMSIZ like
  program accesses. MAME had it when this core was ported, and it is here as `dram_addr_from_dadr()`; the DP/4
  and DP/2 operating systems' table loads depend on it. His MAME issue #16704 (2026-11-03, DP/4 OS 1.15) also
  reported the skip timing that `skip_after_alu_write` models, a month before the DP/2 session found it again
  on its own (2026-12-01).
- **Giulio Zausa** (giulioz): measured the DOL rounding on a real ES5510 (rev 6) with an Arduino test harness
  (MAME PR #15527, comment of 2026-06-15): floor, toward minus infinity. MAME went back to floor on that
  evidence (PR #15537), and `dol_round = Floor` is that measurement.

## What follows MAME exactly

Pipeline order (DIL from the read two instructions back, MAC and ALU results land one instruction later,
the 2-deep DOL FIFO), the ALU (ABS by one's complement, saturating ADD/SUB, ASL with saturation), the MAC
(24 x 24 << mulshift, mulshift from SIGREG bit 22, reset value 2, 48-bit accumulator with overflow
saturation), table addressing, MEMSIZ decoding, SPR read/write semantics, the host latches, DADR access
(writing the DADR high byte performs the access) and the halt/END sequence (HALT sampled at END).

## Deliberate differences, each a switch in `ES5510::Options`

`Options::mame()` turns every one off (MAME behaviour, 1M words). Both machines take `dp4()`, the DP/2 with
its board's 64K words (`dp2/core/SOURCE.md`, "Model choices"). The DP/2 port's earlier preset (`mame()` plus
`skip_after_alu_write`) had no user left here and was removed; its bit-identity check runs on the research
repository's own copy of this core.

| switch | DP/4 default | MAME | why |
|---|---|---|---|
| `dram_words` | 65536 | 1048576 | one 64K x 16 DRAM per ESP on the DP/4(+) (V53C664); the OS sets MEMSIZ $0000FF |
| `delay_addr` | `Masked` | `Mame` | MAME adds DBASE + offset before masking, so DBASE's fraction bits (the DP/4 sets DBASE = $FFFFFF) carry into the address for offsets with non-zero fraction bits. `Masked` masks DBASE, offset and DLENGTH to the MEMSIZ address bits first. With DLENGTH = all memory this is a plain wrap. Not checked against hardware. |
| `dol_round` | `Floor` | `Floor` | Measured on a real ES5510 (rev 6) by Giulio Zausa: floor (MAME PR #15527, comment of 2026-06-15; see Credits). `TowardZero` is MAME's short-lived alternative (PR #15527, reverted by #15537), kept as a switch for comparison. |
| `dil_alu_sign_extend` | false | true | MAME feeds DIL to the ALU as `int16 << 8`, so bits above 23 are set for negative values; that sets the carry flag of ADD/SUB/CMP and can clear Z of OR/XOR. false feeds the 24-bit pattern (a 24-bit ALU). Same MAC result either way. |
| `host_transfer_at_end` | true | false | Spec 5.1.2/5.2.1/5.4.1: while running, a GPR/INSTR select waits for the next END (one transfer per sample) and Host Access OK/ (control bit 2) reads 1 until then; while halted it is immediate. MAME transfers at once. |
| `host_status_real` | true | false | Host read of $12 returns Refresh Disable (bit 0), RAM Clear in progress (bit 1) and busy (bit 2). MAME returns 0. The DP/4 OS polls bits 1 and 2. |
| `host_pc_real` | true | false | Host read of $16 returns the PC: running, the frame-start PC plus `set_frame_slot()`; halted, a free-running count (the spec says the PC drives internal refresh while halted; the range is a guess). MAME returns $27. The DP/4 OS waits for PC <= $40 before every running-mode write and reports error 45-48 if it never sees it. |
| `halt_dram_timed` | true | false | Spec 5.4.1: RAM Clear clears DLENGTH/MEMSIZ locations from DBASE = DLENGTH down, one per instruction slot of `idle()`, with bit 1 set until done; with Refresh Disable clear, refresh decrements DBASE while halted. MAME clears all of DRAM at once and leaves DBASE alone. |
| `skip_after_alu_write` | true | false | When a skippable instruction N tests CCR/CMR. MAME tests at the start of N, before ALU result N-1 is written, so flags or a CMR set by N-1 act only from N+1. true tests after that write. Spec 3.3.3: CCR bits "will be active for the conditional execution of both the ALU and Multiplier phases of the subsequent microinstruction cycle"; 4.2.1 has a block of skippable steps share the condition set just before it. DP/2 and DP/4 programs load CMR with MOV directly before the skippable step (DP/4 VCF-Distortion `MOV r12 > CMR` / `*MOV 0 > r90`) and go silent with MAME's order; the DP/4 Phaser's 4-step skip block only shares one condition with this timing. Reported first by David Löwenfels (MAME issue #16704, 2026-11-03); found again on its own by the DP/2 session (2026-12-01). |
| `spr_readback_low_ones` | true | false | Host read-back of DLENGTH, ABASE, BBASE and SIGREG ($F5/$F6/$F7/$F9) returns the low 4 bits as 1s. Evidence: the DP/4 OS ORs $0F into the expected value before comparing exactly these four after a write (`esp_write_gpr`, $C5CB). |

Not a switch: for PC >= 160 (only reachable by a program without END) the core reads `instr[pc % 160]` and
offset 0, where MAME indexes past its arrays.

## Interface for frame-stepped machines

- `run_frame(max_steps)` runs to the next END or `max_steps`; a program without END keeps its PC between
  calls (free-running). Halted with the HALT line high it does nothing: call `idle(slots)` instead.
- Host accesses between frames behave as if they fell inside the current sample period: transfers complete
  at that frame's END. Set `set_frame_slot()` before reads of $16.
- `set_transfer_hook()` reports every completed GPR/INSTR transfer (used by the DP/4 machine to log what
  its OS loads).
- DP/2-port names kept for drop-in use: `run_once()`, `gpr_raw()`, `write_dram()`, `instr_count`.

## Checks (`ensoniq/dp4/emu/check.sh`)

- `core`: `Options::dp4()` with `skip_after_alu_write=0` renders all 62 DP/4 algorithms (noise in, 20000
  frames) bit-identically to the round-1 DP/4 core; the check also counts the algorithms the skip default
  changes (only ones with skippable steps).
- `dp2` (on the research repository's copy): the DP/2 port's preset renders the DP/2 session's 5 images
  bit-identically to its own port.
- `switches`: `mame()` and `dol_round=zero` change the Large Plate render; VCF-Distortion is silent with
  `skip_after_alu_write=0` and not with the default.
- `render`: the full DP/4 machine (real OS) matches the round-1 core on the image the OS loaded.

Only the DOL rounding has been checked against a real ES5510 (Giulio Zausa's measurement, Credits); nothing
else here has.
