# HexenWorld send fixtures

`send.txt` and `send-vm.txt` freeze the IEEE build of `../original.c` on Linux x86-64
(GCC, native hwsv ABI). Each line is `seed operation exit-status digest`;
the last field is a 64-bit word hash. Seeds 0..9999 use the original SplitMix64
sequence. The operation IDs are 0 send (6000), 1 send-all (2000), 2 model
lookup (1000) and 3 client data (1000). The callback variant inherits the
buffer tails of two cancelled sends after the directed frame. The audit
stops C at the drop and model lookup; the replay checks the actual returning
callbacks, their log cursor, host disposition and deferred side effects.

The digest covers the event log, status and coverage flags, model numbers,
PIV timer, host client, broadcast buffers, client fields outside the unused
frame history and all captured edicts including the extra sentinel where
available. Buffer backing arrays and edict pointers are checked before
replacing addresses with stable IDs. The directed frame checks reliable bytes,
choke, transient cleanup and PIV. Rust independently checks when the PIV
clock advances. Every original path counter must reach at least 20.

Both streams have 10,000 records and 1,726 fatal exits. Callback buffer tails
change 1,298 digests, so the two fixtures are not interchangeable.

Run `bash ../gen_fixtures.sh --check` here to audit (omit `--check` to
regenerate; run with both `VM_CALLBACKS=0` and `VM_CALLBACKS=1`). The C audit uses only `msg_io,sizebuf`
from Rust. It also compares fast-math C with IEEE C and checks gcov without
exemptions. Fast math differed on 2,704/3,336 NaN, 0/3,334 finite and
0/3,330 infinity-only cases in each variant.

Run `bash ../replay.sh` with `VARIANT=hwsv`, `RUST_LIB` pointing at the
release `sv_send_hw` archive and `VM_CALLBACKS=1` when built with
`vm_callbacks`. The script audits first, then runs the offline release test
against the production adapter, then times separate C and Rust processes
(clock CPU, Rust at most twice IEEE C). The optional argument selects a
prefix of the frozen seeds for development. `HARNESS_TIMEOUT` bounds runs,
not compilation.

## Mutation evidence

`bash ../mutants.sh` uses a private source copy and the first 1,500 seeds.
The comment-only control survived and all 14 mutants died both in the live
comparison and in the frozen release replay:

1. Zero instead of -1 for missing models.
2. Emit damage taken twice instead of saved then taken.
3. Leave fixangle set.
4. Fail to clamp NaN target distance.
5. Disable spectator tracking.
6. Send stat 255 as a long.
7. Leave the client datagram staged.
8. Delay the PIV check at equality.
9. Use the wrong reciprocal visibility bit.
10. Substitute defender losses for attacker losses.
11. Leave weapon sounds active.
12. Keep an overflow disconnect choked.
13. Saturate rather than wrap the choke counter.
14. Skip zombies in send-all.
