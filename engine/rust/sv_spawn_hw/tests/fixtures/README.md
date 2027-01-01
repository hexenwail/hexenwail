# HexenWorld spawn fixtures

`spawn.txt` freeze the IEEE build of `../original.c` on Linux x86-64
(GCC, native hwsv ABI). Each line is `seed operation exit-status digest`;
the last field is a 64-bit word hash. The operation IDs are 0 spawn,
1 model index, 2 flush, 3 level name, 4 save parms, 5 PHS and 6 baseline.
Two lookup-vs-signon failures, the 65-leaf visibility map and five baseline
packet/failure boundaries precede seeds 1..3000 for spawn and 1..1000 for
each direct operation (original xorshift32). Both callback modes use all
eight directed cases. The Rust-only MAX_MODELS abort, facts size and nine
VM cancellation/disposition probes remain outside the C records.

The digest covers the call log with intermediate server hashes, final server,
clients, VM globals, cvars, times, PVS calls and used hunk or old baseline
edicts. Pointers use region and offset or string identity; the shared dummy
precache is checked for eight zero bytes. The untouched client frame arrays
must be entirely zero. The replay checks the directed map rows, baseline
bytes and fatal ordering, all per-kind and fatal floors, and the signon
capacity rule independently in Rust.

9,008 records, 1,840 fatal exits and 2,039 completed spawns. There are 963
spawn, 520 model index, 56 flush, 15 PHS and 286 baseline fatal cases.

Run `bash ../gen_fixtures.sh --check` here to audit (omit `--check` to
regenerate). The C audit uses only `msg_io,sizebuf`
from Rust. It also compares fast-math C with IEEE C and checks gcov except
for the unreachable return after the model error. Fast math differed on 981/3,002 NaN-mode,
0/3,007 finite and 0/2,998 infinity-only cases. The directed 65-leaf map
is checked separately.

Run `bash ../replay.sh` with `VARIANT=hwsv`, `RUST_LIB` pointing at the
release `sv_spawn_hw` archive and `VM_CALLBACKS=1` when built with
`vm_callbacks`. Set `ENGINE_STORAGE=1` for an `engine_storage` archive to
check the initial shared edict ceiling before installing fixture bounds.
The script audits first, then runs the offline release test
against the production adapter, then times separate C and Rust processes
(clock CPU, Rust at most twice IEEE C). The optional argument selects a
prefix of the frozen seeds for development. `HARNESS_TIMEOUT` bounds runs,
not compilation.

## Mutation evidence

`bash ../mutants.sh` uses a private source copy and 600 seeds (200 per
direct operation). The original comment control survived and all 23 original
mutations died both live and in release replay. Live runs covered 1–14 and
15–23 separately; the realtime mutation now matches `physics_frame_hw` in
place of the old inline VM macro. No compile failure was counted as a kill.

1. Model lookup matches on difference.
2. No model name returns 1.
3. Flush threshold one byte later.
4. Allow one extra signon buffer.
5. Multiply scale in float.
6. Saturate the frame conversion.
7. Include the first invisible non-player.
8. Use player colormap 0.
9. Never flush baselines.
10. Expand PHS one bit beyond the last leaf.
11. Retain a PVS padding bit.
12. Include row zero in the visibility count.
13. Save parms to the pre-callback client.
14. Clamp skill to 4.
15. Advance realtime only once.
16. Leave changelevel issued.
17. Exclude the last level title.
18. Disallow datagram overflow.
19. Remove the spartanPrint guard.
20. Reserve one fewer client slot.
21. Do not reset old frags.
22. Register the server's name buffer instead of the model's.
23. Clear the world edict as in Hexen II.
