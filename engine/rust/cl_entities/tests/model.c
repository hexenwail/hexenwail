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
 */

/*
===============
Mod_Extradata

Caches the data if needed
===============
*/
void *Mod_Extradata (qmodel_t *mod)
{
	void	*r;

	r = Cache_Check (&mod->cache);
	if (r)
		return r;

	Mod_LoadModelBatched (mod, true);

	if (!mod->cache.data)
		Sys_Error ("%s: caching failed", __thisfunc__);
	return mod->cache.data;
}

/*
===================
Mod_ClearAll
===================
*/
void Mod_ClearAll (void)
{
	int		i;
	qmodel_t	*mod;

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		mod->needload = NL_UNREFERENCED;
	}
}

/*
=================
Mod_SaveAliasModelDefaults

Snapshot the model's load-time flags / ex_flags / glow_settings.  The
pimpmodel() builtin writes through to the shared model so a map's
misc_modelpimp affects every entity using that model; the snapshot is
what Mod_RestoreAliasModelDefaults rolls back to on map change.

uhexen2-oq0a.
=================
*/
void Mod_SaveAliasModelDefaults (qmodel_t *mod)
{
	mod->orig_flags = mod->flags;
	mod->orig_ex_flags = mod->ex_flags;
	memcpy(mod->orig_glow_settings, mod->glow_settings, sizeof(mod->orig_glow_settings));
	mod->orig_state_saved = true;
}

/*
=================
Mod_RestoreAliasModelDefaults

Walk every loaded alias model and restore the snapshot taken at load
time.  Called on map change, before the renderer's per-entity override
table is cleared, so a map's misc_modelpimp mutations don't bleed into
the next map.

uhexen2-oq0a.
=================
*/
void Mod_RestoreAliasModelDefaults (void)
{
	int		i;

	for (i = 0; i < mod_numknown; i++)
	{
		qmodel_t *mod = &mod_known[i];
		if (mod->type != mod_alias || !mod->orig_state_saved)
			continue;
		mod->flags = mod->orig_flags;
		mod->ex_flags = mod->orig_ex_flags;
		memcpy(mod->glow_settings, mod->orig_glow_settings, sizeof(mod->glow_settings));
	}
}

/*
==================
Mod_FindExisting

The entry Mod_FindName would return for a name it already knows, loaded or
not, and NULL instead of allocating one for a name it does not.  For callers
that must not grow mod_known, such as the pimpmodel() builtin (#801).
==================
*/
qmodel_t *Mod_FindExisting (const char *name)
{
	int		i, key;

	if (!name[0])
		return NULL;

	key = Hash_GenerateKeyString (&hash_mod, name, true);
	for (i = Hash_First(&hash_mod, key); i != -1; i = Hash_Next(&hash_mod, i))
	{
		if (!strcmp (mod_known[i].name, name))
			return &mod_known[i];
	}
	return NULL;
}

/*
==================
Mod_FindName

==================
*/
qmodel_t *Mod_FindName (const char *name)
{
	int		i, key;
	qmodel_t	*mod;

	if (!name[0])
		Sys_Error ("%s: NULL name", __thisfunc__);

//
// search the currently loaded models
//
	mod = Mod_FindExisting (name);

	if (!mod)
	{
		key = Hash_GenerateKeyString (&hash_mod, name, true);
		if (mod_numknown == MAX_MOD_KNOWN)
		{
			for (i = 0; i < mod_numknown; i++)
			{
				mod = &mod_known[i];
				if (mod->needload == NL_UNREFERENCED && mod->type != mod_alias)
					break;
			}
			if (i < mod_numknown)
			{
				Hash_Add (&hash_mod, key, i);
				mod = &mod_known[i];
				if (mod->type == mod_alias)
				{
					if (Cache_Check (&mod->cache))
						Cache_Free (&mod->cache);
				}
				else if (mod->type == mod_sprite)
					mod->cache.data = NULL;
			}
			else
				Sys_Error ("mod_numknown == MAX_MOD_KNOWN");
		}
		else
		{
			Hash_Add (&hash_mod, key, mod_numknown);
			mod = &mod_known[mod_numknown];
			mod_numknown++;
		}
		q_strlcpy (mod->name, name, MAX_QPATH);
		mod->needload = NL_NEEDS_LOADED;
		/* Reached only for a fresh or recycled slot, never for a name
		 * already known.  A recycled slot must not inherit the previous
		 * model's verdict: a stale flag would quietly placeholder a
		 * genuinely broken engine asset that Mod_ForName(..., true) is
		 * supposed to die on. */
		mod->is_placeholder = false;
	}

	return mod;
}

/*
==================
Mod_TouchModel

==================
*/
void Mod_TouchModel (const char *name)
{
	qmodel_t	*mod;

	mod = Mod_FindName (name);

	if (mod->needload == NL_PRESENT)
	{
		if (mod->type == mod_alias)
			Cache_Check (&mod->cache);
	}
}
