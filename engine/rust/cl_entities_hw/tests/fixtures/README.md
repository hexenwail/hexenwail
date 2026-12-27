# HexenWorld client entity fixtures

`../gen_fixtures.sh` regenerates `cl_entities_hw.txt`; `--check` compares it
without writing. It runs the unmodified `original.c` readers from `cl_hw.c`
(Copyright © 2026 Hexenwail contributors, GPL-2.0-or-later) with the integrated
client headers and C `msg_io.c`, not the Rust library. Run the replay with
`cargo test --release --offline` from `engine/rust/cl_entities_hw`.

Records are in call order, with state retained across calls. Except for
`flags`, each has the wire in hex (`-` for empty), MSG cursor, bad-read bit,
any extra fields below, then a hexadecimal digest. Starting at
14695981039346656037, XOR each **32-bit word** in ABI order into the digest
and multiply by 1099511628211 modulo 2^64. Include the exact float bits.

- `baseline`: all 768 baselines after each prefix of the six original IDs,
  including both out-of-range cases. `static`: one state, obtained by supplying
  a synthetic zero ID to C and discounting its two bytes.
- `full`, `delta`: incoming sequence, resulting sequence, clock stamp, then
  all 768 entities. Includes every original full and update prefix, stale,
  wrapped and removed entities, byte and short models, alpha before sound,
  baseline inheritance, multiple slots, and clearing a truncated full frame.
- `flags START DIGEST`: 256 successive player calls starting at START. All
  65,536 flag words use the original deterministic payload, invalid-slot and
  truncation schedule. Fold slot, cursor, bad-read bit, discard and **all 32**
  player states after every call. Only the digest resets between blocks.
- `player`: returned slot, then the same digest as for one sweep call. Every
  prefix through 48 bytes of an all-fields player with a full user command,
  followed by an update with no optional fields.

The Rust replay checks both odd buffer offsets, guards, input preservation and
baseline immutability. It also tries every possible delta source byte against
five initial sequences. `abi.c` separately exercises a continuous message via
the client header and release archive, without linking the C oracle.

## Mutation evidence

`../mutants.sh` uses a private copy and requires a successful baseline and
successful compilation before counting a failed test. The same 27 changes ran
against the former `diff.c` via `--` (build the release `cl_entities_hw`
archive and link/run the old harness) and the release replay. The live harness
killed 24; the replay killed all 27.

Both killed: baseline last slot and model width; entity layout, number mask,
long model, effects width, alpha before sound, delta axes, skipped sound,
remove, stale source, sequence wrap, stale stamp and partial packet; player
slot, flag sign extension, msec, usercmd light, velocity reset, model and skin
persistence, high effects, weapon-frame reset and player sound.

Replay only: treating a static as numbered, dropping baseline inheritance,
and reading a byte model as a short.
