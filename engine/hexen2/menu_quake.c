/*
 * menu_quake.c -- Quake's menu art, from the mounted Quake PAK (#1227)
 *
 * The Quake menus (menu.c, "QUAKE MENUS") draw Quake's own pictures, font
 * and box, the way Ironwail's Quake/menu.c does with Draw_CachePic.  Here
 * those come from the Quake PAK the mode mounted at path_id 0, under the
 * private quake/ names quakefs.rs gives them, so they can never stand in for
 * Hexen II's menu art of the same name (gfx/box_tl.lmp, gfx/menudot1.lmp).
 * Every picture goes through Draw_MakeQuakePic, the status bar's route
 * (sbar_quake.c): GL draws it in Quake's palette, the 8bpp renderer maps it
 * to the nearest Hexen II colours, as it does a Quake map's textures.
 *
 * The cache follows the textures, as sbar_quake.c's does: MQ_ArtPurged runs
 * from D_ClearOpenGLTextures (a map change deletes the late textures this
 * art lives in) and from Sbar_Init (vid_restart, a game change), and a
 * different Quake mount (FS_QuakeGeneration) drops it too.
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
 */

#include "quakedef.h"
#include "menu_quake.h"

/* The menus name about 40 pictures (6 menudots, 10 box pieces, 6 help
 * pages, titles and the main menu's slices). */
#define	MQ_MAXPICS		64
#define	MQ_KEYLEN		48

typedef struct
{
	char	key[MQ_KEYLEN];
	qpic_t	*pic;		/* NULL: tried, and the PAK lacks it */
} mqpic_t;

static mqpic_t	mq_pics[MQ_MAXPICS];
static int	mq_numpics;

static byte	mq_palette[768];
static byte	mq_charsrc[128 * 128];	/* the conchars lump, 255 transparent */
static qpic_t	*mq_conchars;
static enum { MQ_UNTRIED, MQ_READY, MQ_FAILED } mq_state;
static unsigned int	mq_generation;

void MQ_ArtPurged (void)
{
	int	i;

	for (i = 0; i < mq_numpics; i++)
		free (mq_pics[i].pic);
	mq_numpics = 0;
	free (mq_conchars);
	mq_conchars = NULL;
	mq_state = MQ_UNTRIED;
}

/* A different Quake PAK (or none) is mounted: what was read is not its. */
static void MQ_CheckGeneration (void)
{
	if (mq_generation != FS_QuakeGeneration ())
	{
		MQ_ArtPurged ();
		mq_generation = FS_QuakeGeneration ();
	}
}

/* A qpic laid out in memory -- width, height, pixels -- from an lmp,
 * byte-swapped and bounds-checked, as SbarQ_ParsePic.  Freed by the
 * caller. */
static qpic_t *MQ_ParsePic (const byte *data, long size)
{
	qpic_t	*pic;
	int	w, h;

	if (size < 8)
		return NULL;
	w = LittleLong (((const int *) data)[0]);
	h = LittleLong (((const int *) data)[1]);
	if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || (long) w * h > size - 8)
		return NULL;
	pic = (qpic_t *) malloc (sizeof(qpic_t) + w * h);
	if (!pic)
		return NULL;
	pic->width = w;
	pic->height = h;
	memcpy (pic->data, data + 8, w * h);
	return pic;
}

/* The bytes of a file in the Quake PAK, and only there. */
static byte *MQ_LoadQuakeFile (const char *path)
{
	unsigned int	path_id;
	byte		*data;

	data = FS_LoadMallocFile (path, &path_id);
	if (data && path_id != 0)
	{
		free (data);
		return NULL;
	}
	return data;
}

/* Quake's conchars is a bare 128x128 lump in gfx.wad with 0 transparent;
 * make it 255 transparent, as Quake's Draw_Init does. */
static qboolean MQ_LoadConchars (byte *wad, long size)
{
	const wadinfo_t		*header = (const wadinfo_t *) wad;
	const lumpinfo_t	*lump;
	int	i, j, numlumps, ofs, pos, len;

	if (size < (long) sizeof(wadinfo_t) || memcmp (header->identification, "WAD2", 4))
		return false;
	numlumps = LittleLong (header->numlumps);
	ofs = LittleLong (header->infotableofs);
	if (numlumps < 0 || ofs < 0 || ofs > size ||
	    numlumps > (size - ofs) / (long) sizeof(lumpinfo_t))
		return false;
	lump = (const lumpinfo_t *) (wad + ofs);
	for (i = 0; i < numlumps; i++, lump++)
	{
		if (q_strncasecmp (lump->name, "conchars", sizeof(lump->name)))
			continue;
		pos = LittleLong (lump->filepos);
		len = LittleLong (lump->disksize);
		if (lump->compression != CMP_NONE || pos < 0 || len < 128 * 128 ||
		    pos > size || len > size - pos)
			return false;
		for (j = 0; j < 128 * 128; j++)
			mq_charsrc[j] = wad[pos + j] ? wad[pos + j] : 255;
		return true;
	}
	return false;
}

qboolean MQ_Ready (void)
{
	byte	*pal, *wad;
	qpic_t	*src;
	qboolean	ok;

	MQ_CheckGeneration ();
	if (mq_state != MQ_UNTRIED)
		return mq_state == MQ_READY;

	mq_state = MQ_FAILED;
	pal = MQ_LoadQuakeFile ("gfx/quakepal.lmp");
	ok = pal && fs_filesize == (long) sizeof(mq_palette);
	if (ok)
		memcpy (mq_palette, pal, sizeof(mq_palette));
	free (pal);
	if (!ok)
		return false;

	wad = MQ_LoadQuakeFile ("quake/gfx.wad");
	ok = wad && MQ_LoadConchars (wad, fs_filesize);
	free (wad);
	if (!ok)
		return false;

	src = (qpic_t *) malloc (sizeof(qpic_t) + sizeof(mq_charsrc));
	if (!src)
		return false;
	src->width = src->height = 128;
	memcpy (src->data, mq_charsrc, sizeof(mq_charsrc));
	mq_conchars = Draw_MakeQuakePic ("qmenu:conchars", src, mq_palette);
	free (src);
	mq_state = MQ_READY;
	return true;
}

qpic_t *MQ_Conchars (void)
{
	return MQ_Ready () ? mq_conchars : NULL;
}

static mqpic_t *MQ_Find (const char *key)
{
	int	i;

	for (i = 0; i < mq_numpics; i++)
	{
		if (!strcmp (mq_pics[i].key, key))
			return &mq_pics[i];
	}
	return NULL;
}

/* Remember key's picture, src made drawable (NULL is remembered too, so a
 * picture the PAK lacks is looked for once, not every frame). */
static qpic_t *MQ_Store (const char *key, const qpic_t *src)
{
	mqpic_t	*e;

	if (mq_numpics == MQ_MAXPICS)
		return NULL;
	e = &mq_pics[mq_numpics++];
	q_strlcpy (e->key, key, sizeof(e->key));
	e->pic = src ? Draw_MakeQuakePic (va("qmenu:%s", key), src, mq_palette) : NULL;
	return e->pic;
}

qpic_t *MQ_CachePicRows (const char *name, int top, int height)
{
	char	key[MQ_KEYLEN];
	mqpic_t	*e;
	byte	*data;
	qpic_t	*src, *rows, *pic;

	if (!MQ_Ready ())
		return NULL;
	if (height > 0)
		q_snprintf (key, sizeof(key), "%s#%d+%d", name, top, height);
	else
		q_strlcpy (key, name, sizeof(key));
	if ((e = MQ_Find (key)) != NULL)
		return e->pic;

	data = MQ_LoadQuakeFile (va("quake/%s", name));
	src = data ? MQ_ParsePic (data, fs_filesize) : NULL;
	free (data);
	if (src && height > 0)
	{
		/* a band of rows, clipped to the picture */
		if (top < 0 || top >= src->height)
			height = 0;
		else if (top + height > src->height)
			height = src->height - top;
		rows = height > 0 ? (qpic_t *) malloc (sizeof(qpic_t) + src->width * height) : NULL;
		if (rows)
		{
			rows->width = src->width;
			rows->height = height;
			memcpy (rows->data, src->data + top * src->width, src->width * height);
		}
		free (src);
		src = rows;
	}
	pic = MQ_Store (key, src);
	free (src);
	return pic;
}

qpic_t *MQ_CachePic (const char *name)
{
	return MQ_CachePicRows (name, 0, 0);
}

qpic_t *MQ_BigText (const char *text)
{
	char	key[MQ_KEYLEN];
	mqpic_t	*e;
	qpic_t	*src, *pic;
	int	len, i, x, y, w;

	if (!MQ_Ready ())
		return NULL;
	q_snprintf (key, sizeof(key), "text:%s", text);
	if ((e = MQ_Find (key)) != NULL)
		return e->pic;

	len = (int) strlen (text);
	if (len == 0 || len > MQ_KEYLEN)
		return NULL;
	w = len * 16;
	src = (qpic_t *) malloc (sizeof(qpic_t) + w * 16);
	if (!src)
		return NULL;
	src->width = w;
	src->height = 16;
	for (i = 0; i < len; i++)
	{
		int	num = (byte) text[i];
		const byte	*glyph = mq_charsrc + (num >> 4) * 8 * 128 + (num & 15) * 8;

		for (y = 0; y < 16; y++)
		{
			for (x = 0; x < 16; x++)
				src->data[y * w + i * 16 + x] = glyph[(y >> 1) * 128 + (x >> 1)];
		}
	}
	pic = MQ_Store (key, src);
	free (src);
	return pic;
}
