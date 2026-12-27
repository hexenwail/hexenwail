# HexenWorld player replay

From `engine/rust` in `nix develop .#rust-harness`:

```sh
sv_user_hw/tests/gen_fixtures.sh --check
cargo build --release --offline --features sv_user_hw,vm_callbacks,engine_storage
VARIANT=hwsv VM_CALLBACKS=1 RUST_LIB="$PWD/target/release/libengine_rs.a" sv_user_hw/tests/replay.sh
sv_user_hw/tests/mutants.sh
```

Omit `--check` to regenerate. The audit compiles `tests/sv_user_replay.c`
(the extracted server command path also used by the keepalive and pmove
carry tools), `hexenworld/shared/pmove.c` and `pmovetst.c` unchanged. Its
archive enables **only** mathlib and link_ops, shared dependencies of the
old two-sided test. Both processes use `hexenworld/server/sv_user.c` for
player storage. The audit host supplies the area tree; replay uses Rust storage. Both use `H2W`,
archive's tree. Both use `H2W`, `SERVERONLY`, `-O2 -fno-fast-math -ffp-contract=off`.

`replay.sh` checks the audit first, then drives the supplied release archive
through the real sv_user_hw, world and phys adapters. The
private Cargo test keeps the engine's panic handler in a child process. It
checks 160 packets in 82 scripts: the nine duration boundaries crossed with
eight drop counts, area filtering and capacity, repeated contacts, button
transitions, QuakeC changes, spectator callbacks, two-client timers, fixed
facing, death and the 64-tick walk. An independent Rust check expands all
256 durations and checks the ordered callback sequence, substep lengths
and one-shot impulse. Four alternating process-CPU batches of 256 walks
measure 65,536 packets per side; Rust must take at most twice C's time.

Each row stores the script name, packet and event counts, a 64-bit FNV-1a
digest and, for recovery, duration and loss. Ordered callbacks include the
VM globals, clocks, player variables, drop count, client jump timer and
buttons, saved and active commands. Final state includes movevars, ground
and water globals, player movement and all physents and touch slots. Model
pointers are checked identities, command padding is excluded. Numeric
fields use native little-endian bytes.

Eight `fault` rows hold the target, event count and digest through the
first matching callback of a successful C run. With `VM_CALLBACKS=1` the
Rust replay cancels at each of those points, requires the same prefix,
no further callbacks and an unchanged last command, and checks the real
hwsv host disposition. For the legacy archive omit `,vm_callbacks` and
set `VM_CALLBACKS=0`; only the cancellation probes are inapplicable.

## Mutation evidence

The unmodified controls passed. `sv_user_hw/tests/mutants.sh -- bash
tests/run_diff_harness.sh` before retirement and `sv_user_hw/tests/mutants.sh`
afterward each killed **10/10** in isolated release builds with VM callbacks.
Build errors, timeouts and unmatched edits do not count. The same list ran
on both sides:

- `recovery`: recover 20 losses instead of stopping at 19.
- `split`: do not halve a 51 ms part.
- `impulse`: add an impulse on subsequent parts.
- `area`: include the high child on the split plane.
- `overlap`: omit a box touching the maximum face.
- `waterjump`: discard the client's carried timer.
- `touch`: forget which other entities have already run touch.
- `roll`: negate the model bank.
- `buttons`: save a pressed fire button.
- `cancellation`: corrupt the saved duration on missile cancellation.
