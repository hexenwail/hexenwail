/* texteff.inc -- jsHexen2 TextEff shine and chrome texture coordinates (#809).
 *
 * jsHexen2 (closed source, a GLQuake derivative) draws its shiny surfaces and
 * chrome models as extra GL passes with a texture coordinate it computes per
 * vertex on the CPU.  These are the same expressions, read out of the exe
 * (the shiny pass at 0x41a960, the chrome pass at 0x415a60) and kept in step
 * with their Rust twins in texteff.rs, TextEff_ShinyUV and TextEff_ChromeUV;
 * tools/test_texteff_chrome.py pins the two together.  0.2 is the exe's
 * constant: the reflection is 2 (v.n) n - 0.2 v, not the textbook - v.
 */
#ifndef TEXTEFF_INC
#define TEXTEFF_INC

/* The shine's uv on a world face, in the face's own (entity-local) space.
 * view is eye minus point, n the face normal facing the eye, params
 * x scale, y distance factor f, z 1 = normalize the reflection. */
highp vec2 ShinyUV(highp vec3 view, highp vec3 n, highp vec3 params) {
    highp vec3 v = normalize(view);
    highp float d = dot(v, n);
    highp vec3 r = 2.0 * d * n - 0.2 * v;
    if (params.z > 0.5) r = normalize(r);
    highp vec3 a = abs(roundEven(n));
    highp float f = params.y;
    return vec2((dot(r, n.yzx) * f + (1.0 - f)) * params.x,
                ((1.0 - f) - dot(r, a.zxy) * f) * params.x);
}

/* The chrome map's uv for one model vertex, model space: eye and pos are
 * points, n the vertex normal; scale and drift as TextEff_ChromeUV. */
highp vec2 ChromeUV(highp vec3 eye, highp vec3 pos, highp vec3 n, highp float scale, highp vec2 drift) {
    highp vec3 v = normalize(eye - pos);
    highp float d = dot(v, n);
    highp float ry = 2.0 * d * n.y - 0.2 * v.y;
    highp float rz = 2.0 * d * n.z - 0.2 * v.z;
    return vec2((ry + 1.0) * 0.5 * scale + drift.x,
                (0.5 - rz * 0.5) * scale + drift.y);
}

#endif /* TEXTEFF_INC */
