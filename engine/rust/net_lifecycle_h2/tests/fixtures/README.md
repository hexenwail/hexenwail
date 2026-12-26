# Hexen II network lifecycle

From `net_lifecycle_h2`, run `bash tests/gen_fixtures.sh` to regenerate both
traces or add `--check` to audit without writing them. `VARIANT=client`
(`GLQUAKE`) or `VARIANT=h2ded` (`SERVERONLY`) selects one. The generator
links no Rust. The shared `net_dispatch_h2/tests/gen_fixtures.c` translation
unit reassembles the unchanged `net_main.c` extracts: lifecycle `original.c`
(before #1115), dispatch including `NET_Close` (before #1041), and the pool
and poll queue (before #1000). The lifecycle observer supplies the driver
table, clock and console; the engine supplies argument parsing and globals.

The 480 client lines and 118 dedicated lines preserve the order of argument
handling, allocations, message setup, registrations, driver initialization,
listening, active socket closes and repeated shutdown. Linked lists use pool
indices, not addresses. Both traces end with a separate dedicated startup
with a missing port operand and all three drivers failing: the last record
must be `error at driver=3: Network not available!` and the process must exit
via `Sys_Error` with status 7. The graphical client also tests nonfatal
startup without any available driver.

Client commands run through their registered handlers. The trace covers
port and player limits, active-server rejection, queued listen changes,
three discovery schedules, nested search suppression, incremental and silent
display, equal-name sorting, row clipping and invalid indices. The observer
also checks row storage and address identity. Blank lines and embedded
newlines in rows are significant.

`tests/replay.sh` audits the selected fixture, compares the production release
archive using the real target accessors, and runs the private release Cargo
tests. Additional Rust checks exercise driver failure subsets with and without
`-listen`, dedicated versus local socket counts, teardown, and port values
-1 through 65536 via the registered command. The CPU guard keeps the best of
five runs per executable and the 2x limit (12,000 client or 100,000 dedicated
iterations); elapsed times are not frozen.

## Mutation evidence

`bash tests/mutants.sh` tests both variants in isolated copies. Before
retirement its `--` override rebuilt the production archive and required a
trace mismatch from the live harness. Both unmodified baselines passed. The
live harness and the release Cargo replay each killed **19/19** controls:

- `port-precedence`, `missing-port`, `socket-pool`, `registration`, `driver-failure`, `dedicated-listen`
- `fatal-message`, `fatal-return`, `socket-drain`, `shutdown`
- `port-limit`, `maxplayers`, `server-active`, `listen-queue`
- `retry`, `poll-deadline`, `local-search`, `equal-names`, `row-width`

A runtime callback assertion counts, including registration order violations
that exit before the Rust test summary. Build failures, missed edits and CPU
variation do not count.
