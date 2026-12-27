# The web software renderer

`WEB_RENDERER=software` builds the browser client around uHexen2's 8bpp
software renderer, the descendant of the one Hexen II shipped with, instead of
Hexenwail's GL renderer. This document is for whoever next has to change it:
what is restored and what is new, how a frame gets from the rasterizer to the
screen, and which gates keep it from rotting.

How it sits next to the default WebGL2 build is in
[`ARCHITECTURE.md`](ARCHITECTURE.md); the launcher, storage and offline shell
are in [`../PWA.md`](../PWA.md).

## Why it exists

Live archival. `Hexenwail: SDL3/GL4.3 modernization (2025-2026)` (036a0b531 at
time of writing) deleted the rasterizer from this tree: the `r_*` and `d_*` files
went with it, and the 8bpp model layer (`model.{c,h}`) stayed on, unbuilt, until
it was removed as orphaned on 2026-08-13, six days before the restore. For months
the renderer existed only in git history. `renderer: restore the classic 8bpp software rasterizer as
a web build option` (154a27700 at time of writing) brought it back, so it
compiles and runs again, in a browser, on a phone.

It is the opt-in configuration, not the shipping one. The restore was ported from
alextnewman/hexenwail's `Web port: default to the classic software renderer on an
accelerated canvas (#8)` (0b1906add, a commit of that fork, not reachable from
this repository's refs), which made software the default and replaced the
platform layer; neither choice was taken here. Hexenwail's identity is
Ironwail-parity GPU rendering, so `webgl2` stays the default, and the software
build changes only the renderer.

## Restored files, and the rule for touching them

The rasterizer was restored from the tree just before the modernization,
`036a0b531~1`:

- scene traversal: `engine/h2shared/r_{aclip,bsp,draw,edge,efrag,light,sky,sprite,surf,vars}.c`
- rasterization: `engine/h2shared/d_*.c`
- client side: `engine/hexen2/r_{main,alias,misc}.c`
- the 8bpp model layer: `engine/h2shared/model.{c,h}`
- headers: `r_local.h`, `r_shared.h`, `d_local.h`, `d_iface.h`

At the restore commit all but three came back byte for byte: `model.c`,
`model.h` and `r_main.c` gained what the restored renderer needed to take part in
today's engine (the PimpModel hooks, the `EF_*` effect flags, the MD3
identifier). Those three have kept changing with the engine since. Among the
changes: the dlight mask and `MAX_DLIGHTS` (`model.h`, `r_main.c`), a brush
entity's dynamic lights moved into its model space (#495, `model.h`, `r_main.c`), the
brush-state classification (`r_main.c`), the `r_texture_external` rename
(`model.c`, `r_main.c`), multiplayer transparency (#58, `r_main.c`), the alias
models' dynamic lights asking whether the light can see them (#97, `r_main.c`), the MD3
loader and the missing-precache placeholder (`model.{c,h}`), and the #104 cvar
flags (`r_main.c`). `git log` on each file has the full list. Other changes
to files that came back byte for byte include:
- `r_alias.c`: misc_modelpimp effect flags (#70) and **Game → Gun FOV Scale**
  (`cl_gun_fovscale`, #923). Above `fov 90`, this slider blends from no
  correction to keeping the first-person weapon at its 90° size (the default).
  For a separate weapon projection, set `r_viewmodel_fov` to a vertical
  angle (30–170 degrees) or leave it at `0` to follow the world view.
  Neither setting changes the world view. `cl_gun_x`, `cl_gun_y` and
  `cl_gun_z` move the weapon and its muzzle right, up and forward
  respectively. All three default to `0`; negative values move in the
  opposite direction;
- `r_draw.c`: the unified brush-state classification, and the poly count moved
  after the zero-alpha visibility check;
- `r_efrag.c`: devstats;
- `r_local.h`: the `r_texture_external` rename, the dlight changes and the
  brush-state classification;
- `r_light.c` and `r_surf.c`: the dlight mask, widened to 128 bits, and the larger
  `MAX_DLIGHTS`; the one-sided test (#97); a brush entity's light measured in
  its model space (#495), and in the space of the entity it came in through
  when two share a submodel (#496, `lightmap_policy.rs`); `r_light.c` asks
  `r_dlightvis.c` whether a light can see the surface it marks (#97).

Do not assume any restored file is pristine. To see exactly what a file
carries beyond the original:

```bash
git diff --stat 036a0b531~1 HEAD -- engine/h2shared/model.c engine/hexen2/r_main.c   # etc.
```

The rule is the one in `engine/CMakeLists.txt` above `SOFT_RENDERER_SOURCES`:
change these files only for behaviour, keep the diff minimal, and never reformat
them, so that diff keeps showing deliberate changes and nothing else.

**The model layer is the historical one on purpose.** `engine/hexen2/quakeinc.h`
includes `model.h` and `d_iface.h` under `WEBSOFT` instead of `gl_model.h`: the
surface cache, sprite pixel data and skin descriptors the rasterizer needs were
dropped from the GL model layer long ago. `model.h` also deliberately does not
redefine `MAX_SKIN_HEIGHT` or `MAXALIASVERTS`, as the fork does: `d_iface.h`'s
480 is the limit the restored skin cache was written against, and the fork's 2048
would silently have raised it.

## The four adapters

Apart from `mod_placeholder.c`, `r_dlightvis.c` (#97) and `lightmap_policy.rs`
(#496), which the GL build compiles too, everything new
is in four files. They exist to keep renderer `#ifdef`s out of
shared client code (`console.c`, `menu.c`, `sbar.c`, `cl_*.c`, `pr_csqc.c`),
which was written against the GL renderer's symbols: these supply software
answers to the same names. What `#ifdef`s remain are a handful of `WEBSOFT` arms,
mostly in `menu.c` (the renderer's name, and the rows it has to hide) and
`screen.c`.

| File | What it supplies |
|---|---|
| `engine/hexen2/r_soft_web.c` | the renderer-policy cvars shared code reads, the per-entity PimpModel override table, and stubs for GL-only hooks |
| `engine/h2shared/draw_soft_web.c` | the extended (Ironwail-parity) 2D API on the 8bpp framebuffer |
| `engine/h2shared/vid_soft_web.c` | the SDL3 window, the framebuffer, the resolution ladder, aspect policy and pointer mapping |
| `engine/h2shared/web_canvas_gl2.c` | the presenter: the one piece that talks to the GPU |

Their declarations are in `engine/h2shared/soft_web.h` and
`engine/h2shared/web_canvas.h`.

### r_soft_web.c

In **Display → Rendering**, **Particles** turns particle drawing on or off
without changing the shape. In the console, `r_particles 1` draws round
particles, `r_particles 2` draws squares, and `r_particles 0` turns them off.
Both renderers share the saved shape (`gl_particles 1` for round, `0` for
square) and on/off switch (`r_drawparticles`). Very small particles look
the same in both styles. To compare them, pause a single-player game
on skill 0–2 and run `testparticles 80`. Switch shapes while paused
to compare the same snowflakes, rain and sparks.

If part of a room disappears from one viewpoint, try `r_novis 1` to
ignore the map's visibility data. This can slow down rendering. Set
`r_novis 0` to restore normal visibility without moving the camera.
The setting is not saved.

`r_skyalpha` controls the front layer of a scrolling sky. Set it to `0`
to see only the background or `1` for solid clouds with gaps between
them. The default is `0.67`. This saved setting has no effect while
`r_fastsky 1` draws a flat colour.

If a wall next to the sky is missing on an older map, try `r_oldskyleaf 1`.
This draws faces visible only from inside the sky volume. The default (`0`)
skips those faces, not the sky itself. The setting is not saved.

To change the opacity of translucent walls or doors, set `r_brush_alpha`
from `0` (invisible) to `1` (solid). This doesn't affect liquids or
override opacity set by the game. Use `-1` for the original palette
blending. The setting is saved.

In **Display → Rendering**, **Water Alpha** changes how much you can see
through pools marked as translucent. Use `r_wateralpha 0.1` for the
clearest water, `0.33` for the original palette blend or `1` for opaque
water. The setting is saved. If you disabled water blending, restore it
with `r_transwater 1`. This works on `*lowlight` and `*rtex078`, and on
mod textures such as `*coldwater` whose names start with `*` and contain
`water`, `ice` or `glass`. Other pools, including the gold pool in
`demo1`, stay opaque.

Lava and slime have separate settings: try `r_lavaalpha 0.5` or
`r_slimealpha 0.5`. For both, `0` restores the opaque default.
`r_telealpha` controls teleporter textures (`0` uses 70% opacity). Use
`r_turbalpha` for other rippling textures that have no liquid type; it
defaults to `1` (opaque).

**Liquid Warp** changes how much water, slime and lava surfaces ripple.
The default 50% keeps the classic software appearance. Choose **Off** for
an undistorted texture, or set `gl_waterwarp_speed 0` to freeze the ripples
in place. Both `gl_waterwarp_amount` and `gl_waterwarp_speed` default to
`0.5` and accept `0` to `4`. **Water Warp** (`r_waterwarp`) is separate:
it distorts the whole view while submerged.

**Water Tint** changes the underwater colour: Classic, Blue, Green or
Clear. To remove the tint in water, slime and lava without turning off
**Water Warp**, set `gl_cshiftpercent_contents 0`. Damage flashes, pickup
flashes and power-up tints have their own strengths: `gl_cshiftpercent_damage`,
`gl_cshiftpercent_bonus` and `gl_cshiftpercent_powerup`. Each defaults to
`100` (full strength).

`gl_cshiftpercent` sets the overall strength after those tints combine,
including Divine Intervention. It ranges from `0` to `100` (default).
`gl_polyblend 0` temporarily disables all of them without changing the
saved strengths. Flashes still fade while hidden. Use `gl_polyblend 1` to
turn tints back on. Neither setting changes brightness or contrast.

**Muzzle Flashes** controls the muzzle light and acid flash sprite.
**Wall Torch DLs** controls
dynamic lights on live torch entities, including models added through
[`r_dlight_model_list`](../MODELPIMP.md#adding-your-own-light-casting-models-r_dlight_model_list).
It does not change baked lighting on static scenery. The software renderer
has no glow orbs or glow intensity setting.

Map lights now fade between frames by default, as in WebGL2. Set
`r_lerplightstyles 0` for the old stepped lighting. To hold lights steady
instead, use `r_flatlightstyles 1` (average) or `2` (peak). The smoothing
preference is saved; steady lighting lasts only for the session.

In single-player, use `r_fullbright 1` to see textures without lighting.
This includes alias models such as pickups, monsters and your weapon.
Skin colours and transparency still apply. Use `r_fullbright 0` to restore
normal lighting.

To inspect the lighting on walls and doors without their textures, use
`r_lightmap 1`. Set it back to `0` to restore the textures.

If monsters disappear into dark corners, raise `r_alias_minlight` from
its default of `24`. This sets a minimum brightness for models lit by
the room, without brightening your weapon or the walls. Set it to `0`
to disable the extra light. The setting is saved.

To soften sudden changes in brightness as monsters or your weapon move
between light and shade, set `r_lerp_model_light 1`. Set it to `0` (the
default) for an immediate change. The setting is saved.

`r_farclip` sets how far to draw the world. For example, try `r_farclip 2048`
to skip distant sections of a large map. A section stays visible if any
part of its bounds is in range. Loading a map sets the distance back to
8192 units, or 16384 for protocol 21 and newer.

`r_entdist 512` hides models such as monsters and pickups more than
512 units from the camera. It leaves sprites, doors, your weapon and
your own chase-view model alone. Use `r_entdist 0` for unlimited range
(the default). The setting is saved.

Translucent models and sprites draw from farthest to nearest so you can
see through overlapping effects. Set `r_alphasort 0` for the original
entity order, or `1` to restore sorting. The setting is saved, but
`map_checks 1` temporarily disables sorting.

For translucent models, `r_model_alpha 0.5` draws half the pixels in a
dot pattern. Use `0` to hide them, `1` for solid models or `-1` for the
original palette blending. A model's own explicit opacity takes priority.

Use `r_fx_alpha 0.5` for half-opacity translucent sprites, or
`gl_spritealpha 90` to fade indexed sprites too (0–255). The software
renderer uses a dot pattern for these overrides. The first setting wins
for translucent effects; a sprite's own opacity takes priority over both.
Set both to `-1` to restore the original palette blending.

Turn on **Display → Rendering → Soft Sprites** (`r_softparticles 1`) to
fade sprites where they meet a wall or floor. `r_softparticles_scale`
sets the fade distance in map units (default `8`). Both settings are
saved. Turn Soft Sprites off for the original sharp edges.

- **Policy cvars.** `gl_missile_glows`, `gl_torch_dlight`, `gl_flashintensity`,
  `gl_extra_dynamic_lights` and friends mean the same thing here as in the GL
  build (`gl_rmain.c`), and the client honours them. So does `r_dlight_occlusion`
  (GitHub #97), which the rasterizer itself reads: `r_surf.c` and `r_light.c`
  make the GL renderer's one-sided test, and `r_light.c` and `r_main.c` ask the
  shared `r_dlightvis.c` whether the light can see the surface or model, so a
  dynamic light stops at the wall it stands against, and at any other, here too. The GPU-only ones (`gl_fxaa`,
  `r_hdr`, `r_softemu`, `r_softemu_mdl_warp`, ...) exist so
  shared code links, and the other four `r_softemu_*` sub-cvars only so a GL
  config round-trips; the menu
  rows that drive them are hidden under `WEBSOFT`. `R_SoftWebInitCvars` registers them from
  `VID_Init`, before config execution, which the fork declared but never called.
- **Demo playback.** `scr_demobar_timeout` sets how many seconds the bar stays
  visible after playback activity. The text, progress indicator and background
  fade together over the last half-second. Set it to 0 to keep the bar visible
  or -1 to hide it.
- **PimpModel overrides.** The `pimp_override_t` table `model.h` declares
  renderer-owned. It must behave exactly like `gl_rmain.c`'s copy, because QuakeC
  drives it through `pr_cmds.c`/`pr_edict.c`.
- **GL-only hooks, answered honestly.** `Fog_ParseServerMessage` reads and
  discards the `svc_fog` payload (byte density, three colour bytes, a short fade
  time), because the rest of the message would otherwise be parsed at the wrong
  offset. `Sky_LoadSkyBox` accepts and ignores a skybox: the rasterizer draws the
  classic two-layer scrolling sky (`r_sky.c`, `d_sky.c`). `Mod_ReuploadAliasSkins`
  does nothing because software skins are never uploaded anywhere. The water-warp
  preview calls are no-ops: `d_scan.c` warps during rasterization.

### Screenshots

F12 saves a PCX file using the same `cl_screenshotname` template as WebGL2.
The default is `shots/%map%_%date%_%time%`. For example, set it to
`shots/%map%/view` to save `shots/demo1/view.pcx`, then `view_0000.pcx`,
`view_0001.pcx` and so on. Use a relative path without `..` and omit the
extension.

Use `screenshot png` or `screenshot tga` for lossless RGB, or
`screenshot jpg 85` for a smaller file. JPEG quality defaults to 90.
`screenshot pcx` selects the F12 format explicitly. All four formats
capture the software resolution with the current brightness, contrast
and colour shifts, before the browser scales the picture.

`screenhash` prints a checksum and the software resolution without saving a
file. It uses the current palette, including gamma and colour shifts, before
the browser scales the image. As in WebGL2, it hashes RGB pixels from the
bottom row up. Hide the console and wait for notifications to clear before
comparing two captures.

### Zoom

Bind a key to `+zoom` to zoom while held, or to `togglezoom` to switch
between views. `zoom_fov` sets the target angle (default 30°, range 10–130°
in software). `zoom_speed` defaults to 8; set it to 0 for an instant change.
Mouse and gyro sensitivity follow the zoom, as in WebGL2.

### One config, two builds: cvar defaults

Both web builds can read and write one `config.cfg`: same origin, same
`/persistent` tree. At startup each reads it back. When saving,
`Host_WriteConfiguration` rebuilds the file from `Cvar_WriteVariables`, which
writes every archived cvar **the running build registers**, and nothing else.
That has two consequences.

**A cvar both builds register with different defaults: the first writer
decides.** A value already in `config.cfg` round-trips through either build. But
a cvar not yet in the file starts at the running build's default and is written
out with it the next time that build saves, so whichever build writes the config
first sets it for both. Until
#104, a config first written by the software build carried:
- `r_wateralpha "1"` and `r_dither "0"` (`r_soft_web.c`), turning the GL build's
  water opaque and its dithering off;
- `scr_sbarscale`/`scr_menuscale`/`scr_crosshairscale "1"` (`draw_soft_web.c`),
  which pinned its auto-scaled HUD, menu and crosshair at 1x, and `scr_conalpha
  "0.8"`, which made its opaque console translucent.

The same goes for the archive flag. `r_dynamic`, `r_clearcolor` and `showfps`
were archived by the GL build and not by this one, so every software session
dropped the player's GL values. In the other direction, `gl_extra_dynamic_lights`
was archived here and is not archived in the GL build. It now matches GL, so its
value no longer persists in either build.

`tools/test_soft_cvar_defaults.py` fails on any archive flag mismatch for
shared cvars. It allows just two differences in defaults:
- `r_waterwarp` starts on (`1`) in software and off (`0`) in WebGL2. The
  first build to save the setting decides it for both.
- `r_renderer` identifies the running backend (`software` or `gles`), not a
  preference that switches the running build.

**An archived cvar only one build registers: erased by the other.** The other
build never writes it, so whenever a session there saves `config.cfg` -- in
practice every session, since loading the config marks it changed and
`Host_WriteConfiguration` then flushes it -- the cvar is dropped. The
gate counts these without failing (`python3 tools/test_soft_cvar_defaults.py -v`
lists them), and they are a known, accepted cost (#362, below):
- Settings only the WebGL2 build archives include `gl_texturemode`,
  `scr_conscale`, `scr_pixelaspect`, the `vid_*` window
  settings, most of the GL renderer's options (`showclock` and
  `scr_showspeed` left this list when the software build gained the readouts,
  #329);
- 4 that only this build archives: `vid_soft_mode`, `vid_soft_filter`,
  `vid_soft_stretch`, `r_transwater`.

**Decided (#362, 2026-10-16): accepted and documented, not fixed.** The two
builds are not meant to share one origin with players: the shipped site serves
webgl2 alone, and the software build is for development and for comparing
against the original renderer. So running both against one `/persistent` tree
costs settings, in both directions, and that is acceptable:

- a software session drops the webgl2-only settings above from
  `config.cfg`, and the next webgl2 session starts them at their defaults;
- a webgl2 session drops the software build's 4.

Shared settings -- binds, volume, `gamma`, the cvars both builds register --
survive, and the defaults gate keeps them agreeing.

The alternatives were considered and set aside. Registering inert stand-ins for
every one-build cvar (about a hundred, under a coverage gate) would round-trip
everything, but it retires the uhexen2-a5nn.38 rule recorded in
`VID_SetSoftMode` -- an inert archived cvar is a bug, which is why
`scr_pixelaspect` is not registered here -- for a case no player hits.
`r_soft_web.c` does it for four `r_softemu_*` sub-cvars only. A config file per
build would end the cross-talk but make every shared setting twice the work.

**Revisit if the software build is ever offered to players beside webgl2 on
one origin**: then this stops being a development cost and becomes silent data
loss, and the stand-in route is the fix.

### draw_soft_web.c

The 2D layer the rasterizer shipped with (`draw.c`) predates alpha pics, alpha
fills, glyph batching and multiple UI canvases. This file adds them on top of the
8bpp framebuffer the way the software renderer always did translucency: a 4x4
ordered stipple, plus colormap darkening.

- `GL_SetCanvas` is a translation of the drawing origin (`draw_canvas_x`/`_y`),
  not a projection. `CANVAS_SBAR` is 320 wide at the bottom of the screen,
  `CANVAS_MENU` 320 wide at the top, both centred; everything else is the whole
  framebuffer. Code that switches canvas must leave the one it found, or later
  draws land in the wrong place.
- `SCR_CalcUIScale` is always 1 and `SCR_GuiSize` is the framebuffer: the UI is
  drawn unscaled into an image the presenter then scales as a whole.
- In **Display → HUD Layout**, **Off** (`viewsize 130`) keeps your weapon
  visible. **Clean** (`viewsize 140`) hides it too. `r_drawviewmodel 0`
  hides just the weapon, while `r_drawentities 0` also hides other models.
- If a mod draws a menu too close to read, `r_menupanel_dist` sets how
  far in front of you it appears (default `24` units). Set it to `0` for
  the mod's original placement. `r_menupanel_lift` moves the panel up
  by a fraction of screen height (`0.1` by default, `0` to centre it).
- **Misc / HUD → Crosshair Scale** (`scr_crosshairscale`) enlarges the
  built-in plus (`crosshair 1`) and dots (`crosshair 2`) from 1× to 4×.
  Auto (`0`) keeps the original 1× size. `cl_crossx` and `cl_crossy` move
  the centre in render pixels at any scale. Both sights clip at the edges.
- `Draw_FillAlpha` and `Draw_SetCharacterAlpha` stipple partial alpha;
  `Draw_FlushCharBatch` is a no-op, since glyphs go straight to the framebuffer.
- In **Misc / HUD**, **Console Alpha** (`scr_conalpha`) sets how much of the
  game the console background covers. **Console Bright** (`scr_conbrightness`)
  darkens or brightens the background without changing the text. Both default
  to 1. **Console Blend** (`contrans`) still selects the classic Opaque, Light
  or Clear blend for the covered pixels. With no game behind it, the console
  stays opaque.
- By default the console slides down with the lower part of its background
  visible. Set `gl_constretch 1` to fit the whole picture into the open
  console, or `gl_constretch 0` to restore the cropped view. Text stays
  the same size.

### vid_soft_web.c

**One SDL window, one context.** Where the fork wrote its own browser platform
layer (`in_web.c`, `sys_web.c`, `snd_web.c`, `net_web.c`: 553 lines), this build
keeps SDL3. `VID_CreateWindow` makes an SDL window with an OpenGL ES 3.0 context,
so `in_sdl.c`, `sys_sdl.c`, `snd_sdl.c` and the whole launcher are the ones every
other target uses. The presenter draws through that context; a canvas only ever
hands out one.

**The framebuffer** is one byte per pixel, owned by this file. `VID_AllocBuffers`
puts the z-buffer and the surface cache (`D_SurfaceCacheForRes`) on the high hunk,
as the classic backends did, so a resolution change frees them in one step.

**The resolution ladder** is ten 4:3 render resolutions from 320x240 to 1280x960,
inside the rasterizer's `MAXWIDTH`/`MAXHEIGHT` (1280x1024, `r_shared.h`). They are
render resolutions, not display modes: the canvas always runs at the panel's
full device resolution and the presenter scales the image to it.

In **Options → Display**, change **Canvas Aspect**, **Resolution** or **Scale
Filter** without restarting. The filter scales the whole frame, including the
HUD and menus, rather than individual textures. **FPS Limit** caps the game
below the browser's own frame rate; **Show FPS** displays the measured rate.

**Preset** changes the picture immediately:

- **Classic** uses 320×240, nearest-neighbour scaling and square particles.
- **Sharp** uses Auto resolution, nearest-neighbour scaling and round particles.
- **Smooth** uses Auto and round particles, filters the scaled image and
  fades sprites where they meet walls.

All three set **DLight Occlusion** to **Walls**. **Classic** and **Sharp**
turn **Soft Sprites** off. If you change these settings to a combination
outside the three presets, the row reads **User**. The presets leave
WebGL-only settings alone.

**Contrast** (`contrast`) multiplies the palette colours before **Brightness**
(`gamma`). Start at `1` for the original colours. Up to `2` makes dark scenes
brighter, but can wash out highlights. Both controls apply immediately.

- `vid_soft_mode 0` (the default) picks automatically, `1`..`10` pins a rung (a
  pinned rung larger than the canvas is scaled down), and `vid_softmode` with no
  argument lists them.
  At 320x240, the Rendering, Misc / HUD and Game Options menus move their
  rows up to keep the last setting and search prompt on screen. Game Options
  drops the decorative banner to make room.
- **Auto** (`VID_AutoMode`) considers rungs of at most 1024x768 pixels
  (`AUTO_MAX_PIXELS`: the rasterizer is single-threaded on the main wasm thread,
  so pixel count is the frame budget, and that is what an M1-class core sustains
  at 60 Hz with room for the server, sound and QuakeC) that the canvas would scale
  up at least 2x (`AUTO_MIN_SCALE`). Of those it prefers an exact integer upscale,
  the only way to keep pixels square and crisp, and otherwise takes the largest.
  On a canvas too small for any rung to reach 2x it falls back to 320x240.
- 683x512 is on the ladder for the 12.9-inch M1 iPad Pro: x4 is its 2732x2048
  panel exactly. 1024x768 x2 fits both iPad Pro panels with a small border.
- `vid_soft_stretch 0` keeps 4:3 (`VID_DestRect`), with bars at the sides of a
  wide canvas and above and below on a tall one such as an upright phone; `1`
  stretches the image to fill.
- `vid.guipixelaspect` is always 1: the 8bpp target has no scaled canvases, so
  `scr_pixelaspect` is not registered here.

`VID_PointerToFramebuffer` maps a pointer back to a framebuffer pixel through
whatever rectangle `VID_DestRect` chose, so window points and framebuffer pixels
are only the same coordinates by coincidence.

### web_canvas_gl2.c, the presenter

Each frame (`VID_Update`), the presenter:

1. uploads the framebuffer as an `R8UI` texture, one byte per pixel, the smallest
   possible CPU-to-GPU transfer;
2. draws one fullscreen triangle generated from `gl_VertexID` (no vertex buffer)
   into the destination rectangle, after clearing the bars only when the image
   does not cover the canvas;
3. expands each index through a 256x1 `RGBA8` palette texture in the fragment
   shader.

Palette changes (`VID_SetPalette`, and `VID_ShiftPalette` for damage, bonus and
underwater tints) re-upload only the 256x1 lookup texture, so they cost nothing
per pixel.

`vid_soft_filter 0` is nearest neighbour, the classic look. `1` is pixel-art
antialiasing: a bilinear tap whose weights are sharpened by the on-screen size of
one source texel (`fwidth`), which collapses to exact nearest neighbour at an
integer scale and only softens the seams otherwise.

`web_canvas.h` is written as an interface so a second backend (WebGPU) could
replace this one without touching the engine. Exactly one is linked.

## Telling the builds apart

- the main menu's footer names the renderer `Software 8bpp` (`M_RendererName`,
  `menu.c`);
- `VID_Init` prints `Software renderer: <resolution> on <backend> canvas <w>x<h>`,
  e.g. `Software renderer: 640 x 480 on webgl2 canvas 1280x960`;
- the launcher's runtime log line says `renderer=software rasterizer` and reports
  the palette-blit self-test, and a failure says `WebGL2 palette presenter
  self-test failed`.

## Gates

A configuration nobody builds is a configuration that has been deleted with
extra steps. These keep this one alive:

- **It compiles, and boots, on every PR.** `.github/actions/wasm-build/action.yml`
  builds `software` into its own directory as a regression guard next to the
  shipping `webgl2` build, then runs `scripts/wasm-boot-smoke.sh` on both: the
  engine has to reach `FS_Init`'s data gate and stop there with its exact message,
  not trap.
- **It links.** Shared code names renderer-policy symbols directly, so a cvar the
  GL renderer gains and the software build lacks is a link error there.
- **Its cvars match the GL build's.** `tools/test_soft_cvar_defaults.py`
  (extended.yml) compares defaults and archive flags for cvars both builds
  register; see [above](#one-config-two-builds-cvar-defaults).
- **Its menus are honest, where they say so.** `tools/menu_soft_parity.py`
  (extended.yml) catches what the linker cannot: a menu row whose cvar no software
  translation unit reads. It checks each menu group that has a `WEBSOFT` arm:
  every row must be either hidden by that arm or listed as `soft-ok`, and every
  `soft-ok` row must reach a live reader. Reading a setting to display its value
  or toggle it does not count. A group with no `WEBSOFT` arm is not checked.
- **The launcher asks for what this build needs.** CMake writes the
  configuration to `hexenwail-renderer.txt`; `scripts/wasm-assemble-artifact.sh`
  stamps it into the site's `web/app.js` as `BUILD_RENDERER_STAMP`. For a software
  build the launcher's self-test is `runPresenterDiagnostics` (the palette blit)
  instead of the GL renderer's shader families, which would refuse to launch on
  exactly the devices this build exists to serve.

## Building and running it

```bash
nix develop .#wasm
./scripts/wasm-build.sh software engine/build-software
./scripts/wasm-boot-smoke.sh engine/build-software/bin                    # to FS_Init's data gate
./scripts/wasm-boot-smoke.sh engine/build-software/bin /path/to/basedir   # into demo1
./scripts/wasm-assemble-artifact.sh dist-software "" engine/build-software/bin
```

The separate build directory keeps the two configurations from sharing a CMake
cache, and the assemble script's third argument matters: without it the script
assembles `engine/build/bin`, the webgl2 build. Serve `dist-software/` as
[`../PWA.md`](../PWA.md#local-testing) describes; the runtime log should name
`renderer=software rasterizer`.

## What it does not do

These follow from the design rather than being bugs:

- no fog, no skyboxes, no GPU post-processing (HDR, FXAA, motion blur):
  their cvars exist where shared code names them, the menu hides their
  rows, and nothing reads them;
- no 2D scaling beyond the presenter's: the UI is drawn at the render resolution;
- no multithreading: the rasterizer runs on the main wasm thread, which is why
  auto mode stops at 1024x768.

The Graphics menu's Show Speed and Show Clock readouts stack above `showfps`.
Wall-clock modes put host uptime on a separate line between the clock and
speed. Readouts sit beside the status bar where they fit and above the
skulls on narrower screens. Center Print BG uses the same stipple as other
translucent panels.

The remaining hidden Graphics rows are for UI scaling, coloured lightmaps,
model overbright and glow, none of which the classic rasterizer supports.

**Game** hides **Anim Smoothing** and **Smooth Weapon**. Software shows
the original animation frames without interpolating between them. Both
web renderers hide **HW Shots From** because the browser client does not
include HexenWorld.
