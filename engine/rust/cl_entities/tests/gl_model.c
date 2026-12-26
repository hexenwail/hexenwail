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

static void Mod_InvalidateAliasModels (void)
{
	int		i;
	qmodel_t	*mod;

	GL_FreeAliasGPUMeshes ();

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (mod->type != mod_alias || !mod->name[0])
			continue;
		Mod_FreePendingSkins (mod);
		if (!mod->cache_is_hunk && Cache_Check (&mod->cache))
			Cache_Free (&mod->cache);
		mod->cache_is_hunk = false;
		mod->cache.data = NULL;
		mod->needload = NL_NEEDS_LOADED;
	}
}

/*
===============
Mod_Extradata

Caches the data if needed
===============
*/
void *Mod_Extradata (qmodel_t *mod)
{
	void	*r;

	if (mod->cache_is_hunk)
	{
		if (mod->cache.data)
			return mod->cache.data;
	}
	else
	{
		r = Cache_Check (&mod->cache);
		if (r)
			return r;
	}

	/* A streamed MDL can lose its geometry even during upload. Keep
	 * the current map's pimpmodel overrides when it comes back. */
	if (mod->pending_skins || (mod->type == mod_alias && mod->needload == NL_PRESENT &&
				   Mod_StreamAliasSkins ()))
	{
		int flags = mod->flags;
		Mod_LoadModelBatched (mod, true);
		mod->flags = flags;
	}
	else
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
	int		i, key;
	qmodel_t	*mod;

	GL_FreeAliasGPUMeshes();
	mod_texture_world = NULL;
	IMG_SetTextureMap (NULL);

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{	// Cached aliases must not carry a per-map skin into the next world.
		if (mod->type == mod_alias && !mod->cache_is_hunk)
		{
			if (mod->pending_skins || (flush_textures && gl_purge_maptex.integer) ||
			    (mod_mapdirs & IMG_MAP_MODELS))
			{
				Mod_FreePendingSkins (mod);
				if (Cache_Check(&(mod->cache)))
					Cache_Free(&(mod->cache));
				mod->needload = NL_NEEDS_LOADED;
			}
		}
		else
		{	// Clear all other models completely
			if (mod->name[0])
			{
				key = Hash_GenerateKeyString (&hash_mod, mod->name, true);
				Hash_Remove(&hash_mod, key, i);
			}
			memset(mod, 0, sizeof(qmodel_t));
			mod->needload = NL_UNREFERENCED;
		}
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
		if (!strcmp(mod_known[i].name, name))
			return &(mod_known[i]);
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
	// allow recycling of model handles (Pa3PyX)
	mod = Mod_FindExisting (name);
	if (mod)
		return mod;

	key = Hash_GenerateKeyString (&hash_mod, name, true);
	if (mod_numknown == MAX_MOD_KNOWN)
	{
		for (i = 0; i < mod_numknown; i++)
		{
			if (mod_known[i].needload == NL_UNREFERENCED)
				break;
		}
		if (i < mod_numknown)
		{
			Hash_Add (&hash_mod, key, i);
			mod = &(mod_known[i]);
		}
		else // No free model handle
			Sys_Error ("mod_numknown == MAX_MOD_KNOWN");
	}
	else
	{
		Hash_Add (&hash_mod, key, mod_numknown);
		mod = &(mod_known[mod_numknown++]);
	}
	q_strlcpy (mod->name, name, MAX_QPATH);
	mod->needload = NL_NEEDS_LOADED;
	/* Reached only for a fresh or recycled slot, never for a name already
	 * known.  A recycled slot must not inherit the previous model's verdict:
	 * a stale flag would quietly placeholder a genuinely broken engine asset
	 * that Mod_ForName(..., true) is supposed to die on. */
	mod->is_placeholder = false;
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
		if (mod->type == mod_alias && !mod->cache_is_hunk)
			Cache_Check (&mod->cache);
	}
}

/*
=================
Mod_SaveAliasModelDefaults

Snapshot the model's flags / ex_flags / glow_settings as the load-time
defaults.  Called from the end of Mod_LoadAliasModel{,New}, after
Mod_SetAliasModelExtraFlags and the MDL header flag read.  PimpModel
writes through to the live fields; this snapshot is what
Mod_RestoreAliasModelDefaults rolls back to on map change.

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

/* Is the alias data currently resident, i.e. would Mod_Extradata return
 * without going to disk?  Mirrors the two branches at the top of
 * Mod_Extradata.  Used to keep Mod_RestoreAliasModelDefaults' skin
 * re-upload from dragging an evicted model back off disk during R_NewMap:
 * a model that is not resident gets a full Mod_LoadAliasModel the next
 * time anything asks for it, and that path re-reads the header flags and
 * re-uploads the skins anyway -- GL_LoadTexture forces a fresh upload when
 * the cached texture's TEX_ALPHA/TEX_HOLEY/TEX_FENCE bits disagree with
 * the requested ones.  uhexen2-mr2l. */
static qboolean Mod_AliasDataResident (qmodel_t *mod)
{
	if (mod->cache_is_hunk)
		return mod->cache.data != NULL;
	return Cache_Check (&mod->cache) != NULL;
}

/*
=================
Mod_RestoreAliasModelDefaults

Walk every loaded alias model and restore the snapshot taken at load
time.  Called from R_NewMap before the renderer's pimp_overrides[]
table is cleared.  Removes any cross-map bleed of misc_modelpimp's
shared-state mutations (e.g. demo1 stripping EF_ROTATE for a model
that's a real pickup on later maps).

uhexen2-oq0a.
=================
*/
void Mod_RestoreAliasModelDefaults (void)
{
	int		i;

	for (i = 0; i < mod_numknown; i++)
	{
		qmodel_t *mod = &mod_known[i];
		int	skinbits;

		if (mod->type != mod_alias || !mod->orig_state_saved)
			continue;

		/* Which of the three flags Mod_LoadAllSkins reads to pick a
		 * tex_mode is this restore about to change?  Sampled before the
		 * write below, since that is what clears them. */
		skinbits = (mod->flags ^ mod->orig_flags)
			 & (EF_TRANSPARENT | EF_HOLEY | EF_SPECIAL_TRANS);

		mod->flags = mod->orig_flags;
		mod->ex_flags = mod->orig_ex_flags;
		memcpy(mod->glow_settings, mod->orig_glow_settings, sizeof(mod->glow_settings));
		/* Re-apply engine-set bits (MOD_NOLERP via r_nolerp_list) after
		 * the rollback to orig_flags, in case the cvar changed mid-game. */
		Mod_SetExtraFlags (mod);

		/* uhexen2-mr2l: PF_pimpmodel grants EF_HOLEY into the shared
		 * mod->flags and calls Mod_ReuploadAliasSkins so the skins go up
		 * through GL_Upload8's TEX_HOLEY path, where every palette-index-0
		 * texel becomes alpha 0.  Rolling the flag back here without a
		 * matching re-upload left that alpha in a texture the renderer now
		 * treats as opaque — and the opaque alias path still runs the
		 * discard, at u_alpha_threshold 0.01 (the test is unconditional;
		 * see the khsa r20 comment in salias_frag).  0 < 0.01, so every
		 * index-0 texel kept getting punched out on the following map,
		 * with mip/anisotropic filtering flickering the boundary as the
		 * view angle changed.  Re-upload whenever the restore actually
		 * moves one of those flags, so skin alpha and mod->flags cannot
		 * disagree across a map change.
		 *
		 * Ordered after the mod->flags write above because
		 * Mod_ReuploadAliasSkins passes mod->flags straight through to
		 * Mod_LoadAllSkins. */
		if (skinbits && Mod_AliasDataResident (mod))
			Mod_ReuploadAliasSkins (mod);
	}
}
