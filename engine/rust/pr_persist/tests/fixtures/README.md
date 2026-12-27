# Map and save dictionaries (#1746)

`h2.txt` and `hw.txt` were captured on x86-64 Linux from the original
`engine/h2shared/pr_edict.c` (SHA-256 at freeze:
`2ae3123f5451cbea9e3566bb0e096e88d4028e0d73e56bc04676ef68e94b2881`).
The generator includes that source directly to seed its private tables,
with the original `SERVERONLY` and `GLQUAKE` flags and `H2W` for HexenWorld.
It links `engine/h2shared/common.c`, `common/qsnprint.c` and `common/strlcpy.c`,
never a Rust archive.

From the repository root, in `nix develop .#rust-harness`:

- `bash engine/rust/pr_persist/tests/gen_fixtures.sh --check` audits both
  originals. Omit `--check` to regenerate intentionally.
- `cargo test --release --offline --manifest-path engine/rust/pr_persist/Cargo.toml`
  runs both targets through the `PR_EXEC_LIVE` wrappers and the production
  `pr_exec_live` archive, without running the C reference.
- `bash engine/rust/pr_persist/tests/mutants.sh` runs the isolated controls.

Each case starts in a fresh process. The 41 H2 and 28 HW cases include
17 and 10 `Host_Error` exits respectively. The trace stores mode, world,
globals and input, console and allocation order, bytes consumed, actual save
text (including partial keys and reloads), final token, music and dropped
fields, H2 translation state and exit status (0 or 42). Snapshots happen at
the error, not after recovery. `vars`, `globals` and `hunk` give the full
byte length followed by `offset:hex` runs; every omitted byte is zero.
Offsets are decimal and bytes are in memory order.

Independently of the records, Rust checks all 5,461 inputs through length
six over `a`, `n`, backslash and underscore against the unescape rule. It
also checks vector formatting with negative zero at capacities 0 through
36. Both checks include the surrounding guard bytes on each target.

## Mutation evidence

The retired live gate and replay both passed the unmodified control and
killed **17/17**: `image-key`, `save-filter`, `vector-tail`, `negative-zero`,
`function-prefix`, `float-format`, `crc-check`, `world-music`, `translation`,
`sky-warning`, `light-alias`, `global-limit`, `escape`, `angle-limit`,
`vector-short`, `entity-index`, `quake-function`.

Both runs used `pr_strings/tests/vm_mutants.sh` to build each literal change
in a private copy of the engine crate. The `-- COMMAND` measurement used the
former live gate with the archive supplied via `RUST_LIB` instead of rebuilt
in the gate, and compiler failures distinguished by exit 2. Replay tests
were built with `--no-run` first. No build or link failure counted as a kill.
