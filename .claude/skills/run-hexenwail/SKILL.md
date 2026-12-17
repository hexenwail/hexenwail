---
name: run-hexenwail
description: Build, launch, drive and screenshot the Hexenwail (uHexen2) Hexen II engine headlessly. Use when asked to run, start, launch, play, test, smoke-test or screenshot the engine, to see a renderer/menu/HUD change on screen, or to exercise gamecode, maps, savegames, protocol, shaders or cvars without a display. Covers hexenwail (GL client, under Xvfb), h2ded (dedicated server, no X at all), hwsv with a connected HexenWorld client, and the WebAssembly/PWA web client.
---

# Running Hexenwail

Hexen II engine, C + CMake, built with Nix. Four lanes, and **which one you
want is the first decision**:

| You are changing | Drive it with | Cost |
|---|---|---|
| Gamecode, physics, savegames, protocol, filesystem, cvars | `tools/serve.sh` — `h2ded` on stdin, no X | ~5 s |
| Web client, PWA shell, GLSL shaders | `node --test` + `scripts/webgl-smoke-test.sh` | 0.4 s / ~20 s |
| Renderer, menus, HUD, input, anything visual | `tools/headless-drive.sh` — engine under Xvfb, real X key events, PNG screenshots | 25 s menu / ~75 s in-game |
| The HexenWorld client path (`cl_hw.c`, anything behind `connect hw://`) | `tools/hw-drive.sh` — `hwsv` plus a connected client, PNG screenshots | ~90 s, needs retail data |

Do not reach for the GUI lane to check something a cheaper lane can answer.
Under llvmpipe a map load alone costs 25 seconds.

All paths below are relative to the repo root. Every command here was run on
this box.

## Prerequisites

This box is NixOS and has `bwrap` already. **Nothing else is installed
globally — there is no `chromium`, no `node`, no `Xvfb` on `PATH`.** Each lane
brings its own tools with an ad-hoc shell:

```bash
# GUI lane
nix shell nixpkgs#xorg-server nixpkgs#xdotool nixpkgs#imagemagick nixpkgs#bubblewrap --command <cmd>

# web lane  (chromium is a 203 MiB fetch the first time, then cached)
nix shell nixpkgs#chromium nixpkgs#nodejs --command <cmd>
```

`serve.sh` needs nothing beyond the engine — no shell wrapper. It uses `bwrap`
when present and runs on `-userdir` alone without it (`NO_BWRAP=1` forces that).

## Build

```bash
nix build .#default        -o result            # hexenwail + bundled gamecode
nix build .#h2ded-bundled  -o result-h2ded      # dedicated server
nix build .#demodata       -o result-demodata   # Raven's free 1997 demo data
```

`.#demodata` is the point: the engine ships no game assets, and this is a
hash-verified `data1` in the store, so a clean machine needs no purchased copy.
Its basedir is `result-demodata/share/hexenwail` and it carries `demo1`,
`demo2`, `demo3`. Substitute a real install (`~/hexen2`) only when a check
actually needs the other 39 maps.

A no-op `nix build .#default` is ~3 s; a touched `.c` is ~1–2 minutes. Other
flake outputs: `gamecode nixos nixos-bundled h2ded h2ded-win64 win64 utils
utils-win64 linux-fhs release wasm`.

Cheapest possible "does the binary still boot" check — no X, 12 ms, and what
CI's own smoke step runs. `-help` is handled before any SDL or video init:

```bash
SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy \
  timeout -k 5 10 ./result/bin/hexenwail -help
```

## Test

The tree's automated checks are in two places — **there is no single `make
test`**:

```bash
# 67 JS unit tests: PWA shell, zip import, save bundles, touch controls,
# plus gates on the engine's GLSL (ES-tier headers, uniform budget). 0.4 s.
nix shell nixpkgs#nodejs --command bash -c 'node --test web/test/*.test.js'

# progs field-set and gamecode-marker gates, in the derivation's checkPhase.
# --no-link matters: a bare `nix build .#gamecode` would repoint ./result
# away from the engine you are about to screenshot.
nix build .#gamecode --no-link
```

Both are what CI runs (`.github/actions/wasm-build/action.yml`, `ci.yml`).

## Run: the server lane (fast, no X)

Console commands on stdin, one per line. `wait N` paces them; `quit` is
appended for you.

```bash
printf 'map demo1\nwait 3\nstatus\nedicts\n' | \
  ./tools/serve.sh /tmp/out-serve result-demodata/share/hexenwail
```

Read the result in **`/tmp/out-serve/qconsole.log`** — h2ded prints nothing to
stdout when stdout is not a tty, so `engine.stdout` beside it is normally
empty. That run ends `rc=0` in ~5 s and the log contains `map:     demo1`,
`players: 0 active (8 max)` and a 300-entity `edicts` dump.

`ENGINE=` overrides the binary, `TIMEOUT=` the 120 s hard kill.

## Run: the web lane (fast, no X)

The web client is a real third target — a WASM/WebGL2 PWA — and the native
builds cannot catch a regression in it. Two checks, neither needing a wasm
build:

```bash
nix shell nixpkgs#chromium nixpkgs#nodejs --command ./scripts/webgl-smoke-test.sh
```

~20 s. This compiles **the engine's actual GLSL sources** against WebGL2 under
headless Chrome + SwiftShader, then checks the framebuffer is not predominantly
black. Success is one line:

```
WebGL2 engine shaders, RGBA8 framebuffer, post-process, and non-black-frame smoke test passed.
```

**It prints `ERROR:` lines from dbus and `SharedImageManager` on the way there
and still passes.** Judge it by that final line (or the exit code), never by
the presence of stderr noise.

To build the wasm client itself there are two routes.  `nix build .#wasm -o
result-wasm` builds the webgl2 client in the sandbox: the SDL3 port Emscripten would download is pre-fetched and handed over through
`EMCC_LOCAL_PORTS` (GitHub #333).  It uses nixpkgs' Emscripten, not CI's pinned
emsdk, so for anything version-sensitive, or the software renderer config, use
the `wasm` dev shell (`shell-wasm.nix` holds its recipe).  The shell also
carries the Rust toolchain with the `wasm32-unknown-emscripten` target: the
engine's Rust archive is linked into the web client like every other target.

```bash
nix develop .#wasm                  # then:
./scripts/wasm-build.sh                            # webgl2, the shipping config
./scripts/wasm-build.sh software engine/build-software # 8bpp software rasterizer
```

Then run it.  This is the one lane that executes `hexenwail.wasm` rather than
just its shaders: headless Chrome boots the real build, with no data to
FS_Init's data gate (what CI runs), or with a basedir into demo1.  The nix
build's output directory (`result-wasm`) works as BIN_DIR too.  Run it with
`LD_LIBRARY_PATH` unset: this box's value makes chromium die on a glibc
version mismatch, which then shows up as "no verdict within 180s".

```bash
nix shell nixpkgs#chromium nixpkgs#python3 --command \
  ./scripts/wasm-boot-smoke.sh engine/build/bin
nix shell nixpkgs#chromium nixpkgs#python3 --command \
  ./scripts/wasm-boot-smoke.sh engine/build/bin \
  "$(nix build .#demodata --no-link --print-out-paths)/share/hexenwail"
```

Success is `PASS: hexenwail.wasm boot smoke (nodata)` / `(map)`.  Any
`WebGL: INVALID_...` line in Chrome's log, or the engine's own `GL error ...
detected at end of frame`, now FAILS the run.  Those lines used to be waved
off as SwiftShader noise; they were real WebGL2 bugs (GitHub #112: texture
swizzle WebGL2 dropped, multisample OIT targets).  If one appears, it is the
engine.  So does any shader compile or link error the engine prints: a
program the browser's GLSL ES validator rejects is an ES-tier bug even when
the engine carries on without it.

Three environment knobs:

- `BROWSER=firefox` runs the same page in Firefox. It runs **non-headless on a
  private Xvfb display**, because headless Firefox finds no GL driver here
  ("Exhausted GL driver options"); under Xvfb it gets llvmpipe through GLX.
  Firefox's failed WebGL calls (`WebGL warning: <call>: ...`) count as errors
  the same way.
  ```bash
  nix shell nixpkgs#firefox nixpkgs#xorg-server nixpkgs#python3 --command \
    env BROWSER=firefox ./scripts/wasm-boot-smoke.sh engine/build/bin \
    "$(nix build .#demodata --no-link --print-out-paths)/share/hexenwail"
  ```
- `SMOKE_ARGS="..."` adds engine arguments before `+map demo1`. A plain load
  never builds the optional post-process programs. To compile and run them:
  `SMOKE_ARGS="+gamma 0.6 +contrast 1.5 +gl_fxaa 1 +r_bloom 1 +r_softemu 1 +r_dither 1 -fsaa 0"`
  (`-fsaa 0` because OIT stands down under MSAA on this tier).
- `SMOKE_LOG=<path>` keeps the raw browser log, which is otherwise deleted. It
  is the only way to audit what the error filter saw.
- `SMOKE_SHOT=<file.png>` (Firefox only; add `nixpkgs#imagemagick` to the shell)
  grabs the Xvfb screen at verdict time: the frame as the browser composited
  it, not the engine's own readback. Run once plain and once with
  `SMOKE_ARGS="-fsaa 0 +gamma 0.6 +contrast 1.5 +r_softemu 1 +r_dither 1"`, and
  the post-process chain shows as a brighter, posterized frame.
- `SMOKE_SCREENSHOT=1` (map mode, either browser) presses F12 through the
  exported `Hexenwail_TouchKey`, then checks the new WebGL2 PNG with the
  browser's decoder or the software PCX with its embedded palette. It fails
  unless more than half the pixels are non-black. A WebGL shot read back after
  the frame was presented comes out black in a browser; that was the bug #405
  fixed.

Saves in the browser: `tools/web-save-check.mjs` runs the real player on a
served artifact, a fresh profile throughout.  It installs the free demo the
way a first visit does, types `map demo1` and `save webcheck` into the console
through real key events, reloads, checks the save came back from browser
storage file for file before the engine starts, then loads it.  A few
minutes, most of it the 13 MB demo download from archive.org.  `nix build
.#wasm` works as the build directory.

```bash
nix build .#wasm -o result-wasm
./scripts/wasm-assemble-artifact.sh /tmp/dist test result-wasm
(cd /tmp/dist && python3 -m http.server 8700 --bind 127.0.0.1) &
env -u LD_LIBRARY_PATH nix shell nixpkgs#chromium nixpkgs#nodejs --command \
  node tools/web-save-check.mjs http://127.0.0.1:8700/ /tmp/out-websave
```

Success ends `PASS: a save survives a reload and loads`.  A Hexen II save is a
directory (`data1/webcheck/` holding `info.dat` and a `.gip` per map), not one
`.sav` file.

## Run: the GUI lane (screenshots)

`tools/headless-drive.sh` boots the engine under Xvfb and drives it with
**real X key events via xdotool**, so input arrives through SDL and
`Key_Event` exactly as from a keyboard — menu paths genuinely execute; this is
not a scripted-console simulation.

Use the `script` scenario and a step file. Do not add a case arm to the script
for a flat sequence of keys and shots.

```bash
cat > /tmp/steps.txt <<'EOF'
shot 01-main
keyn Down 3
key Return
shot 02-mods-menu
EOF

nix shell nixpkgs#xorg-server nixpkgs#xdotool nixpkgs#imagemagick nixpkgs#bubblewrap --command \
  env STEPS=/tmp/steps.txt \
  ./tools/headless-drive.sh script /tmp/out-mods result-demodata/share/hexenwail
```

~25 s. PNGs land in `/tmp/out-mods/`, the engine's own log in
`/tmp/out-mods/qconsole.log`. **Open the PNGs.** A run that navigated nothing
still reports `shot 01-main … shot 02-mods-menu` and exits 0. (That run above
lands on MODS and shows `Hexen II` / `Portal of Praevus (none)`.)

Step verbs: `shot NAME`, `shotf NAME` (no settle, for time series),
`key KEYSYM`, `keyn KEYSYM N`, `type TEXT`, `enter TEXT`, `console`,
`cmd TEXT` (console + command + console), `hold KEYSYM SECS`, `mouse X Y`,
`click [BUTTON]`, `wipe`, `blur` / `focus` (move X input focus off the engine and back,
which is how a window-manager-less Xvfb does alt-tab), `resize W H` (resize the window under the
engine), `minimize` / `restore`, `waitexit [SECS]` (after `enter quit`: the engine's exit status, to
`<outdir>/engine.rc`), `sleep SECS`, `# comment`. An unknown verb aborts
the run rather than being skipped. `WM=openbox` (add `nixpkgs#openbox` to the shell) runs a window
manager first, for fullscreen and a real minimise; `tools/sweep-gpu-resize.steps` uses all of these.

To reach the world instead of a menu, pass `+map demo1` as a trailing engine
argument and open with `sleep 25`:

```bash
cat > /tmp/steps-ingame.txt <<'EOF'
sleep 25
shot 10-ingame
cmd god
cmd chase_active 1
sleep 2
shot 11-chasecam
cmd gl_overbright 0
sleep 2
shot 12-overbright-off
EOF

nix shell nixpkgs#xorg-server nixpkgs#xdotool nixpkgs#imagemagick nixpkgs#bubblewrap --command \
  env STEPS=/tmp/steps-ingame.txt \
  ./tools/headless-drive.sh script /tmp/out-ingame result-demodata/share/hexenwail +map demo1
```

~75 s. Confirm the commands actually landed by grepping the log for their
echoes (`godmode ON`, `]chase_active 1`) before trusting the PNGs.

Other environment: `ENGINE=` (default `./result/bin/hexenwail`), `W=`/`H=`
(default 800x600), `WORK=` (sandboxed HOME), `DISPLAY_N=`. Each run claims its
**own** X display atomically via Xvfb, so runs may be started concurrently; a
run that finds its display occupied aborts rather than screenshotting someone
else's engine. `<outdir>/pids` records the display and pids for a run that has
to be reaped by hand.

The named scenarios still in the script (`oldmission_demoness`, `console_tab`,
`ayrn_pulse`, `noportals`, …) are past bug investigations. Their comments
record what each was proving and are worth reading before writing a similar
check; their `ingame()` helper is the model for cheats-plus-movement sequences.

## Run: the HexenWorld lane (hwsv + a connected client)

The client's HexenWorld reader runs only after `connect hw://`, so the three
lanes above never execute it. `tools/hw-drive.sh` starts `hwsv` on loopback,
boots the client through `headless-drive.sh`, connects it, and runs your step
file with the client already in the game.

```bash
nix build .#hwsv-bundled -o result-hwsv

nix shell nixpkgs#xorg-server nixpkgs#xdotool nixpkgs#imagemagick nixpkgs#bubblewrap --command \
  env STEPS=tools/hw-bluestep.steps ./tools/hw-drive.sh /tmp/out-hw
```

~90 s. Success ends `client_rc=0  server saw joins: 1  client signons: 1`; the
script exits non-zero if the client never signed on. PNGs and the client log
are under `/tmp/out-hw/client/`, the server console is `/tmp/out-hw/server.log`.

- **`.#demodata` does not work here.** `hwsv` refuses it with `You must have
  the HexenWorld data installed`. `BASEDIR` (default `~/hexen2`) needs retail
  Hexen II archives in `data1/` and HexenWorld archives in `hw/` (original
  PAKs or supported PK3 repacks). `.#hwsv-bundled` supplies `hwprogs.dat`
  when the install has none.
- **Step files start already connected.** The driver puts the map load, the
  `connect` and the join wait in front of yours; do not repeat them.
- **Cheat impulses need `deathmatch 0` and `coop 0`**, and `hwsv` defaults to
  `deathmatch 1`. The driver's default `SVARGS` turns both off.
- `tools/hw-bluestep.steps` is the worked example (issue #309): `impulse 43`
  for every artifact, `impulse 107` to use invisibility, then walk. The first
  `walk-*.png` frames must show pale blue specks around a footprint; red specks
  mean wire particle type 28 is drawn as red fire again. The player reaches a
  wall after about four frames, so judge the early ones.
- To compare against an older client, build it with `-o result-old` and pass
  `ENGINE=./result-old/bin/hexenwail`.

## Run: human path

`nix run .` on a machine with a display and game data. Useless here — it opens
a window and blocks.

## Gotchas

- **`node --test web/test/` (the directory) fails** with `MODULE_NOT_FOUND`
  and a bogus `test at web/test:1:1`. Node needs the glob:
  `node --test web/test/*.test.js`. The failure looks like a broken test
  suite, not a bad invocation.
- **`webgl-smoke-test.sh` emits `ERROR:` lines and passes anyway.** dbus
  (`UPower ... not activatable`) and `SharedImageManager::ProduceSkia` noise
  are normal under headless Chrome. Check the trailing `... passed.` line.
- **`bwrap` cannot `--ro-bind` a path that reaches through a symlink into the
  read-only store.** Both drivers `readlink -f` their basedir and engine for
  this. Symptom if you write your own: `Can't mkdir parents for <path>: No
  such file or directory`, naming a path that plainly exists. (`headless-drive.sh`
  used `cd && pwd` for its basedir and hit exactly this on
  `result-demodata`; fixed 2026-08-29.)
- **The console cannot be opened from the main menu.** Escape reopens the menu,
  a menu eats the grave key, and with nothing connected the engine puts the
  menu straight back. `key_dest` must be `key_game`, so `cmd`/`console` steps
  need `+map <something>`. A run that ignores this screenshots an untouched
  menu N times and looks exactly like a pass.
- **h2ded is silent on a non-tty stdout.** Everything is in `qconsole.log`
  under the run's `-userdir`, `<outdir>/userdir` or `<outdir>/work/userdir`
  (both drivers copy it out for you). `-condebug`
  is already passed by `serve.sh`.
- **Piping several commands into h2ded used to concatenate them** —
  `map demo1\nstatus\nquit\n` ran as the single command `map demo1statusquit`,
  and only surfaced because that map name happened not to exist. Fixed
  2026-08-29 in `engine/hexen2/server/host.c` (`Cbuf_AddText` needs an explicit
  `"\n"`; `Sys_ConsoleInput` strips it, and the drain loop queues every buffered
  line before the frame's `Cbuf_Execute`). Rebuild `.#h2ded-bundled` if a run
  reports a mangled command.
- **`engine/hexen2/host.c` and `host_cmd.c` are NOT in the dedicated build.**
  `engine/CMakeLists.txt:886` `REMOVE_ITEM`s them (along with `host_async.c`,
  `net_loop.c` and `common/wad.c`) and substitutes
  `engine/hexen2/server/host.c` / `server/host_cmd.c`. Patch the wrong copy and
  the build succeeds, the store path changes, and the behaviour does not.
- **Hexen II's `default.cfg` has no WASD bindings.** Movement steps need
  `cmd bind w +forward` first, or `hold w` does nothing.
- **llvmpipe is the renderer here** — the engine logs `GL_RENDERER: llvmpipe
  (LLVM 21.1.8, 256 bits)`, GL 4.6 / GLSL 4.60, enough for the engine's GL 4.3
  requirement. It is correct but slow, and it is the wrong tool for judging a
  vendor-specific rendering bug; a RenderDoc capture from real hardware beats a
  speculative build.
- **`tools/` is deliberately almost entirely outside the flake's `filteredSrc`
  allowlist** (only `qcdis.py` and `check_progs_fields.py` are in), so editing
  `headless-drive.sh` or `serve.sh` does not invalidate anyone's cached build.
  Keep it that way; anything that must run during a build belongs in `scripts/`.
- **`nix build` without `-o`/`--no-link` repoints `./result`.** The GUI lane
  defaults to `ENGINE=./result/bin/hexenwail`, so building any other output
  (`.#gamecode`, `.#h2ded`, …) bare will silently leave the driver pointing at
  a derivation that has no `bin/hexenwail`. Always pass `-o <name>` or
  `--no-link`.
- Both drivers `rm -rf` their outdir on start and bind a throwaway `$HOME` over
  the real one, so a run cannot touch your real user directory
  (`~/.hexen2` if it exists, else `~/.local/share/hexen2`).

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| `MODULE_NOT_FOUND` from `node --test` | You passed the directory. Use `web/test/*.test.js`. |
| `WebGL2 smoke test requires Chrome or Chromium` | Not inside the `nix shell nixpkgs#chromium nixpkgs#nodejs` wrapper. |
| `Can't mkdir parents for …` | bwrap through an unresolved symlink — `readlink -f` the path. |
| `engine exited early; see …/engine.stdout` | Read that file. Usually a bad basedir or a bwrap bind, not the engine. |
| `no window after 90s` | Xvfb or GL failed to come up; `xvfb.log` in the outdir. |
| `Couldn't spawn server maps/<garbage>.bsp` | Concatenated console commands — stale `h2ded`, rebuild it. |
| `headless-drive: missing required tool: Xvfb` | Not inside the `nix shell` line above. |
| `serve` reports `TIMED OUT` | The server never saw `quit`; check `qconsole.log` for `stdin at EOF`. |
| Screenshots all show the same menu | Input never landed — check `key_dest`, and that step verbs are spelled right. |
| `WARNING: 640x480 not found in fullscreen modes` | Harmless under Xvfb; the engine falls back and runs windowed. |
