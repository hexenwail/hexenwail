# net_udp_hw replay

The seven isolated `net_udp_hw.txt` cases preserve message bytes, diagnostics,
addresses, port conversion, oversized receives, a genuine Huffman round trip,
timeouts and socket reinitialization. Only ephemeral port numbers are normalized.
`observer.c` supplies a loopback hostname, console callbacks and startup state.
The Rust sizebuf and Huffman implementations are common to both builds.

Run `../gen_fixtures.sh --check` to audit the records against the original C,
or omit `--check` to regenerate. From the crate root use `cargo test --release
--offline` to replay. `../mutants.sh` uses isolated copies. Both the linked
comparison and the replay rejected all 14 mutations:

identity, base, padding, last-colon, port, formatting, boundary, message, sender, loopback, send, readable, rebind, drained.
