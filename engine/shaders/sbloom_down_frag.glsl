/* sbloom_down -- 4-tap box downsample of the previous bloom level.
 * Moved from bloom_down_frag_src (#450).
 * No #version line; gl_postprocess.c passes PP_FRAG_HEADER.
 */
#include "bloom.inc"

/* The even-sized diamonds are symmetric about the central four taps.
 * Fold to one octant: a is distance along the shorter axis, b the longer. */
float diamondWeight(int a, int b, int n) {
    if (n == 8) {
        if (a == 0) return vec4(0.9, 0.6, 0.3, 0.1)[b];
        if (a == 1) return vec4(0.0, 0.4, 0.2, 0.0)[b];
        return 0.0;
    }
    if (a == 0) return n == 6 ? vec3(0.9, 0.5, 0.1)[b] : vec2(0.9, 0.4)[b];
    return b == 1 ? 0.3 : 0.0;
}

vec3 diamond(int n) {
    ivec2 size = textureSize(u_scene, 0);
    ivec2 p = ivec2(gl_FragCoord.xy);
    float gain = u_bloomp.z * (n == 8 ? 0.3 : n == 6 ? 0.5 : 0.8);
    /* ONE, ONE_MINUS_SRC_COLOR on top of the darkened image is a
     * product of complements. Shift in screen coordinates (Y down);
     * shifted quads contribute nothing beyond their edges. */
    vec3 rest = 1.0 - texelFetch(u_scene, p, 0).rgb;
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            ivec2 shift = ivec2(x, y) - n / 2;
            ivec2 d = max(shift, -shift - 1);
            float w = gain * diamondWeight(min(d.x,d.y), max(d.x,d.y), n);
            ivec2 q = p + ivec2(-shift.x, shift.y);
            if (w >= 0.01 && all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, size)))
                rest *= 1.0 - min(w, 1.0) * texelFetch(u_scene, q, 0).rgb;
        }
    }
    return 1.0 - rest;
}

void main() {
    if (u_diamond > 0.0) {
        fragColor = vec4(diamond(int(u_diamond)), 1.0);
        return;
    }
    vec2 h = u_rcpframe * 0.5;
    vec4 s = texture(u_scene, v_uv + vec2(-h.x,-h.y))
           + texture(u_scene, v_uv + vec2( h.x,-h.y))
           + texture(u_scene, v_uv + vec2(-h.x, h.y))
           + texture(u_scene, v_uv + vec2( h.x, h.y));
    fragColor = s * 0.25;
}
