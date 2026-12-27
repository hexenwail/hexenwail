# Monster movement

`bash engine/rust/sv_move/tests/gen_fixtures.sh --check` audits both files;
omit `--check` to regenerate or set `VARIANT=h2` or `hw` to select one.
The reference is `sv_move_h2.c` or `sv_move_hw.c` through `c_ref.c` (including
the existing #278 diagnostics and #1323 allsolid fix), with the original
harness's dependencies: release `world_move,vm_callbacks` (also
`world_trace_hw` for HW), `world_target.c`, the native `PF_changeyaw` and
libc. **No Rust monster movement is built into the generator.** The coverage
pass uses the same cases and the pinned H2 FL_HUNTFACE exemption. The release
Cargo test instead drives the production archive with `sv_move` enabled and
no C movement original. The fixture targets the harness's x86-64 Linux ABI,
glibc `rand` and libm, not portable C results for out-of-range casts.

The original xorshift64* seed `9e3779b97f4a7c15` drives 3,000 worlds of 60
successive calls. No state is restored between calls. `worlds` gives the
cumulative world and case counts, including the four deck tests. Each digest
covers only its 20 worlds. `board` gives deck height and result; `flight`
gives the obstacle/escape step index and result; `walk` gives nesting and
touch order. These directed records each have their own digest. The extra
flight, walk, cancellation and pursuit checks do not inflate the old count.

Records fold the complete edicts and area nodes, globals and progs slots,
return, touch count, next `rand()` and the diagnostic/touch stream including
its length. Links are byte offsets into tagged arrays, not process addresses.
A landing with a NULL trace entity writes the low word of `NULL - sv.edicts`
to `groundentity`. That exact address-dependent offset becomes -1 in the
copy and the touch log, distinct from entity 0 (world); invalid offsets fail.
NaN payloads/signs and `-nan` text are canonicalized; signed zero, floats
and all other log bytes are exact. The hash xors then multiplies by the
FNV-1a prime per 64-bit word (zero-padded tail), starting at the FNV-1a basis.

The returning VM failure ABI and advanced H2 pursuit have no C equivalent.
Replay checks cancellation without overwriting result/frame, nested traversal
and restart, direction, stride, obstacle avoidance, stairs, hover and tracking
across server times independently of the frozen records.

## Mutation controls

Measured in `nix develop .#rust-harness`, using `tests/mutants.sh` with
`-- bash tests/run_diff_harness.sh` before retirement and no override for
the offline release replay. Each run used isolated source copies and passed
the stock baseline. Both killed 7/7 H2 and 6/6 HW. A build error, timeout
or unrelated nonzero exit is not a kill. Numbers below are first mismatching
live cases (H2 / HW); the last column gives replay evidence.

| Control | Change | Live | Replay |
| --- | --- | --- | --- |
| ledge | allow twice the corner drop | 1112 / 1837 | world block ending 20 / 40 |
| flight | accept a fraction-one allsolid sweep | 17 / 13 | solid wall |
| trace | always publish fraction one | 1 / 1 | masked wall hit |
| yaw | roll back at exactly 45 degrees | 171 / 417 | first world block |
| diagonal | use 225 instead of 215 degrees | 11 / 62 | first world block |
| cancel | discard the final landing relink error | 180004 / 180004 | cancelled step |
| pursuit | stop turning strides at 20 instead of 90 degrees | short stride / n.a. | short stride |

One additional H2 probe (`turn / 120.0` → `turn / 1.0e20`) survived the
live check: even a full projected stride can round just below 12. It failed
the tightened nine-unit turning stride check in replay.
