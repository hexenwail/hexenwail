/* world_dlight.inc -- CLUSTERED GPU DYNAMIC LIGHTING, the world's shading
 * half.  uhexen2-26bm, phase B of uhexen2-a5nn.1; gl_lightcluster.c is the
 * half that fills the grid, lightgrid.inc the froxel lookup this calls.
 *
 * Every fragment finds the froxel it sits in, reads that froxel's 128-bit light
 * mask, and evaluates the handful of lights the mask names.  What it replaces
 * is R_AddDynamicLights: a CPU walk that rewrote lightmap blocks and re-uploaded
 * every dirtied atlas page, every frame, for every torch.
 *
 * DESKTOP GL 4.3 ONLY, and not by choice.  The whole thing needs an SSBO and a
 * compute pass to fill the grid, and the ES/WebGL2 tier has neither (WebGL2 is
 * GLSL ES 3.00: no shader storage blocks, no findLSB).  Include this under
 * #ifndef GL_ES, after lightgrid.inc and dlshadow.inc; the CPU path stays live on that tier
 * permanently -- finding 1 on uhexen2-a5nn.1, and the reason this is an
 * ADDITIONAL path rather than a replacement.
 *
 * THE MATH IS R_AddDynamicLights, PER PIXEL.  Same shape: reduce the radius by
 * the light's distance to the surface plane, drop the light if what remains is
 * under its minlight, project the light onto the plane, and fall off linearly
 * from there.  Three differences, all of which make the GPU version the more
 * correct one, and the first of which is VISIBLE and worth knowing about:
 *
 *   - THE DISTANCE IS MEASURED IN WORLD UNITS.  The CPU path measures it in
 *     TEXTURE units: its `local` comes from DotProduct(impact, tex->vecs[i]),
 *     and a surface's texture vectors are the texture axes divided by its
 *     texture scale, so they are only unit length at scale 1.  The falloff then
 *     compares that texture-space distance against a radius in world units.
 *     The upshot is a dynamic light whose SIZE DEPENDS ON THE TEXTURE SCALE of
 *     whatever it lands on -- measured on demo1's corridor floor, |vecs| is
 *     0.6667 (scale 1.5), so the CPU pool there is half again as wide as the
 *     light's actual radius, and correspondingly brighter at any given point.
 *     This is inherited Quake behaviour, not something Hexen II added, and
 *     Ironwail's per-pixel path does not reproduce it.  Neither does this.
 *     EXPECT DYNAMIC LIGHTS TO TIGHTEN on scaled-texture surfaces; that is the
 *     bug being removed, and it is the bulk of what an A/B between the two
 *     paths shows.
 *   - THE IN-PLANE DISTANCE IS EUCLIDEAN, not the CPU's `max + min/2` octagon,
 *     a software-rasteriser trick for dodging a square root per luxel.  It
 *     over-estimates diagonal distance by about 6%, so it draws lights very
 *     slightly octagonal.  Small next to the above, and the opposite sign.
 *   - IT IS EVALUATED PER PIXEL, not per 16-unit luxel and interpolated.  Close
 *     up against a wall this is the visible win: the light no longer has a
 *     lattice.
 *
 * THE NORMAL COMES FROM SCREEN-SPACE DERIVATIVES of the eye-space position,
 * which is exact here -- every BSP face is planar by construction, so the face
 * normal IS the surface normal with no interpolation error.  Same reasoning as
 * the material-map tangent frame (material.inc), and the same reason neither
 * needs a normal attribute on the vertex.  Its sign follows triangle winding
 * and screen orientation, so it is arbitrary, and it is turned toward the eye
 * (the eye-space origin) before anything reads it.  That is the face's FRONT:
 * with gl_cull on (the default; the mirror pass swaps the face) the rasterizer
 * passes only the side a BSP face's winding faces, so the side a fragment is
 * seen from is the side its lightmap belongs to.  Under gl_cull 0 a back face
 * seen from inside solid is lit from the eye's side, which nobody can see.  The projection
 * N * dot(lpos - p, N) does not care which way N points; the test below does.
 *
 * A LIGHT BEHIND THE FACE DOES NOT LIGHT IT (GitHub #97, r_dlight_occlusion).
 * R_AddDynamicLights lit both sides of a plane, so a torch lit the far side of
 * its own wall; the one-sided test drops a light more than u_dlight_onesided
 * units behind the face's front plane, the same test the CPU twins make
 * against the BSP plane (gl_rsurf.c, gl_rlight.c, r_surf.c, r_light.c).  The
 * tolerance, about 2 units, is for torches whose origin sits a unit or two
 * inside their wall; the lit side keeps abs(pdist), so a light inside that
 * band falls off exactly as it did.  0 is vanilla, both sides: what
 * r_dlight_occlusion 0 writes, and what lit water writes around its batches
 * (EmitWaterPolys), because a liquid surface is seen, and lit, from both.
 *
 * THE ALIAS HALF HAS NO SUCH TEST, deliberately.  alias_dlight.inc lights a
 * model as a point-ish receiver with no surface plane to be behind: a torch
 * behind a monster's back still lights the monster, as it should, and what
 * would stop it lighting one through a wall is visibility, not a plane.
 *
 * IT WORKS IN EYE SPACE, so lights are transformed by u_lightview per light per
 * fragment.  The froxel grid is defined in eye space, v_eyepos is the one
 * position this shader has that is correct for BOTH world surfaces and brush
 * ents (the entity transform lives inside u_modelview and never reaches
 * a_position), and one space for the lookup and the shading is one space to get
 * right.  u_lightview is the view matrix WITHOUT the entity transform, which is
 * exactly the matrix the grid was clustered with.
 *
 * A NOTE ON WHY THE NORMAL IS COMPUTED BEFORE THE MASK IS TESTED.  It is
 * tempting to bail out early on an empty mask, and wrong: derivatives are
 * undefined in non-uniform control flow, neighbouring pixels in a 2x2 quad
 * routinely fall in different froxels, and the resulting garbage normal would
 * show up as speckle along froxel boundaries.  The only branch this may sit
 * behind is `u_dlight_scale > 0.0`, which is uniform across the draw.
 *
 * Moved from gl_shader.c's GLSL_DLIGHT_FN with the world fragment stages
 * (#450, world slice W2); token-identical to its ClusteredDlight.  The alias
 * family's half is alias_dlight.inc, which says why it is not a reuse of this.
 *
 * A LIGHT THE FACE CANNOT SEE DOES NOT LIGHT IT EITHER, under
 * r_dlight_occlusion 2 (#97, P4): each light that survives the rejects is
 * scaled by DlShadowFactor, its cube shadow map's answer for this point
 * (dlshadow.inc).  The one-sided test above still runs first -- the maps
 * store a face turned toward the light pushed back by its slope, and its far
 * side as it is (sshadow_frag), so a light just behind a face reads that face
 * as unshadowed and only this test rejects it.  With no map, or u_dlsparams.x 0, the term is the old one
 * untouched, which is what r_dlight_occlusion 0 and 1 draw.
 */
#ifndef WORLD_DLIGHT_INC
#define WORLD_DLIGHT_INC

/* REALTIME MAP LIGHTS (#158, docs/design/realtime-lighting.md section 6).
 * What one light.exe light adds at a point, before rangescale, lightstyle and
 * colour: the same function as RTL_Contribution (r_rtlights_parse.c), which
 * tools/test_rtlights_shader.py compiles this against.  dv is light minus
 * point and N the unit face normal toward the eye, in any one space;
 * spotcos -2 is no cone, and rt is (signed intensity, distance scale,
 * formula, style).  Written with nothing but float and vec3 arithmetic so
 * that test can compile it as C++. */
float RTLightTerm(highp vec3 dv, highp vec3 N, highp vec3 spotdir, float spotcos,
                  float radius, float anglescale, vec4 rt) {
    float pd = dot(dv, N);
    if (pd <= 0.0) return 0.0;                      /* behind the face, or on it */
    float dist = length(dv);
    if (dist >= radius) return 0.0;
    if (-dot(spotdir, dv) < spotcos * dist) return 0.0;
    float x = dist * rt.y;
    float add;
    if (rt.z < 0.5) add = (rt.x >= 0.0) ? rt.x - x : rt.x + x;     /* light.exe's */
    else if (rt.z < 1.5) add = rt.x * 128.0 / x;
    else if (rt.z < 2.5) add = rt.x * 16384.0 / (x * x);
    else if (rt.z < 3.5) add = rt.x;
    else add = rt.x * 16384.0 / ((x + 128.0) * (x + 128.0));
    return add * ((1.0 - anglescale) + anglescale * pd / dist);
}

#ifdef SUNSHADOW
/* The sun (#158 slice 4, #198): light.exe added sunlight * ((1 - s) + s cos)
 * to a luxel whose ray toward the sun reached a sky face, and nothing to one
 * facing away.  The ray is cascade c's depth map (gl_shadow.c SUN_Cascade):
 * the first cascade whose reach covers the view depth vd, the lookup moved
 * u_sunparams.z texels along the face's normal and compared u_sunparams.y
 * nearer.  Past the last cascade, the last cascade (r_rtsun_distance 0
 * reaches the whole map). */
float SunShadow(highp vec3 wp, highp vec3 nw, highp float vd) {
    int n = int(u_sunparams.x);
    int c = 0;
    for (int k = 0; k < 3; k++)
        if (k < n - 1 && vd > u_sunsplit[k]) c = k + 1;
    highp vec3 q = (u_sunvp[c] * vec4(wp + nw * (u_sunparams.z * u_suntexel[c]), 1.0)).xyz;
    /* Four bilinear compares half a texel apart: a 3x3-texel footprint,
     * nearer the soft edge of a luxel grid than one 2x2 compare. */
    highp float h = 0.5 / float(textureSize(u_sunshadowmap, 0).x);
    highp float ref = q.z - u_sunparams.y;
    float sum = texture(u_sunshadowmap, vec4(q.x - h, q.y - h, float(c), ref))
              + texture(u_sunshadowmap, vec4(q.x + h, q.y - h, float(c), ref))
              + texture(u_sunshadowmap, vec4(q.x - h, q.y + h, float(c), ref))
              + texture(u_sunshadowmap, vec4(q.x + h, q.y + h, float(c), ref));
    return 0.25 * sum;
}

/* What the sun adds at eye-space p with eye-space front normal N, in the
 * units the map lights' sum takes (ClusteredDlight's rtsum). */
vec3 SunTerm(highp vec3 p, highp vec3 N) {
    highp vec3 nw = transpose(mat3(u_lightview)) * N;
    float c = dot(nw, u_sundir.xyz);
    if (c <= 0.0) return vec3(0.0);
    float a = (1.0 - u_suncolor.w) + u_suncolor.w * c;
    return a * SunShadow(DlShadowWorldPos(p), nw, -p.z) * u_suncolor.rgb;
}
#endif

/* Normal and gloss maps under the realtime lights (#158 slice 5).  With
 * r_rtworld off the material path has no light direction and fakes one
 * (material.inc MAT_LIGHTDIR); here every light has one, so each light's
 * term is shaded by MaterialEval with its own direction, rotated into the
 * texel's tangent frame: .x scales the term (relief; exactly what the flat
 * normal gives it, 1, on a flat map), .yzw is the highlight it adds.  The
 * minlight floor is ambient and takes no relief. */
struct RtMaterial {
    bool on;
    MatTexel t;
    mat3 TBN;
    vec3 params;
    bool orm;
    vec3 albedo;
};
highp vec4 RtRelief(RtMaterial m, highp vec3 p, highp vec3 L) {
    return MaterialEval(m.t, m.TBN, p, MaterialUnit(L * m.TBN), m.params, m.orm, m.albedo);
}
/* The same for the light with no direction -- the floor and whatever share
 * of the lightmap r_rtworld keeps: no relief and no highlight, but an ORM
 * texel still occludes it, splits its energy and reflects F0 from it, as
 * MaterialORM does with no direct lobe. */
highp vec4 RtAmbient(RtMaterial m) {
    if (!m.orm) return vec4(1.0, vec3(0.0));
    highp vec3 orm = m.t.surf;
    if (m.params.y <= 0.0) return vec4(orm.r, vec3(0.0));
    return orm.r * vec4(0.96 * (1.0 - orm.b), mix(vec3(0.04), m.albedo, orm.b) * m.params.y);
}
/* Fold the map lights' sum into the lightmap with the compiler's minlight
 * floor.  With a material, the part that is not the lights' -- what the
 * lightmap kept, or the floor where that is higher -- is the ambient, and
 * takes RtAmbient instead of a light's relief. */
vec3 RtFold(vec3 lm, vec3 rtsum, vec3 rtspec, RtMaterial m, inout vec3 spec) {
    if (!m.on) return max(lm + rtsum * u_dlight_scale, u_rtmin);
    vec3 lit = rtsum * u_dlight_scale;
    vec3 amb = max(lm + lit, u_rtmin) - lit;
    highp vec4 a = RtAmbient(m);
    spec += amb * a.yzw + rtspec * u_dlight_scale;
    return amb * a.x + lit;
}

/* The lighting with the material shaded per light; `spec` the highlights,
 * in the units of the returned light, which the caller adds after the
 * diffuse as it adds MaterialShade's. */
vec3 ClusteredDlightMat(vec3 lm, highp vec3 p, RtMaterial m, out vec3 spec) {
    /* HDR lightmap ceiling (#1304 L5): an 8-bit lightmap enters with all
     * channels in [0, 1] and clamps its sum to 1 below; an HDR lightmap
     * (RGB9_E5 / RGBA16F) can already exceed 1 and must keep its headroom
     * instead of collapsing to 1 whenever a dynamic light is active. */
    float in_peak = max(1.0, max(lm.r, max(lm.g, lm.b)));
    /* Geometric normal first -- see the header comment on derivatives. */
    highp vec3 N = normalize(cross(dFdx(p), dFdy(p)));
    if (dot(N, p) > 0.0) N = -N;   /* toward the eye: the face's front */
    uvec4 mask = LightGridMask(p);
    bool shadowed = u_dlsparams.x > 0.0;
    highp vec3 wp = shadowed ? DlShadowWorldPos(p) : vec3(0.0);
    highp vec3 nw = shadowed ? transpose(mat3(u_lightview)) * N : vec3(0.0);
    /* Realtime map lights come first in the list (gl_lightcluster.c), so
     * their sum is folded into lm, with the compiler's minlight floor, at the
     * first dynamic light or at the end: a dark dynamic light then subtracts
     * from the whole static term, as it did from the baked one. */
    bool folded = u_rtworld.x < 0.5;
    vec3 rtsum = vec3(0.0);
    vec3 rtspec = vec3(0.0);
    spec = vec3(0.0);
#ifdef SUNSHADOW
    if (!folded && u_sundir.w > 0.0) {
        rtsum = SunTerm(p, N);
        if (m.on && rtsum != vec3(0.0)) {
            highp vec4 r = RtRelief(m, p, mat3(u_lightview) * u_sundir.xyz);
            rtspec = rtsum * r.yzw;
            rtsum *= r.x;
        }
    }
#endif
    for (int w = 0; w < 4; w++) {
        uint bits = mask[w];
        while (bits != 0u) {
            int i = (w << 5) + findLSB(bits);
            bits &= bits - 1u;  /* clear that bit before any continue */
            vec3 lpos = (u_lightview * vec4(Lights[i].origin, 1.0)).xyz;
            if (Lights[i].rt.w >= 0.0) {
                float t = RTLightTerm(lpos - p, N, mat3(u_lightview) * Lights[i].spotdir,
                                      Lights[i].spotcos, Lights[i].radius,
                                      Lights[i].minlight, Lights[i].rt);
                /* Its cube map (#158 slice 3): what light.exe's TestLine was. */
                if (shadowed && t != 0.0) t *= DlShadowFactor(i, wp, nw);
                vec3 c = t * LightStyles[int(Lights[i].rt.w)] * Lights[i].color;
                if (m.on && t > 0.0) {   /* a negative light subtracts; nothing to shade */
                    highp vec4 r = RtRelief(m, p, lpos - p);
                    rtspec += c * r.yzw;
                    c *= r.x;
                }
                rtsum += c;
                continue;
            }
            if (!folded) {
                lm = RtFold(lm, rtsum, rtspec, m, spec);
                folded = true;
            }
            float pdist = dot(lpos - p, N);
            if (u_dlight_onesided > 0.0 && pdist < -u_dlight_onesided) continue;
            float rad = Lights[i].radius - abs(pdist);
            float ml = Lights[i].minlight;
            if (rad < ml) continue;
            float d = length((lpos - N * pdist) - p);
            if (d >= rad - ml) continue;
            /* Hexen II's subtractive lights (dlight_t.dark, EF_DARKLIGHT)
             * ride with the colour negated by the gather in
             * gl_lightcluster.c, so one accumulate serves both.  The clamp at
             * zero is not decoration: it is what the `dark` arm of
             * R_AddDynamicLights does, clamping against the running total
             * rather than the final one, which is why this clamps inside the
             * loop and not after it.  Lights are visited in ascending index
             * order -- findLSB within a word, words in order -- which is the
             * order the CPU applies them in, so the two agree even where a
             * dark light and a bright one overlap.
             *
             * ONE PLACE THEY CANNOT AGREE, and it is not fixable here.  The
             * CPU subtracts from a 32-bit blocklight accumulator that has not
             * been clamped yet, so on a surface whose static light already
             * exceeds full scale a dark light eats headroom the player never
             * sees and appears to do nothing.  All this shader has is the
             * atlas texel, which was clamped to 255 on the way in, so the
             * same dark light visibly darkens.  Ours is the behaviour the
             * effect was presumably after; recording it because it is a
             * genuine difference an A/B in a very bright room will show, not
             * a bug to go hunting for.  Reproducing the CPU exactly would
             * mean carrying the unclamped sum, which the 8-bit atlas cannot. */
            vec3 add = (rad - d) * u_dlight_scale * Lights[i].color;
            if (shadowed) add *= DlShadowFactor(i, wp, nw);
            /* A light, not a dark one: relief has nothing to redistribute
             * in a subtraction. */
            if (m.on && add.r + add.g + add.b > 0.0) {
                highp vec4 r = RtRelief(m, p, lpos - p);
                spec += add * r.yzw;
                add *= r.x;
            }
            lm = max(lm + add, vec3(0.0));
        }
    }
    /* R_BuildLightMap brings the blocklight sum under 255 before it reaches
     * the atlas, so the CPU path cannot exceed a full lightmap either.
     * Matching it keeps the A/B honest.  There IS headroom to be had here --
     * nothing forces a GPU-evaluated light through an 8-bit texel -- but
     * taking it would be a brightness change dressed up as a port.
     *
     * Both scale the sum as a whole, not channel by channel (lm_ceiling.h):
     * clipping only the channel that overflows turns an orange torch on an
     * orange-lit wall yellow-green (#1310). */
    if (!folded) lm = RtFold(lm, rtsum, rtspec, m, spec);
    if (in_peak > 1.0) return lm;
    float peak = max(1.0, max(lm.r, max(lm.g, lm.b)));
    /* MaterialShade weights its highlight by the clamped light; so does
     * this, in proportion. */
    spec /= peak;
    return lm / peak;
}

/* The texel's material, for ClusteredDlightMat: the frame and the reads
 * MaterialShade would make, once.  `fuv` is the frame's coordinate, as there. */
RtMaterial RtMaterialAt(sampler2D normtex, sampler2D surfaceTex, highp vec2 uv, highp vec2 fuv,
                        highp vec3 p, vec3 params, bool orm, vec3 albedo) {
    RtMaterial m;
    m.on = true;
    m.t = MaterialSample(normtex, surfaceTex, uv, params);
    m.TBN = MaterialFrame(p, fuv);
    m.params = params;
    m.orm = orm;
    m.albedo = albedo;
    return m;
}

vec3 ClusteredDlight(vec3 lm, highp vec3 p) {
    RtMaterial m;
    m.on = false;
    m.t.n = vec3(0.0, 0.0, 1.0);
    m.t.surf = vec3(0.0);
    m.TBN = mat3(1.0);
    m.params = vec3(0.0);
    m.orm = false;
    m.albedo = vec3(0.0);
    vec3 spec;
    return ClusteredDlightMat(lm, p, m, spec);
}

#endif /* WORLD_DLIGHT_INC */
