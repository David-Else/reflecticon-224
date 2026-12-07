# SkyEmu ARM7TDMI core (vendored, unmodified)

- Source: https://github.com/skylersaleh/SkyEmu
- Commit: `14fa65eaa0dca91c4d3f5de188a342ff14645c11` (branch `dev`)
- Files: `src/arm7.h`, `src/sb_types.h`, `LICENSE` (here `LICENSE-skyemu`), copied byte for byte.
- Licence: MIT, Copyright (c) 2021 Skyler "Sky" Saleh (see `LICENSE-skyemu`).

SHA-256 of the copies:

```
ca91de27c5d84e2c6804a2ae33534fc2a9a2bf29f359073d533576f0b1050b86  arm7.h
21a36a16b96301ff5be084baaa19e67cc87588b9202b322c140c8bc7b05662bb  sb_types.h
1f91405749a4baea5d57b812f4c995949c5008d77a6804d956be82c40b5c5e00  LICENSE-skyemu
```

Only the ARMv4T path is used (`arm7_init`, `arm7_exec_instruction`,
`arm7_process_interrupts`, the `arm7_*`/`arm7t_*` tables). The V-Verb system code in
`../../` talks to it only through the `arm7_t` callbacks and register array; nothing here is
edited. `shasum -a 256 -c SHA256SUMS`, run in this folder, verifies the copies.
