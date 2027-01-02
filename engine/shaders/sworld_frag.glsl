/* sworld_frag -- the world fragment stage: textured + lightmapped, fogged,
 * with the alpha-test discard fences and holey textures need.  Linked by
 * gl_shader_world (the cutout program: fences, underwater-fallback batches,
 * brush-entity fence passes, lit water and the GL_ImmEnd world batches) and
 * gl_shader_world_oit (the same, inside an OIT pass).  sworld_opaque_frag.glsl
 * is its early-Z twin for batches with nothing to discard.  Moved from
 * gl_shader.c's sworld_frag (#450, world slice W2); the vertex stage is
 * sworld_vert.glsl (slice W1), which fills the varyings below by name (the
 * plain arm of FRAG_IN emits no location) and, for SPIR-V, by location.
 *
 * No #version line; gl_shader.c passes GLSL_WORLD_FRAG_HEADER, the tier's
 * GLSL_FRAG_HEADER plus the froxel-grid sizes on desktop.  The OIT twin adds
 * "#define OIT 1", which swaps the colour output for oit.inc's outputs and
 * main() wrapper (#450 W3).
 *
 * NO early_fragment_tests HERE, and none may be added.  Early tests run depth
 * and stencil -- and write them -- BEFORE the fragment shader executes, and a
 * later `discard` cannot undo the depth write that already happened.  For an
 * alpha-tested fence (e.g. a func_illusionary bush), every cutout pixel still
 * wrote the bush's depth, occluding any entity drawn after at that pixel even
 * though no color was written there.  Visible on mill.bsp (SoT): bush
 * silhouette z-rejected the tree behind it.  uhexen2-238u.  The opaque twin
 * has no discard and takes them.
 *
 * The non-opaque uniforms that were loose are block members now: fog, the
 * alpha pair, overbright, bicubic, the caustics and the debug views in
 * FragParams (uniforms.inc), the material, warp, span cell, software
 * emulation, lightstyle mode and froxel lookup in WorldFrag (world.inc).  The
 * aliases keep the old names, so the body below is the literal's body.
 * sworld_opaque_frag reads the same blocks at the same bindings, so a call
 * site can switch between the two programs without writing anything
 * different: every world draw path writes the whole set (R_SetWorldFrag).
 */
#ifdef VULKAN
/* u_lightgrid is a utexture3D there (lightgrid.inc, #340 P7c) */
#extension GL_EXT_samplerless_texture_functions : require
#endif
#include "layout.inc"
#define UNIFORMS_FRAG
#include "uniforms.inc"
#include "world.inc"
#include "fog.inc"

/* The sun's cascades (#158 slice 4; world_dlight.inc SunTerm), desktop only,
 * and never in the reflective-water OIT twin: that stage already uses all 16
 * of SDL_GPU's sampler slots.  There the sun adds nothing. */
#if !defined(GL_ES) && !(defined(WATER_REFLECTION) && defined(OIT))
#define SUNSHADOW
#endif

FRAG_TEX(0) uniform sampler2D u_texture0;   /* diffuse */
FRAG_TEX(1) uniform sampler2D u_texture1;   /* lightmap atlas */
FRAG_TEX(2) uniform sampler2D u_texture2;   /* fullbright mask (uhexen2-sjvf) */
FRAG_TEX(3) uniform sampler2D u_texture3;   /* normal map, flat sentinel when absent (uhexen2-mfql) */
FRAG_TEX(4) uniform sampler2D u_texture4;   /* ORM or gloss, black sentinel when absent */
/* jsHexen2 TextEff maps (#808), units TEXEFF_CAUSTIC_TMU / TEXEFF_DETAIL_TMU:
 * the current caustic frame and the detail texture, each a white sentinel
 * when the pack has none.  Both tiers, so ahead of the desktop-only block. */
FRAG_TEX(5) uniform sampler2D u_caustictex;
FRAG_TEX(6) uniform sampler2D u_detailtex;
#ifndef GL_ES
/* Clustered dynamic lighting (uhexen2-26bm) and GPU lightstyles (#439),
 * desktop only: both read the light-cluster SSBO, which the ES tier does not
 * have.  This was the GLSL_DLIGHT_DECL / GLSL_LMSTYLES_DECL splice, whose ES
 * arms were empty; GL_ES, which the ES compiler predefines, makes the same
 * choice. */
/* u_lightgrid, the per-froxel light bitmasks, is declared in lightgrid.inc:
 * under VULKAN it is a read-only storage texture, which SDL_GPU numbers
 * after every sampler (#340 P7c), so the samplers here count 0..10 densely. */
FRAG_TEX(7) uniform sampler2D u_lmlayer1;
FRAG_TEX(8) uniform sampler2D u_lmlayer2;
FRAG_TEX(9) uniform sampler2D u_lmlayer3;
/* The dynamic-light cube shadow maps (#97, P4; dlshadow.inc). */
FRAG_TEX(10) uniform highp samplerCubeArrayShadow u_dlshadowmap;
#endif
/* jsHexen2 TextEff shine and overlay maps (#809), units TEXEFF_SHINY_TMU /
 * TEXEFF_RUSTY_TMU, white sentinels on a texture with no class.  Only in the
 * TEXEFF variant (gl_shader.c GLSL_TEXEFF, chosen per view while r_shiny or
 * r_rusty is on), so with the effects off the GPU runs the stage as it was.
 * Never in the OIT twin: jsHexen2 draws neither on a translucent surface, and
 * that stage already uses 16 of SDL_GPU's 16 sampler slots.  After the
 * desktop block, so the Vulkan numbering stays dense (0..12, the sun 13). */
#ifdef TEXEFF
FRAG_TEX(11) uniform sampler2D u_shinytex;
FRAG_TEX(12) uniform sampler2D u_rustytex;
#endif

FRAG_IN(0) in highp vec2 v_texcoord;    /* highp: see sworld_vert (uhexen2-mfql) */
FRAG_IN(1) in highp vec2 v_lmcoord;     /* highp: SpanUV extrapolates it across a cell (#176) */
FRAG_IN(2) in vec4 v_color;
FRAG_IN(3) in float v_fogdist;
FRAG_IN(4) in vec2 v_worldxy;
FRAG_IN(5) in highp vec3 v_eyepos;      /* highp: see sworld_vert (uhexen2-mfql) */
#ifdef TEXEFF
FRAG_IN(6) in highp vec3 v_localview;   /* TextEff shine (#809), see sworld_vert */
#endif
FRAG_IN(7) flat in float v_surface;
#ifdef WATER_REFLECTION
FRAG_TEX(11) uniform sampler2D u_watertex;
#endif
/* After every variant's own samplers, so theirs keep their numbers. */
#ifdef SUNSHADOW
#if defined(TEXEFF)
FRAG_TEX(13) uniform highp sampler2DArrayShadow u_sunshadowmap;
#elif defined(WATER_REFLECTION)
FRAG_TEX(12) uniform highp sampler2DArrayShadow u_sunshadowmap;
#else
FRAG_TEX(11) uniform highp sampler2DArrayShadow u_sunshadowmap;
#endif
#endif
/* The deluxemap atlas (#1304 L3; material.inc WorldLightDir), unit
 * DELUXEMAP_TMU, both tiers.  After every other sampler, so theirs keep their
 * numbers, and never in an OIT twin: those already use SDL_GPU's 16 sampler
 * slots, so a translucent wall keeps the fixed direction. */
#ifndef OIT
#define DELUXEMAP
#if defined(TEXEFF)
FRAG_TEX(14) uniform sampler2D u_deluxemap;
#elif defined(WATER_REFLECTION)
FRAG_TEX(13) uniform sampler2D u_deluxemap;
#else
FRAG_TEX(12) uniform sampler2D u_deluxemap;
#endif
#endif
#ifdef OIT
#if defined(WATER_REFLECTION) || defined(SUNSHADOW)
#define OIT_TEX0 12
#else
#define OIT_TEX0 11
#endif
#define OIT_UBO 2
#include "oit.inc"
#else
FRAG_OUT(0) out vec4 fragColor;
#endif

#include "bicubic_lm.inc"
#include "caustics.inc"
#include "turb_uv.inc"
#include "span_uv.inc"
#include "softemu_noise.inc"
#include "material.inc"
#ifdef TEXEFF
#include "texteff.inc"
#endif
#ifdef WATER_REFLECTION
#include "waterreflect.inc"
#endif
#ifndef GL_ES
/* One past the samplers and u_lightgrid's storage texture.  With SUNSHADOW
 * and without OIT the deluxemap is one more sampler: the OIT twins, which
 * have none, count theirs through OIT_TEX_COUNT from the shorter numbers. */
#ifdef SUNSHADOW
#ifdef DELUXEMAP
#ifdef WATER_REFLECTION
#define LIGHTGRID_SSBO_SLOT 15
#else
#ifdef TEXEFF
#define LIGHTGRID_SSBO_SLOT 16
#else
#define LIGHTGRID_SSBO_SLOT 14
#endif
#endif
#else
#ifdef WATER_REFLECTION
#define LIGHTGRID_SSBO_SLOT 14
#else
#ifdef TEXEFF
#define LIGHTGRID_SSBO_SLOT 15
#else
#define LIGHTGRID_SSBO_SLOT 13
#endif
#endif
#endif
#else
#ifdef WATER_REFLECTION
#define LIGHTGRID_SSBO_SLOT 13
#else
#ifdef TEXEFF
#define LIGHTGRID_SSBO_SLOT 14
#else
#define LIGHTGRID_SSBO_SLOT 12
#endif
#endif
#endif
#include "lightgrid.inc"
#define DLSHADOW_UBO_SLOT 2
#include "dlshadow.inc"
#include "world_dlight.inc"
#include "lmstyles.inc"
#endif

void main() {
    /* The 1997 spans (#176) replace both coordinates, as the surface cache
     * baked light into the texture before the span loop ever sampled it. */
    highp vec2 tc = v_texcoord;
    highp vec2 lmc = v_lmcoord;
    if (u_spans > 0.0) {
        tc = SpanUV(v_texcoord, u_spans);
        lmc = SpanUV(v_lmcoord, u_spans);
        /* D_DrawSpans8 clamped s/t to the surface's extents; a shader cannot
         * see the face's lightmap rect.  Inside a cell the linear coordinate
         * overshoots the perspective one by up to half the cell's span, which
         * at a face edge would read past LM_GUTTER (gl_rsurf.c) into the next
         * face's light.  So the lightmap may depart from its perspective
         * coordinate by at most LM_GUTTER - 0.5 luxels (bilinear reads half a
         * luxel further, bicubic a whole one: 1.0 then); the texture, which
         * tiles, keeps the full span. */
        highp vec2 lmlim = ((u_lightmap_bicubic > 0.5) ? 1.0 : 1.5) / vec2(textureSize(u_texture1, 0));
        lmc = v_lmcoord + clamp(lmc - v_lmcoord, -lmlim, lmlim);
    }
    /* Lit water rides this program (uhexen2-a5nn.2), so the liquid warp has
     * to live here too.  u_turb.x is 0 for every other draw -- only
     * EmitWaterPolys raises it, and only under r_water_pixel_warp 1 -- so uv
     * is v_texcoord untouched for the whole world.  Everything keyed to the
     * diffuse texture space follows uv; the lightmap deliberately does not,
     * because warping the light along with the texture would drag the
     * shoreline shading around with the ripple. */
    highp vec2 uv = tc;
    if (u_turb.x > 0.0) uv = TurbUV(tc, u_turb);
    /* Water ripple map (#1304 W3), bound on unit 3 (u_texture3) during
     * EmitWaterPolys when r_water_ripples > 0.  Fetched before any discard. */
    float ripple_hi = 0.0;
    if (u_water_ripple.x > 0.0) {
        highp vec3 rip = (texture(u_texture3, v_worldxy * u_water_ripple.y).rgb * 255.0 - 128.0) / 127.0;
        uv += rip.xy * u_water_ripple.x;
        ripple_hi = rip.z * u_water_ripple.w;
    }
    /* Offset mapping (#1304 M1) moves every read keyed to the texture --
     * diffuse, fullbright, the material maps, TextEff's overlay and detail --
     * but not the lightmap, for the same reason as the warp, and the material
     * frame stays on the surface's own coordinate (suv): the offset one jumps
     * with the height, and a frame read off its derivatives would too. */
    highp vec2 suv = uv;
    if (u_offsetmap.x > 0.0) uv = OffsetMapUV(u_texture3, uv, v_eyepos, u_offsetmap.x, u_offsetmap.y);
    /* Negative LOD bias under softemu, as upstream: the 1997 rasteriser had
     * no trilinear blend, so biasing toward the sharper mip is closer to it
     * than letting the hardware pick.  -1 where the lightmap is banded too,
     * -0.5 otherwise; 0 (a no-op) when softemu is off. */
    float lodbias = (u_softemu.w > 0.0) ? ((u_softemu.y > 0.0) ? -1.0 : -0.5) : 0.0;
    vec4 tex = texture(u_texture0, uv, lodbias);
    /* Snap the lightmap coordinate to the luxel grid at 1/16 texel, which is
     * the resolution the software renderer interpolated light at.  Without
     * it the banded lightmap below still fades smoothly between luxels and
     * the effect reads as a posterised gradient rather than as bands. */
    vec2 lmsize = vec2(textureSize(u_texture1, 0)) * 16.0;
    highp vec2 lmuv = lmc;
    if (u_softemu.w > 0.0)
        lmuv = (floor(lmuv * lmsize) + 0.5) / lmsize;
    vec4 lm = (u_lightmap_bicubic > 0.5)
        ? BicubicLightmap(u_texture1, lmuv)
        : texture(u_texture1, lmuv);
#ifndef GL_ES
    /* GPU lightstyles (#439), then clustered dynamic lights, added to the
     * static lightmap sample before anything downstream sees it -- the CPU
     * path they replace baked into exactly this value, so banding, the debug
     * views, overbright and the material weighting all have to keep acting on
     * the sum.  uhexen2-26bm. */
    if (u_lmstyles.x > 0.5) lm = LMStyles(lm, lmuv);
    /* r_rtworld (#158): the map's lights replace its lightmap, which
     * ClusteredDlight sums in with the minlight floor. */
    if (u_rtworld.x > 0.5) lm.rgb *= u_rtworld.y;
    /* Under r_rtworld every light has a direction, so the normal and gloss
     * maps are shaded per light inside the sum (#158 slice 5), in place of
     * the fixed direction below.  The same test as the material block's. */
    bool rtORM = u_wfmaterial.w > 0.5;
    bool rtmat = u_rtworld.x > 0.5 && u_dlight_scale > 0.0 &&
                 (u_material.x > 0.0 || u_material.y > 0.0) &&
                 (!rtORM || max(u_lightdebug.x, u_lightdebug.y) < 0.5);
    vec3 rtspec = vec3(0.0);
    if (rtmat) lm.rgb = ClusteredDlightMat(lm.rgb, v_eyepos,
                                           RtMaterialAt(u_texture3, u_texture4, uv, suv, v_eyepos,
                                                        u_material, rtORM, tex.rgb), rtspec);
    else if (u_dlight_scale > 0.0) lm.rgb = ClusteredDlight(lm.rgb, v_eyepos);
    else if (u_rtworld.x > 0.5) lm.rgb = max(lm.rgb, u_rtmin);
#endif
    /* 64 light levels, which is what colormap.lmp had.  Upstream folds its
     * overbright doubling into the same expression; ours stays separate in
     * u_overbright, so the scale here is 1/63 rather than 2/63. */
    if (u_softemu.y > 0.0)
        lm.rgb = floor(lm.rgb * 63.0 + 0.5) * (1.0/63.0);
    /* r_fullbright / r_lightmap.  Applied to the samples rather than to the
     * final colour so everything downstream -- overbright, the fullbright
     * mask, caustics, fog, the alpha test -- keeps seeing a well-formed
     * value.  rgb only on the diffuse: tex.a still gates the alpha test, so
     * r_lightmap must not turn a fence into a solid sheet.  uhexen2-isq7. */
    lm.rgb = mix(lm.rgb, vec3(1.0), u_lightdebug.x);
    tex.rgb = mix(tex.rgb, vec3(1.0), u_lightdebug.y);
    /* Sample the fullbright mask BEFORE the alpha-test discard.  texture()
     * uses implicit dFdx/dFdy to pick the mip level; derivatives are
     * undefined in a 2x2 quad where some lanes have already discarded, so
     * sampling after discard produces dark outlines along fence/holey
     * edges (Ironwail 017fdd2).  Add fullbright contribution: palette-
     * index >= vid.fullbright pixels in the diffuse texture get rendered
     * at full intensity regardless of lightmap.  For surfaces with no
     * fullbright pixels the engine binds a 1x1 black sentinel at unit 2
     * so the sample contributes 0.  uhexen2-9a1l. */
    vec3 fb = texture(u_texture2, uv).rgb * (1.0 - u_lightdebug.y);
    /* jsHexen2 TextEff shine and overlay (#809), both per texture
     * (u_shiny / u_rusty, R_TextEff_BindWorldClass), fetched before the
     * discard for the reason above.  The shine's uv is jsHexen2's (ShinyUV)
     * from the face normal, which a planar face's derivatives give exactly,
     * turned to face the eye.  The overlay is blended into the diffuse by
     * its own alpha, at u_rusty repeats per texture repeat, so the light
     * falls on it as on the wall.  Both off in the r_lightmap view. */
#ifdef TEXEFF
    vec3 shine = vec3(1.0);
    if (u_shiny.x > 0.0 && u_lightdebug.y < 0.5) {
        highp vec3 sn = normalize(cross(dFdx(v_localview), dFdy(v_localview)));
        if (dot(sn, v_localview) < 0.0) sn = -sn;
        shine = texture(u_shinytex, ShinyUV(v_localview, sn, u_shiny.yzw)).rgb * u_shiny.x;
    }
    if (u_rusty > 0.0 && u_lightdebug.y < 0.5) {
        vec4 rust = texture(u_rustytex, uv * u_rusty);
        tex.rgb = mix(tex.rgb, rust.rgb, rust.a);
    }
#endif
    /* jsHexen2 TextEff maps (#808), fetched before the discard for the
     * reason above.  Detail: a grey grain around 0.5, so x2 is a modulate
     * that leaves the average where it was; tiled in the diffuse texture's
     * texel space (a Quake texel is about a world unit), u_detail.y repeats
     * per 256 texels. Negative scale selects repeats per base tile on
     * eligible dry faces. Off in the r_lightmap view. */
    vec3 detail = vec3(1.0);
    if (u_detail.x > 0.0 && u_lightdebug.y < 0.5)
        detail = DetailModulate(u_detailtex, u_texture0, uv, v_texcoord, v_surface, u_detail);
    vec3 causttex = vec3(0.5);
    float c = 0.0;
    if (u_caustics.x > 0.0) {
        if (u_caustics_tex.x > 0.0)
            causttex = CausticsTexel(u_caustictex, v_worldxy, v_texcoord, v_surface, u_caustics_tex);
        else
            c = Caustics(v_worldxy, u_caustics.y);
    }
    /* Skip the tangent frame and both reads when disabled. Keep ORM's
     * occlusion and energy split out of the raw texture/lightmap views. */
    highp vec3 matspec = vec3(0.0);
    bool useORM = u_wfmaterial.w > 0.5;
#ifndef GL_ES
    /* Already in lm, per light; the highlight as MaterialShade's below. */
    if (rtmat) matspec = rtspec * (1.0 - u_lightdebug.y);
    else
#endif
    if (u_water_ripple.x <= 0.0 && (u_material.x > 0.0 || u_material.y > 0.0) &&
        (!useORM || max(u_lightdebug.x, u_lightdebug.y) < 0.5)) {
        /* The deluxemap's direction (#1304 L3), or the fixed one through
         * its own call: material.inc WorldLightDir says why. */
        highp vec4 m;
#ifdef DELUXEMAP
        if (u_deluxe > 0.5)
            m = MaterialShadeLt(u_texture3, u_texture4, uv, suv, v_eyepos,
                                WorldLightDir(u_deluxemap, lmuv, useORM),
                                u_material, useORM, tex.rgb);
        else
#endif
            m = MaterialShade(u_texture3, u_texture4, uv, suv,
                              v_eyepos, u_material, useORM, tex.rgb);
        /* Weight the highlight by the lightmap BEFORE the relief term is
         * folded into it.  Relief redistributes the light that is already
         * arriving; applying it to the specular as well would count it twice
         * and make lit bumps bloom.  The r_lightmap debug view
         * (u_lightdebug.y) drops the highlight entirely, for the same reason
         * it drops the fullbright add -- that view is meant to show lighting
         * alone. */
        matspec = m.yzw * lm.rgb * (1.0 - u_lightdebug.y);
        lm.rgb *= m.x;
    }
#ifdef WATER_REFLECTION
    /* GL_ImmWaterVertex packs intensity, reflection UV and opacity.
     * Sample before discard, apply DST_COLOR, ONE before fog and OIT.
     * The planar reflection (#30) packs nothing: its vertex colour is the
     * plain (c, c, c, a), and it reads by screen position instead. */
    vec3 reflection = (u_water_planar > 0.0 ? WaterReflectSample(u_watertex, v_texcoord)
                                            : texture(u_watertex, v_color.gb).rgb) * (1.0 - u_lightdebug.y);
    vec4 color = tex * lm * v_color.rrra;
#else
    vec4 color = tex * lm * v_color;
#endif
    color.rgb *= detail;
    color.rgb *= u_overbright;      /* Ironwail-style overbright (uhexen2-f29y) */
    if (color.a < u_alpha_threshold) discard;
    color.rgb += fb;
    color.rgb += matspec;
    if (ripple_hi != 0.0)
        color.rgb = max(color.rgb + vec3(ripple_hi), vec3(0.0));
#ifdef WATER_REFLECTION
    if (u_water_planar > 0.0)
        color = WaterReflectBlend(color, reflection, WaterFresnel(u_water_eyeheight, v_fogdist));
    else
        color.rgb *= 1.0 + reflection;
#endif
#ifdef TEXEFF
    /* The shine multiplies everything the wall shows, fullbright and gloss
     * included, as jsHexen2's 2x modulate pass over the framebuffer did. */
    if (u_shiny.x > 0.0)
        color.rgb *= shine;
#endif
    /* Underwater or per-face caustics, sampled above. Applied as a brightness
     * multiplier so dark areas still receive a visible highlight band.
     * uhexen2-6bfm.  A TextEff frame modulates around its mean instead
     * (caustics.inc, #808). */
    if (u_caustics.x > 0.0) {
        if (u_caustics_tex.x > 0.0)
            color.rgb *= CausticsModulate(causttex, u_caustics.x);
        else
            color.rgb += color.rgb * c * u_caustics.x;
    }
    float fog = FogVisibility(v_fogdist, 1.0 / gl_FragCoord.w, u_fog_start, u_fog_density);
    color.rgb = mix(u_fog_color, color.rgb, fog);
#if defined(WATER_REFLECTION) && !defined(OIT)
    /* The refraction (#1304 W2), after the fog: the scene it shows was
     * fogged when the refraction drew it. */
    if (u_water_refract > 0.0)
        color = WaterRefractBlend(color, WaterRefractSample(u_watertex, v_texcoord));
#endif
    /* Texture-space dither.  Two noises blended by how much world space one
     * pixel covers: up close, white noise keyed to the LIGHTMAP coordinate,
     * so the grain sticks to the surface the way the software renderer's
     * per-luxel quantisation did; far away, where that grain would alias
     * into a shimmer, an ordered screen-space pattern instead.  Both are
     * applied in gamma space (the sqrt/square pair) because that is where
     * the palette quantisation downstream happens.  Ironwail
     * Quake/gl_shaders.h, the DITHER == 1 tail of its world shader.
     *
     * fwidth of the EYE-space position, not the world one upstream uses:
     * eye space is a rigid transform of world space, so the magnitude this
     * asks for is the same, and v_eyepos is the position this shader
     * actually has for a brush entity. */
    if (u_softemu.x > 0.0 || u_softemu.z > 0.0) {
        vec3 dpos = fwidth(v_eyepos);
        float farblend = clamp(max(dpos.x, max(dpos.y, dpos.z)) * 0.5 - 0.125, 0.0, 1.0);
        farblend *= farblend;
        color.rgb = sqrt(max(color.rgb, vec3(0.0)));
        float luma = dot(color.rgb, vec3(0.25, 0.625, 0.125));
        float nearnoise = tri(whitenoise01(lmuv * lmsize)) * luma * u_softemu.x;
        float farnoise = (u_fog_density > 0.0) ? SCREEN_NOISE() * u_softemu.z : 0.0;
        color.rgb += mix(nearnoise, farnoise, farblend);
        color.rgb *= color.rgb;
    }
    /* For cutout alpha-test (threshold > 0.5 = fence/holey, A2C enabled):
     * surviving fragments are by definition opaque, so force alpha=1 to
     * stop A2C from dithering their coverage based on the noisy
     * lightmap.a x tex.a x v_color.a multiply.
     * For non-cutout draws (threshold ~ 0.01): preserve actual alpha so
     * GL_BLEND with GL_SRC_ALPHA works for translucent surfaces.
     * OIT path always preserves alpha for weighted blending.
     * uhexen2-khsa r13: u_force_opaque_alpha replaces the threshold test.
     * See salias_frag for rationale. */
#ifdef OIT
    fragColor = color;
#else
    fragColor = vec4(color.rgb, u_force_opaque_alpha > 0.5 ? 1.0 : color.a);
#endif
}
