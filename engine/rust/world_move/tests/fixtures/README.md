# World movement fixtures

`h2.txt` and `hw.txt` freeze `world_move_h2.c` and `world_move_hw.c` as built
for h2ded and hwsv. Run `bash engine/rust/world_move/tests/gen_fixtures.sh`
inside `nix develop .#rust-harness` to regenerate both, or add `--check` to
audit without writing. `VARIANT=h2` or `hw` selects one. Both optimized and
gcov builds must agree and cover every executable line (137 H2, 131 HW).
The generator enables only `world_link` and its dependencies, plus
`world_trace_hw` on HW. This preserves the porting harness's shared trace
callee, including its finite-time exit for a NaN backup fraction. Only the C
original supplies movement. `tests/replay.sh` runs the audit, then the private
release/offline Cargo test against the production `RUST_LIB` instead. Both
native drivers compile `world_target.c` with the corresponding server headers.

Seed `0xd1b54a32d192ed03` gives 1,500 worlds and 201,204 cases per variant:
90,000 moves across five types, 90,000 point queries, 15,000 position tests,
204 stale triggers and 6,000 non-finite calls. `through N` is the FNV-1a-64
of the ten worlds ending at N: full traces with edict indices instead of
addresses, move types, point contents, position hits, console output, the
control sweeps below, and the timed calls' outcomes. The latter run under
one-second CPU timers in children. They encode trace bytes with canonical
NaNs, hit indices, and diagnostic digests, or the fatal function and text.
Hangs and crashes fail. Caller vectors, edicts, collision bounds and current
remapping have independent checks. `cases` gives the five counts above.

`fatal` records the converted trigger's index and the original's exact error.
Rust intentionally warns and continues. Replay must identify that trigger,
print the expected developer warning, suppress it after 4.9 seconds, print it
again after clock rewind, and hit the later solid each time. Its first trace
must equal the C control sweep with the trigger unlinked.

`tests/mutants.sh` changes only a temporary production crate. The H2 baseline
passed in both runs; the optimized live differential before retirement and
release replay each killed all five. Compilation failures are errors, not kills.

| Mutant | First live difference |
| --- | --- |
| `current-boundary` | point 8, current instead of water |
| `position-solid` | non-finite case 10, missed stuck entity |
| `projectile-box` | move 95, fraction |
| `exit-over-impact` | move 10, fraction and entity |
| `warning-budget` | stale trigger 1, repeated warning |
