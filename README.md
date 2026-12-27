[![Download](https://img.shields.io/github/v/release/hexenwail/hexenwail?display_name=release&style=for-the-badge&label=Download)](https://github.com/hexenwail/hexenwail/releases/latest)
[![Roadmap](https://img.shields.io/badge/Roadmap-View%20%26%20vote-753858?style=for-the-badge)](https://github.com/orgs/hexenwail/projects/1)

# Hexen II: Hexenwail

![Screenshot](docs/screenshot1.png)
*New worlds await!* ([Wheel of Karma](https://www.moddb.com/mods/wheel-of-karma-a-tulku-odyssey), by Inky)

## [Latest Release](https://github.com/hexenwail/hexenwail/releases) | [Report a Bug](https://github.com/hexenwail/hexenwail/issues/new/choose) | [Roadmap](https://github.com/orgs/hexenwail/projects/1)

Browse [feature ideas ranked by votes](https://github.com/orgs/hexenwail/projects/1/views/10) and vote with a thumbs-up on the original issue, or [suggest a feature](https://github.com/hexenwail/hexenwail/issues/new?template=05_feature_request.yml).

The [development dashboard](https://hexenwail.github.io/development/) collects nightly builds, PR previews, compatibility checks and recent changes. [Ask a question or share a mod](https://github.com/hexenwail/hexenwail/discussions), or [make your first contribution](CONTRIBUTING.md#first-contribution).

Just as [Ironwail](https://github.com/andrei-drexler/ironwail) took sezero's [QuakeSpasm](https://github.com/sezero/quakespasm) and modernized its renderer, Hexenwail does the same for Hexen II.

Raven Software released the Hexen II source code in 2000. [Hammer of Thyrion](http://uhexen2.sourceforge.net/) (2004–2018) by O. Sezer became the definitive cross-platform engine. [uHexen2](https://github.com/sezero/uhexen2) continued the work with graphical enhancements and mod support — notably Shanjaq and Inky's contributions. Hexenwail (2025) began when [Storm over Thyrion](https://www.moddb.com/mods/storm-over-thyrion) shipped without a buildable Linux client, and grew into a full GL 4.3 modernization.

For the base game with **Bundled** gamecode, put your retail v1.11 `pak0.pak` and `pak1.pak` in `data1/`. To use original gamecode or a build without the bundle, copy the **entire `data1` folder** from your [GOG](https://www.gog.com/en/game/hexen_ii), [Steam](https://store.steampowered.com/app/9060/HeXen_II/) or disc installation. If the destination already has a `data1` folder, copy the **contents** into it, not a second `data1` folder.

If the game or mod supplies `hexen.rc`, that script controls startup. Otherwise the client runs `default.cfg`, `config.cfg`, `autoexec.cfg` and then any `+` commands from the command line.

Raven's free three-level 1997 demo also runs: `scripts/get_demo.sh` (or `nix run .#get-demo`) downloads and verifies it for a native build, and the web launcher offers it on first run.

For **Portal of Praevus** with Bundled gamecode, put `pak3.pak` or a PK3 repack of its contents in `portals/` alongside `data1/`. Launch with `-portals` or select the expansion in Mods. Keep the complete expansion folder for original gamecode. Portal of Praevus is auto-included with `-game modname` / `-mod modname` (use `-noportals` to opt out). It shares the base game's `data1/config.cfg`; mods keep their own.

**Music from your CDs:** Put Hexen II rips in `data1/music/` and Portal of Praevus rips in `portals/music/`. Use the [track rename tables and setup guide](docs/README.music) — track 3 is `casa2` on the original Hexen II CD but `tulku1` on the mission pack CD. In **Options → Sound**, select **ALL CODECS** and turn up **Music Volume**. To play the mission pack, select **Portal of Praevus** in **Mods** or start with `-portals`.

### Just want to try it?

**[Play it in your browser](https://hexenwail.github.io/hexenwail/)** — nothing to install. The page fetches Raven's free November 1997 three-level demo (13 MB, from archive.org) on your first visit and drops you at the start prompt; add your own `data1` (the **files** button, or drop it on the page) for the full game. It keeps working offline after the first load and installs to the home screen on iOS and Android.

For the native demo, unpack the release in a separate directory without retail data. **Windows:** download the [demo archive](https://sourceforge.net/projects/uhexen2/files/Hexen2Demo-Nov.1997/hexen2demo_nov1997-linux-i586.tgz/download), check its [SHA-256](assets/demo/README.md), and extract only `hexen2demo_nov1997/data1` beside `hexenwail.exe`. The data works on Windows despite the archive's Linux filename.

| | |
|---|---|
| Linux | `./get_demo.sh` |
| Flatpak | launch it — you'll be offered the download when no game data is found |
| Nix | `nix run .#get-demo -- /path/to/hexenwail` |

In a source checkout the Linux helper is `scripts/get_demo.sh`, and `nix build .#demodata` is the declarative equivalent — it puts a hash-verified `data1` in the Nix store, playable with `nix run . -- -basedir ./result/share/hexenwail`.

The automated installers verify the archive against a known SHA-256 and refuse to mix the demo with an existing `data1/pak0.pak` or `data1/000-pak0.pk3`. We don't host or relicense that data — see [assets/demo/README.md](assets/demo/README.md) for its provenance and terms.

The demo covers the first three levels; copying `data1` from a GOG, Steam or disc installation over it unlocks the full game.

See [USAGE.md](USAGE.md) for external textures, Steam Deck setup, and mod configuration.

## Which version should I use?

**Lineage:** Hexen II by Raven Software, published by id Software *(1997)* → engine source open-sourced under the GPL *(2000)* → Anvil of Thyrion Linux port (Dan Olson & Clément Bourdarias) → Hammer of Thyrion / uHexen2 (O. Sezer, *2004*–2018; final release 1.5.9 on *2018-06-06*) → Shanjaq's additions → Hexenwail *(2026)*

There are three living branches of the Hexen II engine, depending on what you want to play:

- **Vanilla & upstream maintenance** — [Hammer of Thyrion / uHexen2](https://github.com/sezero/uhexen2), sezero's `main` branch. The reference cross-platform engine: the most faithful to the original release and the best base for general play and ongoing portability work.
- **Classic community mods (Shanjaq era)** — [Shanjaq's fork](https://github.com/shanjaq/uhexen2) through its final `uhexen2-r6303.zip` build. This is the engine many mods in the active [Hexen II Discord community](https://discord.gg/nC848XavDQ) were built and tested against, so it remains the safest choice for that catalog of content.
- **Steam Deck & modern systems** — Hexenwail (this project). A GL 4.3 / SDL3 modernization with gamepad support, render scaling, display presets, and Flatpak packaging, aimed at current hardware while staying mod-compatible.

## Platforms

| Platform | Renderer | Packaging | Status |
|----------|----------|-----------|--------|
| 64-bit Linux / SDL3 | OpenGL 4.3 (default); Vulkan (experimental) | Nix, Flatpak, AppImage, ZIP | Supported |
| 64-bit Windows / SDL3 | OpenGL 4.3 (default); Vulkan or Direct3D 12 (experimental) | ZIP (cross-compiled from Nix) | Supported |
| Intel macOS / SDL3 | Metal (SDL_GPU) | No release package | [CI builds the client](.github/workflows/macos.yml) but does not run it. [Port status (#32)](https://github.com/hexenwail/hexenwail/issues/32) |
| Web / WASM (Emscripten) | WebGL2, or the classic 8bpp software rasterizer | PWA, deployed to GitHub Pages | Supported — [play it in a browser](https://hexenwail.github.io/hexenwail/) |
| 64-bit Linux / SDL3, GLES tier | OpenGL ES 3.0 (the WebGL2 path, natively) | Nix (`.#gles`), built in CI | Build from source |
| Dedicated servers | — | Nix: `.#h2ded` (Hexen II), `.#hwsv` (HexenWorld), `.#h2ded-win64` | Supported |

The Linux ZIP and AppImage target **glibc 2.41 or newer** (Debian 13) and need desktop libraries for X11 or Wayland, OpenGL and audio. On Debian, install `libopengl0` if `libOpenGL.so.0` is missing. The 0.8.1.3 downloads require glibc 2.43. If your distribution has an older glibc, use the Flatpak rather than replacing system libraries.

The AppImage is one file: `chmod +x` it and put it in your Hexen II folder (beside `data1/`), or keep `data1/` in your user directory. An existing `~/.hexen2/` takes precedence. Otherwise the directory is `$XDG_DATA_HOME/hexen2/`, normally `~/.local/share/hexen2/`. `--get-demo` installs the free demo there. `nix build .#appimage` builds the AppImage.

The AppImage and Flatpak also recognize `data1/000-pak0.pk3` from [pak2pk3.py](tools/pak2pk3.py). Keep the converter's filenames and the rest of your game files together.

With Nix, `nix run github:hexenwail/hexenwail` runs on any x86_64 Linux, NixOS or not, from inside your Hexen II folder (or pass `-basedir`). The package brings its own Mesa graphics driver, from the same nixpkgs it was built with, so it does not depend on the driver your system has installed or on how old that driver is. It prints one line saying which driver it picked. Intel, AMD and other Mesa-supported GPUs need nothing else. On NixOS, an NVIDIA proprietary driver is tried first and used if it loads. On other distros, NVIDIA's driver needs [nixGL](https://github.com/nix-community/nixGL), e.g. `nixGLNvidia hexenwail`: whichever API nixGL sets up (GL or Vulkan) is left to it, and the other still gets the bundled Mesa. `HEXENWAIL_HOST_GL=1` makes it use your system's driver for both, for example for a GPU newer than the bundled Mesa supports. Tags up to and including 0.8.0-beta.r36 predate this. On a NixOS host updated past their nixpkgs (r35 and earlier already are) they stop with `Could not get EGL display`. On a flake-based NixOS, run them with `--override-input nixpkgs nixpkgs`, which builds them against your system's nixpkgs.

On Windows, run `hexenwail.exe`. You can extract the ZIP into an existing Hexen II directory without replacing vanilla `glh2.exe`; keep the bundled DLLs and `gamecode/` beside `hexenwail.exe`.

Planned:

| Platform | Renderer | Status |
|----------|----------|--------|
| Flathub listing | OpenGL 4.3 | Not started |
| Android (native SDL3 APK) | GLES3 | [Planned (#157)](https://github.com/hexenwail/hexenwail/issues/157); no APK yet. On Android, [play in the browser](https://hexenwail.github.io/hexenwail/) or [install the web app to the home screen](docs/PWA.md#mobile-installation). |

## Features

### Rendering
- Full GLSL 4.30 core pipeline — zero immediate mode, zero fixed-function
- Reversed-Z depth buffer via `ARB_clip_control` (`gl_reversed_z`) for precision at distance
- Lightmap atlas, batched world draws, hardware-instanced alias models
- Unified-shader brush entity batched dispatch (`r_brush_inst`, default on) — same compiled program as world surfaces so within-shader `invariant gl_Position` covers coplanar joins
- MSAA, FXAA, anisotropic filtering
- Dynamic lights stop at the wall they stand against (`r_dlight_occlusion`, default 2 on desktop and 1 on WebGL2 and the software renderer; 0 is vanilla, which lit both sides of every face): a light behind a face's plane no longer lights it, on every renderer. On the CPU light path (GLES/WebGL2, the software renderer, `r_lightclusters 0`) a light also no longer lights a face or a model it cannot see past a wall (`r_dlightvis_dump` shows what each light sees). On desktop with `r_lightclusters 1`, `r_dlight_occlusion 2` adds cube shadow maps for the nearest lights, per pixel on the world and on models (`r_shadowinfo` lists them and `r_shadow_debug 1` unwraps one on screen). Clean uses 16 lights, 128-texel maps and hardware PCF, redrawing up to four maps per frame. Clean and higher let models cast shadows too (Quake MDL, MD3 and MD5 meshes; a model never shadows the light it carries). Options > Display > Misc > DLight Occlusion switches Off / Walls / Shadows.
- Entity contact occlusion (`r_ssao` 1-3, off by default): vkQuake's XeGTAO port, darkening the world only where a monster, item or door stands on it, since the world's own corners are already in its lightmaps
- Depth of field (`r_dof 1`, off by default; desktop OpenGL only, inert on WebGL2 and under `-gpu`): `r_dof_focus` is the focus distance in world units, 0 (the default) focusing on whatever is under the crosshair and easing there over about a tenth of a second; `r_dof_range` (512) is how many units either side of the focus the blur takes to reach full; `r_dof_strength` (1, up to 4) scales the full blur's radius, 1% of the view height at 1. The weapon in your hands stays sharp
- Render scale (25–100%), retro dithering mode
- Display presets: Crunchy / Retro / Authentic / Faithful / Clean / Modern / Ultra. **Clean** is the first-run default on GL and WebGL2, with sharp textures, model reflections and smooth animation. Existing configurations are preserved. Modern adds trilinear filtering, refraction, offset mapping, soft particles, coronas, bloom and surface effects. Ultra adds high-quality reflections, relief mapping and HDR with auto exposure. On desktop, Modern uses low contact occlusion and Ultra uses medium. Motion blur, depth of field and display mode are independent.
- Brightness/contrast via post-process shader
- HDR tonemap with exposure slider
- Scrolling two-layer sky (configurable speed) and skybox support
- Shader-based fog, underwater color tint, underwater warp, underwater caustics (`r_caustics`), motion blur
- Fence textures, water tint options, glow effects with fog attenuation
- Per-entity alpha (ENTALPHA), translucent brush entities, world lightmap overbright (`gl_overbright`), model overbright (`gl_overbright_models`: 0 vanilla clamp, 1 unclamped, 2 doubled to match the world's range), fullbright skins
- Correct index-0 transparency for all model skins (fixes black backgrounds on projectiles, weapons, items)
- MD3 model format support (Quake 3 models with GPU-compressed vertex decoding)
- External texture overrides for BSP textures, skies, model skins, sprite frames, particles, fonts and HUD graphics (DDS/KTX/PNG/TGA/JPG/PCX), with per-map override directories, `_glow`/`_luma` sidecars, and block-compressed (BC1–BC7) sources that cut HD-pack VRAM by 4–8x; jsHexen2 texture packs load without renaming (see [USAGE.md](USAGE.md#jshexen2-texture-packs))
- jsHexen2 `TextEff/` effect maps from those packs: animated caustics (`r_caustics_texture`, on when the files exist), detail texture (`r_detail`), image crosshairs (`crosshair_image`), blood-splatter screen (`r_bloodscreen`), shiny and rusty surfaces (`r_shiny`, `r_rusty`) and chrome models (`r_chrome`); all but the caustics off by default, jsHexen2's own cvar names accepted as aliases, `r_texteff` lists what loaded
- Physics/render decoupling with entity and lightstyle interpolation; pose-driven alias animation lerp (`r_lerpmodels`, `r_lerp_viewmodel`)
- FOV slider, FPS limiter, HUD modes (Full/Mini/Off/Clean)
- HUD / menu / crosshair / console scale sliders (auto by framebuffer height)
- Console alpha + brightness sliders
- Yellow highlight text (`scr_conchars_yellow`, off by default; Options > Display > Text Color): Inky's yellow redraw of the red highlight font used by menus and the console, easier to read than the red. Switches live on every renderer. Only glyphs that match the stock red are replaced, so a mod that ships its own font keeps it

<table>
<tr>
<td width="50%"><img src="docs/gloverbright.png" alt="Overbright world lighting with software colormap emulation" width="100%"></td>
<td width="50%"><img src="docs/softwarecomparison.png" alt="The same corridor with software emulation off" width="100%"></td>
</tr>
<tr>
<td align="center"><em>Overbright world lighting (<code>gl_overbright</code>, default on) under software colormap emulation (<code>r_softemu 3</code>) — lightmaps are built one bit dimmer and doubled back in the shader, so brightly lit surfaces keep their color instead of clipping to white.</em></td>
<td align="center"><em>The same corridor (captured from the web version in a Google Chrome tab) with emulation off (<code>r_softemu 0</code>) — filtered textures and unquantized lighting, the same overbright range without the 8-bit palette and point sampling.</em></td>
</tr>
</table>

In **Options > Display**, a `*` beside a changed value means it has not taken effect yet. Highlight the row for the next step: **Apply Changes** restarts video in place, **next map load** rebuilds map data, and changing **Renderer** requires quitting and reopening the game. Live settings do not need Apply.

### SDL_GPU renderer (opt-in, experimental)
OpenGL stays the default. The Linux and Windows clients also carry a second backend on SDL_GPU, started with `-gpu` on the command line or with Options > Display > Rendering > Renderer (`r_renderer`, takes effect at the next start). The choice belongs to the machine, not the mod: it is saved in `renderer.cfg` at the root of the user directory and every game and mod starts with it, whatever its own `config.cfg` says:
- Vulkan on Linux and Windows; Direct3D 12 on Windows (picked in the menu, or tried when Vulkan cannot start). A macOS build exists in CI only: it has no OpenGL and draws through Metal.
- `r_renderer auto` (the menu's "Auto") prefers SDL_GPU where it can: at startup it opens a Vulkan device and checks that it gives the engine everything OpenGL 4.3 would (textures to 16384, a depth-stencil format it can sample, filtered shadow maps, blending into the HDR and OIT float targets, the compute storage formats, 4x MSAA). It starts on Vulkan if the device passes and on OpenGL if not; `renderer_status` prints which, and why. Software Vulkan drivers (lavapipe, SwiftShader) count as not passing. `-gpu` and an explicit `r_renderer` value always win over it. The web builds have no SDL_GPU, so auto is not offered there.
- On Linux and Windows, if SDL_GPU cannot start, the client tries OpenGL unless OpenGL already failed. To select OpenGL after repeated runtime failures, restart without `-gpu` and set `+r_renderer opengl` if the menu selected an SDL_GPU driver or Auto.
- The macOS client has no OpenGL fallback. If Metal cannot start or reports repeated frame failures, relaunch with `-condebug` to capture the device error in `qconsole.log`. Include that error in your [macOS report (#32)](https://github.com/hexenwail/hexenwail/issues/32); changing `r_renderer` cannot select another backend.
- Not at parity yet: on a real GPU it is still slower than OpenGL, and Direct3D 12 (tested under Wine only) and Metal have not been run on native hardware. Status and known gaps: [docs/SDL_GPU_PLAN.md](docs/SDL_GPU_PLAN.md).

### Input
- WASD + mouselook (Modern) or the game's shipped keys (Classic), Space to jump, Shift to run/walk, Mouse1 to attack and the wheel to change weapons. Options → Game → Key Layout chooses the default; Options → Reset to Defaults applies it without changing your selected class.
- Scancode-based bindings (works on AZERTY, Dvorak, etc.)
- Mouse-driven menus with hover, click, and scroll wheel
- Key bindings menu with type-to-search (includes weapon impulses)
- Live substring filter in Display/Rendering/Graphics/Game option submenus
- Xbox/PlayStation/Nintendo gamepad with circular deadzone, power-curve easing, rumble, hot-plug
- Always-run, raw mouse input, configurable pitch clamp, smooth-mouse filter (`m_filter`)

### Mod support
- Protocol support (18/19/20/21), auto-detection and upgrade between 19–21
- Case-insensitive file lookups
- Runs [Wheel of Karma](https://www.moddb.com/mods/wheel-of-karma-a-tulku-odyssey) and [Storm over Thyrion](https://www.moddb.com/mods/storm-over-thyrion) out of the box
- [PimpModel](http://earthday.free.fr/Inkys-Hexen-II-Mapping-Corner/mapping-tricks-pimp.html) entity overrides
- Extended QuakeC builtins (`SOLID_GHOST`, entity alpha)
- Up to 32000 entities in Hexen II (`max_edicts`, default 16384, applied at the next map load), 2048 sound channels
- **Mods → Local packages** lists installed content from both the game and user directories. Press **Enter** to play a single mod, or choose **Hexen II** or **Portal of Praevus** to unload mods without deleting them. On either campaign, **Left/Right** previews its gamecode sources. **Enter** applies the choice for the next new game; leaving without applying keeps your settings. A mod's own gamecode takes precedence.
  - **Tab** adds or removes a mod from the current stack. Numbers show mount order: the last mod wins file conflicts and owns saves and config. **Enter** applies the stack; **Esc** leaves without applying it (clear search first). An empty stack returns to Hexen II.
  - **Left/Right** on a mod toggles optional Portals data. Mod authors can put one line in `<mod>/hexenwail.package`: `portals required`, `portals forbidden` or `portals optional` (default). The user directory's file takes precedence. The menu refuses invalid declarations, conflicting requirements and missing required expansion data before switching. Either the original `portals/pak3.pak` or a matching PK3 repack works. Console and command-line mounts remain manual.
- Per-liquid alpha (`r_wateralpha`, `r_lavaalpha`, `r_slimealpha`, `r_telealpha`) + `r_turbalpha` catch-all for custom-named mod liquids
- Maps compiled with ericw-tools `-litwater` can shade water, lava and slime with the surrounding light. If lava looks too dark, `r_litwater 0` restores full brightness for all liquids without changing their transparency. The default is `1`.
- TrueLightning (`cl_truelightning`)
- Ships its own rebuilt `progs.dat`/`progs2.dat`/`portals/progs.dat` beside the executable and prefers it to your Hexen II install's copy — nothing is copied or overwritten on either platform, and a mod's own `progs.dat` (or anything you place in your user directory: `~/.local/share/hexen2`, or `~/.hexen2` if you already have one) always wins over ours. **Options → Game → Gamecode from** picks the source by *place*: `Bundled`, `Loose` (your install's own gamedir) or `Pak` (the pak copy specifically, offered when a loose file is shadowing it), plus `jsHexen2`: [jsHexen2-progs](https://github.com/KoMiKoZa/jsHexen2-progs) built unmodified, which plays both campaigns through `-portals` and falls back to `Bundled` without Portal of Praevus (see [USAGE.md](USAGE.md)). **Options → Game → jsHexen2 Progs** sets jsHexen2's optional redesigns (the `jsp_*` switches), which our gamecode reads too, with a Classic / Full / Custom preset; a switch is offered only when the loaded gamecode defines it (see [USAGE.md](USAGE.md#jshexen2-progs-switches)). `-vanillaprogs` outranks all of them and opts back out to Raven's 1997 gamecode. The console names both the file and whose code it turned out to be at every map load. See `gamecode/README.txt`.
- Your own missiles are drawn leaving the weapon's muzzle, not your eye: **Options → Game → Shots From** (`cl_muzzle`, default on). Client-side and cosmetic only, so aim and hits stay stock and it works with any gamecode. In HexenWorld it is opt-in with `cl_muzzle_hw 1` (**Options → Game → HW Shots From**) and covers every shot that leaves the gun. See [USAGE.md](USAGE.md#shots-from-the-weapon)
- Key Setup follows the player: Hexen II inventory (E to use, Q/R to cycle), Quake weapons 1–8 and Tab scoreboard, or Storm over Thyrion's E Use, Mouse2 alt fire, Alt sneak, Tab map and F inventory use. Mods can add or relabel actions with `bindlist.lst`.
- Loads Quake (id1) BSP29 / BSP2 maps as a proof of concept: the map draws and the player collides with it, under Hexen II gamecode. Quake textures go through Hexen II's palette, Quake entities with no Hexen II spawn function are dropped, and every clip hull but the point one is the player's. A Quake player start sits 24 units higher for Hexen II's player (Quake's origin is the box centre, Hexen II's the feet), so a start under a low ceiling is unstuck to the map origin. Quake gameplay is out of scope ([#169](https://github.com/hexenwail/hexenwail/issues/169))

### Mod showcase

<table>
<tr>
<td width="25%"><a href="https://www.moddb.com/mods/wheel-of-karma-a-tulku-odyssey"><img src="docs/WheelofKarma.png" alt="Wheel of Karma" width="100%"></a></td>
<td width="25%"><a href="https://www.moddb.com/mods/storm-over-thyrion"><img src="docs/stormoverthyrion.png" alt="Storm over Thyrion" width="100%"></a></td>
<td width="25%"><a href="https://www.moddb.com/mods/hexen-ii-shadows-of-chaos"><img src="docs/shadowofchaos.png" alt="Shadows of Chaos" width="100%"></a></td>
<td width="25%"><a href="https://www.moddb.com/mods/game-of-tomes"><img src="docs/gameoftomes.png" alt="Game of Tomes" width="100%"></a></td>
</tr>
</table>

### Audio
- Ogg Vorbis, Opus, MP3, FLAC and WAV music. ALL CODECS tries the map's song name (including the original MIDI) before its numbered track; CD ONLY tries the track first, then the name.
- Optional [FFmpeg music build](docs/README.music) for AAC (`.m4a` or `.aac`), AC-3 and WMA. Not required for the standard formats.
- Tracker music via libxmp (MOD/S3M/XM/IT) and UMX containers
- MIDI via FluidSynth (Linux) or native Windows MIDI, with soundfont auto-detection; libTiMidity plays the same soundfont as a fallback wherever FluidSynth isn't found
- Per-mod music subdirs (`<gamedir>/music/<author>/`)
- `bgm_remap NN <name>` — map a CD track number to a named music file
- Underwater audio low-pass (`snd_waterfx`)
- 2048 sound channels, 44.1 kHz default

### Custom music for mappers
Two ways to attach music to a custom map:

1. **Named music (recommended)** — set worldspawn keys in your BSP:
   ```
   "MIDI" "arena"
   "CD"   "10"          // numeric fallback for engines without MIDI-key support
   ```
   Ship `<gamedir>/music/arena.ogg` (or `.opus`/`.mp3`/`.flac`/`.wav`), or `<gamedir>/midi/arena.mid` for MIDI.
   `<gamedir>/music/<subdir>/arena.ogg` also works, so authors can keep their
   tracks in separate folders.

2. **Numeric track + remap** — instead of `music/track18.ogg`, point CD
   track 18 at a named song with `bgm_remap 18 myambient` in the console
   or `autoexec.cfg`. This replaces the numbered track, not a song that
   already plays by name under ALL CODECS. Use `bgm_remap list` to see
   active remaps and `bgm_remap 18 -` to clear one.

### Skybox and fog for mappers
Use the underscore-prefixed worldspawn keys; your progs doesn't have to declare
them:

```
"_sky"    "grimmnight_"      // loads gfx/env/grimmnight_{rt,bk,lf,ft,up,dn}
"_skyfog" "0.5"
"_fog"    "0.037 0.08 0.07 0.18"   // density r g b
```

The unprefixed `sky`, `skyname` (Half-Life), `qlsky` (Quake Lives), `skyfog`
and `fog` spellings are also accepted. `sky <name>` works from the console.

### MapSearch — entity search for mappers
[`mapsearch`](utils/mapsearch/README) searches `.map` sources for entities by
classname, property name and value. It is [Inky](http://earthday.free.fr/Inkys-Hexen-II-Mapping-Corner/)'s
design, used with his permission and under his name; see his site for the
original and a Windows build. Build ours with `nix build .#utils`. It reads
`.map` text, so decompile a `.bsp` first with `utils/bsp2map`.

### Platform
- SDL3 on Linux and Windows
- CMake build, Nix flake (reproducible builds + Windows cross-compilation), Flatpak
- GitHub Actions CI with smoke tests, shellcheck, and Nix caching
- One-command releases
- HiDPI, GL_KHR_debug diagnostics, console log to disk

## Building

See [docs/COMPILE](docs/COMPILE) for full instructions.

**Quick start (any Linux):**
```bash
cd engine && mkdir build && cd build
cmake .. && make -j$(nproc)
```

**Requirements:** OpenGL 4.3 (2012+), SDL3, Rust 1.82+ (cargo; part of the engine is Rust, linked into every build), libvorbis, libogg, libopus, opusfile, libxmp, glslang (for the SDL_GPU backend; or configure `-DUSE_SDL_GPU=OFF`), ALSA (optional), FluidSynth (optional)

**Nix:**
```bash
nix build              # NixOS
nix build .#ffmpeg-music  # NixOS with extra music formats
nix build .#linux-fhs  # Portable Linux binary
nix build .#win64      # Windows 64-bit (cross-compiled)
nix build .#gles       # Desktop client on the GLES 3 tier (the WebGL2 render path)
nix build .#h2ded      # Hexen II dedicated server (.#h2ded-win64 for Windows)
nix build .#hwsv       # HexenWorld dedicated server
nix build .#release    # All platforms
```

### Web / iPadOS PWA

A GitHub-Pages-deployable WebAssembly/PWA shell lives under [`web/`](web/) with setup notes in [docs/PWA.md](docs/PWA.md). It targets installable, offline-capable play after the user imports their own legal Hexen II assets. Build it in the `nix develop .#wasm` shell with `./scripts/wasm-build.sh`; `nix build .#wasm` is not the supported path (Emscripten fetches its SDL3 port at configure time, and the Nix sandbox has no network).

## Contributing

Contributions are welcome — bug reports, code cleanup, and documentation are all appreciated. See [CONTRIBUTING.md](CONTRIBUTING.md) for how to build, what CI checks, and the two rules that matter most (Ironwail parity and mod compatibility).

- **Found a bug?** [File it here](https://github.com/hexenwail/hexenwail/issues/new/choose) — the forms ask for your `qconsole.log`, GPU and driver, which is what makes a report fixable.
- **Found a security issue?** Please report it privately instead — see [SECURITY.md](SECURITY.md).

## License

GPL-2.0-or-later. See [LICENSE](LICENSE).

### Bundled

Vendored in this tree and compiled into the binary, so their notices ship with it:

- [dr_libs](https://github.com/mackron/dr_libs) (public domain / MIT-0) — FLAC decoder
- [miniz](https://github.com/richgel999/miniz) (MIT, with a public-domain dedication) — deflate/inflate and ZIP reading; backs `.pk3`/`.zip` searchpath mounting
- [stb_image / stb_image_write](https://github.com/nothings/stb) (public domain / MIT) — image loading and JPG screenshot writing
- [libTiMidity](http://libtimidity.sourceforge.net/) (LGPL-2.1) — MIDI fallback codec in `libs/timidity`, built when `USE_CODEC_TIMIDITY` is on (the default)

### Linked at build time

Resolved from the system or the Nix flake, except for Windows SDL3:

- [Symphonia](https://github.com/pdeljanov/Symphonia/tree/v0.5.5) (MPL-2.0) — WAV and MPEG audio, pinned in `engine/rust/audio/Cargo.lock`

- [SDL3](https://www.libsdl.org/) (Zlib) — platform abstraction
- [libogg/libvorbis](https://xiph.org/) (BSD-3) — OGG Vorbis audio
- [libopus/opusfile](https://opus-codec.org/) (BSD-3) — Opus audio
- [libxmp](https://github.com/libxmp/libxmp) (MIT) — tracker music (MOD, S3M, XM, IT)
- [FFmpeg](https://ffmpeg.org/legal.html) (LGPL or GPL depending on configuration) — optional music decoder, not linked in release builds
- [FluidSynth](https://www.fluidsynth.org/) (LGPL-2.1) — MIDI synthesis, pulling [libsndfile](https://libsndfile.github.io/libsndfile/) (LGPL-2.1) and [FLAC](https://xiph.org/flac/) (BSD-3) through pkg-config
- [ALSA](https://www.alsa-project.org/) (LGPL-2.1) — Linux audio output
- zlib (Zlib) and the system OpenGL loader

Windows MinGW builds use the upstream [SDL3 3.4.12 SDK](https://github.com/libsdl-org/SDL/releases/download/release-3.4.12/SDL3-devel-3.4.12-mingw.tar.gz)
(revision `f87239e71e42da91ca317a12eefb82cfbf3393eb`, archive SHA-256
`ea8071241b934e1feec0337f7d78807a5004de9a500dba1942aaf615a988d7a2`).
To update `oslibs/windows/SDL3`, verify the upstream archive, replace `include/SDL3`
from the x86_64 tree and `LICENSE.txt` from the archive root, then copy each
target's `bin/SDL3.dll` and `lib/libSDL3.dll.a` into `lib` (i686) or `lib64`
(x86_64). Update the revision and digest here and run the Windows SDL smoke check.

`nix build .#win64` ships that SDL DLL and codecs built from the nixpkgs revision
in `flake.lock`. Plain Windows CMake installs the matching `SDL3.dll` beside the
client. For Vorbis, Opus and tracker playback, make the target's `vorbisfile`,
`vorbis`, `ogg`, `opusfile` and `libxmp` packages visible to `pkg-config` before
configuring. Missing codecs are disabled. Put their matching runtime DLLs and
dependencies beside the executable or on `PATH`; the old prebuilt codec fallback
is no longer used.

The Linux Nix package additionally installs `soundfont-fluid` (MIT) as a General MIDI soundfont for FluidSynth — data rather than code, and not linked into the binary.

## Credits

Based on [uHexen2 / Hammer of Thyrion](http://uhexen2.sourceforge.net/) by O. Sezer and contributors, which is based on the Hexen II source release by [Raven Software](https://en.wikipedia.org/wiki/Raven_Software) and [id Software](https://en.wikipedia.org/wiki/Id_Software).

*The name? **Hexen** + Iron**wail** — a modernized Hexen II engine in the spirit of Ironwail for Quake.*

Incorporates code and techniques from the Quake engine modernization community:
- [Ironwail](https://github.com/andrei-drexler/ironwail) — GL 4.3 shader pipeline approach, software rendering emulation (palette dithering), render scale, gamepad input, scancode-based keyboard input, sound channel management
- [QuakeSpasm](https://sourceforge.net/projects/quakespasm/) — texture manager, fog system, console infrastructure
- [QuakeSpasm-Spiked](https://github.com/Shpoike/Quakespasm) — protocol extensions, mod compatibility patterns

Mapping tools:
- [MapSearch](http://earthday.free.fr/Inkys-Hexen-II-Mapping-Corner/) by Inky — the entity search in `utils/mapsearch` is his design, carried into the uHexen2 toolchain with his permission and under his name. See [Inky's Hexen II Mapping Corner](http://earthday.free.fr/Inkys-Hexen-II-Mapping-Corner/) for the original, a Windows build, and the rest of his mapping documentation — also the source of the [PimpModel](http://earthday.free.fr/Inkys-Hexen-II-Mapping-Corner/mapping-tricks-pimp.html) trick we implement, and of [Wheel of Karma](https://www.moddb.com/mods/wheel-of-karma-a-tulku-odyssey).

Art:
- Yellow highlight font (`scr_conchars_yellow`): the yellow charset is by Inky, as shipped with [Wheel of Karma](https://www.moddb.com/mods/wheel-of-karma-a-tulku-odyssey) and [Storm over Thyrion](https://www.moddb.com/mods/storm-over-thyrion). It ships as `engine/h2shared/conchars_yellow.h`, generated by `tools/gen_conchars_yellow.py`.

Gamecode fixes:
- [jsHexen2-progs](https://github.com/KoMiKoZa/jsHexen2-progs) by KoMiKoZa: a curated bugfix fork of Raven's HexenC, and the upstream of our game code for both the original Hexen II campaign and Portal of Praevus. We track it and port its fixes into both trees, keeping our own documented fixes on top, and never into the HexenWorld and Siege game code, which is frozen so existing servers keep their behaviour; each sync and every place we adapted or declined a change is recorded in `gamecode/README`. Its diagnosis of `RandomMonsterGoodies` rolling monster loot onto the corpse, the root cause behind "Bad backpack!", is the basis of our fix in `gamecode/hc/portals/items.hc`. It also ships whole, unmodified and built with its own compiler, as the `jsHexen2` game-code setting (`sv_gamecode 3`).

---

Hexenwail is a fan project and is not affiliated with Raven Software or id Software. Hexen and Quake are trademarks of their respective owners.
