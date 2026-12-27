# Class, effect and inventory traces

From this crate in the Nix rust-harness shell, `tests/gen_fixtures.sh --check`
rebuilds the original C builtins extracted from `engine/h2shared/pr_cmds.c`,
with the C msg_io, sizebuf and strlcpy sources. Omit the flag to regenerate.
`cargo test --release --offline` separately exercises the production
PR_EXEC_LIVE adapters and optimized panic-abort Rust modules. Both use native
headers, bounds sanitization and the existing inventory functions from
`engine/rust/sv_main/tests/sv_main_inv_h2.c` for H2.

| Layout | Records | Builtin calls including fatal | Trace bytes |
|---|---:|---:|---:|
| listen (GLQUAKE) | 74 | 690 | 1,343,588 |
| h2ded (SERVERONLY) | 74 | 690 | 1,341,124 |
| hwsv (H2W, SERVERONLY) | 750 | 941 | 1,088,276 |

Rows are `kind index calls bytes fnv1a64`. Each digest covers the original
ordered binary trace for the group: all emitted globals, native state and
arrays, callback and cancellation diagnostics, host selection, overflow flags,
cursors and message contents. Raw native snapshots depend on the harness's
x86-64 Linux ABI. Class indices are client ID × 10 + value index. Update
indices are effect type × 256 + command. All 686 original type/command pairs
remain, excluding only the original out-of-bounds velocity selectors. The
boundary sweep preserves every remaining-space value 0 through 17. Each H2
objective row covers indices −1 through 64. Item rows include all four loading
and precache modes, plus separate full-table and inventory cases.

The final rows use index 42 for a required process exit status, not a normal
return: end on all targets, plus class, team, info, turn, chain, bolt and drill
on HW. Each runs in a fresh process and snapshots partial state inside the
fatal callback. Independent Rust models also exercise both initial bit values
for every objective and mode on each H2 layout, and all 32 HW client slots
across 128 fractional levels with guarded class messages.

## Mutation evidence

In the Nix rust-harness shell, before retiring the live comparison, ran
`tests/mutants.sh -- bash scripts/check-rust-pr-effects.sh` (script paths
relative to this crate and to the repository root respectively). Ran the same
mutations with `tests/mutants.sh` against the release replay. The runner changes
only a private copy of `src/pr_effects.rs`, checks a clean baseline, and requires a
trace mismatch. A build failure, timeout or unrelated test failure is not a kill.

Both the live differential and frozen replay killed **14/14**:

- `siege-threshold`, `class-pack`, `team-opcode`, `connected`
- `negative-slot`, `clear-slot`, `turn-time`, `scarab-owner`
- `active-bolt`, `turned-bolt`, `drill-angle`
- `objective-mode`, `hash`, `item-count`
