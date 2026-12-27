# VM strings and dictionary (#1746)

`dictionary.txt` is the byte trace from the original dictionary in
`engine/h2shared/pr_edict.c` (SHA-256 at freeze:
`2ae3123f5451cbea9e3566bb0e096e88d4028e0d73e56bc04676ef68e94b2881`).
The audit extracts the private tables and lookup/storage bodies plus
`q_strcasecmp` from `engine/h2shared/common.c`, without `PR_EXEC_LIVE` or a
Rust archive. It runs the listen, h2ded and hwsv header variants and requires
all three traces to agree before storing one copy.

From the repository root, in `nix develop .#rust-harness`:

- `bash engine/rust/pr_strings/tests/gen_fixtures.sh --check` audits the
  original. Omit `--check` to regenerate intentionally.
- `cargo test --release --offline --manifest-path engine/rust/pr_strings/Cargo.toml`
  replays only the production `pr_exec_live` archive via the real C wrappers.
- `bash engine/rust/pr_strings/tests/mutants.sh` runs the isolated controls.

Each target starts from fresh globals for success and each of the six
`Host_Error` cases. Status 77, message bytes and the order of allocation
and lookup events matter. The normal trace includes both hunk allocations,
seven field offsets and eight pairs of exact/folded function indices. The
scenarios also assert every image offset, 300 equal-content external
pointers, zeroed capacity, slot reuse, table switches, index canaries and
mutable names. Independently, Rust checks first-match semantics for 127
queries against 257 definitions sharing a 64-byte prefix.

## Mutation evidence

The former live gate and the frozen replay each passed the unmodified
baseline and killed **13/13**: `image-end`, `last-byte`, `slot-growth`,
`pointer-identity`, `hole-reuse`, `zero-allocation`, `def-bound`,
`offset-priority`, `cache-owner`, `field-stride`, `function-priority`,
`folded-lookup`, `bad-handle`.

`vm_mutants.sh` rebuilds `pr_exec_live` from a private engine crate for each
literal change. The historical `-- COMMAND` run used the pre-retirement
gate with its archive build replaced by this `RUST_LIB` and compiler failures
reported separately (exit 2). The replay prebuilds tests with `--no-run`.
No build or link failure counted as a kill.
