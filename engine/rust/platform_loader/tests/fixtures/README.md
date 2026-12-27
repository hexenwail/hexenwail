# Desktop GL and Vulkan loader records

From the repository root, `nix develop -c bash engine/rust/platform_loader/tests/gen_fixtures.sh`
regenerates these files. Add `--check` to compare without writing. Only the C
originals in `tools/platform_loader/original_{gl,vk}.inc` supply answers. The
GL recorder also uses the video backend's context diagnostics, reset and typed
slots. The two GL builds must agree except for the eight SDL_GPU fallback probes.

`platform_vulkan.txt` records nine library opens (name, successful attempt, file
type, result), 82 core loads (current context, version, omitted symbol, outcome),
one warm restart, 91 optional loads (omission and outcome) and eight probes
(context, version, omission, reason or success). `vk.txt` records 28 paired probes
(case, max2D, depth and blend masks in hex, largePoints). The masks start with
bits 0x40 and 0x80 set so overwrites are observable.

Each final field is FNV-1a-64 over that case's ordered callback text. This keeps
all resolver prefixes, identity queries, reports, fatal diagnostics, partial
slots, cache and compiler-thread selections, Vulkan lookups, allocations,
instance flags, device and format queries, and cleanup without storing repeated
traces. Native assertions also check argument shapes and call timing.

`nix develop -c bash scripts/check-rust-platform-loader.sh` audits the originals,
runs the release Cargo replay in both configurations and checks the engine
archives against the same records. Replay uses the real GL adapter and the
renderer’s live SDL/VkFormat pairs. Independent Rust sweeps check the desktop
version threshold and which host paths can be retried under the base directory.
No window, SDL runtime or GPU driver is needed; compilation uses SDL3 headers.

## Mutation evidence

`nix develop -c bash engine/rust/platform_loader/tests/mutants.sh` mutates only
a private source copy. Before retirement the same list ran via `--` against the
live GL, SDL_GPU GL and Vulkan differential probes, linking optimized copies of
`platform_loader.rs` to the native harnesses. Both unmodified baselines passed.
Both feature variants had to compile and link before execution; build failures
were not kills.

| Mutants | Live | Release replay |
| --- | ---: | ---: |
| explicit-path, retry-directory, retry-name, warning | 4/4 | 4/4 |
| version-boundary, gpu-unknown, gpu-context, current, reload, required-error | 6/6 | 6/6 |
| active-texture, shader-order, shader-required, fbo-required, fbo-tail, cache-order, threads | 7/7 | 7/7 |
| portability, extension-free, instance-flags, destroy, unload | 5/5 | 5/5 |
| incomplete-limit, zero-limit, asked, optimal, depth, blend | 6/6 | 6/6 |
| feature-index, incomplete-features, sixteen, missing-features | 4/4 | 4/4 |
| **Total** | **32/32** | **32/32** |
