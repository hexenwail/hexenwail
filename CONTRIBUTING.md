# Contributing to Hexenwail

Bug reports, mod compatibility findings, code, and documentation are all welcome.
This is a hobby project — there is no CLA, no formal review board, and no obligation
to justify why you want something. A clear report and a reproducible test case are
worth as much as a patch.

## Reporting a bug

Use the [issue forms](https://github.com/hexenwail/hexenwail/issues/new/choose).
They ask for engine version, install method, OS, GPU/driver and your `qconsole.log`
because, in practice, a report missing those cannot be acted on — most rendering
bugs are driver- or GPU-specific, and the log already contains the exact driver
build. The log is written automatically on every run; you do not need to enable it.

Run `bugreport` in the game console to collect the build, renderer and settings.
Desktop builds replace `bugreport.txt` beside `qconsole.log`; in the browser,
copy the console output. Nothing is uploaded. Review the report before posting.
Include the map, steps to reproduce and what you expected to see. For a
preview build, link the Actions run and copy the
tested revision from its summary. If you are unsure whether something is a bug,
ask in [Q&A](https://github.com/hexenwail/hexenwail/discussions/categories/q-a)
or the [Hexen II Discord](https://discord.gg/nC848XavDQ).

## First contribution

Pick a [good first issue](https://github.com/hexenwail/hexenwail/issues?q=is%3Aissue+is%3Aopen+label%3A%22good+first+issue%22).
Comment with what you can test before starting. A reproducible observation on
hardware we don't have is useful even without a patch.

The [development dashboard](https://hexenwail.github.io/development/) links to
nightlies (04:37 UTC, retained 14 days) and PR previews (3 days). Nightly ZIPs
are also available without a GitHub account through nightly.link. For direct
GitHub downloads, sign in and choose the Windows or Linux ZIP. PRs test the
merge commit, not just the branch tip. **Only run code you trust.** Check the
SHA-256 against that summary, unzip into a new directory, and use a separate
`-userdir` so testing doesn't overwrite saves or settings. Game data is separate.

| Area | Start here | Small first check |
|---|---|---|
| Touch and browser controls | `web/lib/phone-controls.js` and `web/index.html` | `nix shell nixpkgs#nodejs -c node --test web/test/phone-controls.test.js`, then try a real touchscreen. |
| Menus and HUD | `engine/hexen2/menu.c` | `python3 tools/test_menu_footer.py`; capture before and after at the same resolution. |
| Renderer | `engine/h2shared/gl_shader.c` and `engine/hexen2/` | `python3 tools/test_gl_call_sites.py`; inspect the CI renderer comparison and test on your GPU. |
| HexenWorld | `engine/hexen2/cl_hw.c` | `python3 tools/test_hw_predict_replay.py`; record map, game mode and whether the server is local. |
| Gamecode and saves | `gamecode/` and `engine/rust/sv_main/` | Compare bundled and `-vanillaprogs` behavior; run the inventory smoke below for save changes. |
| Website and guides | [Site contribution guide](https://github.com/hexenwail/hexenwail.github.io/blob/main/CONTRIBUTING.md) | Submit a correction to the site repository, not the engine. |

Run the Python checks inside `nix develop`. For engine changes target `master`,
link the issue, and include your steps and results in the PR.

## The guiding principle

**Where Ironwail has already solved a problem for Quake, Hexenwail prefers its
approach for Hexen II.** [Ironwail](https://github.com/andrei-drexler/ironwail) has
had far more eyes on it than this fork ever will, so matching its cvar names,
defaults and general shape means users carry knowledge over and we inherit its
bug fixes instead of reinventing them. A patch that diverges from Ironwail is
fine, but say why in the PR.

The second principle is **mod compatibility**. The existing Hexen II mod catalogue
was built against uHexen2 and Shanjaq's fork. A change that improves the base game
but breaks a shipped mod is a regression.

## Building

Full instructions are in [docs/COMPILE](docs/COMPILE).
[`docs/INDEX.md`](docs/INDEX.md) says what every other document in `docs/` is
for, and which ones are contracts that code depends on.

```bash
nix build              # NixOS
nix build .#linux-fhs  # portable Linux binary
nix build .#win64      # Windows 64-bit, cross-compiled
```

Without Nix:

```bash
cd engine && mkdir build && cd build
cmake .. && make -j$(nproc)
```

Requires Rust 1.82+ with Cargo (also for the map tools), OpenGL 4.3 (2012+),
SDL3, libogg, libopus, opusfile, libxmp.
ALSA and FluidSynth are optional; without FluidSynth (or without a soundfont)
there is no MIDI music on Linux.

Hexenwail ships no game assets. For retail play, use the complete `data1`
directory, including the loose gamecode and startup files, not just the paks.

## What CI will check

Every pull request runs [CI](.github/workflows/ci.yml), including stacked
PRs targeting another feature branch. Only PRs targeting `master` that
change exclusively [reviewed prose files](scripts/ci-plan.py) keep lint,
compatibility, Windows SDL and planning checks but skip native, cross,
GPU, Flatpak and PWA jobs. Mixed changes, unknown paths and missing diff
information keep the full checks. This exception never applies to master
or release builds. Full CI covers:

- Linux GL and GLES, both dedicated servers, Windows, the map tools,
  gamecode, Linux bundles, Flatpak and the WebAssembly client. The web job
  also boots the assembled PWA. On master pushes, Pages runs that job.
- Startup and map loads with synthetic game data, GL/GLES image comparison
  and Vulkan validation on lavapipe. Retail data is not needed or distributed.
- Protocol and asset parsing, compiler and gamecode compatibility, host
  and WebAssembly Rust/C layouts, and inventory save/load boundaries and
  round trips. Run the savegame smoke locally with
  `nix develop -c bash engine/rust/sv_main/tests/run_inv_harness.sh --smoke`.
- [Lint](.github/workflows/lint.yml) checks static rules, including ShellCheck,
  AppStream, renderer boundaries and shader interfaces. [Compatibility](.github/workflows/compatibility.yml)
  runs the fast safety and compatibility tests, including the engine version.
  Release tags run both before packaging.

The [renderer comparison](tools/README.md#comparing-renderer-commits) runs
two synthetic views on the PR merge and its first parent. Inspect the
`renderer-comparison` artifact for before, after and difference images.
Image regressions fail CI. Frame time and memory changes are warnings; use
`--hardware` locally for a driver VRAM reading on supported Linux systems.

[Windows paths](.github/workflows/windows-paths.yml) runs on PRs touching
Windows path handling and on demand. It launches `hexenwail.exe -dedicated`
and `h2ded.exe` on Windows, loading a synthetic map from a Unicode install
directory and from a quoted `-basedir`. It does not test graphics drivers.

[Extended CI](.github/workflows/extended.yml) runs nightly and on demand.
Use **Actions → Extended CI → Run workflow** and select your branch for
feature regressions, mutation tests and the full Rust differential harnesses.
These do not block PRs or releases. Run the relevant tests locally when
changing a feature; the workflow lists each command. For new tests, check
observable behaviour, not the spelling or placement of source code.

### Optional Rust and C checks

Both `nix develop` and the smaller `nix develop .#fast-tools` shell include
pinned Linux x86-64 releases of [Carnage](https://github.com/stefanpenner/carnage)
and [FTLC](https://github.com/rysana-os/ftlc). From the repository root:

```sh
carnage check -w utils/rust
ftlc run -Iengine/hexen2 engine/tests/hw_particle_map_test.c
```

Use Carnage for local iteration, not as a replacement for Cargo or the
C differential checks. FTLC uses its own runtime and cannot link prebuilt
libraries. Use it for standalone C fixtures, not as `CC` for engine builds
or Rust-linked harnesses.

### Rust unsafe boundaries

Run the [#2097](https://github.com/hexenwail/hexenwail/issues/2097) check
from the repository root, with new Rust files tracked:

```bash
nix shell --impure --file scripts/rust-unsafe.nix -c python3 scripts/rust-unsafe-ratchet.py origin/master
```

Use your target branch instead for stacked work. The baseline is the actual
base revision, not a permanent allowance. CI prints before/after totals for
the eight migration issues (#2107–2114) and checks individual modules. A
removal cannot buy another unsafe site, even in the same subsystem. New
modules start at zero. Legacy unsafe is migration debt, not a safety finding.

Keep new logic safe. If a boundary must change, add or replace **one row
per affected module** in [the review table](scripts/rust-unsafe-reviews.tsv):
repository-relative path, a tab, then `#issue: invariant`. Explain why the
operation belongs there and how its caller upholds the contract. Review that
change alongside the code. Old rationales cannot authorize new growth.
Every production module with a boundary needs a review, even when unchanged.
Remove the row when the last boundary goes away. Changes to explicit `unsafe`
blocks, including their placement inside `unsafe fn`, need review too. Even a
safe edit inside an unsafe region may need review: the check compares syntax,
not Rust types. The engine and audio crate roots must both keep
`#![forbid(unsafe_op_in_unsafe_fn)]`; a review cannot waive that rule.

Document the caller's obligations under `/// # Safety` on each visible
`unsafe fn` (including restricted visibility) and on private functions
exported via `no_mangle` or `export_name`. Explain the required lifetimes,
access and thread constraints. A local `// SAFETY:` comment explains why a
particular operation is valid; it does not replace the caller contract.

This checks tracked production source and build scripts before feature and
target selection, not test, replay or example code, macro expansions or
generated output. For compiler diagnostics across the release profiles and
generated code, run `nix develop -c scripts/rust-unsafe-inventory.sh /tmp/rust-inventory`.

### Reading CI cache results

The `nix-reuse` summary separates Cachix downloads, other substitutes,
runner-local results and builds. A hit can still download a large runtime
closure. Compare bytes and command time by target; concurrent commands do
not add up to workflow elapsed time. Validation tools and the first-parent
renderer are separate from the current Linux client.

For WebAssembly and Flatpak, check **Cache transfer** in the same summary
or the Pages `wasm-reuse` job. Archive bytes count Actions downloads, not
upstream fetches or installed size. A Flatpak archive hit can still rebuild
individual modules. Likewise the SDL3 port can be cold inside a restored
SDK. Missing data is not a cache miss. Reruns report only their own jobs.

Run `python3 -I scripts/nix-reuse-history.py` with an authenticated `gh`
to compare recent CI runs. Pull requests and reruns are not the baseline.
Warnings require five consecutive master revisions with complete first
attempts. Both latest runs must regress against the preceding three's
median: Cachix share down at least 20 percentage points, downloads up at
least 25% **and** 25 MiB, or duplicate builds up at least 10 seconds.
These are advisory; inspect the linked jobs and changed inputs before
attributing misses to a cache problem.

For elapsed time, pass `--warm-window FIRST_RUN_ID LAST_RUN_ID` to the same
script. Choose an inclusive range with unchanged gates. It lists exclusions
and takes the first ten successful master first attempts with complete Nix
telemetry and no project target builds. The ninth shortest workflow must
finish in under 180 seconds. This measures Nix warmth, not Flatpak hits.

## Code style

There is no `.clang-format` or `.editorconfig`, and that is deliberate — this tree
carries 25 years of history from Raven, Anvil of Thyrion, Hammer of Thyrion and
uHexen2, and a blanket reformat would destroy the ability to diff against upstream.

**Match the surrounding code.** Tabs for indentation, the brace style already in the
file, and the naming conventions of the subsystem you are editing. If a file is
inherited upstream code, keep your diff minimal and surgical so it can still be
compared against `sezero/uhexen2`.

Three hard rules:

- **No legacy OpenGL.** The renderer is GL 4.3 core: no immediate mode
  (`glBegin`/`glEnd`), no fixed-function state, no hardware matrix stack
  (`glPushMatrix`, `glLoadIdentity`, …). The matrix stack is implemented in
  software and matrices are passed to shaders as uniforms.
- **C11, no compiler-specific extensions** beyond what the tree already relies on.
  The same sources must build under GCC, Clang and mingw-w64.
- **Shared client code must clear all three renderer pathways.** They are
  desktop GL 4.3 (`GLQUAKE` + `GL_DLSYM`), GLES3 / WebGL2 (`USE_GLES`, which a
  desktop `-DUSE_GLES=ON` build also takes -- `nix build .#gles`, gated in CI) and the restored 8bpp software
  rasterizer (`WEBSOFT`). Shared code references renderer cvars by symbol, so
  the software pathway's failure mode is a **link error** rather than a visual
  one — it will not show up in a desktop build. Likewise `engine/h2shared/` is
  compiled by both Hexen II and HexenWorld; a Hexen II-only field or builtin
  added there needs an `#ifndef H2W` fence (issue #42 has the worked examples).

## Commit messages

Conventional-commit style, which is what the history uses:

```
fix(gamecode): stop destroying loot on a 'Bad backpack!' fallthrough
feat(menu): add a fractional HUD scale slider
docs(readme): fix three dead links
```

Common types here: `fix`, `feat`, `docs`, `chore`, `ci`, `build`.

Write the body to explain **why**, not what — the diff already says what. If the
change is subtle or the obvious alternative is wrong, say so; that comment is the
one future readers will need.

You will see a trailing `(uhexen2-xxxx)` on many commits. Those are ids from an
issue tracker the maintainers have since retired, kept because they are the thread
back to why a change was made. **You do not need one**, and you should not invent
one. There is no tracker left to look them up in; the lower-priority items that
were open when it was retired are listed in [`docs/BACKLOG.md`](docs/BACKLOG.md),
one line each, and everything active is a [GitHub issue](https://github.com/hexenwail/hexenwail/issues).

## Looking for something to work on

[GitHub Issues](https://github.com/hexenwail/hexenwail/issues) is the live list.
Beyond that, [`docs/BACKLOG.md`](docs/BACKLOG.md) holds 177 lower-priority items
carried over from the retired tracker — real work, just not queued. If you pick
one up, open a GitHub issue for it and delete the line.

## Pull requests

Target `master`. Before opening one:

- Say what you tested on: OS, GPU and driver version. "Builds clean" is not
  testing for a renderer change.
- Test the **base game and at least one mod** if you touched anything that mods
  can reach — asset loading, the HUD, gamecode, or the renderer.
- Include before/after screenshots for anything visual.
- Keep unrelated cleanup in separate commits so a regression can be bisected to
  the change that caused it.

## Licensing

Hexenwail is GPL-2.0-or-later. By contributing you agree your changes ship under
that license. Do not paste in code from engines with incompatible licensing, and
if you port code from another GPL engine (Ironwail, QuakeSpasm, FTE, vkQuake), say
so in the commit message so the provenance stays traceable.

Never contribute original Hexen II game assets. The engine is free software; the
game data is not, and this repository must stay clean of it.
