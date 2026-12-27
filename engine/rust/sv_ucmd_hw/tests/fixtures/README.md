# HexenWorld client command records (#1151)

From the repository root in `nix develop .#rust-harness`:

    bash engine/rust/sv_ucmd_hw/tests/gen_fixtures.sh --check
    cargo test --release --offline --manifest-path engine/rust/sv_ucmd_hw/Cargo.toml
    bash engine/rust/sv_ucmd_hw/tests/mutants.sh

Omit `--check` only to regenerate `hwsv.txt`. `tests/original.c` is the C
command half of `hexenworld/server/sv_user.c` frozen at #1150 with the
#1161 fixes. The audit builds it unchanged twice with H2W and SERVERONLY,
renaming every function to preserve `__thisfunc__`. The IEEE build uses
`-O2 -fno-fast-math -ffp-contract=off`. The engine `-O2 -ffast-math` build
may differ only on completed cases reporting NaN. A third IEEE build with
`-O0 --coverage` must give the same records and reach every executable line
(485 here, no exemptions). As in the live comparison the audit uses the
release Rust `msg_io,sizebuf` dependencies. It builds those features alone;
it does not consume `RUST_LIB` or link the Rust commands.
The freeze audit saw one difference among 3,018 completed NaN cases,
none in 3,040 finite and 3,040 infinity-without-NaN cases. Both checked
and unchecked release replays passed all 9,120 cases, including 7 SV_Error
and 60 Sys_Error exits. The checked gate measured Rust at 0.850x IEEE C.

The private Cargo crate runs `cases.c` as a child with the actual release
archive, target adapter and ABI size check, never `original.c`. Standalone
Cargo defaults to `VM_CALLBACKS=1`; use `VM_CALLBACKS=0` for the legacy
exports. The gate entry `tests/replay.sh [seed-count]` takes `VARIANT=hwsv`,
`RUST_LIB`, `VM_CALLBACKS` (default 0 for a supplied archive), and `OUT`.
It audits before replay, measuring the same two 40,000-iteration packet
loops per build with process CPU time. Both IEEE C and Rust times must be
positive, with Rust at most twice IEEE C; fast C is reported separately.
`HARNESS_TIMEOUT`, `HARNESS_SKIP_BENCH`, `HARNESS_SKIP_COVERAGE`,
`HARNESS_FASTMATH=0`, `HARNESS_SHOW_FAST` and `HARNESS_MISMATCH_EXIT`
retain their diagnostic roles. A seed count selects a prefix of the 6,000
records; all outcome and path floors still apply.

## Format and coverage

Line number is the original one-based seed. The three characters give the
exit status of the string command, client message and user initialization:
`0` normal, `3` SV_Error, `4` Sys_Error, `!` signal, `.` not scheduled.
Messages run on odd seeds and initialization on seeds 1 mod 50. This is
6,000 commands (52 fatal), 3,000 messages (15 fatal) and 120 initializations.
Each case runs in a fresh fork. The hex field folds the seed's cases in
order with the driver's 64-bit word/byte mixer over kind, status (including
signal number), callback log, command/packet digest, client and player data,
frame times, downloads by presence and file position, globals, message cursor,
server info and paths. Client pointers are checked against the expected slot
before addresses are omitted. The full server hash must remain unchanged.
The layout, floating conversions and division trap reflect x86-64 Linux.
The driver also checks the #1161 negative prespawn and download rules and
requires every original outcome and path. An independent Rust test checks
the rate clamp and reciprocal, cursor, delta and inventory for 256 packets.

The C download percentage overflow must trap with SIGFPE. Rust must abort
both on this division and a negative remaining size; the latter is unsafe
to invoke in C. Checked execution cancels at ClientConnect, PutClientInServer,
SpectatorConnect, ClientKill, drop (command, unknown opcode and bad read),
movement replay and invalid effect. Each route checks the stopping position,
no further callbacks, and delivery to the real hwsv terminal host routine via
`build-vm-disposition.sh` after Rust returns.

## Mutation controls

The original `ucmd_mutants.sh` edits are numbered in `tests/mutants.sh`.
The registration edit follows the current `.cast()` argument. Before
retirement the kill command from this port was
`tests/mutants.sh -- bash tests/run_diff_harness.sh`; the default is now the
release replay. Both use a private copy, the unchecked archive, 3,000 seeds
and the comment-only control (0). Only an observed mismatch counts, not an
unapplied edit, compilation failure, timeout or unrelated command failure.
The private mutation pass skips regeneration, timing and coverage.
Both the live comparison and frozen replay killed **31 of 31** and passed
the control. The live run covered 1–27, then 28–31 with the corrected
registration anchor. The frozen run covered 1–31 together.

1. Chunk limit one third instead of one half
2. Omit the last classic sound
3. Bound the classic model walk at the array end
4. Accept negative prespawn indices
5. Spectator bit 64 instead of 128
6. Saturating conversion of level stats
7. Wrap the flood window by nine
8. Reject taunt 251
9. Permit suicide at zero health
10. Raise the rate minimum to 501
11. Saturating current rate conversion
12. Check only six bytes of the models directory
13. Allow a leading backslash
14. Limit downloads to 1,000-byte chunks
15. Leave the client connected after begin
16. Replay unspawned moves
17. Treat equal sequences as slipped
18. Set sent frame ping to zero
19. Announce spectator drops
20. Track the wrong player slot
21. Set privileged info keys
22. Retain stale sv_player on a string command
23. Skip the siege progs check
24. Change the spectator search start
25. Include spectators in team chat
26. Default to gamedir h2
27. Accept the final chunk index
28. Skip sv_allowtaunts registration
29. Send effects with no type
30. Reverse the unordered flood lock comparison
31. Disable the lowercased maps check
