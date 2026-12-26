/*
 * model.c -- model loading and caching
 * models are the only shared resource between a client and server
 * running on the same machine.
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
 *
 */
	// Reload alias models and sprites
	for (j = 0; j < mod_numknown; j++)
	{
		/* MD3/MD5 headers live on the hunk, outside the cache LRU.
		 * Reload just the skin; reparsing would leak the old mesh. */
		if (mod_known[j].type == mod_alias && mod_known[j].cache_is_hunk)
		{
			if (mod_known[j].needload == NL_PRESENT)
				Mod_LoadMeshSkin (mod_known[j].cache.data, mod_known[j].name, NULL);
			continue;
		}

		if ((mod_known[j].type == mod_alias) && (mod_known[j].needload != NL_UNREFERENCED))
		{
			int flags = mod_known[j].flags;
			qboolean present = mod_known[j].needload == NL_PRESENT;

			/* Unseen MDLs have no GL names to replace. Their indexed
			 * records survive a restart, just like a mesh's shader name. */
			if (mod_known[j].pending_skins && Mod_StreamAliasSkins ())
				continue;
			Mod_FreePendingSkins (&mod_known[j]);
			if (Cache_Check(&(mod_known[j].cache)))
				Cache_Free(&(mod_known[j].cache));
			mod_known[j].needload = NL_NEEDS_LOADED;
			Mod_LoadModelBatched(mod_known + j, false);
			if (present && mod_known[j].pending_skins)
				mod_known[j].flags = flags;
		}
		else if ((mod_known[j].type == mod_sprite) && (mod_known[j].needload != NL_UNREFERENCED))
		{
			mod_known[j].needload = NL_NEEDS_LOADED;
			spr_reload_only = true;
			Mod_LoadModelBatched(mod_known + j, false);
			spr_reload_only = false;
		}
	}
