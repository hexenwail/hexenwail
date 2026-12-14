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

/* The caustic light at world position p, before the intensity: a jsHexen2
 * TextEff frame (#808) when params.x is set, sampled at params.y repeats per
 * world unit, else the procedural pattern above.  C picks the frame and binds
 * it to tex (TextEff_CausticFrame, R_TextEff_BindUnits), so time only drives
 * the procedural one.  A sampler argument rather than a global, so each
 * includer keeps its own declaration and slot.  Call it before any discard:
 * the texture fetch takes implicit derivatives. */
vec3 CausticsColor(sampler2D tex, vec2 p, float t, vec2 params) {
    if (params.x > 0.0)
        return texture(tex, p * params.y).rgb;
    return vec3(Caustics(p, t));
}

#endif /* CAUSTICS_INC */
