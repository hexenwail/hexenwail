# Browser services, GL launcher and software canvas

`bash engine/rust/platform_web/tests/gen_fixtures.sh --check` in the Nix
harness shell rebuilds the original C backends and checks their output.
Omit `--check` to refresh. The version token means the actual metadata string
matched `HW_BASE_VERSION` at compile time. Each `case` starts a new process;
the number is its expected exit status, including ten fatal paths.

The release test runs the real adapters with the no_std library and checks
both child status and the complete trace. The two 45-frame clocks use the
same inputs; the browser must yield without sleeping. The 26 canvas frames
also supply manual modes for direct Rust replay. Rectangle properties cover
very narrow, very wide, odd and high-DPI panels independently of the driver.

`tests/mutants.sh` (relative to the crate) killed 24/24 both live and frozen:
duplicate, saved, restore, events, version, clipboard, hidden, focus, cap, spin, suspend, wrap, centering, limit, scaling, aspect, alpha, rgb, mouse, alignment, opacity, filter, viewport, draw.
