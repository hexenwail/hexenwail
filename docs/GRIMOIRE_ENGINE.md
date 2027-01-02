# Grimoire 0.1.0: engine compatibility

Source review for [#3967](https://github.com/hexenwail/hexenwail/issues/3967),
not a runtime compatibility claim. The first obstacle to running the full mod
is **who draws the frame**, not the lighting algorithm. Loading replacement
art alone does not exercise the client program.

## What the engine patch changes

The [main archive](https://digitalslopandparlortricks.com/downloads/grimoire/grimoire-source.zip)
contains the FTE base `c781d13255ce72fcd24e47567244f970e1ba7c50` and
`fte/fte.patch` (35 files, 613 additions, 56 deletions; build `git-c781d13-dspt1`).
Paths below are relative to FTE's `engine/` unless marked Hexenwail.

| Area | Evidence in the patch | Compatibility consequence |
| --- | --- | --- |
| Realtime lights | `gl/gl_shadow.c` times `Sh_GenShadowMap` and `Sh_DrawLights` with `HP_Note`. | Neither wrapper changes light selection or shadow rendering. Compare the separate `shaders/glsl/rtlight.glsl` and its material controls (relief, foliage, AO) before attributing a visual difference to shadows. |
| Animated meshes | `common/com_mesh.c`, `gl/gl_backend.c` and `gl/gl_vidcommon.c` supply a second pose's normal and two tangent directions. `r_lerpnormals` defaults on. | FTE reuses lightmap attributes only for `FRAMEBLEND` without `LIGHTSTYLED`. The shader keeps the first vector when the blend nearly cancels. Hexenwail's `engine/shaders/salias_inst_vert.glsl` already mixes MD3 normals; that alone does not establish tangent or MDL parity. Compare a half-pose under a moving light, not just silhouettes. |
| Moving brush decals | `client/p_script.c` stores impacts in brush space. `r_decal_turnwithent` selects entity batches (1), CPU rotation (2) or the old behavior (0). `notonentity` separately suppresses marked impact effects on entities. | Hexenwail's `engine/h2shared/partscript.c` maps `decal`, `cdecal` and `udecal` to `PS_TYPE_INVISIBLE`. A parser-only change would still miss projection and attachment. Compare a swinging door with a stationary wall, including a hit while already rotated. |
| Input and text | `client/in_generic.c` separates run speed from stick look when `joyspeedlook` is nonnegative. `client/in_sdl.c` keeps SDL3 text input active and joins single characters to queued key presses. | Test held run with fixed stick deflection and a client-owned text box. Single keystrokes must not double-insert; multi-character input must survive. The default `-1` retains FTE's old stick behavior. |
| Menus and platform | `gl/gl_font.c` pads glyph cells; `client/sys_sdl.c` converts SDL3 timestamps to seconds; `common/common.c` handles failed local-time conversion. | Distinguish atlas bleed from DPI scaling. The two server files changed (`savegame.c`, `sv_mvd.c`) format dates; neither implements Siege protocol changes. |

## Why HUD-only CSQC is insufficient

The separate [client archive](https://digitalslopandparlortricks.com/downloads/grimoire/grimoire-0.1.0-client-source.zip)
contains actual implementations, not just FTE interface declarations.
In `grim_cs.qc:4755–4953`, `CSQC_UpdateView` clears the scene, selects
engine entities with or without the viewmodel, and calls `renderscene()`.
The same file handles `CSQC_InputEvent`, `CSQC_WorldLoaded`,
`CSQC_RendererRestarted` and `CSQC_Parse_TempEntity`.
Hexenwail's `engine/hexen2/cl_csqc_boundary.inc` dispatches init, shutdown,
HUD, scores and abort. Calling the view function as a HUD callback would
leave two owners of world rendering and viewmodel selection.

The smallest useful runtime probe would be an original client program that
selects a scene with and without the viewmodel, consumes one input event and
returns to the stock renderer on unload. Count world and viewmodel draws;
require one world draw and respectively one or zero viewmodel draws. This
isolates the engine contract from the remaster's assets and shader dialect.
It does not establish server gamecode, multiplayer or Siege compatibility.

## Source boundaries

The [publisher's listing](https://digitalslopandparlortricks.com/downloads.html#lib-source-code)
identifies the separate client source as GPL v2 or later and its thirteen
modified FTE shaders as GPL v2. The main README lists FTE and three modified
built-in shaders as GPL v2, Grimoire shader headers as GPL v2 or later.
These terms do not establish redistribution rights for art or patch output.
No upstream code or assets are included here. This review does not cover 0.2.0.

Verified SHA-256:

- Main: `0b49928d14b7d1bdc121a3d8deb267d443bddfcd973db01b98a1dd7e9fb53d72`
- Client: `d730a2733b0b09f345cab95200cb3b3c8a2c1a4913c50067123c01e6474b79bf`
