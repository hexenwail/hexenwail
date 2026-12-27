/*
 * draw_charset.h -- per-glyph variants of gfx/menu/conchars.lmp
 *
 * Pure byte work, no engine state: every charset loader (gl_draw.c for the GL
 * and SDL_GPU renderers, draw.c for the software one) keeps the charset as
 * loaded and asks this file for the variant the player picked.  Kept apart so
 * it can be gate-tested without SDL or a renderer
 * (engine/tests/draw_charset_test.c).
 *
 * The atlas is 256x128 palette indices, 8x8 glyphs, 32 to a row: glyph g's
 * top-left pixel is at ((g >> 5) << 11) + ((g & 31) << 3), the same address
 * Draw_Character computes.  Glyphs 256-511 are the highlight set.
 *
 * Copyright (C) 2026  Hexenwail contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef H2_DRAW_CHARSET_H
#define H2_DRAW_CHARSET_H

#define	CHARSET_W		256
#define	CHARSET_H		128
#define	CHARSET_BYTES		(CHARSET_W * CHARSET_H)
#define	CHARSET_HI_OFS		(CHARSET_BYTES / 2)
#define	CHARSET_HI_FIRST	256	/* first highlight glyph */
#define	CHARSET_HI_GLYPHS	256

enum
{
	CHARSET_VARIANT_ORIGINAL = 0,	/* the charset exactly as loaded */
	CHARSET_VARIANT_YELLOW = 1,	/* Inky's yellow highlight font */
	CHARSET_VARIANT_COUNT
};

/* FNV-1a 64 of glyph g's 64 pixels, rows top to bottom.  Returns 0 when the
 * glyph does not lie wholly inside the first size bytes. */
unsigned long long Charset_GlyphHash (const unsigned char *atlas, int size, int g);

/* Copy size bytes of orig to out (they may be the same buffer), then replace
 * every highlight glyph whose hash equals match[g - 256] with the same glyph
 * from repl_hi, the replacement's 16384-byte upper half.  Glyphs that do not
 * lie wholly inside size are copied but never replaced.  Returns the number
 * of glyphs whose bytes changed. */
int Charset_Remap (unsigned char *out, const unsigned char *orig, int size,
		   const unsigned long long *match, const unsigned char *repl_hi);

/* Charset_Remap against the stock red highlight set, with the variant's
 * replacement art.  CHARSET_VARIANT_ORIGINAL (or an unknown variant) copies
 * orig unchanged, which is how turning the option off restores the charset. */
int Draw_ApplyCharsetVariant (unsigned char *out, const unsigned char *orig,
			      int size, int variant);

#endif	/* H2_DRAW_CHARSET_H */
