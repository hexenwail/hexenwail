# VM network traces

Run `tests/gen_fixtures.sh --check` from this crate in the Nix rust-harness
shell to rederive both files (omit the flag to regenerate). It extracts the
network builtins directly from `engine/h2shared/pr_cmds.c` without
`PR_EXEC_LIVE`. The original comparison already used the shared Rust message,
sizebuf and info dependencies. The generator does not build the network port.
`cargo test --release --offline` separately builds just the production lane,
including the VM macros, C adapters and optimized panic-abort Rust writers.

Both layouts use SERVERONLY and GLQUAKE. H2 has 246 lines including both
standard and JS protocol 19 writes; HW adds H2W and VM_CALLBACKS and has 205
lines. The directed traces preserve map commands and issue flags, spawn words,
frag log and info results, diagnostics, callback order and cursors, buffer
sizes and wire bytes, static model failure and success, rain and explosions.
Native numeric state uses the little-endian Linux layout of the harness.

Each file ends with 144 `water flags kind level sounds digest` records. Each
covers the eight ordered timer, movement, health and damage cases for that
combination: 1,152 calls and 686 sound callbacks per layout. As before, the
optional QUAKE2 fields use distinct real edict slots. The FNV-1a-64 input is
all nine raw floats at every return and sound callback, with channel, NUL-ended
sample, volume and attenuation immediately before each callback snapshot.
There is no random sampling. A separate Rust wire model checks 1,025 fractional
values per protocol, including cursors, unchanged QC arguments and unaligned
guarded buffers.

## Mutation evidence

In the Nix rust-harness shell, before retiring the live comparison, ran
`tests/mutants.sh -- bash scripts/check-rust-pr-network.sh` (script paths
relative to this crate and to the repository root respectively). Ran the same
mutations with `tests/mutants.sh` against the release replay. The runner changes
only private copies of `src/pr_network.rs`, `src/sv_baseline.rs` and
`src/msg_io.rs`, checks a clean baseline, and requires a trace mismatch.
A build failure, timeout or unrelated test failure is not a kill.

Both the live differential and frozen replay killed **14/14**:

- `signon-reserve`, `wide-angle`, `static-reserve`, `static-scale`
- `spawn-tail`, `repeat-map`, `localinfo`, `plaque-opcode`
- `rain-height`, `explosion-radius`
- `gasp-threshold`, `drown-cap`, `lava-delay`, `drag`

The release replay also checks `static-light` (percentage instead of absolute
light), `static-pose` (reversed angle axes) and `native-angle` (negated
byte angle). `wide-angle` and `native-angle` target the shared message writer.
