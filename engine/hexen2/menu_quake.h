/*
 * menu_quake.h -- Quake's menu art, from the mounted Quake PAK (#1227)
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

#ifndef HX2_MENU_QUAKE_H
#define HX2_MENU_QUAKE_H

/* Quake's palette and conchars could be read: the Quake menus can draw.
 * Loads them on first use. */
qboolean MQ_Ready (void);

/* gfx/<name>.lmp from the Quake PAK (path_id 0 only), in Quake's colours,
 * or NULL.  Rows top..top+height of it when height > 0, the whole picture
 * when height is 0.  The result belongs to the cache: valid until the next
 * MQ_ArtPurged. */
qpic_t *MQ_CachePic (const char *name);
qpic_t *MQ_CachePicRows (const char *name, int top, int height);

/* Quake's 128x128 conchars, made with Draw_MakeQuakePic, or NULL. */
qpic_t *MQ_Conchars (void);

/* text in Quake's conchars at twice the size, as Ironwail's M_PrintEx
 * (..., 16, text) draws it; glyphs as given (add 128 for the coloured
 * half).  Cached by text. */
qpic_t *MQ_BigText (const char *text);

/* Forget every picture: the renderer's textures went (a map change's purge,
 * vid_restart, a game change) or the Quake PAK changed. */
void MQ_ArtPurged (void);

/* menu.c's: Quake's conchars while pure Quake has Quake's menus, for the
 * console to draw in (#1227); NULL in every other game. */
qpic_t *M_QuakeConchars (void);

/* Hexen II's 512-glyph console character as Quake's 256: Hexen II's
 * coloured half (256..511) is Quake's (128..255), and a high-bit character
 * swaps to the other half, as Quake's M_Print does. */
#define	MQ_GLYPH(num)	(((num) & 255) ^ (((num) >> 1) & 128))

#endif	/* HX2_MENU_QUAKE_H */
