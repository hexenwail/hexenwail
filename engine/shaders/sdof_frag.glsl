/* sdof -- depth of field (r_dof, GitHub #181).  One program, two passes, on
 * sbloom_vert's fullscreen triangle:
 *
 *   u_mode 1, the focus pass: a 1x1 target.  Averages the distance under the
 *   crosshair (five taps; the viewmodel and anything at the far plane left
 *   out, the previous focus held if none is left) and eases the previous
 *   frame's focus toward it by u_alpha.  Run only for r_dof_focus 0.
 *
 *   u_mode 0, the blur pass: scene resolution.  Each pixel's circle of
 *   confusion from its distance against the focus, then a gather over
 *   DOF_TAPS points of a golden-angle disc as wide as the largest circle,
 *   every tap held inside the 3D view (u_view).  A tap counts as far as its
 *   own circle reaches past it (DOF_TapWeight), so sharp pixels neither
 *   smear outward nor take in their neighbours, and a blurred foreground
 *   spreads over what is behind it.  A tap BEHIND this pixel is held to
 *   twice this pixel's circle, so a blurred background does not wash over an
 *   in-focus edge in front of it.
 *
 * The arithmetic is engine/h2shared/gl_dof_math.h's, which tools/test_dof.py
 * checks and pins this file against.  No #version line; gl_shader.c passes
 * PP_FRAG_HEADER.  Desktop renderer only (OpenGL and SDL_GPU -gpu): the GLES
 * tier never builds it.
 */
#include "layout.inc"

/* DofParams: four vec4 (64 bytes, std140), mirrored by dof_params_t in
 * gl_postprocess.c, GL binding point 16 (DOF_PARAMS_UBO_BINDING). */
FRAG_UBO(0) uniform DofParams {
    vec4 u_dof0;	/* za, zb, viewmodel cutoff, manual focus (0 = auto) */
    vec4 u_dof1;	/* range, largest circle in pixels, far plane, unused */
    vec4 u_dof2;	/* crosshair uv, focus ease, mode */
    vec4 u_dof3;	/* the 3D view in uv: x0, y0, x1, y1 */
};
#define u_za		u_dof0.x
#define u_zb		u_dof0.y
#define u_vmcut		u_dof0.z
#define u_focus_fixed	u_dof0.w
#define u_range		u_dof1.x
#define u_maxcoc	u_dof1.y
#define u_zfar		u_dof1.z
#define u_view		u_dof3
#define u_center	u_dof2.xy
#define u_alpha		u_dof2.z
#define u_mode		u_dof2.w

FRAG_TEX(0) uniform sampler2D u_scene;
FRAG_TEX(1) uniform highp sampler2D u_depth;
FRAG_TEX(2) uniform highp sampler2D u_focus;
FRAG_IN(0) in vec2 v_uv;
FRAG_OUT(0) out vec4 fragColor;

#define DOF_TAPS	16
#define GOLDEN_ANGLE	2.39996323

/* DOF_LinearDepth */
float LinearDepth(ivec2 p) {
    float z = u_zb / (u_za - texelFetch(u_depth, p, 0).r);
    return (z > 0.0) ? z : 1.0e30;
}

/* DOF_CoC */
float CoC(float z, float focus) {
    if (z <= u_vmcut)
        return 0.0;
    return clamp(abs(z - focus) / max(u_range, 1.0), 0.0, 1.0);
}

ivec2 Texel(vec2 uv, ivec2 size) {
    return clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
}

/* uv held to the 3D view's texels: outside it is the clear colour */
vec2 InView(vec2 uv, vec2 rcp) {
    return clamp(uv, u_view.xy + 0.5 * rcp, u_view.zw - 0.5 * rcp);
}

void FocusPass() {
    ivec2 size = textureSize(u_depth, 0);
    vec2 rcp = 1.0 / vec2(size);
    float o = 0.015 * float(size.y);
    vec2 taps[5] = vec2[5](vec2(0.0, 0.0), vec2(-o, 0.0), vec2(o, 0.0), vec2(0.0, -o), vec2(0.0, o));
    float prev = min(texelFetch(u_focus, ivec2(0, 0), 0).r, u_zfar);
    float sum = 0.0;
    float n = 0.0;
    for (int i = 0; i < 5; i++) {
        float z = LinearDepth(Texel(InView(u_center + taps[i] * rcp, rcp), size));
        /* DOF_FocusCounts */
        if (z > u_vmcut && z < u_zfar * 0.99) {
            sum += z;
            n += 1.0;
        }
    }
    /* DOF_FocusStep */
    float target = min((n > 0.0) ? sum / n : prev, u_zfar);
    /* u_alpha 1 snaps: prev may be stale or garbage after a gap */
    float f = (u_alpha >= 1.0) ? target : mix(prev, target, u_alpha);
    fragColor = vec4(f, 0.0, 0.0, 1.0);
}

void main() {
    if (u_mode > 0.5) {
        FocusPass();
        return;
    }

    ivec2 size = textureSize(u_depth, 0);
    vec2 rcp = 1.0 / vec2(size);
    float focus = (u_focus_fixed > 0.0) ? u_focus_fixed : texelFetch(u_focus, ivec2(0, 0), 0).r;
    vec4 c0 = texture(u_scene, v_uv);
    float z0 = LinearDepth(Texel(v_uv, size));
    float coc0 = CoC(z0, focus) * u_maxcoc;

    vec3 acc = c0.rgb;
    float wsum = 1.0;
    for (int i = 0; i < DOF_TAPS; i++) {
        float r = sqrt((float(i) + 0.5) / float(DOF_TAPS)) * u_maxcoc;
        float th = float(i) * GOLDEN_ANGLE;
        vec2 uv = InView(v_uv + vec2(cos(th), sin(th)) * r * rcp, rcp);
        float z = LinearDepth(Texel(uv, size));
        float coc = CoC(z, focus) * u_maxcoc;
        if (z > z0)
            coc = min(coc, coc0 * 2.0);
        /* DOF_TapWeight */
        float w = clamp(coc - r, 0.0, 1.0);
        acc += texture(u_scene, uv).rgb * w;
        wsum += w;
    }
    fragColor = vec4(acc / wsum, c0.a);
}
