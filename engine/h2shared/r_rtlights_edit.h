/* r_rtlights_edit.h -- pure math, serialization and property editing for the
 * in-game .rtlights editor (GitHub #1304 L2).
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef __R_RTLIGHTS_EDIT_H
#define __R_RTLIGHTS_EDIT_H

#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "r_rtlights.h"

#ifndef M_PI
#define M_PI	3.14159265358979323846
#endif

static inline int RTL_EditFinite (float v)
{
	return v == v && (v - v) == 0.0f;
}

static inline int RTL_EditStrEqI (const char *a, const char *b)
{
	while (*a && *b)
	{
		if (tolower ((unsigned char)*a) != tolower ((unsigned char)*b))
			return 0;
		a++;
		b++;
	}
	return *a == *b;
}

static inline int RTL_EditParseFloat (const char *s, float *out)
{
	char	*end;
	float	v;

	if (!s || !*s)
		return 0;
	v = strtof (s, &end);
	if (end == s || *end || !RTL_EditFinite (v) || fabsf (v) > 1e7f)
		return 0;
	*out = v;
	return 1;
}

static inline float RTL_SnapCoord (float v, float grid)
{
	if (!RTL_EditFinite (grid) || grid <= 0.0f)
		return v;
	return floorf (v / grid + 0.5f) * grid;
}

static inline void RTL_SnapOrigin (float out[3], const float in[3], float grid)
{
	int	i;

	for (i = 0; i < 3; i++)
		out[i] = RTL_SnapCoord (in[i], grid);
}

/* Default newly spawned light in r_editlights_spawn. */
static inline void RTL_InitDefaultLight (rtlight_t *l, const float origin[3])
{
	memset (l, 0, sizeof(*l));
	l->origin[0] = origin[0];
	l->origin[1] = origin[1];
	l->origin[2] = origin[2];
	l->light = 200.0f;
	l->radius = 200.0f;
	l->color[0] = 1.0f;
	l->color[1] = 1.0f;
	l->color[2] = 1.0f;
	l->anglescale = RTL_SCALECOS;
	l->atten = 1.0f;
	l->formula = RTL_FORMULA_LINEAR;
	l->style = 0;
	l->flags = RTL_COLORED;
	l->coronasize = RTL_CORONA_SIZE;
	memcpy (l->classname, ".rtlights", 10);
}

/* Copy editable light attributes without moving the destination light. */
static inline void RTL_CopyLightInfo (rtlight_t *dst, const rtlight_t *src)
{
	float	org[3];
	int	entnum = dst->entnum;
	int	leaf = dst->leaf;

	org[0] = dst->origin[0];
	org[1] = dst->origin[1];
	org[2] = dst->origin[2];
	*dst = *src;
	dst->origin[0] = org[0];
	dst->origin[1] = org[1];
	dst->origin[2] = org[2];
	dst->entnum = entnum;
	dst->leaf = leaf;
}

/* Convert a unit spotlight direction into FTEQW/DarkPlaces (pitch, yaw) where
 * pitch is positive-down, matching RTL_FileLight's {yaw, -pitch, 0}. */
static inline void RTL_DirToPitchYaw (const float dir[3], float *pitch, float *yaw)
{
	double	dz = dir[2];
	double	horiz;

	if (dz > 1.0)
		dz = 1.0;
	else if (dz < -1.0)
		dz = -1.0;
	*pitch = (float)(-asin (dz) * (180.0 / M_PI));
	horiz = sqrt ((double)dir[0] * dir[0] + (double)dir[1] * dir[1]);
	if (horiz > 1e-6)
		*yaw = (float)(atan2 ((double)dir[1], (double)dir[0]) * (180.0 / M_PI));
	else
		*yaw = 0.0f;
}

static inline void RTL_PitchYawToDir (float pitch, float yaw, float dir[3])
{
	double	y = (double)yaw * (M_PI / 180.0);
	double	p = (double)(-pitch) * (M_PI / 180.0);

	dir[0] = (float)(cos (y) * cos (p));
	dir[1] = (float)(sin (y) * cos (p));
	dir[2] = (float)sin (p);
}

/* Serialize one rtlight_t in DarkPlaces/FTEQW .rtlights format so
 * RTL_ImportLights reads it back losslessly.  Returns bytes written (excluding
 * NUL), or 0 on overflow/invalid light. */
static inline size_t RTL_FormatLight (const rtlight_t *l, char *buf, size_t size)
{
	float	pitch = 0.0f, yaw = 0.0f, fov = 0.0f;
	float	radius;
	int	n, pos = 0;

	if (!l || !buf || size < 32)
		return 0;
	radius = l->radius > 0.0f ? l->radius : fabsf (l->light);
	if (radius <= 0.0f)
		return 0;
	if (radius > RTL_MAX_RADIUS)
		radius = RTL_MAX_RADIUS;

	if (l->flags & RTL_SPOT)
	{
		float	sc = l->spotcos;
		if (sc > 0.99999f)
			sc = 0.99999f;
		else if (sc < -0.99999f)
			sc = -0.99999f;
		RTL_DirToPitchYaw (l->spotdir, &pitch, &yaw);
		fov = (float)(acos ((double)sc) * (360.0 / M_PI));
		if (fov < 1.0f)
			fov = 1.0f;
		if (fov > 179.0f)
			fov = 179.0f;
	}

	n = snprintf (buf, size,
		      "%s%.4g %.4g %.4g %.4g %.4g %.4g %.4g %d \"\" %.4g %.4g %.4g 0 %.4g 0 1 1 2",
		      (l->flags & RTL_NOSHADOW) ? "!" : "",
		      (double)l->origin[0], (double)l->origin[1], (double)l->origin[2],
		      (double)radius,
		      (double)l->color[0], (double)l->color[1], (double)l->color[2],
		      l->style,
		      (double)(l->corona > 0.0f ? l->corona : 0.0f),
		      (double)pitch, (double)yaw,
		      (double)(l->coronasize >= 0.0f ? l->coronasize : RTL_CORONA_SIZE));
	if (n < 0 || (size_t)n >= size)
		return 0;
	pos = n;

	if (fov > 0.0f)
	{
		n = snprintf (buf + pos, size - (size_t)pos, " fov=%.4g", (double)fov);
		if (n < 0 || (size_t)(pos + n) >= size)
			return 0;
		pos += n;
	}
	if (l->fademin > 0.0f)
	{
		n = snprintf (buf + pos, size - (size_t)pos, " fademin=%.4g", (double)l->fademin);
		if (n < 0 || (size_t)(pos + n) >= size)
			return 0;
		pos += n;
	}
	if (l->fademax > 0.0f)
	{
		n = snprintf (buf + pos, size - (size_t)pos, " fademax=%.4g", (double)l->fademax);
		if (n < 0 || (size_t)(pos + n) >= size)
			return 0;
		pos += n;
	}
	if ((size_t)(pos + 2) > size)
		return 0;
	buf[pos++] = '\n';
	buf[pos] = '\0';
	return (size_t)pos;
}

/* Crosshair ray-pick: select the light closest to ray (eye, dir) within
 * maxdist and within a generous selection cone/tube so both close and distant
 * lights pick easily.  Returns light index or -1. */
static inline int RTL_PickLight (const rtlight_t *lights, int count,
				 const float eye[3], const float dir[3], float maxdist)
{
	int	i, best = -1;
	double	best_score = 1e30;
	double	dlen;

	if (!lights || count <= 0 || maxdist <= 0.0f)
		return -1;
	dlen = sqrt ((double)dir[0]*dir[0] + (double)dir[1]*dir[1] + (double)dir[2]*dir[2]);
	if (dlen < 1e-6)
		return -1;

	for (i = 0; i < count; i++)
	{
		double	vx = (double)lights[i].origin[0] - eye[0];
		double	vy = (double)lights[i].origin[1] - eye[1];
		double	vz = (double)lights[i].origin[2] - eye[2];
		double	proj = (vx * dir[0] + vy * dir[1] + vz * dir[2]) / dlen;
		double	dist2, perp2, perp, tol, score;

		if (proj <= 0.0 || proj > (double)maxdist)
			continue;
		dist2 = vx*vx + vy*vy + vz*vz;
		perp2 = dist2 - proj*proj;
		if (perp2 < 0.0)
			perp2 = 0.0;
		perp = sqrt (perp2);
		/* 16-unit minimum tube near camera, widening to ~5 deg cone far away. */
		tol = proj * 0.09;
		if (tol < 16.0)
			tol = 16.0;
		if (perp > tol)
			continue;
		score = perp / tol + proj * 1e-5;
		if (score < best_score)
		{
			best_score = score;
			best = i;
		}
	}
	return best;
}

/* Apply one r_editlights_edit / r_editlights_editall property update.
 * Returns 1 on success, 0 on syntax/range error (writing a message to err). */
static inline int RTL_ApplyProperty (rtlight_t *l, const char *prop,
				     int argc, const char *const *argv,
				     int *spatial_changed, char *err, size_t errlen)
{
	float	a, b, c;

	if (spatial_changed)
		*spatial_changed = 0;
	if (!l || !prop || !*prop)
	{
		if (err && errlen)
			snprintf (err, errlen, "missing property");
		return 0;
	}

	if (RTL_EditStrEqI (prop, "origin"))
	{
		if (argc < 3 || !RTL_EditParseFloat (argv[0], &a) ||
		    !RTL_EditParseFloat (argv[1], &b) || !RTL_EditParseFloat (argv[2], &c))
		{
			if (err && errlen) snprintf (err, errlen, "usage: origin <x> <y> <z>");
			return 0;
		}
		l->origin[0] = a; l->origin[1] = b; l->origin[2] = c;
		if (spatial_changed) *spatial_changed = 1;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "originx") || RTL_EditStrEqI (prop, "originy") ||
	    RTL_EditStrEqI (prop, "originz"))
	{
		int axis = (tolower ((unsigned char)prop[6]) - 'x');
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a))
		{
			if (err && errlen) snprintf (err, errlen, "usage: %s <val>", prop);
			return 0;
		}
		l->origin[axis] = a;
		if (spatial_changed) *spatial_changed = 1;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "move"))
	{
		if (argc < 3 || !RTL_EditParseFloat (argv[0], &a) ||
		    !RTL_EditParseFloat (argv[1], &b) || !RTL_EditParseFloat (argv[2], &c))
		{
			if (err && errlen) snprintf (err, errlen, "usage: move <dx> <dy> <dz>");
			return 0;
		}
		l->origin[0] += a; l->origin[1] += b; l->origin[2] += c;
		if (spatial_changed) *spatial_changed = 1;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "movex") || RTL_EditStrEqI (prop, "movey") ||
	    RTL_EditStrEqI (prop, "movez"))
	{
		int axis = (tolower ((unsigned char)prop[4]) - 'x');
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a))
		{
			if (err && errlen) snprintf (err, errlen, "usage: %s <delta>", prop);
			return 0;
		}
		l->origin[axis] += a;
		if (spatial_changed) *spatial_changed = 1;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "radius"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a) || a <= 0.0f)
		{
			if (err && errlen) snprintf (err, errlen, "radius must be > 0");
			return 0;
		}
		if (a > RTL_MAX_RADIUS) a = RTL_MAX_RADIUS;
		l->radius = a;
		l->light = (l->flags & RTL_DARK) ? -a : a;
		if (spatial_changed) *spatial_changed = 1;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "radiusscale") || RTL_EditStrEqI (prop, "sizescale"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a) || a <= 0.0f)
		{
			if (err && errlen) snprintf (err, errlen, "scale must be > 0");
			return 0;
		}
		l->radius *= a;
		if (l->radius > RTL_MAX_RADIUS) l->radius = RTL_MAX_RADIUS;
		l->light = (l->flags & RTL_DARK) ? -l->radius : l->radius;
		if (spatial_changed) *spatial_changed = 1;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "color"))
	{
		if (argc < 3 || !RTL_EditParseFloat (argv[0], &a) ||
		    !RTL_EditParseFloat (argv[1], &b) || !RTL_EditParseFloat (argv[2], &c) ||
		    a < 0.0f || b < 0.0f || c < 0.0f)
		{
			if (err && errlen) snprintf (err, errlen, "usage: color <r> <g> <b>");
			return 0;
		}
		l->color[0] = a; l->color[1] = b; l->color[2] = c;
		l->flags |= RTL_COLORED;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "colorscale") || RTL_EditStrEqI (prop, "colorscaleall"))
	{
		if (argc >= 3 && RTL_EditParseFloat (argv[0], &a) &&
		    RTL_EditParseFloat (argv[1], &b) && RTL_EditParseFloat (argv[2], &c) &&
		    a >= 0.0f && b >= 0.0f && c >= 0.0f)
		{
			l->color[0] *= a; l->color[1] *= b; l->color[2] *= c;
		}
		else if (argc >= 1 && RTL_EditParseFloat (argv[0], &a) && a >= 0.0f)
		{
			l->color[0] *= a; l->color[1] *= a; l->color[2] *= a;
		}
		else
		{
			if (err && errlen) snprintf (err, errlen, "usage: colorscale <scale | r g b>");
			return 0;
		}
		l->flags |= RTL_COLORED;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "style"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a) ||
		    a < 0.0f || a > (float)RTL_MAX_STYLE || a != (float)(int)a)
		{
			if (err && errlen) snprintf (err, errlen, "style must be integer 0..%d", RTL_MAX_STYLE);
			return 0;
		}
		l->style = (int)a;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "shadows"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a))
		{
			if (err && errlen) snprintf (err, errlen, "usage: shadows <0|1>");
			return 0;
		}
		if (a != 0.0f) l->flags &= ~RTL_NOSHADOW;
		else l->flags |= RTL_NOSHADOW;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "noshadow"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a))
		{
			if (err && errlen) snprintf (err, errlen, "usage: noshadow <0|1>");
			return 0;
		}
		if (a != 0.0f) l->flags |= RTL_NOSHADOW;
		else l->flags &= ~RTL_NOSHADOW;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "corona"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a) || a < 0.0f)
		{
			if (err && errlen) snprintf (err, errlen, "corona must be >= 0");
			return 0;
		}
		l->corona = a;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "coronasize"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a) || a < 0.0f)
		{
			if (err && errlen) snprintf (err, errlen, "coronasize must be >= 0");
			return 0;
		}
		l->coronasize = a;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "angles"))
	{
		if (argc < 2 || !RTL_EditParseFloat (argv[0], &a) || !RTL_EditParseFloat (argv[1], &b))
		{
			if (err && errlen) snprintf (err, errlen, "usage: angles <pitch> <yaw> [roll]");
			return 0;
		}
		RTL_PitchYawToDir (a, b, l->spotdir);
		if (!(l->flags & RTL_SPOT))
		{
			l->spotcos = (float)cos (RTL_SPOT_DEFAULT_HALF * (M_PI / 180.0));
			l->flags |= RTL_SPOT;
		}
		return 1;
	}
	if (RTL_EditStrEqI (prop, "fov"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a) || a < 0.0f || a >= 180.0f)
		{
			if (err && errlen) snprintf (err, errlen, "fov must be 0 (omni) or (0, 180)");
			return 0;
		}
		if (a == 0.0f)
		{
			l->flags &= ~RTL_SPOT;
			l->spotcos = 0.0f;
		}
		else
		{
			if (!(l->flags & RTL_SPOT) &&
			    l->spotdir[0] == 0.0f && l->spotdir[1] == 0.0f && l->spotdir[2] == 0.0f)
			{
				l->spotdir[0] = 1.0f;
			}
			l->spotcos = (float)cos ((double)a * (M_PI / 360.0));
			l->flags |= RTL_SPOT;
		}
		return 1;
	}
	if (RTL_EditStrEqI (prop, "fademin"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a) || a < 0.0f ||
		    (l->fademax > 0.0f && a > l->fademax))
		{
			if (err && errlen) snprintf (err, errlen, "fademin must be >= 0 and <= fademax");
			return 0;
		}
		l->fademin = a;
		return 1;
	}
	if (RTL_EditStrEqI (prop, "fademax"))
	{
		if (argc < 1 || !RTL_EditParseFloat (argv[0], &a) || a < 0.0f ||
		    (a > 0.0f && a < l->fademin))
		{
			if (err && errlen) snprintf (err, errlen, "fademax must be 0 or >= fademin");
			return 0;
		}
		l->fademax = a;
		return 1;
	}

	if (err && errlen)
		snprintf (err, errlen, "unknown property '%s'", prop);
	return 0;
}

#endif	/* __R_RTLIGHTS_EDIT_H */
