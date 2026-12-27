# Hexen II client frame fixtures

From the repository root, inside `nix develop .#rust-harness`, run
`bash engine/rust/sv_main/clients/tests/gen_fixtures.sh --check ents` (or
`datagram`, `connect`). Omit `--check` only to regenerate. The gate audits the
records before running the release/offline Cargo replay. `target.sh` by itself
runs just the production replay with the gate's `RUST_LIB` and `OUT`.

## What is frozen

The original h2ded code is `sv_main_{ents,datagram,connect}_h2.c` under
`engine/rust/sv_main/tests`, with the existing `c_ref_ents.c` and
`c_ref_connect.c` wrappers. The audit compares optimized and gcov output
before comparing with the fixture. It builds **without** the Rust feature
under test. The shared engine dependencies are the real `world_target.c`,
`sv_main_target.c`, and `sv_main_sound` archive (including message and sizebuf
I/O); datagrams also use the earlier `sv_main_ents` port. The replay links
the production feature instead of the original, retaining just the shared
inventory, model, signon and level-name callees where needed.

Each line is `first-case count fatal-count digest`. The driver folds the
length and every byte of each output field, then the seed, kind, termination
status and observation into the batch, using the FNV multiplier on 64-bit
words and trailing bytes. These are native little-endian, 64-bit Linux GCC
records. Callbacks include their arguments in order. A child must report a
complete digest and exit normally (0 or a scripted fatal 42); a crash or
missing report is not an expected fatal.

| Part | Cases and output | C coverage |
| --- | --- | --- |
| `ents` | 12,000 frames from `0x9e3779b97f4a7c15`, including the final 15 directed scenes, 813 isolated cases and 476 fatals. Datagram through capacity, frame counts and entries without padding (including speculative tails), sequence, ClearCount and effects through two guards, PVS and logs. All branch/outcome floors and NaN bin checks apply. | 360 lines; one unreachable removal clamp, pinned by span hash. |
| `datagram` | 8,000 send, 2,000 clientdata, 2,000 clear and 118 directed cases. Each child starts from fresh refresh counters; four runs write 40 times each. Sizebufs, old values, masks, page chains/backing, client state, effects, ordered calls, sent bytes and console. | 577 lines; two unused increment arms, exhausted page backing and trailing model return exempt. |
| `connect` | 4,000 round-robin calls and 150 directed calls (376 fatals), plus 2,400,003 libc formatter outputs seeded with `0xF0470001`. Full client and state arrays, signon snapshots, edicts, return values, reconnect packets and logs. Client pointers use socket indices and checked backing identities rather than process addresses. Reservation and baseline errors include state at the error. | 177 lines; trailing model return exempt. |

The 12 additional native/jsHexen2 wire records and checked signon-error cases
are independent of the C oracle. The separate listen-server test checks both
runtime branches and the command source. Rust properties cover cleanup of
all byte-sized effects with world and end guards, logical clear over all flag
combinations and lengths 1–32, and protocol names in both protocol-19 modes.

## Mutation comparison

No mutation script existed for these three parts. `../mutants.sh` rebuilds
private copies, requires the baseline to pass, and accepts only a failing
Cargo assertion at a frozen batch, never a build failure or timeout. For the
live comparison the former optimized drivers ran with passing baselines:
all 12,000 entity cases, and argument 42 plus every directed case for
datagram (160 total) and connect (2,400,207 including formatters).

| Mutation | Live first mismatch (zero-based case) | Frozen replay |
| --- | --- | --- |
| Cleanup starts at edict 2, skipping edict 1 | 23, ClearCount/effects | killed |
| Clearing a datagram sets the dropped flag | 35, kind 0 | killed |
| Protocol 18 reports `Raven/H2/1.10` instead of `Raven/H2/1.11` | 2,400,025, kind 1 | killed |

All three regeneration checks and both Cargo tests per part passed. The
replays covered 12,000, 12,118 and 2,404,165 cases respectively, including
the 12 independent wire cases in the last count. The listen test passed.
