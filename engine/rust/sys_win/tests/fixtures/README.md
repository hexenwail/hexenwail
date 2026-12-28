# Windows system fixtures

`engine/rust/sys_win/tests/gen_fixtures.sh` builds just `original_client.c`,
`original_h2ded.c` or `original_hwsv.c` with `original_cmdline.c` and the
shared Win32/host events in `process.h`. Add `--check` to audit the files.
`scripts/check-rust-sys-win.sh` audits and runs the offline release Cargo
replay for the client, h2ded and hwsv. Each links the shipping SDK layout
checks and variadic adapter in `sys_win_target.c`, not an original implementation.

Each line is `scenario exit-status trace`. The complete trace escapes backslash
as `\\`, newline as `\n`, and other non-printable or non-ASCII bytes as
`\xHH`. Frame deltas and clock samples are hexadecimal IEEE-754 bit patterns
(32 and 64 bits respectively). The trace includes exit code, host error state
and any subsequent `atexit` output. Each run starts a fresh process; the OS
exit status must also match. There are 31 client, 25 h2ded and 24 hwsv cases,
including 13, 9 and 9 failures respectively. Each file has one extra record:
`input` includes a high byte, so the replay selects the signed or unsigned
plain-char trace for the host. The generator checks that the two builds agree
on every other case.

These are native event fixtures, not runs on a Windows desktop. The conversion
events cover ASCII, two-byte UTF-8 and ANSI fallback. The independent Rust
argv sweep derives expected sizes, offsets, bytes and terminators from UTF-8
strings across argument limits and destination capacities, including empty
arguments, partial failure, unaligned output and untouched guards.

`engine/rust/sys_win/tests/mutants.sh` mutates private copies of `sys_win.rs`
and `sys_start.rs`. Before retirement the live differential killed **35/35**;
the release replay killed **the same 35/35**. Both ran clean baselines and
built all three targets before testing each mutant. Build failures do not count.

- Previous instance, argument cap, undersized argv, byte spacing, shell release,
  fallback split, relative program name, root trimming, cwd fallback, report
  suffix, console failure and byte-order validation.
- ACP retry, existing directory, transfer action, maximum file size, directory
  count and directory truncation.
- Silent echo, console wrap, world line separator, short read diagnostic,
  fatal wait, GUI dialog and console release on quit.
- World devlog index, clock wrap, date month, help priority, heap scale, heap
  failure, dedicated sleep, world wait, world heartbeat and SDL shutdown.
