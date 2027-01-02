/* salias_frag -- the alias (model) fragment stage: textured, vertex-coloured,
 * fogged, with the per-batch effects the sprite, particle, warp-poly and
 * unlit-brush-poly batches that share gl_shader_alias switch on and off.
 * Moved from gl_shader.c's salias_frag (#450, slice S2 of the alias-family
 * plan on that issue).
 *
 * Linked by the immediate, skeletal and instanced alias programs and
 * their variants. The vertex stages are salias_vert.glsl,
 * sskeletal_vert.glsl and salias_inst_vert.glsl (#450 S1, S4, S3); all three
 * fill the varyings below by name (the plain arm of FRAG_IN emits no
 * location) and, for SPIR-V, by location.
 *
 * No #version line; gl_shader.c passes GLSL_ALIAS_FRAG_HEADER, the tier's
 * GLSL_FRAG_HEADER plus the froxel-grid sizes on desktop, with
 * "#define NOPERSP 1" appended for the affine (r_softemu) twins.  The OIT twins
 * add "#define OIT 1", which swaps the colour output for oit.inc's outputs
 * and main() wrapper (#450 W3).
 *
 * The non-opaque uniforms that were loose are block members now: fog, the
 * alpha pair, the caustics and the soft-particle parameters in FragParams
 * (uniforms.inc), the warp, span cell, material, light direction and froxel
 * lookup in AliasFrag (alias.inc).  The aliases keep the old names, so the
 * body below is the literal's body.
 */
#ifdef VULKAN
/* u_lightgrid is a utexture3D there (lightgrid.inc, #340 P7c) */
#extension GL_EXT_samplerless_texture_functions : require
#endif
#include "layout.inc"
#define UNIFORMS_FRAG
#include "uniforms.inc"
#include "alias.inc"
#include "fog.inc"

/* Affine texture mapping, the way the software rasteriser did it
 * (uhexen2-ktjv).  An interpolation qualifier is not something a uniform can
 * switch, so this is a compile-time variant -- the only stage of r_softemu
 * that needs one.  Empty object-like macro when NOPERSP is not defined, so the
 * qualifier simply is not there.  The ES tier never defines it. */
#ifdef NOPERSP
#define TCQUAL noperspective
#else
#define TCQUAL
#endif

FRAG_TEX(0) uniform sampler2D u_texture0;
/* Soft particles (uhexen2-mf9u).  Explicitly highp: GLSL_FRAG_HEADER defaults
 * the ES tier to mediump, whose 10-bit mantissa cannot tell two window-space
 * depths apart, and the whole fade is a difference of two of them.  Desktop
 * GLSL accepts the qualifier and ignores it. */
FRAG_TEX(1) uniform highp sampler2D u_soft_depth;
/* Material maps on model skins (uhexen2-4kcb): the normal map, a flat
 * sentinel when absent, and ORM or gloss, a black sentinel when absent. Their
 * parameters, u_alias_material and u_alias_lightdir, are named apart from the
 * world's u_material because this program is also the sprite / particle /
 * warp-poly / unlit-brush-poly program and its value is per-batch state.  The
 * light direction is in the same frame as v_matpos: C rotates it per frame
 * per program, eye space for this program and the skeletal one, world space
 * for the instanced one.  See R_AliasMaterialLightDir. */
FRAG_TEX(2) uniform sampler2D u_texture3;
FRAG_TEX(3) uniform sampler2D u_texture4;
/* The jsHexen2 TextEff caustic frame (#808), unit TEXEFF_CAUSTIC_TMU, the
 * world stages' u_caustictex; a white sentinel when the pack has none.  Both
 * tiers. */
FRAG_TEX(4) uniform sampler2D u_caustictex;

FRAG_IN(0) TCQUAL in vec2 v_texcoord;
FRAG_IN(1) in vec4 v_color;
FRAG_IN(2) in float v_fogdist;
FRAG_IN(3) in vec2 v_worldxy;
/* Camera-relative position for the material tangent frame.  Deliberately NOT
 * v_eyepos: that one exists only on the desktop tier, and on the instanced
 * path it is eye space via u_lightview -- a matrix only gl_lightcluster.c
 * uploads, and only when clustered lighting is live.  This one is filled
 * unconditionally by all three vertex shaders, each in its own native frame.
 * uhexen2-4kcb. */
FRAG_IN(4) in highp vec3 v_matpos;
#ifdef TEXEFF
/* The chrome map's uv (#809), jsHexen2's per-vertex sphere-ish mapping
 * (texteff.inc ChromeUV): the CPU's for the immediate path, sskeletal_vert's
 * own. Interpolate it like the skin, including on the affine twins. */
FRAG_IN(7) TCQUAL in highp vec2 v_chromeuv;
/* Cubemap chrome (#31): the vertex normal in eye space, v_matpos's frame,
 * from salias_vert's octahedral decode or sskeletal_vert's skinning. */
FRAG_IN(8) in highp vec3 v_envnormal;
#endif
#ifndef GL_ES
/* Clustered dynamic lighting on alias models (uhexen2-waum), desktop only: the
 * ES tier has no SSBO and no compute pass to fill the grid, and an `in` with no
 * matching `out` would be a link error there.  This was the
 * GLSL_ALIAS_DLIGHT_FS_IN / _DECL / _FN splice; GL_ES, which the ES compiler
 * predefines, now makes the same choice. */
FRAG_IN(5) in highp vec3 v_eyepos;
FRAG_IN(6) flat in float v_dlightscale;
/* u_lightgrid: lightgrid.inc, after the samplers under VULKAN (#340 P7c) */
/* The dynamic-light cube shadow maps (#97, P4; dlshadow.inc). */
FRAG_TEX(5) uniform highp samplerCubeArrayShadow u_dlshadowmap;
#endif
/* The jsHexen2 TextEff chrome map (#809), unit TEXEFF_SHINY_TMU, Shinymodel
 * or Shinymodel2.  Only in the TEXEFF variant (gl_shader.c GLSL_TEXEFF),
 * which R_AliasProgram picks for a chromed entity alone, so every other draw
 * runs the stage as it was.  Both tiers; after the desktop block, so the
 * Vulkan numbering stays dense. The OIT moment samplers follow it. */
#ifdef TEXEFF
FRAG_TEX(6) uniform sampler2D u_chrometex;
/* Cubemap chrome (#31), unit ENVMAP_TMU: the skybox as a cube, or the
 * tinted fallback when the sky is not a skybox (gl_envmap.c).  For a cubemap
 * chrome entity u_chrometex holds its _reflect mask instead of a TextEff
 * map: the two effects never share an entity. */
FRAG_TEX(7) uniform samplerCube u_envmap;
#endif

#ifdef WATER_REFLECTION
FRAG_TEX(6) uniform sampler2D u_watertex;
#endif
#ifdef OIT
#if defined(TEXEFF)
#define OIT_TEX0 8
#elif defined(WATER_REFLECTION)
#define OIT_TEX0 7
#else
#define OIT_TEX0 6
#endif
#define OIT_UBO 2
#include "oit.inc"
#else
FRAG_OUT(0) out vec4 fragColor;
#endif

#include "caustics.inc"
#include "turb_uv.inc"
#include "span_uv.inc"
#include "material.inc"
#ifdef WATER_REFLECTION
#include "waterreflect.inc"
#endif
#ifndef GL_ES
#if defined(TEXEFF)
#define LIGHTGRID_SSBO_SLOT 9
#elif defined(WATER_REFLECTION)
#define LIGHTGRID_SSBO_SLOT 8
#else
#define LIGHTGRID_SSBO_SLOT 7
#endif
#include "lightgrid.inc"
#define DLSHADOW_UBO_SLOT 2
#include "dlshadow.inc"
#include "alias_dlight.inc"
#endif

void main() {
    /* Per-pixel liquid warp (uhexen2-9o7u).  Off unless C sets u_turb.x,
     * which only EmitWaterPolys does, and only under r_water_pixel_warp 1 --
     * every other user of this program (models, sprites, brush polys) leaves it
     * 0.  A lit liquid face takes the world program instead of this one and
     * has to ripple identically, so the two share one TurbUV.  uhexen2-a5nn.2. */
    highp vec2 uv = v_texcoord;
    /* The brush polys and unlit liquids this program draws were spans in 1997
     * too (D_DrawSpans8, Turbulent8); models were not, and leave it 0.  Never
     * set on the NOPERSP twins, whose texcoord is already affine. */
    if (u_spans > 0.0) uv = SpanUV(v_texcoord, u_spans);
    if (u_turb.x > 0.0) uv = TurbUV(uv, u_turb);
    /* Water ripple map (#1304 W3), bound on unit 3 (u_texture3) during
     * EmitWaterPolys when r_water_ripples > 0.  Fetched before any discard. */
    float ripple_hi = 0.0;
    if (u_water_ripple.x > 0.0) {
        highp vec3 rip = (texture(u_texture3, v_worldxy * u_water_ripple.y).rgb * 255.0 - 128.0) / 127.0;
        uv += rip.xy * u_water_ripple.x;
        ripple_hi = rip.z * u_water_ripple.w;
    }
    /* Point-sample one mip, offset half a texel.  The qualifier alone is not
     * the look: the rasteriser had no mip chain and no bilinear blend, and
     * upstream's variant takes both away too (Ironwail gl_shaders.h, the
     * ALIASSHADER_NOPERSP branch).  uhexen2-ktjv. */
#ifdef NOPERSP
    uv -= 0.5 / vec2(textureSize(u_texture0, 0));
    vec4 tex = textureLod(u_texture0, uv, 0.0);
#else
    vec4 tex = texture(u_texture0, uv);
#endif
    vec4 tint = v_color;
#ifdef WATER_REFLECTION
    /* Unlit liquid, same GL_ImmWaterVertex packing as sworld_frag, or the
     * planar reflection (#30) by screen position, as there. */
    vec3 reflection = u_water_planar > 0.0 ? WaterReflectSample(u_watertex, v_texcoord)
                                           : texture(u_watertex, v_color.gb).rgb;
    tint.gb = tint.rr;
#endif
    vec3 lit = tint.rgb;
#ifndef GL_ES
    if (v_dlightscale > 0.0) lit = ClusteredAliasDlight(lit, v_eyepos, v_dlightscale);
#endif
    vec4 color = vec4(tex.rgb * lit, tex.a * tint.a);
#ifdef TEXEFF
    /* Cubemap chrome (#31), DarkPlaces' USEREFLECTCUBE term: the mask times
     * the cube along the eye ray reflected about the vertex normal, added
     * to the skin before lighting (lit distributes over the sum), so a
     * chrome model in shadow stays dark.  Fetched here, before the discard,
     * like every texture read below. */
    if (u_alias_envmap > 0.0) {
        highp vec3 r = reflect(normalize(v_matpos), normalize(v_envnormal));
        color.rgb += texture(u_chrometex, uv).rgb
                   * texture(u_envmap, mat3(u_afenvbasis) * r).rgb * u_alias_envmap * lit;
    }
#endif
    /* Material maps on the skin (uhexen2-4kcb).  Uniform-static branch, so a
     * model with no material sidecar -- or r_materialmaps 0, or any
     * of the sprite / particle / warp / brush batches that share this program
     * and leave the member at its resting zero -- skips the derivatives, the
     * frame build and both texture fetches.
     *
     * Runs BEFORE the alpha-test discard, for the same reason sworld_frag
     * samples its fullbright mask early: this reads textures and takes
     * derivatives, and both are undefined in a 2x2 quad where some lanes have
     * already discarded.  Sampling after the discard draws dark outlines along
     * every cutout edge (Ironwail 017fdd2). */
    highp vec3 matspec = vec3(0.0);
    /* The caustic light, fetched here, before the discard, for the reason
     * the material maps below are (a TextEff frame is a texture read). */
    vec3 causttex = vec3(0.5);
    float c = 0.0;
    if (u_alias_caustics.x > 0.0) {
        if (u_caustics_tex.x > 0.0)
            causttex = CausticsTexel(u_caustictex, v_worldxy, v_texcoord, -1.0, u_caustics_tex);
        else
            c = Caustics(v_worldxy, u_alias_caustics.y);
    }
#ifdef TEXEFF
    /* The chrome (#809), fetched before the discard with the rest. */
    vec3 chrome = vec3(1.0);
    if (u_alias_chrome > 0.0)
        chrome = texture(u_chrometex, v_chromeuv).rgb * u_alias_chrome;
#endif
    if (u_alias_material.x > 0.0 || u_alias_material.y > 0.0) {
        bool useORM = u_afmaterial.w > 0.5;
        highp vec4 m = MaterialShadeDir(u_texture3, u_texture4, uv, v_matpos,
                                        u_alias_lightdir, u_alias_material, useORM, tex.rgb);
        /* Metal already gets its colour from the skin in F0. Multiply by
         * the incident light alone, including clustered lights for ORM;
         * legacy gloss keeps its original vertex-light weighting. */
        matspec = m.yzw * (useORM ? lit : tint.rgb);
        color.rgb *= m.x;
    }
    /* uhexen2-khsa r20: revert r15's threshold gate.  r15 only ran the
     * discard for u_alpha_threshold > 0.5, exempting opaque batches.
     * Confirmed via bisect (bobberb): some alias models route through the
     * opaque path (threshold=0.01) yet have palette-255 cutout texels in their
     * skin -- trees, viewmodel hands, etc.  r14's unconditional test caught
     * them; r15's gate let them render with the cutout texels' RGB
     * (black/white/teal depending on upload path), which looked like the
     * cutout area was filled in.  Restore the r14 behavior. */
    if (color.a < u_alpha_threshold) discard;
    /* Added rather than multiplied, and after the alpha test, exactly where
     * sworld_frag adds its own.  uhexen2-4kcb. */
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
    /* jsHexen2's chrome pass blended its map over the finished model at
     * 2 * strength (DST_COLOR, SRC_COLOR), so it multiplies everything the
     * model shows, here at the same point.  u_alias_chrome is 2 * strength. */
    if (u_alias_chrome > 0.0)
        color.rgb *= chrome;
#endif
    /* Underwater caustics, same formula and same pre-fog position in the chain
     * as sworld_frag so a model and the floor it stands on receive the
     * identical highlight band.  v_worldxy is world space on every vertex
     * shader that links against this fragment shader.  Gated by
     * u_alias_caustics.x, which C leaves at 0 for every non-alias batch that
     * shares this program.  uhexen2-0gn3.  A TextEff frame modulates around
     * its mean instead, as sworld_frag's does (#808). */
    if (u_alias_caustics.x > 0.0) {
        if (u_caustics_tex.x > 0.0)
            color.rgb *= CausticsModulate(causttex, u_alias_caustics.x);
        else
            color.rgb += color.rgb * c * u_alias_caustics.x;
    }
    float fog = FogVisibility(v_fogdist, 1.0 / gl_FragCoord.w, u_fog_start, u_fog_density);
    color.rgb = mix(u_fog_color, color.rgb, fog);
#if defined(WATER_REFLECTION) && !defined(OIT)
    /* The refraction (#1304 W2), after the fog: the scene it shows was
     * fogged when the refraction drew it. */
    if (u_water_refract > 0.0)
        color = WaterRefractBlend(color, WaterRefractSample(u_watertex, v_texcoord));
#endif
    /* Soft particles (uhexen2-mf9u).  A view-parallel billboard whose origin
     * sits on an impact surface has up to half its quad behind that surface at
     * any oblique view angle; depth-testing it per fragment slices the sprite
     * along a hard line.  Fade alpha with the distance to whatever opaque
     * geometry is behind instead, so it dissolves into the wall.
     *
     * u_soft_params.yz linearize a window-space depth to a positive view-space
     * distance as z = b / (a - d).  C derives a and b from the live projection
     * matrix with glDepthRange folded in, so the expression is identical for
     * the reversed-Z and forward-Z conventions and for the mirror pass's split
     * depth range.
     *
     * Deliberately after the alpha test: the cutout decision belongs to the
     * sprite's own texel alpha, and a texel faded to near-zero by proximity
     * must still blend rather than discard.  Gated by .x, which every
     * non-sprite user of this program leaves at 0. */
    if (u_soft_params.x > 0.0) {
        highp float dscene = texelFetch(u_soft_depth, ivec2(gl_FragCoord.xy), 0).r;
        highp float zscene = u_soft_params.z / (u_soft_params.y - dscene);
        highp float zfrag  = u_soft_params.z / (u_soft_params.y - gl_FragCoord.z);
        color.a *= clamp((zscene - zfrag) * u_soft_params.x, 0.0, 1.0);
    }
    /* uhexen2-khsa r13: u_force_opaque_alpha replaces the old threshold-based
     * test.  Threshold > 0.5 was correct for fence cutouts but caught
     * opaque-as-translucent ents (CASTLE_TR.MDL etc.) that need an output
     * alpha of 1.0 to avoid bleeding a garbage alpha into FB.a where any
     * downstream pass (OIT compositor, post-process) could read it as a
     * transparency key.  C sets force_opaque_alpha=1 in confirmed-opaque alias
     * paths and =0 for ENTALPHA / DRF_TRANSLUCENT which legitimately need
     * blend-stage src.a from the shader. */
#ifdef OIT
    fragColor = color;
#else
    fragColor = vec4(color.rgb, u_force_opaque_alpha > 0.5 ? 1.0 : color.a);
#endif
}
