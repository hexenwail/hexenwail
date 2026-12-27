# Area-link fixtures

`h2.txt` and `hw.txt` freeze `world_link_h2.c` and `world_link_hw.c` as built
for h2ded and hwsv. Inside `nix develop .#rust-harness`, run
`bash engine/rust/world_link/tests/gen_fixtures.sh` to regenerate, or add
`--check` to audit without writing. Set `VARIANT=h2` or `hw` for one variant.
Both optimized and gcov runs must agree. Each original executes 153 lines;
the sole exemption is the store through the never-assigned `sv_link_prev`.
The generator links only the original C area operations and the same Rust
hull, math and intrusive-list dependencies used before retirement. Replay
links the production `RUST_LIB` instead. Both drivers compile the real
`world_target.c`. `tests/replay.sh` runs the audit and private offline release
Cargo test, including the failed touch callback and recovery with `VM_CALLBACKS=1`.

Seed `0x5851f42d4c957f2d` gives 4,000 scenarios and 11,281 QuakeC calls per
variant (15,281 cases). Each child has a two-second CPU timer. A nested relink
can leave the C walk following a stale cursor around another list forever.
`undefined` records those two scenario indices. Replay advances the input
stream past exactly those indices and must finish all other walks. The 10%
ceiling, all outcome floors and the cleared-cursor check apply independently.

`through N` is the FNV-1a-64 digest of the 32 scenarios ending at N. It covers
all edicts, area nodes, self/other/time, ordered callback calls and console
text. Edict links and list heads become disjoint byte offsets, children become
node indices. Each link must point back through its neighbours and leaf counts
must stay in bounds. `calls` gives the total number of callbacks.

`tests/mutants.sh` changes only a temporary production crate. Both H2 baselines
passed. The optimized live differential before retirement and release replay
each killed all five. Compilation failures are errors, not kills.

| Mutant | First live difference |
| --- | --- |
| `split-tie` | scenario 8, entity 2 |
| `item-bounds` | scenario 1, entity 3 |
| `leaf-index` | scenario 1, entity 1 |
| `touch-time` | scenario 1, globals |
| `cancel-cursor` | post-scenario VM cancellation |
