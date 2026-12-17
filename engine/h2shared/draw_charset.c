/*
 * draw_charset.c -- per-glyph variants of gfx/menu/conchars.lmp
 *
 * See draw_charset.h.  Includes no engine header on purpose, so the gate test
 * links this file alone.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <string.h>

#include "draw_charset.h"
#include "conchars_yellow.h"

static int Charset_GlyphOffset (int g)
{
	return ((g >> 5) << 11) + ((g & 31) << 3);
}

/* The glyph's last pixel is 7 rows and 7 columns past its first. */
static int Charset_GlyphFits (int size, int g)
{
	return g >= 0 && g < 2 * CHARSET_HI_GLYPHS &&
	       Charset_GlyphOffset (g) + 7 * CHARSET_W + 7 < size;
}

unsigned long long Charset_GlyphHash (const unsigned char *atlas, int size, int g)
{
	unsigned long long	h = 0xcbf29ce484222325ULL;
	const unsigned char	*p;
	int			x, y;

	if (!atlas || !Charset_GlyphFits (size, g))
		return 0;
	p = atlas + Charset_GlyphOffset (g);
	for (y = 0; y < 8; y++, p += CHARSET_W)
	{
		for (x = 0; x < 8; x++)
		{
			h ^= p[x];
			h *= 0x100000001b3ULL;
		}
	}
	return h;
}

int Charset_Remap (unsigned char *out, const unsigned char *orig, int size,
		   const unsigned long long *match, const unsigned char *repl_hi)
{
	int	g, y, ofs, differs, changed = 0;

	if (!out || !orig || size <= 0)
		return 0;
	if (out != orig)
		memmove (out, orig, (size_t)size);
	if (!match || !repl_hi)
		return 0;

	for (g = CHARSET_HI_FIRST; g < CHARSET_HI_FIRST + CHARSET_HI_GLYPHS; g++)
	{
		if (!Charset_GlyphFits (size, g))
			continue;
		if (Charset_GlyphHash (out, size, g) != match[g - CHARSET_HI_FIRST])
			continue;	/* a mod's own art for this glyph: keep it */
		ofs = Charset_GlyphOffset (g);
		differs = 0;
		for (y = 0; y < 8; y++)
		{
			unsigned char		*d = out + ofs + y * CHARSET_W;
			const unsigned char	*s = repl_hi + ofs - CHARSET_HI_OFS + y * CHARSET_W;

			if (memcmp (d, s, 8))
			{
				memcpy (d, s, 8);
				differs = 1;
			}
		}
		changed += differs;
	}
	return changed;
}

int Draw_ApplyCharsetVariant (unsigned char *out, const unsigned char *orig,
			      int size, int variant)
{
	switch (variant)
	{
	case CHARSET_VARIANT_YELLOW:
		return Charset_Remap (out, orig, size, conchars_red_hash, conchars_yellow_hi);
	default:
		return Charset_Remap (out, orig, size, NULL, NULL);
	}
}
