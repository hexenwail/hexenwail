/* Camera-facing light flares (#1304 L6). GL_ImmEnd submits four copies of
 * each source, with the corner signs in a_texcoord, the flare and sample
 * radii in a_lmcoord and the self-occlusion bias in a_color.a. */
#include "layout.inc"
#define UNIFORMS_VERT
#include "uniforms.inc"

VERT_IN(0) in vec3 a_position;
VERT_IN(1) in vec2 a_texcoord;
VERT_IN(2) in vec2 a_lmcoord;
VERT_IN(3) in vec4 a_color;
VERT_TEX(0) uniform highp sampler2D u_soft_depth;

VERT_OUT(0) out vec2 v_corner;
VERT_OUT(1) flat out vec3 v_color;

/* Test the source, not the billboard: a post covering part of the source
 * dims the entire flare. Do this per vertex, never per covered pixel.
 * u_viewproj maps NDC xy and reciprocal eye distance to the depth snapshot's
 * pixel coordinates and window depth, including viewsize and glDepthRange. */
float visibility(vec4 center, vec2 sampleRadius) {
    float slope = u_viewproj[2][2];
    if (slope == 0.0) // occlusion off or already traced on the CPU
        return 1.0;
    if (center.w <= 0.0)
        return 0.0;
    float invZ = 1.0 / max(center.w - a_color.a, 1.0);
    ivec2 size = textureSize(u_soft_depth, 0);
    float clear = 0.0;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            vec2 offset = vec2(float(x), float(y)) * 0.5 - 0.75;
            vec2 ndc = (center.xy + offset * sampleRadius) / center.w;
            if (any(greaterThanEqual(abs(ndc), vec2(1.0))))
                continue;
            vec3 window = (u_viewproj * vec4(ndc, invZ, 1.0)).xyz;
            ivec2 p = ivec2(floor(window.xy));
            if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, size)))
                continue;
            float d = texelFetch(u_soft_depth, p, 0).r;
            if (slope > 0.0 ? d <= window.z : d >= window.z)
                clear += 1.0;
        }
    }
    return clear / 16.0;
}

void main() {
    vec4 center = u_mvp * vec4(a_position, 1.0);
    // Unit camera axes: row lengths give the perspective scale for each axis.
    vec2 scale = vec2(length(vec3(u_mvp[0].x, u_mvp[1].x, u_mvp[2].x)),
                      length(vec3(u_mvp[0].y, u_mvp[1].y, u_mvp[2].y)));
    float vis = visibility(center, scale * a_lmcoord.y);
    v_color = a_color.rgb * vis;
    v_corner = a_texcoord;
    // Collapse fully hidden quads to a point before rasterization.
    vec2 corner = vis > 0.0 ? center.xy + scale * a_texcoord * a_lmcoord.x : center.xy;
    gl_Position = vec4(corner, center.zw);
    VK_FLIP_Y()
}
