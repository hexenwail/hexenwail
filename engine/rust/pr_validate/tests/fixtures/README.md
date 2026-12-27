# VM loader validation (#1746)

Regenerate `validate.txt` with `nix develop .#rust-harness -c bash
engine/rust/pr_validate/tests/gen_fixtures.sh` from the repository root;
append `--check` to audit. `compile.sh` extracts the original validation
block and type widths from `engine/h2shared/pr_edict.c` and relocation from
`pr_cross_globals.h`. The generator links `common/qsnprint.c`, not Rust;
`-fwrapv` defines overflowing jump diagnostics. The gate separately runs the
same inputs through the production `PR_EXEC_LIVE` wrappers and archive.
Cargo replay calls the Rust validators directly with the engine formatter.

Each row records group, version/opcode (or zero), case count, accepted count,
count with tail flag set and 64-bit FNV-1a of ordered answers. Diagnostics
include the terminating NUL (a single NUL for success), then the flag byte.
On bytecode calls without a flag pointer the untouched sentinel is one.
Crossover instead hashes the failing statement (-1 for success), bad offset
and all three statements **after** relocation, including partial writes and
untouched arguments. Integers are little-endian 32-bit except for statement
padding and opcode (16-bit each).

216 groups, 70,946 cases: both versions, unaligned images, every truncation,
overlap and first-error probes, types/save bits, function and builtin bounds,
all operands through the first invalid opcode, four slack sizes, optional
copy requests, last-op fallthrough, errors after a tail request, and Quake
relocation. The former `pr_exec/tests/validate.c` grid is intact; adding 62
to the lump grid catches two-byte versus four-byte alignment. Separate Rust
properties check RETURN spans and the diagnostic after a partial CALL.

## Mutation evidence

`tests/mutants.sh` uses a private tree and compiles before timing the test
binary. Before retirement `--` ran the old `scripts/check-rust-pr-validate.sh`
in that tree (only validation or crossover mismatches counted). The live
harness killed 20/21; release replay killed 21/21. **Alignment** was the
only survivor of the old harness. No build failures counted.

- Extents: short header, v6 width, string EOF, termination, alignment,
  touching lumps.
- Definitions/functions: save flag, def limit, builtin minimum,
  parameter width, local span.
- Code: v6 jump, array header, vector slack, copy request, copy reset,
  fallthrough, switch role.
- Crossover: implicit CALL, relocation span, bad offset.
