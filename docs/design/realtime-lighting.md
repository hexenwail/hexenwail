# Realtime lighting path (#158, #198)

Status: design; slice 1 (extraction) and slice 2 (realtime world, no
shadows) landed; slice 3 (point-light shadows) built.  Refs #158 (epic) and #198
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

## 5. The light manager and culling (slice 2, landed)

Several hundred lights per map against a 128-light froxel mask, shared with up
to 128 dynamic lights, means a per-frame active set.

**At map load** (`R_RTLights_NewMap`), per light: a bit set of the leaves its
sphere touches (a BSP walk with the sphere, in `Mod_LeafPVS`'s layout), cut
to the leaves the light's own leaf can see.  What the compiler lit it reached
by a ray from the light, so every lit point is in a leaf the light's PVS
holds.

**Per frame** (`R_RTLights_Select`, from the cluster gather), a light is
active when:

1. its style value is non-zero (an off switchable light costs nothing);
2. one of its leaves is in the view leaf's PVS (`Mod_LeafPVS (r_viewleaf)`,
   not `visframe`, because the gather runs in `R_SetupGL`, before
   `R_MarkLeaves`; `r_novis` keeps every light);
3. its sphere is not wholly behind a frustum plane.

Survivors are ranked by radius over distance (distance clamped at 1, ties by
index), and as many as the dynamic lights leave room for go into the grid.
**Dynamic lights keep their slots**; past the room, map lights drop and are
counted (`r_rtworld_stats 1` prints active, dropped and culled per frame).

**Grid capacity: measured, and the mask stays 128 bits.**  120 vantages on
ten retail maps (cath, village2, demo1, demo2, castle4, egypt1, meso2,
romeric1, tower, eidolon), the eye placed at every twelfth light's origin.
On the 99 where the PVS culled anything, the lights that survived PVS and
frustum were p50 24, p90 51, **p99 97**, max 106, under the "about 100"
the plan set for widening.  Every vantage that went over 128 culled nothing
by PVS, which is the eye in solid (noclip), where every light is "visible".
Widening to 256 bits would touch the compute pass, both shading loops, the
shadow block's per-light index and the SDL_GPU image, for no retail view
that needs it.

**Light struct.**  `Light` grew to 64 bytes in `lightgrid.inc`,
`lightcluster_comp.glsl` and `gpulight_t` (pinned):

```glsl
struct Light { vec3 origin; float radius; vec3 color; float minlight;
               vec3 spotdir; float spotcos; vec4 rt; };
```

A dynamic light has `rt.w` -1 and reads only the first two rows.  A map
light carries colour times rangescale, its angle scale in `minlight`, its
cone in `spotdir` / `spotcos` (-2: none) and `rt` = (signed intensity,
distance scale, formula, style).  Floats, not a `uint kind`, so one layout
serves GL, ES and SPIR-V without integer packing.  The compute pass still
reads only origin and radius.

## 6. Shading model and the lightmap (slice 2, landed)

Forward+, in the existing loop: `ClusteredDlight` (world_dlight.inc)
evaluates `RTLightTerm` for each map light in the froxel, which is
`RTL_Contribution` (r_rtlights_parse.c) in GLSL:

```
add = f(light, d * atten) * ((1 - s) + s * dot(N, L))   in front of the face, inside the reach and cone
lm += add * 0.5 * LightStyles[style] * color * u_dlight_scale
```

`f` is light.exe's `light - x`, or the modern formulas.  The units are the
dynamic lights': a luxel byte at style 256 is what `(rad - d)` is for a
dynamic light, so the same `u_dlight_scale` puts both on the atlas's scale,
with `gl_overbright` either way.  `tools/test_rtlights_world.py` compiles
`RTLightTerm` as C++ and checks it against `RTL_Contribution` on 3004 cases.

**Order.**  Map lights are laid out before dynamic lights, so their sum is
complete by the first dynamic light's index; it is folded into `lm` there
(or at the end), floored at minlight.  A dark dynamic light then subtracts
from the whole static term, as it subtracted from the baked lightmap.

**Lightmaps on lit surfaces: off** (FTE's model).  Additive would double
every light.  `r_rtworld_lightmaps` (0..1, default 0) scales the baked term
back in, for maps whose bake holds light no entity describes (ericw-tools
bounce, surface lights, the sun until slice 4).

**Minlight**: worldspawn `light` / `_minlight` on modern lumps.  The
compiler raised each style-0 luxel to it, so the shader takes
`max(sum, minlight)`, not a sum.  karma2's valley (minlight 100) reads 100
in every unlit corner, as its lightmap does.

**Clamping.**  The bake clamps each style's map at 255 before styles combine;
the shader can only clamp the sum.  Visible only where two styles overlap at
full scale; recorded, not fixed.

**Alias models keep the baked light.**  `R_LightPoint` reads the compiler's
lightmap under a model, and that is what the map gave it; the realtime pass
does not change it, so `alias_dlight.inc` skips map lights (and the alias
grid lookup now runs only when there are dynamic lights).  This answers the
section 13 question by fidelity: realtime model lighting (`r_rtworld_models`)
is not built.  It would change how every monster looks, with nothing in the
bake to match against.

**.lit tint.**  On a map with a `.lit`, a light with no `_color`, no torch
colour and not dark takes the hue of the `.lit` under it (`R_LightPointColor`,
brightest channel 1).  jsh2color coloured such lights from the textures they
lit, or 255 225 200 when none did, and the lump keeps neither; the `.lit`
does.  ericw-tools leaves them white and its `.lit` reads white there: on
karma2's valley, lake and columbia, all 14 such lights come back 1 1 1.
No jsh2color-built map is on the dev box, so the tinted case is pinned by
the test but not yet seen on screen.

**What stays baked**: sky, unlit liquids, fullbright texels, models, and
every surface with `r_rtworld 0`, under `r_fullbright`, or on a frame the
grid could not be built (the switch is set only with a live grid).  Lit
liquids take realtime light like any lit surface.  Brush entities (doors,
platforms) are lit from where they are now.

**Measured** (RTX 3060; GPU idle beforehand; `timerefresh` medians of five,
r_rtworld 0 against 1, same process; with `r_lightmap 1`, the share of
pixels within 8 levels of the baked lightmap):

| Vantage | 1280x720 | 1920x1080 | Pixels within 8 of baked | Where they differ |
|---|---|---|---|---|
| demo1 spawn | 0.628 / 0.642 ms | 0.623 / 0.766 ms | 88.3% | 7.6% brighter: unshadowed |
| cath spawn | 0.729 / 0.793 ms | 0.743 / 0.924 ms | 68.9% | 23.5% brighter: unshadowed |
| castle4 spawn | | 0.491 / 0.624 ms | | |
| village2 spawn | | 0.517 / 0.577 ms | | |
| karma2 valley | 1.443 / 1.435 ms | | 88.0% | 11.9% darker: the sun (slice 4) |

Every cost is under the +1.0 ms budget.  The worst A/B is wherever the bake
had shadows, which is slice 3's job; darker only where the bake had light
no entity gives (the sun).

## 7. Shadows

### 7.1 Point lights (slice 3, built)

light.exe gave a luxel a light's term only if `TestLine` found no solid between
them.  Under `r_rtworld` that ray is a lookup into a depth cube map drawn from
the light: `gl_shadow.c`'s maps (#97), which the map's lights now share with
the dynamic lights.  In `ClusteredDlight` a map light's `RTLightTerm` is scaled
by `DlShadowFactor` before it joins the static sum, so the fold, the minlight
floor and a dark dynamic light's subtraction all see the shadowed term.

What was built, and why it differs from the plan above it:

- **One array, not two.**  The plan was a second cube array.  The existing one
  grew instead: `SHADOW_MAX_MAPS` 16 -> 64, and the DlShadow block names a
  layer with 8 bits (`u_dlslayers` four `ivec4`, 1120 bytes, was 304).  The
  array holds `r_shadow_maxlights` (8) plus `r_rtworld_shadow_maps` (56): 64
  cubes at the default `r_shadow_resolution` 128 is 12.6 MB of D16.  A
  second array would have been a second sampler in every world and alias
  program for no gain.  The array halves its resolution before it passes
  256 MB (64 cubes at 1024 would be 805 MB; 16 at 1024, the most there was
  before, still fits).
- **Each kind its own cap and budget.**  Candidates are ranked together (the
  existing radius / distance score, in-frustum first), then taken best first
  with at most `r_shadow_maxlights` dynamic lights and
  `r_rtworld_shadow_maps` map lights, so neither crowds the other out.  Map
  lights redraw at most `r_rtworld_shadow_updates` (16) maps a frame, apart
  from the dynamic lights' `r_shadow_updates`.
- **Cached by name.**  The gather names map light *n* `-2 - n`
  (`R_LightCluster_GetLight`), stable whatever the frame's list order, and the
  cache keys it with `SH_KEY_MAPLIGHT`.  A map light does not move, so its map
  is drawn once and kept until a brush entity in reach moves (the existing
  entity hash).  Measured: with a still view the shadow pass is 0.00 ms on
  demo1 (`r_speeds 2`), against 1.48 ms redrawing every map every frame.
- **No small-light threshold.**  FTE's 50-unit cut was to be measured.  It is
  not needed: the cap ranks small far lights last, and the cache makes a kept
  map free.  Every light the selection keeps can have a map.
- **No model casters for map lights.**  The compiler drew no model's shadow
  and the models keep the baked light (section 13), so `SH_AliasCasts` turns
  a map light down and `SH_GatherAlias` gathers no model for one.  Fidelity
  first, and it removes the per-frame redraw the split layer was for.
- **What it does not do.**  A map light with no map yet (its first frames in
  view, past the update budget) is unshadowed until drawn, as a dynamic light
  is.  Shadows come from the cube map's 128-texel faces with 2x2 PCF, so their
  edges are sharper and blockier than the bake's 4x-sampled luxels; raise
  `r_shadow_resolution` for finer ones.

Measured at 1920x1080, RTX 3060, `timerefresh` medians (ms/frame; the view
spins, so maps come and go):

| Vantage | `r_rtworld 0` | 1, no shadows | 1, shadows | every map every frame |
|---|---|---|---|---|
| demo1 spawn | 0.615 | 0.794 | 0.946 | 1.162 |
| cath spawn | 0.777 | 0.926 | 1.022 | 1.448 |
| castle4 courtyard | 4.306 | 4.304 | 4.339 | 5.266 |
| village2 spawn | 0.514 | 0.586 | 0.682 | 0.978 |
| egypt1 spawn | 0.334 | 0.731 | 0.881 | 1.027 |

A/B against the baked lightmap (`r_lightmap 1`, share of pixels within 8
levels): demo1 89.7% unshadowed -> 95.8% shadowed, cath 72.7% -> 98.3%,
castle4 77.8% -> 94.6%, egypt1 89.4% -> 91.5%.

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
| 3, point shadows, steady state | +1.5 ms on top of 2; at most `r_rtworld_shadow_updates` cube redraws a frame | 12.6 MB default (64 cubes at 128, shared with the dynamic lights) |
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
| `r_rtworld_stats` | 0 | 2 | per-frame active/culled/dropped counts, printed |
| `r_rtworld_shadows` | 1 | 3 | shadow maps for realtime lights while `r_rtworld` is on (needs `r_dlight_occlusion 2`, the desktop default) |
| `r_rtworld_shadow_maps` | 56 | 3 | cube maps for map lights, on top of `r_shadow_maxlights`; the face size is `r_shadow_resolution` |
| `r_rtworld_shadow_updates` | 16 | 3 | map-light cube redraws a frame, 0 unlimited |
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
2. **Realtime world lighting, no shadows** (sections 5, 6).
   `tools/test_rtlights_world.py`: the shader term compiled as C++ against
   `RTL_Contribution` (the reference slice 1 ships), the gather and the
   selection lifted and run, pins, mutants.  The A/B against the baked
   lightmap on retail vantages agrees except where the bake's rays were
   blocked (section 6's table).  The GPU readback the plan named became the
   C++ compile: it tests the same function exactly, with no GPU in CI.
3. **Point-light shadow maps** (7.1).  `tools/test_rtlights_shadow.py`:
   the choice, the array sizing, the keys and the casters lifted out of
   `gl_shadow.c` and run, pins, mutants; `test_dlshadow_block.py` checks the
   8-bit packing on random light sets.  The leak oracle
   (`tools/dlight-leak-check.sh`, `SHADOWS=1`) still passes every scene, so
   the dynamic lights' maps are unchanged.
4. **CSM** (7.2).  Fixes #198.
5. **Normal and gloss maps on lit surfaces** (8).  Fixes #158.

## 13. Questions, and what was decided

Settled by fidelity to what the compiler baked, none of which changes the
default look (every switch is off):

- **`r_rtworld_models`**: models keep the baked sample `R_LightPoint` reads,
  which is what the compiler's lightmap gave them.  Realtime model light is
  not built (section 6).
- **`r_rtsun` override on retail maps**: retail maps have no sun, so none is
  invented.  Slice 4 lights only maps whose lump names one; an override, if
  ever wanted for screenshots, stays out of the menu and empty by default.
- **jsh2color's tint on plain lights**: recovered from the `.lit` under each
  light (section 6).
