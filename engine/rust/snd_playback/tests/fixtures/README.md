# snd_playback replay

1,420 records capture channel state, scheduling, playback actions and ring
contents. The original comparison caught 31 mutations. Independent nesting
checks catch the additional delayed block mutation.

Run `../gen_fixtures.sh --check` in the Nix shell to audit the records,
or omit `--check` to regenerate. `scripts/check-rust-snd-playback.sh` runs
the release gate. `../mutants.sh` uses private source copies:

driver-choice, rate-suffix, mono-override, layout, player-protection, distance, duplicate, move, stop, static-reservation, ambient-fade, underwater, pan, combine, diagnostics, clear, clock, block, double-block, gain, stereo, resample, priority, campaign, remap, map-order, startup, toggle, pause, rewind, read-error, midi-volume.
