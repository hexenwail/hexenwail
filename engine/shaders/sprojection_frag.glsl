/* sprojection -- wide-FOV cubemap projections (r_projection 1..6, GitHub #1304 P4).
 * Single fullscreen pass on sbloom_vert's triangle, run by gl_postprocess.c's
 * PP_ProjectionPass on the 6-face cubemap captured at r_refdef.vieworg.
 *
 * Implements all six FTEQW wide-FOV projections:
 *   1: stereographic
 *   2: fisheye
 *   3: panoramic (cylindrical)
 *   4: Lambert azimuthal equal-area (LAEA)
 *   5: equirectangular (360 x 180)
 *   6: panini
 *
 * Works across Desktop GL 4.3, GLES3/WebGL2 and SDL_GPU (-gpu).
 * No #version line; gl_shader.c passes PP_FRAG_HEADER.
 */
#include "layout.inc"

/* ProjParams: four vec4 (64 bytes, std140), mirrored by proj_params_t in
 * gl_postprocess.c, GL binding point 20 (PROJ_PARAMS_UBO_BINDING). */
FRAG_UBO(0) uniform ProjParams {
    highp vec4 u_pr0;   /* camera forward.xyz, mode (1..6) */
    highp vec4 u_pr1;   /* camera right.xyz, ffov_deg */
    highp vec4 u_pr2;   /* camera up.xyz, aspect */
    highp vec4 u_pr3;   /* 3D view in uv: x0, y0, x1, y1 (bottom-up) */
};
#define u_forward   u_pr0.xyz
#define u_mode      u_pr0.w
#define u_right     u_pr1.xyz
#define u_ffov      u_pr1.w
#define u_up        u_pr2.xyz
#define u_aspect    u_pr2.w
#define u_view      u_pr3

FRAG_TEX(0) uniform samplerCube u_projcube;
FRAG_IN(0) in vec2 v_uv;
FRAG_OUT(0) out vec4 fragColor;

const float PROJ_PI = 3.14159265358979323846;

void main()
{
    if (v_uv.x < u_view.x || v_uv.x > u_view.z ||
        v_uv.y < u_view.y || v_uv.y > u_view.w)
    {
        fragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 vn = (v_uv - u_view.xy) / max(u_view.zw - u_view.xy, vec2(1e-6));
    float u = vn.x * 2.0 - 1.0;
    float v = vn.y * 2.0 - 1.0;
    int mode = int(u_mode + 0.5);
    float asp = max(u_aspect, 0.05);

    vec3 local = vec3(0.0, 0.0, 1.0);
    if (mode == 1)
    {
        /* Stereographic */
        vec2 p = vec2(u * asp, v) * (u_ffov * (1.0 / 90.0));
        float div = 1.0 + dot(p, p);
        local = vec3(2.0 * p.x, 2.0 * p.y, 1.0 - dot(p, p)) / div;
    }
    else if (mode == 2)
    {
        /* Fisheye */
        vec2 p = vec2(u * asp, v);
        float r = length(p);
        float theta = r * 0.5 * radians(u_ffov);
        if (theta > PROJ_PI)
        {
            fragColor = vec4(0.0, 0.0, 0.0, 1.0);
            return;
        }
        if (r > 1e-6)
        {
            float st = sin(theta);
            local = vec3(st * (p.x / r), st * (p.y / r), cos(theta));
        }
    }
    else if (mode == 3)
    {
        /* Panoramic (cylindrical) */
        float half_rad = 0.5 * radians(u_ffov);
        float ang = u * half_rad;
        local = vec3(sin(ang), v * (half_rad / asp), cos(ang));
    }
    else if (mode == 4)
    {
        /* Lambert azimuthal equal-area (LAEA) */
        vec2 p = vec2(u * asp, v) * (u_ffov * (1.0 / 90.0));
        float sq = dot(p, p);
        if (sq > 4.0)
        {
            fragColor = vec4(0.0, 0.0, 0.0, 1.0);
            return;
        }
        float k = sqrt(1.0 - sq * 0.25);
        local = vec3(k * p.x, k * p.y, 1.0 - sq * 0.5);
    }
    else if (mode == 5)
    {
        /* Equirectangular (360 x 180) */
        float lng = u * PROJ_PI;
        float lat = v * (0.5 * PROJ_PI);
        float cl = cos(lat);
        local = vec3(sin(lng) * cl, sin(lat), cos(lng) * cl);
    }
    else
    {
        /* Mode 6: Panini */
        vec2 p = vec2(u * asp, v) * (u_ffov * (1.0 / 90.0));
        float div = 1.0 + dot(p, p);
        local = vec3((2.0 * p.x) / div, p.y, (1.0 - dot(p, p)) / div);
    }

    vec3 ldir = normalize(local);
    vec3 w = ldir.z * u_forward + ldir.x * u_right + ldir.y * u_up;
    vec3 cube_tc = vec3(-w.y, w.z, w.x);
    fragColor = vec4(texture(u_projcube, cube_tc).rgb, 1.0);
}
