/* envmap.inc -- cubemap chrome on alias models (#31).
 *
 * The immediate alias path streams each vertex's eye-space normal
 * octahedrally encoded in the lmcoord slot, the one spare 2-float attribute
 * the immediate vertex has (gl_rmain.c, GL_AliasEnvNormal).  salias_vert
 * decodes it here, per vertex, so the rasteriser interpolates a direction
 * and never the encoding, whose fold would tear across a triangle.
 *
 * EnvOctDecode is the GLSL twin of reflection.rs's EnvMap_OctDecode, and
 * engine/tests/envmap_test.c round-trips the C pair; keep the two in step.
 */
#ifndef ENVMAP_INC
#define ENVMAP_INC

highp vec3 EnvOctDecode(highp vec2 e) {
    highp vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));
    highp float t = max(-n.z, 0.0);
    n.x += n.x >= 0.0 ? -t : t;
    n.y += n.y >= 0.0 ? -t : t;
    return normalize(n);
}

#endif /* ENVMAP_INC */
