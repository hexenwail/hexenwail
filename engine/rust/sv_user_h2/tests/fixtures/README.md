# Hexen II client movement fixtures

From the repository root in the rust-harness shell:

    bash engine/rust/sv_user_h2/tests/gen_fixtures.sh --check
    cargo test --release --offline --manifest-path engine/rust/sv_user_h2/Cargo.toml
    bash engine/rust/sv_user_h2/tests/mutants.sh

Omit `--check` to regenerate. The audit compiles tests/original.c unchanged
with the shipping mathlib feature **alone**. This is intentional: the old
oracle shared the production AngleVectors with Rust. The separate C mathlib
converts degrees in double instead of float; substituting it changes the
first second of the carried movement trace. The audit never links the Rust
movement port. Both targets use hexen2/sv_user.c for the real cvars and the
trace adapter; the client also links view.c for the original V_CalcRoll.

Cargo runs a native child linked to the production sv_user_h2 release
archive, not original.c. VARIANT defaults to client; h2ded uses SERVERONLY
and h2ded_target. Each runs default and TEST_AOT friction. The gate passes
RUST_LIB, VARIANT and OUT to tests/replay.sh, which also audits the selected
fixtures. Only the default friction run measures CPU, separately in each
process: three 200,000-command loops, Rust at most twice the C time.

Each row is the group, cumulative case count, number of SV_Move calls and
separate 64-bit FNV-1a digests of all resulting edicts and ordered query logs
(including listen-client drift state). They cover the complete zero-initialized
native records, not process addresses. The command is checked byte-for-byte
for writes. The 38 edge rows cover terrain, legacy friction, water jump,
class/level, dead and stationary players, flight and noclip. Each of 140
second rows folds all 72 commands, preserving position, velocity, punch,
pitch and roll between ticks. Total: 10,118 cases per file. An independent
Rust property checks both noclip modes for all vertical commands from -400
to 400, including the speed cap.

## Mutation controls

Before retirement, tests/mutants.sh -- bash tests/run_diff_harness.sh
ran the same edits in a private engine copy as tests/mutants.sh does now.
Both suites required a clean baseline on each target. A compile/link failure,
timeout or missing edit does not count. Only the private mutant replay skips
the regeneration audit and unrelated timing check.

Both the live harness and the frozen replay killed **11/11 on client and
11/11 on h2ded**: trace (first offset), hull (missed dropoff), steps
(single step), edge (friction multiplier), aot (legacy constant), paladin
(water scale), sinking (idle velocity), noclip (vertical multiplier),
teleport (backward command), punch (decay), waterjump (expiry equality).
