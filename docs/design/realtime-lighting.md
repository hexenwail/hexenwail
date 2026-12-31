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

Unless marked otherwise, the rules come from `utils/light/entities.c` and
`ltface.c`. The C paths and symbols in this table refer to the
[original lighting tools at #1744](https://github.com/hexenwail/hexenwail/tree/05399a8d550d04dbf62067ff028b4fc69ae9fddf/utils)
(`rust: share Unix and Windows startup, platform backends and utility primitives`).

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
set, including nonzero distance fade settings and the intensity and size of
each configured corona.  Both GL tiers; WEBSOFT does not compile the file.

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

Measured before #1315: `r_rtworld 1` ran second in its process, so its
column also carries the static entities the first run left in the list
(7.2), and the deltas read high by however many a map has.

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
  is drawn once and kept until a caster in reach moves (the entity hash).
  Measured: with a still view the shadow pass is 0.00 ms on demo1
  (`r_speeds 2`), against 1.48 ms redrawing every map every frame.
- **Brush entities cast only where the compiler let them** (#1307).  Raven's
  light.exe and jsh2color trace the world model alone (`MakeTnodes
  (&dmodels[0])`), and ericw-tools traces a brush entity only when it says
  `_shadow 1`.  So a door, a lift or a turning wheel cast no shadow in the
  bake, and a map light takes the shadow only of a brush entity whose lump
  entry has `_shadow` above 0 (`RTL_BrushCasts`; a retail lump has none).
  The dynamic lights keep every brush entity's shadow, as before.  This was
  first a cost: sot's mill turns its sails and wheels through the reach of a
  torch inside the windmill and of a 1/x light reaching the whole map, and
  the hash redrew all three maps nearly every frame for a shadow the map
  never had.
- **Per face, and the world kept.**  The entity hash is one hash per cube
  face, of the casters drawn into that face (the same `SH_FaceMask`), so a
  caster that moves redraws the faces it was in and is in, and the rest keep
  what they hold.  Only a map drawn exactly where the light is is redrawn in
  part; a light that moved is redrawn whole, as before.  And each slot keeps
  its world caster runs for the origin and radius they were collected about
  (`SH_WorldRuns`): a redraw of a light that has not moved draws them again
  without walking the BSP, which for a light reaching the whole map was most
  of the CPU cost of a redraw.  `r_shadowinfo` prints the faces each map
  redrew this frame.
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

Measured before #1315, several runs to a process, so the later columns
read high on a map with many static entities (7.2).

A/B against the baked lightmap (`r_lightmap 1`, share of pixels within 8
levels): demo1 89.7% unshadowed -> 95.8% shadowed, cath 72.7% -> 98.3%,
castle4 77.8% -> 94.6%, egypt1 89.4% -> 91.5%.

### 7.2 Sun and sky: cascaded shadow maps (slice 4, #198, built)

Hexen II has no sun entity.  Candidates for a directional light:

1. **worldspawn keys** `_sunlight`, `_sun_mangle`, `_sunlight_color`
   (tyrlite, jsh2color, ericw-tools), and ericw-tools' `_sun 1` light
   entities.  Unambiguous when present; extracted in slice 1 (`RTW_SUN`).
   **No retail map has one, but 35 of 117 community maps on the dev box do**,
   so CSM is for community content first.
2. **Sky-surface derived.**  A sky texture has no direction, so the direction
   would be invented.  ericw-tools' `_sunlight2` is a dome (light from every
   sky direction), which a single shadow map cannot represent.  Rejected.
3. **A user override**, `r_rtsun "yaw pitch light [r g b]"` (the order of
   `_sunlight_mangle`), default empty: for trying the sun on a map that has
   none.  It is a console cvar, not archived and not in the menu.

**The term.**  light.exe added `_sunlight * ((1 - s) + s cos)` to a luxel
whose ray toward the sun reached a sky face, nothing to one facing away, with
no falloff.  `R_RTLights_Sun` scales that as every light is scaled
(`RTL_RANGESCALE`, then lightstyle 0, as the engine scales every style-0
luxel), and `SunTerm` (world_dlight.inc) evaluates it in the world stages,
outside the froxel loop: it seeds `ClusteredDlight`'s static sum, so the
minlight floor and a dark dynamic light see it as they see a map light.  `s`
is the `_sun` entity's `_anglescale`, else worldspawn's, else 0.5.

**The ray.**  Up to four cascades (`r_rtsun_cascades`, default 4), each
`r_rtsun_resolution` (1024) square, in one D16 2D array at `SUNSHADOW_TMU`
(19).  What was built, and why it differs from the plan:

- **The cube maps' program.**  The cascades are drawn with `sshadow_vert` /
  `sshadow_frag`, the program that draws the cube maps: their depth is the
  length of the light-relative position, so the cascade's model matrix
  squeezes the two lateral axes by 1/8192 and its projection stretches them
  back.  The length is then the depth along the light to under 0.01 units,
  and the same light-facing push serves both.  No new program, no new
  shader, no new pipeline under `-gpu`.
- **Sky-opened, not cleared lit.**  light.exe's ray was lit only when it
  reached a SKY face; a ray that met solid was dark whether or not a face
  bounded that solid.  A brush that touches the sky or the void has no face
  there, so a cascade cleared to "lit" let the sun through every wall top
  and drew a lit line along the foot of every wall in shadow.  So a cascade
  starts dark (depth 0), the world's sky faces (`SURF_DRAWSKY`, which the
  world VBO leaves out, so their own buffer) are drawn at a depth past every
  receiver with depth test off, and then the world is drawn both sides with
  `GL_LESS`.  A column is lit only where a sky face opens it and nothing
  stands between.
- **Eye-centred, snapped.**  Each cascade holds the sphere round the eye that
  the view reaches to its split (PSSM, lambda 0.9, the far split
  `r_rtsun_distance` or the world's diagonal), so turning never moves it.
  Its square is a quarter wider than that sphere and its centre snaps to an
  eighth of it in whole texels: the shadows do not swim, and a cascade is
  redrawn only when the eye has moved that far (cached like the cube maps,
  under `r_shadow_cache`).
- **Culled casters.**  A caster is drawn into a cascade only if its box,
  projected across the sun, meets the cascade's square.
- **Filtering.**  Four hardware 2x2 compares half a texel apart (a 3x3
  footprint), the lookup moved 1.5 texels along the face's normal and the
  reference one unit nearer, both scaled by `r_shadow_bias`.
- **Desktop only, and not in one variant.**  The ES tier has no shadow maps.
  The reflective-water OIT twin already uses all 16 of SDL_GPU's sampler
  slots, so it has no sun (a translucent water surface lit by the sun keeps
  its baked light).  The sampler follows each variant's own samplers, so
  theirs keep their numbers.
- **Not built: brush-entity and model casters.**  The compiler's sun rays
  passed through brush entities and models (`_shadow` aside), so neither
  casts the sun here either.  Fidelity first.

**What it does not reproduce.**  `_sunlight2` (the sky dome), `_bounce` and
`_dirt` are baked-only, and on the community maps that use them they carry
most of the outdoor light: egypt (sot) is lit by the dome where the sun does
not reach, so under `r_rtworld 1` those areas fall to minlight.  A second
ericw-tools sun (`numsuns` > 1) is counted, and only the first is used.
`_sunlight_penumbra` is not reproduced; the edges are as soft as the 3x3
filter makes them.

Measured at 1920x1080, RTX 3060, `timerefresh` (ms/frame; the view spins),
one run per process, the median of three rotated rounds.  "No sun" is
`r_rtsun "0 0 0"`, the last column `r_shadow_cache 0`.  Remeasured for #1315;
the first table measured each map in one process, where every run after the
first, and each run's own later views, drew the static entities again (below):

| Map (spawn) | `r_rtworld 0` | 1, no sun | 1, sun | sun, every cascade and map redrawn every frame |
|---|---|---|---|---|
| pass (karma2) | 1.673 | 1.448 | 1.802 | 1.841 |
| transtest (karma2) | 1.311 | 1.974 | 2.126 | 2.257 |
| egypt (sot) | 1.173 | 0.982 | 1.271 | 15.610 |
| keep (sot) | 1.182 | 1.979 | 1.928 | 16.288 |
| mill (sot) | 1.522 | 1.801 | 1.849 | 21.630 |
| demo1 (retail, no sun) | 1.447 | 2.153 | 2.193 | 2.193 |

Read the columns against each other, not against older tables.  Another
process held 11.3 of the card's 12 GB the whole time, so the engine's
buffers spilled to system memory: every column is higher than an idle card
gives, and the last one most, since it redraws every cube map and cascade
each frame.  The run-to-run spread is about 0.3 ms, which is as large as
most gaps between the first four columns.

What changed (#1315): the renderer's world walk appends the static entities
it reaches to the entity list, and only the next client frame empties it.
`timerefresh` renders its 128 views in one host frame, so each view stored
every static entity again and drew them all, and a second `timerefresh` in
the process started from where the first left off.  mill has enough static
entities to show it.  Three runs in one process, baked, went 5.6, 12.3 and
18.9 ms before the fix, and 1.6, 1.4 and 1.3 after it.
`CL_VisEdictsForRender` puts the list back to the client frame's own at
the top of each `R_RenderView`.  A real frame renders once per client frame,
so play is unchanged: mill and demo1 frames are pixel-identical before and
after.  The tables in 6 and 7.1 were measured the old way too, and read
high on a map with many static entities.

The mill row was also the realtime path (#1307).  Run once per process
before that fix, mill was 13.0 ms realtime against 5.4 baked.  Three maps
redrew nearly every frame: the 1/x light reaching the whole map, for the
wheels turning in a corner of its reach, and the two torches inside the
windmill, all six faces, for the sails.  None of those casters cast in the
bake (7.1).  With brush casters held to the compiler's rule and maps redrawn
by the face, a 10 s timedemo spinning in the mill (`r_speeds 2`, median of
four rotated rounds) went from 5.32 to 3.74 ms against 3.43 baked; the
shadow prepare went from 2.7 ms of CPU a frame to 0.08.

With the cache the sun costs -0.05 to 0.35 ms, within the spread.  A/B against the baked
lightmap (`r_lightmap 1`, pixels within 8 levels): pass 29.5% without the sun
-> 76.4% with it (mean 166.2 baked, 169.4 realtime); egypt 8.3% -> 47.7%,
the rest being the dome.  Under `-gpu` the realtime frame on pass differs
from GL's by as much as the baked one does (PSNR 29.5 against 28.9 dB).

The point-light cube maps (7.1) are not CSM: #198 is only the sun.

## 8. Normal and gloss maps on lit surfaces (slice 5, built)

`material.inc` builds the cotangent frame from derivatives and samples
`_norm` / `_gloss` / `_orm`.  With `r_rtworld 0` a world face carries no light
direction, so `MaterialShade` fakes one (`MAT_LIGHTDIR`) and scales the whole
lightmap by the relief it gives.  That path is unchanged: with `r_rtworld 0`
the world renders byte-identical to slice 4, materials or not.

Under `r_rtworld` every light has a direction, so the material is shaded per
light, inside the sum (`world_dlight.inc`):

- `material.inc` splits `MaterialShadeCore` into `MaterialSample` (the two
  texture reads, once per pixel) and `MaterialEval` (the shading for one
  tangent-space direction).  `MaterialShade` and `MaterialShadeDir` call both,
  as before.
- `ClusteredDlightMat` is `ClusteredDlight` with the texel's material
  (`RtMaterialAt`: the sample and the frame, built once).  Each map light's
  term, the sun's and each dynamic light's is shaded by `RtRelief` with its own
  direction, `lpos - p` (the sun's `u_sundir`), turned into eye space and then
  into the frame.  Relief scales that light's term; its highlight is weighted
  by that light's colour and summed separately.
- The light with no direction -- the minlight floor, and the share of the
  lightmap `r_rtworld_lightmaps` keeps -- takes no relief and no highlight.
  An ORM texel still occludes it, splits its energy and reflects F0 from it
  (`RtAmbient`), as `MaterialORM` does with no direct lobe.  `RtFold` is the
  slice 2 fold with that split; with no material it is the slice 2 fold
  verbatim.
- Dark dynamic lights and negative map lights subtract; they take no relief,
  since there is nothing to redistribute.
- The highlight sum is brought back to the clamped light's scale (divided by
  the brightest channel when that passes 1), because `MaterialShade` weights its
  highlight by the clamped lightmap.  The world stage adds it where
  `MaterialShade`'s went, and the fixed-direction block is skipped.
- `ClusteredDlight` is `ClusteredDlightMat` with the material off, so every
  other caller and the material-free path compile to slice 2's arithmetic.

A flat normal gives exactly slice 2's brightness: each light's ratio is
`Lt.z / Lt.z`.  A pack's flat `128,128,255` texel decodes to a normal 0.4%
off true, which moves a pixel by at most one level, the same as it does with
`r_rtworld 0`.

Models keep `MaterialShadeDir` and the direction they already have: they are
lit by the light grid and the dynamic lights, not the map lights (section 6),
so there is no per-light sum on the alias side to shade.

The GLES tier has no light grid and never sees this path.
`tools/test_rtmaterial.py` compiles the shader code as C++ against an oracle
of this section, and checks that a flat map is slice 2, that relief follows
every kind of light, and the stage pins, with mutants.

## 9. Performance budgets

Reference: the dev box's RTX 3060 at 1920x1080 (and 640x480 offscreen for
the headless evidence), retail cath / village2 / demo1 / demo2, fixed
vantages.  Budgets are deltas against the same vantage with the feature off:

| Slice | Budget (GPU, per frame) | Memory |
|---|---|---|
| 2, realtime unshadowed | +1.0 ms | grid +256 KB if widened |
| 3, point shadows, steady state | +1.5 ms on top of 2; at most `r_rtworld_shadow_updates` cube redraws a frame | 12.6 MB default (64 cubes at 128, shared with the dynamic lights) |
| 4, CSM | +2.0 ms | 8 MB (4 x 1024^2 D16) |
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
| `r_rtsun` | "" | 4 | override sun, not archived: yaw pitch light [r g b] |
| `r_rtsun_cascades` | 4 | 4 | sun cascades while `r_rtworld` is on, 0 no sun |
| `r_rtsun_resolution` | 1024 | 4 | cascade size, 128..4096 |
| `r_rtsun_distance` | 0 | 4 | how far the last cascade reaches, 0 the whole map |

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
4. **CSM** (7.2).  `tools/test_rtsun.py`: the cascade geometry (every view
   point inside the map, the pass's depth equal to the receiver's, the snap
   on the texel grid and stable under a walk), the splits, the caster cull,
   `R_RTLights_Sun` and the shader's `SunTerm` / `SunShadow` (compiled as
   C++ through a GLSL shim) lifted and run against oracles; pins on the
   sky-opened draw; mutants.  `test_world_frag_block.py` now checks the
   sampler layout of every variant.  Fixes #198.
5. **Normal and gloss maps on lit surfaces** (8).  `tools/test_rtmaterial.py`:
   `ClusteredDlightMat` with `material.inc`'s shading, compiled as C++
   through a GLSL shim, against an oracle on random light sets (map,
   dynamic, dark, sun; plain and ORM materials); a flat map equal to slice 2;
   relief that follows every kind of light; stage pins; mutants.  Fixes #158.

## 13. Questions, and what was decided

Settled by fidelity to what the compiler baked, none of which changes the
default look (every switch is off):

- **`r_rtworld_models`**: models keep the baked sample `R_LightPoint` reads,
  which is what the compiler's lightmap gave them.  Realtime model light is
  not built (section 6).
- **`r_rtsun` override on retail maps**: retail maps have no sun, so none is
  invented.  Slice 4 lights only maps whose lump names one; the override
  stays out of the menu, unarchived and empty by default.
- **The sun's casters**: the world only.  The compiler's sun rays passed
  through brush entities and models, so neither casts the sun (7.2).
- **Where no sky face opens the column**: dark, as light.exe's ray that met
  solid was, not lit as an empty depth map would say (7.2).
- **jsh2color's tint on plain lights**: recovered from the `.lit` under each
  light (section 6).
