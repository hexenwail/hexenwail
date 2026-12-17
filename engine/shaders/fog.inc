/* Native EXP2 uses radial distance. Linear profiles use eye-space depth,
 * so a wall parallel to the screen stays the same colour across its width. */
float FogVisibility(float radial, float depth, float start, float density)
{
    if (start > 0.0)
        return clamp(1.0 - (depth - start) * density, 0.0, 1.0);
    float f = density * radial;
    return clamp(exp(-f * f), 0.0, 1.0);
}
