# Server hull trace fixtures

`tests/gen_fixtures.sh` rebuilds both text files in the x86-64 Linux Nix
rust-harness shell. Add `--check` for an audit or set `VARIANT=h2` or `hw`
to select one target. The generator compiles the corresponding unmodified
`world_trace_h2.c` or `world_trace_hw.c` via `c_ref.c`, once optimized and
once with gcov. Both IEEE runs must agree; only the unreachable `frac > 1`
clamp may remain uncovered. The separate `-ffast-math` build is diagnostic,
not a source of expected values. Replay links only the release Rust archive
and checks its layouts against the server headers.

Seed `0x9e3779b97f4a7c15` and input order come from the retired differential
driver. The final counts are 204,001 trace calls, 210,401 point calls, 1,200
bad-node probes and 800 timed probes (416,402 total per target). This includes
the 416,400 generated cases and the directed single-vs-double pair. The
sub-ulp regrouping pair is also in the directed digest, as extra checks not
charged to the count. `main`, `cancellation`, `odd-points` and `fatal` groups
carry the number of calls and a 64-bit FNV-1a digest. The digest covers return
values, whole initialized `trace_t` results (NaNs canonicalized to 0x7fc00000),
and NUL-terminated console text including flags. Child reports encode trace
bytes as hex or give the fatal function and formatted message. Inputs are
checked for modification and the outcome floors remain mandatory.

Timed records use individual IDs. A `hung` record means the IEEE child used
100 ms of CPU in the NaN backup loop (15 IDs on each target). On exactly
those inputs, replay requires a clipped return with the developer diagnostic
`backup past 0`; all other timed results must match the original digest. A
separate Rust property checks all 1,331 grid points around a half-open box.

## Mutation evidence

Run `VARIANT=h2 tests/mutants.sh` and repeat with `hw`. Before retirement the
same isolated source edits were run with `-- bash tests/run_diff_harness.sh`.
The unmodified baselines passed. Each edit below was killed on both targets
by both live comparison and release replay (7/7 per target in each mode).
Build, link, timeout and runner failures are not accepted as mismatches.

- `point-on-plane`: take the negative child at zero distance.
- `split-epsilon`: drop the near-side bias.
- `liquid-flag`: clear `inwater` on a liquid leaf.
- `impact-sign`: fail to negate the reverse impact distance.
- `backup-distance`: back up twice as far.
- `backup-log`: use the wrong console flags.
- `fatal-name`: misspell the point query in bad-node diagnostics.
