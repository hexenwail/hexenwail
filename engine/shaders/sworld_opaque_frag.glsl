/* sworld_opaque_frag -- sworld_frag's opaque-only twin: early_fragment_tests
 * and no discard.  Linked by gl_shader_world_opaque, bound for batches that
 * contain no fence/holey surfaces -- the world MDI pass, the brush-entity MDI
 * opaque pass, the DrawTextureChains fast path and the R_DrawBrushModel fast
 * path -- which is most of the world.  Recovers the Hi-Z benefit that was lost
 * in uhexen2-238u without re-introducing the fence-occludes-tree bug.
 * uhexen2-5c6r.  Moved from gl_shader.c's sworld_frag_opaque (#450, world
 * slice W2); the file is sworld_opaque_frag because EmbedShaders.cmake names
 * a stage by its _frag suffix.
 *
 * No #version line; gl_shader.c passes GLSL_WORLD_FRAG_HEADER, as for
 * sworld_frag.
 *
 * SAME BLOCKS AS sworld_frag, deliberately: the two are switched between by
 * glUseProgram and no call site knows which it has.  That used to mean the
 * same loose uniform names and types, re-uploaded per program; now it means
 * the same FragParams and WorldFrag declarations (uniforms.inc, world.inc) at
 * the same bindings, and every world draw path writes the whole of both
 * before it draws (R_SetWorldFrag), whichever program it bound.  This stage
 * reads a subset: no liquid warp (no liquid reaches it) and no alpha pair (no
 * discard, and its output alpha is always 1).  Most of the world draws
 * through THIS one, so leaving softemu out of it would have meant the modes
 * reached only fences and brush ents.  uhexen2-a5nn.3.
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

#ifndef GL_ES
/* GLSL ES 3.00 has no early_fragment_tests.  Safe here because nothing in this
 * stage discards; see sworld_frag for why its twin must never have it. */
layout(early_fragment_tests) in;
/* The sun's cascades (#158 slice 4); see sworld_frag. */
#define SUNSHADOW
#endif

FRAG_TEX(0) uniform sampler2D u_texture0;   /* diffuse */
FRAG_TEX(1) uniform sampler2D u_texture1;   /* lightmap atlas */
FRAG_TEX(2) uniform sampler2D u_texture2;   /* fullbright mask */
FRAG_TEX(3) uniform sampler2D u_texture3;   /* normal map, flat sentinel when absent (uhexen2-mfql) */
FRAG_TEX(4) uniform sampler2D u_texture4;   /* ORM or gloss, black sentinel when absent */
/* jsHexen2 TextEff maps (#808); see sworld_frag. */
FRAG_TEX(5) uniform sampler2D u_caustictex;
FRAG_TEX(6) uniform sampler2D u_detailtex;
#ifndef GL_ES
/* Desktop only, as in sworld_frag. */
/* u_lightgrid: lightgrid.inc, after the samplers under VULKAN (#340 P7c) */
FRAG_TEX(7) uniform sampler2D u_lmlayer1;
FRAG_TEX(8) uniform sampler2D u_lmlayer2;
FRAG_TEX(9) uniform sampler2D u_lmlayer3;
FRAG_TEX(10) uniform highp samplerCubeArrayShadow u_dlshadowmap;   /* #97 P4 */
#endif
/* jsHexen2 TextEff shine and overlay maps (#809), TEXEFF variant only; see
 * sworld_frag. */
#ifdef TEXEFF
FRAG_TEX(11) uniform sampler2D u_shinytex;
FRAG_TEX(12) uniform sampler2D u_rustytex;
#endif
/* After the TextEff pair, so theirs keep their numbers. */
#ifdef SUNSHADOW
#ifdef TEXEFF
FRAG_TEX(13) uniform highp sampler2DArrayShadow u_sunshadowmap;
#else
FRAG_TEX(11) uniform highp sampler2DArrayShadow u_sunshadowmap;
#endif
#endif
/* The deluxemap atlas (#1304 L3; material.inc WorldLightDir), unit
 * DELUXEMAP_TMU, both tiers.  Last, so every other sampler keeps its number. */
#ifdef TEXEFF
FRAG_TEX(14) uniform sampler2D u_deluxemap;
#else
FRAG_TEX(12) uniform sampler2D u_deluxemap;
#endif

FRAG_IN(0) in highp vec2 v_texcoord;    /* highp: see sworld_vert (uhexen2-mfql) */
FRAG_IN(1) in highp vec2 v_lmcoord;     /* see sworld_frag */
FRAG_IN(2) in vec4 v_color;
FRAG_IN(3) in float v_fogdist;
FRAG_IN(4) in vec2 v_worldxy;
FRAG_IN(5) in highp vec3 v_eyepos;      /* highp: see sworld_vert (uhexen2-mfql) */
#ifdef TEXEFF
FRAG_IN(6) in highp vec3 v_localview;   /* TextEff shine (#809), see sworld_vert */
#endif
FRAG_IN(7) flat in float v_surface;
FRAG_OUT(0) out vec4 fragColor;

#include "bicubic_lm.inc"
#include "caustics.inc"
#include "span_uv.inc"
#include "softemu_noise.inc"
#include "material.inc"
#ifdef TEXEFF
#include "texteff.inc"
#endif
#ifndef GL_ES
#ifdef TEXEFF
#define LIGHTGRID_SSBO_SLOT 16
#else
#define LIGHTGRID_SSBO_SLOT 14
#endif
#include "lightgrid.inc"
#define DLSHADOW_UBO_SLOT 2
#include "dlshadow.inc"
#include "world_dlight.inc"
#include "lmstyles.inc"
#endif

void main() {
    highp vec2 tc = v_texcoord;     /* see sworld_frag (#176) */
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
    /* Offset mapping (#1304 M1); see sworld_frag.  stc keeps the surface's
     * own coordinate for the material frame. */
    highp vec2 stc = tc;
    if (u_offsetmap.x > 0.0) tc = OffsetMapUV(u_texture3, tc, v_eyepos, u_offsetmap.x, u_offsetmap.y);
    float lodbias = (u_softemu.w > 0.0) ? ((u_softemu.y > 0.0) ? -1.0 : -0.5) : 0.0;
    vec4 tex = texture(u_texture0, tc, lodbias);
    vec2 lmsize = vec2(textureSize(u_texture1, 0)) * 16.0;
    highp vec2 lmuv = lmc;
    if (u_softemu.w > 0.0)
        lmuv = (floor(lmuv * lmsize) + 0.5) / lmsize;
    vec4 lm = (u_lightmap_bicubic > 0.5)
        ? BicubicLightmap(u_texture1, lmuv)
        : texture(u_texture1, lmuv);
#ifndef GL_ES
    /* Before banding and the debug views; see sworld_frag. */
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
                                           RtMaterialAt(u_texture3, u_texture4, tc, stc, v_eyepos,
                                                        u_material, rtORM, tex.rgb), rtspec);
    else if (u_dlight_scale > 0.0) lm.rgb = ClusteredDlight(lm.rgb, v_eyepos);
    else if (u_rtworld.x > 0.5) lm.rgb = max(lm.rgb, u_rtmin);
#endif
    if (u_softemu.y > 0.0)
        lm.rgb = floor(lm.rgb * 63.0 + 0.5) * (1.0/63.0);
    lm.rgb = mix(lm.rgb, vec3(1.0), u_lightdebug.x);    /* uhexen2-isq7 */
    tex.rgb = mix(tex.rgb, vec3(1.0), u_lightdebug.y);
#ifdef TEXEFF
    /* jsHexen2 TextEff shine and overlay (#809), per texture; the same
     * code as sworld_frag's, which says why. */
    vec3 shine = vec3(1.0);
    if (u_shiny.x > 0.0 && u_lightdebug.y < 0.5) {
        highp vec3 sn = normalize(cross(dFdx(v_localview), dFdy(v_localview)));
        if (dot(sn, v_localview) < 0.0) sn = -sn;
        shine = texture(u_shinytex, ShinyUV(v_localview, sn, u_shiny.yzw)).rgb * u_shiny.x;
    }
    if (u_rusty > 0.0 && u_lightdebug.y < 0.5) {
        vec4 rust = texture(u_rustytex, tc * u_rusty);
        tex.rgb = mix(tex.rgb, rust.rgb, rust.a);
    }
#endif
    /* Skip the tangent frame and both reads when disabled. Keep ORM's
     * occlusion and energy split out of the raw texture/lightmap views. */
    highp vec3 matspec = vec3(0.0);
    bool useORM = u_wfmaterial.w > 0.5;
#ifndef GL_ES
    /* Already in lm, per light; the highlight as MaterialShade's below. */
    if (rtmat) matspec = rtspec * (1.0 - u_lightdebug.y);
    else
#endif
    if ((u_material.x > 0.0 || u_material.y > 0.0) &&
        (!useORM || max(u_lightdebug.x, u_lightdebug.y) < 0.5)) {
        /* The deluxemap's direction (#1304 L3), or the fixed one through
         * its own call: material.inc WorldLightDir says why. */
        highp vec4 m;
        if (u_deluxe > 0.5)
            m = MaterialShadeLt(u_texture3, u_texture4, tc, stc, v_eyepos,
                                WorldLightDir(u_deluxemap, lmuv, useORM),
                                u_material, useORM, tex.rgb);
        else
            m = MaterialShade(u_texture3, u_texture4, tc, stc,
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
    vec4 color = tex * lm * v_color;
    /* TextEff detail and caustics (#808); see sworld_frag. */
    if (u_detail.x > 0.0 && u_lightdebug.y < 0.5)
        color.rgb *= DetailModulate(u_detailtex, u_texture0, tc, v_texcoord, v_surface, u_detail);
    color.rgb *= u_overbright;      /* Ironwail-style overbright (uhexen2-f29y) */
    vec3 fb = texture(u_texture2, tc).rgb * (1.0 - u_lightdebug.y);
    color.rgb += fb;
    color.rgb += matspec;
#ifdef TEXEFF
    /* The shine multiplies everything the wall shows, fullbright and gloss
     * included, as jsHexen2's 2x modulate pass over the framebuffer did. */
    if (u_shiny.x > 0.0)
        color.rgb *= shine;
#endif
    if (u_caustics.x > 0.0) {
        if (u_caustics_tex.x > 0.0) {
            color.rgb *= CausticsModulate(CausticsTexel(u_caustictex, v_worldxy, v_texcoord, v_surface, u_caustics_tex), u_caustics.x);
        } else {
            float c = Caustics(v_worldxy, u_caustics.y);
            color.rgb += color.rgb * c * u_caustics.x;
        }
    }
    float fog = FogVisibility(v_fogdist, 1.0 / gl_FragCoord.w, u_fog_start, u_fog_density);
    color.rgb = mix(u_fog_color, color.rgb, fog);
    /* The DITHER == 1 tail; see sworld_frag for what the two noises are for. */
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
    fragColor = vec4(color.rgb, 1.0);
}
