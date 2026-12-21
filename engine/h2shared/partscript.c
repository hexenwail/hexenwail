/* partscript.c -- FTEQW and DarkPlaces scripted particle effects (#1304 R1)
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * Keyword semantics, the spawn modes, the trail walk and the per-frame step
 * are adapted from FTEQW's engine/client/p_script.c (GPL-2.0-or-later,
 * https://github.com/fte-team/fteqw, read at f937b9d88f71), whose header
 * carries the Id Software copyright above.  The parser is new: FTEQW feeds
 * r_part blocks through its console buffer, this reads a file buffer with a
 * hard bound on every read.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "partscript.h"

#ifndef M_PI
#define M_PI	3.14159265358979323846
#endif

/* ================================================================== */
/* Small helpers                                                       */
/* ================================================================== */

static int PS_LowerChar (int c)
{
	return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static int PS_NameEq (const char *a, const char *b)
{
	while (*a && *b)
	{
		if (PS_LowerChar ((unsigned char) *a) != PS_LowerChar ((unsigned char) *b))
			return 0;
		a++;
		b++;
	}
	return *a == *b;
}

static void PS_CopyName (char *dst, size_t size, const char *src)
{
	size_t	i;

	for (i = 0; i + 1 < size && src[i]; i++)
		dst[i] = src[i];
	dst[i] = 0;
}

static float PS_Atof (const char *s)
{
	double	v = strtod (s, NULL);

	/* a config can say 1e40 or nan; neither belongs in a particle */
	if (v != v)
		return 0.0f;
	if (v > 1e9)
		return 1e9f;
	if (v < -1e9)
		return -1e9f;
	return (float) v;
}

static int PS_Atoi (const char *s)
{
	long	v = strtol (s, NULL, 0);

	if (v > 1000000000L)
		return 1000000000;
	if (v < -1000000000L)
		return -1000000000;
	return (int) v;
}

static float PS_VecNormalize (float v[3])
{
	float	len = sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);

	if (len > 0.0f)
	{
		float	il = 1.0f / len;
		v[0] *= il;
		v[1] *= il;
		v[2] *= il;
	}
	return len;
}

static void PS_Cross (const float a[3], const float b[3], float out[3])
{
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}

/* mathlib's PerpendicularVector: project the smallest axis out of src */
static void PS_Perpendicular (float dst[3], const float src[3])
{
	int	pos = 0, i;
	float	minelem = 1.0f, d;
	float	tempvec[3] = { 0, 0, 0 };

	for (i = 0; i < 3; i++)
	{
		if (fabsf (src[i]) < minelem)
		{
			pos = i;
			minelem = fabsf (src[i]);
		}
	}
	tempvec[pos] = 1.0f;
	d = tempvec[0] * src[0] + tempvec[1] * src[1] + tempvec[2] * src[2];
	for (i = 0; i < 3; i++)
		dst[i] = tempvec[i] - d * src[i];
	PS_VecNormalize (dst);
}

/* FTEQW's VectorVectors: right and up for a forward vector */
static void PS_VectorVectors (const float forward[3], float right[3], float up[3])
{
	float	d;

	right[0] = forward[2];
	right[1] = -forward[0];
	right[2] = forward[1];
	d = forward[0] * right[0] + forward[1] * right[1] + forward[2] * right[2];
	right[0] -= d * forward[0];
	right[1] -= d * forward[1];
	right[2] -= d * forward[2];
	PS_VecNormalize (right);
	PS_Cross (right, forward, up);
}

/* ------------------------------------------------------------------ */
/* Random numbers: our own, so a scripted effect never moves the       */
/* built-in effects' rand () sequence, and the tests can seed it.      */
/* ------------------------------------------------------------------ */

static unsigned int PS_Rand (ps_state_t *st)
{
	unsigned int	x = st->rng;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	st->rng = x ? x : 0x9e3779b9u;
	return st->rng;
}

static float PS_Frandom (ps_state_t *st)	/* 0 .. 1 */
{
	return (PS_Rand (st) >> 8) * (1.0f / 16777215.0f);
}

static float PS_Crandom (ps_state_t *st)	/* -1 .. 1 */
{
	return PS_Frandom (st) * 2.0f - 1.0f;
}

static float PS_Hrandom (ps_state_t *st)	/* -0.5 .. 0.5 */
{
	return PS_Frandom (st) - 0.5f;
}

static int PS_RandMod (ps_state_t *st, int n)
{
	return (n > 0) ? (int) (PS_Rand (st) % (unsigned int) n) : 0;
}

/* ================================================================== */
/* Parser                                                              */
/* ================================================================== */

typedef struct
{
	const char	*p, *end;
	int		line;
	/* one statement held back, for an r_part with no block after it */
	int		pushed;
	int		pushed_ntok, pushed_line;
	char		pushed_tok[PS_MAX_TOKENS][PS_TOKEN_LEN];
} ps_reader_t;

typedef struct
{
	ps_config_t	*cfg;
	ps_warn_fn	warn;
	void		*ctx;
	int		line;
	char		name[PS_NAME_LEN];
} ps_parse_t;

static void PS_Warn (ps_parse_t *ps, const char *fmt, const char *a, const char *b)
{
	char	msg[256];

	if (!ps->warn)
		return;
	snprintf (msg, sizeof(msg), fmt, a ? a : "", b ? b : "");
	ps->warn (ps->ctx, ps->line, msg);
}

/* Read one statement: the words up to a newline, a ';' or a brace.  A '{'
 * or '}' outside quotes is a statement of its own, so `r_part x {` and
 * `{ count 1 }` both read as FTEQW's one-statement-per-line form.  Returns
 * the number of words, or -1 once the buffer is used up.  Every read checks
 * r->end first; a word is cut at PS_TOKEN_LEN - 1 characters and a statement
 * at PS_MAX_TOKENS words, the rest skipped. */
static int PS_ReadStatement (ps_reader_t *r, char tok[PS_MAX_TOKENS][PS_TOKEN_LEN], int *line)
{
	int	ntok = 0;

	if (r->pushed)
	{
		int	i;

		r->pushed = 0;
		for (i = 0; i < r->pushed_ntok; i++)
			memcpy (tok[i], r->pushed_tok[i], PS_TOKEN_LEN);
		*line = r->pushed_line;
		return r->pushed_ntok;
	}

	*line = r->line;
	for (;;)
	{
		int	c;

		if (r->p >= r->end)
			return ntok ? ntok : -1;
		c = (unsigned char) *r->p;

		if (c == '\n')
		{
			r->p++;
			r->line++;
			if (ntok)
				return ntok;
			*line = r->line;
			continue;
		}
		if (c == ';')
		{
			r->p++;
			if (ntok)
				return ntok;
			continue;
		}
		if (c <= ' ' || c == 127)
		{
			r->p++;
			continue;
		}
		if (c == '/' && r->p + 1 < r->end && r->p[1] == '/')
		{
			while (r->p < r->end && *r->p != '\n')
				r->p++;
			continue;
		}
		if (c == '/' && r->p + 1 < r->end && r->p[1] == '*')
		{
			r->p += 2;
			while (r->p < r->end && !(*r->p == '*' && r->p + 1 < r->end && r->p[1] == '/'))
			{
				if (*r->p == '\n')
					r->line++;
				r->p++;
			}
			if (r->end - r->p >= 2)
				r->p += 2;
			else
				r->p = r->end;
			continue;
		}
		if (c == '{' || c == '}')
		{
			if (ntok)
				return ntok;	/* the brace starts the next statement */
			tok[0][0] = (char) c;
			tok[0][1] = 0;
			r->p++;
			return 1;
		}

		/* a word, quoted or bare */
		{
			char	*out = (ntok < PS_MAX_TOKENS) ? tok[ntok] : NULL;
			int	n = 0;

			if (c == '"')
			{
				r->p++;
				while (r->p < r->end && *r->p != '"' && *r->p != '\n')
				{
					if (out && n < PS_TOKEN_LEN - 1)
						out[n++] = *r->p;
					r->p++;
				}
				if (r->p < r->end && *r->p == '"')
					r->p++;
			}
			else
			{
				while (r->p < r->end)
				{
					c = (unsigned char) *r->p;
					if (c <= ' ' || c == 127 || c == ';' || c == '{' || c == '}' || c == '"')
						break;
					if (c == '/' && r->p + 1 < r->end && (r->p[1] == '/' || r->p[1] == '*'))
						break;
					if (out && n < PS_TOKEN_LEN - 1)
						out[n++] = (char) c;
					r->p++;
				}
			}
			if (out)
			{
				out[n] = 0;
				ntok++;
			}
		}
	}
}

static void PS_PushBack (ps_reader_t *r, char tok[PS_MAX_TOKENS][PS_TOKEN_LEN], int ntok, int line)
{
	int	i;

	for (i = 0; i < ntok; i++)
		memcpy (r->pushed_tok[i], tok[i], PS_TOKEN_LEN);
	r->pushed_ntok = ntok;
	r->pushed_line = line;
	r->pushed = 1;
}

/* FTEQW P_ResetToDefaults: everything zero bar these */
static void PS_ResetEffect (ps_effect_t *e, const char *name)
{
	memset (e, 0, sizeof(*e));
	PS_CopyName (e->name, sizeof(e->name), name);
	e->alpha = 1.0f;
	e->alphachange = 1.0f;
	e->colorindex = -1;
	e->rotationstartmin = (float) -M_PI;
	e->rotationstartrand = (float) M_PI - e->rotationstartmin;
	e->spawnchance = 1.0f;
	e->stretch = 0.05f;
	e->randsmax = 1;
	e->s2 = 1.0f;
	e->t2 = 1.0f;
	e->assoc = -1;
	e->first = -1;
	e->texture = -1;
}

/* Unload name's '+' chain, as FTEQW does when name is defined again. */
static void PS_DropChain (ps_config_t *cfg, ps_effect_t *e)
{
	int	depth, a = e->assoc;

	for (depth = 0; depth < PS_MAX_EFFECTS && a >= 0 && a < cfg->numeffects; depth++)
	{
		ps_effect_t	*c = &cfg->effects[a];

		if (!(c->flags & PS_F_CHAINLINK) || !(c->flags & PS_F_LOADED))
			break;
		c->flags &= ~PS_F_LOADED;
		a = c->assoc;
	}
}

static int PS_FindLinear (const ps_config_t *cfg, const char *name)
{
	int	i;

	for (i = 0; i < cfg->numeffects; i++)
	{
		const ps_effect_t	*e = &cfg->effects[i];

		if ((e->flags & PS_F_LOADED) && !(e->flags & PS_F_CHAINLINK) && PS_NameEq (e->name, name))
			return i;
	}
	return -1;
}

static int PS_NewEffect (ps_config_t *cfg)
{
	int	i;

	/* reuse a slot a redefinition left unreachable before growing */
	for (i = 0; i < cfg->numeffects; i++)
		if (!(cfg->effects[i].flags & PS_F_LOADED))
			return i;
	if (cfg->numeffects >= PS_MAX_EFFECTS)
		return -1;
	return cfg->numeffects++;
}

/* The effect a block named `name` fills in, or -1 to skip the block. */
static int PS_BeginEffect (ps_parse_t *ps, const char *name)
{
	ps_config_t	*cfg = ps->cfg;
	int		idx;

	if (name[0] == '+')
	{
		int	base = PS_FindLinear (cfg, name + 1);

		if (base >= 0)
		{
			int	last = base, depth;
			ps_effect_t	*e;

			for (depth = 0; depth < PS_MAX_EFFECTS; depth++)
			{
				int	a = cfg->effects[last].assoc;

				if (a < 0 || a >= cfg->numeffects ||
				    (cfg->effects[a].flags & (PS_F_CHAINLINK | PS_F_LOADED)) != (PS_F_CHAINLINK | PS_F_LOADED))
					break;
				last = a;
			}
			idx = PS_NewEffect (cfg);
			if (idx < 0)
				return -1;
			e = &cfg->effects[idx];
			PS_ResetEffect (e, name);	/* keeps the '+', so PS_Find skips it */
			e->flags = PS_F_LOADED | PS_F_CHAINLINK;
			if (cfg->effects[last].assocname[0] || cfg->effects[last].assoc >= 0)
				PS_Warn (ps, "%s: '+' chain replaces an assoc", name + 1, NULL);
			cfg->effects[last].assocname[0] = 0;
			cfg->effects[last].assoc = idx;
			return idx;
		}
		name++;		/* FTEQW: '+x' with no x defines x */
	}

	idx = PS_FindLinear (cfg, name);
	if (idx >= 0)
		PS_DropChain (cfg, &cfg->effects[idx]);
	else
	{
		idx = PS_NewEffect (cfg);
		if (idx < 0)
			return -1;
	}
	PS_ResetEffect (&cfg->effects[idx], name);
	cfg->effects[idx].flags = PS_F_LOADED;
	return idx;
}

static void PS_PaletteRGB (const ps_config_t *cfg, int index, float rgb[3])
{
	int	c = (index & 0xff) * 3;

	if (cfg->palette)
	{
		rgb[0] = cfg->palette[c + 0] * (1.0f / 255.0f);
		rgb[1] = cfg->palette[c + 1] * (1.0f / 255.0f);
		rgb[2] = cfg->palette[c + 2] * (1.0f / 255.0f);
	}
	else
		rgb[0] = rgb[1] = rgb[2] = (index & 0xff) * (1.0f / 255.0f);
}

/* FTEQW keywords this file knows but does not implement.  Counted apart
 * from typos so a config author can tell "not here" from "not anywhere". */
static const char *const ps_ignored_keywords[] =
{
	"if", "shader", "linear_texture", "rainfrequency", "flurry",
	"inwater", "model", "sound",
	"stains", "placeholder", "clippeddecal", "spawntime", "cliptype",
	"clipcount", "clipbounce", "bounce", "emit", "emitinterval",
	"emitintervalrand", "emitstart", "viewspace", "perframe",
	"averageout", "nostate", "nospreadfirst", "nospreadlast",
	"lightradius", "lightradiusfade", "lightrgb", "lightrgbfade",
	"lightcorona", "lighttime", "lightshadows", "lightcubemap",
	"lightstyle", "lightscales", "spawnstain", "alphachange",
	"diesubrand", "spawnparam1", "spawnparam2", "up", "isbeam",
	"areaspread", "areaspreadvert", "offsetspread", "offsetspreadvert",
	NULL
};

/* Fill in one keyword.  tok[0] is the keyword; argc counts every word. */
static void PS_Keyword (ps_parse_t *ps, ps_effect_t *e, char tok[PS_MAX_TOKENS][PS_TOKEN_LEN], int argc,
			int *settype, int *setalphadelta, int *setbeamlen)
{
	const char	*var = tok[0];
	const char	*value = (argc > 1) ? tok[1] : "";
	int		i;

	/* FTEQW's Cmd_Argv returns "" past the last word; so do we */
	for (i = argc; i < PS_MAX_TOKENS; i++)
		tok[i][0] = 0;

#define ARG(n)	(tok[(n)])
#define ARGF(n)	PS_Atof (tok[(n)])

	if (!strcmp (var, "texture") || !strcmp (var, "nearest_texture") || !strcmp (var, "nearesttexture"))
	{
		PS_CopyName (e->texname, sizeof(e->texname), value);
		e->nearest = !strncmp (var, "nearest", 7);
	}
	else if (!strcmp (var, "tcoords"))
	{
		float	tscale = ARGF (5);

		if (tscale <= 0)
			tscale = 1;
		e->s1 = ARGF (1) / tscale;
		e->t1 = ARGF (2) / tscale;
		e->s2 = ARGF (3) / tscale;
		e->t2 = ARGF (4) / tscale;
		e->randsmax = PS_Atoi (ARG (6));
		if (argc > 7)
		{
			e->texsstride = ARGF (7);
			/* h2part.cfg uses 64 pixels in a 256-pixel atlas. */
			if (fabsf (e->texsstride) > 1)
				e->texsstride /= tscale;
		}
		else
			e->texsstride = 1 / tscale;
		if (e->randsmax < 1 || e->texsstride == 0)
			e->randsmax = 1;
		if (e->randsmax > 4096)
			e->randsmax = 4096;
	}
	else if (!strcmp (var, "atlas"))
	{
		int	dims = (int) ARGF (1), first = PS_Atoi (ARG (2)), last = PS_Atoi (ARG (3));

		if (dims < 1)
			dims = 1;
		if (dims > 4096)
			dims = 4096;
		if (first < 0)
			first = 0;
		if (first >= dims * dims)
			first = dims * dims - 1;
		if (last > (first / dims) * dims + dims - 1)
		{
			last = (first / dims) * dims + dims - 1;
			PS_Warn (ps, "%s: atlas run wraps across a row", e->name, NULL);
		}
		if (last < first)
			last = first;
		e->s1 = 1.0f / dims * (first % dims);
		e->s2 = 1.0f / dims * (1 + (first % dims));
		e->t1 = 1.0f / dims * (first / dims);
		e->t2 = 1.0f / dims * (1 + (first / dims));
		e->randsmax = last - first + 1;
		e->texsstride = e->s2 - e->s1;
	}
	else if (!strcmp (var, "rotation"))
	{
		e->rotationstartmin = ARGF (1) * (float) M_PI / 180;
		e->rotationstartrand = (argc > 2) ? ARGF (2) * (float) M_PI / 180 - e->rotationstartmin : 0;
		e->rotationmin = ARGF (3) * (float) M_PI / 180;
		e->rotationrand = (argc > 4) ? ARGF (4) * (float) M_PI / 180 - e->rotationmin : 0;
	}
	else if (!strcmp (var, "rotationstart"))
	{
		e->rotationstartmin = ARGF (1) * (float) M_PI / 180;
		e->rotationstartrand = (argc > 2) ? ARGF (2) * (float) M_PI / 180 - e->rotationstartmin : 0;
	}
	else if (!strcmp (var, "rotationspeed"))
	{
		e->rotationmin = ARGF (1) * (float) M_PI / 180;
		e->rotationrand = (argc > 2) ? ARGF (2) * (float) M_PI / 180 - e->rotationmin : 0;
	}
	else if (!strcmp (var, "beamtexstep"))
	{
		float	step = ARGF (1);

		e->rotationstartmin = (step != 0) ? 1 / step : 0;
		e->rotationstartrand = 0;
		*setbeamlen = 1;
	}
	else if (!strcmp (var, "beamtexspeed"))
		e->rotationmin = ARGF (1);
	else if (!strcmp (var, "scale"))
	{
		e->scale = ARGF (1);
		if (argc > 2)
			e->scalerand = ARGF (2) - e->scale;
	}
	else if (!strcmp (var, "scalerand"))
		e->scalerand = ARGF (1);
	else if (!strcmp (var, "scalefactor"))
		e->scalefactor = ARGF (1);
	else if (!strcmp (var, "scaledelta"))
		e->scaledelta = ARGF (1);
	else if (!strcmp (var, "stretchfactor"))
	{
		e->stretch = ARGF (1);
		e->minstretch = (argc > 2) ? ARGF (2) : 0;
	}
	else if (!strcmp (var, "step"))
	{
		float	s = ARGF (1);

		e->countspacing = s;
		e->count = (s != 0) ? 1 / s : 0;
		if (argc > 2)
		{
			float	r = ARGF (2);
			e->countrand = (r != 0) ? 1 / r : 0;
		}
		if (argc > 3)
			e->countextra = ARGF (3);
	}
	else if (!strcmp (var, "count"))
	{
		e->countspacing = 0;
		e->count = ARGF (1);
		if (argc > 2)
			e->countrand = ARGF (2);
		if (argc > 3)
			e->countextra = ARGF (3);
	}
	else if (!strcmp (var, "alpha"))
	{
		e->alpha = ARGF (1);
		if (argc > 2)
			e->alpharand = ARGF (2) - e->alpha;
		if (argc > 3)
		{
			e->alphachange = ARGF (3);
			*setalphadelta = 1;
		}
	}
	else if (!strcmp (var, "alpharand"))
		e->alpharand = ARGF (1);
	else if (!strcmp (var, "alphadelta"))
	{
		e->alphachange = ARGF (1);
		*setalphadelta = 1;
	}
	else if (!strcmp (var, "die"))
	{
		e->die = ARGF (1);
		if (argc > 2)
		{
			float	mn = e->die, mx = ARGF (2);

			if (mn > mx)
			{
				mn = mx;
				mx = e->die;
			}
			e->die = mx;
			e->randdie = mx - mn;
		}
	}
	else if (!strcmp (var, "randomvel"))
	{
		e->velbias[0] = e->velbias[1] = 0;
		e->velwrand[0] = e->velwrand[1] = ARGF (1);
		if (argc > 3)
		{
			e->velbias[2] = ARGF (2);
			e->velwrand[2] = ARGF (3);
			e->velwrand[2] -= e->velbias[2];
			e->velwrand[2] /= 2;
			e->velbias[2] += e->velwrand[2];
		}
		else if (argc > 2)
		{
			e->velwrand[2] = ARGF (2);
			e->velbias[2] = 0;
		}
		else
		{
			e->velwrand[2] = e->velwrand[0];
			e->velbias[2] = 0;
		}
	}
	else if (!strcmp (var, "veladd"))
	{
		e->veladd = ARGF (1);
		e->randomveladd = (argc > 2) ? ARGF (2) - e->veladd : 0;
	}
	else if (!strcmp (var, "orgadd"))
	{
		e->orgadd = ARGF (1);
		e->randomorgadd = (argc > 2) ? ARGF (2) - e->orgadd : 0;
	}
	else if (!strcmp (var, "orgbias"))
	{
		e->orgbias[0] = ARGF (1);
		e->orgbias[1] = ARGF (2);
		e->orgbias[2] = ARGF (3);
	}
	else if (!strcmp (var, "velbias"))
	{
		e->velbias[0] = ARGF (1);
		e->velbias[1] = ARGF (2);
		e->velbias[2] = ARGF (3);
	}
	else if (!strcmp (var, "orgwrand"))
	{
		e->orgwrand[0] = ARGF (1);
		e->orgwrand[1] = ARGF (2);
		e->orgwrand[2] = ARGF (3);
	}
	else if (!strcmp (var, "velwrand"))
	{
		e->velwrand[0] = ARGF (1);
		e->velwrand[1] = ARGF (2);
		e->velwrand[2] = ARGF (3);
	}
	else if (!strcmp (var, "friction"))
	{
		e->friction[0] = e->friction[1] = e->friction[2] = ARGF (1);
		if (argc > 3)
		{
			e->friction[2] = ARGF (3);
			e->friction[1] = ARGF (2);
		}
		else if (argc > 2)
			e->friction[2] = ARGF (2);
	}
	else if (!strcmp (var, "gravity"))
		e->gravity = ARGF (1);
	else if (!strcmp (var, "underwater"))
		e->flags |= PS_F_UNDERWATER;
	else if (!strcmp (var, "notunderwater"))
		e->flags |= PS_F_OVERWATER;
	else if (!strcmp (var, "assoc"))
	{
		PS_CopyName (e->assocname, sizeof(e->assocname), value);
		e->assoc = -1;
	}
	else if (!strcmp (var, "colorindex"))
	{
		if (argc > 2)
			e->colorrand = PS_Atoi (ARG (2));
		e->colorindex = PS_Atoi (value);
		if (e->colorindex > 511)
			e->colorindex = 511;
		if (e->colorrand < 0)
			e->colorrand = 0;
	}
	else if (!strcmp (var, "colorrand"))
		e->colorrand = (PS_Atoi (value) > 0) ? PS_Atoi (value) : 0;
	else if (!strcmp (var, "citracer"))
		e->flags |= PS_F_CITRACER;
	else if (!strcmp (var, "red"))
		e->rgb[0] = ARGF (1) / 255;
	else if (!strcmp (var, "green"))
		e->rgb[1] = ARGF (1) / 255;
	else if (!strcmp (var, "blue"))
		e->rgb[2] = ARGF (1) / 255;
	else if (!strcmp (var, "rgb") || !strcmp (var, "rgbf"))
	{
		float	k = (var[3] == 'f') ? 1.0f : 1.0f / 255;

		e->rgb[0] = e->rgb[1] = e->rgb[2] = ARGF (1) * k;
		if (argc > 3)
		{
			e->rgb[1] = ARGF (2) * k;
			e->rgb[2] = ARGF (3) * k;
		}
	}
	else if (!strcmp (var, "reddelta") || !strcmp (var, "greendelta") || !strcmp (var, "bluedelta"))
	{
		e->rgbchange[var[0] == 'r' ? 0 : var[0] == 'g' ? 1 : 2] = ARGF (1) / 255;
		if (!e->rgbchangetime)
			e->rgbchangetime = e->die;
	}
	else if (!strcmp (var, "rgbdelta") || !strcmp (var, "rgbdeltaf"))
	{
		float	k = (var[8] == 'f') ? 1.0f : 1.0f / 255;

		e->rgbchange[0] = e->rgbchange[1] = e->rgbchange[2] = ARGF (1) * k;
		if (argc > 3)
		{
			e->rgbchange[1] = ARGF (2) * k;
			e->rgbchange[2] = ARGF (3) * k;
		}
		if (!e->rgbchangetime)
			e->rgbchangetime = e->die;
	}
	else if (!strcmp (var, "rgbdeltatime"))
		e->rgbchangetime = ARGF (1);
	else if (!strcmp (var, "redrand"))
		e->rgbrand[0] = ARGF (1) / 255;
	else if (!strcmp (var, "greenrand"))
		e->rgbrand[1] = ARGF (1) / 255;
	else if (!strcmp (var, "bluerand"))
		e->rgbrand[2] = ARGF (1) / 255;
	else if (!strcmp (var, "rgbrand") || !strcmp (var, "rgbrandf"))
	{
		float	k = (var[7] == 'f') ? 1.0f : 1.0f / 255;

		e->rgbrand[0] = e->rgbrand[1] = e->rgbrand[2] = ARGF (1) * k;
		if (argc > 3)
		{
			e->rgbrand[1] = ARGF (2) * k;
			e->rgbrand[2] = ARGF (3) * k;
		}
	}
	else if (!strcmp (var, "rgbrandsync"))
	{
		e->rgbrandsync[0] = e->rgbrandsync[1] = e->rgbrandsync[2] = ARGF (1);
		if (argc > 3)
		{
			e->rgbrandsync[1] = ARGF (2);
			e->rgbrandsync[2] = ARGF (3);
		}
	}
	else if (!strcmp (var, "redrandsync"))
		e->rgbrandsync[0] = ARGF (1);
	else if (!strcmp (var, "greenrandsync"))
		e->rgbrandsync[1] = ARGF (1);
	else if (!strcmp (var, "bluerandsync"))
		e->rgbrandsync[2] = ARGF (1);
	else if (!strcmp (var, "blend"))
	{
		e->premul = 0;
		if (!strcmp (value, "adda") || !strcmp (value, "add"))
			e->blend = PS_BLEND_ADDA;
		else if (!strcmp (value, "addc"))
			e->blend = PS_BLEND_ADDC;
		else if (!strcmp (value, "subtract"))
			e->blend = PS_BLEND_SUBTRACT;
		else if (!strcmp (value, "invmoda") || !strcmp (value, "invmod"))
			e->blend = PS_BLEND_INVMODA;
		else if (!strcmp (value, "invmodc"))
			e->blend = PS_BLEND_INVMODC;
		else if (!strcmp (value, "blendcolour") || !strcmp (value, "blendcolor"))
			e->blend = PS_BLEND_BLENDCOLOUR;
		else if (!strcmp (value, "blendalpha"))
			e->blend = PS_BLEND_BLEND;
		else if (!strcmp (value, "premul_subtract"))
		{
			e->premul = 1;
			e->blend = PS_BLEND_INVMODC;
		}
		else if (!strcmp (value, "premul_add"))
		{
			e->premul = 2;
			e->blend = PS_BLEND_PREMUL;
		}
		else if (!strcmp (value, "premul_blend") || !strcmp (value, "rtsmoke"))
		{
			/* rtsmoke is premul_blend lit by rtlights in FTEQW; unlit here */
			e->premul = 1;
			e->blend = PS_BLEND_PREMUL;
		}
		else
		{
			PS_Warn (ps, "%s: unknown blend '%s', using blendalpha", e->name, value);
			e->blend = PS_BLEND_BLEND;
		}
	}
	else if (!strcmp (var, "spawnmode"))
	{
		if (!strcmp (value, "circle"))
			e->spawnmode = PS_SPAWN_CIRCLE;
		else if (!strcmp (value, "ball"))
			e->spawnmode = PS_SPAWN_BALL;
		else if (!strcmp (value, "spiral"))
			e->spawnmode = PS_SPAWN_SPIRAL;
		else if (!strcmp (value, "tracer"))
			e->spawnmode = PS_SPAWN_TRACER;
		else if (!strcmp (value, "telebox"))
			e->spawnmode = PS_SPAWN_TELEBOX;
		else if (!strcmp (value, "lavasplash"))
			e->spawnmode = PS_SPAWN_LAVASPLASH;
		else if (!strcmp (value, "uniformcircle"))
			e->spawnmode = PS_SPAWN_UNICIRCLE;
		else if (!strcmp (value, "syncfield"))
		{
			e->spawnmode = PS_SPAWN_FIELD;
			e->spawnparam1 = 16;
			e->spawnparam2 = 0;
		}
		else if (!strcmp (value, "distball"))
			e->spawnmode = PS_SPAWN_DISTBALL;
		else if (!strcmp (value, "box"))
			e->spawnmode = PS_SPAWN_BOX;
		else
		{
			PS_Warn (ps, "%s: unknown spawnmode '%s', using box", e->name, value);
			e->spawnmode = PS_SPAWN_BOX;
		}
		if (argc > 2)
		{
			if (argc > 3)
				e->spawnparam2 = ARGF (3);
			e->spawnparam1 = ARGF (2);
		}
	}
	else if (!strcmp (var, "type"))
	{
		if (!strcmp (value, "beam") || !strcmp (value, "vbeam"))
			e->type = PS_TYPE_BEAM;
		else if (!strcmp (value, "spark") || !strcmp (value, "linespark"))
			e->type = PS_TYPE_SPARK;
		else if (!strcmp (value, "sparkfan") || !strcmp (value, "trianglefan"))
			e->type = PS_TYPE_SPARKFAN;
		else if (!strcmp (value, "texturedspark"))
			e->type = PS_TYPE_TEXTUREDSPARK;
		else if (!strcmp (value, "decal") || !strcmp (value, "cdecal") || !strcmp (value, "udecal"))
		{
			PS_Warn (ps, "%s: type %s is not drawn here", e->name, value);
			e->type = PS_TYPE_INVISIBLE;
		}
		else if (!strcmp (value, "normal"))
			e->type = PS_TYPE_NORMAL;
		else
		{
			PS_Warn (ps, "%s: unknown type '%s', using normal", e->name, value);
			e->type = PS_TYPE_NORMAL;
		}
		*settype = 1;
	}
	else if (!strcmp (var, "spawnorg"))
	{
		e->areaspreadvert = e->areaspread = ARGF (1);
		if (argc > 2)
			e->areaspreadvert = ARGF (2);
	}
	else if (!strcmp (var, "spawnvel"))
	{
		e->spawnvelvert = e->spawnvel = ARGF (1);
		if (argc > 2)
			e->spawnvelvert = ARGF (2);
	}
	else if (!strcmp (var, "spawnchance"))
		e->spawnchance = ARGF (1);
	else if (!strcmp (var, "rampmode"))
	{
		if (!strcmp (value, "none"))
			e->rampmode = PS_RAMP_NONE;
		else if (!strcmp (value, "nearest") || !strcmp (value, "absolute"))
			e->rampmode = PS_RAMP_NEAREST;
		else if (!strcmp (value, "lerp"))
			e->rampmode = PS_RAMP_LERP;
		else if (!strcmp (value, "delta"))
			e->rampmode = PS_RAMP_DELTA;
		else
		{
			PS_Warn (ps, "%s: unknown rampmode '%s', using delta", e->name, value);
			e->rampmode = PS_RAMP_DELTA;
		}
	}
	else if (!strcmp (var, "rampindexlist"))
	{
		for (i = 1; i < argc; i++)
		{
			int		cidx = PS_Atoi (ARG (i));
			ps_ramp_t	*r;

			if (e->nramp >= PS_MAX_RAMP)
			{
				PS_Warn (ps, "%s: more than 16 ramp entries, rest dropped", e->name, NULL);
				break;
			}
			r = &e->ramp[e->nramp++];
			r->alpha = (cidx > 255) ? 0.5f : 1.0f;
			PS_PaletteRGB (ps->cfg, cidx, r->rgb);
			r->scale = e->scale;
		}
	}
	else if (!strcmp (var, "rampindex"))
	{
		int		cidx = PS_Atoi (value);
		ps_ramp_t	*r;

		if (e->nramp >= PS_MAX_RAMP)
			PS_Warn (ps, "%s: more than 16 ramp entries, rest dropped", e->name, NULL);
		else
		{
			r = &e->ramp[e->nramp++];
			r->alpha = (cidx > 255) ? 0.5f : 1.0f;
			if (argc > 2)
				r->alpha *= ARGF (2);
			PS_PaletteRGB (ps->cfg, cidx, r->rgb);
			r->scale = (argc > 3) ? ARGF (3) : e->scale;
		}
	}
	else if (!strcmp (var, "ramp"))
	{
		ps_ramp_t	*r;

		if (e->nramp >= PS_MAX_RAMP)
			PS_Warn (ps, "%s: more than 16 ramp entries, rest dropped", e->name, NULL);
		else
		{
			r = &e->ramp[e->nramp++];
			r->rgb[0] = ARGF (1) / 255;
			if (argc > 3)
			{
				r->rgb[1] = ARGF (2) / 255;
				r->rgb[2] = ARGF (3) / 255;
				if (argc > 4)
				{
					r->alpha = ARGF (4);
					r->scale = (argc > 5) ? ARGF (5) : e->scaledelta;
				}
				else
				{
					r->alpha = e->alpha;
					r->scale = e->scaledelta;
				}
			}
			else
			{
				r->rgb[1] = r->rgb[2] = r->rgb[0];
				r->alpha = e->alpha;
				r->scale = e->scaledelta;
			}
		}
	}
	else
	{
		const char *const	*k;

		for (k = ps_ignored_keywords; *k; k++)
			if (!strcmp (var, *k))
				break;
		if (*k)
		{
			ps->cfg->ignored_keywords++;
			PS_Warn (ps, "%s: '%s' is not supported here, ignored", e->name, var);
		}
		else
		{
			ps->cfg->unknown_keywords++;
			PS_Warn (ps, "%s: unknown keyword '%s'", e->name, var);
		}
	}
#undef ARG
#undef ARGF
}

/* The tail of FTEQW's P_ParticleEffect_f and its FinishParticleType. */
static void PS_EndEffect (ps_effect_t *e, int settype, int setalphadelta, int setbeamlen)
{
	if (!settype)
	{
		if (e->type == PS_TYPE_NORMAL && !e->texname[0])
			e->type = e->scale ? PS_TYPE_SPARKFAN : PS_TYPE_SPARK;
	}

	/* the old (alphachange) form: lose alpha * alphachange over die */
	if (!setalphadelta)
		e->alphachange = (e->die > 0) ? (-e->alphachange / e->die) * e->alpha : 0;

	if (e->gravity || e->veladd || e->randomveladd || e->spawnvel || e->spawnvelvert ||
	    e->velwrand[0] || e->velwrand[1] || e->velwrand[2] ||
	    e->velbias[0] || e->velbias[1] || e->velbias[2])
		e->flags |= PS_F_VELOCITY;
	if (e->velbias[0] || e->velbias[1] || e->velbias[2] ||
	    e->velwrand[0] || e->velwrand[1] || e->velwrand[2] ||
	    e->orgwrand[0] || e->orgwrand[1] || e->orgwrand[2])
		e->flags |= PS_F_WORLDSPACERAND;
	if (e->friction[0] || e->friction[1] || e->friction[2])
		e->flags |= PS_F_FRICTION;

	if (e->scalefactor > 1)
	{
		e->scale *= e->scalefactor;
		e->scalerand *= e->scalefactor;
		e->scalefactor = 1;
	}
	e->invscalefactor = 1 - e->scalefactor;

	if (e->type == PS_TYPE_TEXTUREDSPARK && !e->stretch)
		e->stretch = 0.05f;

	if (e->rampmode != PS_RAMP_NONE && !e->nramp)
		e->rampmode = PS_RAMP_NONE;

	if (e->type == PS_TYPE_BEAM && !setbeamlen)
	{
		e->rotationstartmin = 1 / 128.0f;
		e->rotationstartrand = 0;
	}
}

void PS_Init (ps_config_t *cfg, const unsigned char *palette)
{
	memset (cfg, 0, sizeof(*cfg));
	cfg->palette = palette;
}

int PS_Parse (ps_config_t *cfg, const char *buf, size_t len, ps_warn_fn warn, void *ctx)
{
	char		tok[PS_MAX_TOKENS][PS_TOKEN_LEN];
	ps_reader_t	r;
	ps_parse_t	ps;
	int		ntok, line, blocks = 0;

	if (!cfg || !buf)
		return 0;
	memset (&r, 0, sizeof(r));
	r.p = buf;
	r.end = buf + len;
	r.line = 1;
	memset (&ps, 0, sizeof(ps));
	ps.cfg = cfg;
	ps.warn = warn;
	ps.ctx = ctx;

	while ((ntok = PS_ReadStatement (&r, tok, &line)) >= 0)
	{
		ps_effect_t	scratch, *e;
		int		idx, settype = 0, setalphadelta = 0, setbeamlen = 0;
		int		closed = 0;

		ps.line = line;
		if (ntok < 1 || strcmp (tok[0], "r_part"))
			continue;	/* other console commands, and stray braces */
		if (ntok < 2 || !strcmp (tok[1], "namespace"))
			continue;
		if (ntok > 2)
			PS_Warn (&ps, "r_part %s: extra words after the name ignored", tok[1], NULL);

		PS_CopyName (ps.name, sizeof(ps.name), tok[1]);
		ntok = PS_ReadStatement (&r, tok, &line);
		if (ntok != 1 || strcmp (tok[0], "{"))
		{
			PS_Warn (&ps, "r_part %s: no { block follows", ps.name, NULL);
			if (ntok > 0)
				PS_PushBack (&r, tok, ntok, line);
			continue;
		}

		idx = PS_BeginEffect (&ps, ps.name);
		if (idx < 0)
		{
			cfg->dropped_effects++;
			PS_Warn (&ps, "r_part %s: more than %s effects, block skipped", ps.name, "512");
			PS_ResetEffect (&scratch, ps.name);
			e = &scratch;
		}
		else
			e = &cfg->effects[idx];

		while ((ntok = PS_ReadStatement (&r, tok, &line)) >= 0)
		{
			ps.line = line;
			if (ntok == 1 && !strcmp (tok[0], "}"))
			{
				closed = 1;
				break;
			}
			if (ntok == 1 && !strcmp (tok[0], "{"))
			{
				/* FTEQW has no nested blocks; skip one to its close */
				int	depth = 1;

				PS_Warn (&ps, "%s: nested block skipped", e->name, NULL);
				while (depth > 0 && (ntok = PS_ReadStatement (&r, tok, &line)) >= 0)
				{
					if (ntok == 1 && tok[0][0] == '{' && !tok[0][1])
						depth++;
					else if (ntok == 1 && tok[0][0] == '}' && !tok[0][1])
						depth--;
				}
				continue;
			}
			PS_Keyword (&ps, e, tok, ntok, &settype, &setalphadelta, &setbeamlen);
		}
		if (!closed)
		{
			cfg->unterminated++;
			PS_Warn (&ps, "r_part %s: file ends inside the block", e->name, NULL);
		}
		PS_EndEffect (e, settype, setalphadelta, setbeamlen);
		if (e != &scratch)
			blocks++;
	}
	return blocks;
}

/* DarkPlaces effectinfo.txt. Reuse the statement reader, effect slots and
 * simulation, not the console. Units and texture orientation follow FTEQW's
 * P_ImportEffectInfo / FinishEffectinfoParticleType. */
#define PS_FONT_SLOTS 256
typedef struct
{
	char	name[PS_PATH_LEN];
	float	s1, t1, s2, t2;
} ps_fontslot_t;

static void PS_ReadFont (ps_fontslot_t *slots, const char *buf, size_t len, ps_parse_t *ps)
{
	ps_reader_t	r = {0};
	char		tok[PS_MAX_TOKENS][PS_TOKEN_LEN];
	int		n;

	if (!buf)
		return;
	r.p = buf;
	r.end = buf + len;
	r.line = 1;
	while ((n = PS_ReadStatement (&r, tok, &ps->line)) >= 0)
	{
		char	*end;
		long	i = strtol (tok[0], &end, 10);
		ps_fontslot_t *s;

		if (end == tok[0] || *end || i < 0 || i >= PS_FONT_SLOTS || (n != 2 && n != 5 && n != 6))
		{
			PS_Warn (ps, "particles/particlefont.txt: invalid entry '%s'", tok[0], NULL);
			continue;
		}
		s = &slots[i];
		PS_CopyName (s->name, sizeof(s->name), n == 5 ? "particles/particlefont" : tok[n - 1]);
		s->s1 = n == 2 ? 0 : PS_Atof (tok[1]);
		s->t1 = n == 2 ? 0 : PS_Atof (tok[4]);
		s->s2 = n == 2 ? 1 : PS_Atof (tok[3]);
		s->t2 = n == 2 ? 1 : PS_Atof (tok[2]);
	}
}

static void PS_FontTexture (ps_effect_t *e, const ps_fontslot_t *slots, int first, int end)
{
	const ps_fontslot_t *s = &slots[first];

	e->randsmax = end > first ? end - first : 1;
	if (s->name[0])
	{
		PS_CopyName (e->texname, sizeof(e->texname), s->name);
		e->s1 = s->s1;
		e->t1 = s->t1;
		e->s2 = s->s2;
		e->t2 = s->t2;
	}
	else if (first == 60)
	{
		PS_CopyName (e->texname, sizeof(e->texname), "particles/nexbeam");
		e->s1 = e->t1 = 0;
		e->s2 = e->t2 = 1;
	}
	else
	{
		PS_CopyName (e->texname, sizeof(e->texname), "particles/particlefont");
		e->s1 = (first % 8) * 0.125f;
		e->s2 = e->s1 + 0.125f;
		e->t2 = (first / 8) * 0.125f;
		e->t1 = e->t2 + 0.125f;
	}
	e->texsstride = e->s2 - e->s1;
}

static void PS_EndInfo (ps_effect_t *e)
{
	if (e->die < 0)
		e->die = e->alphachange < 0 ? (e->alpha + e->alpharand) / -e->alphachange : 15;
	if (e->type == PS_TYPE_BEAM)
	{
		e->count = e->countspacing = 0;
		e->countextra = 2;	/* one segment, exactly start to end */
		e->scale *= 0.5f;
		e->scalerand *= 0.5f;
	}
	else
	{
		e->scale *= 2;
		e->scalerand *= 2;
		if (e->type == PS_TYPE_TEXTUREDSPARK)
		{
			e->scaledelta *= 2;
			e->stretch *= 0.04f;
		}
		else
			e->scaledelta *= 4;
	}
	PS_EndEffect (e, 1, 1, 0);
}

static void PS_InfoKeyword (ps_parse_t *ps, ps_effect_t *e, char tok[][PS_TOKEN_LEN], int argc,
			    const ps_fontslot_t *slots)
{
	static const char *const ignored[] = {
		"bounce", "liquidfriction", "lightradius", "lightradiusfade", "lightcolor",
		"lighttime", "lightshadow", "lightcubemapnum", "lightcorona", "staincolor",
		"stainalpha", "stainsize", "staintex", "stainless", "relativeoriginoffset",
		"relativevelocityoffset", NULL
	};
	const char	*k = tok[0], *v = argc > 1 ? tok[1] : "";
	int		i;

#define KEY(name, args) (argc == (args) + 1 && !strcmp (k, name))
#define NUM(n) PS_Atof (tok[n])
	if (KEY ("countabsolute", 1))
		e->countextra = NUM (1);
	else if (KEY ("count", 1))
		e->count = NUM (1);
	else if (KEY ("trailspacing", 1))
	{
		e->countspacing = NUM (1);
		e->count = e->countspacing > 0 ? 1 / e->countspacing : 0;
	}
	else if (KEY ("type", 1))
	{
		if (!strcmp (v, "decal") || !strcmp (v, "cdecal") || !strcmp (v, "udecal"))
		{
			e->type = PS_TYPE_INVISIBLE;
			goto ignored_keyword;
		}
		if (strcmp (v, "alphastatic") && strcmp (v, "static") && strcmp (v, "smoke") &&
		    strcmp (v, "spark") && strcmp (v, "bubble") && strcmp (v, "blood") &&
		    strcmp (v, "beam") && strcmp (v, "snow") && strcmp (v, "entityparticle"))
			goto invalid;
		e->type = !strcmp (v, "spark") ? PS_TYPE_TEXTUREDSPARK :
			  !strcmp (v, "beam") ? PS_TYPE_BEAM : PS_TYPE_NORMAL;
		e->blend = !strcmp (v, "blood") ? PS_BLEND_INVMODC : PS_BLEND_PREMUL;
		e->premul = (!strcmp (v, "alphastatic") || !strcmp (v, "entityparticle")) ? 1 : 2;
		if (!strcmp (v, "blood"))
			e->gravity = 800;
		if (!strcmp (v, "entityparticle"))
			e->die = 0;
	}
	else if (KEY ("orientation", 1))
	{
		if (!strcmp (v, "billboard"))
			e->type = PS_TYPE_NORMAL;
		else if (!strcmp (v, "spark"))
			e->type = PS_TYPE_TEXTUREDSPARK;
		else if (!strcmp (v, "beam"))
			e->type = PS_TYPE_BEAM;
		else if (!strcmp (v, "oriented"))
		{
			e->type = PS_TYPE_INVISIBLE;
			goto ignored_keyword;
		}
		else
			goto invalid;
	}
	else if (KEY ("blend", 1))
	{
		if (strcmp (v, "alpha") && strcmp (v, "add") && strcmp (v, "invmod"))
			goto invalid;
		e->blend = !strcmp (v, "invmod") ? PS_BLEND_INVMODC : PS_BLEND_PREMUL;
		e->premul = !strcmp (v, "alpha") ? 1 : 2;
	}
	else if (KEY ("tex", 2))
	{
		int	first = PS_Atoi (v), end = PS_Atoi (tok[2]);

		if (first < 0 || first >= PS_FONT_SLOTS || end < 0 || end > PS_FONT_SLOTS)
			goto invalid;
		PS_FontTexture (e, slots, first, end);
	}
	else if (KEY ("color", 2))
	{
		unsigned long a = strtoul (v, NULL, 0), b = strtoul (tok[2], NULL, 0);

		for (i = 2; i >= 0; i--, a >>= 8, b >>= 8)
		{
			e->rgb[i] = (a & 255) / 255.0f;
			e->rgbrand[i] = ((int) (b & 255) - (int) (a & 255)) / 255.0f;
			e->rgbrandsync[i] = 1;
		}
	}
	else if (KEY ("alpha", 3))
	{
		float	a = NUM (1), b = NUM (2);

		e->alpha = (a < b ? a : b) / 256;
		e->alpharand = fabsf (a - b) / 256;
		e->alphachange = -NUM (3) / 256;
	}
	else if (KEY ("time", 2))
	{
		float	a = NUM (1), b = NUM (2);

		e->die = a > b ? a : b;
		e->randdie = fabsf (a - b);
	}
	else if (KEY ("size", 2))
	{
		e->scale = NUM (1);
		e->scalerand = NUM (2) - e->scale;
	}
	else if (KEY ("sizeincrease", 1))
		e->scaledelta = NUM (1);
	else if (KEY ("gravity", 1))
		e->gravity = 800 * NUM (1);
	else if (KEY ("airfriction", 1))
		e->friction[0] = e->friction[1] = e->friction[2] = NUM (1);
	else if (KEY ("velocitymultiplier", 1))
		e->veladd = NUM (1);
	else if (KEY ("stretchfactor", 1))
		e->stretch = NUM (1);
	else if (KEY ("underwater", 0))
		e->flags |= PS_F_UNDERWATER;
	else if (KEY ("notunderwater", 0))
		e->flags |= PS_F_OVERWATER;
	else if (KEY ("velocityoffset", 3) || KEY ("velocityjitter", 3) ||
		 KEY ("originoffset", 3) || KEY ("originjitter", 3))
	{
		float	*out = k[0] == 'v' ? (k[8] == 'j' ? e->velwrand : e->velbias) :
					      (k[6] == 'j' ? e->orgwrand : e->orgbias);
		for (i = 0; i < 3; i++)
			out[i] = NUM (i + 1);
	}
	else if (KEY ("rotate", 4))
	{
		float	rad = (float) M_PI / 180;

		e->rotationstartmin = (NUM (1) + 45) * rad;
		e->rotationstartrand = (NUM (2) - NUM (1)) * rad;
		e->rotationmin = NUM (3) * rad;
		e->rotationrand = (NUM (4) - NUM (3)) * rad;
	}
	else
	{
		for (i = 0; ignored[i]; i++)
			if (!strcmp (k, ignored[i]))
				goto ignored_keyword;
		goto invalid;
	}
#undef KEY
#undef NUM
	return;
ignored_keyword:
	ps->cfg->ignored_keywords++;
	PS_Warn (ps, "%s: unsupported effectinfo directive '%s'", e->name, k);
	return;
invalid:
	ps->cfg->unknown_keywords++;
	PS_Warn (ps, "%s: unknown or invalid effectinfo directive '%s'", e->name, k);
}

int PS_ParseEffectInfo (ps_config_t *cfg, const char *buf, size_t len,
			const char *font, size_t fontlen, ps_warn_fn warn, void *ctx)
{
	ps_reader_t	r = {0};
	ps_parse_t	ps = {0};
	ps_effect_t	*e = NULL;
	ps_fontslot_t	slots[PS_FONT_SLOTS] = {0};
	unsigned char	seen[PS_MAX_EFFECTS] = {0};
	char		tok[PS_MAX_TOKENS][PS_TOKEN_LEN];
	int		n, blocks = 0;

	if (!cfg || !buf)
		return 0;
	ps.cfg = cfg;
	ps.warn = warn;
	ps.ctx = ctx;
	PS_ReadFont (slots, font, fontlen, &ps);
	r.p = buf;
	r.end = buf + len;
	r.line = 1;
	while ((n = PS_ReadStatement (&r, tok, &ps.line)) >= 0)
	{
		int	idx;

		if (strcmp (tok[0], "effect"))
		{
			if (e)
				PS_InfoKeyword (&ps, e, tok, n, slots);
			continue;
		}
		if (e)
			PS_EndInfo (e);
		e = NULL;
		if (n != 2 || !tok[1][0] || tok[1][0] == '+' || strlen (tok[1]) >= PS_NAME_LEN)
		{
			cfg->dropped_effects++;
			PS_Warn (&ps, "invalid effect name", NULL, NULL);
			continue;
		}
		idx = PS_FindLinear (cfg, tok[1]);
		if (idx >= 0 && seen[idx])
		{
			char	link[PS_NAME_LEN + 1];

			link[0] = '+';
			PS_CopyName (link + 1, PS_NAME_LEN, tok[1]);
			idx = PS_BeginEffect (&ps, link);
		}
		else
			idx = PS_BeginEffect (&ps, tok[1]);
		if (idx < 0)
		{
			cfg->dropped_effects++;
			PS_Warn (&ps, "effect limit reached, skipping '%s'", tok[1], NULL);
			continue;
		}
		seen[idx] = 1;
		blocks++;
		e = &cfg->effects[idx];
		e->flags |= PS_F_EFFECTINFO;
		e->scale = e->stretch = 1;
		e->minstretch = 0.5f;
		e->scalefactor = 2;
		e->alpha = 0;
		e->alpharand = 1;
		e->alphachange = -1;
		e->die = -1;	/* derive from alpha if time is unspecified */
		e->rgb[0] = e->rgb[1] = e->rgb[2] = 1;
		e->blend = PS_BLEND_PREMUL;
		e->premul = 1;
		PS_FontTexture (e, slots, 63, 64);
	}
	if (e)
		PS_EndInfo (e);
	return blocks;
}

static unsigned int PS_HashName (const char *name)
{
	unsigned int	h = 2166136261u;

	for (; *name; name++)
		h = (h ^ (unsigned int) PS_LowerChar ((unsigned char) *name)) * 16777619u;
	return h;
}

void PS_Finish (ps_config_t *cfg)
{
	int	i;

	memset (cfg->hash, 0, sizeof(cfg->hash));
	for (i = 0; i < cfg->numeffects; i++)
	{
		ps_effect_t	*e = &cfg->effects[i];
		unsigned int	h;

		if (!(e->flags & PS_F_LOADED) || (e->flags & PS_F_CHAINLINK))
			continue;
		for (h = PS_HashName (e->name) & (PS_HASH_SIZE - 1); cfg->hash[h];
		     h = (h + 1) & (PS_HASH_SIZE - 1))
			;
		cfg->hash[h] = (short) (i + 1);
	}

	for (i = 0; i < cfg->numeffects; i++)
	{
		ps_effect_t	*e = &cfg->effects[i];

		if (!(e->flags & PS_F_LOADED))
		{
			e->assoc = -1;
			continue;
		}
		if (e->assocname[0])
			e->assoc = PS_Find (cfg, e->assocname);
		else if (e->assoc >= 0 && !(cfg->effects[e->assoc].flags & PS_F_LOADED))
			e->assoc = -1;
	}

	/* An assoc loop would respawn the same effects on every call up to
	 * PS_MAX_ASSOC_DEPTH.  Walk each chain; the link that closes a loop is
	 * cut.  (Spawning stops at that depth anyway: this keeps a loop from
	 * multiplying an effect silently.) */
	for (i = 0; i < cfg->numeffects; i++)
	{
		int	path[PS_MAX_ASSOC_DEPTH], n = 0, cur = i;

		while (cur >= 0 && n < PS_MAX_ASSOC_DEPTH)
		{
			int	next = cfg->effects[cur].assoc, k;

			path[n++] = cur;
			if (next < 0)
				break;
			for (k = 0; k < n; k++)
				if (path[k] == next)
					break;
			if (k < n)
			{
				cfg->effects[cur].assoc = -1;
				break;
			}
			cur = next;
		}
	}
}

int PS_Find (const ps_config_t *cfg, const char *name)
{
	unsigned int	h;
	int		probes;

	if (!cfg || !name || !name[0])
		return -1;
	for (h = PS_HashName (name) & (PS_HASH_SIZE - 1), probes = 0;
	     cfg->hash[h] && probes < PS_HASH_SIZE; h = (h + 1) & (PS_HASH_SIZE - 1), probes++)
	{
		int	i = cfg->hash[h] - 1;

		if (PS_NameEq (cfg->effects[i].name, name))
			return i;
	}
	return -1;
}

/* ================================================================== */
/* Particles                                                           */
/* ================================================================== */

void PS_StateInit (ps_state_t *st, ps_config_t *cfg, ps_particle_t *storage, int maxparticles,
		   unsigned int seed)
{
	memset (st, 0, sizeof(*st));
	st->cfg = cfg;
	st->particles = storage;
	st->maxparticles = maxparticles;
	st->rng = seed ? seed : 0x12345679u;
	PS_Clear (st);
}

void PS_Clear (ps_state_t *st)
{
	int	i;

	if (!st->particles || st->maxparticles <= 0)
		return;
	for (i = 0; i < st->maxparticles; i++)
	{
		st->particles[i].next = (i + 1 < st->maxparticles) ? i + 1 : -1;
		st->particles[i].effect = -1;
		st->particles[i].prev = -1;
	}
	st->freelist = 0;
	st->active = 0;
	st->numactiveeffects = 0;
	if (st->cfg)
		for (i = 0; i < st->cfg->numeffects; i++)
		{
			st->cfg->effects[i].first = -1;
			st->cfg->effects[i].countoverflow = 0;
		}
}

static ps_particle_t *PS_Alloc (ps_state_t *st, int effect, int *index)
{
	ps_particle_t	*p;
	int		i = st->freelist;

	if (i < 0)
	{
		st->spawn_refused++;
		return NULL;
	}
	p = &st->particles[i];
	st->freelist = p->next;
	p->next = st->cfg->effects[effect].first;
	if (p->next < 0)
	{
		/* Only the first spawn activates an effect. Keep definition order
		 * for blending and for deterministic particle recycling. */
		int slot = st->numactiveeffects++;
		while (slot > 0 && st->activeeffects[slot - 1] > effect)
		{
			st->activeeffects[slot] = st->activeeffects[slot - 1];
			slot--;
		}
		st->activeeffects[slot] = (short) effect;
	}
	st->cfg->effects[effect].first = i;
	p->effect = (short) effect;
	p->prev = -1;
	p->prevserial = 0;
	p->beamdist = 0;
	p->serial = ++st->nextserial;
	st->active++;
	*index = i;
	return p;
}

/* Initial look, shared by point effects and trails.  tcount is the trail's
 * citracer counter, 0 for point effects.  Leaves p->die as the random
 * die offset, which the caller turns into an absolute time. */
static void PS_InitLook (ps_state_t *st, const ps_effect_t *e, ps_particle_t *p, int colorindex, int tcount)
{
	float	sync[3], m;

	p->die = e->randdie * PS_Frandom (st);
	p->scale = e->scale + e->scalerand * PS_Frandom (st);
	if (e->die && !(e->flags & PS_F_EFFECTINFO))
		p->rgba[3] = e->alpha + p->die * e->alphachange;
	else
		p->rgba[3] = e->alpha;
	p->rgba[3] += e->alpharand * PS_Frandom (st);

	if (colorindex >= 0)
	{
		int	cidx = (e->colorrand > 0) ? PS_RandMod (st, e->colorrand) : 0;

		if (e->flags & PS_F_CITRACER)
			cidx += (tcount & 4) << 1;
		cidx += colorindex;
		if (cidx > 255)
			p->rgba[3] = p->rgba[3] / 2;	/* Hexen II's translucent half */
		PS_PaletteRGB (st->cfg, cidx, p->rgba);
	}
	else
	{
		p->rgba[0] = e->rgb[0];
		p->rgba[1] = e->rgb[1];
		p->rgba[2] = e->rgb[2];
	}

	sync[2] = PS_Frandom (st);
	sync[0] = sync[2] * e->rgbrandsync[0] + PS_Frandom (st) * (1 - e->rgbrandsync[0]);
	sync[1] = sync[2] * e->rgbrandsync[1] + PS_Frandom (st) * (1 - e->rgbrandsync[1]);
	sync[2] = sync[2] * e->rgbrandsync[2] + PS_Frandom (st) * (1 - e->rgbrandsync[2]);
	p->rgba[0] += sync[0] * e->rgbrand[0] + e->rgbchange[0] * p->die;
	p->rgba[1] += sync[1] * e->rgbrand[1] + e->rgbchange[1] * p->die;
	p->rgba[2] += sync[2] * e->rgbrand[2] + e->rgbchange[2] * p->die;

	p->rotationspeed = e->rotationmin + PS_Frandom (st) * e->rotationrand;
	p->angle = e->rotationstartmin + PS_Frandom (st) * e->rotationstartrand;
	p->s1 = e->s1;
	p->t1 = e->t1;
	p->s2 = e->s2;
	p->t2 = e->t2;
	if (e->randsmax != 1)
	{
		float	rows;
		m = e->texsstride * PS_RandMod (st, e->randsmax);
		p->s1 += m;
		p->s2 += m;
		/* FTEQW's trail form: a run past the right edge wraps to the next row */
		if (p->s1 >= 1)
		{
			rows = floorf (p->s1);
			p->s1 -= rows;
			p->s2 -= rows;
			p->t1 += rows * e->texsstride;
			p->t2 += rows * e->texsstride;
		}
	}
}

static void PS_WorldSpaceRand (ps_state_t *st, const ps_effect_t *e, ps_particle_t *p)
{
	float	o[3];
	int	tries = 0;

	if (!(e->flags & PS_F_WORLDSPACERAND))
		return;
	do
	{
		o[0] = PS_Crandom (st);
		o[1] = PS_Crandom (st);
		o[2] = PS_Crandom (st);
	} while (o[0] * o[0] + o[1] * o[1] + o[2] * o[2] > 1 && ++tries < 64);
	p->org[0] += o[0] * e->orgwrand[0];
	p->org[1] += o[1] * e->orgwrand[1];
	p->org[2] += o[2] * e->orgwrand[2];
	p->vel[0] += o[0] * e->velwrand[0] + e->velbias[0];
	p->vel[1] += o[1] * e->velwrand[1] + e->velbias[1];
	p->vel[2] += o[2] * e->velwrand[2] + e->velbias[2];
}

static int PS_WaterMatch (const ps_state_t *st, const ps_effect_t *e, const float org[3])
{
	if (!(e->flags & (PS_F_UNDERWATER | PS_F_OVERWATER)))
		return 1;
	return st->inwater && st->inwater (org) ? !(e->flags & PS_F_OVERWATER) : !(e->flags & PS_F_UNDERWATER);
}

static int PS_RunEffectDepth (ps_state_t *st, int effect, const float org[3], const float dir[3],
			      float count, int coloroverride, int depth)
{
	ps_config_t	*cfg = st->cfg;
	int		spawned = 0;

	for (; effect >= 0 && depth < PS_MAX_ASSOC_DEPTH; depth++)
	{
		const ps_effect_t	*e;
		float	axis[3][3] = { {1, 0, 0}, {0, 1, 0}, {0, 0, -1} };
		float	pcount, m = 0, orgadd, veladd;
		int	i, j = 0, k = 0, l = 0, spawnspc = 8, colorindex, previdx = -1;
		unsigned int	prevserial = 0;

		if (effect >= cfg->numeffects || !(cfg->effects[effect].flags & PS_F_LOADED))
			break;
		e = &cfg->effects[effect];
		if (e->type == PS_TYPE_INVISIBLE || !PS_WaterMatch (st, e, org))
		{
			effect = e->assoc;
			continue;
		}
		colorindex = (depth == 0 && coloroverride >= 0) ? coloroverride : e->colorindex;

		if (dir && (dir[0] || dir[1] || dir[2]))
		{
			axis[2][0] = dir[0];
			axis[2][1] = dir[1];
			axis[2][2] = dir[2];
			PS_VecNormalize (axis[2]);
			PS_Perpendicular (axis[0], axis[2]);
			PS_Cross (axis[2], axis[0], axis[1]);
			PS_VecNormalize (axis[1]);
		}

		pcount = e->countextra + count * (e->count + e->countrand * PS_Frandom (st));
		if (!(pcount <= PS_MAX_SPAWN))	/* also catches nan */
			pcount = PS_MAX_SPAWN;

		switch (e->spawnmode)
		{
		case PS_SPAWN_UNICIRCLE:
			m = pcount;
			if (e->type == PS_TYPE_BEAM)
				m--;
			m = (m < 1) ? 0 : (float) (M_PI * 2) / m;
			if (e->spawnparam1)
				m *= e->spawnparam1;
			break;
		case PS_SPAWN_TELEBOX:
			spawnspc = 4;
			l = (int) -e->areaspreadvert;
			/* fall through */
		case PS_SPAWN_LAVASPLASH:
			j = k = (int) -e->areaspread;
			m = e->spawnparam1 ? e->spawnparam1 : 0.55752f;
			if (e->spawnparam2)
				spawnspc = (int) e->spawnparam2;
			if (spawnspc < 1)
				spawnspc = 1;
			break;
		default:
			break;
		}

		if (e->spawnchance < PS_Frandom (st))
			break;	/* FTEQW: a missed chance skips the rest of the chain too */

		if (!e->die && e->count == 1 && e->countrand == 0 && pcount < 1)
			pcount = 1;

		for (i = 0; i < pcount; i++)
		{
			ps_particle_t	*p;
			float		ofsvec[3], arsvec[3];
			int		index, c;

			p = PS_Alloc (st, effect, &index);
			if (!p)
				break;
			PS_InitLook (st, e, p, colorindex, 0);
			p->vel[0] = p->vel[1] = p->vel[2] = 0;

			switch (e->spawnmode)
			{
			case PS_SPAWN_TELEBOX:
				ofsvec[0] = (float) k;
				ofsvec[1] = (float) j;
				ofsvec[2] = (float) (l + 4);
				PS_VecNormalize (ofsvec);
				{
					float	f = 1.0f - PS_Frandom (st) * m;
					ofsvec[0] *= f;
					ofsvec[1] *= f;
					ofsvec[2] *= f;
				}
				arsvec[0] = (float) (j + PS_RandMod (st, spawnspc));
				arsvec[1] = (float) (k + PS_RandMod (st, spawnspc));
				arsvec[2] = (float) (l + PS_RandMod (st, spawnspc));
				j += spawnspc;
				if (j >= e->areaspread)
				{
					j = (int) -e->areaspread;
					k += spawnspc;
					if (k >= e->areaspread)
					{
						k = (int) -e->areaspread;
						l += spawnspc;
						if (l >= e->areaspreadvert)
							l = (int) -e->areaspreadvert;
					}
				}
				break;
			case PS_SPAWN_LAVASPLASH:
				ofsvec[0] = (float) (k + PS_RandMod (st, spawnspc));
				ofsvec[1] = (float) (j + PS_RandMod (st, spawnspc));
				ofsvec[2] = 256;
				arsvec[0] = ofsvec[0];
				arsvec[1] = ofsvec[1];
				arsvec[2] = PS_Frandom (st) * e->areaspreadvert;
				PS_VecNormalize (ofsvec);
				{
					float	f = 1.0f - PS_Frandom (st) * m;
					ofsvec[0] *= f;
					ofsvec[1] *= f;
					ofsvec[2] *= f;
				}
				j += spawnspc;
				if (j >= e->areaspread)
				{
					j = (int) -e->areaspread;
					k += spawnspc;
					if (k >= e->areaspread)
						k = (int) -e->areaspread;
				}
				break;
			case PS_SPAWN_UNICIRCLE:
				ofsvec[0] = cosf (m * i);
				ofsvec[1] = sinf (m * i);
				ofsvec[2] = 0;
				arsvec[0] = ofsvec[0] * e->areaspread;
				arsvec[1] = ofsvec[1] * e->areaspread;
				arsvec[2] = 0;
				break;
			case PS_SPAWN_DISTBALL:
				{
					float	rdist = e->spawnparam2 - PS_Crandom (st) * (1 - (PS_Crandom (st) * e->spawnparam1));

					ofsvec[0] = PS_Hrandom (st);
					ofsvec[1] = PS_Hrandom (st);
					ofsvec[2] = e->areaspreadvert ? PS_Hrandom (st) : 0;
					PS_VecNormalize (ofsvec);
					ofsvec[0] *= rdist;
					ofsvec[1] *= rdist;
					ofsvec[2] *= rdist;
					arsvec[0] = ofsvec[0] * e->areaspread;
					arsvec[1] = ofsvec[1] * e->areaspread;
					arsvec[2] = ofsvec[2] * e->areaspreadvert;
				}
				break;
			case PS_SPAWN_BALL:
			case PS_SPAWN_CIRCLE:
			case PS_SPAWN_SPIRAL:	/* FTEQW's default: arm for the trail-only modes */
			case PS_SPAWN_TRACER:
				ofsvec[0] = PS_Hrandom (st);
				ofsvec[1] = PS_Hrandom (st);
				ofsvec[2] = e->areaspreadvert ? PS_Hrandom (st) : 0;
				PS_VecNormalize (ofsvec);
				if (e->spawnmode != PS_SPAWN_CIRCLE)
				{
					float	f = PS_Frandom (st);
					ofsvec[0] *= f;
					ofsvec[1] *= f;
					ofsvec[2] *= f;
				}
				arsvec[0] = ofsvec[0] * e->areaspread;
				arsvec[1] = ofsvec[1] * e->areaspread;
				arsvec[2] = ofsvec[2] * e->areaspreadvert;
				break;
			default:	/* box, and syncfield read as box */
				ofsvec[0] = PS_Crandom (st);
				ofsvec[1] = PS_Crandom (st);
				ofsvec[2] = PS_Crandom (st);
				arsvec[0] = ofsvec[0] * e->areaspread;
				arsvec[1] = ofsvec[1] * e->areaspread;
				arsvec[2] = ofsvec[2] * e->areaspreadvert;
				break;
			}

			orgadd = e->orgadd + PS_Frandom (st) * e->randomorgadd;
			veladd = e->veladd + PS_Frandom (st) * e->randomveladd;
			if (dir)
				veladd *= sqrtf (dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
			for (c = 0; c < 3; c++)
			{
				p->vel[c] += ofsvec[0] * e->spawnvel * axis[0][c]
					   + ofsvec[1] * e->spawnvel * axis[1][c]
					   + (veladd + ofsvec[2] * e->spawnvelvert) * axis[2][c];
				p->org[c] = org[c] + arsvec[0] * axis[0][c] + arsvec[1] * axis[1][c]
					  + (orgadd + arsvec[2]) * axis[2][c];
			}
			PS_WorldSpaceRand (st, e, p);
			p->org[0] += e->orgbias[0];
			p->org[1] += e->orgbias[1];
			p->org[2] += e->orgbias[2];

			p->die = st->time + e->die - p->die;

			if (e->type == PS_TYPE_BEAM)
			{
				p->prev = previdx;
				p->prevserial = prevserial;
				p->beamdist = (float) i;
				previdx = index;
				prevserial = p->serial;
			}
			spawned++;
		}

		effect = e->assoc;
	}
	return spawned;
}

int PS_RunEffect (ps_state_t *st, int effect, const float org[3], const float dir[3],
		  float count, int coloroverride)
{
	if (!st || !st->cfg || !st->particles)
		return 0;
	return PS_RunEffectDepth (st, effect, org, dir, count, coloroverride, 0);
}

static int PS_RunTrailDepth (ps_state_t *st, int effect, const float startpos[3], const float end[3],
			     float timeinterval, int coloroverride, int depth)
{
	ps_config_t	*cfg = st->cfg;
	ps_effect_t	*e;
	float		vec[3], vstep[3], right[3] = {0, 0, 0}, up[3] = {0, 0, 0}, start[3];
	float		len, step, stop, veladd;
	float		tdegree = (float) (2.0 * M_PI / 256), sdegree = 0;
	int		count, spawned = 0, colorindex, previdx = -1;
	unsigned int	prevserial = 0;

	if (effect < 0 || effect >= cfg->numeffects || depth >= PS_MAX_ASSOC_DEPTH)
		return 0;
	e = &cfg->effects[effect];
	if (!(e->flags & PS_F_LOADED))
		return 0;
	colorindex = (depth == 0 && coloroverride >= 0) ? coloroverride : e->colorindex;
	veladd = -e->veladd;

	start[0] = startpos[0];
	start[1] = startpos[1];
	start[2] = startpos[2];

	if (e->assoc >= 0)
		spawned += PS_RunTrailDepth (st, e->assoc, startpos, end, timeinterval, coloroverride, depth + 1);

	if (e->type == PS_TYPE_INVISIBLE || !PS_WaterMatch (st, e, startpos) || e->spawnchance < PS_Frandom (st))
		return spawned;

	vec[0] = end[0] - start[0];
	vec[1] = end[1] - start[1];
	vec[2] = end[2] - start[2];
	len = PS_VecNormalize (vec);

	/* step / trailspacing also sets count to the inverse distance, for
	 * point spawns and tracer colours. Don't add it again as a time rate. */
	step = e->countextra;
	if (!e->countspacing)
		step += e->count * timeinterval;
	step += e->countoverflow;
	if (!(step < PS_MAX_SPAWN))
		step = PS_MAX_SPAWN;
	if (step < 0)
		step = 0;
	count = (int) step;
	e->countoverflow = step - count;

	step = e->countspacing;
	stop = len;
	len = 0;
	if (e->type == PS_TYPE_BEAM && (e->flags & PS_F_EFFECTINFO))
		step = stop;
	else if (step > 0 && len < stop)
	{
		float	more = (stop - len) / step;

		if (more > PS_MAX_SPAWN)
			more = PS_MAX_SPAWN;
		count = (int) (count + more);
	}
	else
		step = 0;
	if (count > PS_MAX_SPAWN)
		count = PS_MAX_SPAWN;
	vstep[0] = vec[0] * step;
	vstep[1] = vec[1] * step;
	vstep[2] = vec[2] * step;

	if (e->spawnmode == PS_SPAWN_SPIRAL)
	{
		PS_VectorVectors (vec, right, up);
		if (e->spawnparam1)
			tdegree = (float) (2.0 * M_PI) / e->spawnparam1;
		sdegree = e->spawnparam2 * (float) (M_PI / 180);
	}
	else if (e->spawnmode == PS_SPAWN_CIRCLE)
		PS_VectorVectors (vec, right, up);

	while (count-- > 0)
	{
		ps_particle_t	*p;
		int		index, tcount, c;

		len += step;
		p = PS_Alloc (st, effect, &index);
		if (!p)
			break;

		tcount = 0;
		if (e->spawnmode == PS_SPAWN_TRACER || (e->flags & PS_F_CITRACER))
		{
			float	t = len * e->count;

			if (e->spawnparam1)
				t /= e->spawnparam1;
			if (t > -2147483648.0f && t < 2147483648.0f)
				tcount = (int) t;
		}
		PS_InitLook (st, e, p, colorindex, tcount);
		p->vel[0] = p->vel[1] = p->vel[2] = 0;

		switch (e->spawnmode)
		{
		case PS_SPAWN_TRACER:
			if (tcount & 1)
			{
				p->vel[0] = vec[1] * e->spawnvel;
				p->vel[1] = -vec[0] * e->spawnvel;
				p->org[0] = vec[1] * e->areaspread;
				p->org[1] = -vec[0] * e->areaspread;
			}
			else
			{
				p->vel[0] = -vec[1] * e->spawnvel;
				p->vel[1] = vec[0] * e->spawnvel;
				p->org[0] = -vec[1] * e->areaspread;
				p->org[1] = vec[0] * e->areaspread;
			}
			p->vel[0] += vec[0] * veladd;
			p->vel[1] += vec[1] * veladd;
			p->vel[2] = vec[2] * veladd;
			p->org[0] += start[0];
			p->org[1] += start[1];
			p->org[2] = start[2];
			break;
		case PS_SPAWN_SPIRAL:
			{
				float	tcos = cosf (len * tdegree + sdegree);
				float	tsin = sinf (len * tdegree + sdegree);

				for (c = 0; c < 3; c++)
				{
					p->org[c] = start[c] + right[c] * tcos * e->areaspread + up[c] * tsin * e->areaspread;
					p->vel[c] = vec[c] * veladd + right[c] * tcos * e->spawnvel + up[c] * tsin * e->spawnvel;
				}
			}
			break;
		case PS_SPAWN_BALL:
			p->org[0] = PS_Crandom (st);
			p->org[1] = PS_Crandom (st);
			p->org[2] = PS_Crandom (st);
			PS_VecNormalize (p->org);
			{
				float	f = PS_Frandom (st);
				p->org[0] *= f;
				p->org[1] *= f;
				p->org[2] *= f;
			}
			goto spread;
		case PS_SPAWN_CIRCLE:
			{
				float	tcos = cosf (len * tdegree), tsin = sinf (len * tdegree);

				for (c = 0; c < 3; c++)
				{
					p->org[c] = start[c] + right[c] * tcos * e->areaspread + up[c] * tsin * e->areaspread
						  + vstep[c] * (len * tdegree) * (c == 2 ? 50 : 1);
					p->vel[c] = vec[c] * veladd + right[c] * tcos * e->spawnvel + up[c] * tsin * e->spawnvel;
				}
			}
			break;
		case PS_SPAWN_DISTBALL:
			{
				float	rdist = e->spawnparam2 - PS_Crandom (st) * (1 - (PS_Crandom (st) * e->spawnparam1));

				p->org[0] = PS_Crandom (st);
				p->org[1] = PS_Crandom (st);
				p->org[2] = PS_Crandom (st);
				PS_VecNormalize (p->org);
				p->org[0] *= rdist;
				p->org[1] *= rdist;
				p->org[2] *= rdist;
			}
			goto spread;
		default:
			p->org[0] = PS_Crandom (st);
			p->org[1] = PS_Crandom (st);
			p->org[2] = PS_Crandom (st);
		spread:
			p->vel[0] = vec[0] * veladd + p->org[0] * e->spawnvel;
			p->vel[1] = vec[1] * veladd + p->org[1] * e->spawnvel;
			p->vel[2] = vec[2] * veladd + p->org[2] * e->spawnvelvert;
			p->org[0] = p->org[0] * e->areaspread + start[0];
			p->org[1] = p->org[1] * e->areaspread + start[1];
			p->org[2] = p->org[2] * e->areaspreadvert + start[2];
			break;
		}

		if (e->orgadd)
		{
			p->org[0] += vec[0] * e->orgadd;
			p->org[1] += vec[1] * e->orgadd;
			p->org[2] += vec[2] * e->orgadd;
		}
		PS_WorldSpaceRand (st, e, p);
		p->org[0] += e->orgbias[0];
		p->org[1] += e->orgbias[1];
		p->org[2] += e->orgbias[2];

		start[0] += vstep[0];
		start[1] += vstep[1];
		start[2] += vstep[2];
		if (e->countrand)
		{
			float	rstep = PS_Frandom (st) / e->countrand;

			start[0] += vec[0] * rstep;
			start[1] += vec[1] * rstep;
			start[2] += vec[2] * rstep;
			step += rstep;
		}

		p->die = st->time + e->die - p->die;

		if (e->type == PS_TYPE_BEAM)
		{
			p->prev = previdx;
			p->prevserial = prevserial;
			p->beamdist = len;
			previdx = index;
			prevserial = p->serial;
		}
		spawned++;
	}
	return spawned;
}

int PS_RunTrail (ps_state_t *st, int effect, const float start[3], const float end[3],
		 float timeinterval, int coloroverride)
{
	if (!st || !st->cfg || !st->particles)
		return 0;
	return PS_RunTrailDepth (st, effect, start, end, timeinterval, coloroverride, 0);
}

float PS_Random (ps_state_t *st)
{
	return PS_Frandom (st);
}

static void PS_Free (ps_state_t *st, int index)
{
	ps_particle_t	*p = &st->particles[index];

	p->effect = -1;
	p->next = st->freelist;
	st->freelist = index;
	st->active--;
}

void PS_Update (ps_state_t *st, float now, float frametime)
{
	ps_config_t	*cfg;
	int		slot, kept = 0;

	if (!st || !st->cfg || !st->particles)
		return;
	cfg = st->cfg;
	st->time = now;
	if (frametime < 0)
		frametime = 0;

	for (slot = 0; slot < st->numactiveeffects; slot++)
	{
		int		ei = st->activeeffects[slot];
		ps_effect_t	*e = &cfg->effects[ei];
		float		grav = e->gravity * frametime;
		float		friction[3];
		int		*link = &e->first, i;

		friction[0] = 1 - e->friction[0] * frametime;
		friction[1] = 1 - e->friction[1] * frametime;
		friction[2] = 1 - e->friction[2] * frametime;

		while ((i = *link) >= 0)
		{
			ps_particle_t	*p = &st->particles[i];

			/* An effect that can only fade is done at alpha 0: drawing it on
			 * would subtract light under additive blending on a float target. */
			if (p->die < now ||
			    (e->rampmode == PS_RAMP_NONE && e->alphachange <= 0 && p->rgba[3] <= 0 && e->die > 0))
			{
				*link = p->next;
				PS_Free (st, i);
				continue;
			}

			if (e->flags & PS_F_VELOCITY)
			{
				p->org[0] += p->vel[0] * frametime;
				p->org[1] += p->vel[1] * frametime;
				p->org[2] += p->vel[2] * frametime;
				if (e->flags & PS_F_FRICTION)
				{
					p->vel[0] *= friction[0];
					p->vel[1] *= friction[1];
					p->vel[2] *= friction[2];
				}
				p->vel[2] -= grav;
			}
			p->angle += p->rotationspeed * frametime;

			if (e->rampmode != PS_RAMP_NONE)
			{
				float	age = (e->die > 0) ? (e->die - (p->die - now)) / e->die : 0;
				float	frac = e->nramp * age;
				int	ri = !(frac > 0) ? 0 : frac >= e->nramp ? e->nramp - 1 : (int) frac;
				switch (e->rampmode)
				{
				case PS_RAMP_NEAREST:
					p->rgba[0] = e->ramp[ri].rgb[0];
					p->rgba[1] = e->ramp[ri].rgb[1];
					p->rgba[2] = e->ramp[ri].rgb[2];
					p->rgba[3] = e->ramp[ri].alpha;
					p->scale = e->ramp[ri].scale;
					break;
				case PS_RAMP_LERP:
					{
						int	s1 = ri, s2 = (ri + 1 < e->nramp) ? ri + 1 : e->nramp - 1;
						float	f = frac - s1;

						if (f < 0)
							f = 0;
						if (f > 1)
							f = 1;
						p->rgba[0] = e->ramp[s1].rgb[0] + (e->ramp[s2].rgb[0] - e->ramp[s1].rgb[0]) * f;
						p->rgba[1] = e->ramp[s1].rgb[1] + (e->ramp[s2].rgb[1] - e->ramp[s1].rgb[1]) * f;
						p->rgba[2] = e->ramp[s1].rgb[2] + (e->ramp[s2].rgb[2] - e->ramp[s1].rgb[2]) * f;
						p->rgba[3] = e->ramp[s1].alpha + (e->ramp[s2].alpha - e->ramp[s1].alpha) * f;
						p->scale = e->ramp[s1].scale + (e->ramp[s2].scale - e->ramp[s1].scale) * f;
					}
					break;
				case PS_RAMP_DELTA:
					p->rgba[0] += frametime * e->ramp[ri].rgb[0];
					p->rgba[1] += frametime * e->ramp[ri].rgb[1];
					p->rgba[2] += frametime * e->ramp[ri].rgb[2];
					p->rgba[3] -= frametime * e->ramp[ri].alpha;
					p->scale += frametime * e->ramp[ri].scale;
					break;
				}
			}
			else
			{
				if (now < p->die - e->die + e->rgbchangetime)
				{
					p->rgba[0] += frametime * e->rgbchange[0];
					p->rgba[1] += frametime * e->rgbchange[1];
					p->rgba[2] += frametime * e->rgbchange[2];
				}
				p->rgba[3] += frametime * e->alphachange;
				p->scale += frametime * e->scaledelta;
			}
			link = &p->next;
		}
		if (e->first >= 0)
		{
			if (kept != slot)
				st->activeeffects[kept] = (short) ei;
			kept++;
		}
	}
	st->numactiveeffects = kept;
}

float PS_BillboardScale (const ps_effect_t *e, const ps_particle_t *p, float depth)
{
	float	scale;

	if (e->scalefactor == 1)
		return p->scale * 0.25f;
	scale = (depth * p->scale) * e->invscalefactor + p->scale * (e->scalefactor * 250);
	if (scale < 20)
		return 0.25f;
	return 0.25f + scale * 0.001f;
}
