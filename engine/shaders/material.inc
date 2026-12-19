/* material.inc -- tangent-space relief from _norm/_bump and surface
 * reflectance from _orm (metallic/roughness) or _gloss (legacy).
 *
 * TANGENT FRAME WITHOUT TANGENTS.  BSP surfaces carry no tangent attribute,
 * and adding one would mean a vertex-format change plus a generation pass
 * over every surface at load.  It is not needed: a tangent frame is fully
 * determined by how the texture coordinate varies across the surface, and
 * the fragment stage can read that straight off the screen-space derivatives
 * of position and UV (Christian Schuler's cotangent frame).  That costs a
 * handful of ALU, needs no new vertex data, and works unchanged for world
 * surfaces, brush ents and any other geometry that reaches this program.
 *
 * The geometric normal comes from cross(dFdx(p), dFdy(p)) rather than a
 * vertex normal, which is exact here -- every BSP surface is planar by
 * construction, so the face normal IS the surface normal with no
 * interpolation error.  Its sign follows triangle winding, so it is flipped
 * to face the viewer; in eye space "toward the viewer" is just -p.
 *
 * FAKE DELUXEMAPPING.  Hexen II bakes all lighting, dynamic lights included,
 * into the lightmap on the CPU (R_AddDynamicLights), so at this point there
 * is no light DIRECTION anywhere in the frame -- only an irradiance value.
 * Real per-pixel normal mapping needs one, and the ways to get it are a
 * deluxemap (which Hexen II BSPs do not have) or realtime lights (a far
 * larger project than this).  DarkPlaces hits the same wall and answers it
 * with r_glsl_deluxemapping 2, a fixed light vector in tangent space; this
 * is the same trick.  It is not physically correct and is not claimed to be:
 * it makes surface relief legible, which is the thing the feature was asked
 * for, and it does so consistently because the tangent frame is anchored to
 * the texture's own axes.
 *
 * RELIEF PRESERVES BRIGHTNESS BY CONSTRUCTION.  The N.L term is divided by the
 * response a FLAT normal would have produced, so a flat region of a normal
 * map yields exactly 1.0 and multiplies the lightmap by nothing.  Only
 * deviation from flat shades.  This is what stops installing a normal-map
 * pack from globally darkening a map -- the naive form multiplies everything
 * by L.z and quietly dims the whole level.
 *
 * Both world stages and all model variants use the same material response.
 */
#ifndef MATERIAL_INC
#define MATERIAL_INC

const vec3 MAT_LIGHTDIR = vec3(-0.35, -0.35, 0.868);
/* Below this much light-facing, relief fades out rather than dividing by a
 * vanishing flat response.  Only the model half can reach it -- see
 * MaterialShadeCore.  0.35 is ~70 degrees off the surface normal, past which
 * a bump's lit face and its shadowed face are nearly the same brightness
 * anyway, so there is little relief left to lose. */
const float MAT_GRAZE = 0.35;
/* Ceiling on the relief gain.  Only the model half can approach it; the world
 * half's fixed light tops out at 1/0.868 = 1.15, so this leaves it
 * bit-identical.  4 is a safety net against the divide running away near
 * edge-on light, not a shaper -- the fade above has already taken most of the
 * term out by the time it binds. */
const float MAT_MAXGAIN = 4.0;
mat3 CotangentFrame(highp vec3 N, highp vec3 p, highp vec2 uv) {
    highp vec3 dp1 = dFdx(p);
    highp vec3 dp2 = dFdy(p);
    highp vec2 duv1 = dFdx(uv);
    highp vec2 duv2 = dFdy(uv);
    highp vec3 dp2perp = cross(dp2, N);
    highp vec3 dp1perp = cross(N, dp1);
    highp vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    highp vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    /* Degenerate UVs (a zero-area triangle, or a surface seen exactly
     * edge-on) make both T and B zero and inversesqrt(0) infinite.  The max()
     * floor keeps the frame finite; the normal it produces is meaningless
     * there, but the fragment is sub-pixel and the alternative is a NaN that
     * propagates into the final colour as a black or white speck. */
    highp float d = max(dot(T,T), dot(B,B));
    highp float invmax = (d > 0.0) ? inversesqrt(d) : 0.0;
    return mat3(T * invmax, B * invmax, N);
}
/* A collapsed tangent frame can project a direction to zero.  In particular
 * L + V can vanish even in a good frame, when the eye opposes the light. */
highp vec3 MaterialUnit(highp vec3 v) {
    return v * inversesqrt(max(dot(v, v), 1e-16));
}
/* The tangent frame for a camera-relative position, with the geometric normal
 * recovered from its derivatives.  Split out of MaterialShade so the
 * directional variant below can build the frame once and still hand it to the
 * shared core.  uhexen2-4kcb. */
mat3 MaterialFrame(highp vec3 p, highp vec2 uv) {
    highp vec3 Ng = MaterialUnit(cross(dFdx(p), dFdy(p)));
    if (dot(Ng, p) > 0.0) Ng = -Ng;
    return CotangentFrame(Ng, p, uv);
}

/* The game supplies irradiance, not a reflection probe. Approximate half
 * with a uniform environment and half with the existing directional light.
 * The former reflects F0, so metal still shows its colour off-highlight
 * without giving it a diffuse lobe. Fade back to ambient on unlit faces.
 * All terms are relative to the game's unit-albedo Lambert response; its
 * 1/pi cancels the 1/pi in GGX D. Keep the narrow peak highp on ES. */
highp vec4 MaterialORM(highp vec3 orm, highp vec3 albedo, highp vec3 N,
                       highp vec3 L, highp vec3 V, highp float diffuse,
                       highp float w, highp float intensity) {
    highp vec3 F0 = mix(vec3(0.04), albedo, orm.b);
    highp float direct = 0.5 * w;
    highp vec3 spec = (1.0 - direct) * F0;
    highp float kd = 0.96 * (1.0 - orm.b);
    highp float NoL = dot(N, L);
    highp float NoV = dot(N, V);
    if (direct > 0.0 && NoL > 0.0 && NoV > 0.0) {
        highp vec3 H = MaterialUnit(L + V);
        highp float NoH = clamp(dot(N, H), 0.0, 1.0);
        highp float f = 1.0 - clamp(dot(V, H), 0.0, 1.0);
        highp float f2 = f * f;
        highp float Fc = f2 * f2 * f;
        highp vec3 F = mix(F0, vec3(1.0), Fc);   /* Schlick */
        kd *= 1.0 - direct * Fc;

        /* G is perceptual roughness. Bound alpha for mirror-smooth texels
         * and fold N.L into the height-correlated Smith visibility. */
        highp float a = max(orm.g * orm.g, 0.04);
        highp float a2 = a * a;
        highp float d = 1.0 + (a2 - 1.0) * NoH * NoH;
        highp float D = a2 / (d * d);
        highp float gv = NoL * sqrt(a2 + (1.0 - a2) * NoV * NoV);
        highp float gl = NoV * sqrt(a2 + (1.0 - a2) * NoL * NoL);
        highp float visNL = 0.5 * NoL / max(gv + gl, 1e-6);
        spec += F * (direct * D * visNL);
    }
    /* Both lobes draw on the same baked light. R occludes that light,
     * not emissive pixels, fog or any other later additions. */
    return orm.r * vec4(diffuse * kd, spec * intensity);
}

/* What a texel of the material maps says, read once: the decoded, scaled
 * normal and the gloss or ORM texel.  Split from the shading so realtime
 * lighting (#158 slice 5) can shade one texel under many lights. */
struct MatTexel {
    highp vec3 n;
    highp vec3 surf;
};
MatTexel MaterialSample(sampler2D normtex, sampler2D surfaceTex, highp vec2 uv, vec3 params) {
    MatTexel t;
    /* Decode [0,1] -> [-1,1].  A pack that ships a flat 128,128,255 map, or
     * the sentinel bound when it ships none, decodes to (0,0,1). */
    t.n = vec3(0.0, 0.0, 1.0);
    if (params.x > 0.0) {
        highp vec3 mapped = mix(t.n, texture(normtex, uv).xyz * 2.0 - 1.0, params.x);
        if (dot(mapped, mapped) > 0.0) t.n = normalize(mapped);
    }
    t.surf = texture(surfaceTex, uv).rgb;
    return t;
}

/* Returns vec4(diffuse scale, specular rgb): .x multiplies the lightmap, .yzw
 * is added after it.  One call rather than two so the cutout and opaque
 * fragment variants cannot drift apart.
 *
 * `Lt` is the light direction ALREADY IN TANGENT SPACE.  The world half passes
 * the MAT_LIGHTDIR constant straight through; the model half (uhexen2-4kcb)
 * rotates a real direction into the frame first, and so does realtime
 * lighting, once per light (world_dlight.inc, #158 slice 5). */
highp vec4 MaterialEval(MatTexel t, mat3 TBN, highp vec3 p, highp vec3 Lt,
                        vec3 params, bool useORM, vec3 albedo) {
    highp vec3 n = t.n;
    float ndotl = max(dot(n, Lt), 0.0);
    /* Divide out the flat response so flat == no change.  Lt.z IS that
     * response, because a flat normal is (0,0,1), which is why the ratio is
     * EXACTLY 1.0 for a flat normal at any light angle -- the numerator and
     * the denominator are the same quantity.  That identity is what stops a
     * normal-map pack from globally darkening the scene, and it is why the
     * guard below bounds the RATIO rather than the divisor: flooring Lt.z
     * instead would make the two differ, and a flat map would come out at
     * Lt.z/MAT_GRAZE < 1 -- darkening every model the light merely grazes,
     * including models with no sidecar at all, which sample the flat sentinel
     * and must be pixel-identical to the path being off.
     *
     * The world half's Lt is the MAT_LIGHTDIR constant, whose .z is 0.868, so
     * `w` is 1 and the cap (max ratio 1/0.868 = 1.15) never binds: this
     * reduces to the plain ndotl/MAT_LIGHTDIR.z it has always computed.  The
     * model half's Lt varies per fragment, and on a surface the light grazes
     * or backfaces its .z falls to 0, where the ratio runs away.  Cap it, and
     * fade the whole term back to flat as the light goes edge-on: relief is a
     * redistribution of arriving light, and no light arrives at a face turned
     * away from the source.  uhexen2-4kcb. */
    float w = smoothstep(0.0, MAT_GRAZE, Lt.z);
    float ratio = min(ndotl / max(Lt.z, 1e-4), MAT_MAXGAIN);
    float diffuse = mix(1.0, ratio, w);
    if (useORM) {
        highp vec3 orm = t.surf;
        /* With highlights disabled keep relief and AO, including on metal. */
        if (params.y <= 0.0) return vec4(diffuse * orm.r, vec3(0.0));
        /* Cotangent axes need not be unit length on a stretched UV chart. */
        return MaterialORM(orm, albedo, n, Lt,
                           MaterialUnit(-p * TBN), diffuse, w, params.y);
    }
    vec3 spec = vec3(0.0);
    if (params.y > 0.0) {
        /* Camera is at the origin of p's frame, so the view vector is -p. */
        highp vec3 V = MaterialUnit(-p) * TBN;
        vec3 H = MaterialUnit(Lt + V);
        float s = pow(max(dot(n, H), 0.0), params.z);
        /* Same fade as the diffuse term, and for the same reason: a highlight
         * on a face the light cannot reach is light invented from nothing. */
        spec = t.surf * s * params.y * w;
    }
    return vec4(diffuse, spec);
}
highp vec4 MaterialShadeCore(sampler2D normtex, sampler2D surfaceTex, highp vec2 uv,
                             mat3 TBN, highp vec3 p, highp vec3 Lt,
                             vec3 params, bool useORM, vec3 albedo) {
    return MaterialEval(MaterialSample(normtex, surfaceTex, uv, params), TBN, p, Lt,
                        params, useORM, albedo);
}
/* World surfaces: a fixed tangent-space direction, anchored to the texture's
 * own axes because a BSP face carries no light direction. */
highp vec4 MaterialShade(sampler2D normtex, sampler2D surfaceTex, highp vec2 uv,
                         highp vec3 p, vec3 params, bool useORM, vec3 albedo) {
    return MaterialShadeCore(normtex, surfaceTex, uv, MaterialFrame(p, uv), p,
                             useORM ? normalize(MAT_LIGHTDIR) : MAT_LIGHTDIR,
                             params, useORM, albedo);
}
/* Alias models: `L` arrives in the SAME frame as `p` -- eye space on the
 * immediate and skeletal paths, world space on the instanced one -- and is
 * rotated into tangent space here.  The two frames differ by a pure rotation,
 * under which the whole tangent-space computation is invariant, so each vertex
 * shader can stay in whatever frame it already had. */
highp vec4 MaterialShadeDir(sampler2D normtex, sampler2D surfaceTex, highp vec2 uv,
                            highp vec3 p, vec3 L, vec3 params, bool useORM, vec3 albedo) {
    mat3 TBN = MaterialFrame(p, uv);
    return MaterialShadeCore(normtex, surfaceTex, uv, TBN, p,
                             MaterialUnit(L * TBN), params, useORM, albedo);
}

#endif /* MATERIAL_INC */
