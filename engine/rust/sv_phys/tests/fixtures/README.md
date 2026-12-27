# Base physics and pushers

From `engine/rust/sv_phys`, run `tests/gen_fixtures.sh` to regenerate, or
`tests/gen_fixtures.sh --check` to audit. `PORT=sv_phys` or `sv_phys_push`
and `VARIANT=h2` or `hw` restrict the selection. The generator links the
unmodified `sv_phys_{base,push}_{h2,hw}.c` via `c_ref.c` with server headers,
`SERVERONLY` and (for HW) `H2W`. Only the layers below the selected slice
come from the production release archive: `world_move` for base, `sv_phys`
for push, with `vm_callbacks` and the appropriate `world_trace_hw` setting.
The optimized and gcov runs must agree. The only coverage exemptions are the
two unreachable clip-plane guard lines and the empty slave loops; the script
checks their proofs against the original sources.

`tests/replay.sh` and `tests/replay_push.sh` audit the selected fixture and
run the private release Cargo test against the gate's production `RUST_LIB`
with `VM_CALLBACKS=1`. The native scenario driver is linked to **one**
implementation at a time, using `world_target.c` and `phys_target.c`.
Successful replays also require the original outcome floors, the monster
flight or stationary pusher checks, and the Rust-only fallible VM cases.

## Records

The original xorshift seed `0x2545f4914f6cdd1d` drives 3,000 worlds per file.
Each `group` line gives cumulative worlds, generated cases, actual calls, and
a fresh digest of 25 worlds in order. Each base world has 60 cases. The
180,000 calls include 20,992 H2 and 33,793 HW forked non-finite fly moves;
237 and 400 respectively report the target fatal function and message.
Each push world has 40 scenarios. Of 120,000 generated cases, 86,232 H2 and
92,320 HW invoke a pusher. A scenario without a surviving brush still records
its helper selection, but is not counted as a call. Outcome lines follow the
120 groups. The moved-entity histogram normalizes NaNs on **both** sides of
the displacement check so optimization-dependent signs aren't movement.

`record.h` folds the helper kind and the result of each case. The result
covers the full edicts, area nodes, globals, ordered console and QuakeC log,
call count, return, and either the trace and clip vector or `sv.num_edicts`.
Pointers become tagged offsets within the live arrays; floats and log text
retain the original NaN normalization. These are native little-endian 64-bit
layout records, generated on Linux x86-64. A child reports its normalized
state digest and return or the actual fatal text. The five-second child CPU
limit and `HARNESS_TIMEOUT` (default 600 seconds per driver) remain in force.

## Mutation controls

`tests/mutants.sh` builds one isolated source change at a time, checking a
clean baseline in each configuration. Before retirement, the `--` command
used the old runners' optimized `build opt -O2 -g` and `run` functions with
those same release archives and callbacks enabled. The table gives the
first observed live mismatch case and the replay's first failing group.
All nine compiled and produced explicit mismatches in both runs; timeouts
and build failures do not count.

| Slice | Variant | Mutation | Live case | Replay worlds |
| --- | --- | --- | ---: | --- |
| base | h2 | floor-flag | 11 | 1–25 |
| base | h2 | fatal-message | 47 | 1–25 |
| base | h2 | velocity-limit | 31 | 1–25 |
| base | hw | reverse-gravity | 14 | 1–25 |
| base | hw | late-think | 49 | 1–25 |
| push | h2 | blocked-other | 4 | 1–25 |
| push | h2 | skip-nudge | 63 | 1–25 |
| push | hw | corpse-width | 42 | 1–25 |
| push | hw | reverse-yaw | 53 | 1–25 |
