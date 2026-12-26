# Hexen II socket pool, clock and polls

`bash tests/gen_fixtures.sh` from `engine/rust/net_main_h2` freezes both
`client` (`GLQUAKE`) and `h2ded` (`SERVERONLY`). `--check` regenerates into a
scratch directory and diffs; `VARIANT` selects one build. The only provider in
these binaries is the unmodified `tests/net_main_original.c` extraction from
`engine/hexen2/net_main.c` before #1000. `observer.c` supplies the engine
storage, named hunk, scripted clock and caller-owned callback nodes. There is
no Rust archive in generation, no original in either replay.

* `socket` records the operation, pool size, clock samples, network time,
  free and active head indices and all five `link:hash` pairs. Null is -1.
  The hash is FNV-1a-64 over **all** bytes following the link on the native
  little-endian 64-bit layout, including padding and both 32 KiB buffers.
  A recycled middle node starts with `0x5a` in every non-link byte. The
  client repeats the four-slot run with the extra local slot; h2ded never
  requests one.
* `status` records slot, connection time and address. The pointer must alias
  the socket's own array, including after the driver replaces the placeholder.
* `poll` records sample count, network time, five `link:deadline` pairs, and
  cumulative callback count and order. Function and argument identity are
  checked at every poll. The equal-deadline callback that reschedules itself
  defers its former successor; another callback inserts a due node.
* `fatal` is the exact formatted double-free error from a separate process
  repeating the socket sequence through the head removal. Exit 77 is required.

Client has 25 socket, 13 status, 9 poll and 2 fatal records. Dedicated has
12, 6, 9 and 1. `tests/replay.sh` checks regeneration, the release archive and
the private offline release Cargo tests against the selected file. Both Rust
runs retain the native ABI probes and `net_dgrm_h2_target.c` maxclients accessor.
Cargo also sweeps 17 live limits against 18 connection counts, and all 243
assignments of five callbacks to three deadlines. The separate timing gate
uses the best of five 200,000-iteration open/open/schedule/poll/free/free
runs per provider, verifies every tick and keeps the 2x C CPU ceiling. Elapsed
times are not fixture data.

## Mutation controls

`bash tests/mutants.sh` uses private source copies and compiles each variant
before timing out only the executable. Build errors and timeouts are not kills.
Before removing the live runner, `tests/mutants.sh -- <command>` rebuilt
`engine-rs` with `cargo build --release --offline --features net_main_h2`
and ran `tests/run_diff_harness.sh` with that archive for client and h2ded.
The clean live runs passed 160 and 100 comparisons respectively. Only an
observed harness assertion counted as a live kill. Both clean Cargo variants
passed; the same 23 controls died in the live harness and in replay (a kill
in either applicable variant counts):

| Controls | Live | Replay |
| --- | ---: | ---: |
| sample, local-slot, allocation, disconnected, maxclients | 5/5 | 5/5 |
| active-link, unlink, error | 3/3 | 3/3 |
| address, address-alias, status-time, driver, driverdata | 5/5 | 5/5 |
| send-next, ack, receive, send-length, receive-length, payload | 6/6 | 6/6 |
| clock, ties, due, callback-link | 4/4 | 4/4 |
