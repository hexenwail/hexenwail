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
		snprintf (buf, size, TEXTEFF_DIR "%s%02i", base, index);
		return 1;
	}
	snprintf (buf, size, TEXTEFF_DIR "%s%i", base, index);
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
	int	n;

	for (n = 0; n < max; n++)
	{
		out[n] = TextEff_LoadFrame (base, n, load, ctx);
		if (!out[n])
			break;
	}
	return n;
}

int TextEff_CausticFrame (double t, int count)
{
	if (count < 1 || !(t >= 0.0))
		return 0;
	return (int) fmod (floor (t * TEXTEFF_CAUSTIC_FPS), (double) count);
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

void TextEff_BloodHit (texteff_blood_t *b, double now, float amount, float duration, int pick)
{
	float	left;

	if (!(amount > 0.0f))
		return;
	if (amount > 1.0f)
		amount = 1.0f;
	left = TextEff_BloodStrength (b, now, duration);
	if (left <= 0.5f * b->strength || left <= 0.0f)
		b->pick = pick < 0 ? -pick : pick;
	b->strength = (left > amount) ? left : amount;
	b->start = now;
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
