/* partscript.h -- FTEQW and DarkPlaces scripted particle effects (#1304 R1)
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef __PARTSCRIPT_H
#define __PARTSCRIPT_H

#include <stddef.h>

/* partscript.c reads FTEQW r_part and DarkPlaces effectinfo and runs the
 * particles they describe: spawning, trails and the per-frame step. No engine
 * dependency (no GL, no cvars, no filesystem), so tools/test_partscript.py
 * compiles it verbatim and fuzzes the parser.  r_partscript.c is the engine
 * side: r_particledesc, loading configs and effectinfo.txt, the hooks in r_part.c
 * that hand a built-in effect to a scripted one, textures and drawing.
 *
 * The semantics are FTEQW's (engine/client/p_script.c), keyword for keyword
 * where a keyword is supported; USAGE.md lists the subset. */

#define PS_MAX_EFFECTS		512	/* effect blocks, '+' chain links included */
#define PS_NAME_LEN		64
#define PS_PATH_LEN		64
#define PS_MAX_RAMP		16
#define PS_MAX_TOKENS		16	/* words read from one statement */
#define PS_TOKEN_LEN		128	/* longer words are cut, not overrun */
#define PS_MAX_ASSOC_DEPTH	64	/* assoc / '+' links followed from one effect */
#define PS_MAX_SPAWN		4096	/* particles one call may ask for */

typedef enum
{
	PS_TYPE_NORMAL,		/* textured billboard */
	PS_TYPE_SPARK,		/* thin streak along the velocity */
	PS_TYPE_SPARKFAN,	/* triangle along the velocity */
	PS_TYPE_TEXTUREDSPARK,	/* textured quad stretched along the velocity */
	PS_TYPE_BEAM,		/* ribbon joining one spawn call's particles */
	PS_TYPE_INVISIBLE	/* decals and the rest we do not draw */
} ps_type_t;

typedef enum	/* FTEQW blendmode_t, same order and same GL factors */
{
	PS_BLEND_BLEND,		/* SRC_ALPHA, ONE_MINUS_SRC_ALPHA */
	PS_BLEND_BLENDCOLOUR,	/* SRC_COLOR, ONE_MINUS_SRC_COLOR */
	PS_BLEND_ADDA,		/* SRC_ALPHA, ONE */
	PS_BLEND_ADDC,		/* SRC_COLOR, ONE */
	PS_BLEND_SUBTRACT,	/* SRC_ALPHA, ONE_MINUS_SRC_COLOR */
	PS_BLEND_INVMODA,	/* ZERO, ONE_MINUS_SRC_ALPHA */
	PS_BLEND_INVMODC,	/* ZERO, ONE_MINUS_SRC_COLOR */
	PS_BLEND_PREMUL		/* ONE, ONE_MINUS_SRC_ALPHA */
} ps_blend_t;

typedef enum	/* FTEQW's SM_*, same order */
{
	PS_SPAWN_BOX,
	PS_SPAWN_CIRCLE,
	PS_SPAWN_BALL,
	PS_SPAWN_SPIRAL,
	PS_SPAWN_TRACER,
	PS_SPAWN_TELEBOX,
	PS_SPAWN_LAVASPLASH,
	PS_SPAWN_UNICIRCLE,
	PS_SPAWN_FIELD,		/* parsed, spawns as box */
	PS_SPAWN_DISTBALL
} ps_spawn_t;

typedef enum
{
	PS_RAMP_NONE,
	PS_RAMP_NEAREST,
	PS_RAMP_LERP,
	PS_RAMP_DELTA
} ps_rampmode_t;

/* ps_effect_t.flags */
#define PS_F_VELOCITY		1	/* anything that can move it */
#define PS_F_FRICTION		2
#define PS_F_WORLDSPACERAND	4	/* orgwrand / velwrand / velbias */
#define PS_F_CITRACER		8
#define PS_F_LOADED		16	/* defined, and reachable by name or chain */
#define PS_F_CHAINLINK		32	/* a layered effect: found only through assoc */
#define PS_F_EFFECTINFO		64	/* time and alpha are independent ranges */
#define PS_F_UNDERWATER		128
#define PS_F_OVERWATER		256

typedef struct
{
	float	rgb[3];
	float	alpha;
	float	scale;
} ps_ramp_t;

typedef struct
{
	char	name[PS_NAME_LEN];
	char	texname[PS_PATH_LEN];
	char	assocname[PS_NAME_LEN];	/* resolved into assoc by PS_Finish */
	int	flags;

	int	type, blend, spawnmode, rampmode;
	int	premul;			/* 0, 1 premultiplied, 2 premultiplied add */
	int	nearest;

	float	s1, t1, s2, t2;
	float	texsstride;
	int	randsmax;

	float	count, countrand, countextra, countspacing;

	float	scale, scalerand, scaledelta;
	float	scalefactor, invscalefactor;
	float	stretch, minstretch;

	float	alpha, alpharand, alphachange;
	float	die, randdie;

	float	veladd, randomveladd, orgadd, randomorgadd;
	float	velwrand[3], velbias[3], orgwrand[3], orgbias[3];
	float	areaspread, areaspreadvert;
	float	spawnvel, spawnvelvert;
	float	spawnparam1, spawnparam2;
	float	spawnchance;

	float	gravity;
	float	friction[3];

	float	rgb[3], rgbrand[3], rgbrandsync[3], rgbchange[3];
	float	rgbchangetime;
	int	colorindex, colorrand;	/* colorindex -1: use rgb */

	int		nramp;
	ps_ramp_t	ramp[PS_MAX_RAMP];

	float	rotationstartmin, rotationstartrand;
	float	rotationmin, rotationrand;

	int	assoc;			/* effect index, or -1 */

	/* runtime, owned by the step and the engine glue */
	float	countoverflow;		/* trail count carried between calls */
	int	first;			/* this effect's live particles, or -1 */
	int	texture;		/* engine-side texture slot, -1 none */
} ps_effect_t;

#define PS_HASH_SIZE	1024	/* power of two, > PS_MAX_EFFECTS */

typedef struct
{
	ps_effect_t	effects[PS_MAX_EFFECTS];
	int		numeffects;
	short		hash[PS_HASH_SIZE];	/* effect index + 1, 0 empty */
	const unsigned char *palette;	/* 768 bytes for colorindex / rampindex, may be NULL */

	/* what the parse noticed, for the console and the tests */
	int		unknown_keywords;
	int		ignored_keywords;	/* recognised, not supported here */
	int		dropped_effects;	/* past PS_MAX_EFFECTS */
	int		unterminated;		/* a block with no closing brace */
} ps_config_t;

typedef void (*ps_warn_fn) (void *ctx, int line, const char *msg);

/* Start empty.  palette (768 bytes, kept, not copied) may be NULL: palette
 * colours then read as grey ramps. */
void	PS_Init (ps_config_t *cfg, const unsigned char *palette);

/* Add one config file's r_part blocks.  buf need not be NUL-terminated:
 * nothing past buf[len - 1] is read.  An effect named again replaces the
 * earlier definition; '+name' appends to name's chain.  Lines that are not
 * r_part blocks (the console commands FTEQW configs carry) are skipped.
 * Returns the number of effect blocks read.  warn may be NULL. */
int	PS_Parse (ps_config_t *cfg, const char *buf, size_t len, ps_warn_fn warn, void *ctx);

/* Read a DarkPlaces effectinfo.txt, optionally with particles/particlefont.txt.
 * Both buffers have explicit lengths. Repeated effect names within this file
 * add layers; the first occurrence replaces any earlier config's definition. */
int	PS_ParseEffectInfo (ps_config_t *cfg, const char *buf, size_t len,
			    const char *font, size_t fontlen, ps_warn_fn warn, void *ctx);

/* After all files: resolve assoc names, break assoc cycles, build the name hash. */
void	PS_Finish (ps_config_t *cfg);

/* Case-insensitive, chain links excluded.  -1 when not defined. */
int	PS_Find (const ps_config_t *cfg, const char *name);

/* ------------------------------------------------------------------ */
/* Particles                                                           */
/* ------------------------------------------------------------------ */

typedef struct
{
	float		org[3];
	float		vel[3];
	float		rgba[4];
	float		scale;
	float		angle, rotationspeed;
	float		s1, t1, s2, t2;
	float		die;		/* absolute time */
	float		beamdist;	/* beam texture s, distance along the chain */
	int		next;		/* in its effect's list, or the free list */
	int		prev;		/* beam: the particle this one joins, -1 none */
	unsigned int	prevserial;	/* ...and its serial, so a reused slot is no link */
	unsigned int	serial;
	short		effect;
} ps_particle_t;

typedef struct
{
	ps_config_t	*cfg;
	ps_particle_t	*particles;
	int		maxparticles;
	int		freelist;
	int		active;		/* live particles, all effects */
	int		numactiveeffects;
	short		activeeffects[PS_MAX_EFFECTS]; /* nonempty lists in draw order */
	unsigned int	nextserial;
	unsigned int	rng;
	float		time;		/* the clock die is measured against */
	unsigned int	spawn_refused;	/* particles asked for with the pool full */
	int		(*inwater) (const float org[3]); /* optional, only for water-gated layers */
} ps_state_t;

/* storage is maxparticles ps_particle_t; nothing is allocated here. */
void	PS_StateInit (ps_state_t *st, ps_config_t *cfg, ps_particle_t *storage,
		      int maxparticles, unsigned int seed);
void	PS_Clear (ps_state_t *st);

/* One point effect, FTEQW's P_RunParticleEffectType.  dir may be NULL (the
 * effect then spawns along -z with veladd unscaled), and a zero dir zeroes
 * veladd as FTEQW does.  coloroverride >= 0 replaces the head effect's
 * colorindex for this call: the generic pe_default / peN_E fallbacks, which
 * FTEQW tints with the palette colour the game asked for.  Returns the
 * particles spawned. */
int	PS_RunEffect (ps_state_t *st, int effect, const float org[3], const float dir[3],
		      float count, int coloroverride);

/* A trail from start to end, FTEQW's P_ParticleTrailSpawn without the trail
 * state: each call starts afresh at start, as the built-in trails do.
 * timeinterval feeds a count-per-second trail; step-per-distance ignores it. */
int	PS_RunTrail (ps_state_t *st, int effect, const float start[3], const float end[3],
		     float timeinterval, int coloroverride);

/* 0 .. 1 from the state's generator, for callers that build a spawn's
 * velocity or origin around PS_RunEffect (the peN_ and weather boxes). */
float	PS_Random (ps_state_t *st);

/* Advance every particle by frametime and set the clock to now; kill the
 * dead.  frametime 0 (paused) still kills what died. */
void	PS_Update (ps_state_t *st, float now, float frametime);

/* Billboard half-size factor for a normal particle at view depth `depth`,
 * as FTEQW's R_AddTexturedParticle computes it (before its 1.5 view-axis
 * scale). */
float	PS_BillboardScale (const ps_effect_t *e, const ps_particle_t *p, float depth);

#endif	/* __PARTSCRIPT_H */
