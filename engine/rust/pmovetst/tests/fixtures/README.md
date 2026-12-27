# HexenWorld collision records

`../gen_fixtures.sh` links unmodified `engine/hexenworld/shared/pmovetst.c`
with its original caller `pmove.c` and the same production `mathlib` used
by the live test. No Rust movement or collision enters the generator.
The `AngleVectors` dependency in `engine/rust/mathlib/src/ffi.rs` uses f32
pi; switching to `h2shared/mathlib.c` with double pi changes seeded rotated
trace results. Both ports share `native.sh`, the original sources and
`state.h`, not separate copies of the movement or collision oracle.

Regeneration requires equal integrated client (`GLQUAKE`, `H2W_INTEGRATED`)
and hwsv (`H2W`, `SERVERONLY`) output at `-O2 -fno-fast-math -ffp-contract=off`.
`../gen_fixtures.sh --check` audits both unless `VARIANT` selects one.
`../replay.sh` audits that variant and runs release Cargo tests against
`RUST_LIB` built with `--features pmovetst`, `pmovetst_target.c` and the real
C movement caller. The caller keeps its target's native model layout and
checks the exported Rust layouts. Cargo drives it as a process, separate
from the test runtime. Rust independently checks 112 sweeps against the
expanded box's half-open slab, including grazing and impact epsilon.

`edge` covers 33 directed queries. `mixed` covers 4096 changes to the
512-sample tape (LCG seed `0x6a09e667`); `hot` covers its 512 queries at
16 physents. Both tapes emit a digest every 32 queries. FNV-1a 64 folds
the complete 52-byte trace, backup count, both position tests, both point
contents when a world exists, each applicable model's hull contents and
the running diagnostic count. Flags and text of backup messages are checked
at the callback. The 96-command walk and 96-command swim exercise collision
from real movement at mean 50 Hz. Their digests cover the full native
little-endian 64-bit player block (checked model IDs replace addresses),
ground/liquid globals, movevars and player/beast bounds. Each timed batch
runs 32 passes of all 512 four-call query sets; four batches alternate
order for a total of 65536 sets per implementation and a 2x CPU ceiling.

## Mutation evidence

From `engine/rust` inside `nix develop .#rust-harness`, before retirement:
`bash pmovetst/tests/mutants.sh -- bash "$PWD/pmovetst/tests/run_diff_harness.sh"`.
Then `bash pmovetst/tests/mutants.sh` with the same isolated edits to
`src/pmovetst.rs`. The unmutated baselines passed. The private replay loop
skips regeneration and CPU measurement; production uses both. A failed
build or link is an error, never a kill.

| Gate | client killed | hwsv killed |
| --- | ---: | ---: |
| Live | 10/10 | 10/10 |
| Frozen | 10/10 | 10/10 |

Each killed the following controls in both variants:

- Reverse crouch bounds.
- Choose the standing brush hull when crouched.
- Reverse the vertical clip offset.
- Ignore brush rotation.
- Replace the first hit on an equal fraction.
- Clear the start-solid flag for an all-solid trace.
- Subtract instead of adding the world offset.
- Query the standing hull for point contents.
- Invert the start-solid validity condition.
- Reverse the sign of the oblique plane distance.
