# VM images and builtins (#1746)

Regenerate `image.txt` with `nix develop .#rust-harness -c bash
engine/rust/pr_image/tests/gen_fixtures.sh` from the repository root;
append `--check` to audit. The generator extracts unmodified functions from
`engine/h2shared/pr_edict.c` and `pr_cmds.c` and runs them as both H2 and
HexenWorld servers. No Rust is linked. `scripts/check-rust-pr-image.sh`
separately builds the real `PR_EXEC_LIVE` adapters with the engine archive,
checks them against these records, and runs the independent Cargo replay.

The 58 lines cover both targets from `pr_exec/tests/image_port.c`:

- `v6 block count hash`: 16 groups of 4,096 definition/statement pairs,
  spanning all 16-bit inputs. Hash the expanded pad, type, offset, name,
  statement pad, opcode and three operands. Rust also checks each expanded
  field, input immutability and output guards at input offsets 1 and 3.
- `state snapshot_bytes globals_bytes globals_offset`: actual 64-bit host
  layouts. The C runs verify all live pointers and scalars against a seeded
  snapshot, clearing and restoring it, without serializing addresses. Rust
  exercises the 21 slots with distinct byte patterns and untouched padding.
- `builtins start count hash`: 165 combinations per start value (ends -4..6,
  frames -3..4 by halves). Hash the frame and status for advance, rewind and
  weapon advance; draw count and three results for concat, factor and ranged
  factor; sine and cosine. The host supplies ordered quarter-step draws.
  Hashes are 64-bit FNV-1a over little-endian 32-bit words, floats by bits.

The production ABI run retains the directed v7 header/table and separate
globals-copy checks, slope, sample filtering, Quake lookup and worldspawn
precache cursor checks. These always had direct expectations, not original
C counterparts. Rust also checks Quake bindings and vector input/output aliasing.

## Mutation evidence

`tests/mutants.sh` copies the source into a private tree. Before retirement,
`--` ran the old `scripts/check-rust-pr-image.sh` there, counting only failed
C checks. Release replay compiles each mutant before timing the test binary.
Both killed 18/18; no build failures counted.

- Loader: definition sign, name truncation, statement sign, statement order,
  save short, restore omission, precache ceiling, precache store.
- Builtins: degrees rounding, HW direction, last status, weapon wrap,
  negative clamp, draw order, basis axis, slope sign, sample slash, entry case.
