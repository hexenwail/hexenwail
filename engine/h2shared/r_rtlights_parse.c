/* r_rtlights_parse.c -- the lights a map was compiled with, from its entity lump
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/*
 * GitHub #158, slice 1.  The realtime path starts by reproducing the baked
 * lightmap, so these rules are the ones the map's light compiler used, not
 * DarkPlaces' or FTE's (whose R_ImportRTLights picks its own radius and
 * colour scales, and falls off as 1 - d^2/r^2).
 *
 * TWO DIALECTS, and the lump says which.  Retail Hexen II was lit by Raven's
 * light.exe, which is in this tree (utils/light).  Community maps since are
 * lit by tyrlite-derived compilers (jsh2color, ericw-tools), which read more
 * keys, and two of those keys -- "wait" and "delay" -- are also Hexen II
 * gamecode fields that retail light entities carry for the gamecode's sake
 * (eidolon's light_thunderstorm has wait 100, its flash interval; tower's
 * statue2 light has delay 1).  Reading them under light.exe would shrink the
 * thunderstorm to 5 units and turn the statue light into a 1/x light.  So:
 * a lump with ANY key starting with '_' was written for a modern compiler
 * (every ericw / tyrlite extension is underscored, and so is every TrenchBroom
 * key); a lump without one is light.exe's.  No retail lump has one.
 *
 * Both dialects:
 *  - A light is any entity whose classname starts with "light" (strncmp 5),
 *    torches, flames, gems and light_thunderstorm included.  Intensity 0 or
 *    missing is 300.
 *  - A light with a targetname and no style gets style 32, 33, ... in
 *    entity order, and an entity with a target takes the style of the first
 *    entity that target names, if that one has a style (MatchTargets).
 *    light.exe wrote both back, so a compiled lump already has them; doing
 *    it again is a no-op there and right for a lump that was not rewritten.
 *  - A light whose target matches is a spotlight toward the target's origin,
 *    half-angle angle/2 (default 20).  "mangle" does the same with a
 *    direction when there is no target.
 *  - The angle term is (1 - s) + s * cos, s = 0.5 or _anglescale.
 *  - Negative lights subtract, as tyrlite and ericw-tools do; light.exe
 *    skipped them, and no retail map has one.
 *
 * light.exe only: the intensity key is any key starting with "light" -- so
 * Hexen II's own lightvalue1 / lightvalue2 gamecode fields counted.  light.exe
 * took the last such key it read, and it read the lump before it wrote it
 * back reversed (WriteEntitiesToString walks a prepend list), so in the lump
 * we load that is the FIRST such key.  An exact "light" key wins outright:
 * the one retail light with both (eidolon's thunderstorm) was lit at its
 * "light" 500.  Falloff is linear, light - distance.
 *
 * Modern only: intensity from "light" or "_light"; "wait" scales distance;
 * "delay" picks tyrlite's falloff (0 linear, 1 1/x, 2 1/x^2, 3 none, 5
 * ericw's 1/(x+128)^2; 4, ericw's local minlight, is read as linear, as FTE
 * does); "_falloff" sets a linear light's reach; "_sun" makes the light a
 * sun rather than a point light.  "color" without the underscore is
 * jsh2color's exclusion (Hipnotic particle fields) and is never read.
 */

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "r_rtlights.h"

#ifndef M_PI
#define M_PI	3.14159265358979323846
#endif

/* ------------------------------------------------------------------ */
/* Tokens: common.c's COM_Parse rules, so the lump reads as the engine's
 * own entity loader reads it -- whitespace-separated words, quoted
 * strings, // and slash-star comments, and braces as ordinary words. */

#define RTL_TOKEN	1024
#define RTL_ROW_SPACE	" \t\v\f"	/* CR and LF already split physical rows */

/* Target names must match in full. Borrow their bytes from the entity lump
 * for the duration of parsing rather than copying into fixed-size names. */
typedef struct {
	const char *text;
	size_t len;
} rtl_name_t;

static int RTL_NameEqual (rtl_name_t a, rtl_name_t b)
{
	return a.len == b.len && !memcmp (a.text, b.text, a.len);
}

static const char *RTL_Token (const char *data, char *tok, rtl_name_t *span)
{
	int	c, len = 0;

	tok[0] = 0;
	if (!data)
		return NULL;
skipwhite:
	while ((c = (unsigned char)*data) <= ' ')
	{
		if (c == 0)
			return NULL;
		data++;
	}
	if (c == '/' && data[1] == '/')
	{
		while (*data && *data != '\r' && *data != '\n')
			data++;
		goto skipwhite;
	}
	if (c == '/' && data[1] == '*')
	{
		data += 2;
		while (*data && !(*data == '*' && data[1] == '/'))
			data++;
		if (*data)
			data += 2;
		goto skipwhite;
	}
	if (span)
		span->text = data + (c == '"');
	if (c == '\"')
	{
		data++;
		for (;;)
		{
			if ((c = (unsigned char)*data) != 0)
				data++;
			if (c == '\"' || !c)
			{
				if (span)
					span->len = data - span->text - (c != 0);
				tok[len] = 0;
				return data;
			}
			if (len < RTL_TOKEN - 1)
				tok[len++] = (char)c;
		}
	}
	do
	{
		if (len < RTL_TOKEN - 1)
			tok[len++] = (char)c;
		data++;
		c = (unsigned char)*data;
	} while (c > ' ');
	if (span)
		span->len = data - span->text;
	tok[len] = 0;
	return data;
}

/* ------------------------------------------------------------------ */
/* One entity, as much of it as the rules above read. */

typedef struct {
	char	classname[RTL_NAME];
	rtl_name_t target, targetname;
	float	origin[3];
	float	light;	/* exact "light" */
	float	ulight;	/* "_light" */
	float	plight;	/* the first other key starting with "light" */
	int	haslight, hasulight, hasplight;
	float	wait, falloff;
	int	delay, sun;
	float	angle;
	float	mangle[3];
	int	hasmangle;
	float	color[3];
	int	hascolor;
	float	anglescale;	/* < 0: not given */
	int	style;
	int	surface;	/* ericw-tools surface-light template */
	int	submodel;	/* "*n": n; 0 for none */
	int	shadow;		/* ericw-tools _shadow > 0 */
	float	corona, coronasize;	/* "_corona", "_coronasize" */
	int	hascorona, hascoronasize;
	int	pflags;		/* DarkPlaces / FTE light flags */
	int	islight;
} rtl_ent_t;

static rtl_ent_t	rtl_ents[RTL_MAX_ENTITIES];

static void RTL_Copy (char *dst, const char *src)
{
	int	i;

	for (i = 0; i < RTL_NAME - 1 && src[i]; i++)
		dst[i] = src[i];
	dst[i] = 0;
}

/* Release builds use -ffast-math, which can fold isfinite to true. */
static int RTL_Finite (float value)
{
	unsigned int bits;
	memcpy (&bits, &value, sizeof(bits));
	return (bits & 0x7f800000u) != 0x7f800000u;
}

/* Keep atoi's decimal prefix rules without wrapping oversized map fields
 * into a valid style, attenuation formula or flag mask. */
static int RTL_Integer (const char *value)
{
	long long n = strtoll (value, NULL, 10);
	return n >= INT_MIN && n <= INT_MAX ? (int)n : 0;
}

/* Inline model names are identifiers, not numeric prefixes. */
static int RTL_Submodel (const char *name)
{
	int n = 0;

	if (!name || name[0] != '*')
		return 0;
	/* Both model loaders register "*%i", never zero-padded aliases. */
	if (name[1] == '0')
		return 0;
	while (*++name)
	{
		if (*name < '0' || *name > '9')
			return 0;
		n = n * 10 + (*name - '0');
		if (n >= RTL_MAX_SUBMODELS)
			return 0;
	}
	return n;
}

/* Match atof's zero for malformed fields, including overflow on narrowing. */
static float RTL_Number (const char *value)
{
	float f = (float)atof (value);
	return RTL_Finite (f) ? f : 0.0f;
}

static int RTL_Vec3 (const char *s, float v[3])
{
	double	a, b, c;
	char	*end;

	a = strtod (s, &end);
	if (end == s) return 0;
	s = end; b = strtod (s, &end);
	if (end == s) return 0;
	s = end; c = strtod (s, &end);
	if (end == s) return 0;
	if (!RTL_Finite ((float)a) || !RTL_Finite ((float)b) || !RTL_Finite ((float)c))
		return 0;
	v[0] = (float)a; v[1] = (float)b; v[2] = (float)c;
	return 1;
}

/* ericw-tools' rule for _color and its kin: all three within 0..1 is a
 * fraction, anything bigger is 0..255. */
static void RTL_ColorScale (float c[3])
{
	if (c[0] > 1.0f || c[1] > 1.0f || c[2] > 1.0f)
	{
		c[0] /= 255.0f; c[1] /= 255.0f; c[2] /= 255.0f;
	}
}

/* tyrlite's _sun_mangle / ericw's mangle: yaw and pitch in degrees, the
 * direction the light travels. */
static void RTL_MangleDir (const float m[3], float dir[3])
{
	double	y = m[0] * (M_PI / 180.0), p = m[1] * (M_PI / 180.0);

	dir[0] = (float)(cos (y) * cos (p));
	dir[1] = (float)(sin (y) * cos (p));
	dir[2] = (float)sin (p);
}

/* Finite float coordinates can overflow on subtraction or squaring.
 * Narrow only the unit vector, not the displacement. */
static int RTL_TargetDir (const float from[3], const float to[3], float dir[3])
{
	double x = (double)to[0] - from[0];
	double y = (double)to[1] - from[1];
	double z = (double)to[2] - from[2];
	double len = sqrt (x*x + y*y + z*z);
	double scale;

	if (len == 0.0)
		return 0;	/* no axis: use mangle or the untargeted light */
	scale = 1.0 / len;

	dir[0] = (float)(x * scale);
	dir[1] = (float)(y * scale);
	dir[2] = (float)(z * scale);
	return 1;
}

static int RTL_KeyNonzero (const char *value)
{
	return RTL_Number (value) != 0.0f;
}

/* Reads one entity's key/value pairs, up to and including its '}'.
 * Worldspawn's keys go straight into `world`. */
static const char *RTL_ReadEntity (const char *data, rtl_ent_t *e, int isworld,
				   rtworld_t *world, float *world_anglescale, int *modern)
{
	static char	key[RTL_TOKEN], value[RTL_TOKEN];
	rtl_name_t span;
	float		v[3];

	memset (e, 0, sizeof(*e));
	e->anglescale = -1.0f;
	for (;;)
	{
		data = RTL_Token (data, key, NULL);
		if (!data || !strcmp (key, "}"))
			return data;
		data = RTL_Token (data, value, &span);
		if (!data)
			return NULL;
		if (key[0] == '_')
			*modern = 1;

		if (!strcmp (key, "classname"))
			RTL_Copy (e->classname, value);
		else if (!strcmp (key, "target"))
			e->target = span;
		else if (!strcmp (key, "targetname"))
			e->targetname = span;
		else if (!strcmp (key, "origin"))
			RTL_Vec3 (value, e->origin);
		else if (!strcmp (key, "style"))
		{
			e->style = RTL_Integer (value);
			if (e->style < 0 || e->style > RTL_MAX_STYLE)
				e->style = 0;	/* light.exe stops the compile here */
		}
		else if (!strcmp (key, "angle"))
			e->angle = RTL_Number (value);
		else if (!strcmp (key, "mangle"))
			e->hasmangle = RTL_Vec3 (value, e->mangle);
		else if (!strcmp (key, "_color"))
		{
			if (RTL_Vec3 (value, e->color))
				e->hascolor = 1;
		}
		else if (!strcmp (key, "_anglescale") || !strcmp (key, "_anglesense"))
			e->anglescale = RTL_Number (value);
		else if (!strcmp (key, "_surface"))
			e->surface = value[0] != 0;
		else if (!strcmp (key, "model"))
			e->submodel = RTL_Submodel (value);
		else if (!strcmp (key, "_shadow"))
			e->shadow = RTL_Number (value) > 0.0f;
		else if (!strcmp (key, "light"))
		{
			e->light = RTL_Number (value);
			e->haslight = 1;
		}
		else if (!strcmp (key, "_light"))
		{
			e->ulight = RTL_Number (value);
			e->hasulight = 1;
		}
		else if (!strncmp (key, "light", 5))
		{
			if (!e->hasplight)
			{
				e->plight = RTL_Number (value);
				e->hasplight = 1;
			}
		}
		else if (!strcmp (key, "wait"))
			e->wait = RTL_Number (value);
		else if (!strcmp (key, "delay"))
			e->delay = RTL_Integer (value);
		else if (!strcmp (key, "_falloff"))
			e->falloff = RTL_Number (value);
		else if (!strcmp (key, "_sun"))
			e->sun = RTL_KeyNonzero (value);
		else if (!strcmp (key, "_corona"))
		{
			e->corona = RTL_Number (value);
			e->hascorona = 1;
		}
		else if (!strcmp (key, "_coronasize"))
		{
			e->coronasize = RTL_Number (value);
			e->hascoronasize = 1;
		}
		else if (!strcmp (key, "pflags"))
			e->pflags = RTL_Integer (value);

		if (!isworld)
			continue;

		if (!strcmp (key, "_sunlight"))
			world->sunlight = RTL_Number (value);
		else if (!strcmp (key, "_sun_mangle") || !strcmp (key, "_sunlight_mangle"))
		{
			if (RTL_Vec3 (value, v))
				RTL_MangleDir (v, world->sun_dir);
		}
		else if (!strcmp (key, "_sunlight_color"))
		{
			if (RTL_Vec3 (value, v))
			{
				RTL_ColorScale (v);
				memcpy (world->sun_color, v, sizeof(v));
			}
		}
		else if (!strcmp (key, "_minlight"))
			world->minlight = RTL_Number (value);
		else if (!strcmp (key, "_minlight_color"))
		{
			if (RTL_Vec3 (value, v))
			{
				RTL_ColorScale (v);
				memcpy (world->minlight_color, v, sizeof(v));
			}
		}
		else if (!strcmp (key, "_anglescale") || !strcmp (key, "_anglesense"))
			*world_anglescale = e->anglescale;
		else if (!strcmp (key, "_sunlight2") || !strcmp (key, "_sunlight3") ||
			 !strcmp (key, "_bounce"))
		{
			if (RTL_KeyNonzero (value))
				world->flags |= RTW_EXTRAS;
		}
	}
}

/* jsh2color's table (utils/jsh2color/entities.c): with a .lit, these were
 * baked orange. */
static int RTL_TorchClass (const char *c)
{
	return !strncmp (c, "light_flame", 11) || !strncmp (c, "light_torch", 11) ||
	       !strcmp (c, "light_gem") || !strcmp (c, "light_candle") ||
	       !strcmp (c, "light_lantern");
}

/* A light the player sees burning, which takes a corona by default: the
 * torch table above, and Hexen II's globe and newfire lights. */
static int RTL_CoronaClass (const char *c)
{
	return RTL_TorchClass (c) || !strcmp (c, "light_globe") || !strcmp (c, "light_newfire");
}

static float RTL_Clamp01 (float f)
{
	return f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
}

/* Where a light stops adding anything, in world units.  Linear lights reach
 * zero at |light| / atten.  tyrlite's other falloffs never do, so they stop
 * where they would add less than one lightmap step (rangescale 0.5 puts that
 * at 2 in light units), and none may reach past RTL_MAX_RADIUS: a light the
 * clustering has to put in every froxel is not a point light. */
static float RTL_Reach (float light, int formula, float atten)
{
	float	a = fabsf (light), r;

	switch (formula)
	{
	case RTL_FORMULA_INVERSE:	/* a * 128 / (d * atten) = 2 */
		r = 64.0f * a / atten;
		break;
	case RTL_FORMULA_INVERSE2:	/* a * 16384 / (d * atten)^2 = 2 */
		r = sqrtf (8192.0f * a) / atten;
		break;
	case RTL_FORMULA_INVERSE2B:	/* a * 16384 / (d * atten + 128)^2 = 2 */
		r = (sqrtf (8192.0f * a) - 128.0f) / atten;
		if (r < 0.0f)
			r = 0.0f;
		break;
	case RTL_FORMULA_NONE:
		r = RTL_MAX_RADIUS;
		break;
	default:
		r = a / atten;
		break;
	}
	return r < RTL_MAX_RADIUS ? r : RTL_MAX_RADIUS;
}


/* DarkPlaces/FTE positional columns. Split lines before tokenizing so
 * omitted trailing columns cannot consume the next light's origin. */
static int RTL_FileLight (const char *row, rtlight_t *l)
{
	enum { X, Y, Z, RADIUS, RED, GREEN, BLUE, STYLE, CUBE, CORONA,
	       PITCH, YAW, ROLL, SIZE, AMBIENT, DIFFUSE, SPECULAR, MODES, COLUMNS };
	float	v[COLUMNS] = {0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0,
			      RTL_CORONA_SIZE, 0, 1, 1, 2};
	float	fov = 0;
	char	token[RTL_TOKEN], *end;
	rtl_name_t span;
	int	i;

	row += strspn (row, RTL_ROW_SPACE);
	l->flags = RTL_COLORED;
	if (*row == '!')
	{
		l->flags |= RTL_NOSHADOW;
		row++;
	}
	row = RTL_Token (row, token, &span);
	for (i = 0; row && i < COLUMNS; i++, row = RTL_Token (row, token, &span))
	{
		/* FTE can append options directly after style or roll, including
		 * flags we don't render before a cone or fade. Match known keys:
		 * a cubemap name can itself contain '='. */
		if ((i == CUBE || i == SIZE) &&
		    (!strncmp (token, "fademin=", 8) || !strncmp (token, "fademax=", 8) ||
		     !strncmp (token, "nearclip=", 9) || !strncmp (token, "fov=", 4) ||
		     !strncmp (token, "nostencil=", 10) || !strncmp (token, "crepuscular=", 12) ||
		     !strncmp (token, "ortho=", 6) || !strncmp (token, "stylestring=", 12) ||
		     !strncmp (token, "rotx=", 5) || !strncmp (token, "roty=", 5) ||
		     !strncmp (token, "rotz=", 5)))
			break;
		if (i == CUBE)
			continue;
		if (span.len >= sizeof(token))
			return 0;
		if (i == STYLE || i == MODES)
		{
			/* A fractional style or mask can round to an integer in float. */
			double value = strtod (token, &end);
			if (end == token || *end || !(value >= 0 && value <= 1e7) ||
			    value != (int)value)
				return 0;
			v[i] = (float)value;
			continue;
		}
		v[i] = strtof (token, &end);
		if (end == token || *end || !RTL_Finite (v[i]) || fabsf (v[i]) > 1e7f)
			return 0;
	}
	if (i < RED || v[RADIUS] <= 0 || v[STYLE] > RTL_MAX_STYLE)
		return 0;

	RTL_Copy (l->classname, ".rtlights");
	for (i = 0; i < 3; i++)
	{
		l->origin[i] = v[X + i];
		l->color[i] = v[RED + i];
	}
	l->radius = l->light = fminf (v[RADIUS], RTL_MAX_RADIUS);
	l->atten = 1;
	l->anglescale = RTL_SCALECOS;
	l->style = (int)v[STYLE];
	l->corona = fmaxf (0, v[CORONA]);
	l->coronasize = fmaxf (0, v[SIZE]);
	/* FTE's AngleVectors pitch is positive down, unlike a compiler mangle. */
	for (; row; row = RTL_Token (row, token, &span))
	{
		if (!strncmp (token, "fov=", 4))
		{
			fov = strtof (token + 4, &end);
			if (span.len >= sizeof(token) || end == token + 4 || *end ||
			    !RTL_Finite (fov) || fov < 0 || fov >= 180)
				return 0;
		}
		else if (!strncmp (token, "fademin=", 8) || !strncmp (token, "fademax=", 8))
		{
			float	dist = strtof (token + 8, &end);

			if (span.len >= sizeof(token) || end == token + 8 || *end ||
			    !RTL_Finite (dist) || dist < 0)
				return 0;
			if (!strncmp (token, "fademin=", 8))
				l->fademin = dist;
			else
				l->fademax = dist;
		}
	}
	if (l->fademax && l->fademin > l->fademax)
		return 0;
	/* Even an excluded row disables entity fallback, so validate it first. */
	if (!((int)v[MODES] & 2))
		return -1;
	if (fov > 0)
	{
		float	mangle[3] = {v[YAW], -v[PITCH], 0};

		RTL_MangleDir (mangle, l->spotdir);
		l->spotcos = (float)cos (fov * (M_PI / 360.0));
		l->flags |= RTL_SPOT;
	}
	return 1;
}

/* Block comments can span records, quoted fields cannot. Strip comments
 * in place and reject an unterminated field on its own physical line. */
static int RTL_PrepareFileRow (char *p, int *inblock)
{
	if (!*inblock && !strpbrk (p, "\"/#"))
		return 1;
	while (*p)
	{
		if (*inblock)
		{
			char *end = strstr (p, "*/");
			if (!end)
			{
				*p = 0;
				return 1;
			}
			memset (p, ' ', end + 2 - p);
			p = end + 2;
			*inblock = 0;
			continue;
		}
		p += strspn (p, RTL_ROW_SPACE);
		if (*p == '#' || !strncmp (p, "//", 2))
		{
			*p = 0;
			break;
		}
		if (!*p)
			break;
		if (!strncmp (p, "/*", 2))
		{
			*p++ = ' ';
			*p++ = ' ';
			*inblock = 1;
		}
		else if (*p == '"')
		{
			p++;
			p += strcspn (p, "\"");
			if (!*p)
				return 0;
			p++;
		}
		else
			p += strcspn (p, RTL_ROW_SPACE);
	}
	return 1;
}

int RTL_ImportLights (char *text, rtlight_t *out, int maxlights, rtworld_t *world)
{
	int	n = 0, valid = 0, overflow = 0, line = 0;
	int	inblock = 0;

	world->badrows = world->firstbad = 0;
	/* A UTF-8 signature belongs to the file, not the first coordinate. */
	if (!strncmp (text, "\xEF\xBB\xBF", 3))
		text += 3;

	while (*text)
	{
		char	*row = text;
		rtlight_t l = {0};
		int	status;

		text += strcspn (text, "\r\n");
		if (*text == '\r')
			*text++ = 0;
		if (*text == '\n')
			*text++ = 0;
		line++;
		status = RTL_PrepareFileRow (row, &inblock) ? RTL_FileLight (row, &l) : 0;
		if (!status)
		{
			row += strspn (row, RTL_ROW_SPACE);
			if (*row)
			{
				if (!world->badrows)
					world->firstbad = line;
				world->badrows++;
			}
			continue;
		}
		valid = 1;
		if (status < 0)
			continue;
		l.entnum = line;
		if (n < maxlights)
			out[n++] = l;
		else
			overflow++;
	}
	if (valid)
	{
		world->numlights = n;
		world->overflow = overflow;
	}
	return valid;
}

static void RTL_ResetWorld (rtworld_t *world)
{
	memset (world, 0, sizeof(*world));
	world->sun_dir[2] = -1.0f;	/* tyrlite and ericw: 0 -90 0, straight down */
	world->sun_color[0] = world->sun_color[1] = world->sun_color[2] = 1.0f;
	world->minlight_color[0] = world->minlight_color[1] = world->minlight_color[2] = 1.0f;
}

int RTL_ParseEntities (const char *ents, int litcolors,
		       rtlight_t *out, int maxlights, rtworld_t *world)
{
	static char	tok[RTL_TOKEN];
	rtl_name_t switchnames[RTL_MAX_STYLE + 1];
	float		world_anglescale = RTL_SCALECOS, sun_anglescale = -1.0f;
	int		n = 0, i, j, nswitch = 0, modern = 0;

	RTL_ResetWorld (world);

	if (ents && !strncmp (ents, "\xEF\xBB\xBF", 3))
		ents += 3;

	/* Pass 1: every entity, in lump order. */
	while (ents && n < RTL_MAX_ENTITIES)
	{
		rtl_ent_t	*e = &rtl_ents[n];
		int entity_modern = 0;

		ents = RTL_Token (ents, tok, NULL);
		if (!ents || strcmp (tok, "{"))
			break;
		ents = RTL_ReadEntity (ents, e, n == 0, world, &world_anglescale, &entity_modern);
		if (!ents)
		{
			/* Only worldspawn writes global settings while being read. */
			if (!n)
			{
				RTL_ResetWorld (world);
				world_anglescale = RTL_SCALECOS;
			}
			break;
		}
		modern |= entity_modern;
		e->islight = !strncmp (e->classname, "light", 5);
		if (e->shadow && e->submodel)
		{
			unsigned char *bits = &world->casters[e->submodel >> 3];
			unsigned char mask = (unsigned char)(1 << (e->submodel & 7));

			if (!(*bits & mask))
			{
				*bits |= mask;
				world->numcasters++;
			}
		}
		n++;
	}
	world->numentities = n;
	/* A full table followed only by whitespace or comments is complete. */
	if (n == RTL_MAX_ENTITIES && RTL_Token (ents, tok, NULL) && !strcmp (tok, "{"))
		world->flags |= RTW_TRUNCATED;
	if (modern)
		world->flags |= RTW_MODERN;

	/* Intensity, which needs the dialect, so after the whole lump; then
	 * LightStyleForTargetname, in entity order. */
	for (i = 0; i < n; i++)
	{
		rtl_ent_t	*e = &rtl_ents[i];

		if (i == 0 && !strcmp (e->classname, "worldspawn"))
		{
			/* jsh2color and ericw-tools read worldspawn "light" as minlight */
			if (e->haslight && world->minlight == 0.0f)
				world->minlight = e->light;
		}
		if (!e->islight)
			continue;
		if (!e->haslight)
		{
			if (e->hasulight)
				e->light = e->ulight;
			else if (e->hasplight && !modern)
				e->light = e->plight;
		}
		if (e->light == 0.0f)
			e->light = RTL_DEFAULT_LIGHT;
		if (e->targetname.len && !e->style)
		{
			for (j = 0; j < nswitch; j++)
				if (RTL_NameEqual (switchnames[j], e->targetname))
					break;
			if (j == nswitch && RTL_FIRST_SWITCH_STYLE + nswitch <= RTL_MAX_STYLE)
				switchnames[nswitch++] = e->targetname;
			if (j < nswitch)
				e->style = RTL_FIRST_SWITCH_STYLE + j;
			else
				world->flags |= RTW_STYLE_OVERFLOW;
		}
	}

	/* Pass 2: match targets in entity order, then emit each light. */
	world->numlights = 0;
	for (i = 0; i < n; i++)
	{
		rtl_ent_t	*e = &rtl_ents[i];
		rtlight_t	*l;
		float		half, dir[3] = {0, 0, 0};
		int		aimed = 0;

		/* MatchTargets propagates styles through non-lights too. Reuse
		 * the first match for aiming, even when its style is zero. */
		j = n;
		if (e->target.len)
		{
			for (j = 0; j < n; j++)
				if (RTL_NameEqual (rtl_ents[j].targetname, e->target))
					break;
			if (j < n && rtl_ents[j].style)
				e->style = rtl_ents[j].style;
		}
		if (!e->islight)
			continue;
		if (e->surface)
		{
			world->flags |= RTW_EXTRAS;	/* a template, not a point light */
			continue;
		}

		/* Aim: toward a matched target, else along mangle. */
		if (j < n)
			aimed = RTL_TargetDir (e->origin, rtl_ents[j].origin, dir);
		if (!aimed && e->hasmangle)
		{
			RTL_MangleDir (e->mangle, dir);
			aimed = 1;
		}

		if (modern && e->sun)
		{
			/* ericw-tools' _sun light: a sun, not a point light.  The
			 * first one is the map's sun unless worldspawn named one. */
			world->numsuns++;
			if (world->sunlight == 0.0f)
			{
				world->sunlight = e->light;
				if (aimed)
					memcpy (world->sun_dir, dir, sizeof(dir));
				if (e->hascolor)
				{
					memcpy (world->sun_color, e->color, sizeof(e->color));
					RTL_ColorScale (world->sun_color);
				}
				sun_anglescale = e->anglescale;
			}
			continue;
		}

		if (world->numlights >= maxlights)
		{
			world->overflow++;
			continue;
		}
		l = &out[world->numlights++];
		memset (l, 0, sizeof(*l));
		memcpy (l->origin, e->origin, sizeof(l->origin));
		l->light = e->light;
		l->style = e->style;
		l->entnum = i;
		RTL_Copy (l->classname, e->classname);
		l->anglescale = RTL_Clamp01 (e->anglescale >= 0.0f ? e->anglescale : world_anglescale);
		if (e->light < 0.0f)
			l->flags |= RTL_DARK;
		if (e->pflags & RTL_PFLAGS_NOSHADOW)
			l->flags |= RTL_NOSHADOW;
		if (e->hascorona)
			l->corona = e->corona > 0.0f ? e->corona : 0.0f;
		else if (e->pflags & RTL_PFLAGS_CORONA)
			l->corona = 1.0f;
		else
			l->corona = RTL_CoronaClass (e->classname) ? RTL_CORONA_SOURCE : 0.0f;
		l->coronasize = (e->hascoronasize && e->coronasize > 0.0f) ? e->coronasize : RTL_CORONA_SIZE;

		l->formula = RTL_FORMULA_LINEAR;
		l->atten = 1.0f;
		if (modern)
		{
			if (e->delay == RTL_FORMULA_INVERSE || e->delay == RTL_FORMULA_INVERSE2 ||
			    e->delay == RTL_FORMULA_NONE || e->delay == RTL_FORMULA_INVERSE2B)
				l->formula = e->delay;
			if (e->wait > 0.0f)
				l->atten = e->wait;
			if (l->formula == RTL_FORMULA_LINEAR && e->falloff > 0.0f)
				l->atten = fabsf (e->light) / e->falloff;
		}
		l->radius = RTL_Reach (l->light, l->formula, l->atten);

		l->color[0] = l->color[1] = l->color[2] = 1.0f;
		if (e->hascolor)
		{
			memcpy (l->color, e->color, sizeof(l->color));
			RTL_ColorScale (l->color);
			l->flags |= RTL_COLORED;
		}
		else if (litcolors && RTL_TorchClass (e->classname))
		{
			l->color[0] = 1.0f;
			l->color[1] = 128.0f / 255.0f;
			l->color[2] = 64.0f / 255.0f;
			l->flags |= RTL_TORCHCOLOR;
		}

		if (aimed)
		{
			memcpy (l->spotdir, dir, sizeof(dir));
			half = e->angle ? e->angle * 0.5f : RTL_SPOT_DEFAULT_HALF;
			l->spotcos = (float)cos (half * (M_PI / 180.0));
			l->flags |= RTL_SPOT;
		}
	}
	world->sun_anglescale = RTL_Clamp01 (sun_anglescale >= 0.0f ? sun_anglescale : world_anglescale);
	if (world->sunlight != 0.0f)
		world->flags |= RTW_SUN;
	if (world->minlight != 0.0f)
		world->flags |= RTW_MINLIGHT;
	return world->numlights;
}

/* ltface.c's SingleLightFace for one sample point, with tyrlite's falloffs
 * (utils/jsh2color/ltface.c scaledLight) and the ray always clear: the
 * shadow half is slice 3's job. */
float RTL_Contribution (const rtlight_t *l, const float p[3], const float n[3])
{
	float	d[3], dist, inv, cosang, add, x;

	d[0] = l->origin[0] - p[0];
	d[1] = l->origin[1] - p[1];
	d[2] = l->origin[2] - p[2];
	/* behind the surface, or on it */
	if (d[0] * n[0] + d[1] * n[1] + d[2] * n[2] <= 0.0f)
		return 0.0f;
	dist = sqrtf (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	if (dist >= l->radius)
		return 0.0f;
	inv = 1.0f / dist;
	if (l->flags & RTL_SPOT)
	{
		/* light -> point is -d */
		float c = -(l->spotdir[0] * d[0] + l->spotdir[1] * d[1] + l->spotdir[2] * d[2]) * inv;
		if (c < l->spotcos)
			return 0.0f;
	}
	cosang = (d[0] * n[0] + d[1] * n[1] + d[2] * n[2]) * inv;
	x = dist * l->atten;
	switch (l->formula)
	{
	case RTL_FORMULA_INVERSE:
		add = l->light * 128.0f / x;
		break;
	case RTL_FORMULA_INVERSE2:
		add = l->light * 16384.0f / (x * x);
		break;
	case RTL_FORMULA_INVERSE2B:
		add = l->light * 16384.0f / ((x + 128.0f) * (x + 128.0f));
		break;
	case RTL_FORMULA_NONE:
		add = l->light;
		break;
	default:
		if (l->light >= 0.0f)
			add = l->light - x;
		else
			add = l->light + x;
		break;
	}
	return add * ((1.0f - l->anglescale) + l->anglescale * cosang);
}

int RTL_BrushCasts (const rtworld_t *world, const char *name)
{
	int	n = RTL_Submodel (name);

	if (!n)
		return 0;
	return (world->casters[n >> 3] >> (n & 7)) & 1;
}
