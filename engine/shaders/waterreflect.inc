/* waterreflect.inc -- planar water reflection (#30), shared by the lit
 * (sworld_frag) and unlit (salias_frag) liquid programs' WATER_REFLECTION
 * variants, so the two kinds of water reflect alike.
 *
 * u_watertex holds the scene drawn from the eye mirrored in the water
 * (gl_waterreflect.c), the whole framebuffer at u_water_planar of its size,
 * so a fragment finds its reflection at its own screen position.
 * u_water_planar 0 is Shinywater's sphere map instead, and none of this runs.
 */
#ifndef WATERREFLECT_INC
#define WATERREFLECT_INC

/* The reflection under this fragment, pushed about by a wobble on the
 * liquid's own warp (EmitWaterPolys' frequency, its phase in u_water_phase)
 * so the mirror image ripples with the surface instead of lying on it. */
vec3 WaterReflectSample(sampler2D tex, highp vec2 texcoord) {
    highp vec2 raw = texcoord * 64.0;
    vec2 wobble = vec2(sin(raw.y * 0.125 + u_water_phase),
                       sin(raw.x * 0.125 + u_water_phase));
    highp vec2 suv = gl_FragCoord.xy * u_water_planar / vec2(textureSize(tex, 0));
    return texture(tex, suv + wobble * u_water_offset).rgb;
}

/* How much of the reflection a fragment shows, from the cosine of the view
 * angle: for a level surface the eye's height over it divided by the
 * distance to it.  DarkPlaces' water term at its default reflectmin 0 and
 * reflectmax 1, (1 - cos)^2: steeper than Schlick's physical (1 - cos)^5
 * from an F0 of 0.02, which leaves a pool seen from a few steps away all
 * but unreflecting. */
float WaterFresnel(float eyeheight, float dist) {
    float m = 1.0 - clamp(eyeheight / max(dist, 1.0), 0.0, 1.0);
    return m * m;
}

/* The liquid (colour and alpha as drawn) under a reflection of weight f.
 * Over the scene behind it that is f * refl + (1 - f) * (what the liquid
 * already showed), which as one blended layer is alpha a + f * (1 - a): an
 * opaque liquid stays opaque, a translucent one shows the reflection
 * instead of a share of what is under it, never more of it. */
vec4 WaterReflectBlend(vec4 color, vec3 refl, float f) {
    float a = color.a + f * (1.0 - color.a);
    return vec4((f * refl + (1.0 - f) * color.a * color.rgb) / max(a, 1e-4), a);
}

#endif /* WATERREFLECT_INC */
