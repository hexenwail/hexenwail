/* sshadow_frag -- writes a cube shadow map texel (GitHub #97, P3): the
 * distance from the light, over the radius the map is drawn with, as the
 * depth.  LINEAR distance, not the projection's z, so one compare against a
 * receiver's own distance works on every face without knowing which face it
 * is (dlshadow.inc), and the precision is even along the whole radius.
 *
 * BOTH SIDES OF THE WORLD ARE DRAWN, and a face turned TOWARD the light is
 * stored pushed back by twice its depth slope -- the most its depth changes
 * over the 2x2 texels a PCF lookup reads.  The depth test keeps the nearer of
 * that and the far side of the wall, so a texel holds
 *
 *     min (front + 2 * slope, back)
 *
 * A face toward the light compares against itself pushed back, so it never
 * shadows itself; a receiver beyond the wall is beyond its front by the wall's
 * thickness, and is shadowed.  Storing the far side alone (P3 until #616) was
 * right everywhere but one place: a floor or ceiling meeting the far side of a
 * wall.  There the receiver IS at the far side's distance, the receiver bias
 * lights it, and so does any texel whose ray ran under the floor into the void
 * and stored nothing -- a bright line along every such corner (GitHub #616).
 * Where the front face is grazed so hard that its push passes the far side,
 * the min keeps the far side, which is the old answer.
 *
 * The facing is the rasterizer's: the pass culls nothing for the world and
 * the brush entities, and a fragment that would have survived the old
 * SH_CULL_FACE (GL_BACK) cull is gl_FrontFacing -- a face turned away from
 * the light (gl_shadow.c, tools/test_shadow_cube_faces.py).  The alias pass
 * still culls with SH_CULL_FACE and pushes its own vertices
 * (sshadow_alias_vert), so every fragment it sends here is front-facing and
 * takes no push.  The slope is taken for every fragment, before the facing
 * picks: derivatives are undefined in non-uniform control flow.
 *
 * Writing gl_FragDepth turns early depth testing off; at the map sizes used
 * (r_shadow_resolution, 16-1024, default 128) that costs less than a second set of
 * projection maths per receiver would.  No colour output: the pass has no
 * colour attachment.  No #version: gl_shadow.c supplies it.
 */
#include "layout.inc"

FRAG_IN(0) in highp vec3 v_lrel;

void main() {
    highp float d = length(v_lrel);
    highp float slope = max(abs(dFdx(d)), abs(dFdy(d)));
    gl_FragDepth = gl_FrontFacing ? d : d + 2.0 * slope;
}
