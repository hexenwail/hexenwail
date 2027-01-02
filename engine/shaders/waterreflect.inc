/* waterreflect.inc -- planar water reflection (#30), shared by the lit
 * (sworld_frag) and unlit (salias_frag) liquid programs' WATER_REFLECTION
 * variants, so the two kinds of water reflect alike.
 *
 * u_watertex holds the scene drawn from the eye mirrored in the water
 * (gl_waterreflect.c), the whole framebuffer at u_water_planar of its size,
 * so a fragment finds its reflection at its own screen position.
 * u_water_planar 0 is Shinywater's sphere map instead, and none of this runs.
 * u_water_refract 1 (#1304 W2) adds the scene under the water, from the
 * target's second column.
 */
#ifndef WATERREFLECT_INC
#define WATERREFLECT_INC

/* The liquid's own warp (EmitWaterPolys' frequency, its phase in
 * u_water_phase), which pushes both lookups about.  When the particle ripple
 * map (#1304 W3) is bound on unit 3 (u_texture3), its height gradient perturbs
 * both reflection and refraction lookups as well. */
vec2 WaterWobble(highp vec2 texcoord) {
    highp vec2 raw = texcoord * 64.0;
    vec2 w = vec2(sin(raw.y * 0.125 + u_water_phase),
                  sin(raw.x * 0.125 + u_water_phase));
    if (u_water_ripple.x > 0.0) {
        highp vec2 rg = (texture(u_texture3, v_worldxy * u_water_ripple.y).rg * 255.0 - 128.0) / 127.0;
        w += rg * u_water_ripple.z;
    }
    return w;
}

/* With a refraction (#1304 W2) the target is two columns side by side,
 * the reflection left and the refraction right (gl_waterreflect.c): a
 * screen position in 0..1 lands in column col, clamped half a texel inside
 * it so a ripple at its edge reads the edge, as CLAMP_TO_EDGE does for
 * the one-column target, and not the other column. */
highp vec2 WaterColumnUV(highp vec2 suv, highp float colw, float col) {
    suv.x = clamp(suv.x, 0.5 / colw, 1.0 - 0.5 / colw);
    return vec2((suv.x + col) * 0.5, suv.y);
}

/* The reflection under this fragment, pushed about by the wobble so the
 * mirror image ripples with the surface instead of lying on it. */
vec3 WaterReflectSample(sampler2D tex, highp vec2 texcoord) {
    vec2 wobble = WaterWobble(texcoord);
    if (u_water_columns > 1.5) {
        highp vec2 size = vec2(textureSize(tex, 0));
        highp float colw = size.x * 0.5;
        highp vec2 cuv = gl_FragCoord.xy * u_water_planar / vec2(colw, size.y);
        return texture(tex, WaterColumnUV(cuv + wobble * u_water_offset, colw, 0.0)).rgb;
    }
    highp vec2 suv = gl_FragCoord.xy * u_water_planar / vec2(textureSize(tex, 0));
    return texture(tex, suv + wobble * u_water_offset).rgb;
}

#ifndef OIT
/* What is under the water at this fragment, from the refraction column,
 * rippled the other way from the reflection, as FTEQW's altwater.glsl.
 * The rippled lookup can land where the refraction drew nothing (alpha 0,
 * the clear): beside a wall that rises out of the water, everything above
 * the clip plane is gone and the wall's far side is culled.  There the
 * unrippled lookup stands in, DarkPlaces' fix for the same hole.  Never
 * in an OIT twin: refracting faces draw with the opaque liquids. */
vec3 WaterRefractSample(sampler2D tex, highp vec2 texcoord) {
    vec2 wobble = WaterWobble(texcoord);
    highp vec2 size = vec2(textureSize(tex, 0));
    highp float colw = size.x * 0.5;
    highp vec2 cuv = gl_FragCoord.xy * u_water_planar / vec2(colw, size.y);
    vec4 r = textureLod(tex, WaterColumnUV(cuv - wobble * u_water_refract_offset, colw, 1.0), 0.0);
    if (r.a < 0.5)
        r = textureLod(tex, WaterColumnUV(cuv, colw, 1.0), 0.0);
    return r.rgb;
}

/* The finished liquid, fog and all, over the refraction by its alpha: what
 * the blend would have made of it over the scene, with the scene under the
 * water in place of the framebuffer, so the result is opaque.  An opaque
 * liquid (alpha 1) shows none of it. */
vec4 WaterRefractBlend(vec4 color, vec3 refr) {
    return vec4(color.rgb * color.a + (1.0 - color.a) * refr, 1.0);
}
#endif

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
