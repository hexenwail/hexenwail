# VM movement

Regenerate with `nix develop .#rust-harness -c bash engine/rust/pr_movement/tests/gen_fixtures.sh`; append `--check` to compare without writing. The source is `engine/h2shared/pr_cmds.c`, compiled without `PR_EXEC_LIVE` or any Rust objects. `tests/build.sh` extracts the same drivers and macros as the live gate. `cases.c` supplies the VM, variable-stride edicts and ordered host callbacks. Each run starts a fresh process using its own server headers.

| Target | Records | VM snapshots | Pursuits | Cancelled callbacks |
| --- | ---: | ---: | ---: | ---: |
| H2 | 129 | 38 | 3 | 0 |
| H2 with `VM_CALLBACKS` | 154 | 40 | 4 | 2 |
| HW | 88 | 21 | 0 | 0 |

`words` and vectors give the length followed by nonzero `index=bits` pairs (including negative zero). PVS rows give runs of `count*byte` in the full cache, not just the model's active bytes. The traces cover both hull saves, nested movestep calls, all 12 timed client checks, command recipients and string lookups, goal selection, invalid and free enemies, and interpreter restoration. The checked lane tests the original pursuit cancellation and also cancels a classic move. Both must leave the failing frame and return word 47 intact.

`cargo test --release --offline` here in the `pr_movement` crate runs only the production adapters and an independent Rust single-bit visibility and guarded cache-copy sweep. For HW the live gate's extraction lacked the `VM_WriteText` declaration and definition. Before measuring, the extraction was repaired to take the declaration from `pr_cmds.c` and compile the actual helper from `src/pr_builtins.rs` against the existing byte/string observers. The replay keeps that path, including `world_trace_hw`.

`tests/mutants.sh` uses a private engine copy. The original gate (`-- bash scripts/check-rust-pr-movement.sh` before retirement) and replay each killed **20/20** after a clean baseline. The same literal substitutions were used; compile/link failures are errors, not kills.

- Trace and step: area box, trace mode, step delta, step trace.
- Selection and visibility: refresh threshold, free slot, zero health, notarget, PVS rounding, solid leaf.
- Commands: last recipient, local text, command text.
- Goals: zero distance, wrong goal, partial ground, swimming chase, unaligned enemy, hidden target, fly destination.
