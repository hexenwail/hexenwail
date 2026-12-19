/*
 * envmap.c -- cubemap chrome on alias models (#31): the pure half
 *
 * See envmap.h.  Includes no engine header on purpose, so the gate test
 * (engine/tests/envmap_test.c) links this file alone.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <math.h>
#include <string.h>

#include "envmap.h"

float EnvMap_Strength (float cvar, int has_mask, int pimp_granted)
{
	/* Written so NaN fails every test: "r_skychrome nan" parses as NaN. */
	if (!(cvar > 0.0f))
		return 0.0f;
	if (!has_mask && !pimp_granted)
		return 0.0f;
	if (!(cvar <= ENVMAP_MAX_STRENGTH))
		return ENVMAP_MAX_STRENGTH;
	return cvar;
}

int EnvMap_MaskName (char *out, size_t size, const char *skin)
{
	size_t	len, suf = sizeof(ENVMAP_MASK_SUFFIX) - 1;

	if (!size)
		return 0;
	out[0] = '\0';
	if (!skin || !skin[0])
		return 0;
	len = strlen (skin);
	if (len + suf + 1 > size)
		return 0;
	memcpy (out, skin, len);
	memcpy (out + len, ENVMAP_MASK_SUFFIX, suf + 1);
	return 1;
}

void EnvMap_OctEncode (const float n[3], float out[2])
{
	float	l1 = fabsf (n[0]) + fabsf (n[1]) + fabsf (n[2]);
	float	x, y;

	if (!(l1 > 0.0f))
	{
		out[0] = out[1] = 0.0f;
		return;
	}
	x = n[0] / l1;
	y = n[1] / l1;
	if (n[2] < 0.0f)
	{
		/* Fold the lower hemisphere over the diagonals.  Zero counts as
		 * positive, as EnvOctDecode's >= 0.0 does. */
		float	fx = (1.0f - fabsf (y)) * (x >= 0.0f ? 1.0f : -1.0f);
		float	fy = (1.0f - fabsf (x)) * (y >= 0.0f ? 1.0f : -1.0f);

		x = fx;
		y = fy;
	}
	out[0] = x;
	out[1] = y;
}

void EnvMap_OctDecode (const float e[2], float n[3])
{
	float	t, len;

	n[0] = e[0];
	n[1] = e[1];
	n[2] = 1.0f - fabsf (e[0]) - fabsf (e[1]);
	t = n[2] < 0.0f ? -n[2] : 0.0f;
	n[0] += n[0] >= 0.0f ? -t : t;
	n[1] += n[1] >= 0.0f ? -t : t;
	len = sqrtf (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
	n[0] /= len;
	n[1] /= len;
	n[2] /= len;
}

int EnvMap_NormalMatrix (const float mv[16], const float scale[3], float out[9])
{
	float	a[3][3], cof[3][3], det;
	int	r, c;

	for (r = 0; r < 3; r++)
	{
		for (c = 0; c < 3; c++)
			a[r][c] = mv[c * 4 + r];
	}
	/* The cofactor matrix is det * inverse transpose. */
	cof[0][0] = a[1][1] * a[2][2] - a[1][2] * a[2][1];
	cof[0][1] = a[1][2] * a[2][0] - a[1][0] * a[2][2];
	cof[0][2] = a[1][0] * a[2][1] - a[1][1] * a[2][0];
	cof[1][0] = a[0][2] * a[2][1] - a[0][1] * a[2][2];
	cof[1][1] = a[0][0] * a[2][2] - a[0][2] * a[2][0];
	cof[1][2] = a[0][1] * a[2][0] - a[0][0] * a[2][1];
	cof[2][0] = a[0][1] * a[1][2] - a[0][2] * a[1][1];
	cof[2][1] = a[0][2] * a[1][0] - a[0][0] * a[1][2];
	cof[2][2] = a[0][0] * a[1][1] - a[0][1] * a[1][0];
	det = a[0][0] * cof[0][0] + a[0][1] * cof[0][1] + a[0][2] * cof[0][2];
	if (!(fabsf (det) > 1e-12f))
		return 0;
	/* Divided by det, not merely normalised later: a mirrored view has a
	 * negative determinant, and the cofactors alone would point every
	 * normal into the model. */
	for (r = 0; r < 3; r++)
	{
		for (c = 0; c < 3; c++)
			out[r * 3 + c] = cof[r][c] / det * scale[c];
	}
	return 1;
}

void EnvMap_Mul3 (const float m[9], const float v[3], float out[3])
{
	out[0] = m[0] * v[0] + m[1] * v[1] + m[2] * v[2];
	out[1] = m[3] * v[0] + m[4] * v[1] + m[5] * v[2];
	out[2] = m[6] * v[0] + m[7] * v[1] + m[8] * v[2];
}

void EnvMap_Basis (const float world_mv[16], float yaw, float out[16])
{
	/* Row i of the inverse view rotation is column i of the view's 3x3,
	 * which column-major storage keeps at world_mv[i * 4 + 0..2]. */
	float	b[3][3], cs = cosf (yaw), sn = sinf (yaw);
	int	r, c;

	for (c = 0; c < 3; c++)
	{
		float	x = -world_mv[1 * 4 + c];	/* cube x = -world y */
		float	z = world_mv[0 * 4 + c];	/* cube z =  world x */

		b[0][c] = x * cs - z * sn;
		b[1][c] = world_mv[2 * 4 + c];		/* cube y =  world z */
		b[2][c] = x * sn + z * cs;
	}
	memset (out, 0, 16 * sizeof(float));
	for (r = 0; r < 3; r++)
	{
		for (c = 0; c < 3; c++)
			out[c * 4 + r] = b[r][c];
	}
	out[15] = 1.0f;
}
