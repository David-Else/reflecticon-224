# cpu6303: HD6303 / MC6801-6803 host CPU core (shared)

Owner: the DP/2 session (`ensoniq/dp2/`). The DP/4 session uses it; send fixes or requests to the owner
instead of editing here.

One header, `hd6303.hpp`, plain C++17, no dependencies. BSD-3: the instruction behaviour, cycle tables and
peripheral semantics follow MAME's m6800/m6801 (Aaron Giles). It is a re-implementation, not a copy.

## Use

```cpp
#include "hd6303.hpp"
struct Bus {
    uint8_t read(uint16_t a);  void write(uint16_t a, uint8_t v);   // everything outside $00-$1F and internal RAM
    uint8_t port_in(int port);                                       // pin levels, ports 1-4
    void port_out(int port, uint8_t data, uint8_t ddr);
    void sci_tx(uint8_t byte);                                       // a byte the SCI finished sending
    bool irq1();                                                     // external IRQ line, level
};
Bus bus;
hd6303::Cpu<Bus> cpu(bus, hd6303::Variant::HD6303);   // DP/2; Variant::MC6801 for the DP/4
cpu.reset();                                          // PC from $FFFE
while (...) cpu.step();                               // returns the E cycles used; cpu.cycles accumulates them
cpu.sci_rx_push(0xC0, cpu.cycles + 640);              // a MIDI byte arriving at that E cycle
cpu.nmi(); cpu.input_capture();
```

| variant | instruction set | undefined opcode | cycles |
|---|---|---|---|
| `HD6303` | 6801 + XGDX, SLP, AIM/OIM/EIM/TIM | TRAP ($FFEE), stacks the opcode's address | MAME `cycles_63701` |
| `MC6801` | 6801/6803 | the core stops: `stopped` = true, the reason in `why` | MAME `cycles_6803` |

## What is modelled

On-chip registers ($00-$1F):
- **Ports:** ports 1-4 DDR and data. A read returns the latch where DDR = 1 and the pins elsewhere.
- **Timer:**
  - Free-running counter. Writing $09 presets it to $FFF8; $0A writes latch:low.
  - OCR. OCF sets when the counter passes OCR; with P21 as an output, OLVL drives it.
  - ICR via `input_capture()`.
  - TOF on wrap.
  - Flags clear only after a TCSR read that saw them: TOF by reading the counter high, OCF by writing OCR,
    ICF by reading ICR high.
- **SCI:**
  - RMCR and TRCSR.
  - RDR: RDRF/ORFE clear after a TRCSR read and an RDR read; an overrun keeps the old byte.
  - TDR: TDRE clears after a TRCSR read and a TDR write.
  - Byte level, with one character time `sci_char_cycles` (default 640 = MIDI at E = 2 MHz).
- **RAM control $14:** RAME (bit 6) maps the 128 bytes of internal RAM at $80-$FF.

Interrupts:
- Priority: NMI, IRQ1, ICI, OCI, TOI, SCI.
- Entry: 12 cycles; 4 out of WAI.
- SLP and WAI wake on any pending source.
- CLI and TAP delay the next IRQ check by one instruction, as MAME does.

Not modelled:
- Port 3 handshake (IS3).
- Standby (STBY) RAM retention.
- Mode pins. Expanded mode is assumed.
- Cycle-exact bus timing inside an instruction. The timer advances by whole instructions.

## Checks (`check.sh`)

- `tests/periph_check.cpp`: no ROMs. Covers:
  - OCF interrupt rate, TOF clearing.
  - SCI receive/overrun/transmit.
  - TRAP; stop in MC6801 mode.
  - WAI and IRQ1, the CLI delay.
  - RAME, port reads.
- `tests/trace_check.cpp` with `../../dp2/tools/trace6303.py`: instruction-by-instruction comparison with the
  Python reference core (`ensoniq/dp2/tools/cpu6303.py`).
  - Bare memory model on both sides: ROM, bank window, RAM, and a seeded xorshift stream for every read of
    $00-$1F and $0600-$1FFF.
  - Each record carries PC, A, B, X, SP, CC and the count of I/O reads.
  - Runs: a 2M-instruction boot from reset, then runs from every JSR/JMP target and vector.
  - `check.sh DP2_OS DP2_CODE DP4_OS DP4_CODE`: about 20 s.

Validation so far (2026-12-01): about 14 million instructions identical.
- DP/2 1.02: seeds 1-8, up to 10,272 distinct ROM PCs and 204 distinct opcodes per run.
- DP/4 1.15 in MC6801 mode: up to 4,369 distinct ROM PCs.
- One semantic decision changed the reference: DAA clears V, as MAME does. The data sheet leaves it undefined.
- Bugs found in the C++ side while building it: `rd16` byte order (operand evaluation order) and the
  harness's random-stream bookkeeping.

## Caveats

- The cycle tables are MAME's. I have not compared them line by line with the Hitachi and Motorola data sheets
  (none are local).
- The E clock of either Ensoniq board is not known from a schematic of that board. The DP/4+ has an 8 MHz CPU
  crystal, so E = 2 MHz; the DP/2 machine assumes the same.
