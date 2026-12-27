/*
 * waterreflect.h -- planar water reflections (#30): the pure half
 *
 * With r_water_planar on, the frame picks the water plane that covers the
 * most of the view, renders the scene a second time from the eye mirrored in
 * that plane into a texture, and the liquid shader blends that texture in at
 * the fragment's own screen position, offset by the warp and weighted by a
 * Fresnel term.  Geometry below the plane must not show in the reflection,
 * so the mirrored pass clips against the plane itself through an oblique
 * near plane (Lengyel, "Oblique View Frustum Depth Projection and
 * Clipping", JGT 2005): the projection's depth row is rebuilt so that its
 * near plane IS the water, and nothing above the water is lost.
 *
 * Pure logic, no engine header: gl_waterreflect.c and gl_rmain.c call it,
 * and engine/tests/waterreflect_test.c gate-tests it alone.
 *
 * Copyright (C) 2026  Hexenwail contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef H2_WATERREFLECT_H
#define H2_WATERREFLECT_H

/* r_water_planar's presets: 0 off, then low, medium and high. */
#define	WATERREFLECT_LEVELS	4

/* A water face only counts as horizontal, and so as a mirror, when its
 * normal is within about 2.6 degrees of vertical: the mirrored view below
 * reflects about a horizontal plane only. */
#define	WATERREFLECT_MIN_NZ	0.999f

/* How far BELOW the water the mirrored pass's clip plane sits, in world
 * units, as DarkPlaces' r_water_clippingplanebias (default 1): a wall that
 * runs on under the surface reflects right down to the waterline instead
 * of stopping a unit short of it and leaving the clear colour along every
 * shore.  The water's own faces would then be on the drawn side, so the
 * pass leaves the reflecting plane's faces out by name. */
#define	WATERREFLECT_CLIP_BIAS	1.0f

/*
 * What r_water_planar asks for.  Returns 0 for off (NaN and anything below
 * 1 included), else fills the reflection's resolution, as a fraction of the
 * view's along each axis, and whether entities are drawn in it.
 *   1 low     half resolution, the world only
 *   2 medium  half resolution, entities too
 *   3 high    full resolution, entities too
 * Values above 3 are 3.
 */
int	WaterReflect_Quality (float cvar, float *scale, int *entities);

/*
 * The reflection target's size for a framebuffer of w x h at scale,
 * at least 1 x 1.
 */
void	WaterReflect_TargetSize (int w, int h, float scale, int *tw, int *th);

/*
 * A viewport of the full-size framebuffer, scaled into the target: rect is
 * x, y, w, h; out the same in target pixels, rounded so that the scaled
 * rectangle never leaves the target and is at least 1 x 1.
 */
void	WaterReflect_ScaleRect (const int rect[4], float scale, int tw, int th, int out[4]);

/*
 * The mirrored view: eye and angles (Quake pitch, yaw, roll in degrees)
 * reflected in the horizontal plane z = h.  Pitch and roll change sign, yaw
 * does not; with the projection's vertical flip (R_SetupGL, as for a floor
 * mirror) this is the camera whose image lands where the main view looks.
 */
void	WaterReflect_MirrorView (const float eye[3], const float angles[3], float h,
				 float out_eye[3], float out_angles[3]);

/*
 * How much of the view one convex water polygon (n verts, stride floats
 * apart, xyz first) covers, as its area over the squared distance from the
 * eye to its centre: the solid angle, up to a constant, which is what
 * picking the plane "most in view" needs.  Distances under 64 units count as
 * 64, so standing in a puddle does not make it outrank a lake.  Faces seen
 * from below (eye under the plane, normal given as nz) score 0.
 */
float	WaterReflect_PolyScore (const float *verts, int n, int stride, const float eye[3]);

/*
 * The plane in eye space, for an eye-space point p visible above the water
 * when dot(out.xyz, p) + out.w >= 0: the world plane z >= h, carried through
 * the inverse of the column-major world-to-eye matrix mv.  Returns 0 when mv
 * is singular.
 */
int	WaterReflect_EyePlane (const float mv[16], float h, float out[4]);

/*
 * Rebuild the depth row of the column-major projection proj so that its near
 * plane is the eye-space plane c (visible side dot >= 0) and its far plane
 * passes through the corner of the original far plane that is most on the
 * visible side: nothing of the original frustum above the plane is lost.
 * reversed01 selects the clip-control convention GL_Frustum uses when
 * gl_clipcontrol_able (near at z = w, far at z = 0); otherwise GL's (near at
 * z = -w, far at z = w).  The x, y and w rows are untouched, so every point
 * lands on the same pixel as before.  Returns 0, proj unchanged, when the
 * plane faces away from the whole far plane or proj is singular.
 */
int	WaterReflect_Oblique (float proj[16], const float c[4], int reversed01);

/*
 * Refraction (#1304 W2): with r_water_refract on, the frame also draws the
 * scene under the chosen plane from the eye itself, clipped by an oblique
 * near plane a unit ABOVE the water (the reflection's bias, the other way),
 * into a second column of the reflection's target.  The liquid shader shows
 * it, rippled, where r_wateralpha lets the scene through, so a pillar that
 * stands out of the pool is never smeared into the water below it.
 */

/*
 * Whether this frame refracts: r_water_refract on (NaN and anything below 1
 * off), a translucent face on the chosen plane (an opaque liquid shows
 * nothing under it, so the pass would be wasted), the eye more than twice
 * WATERREFLECT_CLIP_BIAS above the water (an oblique near plane needs the
 * eye on its clipped side), and the two columns, 2 * tw texels, inside the
 * driver's texture limit.
 */
int	WaterReflect_RefractWanted (float cvar, int translucent, float eyeheight, int tw, int maxsize);

/*
 * The viewport for column col (0 the reflection, 1 the refraction) of a
 * target cols columns wide, each tw x th: WaterReflect_ScaleRect into one
 * column, then moved col columns right.  Side by side rather than stacked,
 * because the SDL_GPU backends number rows from the top and GL from the
 * bottom, and columns agree everywhere.
 */
void	WaterReflect_AtlasRect (const int rect[4], float scale, int tw, int th, int col, int out[4]);

/*
 * The plane z <= h in eye space, the refraction's visible side, as
 * WaterReflect_EyePlane is the reflection's z >= h.
 */
int	WaterReflect_EyePlaneBelow (const float mv[16], float h, float out[4]);

/* Column-major 4x4 inverse; 0 when singular.  Exposed for the test. */
int	WaterReflect_Invert (const float m[16], float out[16]);

#endif	/* H2_WATERREFLECT_H */
