# Zone allocator fixtures

`engine/rust/zone/tests/gen_fixtures.sh` runs the original `engine/h2shared/zone.c`
with `GLQUAKE` and `SERVERONLY` separately. Add `--check` to audit both files.
`cargo test --release --offline --manifest-path engine/rust/zone/Cargo.toml`
runs the Rust allocator against both, linking the real target shim in each test.

These are little-endian LP64 snapshots. `target` records the main and secondary
zone sizes, cache and dedicated flags, and the public host and cache layouts.
Each `case` starts with a fresh 4 MiB arena filled with `a5`. After `|` are the
return offset or mark (-1 for null or void), low and high usage, six cache user
offsets on the client, then three 64-bit word-wise FNV digests (whole arena,
first and last 4 KiB), followed by the first and last 256 bytes in hex words
(`xN` repeats a word). Arena pointers are encoded as `b0000000` plus offset,
main/secondary zone names and the cache sentinel as `c0000001` through
`c0000003`, and cache handles as `d0000000` plus byte offset. All other words
are preserved. `:` introduces command registration, console flags and text,
or a fatal diagnostic (`\n` denotes a newline). Fatal operations run in their
own process after their setup prefix; the callback must exit 42 with that state.

The independent sweeps cover dirty payload reuse, coalescing in permuted free
order, both hunk ends at sizes 0–511, clearing released memory, LRU eviction
in a constrained cache and payload survival when the low hunk forces a move.

`engine/rust/zone/tests/mutants.sh` edits private copies only. The old live
gate killed 27 of 32; replay killed all 32. Both caught:

- Main default, override units, dedicated flag, secondary size, server flush
  registration and command name.
- Zone rounding, no split, no previous merge, stale rover, null and double free
  text, bad zone ID and exhausted allocation messages, and string size.
- Low/high growth and mark restoration, heap hint, high failure flag, and
  forgotten temporary allocation.
- Missing LRU touch, stale freed handle, report units, duplicate allocation
  diagnostic and accepting zero cache size.

Only replay caught nonzero zone payloads, truncated hunk names, stale released
low-hunk bytes, cache size rounding and missing relocation.
