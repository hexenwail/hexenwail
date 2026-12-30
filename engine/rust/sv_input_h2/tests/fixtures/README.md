# Hexen II server input fixtures

From the repository root in the rust-harness shell:

    bash engine/rust/sv_input_h2/tests/gen_fixtures.sh --check
    cargo test --release --offline --manifest-path engine/rust/sv_input_h2/Cargo.toml
    bash engine/rust/sv_input_h2/tests/mutants.sh

Omit --check to regenerate. The C-only audit compiles tests/original.c
unchanged with h2shared/{msg_io,sizebuf,common}.c. The private Cargo tests
run a native child linked to the production sv_input_h2 archive (including
Rust msg_io and sizebuf), never the C input implementation. Both use the
real COM_CheckParm and sv_user.c target facts. The listen fixture supplies
its roll controls. The gate passes VARIANT, VM_CALLBACKS, RUST_LIB and OUT to
tests/replay.sh. Standalone Cargo defaults to client with VM callbacks;
h2ded selects SERVERONLY and h2ded_target. With callbacks enabled, the replay
also cancels ClientConnect and ClientDisconnect, checks exact stopping points
and delivers each error to the matching host via build-vm-disposition.sh.
These returning callbacks have no equivalent in original.c. The gate times
three 300,000-packet loops in each process, checking the ping totals and
requiring positive CPU times with Rust at most twice C.

Rows give the group, cumulative cases, callback count and 64-bit FNV-1a
digest. It covers input and resulting packet bytes, each ordered callback
including intermediate client state, diagnostics and cursor, and final
client, ping, command, edict and server state. Client/player identities use
slot numbers, not addresses. Unchanged client regions, message metadata
and server-static fields are checked byte-for-byte. All snapshots start
zeroed. The 157 rows cover 1,550 cases per target: initialization, allowed
and denied prefixes, long commands, buttons, every prefix of the five
protocol streams in each dialect setting, all 256 opcodes alone and after
a move (16 pairs per row), multi-command truncations, disconnects, wrong
dialects, exceptional angles and client scheduling. Independent Rust checks
exercise all 256 button bytes in both protocol 19 dialects, including the
zero-impulse rule and neighboring signed movement shorts.

## Mutation controls

Before retirement, tests/mutants.sh -- bash tests/run_diff_harness.sh
ran the same edits in a private engine copy as tests/mutants.sh does now.
Both required a clean baseline for each variant with vm_callbacks. A build
failure, timeout or missing edit is not a kill. Only the private mutant
replay skips the regeneration audit and unrelated timing check.

Both the live harness and the frozen replay killed **11/11 on client and
11/11 on h2ded**: prefix (case sensitivity), suffix (frame width), nonfinite
(infinity accepted), ping (timestamp sign), impulse (zero overwrite),
inventory (wrong field), cursor (opcode zero), pause (inverted scheduling),
protocol (lost userset), connect and disconnect (ignored VM cancellation).
