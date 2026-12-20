/* FTEQW's R_GenerateFlashblendTexture falloff, evaluated directly:
 * 160/255 at the centre, zero at the rim. */
#include "layout.inc"

FRAG_IN(0) in vec2 v_corner;
FRAG_IN(1) flat in vec3 v_color;
FRAG_OUT(0) out vec4 fragColor;

void main() {
    float r2 = dot(v_corner, v_corner);
    float a = max(0.0, 1.0 / (r2 + 0.2) - 1.0 / 1.2) * (32.0 * 1.2 / 255.0);
    // Additive (GL_ONE, GL_ONE): leave the target's alpha alone.
    fragColor = vec4(v_color * a, 0.0);
}
