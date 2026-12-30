/*
 * texteff.h -- jsHexen2 TextEff/ effect maps: naming, sequences, timing
 *
 * jsHexen2 texture packs (jeank's retexture, #785) ship a DATA1/TextEff/
 * folder of effect maps.  The sequence order and optional blood-screen
 * behaviour follow jeank's jsHexen2 1.21.01 gl_scr_effect.c.  #808, #904.
 *
 * Pure logic, no engine state: the GL side (gl_texteff.c) and the client's
 * damage hook (cl_view.rs, which the software web build compiles too) share it,
 * and engine/tests/texteff_test.c gate-tests it without SDL or a renderer.
 * Image decoding is the caller's, through a callback, so nothing here links
 * against img_load.c.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef H2_TEXTEFF_H
#define H2_TEXTEFF_H

#include <stddef.h>

/* The folder, spelled as jsHexen2 and the pack spell it.  The filesystem
 * resolves the case (FS_ResolveCasePath), so "texteff/" on disk works too. */
#define	TEXTEFF_DIR		"TextEff/"

/* Upper bounds on the numbered sets.  The v38 pack ships caust00-31,
 * cross00-17 and blood00-07; the bounds leave room for a bigger pack. */
#define	TEXTEFF_MAX_CAUSTICS	64
#define	TEXTEFF_MAX_CROSSHAIRS	100
#define	TEXTEFF_MAX_BLOOD	32

/* Native playback advances at 16 fps.  Mode 2 loops the set once a second. */
#define	TEXTEFF_CAUSTIC_FPS	16.0
#define	TEXTEFF_CAUSTIC_JS	2
#define	TEXTEFF_DETAIL_JS	2

/* World units one caustic tile covers.  The procedural pattern repeats about
 * every 104 units (engine/shaders/caustics.inc); a 64x64 frame over 128 units
 * keeps the bands a similar size. */
#define	TEXTEFF_CAUSTIC_TILE	128.0f

/*
 * The name of frame `index` of `base` ("caust", "cross", "blood"), without an
 * extension: variant 0 is the plain "TextEff/caust5", variant 1 the padded
 * "TextEff/caust05".  Returns 0 when variant 1 would repeat variant 0
 * (index 10 and up, or a negative index), so a caller probing both never
 * probes one name twice; 1 otherwise.  buf is always terminated.
 */
int	TextEff_FrameName (char *buf, size_t size, const char *base, int index, int variant);

/*
 * Image loader callback: decode `name` (no extension) and return an opaque
 * handle, or 0 on a missing or unreadable frame.  The GL side decodes through
 * IMG_LoadExternalTexture and uploads, and returns the texture name.
 */
typedef unsigned int (*texteff_load_fn) (const char *name, void *ctx);

/*
 * Frame `index` of `base`: the plain name first, then the zero-padded one,
 * exactly jsHexen2's order.  0 when neither loads.
 */
unsigned int	TextEff_LoadFrame (const char *base, int index, texteff_load_fn load, void *ctx);

/*
 * Scan [0, max) in numeric order, skipping gaps.  Returns the count of
 * successful loads and packs their handles into out[] (NULL for a loader
 * retaining its own frames).
 */
int	TextEff_LoadSequence (const char *base, unsigned int *out, int max,
			      texteff_load_fn load, void *ctx);

/* Frame at time t (seconds) in the compacted set, by r_caustics_texture.
 * Returns 0 for procedural mode, no frames or invalid time. */
int	TextEff_CausticFrame (double t, int count, int mode);

/* jsHexen2 uses whole repeats per base tile. Wet faces take the caustic
 * frame instead of grain; glass and metal also skip grain when dry. */
int	TextEff_DetailRepeats (float scale);
int	TextEff_DetailMaterial (int surfclass);

/*
 * Caustic frames are drawn as a modulate around their own average
 * (engine/shaders/caustics.inc CausticsModulate), so the floor keeps its
 * brightness and the pattern carries the effect.  The renderer re-centres
 * the frames before upload: TextEff_MeanLuma accumulates the Rec. 601
 * luminance of `npix` RGBA texels into *sum / *count (call it once per frame
 * of the set), and TextEff_CenterOnMean shifts every channel so that mean
 * lands on 128, clamped to 0..255.  0.5 in the shader is then "average".
 */
void	TextEff_MeanLuma (const unsigned char *rgba, int npix, double *sum, double *count);
void	TextEff_CenterOnMean (unsigned char *rgba, int npix, double mean);

/*
 * The client's own random numbers (xorshift32), for the blood screen's image
 * pick.  Not rand(): libc's stream is the one the server's gamecode draws
 * from (PF_random in a listen server), and a damage event must not move it.
 * *state must be nonzero; 0 is replaced by a fixed seed.
 */
unsigned int	TextEff_Rand (unsigned int *state);

/*
 * Blood screen state.  One per client, written on every damage event, read
 * by the renderer each frame.  Hexenwail's native behaviour:
 *
 *   - a hit of `amount` (0..1) restarts the fade at full strength;
 *   - the overlay shows strength * (1 - elapsed / duration), so it is gone
 *     `duration` seconds after the last hit;
 *   - a hit keeps the image already showing while that one is still above
 *     half its strength, so rapid hits (lava, a lightning stream) thicken
 *     the image `pick` selects (a nonnegative random number from the caller);
 *     the image `pick` selects (a random number from the caller);
 *   - strength never drops on a new hit: it is the larger of the new amount
 *     and what was still showing.
 *
 * Time is the client's game clock, which restarts at 0 on every map: a start
 * time in the future means a stale hit from the previous map and reads as 0.
 *
 * r_bloodscreen 2 instead restarts a countdown and takes a fresh pick on
 * EVERY damage message, including armour-only hits.  It uses render frame
 * time, not game time, and caps rather than multiplies the fading alpha.
 */
#define TEXTEFF_BLOOD_JS 2

typedef struct texteff_blood_s
{
	double	start;		/* time of the last hit; < 0 when there has been none */
	float	strength;	/* 0..1 at `start` */
	double	remaining;	/* jsHexen2: seconds of drawn frames left */
	int	pick;		/* image selector, taken modulo the frame count */
} texteff_blood_t;

void	TextEff_BloodReset (texteff_blood_t *b);
void	TextEff_BloodHit (texteff_blood_t *b, int mode, double now, int armor, int blood,
			  float duration, int pick);
/* Call once per drawable frame (not in an intermission or without art).
 * Returns the final opacity; alpha is the user's setting clamped to [0,1]. */
float	TextEff_BloodFrame (texteff_blood_t *b, int mode, double now, double frametime,
			    float duration, float alpha);
/* 0..1, already faded; multiply by the alpha cvar to draw. */
float	TextEff_BloodStrength (const texteff_blood_t *b, double now, float duration);

/*
 * The native 0..1 amount of one svc_damage event: blood is what reached health,
 * armor what the armor soaked.  Armor-only hits draw no blood (0).  A hit
 * of 20 or more health shows at full strength, the smallest at about half:
 * the pack's splatters are dark and mostly see-through already, and fainter
 * than half does not read against a dark level.
 */
float	TextEff_BloodAmount (int armor, int blood);

/* ------------------------------------------------------------------------
 * Shiny / rusty world surfaces and chrome alias models (#809).
 *
 * The rules below were read out of jsHexen2.exe (2010 build, the one the v38
 * pack ships): Mod_LoadFaces at 0x424600 classifies every world texture by
 * name, Mod_LoadAliasModel's helper at 0x426b50 every model, the shiny pass
 * at 0x41a960 and the overlay pass at 0x41b0e0 draw the surfaces, and the
 * chrome pass at 0x415a60 the models.  The tables in texteff.rs carry the
 * per-row detail; tools/test_texteff_chrome.py and engine/tests/texteff_test.c
 * pin them.
 * ------------------------------------------------------------------------ */

/* jsHexen2's surface classes, 0 for none.  Its own numbers, kept so the
 * tables read against the disassembly. */
enum
{
	TEXEFF_SURF_NONE = 0,
	TEXEFF_SURF_GLASS1,		/* 1  shiny, no overlay */
	TEXEFF_SURF_GLASS2,		/* 2  shiny + scratchglass */
	TEXEFF_SURF_GLASS3,		/* 3  shiny + scratchglass2 */
	TEXEFF_SURF_METAL,		/* 4  shiny2 */
	TEXEFF_SURF_RUSTED1,		/* 5  shiny2 + rustmetal */
	TEXEFF_SURF_RUSTED2,		/* 6  shiny2 + rustmetal2 */
	TEXEFF_SURF_SHINY,		/* 7  shiny3, no overlay */
	TEXEFF_SURF_CRACKED1,		/* 8  shiny3 + crackstone */
	TEXEFF_SURF_CRACKED2,		/* 9  shiny3 + crackstone2 */
	TEXEFF_SURF_STONE,		/* 10 shiny3 + crackstone3 */
	TEXEFF_SURF_COUNT
};

/* The cvar group a class reads its shine alpha and scale from: jsHexen2's
 * gl_shiny{glass,metal,metalrusted,cracked,}{alpha,scale}. */
enum
{
	TEXEFF_SHINY_GLASS,
	TEXEFF_SHINY_METAL,
	TEXEFF_SHINY_RUSTED,
	TEXEFF_SHINY_CRACKED,
	TEXEFF_SHINY_STONE,		/* gl_shinyalpha / gl_shinyscale, no qualifier */
	TEXEFF_SHINY_GROUPS
};

/* The overlay scale group: gl_rusty{glass,metal,}scale. */
enum
{
	TEXEFF_RUSTY_NONE = -1,
	TEXEFF_RUSTY_GLASS,
	TEXEFF_RUSTY_METAL,
	TEXEFF_RUSTY_STONE,		/* gl_rustyscale, no qualifier */
	TEXEFF_RUSTY_GROUPS
};

/* The effect maps, in the order R_TextEff_Apply loads them.  The names are
 * jsHexen2's lookups, TEXTEFF_DIR plus TextEff_MapName (). */
enum
{
	TEXEFF_MAP_SHINY,		/* TextEff/shiny */
	TEXEFF_MAP_SHINY2,
	TEXEFF_MAP_SHINY3,
	TEXEFF_MAP_RUSTMETAL,
	TEXEFF_MAP_RUSTMETAL2,
	TEXEFF_MAP_CRACKSTONE,
	TEXEFF_MAP_CRACKSTONE2,
	TEXEFF_MAP_CRACKSTONE3,
	TEXEFF_MAP_SCRATCHGLASS,
	TEXEFF_MAP_SCRATCHGLASS2,
	TEXEFF_MAP_SHINYMODEL,
	TEXEFF_MAP_SHINYMODEL2,
	TEXEFF_MAP_SHINYWATER,
	TEXEFF_MAP_COUNT
};

#define TEXEFF_MAP_NONE		(-1)

const char	*TextEff_MapName (int map);

/* A world texture's class from its name, jsHexen2's rule exactly: nothing
 * for "sky*" or "*" (liquid) names, else the first chain (classes 1-6) and
 * then the second (7-10), which overrides it; each entry is a
 * case-insensitive PREFIX of the given length, first match wins.  So
 * "marbleseam" is class 9, matched by "marble" before its own entry. */
int	TextEff_SurfaceClass (const char *texname);

/* The class a texture_t gets.  jsHexen2 classifies a surface by the texture
 * the map gave it, so an animated "+0wat" face keeps class 7 through every
 * frame it shows.  Hexenwail binds per animation frame, so every frame of a
 * "+" sequence takes its sequence's first frame's class: "+3wat" is classified
 * as "+0wat", "+cwat" as "+awat".  Anything else is TextEff_SurfaceClass. */
int	TextEff_AnimSurfaceClass (const char *texname);

/* What a class draws with.  shiny_maps[] / overlay_maps[] are the maps in
 * jsHexen2's fallback order, TEXEFF_MAP_NONE padded: the first one loaded is
 * used, none loaded means that half is off. */
typedef struct
{
	int	shiny_group;			/* TEXEFF_SHINY_* */
	int	shiny_maps[2];
	int	rusty_group;			/* TEXEFF_RUSTY_*, NONE: no overlay */
	int	overlay_maps[3];
} texeff_surfrule_t;

/* NULL for TEXEFF_SURF_NONE or out of range. */
const texeff_surfrule_t	*TextEff_SurfaceRule (int surfclass);

/* The first of maps[0..n) whose bit is set in `loaded` (1 << TEXEFF_MAP_*),
 * TEXEFF_MAP_NONE when none is. */
int	TextEff_PickMap (const int *maps, int n, unsigned int loaded);

/* The shine's strength, jsHexen2's floor: the alpha cvar, or 0.1 when it is
 * below that (or not a number). */
float	TextEff_ShinyAlpha (float alpha);

/* The overlay's texcoord scale, clamped to jsHexen2's 0.1 .. 16 (0.1 for a
 * value that is not a number). */
float	TextEff_RustyScale (float scale);

/*
 * The shine's texture coordinate for one point, jsHexen2's shiny pass with
 * every quantity in the surface's own (entity-local) space:
 *
 *   v = normalize (eye - point),  N the face normal (unit),  d = v . N
 *   r = 2 d N - 0.2 v,  normalized when `normalize` is set
 *   a = |round (N)|
 *   s = ((r . N.yzx) f + (1 - f)) * scale
 *   t = ((1 - f) - (r . a.zxy) f) * scale
 *
 * with f the distance factor.  engine/shaders/texteff.inc's ShinyUV is the
 * same expression per fragment; the gate pins the two together.
 */
void	TextEff_ShinyUV (const float view[3], const float normal[3], float f,
			 int normalize, float scale, float out[2]);

/* Chrome categories: the bits jsHexen2 sets on a model by name, in the order
 * its chrome pass tests them (the first set bit decides). */
#define TEXEFF_CHROME_POWERUP		0x0001
#define TEXEFF_CHROME_WEAPON		0x0002
#define TEXEFF_CHROME_BONUS		0x0004	/* tested, never set by any name */
#define TEXEFF_CHROME_MONSTER		0x0008
#define TEXEFF_CHROME_MONSTERTOXIC	0x0010
#define TEXEFF_CHROME_MONSTERSHINED	0x0020
#define TEXEFF_CHROME_MONSTERWATER	0x0040
#define TEXEFF_CHROME_STATUE		0x0080
#define TEXEFF_CHROME_ARCYELLOW		0x0100
#define TEXEFF_CHROME_INTERIOR		0x0200
#define TEXEFF_CHROME_PLAYERWPN		0x0400
#define TEXEFF_CHROME_PUZZLE		0x0800
#define TEXEFF_CHROME_HEALTH		0x1000
#define TEXEFF_CHROME_BLUMANA		0x2000
#define TEXEFF_CHROME_GRNMANA		0x4000
#define TEXEFF_CHROME_REDMANA		0x8000

/* The six strength cvars (gl_*_chrome) the categories share. */
enum
{
	TEXEFF_CHROMEGROUP_POWER,
	TEXEFF_CHROMEGROUP_WEAPON,
	TEXEFF_CHROMEGROUP_BONUS,
	TEXEFF_CHROMEGROUP_MONSTER,
	TEXEFF_CHROMEGROUP_INTERIOR,
	TEXEFF_CHROMEGROUP_PLAYER,
	TEXEFF_CHROMEGROUPS
};

/* A model's category bits from its name ("models/imp.mdl"), jsHexen2's rule:
 * a case-insensitive prefix table, first match wins.  0: no chrome. */
unsigned int	TextEff_ModelChrome (const char *modelname);

/* How the category that decides for `bits` draws. */
typedef struct
{
	unsigned int	bit;		/* the deciding TEXEFF_CHROME_* bit */
	int		group;		/* TEXEFF_CHROMEGROUP_*, the strength cvar */
	int		scale;		/* index of its gl_*_chromescale, TextEff_ChromeScaleName */
	int		map2;		/* 1: Shinymodel2 first (else Shinymodel first) */
	float		spin;		/* rad/s of the uv drift, 0 for none */
} texeff_chromerule_t;

#define TEXEFF_CHROME_SCALES	16

/* NULL when bits has no category. */
const texeff_chromerule_t	*TextEff_ChromeRule (unsigned int bits);

/* jsHexen2's gl_<name>_chromescale for scale index i, "monstertoxic" etc. */
const char	*TextEff_ChromeScaleName (int i);

/* The chrome map's uv drift at time t for a rule's spin (jsHexen2's toxic and
 * water monsters): ((sin (t k) + 1) / 2, (cos (t k) + 1) / 2), or (0, 0). */
void	TextEff_ChromeDrift (float spin, double t, float out[2]);

/*
 * The chrome map's texture coordinate for one vertex, jsHexen2's chrome pass
 * in model space:
 *
 *   v = normalize (eye - pos),  n the vertex normal,  d = v . n
 *   r = 2 d n - 0.2 v
 *   s = (r.y + 1) / 2 * scale + drift.s
 *   t = (1/2 - r.z / 2) * scale + drift.t
 *
 * The CPU arm of GL_DrawAliasFrame calls this per vertex; sskeletal_vert's
 * ChromeUV (texteff.inc) is the same expression.
 */
void	TextEff_ChromeUV (const float eye[3], const float pos[3], const float normal[3],
			  float scale, const float drift[2], float out[2]);

#endif	/* H2_TEXTEFF_H */
