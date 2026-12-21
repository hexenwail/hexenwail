# Hexenwail PWA / GitHub Pages build

This repository now includes a GitHub-Pages-deployable, installable PWA shell for the WebAssembly build of Hexenwail, including a rudimentary phone mode for iPhone/iOS Safari.

## Goals

- same-origin deployment (no CDN/runtime fetches)
- [home-screen installation](#mobile-installation) on Android, iPadOS and iOS
- fully offline play after the first online load plus local asset import
- no cross-origin isolation requirement (single-threaded WASM; no pthreads / SharedArrayBuffer)

## Current architecture

- **Engine build:** Emscripten + SDL3 + WebGL2 / ES 3.0
- **PWA shell:** `web/index.html`, `web/app.js`, `web/sw.js`, `web/manifest.webmanifest`
- **Persistent asset storage:** OPFS first, IndexedDB fallback
- **Service worker:** caches launcher/runtime assets only; never caches user-imported game data
- **Base runtime path:** engine launches with `-basedir /persistent`

User-imported assets are mirrored into the runtime filesystem before `main()` is called.

## The page

The page is the game, laid out after quake-srp's player
(<https://quake-srp.pages.dev>): a 4:3 view sized to the window, one line under
it, and a drawer with everything else.

- **First visit, no game data:** the page fetches Raven's free 1997 demo by
  itself (13 MB from archive.org, verified against known hashes before anything
  is written), with the progress in the view. Files the player has stored are
  never touched; a browser that cannot unpack the archive is told to add files.
- **Start:** "click (or press Enter) to play". The whole view is the button,
  because audio and pointer lock need a user gesture. With Portal of Praevus or
  a mod in storage (and the full game), the choices show under the prompt.
- **The bar:** wordmark, a one-line status, then fullscreen, keys (opens the
  drawer), files (add files or a folder, the free demo, stop & sync, remove
  everything) and source.
- **The drawer:** Raven's default controls, the console cheats, the game and
  mod choice and mod import, save bundles, touch settings, storage, the runtime
  log, credits.
- **Drop** files anywhere on the page to import them.
- **Fullscreen** is the stage element, so the chips and touch controls come
  along. The engine never takes the window fullscreen in the browser: SDL3
  implements that as "fill document", which hid the whole page while playing.
  Its own toggle (Alt+Enter, the video menu) asks the page instead
  (`Module.hexenwailToggleFullscreen`, `gl_vidsdl.c`).

## Local build

**Use the scripts.** `scripts/wasm-build.sh` and `scripts/wasm-assemble-artifact.sh`
exist precisely so that the PR check, the Pages deploy and a human at a terminal
cannot drift apart — see the header of `scripts/wasm-build.sh`. Hand-rolled
`emcmake` lines in this document drifted twice before they were removed; do not
reintroduce them here.

```bash
nix develop .#wasm                      # or: emsdk_env.sh + rustup, below
./scripts/wasm-build.sh                 # engine -> engine/build/bin/
./scripts/wasm-assemble-artifact.sh dist
./scripts/wasm-validate-artifact.sh dist
```

Build output lands in `engine/build/bin/`; the assembled site lands in `dist/`.

The engine's Rust archive (`engine/rust`) is linked into the web client as
into every other target, so the build needs cargo with the
`wasm32-unknown-emscripten` target as well as Emscripten.  `nix develop .#wasm`
provides both.  Without nix, activate emsdk and install the pinned toolchain:

```bash
export RUSTUP_TOOLCHAIN="$(sed -n 's/^channel *= *"\(.*\)"/\1/p' engine/rust/rust-toolchain.toml)"
rustup toolchain install "$RUSTUP_TOOLCHAIN" --profile minimal --target wasm32-unknown-emscripten
```

The export is not optional: CMake runs cargo from the build tree, where rustup
never sees `engine/rust/rust-toolchain.toml`, so without it cargo uses your
default toolchain, which usually lacks the Emscripten target.

Two checks run against the result in CI and work locally too:

```bash
./scripts/check-rust-abi.sh --wasm              # Rust/C struct layouts at 4-byte pointers
./scripts/wasm-boot-smoke.sh engine/build/bin   # boots hexenwail.wasm to FS_Init's data gate
./scripts/wasm-boot-smoke.sh engine/build/bin /path/to/basedir   # ... or into demo1
```

With a basedir, set `SMOKE_SCREENSHOT=1` to press F12 in demo1 and check the
new file (WebGL2 PNG or software PCX). More than half the visible pixels must
have at least one RGB channel above 16. In software the smoke test also
compares the PCX with a PNG of the same frame, pixel for pixel. There is a
data-free test: `node --test web/test/wasm-smoke-screenshot.test.js`.

### The two web renderers

`WEB_RENDERER` selects which one you get, and there are two:

| Value | Define | What it is |
|---|---|---|
| `webgl2` (default) | `USE_GLES` | the GLES3 / WebGL2 tier — see [`WEBGL_RENDERER.md`](WEBGL_RENDERER.md) |
| `software` | `WEBSOFT` | the restored classic 8bpp rasterizer — see [`web/SOFTWARE_RENDERER.md`](web/SOFTWARE_RENDERER.md) |

How the two fit together is [`web/ARCHITECTURE.md`](web/ARCHITECTURE.md).
CI builds **both** on every PR (`.github/actions/wasm-build/action.yml`).
`wasm-assemble-artifact.sh` reads the `hexenwail-renderer.txt` build stamp and
refuses anything that is not one of those two; a build directory with no stamp is
taken as `webgl2`.

### Without the scripts

If you need to drive `emcmake` yourself, read `scripts/wasm-build.sh` for the
current flag set rather than copying an older recipe — the flags have changed,
and options that used to be here (`-DUSE_SDL3_STATIC=ON`) no longer exist.

## Assemble a local PWA site

`scripts/wasm-assemble-artifact.sh dist` does this. Do **not** assemble by hand
with `cp`: `web/sw.js` ships the placeholder `__HEXENWAIL_BUILD_VERSION__`, the
assemble script is what substitutes it, and `scripts/wasm-validate-artifact.sh`
fails the build if the placeholder survives. A hand-copied `dist/` is an
artifact the validator is designed to reject.

## Local testing

Service workers require HTTPS or `localhost`. `localhost` is allowed, so a local static server is sufficient:

```bash
cd dist
python3 -m http.server 8000
```

Then open <http://localhost:8000/>.

Recommended checks:

1. open once while online
2. import `pak0.pak` and `pak1.pak`
3. reload
4. disconnect networking / use airplane mode
5. reload again and verify the shell plus imported assets still work

### Driving it headlessly (CDP)

Two traps cost real time the first time someone automated this, so they are
written down rather than rediscovered:

- **`Page.captureScreenshot` with a `clip` returns a stale or black surface for
  the WebGL canvas.** Capture the whole viewport with
  `captureBeyondViewport: false` and crop afterwards.
- **Key events injected with `Input.dispatchKeyEvent` are consumed before
  page-level capture listeners see them.** "No keydown observed" is therefore
  *not* evidence that input failed. When you need a pixel-independent signal,
  drive the engine through its `Hexenwail_TouchKey` export instead.

What a headless run cannot tell you: audio (headless Chromium has no ALSA
device — the SDL emscripten driver reports opening successfully and nothing is
heard), real-hardware frame rates, iOS standalone-mode lifecycle, and the touch
controls, which key off trusted touch events.

## GitHub Pages deployment

A workflow is provided at `.github/workflows/pages.yml`.

### One-time repository setting

GitHub Pages **must** be configured manually in the repository settings:

- **Settings → Pages → Source → GitHub Actions**

The workflow YAML cannot flip that repository setting by itself.

### Workflow behavior

The workflow:

1. checks out the repo
2. installs emsdk directly on the Ubuntu runner
3. runs the lightweight Node-based PWA tests
4. builds the WASM client with `emcmake` / `emmake`
5. assembles a `dist/` site
6. deploys it with the supported Pages actions

All launcher URLs are relative (`./...`) so the site works under project Pages paths such as:

- `https://<user>.github.io/hexenwail/`

<a name="installing-on-ipados--ios"></a>
<a name="mobile-installation"></a>

## Installing on Android or iPadOS / iOS

1. Open the [deployed site](https://hexenwail.github.io/hexenwail/) in Chrome
   on Android or Safari on iPadOS / iOS.
2. Wait for the first online load to finish.
3. On Android, open Chrome's menu and choose **Add to home screen** or
   **Install app**, then confirm. This installs the web app, not the native
   SDL3 port tracked in [#157](https://github.com/hexenwail/hexenwail/issues/157).
   On iPadOS / iOS, use **Share → Add to Home Screen**.
4. Launch the installed app.
5. With nothing imported it fetches the free demo. For the full game, add your
   legally acquired Hexen II assets with **files** (or drop them on the page):
   - loose `.pak` / `.ogg` files
   - a directory selected with the folder picker (where supported)
   - or a `.zip` archive
6. Tap the view to start. Importing assets never starts the engine on its own,
   so a pending shell update can install first.

Use assets from your own copy of Hexen II / Portal of Praevus, for example from GOG or Steam. This project does **not** include game data.

## Phone mode

On phone-sized coarse-pointer devices, starting the engine switches the page from
the page into a game-focused viewport: the bar and the drawer disappear,
the view fills the visual viewport, safe-area insets are honored, page scrolling
is disabled only while playing, and resize/rotation events are forwarded to the
SDL/WebAssembly renderer. Landscape is strongly recommended on iPhone because it
leaves room for the game view plus touch controls.

The in-game **☰** button opens a small phone overlay. It can resume play, send
Escape to the engine menu, or **Sync & exit to launcher**. The latter first
syncs the runtime filesystem to browser storage and then reloads the page to get
a fresh WebAssembly runtime. **stop & sync** in the files menu does the same
thing from a desktop or tablet layout, and is enabled only while the engine is
running.

Selecting **Quit** inside Hexen II uses a browser-specific Emscripten path: the
engine performs its normal shutdown, cancels the browser main loop, notifies the
launcher, and the launcher syncs saves before returning to a stopped launcher
state. The current WASM runtime is treated as not safely restartable after this
shutdown, so the view shows "stopped — click (or press Enter) to restart",
which performs the same sync-then-reload flow. Fatal engine errors are reported separately and also ask
for a clean restart.

### Touch mappings

In auto mode, touch controls are shown only when the launcher believes the device
is a touch-only phone environment: a coarse pointer with no hover/fine pointer,
no connected gamepad, and a viewport short side no larger than 820 CSS pixels.
If a touchpad/mouse, physical keyboard activity, pen, wheel, or controller is
detected, auto mode hides the overlay and releases all held touch inputs. To
resume touch play, stop using the hardware input for more than two seconds,
then touch the screen. If the device meets the auto-mode conditions above,
the controls return without reloading. The launcher setting can choose
auto/on/off behavior, left- or right-handed layout,
and look sensitivity; **Always show** displays the controls on any running
device. Held touch input is released only when the controls actually go away,
never on a touch that merely re-evaluates the environment.

The right-hand look pad is always free look, whatever `freelook` says: drag up
to look up, right to turn right. Its rate is `touch_lookspeed`, in degrees per
CSS pixel of drag (default 0.25, so a swipe across the pad turns about 120
degrees), multiplied by the look-sensitivity slider; a negative `m_pitch`
(invert mouse) inverts it too.
Preferences are stored in local browser storage, separate from imported game
assets and saves.

Default mappings reuse existing engine input bindings:

- left virtual stick: `W` / `S` forward and back, `A` / `D` strafe left and right
- right look region: relative mouse-look deltas through a small JS-to-C bridge
- **Atk**: primary attack (`MOUSE1`)
- **Jump**: jump (`SPACE`)
- **Use**: lift/use interaction (`K_GP_LTHUMB`, default `impulse 13`)
- **◀ / ▶**: previous/next weapon (`K_GP_LSHOULDER` / `K_GP_RSHOULDER`)
- phone overlay **Send Esc/Menu**: Escape

The controls use Pointer Events and track each touch by pointer ID, so moving,
looking, and firing can happen at the same time. Held keys/buttons are released
on cancellation, backgrounding, orientation changes, overlay opening, and quit to
avoid stuck movement or fire.

Hardware keyboard, mouse, and physical gamepad support are preserved. On iPad
and desktop, touch controls stay hidden by default unless explicitly enabled.

## Import behavior

Recognized inputs include:

- `pak0.pak`, `pak1.pak`, `pak2.pak`
- `pak3.pak` (mapped to `portals/`)
- loose `progs.dat` / `progs2.dat` (mapped to `data1/`; the demo ships its
  gamecode outside the pak)
- files already inside `data1/`, `portals/`, `hw/`, or `music/`
- `.ogg` music files (loose files default to `data1/music/`)
- a General MIDI SoundFont, `.sf2` (stored as `data1/soundfont.sf2`, whatever it was
  called), for the game's MIDI music. The site ships one, TimGM6mb (~6 MB, GPL-2,
  `soundfont-NOTICE.txt`): `scripts/fetch-soundfont.sh` fetches it at assembly against
  the same pin the Flatpak and the Linux release use, the service worker precaches it,
  and the launcher mounts it at `/usr/share/sounds/sf2/TimGM6mb.sf2`, in memory, where
  the engine looks after `data1/soundfont.sf2`. So MIDI plays out of the box, and an
  imported SoundFont replaces the bundled one. One SoundFont is kept: importing another replaces the first, and in a batch holding
  several the last one listed wins, which the import message names. SF3 is refused, even
  renamed to `.sf2` (the file is read, not just its name), because the web build's
  synth, libTiMidity, cannot decode it; the message says so. The synth starts once, with
  the engine, so a SoundFont imported while the game runs is used after a restart. A
  `.sf2` inside a mod folder is not used: the engine looks for the SoundFont only here.
  GitHub #114.

ZIP imports are extracted entirely client-side in the browser. The importer rejects:

- absolute paths
- `..` traversal
- oversized archives / entries beyond the configured safety limits

Re-importing a file with the same logical path overwrites the previous local copy.

Names are stored the way the engine opens them, because the browser filesystem is
case-sensitive and the engine looks some names up exactly: a game root folder by its
lowercase name (`DATA1/` from a CD copy becomes `data1/`), and a pak directly inside any
gamedir as lowercase `pakN.pak` (a `.PK3` extension becomes `.pk3`). Every other file keeps
its case; the engine finds loose files case-insensitively. Data imported before this rule
(GitHub #100) is renamed once, the next time the launcher loads it, unless a file under
the corrected name already exists, in which case both are left alone.

Mods are imported separately and are *not* mapped into `data1/` — see [Playing
mods](#playing-mods).

## Getting the free demo

When no `data1/pak0.pak` has been imported yet, the launcher shows a **Get the free
demo (13 MB)** button next to the import controls. It downloads Raven's November 1997
three-level Hexen II demo, verifies it, and installs it through the same import path a
hand-picked file takes; the launch button then reads **Start game (demo)**. The button
disappears once any `pak0.pak` is present.

Hexenwail hosts no game data. The button points the browser at a third party exactly as
`scripts/get_demo.sh` does from a shell — see `assets/demo/README.md` for why the project
does not mirror Raven's data itself.

### Where the bytes come from

`web/lib/demo-fetch.js` holds every host-specific value in one `HEXEN2_DEMO_SOURCE`
object. Two sources are tried in order:

1. `./demo/hexen2demo.zip` on the site's own origin, probed with a `HEAD` request.
   Absent from the public Pages deploy; see below.
2. `https://archive.org/cors/hexen2demo_nov1997-linux-x86_64/hexen2demo_nov1997-linux-x86_64.tgz`.
   archive.org's `/cors/` endpoint echoes the requesting `Origin`, which is what makes it
   fetchable from a page at all. SourceForge, the upstream home of the same tarball, sends
   no CORS headers and serves browser user-agents an interstitial.

Gzip is decompressed with `DecompressionStream('gzip')` and the tar is unpacked by a small
parser in the same file; there are no third-party libraries. A browser without
`DecompressionStream` disables the button with an explanatory tooltip — the same constraint
already applies to ZIP import, which needs the later `deflate-raw` format.

### What is verified

Every file the button installs is pinned by size and SHA-256:

| Install path | Bytes | SHA-256 |
|---|---|---|
| `data1/pak0.pak` | 27,750,257 | `0d4aa01a9909771dfa8e5be27db5d6628dc92f1406998c1a89c27d4748aaf151` |
| `data1/progs.dat` | 886,592 | `6981e0076329c95fbf41ff2c62767d4ea02e277eee888323bbe0a1ece4a8f62a` |
| `data1/hexen.rc` | 340 | `fd30dba85635d879f5d72043e8a914c5465ea77068950c38513d95cde21ce339` |
| `data1/default.cfg` | 1,875 | `8199a001d204cf6b0ac20627143b0febc317054ea28ccda548d45418ee250536` |
| `data1/autoexec.cfg` | 1 | `01ba4719c80b6fe911b091a7c05124b64eeece964e09c058ef8f9805daca546b` |
| `data1/maps/demo2.txt` | 572 | `5a07f04b94bce17625e200774d2e414553624bcd38c0971c8085ba957ae8af7a` |
| `data1/maps/demo2.ent` | 55,132 | `7823ecb49d00fde6101412975f8df2a91f4c37232696c3c0c8a3d78340aad35b` |

`pak0.pak` and `progs.dat` are required — the demo `pak0.pak` contains no gamecode, so the
loose `progs.dat` is not optional.

**Upgrading to the full game.** The engine searches loose files above paks, so the demo's
loose `progs.dat` would override the full game's gamecode, and its `default.cfg` and
`hexen.rc` the full game's. Once `data1/pak1.pak` is stored, the launcher deletes each of
the demo's loose files listed above (never `pak0.pak`) whose bytes still match the pinned
SHA-256, after an import and at every startup; a file you edited is kept. The import message
and the runtime log say what was removed (#101). `pak0.pak`'s MD5 (`8e598d82bf53436ed7a0e133aa4b9f09`) is
also the engine's own genuine-demo fingerprint in `engine/h2shared/quakefs.c`.

Nothing else in the archive is installed: the 1997 engine binaries and the bundled docs
tree are ignored. Files are written only after every digest has matched, so a failed
download or a mismatch leaves nothing behind and can simply be retried. The pinned
tarball SHA-256 (`e26e0f2d…`) is advisory: a mismatch is logged, not fatal, because other
packagings of the same demo carry identical game files in a different container.

### Self-hosting the archive

Publish `demo/hexen2demo.zip` beside the launcher and it wins the probe, so the download
never leaves your origin — useful for offline or air-gapped deployments. The ZIP needs a
`data1/` layout (or any layout the normal importer recognizes) and its files must match the
digests above; anything else is rejected. The public Pages deploy does not ship this file
and the service worker never precaches it.

## Playing mods

The **Mods** panel is the browser's version of the command line's `-game`:

```
hexen2 -basedir /path/to/hexen2 -game mymod     # desktop
Import mod folder -> pick "mymod" -> Active mod: mymod -> Start   # launcher
```

**Import mod folder** opens a directory picker. The folder you pick *is* the gamedir: its
name becomes the directory the engine is launched with, and its contents are stored under
that name with their internal structure intact (`mymod/progs.dat`, `mymod/maps/e1m1.bsp`,
`mymod/pak0.pak`, …). Pick the mod's own folder — if a download wraps the mod in an extra
directory, descend into it first, or the wrapper becomes the gamedir instead. (The .zip
import below unwraps for you.)

**Import mod .zip** takes the mod as it was downloaded (GitHub #143). The launcher finds
the mod inside the archive by its anchors -- a `progs.dat`, a pak or pk3, or a content
folder (`maps/`, `sound/`, `models/`, `gfx/`, ...) -- whatever folders wrap it. The mod root
is the shallowest folder an anchor sits in, and its name is the gamedir; when the anchors
are at the top of the archive, the archive's own name is.

| Inside `mymod-v1.zip` | Installed as |
|---|---|
| `MyMod/progs.dat`, `MyMod/maps/...` | `mymod/` |
| `README.txt`, `mymod/pak0.pak` | `mymod/`, with `README.txt` listed as ignored |
| `Download/MyMod/progs.dat` ... | `mymod/` -- wrapper folders fall away |
| `MyMod/maps/*.bsp` only (a map pack) | `mymod/` -- `maps/` is the mod's content, not the mod |
| `progs.dat`, `maps/...` at the top | `mymod-v1/` -- named after the archive |
| `data1/...`, anywhere | refused: base-game content, which **Choose files** imports |
| two mod folders | refused: extract it and import each folder |
| no anchor at all | refused: nothing says where the mod starts |

Folder names are compared without case, as the engine's lookups are. `__MACOSX/`,
`.DS_Store`, `Thumbs.db` and `desktop.ini` are dropped first. From there the files go
through the same type filter and installer as a folder import.

Unlike the base-game importer, nothing here is flattened into `data1/`: that mapper exists
to turn a retail install into the layout the engine expects, and a mod's whole meaning is
that its files sit *above* `data1` in the search path.

### Gamedir names

The folder name is folded down to what the engine accepts as a single path component
(`FS_Gamedir` refuses any name containing `/`, `\`, `:` or `..`): lowercased, anything
outside `a-z 0-9 _ -` replaced with `-`, and truncated to 32 characters. `Keep 2.0!`
becomes `keep-2-0`. `data1`, `portals` and `hw` are refused — the engine ignores `-game`
for all three, so importing one as a mod would create a control that cannot do anything.

### Which files are imported

Mod content is accepted by file type, since a mod's payload is whatever its `progs.dat`
asks for:

`.pak` `.pk3` · `.dat` `.cfg` `.rc` `.lst` `.txt` · `.bsp` `.lit` `.ent` · `.mdl` `.spr` ·
`.lmp` `.wad` `.pcx` `.tga` `.png` `.jpg` `.jpeg` `.dds` `.ktx` ·
`.wav` `.ogg` `.mp3` `.flac` `.opus` `.mid` `.it` `.s3m` `.umx` · `.dem`

Anything else — archives, installers, scripts, `.gip`/`.hsv` savegames — is ignored and
listed under the panel. ZIP archives are not unpacked by the mod importer; extract the mod
first and import the resulting folder.

### Full game only

`-game` requires a registered install. On a demo install the engine fatals at startup with
*"You must have the full version of Hexen II to play modified games"*, so the launcher does
not pass the flag without `data1/pak1.pak`: an imported mod stays selected and listed, the
panel says why it will not load, and the demo still launches unmodded. Should the engine
refuse a gamedir for any other reason, its own message is what the runtime log shows.

Passing `-game` also folds `portals/` into the search path below the mod, because mods
commonly depend on mission pack models. With no mission pack installed the engine prints
`Missing or invalid mission pack installation` once and continues — that line is expected,
not a failed launch.

### The mission pack

Launching Portal of Praevus *itself* is a different flag, `-portals`; `-game portals` does
nothing. Once `portals/pak3.pak` is imported, or a `portals/*.pk3` such as the
`000-pak3.pk3` that `tools/pak2pk3.py` writes, the panel's dropdown offers **Portal of
Praevus (mission pack)** above the imported mods, and choosing it launches with
`-portals`. The choice is remembered like a mod. It is gated the same way: the engine
fatals with *"Portal of Praevus requires registered version of Hexen II"* on a demo
install, so without `data1/pak1.pak` the panel says so and the base game launches instead.
It is not a mod, so **Remove** never offers to delete it; "Clear imported data" does.
Whether the file really is the mission pack is the engine's call: a wrong `pak3.pak`
prints `Missing or invalid mission pack installation` and the base game runs.

### Removing a mod

**Remove** deletes the selected gamedir from both the runtime filesystem and persistent
storage, **including any save games stored under it**. Nothing else is touched; "Clear
imported data & saves" remains the way to remove everything at once.

### Mods and saves

Save bundles follow the gamedir. With `-game mymod` the engine writes to
`/persistent/mymod/s0/…`, and the exporter, the manifest and the importer all accept an
imported gamedir alongside `data1`, `portals` and `hw` — with the same allowlist shape, so
a bundle can still only address `<gamedir>/s<N>/`. Importing a bundle whose gamedir is not
installed here warns before it commits: the files land, but nothing loads them until the
mod is imported too.

## Save game persistence

Local save games are just as important to keep offline as the imported PAK/OGG assets, so the
launcher treats the whole runtime data directory (`/persistent`, mounted at the engine's
`-basedir`) as a single persisted tree — not only the files you explicitly imported:

- the engine writes save games (`.hsv`, `clients.gip`, etc.) under the same `data1/`
  tree as the imported PAK files, via its normal `save`/`load` console commands — or
  under `<gamedir>/` when a mod is active, since `-game` moves the userdir with it
- the launcher periodically diffs the in-memory runtime filesystem against persistent
  browser storage (every ~10 seconds during play) and writes back anything new or changed,
  including save games created since the last sync
- an additional sync is forced when the tab is hidden/backgrounded (`visibilitychange`),
  when the page is about to be unloaded or bfcache-frozen (`pagehide`, `beforeunload`,
  `freeze`), and immediately after any asset import
- on the next launch (online or fully offline), the persisted tree — imported assets and
  save games alike — is restored into the runtime filesystem before `main()` is called, so
  saved games survive reloads, app restarts, and offline play sessions
- **"Clear imported data & saves"** intentionally clears the entire persisted tree, including
  save games, since they share the same storage; the in-app confirmation dialog says so
  explicitly before it destroys anything

Caveats:

- if the tab/app is killed abruptly (e.g. the OS force-quits it under memory pressure)
  before a sync completes, save-game writes since the last sync point could be lost — quit
  normally (switch away or close the tab) rather than force-killing when possible
- browser storage eviction under storage pressure (see below) can still remove save games
  along with everything else; requesting persistent storage via the Storage panel reduces
  but does not eliminate this risk

## Portable save bundles

The launcher’s **Saves & Backup** section can move save games between devices without
an account, upload, cloud service, or backend:

1. After saving, return to the launcher and choose **Export saves**. The launcher first
   completes its runtime-to-browser-storage sync.
2. Use the iPadOS Share sheet to save the dated `.hexenwail-save.zip` file to **Files** or
   **iCloud Drive** (desktop browsers download the same file).
3. On the other device, import your legally acquired matching game data first, then choose
   **Import saves** and select the bundle from Files/iCloud Drive.
4. Review the date, game directories, file count, size, and any compatibility warning,
   then confirm the import. Reload before loading an imported save if the engine is already
   running.

Bundles are ordinary ZIP files with a versioned `hexenwail-save.json` manifest and save
files under `saves/data1/`, `saves/portals/`, or `saves/hw/`. They contain only recognized
engine save-slot files (such as `s0/info.dat` and `.gip` state), never PAKs, OGG music,
runtime binaries, caches, or other imported commercial game data. The manifest records
file SHA-256 hashes and sizes and records local PAK paths, sizes, and hashes for comparison
only; it does not embed PAKs.

Choose **Merge saves** to add the bundle's save slots: a slot the device does not have is
added, a slot it has (`data1/s0/`, `mymod/ms2/`, ...) is replaced whole, and slots the
bundle does not carry are kept. This is the mode for moving saves to a new device. (It used
to replace only paths the device already had, so a new slot was skipped; #153.) Choose
**Replace saves** to make the device's saves exactly the bundle's, deleting every other
recognized save file. Neither mode deletes PAKs,
music, or other assets. The importer verifies the manifest, ZIP safety limits, paths,
duplicates, file sizes, and SHA-256 hashes before writing anything. It rejects unsupported
future formats and unsafe, unexpected, or undeclared ZIP entries. If persistent storage
cannot complete a write, affected save files are restored from a local rollback snapshot.

Compatibility warnings mean that required base-game or expansion PAKs are absent or differ
from the exporting device. They do not put commercial data in the bundle: import matching
legal assets separately. A bundle can be exported and imported entirely offline; browser
storage and iCloud Drive/Files behavior remain subject to their own available space and
sync timing. Because abrupt app termination can interrupt the normal ten-second save sync,
export from the launcher after switching away from play rather than relying on a force-quit
to preserve the most recent save.

## Offline readiness

The service worker caches the launcher shell and WASM runtime files. Imported user assets live separately in OPFS / IndexedDB and are not part of the service worker cache.

The cache name is versioned per deployment: `web/sw.js` ships the placeholder
`__HEXENWAIL_BUILD_VERSION__`, and `scripts/wasm-assemble-artifact.sh`
substitutes the commit SHA when it assembles `dist/`. Activation deletes every
older `hexenwail-pwa-` cache, so a deploy cannot be served a mix of old and new
shell files. `scripts/wasm-validate-artifact.sh` fails the build if the
placeholder survives into the artifact.

Practical ways to confirm readiness:

- the in-app offline status text reports when the service worker has taken control
- reload once after installation/import
- then test in airplane mode
- on macOS, Safari Web Inspector can also verify the service worker and storage state remotely from an attached iPad

## Browser / iPadOS limitations

- **Pointer Lock:** not currently available on iPadOS Safari, so true desktop-style mouselook is limited there
- **Phone look:** iPhone/iOS Safari also lacks Pointer Lock; phone mode feeds relative drag deltas through an explicit engine bridge instead of relying on browser mouse capture
- **Display mode:** installed iPadOS PWAs use `standalone`; this is effectively edge-to-edge but not true unrestricted fullscreen
- **Restart after Quit:** after the engine's normal Quit, the page returns to the launcher but reloads before starting a new game because the same WebAssembly runtime is not assumed to be restartable
- **Storage persistence:** `navigator.storage.persist()` is requested, but Safari can still evict data under storage pressure
- **Renderer feature gap vs desktop:** WebGL2 / ES 3.0 has no SSBOs, so `r_alias_gpu` remains disabled in WASM builds
- **Import size limits:** large ZIP archives can still hit memory/storage constraints on tablets
- **Audio feature parity:** the documented WASM build path currently disables Vorbis and ALSA-specific paths; browser audio parity still needs broader runtime validation

## Troubleshooting

### Launcher says “running” but the canvas stays black

Use the **Runtime log** card in the launcher. It keeps the latest engine startup
status plus stdout and stderr in the page, including failures that would otherwise
only be visible in browser developer tools.

### “Unable to find a proper Hexen II installation”

The engine did not recognize the data you imported as any Hexen II edition.
Import a complete set for the edition you own:

- full game: `data1/pak0.pak` **and** `data1/pak1.pak`. A registered `pak0.pak`
  on its own is not a playable subset and stops with exactly this message.
- Nov 1997 demo: its `data1/pak0.pak` plus the loose `data1/progs.dat` that
  ships beside it.

### Service worker updates seem stuck

The launcher checks for an update whenever it opens and whenever it returns to
the foreground (`pageshow` and `visibilitychange`), which is what an installed
iOS PWA does instead of a page load. When a new worker takes control while the
launcher is idle the page reloads itself; if the engine is running, the offline
status text reports that the update installs on the next exit to the launcher.

If it still looks stale, exit to the launcher while online and background/restore
the app once. Imported game data and saves are outside the service worker cache
and are never affected by a shell update.

### Browser storage problems

Use **Clear imported data** in the launcher, then re-import the assets. If Safari has evicted storage, you will need to import again.

### ZIP import failed

The archive may contain unsupported paths, exceed the configured resource caps, or contain formats outside the recognized Hexen II layout.

### The demo download failed

The status line names the reason. A network or CORS error means archive.org was
unreachable from this browser; a verification failure means the bytes that arrived were
not the Nov 1997 demo, and nothing was written either way — press the button again. If the
button is disabled with a tooltip about `DecompressionStream`, the browser is too old for
either the demo download or ZIP import; import `pak0.pak` as a loose file instead.

### Mouse capture is incomplete on iPad/iPhone

That is expected today. Pointer Lock is the main blocker on iPadOS Safari. External keyboards, mice, and physical controllers remain supported; iPhone phone mode adds explicit touch controls for movement, looking, attack, jump, use, weapon switching, and menu access.
