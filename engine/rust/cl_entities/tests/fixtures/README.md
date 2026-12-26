# Client entities and model registry

Run `../gen_fixtures.sh --check` in the Nix rust-harness shell to audit these
records, or omit `--check` to regenerate. The originals are `../cl_main.c`,
`../gl_model.c` and `../model.c`, with the C hash, string, math, sizebuf and
TextEff helpers. Each integrated client runs `../schedule.h` with `srand(187)`:
GL, GL with USE_GLES, and WEBSOFT with WEBQUAKE. The traces target the Nix
64-bit little-endian Linux ABI and libc random stream.

Each file covers 75 completed frames plus the aborted trail, list overflow,
clear, decay, seven allocations and registry (including three child-process
fatal messages). Rows carry direct values such as clock inputs and outputs,
step poses, visible counts and chosen slots. The final pair on observation
rows is the cumulative observation count and a per-row FNV-1a digest of
ordered callbacks and storage. Live addresses become checked byte offsets
plus one, with zero for NULL. The gate compares every row against production
adapters linked to the engine archive; the private Cargo release tests use
the production Rust directly. The 250-relink, 1,023-actor timing budget is
separate from correctness: at most 1.25 times C in two of three trials.

`../mutants.sh` uses isolated source copies. The original differential was
run via `--` with a clean baseline, rebuilding and relinking for each change.
Only mismatches, not timing, compilation or link failures, counted. It killed
35 of 36. `step-finish` survived: the first render after setting a finish time
was already past it. The Rust movement sweep also renders inside that window.

The release replay and adapter checks killed all 36, with no build failures.
Mutations: static-count, pool-sentinel, repeat-view, tick-cap, extrapolation,
wrap-angle, step-finish, step-reset, teleport, viewer-clamp, baseline, efrag,
decay, near-band, far-band, style, profile-jitter, muzzle-reject, quake,
held-flash, trail-priority, no-light, missile-skip, trail-light, publish-alpha,
self-light, truncate, sprite-cache, soft-placeholder, overflow, map-purge,
hunk-cache, cache-failure, stream-flags, restore-glow, reupload.
