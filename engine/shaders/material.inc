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
 * deluxemap (which stock Hexen II BSPs do not have; a map compiled with one
 * gets it, see DELUXEMAPS below) or realtime lights (r_rtworld).  DarkPlaces
 * hits the same wall and answers it with r_glsl_deluxemapping 2, a fixed
 * light vector in tangent space; this is the same trick.  It is not physically correct and is not claimed to be:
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
 * the MAT_LIGHTDIR constant straight through, or a deluxemap's direction
 * (WorldLightDir); the model half (uhexen2-4kcb)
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
/* World surfaces: `Lt` in tangent space, from WorldLightDir below.  `uv` is
 * where the maps are read, `fuv` the surface's own coordinate the frame is
 * taken from: the two differ only under offset mapping (OffsetMapUV below). */
highp vec4 MaterialShadeLt(sampler2D normtex, sampler2D surfaceTex, highp vec2 uv, highp vec2 fuv,
                           highp vec3 p, highp vec3 Lt, vec3 params, bool useORM, vec3 albedo) {
    return MaterialShadeCore(normtex, surfaceTex, uv, MaterialFrame(p, fuv), p, Lt,
                             params, useORM, albedo);
}
/* The fixed direction, anchored to the texture's own axes, for a face that
 * carries no light direction: every face of a map without a deluxemap. */
highp vec3 WorldFixedLightDir(bool useORM) {
    return useORM ? normalize(MAT_LIGHTDIR) : MAT_LIGHTDIR;
}
highp vec4 MaterialShade(sampler2D normtex, sampler2D surfaceTex, highp vec2 uv, highp vec2 fuv,
                         highp vec3 p, vec3 params, bool useORM, vec3 albedo) {
    return MaterialShadeLt(normtex, surfaceTex, uv, fuv, p, WorldFixedLightDir(useORM),
                           params, useORM, albedo);
}

/* DELUXEMAPS (#1304 L3): the direction the baked light arrives from, per
 * luxel, which a compiler writes beside the lightmap (ericw-tools -lux or
 * -bspxlux; a .lux, a .dlit or the BSPX LIGHTINGDIR lump).  gl_rsurf.c
 * (LM_BuildDeluxemapBlock) folds a face's styles into one direction per luxel,
 * already turned into THIS frame -- x along the texture's u, y along its v, z
 * the face normal -- and stores it as (d + 1) / 2 in the rgb of an atlas laid
 * out exactly as the lightmap's, so `lmuv` addresses both.  Alpha is 1 on a
 * face that has a direction and 0 on one that has none (no lighting, or a
 * brush model whose map came with no deluxemap): that face keeps the fixed
 * direction.  Every face's alpha is uniform and LM_GUTTER copies its edge
 * outward, so bilinear filtering never mixes the two.
 *
 * The stages call this only while the frame's u_deluxe is set (the map has
 * a deluxemap and r_deluxemapping is on), and MaterialShade itself otherwise:
 * not this function's fallback, because with MAT_LIGHTDIR a constant the
 * compiler folds it into the shading, and a Vulkan driver rounds a pixel of
 * that differently from the same maths on a vector chosen at run time.
 * MaterialEval already handles a light that grazes or backfaces the surface
 * (the model half's fade), which a real direction, unlike the fixed one, can
 * do. */
highp vec3 WorldLightDir(sampler2D deluxemap, highp vec2 lmuv, bool useORM) {
    vec4 d = texture(deluxemap, lmuv);
    if (d.a > 0.5) return MaterialUnit(d.rgb * 2.0 - 1.0);
    return WorldFixedLightDir(useORM);
}

/* OFFSET MAPPING (r_offsetmapping, FTEQW gap M1 in #1304).  The normal map's
 * alpha is a height, 1 at the surface and 0 at the deepest: the DarkPlaces
 * convention every pack was authored against (darkplaces.txt, "_norm ... alpha
 * channel may carry bumpmap height") and what IMG_HeightToNormal leaves in
 * alpha when it converts a _bump.  The flat sentinel's alpha is 1, and so is a
 * _norm's that was saved without one, so a texture with no height comes back
 * at exactly its own coordinate in both modes: depth 0, and D * 0 adds nothing.
 *
 * The maths is FTEQW's offsetmap() (gl_vidcommon.c, sys/offsetmapping.h), which
 * is DarkPlaces': the full depth is `scale` texture repeats along the view
 * ray's tangent projection, NOT divided by its z ("offset limiting"), so a
 * grazing view cannot run the read off to infinity.  Mode 1 starts at full
 * depth and backs off by a third of it per unit of height, three times.  Mode
 * 2 marches down the ray in equal steps while it is above the height, then
 * bisects the last step.  Two departures, both so a height of 1 moves nothing:
 * the march advances only while strictly above (FTEQW's step() also advances
 * when level, so a flat top slid one step), and the bisection's result is
 * capped at the surface.
 *
 * The sign is not FTEQW's vec2(-1, 1): its frame comes from Quake's s/t axes,
 * where t runs down the texture, while the cotangent frame here is the true
 * gradient of u and v, so a deeper texel lies simply further from the eye,
 * along -V.xy.
 *
 * Height reads take the SURFACE's derivatives (textureGrad): a relief march's
 * coordinate jumps at every step, and an implicit-gradient read there would
 * pick the smallest mip along each step's edge.
 *
 * The ES tier marches in fewer, larger steps, since every step is a dependent
 * read on a phone's GPU.  FTEQW drops relief on ES altogether. */
#ifdef GL_ES
#define OFFSETMAP_LINEAR 6
#define OFFSETMAP_REFINE 3
#else
#define OFFSETMAP_LINEAR 10
#define OFFSETMAP_REFINE 5
#endif
/* `mode` 1 offset, 2 relief; `scale` the full depth in texture repeats.  `uv`
 * is the surface's coordinate, and the frame is taken from it. */
highp vec2 OffsetMapUV(sampler2D normtex, highp vec2 uv, highp vec3 p, float mode, float scale) {
    highp vec3 V = MaterialUnit(-p) * MaterialFrame(p, uv);
    highp vec2 dx = dFdx(uv);
    highp vec2 dy = dFdy(uv);
    /* The read for a depth d is uv + D * d, d 0 at the surface, 1 deepest. */
    highp vec2 D = -V.xy * scale;
    if (mode > 1.5) {
        highp float dz = 1.0 / float(OFFSETMAP_LINEAR);
        highp float z = 1.0;    /* the ray's height, 1 - depth */
        for (int i = 0; i < OFFSETMAP_LINEAR; i++)
            z -= dz * (1.0 - step(z, textureGrad(normtex, uv + D * (1.0 - z), dx, dy).a));
        /* The crossing is inside the last step: start at its middle. */
        highp float f = 0.5 * dz;
        z += f;
        for (int i = 0; i < OFFSETMAP_REFINE; i++) {
            f *= 0.5;
            /* At or below the height: back up the ray; above it: on down. */
            z += f * (2.0 * step(z, textureGrad(normtex, uv + D * (1.0 - z), dx, dy).a) - 1.0);
        }
        return uv + D * (1.0 - min(z, 1.0));
    }
    highp vec2 D3 = D * (1.0 / 3.0);
    highp float k = 3.0;    /* three times the depth */
    k -= textureGrad(normtex, uv + D3 * k, dx, dy).a;
    k -= textureGrad(normtex, uv + D3 * k, dx, dy).a;
    k -= textureGrad(normtex, uv + D3 * k, dx, dy).a;
    return uv + D3 * k;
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
