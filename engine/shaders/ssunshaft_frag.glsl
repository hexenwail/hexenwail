/* ssunshaft -- crepuscular rays / sun shafts (r_sunshafts, GitHub #1304 P2).
 * Two-pass fullscreen effect on sbloom_vert's triangle, run by gl_postprocess.c's
 * PP_SunShaftsPass on the 3D scene before 2D HUD draws.
 *
 * Pass 0 (u_pass < 0.5): drawn into sunshaft_occ_fbo (which shares scene
 * depth/stencil) with stencil == 1 so only visible sky pixels write sky
 * radiance shaped by proximity to the projected sun; opaque world and entity
 * pixels stay zero from the colour clear.
 *
 * Pass 1 (u_pass >= 0.5): FTEQW / Fabien Sanglard radial light-scattering
 * march from each pixel toward the projected sun UV across u_occ, additively
 * composited onto u_scene.
 *
 * Works across Desktop GL 4.3, GLES3/WebGL2 and SDL_GPU (-gpu).
 * No #version line; gl_shader.c passes PP_FRAG_HEADER.
 */
#include "layout.inc"

/* SunShaftParams: four vec4 (64 bytes, std140), mirrored by sunshaft_params_t
 * in gl_postprocess.c, GL binding point 19 (SUNSHAFT_PARAMS_UBO_BINDING). */
FRAG_UBO(0) uniform SunShaftParams {
    highp vec4 u_ss0;   /* sun_uv.x, sun_uv.y, aspect, pass (0=occ, 1=rays) */
    highp vec4 u_ss1;   /* density, decay, weight, intensity * view_fade */
    highp vec4 u_ss2;   /* color.r, color.g, color.b, samples */
    highp vec4 u_ss3;   /* 3D view in uv: x0, y0, x1, y1 (bottom-up) */
};
#define u_sun_uv    u_ss0.xy
#define u_aspect    u_ss0.z
#define u_pass      u_ss0.w
#define u_density   u_ss1.x
#define u_decay     u_ss1.y
#define u_weight    u_ss1.z
#define u_strength  u_ss1.w
#define u_color     u_ss2.rgb
#define u_samples   u_ss2.w
#define u_view      u_ss3

FRAG_TEX(0) uniform sampler2D u_scene;
FRAG_TEX(1) uniform sampler2D u_occ;
FRAG_IN(0) in vec2 v_uv;
FRAG_OUT(0) out vec4 fragColor;

#define SUNSHAFT_MAX_SAMPLES 100

void main()
{
    bool in_view = v_uv.x >= u_view.x && v_uv.x <= u_view.z &&
                   v_uv.y >= u_view.y && v_uv.y <= u_view.w;

    if (u_pass < 0.5)
    {
        if (!in_view)
        {
            fragColor = vec4(0.0);
            return;
        }
        vec3 sky = texture(u_scene, v_uv).rgb;
        vec2 d = (v_uv - u_sun_uv) * vec2(u_aspect, 1.0);
        float d2 = dot(d, d);
        float disc = exp(-d2 * 4.0);
        float halo = exp(-d2 * 0.85);
        vec3 emit = max(sky, vec3(0.20)) * (0.25 * halo + 0.75 * disc);
        fragColor = vec4(emit, 1.0);
        return;
    }

    vec4 base = texture(u_scene, v_uv);
    if (!in_view || u_strength <= 0.0)
    {
        fragColor = base;
        return;
    }

    int steps = int(u_samples + 0.5);
    vec2 delta = (v_uv - u_sun_uv) * (u_density / max(u_samples, 1.0));
    vec2 tc = v_uv;
    float illum = 1.0;
    vec3 accum = vec3(0.0);

    for (int i = 0; i < SUNSHAFT_MAX_SAMPLES; i++)
    {
        if (i >= steps)
            break;
        tc -= delta;
        if (tc.x >= u_view.x && tc.x <= u_view.z &&
            tc.y >= u_view.y && tc.y <= u_view.w)
        {
            accum += texture(u_occ, tc).rgb * (illum * u_weight);
        }
        illum *= u_decay;
    }

    fragColor = vec4(base.rgb + accum * u_color * u_strength, base.a);
}
