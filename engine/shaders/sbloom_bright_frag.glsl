/* sbloom_bright -- threshold extraction: keep the part of each pixel's
 * luminance above u_threshold.  Moved from bloom_bright_frag_src (#450).
 * No #version line; gl_postprocess.c passes PP_FRAG_HEADER.
 */
#include "bloom.inc"

void main() {
    if (u_diamond > 0.0) {
        vec2 uv = u_bloom_view.xy + v_uv * u_bloom_view.zw;
        vec3 src = texture(u_scene, uv).rgb;
        if (u_diamond == 2.0) {
            /* Half direct, half via a twice-as-large intermediate.
             * Fold that intermediate's four samples into this draw. */
            vec2 d = 0.25 * u_rcpframe * u_bloom_view.zw;
            src = src * 0.5 + 0.125 * (texture(u_scene, uv + d).rgb
                                    + texture(u_scene, uv - d).rgb
                                    + texture(u_scene, uv + vec2(d.x, -d.y)).rgb
                                    + texture(u_scene, uv + vec2(-d.x, d.y)).rgb);
        }
        /* Each darkening pass multiplies by the ORIGINAL small image,
         * not by the result of the previous pass squared. */
        src = clamp(src, 0.0, 1.0);
        fragColor = vec4(pow(src, vec3(1.0 + u_bloomp.z)), 1.0);
        return;
    }
    vec3 c = texture(u_scene, v_uv).rgb;
    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    float w = max(0.0, lum - u_threshold);
    fragColor = vec4(c * (w / max(lum, 0.001)), 1.0);
}
