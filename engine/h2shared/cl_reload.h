/* SPDX-License-Identifier: GPL-2.0-or-later
 * Model reload callbacks for the GL and GLES texture restart pass. */
#ifndef H2_CL_RELOAD_H
#define H2_CL_RELOAD_H

typedef enum {
	RELOAD_SKIP, RELOAD_MESH_SKIN, RELOAD_SPRITE, RELOAD_ALIAS, RELOAD_RESIDENT_ALIAS
} model_reload_t;
extern model_reload_t HW_ModelReload (int, int, int, int, int, int, int);

static void Mod_ReloadModel (qmodel_t *mod)
{
	model_reload_t action = HW_ModelReload (mod->type == mod_alias, mod->type == mod_sprite,
		mod->cache_is_hunk, mod->needload == NL_PRESENT, mod->needload == NL_UNREFERENCED,
		mod->pending_skins != NULL, mod->pending_skins && Mod_StreamAliasSkins ());

	switch (action)
	{
	case RELOAD_SKIP:
		break;
	case RELOAD_MESH_SKIN:
		Mod_LoadMeshSkin (mod->cache.data, mod->name, NULL);
		break;
	case RELOAD_SPRITE:
		mod->needload = NL_NEEDS_LOADED;
		spr_reload_only = true;
		Mod_LoadModelBatched (mod, false);
		spr_reload_only = false;
		break;
	case RELOAD_ALIAS:
	case RELOAD_RESIDENT_ALIAS:
	{
		int flags = mod->flags;
		Mod_FreePendingSkins (mod);
		if (Cache_Check (&mod->cache))
			Cache_Free (&mod->cache);
		mod->needload = NL_NEEDS_LOADED;
		Mod_LoadModelBatched (mod, false);
		if (action == RELOAD_RESIDENT_ALIAS && mod->pending_skins)
			mod->flags = flags;
		break;
	}
	}
}
#endif
