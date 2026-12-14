/*
 * texteff.h -- jsHexen2 TextEff/ effect maps: naming, sequences, timing
 *
 * jsHexen2 texture packs (jeank's retexture, #785) ship a DATA1/TextEff/
 * folder of effect maps.  The jsHexen2 source is not public; what is known
 * comes from the pack's files and the strings in jsHexen2.exe, which looks up
 * "TextEff/caust%02i" and then "TextEff/caust%i" (the same pair for cross and
 * blood), plus "TextEff/detail".  #808.
 *
 * Pure logic, no engine state: the GL side (gl_texteff.c) and the client's
 * damage hook (view.c, which the software web build compiles too) share it,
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

/* Caustic frames advance at this rate and wrap: 32 frames loop in 2 s. */
#define	TEXTEFF_CAUSTIC_FPS	16.0

/* World units one caustic tile covers.  The procedural pattern repeats about
 * every 104 units (engine/shaders/caustics.inc); a 64x64 frame over 128 units
 * keeps the bands a similar size. */
#define	TEXTEFF_CAUSTIC_TILE	128.0f

/*
 * The name of frame `index` of `base` ("caust", "cross", "blood"), without an
 * extension: variant 0 is the zero-padded "TextEff/caust05", variant 1 the
 * plain "TextEff/caust5".  Returns 0 when variant 1 would repeat variant 0
 * (index 10 and up, or a negative index), so a caller probing both never
 * probes one name twice; 1 otherwise.  buf is always terminated.
 */
int	TextEff_FrameName (char *buf, size_t size, const char *base, int index, int variant);

/*
 * Image loader callback: decode `name` (no extension) and return an opaque
 * handle, or 0 when nothing is on disk.  The GL side decodes through
 * IMG_LoadExternalTexture and uploads, and returns the texture name.
 */
typedef unsigned int (*texteff_load_fn) (const char *name, void *ctx);

/*
 * Frame `index` of `base`: the zero-padded name first, then the plain one,
 * exactly jsHexen2's order.  0 when neither loads.
 */
unsigned int	TextEff_LoadFrame (const char *base, int index, texteff_load_fn load, void *ctx);

/*
 * Frames 0, 1, 2 ... of `base` into out[], stopping at the first index that
 * loads under neither name or at max.  Returns how many loaded; 0 means the
 * effect has no art and falls back to its built-in behaviour.
 */
int	TextEff_LoadSequence (const char *base, unsigned int *out, int max,
			      texteff_load_fn load, void *ctx);

/* The caustic frame to show at time t (seconds) out of count frames.  0 for
 * count < 1 or a negative t. */
int	TextEff_CausticFrame (double t, int count);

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
 * by the renderer each frame.  Semantics (jsHexen2's own are not known):
 *
 *   - a hit of `amount` (0..1) restarts the fade at full strength;
 *   - the overlay shows strength * (1 - elapsed / duration), so it is gone
 *     `duration` seconds after the last hit;
 *   - a hit keeps the image already showing while that one is still above
 *     half its strength, so rapid hits (lava, a lightning stream) thicken
 *     one splatter instead of flickering between images; otherwise it takes
 *     the image `pick` selects (a random number from the caller);
 *   - strength never drops on a new hit: it is the larger of the new amount
 *     and what was still showing.
 *
 * Time is the client's game clock, which restarts at 0 on every map: a start
 * time in the future means a stale hit from the previous map and reads as 0.
 */
typedef struct texteff_blood_s
{
	double	start;		/* time of the last hit; < 0 when there has been none */
	float	strength;	/* 0..1 at `start` */
	int	pick;		/* image selector, taken modulo the frame count */
} texteff_blood_t;

void	TextEff_BloodReset (texteff_blood_t *b);
void	TextEff_BloodHit (texteff_blood_t *b, double now, float amount, float duration, int pick);
/* 0..1, already faded; multiply by the alpha cvar to draw. */
float	TextEff_BloodStrength (const texteff_blood_t *b, double now, float duration);

/*
 * The 0..1 amount of one svc_damage event: blood is what reached health,
 * armor what the armor soaked.  Armor-only hits draw no blood (0).  A hit
 * of 20 or more health shows at full strength, the smallest at about half:
 * the pack's splatters are dark and mostly see-through already, and fainter
 * than half does not read against a dark level.
 */
float	TextEff_BloodAmount (int armor, int blood);

#endif	/* H2_TEXTEFF_H */
