/*
 * texteff.c -- jsHexen2 TextEff/ effect maps: naming, sequences, timing
 *
 * See texteff.h.  Includes no engine header on purpose, so the gate test
 * (engine/tests/texteff_test.c) links this file alone.  #808.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <math.h>
#include <stdio.h>

#include "texteff.h"

int TextEff_FrameName (char *buf, size_t size, const char *base, int index, int variant)
{
	if (!size)
		return 0;
	if (variant == 0)
	{
		snprintf (buf, size, TEXTEFF_DIR "%s%i", base, index);
		return 1;
	}
	snprintf (buf, size, TEXTEFF_DIR "%s%02i", base, index);
	/* %02i and %i only differ for 0..9 */
	return (index >= 0 && index < 10) ? 1 : 0;
}

unsigned int TextEff_LoadFrame (const char *base, int index, texteff_load_fn load, void *ctx)
{
	char		name[64];
	unsigned int	h;

	TextEff_FrameName (name, sizeof(name), base, index, 0);
	h = load (name, ctx);
	if (h)
		return h;
	if (!TextEff_FrameName (name, sizeof(name), base, index, 1))
		return 0;
	return load (name, ctx);
}

int TextEff_LoadSequence (const char *base, unsigned int *out, int max,
			  texteff_load_fn load, void *ctx)
{
	int	i, n = 0;

	for (i = 0; i < max; i++)
	{
		unsigned int h = TextEff_LoadFrame (base, i, load, ctx);

		if (h)
		{
			if (out)
				out[n] = h;
			n++;
		}
	}
	return n;
}

int TextEff_CausticFrame (double t, int count, int mode)
{
	if (!mode || count < 1 || !(t >= 0.0) || !isfinite (t))
		return 0;
	if (mode == TEXTEFF_CAUSTIC_JS)
		return (int) ((t - floor (t)) * count);
	return (int) fmod (floor (t * TEXTEFF_CAUSTIC_FPS), (double) count);
}

int TextEff_DetailRepeats (float scale)
{
	if (!(scale >= 1.0f))
		return 1;
	return scale >= 64.0f ? 64 : (int) scale;
}

int TextEff_DetailMaterial (int surfclass)
{
	/* gl_model.c assigns detail only in the else of the first material
	 * chain. The second chain (shiny, cracked and stone) keeps it. */
	return surfclass == TEXEFF_SURF_NONE || surfclass >= TEXEFF_SURF_SHINY;
}

void TextEff_MeanLuma (const unsigned char *rgba, int npix, double *sum, double *count)
{
	int	i;

	for (i = 0; i < npix; i++, rgba += 4)
		*sum += 0.299 * rgba[0] + 0.587 * rgba[1] + 0.114 * rgba[2];
	if (npix > 0)
		*count += npix;
}

void TextEff_CenterOnMean (unsigned char *rgba, int npix, double mean)
{
	int	i, c, v, shift;

	if (!(mean >= 0.0 && mean <= 255.0))
		return;
	shift = 128 - (int) floor (mean + 0.5);
	for (i = 0; i < npix; i++, rgba += 4)
	{
		for (c = 0; c < 3; c++)
		{
			v = rgba[c] + shift;
			rgba[c] = (unsigned char) (v < 0 ? 0 : v > 255 ? 255 : v);
		}
	}
}

unsigned int TextEff_Rand (unsigned int *state)
{
	unsigned int	x = *state ? *state : 0x9E3779B9u;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x;
	return x;
}

void TextEff_BloodReset (texteff_blood_t *b)
{
	b->start = -1.0;
	b->strength = 0.0f;
	b->remaining = 0.0;
	b->pick = 0;
}

float TextEff_BloodStrength (const texteff_blood_t *b, double now, float duration)
{
	double	f;

	if (b->start < 0.0 || now < b->start || !(duration > 0.0f))
		return 0.0f;
	f = 1.0 - (now - b->start) / duration;
	if (f <= 0.0)
		return 0.0f;
	return (float) (b->strength * f);
}

void TextEff_BloodHit (texteff_blood_t *b, int mode, double now, int armor, int blood,
		       float duration, int pick)
{
	float	amount, left;

	if (mode == TEXTEFF_BLOOD_JS)
	{
		TextEff_BloodReset (b);
		if (duration > 0.0f && isfinite (duration))
			b->remaining = duration;
		b->pick = pick;
		return;
	}
	b->remaining = 0.0;
	amount = TextEff_BloodAmount (armor, blood);
	if (!(amount > 0.0f))
		return;
	left = TextEff_BloodStrength (b, now, duration);
	if (left <= 0.5f * b->strength || left <= 0.0f)
		b->pick = pick;
	b->strength = (left > amount) ? left : amount;
	b->start = now;
}

float TextEff_BloodFrame (texteff_blood_t *b, int mode, double now, double frametime,
			  float duration, float alpha)
{
	float	a;

	if (!mode)
		return 0.0f;
	if (mode != TEXTEFF_BLOOD_JS)
		return alpha * TextEff_BloodStrength (b, now, duration);
	if (b->remaining <= 0.0)
		return 0.0f;
	/* jsHexen2 DrawBloodscreen: sample before consuming this frame, even
	 * when the user has set the cap to zero.  Pausing stops cl.time only. */
	a = (float) (b->remaining * 0.25);
	b->remaining -= frametime;
	return a < alpha ? a : alpha;
}

float TextEff_BloodAmount (int armor, int blood)
{
	float	a;

	(void) armor;
	if (blood <= 0)
		return 0.0f;
	a = 0.5f + blood / 40.0f;
	if (a > 1.0f)
		a = 1.0f;
	return a;
}

/* ------------------------------------------------------------------------
 * Shiny / rusty world surfaces and chrome alias models (#809)
 * ------------------------------------------------------------------------ */

static const char *const texeff_map_names[TEXEFF_MAP_COUNT] = {
	"shiny", "shiny2", "shiny3",
	"rustmetal", "rustmetal2",
	"crackstone", "crackstone2", "crackstone3",
	"scratchglass", "scratchglass2",
	"shinymodel", "shinymodel2", "shinywater"
};

const char *TextEff_MapName (int map)
{
	if (map < 0 || map >= TEXEFF_MAP_COUNT)
		return NULL;
	return texeff_map_names[map];
}

/* strnicmp (s, prefix, strlen (prefix)) == 0, ASCII only, as jsHexen2's
 * Q_strncasecmp: the texture and model names it compares are plain ASCII. */
static int TextEff_HasPrefix (const char *s, const char *prefix)
{
	for ( ; *prefix; s++, prefix++)
	{
		int	a = (unsigned char) *s, b = (unsigned char) *prefix;

		if (a >= 'A' && a <= 'Z')
			a += 'a' - 'A';
		if (b >= 'A' && b <= 'Z')
			b += 'a' - 'A';
		if (a != b)
			return 0;
	}
	return 1;
}

typedef struct
{
	const char	*prefix;
	int		value;
} texeff_prefix_t;

/* Mod_LoadFaces, jsHexen2.exe 0x424600.  The first chain runs for every
 * texture that is neither "sky*" nor "*"; the second runs after it and a
 * match there replaces the first's class.  Order is the exe's compare order
 * and matters: prefixes, first match wins.  What the names are in Raven's
 * maps (every BSP in pak0, pak1 and pak3 grepped, the textures viewed):
 *
 *   1-3  glass: rtex199, rtex018, rtex083, rtex467
 *   4    metal: rtex105, eviltex, rtex386, rtex201
 *   5-6  rusted metal: rtex099 .. ttex247
 *   7    shiny, no overlay: the animated +0 / +a fluids and
 *        mtex481, mtex482, rtex015, rtex047, rtex085, rtex518
 *   8-9  cracked stone: the Tibetan ttex3xx, marble, rpal316-320, ...
 *   10   stone, crackstone3: celtbrown, thronetex1, rtex1xx, rpal2xx ...
 */
static const texeff_prefix_t texeff_surf_chain1[] = {
	{ "rtex199", 1 }, { "rtex018", 2 },
	{ "rtex083", 3 }, { "rtex467", 3 },
	{ "rtex105", 4 }, { "eviltex", 4 }, { "rtex386", 4 }, { "rtex201", 4 },
	{ "rtex099", 5 }, { "rtex054", 5 }, { "rtex120", 5 }, { "rtex121", 5 },
	{ "rtex011", 5 }, { "rtex012", 5 }, { "rtex072", 5 }, { "rtex104", 5 },
	{ "rtex073", 6 }, { "rtex075", 6 }, { "rtex094", 6 }, { "rtex096", 6 },
	{ "rtex102", 6 }, { "rtex103", 6 }, { "rtex100", 6 }, { "rtex119", 6 },
	{ "ttex247", 6 },
	{ NULL, 0 }
};

static const texeff_prefix_t texeff_surf_chain2[] = {
	{ "+0air", 7 }, { "+0fire", 7 }, { "+0steam", 7 }, { "+0tria", 7 }, { "+0wat", 7 },
	{ "+aair", 7 }, { "+afire", 7 }, { "+asteam", 7 }, { "+atria", 7 }, { "+awat", 7 },
	{ "mtex481", 7 }, { "mtex482", 7 }, { "rtex015", 7 }, { "rtex047", 7 },
	{ "rtex085", 7 }, { "rtex518", 7 },
	{ "ttex376", 8 }, { "ttex386", 8 }, { "ttex387", 8 }, { "ttex388", 8 },
	{ "ttex389", 8 }, { "ttex390", 8 }, { "ttex391", 8 }, { "ttex392", 8 },
	{ "marble", 9 }, { "rpal316", 9 }, { "rpal317", 9 }, { "rpal318", 9 },
	{ "rpal319", 9 }, { "rpal320", 9 }, { "rtex010", 9 }, { "rtex074", 9 },
	{ "rtex095", 9 }, { "rtex097", 9 }, { "rtex122", 9 },
	{ "celtbrown", 10 }, { "marbleseam", 10 }, { "mtex510", 10 }, { "rpal239", 10 },
	{ "rpal281", 10 }, { "rpal282", 10 }, { "rpal314", 10 }, { "rpal315", 10 },
	{ "rtex123", 10 }, { "rtex126", 10 }, { "rtex129", 10 }, { "rtex130", 10 },
	{ "rtex131", 10 }, { "rtex348", 10 }, { "rtex466", 10 }, { "rtex513", 10 },
	{ "rtex514", 10 }, { "rtex520", 10 }, { "thronetex1", 10 },
	{ NULL, 0 }
};

static int TextEff_FirstPrefix (const texeff_prefix_t *t, const char *s)
{
	for ( ; t->prefix; t++)
	{
		if (TextEff_HasPrefix (s, t->prefix))
			return t->value;
	}
	return 0;
}

int TextEff_SurfaceClass (const char *texname)
{
	int	c;

	if (!texname || !*texname || *texname == '*' || TextEff_HasPrefix (texname, "sky"))
		return TEXEFF_SURF_NONE;
	c = TextEff_FirstPrefix (texeff_surf_chain2, texname);
	if (c)
		return c;
	return TextEff_FirstPrefix (texeff_surf_chain1, texname);
}

int TextEff_AnimSurfaceClass (const char *texname)
{
	char	base[16];
	int	i;

	if (!texname || texname[0] != '+' || !texname[1])
		return TextEff_SurfaceClass (texname);
	/* texture_t names are 16 bytes and may fill them, unterminated */
	for (i = 0; i < 15 && texname[i]; i++)
		base[i] = texname[i];
	base[i] = 0;
	if (base[1] >= '0' && base[1] <= '9')
		base[1] = '0';
	else if ((base[1] >= 'a' && base[1] <= 'j') || (base[1] >= 'A' && base[1] <= 'J'))
		base[1] = 'a';
	return TextEff_SurfaceClass (base);
}

/* The shiny pass (0x41a960) and the overlay pass (0x41b0e0), per class. */
#define NOMAP	TEXEFF_MAP_NONE
static const texeff_surfrule_t texeff_surf_rules[TEXEFF_SURF_COUNT] = {
	/* 0 */ { 0, { NOMAP, NOMAP }, TEXEFF_RUSTY_NONE, { NOMAP, NOMAP, NOMAP } },
	/* 1 */ { TEXEFF_SHINY_GLASS, { TEXEFF_MAP_SHINY, NOMAP },
		  TEXEFF_RUSTY_NONE, { NOMAP, NOMAP, NOMAP } },
	/* 2 */ { TEXEFF_SHINY_GLASS, { TEXEFF_MAP_SHINY, NOMAP },
		  TEXEFF_RUSTY_GLASS, { TEXEFF_MAP_SCRATCHGLASS, NOMAP, NOMAP } },
	/* 3 */ { TEXEFF_SHINY_GLASS, { TEXEFF_MAP_SHINY, NOMAP },
		  TEXEFF_RUSTY_GLASS, { TEXEFF_MAP_SCRATCHGLASS2, NOMAP, NOMAP } },
	/* 4 */ { TEXEFF_SHINY_METAL, { TEXEFF_MAP_SHINY2, TEXEFF_MAP_SHINY3 },
		  TEXEFF_RUSTY_NONE, { NOMAP, NOMAP, NOMAP } },
	/* 5 */ { TEXEFF_SHINY_RUSTED, { TEXEFF_MAP_SHINY2, TEXEFF_MAP_SHINY3 },
		  TEXEFF_RUSTY_METAL, { TEXEFF_MAP_RUSTMETAL, TEXEFF_MAP_RUSTMETAL2, NOMAP } },
	/* 6 */ { TEXEFF_SHINY_RUSTED, { TEXEFF_MAP_SHINY2, TEXEFF_MAP_SHINY3 },
		  TEXEFF_RUSTY_METAL, { TEXEFF_MAP_RUSTMETAL2, TEXEFF_MAP_RUSTMETAL, NOMAP } },
	/* 7 */ { TEXEFF_SHINY_STONE, { TEXEFF_MAP_SHINY3, TEXEFF_MAP_SHINY2 },
		  TEXEFF_RUSTY_NONE, { NOMAP, NOMAP, NOMAP } },
	/* 8 */ { TEXEFF_SHINY_CRACKED, { TEXEFF_MAP_SHINY3, TEXEFF_MAP_SHINY2 },
		  TEXEFF_RUSTY_STONE, { TEXEFF_MAP_CRACKSTONE, TEXEFF_MAP_CRACKSTONE2, NOMAP } },
	/* 9 */ { TEXEFF_SHINY_CRACKED, { TEXEFF_MAP_SHINY3, TEXEFF_MAP_SHINY2 },
		  TEXEFF_RUSTY_STONE, { TEXEFF_MAP_CRACKSTONE2, TEXEFF_MAP_CRACKSTONE, NOMAP } },
	/* 10 */ { TEXEFF_SHINY_STONE, { TEXEFF_MAP_SHINY3, TEXEFF_MAP_SHINY2 },
		  TEXEFF_RUSTY_STONE, { TEXEFF_MAP_CRACKSTONE3, TEXEFF_MAP_CRACKSTONE2,
					TEXEFF_MAP_CRACKSTONE } }
};
#undef NOMAP

const texeff_surfrule_t *TextEff_SurfaceRule (int surfclass)
{
	if (surfclass <= TEXEFF_SURF_NONE || surfclass >= TEXEFF_SURF_COUNT)
		return NULL;
	return &texeff_surf_rules[surfclass];
}

int TextEff_PickMap (const int *maps, int n, unsigned int loaded)
{
	int	i;

	for (i = 0; i < n; i++)
	{
		if (maps[i] >= 0 && maps[i] < TEXEFF_MAP_COUNT && (loaded & (1u << maps[i])))
			return maps[i];
	}
	return TEXEFF_MAP_NONE;
}

float TextEff_ShinyAlpha (float alpha)
{
	return (alpha >= 0.1f) ? alpha : 0.1f;
}

float TextEff_RustyScale (float scale)
{
	if (!(scale >= 0.1f))
		return 0.1f;
	if (scale > 16.0f)
		return 16.0f;
	return scale;
}

/* x87 FISTP under the default round-to-nearest-even, which is what the exe's
 * __ftol call does to the plane normal; GLSL's roundEven. */
static float TextEff_RoundEven (float x)
{
	float	r = floorf (x + 0.5f);

	if (r - x == 0.5f && fmodf (r, 2.0f) != 0.0f)
		r -= 1.0f;
	return r;
}

void TextEff_ShinyUV (const float view[3], const float normal[3], float f,
		      int normalize, float scale, float out[2])
{
	float	v[3], r[3], a[3], len, d;
	int	i;

	len = sqrtf (view[0] * view[0] + view[1] * view[1] + view[2] * view[2]);
	for (i = 0; i < 3; i++)
		v[i] = (len != 0.0f) ? view[i] / len : view[i];
	d = v[0] * normal[0] + v[1] * normal[1] + v[2] * normal[2];
	for (i = 0; i < 3; i++)
		r[i] = 2.0f * d * normal[i] - 0.2f * v[i];
	if (normalize)
	{
		len = sqrtf (r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
		if (len != 0.0f)
		{
			for (i = 0; i < 3; i++)
				r[i] /= len;
		}
	}
	for (i = 0; i < 3; i++)
		a[i] = fabsf (TextEff_RoundEven (normal[i]));
	out[0] = ((r[0] * normal[1] + r[1] * normal[2] + r[2] * normal[0]) * f + (1.0f - f)) * scale;
	out[1] = ((1.0f - f) - (r[0] * a[2] + r[1] * a[0] + r[2] * a[1]) * f) * scale;
}

/* The model classifier, jsHexen2.exe 0x426b50, flattened into one prefix
 * table that gives the same bits.  The exe's code is a chain of compares
 * with two exclusions (models/gauntlet and models/spllbook take the weapon
 * branch's glow flags but no chrome), and "models/cross" is a prefix of
 * "models/crossbow", so the Assassin's crossbow gets the arcyellow bit beside
 * its own weapon bit, and arcyellow, tested first, decides.  "models/snow"
 * likewise catches the snow leopard.  Every .mdl in pak0, pak1 and pak3, and
 * every prefix string in the exe, run through the exe's own code under an
 * emulator, gives these bits. */
static const texeff_prefix_t texeff_model_chrome[] = {
	{ "models/gauntlet", 0 },
	{ "models/spllbook", 0 },
	{ "models/crossbow", TEXEFF_CHROME_PLAYERWPN | TEXEFF_CHROME_ARCYELLOW },
	{ "models/v_assgr", TEXEFF_CHROME_PLAYERWPN },
	{ "models/scarabst", TEXEFF_CHROME_PLAYERWPN },
	{ "models/punchdgr", TEXEFF_CHROME_PLAYERWPN },
	{ "models/vorpal", TEXEFF_CHROME_PLAYERWPN },
	{ "models/axe", TEXEFF_CHROME_PLAYERWPN },
	{ "models/purifier", TEXEFF_CHROME_PLAYERWPN },
	{ "models/sickle", TEXEFF_CHROME_PLAYERWPN },
	{ "models/ravenstf", TEXEFF_CHROME_PLAYERWPN },
	{ "models/warhamer", TEXEFF_CHROME_PLAYERWPN },
	{ "models/icestaff", TEXEFF_CHROME_PLAYERWPN },
	{ "models/meteor", TEXEFF_CHROME_PLAYERWPN },
	{ "models/sunstaff", TEXEFF_CHROME_PLAYERWPN },
	{ "models/sucwp1.", TEXEFF_CHROME_PLAYERWPN },
	{ "models/sucwp2.", TEXEFF_CHROME_PLAYERWPN },
	{ "models/sucwp3.", TEXEFF_CHROME_PLAYERWPN },
	{ "models/sucwp4.", TEXEFF_CHROME_PLAYERWPN },
	{ "models/a_hboost", TEXEFF_CHROME_HEALTH },
	{ "models/i_hboost", TEXEFF_CHROME_HEALTH },
	{ "models/i_bmana", TEXEFF_CHROME_BLUMANA },
	{ "models/i_gmana", TEXEFF_CHROME_GRNMANA },
	{ "models/i_btmana", TEXEFF_CHROME_REDMANA },
	{ "models/a_", TEXEFF_CHROME_POWERUP },
	{ "models/i_", TEXEFF_CHROME_POWERUP },
	{ "models/w_", TEXEFF_CHROME_WEAPON },
	{ "models/archer", TEXEFF_CHROME_MONSTER },
	{ "models/imp", TEXEFF_CHROME_MONSTER },
	{ "models/necro", TEXEFF_CHROME_MONSTER },
	{ "models/spider", TEXEFF_CHROME_MONSTERTOXIC },
	{ "models/scorpion", TEXEFF_CHROME_MONSTERTOXIC },
	{ "models/gol", TEXEFF_CHROME_MONSTERSHINED },
	{ "models/goa", TEXEFF_CHROME_MONSTERSHINED },
	{ "models/g-head", TEXEFF_CHROME_MONSTERSHINED },
	{ "models/fish", TEXEFF_CHROME_MONSTERWATER },
	{ "models/hydra", TEXEFF_CHROME_MONSTERWATER },
	{ "models/medhead", TEXEFF_CHROME_MONSTERWATER },
	{ "models/medsnake", TEXEFF_CHROME_MONSTERWATER },
	{ "models/medusa", TEXEFF_CHROME_MONSTERWATER },
	{ "models/anglstat", TEXEFF_CHROME_STATUE },
	{ "models/athena", TEXEFF_CHROME_STATUE },
	{ "models/king", TEXEFF_CHROME_STATUE },
	{ "models/lion", TEXEFF_CHROME_STATUE },
	{ "models/mars", TEXEFF_CHROME_STATUE },
	{ "models/neptune", TEXEFF_CHROME_STATUE },
	{ "models/samurai", TEXEFF_CHROME_STATUE },
	{ "models/bellring", TEXEFF_CHROME_ARCYELLOW },
	{ "models/cross", TEXEFF_CHROME_ARCYELLOW },
	{ "models/gemlight", TEXEFF_CHROME_ARCYELLOW },
	{ "models/bench", TEXEFF_CHROME_INTERIOR },
	{ "models/burner", TEXEFF_CHROME_INTERIOR },
	{ "models/candle", TEXEFF_CHROME_INTERIOR },
	{ "models/castrch", TEXEFF_CHROME_INTERIOR },
	{ "models/cauldron", TEXEFF_CHROME_INTERIOR },
	{ "models/cflmtrch", TEXEFF_CHROME_INTERIOR },
	{ "models/chest1", TEXEFF_CHROME_INTERIOR },
	{ "models/cube", TEXEFF_CHROME_INTERIOR },
	{ "models/fountain", TEXEFF_CHROME_INTERIOR },
	{ "models/lantern", TEXEFF_CHROME_INTERIOR },
	{ "models/pot", TEXEFF_CHROME_INTERIOR },
	{ "models/rflmtrch", TEXEFF_CHROME_INTERIOR },
	{ "models/snow", TEXEFF_CHROME_INTERIOR },
	{ "models/puzzle/", TEXEFF_CHROME_PUZZLE },
	{ NULL, 0 }
};

unsigned int TextEff_ModelChrome (const char *modelname)
{
	if (!modelname)
		return 0;
	return (unsigned int) TextEff_FirstPrefix (texeff_model_chrome, modelname);
}

/* The chrome pass, 0x415a60: the bits in the order it tests them, each with
 * its gl_*_chrome strength, gl_*_chromescale and map.  A map2 row binds
 * Shinymodel2 when that loaded; every row starts from Shinymodel, or
 * Shinymodel2 when only that one loaded.  The two drifting rows move the uv
 * by ((sin (t k) + 1) / 2, (cos (t k) + 1) / 2). */
static const char *const texeff_chrome_scale_names[TEXEFF_CHROME_SCALES] = {
	"powerup", "weapon", "health", "blumana", "grnmana", "redmana", "bonus",
	"monster", "monstertoxic", "monstershined", "monsterwater",
	"statue", "arcyellow", "interior", "playerwpn", "pazzles"
};

static const texeff_chromerule_t texeff_chrome_rules[] = {
	{ TEXEFF_CHROME_POWERUP,	TEXEFF_CHROMEGROUP_POWER,	0, 0, 0.0f },
	{ TEXEFF_CHROME_WEAPON,		TEXEFF_CHROMEGROUP_WEAPON,	1, 0, 0.0f },
	{ TEXEFF_CHROME_HEALTH,		TEXEFF_CHROMEGROUP_BONUS,	2, 1, 0.0f },
	{ TEXEFF_CHROME_BLUMANA,	TEXEFF_CHROMEGROUP_BONUS,	3, 0, 0.0f },
	{ TEXEFF_CHROME_GRNMANA,	TEXEFF_CHROMEGROUP_BONUS,	4, 1, 0.0f },
	{ TEXEFF_CHROME_REDMANA,	TEXEFF_CHROMEGROUP_BONUS,	5, 0, 0.0f },
	{ TEXEFF_CHROME_BONUS,		TEXEFF_CHROMEGROUP_BONUS,	6, 0, 0.0f },
	{ TEXEFF_CHROME_MONSTER,	TEXEFF_CHROMEGROUP_MONSTER,	7, 0, 0.0f },
	{ TEXEFF_CHROME_MONSTERTOXIC,	TEXEFF_CHROMEGROUP_MONSTER,	8, 1, 0.1f },
	{ TEXEFF_CHROME_MONSTERSHINED,	TEXEFF_CHROMEGROUP_MONSTER,	9, 0, 0.0f },
	{ TEXEFF_CHROME_MONSTERWATER,	TEXEFF_CHROMEGROUP_MONSTER,	10, 1, 0.2f },
	{ TEXEFF_CHROME_STATUE,		TEXEFF_CHROMEGROUP_INTERIOR,	11, 0, 0.0f },
	{ TEXEFF_CHROME_ARCYELLOW,	TEXEFF_CHROMEGROUP_INTERIOR,	12, 0, 0.0f },
	{ TEXEFF_CHROME_INTERIOR,	TEXEFF_CHROMEGROUP_INTERIOR,	13, 0, 0.0f },
	{ TEXEFF_CHROME_PLAYERWPN,	TEXEFF_CHROMEGROUP_PLAYER,	14, 0, 0.0f },
	{ TEXEFF_CHROME_PUZZLE,		TEXEFF_CHROMEGROUP_POWER,	15, 0, 0.0f },
	{ 0, 0, 0, 0, 0.0f }
};

const texeff_chromerule_t *TextEff_ChromeRule (unsigned int bits)
{
	const texeff_chromerule_t	*r;

	for (r = texeff_chrome_rules; r->bit; r++)
	{
		if (bits & r->bit)
			return r;
	}
	return NULL;
}

const char *TextEff_ChromeScaleName (int i)
{
	if (i < 0 || i >= TEXEFF_CHROME_SCALES)
		return NULL;
	return texeff_chrome_scale_names[i];
}

void TextEff_ChromeDrift (float spin, double t, float out[2])
{
	if (spin == 0.0f || !(t == t))
	{
		out[0] = out[1] = 0.0f;
		return;
	}
	out[0] = (float) ((sin (t * spin) + 1.0) * 0.5);
	out[1] = (float) ((cos (t * spin) + 1.0) * 0.5);
}

void TextEff_ChromeUV (const float eye[3], const float pos[3], const float normal[3],
		       float scale, const float drift[2], float out[2])
{
	float	v[3], len, d, ry, rz;
	int	i;

	for (i = 0; i < 3; i++)
		v[i] = eye[i] - pos[i];
	len = sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (len != 0.0f)
	{
		for (i = 0; i < 3; i++)
			v[i] /= len;
	}
	d = v[0] * normal[0] + v[1] * normal[1] + v[2] * normal[2];
	ry = 2.0f * d * normal[1] - 0.2f * v[1];
	rz = 2.0f * d * normal[2] - 0.2f * v[2];
	out[0] = (ry + 1.0f) * 0.5f * scale + drift[0];
	out[1] = (0.5f - rz * 0.5f) * scale + drift[1];
}
