# Server hull selection fixtures

Run `tests/gen_fixtures.sh` in the x86-64 Linux Nix rust-harness shell to
regenerate both files; add `--check` for an audit. `VARIANT=h2` or `hw`
selects just one. The corresponding unmodified `world_hull_h2.c` or
`world_hull_hw.c` is compiled through `c_ref.c`. Optimized IEEE and gcov
output must agree. The only exempt lines are the unreachable null-hull
message and fallback. The engine-flags build is counted, not frozen. Both
generation and the Rust-only replay use the actual `world_target.c` with
that server's headers and check the layout facts.

The old driver's seed `0x2545f4914f6cdd1d` generates 4,000 worlds with 40
attempts each. Skipping fatal-shaped inputs in that phase leaves 155,280
selections. The dedicated fatal phase adds 300 cases for 155,580 per target.
`selection` and `fatal` lines give group sizes and 64-bit FNV-1a digests in
call order. For brush hulls the model and index identify the actual returned
pointer, including index -1 for a fractional negative override. This records
observed x86-64 behavior, not a portable C guarantee, as do out-of-int-range
flags. For the scratch box, pointer identity must stay stable; pointers are
cleared in the snapshot and all six clipnodes and planes are included. Each
normal result includes the offset and NUL-terminated console text with flags;
entity and bounds writes fail separately. Fatal records cover the error
function and formatted message. The Rust property independently checks the
selected hull and offset against 900 interval-overlap queries in world space.

## Mutation evidence

Run `VARIANT=h2 tests/mutants.sh` and repeat with `hw`. Before retirement the
same isolated edits ran with `-- bash tests/run_diff_harness.sh`. Unmodified
baselines passed. The live harness and release replay each killed 8/8 on
Hexen II and 7/7 on HexenWorld; build, link, timeout and runner errors do not
count as kills.

- Both: `box-plane` (expand by the wrong mover bound), `box-child` (reverse
  the empty side), `explicit-hull` (clamp the negative override), `point-width`
  (include width 3), `half-height` (exclude height 28), `fatal-text` (change
  the non-brush diagnostic).
- Hexen II: `pentacle-width` (exclude width 8), `monster-x` (retain a unit
  of horizontal offset).
- HexenWorld: `pentacle-in-hw` (force the omitted pentacle rule).
