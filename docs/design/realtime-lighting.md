# Realtime lighting path (#158, #198)

Status: design, with slice 1 landed alongside it.  Refs #158 (epic) and #198
(cascaded shadow maps).

## 1. Why, and what "done" looks like

Hexen II bakes all static lighting into lightmaps: one intensity per 16-unit
luxel, per lightstyle, with no direction.  #158 was filed when the material
sidecars landed (`feat(render): material maps — _norm / _bump / _gloss
sidecars`), because a normal map needs a light direction and the lightmap has
none.  That commit worked around it with DarkPlaces' `r_glsl_deluxemapping 2`
trick, a fixed tangent-space light vector, which makes relief legible but is
not lighting.

The goal is a realtime path that:

1. **starts from the baked look.**  With the realtime path on and no material
   maps, a retail map should look like its lightmap with sharper shadows and
   per-pixel falloff.  It should not look like a different game.
2. **gives normal and gloss maps real light directions** (slice 5), which is
   the reason for the epic.
3. **is off by default.**  Every new cvar defaults to the vanilla look, and the
   baked path stays intact.  This changes how every map looks, so it is a
   toggle, never a replacement.

Measurable outcomes, one per slice (section 10): the number of lights
extracted per retail map against the entity lump; a per-pixel A/B of
realtime-unshadowed against baked on fixed retail vantages; shadow-leak counts
against the hull-0 oracle `tools/dlight-leak-check.sh` already uses; frame
time on/off on the same vantage.

## 2. What already exists, and is reused

Much of the epic's original scope landed under other issues.  This plan builds
on it rather than beside it.

| Piece | Where | What it gives the realtime path |
|---|---|---|
| Clustered froxel grid | `gl_lightcluster.c`, `lightcluster_comp.glsl`, `lightgrid.inc` (uhexen2-a5nn.1, #78) | Forward+ light culling: 32x16x32 froxels, a 128-bit light mask each, filled by compute.  The shading model question in the brief is answered: **forward+ (clustered)**, because it is already the engine's dynamic-light path on desktop GL and under `-gpu`. |
| Per-pixel world dlights | `world_dlight.inc` | The loop over a froxel's lights in the world fragment stage.  The realtime lights get their own term in this loop. |
| Per-pixel alias dlights | `alias_dlight.inc` (uhexen2-waum) | The same for MDL / MD3 / MD5. |
| Cube shadow maps | `gl_shadow.c`, `sshadow_*`, `dlshadow.inc` (#97, #498, #585, #616) | Point-light shadows: a depth cube-map array, cached per light, with brush-entity and alias casters, a redraw budget, and leak fixes already measured against an oracle.  Under `-gpu` too. |
| GPU lightstyles | `lmstyles.inc`, the LightStyles[] array in the light SSBO | Every light's style value is already on the GPU each frame. |
| Material maps | `material.inc`, `Mod_MaterialMapsPresent` | `_norm` / `_bump` / `_gloss` loading, DarkPlaces' suffix rules, and a derivative-based cotangent frame that needs no vertex tangents. |
| Light visibility | `r_dlightvis.c` (#97 P2) | PVS plus segment traces, for the CPU tiers. |

So the epic's bullets "a forward-plus or deferred pass", "per-light shadow
maps" and "per-vertex tangents" are largely done.  What is missing is the
lights themselves, a manager that picks a frame's set from several hundred,
the baked-equivalent shading term, the sun, and normal-mapped shading
against real light vectors.

## 3. Prior art

Read by ref, per AGENTS.md.

- **FTE** (`engine/gl/gl_rlight.c` `R_ImportRTLights`, `r_shadow_realtime_world`).
  Imports lights from the entity lump with DarkPlaces' rules: radius is
  `light * r_editlights_import_radius`, colour from `_color` with a classname
  override table (Quake's torches and flames), `delay` picks a falloff type,
  lights under 50 units cast no shadow, lights in solid are dropped.  The
  shader falls off as `1 - d^2/r^2`.  With realtime world on, lightmaps are
  scaled by `r_shadow_realtime_world_lightmaps` (default 0: off).  The 2021
  rerelease's `_shadowlight*` keys are read when present.
- **DarkPlaces** (`r_shadow.c`): the same import, plus `.rtlights` files for
  hand-placed lights.  FTE says it copied DP's code to get DP's results.
- **Ironwail** has no realtime lights or shadow maps on `origin/master`.  Its
  only hit is `pr_edict.c` parsing the rerelease keys for gamecode.  Nothing to
  follow, so nothing to diverge from.
- **quake-srp** is software-only.  Skipped.
- **Raven's light.exe** (`utils/light`, in this tree) and **jsh2color**
  (`utils/jsh2color`, tyrlite-derived) are the compilers retail and most
  community Hexen II maps were lit with.

**Where this design departs from FTE/DP, and why.**  DP's import picks its own
radius, colour scale and quadratic falloff, so a DP-lit Quake map looks
different from its lightmap by design.  Hexen II maps have no community of
hand-tuned `.rtlights` files to fall back on, and the goal is the baked look.
So **the falloff, radius, angle term, spotlight cone and style rules are
light.exe's**, and FTE's choices are taken only where light.exe says nothing:
lightmaps off on lit surfaces, lights in solid dropped.

## 4. Light extraction (slice 1, landed)

`engine/h2shared/r_rtlights_parse.c` (pure C, tested verbatim) and
`engine/h2shared/gl_rtlights.c` (engine side).

**Two dialects, and the lump says which.**  Retail maps were lit by Raven's
light.exe.  Community maps since are lit by tyrlite-derived compilers
(jsh2color, ericw-tools), which read more keys, and two of those keys, `wait`
and `delay`, are also Hexen II gamecode fields that retail light entities
carry for the gamecode's sake: eidolon's `light_thunderstorm` has `wait 100`
(its flash interval) and tower's `statue2` light has `delay 1`.  Read as
tyrlite reads them, the thunderstorm would reach 5 units instead of 500 and
the statue light would become a 1/x light.  Meanwhile 85 of the 117
community maps on the dev box are modern, and 612 of their lights use a
non-linear `delay`.  So: **a lump with any key starting with `_` is read with
tyrlite / ericw-tools rules; a lump without one is read as light.exe read
it.**  Every tyrlite and ericw extension is underscored, and so is every
TrenchBroom key; no retail lump has a single underscore key.

Rules, each from `utils/light/entities.c` / `ltface.c` unless marked:

| Rule | Source |
|---|---|
| A light is any entity whose classname starts with `light` (case-sensitive, 5 chars): `light`, every `light_torch_*`, `light_flame_*`, `light_gem`, `light_globe`, `light_thunderstorm`, and anything else so named. | `strncmp (classname, "light", 5)` |
| Intensity: missing or 0 is 300. | `DEFAULTLIGHTLEVEL` |
| light.exe: the intensity key is any key starting with `light`, so Hexen II's gamecode fields `lightvalue1` / `lightvalue2` count.  light.exe took the last one it read, and wrote the lump back reversed, so in the compiled lump it is the **first**.  An exact `light` key wins first. | `strncmp (key, "light", 5)`; `WriteEntitiesToString` walks a prepend list |
| Modern: `light`, then `_light`; `lightvalue*` are only gamecode. | ericw-tools |
| A light with a `targetname` and no `style` gets 32, 33, ... per distinct name, in entity order. | `LightStyleForTargetname` |
| An entity with a `target` takes the style of the first entity that target names, if that one has a style. | `MatchTargets` |
| A light whose target matches is a spotlight toward the target's origin, half-angle `angle/2`, default 20 degrees. | `SingleLightFace` |
| tyrlite / ericw `mangle` makes a spotlight along a direction when there is no target. | `utils/jsh2color/entities.c` |
| Falloff: `(light - d) * ((1 - s) + s cos)`, `s = 0.5` (`_anglescale` overrides), times `rangescale 0.5` into the lightmap byte, clamped 255. | `scalecos`, `rangescale` |
| Modern: `wait` scales distance; `delay` 1 is `light * 128 / d`, 2 `light * 16384 / d^2`, 3 no falloff, 5 ericw's `light * 16384 / (d + 128)^2`, and 4 (ericw's local minlight) is read as linear, as FTE does; `_falloff` sets a linear light's reach.  Non-linear lights stop where they add less than one lightmap step, and no light reaches past 4096 units. | `utils/jsh2color/ltface.c` `scaledLight`, ericw-tools |
| Modern: a light with `_sun 1` is a sun, aimed by `mangle` or its target, not a point light.  The first is the map's sun unless worldspawn has `_sunlight`. | ericw-tools |
| Negative light subtracts (tyrlite, ericw); light.exe skipped it, and no retail map has one. | `scaledLight` |
| Colour: `_color` (0..1 or 0..255, ericw's rule).  Without one, white; with a `.lit` loaded, jsh2color's orange for `light_flame*`, `light_torch*`, `light_gem`, `light_candle`, `light_lantern`. | `utils/jsh2color/entities.c` |
| Worldspawn: `light` / `_minlight` is minlight; `_sunlight`, `_sun_mangle` (default `0 -90 0`), `_sunlight_color`, `_minlight_color`. | jsh2color, ericw-tools |
| `_surface` light templates, `_bounce`, `_sunlight2` / `_sunlight3` mark lighting entities cannot rebuild (`RTW_EXTRAS`). | ericw-tools |
| Lights whose origin is in solid are dropped (they lit nothing in the bake). | FTE |

**Never read:** `color` without the underscore, jsh2color's exclusion too
(Hipnotic particle fields).

**Retail numbers** (`HEXEN2_BASEDIR=... python3 tools/test_rtlights_parse.py`):
42 maps, 7829 lights, 29 spotlights; the most is cath's 420, then village2's
341, demo2's 335 and demo1's 332.  Classes: 5469 `light`, 753
`light_torch_rome`, 502 `light_flame_small_yellow`, 420
`light_flame_large_yellow`, 395 `light_torch_castle`, 157 `light_torch_eqypt`,
110 `light_torch_meso`, 20 `light_gem`, 3 `light_thunderstorm`.  No retail
worldspawn has any sun or minlight key.  On demo1, 43 of the 332 lights have
their origin in solid (as light.exe's `TestLine` judges it, with its 0.1
epsilon), leaving 289.  All 43 are plain `light` entities at least 25 units
inside solid (the hull-0 oracle in `tools/bsp_dlight_leak.py`, stepping out
along the axes), so none of them lit anything in the bake.

**Community numbers** (every other gamedir under the dev box's install: SoT,
Portals, SoC, Karma 2, Game of Tomes and others; not in CI): 117 maps, 85 in
the modern dialect, 11460 lights, of which 345 are 1/x, 263 are 1/x^2, 5 are
ericw's 1/(x+128)^2 and 4 have no falloff.  **35 of the 117 have a sun.**  The
Python oracle and the C agree on every one.

The 4096-unit cap matters for some of those 1/x lights.  Karma 2's valley has
`light -1000`, `delay 1`, `wait 0.5` darks, which still subtract about 62
light units at 4096; the bake had no cap.  Slice 2 measures whether the cut is
visible there and, if it is, gives such lights a cheap distant term rather
than a bigger froxel footprint.

**Spawnflags and style.**  Hexen II's light spawnflag is `START_LOW` (1), read
by the gamecode, which sets the style's value at spawn with
`lightstylestatic`.  The torches' gamecode makes switchable ones (style >= 32)
killable (`torch_death` zeroes the style).  None of that needs reading at
extraction: a realtime light is scaled by `d_lightstylevalue[style]` every
frame, as the lightmap is, so flicker, START_LOW, toggles and killed torches
all follow the gamecode for free.

**Debug view.**  `r_rtlights_show 1` draws a marker per light in its colour
times its style's current value (so a flickering torch flickers and a switched
light dims), with a spotlight's direction; `2` adds each light's reach (three
great circles) or cone; `3` draws through walls.  `r_rtlights_list` prints the
set.  Both GL tiers; WEBSOFT does not compile the file.

## 5. The light manager and culling (slice 2)

Several hundred lights per map against a 128-light froxel mask, shared with up
to 128 dynamic lights, means a per-frame active set.

**At map load**, per light: its leaf, and the list of leaves its sphere
touches (a BSP walk with the sphere, stopping at solid).  Stored compactly
(leaf indices into one hunk array).

**Per frame**, a light is active when:

1. its style value is non-zero (an off switchable light costs nothing);
2. any leaf it touches is in the view's PVS this frame (`leaf->visframe ==
   r_visframecount`, which `R_MarkLeaves` already computes);
3. its sphere intersects the view frustum, or the mirror's, when one is
   drawn.

Survivors are ranked by the same priority `gl_shadow.c` uses (frustum-visible,
then radius over distance), and the top `R_RTL_MAX_ACTIVE` go into the grid
after the frame's dynamic lights.

**Grid capacity.**  The mask is `uvec4` (128 bits) in one RGBA32UI texel.
Measured worst case for retail must be taken in slice 2 with a counter
(`r_rtworld_stats`): the PVS-and-frustum survivors on cath and village2.  If
the 99th percentile exceeds about 100, the mask widens to 256 bits (a second
RGBA32UI grid texture, 512 KB total) and `LIGHT_MASK_WORDS` becomes 8 on the
compute and fragment sides.  Over the cap, the lowest-priority lights drop and
are counted, never silently.

**Light struct.**  `Light` in the SSBO is `{origin, radius, color, minlight}`.
Realtime lights need a kind, a style index, the spot direction and cone, and
the angle scale.  It grows to 64 bytes:

```glsl
struct Light {
    vec3 origin; float radius;
    vec3 color;  float minlight;   /* dlight: minlight; rtlight: anglescale */
    vec3 spotdir; float spotcos;   /* spotcos -2: not a spot */
    uint kind; uint style; uint pad0; uint pad1;
};
```

The compute pass reads only origin and radius, so clustering is unchanged.
`gl_lightcluster.c`'s `gpulight_t` mirrors it, with a `COMPILE_TIME_ASSERT` on
its size, and `test_lcparams_block.py`'s pattern pins the GLSL against the C.

## 6. Shading model and the lightmap (slice 2)

Forward+, in the existing loops: `ClusteredDlight` (world) and
`ClusteredAliasDlight` (alias) branch on `Lights[i].kind`.

**World term, per realtime light**, in light.exe's units:

```
add = (light - d) * ((1 - s) + s * dot(N, L))     d < radius, dot(N, L) > 0, inside the cone
lm += add * 0.5 / 255 * LightStyles[style] * color
```

which is exactly what the bake put in a luxel, per pixel instead of per 16
units, with the shadow term to come (slice 3).

**Lightmaps on lit surfaces: off** (FTE's model, `r_shadow_realtime_world_lightmaps
0`).  Additive would double every light.  `r_rtworld_lightmaps` (0..1, default
0) scales the baked term back in, for maps whose bake holds light no entity
describes (`RTW_EXTRAS`: ericw-tools bounce, surface lights, sun domes).  On
such maps the engine prints one line saying the realtime result will be
missing that light, rather than guessing a scale.

**Minlight**: `RTW_MINLIGHT` maps add worldspawn minlight as a constant floor,
as the compiler did.

**Clamping.**  The bake clamps each style's map at 255 before styles combine;
the shader can only clamp the sum.  Visible only where two styles overlap at
full scale; recorded, not fixed.

**Alias models** take realtime lights through `alias_dlight.inc`, and their
static term (`R_LightPoint`, a lightmap sample) drops to the minlight floor
while the realtime path shades, or they would be lit twice.  This changes how
every model looks, which is the point (a torch lights the side of a monster
facing it), so it gets its own switch, `r_rtworld_models` (default 1 while
`r_rtworld` is on), as `r_lightclusters_models` did for dlights.

**What stays baked**: sky, unlit liquids, fullbright texels, and every surface
when `r_rtworld 0`.  Lit liquids (`haslitwater`) take realtime light like any
lit surface.

**Brush entities** (doors, platforms) are lit realtime too, from wherever they
are, which fixes the classic "door carries its spawn-position lightmap" look.

## 7. Shadows

### 7.1 Point lights (slice 3)

`gl_shadow.c` already draws cached cube maps for clustered lights.  The
realtime lights join its candidate list.

- **Static maps.**  A realtime light's world casters never move, so its map is
  drawn once and kept until a brush entity in its radius moves (the existing
  transform hash).  The `r_shadow_updates` budget then only bites while new
  lights come into view.
- **Capacity.**  `SHADOW_MAX_MAPS` is 16 layers, and `DLSHADOW_MAX_MAPS` names
  them with 4 bits per light.  Realtime use wants more resident maps: a second
  cube-map array for realtime lights, default 64 layers at 256x256 D16 = 48 MB,
  with LRU eviction, and the DlShadow block widened to 8 bits per light.
  `r_rtworld_shadow_resolution` (128/256/512) and `r_rtworld_shadow_maps`
  bound the memory.
- **Small lights.**  FTE gives lights under 50 units no shadow.  Retail has many
  small fill lights; slice 3 measures the cost and picks the threshold from
  numbers, not by copying 50.
- **Alias casters** under `r_shadow_casters 2` make a light's map dynamic
  whenever a model moves in range.  For realtime lights that would redraw most
  visible maps every frame, so slice 3 splits a map into a cached static layer
  and a per-frame dynamic layer for the N nearest lights only (DP's approach),
  or leaves alias casters off for realtime lights if the split costs more than
  it shows.  Decided from measurements.

### 7.2 Sun and sky: cascaded shadow maps (slice 4, #198)

Hexen II has no sun entity.  Candidates for a directional light:

1. **worldspawn keys** `_sunlight`, `_sun_mangle`, `_sunlight_color`
   (tyrlite, jsh2color, ericw-tools), and ericw-tools' `_sun 1` light
   entities.  Unambiguous when present; extracted in slice 1 (`RTW_SUN`).
   **No retail map has one, but 35 of 117 community maps on the dev box do**,
   so CSM is for community content first.
2. **Sky-surface derived.**  A sky texture has no direction, so the direction
   would be invented.  ericw-tools' `_sunlight2` is a dome (light from every
   sky direction), which a single shadow map cannot represent.  Rejected.
3. **A user override**, `r_rtsun "pitch yaw intensity r g b"`, default empty:
   for testing CSM on retail maps and for players who want it, clearly a
   departure from the map's bake.

Design: three cascades (PSSM split, lambda 0.75), 1024x1024 each in one D32F
2D array, texel-snapped per cascade so shadows do not swim, casters are the
world (sky surfaces excluded: in a BSP the sky brushes enclose the map, and
the sun has to come through their faces), brush entities and, optionally,
alias models.  The sun term is evaluated in the world and alias fragment
stages outside the froxel loop (a directional light is in every froxel), as
`sunlight * ((1 - s) + s cos)` with tyrlite's no-falloff sun, times the
cascade's PCF result.

The point-light cube maps (7.1) are not CSM: #198 is only the sun.

**Feasibility gate**: if, after slice 3, the frame budget (section 9) has no
room for 3 x 1024^2 passes per frame on the reference GPU, CSM ships with
cascades cached and redrawn on camera movement past a threshold, or is
reported as not worth it with the numbers.

## 8. Normal and gloss maps on lit surfaces (slice 5)

`material.inc` already builds the cotangent frame from derivatives and samples
`_norm` / `_gloss`.  Under `r_rtworld`, the realtime loop takes the perturbed
normal instead of the face normal for `dot(N, L)`, and `_gloss` adds
Blinn-Phong specular per realtime light (`r_gloss_exponent`,
`r_gloss_intensity` reused).  The fixed-vector trick stays the path with
`r_rtworld 0`.  Brightness on a flat normal map must equal slice 2's result
exactly (the identity the material commit already proves for its own trick).
Alias skins follow through `alias_dlight.inc` and their own tangent frame.

## 9. Performance budgets

Reference: the dev box's RTX 3060 at 1920x1080 (and 640x480 offscreen for
the headless evidence), retail cath / village2 / demo1 / demo2, fixed
vantages.  Budgets are deltas against the same vantage with the feature off:

| Slice | Budget (GPU, per frame) | Memory |
|---|---|---|
| 2, realtime unshadowed | +1.0 ms | grid +256 KB if widened |
| 3, point shadows, steady state | +1.5 ms on top of 2; at most `r_shadow_updates` cube redraws a frame | 48 MB default |
| 4, CSM | +2.0 ms | 12 MB (3 x 1024^2 D32F) |
| 5, normal + gloss | +0.5 ms on top of 2 | none new |

A slice that misses its budget by more than 50% after one round of
optimisation stops and reports, with the numbers, instead of shipping.

## 10. The three pathways, and `-gpu`

| Pathway | Plan |
|---|---|
| Desktop GL 4.3 | Reference.  Everything above. |
| `-gpu` SDL_GPU | Rides the same shaders (SPIR-V), compute and SSBOs (#340 P5b) and the cube shadow maps (P6b).  Each slice's evidence includes a `-gpu` run.  The struct change in section 5 goes through `RG_Reflect` like every other SSBO change. |
| GLES 3.0 / WebGL2 | No SSBOs, no compute, so no froxel grid.  Slice 1 (extraction, debug view) works.  Realtime shading is excluded at first: `r_rtworld` is refused with one console line.  A later forward path is possible (a UBO of the 16 nearest lights per draw, no clustering, no shadows), and is out of scope here. |
| WEBSOFT 8bpp | Excluded.  None of these files are compiled; nothing outside the GL renderer names their symbols, so the failure mode (a link error) cannot arise. |

## 11. Cvars

All default to the vanilla look.

| Cvar | Default | Slice | Meaning |
|---|---|---|---|
| `r_rtlights_show` | 0 | 1 | debug view: 1 markers, 2 + reach / cone, 3 through walls |
| `r_rtlights_list` (command) | | 1 | print the extracted set |
| `r_rtworld` | 0 | 2 | realtime world lighting from the extracted lights |
| `r_rtworld_lightmaps` | 0 | 2 | baked term scale on lit surfaces |
| `r_rtworld_models` | 1 | 2 | models lit by realtime lights while `r_rtworld` is on |
| `r_rtworld_stats` | 0 | 2 | per-frame active/culled/dropped counts |
| `r_rtworld_shadows` | 1 | 3 | shadow maps for realtime lights while `r_rtworld` is on |
| `r_rtworld_shadow_resolution` | 256 | 3 | cube face size |
| `r_rtworld_shadow_maps` | 64 | 3 | resident cube maps |
| `r_rtsun` | "" | 4 | override sun: pitch yaw intensity r g b |
| `r_rtsun_cascades` | 3 | 4 | CSM cascade count, 0 disables |
| `r_rtsun_resolution` | 1024 | 4 | cascade size |

## 12. Slices

Each its own PR from fresh `origin/master`, each with headless retail
screenshots described in its PR, frame times on and off, tests with mutants
for its deterministic parts, and all five nix targets plus the WEBSOFT link.

1. **Extraction and debug view.**  This document; `r_rtlights_parse.c`,
   `gl_rtlights.c`; `tools/test_rtlights_parse.py` (rules, the contribution
   function against `SingleLightFace`, a Python oracle on random lumps and on
   every retail map, mutants).  Refs #158.
2. **Realtime world lighting, no shadows** (sections 5, 6).  Test: the shader
   term against `RTL_Contribution` (the reference slice 1 ships) on a
   synthetic scene read back from the GPU, and an A/B against the baked
   lightmap on retail vantages, which must agree except where the bake's
   rays were blocked.
3. **Point-light shadow maps** (7.1).  Test: the existing leak oracle with
   realtime lights.
4. **CSM** (7.2).  Fixes #198.
5. **Normal and gloss maps on lit surfaces** (8).  Fixes #158.

## 13. Open questions for the maintainer

- `r_rtworld_models`: lighting models from realtime lights is the biggest
  visible change after the world itself.  Default on (with `r_rtworld`) is
  proposed; it is one line to flip.
- `r_rtsun` override on retail maps: useful for screenshots and testing #198,
  but it invents a sun the map never had.  Proposed as a cvar that is empty
  by default and not in the menu.
- jsh2color tinted plain `light` entities from nearby textures when it wrote a
  `.lit`.  The realtime path keeps them white.  Sampling the `.lit` near each
  light to recover a tint is possible and not planned.
