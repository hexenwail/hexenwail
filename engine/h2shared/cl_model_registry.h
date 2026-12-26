/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Included once, by the client's selected model loader. qmodel_t and its
 * embedded cache_user_t never move. No engine operation that can raise an
 * error runs on a Rust stack, including cache LRU and texture callbacks. */
#include <stddef.h>

typedef struct {
	size_t stride, name, needload, type, placeholder, data;
	size_t flags, ex_flags, glow, orig_flags, orig_ex_flags, orig_glow, saved;
	size_t hunk, pending;
} mod_layout_t;
#define MOD_FIELD(field) offsetof(qmodel_t, field)
static const mod_layout_t mod_layout = {
	sizeof(qmodel_t), MOD_FIELD(name), MOD_FIELD(needload), MOD_FIELD(type),
	MOD_FIELD(is_placeholder), MOD_FIELD(cache.data),
	MOD_FIELD(flags), MOD_FIELD(ex_flags), MOD_FIELD(glow_settings),
	MOD_FIELD(orig_flags), MOD_FIELD(orig_ex_flags), MOD_FIELD(orig_glow_settings),
	MOD_FIELD(orig_state_saved),
#ifdef GLQUAKE
	MOD_FIELD(cache_is_hunk), MOD_FIELD(pending_skins)
#else
	0, 0
#endif
};
#undef MOD_FIELD
_Static_assert(MAX_QPATH == 64 && GLOW_SETTINGS_COUNT == 10 && sizeof(modtype_t) == 4 &&
	       sizeof(qboolean) == 4 && mod_alias == 2 && mod_sprite == 1 &&
	       NL_PRESENT == 0 && NL_NEEDS_LOADED == 1 && NL_UNREFERENCED == 2,
	       "cl_entities model ABI");

enum { MOD_KEEP, MOD_REMOVE, MOD_FREE_CACHE, MOD_FREE_HUNK };
enum { MOD_RETURN, MOD_CHECK, MOD_LOAD, MOD_LOAD_KEEP_FLAGS, MOD_FAILED };
enum { MOD_TOUCH, MOD_PROBE, MOD_RELOAD, MOD_LOADED };
enum { MOD_CHANGED = 1, MOD_SKINS = 2 };
extern int h2_mod_find (const mod_layout_t *, qmodel_t *, int *, int, const char *,
			int, const int *, const int *, int, int *);
extern int h2_mod_clear (const mod_layout_t *, qmodel_t *, int, int, int, int);
extern void h2_mod_retire (const mod_layout_t *, qmodel_t *, int, int);
extern int h2_mod_cache (const mod_layout_t *, qmodel_t *, int, int);
extern int h2_mod_defaults (const mod_layout_t *, qmodel_t *, int);

static int Mod_RegistryLookup (const char *name, int create)
{
	int key = Hash_GenerateKeyString (&hash_mod, name, true);
	int insert = 0;
	int slot = h2_mod_find (&mod_layout, mod_known, &mod_numknown, MAX_MOD_KNOWN, name,
				key, hash_mod.hash, hash_mod.indexChain, create, &insert);
	if (insert)
		Hash_Add (&hash_mod, key, slot);
	return slot;
}

qmodel_t *Mod_FindExisting (const char *name)
{
	int slot = Mod_RegistryLookup (name, 0);
	return slot < 0 ? NULL : &mod_known[slot];
}

qmodel_t *Mod_FindName (const char *name)
{
	int slot = Mod_RegistryLookup (name, 1);
	if (slot == -1)
		Sys_Error ("%s: NULL name", __thisfunc__);
	if (slot < 0)
		Sys_Error ("mod_numknown == MAX_MOD_KNOWN");
	return &mod_known[slot];
}

static void Mod_ClearRegistry (int invalidate)
{
	int i, flush = 0, purge = 0, map_skins = 0;
#ifdef GLQUAKE
	GL_FreeAliasGPUMeshes ();
	if (!invalidate)
	{
		mod_texture_world = NULL;
		IMG_SetTextureMap (NULL);
		flush = flush_textures;
		purge = gl_purge_maptex.integer;
		map_skins = mod_mapdirs & IMG_MAP_MODELS;
	}
#endif
	for (i = 0; i < mod_numknown; i++)
	{
		qmodel_t *mod = &mod_known[i];
		int action = h2_mod_clear (&mod_layout, mod, invalidate, flush, purge, map_skins);
		if (action == MOD_KEEP)
			continue;
#ifdef GLQUAKE
		if (action == MOD_REMOVE)
			Hash_Remove (&hash_mod, Hash_GenerateKeyString (&hash_mod, mod->name, true), i);
		else
		{
			Mod_FreePendingSkins (mod);
			if (action == MOD_FREE_CACHE && Cache_Check (&mod->cache))
				Cache_Free (&mod->cache);
		}
		h2_mod_retire (&mod_layout, mod, action, invalidate);
#endif
	}
}

void Mod_ClearAll (void)
{
	Mod_ClearRegistry (0);
}

#ifdef GLQUAKE
static void Mod_InvalidateAliasModels (void)
{
	Mod_ClearRegistry (1);
}
#endif

void Mod_TouchModel (const char *name)
{
	qmodel_t *mod = Mod_FindName (name);
	if (h2_mod_cache (&mod_layout, mod, MOD_TOUCH, 0) == MOD_CHECK)
		Cache_Check (&mod->cache);
}

void *Mod_Extradata (qmodel_t *mod)
{
	int flags, stream = 0;
	int action = h2_mod_cache (&mod_layout, mod, MOD_PROBE, 0);
	if (action == MOD_CHECK && Cache_Check (&mod->cache))
		return mod->cache.data;
	if (action == MOD_RETURN)
		return mod->cache.data;
#ifdef GLQUAKE
	stream = Mod_StreamAliasSkins ();
#endif
	action = h2_mod_cache (&mod_layout, mod, MOD_RELOAD, stream);
	flags = mod->flags;
	Mod_LoadModelBatched (mod, true);
	if (action == MOD_LOAD_KEEP_FLAGS)
		mod->flags = flags;
	if (h2_mod_cache (&mod_layout, mod, MOD_LOADED, 0) == MOD_FAILED)
		Sys_Error ("%s: caching failed", __thisfunc__);
	return mod->cache.data;
}

void Mod_SaveAliasModelDefaults (qmodel_t *mod)
{
	h2_mod_defaults (&mod_layout, mod, 1);
}

void Mod_RestoreAliasModelDefaults (void)
{
	int i;
	for (i = 0; i < mod_numknown; i++)
	{
		qmodel_t *mod = &mod_known[i];
		int action = h2_mod_defaults (&mod_layout, mod, 0);
#ifdef GLQUAKE
		if (action & MOD_CHANGED)
			Mod_SetExtraFlags (mod);
		if (action & MOD_SKINS)
		{
			int resident = h2_mod_cache (&mod_layout, mod, MOD_PROBE, 0);
			if (resident == MOD_RETURN || (resident == MOD_CHECK && Cache_Check (&mod->cache)))
				Mod_ReuploadAliasSkins (mod);
		}
#else
		(void) action;
#endif
	}
}
