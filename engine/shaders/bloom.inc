/* bloom.inc -- what the three bloom fragment stages share: the source texture
 * and the BloomParams block that replaced their loose uniforms (#450).
 *
 * BloomParams is two vec4s (32 bytes, std140), mirrored by bloom_params_t in
 * gl_postprocess.c.  GL binding point 6 (BLOOM_PARAMS_UBO_BINDING), assigned
 * from C because ES 3.00 cannot put layout(binding=) on a block; FRAG_UBO(0)
 * is the SDL_GPU fragment-stage slot.
 */
#ifndef BLOOM_INC
#define BLOOM_INC

#include "layout.inc"

FRAG_UBO(0) uniform BloomParams {
    vec4 u_bloomp;	/* xy step, z threshold or stage parameter, w diamond mode */
    vec4 u_bloom_view;	/* view origin and extent, bottom-up UVs */
};
#define u_rcpframe	u_bloomp.xy
#define u_threshold	u_bloomp.z
#define u_diamond	u_bloomp.w

FRAG_TEX(0) uniform sampler2D u_scene;
FRAG_IN(0) in vec2 v_uv;
FRAG_OUT(0) out vec4 fragColor;

#endif /* BLOOM_INC */
