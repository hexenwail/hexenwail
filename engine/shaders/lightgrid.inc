/* lightgrid.inc -- what a consumer of the clustered dynamic-light froxel grid
 * needs: the light SSBO's layout and the froxel lookup (uhexen2-26bm,
 * uhexen2-waum).  gl_lightcluster.c's compute pass fills both.
 *
 * DESKTOP ONLY.  Include it under #ifndef GL_ES: the ES / WebGL2 tier has no
 * storage blocks, no findLSB and no compute pass to fill the grid.
 *
 * The includer declares, before including this:
 *   u_lightgrid_xy   vec4: xy viewport origin, zw froxels per pixel
 *   u_lightgrid_z    vec2: zlogscale, zlogbias
 *   LIGHTGRID_SSBO_SLOT  the light buffer's SDL_GPU index in set 2, which is
 *                    the number of sampled textures the stage declares plus
 *                    one, u_lightgrid, declared below (an OIT twin's four
 *                    more samplers, from oit.inc, are added here through
 *                    OIT_TEX_COUNT, so the stage states one number)
 * so each family can keep those in its own block: the world's in WorldFrag
 * (world.inc), the alias family's in AliasFrag (alias.inc).
 *
 * One copy for both families, which matters more here than anywhere: the slice
 * mapping is only correct while it is the exact inverse of the compute pass's,
 * and two copies drifting would render as "some things take dynamic light a
 * froxel early" rather than as anything obviously wrong.  It was the code half
 * of gl_shader.c's GLSL_LIGHTGRID_DECL / GLSL_LIGHTGRID_FETCH_FN until the
 * world fragment stages became files (#450, world slice W2).  The world's
 * lightstyles (lmstyles.inc) read LightStyles[] from this buffer too.
 *
 * The sizes are C-side constants: gl_shader.c passes them in the alias and
 * world fragment headers (GLSL_LIGHTGRID_CONSTS), so MAX_LIGHTSTYLES follows
 * the game being built.  The #ifndef defaults are Hexen II's values for the offline
 * SPIR-V compile, which has no C side, the same arrangement as
 * lightcluster_comp.glsl.
 */
#ifndef LIGHTGRID_INC
#define LIGHTGRID_INC

#ifndef LIGHT_TILES_X
  #define LIGHT_TILES_X		32
  #define LIGHT_TILES_Y		16
  #define LIGHT_TILES_Z		32
  #define MAX_LIGHTSTYLES	256
  #define LIGHT_SSBO_BINDING	8
#endif

#ifdef OIT_TEX_COUNT
  #define LIGHTGRID_SET2_SLOT	(LIGHTGRID_SSBO_SLOT + OIT_TEX_COUNT)
#else
  #define LIGHTGRID_SET2_SLOT	LIGHTGRID_SSBO_SLOT
#endif

/* u_lightgrid (#340 P7c).  GL samples it as a usampler3D.  D3D12 samples no
 * integer format (DXGI gives them no SHADER_SAMPLE, so SDL's D3D12 driver
 * refuses SAMPLER usage), and SDL's validation refuses it on the 8- and
 * 16-bit integer formats everywhere, so the backend reads every integer
 * texture one way on every driver: under VULKAN this is a utexture3D read with
 * texelFetch: a read-only storage texture, which SDL_GPU puts after every
 * sampler of the set and before the storage buffers -- the slot just below
 * the light buffer's.  The stage counts it in LIGHTGRID_SSBO_SLOT and
 * numbers its samplers without it, and enables
 * GL_EXT_samplerless_texture_functions under VULKAN. */
#ifdef VULKAN
layout(set = 2, binding = LIGHTGRID_SET2_SLOT - 1) uniform utexture3D u_lightgrid;
#else
FRAG_TEX(LIGHTGRID_SET2_SLOT - 1) uniform usampler3D u_lightgrid;
#endif

/* 64 bytes, gl_lightcluster.c's gpulight_t.  rt.w < 0 is a dynamic light,
 * which reads origin to minlight only; rt.w >= 0 a realtime map light (#158)
 * with lightstyle rt.w, whose fields world_dlight.inc's RTLightTerm says. */
struct Light { vec3 origin; float radius; vec3 color; float minlight;
               vec3 spotdir; float spotcos; vec4 rt; };
/* Layout and binding must match gl_lightcluster.c's compute pass.  LightStyles
 * is not read by the alias family, but it has to be declared or std430 puts
 * Lights[] at the wrong offset; the world reads it for GPU lightstyles. */
FRAG_SSBO(LIGHT_SSBO_BINDING, LIGHTGRID_SET2_SLOT) restrict readonly buffer LightBuffer {
    float LightStyles[MAX_LIGHTSTYLES];
    Light Lights[];
};

/* Which froxel an eye-space position falls in, and that froxel's 128-bit light
 * mask.  max() guards log2 of a non-positive depth. */
uvec4 LightGridMask(highp vec3 p) {
    vec3 tile;
    tile.xy = (gl_FragCoord.xy - u_lightgrid_xy.xy) * u_lightgrid_xy.zw;
    tile.z = log2(max(-p.z, 1.0)) * u_lightgrid_z.x + u_lightgrid_z.y;
    ivec3 t = clamp(ivec3(tile), ivec3(0), ivec3(LIGHT_TILES_X - 1, LIGHT_TILES_Y - 1, LIGHT_TILES_Z - 1));
    return texelFetch(u_lightgrid, t, 0);
}

#endif /* LIGHTGRID_INC */
