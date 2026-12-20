/*
 * waterreflect.c -- planar water reflections (#30): the pure half
 *
 * waterreflect.h has the design.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <math.h>
#include "waterreflect.h"

int WaterReflect_Quality (float cvar, float *scale, int *entities)
{
	int	level;

	if (!(cvar >= 1.0f))
		return 0;
	level = cvar >= 3.0f ? 3 : (int)cvar;
	*scale = level >= 3 ? 1.0f : 0.5f;
	*entities = level >= 2;
	return level;
}

void WaterReflect_TargetSize (int w, int h, float scale, int *tw, int *th)
{
	*tw = (int)(w * scale + 0.5f);
	*th = (int)(h * scale + 0.5f);
	if (*tw < 1)
		*tw = 1;
	if (*th < 1)
		*th = 1;
}

void WaterReflect_ScaleRect (const int rect[4], float scale, int tw, int th, int out[4])
{
	/* Both edges rounded, not the origin and the size, so two rectangles
	 * that share an edge at full size still share it scaled. */
	int	x0 = (int)(rect[0] * scale + 0.5f);
	int	y0 = (int)(rect[1] * scale + 0.5f);
	int	x1 = (int)((rect[0] + rect[2]) * scale + 0.5f);
	int	y1 = (int)((rect[1] + rect[3]) * scale + 0.5f);

	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > tw)
		x1 = tw;
	if (y1 > th)
		y1 = th;
	if (x0 > tw - 1)
		x0 = tw - 1;
	if (y0 > th - 1)
		y0 = th - 1;
	if (x1 <= x0)
		x1 = x0 + 1;
	if (y1 <= y0)
		y1 = y0 + 1;
	out[0] = x0;
	out[1] = y0;
	out[2] = x1 - x0;
	out[3] = y1 - y0;
}

void WaterReflect_MirrorView (const float eye[3], const float angles[3], float h,
			      float out_eye[3], float out_angles[3])
{
	out_eye[0] = eye[0];
	out_eye[1] = eye[1];
	out_eye[2] = 2.0f * h - eye[2];
	out_angles[0] = -angles[0];
	out_angles[1] = angles[1];
	out_angles[2] = -angles[2];
}

float WaterReflect_PolyScore (const float *verts, int n, int stride, const float eye[3])
{
	float	c[3] = {0, 0, 0}, area = 0, d2;
	int	i, k;

	if (n < 3)
		return 0;
	for (i = 0; i < n; i++)
		for (k = 0; k < 3; k++)
			c[k] += verts[i * stride + k];
	for (k = 0; k < 3; k++)
		c[k] /= n;
	if (!(eye[2] > c[2]))
		return 0;
	/* The fan's cross products, z alone: the face is horizontal. */
	for (i = 1; i + 1 < n; i++)
	{
		const float	*a = verts, *b = verts + i * stride, *e = verts + (i + 1) * stride;

		area += (b[0] - a[0]) * (e[1] - a[1]) - (b[1] - a[1]) * (e[0] - a[0]);
	}
	area = 0.5f * fabsf (area);
	d2 = (eye[0] - c[0]) * (eye[0] - c[0]) + (eye[1] - c[1]) * (eye[1] - c[1]) +
	     (eye[2] - c[2]) * (eye[2] - c[2]);
	if (d2 < 64.0f * 64.0f)
		d2 = 64.0f * 64.0f;
	return area / d2;
}

int WaterReflect_Invert (const float m[16], float out[16])
{
	float	inv[16], det;
	int	i;

	/* The cofactor expansion (MESA's gluInvertMatrix), column-major. */
	inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
	inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
	inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
	inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
	inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
	inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
	inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
	inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
	inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
	inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
	inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
	inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
	inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
	inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
	inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
	inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];

	det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
	if (!(fabsf (det) > 1e-12f))
		return 0;
	det = 1.0f / det;
	for (i = 0; i < 16; i++)
		out[i] = inv[i] * det;
	return 1;
}

/* Row vector times column-major matrix: out_j = sum_i r_i * m[j*4 + i],
 * which is how a plane rides the inverse of the point transform. */
static void RowTimes (const float r[4], const float m[16], float out[4])
{
	int	j;

	for (j = 0; j < 4; j++)
		out[j] = r[0] * m[j*4 + 0] + r[1] * m[j*4 + 1] + r[2] * m[j*4 + 2] + r[3] * m[j*4 + 3];
}

int WaterReflect_EyePlane (const float mv[16], float h, float out[4])
{
	const float	world[4] = {0.0f, 0.0f, 1.0f, -h};
	float		inv[16];

	if (!WaterReflect_Invert (mv, inv))
		return 0;
	RowTimes (world, inv, out);
	return 1;
}

int WaterReflect_EyePlaneBelow (const float mv[16], float h, float out[4])
{
	const float	world[4] = {0.0f, 0.0f, -1.0f, h};
	float		inv[16];

	if (!WaterReflect_Invert (mv, inv))
		return 0;
	RowTimes (world, inv, out);
	return 1;
}

int WaterReflect_RefractWanted (float cvar, int translucent, float eyeheight, int tw, int maxsize)
{
	if (!(cvar >= 1.0f) || !translucent)
		return 0;
	if (!(eyeheight > 2.0f * WATERREFLECT_CLIP_BIAS))
		return 0;
	return tw >= 1 && tw <= maxsize / 2;
}

void WaterReflect_AtlasRect (const int rect[4], float scale, int tw, int th, int col, int out[4])
{
	WaterReflect_ScaleRect (rect, scale, tw, th, out);
	out[0] += col * tw;
}

static float Sign (float x)
{
	return x > 0.0f ? 1.0f : x < 0.0f ? -1.0f : 0.0f;
}

int WaterReflect_Oblique (float proj[16], const float c[4], int reversed01)
{
	float	inv[16], cc[4], q[4], qe[4], w[4], a, cq;
	int	i;

	if (!WaterReflect_Invert (proj, inv))
		return 0;
	/* The plane in clip space (a plane rides P^-T), for the signs of the
	 * far corner most on its visible side. */
	RowTimes (c, inv, cc);
	q[0] = Sign (cc[0]);
	q[1] = Sign (cc[1]);
	q[2] = reversed01 ? 0.0f : 1.0f;
	q[3] = 1.0f;
	for (i = 0; i < 4; i++)
		qe[i] = inv[i] * q[0] + inv[4 + i] * q[1] + inv[8 + i] * q[2] + inv[12 + i] * q[3];
	cq = c[0] * qe[0] + c[1] * qe[1] + c[2] * qe[2] + c[3] * qe[3];
	if (!(cq > 0.0f))
		return 0;
	for (i = 0; i < 4; i++)
		w[i] = proj[i*4 + 3];	/* the w row */
	a = w[0] * qe[0] + w[1] * qe[1] + w[2] * qe[2] + w[3] * qe[3];
	if (reversed01)
	{
		/* Near is w - z >= 0: make that a*c.  Far, z >= 0, through q. */
		a /= cq;
		for (i = 0; i < 4; i++)
			proj[i*4 + 2] = w[i] - a * c[i];
	}
	else
	{
		/* Near is z + w >= 0: make that a*c.  Far, w - z >= 0, through q. */
		a = 2.0f * a / cq;
		for (i = 0; i < 4; i++)
			proj[i*4 + 2] = a * c[i] - w[i];
	}
	return 1;
}
