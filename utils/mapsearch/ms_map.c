/* ms_map.c -- a tolerant reader for Quake/Hexen II .map sources.
 * Copyright (C) 2026  uHexen2 developers
 *
 * Only what a search needs is extracted: the key/value pairs of every
 * entity, the line each pair sits on, and a position to jump to.  Brush
 * geometry is read only to place a brush entity, which has no origin key:
 * see brush_corners().  Nothing here refuses a file: a map that qbsp would
 * reject still yields every entity ahead of the damage.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "q_stdinc.h"
#include "compiler.h"
#include "arch_def.h"
#include "cmdlib.h"
#include "util_io.h"
#include "mapsearch.h"

#include <errno.h>
#include <math.h>

typedef struct
{
	const char	*p;
	const char	*end;
	int		line;
} mapreader_t;

static void ent_reset (mapentity_t *ent)
{
	int	i;

	for (i = 0; i < ent->numprops; i++)
	{
		free (ent->props[i].key);
		free (ent->props[i].value);
	}
	ent->numprops = 0;
	ent->line = 0;
	ent->classname = "";
	ent->targetname = "";
	ent->origin[0] = ent->origin[1] = ent->origin[2] = 0.0;
	ent->has_origin = false;
}

static void ent_free (mapentity_t *ent)
{
	ent_reset (ent);
	if (ent->props)
		free (ent->props);
	ent->props = NULL;
	ent->maxprops = 0;
}

static void ent_addprop (mapentity_t *ent, char *key, char *value, int line)
{
	if (ent->numprops == ent->maxprops)
	{
		int	newmax = ent->maxprops ? ent->maxprops * 2 : 16;
		mapprop_t *grown = (mapprop_t *) realloc (ent->props, newmax * sizeof(mapprop_t));
		if (!grown)
			COM_Error ("%s: out of memory", __thisfunc__);
		ent->props = grown;
		ent->maxprops = newmax;
	}
	ent->props[ent->numprops].key = key;
	ent->props[ent->numprops].value = value;
	ent->props[ent->numprops].line = line;
	ent->numprops++;
}

/* Skips whitespace and // comments, keeping the line counter honest.
 * Returns false at end of data. */
static qboolean skip_blank (mapreader_t *rd)
{
	while (rd->p < rd->end)
	{
		if (*rd->p == '\n')
		{
			rd->line++;
			rd->p++;
		}
		else if (*rd->p == ' ' || *rd->p == '\t' || *rd->p == '\r' ||
			 *rd->p == '\f' || *rd->p == '\v')
		{
			rd->p++;
		}
		else if (rd->p + 1 < rd->end && rd->p[0] == '/' && rd->p[1] == '/')
		{
			/* Editors park their metadata in these -- worldmix.map
			 * opens with a dozen //BSPGROUP lines. */
			while (rd->p < rd->end && *rd->p != '\n')
				rd->p++;
		}
		else
		{
			return true;
		}
	}
	return false;
}

/* Reads a "quoted string", the opening quote already in hand.  Returns NULL
 * if the closing quote never arrives. */
static char *read_quoted (mapreader_t *rd)
{
	const char	*start;
	char		*out;
	size_t		len;

	rd->p++;			/* the opening quote */
	start = rd->p;
	while (rd->p < rd->end && *rd->p != '"')
	{
		if (*rd->p == '\n')	/* unusual, but keep counting */
			rd->line++;
		rd->p++;
	}
	if (rd->p >= rd->end)
		return NULL;

	len = (size_t)(rd->p - start);
	out = (char *) SafeMalloc (len + 1);
	memcpy (out, start, len);
	out[len] = '\0';
	rd->p++;			/* the closing quote */
	return out;
}

/* Anything that is not a quoted string, a brace or a comment. */
static void skip_bare_token (mapreader_t *rd)
{
	while (rd->p < rd->end)
	{
		char	c = *rd->p;

		if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
		    c == '\f' || c == '\v' || c == '"' || c == '{' || c == '}')
			break;
		if (c == '/' && rd->p + 1 < rd->end && rd->p[1] == '/')
			break;
		rd->p++;
	}
}

/*
 * One "( x y z )" point of a brush plane.  Three of them define a plane.
 */
static qboolean read_brush_point (mapreader_t *rd, double *out)
{
	int	i;

	rd->p++;			/* '(' */
	for (i = 0; i < 3; i++)
	{
		char	*stop;
		double	v;

		if (!skip_blank (rd))
			return false;
		v = strtod (rd->p, &stop);
		if (stop == rd->p)
			return false;
		rd->p = stop;
		out[i] = v;
	}
	return true;
}

/*
 * ==========================================================================
 * Placing a brush entity
 *
 * A brush entity has no origin key, so the original tool reports the first
 * point of the first plane of its first brush.  That point only defines a
 * plane: it need not lie on the brush, and on Quake maps it often lands well
 * away from it.  Instead, the corners of every brush are found and the entity
 * is placed at the centre of their bounding box.
 *
 * A brush is the space behind all of its planes.  Each corner is where three
 * planes meet, so every triple of planes is intersected and a point is kept
 * if it lies behind (or on) every plane of the brush.  The plane from points
 * p0 p1 p2 is qbsp's: normal = (p0 - p1) x (p2 - p1), dist = normal . p1,
 * and behind means normal . x - dist <= 0.  If a brush yields no corner that
 * way, its winding is taken the other way round and tried again, so a map
 * written with the opposite convention still places.  Only a brush with no
 * corners at all (fewer than four planes, or degenerate ones) falls back to
 * the first plane point, the original's answer.
 * ==========================================================================
 */

#define BRUSH_EPSILON	0.01

typedef struct
{
	double	*pts;		/* three per plane */
	int	numpts;
	int	maxpts;
	double	mins[3], maxs[3];
	qboolean has_bounds;
	double	first[3];	/* the original's fallback */
	qboolean has_first;
} brushgeo_t;

static void geo_reset (brushgeo_t *g)
{
	g->numpts = 0;
	g->has_bounds = false;
	g->has_first = false;
}

static void geo_addpoint (brushgeo_t *g, const double *p)
{
	if (g->numpts == g->maxpts)
	{
		int	newmax = g->maxpts ? g->maxpts * 2 : 96;
		double	*grown = (double *) realloc (g->pts, newmax * 3 * sizeof(double));

		if (!grown)
			COM_Error ("%s: out of memory", __thisfunc__);
		g->pts = grown;
		g->maxpts = newmax;
	}
	memcpy (g->pts + 3 * g->numpts, p, 3 * sizeof(double));
	g->numpts++;
	if (!g->has_first)
	{
		memcpy (g->first, p, sizeof(g->first));
		g->has_first = true;
	}
}

static void cross3 (const double *a, const double *b, double *out)
{
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}

static double dot3 (const double *a, const double *b)
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* Grow g's bounds by the corners of the brush whose planes are in g->pts,
 * using sign (+1 qbsp's winding, -1 the other).  Returns the corner count. */
static int brush_corners_signed (brushgeo_t *g, double sign)
{
	int	numplanes = g->numpts / 3;
	int	i, j, k, m, found = 0;
	double	*normals, *dists;

	if (numplanes < 4)
		return 0;
	normals = (double *) SafeMalloc (numplanes * 3 * sizeof(double));
	dists = (double *) SafeMalloc (numplanes * sizeof(double));
	for (i = 0; i < numplanes; i++)
	{
		const double	*p0 = g->pts + 9 * i;
		const double	*p1 = p0 + 3, *p2 = p0 + 6;
		double		t1[3], t2[3], *n = normals + 3 * i, len;

		for (m = 0; m < 3; m++)
		{
			t1[m] = p0[m] - p1[m];
			t2[m] = p2[m] - p1[m];
		}
		cross3 (t1, t2, n);
		len = sqrt (dot3 (n, n));
		if (len < 1e-12)
		{	/* three collinear points: a plane that is not one */
			n[0] = n[1] = n[2] = 0.0;
			dists[i] = 0.0;
			continue;
		}
		for (m = 0; m < 3; m++)
			n[m] *= sign / len;
		dists[i] = dot3 (n, p1);
	}

	for (i = 0; i < numplanes; i++)
	for (j = i + 1; j < numplanes; j++)
	for (k = j + 1; k < numplanes; k++)
	{
		const double	*ni = normals + 3 * i, *nj = normals + 3 * j, *nk = normals + 3 * k;
		double		cjk[3], cki[3], cij[3], det, x[3];

		cross3 (nj, nk, cjk);
		det = dot3 (ni, cjk);
		if (fabs (det) < 1e-9)
			continue;	/* two of the three are parallel */
		cross3 (nk, ni, cki);
		cross3 (ni, nj, cij);
		for (m = 0; m < 3; m++)
			x[m] = (dists[i] * cjk[m] + dists[j] * cki[m] + dists[k] * cij[m]) / det;
		for (m = 0; m < numplanes; m++)
		{
			const double	*nm = normals + 3 * m;

			if ((nm[0] != 0.0 || nm[1] != 0.0 || nm[2] != 0.0) &&
			    dot3 (nm, x) - dists[m] > BRUSH_EPSILON)
				break;	/* in front of a plane: outside the brush */
		}
		if (m < numplanes)
			continue;
		found++;
		for (m = 0; m < 3; m++)
		{
			if (!g->has_bounds || x[m] < g->mins[m])
				g->mins[m] = x[m];
			if (!g->has_bounds || x[m] > g->maxs[m])
				g->maxs[m] = x[m];
		}
		g->has_bounds = true;
	}
	free (normals);
	free (dists);
	return found;
}

/* A brush closed: fold its corners into the entity's bounds. */
static void brush_corners (brushgeo_t *g)
{
	if (!brush_corners_signed (g, 1.0))
		brush_corners_signed (g, -1.0);
	g->numpts = 0;		/* the next brush starts empty; first[] stays */
}

/* Where to report a brush entity: the centre of its corners' bounds, or the
 * original's first plane point when no brush had a corner. */
static void geo_place (const brushgeo_t *g, mapentity_t *ent)
{
	int	m;

	if (g->has_bounds)
	{
		for (m = 0; m < 3; m++)
			ent->origin[m] = (g->mins[m] + g->maxs[m]) * 0.5;
	}
	else if (g->has_first)
		memcpy (ent->origin, g->first, sizeof(g->first));
}

static void finish_entity (mapentity_t *ent)
{
	int	i;

	for (i = 0; i < ent->numprops; i++)
	{
		const char	*k = ent->props[i].key;

		if (!q_strcasecmp (k, "classname"))
			ent->classname = ent->props[i].value;
		else if (!q_strcasecmp (k, "targetname"))
			ent->targetname = ent->props[i].value;
		else if (!q_strcasecmp (k, "origin"))
		{
			const char	*s = ent->props[i].value;
			int		j;

			for (j = 0; j < 3; j++)
			{
				char	*stop;
				double	v = strtod (s, &stop);

				if (stop == s)
					break;
				ent->origin[j] = v;
				s = stop;
			}
			if (j == 3)
				ent->has_origin = true;
		}
	}
}

qboolean MS_ScanMapFile (const char *filename, mapentity_cb callback,
			 void *userdata, char *errbuf, size_t errlen)
{
	FILE		*f;
	char		*buffer;
	long		length;
	size_t		got;
	mapreader_t	rd;
	mapentity_t	ent;
	int		depth = 0;
	qboolean	keep_going = true;
	brushgeo_t	geo;

	if (errbuf && errlen)
		*errbuf = '\0';

	f = fopen (filename, "rb");
	if (!f)
	{
		if (errbuf)
			q_snprintf (errbuf, errlen, "cannot open: %s", strerror(errno));
		return false;
	}
	length = Q_filelength (f);
	if (length < 0)
	{
		fclose (f);
		if (errbuf)
			q_snprintf (errbuf, errlen, "cannot determine the file size");
		return false;
	}

	buffer = (char *) SafeMalloc ((size_t)length + 1);
	got = fread (buffer, 1, (size_t)length, f);
	fclose (f);
	buffer[got] = '\0';

	memset (&ent, 0, sizeof(ent));
	ent_reset (&ent);
	memset (&geo, 0, sizeof(geo));

	rd.p = buffer;
	rd.end = buffer + got;
	rd.line = 1;

	while (keep_going && skip_blank (&rd))
	{
		char	c = *rd.p;

		if (c == '{')
		{
			rd.p++;
			depth++;
			if (depth == 1)
			{
				ent_reset (&ent);
				ent.line = rd.line;
				geo_reset (&geo);
			}
			else if (depth == 2)
				geo.numpts = 0;	/* a brush opens */
			continue;
		}

		if (c == '}')
		{
			rd.p++;
			depth--;
			if (depth == 1)
				brush_corners (&geo);	/* a brush closed */
			if (depth == 0)
			{
				geo_place (&geo, &ent);	/* an origin key overrides it */
				finish_entity (&ent);
				if (callback)
					keep_going = callback (&ent, userdata);
				ent_reset (&ent);
			}
			else if (depth < 0)
			{
				if (errbuf && !*errbuf)
					q_snprintf (errbuf, errlen,
						    "stray } on line %d", rd.line);
				depth = 0;
			}
			continue;
		}

		if (c == '"')
		{
			int	line = rd.line;
			char	*key, *value;

			key = read_quoted (&rd);
			if (!key)
			{
				if (errbuf && !*errbuf)
					q_snprintf (errbuf, errlen,
						    "unterminated string on line %d", line);
				break;
			}
			if (depth != 1)
			{	/* a quoted token inside a brush: not ours */
				free (key);
				continue;
			}
			if (!skip_blank (&rd) || *rd.p != '"')
			{
				if (errbuf && !*errbuf)
					q_snprintf (errbuf, errlen,
						    "key \"%s\" on line %d has no value",
						    key, line);
				free (key);
				continue;
			}
			value = read_quoted (&rd);
			if (!value)
			{
				if (errbuf && !*errbuf)
					q_snprintf (errbuf, errlen,
						    "unterminated string on line %d", rd.line);
				free (key);
				break;
			}
			ent_addprop (&ent, key, value, line);
			continue;
		}

		if (c == '(' && depth == 2)
		{
			double	pt[3];

			if (read_brush_point (&rd, pt))
				geo_addpoint (&geo, pt);
			else if (errbuf && !*errbuf)
				q_snprintf (errbuf, errlen,
					    "malformed brush plane on line %d", rd.line);
			continue;
		}

		{	/* brush geometry, texture names, numbers: not searchable */
			const char	*before = rd.p;

			skip_bare_token (&rd);
			if (rd.p == before)
				rd.p++;		/* never stall on a stray byte */
		}
	}

	if (depth > 0 && errbuf && !*errbuf)
		q_snprintf (errbuf, errlen, "unexpected end of file inside an entity");

	ent_free (&ent);
	free (geo.pts);
	free (buffer);
	return true;
}
