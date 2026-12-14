/* caustics.inc -- procedural underwater caustics, a cheap 2-sin product with
 * ~104 world-unit tiling (Hexen II uses 1 unit ~ 1 inch).  The pow steepens
 * the highlight so the additive contribution reads as crisp light caustics
 * rather than a smooth modulation.  Time advances via the caller's t, so the
 * pattern flows.  uhexen2-6bfm.
 *
 * One copy for the alias and world stages, so a model and the floor it stands
 * on get the same highlight band; it was gl_shader.c's GLSL_CAUSTICS_FN until
 * the world fragment stages became files (#450, world slice W2).
 */
#ifndef CAUSTICS_INC
#define CAUSTICS_INC

float Caustics(vec2 p, float t) {
    vec2 q1 = p * 0.06 + vec2(t * 0.42, t * 0.31);
    vec2 q2 = p * 0.05 - vec2(t * 0.27, t * 0.49);
    float c1 = sin(q1.x + sin(q1.y + t));
    float c2 = sin(q2.y * 1.3 + sin(q2.x * 0.9 + t * 1.1));
    return pow(max(c1 * c2 * 0.5 + 0.5, 0.0), 4.0);
}

/* jsHexen2 TextEff caustics (#808): the frame C picked and bound to tex
 * (TextEff_CausticFrame, R_TextEff_BindUnits), at params.y repeats per world
 * unit.  C re-centres every frame on the set's mean luminance at load
 * (TextEff_CenterOnMean), so 0.5 is "average light" and the caller modulates
 * around it:
 *
 *     color.rgb *= CausticsModulate(texel, intensity);
 *
 * which leaves the surface's average brightness where it was and lets the
 * pack's cell pattern carry the effect.  The procedural arm is not routed
 * through here: its callers keep master's `color.rgb * c * intensity` exactly
 * (tools/test_texteff_wiring.py pins it), so a player without the pack gets
 * bit-identical frames.  A sampler argument rather than a global, so each
 * includer keeps its own declaration and slot.  Fetch before any discard:
 * the texture read takes implicit derivatives. */
/* At the default r_caustics_intensity 0.35 the v38 frames (spread about
 * +-0.35 around their mean) swing the floor by up to about +-75% at the
 * extremes, the average unchanged: a gain of 2 left the pattern near
 * invisible, 8 started to look harsh (a sweep on demo1, #812).  Clamped at
 * 0 so a high intensity cannot go negative. */
#define CAUSTICS_TEX_GAIN 6.0
vec3 CausticsTexel(sampler2D tex, vec2 p, vec2 params) {
    return texture(tex, p * params.y).rgb;
}
vec3 CausticsModulate(vec3 texel, float intensity) {
    return max(vec3(1.0) + (texel - vec3(0.5)) * (CAUSTICS_TEX_GAIN * intensity), vec3(0.0));
}

/* The TextEff detail texture's coordinate (#808), here beside the caustics
 * because both world stages include this file and no other they share.  In
 * the diffuse texture's texel space, so the grain is one size on walls whose
 * textures differ in size: `repeats` detail tiles per 256 texels.  A Quake
 * texel is about a world unit; a replacement pack's 4x textures give 4x finer
 * grain, which r_detail_scale corrects. */
highp vec2 DetailUV(highp vec2 uv, sampler2D diffuse, float repeats) {
    return uv * vec2(textureSize(diffuse, 0)) * (repeats / 256.0);
}

#endif /* CAUSTICS_INC */
