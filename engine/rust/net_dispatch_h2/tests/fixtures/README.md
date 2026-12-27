# Hexen II network dispatch

`bash tests/gen_fixtures.sh` regenerates both traces; add `--check` to audit
without rewriting. `VARIANT=client` (`GLQUAKE`) or `VARIANT=h2ded`
(`SERVERONLY`) selects one. The generator links no Rust. `gen_fixtures.c`
reassembles the unmodified `net_main.c` extracts: `net_dispatch_original.c`
(before #1041), the socket pool and poll queue from `net_main_h2` (before
#1000), and discovery from `net_lifecycle_h2` (before #1115). `observer.c`
uses engine globals, scripted callbacks and a clock advancing by 1/8 second.
Slots replace pointer values. Console output, including blank lines, is exact.

The client trace has 305 lines, including nine connect scenarios: automatic,
empty, cached and discovered names, direct address, rejection and no response.
The dedicated trace has 114 lines; driver zero is remote. Both cover accepts,
null/closed sockets, results -1 through 3, the exact timeout and the next tick,
repeated close, statistics, and broadcasts through the full client table. The
broadcasts include missing and inactive clients, blocked writes, failed sends,
receive pumping, ACKs and deadlines. Driver, socket, buffer and client identity
checks run at the callback boundary.

`tests/replay.sh` checks the audit, the supplied production archive and the
private Cargo release tests for that variant. Dispatch-only builds still need
the external discovery routines; those come from the lifecycle extract, not
a second dispatcher. The tests also sweep every active subset for client
counts 0 through 16, checking actual recipients, remote accounting and cursor
position. The CPU guard compares the minimum of five 160,000-iteration runs
per executable against the original 2x limit; timings are not fixture data.

## Mutation evidence

`bash tests/mutants.sh` tests isolated copies, compiling both variants before
crediting a runtime failure. The unmodified baselines passed first. Before
retirement the `--` override rebuilt each release archive and ran the live
harness, requiring a trace mismatch. The live harness and the release Cargo
replay each killed **15/15** of the same controls:

- `dedicated-loop`, `initialized`, `cached-address`, `silent-search`, `fallback`, `listen`
- `disconnected`, `timeout`, `receive-counter`, `send-counter`, `unreliable-driver`, `payload-limit`
- `active-clients`, `ack`, `deadline`

Build errors, a missed substitution and CPU variation do not count as kills.
