# Hexen II datagram fixtures

`tests/gen_fixtures.sh` regenerates all six files. `tests/gen_fixtures.sh --check`
regenerates in a temporary directory and diffs instead. Both use only the
original C driver, native codec, and scripted LAN callbacks. No Rust archive
or live socket service is needed. Source SHA-256 at freeze:

- Data: `tests/net_dgrm_original.c` (unmodified data slice, included to
  access its private counters), `e8864bbe9a11994dd4fe7fca03e5eee51ad98c4adc5901af2fc13adb2adeaddd`.
- Control: `engine/hexen2/net_dgrm.c` (separate translation unit),
  `a897957de659efa132c7359d29350882ac455e27b9cc9baf0a4e3b5411560822`.

`tests/replay.sh` and `tests/replay_control.sh` check the matching originals,
then run the private Cargo release tests offline. Each native replay process
links the caller's `RUST_LIB`, native socket facts, engine codec and test
environment. Use `VARIANT=client` (GLQUAKE) or `VARIANT=h2ded` (SERVERONLY).
Data uses `net_dgrm_h2`, control uses `net_dgrm_control`; both add
`h2ded_target` on the dedicated server. Debug
means `DEBUG_BUILD` on the native side, still with the release Rust archive.
The normal gate supplies these settings and `OUT`.

## Records and invariants

- Data: client 198 release / 196 debug calls; h2ded 164 / 162. Each line
  records operation, endpoint, input length, return, read head, write count,
  event length, message size and overflow, can-send and send-next, last send
  time, ACK/send/unreliable-send sequences, remaining send length, receive and
  unreliable-receive sequences, receive length, and six statistics (sent,
  resent, received, duplicate, short, dropped). The final FNV-1a-64 covers
  the complete send/receive arrays, socket address and name, message and
  packet scratch including tails, callback and console bytes, then each
  write's destination and packet in order. Fixed socket fields and buffer
  identity are checked directly, not serialized as pointers or padding.
- Actual DATA and ACK bytes travel between two sockets. Independent header,
  payload and address checks cover 1024/4096 fragmentation, EOM, wrapping,
  time exactly one second and the next representable instant, read/write
  failures, duplicate, stale, forged and dropped packets. Fatal records require
  the exact diagnostic and child exit (one release, six debug). Only Rust
  handles unsafe declared lengths, reassembly overflow with/without EOM, and
  oversize release sends. Rust tests also check every nonempty unreliable
  length 1–4096 with an unaligned input and a wrapping sequence.
- Control: 775 client / 205 h2ded lines. Ordered callbacks, writes, cursor,
  socket, stats, ban, command, menu, cache, retry and poll records preserve
  the native trace. Console strings are quoted to retain whitespace; the
  two native IPv4 family bytes in address diagnostics are checked locally
  and replaced by `IPv4:`. The forked socketpair still loses the first ACCEPT
  and retries; both peers run the selected driver, with CONNECT and ACCEPT
  checked against fixed bytes at the wire boundary. The unexpected player
  reply must still terminate the child with its exact error. Rust additionally
  checks the full response packet for every possible connect-version byte.
- CPU only: alternate five original and five Rust processes, compare the best
  `clock()` ticks at the existing 2x ceiling. Each data sample runs 30,000
  reliable plus unreliable exchanges; each control sample runs 100,000
  mixed requests. No elapsed time or original behavioral output is used as a
  replay fixture at runtime.

## Mutation controls

Run `tests/mutants.sh` from the Rust harness shell. It rebuilds each changed
production source in a private crate, first requiring clean baselines for
both variants and ports. Before retirement the identical list ran via
`-- COMMAND` with the previous data or control runner selected by `PORT`,
propagating C compiler errors as exit 2. The replay uses `DGRAM_MUTANT=1`
only in this private loop to omit regeneration and CPU measurements. A bad
anchor, archive build, native link or Cargo compile is not a kill. All 21
compiled and were killed by both the live harness and replay:

| Port | Target | Mutations (live / replay kills) |
| --- | --- | --- |
| Data | client | JS width, timeout equality, pending continuation, stale ACK log, duplicate count, sequence wrap, malformed length (7 / 7) |
| Data | h2ded | EOM boundary, resend sequence, ACK shift, ACK destination, drop count, debug fatal (6 / 6) |
| Control | client | listen state, ban mask, reply version, handshake retries, poll interval (5 / 5) |
| Control | h2ded | stats counter, player ordinal, reconnect boundary (3 / 3) |

The replay also checks header byte order, ACK flags, and padded data against
the original driver. Extra flags or padding must invalidate a control packet,
while data delivers just the declared payload and acknowledges its original
sequence. Five additional replay mutations cover these distinctions.
