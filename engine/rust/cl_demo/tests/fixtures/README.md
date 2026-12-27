# cl_demo replay

Seven protocol variants exercise the GL and web layouts on real and
inflated handles. Movie records include the bytes from `tools/test_protocol19.py`;
the replay also checks every truncated prefix. Negative lengths are checked
only on the Rust side: the legacy reader would request `SIZE_MAX` bytes.

Run `scripts/check-rust-cl-demo.sh` from the repository in the Nix shell.
Use `../gen_fixtures.sh --check` to audit or omit `--check` to regenerate.
Both the old comparison and the replay caught every `../mutants.sh` probe:

clock equality, timedemo duplicate, slow motion, left arrow, keepalive, record unreliable, view history, zero length, negative length, maximum length, header byte order, angle encoding, EOF counter, track sign, path capacity, intro selection, record traversal, interval equality, thinning interval, key offset, exact seek, backstop, seek mute, seek particles, decoded byte count.
