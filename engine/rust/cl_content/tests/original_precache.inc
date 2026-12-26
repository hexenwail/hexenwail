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
/*
==================
Mod_ForNamePlaceholder

Mod_ForName for content the gamecode precached: a map built against a mod the
player does not have must still come up, with the gaps named on the console,
the way ED_LoadFromFile already reports entities it has no spawn function for.

Only for gamecode-driven precaches.  Engine assets (cl_tent.c, cl_effect.c)
keep Mod_ForName(..., true): one of those missing means the install's own
data1 is broken, and a checkerboard would hide that.
==================
*/
qmodel_t *Mod_ForNamePlaceholder (const char *name)
{
	qmodel_t	*mod;

	mod = Mod_FindName (name);

	if (!mod->is_placeholder)
	{
		qmodel_t	*loaded = Mod_LoadModelBatched (mod, false);

		if (loaded)
			return loaded;

		/* Said once per model, not once per entity using it. */
		Con_Printf ("Warning: model \"%s\" not found, using placeholder\n", name);
		mod->is_placeholder = true;
	}

	return Mod_LoadModelBatched (mod, false);
}
