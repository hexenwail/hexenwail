# sizebuf fixtures

`sizebuf.txt` freezes the unmodified `engine/h2shared/sizebuf.c` (#475).
From the repository root, run `engine/rust/sizebuf/tests/gen_fixtures.sh` to
regenerate it, or add `--check` to compare it with C. Replay with
`cargo test --release --offline --manifest-path engine/rust/sizebuf/Cargo.toml`.

Each `init size fill` or `alloc request` starts a sequence. `allow name` sets
the optional name and permits overflow. `get n`, `write hex`, `print hex`
(without the implicit NUL) and `clear` operate on the same buffer. Each step
records both flags, capacity, cursor, name, returned offset (-1 for void), the
**whole** backing store including stale bytes, and the allocator request and
label or console flags and formatted message. `-` means absent/empty, `\n` a
newline. `abi` records the C size, alignment and six offsets in declaration
order. `fatal capacity cursor allow name request` records the exact `Sys_Error`
message; replay requires that callback's exit code and stderr in a child.

The replay guards both source and destination, checks pointer identity, and
varies external offsets from 0 to 15. A separate grid checks all cursors and
reservation sizes at capacities 1–32. It excludes a trailing-NUL replacement
that would restart after overflow: C backs up one byte before the buffer in
that case. A Rust-only regression checks that restart preserves the guard
byte, overflow flag, cursor and in-buffer suffix without replaying the invalid
C write. Inputs never overlap, and sizes and cursor sums fit in `int`.

`engine/rust/sizebuf/tests/mutants.sh` mutates only a temporary copy. The live
harness and the release replay both killed the same 22 mutants:

- Wrong name offset, external capacity, caller-storage write, hunk minimum.
- Clear leaves a byte used or leaves overflow set.
- Exact fill overflows, forbidden overflow ignored, oversized request accepted.
- Changed forbidden/oversized messages, unnamed fallback, repeated warning,
  warning request count or warning buffer name.
- Missing overflow flag, returning the base, ignoring the previous cursor.
- Short write; print drops the terminator, always appends or fails to back up.
