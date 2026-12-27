# Client model and texture replay

Run `nix develop .#rust-harness -c bash scripts/check-rust-cl-content.sh`.
`../gen_fixtures.sh` regenerates these files with C alone; `--check` audits
without rewriting. All inputs are synthetic, not game data. The fixtures
capture the little-endian 64-bit native layouts used by the headless gate.

- `core-gl` (694) and `core-software` (566): `dispatch.c` runs
  `original_gl_model.inc` or `original_model.inc`, `original_precache.inc`
  and, on GL, `original_reload.inc`. GLES must produce the GL records too.
  Each line has the case ordinal, result and FNV-1a-64 of the complete model,
  hunk, ordered events, diagnostics and world/texture state. Addresses become
  object IDs or one-based hunk offsets. The ordered cases cover 128 cache and
  missing-file combinations, 128 world changes, interrupted load and retry,
  32 mesh loads, 250 replacement searches, eight double precaches, 128 GL
  restarts and 19 sprite cases. The 20,000-load grouped sprite CPU timings
  go to stderr only. Every truncated sprite prefix from the magic onward
  runs only against the bounded reader.
- `alias-gl` and `alias-software` (six each): `alias.c` runs
  `alias_original_gl.inc` and `alias_original_soft.inc`, including the real
  GL warp measurement. Each line gives the version (6, 8, 50), deferred
  upload flag or software pixel width, cache size and FNV-1a-64 of the old
  binary comparison stream: model metadata and bounds, GL uploads, player
  skin, warp, mesh, ST and triangle tables, borrowed poses and the complete
  cache image. Both sides check malformed fields, intervals and pose budgets.
  Only the bounded reader receives misaligned images, every truncated prefix
  and the extra overflowing dimensions/counts.
- `brush-gl` (five Quake and four Hexen II records): `gen_fixtures.c` uses
  `bsp_submodels.h` to resolve two ambiguous 320-byte lumps. Each line gives
  stride, ordinal and the full native submodel bytes. All three layouts must
  agree. The rest of `brush.c` already used direct assertions, not a parallel
  loader. The replay retains BSP29/BSP2, both hull sets, actual renderer
  callbacks, sidecar precedence and rollback, special surfaces and errors.
- `texture.c` had no live C oracle. Its directed C ABI assertions for miptex,
  WAL, palette remapping, animation and lighting still run against the release
  archive, with the actual BSPX helpers. No Rust answer was frozen as C data.

Cargo also exercises the production Rust modules directly: reload policy,
unaligned mesh bounds and alias intervals, wide sample spans, palette search
and all 65,536 grey/white light pairs. Adapter binaries are built before the
timed mutant run so compiler or linker failures are never kills.

## Mutation probes

`../mutants.sh -- COMMAND` ran the original release archive and live checks
in a private tree before retirement. `../mutants.sh` runs the same edits on
isolated copies using the release replay. Both require a clean baseline.

| Component | Probes | Live kills | Replay kills |
| --- | --- | ---: | ---: |
| Core | cache hit, placeholder warning, sidecar equality, old text effects, stream restart, rest padding, sprite numbering, interval zero | 8/8 | 8/8 |
| Alias | scale factor, software ST shift, Raven ST index, GL pose budget, pose name | 5/5 | 5/5 |
| Brush | plane sign bits, vis case, ambiguous stride, Quake hull, model padding | 5/5 | 5/5 |
| Texture | count equality, palette tie, WAL sky, alternate cycle, light minimum | 5/5 | 5/5 |

All 23 compiled and failed behaviorally on each side. Live kills came from
model trace mismatches, alias byte comparisons and directed assertions.
Replay kills came from frozen records, directed assertions and Rust properties.
