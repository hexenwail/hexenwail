# SDL window playback

Run `../gen_fixtures.sh --check` in the Nix shell to audit or omit `--check`
to regenerate. `desktop.txt` contains all five distinct sorted mode tables,
shared across desktop, Metal and browser drivers. `calls.txt` freezes the
POSIX checksum and byte count of each original callback stream, including
state dumps, startup failures, resize and teardown. The gate checks these
against the native adapters as well as running Rust policy tests directly.

`../mutants.sh` uses isolated copies. Live killed 19; the replay kills all 20.
The added HiDPI test separates the logical and drawable widths under autoscale,
which exposes the `logical` mutant. Probes:

min-height, cap, offscreen, fallback, aspect, force, fs, library, refresh, pixels, adopt, reconcile, canvas, logical, samples, vsync, border, gpu-only, probe, confirm.
