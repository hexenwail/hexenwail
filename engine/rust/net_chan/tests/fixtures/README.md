# net_chan replay

`net_chan.txt` covers both ends of eight isolated sessions. Each `wire` line
contains a destination and every emitted byte; each state contains all header
fields, queued and unacknowledged bytes, the latency ring, drop count, timer
bits and send permissions. Both peers consume the captured packets, so a
sender and receiver with compensating errors still fail the wire check. The
replay also sweeps exact fits and one-byte overflow with 0–32 bytes spare.

Run `../gen_fixtures.sh --check` to audit the records against the original C,
or omit `--check` to regenerate. From the crate root use `cargo test --release
--offline` to replay. `../mutants.sh` uses isolated copies. Both the linked
comparison and the replay rejected all 19 mutations:

register, oob, rate, last, budget, fatal, retry, reliable, sequence, ack-bit, fit, ring, clear, old, drops, net-drop, release, accept, latency.
