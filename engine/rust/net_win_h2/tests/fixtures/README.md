# Hexen II Windows driver tables and UDP

`../gen_fixtures.sh` builds the unchanged `engine/hexen2/net_win.c` and
`net_wins.c`, plus `net_loop.c` on the client. No Rust archive or Rust target
adapter participates in generation. Run with `--check` to diff a fresh capture
instead of replacing `net_win_h2.txt`.

Each `@@ target API scenario status` line starts one complete stdout trace.
The four configurations are client and h2ded, each with legacy Winsock and
Winsock 2. Each has a table record, five normal scenarios (`packets`, `options`,
`lookup`, `startup`, `failures`) and five `Sys_Error` exits with status 71
(`bad-ip`, `bad-local`, `bind-fatal`, `listen-fatal`, `broadcast-fatal`). The
error message, reference count and all calls before termination are significant.
Each scenario runs in a new process, including the sticky startup failure.

`scenarios.c` supplies the deterministic Winsock, clock, message queue and
engine boundary used for both recordings and replay. Handles use the high bit
of a 64-bit socket. Legacy lookup pumps messages at 0 and 2 seconds and cancels
at 2.25 seconds; Winsock 2 must not install a hook. Table names, counts and
initial state are recorded. Every function slot is checked by symbol identity
in its own process rather than recording pointer values.

`scripts/check-rust-net-win-h2.sh` checks both production archives and runs the
release Cargo replay in all four configurations. Only the Rust modules and the
real `net_udp_socket_target.c` and `net_udp_h2_target.c` adapters are linked to
the scenario code for replay. It checks native sizes and offsets, and separately
sweeps every port at four alignments with guard bytes, checking network order,
port truncation, address comparison and untouched padding. This is a host-side
Winsock ABI test, not a test of Windows networking or real DNS.

## Mutation evidence

The live differential before retirement and `../mutants.sh` against these
records each killed **28/28** of the same mutations. Both ran an unmutated
baseline first. The live command after `--` compiled isolated production Rust
sources as optimized client and dedicated static libraries, linked the former
`original.c` and `diff_harness.c` with the two socket target objects for each
API and compared process statuses and traces. Replay uses private source and
Cargo target directories too. All four configurations must build before a
runtime mismatch counts; a compiler or linker error is not a kill.

| Module | Mutations (all killed by both) |
| --- | --- |
| `net_win_h2` (8) | Retry failed startup; repeat nested startup; clean up early; cancel at exactly two seconds; lose pump result; lose saved lookup error; omit `MSG_PEEK`; reject zero-length datagram. |
| `net_udp_socket` (2) | Disable nonblocking mode; truncate destination length. |
| `net_udp_h2` (13) | Ignore `-noudp`; wrong dedicated flags; prefer `-bindip`; accept invalid `-localip`; leak failed initialization reference; allow bind or listen failure after startup (two mutations); report connection refused on read or would-block on write (two); allow multiple broadcast sockets; retain closed broadcast socket; accept octet 256; shorten reverse lookup copy. |
| `net_ipv4` (1) | Treat distinct ports as equal. |
| `net_bsd_h2` (4) | Wrong LAN name; wrong write, datagram or loopback callback (three). |
