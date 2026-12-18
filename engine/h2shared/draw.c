/*
 * draw.c
 * This is the only file outside the refresh that touches the vid buffer.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */


#include "quakedef.h"
#include "hashindex.h"
#include "r_shared.h"
#include "draw_charset.h"

typedef struct {
	vrect_t	rect;
	int		width;
	int		height;
	byte	*ptexbytes;
	int		rowbytes;
} rectdesc_t;

static rectdesc_t	r_rectdesc;

static byte	*draw_smallchars;	// Small characters for status bar
static byte	*draw_chars;		// 8*8 graphic characters
static byte	*draw_chars_orig;	// draw_chars as loaded, for scr_conchars_yellow
static int	draw_chars_size;
static qpic_t	*draw_backtile;
#if defined(DRAW_LOADINGSKULL)
static qpic_t	*draw_disc[MAX_DISC] =
{
	NULL	// make the first one null for sure
};
#endif

qboolean	draw_reinit = false;

//=============================================================================
/* Support Routines */

typedef struct cachepic_s
{
	char		name[MAX_QPATH];
	cache_user_t	cache;
} cachepic_t;

#define	MAX_CACHED_PICS		256
static cachepic_t	menu_cachepics[MAX_CACHED_PICS];
static int		menu_numcachepics;
static hashindex_t	hash_cachepics;


static void Draw_PicCheckError (void *ptr, const char *name)
{
	if (!ptr)
		Sys_Error ("Failed to load %s", name);
}


qpic_t	*Draw_PicFromWad (const char *name)
{
	return (qpic_t *) W_GetLumpName(name);
}

/*
================
Draw_CachePic
================
*/
qpic_t	*Draw_CachePic (const char *path)
{
	cachepic_t	*pic;
	int			i, key;
	qpic_t		*dat;

	key = Hash_GenerateKeyString (&hash_cachepics, path, true);
	for (i = Hash_First(&hash_cachepics, key); i != -1; i = Hash_Next(&hash_cachepics, i))
	{
		pic = &menu_cachepics[i];
		if (!strcmp (path, pic->name))
			break;
	}
	if (i == -1)
	{
		if (menu_numcachepics == MAX_CACHED_PICS)
			Sys_Error ("menu_numcachepics == MAX_CACHED_PICS");
		Hash_Add (&hash_cachepics, key, menu_numcachepics);
		pic = &menu_cachepics[menu_numcachepics];
		menu_numcachepics++;
		q_strlcpy (pic->name, path, MAX_QPATH);
	}

	dat = (qpic_t *) Cache_Check (&pic->cache);
	if (dat)
		return dat;

//
// load the pic from disk
//
	FS_LoadCacheFile (path, &pic->cache, NULL);

	dat = (qpic_t *)pic->cache.data;
	Draw_PicCheckError (dat, path);
	SwapPic (dat);

	return dat;
}

#if !defined(DRAW_PROGRESSBARS)
/*
================
Draw_CacheLoadingPic
like Draw_CachePic() but only for loading.lmp
with its progress bars eliminated.
================
*/
static const char ls_path[] = "gfx/menu/loading.lmp";
qpic_t	*Draw_CacheLoadingPic (void)
{
	cachepic_t	*pic;
	int			i, key;
	qpic_t		*dat;

	key = Hash_GenerateKeyString (&hash_cachepics, ls_path, true);
	for (i = Hash_First(&hash_cachepics, key); i != -1; i = Hash_Next(&hash_cachepics, i))
	{
		pic = &menu_cachepics[i];
		if (!strcmp (ls_path, pic->name))
			break;
	}
	if (i == -1)
	{
		if (menu_numcachepics == MAX_CACHED_PICS)
			Sys_Error ("menu_numcachepics == MAX_CACHED_PICS");
		Hash_Add (&hash_cachepics, key, menu_numcachepics);
		pic = &menu_cachepics[menu_numcachepics];
		menu_numcachepics++;
		q_strlcpy (pic->name, ls_path, MAX_QPATH);
	}

	dat = (qpic_t *) Cache_Check (&pic->cache);
	if (dat)
		return dat;

//
// load the pic from disk
//
	FS_LoadCacheFile (ls_path, &pic->cache, NULL);

	dat = (qpic_t *)pic->cache.data;
	Draw_PicCheckError (dat, ls_path);
	SwapPic (dat);

	if (fs_filesize != 17592 || dat->width != 157 || dat->height != 112)
		return dat;

	/* kill the progress slot pixels between rows [85:103] */
	memmove(dat->data + 157*85, dat->data + 157*104, 157*(112 - 104));
	dat->height -= (104 - 85);

	return dat;
}
#endif	/* !DRAW_PROGRESSBARS */


#if FULLSCREEN_INTERMISSIONS
/*
================
Draw_CachePicResize
New function by Pa3PyX; will load a pic resizing it (needed for intermissions)
================
*/
qpic_t *Draw_CachePicResize (const char *path, int targetWidth, int targetHeight)
{
	cachepic_t *pic;
	int i, j, key;
	int sourceWidth, sourceHeight;
	qpic_t *dat, *temp;

	key = Hash_GenerateKeyString (&hash_cachepics, path, true);
	for (i = Hash_First(&hash_cachepics, key); i != -1; i = Hash_Next(&hash_cachepics, i))
	{
		pic = &menu_cachepics[i];
		if (!strcmp (path, pic->name))
			break;
	}
	if (i == -1)
	{
		if (menu_numcachepics == MAX_CACHED_PICS)
			Sys_Error("menu_numcachepics == MAX_CACHED_PICS");
		Hash_Add (&hash_cachepics, key, menu_numcachepics);
		pic = &menu_cachepics[menu_numcachepics];
		menu_numcachepics++;
		q_strlcpy(pic->name, path, MAX_QPATH);
	}
	dat = (qpic_t *) Cache_Check(&pic->cache);
	if (dat)
	{
		if (targetWidth == dat->width && targetHeight == dat->height)
			return dat;
		else
			Cache_Free (&pic->cache);
	}
	// Allocate original data temporarily
	temp = (qpic_t *)FS_LoadTempFile(path, NULL);
	Draw_PicCheckError (temp, path);
	SwapPic(temp);
	/* I wish Carmack would thought of something more intuitive than
	   out-of-bounds array for storing image data */
	Cache_Alloc(&pic->cache, targetWidth * targetHeight * sizeof(byte) + sizeof(qpic_t), path);
	dat = (qpic_t *)pic->cache.data;
	if (!dat)
		Sys_Error("%s: failed to load %s (cache flushed prematurely)", __thisfunc__, path);
	dat->width = targetWidth;
	dat->height = targetHeight;
	sourceWidth = temp->width;
	sourceHeight = temp->height;
	for (j = 0; j < targetHeight; j++)
	{
		for (i = 0; i < targetWidth; i++)
		{
			dat->data[i + targetWidth * j] = temp->data[(i * sourceWidth / targetWidth) + sourceWidth * (j * sourceHeight / targetHeight)];
		}
	}
	return dat;
}
#endif	/* FULLSCREEN_INTERMISSIONS */

/*
===============
Draw_RefreshCharset

Rebuild draw_chars from the charset as loaded, in the scr_conchars_yellow
variant.  Draw_Character reads draw_chars every frame, so this takes effect
on the next one.
===============
*/
void Draw_RefreshCharset (void)
{
	if (!draw_chars || !draw_chars_orig)
		return;
	Draw_ApplyCharsetVariant (draw_chars, draw_chars_orig, draw_chars_size,
				  scr_conchars_yellow.integer ? CHARSET_VARIANT_YELLOW
							     : CHARSET_VARIANT_ORIGINAL);
}

/*
===============
Draw_Init
===============
*/
void Draw_Init (void)
{
#if defined(DRAW_LOADINGSKULL)
	int		i;
	char	temp[MAX_QPATH];

	if (!draw_reinit)
	{
		for (i = 0; i < MAX_DISC; i++)
			draw_disc[i] = NULL;
	}
	// Do this backwards so we don't try and draw the
	// skull as we are loading
	for (i = MAX_DISC - 1; i >= 0; i--)
	{
		if (draw_disc[i])
			free (draw_disc[i]);
		q_snprintf(temp, sizeof(temp), "gfx/menu/skull%d.lmp", i);
		draw_disc[i] = (qpic_t *)FS_LoadMallocFile (temp, NULL);
	//	Draw_PicCheckError (draw_disc[i], temp);
		if (draw_disc[i])
			SwapPic (draw_disc[i]);
	}
#endif	/* DRAW_LOADINGSKULL */

	/* conchars, backtile and the loading disc come from the C heap, not the
	 * 256 KB secondary zone, whose size a mod's bigger files must not be
	 * able to exceed into a Sys_Error at startup.  GitHub #126. */
	if (draw_chars)
		free (draw_chars);
	draw_chars = FS_LoadMallocFile ("gfx/menu/conchars.lmp", NULL);
	Draw_PicCheckError (draw_chars, "gfx/menu/conchars.lmp");

	// SoT/karma2 mods have larger charset but it's raw data, NOT a qpic with header
	// Accept both standard 32768 and larger sizes as raw character data
	if (fs_filesize < 256*128) {
		Sys_Error ("gfx/menu/conchars.lmp: bad size (%d bytes, expected at least %d).",
			fs_filesize, 256*128);
	}
	Con_DPrintf("conchars.lmp: loaded %d bytes (raw charset data)\n", fs_filesize);

	if (draw_chars_orig)
		free (draw_chars_orig);
	draw_chars_size = (int) fs_filesize;
	draw_chars_orig = (byte *) malloc (draw_chars_size);
	if (!draw_chars_orig)
		Sys_Error ("gfx/menu/conchars.lmp: out of memory");
	memcpy (draw_chars_orig, draw_chars, draw_chars_size);
	Draw_RefreshCharset ();

	draw_smallchars = (byte *) W_GetLumpName("tinyfont");

	if (draw_backtile)
		free (draw_backtile);
	draw_backtile = (qpic_t	*)FS_LoadMallocFile ("gfx/menu/backtile.lmp", NULL);
	Draw_PicCheckError (draw_backtile, "gfx/menu/backtile.lmp");
	SwapPic (draw_backtile);

	r_rectdesc.width = draw_backtile->width;
	r_rectdesc.height = draw_backtile->height;
	r_rectdesc.ptexbytes = draw_backtile->data;
	r_rectdesc.rowbytes = draw_backtile->width;

	if (!draw_reinit)
		Hash_Allocate (&hash_cachepics, MAX_CACHED_PICS);

#if defined(WEBSOFT)
	Draw_SoftWebInit ();
#endif
}

/*
===============
Draw_ReInit
Delete and reload textures that read during engine's
init phase which may be changed by mods and purge all
others, i.e. map/model textures.
Should NEVER be called when a map is active: Only
intended to be called upon a game directory change.
===============
*/
void Draw_ReInit (void)
{
	int	temp;

	temp = scr_disabled_for_loading;
	scr_disabled_for_loading = true;
	draw_reinit = true;

	W_LoadWadFile ("gfx.wad");
	Draw_Init();
	SCR_Init();
	Sbar_Init();

	draw_reinit = false;
	scr_disabled_for_loading = temp;
}

static int draw_char_threshold = 16;

void Draw_SetCharacterAlpha (float a)
{
	draw_char_threshold = Stipple_Threshold (a);
}

static const byte *Draw_GlyphSource (unsigned int num)
{
	return draw_chars + ((num & 511) >> 5)*2048 + (num & 31)*8;
}

static inline void Draw_GlyphPixel (byte *dest, int x, int y, byte c)
{
	if (draw_char_threshold < 16 && !Stipple_Passes (x, y, draw_char_threshold))
		return;
	if (r_pixbytes == 2)
		*(unsigned short *)dest = d_8to16table[c];
	else if (trans_level == 1)
		*dest = mainTransTable[(*dest << 8) + c];
	else if (trans_level == 2)
		*dest = mainTransTable[(c << 8) + *dest];
	else
		*dest = c;
}

/*
================
Draw_Character

Draws one 8*8 graphics character with 0 being transparent.
It can be clipped to the top of the screen to allow the console to be
smoothly scrolled off.
================
*/
void Draw_Character (int x, int y, unsigned int num)
{
	const byte	*source;
	int		drawline;
	int		col;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if (!draw_char_threshold || y <= -8)
		return;

	if (y > vid.height - 8 || x < 0 || x > vid.width - 8)
		return;

	source = Draw_GlyphSource (num);

	if (y < 0)
	{	// clipped
		drawline = 8 + y;
		source -= 256*y;
		y = 0;
	}
	else
		drawline = 8;

	/* Keep the usual opaque blits below. During a fade, stipple in
	 * framebuffer coordinates, after canvas translation and clipping. */
	if (draw_char_threshold < 16)
	{
		byte *dest = vid.conbuffer + y*vid.conrowbytes + x*r_pixbytes;
		while (drawline--)
		{
			for (col = 0; col < 8; col++)
			{
				byte c = source[col];
				if (c)
					Draw_GlyphPixel (dest + col*r_pixbytes, x + col, y, c);
			}
			y++;
			source += 256;
			dest += vid.conrowbytes;
		}
		return;
	}

	if (r_pixbytes == 1)
	{
		byte *dest = vid.conbuffer + y*vid.conrowbytes + x;
		switch (trans_level)
		{
		case 0:
			while (drawline--)
			{
				if (source[0])
					dest[0] = source[0];
				if (source[1])
					dest[1] = source[1];
				if (source[2])
					dest[2] = source[2];
				if (source[3])
					dest[3] = source[3];
				if (source[4])
					dest[4] = source[4];
				if (source[5])
					dest[5] = source[5];
				if (source[6])
					dest[6] = source[6];
				if (source[7])
					dest[7] = source[7];
				source += 256;
				dest += vid.conrowbytes;
			}
			break;
		case 1:
			while (drawline--)
			{
				if (source[0])
					dest[0] = mainTransTable[(((unsigned int)dest[0])<<8) + source[0]];
				if (source[1])
					dest[1] = mainTransTable[(((unsigned int)dest[1])<<8) + source[1]];
				if (source[2])
					dest[2] = mainTransTable[(((unsigned int)dest[2])<<8) + source[2]];
				if (source[3])
					dest[3] = mainTransTable[(((unsigned int)dest[3])<<8) + source[3]];
				if (source[4])
					dest[4] = mainTransTable[(((unsigned int)dest[4])<<8) + source[4]];
				if (source[5])
					dest[5] = mainTransTable[(((unsigned int)dest[5])<<8) + source[5]];
				if (source[6])
					dest[6] = mainTransTable[(((unsigned int)dest[6])<<8) + source[6]];
				if (source[7])
					dest[7] = mainTransTable[(((unsigned int)dest[7])<<8) + source[7]];
				source += 256;
				dest += vid.conrowbytes;
			}
			break;
		case 2:
			while (drawline--)
			{
				if (source[0])
					dest[0] = mainTransTable[(((unsigned int)source[0])<<8) + dest[0]];
				if (source[1])
					dest[1] = mainTransTable[(((unsigned int)source[1])<<8) + dest[1]];
				if (source[2])
					dest[2] = mainTransTable[(((unsigned int)source[2])<<8) + dest[2]];
				if (source[3])
					dest[3] = mainTransTable[(((unsigned int)source[3])<<8) + dest[3]];
				if (source[4])
					dest[4] = mainTransTable[(((unsigned int)source[4])<<8) + dest[4]];
				if (source[5])
					dest[5] = mainTransTable[(((unsigned int)source[5])<<8) + dest[5]];
				if (source[6])
					dest[6] = mainTransTable[(((unsigned int)source[6])<<8) + dest[6]];
				if (source[7])
					dest[7] = mainTransTable[(((unsigned int)source[7])<<8) + dest[7]];
				source += 256;
				dest += vid.conrowbytes;
			}
			break;
		}
	}
	else /* r_pixbytes == 2 */
	{
		// FIXME: pre-expand to native format?
		unsigned short *dest = (unsigned short *)
				((byte *)vid.conbuffer + y*vid.conrowbytes + (x<<1));
		// FIXME: transparency bits are missing
		while (drawline--)
		{
			if (source[0])
				dest[0] = d_8to16table[source[0]];
			if (source[1])
				dest[1] = d_8to16table[source[1]];
			if (source[2])
				dest[2] = d_8to16table[source[2]];
			if (source[3])
				dest[3] = d_8to16table[source[3]];
			if (source[4])
				dest[4] = d_8to16table[source[4]];
			if (source[5])
				dest[5] = d_8to16table[source[5]];
			if (source[6])
				dest[6] = d_8to16table[source[6]];
			if (source[7])
				dest[7] = d_8to16table[source[7]];

			source += 256;
			dest += vid.conrowbytes / 2;
		}
	}
}

/*
================
Draw_MakeQuakePic

The framebuffer has one palette, Hexen II's, so the Quake pixels are mapped
to their nearest entries once, the way model.c's Mod_LoadTextures maps a
Quake map's textures.  255 stays 255: the transparent key.
================
*/
qpic_t *Draw_MakeQuakePic (const char *name, const qpic_t *src, const byte *quakepal)
{
	byte	remap[256];
	qpic_t	*p;
	int	i, j, size;

	(void)name;
	remap[255] = 255;
	for (i = 0; i < 255; i++)
	{
		int best = 3*255*255 + 1;

		remap[i] = 0;
		for (j = 0; j < 255; j++)
		{
			int r = quakepal[3*i] - host_basepal[3*j];
			int g = quakepal[3*i+1] - host_basepal[3*j+1];
			int b = quakepal[3*i+2] - host_basepal[3*j+2];
			int distance = r*r + g*g + b*b;

			if (distance < best)
			{
				remap[i] = j;
				best = distance;
			}
		}
	}

	size = src->width * src->height;
	p = (qpic_t *) malloc (sizeof(qpic_t) + size);
	if (!p)
		Sys_Error ("%s: out of memory", __thisfunc__);
	p->width = src->width;
	p->height = src->height;
	for (i = 0; i < size; i++)
		p->data[i] = remap[src->data[i]];
	return p;
}

void Draw_PicCharacter (int x, int y, qpic_t *charset, unsigned int num)
{
	const byte	*source;
	byte		*dest;
	int		row, col, top;

	num &= 255;
	if (num == 32 || !draw_char_threshold)
		return;
	x += draw_canvas_x;
	y += draw_canvas_y;
	if (y <= -8 || y > vid.height - 8 || x < 0 || x > vid.width - 8)
		return;

	source = charset->data + (num >> 4) * 8 * charset->width + (num & 15) * 8;
	/* clipped to the top of the screen, as Draw_Character is, so the
	 * console's top row scrolls off smoothly in its Quake font too */
	top = y;
	row = 0;
	if (y < 0)
	{
		row = -y;
		source += row * charset->width;
	}
	dest = vid.conbuffer + (top + row)*vid.conrowbytes + x*r_pixbytes;
	for ( ; row < 8; row++)
	{
		for (col = 0; col < 8; col++)
		{
			if (source[col] != 255)
				Draw_GlyphPixel (dest + col*r_pixbytes, x + col, top + row, source[col]);
		}
		source += charset->width;
		dest += vid.conrowbytes;
	}
}

/*
================
Draw_String
================
*/
void Draw_String (int x, int y, const char *str)
{
	while (*str)
	{
		Draw_Character (x, y, *str);
		str++;
		x += 8;
	}
}

void Draw_RedString (int x, int y, const char *str)
{
	while (*str)
	{
		Draw_Character (x, y, ((unsigned char)(*str))+256);
		str++;
		x += 8;
	}
}

static void Draw_CrosshairBlock (int x, int y, int scale, byte color, qboolean glyph)
{
	int right = q_min (x + scale, vid.conwidth);
	int bottom = q_min (y + scale, vid.conheight);
	int col;

	x = q_max (0, x);
	for (y = q_max (0, y); y < bottom; y++)
	{
		byte *row = vid.conbuffer + y*vid.conrowbytes;
		for (col = x; col < right; col++)
		{
			if (glyph)
				Draw_GlyphPixel (row + col*r_pixbytes, col, y, color);
			else if (r_pixbytes == 1)
				row[col] = color;
			else
				((unsigned short *)row)[col] = d_8to16table[color];
		}
	}
}

/*
================
Draw_Crosshair
================
*/
void Draw_Crosshair (void)
{
	float cx = scr_vrect.x + scr_vrect.width/2 + cl_crossx.value;
	float cy = scr_vrect.y + scr_vrect.height/2 + cl_crossy.value;
	int x, y, i, j;
	int scale = 1;
#if defined(WEBSOFT)
	/* Auto is native. Scale the sight, not the viewport or aim offsets. */
	scale = CLAMP (1, scr_crosshairscale.integer, 4);
#endif

	/* Reject even non-finite or enormous offsets before converting to int.
	 * Leave room for the 8x8 glyph or individual dots to straddle an edge. */
	if (IS_NAN (cx) || IS_NAN (cy) ||
	    cx <= -4*scale - draw_canvas_x || cx >= vid.conwidth + 4*scale - draw_canvas_x ||
	    cy <= -4*scale - draw_canvas_y || cy >= vid.conheight + 4*scale - draw_canvas_y)
		return;
	x = (int)cx + draw_canvas_x;
	y = (int)cy + draw_canvas_y;

	if (crosshair.integer == 2)
	{
		byte c = (byte)crosshaircolor.integer;
		x -= scale/2;
		y -= scale/2;
		for (i = -3; i <= 3; i += 2)
		{
			Draw_CrosshairBlock (x + i*scale, y, scale, c, false);
			Draw_CrosshairBlock (x, y + i*scale, scale, c, false);
		}
	}
	else if (crosshair.integer && draw_char_threshold)
	{
		const byte *source = Draw_GlyphSource ('+');
		for (j = 0; j < 8; j++, source += 256)
			for (i = 0; i < 8; i++)
				if (source[i])
					Draw_CrosshairBlock (x + (i-4)*scale, y + (j-4)*scale,
							     scale, source[i], true);
	}
}

//==========================================================================
//
// Draw_SmallCharacter
//
// Draws a small character that is clipped at the bottom edge of the
// screen.
//
//==========================================================================

void Draw_SmallCharacter (int x, int y, int num)
{
	byte		*source;
	int		height, row, col;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if (num < 32)
	{
		num = 0;
	}
	else if (num >= 'a' && num <= 'z')
	{
		num -= 64;
	}
	else if (num > '_')
	{
		num = 0;
	}
	else
	{
		num -= 32;
	}

	if (y >= vid.height)
	{ // Totally off screen
		return;
	}

#ifdef PARANOID
	if ((y < 0) || (x < 0) || (x+8 > vid.width))
	{
		Sys_Error("Bad Draw_SmallCharacter: (%d, %d)", x, y);
	}
#endif

	if (y + 5 > vid.height)
	{
		height = vid.height - y;
	}
	else
	{
		height = 5;
	}

	row = num >> 4;
	col = num & 15;
	source = draw_smallchars + (row<<10) + (col<<3);

	if (r_pixbytes == 1)
	{
		byte *dest = vid.buffer + y*vid.rowbytes + x;
		switch (trans_level)
		{
		case 0:
			while (height--)
			{
				if (source[0])
					dest[0] = source[0];
				if (source[1])
					dest[1] = source[1];
				if (source[2])
					dest[2] = source[2];
				if (source[3])
					dest[3] = source[3];
				if (source[4])
					dest[4] = source[4];
				if (source[5])
					dest[5] = source[5];
				if (source[6])
					dest[6] = source[6];
				if (source[7])
					dest[7] = source[7];
				source += 128;
				dest += vid.conrowbytes;
			}
			break;
		case 1:
			while (height--)
			{
				if (source[0])
					dest[0] = mainTransTable[(((unsigned int)dest[0])<<8) + source[0]];
				if (source[1])
					dest[1] = mainTransTable[(((unsigned int)dest[1])<<8) + source[1]];
				if (source[2])
					dest[2] = mainTransTable[(((unsigned int)dest[2])<<8) + source[2]];
				if (source[3])
					dest[3] = mainTransTable[(((unsigned int)dest[3])<<8) + source[3]];
				if (source[4])
					dest[4] = mainTransTable[(((unsigned int)dest[4])<<8) + source[4]];
				if (source[5])
					dest[5] = mainTransTable[(((unsigned int)dest[5])<<8) + source[5]];
				if (source[6])
					dest[6] = mainTransTable[(((unsigned int)dest[6])<<8) + source[6]];
				if (source[7])
					dest[7] = mainTransTable[(((unsigned int)dest[7])<<8) + source[7]];
				source += 128;
				dest += vid.conrowbytes;
			}
			break;
		case 2:
			while (height--)
			{
				if (source[0])
					dest[0] = mainTransTable[(((unsigned int)source[0])<<8) + dest[0]];
				if (source[1])
					dest[1] = mainTransTable[(((unsigned int)source[1])<<8) + dest[1]];
				if (source[2])
					dest[2] = mainTransTable[(((unsigned int)source[2])<<8) + dest[2]];
				if (source[3])
					dest[3] = mainTransTable[(((unsigned int)source[3])<<8) + dest[3]];
				if (source[4])
					dest[4] = mainTransTable[(((unsigned int)source[4])<<8) + dest[4]];
				if (source[5])
					dest[5] = mainTransTable[(((unsigned int)source[5])<<8) + dest[5]];
				if (source[6])
					dest[6] = mainTransTable[(((unsigned int)source[6])<<8) + dest[6]];
				if (source[7])
					dest[7] = mainTransTable[(((unsigned int)source[7])<<8) + dest[7]];
				source += 128;
				dest += vid.conrowbytes;
			}
			break;
		}
	}
	else /* r_pixbytes == 2 */
	{
		// FIXME: pre-expand to native format?
		unsigned short *dest = (unsigned short *)
				((byte *)vid.buffer + y*vid.rowbytes + (x<<1));
		// FIXME: transparency bits are missing
		while (height--)
		{
			if (source[0])
				dest[0] = d_8to16table[source[0]];
			if (source[1])
				dest[1] = d_8to16table[source[1]];
			if (source[2])
				dest[2] = d_8to16table[source[2]];
			if (source[3])
				dest[3] = d_8to16table[source[3]];
			if (source[4])
				dest[4] = d_8to16table[source[4]];
			if (source[5])
				dest[5] = d_8to16table[source[5]];
			if (source[6])
				dest[6] = d_8to16table[source[6]];
			if (source[7])
				dest[7] = d_8to16table[source[7]];
			source += 128;
			dest += vid.conrowbytes / 2;
		}
	}
}

//==========================================================================
//
// Draw_SmallString
//
//==========================================================================

void Draw_SmallString (int x, int y, const char *str)
{
	while (*str)
	{
		Draw_SmallCharacter(x, y, *str);
		str++;
		x += 6;
	}
}

//==========================================================================
//
// Draw_BigCharacter
//
// Callback for M_DrawBigCharacter() of menu.c
//
//==========================================================================
void Draw_BigCharacter (int x, int y, int num)
{
	qpic_t	*p;
	int	ypos, xpos;
	byte	*dest;
	byte	*source;

	x += draw_canvas_x;
	y += draw_canvas_y;

	p = Draw_CachePic ("gfx/menu/bigfont.lmp");
	source = p->data + ((num % 8) * 20) + (num / 8 * p->width * 20);

// FIXME: only for r_pixbytes == 1
	for (ypos = 0; ypos < 19; ypos++)
	{
		dest = vid.buffer + (y + ypos) * vid.rowbytes + x;
		for (xpos = 0; xpos < 19; xpos++, dest++, source++)
		{
			if (*source && Stipple_Passes (x + xpos, y + ypos, draw_char_threshold))
			{
				*dest = *source;
			}
		}
		source += (p->width - 19);
	}
}


/*
=============
Draw_Pic
=============
*/
void Draw_Pic (int x, int y, qpic_t *pic)
{
	byte		*source;
	int		v, u;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if ((x < 0) || (x + pic->width > vid.width) ||
	    (y < 0) || (y + pic->height > vid.height))
	{
		Sys_Error ("%s: bad coordinates", __thisfunc__);
	}

	source = pic->data;

	if (r_pixbytes == 1)
	{
		byte *dest = vid.buffer + y * vid.rowbytes + x;
		for (v = 0; v < pic->height; v++)
		{
			memcpy (dest, source, pic->width);
			dest += vid.rowbytes;
			source += pic->width;
		}
	}
	else /* r_pixbytes == 2 */
	{
		// FIXME: pretranslate at load time?
		unsigned short *dest = (unsigned short *)vid.buffer + y * (vid.rowbytes / 2) + x;
		// FIXME: transparency bits are missing
		for (v = 0; v < pic->height; v++)
		{
			for (u = 0; u < pic->width; u++)
			{
				dest[u] = d_8to16table[source[u]];
			}

			dest += vid.rowbytes / 2;
			source += pic->width;
		}
	}
}


//==========================================================================
//
// Draw_PicCropped
//
// Draws a qpic_t that is clipped at the bottom/top edges of the screen.
//
//==========================================================================

void Draw_PicCropped (int x, int y, qpic_t *pic)
{
	byte		*source;
	int		v, u, height;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if ((x < 0) || (x+pic->width > (int)vid.width))
	{
		Sys_Error("%s: bad coordinates", __thisfunc__);
	}

	if (y >= vid.height || y+pic->height < 0)
	{ // Totally off screen
		return;
	}

	if (y+pic->height > vid.height)
	{
		height = vid.height-y;
	}
	else if (y < 0)
	{
		height = pic->height+y;
	}
	else
	{
		height = pic->height;
	}

	source = pic->data;
	if (y < 0) 
	{
		source += (pic->width * (-y));
		y = 0;
	}

	if (r_pixbytes == 1)
	{
		byte *dest = vid.buffer + y*vid.rowbytes + x;
		switch (trans_level)
		{
		case 0:
			for (v = 0; v < height; v++)
			{
				memcpy(dest, source, pic->width);
				dest += vid.rowbytes;
				source += pic->width;
			}
			break;
		case 1:
			for (v = 0; v < height; v++)
			{
				for (u = 0; u < pic->width; u++, source++)
				{
					dest[u] = mainTransTable[(((unsigned int)dest[u])<<8) + (*source)];
				}
				dest += vid.rowbytes;
			}
			break;
		case 2:
			for (v = 0; v < height; v++)
			{
				for (u = 0; u < pic->width; u++, source++)
				{
					dest[u] = mainTransTable[(((unsigned int)(*source))<<8) + dest[u]];
				}
				dest += vid.rowbytes;
			}
			break;
		}
	}
	else /* r_pixbytes == 2 */
	{
		// FIXME: pretranslate at load time?
		unsigned short *dest = (unsigned short *)vid.buffer + y * (vid.rowbytes / 2) + x;
		// FIXME: transparency bits are missing
		for (v = 0; v < height; v++)
		{
			for (u = 0; u < pic->width; u++)
			{
				dest[u] = d_8to16table[source[u]];
			}
			dest += vid.rowbytes / 2;
			source += pic->width;
		}
	}
}

/*
=============
Draw_TransPic
=============
*/
void Draw_TransPic (int x, int y, qpic_t *pic)
{
	byte		*source, tbyte;
	int		v, u;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if (x < 0 || (x + pic->width) > vid.width ||
	    y < 0 || (y + pic->height) > vid.height)
	{
		Sys_Error("%s: bad coordinates", __thisfunc__);
	}

	source = pic->data;

	if (r_pixbytes == 1)
	{
		byte *dest = vid.buffer + y * vid.rowbytes + x;
		if (pic->width & 7)
		{	// general
			for (v = 0; v < pic->height; v++)
			{
				for (u = 0; u < pic->width; u++)
				{
					if ( (tbyte=source[u]) != TRANSPARENT_COLOR)
						dest[u] = tbyte;
				}

				dest += vid.rowbytes;
				source += pic->width;
			}
		}
		else
		{	// unwound
			for (v = 0; v < pic->height; v++)
			{
				for (u = 0; u < pic->width; u += 8)
				{
					if ( (tbyte=source[u]) != TRANSPARENT_COLOR)
						dest[u] = tbyte;
					if ( (tbyte=source[u+1]) != TRANSPARENT_COLOR)
						dest[u+1] = tbyte;
					if ( (tbyte=source[u+2]) != TRANSPARENT_COLOR)
						dest[u+2] = tbyte;
					if ( (tbyte=source[u+3]) != TRANSPARENT_COLOR)
						dest[u+3] = tbyte;
					if ( (tbyte=source[u+4]) != TRANSPARENT_COLOR)
						dest[u+4] = tbyte;
					if ( (tbyte=source[u+5]) != TRANSPARENT_COLOR)
						dest[u+5] = tbyte;
					if ( (tbyte=source[u+6]) != TRANSPARENT_COLOR)
						dest[u+6] = tbyte;
					if ( (tbyte=source[u+7]) != TRANSPARENT_COLOR)
						dest[u+7] = tbyte;
				}
				dest += vid.rowbytes;
				source += pic->width;
			}
		}
	}
	else /* r_pixbytes == 2 */
	{
		// FIXME: pretranslate at load time?
		unsigned short *dest = (unsigned short *)vid.buffer + y * (vid.rowbytes / 2) + x;
		// FIXME: transparency bits are missing
		for (v = 0; v < pic->height; v++)
		{
			for (u = 0; u < pic->width; u++)
			{
				tbyte = source[u];

				if (tbyte != TRANSPARENT_COLOR)
				{
					dest[u] = d_8to16table[tbyte];
				}
			}

			dest += vid.rowbytes / 2;
			source += pic->width;
		}
	}
}


//==========================================================================
//
// Draw_SubPicCropped
//
// Draws a qpic_t that is clipped at the bottom/top edges of the screen.
//
//==========================================================================

void Draw_SubPicCropped (int x, int y, int h, qpic_t *pic)
{
	byte		*source;
	int		v, u, height;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if ((x < 0) || (x+pic->width > vid.width))
	{
		Sys_Error("%s: bad coordinates", __thisfunc__);
	}

	if (y >= vid.height || y+h < 0)
	{ // Totally off screen
		return;
	}

	if (y+pic->height > vid.height)
	{
		height = vid.height-y;
	}
	else if (y < 0)
	{
		height = pic->height+y;
	}
	else
	{
		height = pic->height;
	}

	if (height > h)
	{
		height = h;
	}

	source = pic->data;
	if (y < 0)
	{
		source += (pic->width * (-y));
		y = 0;
	}

	if (r_pixbytes == 1)
	{
		byte *dest = vid.buffer + y * vid.rowbytes + x;
		switch (trans_level)
		{
		case 0:
			for (v = 0; v < height; v++)
			{
				memcpy(dest, source, pic->width);
				dest += vid.rowbytes;
				source += pic->width;
			}
			break;
		case 1:
			for (v = 0; v < height; v++)
			{
				for (u = 0; u < pic->width; u++, source++)
				{
					dest[u] = mainTransTable[(((unsigned int)dest[u])<<8) + (*source)];
				}
				dest += vid.rowbytes;
			}
			break;
		case 2:
			for (v = 0; v < height; v++)
			{
				for (u = 0; u < pic->width; u++, source++)
				{
					dest[u] = mainTransTable[(((unsigned int)(*source))<<8) + dest[u]];
				}
				dest += vid.rowbytes;
			}
			break;
		}
	}
	else /* r_pixbytes == 2 */
	{
		// FIXME: pretranslate at load time?
		unsigned short *dest = (unsigned short *)vid.buffer + y * (vid.rowbytes / 2) + x;
		// FIXME: transparency bits are missing
		for (v = 0; v < height; v++)
		{
			for (u = 0; u < pic->width; u++)
			{
				dest[u] = d_8to16table[source[u]];
			}
			dest += vid.rowbytes / 2;
			source += pic->width;
		}
	}
}

//==========================================================================
//
// Draw_TransPicCropped
//
// Draws a holey qpic_t that is clipped at the bottom edge of the screen.
//
//==========================================================================

void Draw_TransPicCropped (int x, int y, qpic_t *pic)
{
	byte		*source, tbyte;
	int		v, u, height;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if ((x < 0) || (x+pic->width > vid.width))
	{
		Sys_Error("%s: bad coordinates", __thisfunc__);
	}

	if (y >= vid.height || y+pic->height < 0)
	{ // Totally off screen
		return;
	}

	if (y+pic->height > vid.height)
	{
		height = vid.height-y;
	}
	else if (y < 0)
	{
		height = pic->height+y;
	}
	else
	{
		height = pic->height;
	}

	source = pic->data;
	if (y < 0)
	{
		source += (pic->width * (-y));
		y = 0;
	}

	if (r_pixbytes == 1)
	{
		byte *dest = vid.buffer + y * vid.rowbytes + x;
		if (pic->width & 7)
		{ // General
			switch (trans_level)
			{
			case 0:
				for (v = 0; v < height; v++)
				{
					for (u = 0; u < pic->width; u++)
					{
						if ((tbyte = source[u]) != TRANSPARENT_COLOR)
						{
							dest[u] = tbyte;
						}
					}
					dest += vid.rowbytes;
					source += pic->width;
				}
				break;
			case 1:
				for (v = 0; v < height; v++)
				{
					for (u = 0; u < pic->width; u++)
					{
						if ((tbyte = source[u]) != TRANSPARENT_COLOR)
						{
							dest[u] = mainTransTable[(((unsigned int)dest[u])<<8) + tbyte];
						}
					}
					dest += vid.rowbytes;
					source += pic->width;
				}
				break;
			case 2:
				for (v = 0; v < height; v++)
				{
					for (u = 0; u < pic->width; u++)
					{
						if ((tbyte = source[u]) != TRANSPARENT_COLOR)
						{
							dest[u] = mainTransTable[(((unsigned int)tbyte)<<8) + dest[u]];
						}
					}
					dest += vid.rowbytes;
					source += pic->width;
				}
				break;
			}
		}
		else
		{ // Unwound
			switch (trans_level)
			{
			case 0:
				for (v = 0; v < height; v++)
				{
					for (u = 0; u < pic->width; u += 8)
					{
						if ((tbyte = source[u]) != TRANSPARENT_COLOR)
							dest[u] = tbyte;
						if ((tbyte = source[u+1]) != TRANSPARENT_COLOR)
							dest[u+1] = tbyte;
						if ((tbyte = source[u+2]) != TRANSPARENT_COLOR)
							dest[u+2] = tbyte;
						if ((tbyte = source[u+3]) != TRANSPARENT_COLOR)
							dest[u+3] = tbyte;
						if ((tbyte = source[u+4]) != TRANSPARENT_COLOR)
							dest[u+4] = tbyte;
						if ((tbyte = source[u+5]) != TRANSPARENT_COLOR)
							dest[u+5] = tbyte;
						if ((tbyte = source[u+6]) != TRANSPARENT_COLOR)
							dest[u+6] = tbyte;
						if ((tbyte = source[u+7]) != TRANSPARENT_COLOR)
							dest[u+7] = tbyte;
					}
					dest += vid.rowbytes;
					source += pic->width;
				}
				break;
			case 1:
				for (v = 0; v < height; v++)
				{
					for (u = 0; u < pic->width; u += 8)
					{
						if ((tbyte = source[u]) != TRANSPARENT_COLOR)
							dest[u] = mainTransTable[(((unsigned int)dest[u])<<8) + tbyte];
						if ((tbyte = source[u+1]) != TRANSPARENT_COLOR)
							dest[u+1] = mainTransTable[(((unsigned int)dest[u+1])<<8) + tbyte];
						if ((tbyte = source[u+2]) != TRANSPARENT_COLOR)
							dest[u+2] = mainTransTable[(((unsigned int)dest[u+2])<<8) + tbyte];
						if ((tbyte = source[u+3]) != TRANSPARENT_COLOR)
							dest[u+3] = mainTransTable[(((unsigned int)dest[u+3])<<8) + tbyte];
						if ((tbyte = source[u+4]) != TRANSPARENT_COLOR)
							dest[u+4] = mainTransTable[(((unsigned int)dest[u+4])<<8) + tbyte];
						if ((tbyte = source[u+5]) != TRANSPARENT_COLOR)
							dest[u+5] = mainTransTable[(((unsigned int)dest[u+5])<<8) + tbyte];
						if ((tbyte = source[u+6]) != TRANSPARENT_COLOR)
							dest[u+6] = mainTransTable[(((unsigned int)dest[u+6])<<8) + tbyte];
						if ((tbyte = source[u+7]) != TRANSPARENT_COLOR)
							dest[u+7] = mainTransTable[(((unsigned int)dest[u+7])<<8) + tbyte];
					}
					dest += vid.rowbytes;
					source += pic->width;
				}
				break;
			case 2:
				for (v = 0; v < height; v++)
				{
					for (u = 0; u < pic->width; u += 8)
					{
						if ((tbyte = source[u]) != TRANSPARENT_COLOR)
							dest[u] = mainTransTable[(((unsigned int)tbyte)<<8) + dest[u]];
						if ((tbyte = source[u+1]) != TRANSPARENT_COLOR)
							dest[u+1] = mainTransTable[(((unsigned int)tbyte)<<8) + dest[u+1]];
						if ((tbyte = source[u+2]) != TRANSPARENT_COLOR)
							dest[u+2] = mainTransTable[(((unsigned int)tbyte)<<8) + dest[u+2]];
						if ((tbyte = source[u+3]) != TRANSPARENT_COLOR)
							dest[u+3] = mainTransTable[(((unsigned int)tbyte)<<8) + dest[u+3]];
						if ((tbyte = source[u+4]) != TRANSPARENT_COLOR)
							dest[u+4] = mainTransTable[(((unsigned int)tbyte)<<8) + dest[u+4]];
						if ((tbyte = source[u+5]) != TRANSPARENT_COLOR)
							dest[u+5] = mainTransTable[(((unsigned int)tbyte)<<8) + dest[u+5]];
						if ((tbyte = source[u+6]) != TRANSPARENT_COLOR)
							dest[u+6] = mainTransTable[(((unsigned int)tbyte)<<8) + dest[u+6]];
						if ((tbyte = source[u+7]) != TRANSPARENT_COLOR)
							dest[u+7] = mainTransTable[(((unsigned int)tbyte)<<8) + dest[u+7]];
					}
					dest += vid.rowbytes;
					source += pic->width;
				}
				break;
			}
		}
	}
	else /* r_pixbytes == 2 */
	{
		// FIXME: pretranslate at load time?
		unsigned short *dest = (unsigned short *)vid.buffer + y * (vid.rowbytes / 2) + x;
		// FIXME: transparency bits are missing
		for (v = 0; v < height; v++)
		{
			for (u = 0; u < pic->width; u++)
			{
				tbyte = source[u];
				if (tbyte != TRANSPARENT_COLOR)
				{
					dest[u] = d_8to16table[tbyte];
				}
			}
			dest += vid.rowbytes / 2;
			source += pic->width;
		}
	}
}


/*
=============
Draw_SubPic
=============
*/
void Draw_SubPic (int x, int y, qpic_t *pic, int srcx, int srcy, int width, int height)
{
	byte		*source;
	int		v, u;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if ((x < 0) || (x + width > vid.width) ||
	    (y < 0) || (y + height > vid.height))
	{
		Sys_Error ("%s: bad coordinates", __thisfunc__);
	}

	source = pic->data + srcy * pic->width + srcx;

	if (r_pixbytes == 1)
	{
		byte *dest = vid.buffer + y * vid.rowbytes + x;
		for (v = 0; v < height; v++)
		{
			memcpy (dest, source, width);
			dest += vid.rowbytes;
			source += pic->width;
		}
	}
	else /* r_pixbytes == 2 */
	{
		// FIXME: pretranslate at load time?
		unsigned short *dest = (unsigned short *)vid.buffer + y * (vid.rowbytes / 2) + x;
		for (v = 0; v < height; v++)
		{
			for (u = srcx; u < (srcx+width); u++)
			{
				dest[u] = d_8to16table[source[u]];
			}

			dest += vid.rowbytes / 2;
			source += pic->width;
		}
	}
}

/*
=============
Draw_TransPicTranslate
=============
*/
void Draw_TransPicTranslate (int x, int y, qpic_t *pic, byte *translation, int p_class)
{
	byte		*source, tbyte;
	int		v, u;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if (x < 0 || (x + pic->width) > vid.width ||
	    y < 0 || (y + pic->height) > vid.height)
	{
		Sys_Error ("%s: bad coordinates", __thisfunc__);
	}

	source = pic->data;

	if (r_pixbytes == 1)
	{
		byte *dest = vid.buffer + y * vid.rowbytes + x;
		if (pic->width & 7)
		{	// general
			for (v = 0; v < pic->height; v++)
			{
				for (u = 0; u < pic->width; u++)
				{
					if ( (tbyte=source[u]) != TRANSPARENT_COLOR)
						dest[u] = translation[tbyte];
				}

				dest += vid.rowbytes;
				source += pic->width;
			}
		}
		else
		{	// unwound
			for (v = 0; v < pic->height; v++)
			{
				for (u = 0; u < pic->width; u += 8)
				{
					if ( (tbyte=source[u]) != TRANSPARENT_COLOR)
						dest[u] = translation[tbyte];
					if ( (tbyte=source[u+1]) != TRANSPARENT_COLOR)
						dest[u+1] = translation[tbyte];
					if ( (tbyte=source[u+2]) != TRANSPARENT_COLOR)
						dest[u+2] = translation[tbyte];
					if ( (tbyte=source[u+3]) != TRANSPARENT_COLOR)
						dest[u+3] = translation[tbyte];
					if ( (tbyte=source[u+4]) != TRANSPARENT_COLOR)
						dest[u+4] = translation[tbyte];
					if ( (tbyte=source[u+5]) != TRANSPARENT_COLOR)
						dest[u+5] = translation[tbyte];
					if ( (tbyte=source[u+6]) != TRANSPARENT_COLOR)
						dest[u+6] = translation[tbyte];
					if ( (tbyte=source[u+7]) != TRANSPARENT_COLOR)
						dest[u+7] = translation[tbyte];
				}
				dest += vid.rowbytes;
				source += pic->width;
			}
		}
	}
	else /* r_pixbytes == 2 */
	{
		// FIXME: pretranslate at load time?
		unsigned short *dest = (unsigned short *)vid.buffer + y * (vid.rowbytes / 2) + x;
		// FIXME: transparency bits are missing
		for (v = 0; v < pic->height; v++)
		{
			for (u = 0; u < pic->width; u++)
			{
				tbyte = source[u];

				if (tbyte != TRANSPARENT_COLOR)
				{
					dest[u] = d_8to16table[tbyte];
				}
			}

			dest += vid.rowbytes / 2;
			source += pic->width;
		}
	}
}

/*
================
Draw_ConsoleBackground

================
*/
static void Draw_ConsoleVersionInfo (int lines)
{
	static const char ver[] = ENGINE_WATERMARK;
	const char *ptr = ver;
	int x = vid.conwidth - (strlen(ver) * 8 + 11);
	/* Wider than the screen (the software renderer's 320): keep its start
	 * on screen and let the end clip, rather than run it off the left edge
	 * and over the renderer tag (GitHub #441). */
	if (x < 11)
		x = 11;
	int y = lines - 14;
	for (; *ptr; ++ptr)
		Draw_Character (x + (int)(ptr - ver) * 8, y, *ptr | 0x100);
}

void Draw_ConsoleBackground (int lines)
{
	int		x, y, v;
	byte		*src;
	int		f, fstep;
	qpic_t		*conback;

	conback = Draw_CachePic ("gfx/menu/conback.lmp");

	if (r_pixbytes == 1)
		Draw_SoftConsolePic (conback, lines);
	else /* r_pixbytes == 2 */
	{
		unsigned short *dest = (unsigned short *)vid.conbuffer;
		fstep = conback->width * 0x10000 / vid.conwidth;

		for (y = 0; y < lines; y++, dest += (vid.conrowbytes / 2))
		{
		// FIXME: pre-expand to native format?
		// FIXME: does the endian switching go away in production?
			v = (vid.conheight - lines + y) * conback->height / vid.conheight;
			src = conback->data + v * conback->width;
			f = 0;
		// FIXME: transparency bits are missing
			for (x = 0; x < (int)vid.conwidth; x += 4)
			{
				dest[x] = d_8to16table[src[f>>16]];
				f += fstep;
				dest[x+1] = d_8to16table[src[f>>16]];
				f += fstep;
				dest[x+2] = d_8to16table[src[f>>16]];
				f += fstep;
				dest[x+3] = d_8to16table[src[f>>16]];
				f += fstep;
			}
		}
	}

	trans_level = 0;

#if defined(H2W)
	if (cls.download)
		return;
#endif

	Draw_ConsoleVersionInfo (lines);
}


/*
==============
R_DrawRect8
==============
*/
void R_DrawRect8 (vrect_t *prect, int rowbytes, byte *psrc,
	int transparent)
{
	byte	t;
	int		i, j, srcdelta, destdelta;
	byte	*pdest;

	pdest = vid.buffer + (prect->y * vid.rowbytes) + prect->x;

	srcdelta = rowbytes - prect->width;
	destdelta = vid.rowbytes - prect->width;

	if (transparent)
	{
		for (i = 0; i < prect->height; i++)
		{
			for (j = 0; j < prect->width; j++)
			{
				t = *psrc;
				if (t != TRANSPARENT_COLOR)
				{
					*pdest = t;
				}

				psrc++;
				pdest++;
			}

			psrc += srcdelta;
			pdest += destdelta;
		}
	}
	else
	{
		for (i = 0; i < prect->height; i++)
		{
			memcpy (pdest, psrc, prect->width);
			psrc += rowbytes;
			pdest += vid.rowbytes;
		}
	}
}


/*
==============
R_DrawRect16
==============
*/
void R_DrawRect16 (vrect_t *prect, int rowbytes, byte *psrc,
	int transparent)
{
	byte			t;
	int				i, j, srcdelta, destdelta;
	unsigned short	*pdest;

// FIXME: would it be better to pre-expand native-format versions?

	pdest = (unsigned short *)vid.buffer +
			(prect->y * (vid.rowbytes / 2)) + prect->x;

	srcdelta = rowbytes - prect->width;
	destdelta = (vid.rowbytes / 2) - prect->width;

	if (transparent)
	{
		for (i = 0; i < prect->height; i++)
		{
			for (j = 0; j < prect->width; j++)
			{
				t = *psrc;
				if (t != TRANSPARENT_COLOR)
				{
					*pdest = d_8to16table[t];
				}

				psrc++;
				pdest++;
			}

			psrc += srcdelta;
			pdest += destdelta;
		}
	}
	else
	{
		for (i = 0; i < prect->height; i++)
		{
			for (j = 0; j < prect->width; j++)
			{
				*pdest = d_8to16table[*psrc];
				psrc++;
				pdest++;
			}

			psrc += srcdelta;
			pdest += destdelta;
		}
	}
}


/*
=============
Draw_TileClear

This repeats a 64*64 tile graphic to fill the screen around a sized down
refresh window.
=============
*/
void Draw_TileClear (int x, int y, int w, int h)
{
	int	width, height, tileoffsetx, tileoffsety;
	byte	*psrc;
	vrect_t	vr;

	x += draw_canvas_x;
	y += draw_canvas_y;

	r_rectdesc.rect.x = x;
	r_rectdesc.rect.y = y;
	r_rectdesc.rect.width = w;
	r_rectdesc.rect.height = h;

	vr.y = r_rectdesc.rect.y;
	height = r_rectdesc.rect.height;

	tileoffsety = vr.y % r_rectdesc.height;

	while (height > 0)
	{
		vr.x = r_rectdesc.rect.x;
		width = r_rectdesc.rect.width;

		if (tileoffsety != 0)
			vr.height = r_rectdesc.height - tileoffsety;
		else
			vr.height = r_rectdesc.height;

		if (vr.height > height)
			vr.height = height;

		tileoffsetx = vr.x % r_rectdesc.width;

		while (width > 0)
		{
			if (tileoffsetx != 0)
				vr.width = r_rectdesc.width - tileoffsetx;
			else
				vr.width = r_rectdesc.width;

			if (vr.width > width)
				vr.width = width;

			psrc = r_rectdesc.ptexbytes +
					(tileoffsety * r_rectdesc.rowbytes) + tileoffsetx;

			if (r_pixbytes == 1)
			{
				R_DrawRect8 (&vr, r_rectdesc.rowbytes, psrc, 0);
			}
			else
			{
				R_DrawRect16 (&vr, r_rectdesc.rowbytes, psrc, 0);
			}

			vr.x += vr.width;
			width -= vr.width;
			tileoffsetx = 0;	// only the left tile can be left-clipped
		}

		vr.y += vr.height;
		height -= vr.height;
		tileoffsety = 0;		// only the top tile can be top-clipped
	}
}


/*
=============
Draw_Fill

Fills a box of pixels with a single color
=============
*/
void Draw_Fill (int x, int y, int w, int h, int c)
{
	int		u, v;

	x += draw_canvas_x;
	y += draw_canvas_y;

	if (x < 0 || x + w > vid.width ||
	    y < 0 || y + h > vid.height)
	{
		Con_Printf("Bad Draw_Fill(%d, %d, %d, %d, %c)\n", x, y, w, h, c);
		return;
	}

	if (r_pixbytes == 1)
	{
		byte *dest = vid.buffer + y*vid.rowbytes + x;
		switch (trans_level)
		{
		case 0:
			for (v = 0; v < h; v++, dest += vid.rowbytes)
			{
				for (u = 0; u < w; u++)
				{
					dest[u] = c;
				}
			}
			break;
		case 1:
			for (v = 0; v < h; v++, dest += vid.rowbytes)
			{
				for (u = 0; u < w; u++)
				{
					dest[u] = mainTransTable[(((unsigned int)dest[u])<<8) + c];
				}
			}
			break;
		case 2:
			for (v = 0; v < h; v++, dest += vid.rowbytes)
			{
				for (u = 0; u < w; u++)
				{
					dest[u] = mainTransTable[(c<<8) + dest[u]];
				}
			}
			break;
		}
	}
	else /* r_pixbytes == 2 */
	{
		unsigned short *dest = (unsigned short *)vid.buffer + y * (vid.rowbytes / 2) + x;
		unsigned int uc = d_8to16table[c];
		// FIXME: transparency bits are missing
		for (v = 0; v < h; v++, dest += (vid.rowbytes / 2))
		{
			for (u = 0; u < w; u++)
				dest[u] = uc;
		}
	}
}

//=============================================================================

/*
================
Draw_FadeScreen

================
*/
void Draw_FadeScreen (void)
{
	extern cvar_t	scr_menubgalpha;
	int			x, y;
	byte		*pbuf;
	int temp[2048], *pos;

	/* On/off only on this renderer.  The fade below is a palette translation
	 * through mainTransTable rather than a blend, so there is no alpha to
	 * scale -- see the cvar's comment in screen.c. */
	if (scr_menubgalpha.value <= 0.0f)
		return;

	VID_UnlockBuffer ();
	S_ExtraUpdate ();
	VID_LockBuffer ();

	for (x = 0; x < 2048; x++)
		temp[x] = (164 + rand() % 6) * 256;

	for (y = 0; y < vid.height; y++)
	{
		pbuf = (byte *)(vid.buffer + vid.rowbytes*y);
		pos = &temp[rand() % 256];

		if ((y & 127) == 127)
		{
			VID_UnlockBuffer ();
			S_ExtraUpdate ();
			VID_LockBuffer ();
		}

		for (x = 0; x < vid.width; x++, pbuf++)
		{
//			if ((x & 3) != t)
//				pbuf[x] = 0;
			*pbuf = mainTransTable[(*pos)+(*pbuf)];
			pos++;
//			pbuf[x] = mainTransTable[((170+(rand() % 6))*256)+pbuf[x]];
//			pbuf[x] = mainTransTable[159 + (256*pbuf[x])];
		}
	}

	VID_UnlockBuffer ();
	S_ExtraUpdate ();
	VID_LockBuffer ();
}

//=============================================================================

#if defined(DRAW_LOADINGSKULL)
/*
================
Draw_BeginDisc

Draws the little blue disc in the corner of the screen.
Call before beginning any disc IO.
================
*/
void Draw_BeginDisc (void)
{
	static int disc_idx = 0;

#ifndef H2W
	if (loading_stage)
		return;
#endif
	if (!draw_disc[disc_idx])
		return;

	if (++disc_idx >= MAX_DISC)
		disc_idx = 0;

	D_BeginDirectRect (vid.width - 28, 0, draw_disc[disc_idx]->data, 28, 24);
	scr_topupdate = 0;	// this was disabled by rjr in the hw source for what reason?
}


/*
================
Draw_EndDisc

Erases the disc icon.
Call after completing any disc IO
================
*/
void Draw_EndDisc (void)
{
/* this is causing problems, at least with mgl-win32.
   the sdl driver seems to work fine either way. the
   problem should be some kind of a bad interaction
   with D_ShowLoadingSize(), due to clashes in direct
   access usage I think: didn't look at it carefully,
   yet. */
#if 0
	if (!draw_disc[0])
		return;

	D_EndDirectRect (vid.width - 28, 0, 28, 24);
	scr_topupdate = 0;	// this was disabled by rjr in the hw source for what reason?
#endif
}
#endif	/* DRAW_LOADINGSKULL */

