/* r_rtlights.h -- realtime lights taken from a map's entity lump (GitHub #158)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef __R_RTLIGHTS_H
#define __R_RTLIGHTS_H

#include <math.h>

/* docs/design/realtime-lighting.md is the plan this is slice 1 of.
 *
 * r_rtlights_parse.c turns an entity lump into the lights the map's light
 * compiler lit it with, so a realtime pass can reproduce the baked look
 * before it improves on it.  It is plain C with no engine dependency, so
 * tools/test_rtlights_parse.py compiles it verbatim.  gl_rtlights.c is the
 * engine side: it runs the parse on a new map, drops lights in solid, and
 * owns the cvars and the r_rtlights_show debug view. */

#define RTL_MAX_LIGHTS		2048	/* kept per map; retail's most is cath's 420 */
#define RTL_MAX_ENTITIES	8192	/* entities read for target matching */
#define RTL_NAME		32	/* light.exe's target / targetname width */

/* utils/light: DEFAULTLIGHTLEVEL, and the two globals no Hexen II retail
 * map was compiled away from (scalecos, rangescale; light.c). */
#define RTL_DEFAULT_LIGHT	300
#define RTL_SCALECOS		0.5f
#define RTL_RANGESCALE		0.5f
/* A spotlight with no "angle": light.exe's 20 degree half-angle. */
#define RTL_SPOT_DEFAULT_HALF	20.0f
/* First style light.exe hands a switchable (targetname, no style) light. */
#define RTL_FIRST_SWITCH_STYLE	32
#define RTL_MAX_STYLE		255

/* Brush models *1 .. *n a lump can mark as shadow casters (ericw-tools
 * _shadow); retail's most submodels is under 300. */
#define RTL_MAX_SUBMODELS	4096

/* Farthest any light reaches (tyrlite's 1/x lights never reach zero). */
#define RTL_MAX_RADIUS		4096.0f

/* r_coronas (#1304 L6).  A light's corona is its flare's intensity, 0 for
 * none; its corona size the flare's radius as a fraction of the light's
 * reach.  "_corona" and "_coronasize" set them, as DarkPlaces' .rtlights
 * columns do; "pflags" bit 2 (DarkPlaces' and FTE's PFLAGS_CORONA) asks for
 * corona 1.  A light with neither "_corona" nor that flag gets RTL_CORONA_SOURCE when its
 * classname is a light the player can see burning (RTL_CoronaClass: the
 * torches, flames, gems and globes), and 0 when it is not -- a plain "light"
 * is a mapper's invisible fill, and a flare in mid-air would mark it.
 * RTL_CORONA_SIZE is FTE's default coronascale. */
#define RTL_CORONA_SOURCE	1.0f
#define RTL_CORONA_SIZE		0.25f
#define RTL_PFLAGS_NOSHADOW	1
#define RTL_PFLAGS_CORONA	2

/* rtlight_t.formula: tyrlite / ericw-tools "delay", modern lumps only. */
#define RTL_FORMULA_LINEAR	0	/* light - d */
#define RTL_FORMULA_INVERSE	1	/* light * 128 / d */
#define RTL_FORMULA_INVERSE2	2	/* light * 16384 / d^2 */
#define RTL_FORMULA_NONE	3	/* light */
#define RTL_FORMULA_INVERSE2B	5	/* light * 16384 / (d + 128)^2 */

/* rtlight_t.flags */
#define RTL_SPOT	1	/* cone toward a target or along mangle */
#define RTL_COLORED	2	/* colour from its own _color key */
#define RTL_TORCHCOLOR	4	/* colour from jsh2color's classname table */
#define RTL_DARK	8	/* negative light: subtracts (tyrlite) */
#define RTL_LITTINT	16	/* white, tinted from the .lit under it (gl_rtlights.c) */
#define RTL_NOSHADOW	32	/* entity pflags 1 or .rtlights ! prefix */

typedef struct {
	float	origin[3];
	float	light;		/* light.exe intensity, signed */
	float	radius;		/* where it stops adding (RTL_Reach) */
	float	color[3];	/* 0..1, white when the map gives none */
	float	spotdir[3];	/* unit, light -> lit point, RTL_SPOT only */
	float	spotcos;	/* lit iff dot (spotdir, dir) >= spotcos */
	float	anglescale;	/* light.exe scalecos, or _anglescale */
	float	atten;		/* distance scale: "wait", or from _falloff; 1 */
	int	formula;	/* RTL_FORMULA_* */
	int	style;		/* lightstyle, 0..RTL_MAX_STYLE */
	int	flags;
	int	entnum;		/* BSP entity index or one-based .rtlights line */
	int	leaf;		/* PVS bit for the origin, set by R_RTLights_NewMap */
	float	corona;		/* flare intensity, 0 = none (r_coronas) */
	float	coronasize;	/* flare radius over `radius` */
	float	fademin, fademax;	/* camera distances; zero max disables */
	float	viewfade;	/* computed by selection for the current cluster */
	char	classname[RTL_NAME];
} rtlight_t;

/* Keep inactive sources in the map list for inspection, but don't let
 * them displace a contributing light. Signed colours can subtract. */
static inline int RTL_HasOutput (const rtlight_t *l)
{
	return l->radius > 0.0f && (l->color[0] != 0 || l->color[1] != 0 || l->color[2] != 0);
}

/* Map lights and their coronas must cross the fade cutoff together. */
static inline double RTL_ViewDistance (const float origin[3], const float eye[3])
{
	double x = (double)origin[0] - eye[0];
	double y = (double)origin[1] - eye[1];
	double z = (double)origin[2] - eye[2];

	return sqrt (x*x + y*y + z*z);
}

static inline float RTL_DistanceFade (const rtlight_t *l, double dist)
{
	if (!l->fademax || dist <= l->fademin)
		return 1.0f;
	if (dist >= l->fademax)
		return 0.0f;
	return (float)((l->fademax - dist) / ((double)l->fademax - l->fademin));
}

/* rtworld_t.flags: what worldspawn and the lump ask for beyond point
 * lights.  RTW_EXTRAS marks lighting a realtime pass cannot rebuild from
 * entities alone (surface lights, bounce, a sun dome), so the design doc's
 * hybrid mode keeps the baked lightmap for it. */
#define RTW_SUN		1	/* _sunlight with a direction: slice 4's CSM */
#define RTW_MINLIGHT	2	/* worldspawn light / _minlight */
#define RTW_EXTRAS	4
#define RTW_MODERN	8	/* a key starts with '_': tyrlite / ericw-tools rules */
#define RTW_TRUNCATED	16	/* more BSP entities than the target table holds */
#define RTW_STYLE_OVERFLOW 32	/* ran out of automatic switch styles */

typedef struct {
	int	numlights;
	int	numentities;
	int	overflow;	/* lights past maxlights, not kept */
	int	badrows, firstbad;	/* malformed .rtlights records, first line */
	int	flags;
	int	numsuns;	/* ericw-tools _sun lights; the first is the sun */
	float	minlight;	/* in light.exe units, pre-rangescale */
	float	minlight_color[3];
	float	sunlight;
	float	sun_color[3];
	float	sun_dir[3];	/* unit, the direction the light travels */
	float	sun_anglescale;	/* the sun's (1 - s) + s cos: its _sun light's
				 * _anglescale, else worldspawn's, else 0.5 */
	/* Bit n: brush model *n casts the map's light (ericw-tools _shadow 1).
	 * Raven's light.exe and jsh2color traced the world model alone, and
	 * ericw-tools a brush entity only when it says _shadow. */
	unsigned char	casters[RTL_MAX_SUBMODELS / 8];
	int	numcasters;	/* distinct inline models marked in casters */
} rtworld_t;

/* Parses `ents`, writing at most `maxlights` lights to `out` and the
 * worldspawn summary to `world`.  `litcolors` is true when the map's
 * lighting came with a .lit: jsh2color tinted its torches orange, so the
 * realtime torches are tinted the same.  Returns world->numlights. */
int	RTL_ParseEntities (const char *ents, int litcolors,
			   rtlight_t *out, int maxlights, rtworld_t *world);

/* Consumes writable .rtlights text line by line. Replaces only the point
 * lights, leaving entity-derived world settings and casters intact. */
int	RTL_ImportLights (char *text, rtlight_t *out, int maxlights, rtworld_t *world);

/* What one light adds at a point, in light.exe's own units before
 * rangescale and the 255 clamp: the reference the shaders are checked
 * against.  `n` is the unit surface normal. */
float	RTL_Contribution (const rtlight_t *l, const float p[3], const float n[3]);

/* Did the compiler let brush model `name` ("*n") shadow the map's lights?
 * False for the world, for anything not a brush submodel, and for every
 * brush entity of a lump that marks none. */
int	RTL_BrushCasts (const rtworld_t *world, const char *name);

/* gl_rtlights.c, the engine side.  Count is 0 until R_RTLights_NewMap has
 * run for the current cl.worldmodel. */
void	R_RTLights_Init (void);		/* cvars and commands, from R_Init */
void	R_RTLights_NewMap (void);	/* extract the new map's lights, from R_NewMap */
void	R_RTLights_DrawDebug (void);	/* r_rtlights_show, from R_RenderScene */
int	R_RTLights_Count (void);
const rtlight_t	*R_RTLights_Get (int i);
const rtworld_t	*R_RTLights_World (void);
/* Slice 2, the realtime world (r_rtworld).  Shading: r_rtworld is on and
 * the set is this world's.  Select writes this frame's active lights, at
 * most `max`, best first, from the view's PVS and frustum; call it after
 * R_SetFrustum.  LightmapScale is r_rtworld_lightmaps clamped to 0..1, and
 * MinLight the compiler's minlight floor in luxel units at style 0's
 * current value. */
int	R_RTLights_Shading (void);	/* boolean; the parser has no qboolean */
int	R_RTLights_Select (const rtlight_t **out, int max);
float	R_RTLights_LightmapScale (void);
void	R_RTLights_MinLight (float out[3]);
/* Slice 4, the sun.  True when r_rtworld shades a map with a sun (or
 * r_rtsun names one): `tosun` the unit vector toward it, `color` what it
 * adds to a luxel it reaches square on, in R_RTLights_MinLight's units
 * (light * rangescale * style 0 * colour), `anglescale` its (1 - s) + s cos. */
int	R_RTLights_Sun (float tosun[3], float color[3], float *anglescale);
/* Slice 3's casters: RTL_BrushCasts for this world's lump. */
int	R_RTLights_BrushCasts (const char *name);

#endif	/* __R_RTLIGHTS_H */
