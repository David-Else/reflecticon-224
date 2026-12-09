# uPD7810/7811 core

MAME's uPD7810 core (BSD-3-Clause, Juergen Buchmueller; `LICENSE-mame-upd7810`), as ported out of
MAME by the Lemus project (`machines/tr909/tools/port_upd7810.py`, files copied unchanged from
`~/code/lemus/machines/tr909/core/upd7810` at Lemus commit 0c79969, 2026-11-30).

The port replaces MAME's device framework with `emu.h` (types, `PAIR`, callbacks as
`std::function`, logging off) and a plain read/write `Bus`, and applies corrections marked
"Lemus" in the code; the script's FIXES list gives each one's reason (for example: the serial
transmit interrupt means "transmit buffer empty", NEC 87AD manual ch. 7; the interrupt
acknowledge takes 16 states).
