# HexenWorld redirect fixtures

`sv_redirect_hw.txt` freezes the `sv_send.c` print routines preserved in
`../original.c` (Copyright (C) 1996-1997 Id Software, Inc.; 1997-1998 Raven
Software Corp.; GPL-2.0-or-later). Run
`engine/rust/sv_redirect_hw/tests/gen_fixtures.sh` to regenerate, or append
`--check` to audit without replacing the archive. Both C builds must agree,
and gcov must cover every executable line of the original.

`cargo test --release --offline --manifest-path engine/rust/sv_redirect_hw/Cargo.toml`
needs no C build. The Rust receiver reads each archived C frame through the NUL.
The separate `--adapter` check in `scripts/check-rust-sv-redirect-hw.sh` runs the
real variadic adapter, Rust sender and C receiver against the same text. This
also checks the actual `%n` skips, log flushes, recursive overflow callbacks,
four fatal exits and cancellation by `longjmp` in isolated children.

The 385 lines are in call order. `reset` poisons all storage with `a5`; `buffer`
sets client 0's limit, cursor and overflow permission. `begin`, `end`, `console`,
`client`, `broadcast` and `command` give the calls and their policy inputs.
`logging`, `reenter`, `switch` and `cancel` arm the corresponding callbacks.
`format` includes the formatter limit and bytes, even past an embedded NUL.
`term`, `log` (cumulative), `byte`, `text`, `send` and `fatal` record effects
as they happen, including reservations discarded by a later overflow. `frame`
gives sender bytes, receiver cursor, bad-read flag and receiver bytes. `state`
gives mode, current client, then `(channel, cursor, overflowed, full storage)`
for each non-pristine channel, including stale tails. Channel 32 is the reliable
datagram. Hex `78*4095;` means 4095 copies of byte `78`.

The 78 normal checkpoints and 21 frames are joined by 11 checkpoints and one
retry frame from the failure children. A separate Rust sweep checks every legal
two-print split totalling 7998, 7999 or 8000 bytes with distinct payloads.

`engine/rust/sv_redirect_hw/tests/mutants.sh` edits temporary copies only.
The retired live harness and release replay both killed the same 27:

- Force no redirect, skip begin clear, omit either NUL write, shorten capacity,
  delay flush, drop the post-flush print, or retain client mode on end (8).
- Invert developer, full-log or terminal-only policy, echo suppressed messages,
  or skip logging after echo (5).
- Reject client equality, invert command state, skip broadcast echo or the last
  client, reject broadcast equality, or invert broadcast client state (6).
- Change redirect priority or either opcode, zero the level byte, or omit text (5).
- Corrupt the packet marker, shorten the packet, or clear before sending (3).
