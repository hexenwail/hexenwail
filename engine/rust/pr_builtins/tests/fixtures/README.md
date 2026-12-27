# Server builtin matrix

Regenerate with `nix develop .#rust-harness -c bash engine/rust/pr_builtins/tests/gen_fixtures.sh`; append `--check` to audit without writing. The oracle is `engine/h2shared/pr_cmds.c` without `PR_EXEC_LIVE`. It uses the same Rust mathlib, strlcpy, strlcat, msg_io and sizebuf helpers as the original comparison, but the generator's archive contains no VM port. Cargo replay builds only the production side (`PR_EXEC_LIVE` and the release engine archive).

Each row is `host scenario exit-code sha256`. The digest covers the entire native stdout stream, including fatal diagnostics, all QC words, extended edicts, host call order, linked state and message buffers including unused tails. It replaces roughly 7 MB per successful host trace. These are native Nix Linux x86-64 traces: target headers, libc `rand` and floating-point formatting matter. A fresh process per scenario starts at `srand(997)`.

- Listen GL, h2ded and hwsv each run success (0), bounds, full, empty, late (VM error 77), bad-string and channel (host error 78).
- HW adds prints (0), name-index, string-index, bad-dest and late-print (77), including all five overflow cuts.
- Success retains both 1,000-vector sweeps, yaw and random draws, searches, negative radii, all aim modes and traces, sound and precache choices, print formatting, styles and the listen renderer's 256 effect masks.

`cargo test --release --offline` in `pr_builtins` checks all 26 named outcomes. A separate Rust model checks the actual `PF_findradius` chain and excluded fields across all 256 entity masks and 83 signed radii on every host (63,744 queries).

`tests/mutants.sh` mutates only a private copy. All **24/24** controls were killed both by the live comparison (`-- bash scripts/check-rust-pr-builtins.sh` before retirement) and by replay. The live counts were reconciled by name from the individual mismatch reports after the running shell's summary was interrupted by a script edit. Only differing bytes or wrong scenario exits counted there, and only failed runtime tests count in replay. Both baselines passed; no compile or link failure counted.

- Math: random mask, round bias, normalize scale, yaw return.
- Entities: bounds size, radius sign, free entity, invalid string, drop depth, floor miss, shot height, team filter, aim center.
- Sound and loading: sound attenuation, invalid channel, late precache, precache policy.
- Output: protocol visibility, print suppression, indexed opcode, print filter, format substitution, style clamp, self only.
