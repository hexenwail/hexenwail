/*
 * cl_parse.c -- parse a message received from the server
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

int		cl_protocol;	/* protocol version used by the server */
int		LastServerMessageSize;

qmodel_t	*player_models[MAX_PLAYER_CLASS];


#ifndef GLQUAKE
extern void H2_TranslatePalette (byte *, const byte *, const byte *, const int *, int, int);
#endif
void CL_NewTranslation (int slot)
{
	if (slot < 0 || slot >= cl.maxclients)
		Sys_Error ("%s: slot > cl.maxclients", __thisfunc__);
	if (!cl.scores[slot].playerclass)
		return;

#ifdef GLQUAKE
	R_TranslatePlayerSkin (slot);
	return;
#else

	int colors = cl.scores[slot].colors;
	int top = (colors >> 4) & 15, bottom = colors & 15;
	if (top > 11 || bottom > 11)
		Con_Printf ("Invalid Player Color: %d,%d\n", top, bottom);
	H2_TranslatePalette (cl.scores[slot].translations, vid.colormap, playerTranslation, color_offsets,
			     (int)cl.scores[slot].playerclass, colors);
#endif
}

_Static_assert(NET_MAXMESSAGE == 32768, "parser keepalive storage");
_Static_assert(sizeof(entity_state2_t) == 40 && offsetof(entity_state2_t, origin) == 4 &&
	       offsetof(entity_state3_t, origin) == 4 && sizeof(entity_state3_t) == 40 &&
	       offsetof(entity_state2_t, alpha) == 37 && offsetof(entity_state3_t, alpha) == 37 &&
	       sizeof(qboolean) == 4 && sizeof(ex_item_t) == 68 &&
	       offsetof(ex_inventory_page_t, next) == 528,
	       "H2 protocol records");
_Static_assert(MAX_EDICTS == 32000 && MAX_STATIC_ENTITIES == 2048 && MAX_MODELS == 2048 &&
	       MAX_SOUNDS == 1024 && MAX_CLIENT_STATES == 8192 && MAX_FRAMES == 5 &&
	       MAX_LIGHTSTYLES == 256 && MAX_CLIENTS == 16 && MAX_CL_STATS == 32 &&
	       MAX_QPATH == 64 && MAX_ITEMS_EX == 256 && MAX_INVENTORY_EX_PAGES == 8 &&
	       MAX_PLAYER_CLASS == 5 && MAX_INVENTORY_EX == 32 && sizeof(cl.levelname) == 40 &&
	       sizeof(cl.midi_name) == 128 && sizeof(cl.mod_name) == 128 &&
	       sizeof(cl.puzzle_pieces[0]) == 10, "H2 parser limits");

_Static_assert(MAX_SCOREBOARDNAME == 32 && VID_GRADES == 64 && sizeof(scoreboard_t) == 16432,
               "H2 scoreboard ABI");
_Static_assert(COLOR_R == 0 && COLOR_G == 1 && COLOR_B == 2 && COLOR_A == 3 &&
               ST_RAND == 1 && sizeof(synctype_t) == 4, "H2 model fields");
const struct {
	byte *const *colors;
	byte *global;
	size_t name, path, sync, flags, glow;
	int rand_max;
} H2_ParseRenderer = {
	&vid.colormap, globalcolormap, offsetof(qmodel_t, name), offsetof(qmodel_t, path_id),
	offsetof(qmodel_t, synctype), offsetof(qmodel_t, ex_flags), offsetof(qmodel_t, glow_settings), RAND_MAX
};
