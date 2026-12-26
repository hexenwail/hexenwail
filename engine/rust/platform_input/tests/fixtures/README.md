# SDL input replay

`../gen_fixtures.sh --check` rebuilds the two traces from `../original.c`
(SHA-256 `643ecba4c708358bfd5bda1209fa19bc49ee530f0ade9b641cc8ffd7a96e534e`)
without Rust or the production adapter. Omit `--check` to regenerate.
`desktop.txt` has 476 records (GLQUAKE, GL_DLSYM); `web.txt` has 481
(WEBQUAKE, WEBSOFT, host-side Emscripten touch exports).

Each trace is one ordered session. `scans` records the pass, last scancode
and FNV-1a-64 of the complete poll/debug/key transcript for that block of
64 scancodes. The three passes are game, console, and console with Num Lock.
The rest is literal output, including failure diagnostics, pointer state at
key delivery, hexadecimal floating-point movement and the calibration offsets
after 299 and 300 successful reads following a failed read.

`nix develop .#rust-harness -c bash scripts/check-rust-platform-input.sh`
checks regeneration, the private release replays, independent key, wheel,
pointer and stick grids, and both shipped no_std archive/SDL adapter probes.

`../mutants.sh` changes private source copies only. Both unmutated baselines
passed. The old live comparison (before retirement, via `--` with a release
archive rebuild and both SDL clients) and the release replay each killed
35/35, with no build or link failures:

- Events: physical, keypad, destination, touch-limit, framebuffer, stationary,
  secondary-click, focus-clear, wheel-debt, fling-cap, mode-change, dpi-resize.
- Devices: init-failure, list-failure, open-failure, gyro-enable, unplug,
  explicit-none, led-clamp, rumble-gate, foreign-pad, hat-reservation,
  virtual-remove.
- Movement: filter, noclip, camera, touch-invert, analog-rate, trigger-edge,
  flick-time, flick-recenter, calibration, paused, gyro-axis, relative-rate.
