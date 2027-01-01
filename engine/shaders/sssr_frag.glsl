/* sssr -- screen-space reflections (r_ssr, GitHub #200).  Single fullscreen
 * pass on sbloom_vert's triangle, run by gl_postprocess.c's PP_SsrPass on
 * the 3D scene before 2D HUD draws.
 *
 * Reconstructs eye-space position and edge-preserving minimum-difference
 * surface normals from scene depth, selects upward-facing reflective surfaces
 * (floors and water) via world_up_eye, raymarches the reflected eye-space ray
 * against the depth buffer with binary refinement, and blends the hit colour
 * with Fresnel, screen-edge and distance fades.
 *
 * Works across Desktop GL 4.3, GLES3/WebGL2 and SDL_GPU (-gpu).
 * No #version line; gl_shader.c passes PP_FRAG_HEADER.
 */
#include "layout.inc"

/* SsrParams: five vec4 (80 bytes, std140), mirrored by ssr_params_t in
 * gl_postprocess.c, GL binding point 18 (SSR_PARAMS_UBO_BINDING). */
FRAG_UBO(0) uniform SsrParams {
    highp vec4 u_ssr0;  /* za, zb, p00, p11 */
    highp vec4 u_ssr1;  /* strength, max_steps, max_dist, thickness */
    highp vec4 u_ssr2;  /* world_up_eye.xyz, slope_min */
    highp vec4 u_ssr3;  /* the 3D view in uv: x0, y0, x1, y1 (bottom-up) */
    highp vec4 u_ssr4;  /* vmcut, zfar, 0, 0 */
};
#define u_za        u_ssr0.x
#define u_zb        u_ssr0.y
#define u_p00       u_ssr0.z
#define u_p11       u_ssr0.w
#define u_strength  u_ssr1.x
#define u_maxsteps  u_ssr1.y
#define u_maxdist   u_ssr1.z
#define u_thickness u_ssr1.w
#define u_worldup   u_ssr2.xyz
#define u_slope     u_ssr2.w
#define u_view      u_ssr3
#define u_vmcut     u_ssr4.x
#define u_zfar      u_ssr4.y

FRAG_TEX(0) uniform sampler2D u_scene;
FRAG_TEX(1) uniform highp sampler2D u_depth;
FRAG_IN(0) in vec2 v_uv;
FRAG_OUT(0) out vec4 fragColor;

#define SSR_MAX_STEPS_LIMIT 64
#define SSR_EDGE_MARGIN     0.08

highp float LinearDepth(ivec2 p) {
    highp float z = u_zb / (u_za - texelFetch(u_depth, p, 0).r);
    return (z > 0.0) ? z : 1.0e30;
}

ivec2 Texel(highp vec2 uv, ivec2 size) {
    return clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
}

highp vec3 ViewPosFromTexel(ivec2 p, ivec2 size) {
    highp vec2 uv = (vec2(p) + 0.5) / vec2(size);
    highp float z = LinearDepth(p);
    highp vec2 vspan = max(u_view.zw - u_view.xy, vec2(1e-6));
    highp vec2 ndc = 2.0 * (uv - u_view.xy) / vspan - 1.0;
    return vec3(ndc.x * z / u_p00, ndc.y * z / u_p11, -z);
}

highp vec2 ProjectUV(highp vec3 pos) {
    highp float z = max(-pos.z, 1e-4);
    highp vec2 ndc = vec2(pos.x * u_p00 / z, pos.y * u_p11 / z);
    return u_view.xy + (ndc * 0.5 + 0.5) * (u_view.zw - u_view.xy);
}

highp float EdgeFade(highp vec2 uv) {
    highp vec2 vspan = max(u_view.zw - u_view.xy, vec2(1e-6));
    highp vec2 n = (uv - u_view.xy) / vspan;
    if (n.x <= 0.0 || n.x >= 1.0 || n.y <= 0.0 || n.y >= 1.0)
        return 0.0;
    highp float d = min(min(n.x, 1.0 - n.x), min(n.y, 1.0 - n.y));
    return smoothstep(0.0, SSR_EDGE_MARGIN, d);
}

void main() {
    vec4 c0 = texture(u_scene, v_uv);

    if (u_strength <= 0.0 ||
        v_uv.x < u_view.x || v_uv.x > u_view.z ||
        v_uv.y < u_view.y || v_uv.y > u_view.w) {
        fragColor = c0;
        return;
    }

    ivec2 size = textureSize(u_depth, 0);
    ivec2 p = Texel(v_uv, size);
    highp float z0 = LinearDepth(p);
    if (z0 <= u_vmcut || z0 >= u_zfar * 0.95) {
        fragColor = c0;
        return;
    }

    /* Minimum-difference neighbor normal reconstruction keeps floor/wall seams sharp. */
    highp vec3 p0 = ViewPosFromTexel(p, size);
    highp vec3 pl = ViewPosFromTexel(clamp(p + ivec2(-1, 0), ivec2(0), size - 1), size);
    highp vec3 pr = ViewPosFromTexel(clamp(p + ivec2( 1, 0), ivec2(0), size - 1), size);
    highp vec3 pd = ViewPosFromTexel(clamp(p + ivec2(0, -1), ivec2(0), size - 1), size);
    highp vec3 pu = ViewPosFromTexel(clamp(p + ivec2(0,  1), ivec2(0), size - 1), size);

    highp vec3 dpdx = (abs(pr.z - p0.z) < abs(p0.z - pl.z)) ? (pr - p0) : (p0 - pl);
    highp vec3 dpdy = (abs(pu.z - p0.z) < abs(p0.z - pd.z)) ? (pu - p0) : (p0 - pd);
    highp vec3 nraw = cross(dpdx, dpdy);
    highp float nlen2 = dot(nraw, nraw);
    if (nlen2 < 1e-12) {
        fragColor = c0;
        return;
    }
    highp vec3 N = nraw * inversesqrt(nlen2);
    if (dot(N, p0) > 0.0)
        N = -N;

    /* Restrict SSR to upward-facing floors and water surfaces. */
    highp float up_dot = dot(N, u_worldup);
    highp float floor_mask = smoothstep(u_slope, min(u_slope + 0.08, 0.999), up_dot);
    if (floor_mask <= 0.001) {
        fragColor = c0;
        return;
    }

    highp vec3 V = normalize(p0);
    highp vec3 R = reflect(V, N);

    int max_steps = int(clamp(u_maxsteps, 8.0, float(SSR_MAX_STEPS_LIMIT)));
    highp float step_len = u_maxdist / float(max_steps);
    highp float coarse_thick = max(u_thickness, step_len * 1.25);

    highp vec3 start = p0 + N * 1.5;
    highp vec3 prev_q = start;
    highp vec3 hit_q = start;
    highp vec2 hit_uv = v_uv;
    highp float hit_t = 0.0;
    bool hit = false;

    for (int i = 1; i <= SSR_MAX_STEPS_LIMIT; i++) {
        if (i > max_steps)
            break;
        highp float t = float(i) * step_len;
        highp vec3 q = start + R * t;
        if (q.z >= -4.0)
            break;
        highp vec2 quv = ProjectUV(q);
        if (quv.x < u_view.x || quv.x > u_view.z ||
            quv.y < u_view.y || quv.y > u_view.w)
            break;
        highp float scene_z = LinearDepth(Texel(quv, size));
        highp float q_depth = -q.z;
        highp float diff = q_depth - scene_z;
        if (diff > 0.0 && diff < coarse_thick &&
            scene_z > u_vmcut && scene_z < u_zfar * 0.95) {
            /* Binary refinement between prev_q and q. */
            highp vec3 lo = prev_q;
            highp vec3 hi = q;
            for (int b = 0; b < 4; b++) {
                highp vec3 mid = 0.5 * (lo + hi);
                highp vec2 muv = ProjectUV(mid);
                highp float mz = LinearDepth(Texel(muv, size));
                if ((-mid.z) - mz > 0.0)
                    hi = mid;
                else
                    lo = mid;
            }
            hit_q = hi;
            hit_uv = ProjectUV(hit_q);
            highp float ref_z = LinearDepth(Texel(hit_uv, size));
            highp float ref_diff = abs((-hit_q.z) - ref_z);
            if (ref_diff < u_thickness && ref_z > u_vmcut && ref_z < u_zfar * 0.95) {
                hit_t = length(hit_q - start);
                hit = true;
                break;
            }
        }
        prev_q = q;
    }

    if (!hit) {
        fragColor = c0;
        return;
    }

    highp float efade = EdgeFade(hit_uv);
    highp float dfade = clamp(1.0 - hit_t / max(u_maxdist, 1.0), 0.0, 1.0);
    highp float ndotv = clamp(dot(-V, N), 0.0, 1.0);
    highp float m = 1.0 - ndotv;
    highp float fresnel = 0.25 + 0.75 * m * m * m;
    highp float w = clamp(u_strength * floor_mask * fresnel * efade * dfade, 0.0, 0.85);
    vec3 refl = texture(u_scene, hit_uv).rgb;
    fragColor = vec4(mix(c0.rgb, refl, w), c0.a);
}
