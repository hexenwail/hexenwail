# Hexen II Unix transport replay

Run `../gen_fixtures.sh --check` to audit the five traces against the original
`net_bsd.c`, `net_loop.c` and `net_udp.c`. Omit `--check` to regenerate.
From `engine/rust/net_h2`, run `cargo test --release --offline` for the client
and repeat with `--features h2ded_target` for the dedicated server. The replay
links the Rust transport modules, the production target adapters and the native
observer, not the transport originals.

The 123 records cover client and server driver tables (including callback
identity), loopback discovery and framing, UDP address/error paths, a real
bidirectional loopback UDP peer, and startup/listen/shutdown. Each scenario
starts in a fresh process. The peer checks both ephemeral source addresses,
truncation and the following datagram. Socket reads retain the one-second peer
timeout, 100 one-millisecond receive attempts and a 60-second scenario alarm.

ABI sizes and offsets are compared directly with the host headers, not frozen.
Error labels stand for the host's exact `strerror` text. DNS retains the fixed
192.0.2.1 answer and negative lookup; on macOS a `.local` hostname instead
requires the exact Bonjour skip diagnostic and 127.0.0.1 before normalization
to `<host>`. Rust also checks every 16-bit port in unaligned guarded storage
against native `sockaddr_in` bytes (including any untouched `sin_len`), and
checks the loopback FIFO through a full receive buffer.

`../mutants.sh` uses private source copies and compiles both targets before
running the tests. On Linux the live differential and dedicated table check
rejected **24/24** before retirement (149 client expectations across four
cases and 40 dedicated checks on the clean baseline). The frozen replay
rejected the same **24/24**. Build failures are not kills.

- Driver tables: order, dedicated-count, land-control, read-slot, datagram-slot.
- Loopback: hostname, users, pending, reliable, framing, busy, ack, close.
- UDP: family, partial, port, bad-read, write, truncate, broadcast, bind,
  available, local, shutdown.
