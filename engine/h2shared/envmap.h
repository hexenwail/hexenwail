/*
 * envmap.h -- cubemap chrome on alias models (#31): the pure half
 *
 * A model reflects the skybox cubemap when r_skychrome is on and either its skin
 * ships a "_reflect" mask (the DarkPlaces convention: <skin>_reflect.tga next
 * to <skin>.tga, whose rgb scales the reflection per texel) or a
 * misc_modelpimp granted it with spawnflag 128 (XF_ENVMAP).  The shader adds
 * mask * cube(reflect(view, normal)) * strength to the skin before lighting,
 * which is DarkPlaces' USEREFLECTCUBE term.
 *
 * Pure logic, no engine header: gl_envmap.c and the immediate alias path in
 * gl_rmain.c call it, and engine/tests/envmap_test.c gate-tests it alone.
 *
 * Copyright (C) 2026  Hexenwail contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef H2_ENVMAP_H
#define H2_ENVMAP_H

#include <stddef.h>

/* The cap on r_skychrome: four times a full-strength mask is already white on
 * any skin, and an unbounded value would only overflow the blend. */
#define	ENVMAP_MAX_STRENGTH	4.0f

/* The skin-sidecar suffix, DarkPlaces' (gl_rmain.c, R_SkinFrame_LoadExternal). */
#define	ENVMAP_MASK_SUFFIX	"_reflect"

/*
 * The strength one entity draws its chrome at: r_skychrome clamped to
 * [0, ENVMAP_MAX_STRENGTH] (NaN is 0), and 0 unless the entity has a mask or
 * a pimp grant.  0 means the draw takes the ordinary program.
 */
float	EnvMap_Strength (float cvar, int has_mask, int pimp_granted);

/*
 * "<skin>_reflect" into out.  Returns 0, with out empty, when it would not
 * fit: never probe a truncated name, which could resolve to another file.
 */
int	EnvMap_MaskName (char *out, size_t size, const char *skin);

/*
 * Octahedral encoding of a direction into two floats in [-1, 1]
 * (Cigolle et al., "A Survey of Efficient Representations for Independent
 * Unit Vectors", JCGT 2014).  The immediate alias vertex has one spare
 * 2-float slot, lmcoord, so the eye-space normal travels in it; salias_vert
 * decodes it per vertex (engine/shaders/envmap.inc, EnvOctDecode) before the
 * rasteriser interpolates, so the fold never crosses a triangle.  n need not
 * be unit length; a zero vector encodes as +Z.
 */
void	EnvMap_OctEncode (const float n[3], float out[2]);
/* The decoder, the C twin of EnvOctDecode; unit length out. */
void	EnvMap_OctDecode (const float e[2], float n[3]);

/*
 * The matrix that takes a model-space normal to eye space for vertices that
 * reach the modelview `mv` (column-major 4x4) scaled by `scale` per axis --
 * the immediate path's raw trivertx bytes carry the header's scale in the
 * modelview.  That is the inverse transpose of mv's upper 3x3 times
 * diag(scale), row-major 3x3 out.  Returns 0 for a singular modelview.
 */
int	EnvMap_NormalMatrix (const float mv[16], const float scale[3], float out[9]);
/* out = m * v, m row-major 3x3. */
void	EnvMap_Mul3 (const float m[9], const float v[3], float out[3]);

/*
 * The eye -> cubemap-direction matrix for a view whose world -> eye modelview
 * is `world_mv` (column-major 4x4, no entity transform), column-major 4x4
 * out for the shader's u_afenvbasis.  The inverse of the view rotation, then
 * the skybox cube's own swizzle (ssky_cube_vert: dir = (-w.y, w.z, w.x)),
 * then ssky_cube_frag's r_skybox_speed yaw `yaw` (radians) in the cube's xz
 * plane, so a reflection points at the sky texel the sky pass draws there.
 */
void	EnvMap_Basis (const float world_mv[16], float yaw, float out[16]);

#endif /* H2_ENVMAP_H */
