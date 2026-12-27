# platform_audio replay

`audio.txt` freezes 349 SDL sessions (342 successful, 21 with PCM callbacks)
and 62 ALSA sessions (17 successful, 28 individual missing-symbol failures).
`../gen_fixtures.sh --check` builds only `sdl.c`, `alsa.c` and the original
`snd_pan_math.h` from `snd_playback/tests/dma_ref.inc` with the fake devices.
It checks desktop and web SDL agree. Omit `--check` to regenerate.

Each row begins with backend, requested channels, bits and Hz. Then:

- `sdl`: device channels, rate limit, set/requery/init/query/allocation failure
  flags, paint, success, format override, driver, obtained channels, samples, Hz.
- `alsa`: argc, load failure, missing symbol index, odd buffer, rejected format,
  channel and rate counts, lookups, success, samples, failing stage (`-` for none).

The last field is FNV-1a/64 over ordered backend calls, diagnostics and flags,
DMA snapshots and cursor reports, including emitted PCM bytes. The devices
also check ownership and every byte directly. On PCM open failure the original
leaks its library handle; Rust must release it. Failed initial mmap is undefined
in C and checked only against Rust. `scripts/check-rust-platform-audio.sh`
runs both release replays and shipped archives, plus the 100,000-callback
48 kHz stereo timing check. Rust also checks guarded multi-lap PCM rings
and ALSA buffer rounding independently of the fixtures.

`../mutants.sh` uses isolated copies. The retired live gate (via `-- bash
/path/to/check-rust-platform-audio.sh`) and the release replay both killed all
26 compiled mutations, with passing unmodified baselines:

- SDL: whole-frames, failed-switch, requery, rate-boundary, driver-name,
  exact-end, silence, wrap, signed-format, rate-retry, allocation-error,
  shutdown-flags.
- ALSA: surround, required-symbol, buffer-rounding, period, rate-retry,
  format-retry, alternate, first-commit, offset, paint-clock, prepared,
  running, open-leak, mmap-error.
