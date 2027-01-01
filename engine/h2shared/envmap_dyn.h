/*
 * envmap_dyn.h -- dynamic cubemap reflections (#185): the pure half
 *
 * Pure logic, no engine header: gl_envmap.c and gl_rmain.c call it, and
 * engine/tests/envmap_dyn_test.c gate-tests it standalone.
 *
 * Copyright (C) 2026  Hexenwail contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef H2_ENVMAP_DYN_H
#define H2_ENVMAP_DYN_H

#define	ENVMAP_DYN_MIN_SIZE		32
#define	ENVMAP_DYN_MAX_SIZE		512
#define	ENVMAP_DYN_DEFAULT_SIZE		128
#define	ENVMAP_DYN_SNAP_DIST		128.0f

/*
 * Clamp a requested cubemap face size to a power of two in
 * [ENVMAP_DYN_MIN_SIZE, min(ENVMAP_DYN_MAX_SIZE, hw_max)].
 * Non-positive requests fall back to ENVMAP_DYN_DEFAULT_SIZE.
 */
static inline int EnvMap_DynClampSize (int requested, int hw_max)
{
	int	hi = ENVMAP_DYN_MAX_SIZE;
	int	v, pot;

	if (hw_max >= ENVMAP_DYN_MIN_SIZE && hw_max < hi)
		hi = hw_max;
	v = requested > 0 ? requested : ENVMAP_DYN_DEFAULT_SIZE;
	if (v < ENVMAP_DYN_MIN_SIZE)
		v = ENVMAP_DYN_MIN_SIZE;
	if (v > hi)
		v = hi;
	pot = ENVMAP_DYN_MIN_SIZE;
	while ((pot << 1) <= v)
		pot <<= 1;
	return pot;
}

/* Clamp the per-frame face update budget to [1, 6]. */
static inline int EnvMap_DynClampFaces (int requested)
{
	if (requested <= 0)
		return 1;
	if (requested > 6)
		return 6;
	return requested;
}

/*
 * Quake camera angles (pitch, yaw, roll) for OpenGL cubemap face `face`
 * (0..5 == GL_TEXTURE_CUBE_MAP_POSITIVE_X .. NEGATIVE_Z) when rendered
 * with a 90x90 projection flipped vertically (GL_Scalef(1, -1, 1),
 * GL_BACK cull) so texels land at GL 4.6 Spec Table 8.19 coordinates
 * under EnvMap_Basis(r_world_matrix, 0.0f) where cube dir = (-w.y, w.z, w.x).
 *
 * Derivation (inverse swizzle w(cx, cy, cz) = (cz, -cx, cy); with Y-flip,
 * forward = w(ma), right = w(sc), up = w(-tc)):
 *   0 (+X): fwd=( 0,-1, 0) right=(-1, 0, 0) up=( 0, 0, 1) -> (  0, -90, 0)
 *   1 (-X): fwd=( 0, 1, 0) right=( 1, 0, 0) up=( 0, 0, 1) -> (  0,  90, 0)
 *   2 (+Y): fwd=( 0, 0, 1) right=( 0,-1, 0) up=(-1, 0, 0) -> (-90,   0, 0)
 *   3 (-Y): fwd=( 0, 0,-1) right=( 0,-1, 0) up=( 1, 0, 0) -> ( 90,   0, 0)
 *   4 (+Z): fwd=( 1, 0, 0) right=( 0,-1, 0) up=( 0, 0, 1) -> (  0,   0, 0)
 *   5 (-Z): fwd=(-1, 0, 0) right=( 0, 1, 0) up=( 0, 0, 1) -> (  0, 180, 0)
 */
static inline void EnvMap_DynFaceAngles (int face, float angles[3])
{
	static const float	face_angles[6][3] = {
		{   0.0f, -90.0f, 0.0f },	/* +X */
		{   0.0f,  90.0f, 0.0f },	/* -X */
		{ -90.0f,   0.0f, 0.0f },	/* +Y */
		{  90.0f,   0.0f, 0.0f },	/* -Y */
		{   0.0f,   0.0f, 0.0f },	/* +Z */
		{   0.0f, 180.0f, 0.0f },	/* -Z */
	};
	int	f = (face >= 0 && face < 6) ? face : 0;

	angles[0] = face_angles[f][0];
	angles[1] = face_angles[f][1];
	angles[2] = face_angles[f][2];
}

/*
 * Probe center for an alias entity: geometric midpoint of its model bounds
 * around ent_org so humanoid/armor models whose origin sits at the feet or
 * base do not place the probe in the floor.
 */
static inline void EnvMap_DynProbeCenter (const float ent_org[3],
					  const float mins[3],
					  const float maxs[3],
					  float out_org[3])
{
	out_org[0] = ent_org[0] + 0.5f * (mins[0] + maxs[0]);
	out_org[1] = ent_org[1] + 0.5f * (mins[1] + maxs[1]);
	out_org[2] = ent_org[2] + 0.5f * (mins[2] + maxs[2]);
}

/*
 * Choose which cubemap faces to render this frame.
 *
 * When the cubemap is not yet populated (`!valid`) or the probe jumped
 * further than ENVMAP_DYN_SNAP_DIST (e.g. map load, teleport, new nearest
 * reflective entity), refresh all 6 faces immediately so no stale face is
 * visible.  Otherwise advance round-robin by EnvMap_DynClampFaces().
 */
static inline int EnvMap_DynSchedule (int valid,
				      const float prev_org[3],
				      const float cur_org[3],
				      int next_face,
				      int faces_per_frame,
				      int out_faces[6],
				      int *out_next_face)
{
	int	i, n, f;
	float	dx, dy, dz, d2;

	if (!valid)
	{
		for (i = 0; i < 6; i++)
			out_faces[i] = i;
		*out_next_face = 0;
		return 6;
	}
	dx = cur_org[0] - prev_org[0];
	dy = cur_org[1] - prev_org[1];
	dz = cur_org[2] - prev_org[2];
	d2 = dx * dx + dy * dy + dz * dz;
	if (!(d2 <= ENVMAP_DYN_SNAP_DIST * ENVMAP_DYN_SNAP_DIST))
	{
		for (i = 0; i < 6; i++)
			out_faces[i] = i;
		*out_next_face = 0;
		return 6;
	}
	n = EnvMap_DynClampFaces (faces_per_frame);
	f = ((next_face % 6) + 6) % 6;
	for (i = 0; i < n; i++)
		out_faces[i] = (f + i) % 6;
	*out_next_face = (f + n) % 6;
	return n;
}

#endif /* H2_ENVMAP_DYN_H */
