# render_frame replay

Four rendering targets: 84 views and 181 screen traces each. Software and
websoft share records. Adding the rolling-average loading case raised the
original from 37 to 38 kills; the replay catches all 38.

Run `./gen_fixtures.sh --check` in the Nix shell to audit the records,
or omit `--check` to regenerate. `scripts/check-rust-render-frame.sh` runs
the release gate. `./mutants.sh` uses private source copies:

viewport, far-plane, deform, reflection-axis, viewer, mirror-depth, water-alpha, profile, stencil, water-stash, refraction, liquid-order, oit-repeat, mirror-restoration, shadow-budget, water-ssao, hunk-alignment, null-world, translucent-edges, soft-timing, ambient, warp-rect, warp-switch, timeout, loading-grace, loading-cadence, loading-average, loading-share, loading-cap, software-skip, page-turn, intermission, postprocess, hud, readouts, screenshot, warmup, presentation.
