# Chip cores the machines share

One copy of each CPU or peripheral core that more than one machine runs, each in a folder of its own
with its licence and a README that says where it comes from. A machine includes it by relative path,
as the rest of the repository does (`#include "../../shared/chips/z80/z80.h"` from `<name>/core/`). A
core only one machine runs stays in that machine's `core/`; when a second machine needs it, it moves
here rather than being copied.

| Folder | What | Licence |
|---|---|---|
| `z80/` | `z80.h`: floooh's cycle-stepped Z80, unchanged | zlib (floooh), `LICENSE-floooh-chips` |
| `i8085/` | `i8085.h`: our cycle-stepped 8085 in floooh's style, from the RMX16 project; `i8085dasm.h`, its disassembler | zlib (floooh) and MIT (m8080), `LICENSE-*` |
| `i8255/` | `i8255.h`: floooh's 8255 PPI, unchanged | zlib (floooh), `LICENSE` |

Which machines use one: `git grep -l shared/chips/<folder>`. Changing one changes all of them, so run
each of those machines' check tools after an update, and say in the core's README what changed.
