/* SPDX-License-Identifier: GPL-2.0-or-later
 * Client model load callbacks for gl_model.c and model.c. The continuation
 * belongs to this stack frame; no model or hunk pointer escapes to Rust. */
#ifndef H2_CL_CONTENT_H
#define H2_CL_CONTENT_H

typedef struct {
	const char *name, *priority;
	byte *data;
	size_t len, cursor;
	int gl, crash, enhanced, alias, hunk, present, placeholder, have_world, changed;
	unsigned int old_dirs, dirs, path_id, candidate_id;
	int md5, flags, sync;
} model_load_t;

typedef enum {
	LOAD_START, LOAD_CACHE, LOAD_READ, LOAD_PREPARE, LOAD_PLACEHOLDER,
	LOAD_ALIAS, LOAD_SPRITE, LOAD_BRUSH, LOAD_WORLD, LOAD_INVALIDATE,
	LOAD_TEXTURES, LOAD_PROBE, LOAD_SUBSTITUTE, LOAD_INHERIT, LOAD_MESH,
	LOAD_PRESENT, LOAD_ABSENT, LOAD_MISSING, LOAD_PRECACHE, LOAD_WARN,
	LOAD_UNSUPPORTED, LOAD_BAD_MESH
} model_action_t;

extern model_action_t HW_ModelLoad (model_load_t *, model_action_t, int);

#ifdef GLQUAKE
extern int HW_MD5Bounds (const void *, int, size_t, vec3_t, vec3_t);

static qboolean Mod_ReadMesh (qmodel_t *mod, const model_load_t *load,
			      const char *path, const byte *data, long length)
{
	vec3_t mins = {0}, maxs = {0};
	aliashdr_t *hdr;
	int have_radius = 1;

	if (load->md5)
		hdr = MD5_LoadMesh (path, data, 1024 * 1024, mins, maxs);
	else
		hdr = MD3_LoadMesh (path, data, (int)length, mins, maxs);
	if (!hdr)
		return false;
	if (load->md5)
		have_radius = HW_MD5Bounds (hdr->posedata ? (byte *)hdr + hdr->posedata : NULL,
					    hdr->numverts, sizeof(iqmvert_t), mins, maxs);
	mod->type = mod_alias;
	mod->cache_is_hunk = true;
	mod->cache.data = hdr;
	VectorCopy (mins, mod->mins);
	VectorCopy (maxs, mod->maxs);
	mod->radius = have_radius ? RadiusFromBounds (mins, maxs) : 0;
	mod->flags = load->flags;
	mod->numframes = hdr->numframes;
	mod->synctype = (synctype_t)load->sync;
	return true;
}
#endif

static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash)
{
	model_load_t load = {0};
	model_action_t action = LOAD_START;
	byte stackbuf[1024];
	int ok = 0;
#ifdef GLQUAKE
	char base[MAX_QPATH], path[MAX_QPATH];
	load.gl = 1;
	load.hunk = mod->cache_is_hunk;
#endif
	load.name = mod->name;
	load.crash = crash;
	load.alias = mod->type == mod_alias;
	load.present = mod->needload == NL_PRESENT;
	load.placeholder = mod->is_placeholder;
	for (;;)
	{
		action = HW_ModelLoad (&load, action, ok);
		switch (action)
		{
		case LOAD_CACHE:
			ok = Cache_Check (&mod->cache) != NULL;
			break;
		case LOAD_READ:
			load.data = FS_LoadStackFile (load.name, stackbuf, sizeof(stackbuf), &mod->path_id);
			/* A sidecar lookup will overwrite fs_filesize. */
			load.len = load.data ? (size_t)fs_filesize : 0;
			load.path_id = mod->path_id;
			break;
		case LOAD_PREPARE:
			COM_FileBase (load.name, loadname, sizeof(loadname));
			loadmodel = mod;
#ifdef GLQUAKE
			Mod_ClearLerpPairs (mod);
			mod->alias_warp.size = 0.0f;
			mod->alias_warp.flat = 1.0f;
			load.have_world = mod_texture_world != NULL;
			load.enhanced = r_enhancedmodels.integer;
			load.priority = r_enhancedmodels_prio.string;
#endif
			break;
		case LOAD_PLACEHOLDER:
			COM_FileBase (load.name, loadname, sizeof(loadname));
			loadmodel = mod;
			load.data = Mod_SynthPlaceholderMDL (&load.len);
			/* fall through */
		case LOAD_ALIAS:
			Mod_LoadAliasModel (mod, load.data, (long)load.len);
			break;
		case LOAD_SPRITE:
			Mod_LoadSpriteModel (mod, load.data, (long)load.len);
			break;
#ifdef GLQUAKE
		case LOAD_PROBE:
			COM_StripExtension (load.name, base, sizeof(base));
			q_snprintf (path, sizeof(path), "%s%s", base, load.md5 ? ".md5mesh" : ".md3");
			ok = FS_FileExists (path, &load.candidate_id);
			break;
		case LOAD_SUBSTITUTE:
		{
			/* The original MDL may still occupy the temporary hunk. */
			byte *data = FS_LoadMallocFile (path, NULL);
			long size = fs_filesize;
			ok = data != NULL;
			if (data)
			{
				Mod_SetAliasModelExtraFlags (mod);
				ok = Mod_ReadMesh (mod, &load, path, data, size);
				free (data);
			}
			break;
		}
		case LOAD_INHERIT:
			Mod_FixupMissingModelFlags (mod);
			Mod_SetExtraFlags (mod);
			Mod_SaveAliasModelDefaults (mod);
			Con_DPrintf ("Mod_TryEnhancedModel: %s substituted for %s\n", path, load.name);
			break;
		case LOAD_MESH:
			ok = Mod_ReadMesh (mod, &load, load.name, load.data, (long)load.len);
			break;
		case LOAD_INVALIDATE:
			Mod_InvalidateAliasModels ();
			break;
		case LOAD_TEXTURES:
			R_TextEff_Apply ();
			break;
		case LOAD_WORLD:
		{
			unsigned int settings = Mod_TextureSettings ();
			load.old_dirs = mod_mapdirs;
			load.changed = settings != mod_texture_settings;
			mod_texture_world = mod;
			mod_texture_settings = settings;
			load.dirs = mod_mapdirs = IMG_SetTextureMap (load.name);
		}
#endif
			/* fall through */
		case LOAD_BRUSH:
			Mod_LoadBrushModel (mod, load.data, (long)load.len);
			break;
		case LOAD_PRESENT:
			/* Never commit before the last callback: it can Host_Error. */
			mod->needload = NL_PRESENT;
			return mod;
		case LOAD_ABSENT:
			return NULL;
		case LOAD_MISSING:
			Sys_Error ("%s: %s not found", __thisfunc__, load.name);
		case LOAD_UNSUPPORTED:
			Sys_Error ("%s: MD3 models are not supported by the classic web port", load.name);
		case LOAD_BAD_MESH:
			Sys_Error ("%s: %s is not a valid %s", __thisfunc__, load.name, load.md5 ? "md5mesh" : "md3");
		default:
			Sys_Error ("%s: invalid model load action %d", __thisfunc__, action);
		}
	}
}

/* Only gamecode-driven precaches allow a stand-in. A missing engine asset
 * must still fail. Warn once per slot, not once per entity using it. */
qmodel_t *Mod_ForNamePlaceholder (const char *name)
{
	model_load_t load = {0};
	qmodel_t *mod = Mod_FindName (name);
	qmodel_t *loaded;

	load.placeholder = mod->is_placeholder;
	loaded = Mod_LoadModelBatched (mod, false);
	if (HW_ModelLoad (&load, LOAD_PRECACHE, loaded != NULL) == LOAD_WARN)
	{
		Con_Printf ("Warning: model \"%s\" not found, using placeholder\n", name);
		mod->is_placeholder = true;
		loaded = Mod_LoadModelBatched (mod, false);
	}
	return loaded;
}
#endif
