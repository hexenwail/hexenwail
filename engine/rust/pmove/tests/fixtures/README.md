# HexenWorld movement records

`../gen_fixtures.sh` runs unmodified `engine/hexenworld/shared/pmove.c`
with `pmovetst.c` from the same directory. No Rust movement or collision
is linked into the generator. As in the original live test, both callers
use the production `mathlib` dependency (`engine/rust/mathlib/src/ffi.rs`).
Its `AngleVectors` degrees-to-radians factor uses f32 pi; substituting
`h2shared/mathlib.c` with double pi changes even walk command 98.

Regeneration requires the integrated client (`GLQUAKE`, `H2W_INTEGRATED`)
and hwsv (`H2W`, `SERVERONLY`) to emit identical text with `-O2
-fno-fast-math -ffp-contract=off`. `../gen_fixtures.sh --check` audits both
unless `VARIANT` selects one. `../replay.sh` audits that variant and tests the
release `RUST_LIB` built with `--features pmove,engine_storage` (including
`pmovetst` and `msg_io`), linked with `world_target.c`. Cargo drives
the archive in its own native process to keep its panic handler separate
from the test runtime. The C adapter checks layouts against each target's
headers; it does not compute movement. The independent Rust free-fall grid
checks 204 combinations of duration, height and gravity.

`init` and each `cmd` record use the shared `pmovetst/tests/state.h` FNV-1a
64-bit digest of the native little-endian 64-bit player block (including
command gaps, every physent and stale touch slots), ground and liquid state,
movevars and all five player/beast bounds. Pointers become checked model
IDs. For the five outlying nudge inputs, including NaN, the driver first
requires the target's native integer conversion and then records the input
coordinate in that slot: x86 and AArch64 need not agree on overflow.

The 677 commands include a 144-tick walk at 72 Hz (13/14 ms, exactly two
seconds), stairs with and without an overhang, wall and corner contacts,
jump/land/latch, death, teleport deadline, crouch clearance, nudge, trapping,
adjacent walkable slope normals, three liquid tapes, ledges, timer expiry,
flight and both spectator modes.
`fatal` requires a child exit of 42 only on the exact invalid point-hull
message, not a signal. Four alternating CPU batches time just the original
walk tape, 256 passes each (147456 commands per implementation, 2x ceiling).

## Mutation evidence

From `engine/rust` inside `nix develop .#rust-harness`, before retirement:
`bash pmove/tests/mutants.sh -- bash "$PWD/pmove/tests/run_diff_harness.sh"`.
Then `bash pmove/tests/mutants.sh` with the same isolated edits to
`src/pmove.rs`. The unmutated baselines passed. The private replay loop
skips regeneration and CPU measurement; production uses both. A failed
build or link is an error, never a kill.

| Gate | client killed | hwsv killed |
| --- | ---: | ---: |
| Live | 12/12 | 12/12 |
| Frozen | 12/12 | 12/12 |

Each killed the following controls in both variants:

- Double command duration.
- Increment every recorded touch index.
- Unlock teleport at the deadline instead of after it.
- Use airaccelerate instead of accelerate.
- Reduce jump impulse by one.
- Round the walkable slope cutoff to f32.
- Use standing swim scaling when crouched.
- Halve the ledge-jump timer.
- Remove extra spectator friction.
- Keep a frozen button down.
- Halve the nudge conversion scale.
- Apply side input to the flight up vector.

## Server settings and signon (#1746)

Run `nix develop .#rust-harness -c bash scripts/check-rust-hw-movevars.sh`
from the repository root. `--generate` refreshes `serverdata.txt` from the
old client reader with only the shared MSG and string ports. The first row
is the captured protocol-25 signon. Each other row gives protocol, string
case, number of packet prefixes and a 64-bit FNV-1a fingerprint over every
prefix in increasing length. It covers both cursors, status, player slot,
spectator flag, strings, movement bits and client speed and gravity. The
36,416 prefixes include unsupported versions and truncated fields.

The separate hwsv host emits 4,096 raw movement snapshots. The Rust property
checks all nine words against the seeded inputs (including signed zero),
and checks that the tenth word resets entity gravity to one on each map.
The live comparison passed before retirement.
