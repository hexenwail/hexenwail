/* sexposure -- auto exposure, r_hdr_irisadaptation (#1304 P1).  One program,
 * four passes, on sbloom_vert's fullscreen triangle, run by
 * gl_postprocess.c's PP_AutoExposure on the 3D scene before the 2D draws:
 *
 *   mode 0, luminance: a 64x64 target.  Each texel averages the log2 luma
 *   of a 4x4 grid of scene texels over its share of the 3D view (u_view),
 *   so the HUD, and the border below viewsize 110, never count.
 *
 *   mode 1, reduce: half the size of its source.  Each texel is the mean of
 *   the 2x2 block under it, so six passes leave the whole view's mean log2
 *   luma, the log of its geometric mean, in one texel.
 *
 *   mode 2, adapt: a 1x1 target, ping-ponged with last frame's.  The
 *   exposure that mean asks for (AE_Target), reached from last frame's at
 *   the fade rates (AE_Step), or at once on u_reset.  Writes exposure, mean
 *   log2 luma and target, which r_hdr_irisadaptation_status reads back.
 *
 *   mode 3, apply: the copy of the scene (u_src) to the composite target
 *   that End3D's blit would make -- the nearest texel under each target
 *   pixel, as GL_NEAREST blits -- multiplied by this frame's exposure
 *   (u_prev, the target mode 2 just wrote).  It replaces that blit, so
 *   applying the exposure costs no pass of its own.  With r_waterwarp or
 *   r_motionblur the copy is spp_frag's instead, which multiplies too.
 *
 * Every read is a texelFetch: the source's filter state does not matter,
 * and R32F, which none of the tiers filter, is fine.  The arithmetic is
 * exposure.inc.  No #version line; gl_shader.c passes PP_FRAG_HEADER.
 */
#include "layout.inc"
#include "exposure.inc"

/* ExposureParams: three vec4 (48 bytes, std140), mirrored by
 * ae_params_t in gl_postprocess.c, GL binding point 17
 * (AE_PARAMS_UBO_BINDING). */
FRAG_UBO(0) uniform ExposureParams {
    vec4 u_ae0;		/* mode, multiplier, min, max */
    vec4 u_ae1;		/* dt, fade up, fade down, reset */
    vec4 u_ae2;		/* the 3D view in uv: x0, y0, x1, y1 (bottom-up) */
};
#define u_mode		u_ae0.x
#define u_multiplier	u_ae0.y
#define u_lo		u_ae0.z
#define u_hi		u_ae0.w
#define u_dt		u_ae1.x
#define u_up		u_ae1.y
#define u_down		u_ae1.z
#define u_reset		u_ae1.w
#define u_view		u_ae2

FRAG_TEX(0) uniform highp sampler2D u_src;
FRAG_TEX(1) uniform highp sampler2D u_prev;
FRAG_IN(0) in vec2 v_uv;
FRAG_OUT(0) out vec4 fragColor;

/* The luminance target's side; gl_postprocess.c's AE_LUM_SIZE. */
#define AE_LUM_SIZE	64.0

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);

    if (u_mode < 0.5) {
        ivec2 size = textureSize(u_src, 0);
        vec2 cell = (u_view.zw - u_view.xy) / AE_LUM_SIZE;
        vec2 org = u_view.xy + vec2(p) * cell;
        float s = 0.0;
        for (int y = 0; y < 4; y++) {
            for (int x = 0; x < 4; x++) {
                vec2 uv = org + (vec2(float(x), float(y)) + 0.5) * 0.25 * cell;
                ivec2 t = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
                vec3 c = texelFetch(u_src, t, 0).rgb;
                s += AE_LogLuma(c.r, c.g, c.b);
            }
        }
        fragColor = vec4(s * (1.0 / 16.0), 0.0, 0.0, 1.0);
    } else if (u_mode < 1.5) {
        ivec2 q = p * 2;
        float s = texelFetch(u_src, q, 0).r + texelFetch(u_src, q + ivec2(1, 0), 0).r
                + texelFetch(u_src, q + ivec2(0, 1), 0).r + texelFetch(u_src, q + ivec2(1, 1), 0).r;
        fragColor = vec4(s * 0.25, 0.0, 0.0, 1.0);
    } else if (u_mode < 2.5) {
        float logavg = texelFetch(u_src, ivec2(0, 0), 0).r;
        float target = AE_Target(logavg, u_multiplier, u_lo, u_hi);
        float e = (u_reset > 0.5) ? target
                : AE_Step(texelFetch(u_prev, ivec2(0, 0), 0).r, target, u_dt, u_up, u_down, u_lo, u_hi);
        fragColor = vec4(e, logavg, target, 1.0);
    } else {
        ivec2 size = textureSize(u_src, 0);
        vec4 c = texelFetch(u_src, clamp(ivec2(v_uv * vec2(size)), ivec2(0), size - 1), 0);
        float e = texelFetch(u_prev, ivec2(0, 0), 0).r;
        fragColor = vec4(c.rgb * e, c.a);
    }
}
