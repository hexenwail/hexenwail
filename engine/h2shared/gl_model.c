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

#include "quakedef.h"
#include "bsp_submodels.h"
#include "bsp_palette.h"
#include "bsp_liquid.h"
#include "hashindex.h"
#include "hwal.h"
#include "img_load.h"
#include "gl_sky.h"
#include "mod_placeholder.h"
#include "mod_alias_glow.h"
#include "texteff.h"		/* TextEff_AnimSurfaceClass (#809) */
#include "gl_texteff.h"		/* R_TextEff_Apply for per-map packs */
#include "mdl_warp_math.h"
#include "bspx.h"
#ifdef USE_SDL_GPU
#include "rg_device.h"
#endif

static qmodel_t*	loadmodel;
static char	loadname[MAX_QPATH];	/* for hunk tags */
static qmodel_t	*mod_texture_world;
static unsigned int mod_mapdirs;	/* IMG_MAP_* directories in the current world */

static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash);
static qmodel_t *Mod_LoadModelBatched (qmodel_t *mod, qboolean crash);
static void Mod_ClearLerpPairs (qmodel_t *mod);
static void Mod_LoadSpriteModel (qmodel_t *mod, void *buffer);
static void Mod_LoadBrushModel (qmodel_t *mod, void *buffer, long filesize);
static void Mod_LoadAliasModel (qmodel_t *mod, void *buffer);
static void Mod_LoadAliasModelNew (qmodel_t *mod, void *buffer);
static float RadiusFromBounds (const vec3_t mins, const vec3_t maxs);
static void Mod_FixupMissingModelFlags (qmodel_t *mod);
static void Mod_EnhancedModels_f (cvar_t *cvar);
static qboolean Mod_SetupMD5Model (qmodel_t *mod, const char *srcname,
				   const byte *data, int mdlflags,
				   synctype_t synctype);
static qboolean Mod_TryEnhancedModel (qmodel_t *mod, const mdl_t *mdlhdr);

static void Mod_Print (void);

static cvar_t	external_ents = {"external_ents", "1", CVAR_ARCHIVE};

/* -------------------------------------------------------------------------
 * Enhanced model substitution (Ironwail parity, uhexen2-a5nn.6)
 *
 * QuakeC names progs/foo.mdl and nothing else, so an .md5mesh sitting beside
 * it was unreachable by content no matter how complete the loader was.  With
 * this, loading a .mdl first looks for an enhanced sibling and takes that
 * instead.  Names, defaults and archive flags are Ironwail's (Quake/gl_model.c
 * :42-43) so a config means the same thing in both engines.
 *
 * r_enhancedmodels_priority is Ironwail's "md3,md5", and as of uhexen2-2ah9
 * both tokens name a real loader -- md3 was a dead token for as long as this
 * tree had the MD3 vertex format and no parser for the file.
 * ------------------------------------------------------------------------- */
static cvar_t	r_enhancedmodels = {"r_enhancedmodels", "1", CVAR_ARCHIVE};
static cvar_t	r_enhancedmodels_prio = {"r_enhancedmodels_priority", "md3,md5", CVAR_ARCHIVE};

/* Load visibility from a sidecar .vis when the map's own is missing or wrong.
 * The standard remedy for an unvised third-party map, and it needs no
 * cooperation from whoever built the BSP. */
static cvar_t	external_vis  = {"external_vis", "1", CVAR_ARCHIVE};

/* Spoike, Discord 2026-08-31: "replacement textures should be replacement
 * textures, nothing more", "exporters won't be aware of hexen2's rules".
 * Set 0 to take him at his word -- Mod_RestoreIndexAlpha never runs and a
 * replacement skin's own alpha is always what reaches the GPU.
 *
 * Default 1 keeps current behaviour.  This exists to MEASURE what the
 * reconstruction is holding up, because the answer is not obvious: the
 * branch that looks least defensible (a 24-bit file, which could not have
 * expressed alpha) has two dependents, while the one that looks like a
 * clear author statement (32-bit, uniformly opaque) is load-bearing for
 * eleven models including base-game data1 content.  uhexen2-4y6w */
static cvar_t	r_replacement_restore_alpha = {"r_replacement_restore_alpha", "1", CVAR_ARCHIVE};

/* Read an EF_SPECIAL_TRANS replacement skin's alpha as a TRANSPARENCY, the way
 * every engine before uhexen2-3z3e did.  ON by default, because that is what
 * the installed base was authored against; see Mod_LegacySpecialTransAlpha.
 * Set 0 for a pack authored against current semantics.  uhexen2-4y6w */
static cvar_t	r_legacy_special_trans_alpha = {"r_legacy_special_trans_alpha", "1", CVAR_ARCHIVE};

/* A streamed texture can be first seen long after the map was loaded.
 * Keep it on the same settings as its neighbours until the whole set is
 * rebuilt, even if the player changes a setting and then changes it back. */
static unsigned int mod_texture_settings;

static unsigned int Mod_TextureSettings (void)
{
	return (r_external_textures.integer ? R_TEX_PENDING_EXTERNAL : 0) |
	       (r_legacy_special_trans_alpha.integer ? R_TEX_PENDING_LEGACY_ALPHA : 0) |
	       (gl_fullbrights.integer ? R_TEX_PENDING_FULLBRIGHTS : 0);
}

static unsigned int Mod_ActiveTextureSettings (void)
{
	return mod_texture_world ? mod_texture_settings : Mod_TextureSettings ();
}

unsigned int R_TextureSettingsPending (void)
{
	return mod_texture_world ? mod_texture_settings ^ Mod_TextureSettings () : 0;
}

qboolean R_TextureSettingsCanRestart (void)
{
#ifdef __EMSCRIPTEN__
	return false;	/* the browser owns the canvas */
#else
#ifdef USE_SDL_GPU
	if (R_GPU ())
		return false;	/* vid_restart changes the window, not the textures */
#endif
	return true;
#endif
}

static byte	mod_novis[(MAX_MAP_LEAFS+7)/8];

// 650 should be enough with model handle recycling, but.. (Pa3PyX)
#define	MAX_MOD_KNOWN	2048
static qmodel_t	mod_known[MAX_MOD_KNOWN];
static int	mod_numknown;
static hashindex_t	hash_mod;

static vec3_t	aliasmins, aliasmaxs;

#ifndef H2W
int		entity_file_size;
#endif

static qboolean	spr_reload_only = false;


static qboolean Mod_StreamAliasSkins (void)
{
	return r_texture_streaming.integer && (Mod_ActiveTextureSettings () & R_TEX_PENDING_EXTERNAL);
}

static void Mod_FreePendingSkins (qmodel_t *mod)
{
	free (mod->pending_skins);
	mod->pending_skins = NULL;
}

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
Mod_EnhancedModels_f -- r_enhancedmodels / _priority changed

Ironwail's R_ENHANCEDMODELS_f (Quake/gl_model.c:59).  Substitution is decided
once, at load, so a change has to invalidate what is already loaded or it does
nothing until the next map -- which is the whole point of the callback.

Only alias models are touched; nothing else can be substituted.  Note the cost
on the hunk-backed ones: a substituted MD5 lives in the hunk, which cannot be
freed piecemeal, so each toggle away from and back to a substituted model
leaves one model-sized block behind until Host_ClearMemory resets the hunk at
the next map load.  That is bounded and it is the price of honouring the
cvar immediately; it is not a reason to make the user reload the map.
===============
*/
static void Mod_EnhancedModels_f (cvar_t *cvar)
{
	(void) cvar;

	/* Registration order puts this callback in place before config.cfg is
	 * executed, and there is nothing loaded to invalidate at that point. */
	if (!host_initialized)
		return;

	Mod_InvalidateAliasModels ();
}

/*
===============
Mod_Init
===============
*/
void Mod_Init (void)
{
	Cvar_RegisterVariable (&external_ents);
	Cvar_RegisterVariable (&r_enhancedmodels);
	Cvar_RegisterVariable (&r_enhancedmodels_prio);
	Cvar_SetCallback (&r_enhancedmodels, Mod_EnhancedModels_f);
	Cvar_SetCallback (&r_enhancedmodels_prio, Mod_EnhancedModels_f);
	Cvar_RegisterVariable (&external_vis);
	Cvar_RegisterVariable (&r_replacement_restore_alpha);
	Cvar_RegisterVariable (&r_legacy_special_trans_alpha);
	Cmd_AddCommand ("mcache", Mod_Print);

	memset (mod_novis, 0xff, sizeof(mod_novis));

	Hash_Allocate (&hash_mod, MAX_MOD_KNOWN);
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
===============
Mod_PointInLeaf
===============
*/
mleaf_t *Mod_PointInLeaf (vec3_t p, qmodel_t *model)
{
	mnode_t		*node;
	float		d;
	mplane_t	*plane;

	if (!model)
		Sys_Error ("%s: NULL model", __thisfunc__);
	if (!model->nodes)
		Sys_Error ("%s: model w/o nodes : %s", __thisfunc__, model->name);

	/* Inline models share the node array, not the root of the tree. */
	if ((unsigned)model->hulls[0].firstclipnode >= (unsigned)model->numnodes)
		Sys_Error ("%s: invalid BSP root for %s", __thisfunc__, model->name);
	node = model->nodes + model->hulls[0].firstclipnode;
	while (1)
	{
		if (node->contents < 0)
			return (mleaf_t *)node;
		plane = node->plane;
		d = DotProduct (p,plane->normal) - plane->dist;
		if (d > 0)
			node = node->children[0];
		else
			node = node->children[1];
	}

	return NULL;	// never reached
}


/*
===================
Mod_DecompressVis
===================
*/
static byte *Mod_DecompressVis (byte *in, qmodel_t *model)
{
	static byte	decompressed[(MAX_MAP_LEAFS+7)/8];
	int		c, numleafs, row;
	byte	*out;

	/* numleafs comes from the map (or a submodel record in it), and the
	 * row it sizes lands in a fixed static buffer: clamp it to the
	 * format's leaf cap before it sizes anything.  A map past the cap
	 * was already unrepresentable here -- decompressed[] is the cap. */
	numleafs = model->numleafs;
	if (numleafs < 0)
		numleafs = 0;
	else if (numleafs > MAX_MAP_LEAFS)
		numleafs = MAX_MAP_LEAFS;
	row = (numleafs + 7) >> 3;
	out = decompressed;

	if (!in)
	{	// no vis info, so make all visible
		memset (decompressed, 0xff, row);
		return decompressed;
	}

	/* The zero-run count is a file byte, so one run can claim up to 255
	 * bytes past the row.  Bound each write by what the row still owes
	 * instead of checking after a whole run has been written.  (The
	 * input side has no end pointer to check against -- compressed_vis
	 * is a bare offset into visdata -- so a truncated vis lump can
	 * still be read past; the output can no longer be written past.) */
	while (out - decompressed < row)
	{
		if (*in)
		{
			*out++ = *in++;
			continue;
		}

		c = in[1];
		in += 2;
		if (c > row - (out - decompressed))
			c = row - (out - decompressed);
		memset (out, 0, c);
		out += c;
	}

	return decompressed;
}

byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)
{
	if (leaf == model->leafs)
		return mod_novis;
	return Mod_DecompressVis (leaf->compressed_vis, model);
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
==================
Mod_SetMD5Bounds

Derives mod->mins/maxs from the MD5 rest-pose vertices, then unions in the
animated bounds the .md5anim declared (all-zero when it had none).  Without
this the model keeps the all-zero bbox from Mod_ClearAll and R_CullBox
rejects it from every view; without the anim half, a limb that swings past
the rest silhouette pops the whole model out of view at the frame it does.
Padded like the native alias loaders do.  uhexen2-zjux / uhexen2-7ok0.2.
==================
*/
static void Mod_SetMD5Bounds (qmodel_t *mod, const aliashdr_t *hdr,
			      const vec3_t anim_mins, const vec3_t anim_maxs)
{
	const iqmvert_t	*v;
	vec3_t		mins, maxs;
	qboolean	have_anim;
	int		i, j;

	/* An all-zero pair is the loader's "no animated bounds" signal, and it
	 * is also the one degenerate box that can never be a real extent. */
	have_anim = !VectorCompare (anim_mins, anim_maxs);

	if (hdr->numverts <= 0 || !hdr->posedata)
	{
		if (have_anim)
		{
			VectorCopy (anim_mins, mins);
			VectorCopy (anim_maxs, maxs);
		}
		else
		{
			mod->mins[0] = mod->mins[1] = mod->mins[2] = -16;
			mod->maxs[0] = mod->maxs[1] = mod->maxs[2] = 16;
			mod->radius = 0;
			return;
		}
	}
	else
	{
		v = (const iqmvert_t *)((const byte *)hdr + hdr->posedata);

		mins[0] = maxs[0] = v[0].xyz[0];
		mins[1] = maxs[1] = v[0].xyz[1];
		mins[2] = maxs[2] = v[0].xyz[2];

		for (i = 1; i < hdr->numverts; i++)
		{
			for (j = 0; j < 3; j++)
			{
				if (v[i].xyz[j] < mins[j])
					mins[j] = v[i].xyz[j];
				if (v[i].xyz[j] > maxs[j])
					maxs[j] = v[i].xyz[j];
			}
		}

		if (have_anim)
		{
			for (j = 0; j < 3; j++)
			{
				if (anim_mins[j] < mins[j])
					mins[j] = anim_mins[j];
				if (anim_maxs[j] > maxs[j])
					maxs[j] = anim_maxs[j];
			}
		}
	}

	for (j = 0; j < 3; j++)
	{
		mod->mins[j] = mins[j] - 10;
		mod->maxs[j] = maxs[j] + 10;
	}

	mod->radius = RadiusFromBounds (mod->mins, mod->maxs);
}

/*
==================
Mod_SetupMD5Model

Parse an .md5mesh image and install it on `mod`.  Shared by the direct load of
a .md5mesh QuakeC named itself and by the substitution path; they differ only
in where the flags come from, since a direct load has no .mdl to inherit any.
`srcname` is the file actually being parsed, which is what the sibling
.md5anim lookup and every diagnostic inside the parser key off.
==================
*/
static qboolean Mod_SetupMD5Model (qmodel_t *mod, const char *srcname,
				   const byte *data, int mdlflags,
				   synctype_t synctype)
{
	vec3_t		anim_mins, anim_maxs;
	aliashdr_t	*ahdr;

	VectorClear (anim_mins);
	VectorClear (anim_maxs);
	ahdr = MD5_LoadMesh (srcname, data, 1024*1024, anim_mins, anim_maxs);
	if (!ahdr)
		return false;

	mod->type = mod_alias;
	mod->cache_is_hunk = true;
	mod->cache.data = (void *) ahdr;
	Mod_SetMD5Bounds (mod, ahdr, anim_mins, anim_maxs);
	mod->flags = mdlflags;
	/* The replacement's frame count, not the .mdl's.  The two need not agree
	 * and QuakeC still sends frame numbers meant for the .mdl, so a
	 * mis-authored pair shows up as R_AliasResolveLerp clamping to frame 0
	 * and saying so under `developer 1` -- which is the right failure. */
	mod->numframes = ahdr->numframes;
	mod->synctype = synctype;
	return true;
}

/*
==================
Mod_SetupMD3Model

The .md3 twin of Mod_SetupMD5Model.  Bounds come from the file rather than
from the decoded vertices: MD3 stores a box per frame, so the union of them
covers frames the caller has not asked for yet, which is exactly what culling
a model that is about to animate needs.  uhexen2-2ah9.
==================
*/
static qboolean Mod_SetupMD3Model (qmodel_t *mod, const char *srcname,
				   const byte *data, int datasize, int mdlflags,
				   synctype_t synctype)
{
	vec3_t		mins, maxs;
	aliashdr_t	*ahdr;

	VectorClear (mins);
	VectorClear (maxs);
	ahdr = MD3_LoadMesh (srcname, data, datasize, mins, maxs);
	if (!ahdr)
		return false;

	mod->type = mod_alias;
	mod->cache_is_hunk = true;
	mod->cache.data = (void *) ahdr;
	VectorCopy (mins, mod->mins);
	VectorCopy (maxs, mod->maxs);
	mod->radius = RadiusFromBounds (mod->mins, mod->maxs);
	mod->flags = mdlflags;
	/* The replacement's frame count, not the .mdl's -- see Mod_SetupMD5Model
	 * for why a disagreement is the author's bug to see rather than ours to
	 * paper over. */
	mod->numframes = ahdr->numframes;
	mod->synctype = synctype;
	return true;
}

/*
==================
Enhanced model substitution (uhexen2-a5nn.6)

Ironwail's loader shuffle, Quake/gl_model.c:3236-3370.
==================
*/
typedef qboolean (*mod_enhancedload_t) (qmodel_t *mod, const char *path,
					const mdl_t *mdlhdr);

typedef struct {
	const char		*token;	/* as written in r_enhancedmodels_priority */
	const char		*ext;
	mod_enhancedload_t	load;
} mod_enhanced_t;

static qboolean Mod_LoadMD5Replacement (qmodel_t *mod, const char *path,
					const mdl_t *mdlhdr)
{
	byte		*text;
	qboolean	ok;

	/* The malloc loader on purpose: the .mdl this is standing in for is
	 * still live on the temp hunk (FS_LoadStackFile spills there past 1KB)
	 * and a second temp-hunk load would hand back the same memory. */
	text = FS_LoadMallocFile (path, NULL);
	if (!text)
		return false;

	Mod_SetAliasModelExtraFlags (mod);	/* ex_flags, keyed on the model name */
	ok = Mod_SetupMD5Model (mod, path, text,
				LittleLong (mdlhdr->flags),
				(synctype_t) LittleLong (mdlhdr->synctype));
	free (text);
	if (!ok)
		return false;

	/* The .mdl's flags and the two fixups the .mdl path applies to them.
	 * These have to be inherited: the flags live in the .mdl header and an
	 * .md5mesh has nowhere to carry them, so dropping them stops a
	 * substituted torch spinning and leaves a substituted gib un-holey. */
	Mod_FixupMissingModelFlags (mod);	/* Raven's missing EF_HOLEY */
	Mod_SetExtraFlags (mod);		/* Ironwail r_nolerp_list */
	Mod_SaveAliasModelDefaults (mod);	/* PimpModel restore, uhexen2-oq0a */
	return true;
}

static qboolean Mod_LoadMD3Replacement (qmodel_t *mod, const char *path,
					const mdl_t *mdlhdr)
{
	byte		*data;
	long		datasize;
	qboolean	ok;

	/* The malloc loader for the same reason the MD5 sibling uses it: the
	 * .mdl this stands in for is still live on the temp hunk. */
	data = FS_LoadMallocFile (path, NULL);
	if (!data)
		return false;
	datasize = fs_filesize;		/* describes the call above and nothing else */

	Mod_SetAliasModelExtraFlags (mod);	/* ex_flags, keyed on the model name */
	ok = Mod_SetupMD3Model (mod, path, data, (int) datasize,
				LittleLong (mdlhdr->flags),
				(synctype_t) LittleLong (mdlhdr->synctype));
	free (data);
	if (!ok)
		return false;

	/* Same three fixups the .md5mesh path inherits from the .mdl, and for
	 * the same reason: an .md3 has nowhere to carry Hexen II's model flags,
	 * so a substituted torch would stop spinning without them. */
	Mod_FixupMissingModelFlags (mod);
	Mod_SetExtraFlags (mod);
	Mod_SaveAliasModelDefaults (mod);
	return true;
}

/* Order here does not decide anything -- Mod_TryEnhancedModel walks
 * r_enhancedmodels_priority and looks each token up in this table. */
static const mod_enhanced_t mod_enhanced_loaders[] = {
	{ "md5", ".md5mesh", Mod_LoadMD5Replacement },
	{ "md3", ".md3",     Mod_LoadMD3Replacement },
};

static qboolean Mod_TryEnhancedModel (qmodel_t *mod, const mdl_t *mdlhdr)
{
	char		base[MAX_QPATH], path[MAX_QPATH];
	const char	*p;

	if (r_enhancedmodels.integer != 1)
		return false;

	COM_StripExtension (mod->name, base, sizeof(base));

	/* Walk the priority string left to right.  Upstream instead sorts its
	 * loader table by the address strstr() returns inside that string --
	 * the same order by a longer route.  Going through the string directly
	 * also means a token naming no loader here is simply skipped, rather
	 * than needing a dead table entry to absorb it -- which is what "md3"
	 * needed until uhexen2-2ah9, and what the next format named in a config
	 * from a newer upstream will need again. */
	for (p = r_enhancedmodels_prio.string; *p; )
	{
		char	token[16];
		size_t	len = 0, i;

		while (*p == ',' || *p == ' ')
			p++;
		while (*p && *p != ',' && *p != ' ' && len < sizeof(token) - 1)
			token[len++] = *p++;
		token[len] = 0;
		while (*p && *p != ',')		/* tail of an over-long token */
			p++;
		if (!len)
			continue;

		for (i = 0; i < sizeof(mod_enhanced_loaders)/sizeof(mod_enhanced_loaders[0]); i++)
		{
			unsigned int	path_id;

			if (q_strcasecmp (token, mod_enhanced_loaders[i].token))
				continue;

			q_snprintf (path, sizeof(path), "%s%s",
				    base, mod_enhanced_loaders[i].ext);

			/* Accept only from the .mdl's own gamedir or a later one.
			 * Without this a replacement shipped with the base game
			 * would override a mod's own .mdl, which is backwards --
			 * the mod is the more specific answer.  Ironwail applies
			 * the same test (`md5_path_id >= mod->path_id`). */
			if (!FS_FileExists (path, &path_id) || path_id < mod->path_id)
				break;

			if (mod_enhanced_loaders[i].load (mod, path, mdlhdr))
			{
				Con_DPrintf ("%s: %s substituted for %s\n",
					     __thisfunc__, path, mod->name);
				return true;
			}
			break;	/* the file is there and would not load; do not
				 * fall through to a lower-priority format, which
				 * would hide a broken asset behind a working one */
		}
	}

	return false;
}

/*
==================
Mod_LoadPlaceholder

Stands a checkerboard box in for a model that is not on disk.  Feeds the
ordinary alias loader a synthesised IDPO image, so the result is an ordinary
mod_alias and no server, client or render path needs to know the difference.
==================
*/
static void Mod_LoadPlaceholder (qmodel_t *mod)
{
	/* Mod_LoadAliasModel reads both of these, and the caller reaches us
	 * before Mod_LoadModel's own assignments further down. */
	COM_FileBase (mod->name, loadname, sizeof(loadname));
	loadmodel = mod;

	Mod_LoadAliasModel (mod, Mod_SynthPlaceholderMDL ());
}

/*
==================
Mod_LoadModel

Loads a model into the cache
==================
*/
static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash)
{
	byte	*buf;
	byte	stackbuf[1024];		// avoid dirtying the cache heap
	int	mod_type;
	long	filesize;

	// allow recycling of models (Pa3PyX)
	if (mod->type == mod_alias && !mod->cache_is_hunk)
	{
		if (Cache_Check(&mod->cache))
		{
			mod->needload = NL_PRESENT;
			return mod;
		}
	}
	else if (mod->cache_is_hunk && mod->cache.data && mod->needload == NL_PRESENT)
	{
		return mod;
	}
	else if (mod->needload == NL_PRESENT)
	{
		return mod;
	}

//
// load the file
//
	buf = FS_LoadStackFile (mod->name, stackbuf, sizeof(stackbuf), & mod->path_id);
	/* fs_filesize describes the call above and nothing else; the enhanced-model
	 * substitution below opens files of its own.  Take the copy now. */
	filesize = fs_filesize;
	if (!buf)
	{
		/* Flagged by Mod_ForNamePlaceholder, and still set on every later
		 * load of the same slot: the file will never appear, so a cache
		 * eviction or a Mod_ReloadModels pass has to regenerate the mesh
		 * rather than come back here and fail. */
		if (mod->is_placeholder)
		{
			Mod_LoadPlaceholder (mod);
			mod->needload = NL_PRESENT;
			return mod;
		}
		if (crash)
			Sys_Error ("%s: %s not found", __thisfunc__, mod->name);
		return NULL;
	}

//
// allocate a new model
//
	COM_FileBase (mod->name, loadname, sizeof(loadname));

	loadmodel = mod;
	/* Whatever loads into this slot measures its own pose pairs, or has
	 * none: an r_enhancedmodels MD3/MD5 substitute never runs
	 * Mod_ComputeFlipbookRatio, and must not inherit the .mdl's table
	 * (GitHub #94). */
	Mod_ClearLerpPairs (mod);
	/* Same for the affine-warp size: an MD3/MD5 substitute is not measured,
	 * and keeps r_softemu_mdl_warp as a .mdl of size 0 would. */
	mod->alias_warp.size = 0.0f;
	mod->alias_warp.flat = 1.0f;

//
// fill it in
//

// call the apropriate loader
	/* NL_PRESENT is set once a loader has actually finished, never before it
	 * starts.  Marking the slot loaded up front means any exit that does not
	 * complete the load -- a Host_Error longjmp out of a lump loader, an early
	 * return -- leaves it cached forever as a model that claims to be present
	 * and holds nothing: ->nodes is still NULL, and the NL_PRESENT early-out
	 * at the top of this function hands the same empty struct to every later
	 * Mod_ForName for that name.  The first thing to touch it dies with
	 * "Mod_PointInLeaf: model w/o nodes", which names neither the real failure
	 * nor the load it came from -- the player sees it on the NEXT entry to the
	 * map, typically arriving from another level, long after the actual error
	 * scrolled off.  Field-reported that way.  uhexen2-pc83. */

	/* Check for MD5mesh skeletal format */
	const char *ext = COM_FileGetExtension(mod->name);
	if (ext && !strcmp(ext, "md5mesh"))
	{
		if (!Mod_SetupMD5Model (mod, mod->name, buf, 0, ST_SYNC))
		{
			/* Same answer the not-found path above gives: the slot stays
			 * unloaded and the caller is told so.  It used to return the
			 * model tagged mod_brush and NL_PRESENT, which is a permanent
			 * nodeless brush model -- the brush render path dereferences
			 * ->surfaces and ->nodes on those.  uhexen2-pc83. */
			if (crash)
				Sys_Error ("%s: %s is not a valid md5mesh", __thisfunc__, mod->name);
			return NULL;
		}
		mod->needload = NL_PRESENT;
		return mod;
	}

	mod_type = (buf[0] | (buf[1] << 8) | (buf[2] << 16) | (buf[3] << 24));

	/* Enhanced model substitution (uhexen2-a5nn.6).  A .mdl may be stood in
	 * for by an enhanced sibling of the same base name.  Ahead of the switch
	 * rather than inside one loader, because both header idents reach the
	 * same place: newmdl_t is mdl_t plus a trailing field, so flags and
	 * synctype sit at the same offset in either and one read serves both. */
	if ((mod_type == RAPOLYHEADER || mod_type == IDPOLYHEADER) &&
	    Mod_TryEnhancedModel (mod, (const mdl_t *)buf))
	{
		mod->needload = NL_PRESENT;
		return mod;
	}
	switch (mod_type)
	{
	case RAPOLYHEADER:
		Mod_LoadAliasModelNew (mod, buf);
		break;
	case IDPOLYHEADER:
		Mod_LoadAliasModel (mod, buf);
		break;
	case MD3_IDENT:
		/* A QuakeC-named .md3, as opposed to one standing in for a .mdl
		 * through r_enhancedmodels.  No .mdl to inherit flags from, so
		 * the same zero the .md5mesh direct load passes.  uhexen2-2ah9. */
		if (!Mod_SetupMD3Model (mod, mod->name, buf, (int) filesize, 0, ST_SYNC))
		{
			/* Not tagged loaded, for the reason spelled out on the
			 * .md5mesh path above: a half-loaded slot cached as
			 * NL_PRESENT is a permanent nodeless brush model. */
			if (crash)
				Sys_Error ("%s: %s is not a valid md3", __thisfunc__, mod->name);
			return NULL;
		}
		break;
	case IDSPRITEHEADER:
		Mod_LoadSpriteModel (mod, buf);
		break;
	default:
		/* The world is the first map BSP after Mod_ClearAll, before
		 * signon has set cl.worldmodel (also for a listen server or
		 * HexenWorld). Later precached BSPs must not redirect skins. */
		if (!mod_texture_world && !q_strncasecmp (mod->name, "maps/", 5))
		{
			unsigned int previous = mod_mapdirs;
			unsigned int settings = Mod_TextureSettings ();
			qboolean changed = settings != mod_texture_settings;

			mod_texture_world = mod;
			mod_texture_settings = settings;
			mod_mapdirs = IMG_SetTextureMap (mod->name);
			Mod_LoadBrushModel (mod, buf, filesize);

			/* Cached skins survive a same-map reload or gl_purge_maptex 0,
			 * but not a change to the settings they were uploaded with.
			 * TextEff was loaded at startup or at the preceding purge,
			 * before the new map was known. Refresh only on entering
			 * or leaving a map that can change those images. */
			if (changed || (mod_mapdirs & IMG_MAP_MODELS))
				Mod_InvalidateAliasModels ();
			if ((previous | mod_mapdirs) & IMG_MAP_TEXTEFF)
				R_TextEff_Apply ();
		}
		else
			Mod_LoadBrushModel (mod, buf, filesize);
		break;
	}

	mod->needload = NL_PRESENT;

	return mod;
}

/* Mod_LoadModel inside a lookup batch (#1225): a model's skins, sidecars and
 * substitutes ask for many names that miss, and a batch checks each directory
 * on disk once for all of them. */
static qmodel_t *Mod_LoadModelBatched (qmodel_t *mod, qboolean crash)
{
	qmodel_t	*loaded;

	FS_LookupBatchBegin ();
	loaded = Mod_LoadModel (mod, crash);
	FS_LookupBatchEnd ();
	return loaded;
}

/*
==================
Mod_ForName

Loads in a model for the given name
==================
*/
qmodel_t *Mod_ForName (const char *name, qboolean crash)
{
	qmodel_t	*mod;

	mod = Mod_FindName (name);

	return Mod_LoadModelBatched (mod, crash);
}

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

/*
===============================================================================

					BRUSHMODEL LOADING

===============================================================================
*/

static byte	*mod_base;
/* The BSPX directory of the BSP being loaded (#1304 L4): points into the
 * load buffer, so it lives only as long as Mod_LoadBrushModel does. */
static bspx_t	mod_bspx;
/* How many RGB samples Mod_LoadLighting left in loadmodel->lightdata, so
 * Mod_LoadFaces can keep every face's lightmap inside them. */
static long	mod_lightsamples;
unsigned int gl_quakepalette[256];
static GLuint Mod_LoadFullbrightTexture (const char *, const byte *, int, int, int);

/* A precached model can be the first Quake asset loaded, before any BSP. */
static qboolean Mod_UsesQuakePalette (const qmodel_t *mod)
{
	static qboolean ready;
	static unsigned int ready_gen;
	const byte *pal;
	int i;

	if (mod->path_id != 0 || mod->is_placeholder)
		return false;
	if (!ready || ready_gen != FS_QuakeGeneration ())
	{
		pal = Mod_QuakePalette (mod->path_id);
		for (i = 0; i < 256; i++)
		{
			byte *rgba = (byte *)&gl_quakepalette[i];
			memcpy (rgba, pal + 3*i, 3);
			rgba[3] = i == 255 ? 0 : 255;
		}
		ready = true;
		ready_gen = FS_QuakeGeneration ();
	}
	return true;
}


/*
=================
Mod_UploadBrushTexture

Upload one brush texture to GL: the sky, the diffuse (an external
replacement if one is installed, else the BSP's own miptex), its glow,
and the material-map sidecars.  Shared by Mod_LoadTextures and
Mod_ReloadTextures so that a vid_restart re-uploads exactly what the
first load did, replacements and material maps included (#430).
=================
*/
static void Mod_UploadBrushTexture (texture_t *tx, const char *modelname)
{
	if (!strncmp(tx->name,"sky",3))
	{
		R_InitSky (tx);
		R_InitSkyReplacement (tx->name, modelname);
	}
	else
	{
		/* An external replacement wins over the miptex data embedded
		 * in the BSP.  IMG_LoadReplacement searches the per-map
		 * directory before the shared pool and prefers a compressed
		 * container over a decoded one; see img_load.c. */
		imgreplace_t	rep;
		int		rep_flags;

		/* true: a '{' fence is recognized inside the loader, which
		 * declines the compressed container for it (uhexen2-r7zu).
		 * Nothing else about a world miptex is alpha-tested. */
		if (IMG_LoadReplacement (tx->name, modelname, true, &rep))
		{
			/* IMG_LoadReplacement already named the winning file.
			 * Add what only this caller knows: the BSP shipped its
			 * own texture under that name and lost.  Printing the
			 * miptex dimensions next to it makes a botched export
			 * legible -- the #lowlight6.tga behind uhexen2-nqwl was
			 * a 64x64 outlier among 256x256 siblings.  uhexen2-0q4f. */
			Con_DPrintf ("IMG: BSP miptex \"%s\" (%dx%d) displaced\n",
				     tx->name, tx->width, tx->height);

			rep_flags = TEX_MIPMAP;
			// Check for fence texture (name starts with '{')
			if (tx->name[0] == '{')
				rep_flags |= (TEX_ALPHA | TEX_FENCE);  // Need TEX_ALPHA for alpha channel!
			tx->gl_texturenum = GL_LoadReplacement (tx->name, &rep, rep_flags);
			IMG_FreeReplacement (&rep);

			/* The fullbright mask is normally extracted from palette
			 * indices >= vid.fullbright, which an RGBA or block
			 * replacement no longer carries -- so once a texture is
			 * replaced its glow can only come from a sidecar file.
			 * Without this, installing a HD pack puts out every torch,
			 * rune and lava highlight in the map (uhexen2-0vgo.1).
			 * Same exclusions as the embedded path below: sky, turb
			 * and fence surfaces never get the additive pass. */
			if (tx->name[0] != '*' && tx->name[0] != '{' &&
			    strncmp(tx->name, "sky", 3) != 0 &&
			    (Mod_ActiveTextureSettings () & R_TEX_PENDING_FULLBRIGHTS))
			{
				imgreplace_t	glow;

				if (IMG_LoadReplacementGlow (tx->name, modelname, &glow))
				{
					char	fbname[MAX_QPATH];

					q_snprintf (fbname, sizeof(fbname), "%s_glow", tx->name);
					tx->gl_fb_texturenum = GL_LoadReplacement (fbname, &glow,
									TEX_MIPMAP | TEX_ALPHA);
					IMG_FreeReplacement (&glow);
				}
			}
		}
		else
		{
			// Fall back to internal BSP texture
			int tex_flags = TEX_MIPMAP | TEX_EMBEDDED_MIPS;
			if (tx->quake_palette)
				tex_flags |= TEX_QUAKE_PALETTE;
			// Check for fence texture (name starts with '{')
			// Per Spoike: index 255 is alpha=0, hexenwail also uses index 0
			if (tx->name[0] == '{')
				tex_flags |= (TEX_ALPHA | TEX_HOLEY | TEX_FENCE);  // Enable alpha testing and binary transparency
			tx->gl_texturenum = GL_LoadTexture(tx->name, (byte *)(tx+1), tx->width, tx->height, tex_flags);

			/* Extract fullbright pixel mask (palette index >= vid.fullbright,
			 * typically 224).  Used for the additive fullbright pass that
			 * makes torches / lava / glow details look bright regardless of
			 * lightmap.  Skip for sky/turb/fence — they don't get the
			 * additive pass anyway.  uhexen2-sjvf. */
			if (tx->name[0] != '*' && tx->name[0] != '{' &&
			    strncmp(tx->name, "sky", 3) != 0)
			{
				char fbname[32];
				q_snprintf(fbname, sizeof(fbname), "%s_glow", tx->name);
				tx->gl_fb_texturenum = Mod_LoadFullbrightTexture (
					fbname, (byte *)(tx+1), tx->width, tx->height, tex_flags & TEX_QUAKE_PALETTE);
			}
		}

		/* Material-map sidecars.  Outside the replaced/embedded
		 * branch above on purpose: unlike the glow, which the
		 * embedded path can recover from palette indices, there
		 * is no in-BSP source for relief or specular, so the
		 * sidecar is the ONLY source either way.  A pack that
		 * adds rtex001_norm.tga to sharpen a stock wall, without
		 * repainting the wall itself, is a normal thing to ship
		 * and DarkPlaces honours it; requiring a diffuse
		 * replacement first would silently ignore that pack.
		 *
		 * Excluded exactly where the world shader does not
		 * run: sky has its own program, and '*' turb goes
		 * through EmitWaterPolys on gl_shader_alias.  A '{'
		 * fence is NOT excluded -- it renders through
		 * gl_shader_world like any other wall and a grate
		 * with relief is a normal thing for a pack to ship.
		 *
		 * r_materialmaps gates the load so a machine that
		 * cannot afford the VRAM does not pay for it; the
		 * cvar also gates the shader, so toggling it off
		 * mid-game stops the effect immediately, while the
		 * memory comes back at the next map load.
		 * uhexen2-mfql. */
		if (tx->name[0] != '*')
			Mod_LoadMaterialMaps (tx->name, modelname, &tx->gl_norm_texturenum,
					      &tx->gl_gloss_texturenum, &tx->gl_orm);
	}
}

/* The BSP already retains all four indexed mip levels. Delay the entire
 * choice of embedded vs external, including its matching sidecars, so a
 * hidden surface costs neither a file search nor a temporary GPU texture.
 * Sky setup also derives map state (including the fast-sky colour). */
static void Mod_PrepareBrushTexture (texture_t *tx, const char *modelname)
{
	tx->gl_texturenum = 0;
	/* A reload finds the names of the dead context here; every branch
	 * below that uploads nothing must leave 0, as the first load did. */
	tx->gl_fb_texturenum = 0;
	tx->gl_norm_texturenum = 0;
	tx->gl_gloss_texturenum = 0;
	tx->gl_orm = false;

	if (r_texture_streaming.integer && (Mod_ActiveTextureSettings () & R_TEX_PENDING_EXTERNAL) &&
	    strncmp (tx->name, "sky", 3))
	{
		/* mod_known owns the name for the lifetime of this texture, also
		 * for inline *N models which share the parent's texture array. */
		tx->pending_bsp = modelname;
		return;
	}
	tx->pending_bsp = NULL;
	Mod_UploadBrushTexture (tx, modelname);
}

void Mod_UploadPendingTexture (texture_t *tx)
{
	const char *name = tx->pending_bsp;
	tx->pending_bsp = NULL;
	Mod_UploadBrushTexture (tx, name);
}

/*
=================
Mod_LoadTextures
=================
*/
static void Mod_LoadTextures (lump_t *l)
{
	int		i, j, pixels, num, maxanim, altmax;
	qboolean quake_palette = Mod_UsesQuakePalette (loadmodel);
	miptex_t	*mt;
	texture_t	*tx, *tx2;
	texture_t	*anims[10];
	texture_t	*altanims[10];
	dmiptexlump_t *m;
#ifdef WAL_TEXTURES
	// external WAL texture loading
	char		texname[MAX_QPATH];
	int		mark;
	miptex_wal_t	*mt_wal;
#endif

	if (!l->filelen)
	{
		loadmodel->textures = NULL;
		loadmodel->numtextures = 0;
		return;
	}
	if (l->filelen < (int) sizeof(int))
		Sys_Error ("%s: %s texture lump is too small (%i bytes)",
			   __thisfunc__, loadmodel->name, l->filelen);
	m = (dmiptexlump_t *)(mod_base + l->fileofs);

	m->nummiptex = LittleLong (m->nummiptex);

	/* The offset table has to be in the lump; nothing else bounds the
	 * count.  No texture cap: master had none, nothing is sized by
	 * MAX_MAP_TEXTURES, and SoT's courtyard.bsp has 522.  A division,
	 * so the bound cannot overflow. */
	if (m->nummiptex < 0 ||
	    m->nummiptex > (l->filelen - (int) sizeof(int)) / (int) sizeof(int))
		Sys_Error ("%s: %s has %i textures in a %i byte lump",
			   __thisfunc__, loadmodel->name, m->nummiptex, l->filelen);

	loadmodel->numtextures = m->nummiptex;
	loadmodel->textures = (texture_t **) Hunk_AllocName (m->nummiptex * sizeof(*loadmodel->textures), "texture");

	for (i = 0; i < m->nummiptex; i++)
	{
		long long	pixels64, avail;

		m->dataofs[i] = LittleLong(m->dataofs[i]);
		if (m->dataofs[i] == -1)
			continue;
		/* An offset that does not put a whole miptex_t inside the lump
		 * is a missing texture, like -1: its texinfo gets the
		 * checkerboard (Mod_LoadTexinfo). */
		if (m->dataofs[i] < 0 ||
		    m->dataofs[i] > l->filelen - (int) sizeof(miptex_t))
		{
			Con_DPrintf ("%s: texture %i offset %i is outside the lump\n",
				     loadmodel->name, i, m->dataofs[i]);
			continue;
		}
		mt = (miptex_t *)((byte *)m + m->dataofs[i]);
		mt->width = LittleLong (mt->width);
		mt->height = LittleLong (mt->height);
		for (j = 0; j < MIPLEVELS; j++)
			mt->offsets[j] = LittleLong (mt->offsets[j]);

		if ((mt->width & 15) || (mt->height & 15))
			Sys_Error ("Texture %.16s is not 16 aligned", mt->name);
		/* The dimensions are unsigned in the file, and their pixel
		 * count went into an int allocation.  16384 is far past any
		 * real texture and keeps the count well inside an int. */
		if (mt->width > 16384 || mt->height > 16384)
		{
			Con_Printf ("%s: texture %.16s is %ux%u, ignored\n",
				    loadmodel->name, mt->name, mt->width, mt->height);
			continue;
		}
		pixels64 = (long long) mt->width * mt->height / 64 * 85;
		/* Pixels running past the end of the lump appear in the wild,
		 * from common Q1 compilers (QuakeSpasm and Ironwail name
		 * jam2_tronyn.bsp and kellbase1.bsp).  As there, copy what the
		 * lump has; the hunk is zeroed, so the rest is black. */
		avail = (long long) l->filelen - m->dataofs[i] - (long long) sizeof(miptex_t);
		if (pixels64 > avail)
			Con_DPrintf ("%s: texture %.16s extends past the end of the lump\n",
				     loadmodel->name, mt->name);
		/* The renderer reads each mip at its offset.  One that would
		 * read past the pixels gets the layout every compiler writes,
		 * the mips back to back after the header. */
		{
			long long	std_ofs = (long long) sizeof(miptex_t);

			for (j = 0; j < MIPLEVELS; j++)
			{
				long long	level = (long long) (mt->width >> j) * (mt->height >> j);

				if ((long long) mt->offsets[j] + level >
				    (long long) sizeof(miptex_t) + pixels64)
				{
					Con_DPrintf ("%s: texture %.16s mip %i offset is out of range\n",
						     loadmodel->name, mt->name, j);
					mt->offsets[j] = (unsigned int) std_ofs;
				}
				std_ofs += level;
			}
		}

#ifdef WAL_TEXTURES
		if (!(Mod_ActiveTextureSettings () & R_TEX_PENDING_EXTERNAL))
			goto bsp_tex_internal;
		// try an external wal texture file first
		q_snprintf (texname, sizeof(texname), "textures/%.16s.wal", mt->name);
		if (texname[sizeof(WAL_EXT_DIRNAME)] == '*')
			texname[sizeof(WAL_EXT_DIRNAME)] = WAL_REPLACE_ASTERIX;
		mark = Hunk_LowMark ();
		mt_wal = (miptex_wal_t *)FS_LoadHunkFile(texname, NULL);
		if (mt_wal != NULL)
		{
			long	wal_size = fs_filesize;

			mt_wal->ident = LittleLong (mt_wal->ident);
			mt_wal->version = LittleLong (mt_wal->version);
			if (mt_wal->ident == IDWALHEADER && mt_wal->version == WALVERSION)
			{
				mt_wal->width = LittleLong (mt_wal->width);
				mt_wal->height = LittleLong (mt_wal->height);
				for (j = 0; j < MIPLEVELS; j++)
					mt_wal->offsets[j] = LittleLong (mt_wal->offsets[j]);
				/* Same shape as the embedded path: unsigned
				 * dimensions, a pixel count that must not
				 * overflow int, and pixels that must be in
				 * the file that was just loaded. */
				if (!mt_wal->width || !mt_wal->height ||
				    (mt_wal->width & 15) || (mt_wal->height & 15) ||
				    (long long) mt_wal->width * mt_wal->height / 64 * 85 >
					wal_size - (long) sizeof(miptex_wal_t))
				{
					Hunk_FreeToLowMark (mark);
					Sys_Printf ("Texture %s is not 16 aligned", texname);
					goto bsp_tex_internal;
				}

				pixels = (int) ((long long) mt_wal->width * mt_wal->height / 64 * 85);
				tx = (texture_t *) Hunk_AllocName (sizeof(texture_t) +pixels, "texture");
				loadmodel->textures[i] = tx;

				memcpy (tx->name, mt_wal->name, sizeof(tx->name));
				tx->name[sizeof(tx->name) - 1] = '\0';

				tx->width = mt_wal->width;
				tx->height = mt_wal->height;
				for (j = 0; j < MIPLEVELS; j++)
					tx->offsets[j] = mt_wal->offsets[j] + sizeof(texture_t) - sizeof(miptex_wal_t);
				// the pixels immediately follow the structures
				memcpy (tx+1, mt_wal+1, pixels);
			}
			else
			{
				if (mt_wal->ident != IDWALHEADER)
					Sys_Printf ("%s: %s is not a valid WAL file\n", __thisfunc__, texname);
				if (mt_wal->version != WALVERSION)
					Sys_Printf ("%s: WAL file %s has unsupported version (%d)\n", __thisfunc__, texname, mt_wal->version);
				Hunk_FreeToLowMark (mark);
				goto bsp_tex_internal;
			}
		}
		else
		{	// load internal bsp pixel data
bsp_tex_internal:
#endif /* WAL_TEXTURES */
			/* Dimensions and pixel count were validated above,
			 * before the WAL branch could divert here. */
			pixels = (int) ((long long) mt->width * mt->height / 64 * 85);
			tx = (texture_t *) Hunk_AllocName (sizeof(texture_t) +pixels, "texture" );
			loadmodel->textures[i] = tx;

			memcpy (tx->name, mt->name, sizeof(tx->name));
			tx->name[sizeof(tx->name) - 1] = '\0';
			tx->width = mt->width;
			tx->height = mt->height;
			for (j = 0; j < MIPLEVELS; j++)
				tx->offsets[j] = mt->offsets[j] + sizeof(texture_t) - sizeof(miptex_t);
			// the pixels immediately follow the structures
			memcpy (tx+1, mt+1, (size_t) (pixels64 < avail ? pixels64 : avail));
			tx->quake_palette = quake_palette;
#ifdef WAL_TEXTURES
		}
#endif

#if !defined (H2W)
		if (cls.state == ca_dedicated)
			continue;
#endif

		Mod_PrepareBrushTexture (tx, loadmodel->name);
	}

	/* The jsHexen2 shine / overlay class (#809), by name, for the WAL and
	 * the BSP texture alike.  A dedicated server never draws, so it skips
	 * the lookup as it skips the upload above. */
	for (i = 0; i < m->nummiptex; i++)
	{
#if !defined (H2W)
		if (cls.state == ca_dedicated)
			break;
#endif
		if (loadmodel->textures[i])
			loadmodel->textures[i]->texeff_class = TextEff_AnimSurfaceClass (loadmodel->textures[i]->name);
	}

//
// sequence the animations
//
	for (i = 0; i < m->nummiptex; i++)
	{
		tx = loadmodel->textures[i];
		if (!tx || tx->name[0] != '+')
			continue;
		if (tx->anim_next)
			continue;	// already sequenced

	// find the number of frames in the animation
		memset (anims, 0, sizeof(anims));
		memset (altanims, 0, sizeof(altanims));

		maxanim = tx->name[1];
		altmax = 0;
		if (maxanim >= 'a' && maxanim <= 'z')
			maxanim -= 'a' - 'A';
		if (maxanim >= '0' && maxanim <= '9')
		{
			maxanim -= '0';
			altmax = 0;
			anims[maxanim] = tx;
			maxanim++;
		}
		else if (maxanim >= 'A' && maxanim <= 'J')
		{
			altmax = maxanim - 'A';
			maxanim = 0;
			altanims[altmax] = tx;
			altmax++;
		}
		else
			Sys_Error ("Bad animating texture %s", tx->name);

		for (j = i+1; j < m->nummiptex; j++)
		{
			tx2 = loadmodel->textures[j];
			if (!tx2 || tx2->name[0] != '+')
				continue;
			if (strcmp (tx2->name+2, tx->name+2))
				continue;

			num = tx2->name[1];
			if (num >= 'a' && num <= 'z')
				num -= 'a' - 'A';
			if (num >= '0' && num <= '9')
			{
				num -= '0';
				anims[num] = tx2;
				if (num+1 > maxanim)
					maxanim = num + 1;
			}
			else if (num >= 'A' && num <= 'J')
			{
				num = num - 'A';
				altanims[num] = tx2;
				if (num+1 > altmax)
					altmax = num+1;
			}
			else
				Sys_Error ("Bad animating texture %s", tx->name);
		}

#define	ANIM_CYCLE	2
	// link them all together
		for (j = 0; j < maxanim; j++)
		{
			tx2 = anims[j];
			if (!tx2)
				Sys_Error ("Missing frame %i of %s",j, tx->name);
			tx2->anim_total = maxanim * ANIM_CYCLE;
			tx2->anim_min = j * ANIM_CYCLE;
			tx2->anim_max = (j+1) * ANIM_CYCLE;
			tx2->anim_next = anims[ (j+1)%maxanim ];
			if (altmax)
				tx2->alternate_anims = altanims[0];
		}
		for (j = 0; j < altmax; j++)
		{
			tx2 = altanims[j];
			if (!tx2)
				Sys_Error ("Missing frame %i of %s",j, tx->name);
			tx2->anim_total = altmax * ANIM_CYCLE;
			tx2->anim_min = j * ANIM_CYCLE;
			tx2->anim_max = (j+1) * ANIM_CYCLE;
			tx2->anim_next = altanims[ (j+1)%altmax ];
			if (maxanim)
				tx2->alternate_anims = anims[0];
		}
	}
}

/*
=================
Mod_ReloadTextures

Pa3PyX: Analogous to Mod_LoadTextures() below, except that we already
have all models and textures allocated, only need to rebind and re-
upload them to OpenGL pipeline. Called when video mode is changed upon
which all OpenGL textures are gone.
=================
*/
static void Mod_ReloadBrushTextures (qmodel_t *mod)
{
	int			j;

	for (j = 0; j < mod->numtextures; j++)
	{
		if (mod->textures[j])
			Mod_PrepareBrushTexture (mod->textures[j], mod->name);
	}
}

void Mod_ReloadTextures (void)
{
	int			j;

	mod_texture_settings = Mod_TextureSettings ();
	if (mod_texture_world)
		mod_mapdirs = IMG_SetTextureMap (mod_texture_world->name);

	/* Every loaded brush model, not just cl.worldmodel.  The server loads
	 * the map -- and uploads its textures -- before the client has parsed
	 * serverdata, so a vid_restart in that window found cl.worldmodel NULL,
	 * skipped the world, and left the cached model holding names from the
	 * dead context; Mod_ForName then handed it to the client as loaded and
	 * the level drew with whatever the new context had recycled those names
	 * to (#430).  The "*N" inline submodels share the world's texture_t
	 * array, so they are skipped rather than uploaded twice.  This also
	 * covers standalone .bsp entity models, which nothing reloaded before. */
	for (j = 0; j < mod_numknown; j++)
	{
		if (mod_known[j].type == mod_brush && mod_known[j].needload == NL_PRESENT &&
		    mod_known[j].name[0] && mod_known[j].name[0] != '*')
			Mod_ReloadBrushTextures (&mod_known[j]);
	}
	gl_materialmaps_present = Mod_MaterialMapsPresent ();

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

	// Reload player skins
	if (cls.state == ca_active)
	{
		#ifdef H2W
		player_info_t *s;
		for (j = 0; j < MAX_CLIENTS; j++)
		{
			s = &cl.players[j];
			if (!s->name[0] || s->spectator)
				continue;
			R_TranslatePlayerSkin(j);
		}
		#else
		for (j = 0; j < cl.maxclients && j < cl.num_entities + 1; j++)
		{
			R_TranslatePlayerSkin(j);
		}
		#endif
	}
}

/*
=================
Mod_MaterialMapsPresent

Whether any loaded brush model carries a _norm/_bump, _orm or _gloss sidecar.

Rescan on a new map or texture reload: a pack or r_materialmaps may have
changed since the last upload. Worlds without sidecars can skip the material
path altogether.

Scanning rather than tracking a load-time counter because brush models come
and go independently (a .bsp entity model is its own qmodel_t with its own
texture list) and a counter would have to be decremented on unload, which
nothing currently does.
=================
*/
qboolean Mod_MaterialMapsPresent (void)
{
	int	i, j;

	for (i = 0; i < mod_numknown; i++)
	{
		qmodel_t *m = &mod_known[i];

		if (m->type != mod_brush || m->needload != NL_PRESENT || !m->textures)
			continue;

		for (j = 0; j < m->numtextures; j++)
		{
			texture_t *tx = m->textures[j];

			if (tx && (tx->gl_norm_texturenum || tx->gl_gloss_texturenum))
				return true;
		}
	}

	return false;
}

/*
=================
Mod_BlendColoredLight

gl_coloredlight 2: brightens coloured samples that are dimmer than the white
lump says the same luxel is, and never lets a channel under min_light.
=================
*/
static void Mod_BlendColoredLight (byte *rgb, const byte *mono, long count)
{
	int	min_light = 8;
	long	k;
	int	r, g, b;
	float	l2lc = 0;
	float	lc = 0;
	float	li = 0;

	for (k = 0; k < count; k++, rgb += 3)
	{
		// set some minimal light level
		r = q_max(rgb[0], min_light);
		g = q_max(rgb[1], min_light);
		b = q_max(rgb[2], min_light);

		// compute brightness of colored ligths present in .lit file
		lc = (r + g + b) / 3.0f;
		li = (float) mono[k];
		if (li == 0)
			li = min_light;
		if (lc == 0)
			lc = min_light;

		// compute light amplification level
		l2lc = li / lc;
		if (l2lc < 1.5f)
			l2lc = 1.0f;

		// update colors
		rgb[0] = (byte) q_min (q_max(ceil(r*l2lc), min_light), 255);
		rgb[1] = (byte) q_min (q_max(ceil(g*l2lc), min_light), 255);
		rgb[2] = (byte) q_min (q_max(ceil(b*l2lc), min_light), 255);
	}
}

/*
=================
Mod_LoadBSPXLighting

The BSPX lighting lumps (#1304 L4): prefer compiler-supplied RGB bytes
over converting packed light into the renderer's byte range. A
.lit beside the map is read first and wins, as in FTEQW (gl_model.c
Mod_LoadLighting: the lump is looked for only when no .lit loaded): a .lit is
how a map's lighting is replaced without recompiling it, so it has to be able
to override what the compiler put in.  Returns false to fall through to the
white lump.
=================
*/
static qboolean Mod_LoadBSPXLighting (lump_t *l)
{
	const byte	*rgb, *packed = NULL;
	long		i, n = BSPX_RGBLighting (&mod_bspx, l->filelen, &rgb);

	if (n < 0)
	{
		long	size;

		BSPX_FindLump (&mod_bspx, "RGBLIGHTING", &size);
		Con_Printf ("%s: BSPX RGBLIGHTING is %ld bytes, not %ld; ignored\n",
			    loadmodel->name, size, 3L * l->filelen);
	}
	if (n <= 0)
	{
		n = BSPX_PackedLighting (&mod_bspx, l->filelen, &packed);
		if (n < 0)
		{
			Con_Printf ("%s: invalid BSPX LIGHTING_E5BGR9 size; ignored\n", loadmodel->name);
			return false;
		}
	}
	if (!n)
		return false;
	/* White light was asked for, and the map has its own. */
	if (!gl_coloredlight.integer && l->filelen)
		return false;

	loadmodel->lightdata = (byte *) Hunk_AllocName (n * 3, "light");
	mod_lightsamples = n;
	if (!gl_coloredlight.integer)
	{	/* light -novanilla wrote no white lump: make it, as the
		 * compiler would have (BSPX_RGBToMono), then expand it */
		byte	*out = loadmodel->lightdata;
		const byte	*mono = out + n * 2;	/* expanded front to back, as
							 * below: never overrun */

		if (packed)
			BSPX_UnpackLighting (packed, out + n * 2, n, true);
		else
			BSPX_RGBToMono (rgb, out + n * 2, n);
		for (i = 0; i < n; i++, out += 3)
			out[0] = out[1] = out[2] = mono[i];
		Con_DPrintf ("Loaded white light from BSPX %s\n", packed ? "LIGHTING_E5BGR9" : "RGBLIGHTING");
		return true;
	}

	if (packed)
		BSPX_UnpackLighting (packed, loadmodel->lightdata, n, false);
	else
		memcpy (loadmodel->lightdata, rgb, n * 3);
	loadmodel->haslit = true;
	if (gl_coloredlight.integer == 2 && l->filelen)
	{
		Mod_BlendColoredLight (loadmodel->lightdata, mod_base + l->fileofs, n);
		Con_DPrintf ("Blended BSPX %s and white light.\n", packed ? "LIGHTING_E5BGR9" : "RGBLIGHTING");
	}
	else
		Con_DPrintf ("Loaded colored light from BSPX %s\n", packed ? "LIGHTING_E5BGR9" : "RGBLIGHTING");
	return true;
}

/*
=================
Mod_LoadLighting
=================
*/
static void Mod_LoadLighting (lump_t *l)
{
	int	i;
	byte	*in, *out, *data;
	byte	d;

	GL_SetupLightmapFmt();	// setup the lightmap format to reflect any
				// changes via the cvar gl_lightmapfmt

	// bound the gl_coloredlight value
	if (gl_coloredlight.integer < 0)
		Cvar_Set ("gl_coloredlight", "0");
	if (loadmodel == mod_texture_world)
		gl_coloredstatic = gl_coloredlight.integer;

	loadmodel->lightdata = NULL;
	mod_lightsamples = 0;

	if (gl_coloredlight.integer)
	{	// LordHavoc: check for a .lit file
		int		mark;
		char	litfilename[MAX_QPATH];
		unsigned int	path_id;
		long	litsize;

		q_strlcpy(litfilename, loadmodel->name, sizeof(litfilename));
		COM_StripExtension(litfilename, litfilename, sizeof(litfilename));
		q_strlcat(litfilename, ".lit", sizeof(litfilename));
		Con_DPrintf("trying to load %s\n", litfilename);
		mark = Hunk_LowMark();
		data = (byte*) FS_LoadHunkFile (litfilename, &path_id);
		if (data == NULL)
			goto _load_internal;
		/* fs_filesize describes the call above and nothing else, so
		 * take a copy before anything else touches the FS. */
		litsize = fs_filesize;
		// use lit file only from the same gamedir as the map
		// itself or from a searchpath with higher priority.
		if (path_id < loadmodel->path_id)
		{
			Hunk_FreeToLowMark(mark);
			Con_DPrintf("ignored %s from a gamedir with lower priority\n", litfilename);
			goto _load_internal;
		}
		/* litsize >= 8 before the header is read: a .lit shorter than
		 * its own header would be read past its end. */
		if (litsize < 8 || data[0] != 'Q' || data[1] != 'L' || data[2] != 'I' || data[3] != 'T')
		{
			Hunk_FreeToLowMark(mark);
			Con_Printf("Corrupt .lit file (old version?), ignoring\n");
			goto _load_internal;
		}
		i = LittleLong(((int *)data)[1]);
		if (i != 1)
		{
			Hunk_FreeToLowMark(mark);
			Con_Printf("Unknown .lit file version (%d)\n", i);
			goto _load_internal;
		}
		/* A .lit is only meaningful against the exact BSP it was
		 * compiled for: it is a flat luxel array indexed by the same
		 * offsets the faces carry, so any recompile of the map shifts
		 * every one of them.  A stale sidecar is not "slightly off" --
		 * every surface reads another compile's lighting at an
		 * arbitrary offset, and a short one is read past its end.
		 * Alias models show it worst: AliasModelGetLightInfo
		 * (gl_rmain.c) puts R_LightPointColor's RGB nearly straight
		 * onto the skin instead of modulating a wall texture, so a
		 * mismatched .lit turns whole models a flat solid colour.
		 *
		 * Skipped when the BSP has no lighting lump: there is no
		 * expected size to compare against, and the colored-only path
		 * below is a deliberate feature of this engine.  uhexen2-2mwz. */
		if (l->filelen && litsize != 8 + (long)l->filelen * 3)
		{
			Hunk_FreeToLowMark(mark);
			Con_Printf("Outdated .lit file (%s should be %ld bytes, not %ld)\n",
					litfilename, 8 + (long)l->filelen * 3, litsize);
			goto _load_internal;
		}
		Con_DPrintf("%s loaded\n", litfilename);
		Con_DPrintf("Loaded colored light (32-bit)\n");
		loadmodel->haslit = true;
		if (gl_coloredlight.integer == 1)
		{
			loadmodel->lightdata = data + 8;
			mod_lightsamples = (litsize - 8) / 3;
			return;
		}
		else if (!l->filelen)
		{
			loadmodel->lightdata = data + 8;
			mod_lightsamples = (litsize - 8) / 3;
			Con_Printf("No white light data. Using colored only\n");
			return;
		}
		else	// experimental blend code for gl_coloredlight.integer == 2
		{
			Mod_BlendColoredLight (data + 8, mod_base + l->fileofs, l->filelen);
			loadmodel->lightdata = data + 8;
			mod_lightsamples = l->filelen;
			Con_DPrintf("Blended colored and white light.\n");
			return;
		}
	}
  _load_internal:
	if (Mod_LoadBSPXLighting (l))
		return;
	// no .lit found, expand the white lighting data to color
	if (!l->filelen)
		return;
	loadmodel->lightdata = (byte *) Hunk_AllocName (l->filelen*3, "light");
	mod_lightsamples = l->filelen;
	in = loadmodel->lightdata + l->filelen*2; // place the file at the end, so it will not be overwritten until the very last write
	out = loadmodel->lightdata;
	memcpy (in, mod_base + l->fileofs, l->filelen);
	for (i = 0; i < l->filelen; i++)
	{
		d = *in++;
		*out++ = d;
		*out++ = d;
		*out++ = d;
	}
	Con_DPrintf("Loaded white light (32-bit)\n");
}

/*
=================
Mod_LoadDeluxemap

The light direction of every lightmap sample (#1304 L3), for the world
programs' normal and gloss maps (material.inc WorldLightDir).  Looked for as
FTEQW does (gl_model.c Mod_LoadLighting), first found wins: maps/NAME.lux,
luxs/NAME.lux, maps/NAME.dlit (DarkPlaces' name), each a QLIT version 1 file;
then the BSPX LIGHTINGDIR lump, which is the same thing without the header.
ericw-tools writes the files for -lux and the lump for -bspxlux.

A deluxemap is indexed exactly as the lighting is, three bytes a sample, so it
must be exactly as long as the lighting Mod_LoadLighting kept, or every face
would read another compile's directions -- and a short one past its end.
Holding it to that length is also what keeps every face inside it: the face
loader keeps each face's samples inside mod_lightsamples.  FTEQW checks a file
against the white lump and the lump against its own sample count; one rule for
both here, and against the lighting actually loaded, so a colored-only .lit or
an RGBLIGHTING map with no white lump is checked too.

A file from a gamedir below the map's is ignored, as a .lit is.
=================
*/
static void Mod_LoadDeluxemap (void)
{
	static const char	*const fmt[3] = { "%s.lux", "luxs/%s.lux", "%s.dlit" };
	char		base[MAX_QPATH], name[MAX_QPATH];
	const unsigned char	*lump;
	long		size, want;
	int		i, mark;
	unsigned int	path_id;
	byte		*data;

	loadmodel->deluxdata = NULL;
	if (!loadmodel->lightdata || mod_lightsamples <= 0)
		return;
	want = mod_lightsamples * 3;

	q_strlcpy (base, loadmodel->name, sizeof(base));
	COM_StripExtension (base, base, sizeof(base));
	for (i = 0; i < 3; i++)
	{
		q_snprintf (name, sizeof(name), fmt[i],
			    i == 1 ? COM_SkipPath (base) : base);
		mark = Hunk_LowMark ();
		data = (byte *) FS_LoadHunkFile (name, &path_id);
		if (!data)
			continue;
		size = fs_filesize;	/* before anything else touches the FS */
		if (path_id < loadmodel->path_id)
			Con_DPrintf ("ignored %s from a gamedir with lower priority\n", name);
		else if (size < 8 || memcmp (data, "QLIT", 4))
			Con_Printf ("%s is not a deluxemap, ignored\n", name);
		else if (LittleLong (((int *) data)[1]) != 1)
			Con_Printf ("%s is deluxemap version %d, not 1, ignored\n",
				    name, LittleLong (((int *) data)[1]));
		else if (size - 8 != want)
			Con_Printf ("Outdated deluxemap (%s should be %ld bytes, not %ld), ignored\n",
				    name, 8 + want, size);
		else
		{
			loadmodel->deluxdata = data + 8;
			Con_DPrintf ("%s loaded\n", name);
			return;
		}
		Hunk_FreeToLowMark (mark);
	}

	lump = BSPX_FindLump (&mod_bspx, "LIGHTINGDIR", &size);
	if (!lump)
		return;
	if (size != want)
	{
		Con_Printf ("%s: BSPX LIGHTINGDIR is %ld bytes, not %ld; ignored\n",
			    loadmodel->name, size, want);
		return;
	}
	loadmodel->deluxdata = (byte *) Hunk_AllocName (want, "deluxe");
	memcpy (loadmodel->deluxdata, lump, want);
	Con_DPrintf ("Loaded deluxemap from BSPX LIGHTINGDIR\n");
}


/*
=================
Mod_LoadVisibility
=================
*/
static void Mod_LoadVisibility (lump_t *l)
{
	if (!l->filelen)
	{
		loadmodel->visdata = NULL;
		return;
	}
	loadmodel->visdata = (byte *) Hunk_AllocName ( l->filelen, "vis");
	memcpy (loadmodel->visdata, mod_base + l->fileofs, l->filelen);
}


/*
=================
Mod_LoadEntities
=================
*/
static void Mod_LoadEntities (lump_t *l)
{
	char	entfilename[MAX_QPATH];
	char		*ents;
	int		mark;
	unsigned int	path_id;

	if (! external_ents.integer)
		goto _load_embedded;

	q_strlcpy(entfilename, loadmodel->name, sizeof(entfilename));
	COM_StripExtension(entfilename, entfilename, sizeof(entfilename));
	q_strlcat(entfilename, ".ent", sizeof(entfilename));
	Con_DPrintf("trying to load %s\n", entfilename);
	mark = Hunk_LowMark();
	ents = (char *) FS_LoadHunkFile (entfilename, &path_id);
	if (ents)
	{
		// use ent file only from the same gamedir as the map
		// itself or from a searchpath with higher priority.
		if (path_id < loadmodel->path_id)
		{
			Hunk_FreeToLowMark(mark);
			Con_DPrintf("ignored %s from a gamedir with lower priority\n", entfilename);
		}
		else
		{
			#ifndef H2W
			entity_file_size = fs_filesize;
			#endif
			loadmodel->entities = ents;
			Con_DPrintf("Loaded external entity file %s\n", entfilename);
			return;
		}
	}

_load_embedded:
	if (!l->filelen)
	{
		loadmodel->entities = NULL;
		return;
	}
	// entity lumps aren't guaranteed NUL-terminated on disk (Ironwail 39ba13eda)
	loadmodel->entities = (char *) Hunk_AllocName ( l->filelen + 1, "entities");
	memcpy (loadmodel->entities, mod_base + l->fileofs, l->filelen);
	loadmodel->entities[l->filelen] = '\0';
	#ifndef H2W
	entity_file_size = l->filelen;
	#endif
}


/*
=================
Mod_LoadVertexes
=================
*/
static void Mod_LoadVertexes (lump_t *l)
{
	dvertex_t	*in;
	mvertex_t	*out;
	int			i, count;

	in = (dvertex_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mvertex_t *) Hunk_AllocName (count * sizeof(*out), "vertexes");

	loadmodel->vertexes = out;
	loadmodel->numvertexes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		out->position[0] = LittleFloat (in->point[0]);
		out->position[1] = LittleFloat (in->point[1]);
		out->position[2] = LittleFloat (in->point[2]);
	}
}

/*
=================
Mod_LoadSubmodels
=================
*/
/* Hexen II's 80-byte records or Quake's 64-byte ones: see bsp_submodels.h
 * for how the layout is told apart, and GitHub #169 for why. */
static void Mod_LoadSubmodels (lump_t *l)
{
	const unsigned char	*in;
	dmodel_t	*out;
	bsp_submodel_limits_t	lim;
	int			i, j, count, stride;

	in = (const unsigned char *)(mod_base + l->fileofs);
	lim.numfaces = loadmodel->numsurfaces;
	lim.numleafs = loadmodel->numleafs;
	lim.numnodes = loadmodel->numnodes;
	lim.numclipnodes = loadmodel->numclipnodes;
	stride = BSP_SubmodelStride (in, l->filelen, &lim);
	if (!stride)
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / stride;
	out = (dmodel_t *) Hunk_AllocName (count * sizeof(*out), "submodels");

	loadmodel->submodels = out;
	loadmodel->numsubmodels = count;

	for (i = 0; i < count; i++, in += stride, out++)
		BSP_ReadSubmodel (in, stride, out);

	if (stride == BSP_SUBMODEL_STRIDE_Q1)
	{
		/* A Quake map builds no trees for Hexen II's hulls 2-5, so
		 * BSP_ReadSubmodel pointed them at the player hull's.  Give them
		 * its box too: SV_HullForEntity offsets by the hull's clip_mins,
		 * and a box the tree was not built for would sink or float
		 * whatever selects that hull. */
		for (j = 2; j <= 5; j++)
		{
			VectorCopy (loadmodel->hulls[1].clip_mins, loadmodel->hulls[j].clip_mins);
			VectorCopy (loadmodel->hulls[1].clip_maxs, loadmodel->hulls[j].clip_maxs);
		}
		Con_Printf ("%s: Quake BSP; every clip hull but the point one is the player's\n",
			    loadmodel->name);
	}
}

/*
=================
Mod_LoadEdges
=================
*/
#ifndef ENABLE_BSP2
#define Mod_LoadEdges(_l, _v) Mod_LoadEdges_V29((_l))
#else
static void Mod_LoadEdges_V29 (lump_t *l);
static void Mod_LoadEdges_BSP2(lump_t *l);
static void Mod_LoadEdges (lump_t *l, qboolean bsp2)
{
	if (bsp2) Mod_LoadEdges_BSP2(l);
	else	  Mod_LoadEdges_V29 (l);
}

static void Mod_LoadEdges_BSP2(lump_t *l)
{
	dedge2_t *in;
	medge_t *out;
	int	i, count;

	in = (dedge2_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (medge_t *) Hunk_AllocName ((count + 1) * sizeof(*out), "edges");

	loadmodel->edges = out;
	loadmodel->numedges = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		out->v[0] = (unsigned int)LittleLong(in->v[0]);
		out->v[1] = (unsigned int)LittleLong(in->v[1]);
	}
}
#endif

static void Mod_LoadEdges_V29 (lump_t *l)
{
	dedge_t *in;
	medge_t *out;
	int	i, count;

	in = (dedge_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (medge_t *) Hunk_AllocName ((count + 1) * sizeof(*out), "edges");

	loadmodel->edges = out;
	loadmodel->numedges = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		out->v[0] = (unsigned short)LittleShort(in->v[0]);
		out->v[1] = (unsigned short)LittleShort(in->v[1]);
	}
}

/*
=================
Mod_LoadTexinfo
=================
*/
static void Mod_LoadTexinfo (lump_t *l)
{
	texinfo_t *in;
	mtexinfo_t *out;
	int	i, j, count;
	int	miptex;

	in = (texinfo_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mtexinfo_t *) Hunk_AllocName (count * sizeof(*out), "texture");

	loadmodel->texinfo = out;
	loadmodel->numtexinfo = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		for (j = 0; j < 4; j++)
		{
			out->vecs[0][j] = LittleFloat (in->vecs[0][j]);
			out->vecs[1][j] = LittleFloat (in->vecs[1][j]);
		}

		miptex = LittleLong (in->miptex);
		out->flags = LittleLong (in->flags);

		if (!loadmodel->textures)
		{
			out->texture = r_notexture_mip;	// checkerboard texture
			out->flags = 0;
		}
		else
		{
			if (miptex >= loadmodel->numtextures)
				Sys_Error ("miptex >= loadmodel->numtextures");
			out->texture = loadmodel->textures[miptex];
			if (!out->texture)
			{
				out->texture = r_notexture_mip; // texture not found
				out->flags = 0;
			}
		}
	}
}

/*
================
CalcSurfaceExtents

Fills in s->texturemins[] and s->extents[], for a luxel every 1 << shift
texture units (4, sixteen units, unless BSPX LMSHIFT says otherwise).  False
when the lightmap that makes would be more than MAX_SURFACE_LIGHTMAP luxels
across, which vanilla treats as a broken map.
================
*/
static qboolean CalcSurfaceExtents (msurface_t *s, int shift)
{
	float	mins[2], maxs[2], val;
	int		i, j, e;
	mvertex_t	*v;
	mtexinfo_t	*tex;
	int		bmins[2], bmaxs[2];
	const int	unit = 1 << shift;
	qboolean	fits = true;

	mins[0] = mins[1] = 9999999;	/* FIXME: change these two to FLT_MAX/-FLT_MAX */
	maxs[0] = maxs[1] = -9999999;

	tex = s->texinfo;

	/* Rim classification later indexes both endpoints, not just the
	 * winding's starting vertex. Validate them on this first traversal. */
	if (s->firstedge < 0 || s->numedges < 0 ||
	    s->firstedge > loadmodel->numsurfedges - s->numedges)
		Sys_Error ("%s: invalid face edges in %s", __thisfunc__, loadmodel->name);
	for (i = 0; i < s->numedges; i++)
	{
		const medge_t *edge;
		e = loadmodel->surfedges[s->firstedge+i];
		if (e <= -loadmodel->numedges || e >= loadmodel->numedges)
			Sys_Error ("%s: invalid edge in %s", __thisfunc__, loadmodel->name);
		edge = &loadmodel->edges[abs (e)];
		if (edge->v[0] >= (unsigned)loadmodel->numvertexes ||
		    edge->v[1] >= (unsigned)loadmodel->numvertexes)
			Sys_Error ("%s: invalid edge vertex in %s", __thisfunc__, loadmodel->name);
		v = &loadmodel->vertexes[edge->v[e < 0]];

		for (j = 0; j < 2; j++)
		{
			/* added double casts so that 64 bit/sse2 builds' precision
			 * matches that of x87 floating point. took from QuakeSpasm,
			 * patch by Eric Wasylishen.  */
			val =	((double)v->position[0] * (double)tex->vecs[j][0]) +
				((double)v->position[1] * (double)tex->vecs[j][1]) +
				((double)v->position[2] * (double)tex->vecs[j][2]) +
				(double)tex->vecs[j][3];

			if (val < mins[j])
				mins[j] = val;
			if (val > maxs[j])
				maxs[j] = val;
		}
	}

	for (i = 0; i < 2; i++)
	{
		bmins[i] = (int) floor(mins[i]/unit);
		bmaxs[i] = (int) ceil(maxs[i]/unit);

		s->texturemins[i] = bmins[i] * unit;
		s->extents[i] = (bmaxs[i] - bmins[i]) * unit;
		if ( !(tex->flags & TEX_SPECIAL) && (s->extents[i]>>shift)+1 > MAX_SURFACE_LIGHTMAP /* 256 */ )
			fits = false;
	}
	return fits;
}


/*
================
Mod_FaceSamples

A face's lightmap is smax * tmax samples for each of its styles, read by
R_BuildLightMap and R_LightPoint without a bound.  One that runs past the
lightdata gets none (#1304 L4): the samples may come from a BSPX lump now,
and no map's own offsets may make the renderer read outside what was loaded.
Every face of the 78 retail and mission-pack maps passes.
================
*/
static byte *Mod_FaceSamples (const msurface_t *s, long long lightofs)
{
	long long	size;	/* a TEX_SPECIAL face's extents are unbounded */
	int	maps;

	if (lightofs == -1)
		return NULL;
	if (!loadmodel->lightdata)	/* never read: R_BuildLightMap checks first */
		return loadmodel->lightdata + (lightofs * 3);

	for (maps = 0; maps < MAXLIGHTMAPS && s->styles[maps] != 255; maps++)
		;
	size = (long long)SURF_LMWIDTH (s) * SURF_LMHEIGHT (s) * maps;
	if (lightofs < 0 || lightofs > mod_lightsamples || size > mod_lightsamples - lightofs)
	{
		Con_DPrintf ("%s: a face lightmap at %ld runs outside the %ld light samples\n",
			     loadmodel->name, (long)lightofs, mod_lightsamples);
		return NULL;
	}
	return loadmodel->lightdata + (lightofs * 3);
}

/* The BSPX per-face lightmap lumps of the map being loaded (#1304 L4), and
 * a msurflm_t a face for the faces they give a lightmap of their own. */
static bspx_lmlumps_t	mod_lmlumps;
static msurflm_t	*mod_facelms;
static int		mod_lmshifted, mod_lmdecoupled, mod_lmfellback;	/* for developer 1 */

#define BSPX_MAXSHIFT	8	/* 256 texture units a luxel */

static void Mod_SetupBSPXLightmaps (long numfaces)
{
	const int	bad = BSPX_LightmapLumps (&mod_bspx, numfaces, &mod_lmlumps);

	if (bad & BSPX_BAD_LMSHIFT)
		Con_Printf ("%s: BSPX LMSHIFT is the wrong size; LMSHIFT, LMOFFSET and LMSTYLE ignored\n", loadmodel->name);
	if (bad & BSPX_BAD_LMOFFSET)
		Con_Printf ("%s: BSPX LMOFFSET is the wrong size; ignored\n", loadmodel->name);
	if (bad & BSPX_BAD_LMSTYLE)
		Con_Printf ("%s: BSPX LMSTYLE is the wrong size; ignored\n", loadmodel->name);
	if (bad & BSPX_BAD_DECOUPLED)
		Con_Printf ("%s: BSPX DECOUPLED_LM is the wrong size; ignored\n", loadmodel->name);
	mod_facelms = NULL;
	mod_lmshifted = mod_lmdecoupled = mod_lmfellback = 0;
	if (mod_lmlumps.shifts || mod_lmlumps.decoupled)
		mod_facelms = (msurflm_t *) Hunk_AllocName (numfaces * sizeof(msurflm_t), "faceslm");
}

/* A DECOUPLED_LM face's geometry, or false for one no lightmap can be built
 * from: no luxels, too many, or axes that are not finite and non-zero. */
static qboolean Mod_DecoupledGeometry (msurflm_t *lm, const bspx_facelm_t *f)
{
	int	i;

	for (i = 0; i < 2; i++)
	{
		const double	len = sqrt ((double)f->vecs[i][0] * f->vecs[i][0] +
					    (double)f->vecs[i][1] * f->vecs[i][1] +
					    (double)f->vecs[i][2] * f->vecs[i][2]);

		if (f->size[i] < 1 || f->size[i] > MAX_SURFACE_LIGHTMAP)
			return false;
		/* written negated so that a NaN fails */
		if (!(len > 1e-6 && len < 1e6 && fabs (f->vecs[i][3]) < 1e9))
			return false;
		lm->size[i] = f->size[i];
		lm->unitsper[i] = (float)(1.0 / len);
		memcpy (lm->vecs[i], f->vecs[i], sizeof(lm->vecs[i]));
	}
	lm->shift = 0;
	lm->decoupled = true;
	return true;
}

/*
=================
Mod_FaceLighting

A face's extents, styles and samples: the face's own, unless the BSPX lumps
give it a lightmap of another scale (LMSHIFT) or on axes of its own
(DECOUPLED_LM), as FTEQW reads them; Ironwail has neither.  A face whose
BSPX lightmap cannot be used falls back to the face's own, which a compiler
writes beside it unless told -novanilla.
=================
*/
static void Mod_FaceLighting (msurface_t *s, long surfnum, const byte *styles, int lightofs)
{
	bspx_facelm_t	f;
	msurflm_t	*lm;
	qboolean	ok = false;
	int		i;

	for (i = 0; i < MAXLIGHTMAPS; i++)
		s->styles[i] = styles[i];
	s->lm = NULL;

	if (!mod_lmlumps.shifts && !mod_lmlumps.offsets && !mod_lmlumps.styles && !mod_lmlumps.decoupled)
	{
		if (!CalcSurfaceExtents (s, 4))
			Sys_Error ("Bad surface extents");
		s->samples = Mod_FaceSamples (s, lightofs);
		return;
	}

	BSPX_FaceLightmap (&mod_lmlumps, surfnum, lightofs, &f);
	lm = mod_facelms ? &mod_facelms[surfnum] : NULL;
	if (f.shift == BSPX_LM_DECOUPLED)
	{
		/* the texture-space extents stay a bound on the face, which is all
		 * the dlight marking asks of them; the lightmap is lm's */
		CalcSurfaceExtents (s, 4);
		if (lm && f.lightofs == -1)
		{	/* no lightmap: one luxel, so a face too wide for the 16-unit
			 * grid (nothing bounds it on this one) allocates no more */
			memset (lm, 0, sizeof(*lm));
			lm->size[0] = lm->size[1] = 1;
			lm->unitsper[0] = lm->unitsper[1] = 1;
			lm->decoupled = true;
			s->lm = lm;
			ok = true;
		}
		else if (lm && Mod_DecoupledGeometry (lm, &f))
		{
			s->lm = lm;
			mod_lmdecoupled++;
			ok = true;
		}
	}
	else if (f.shift == 4)
		ok = CalcSurfaceExtents (s, 4);
	else if (f.shift >= 0 && f.shift <= BSPX_MAXSHIFT && lm && CalcSurfaceExtents (s, f.shift))
	{
		lm->shift = f.shift;
		lm->decoupled = false;
		lm->size[0] = (s->extents[0] >> f.shift) + 1;
		lm->size[1] = (s->extents[1] >> f.shift) + 1;
		s->lm = lm;
		mod_lmshifted++;
		ok = true;
	}

	if (!ok)
	{
		Con_DPrintf ("%s: face %ld: its BSPX lightmap cannot be used, so its own is\n",
			     loadmodel->name, surfnum);
		s->lm = NULL;
		mod_lmfellback++;
		if (!CalcSurfaceExtents (s, 4))
			Sys_Error ("Bad surface extents");
		s->samples = Mod_FaceSamples (s, lightofs);
		return;
	}
	if (f.hasstyles)
		memcpy (s->styles, f.styles, MAXLIGHTMAPS);
	s->samples = Mod_FaceSamples (s, f.lightofs);
}

/*
=================
Mod_LoadFaces
=================
*/
static void Mod_SetDrawingFlags(msurface_t *out);
#ifndef ENABLE_BSP2
#define Mod_LoadFaces(_l, _v) Mod_LoadFaces_V29((_l))
#else
static void Mod_LoadFaces_BSP2(lump_t *l);
static void Mod_LoadFaces_V29 (lump_t *l);
static void Mod_LoadFaces (lump_t *l, qboolean bsp2)
{
	if (bsp2) Mod_LoadFaces_BSP2(l);
	else	  Mod_LoadFaces_V29 (l);
}

static void Mod_LoadFaces_BSP2(lump_t *l)
{
	dface2_t	*in;
	msurface_t	*out;
	int			count, surfnum;
	int			planenum, side;

	in = (dface2_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (msurface_t *) Hunk_AllocName (count * sizeof(*out), "faces");

	loadmodel->surfaces = out;
	loadmodel->numsurfaces = count;
	Mod_SetupBSPXLightmaps (count);

	for (surfnum = 0; surfnum < count; surfnum++, in++, out++)
	{
		out->firstedge = LittleLong(in->firstedge);
		out->numedges = LittleLong(in->numedges);
		out->flags = 0;

		planenum = LittleLong(in->planenum);
		side = LittleLong(in->side);
		if (side)
			out->flags |= SURF_PLANEBACK;

		out->plane = loadmodel->planes + planenum;

		out->texinfo = loadmodel->texinfo + LittleLong (in->texinfo);

	// extents and lighting info
		Mod_FaceLighting (out, surfnum, in->styles, LittleLong(in->lightofs));

	// set the drawing flags flag
		Mod_SetDrawingFlags(out);
	}
}
#endif

static void Mod_LoadFaces_V29 (lump_t *l)
{
	dface_t		*in;
	msurface_t	*out;
	int			count, surfnum;
	int			planenum, side;

	in = (dface_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (msurface_t *) Hunk_AllocName (count * sizeof(*out), "faces");

	loadmodel->surfaces = out;
	loadmodel->numsurfaces = count;
	Mod_SetupBSPXLightmaps (count);

	for (surfnum = 0; surfnum < count; surfnum++, in++, out++)
	{
		out->firstedge = LittleLong(in->firstedge);
		out->numedges = LittleShort(in->numedges);
		out->flags = 0;

		planenum = LittleShort(in->planenum);
		side = LittleShort(in->side);
		if (side)
			out->flags |= SURF_PLANEBACK;

		out->plane = loadmodel->planes + planenum;

		out->texinfo = loadmodel->texinfo + LittleShort (in->texinfo);

	// extents and lighting info
		Mod_FaceLighting (out, surfnum, in->styles, LittleLong(in->lightofs));

	// set the drawing flags flag
		Mod_SetDrawingFlags(out);
	}
}

static void Mod_SetDrawingFlags(msurface_t *out)
{
	int		i;

	if (!strncmp(out->texinfo->texture->name,"sky",3))	// sky
	{
		out->flags |= (SURF_DRAWSKY | SURF_DRAWTILED);
		#ifndef QUAKE2
		GL_SubdivideSurface (loadmodel, out);	// cut up polygon for warps
		#endif
		return;
	}

	if (out->texinfo->texture->name[0] == '*')		// turbulent
	{
		out->flags |= SURF_DRAWTURB;

		/* Lit water.  SURF_DRAWTILED means "no lightmap, ever", and it
		 * used to be set on every liquid face unconditionally -- so a map
		 * compiled with lit water (ericw-tools; on unless -nolitwater)
		 * carried lightmap samples for its liquid faces that this engine
		 * could never reach, and rendered them flat.  Ironwail sets it only
		 * for TEX_SPECIAL (Quake/gl_model.c:1382), which is what vanilla
		 * qbsp marks a liquid face with when it wrote no lightmap for it.
		 * The samples test is the belt to that braces: a non-special liquid
		 * face with lightofs -1 has nothing to sample either.
		 * uhexen2-a5nn.2. */
		if ((out->texinfo->flags & TEX_SPECIAL) || !out->samples)
			out->flags |= SURF_DRAWTILED;
		else
		{
			if (!loadmodel->haslitwater)
				Con_DPrintf ("Map has lit water\n");
			loadmodel->haslitwater = true;
		}

		/* The placeholder extents exist so a lightmap-less liquid face
		 * cannot be mistaken for one with a 1025x1025-luxel lightmap (see
		 * R_BuildLightMap).  A lit liquid face has a real lightmap and must
		 * keep the real extents CalcSurfaceExtents just measured, or
		 * AllocBlock would be asked for a page a thousand luxels wide. */
		if (out->flags & SURF_DRAWTILED)
		{
			for (i = 0; i < 2; i++)
			{
				out->extents[i] = 16384;
				out->texturemins[i] = -8192;
			}
			out->lm = NULL;
		}

		GL_SubdivideSurface (loadmodel, out);	// cut up polygon for warps

		/* R_LiquidAlpha needs the same decision at texture level, even
		 * when opaque and translucent textures share a water leaf. */
		if (Mod_TranslucentTurb (out->texinfo->texture))
		{
			out->flags |= SURF_TRANSLUCENT;
			out->texinfo->texture->translucent_turb = true;
		}

		return;
	}

	if (out->texinfo->texture->name[0] == '{')
		out->flags |= SURF_DRAWFENCE;
}


/*
=================
Mod_SetParent
=================
*/
static void Mod_SetParent (mnode_t *node, mnode_t *parent)
{
	node->parent = parent;
	if (node->contents < 0)
		return;
	Mod_SetParent (node->children[0], node);
	Mod_SetParent (node->children[1], node);
}

/*
=================
Mod_LoadNodes
=================
*/
#ifndef ENABLE_BSP2
#define Mod_LoadNodes(_l, _v) Mod_LoadNodes_V29((_l))
#else
static void Mod_LoadNodes_BSP2(lump_t *l);
static void Mod_LoadNodes_V29 (lump_t *l);
static void Mod_LoadNodes (lump_t *l, qboolean bsp2)
{
	if (bsp2) Mod_LoadNodes_BSP2(l);
	else	  Mod_LoadNodes_V29 (l);
}

static void Mod_LoadNodes_BSP2(lump_t *l)
{
	int			i, j, count, p;
	dnode2_t	*in;
	mnode_t		*out;

	in = (dnode2_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mnode_t *) Hunk_AllocName (count * sizeof(*out), "nodes");

	loadmodel->nodes = out;
	loadmodel->numnodes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		for (j = 0; j < 3; j++)
		{
			out->minmaxs[j] = LittleFloat (in->mins[j]);
			out->minmaxs[3+j] = LittleFloat (in->maxs[j]);
		}

		p = LittleLong(in->planenum);
		out->plane = loadmodel->planes + p;

		out->firstsurface = LittleLong (in->firstface);
		out->numsurfaces = LittleLong (in->numfaces);

		for (j = 0; j < 2; j++)
		{
			p = LittleLong (in->children[j]);
			if (p >= 0)
				out->children[j] = loadmodel->nodes + p;
			else
				out->children[j] = (mnode_t *)(loadmodel->leafs + (-1 - p));
		}
	}

	Mod_SetParent (loadmodel->nodes, NULL);	// sets nodes and leafs
}
#endif

static void Mod_LoadNodes_V29 (lump_t *l)
{
	int			i, j, count, p;
	dnode_t		*in;
	mnode_t		*out;

	in = (dnode_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mnode_t *) Hunk_AllocName (count * sizeof(*out), "nodes");

	loadmodel->nodes = out;
	loadmodel->numnodes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		for (j = 0; j < 3; j++)
		{
			out->minmaxs[j] = LittleShort (in->mins[j]);
			out->minmaxs[3+j] = LittleShort (in->maxs[j]);
		}

		p = LittleLong(in->planenum);
		out->plane = loadmodel->planes + p;

		out->firstsurface = (unsigned short)LittleShort (in->firstface);
		out->numsurfaces = (unsigned short)LittleShort (in->numfaces);

		for (j = 0; j < 2; j++)
		{
			p = LittleShort (in->children[j]);
			if (p >= 0)
				out->children[j] = loadmodel->nodes + p;
			else
				out->children[j] = (mnode_t *)(loadmodel->leafs + (-1 - p));
		}
	}

	Mod_SetParent (loadmodel->nodes, NULL);	// sets nodes and leafs
}

/*
=================
Mod_LoadLeafs
=================
*/
#ifdef H2W
static qboolean Mod_isnotmap(void) {
	char s[80];
	q_snprintf (s, sizeof(s), "maps/%s.bsp", Info_ValueForKey(cl.serverinfo,"map"));
	return (!strcmp(s, loadmodel->name)) ? false : true;
}
#endif
#ifndef ENABLE_BSP2
#define Mod_LoadLeafs(_l, _v) Mod_LoadLeafs_V29((_l))
#else
static void Mod_LoadLeafs_BSP2(lump_t *l);
static void Mod_LoadLeafs_V29 (lump_t *l);
static void Mod_LoadLeafs (lump_t *l, qboolean bsp2)
{
	if (bsp2) Mod_LoadLeafs_BSP2(l);
	else	  Mod_LoadLeafs_V29 (l);
}

static void Mod_LoadLeafs_BSP2(lump_t *l)
{
	dleaf2_t	*in;
	mleaf_t		*out;
	int	i, j, count, p;
	#ifdef H2W
	qboolean isnotmap = Mod_isnotmap();
	#endif

	in = (dleaf2_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mleaf_t *) Hunk_AllocName (count * sizeof(*out), "leafs");

	loadmodel->leafs = out;
	loadmodel->numleafs = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		for (j = 0; j < 3; j++)
		{
			out->minmaxs[j] = LittleFloat (in->mins[j]);
			out->minmaxs[3+j] = LittleFloat (in->maxs[j]);
		}

		p = LittleLong(in->contents);
		out->contents = p;

		out->firstmarksurface = loadmodel->marksurfaces + LittleLong(in->firstmarksurface);
		out->nummarksurfaces = LittleLong(in->nummarksurfaces);

		p = LittleLong(in->visofs);
		if (p == -1)
			out->compressed_vis = NULL;
		else
			out->compressed_vis = loadmodel->visdata + p;
		out->efrags = NULL;

		for (j = 0; j < 4; j++)
			out->ambient_sound_level[j] = in->ambient_level[j];

		// gl underwater warp
		if (out->contents != CONTENTS_EMPTY)
		{
			for (j = 0; j < out->nummarksurfaces; j++)
				out->firstmarksurface[j]->flags |= SURF_UNDERWATER;
		}
		#ifdef H2W
		if (isnotmap)
		{
			for (j = 0; j < out->nummarksurfaces; j++)
				out->firstmarksurface[j]->flags |= SURF_DONTWARP;
		}
		#endif
	}
}
#endif

/* Split out of Mod_LoadLeafs_V29 so an external .vis file, whose leafs arrive
 * in a malloc'd buffer rather than at an offset into the BSP, can go through
 * exactly the same conversion.  Keeping one copy matters: the unsigned
 * marksurface handling and the underwater-warp pass below are easy to get
 * subtly wrong twice. */
static void Mod_ProcessLeafs_V29 (dleaf_t *in, int filelen)
{
	mleaf_t		*out;
	int	i, j, count, p;
	#ifdef H2W
	qboolean isnotmap = Mod_isnotmap();
	#endif

	if (filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = filelen / sizeof(*in);
	out = (mleaf_t *) Hunk_AllocName (count * sizeof(*out), "leafs");

	loadmodel->leafs = out;
	loadmodel->numleafs = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		for (j = 0; j < 3; j++)
		{
			out->minmaxs[j] = LittleShort (in->mins[j]);
			out->minmaxs[3+j] = LittleShort (in->maxs[j]);
		}

		p = LittleLong(in->contents);
		out->contents = p;

		/* Unsigned: the marksurfaces lump itself is read as unsigned
		 * short, so a map with >32K marksurfaces would otherwise wrap
		 * negative and point before the array. */
		out->firstmarksurface = loadmodel->marksurfaces + (unsigned short)LittleShort(in->firstmarksurface);
		out->nummarksurfaces = (unsigned short)LittleShort(in->nummarksurfaces);

		p = LittleLong(in->visofs);
		if (p == -1)
			out->compressed_vis = NULL;
		else
			out->compressed_vis = loadmodel->visdata + p;
		out->efrags = NULL;

		for (j = 0; j < 4; j++)
			out->ambient_sound_level[j] = in->ambient_level[j];

		// gl underwater warp
		if (out->contents != CONTENTS_EMPTY)
		{
			for (j = 0; j < out->nummarksurfaces; j++)
				out->firstmarksurface[j]->flags |= SURF_UNDERWATER;
		}
		#ifdef H2W
		if (isnotmap)
		{
			for (j = 0; j < out->nummarksurfaces; j++)
				out->firstmarksurface[j]->flags |= SURF_DONTWARP;
		}
		#endif
	}
}

static void Mod_LoadLeafs_V29 (lump_t *l)
{
	Mod_ProcessLeafs_V29 ((dleaf_t *)(mod_base + l->fileofs), l->filelen);
}

/*
=================
External .vis support -- the "vispatch" format

A .vis file is a flat concatenation of per-map records:

    char mapname[32]; int filelen;      <- 36-byte header
    int visdatalen;   byte visdata[];
    int leafdatalen;  dleaf_t leafs[];

so one file can patch a whole episode.  filelen counts everything after the
header, which is how we skip to the next record while searching.

Note this replaces the LEAF ARRAY as well as the visdata, not just the vis:
leaf visofs values index into the vis data, so patched vis is meaningless
against the BSP's original leafs.  That is why Mod_ProcessLeafs_V29 exists.
=================
*/
typedef struct vispatch_s
{
	char	mapname[32];
	int	filelen;
} vispatch_t;
#define VISPATCH_HEADER_LEN	36

/*
=================
Mod_FindVisibilityExternal

Locate this map's record and leave the handle positioned at its payload.
Tries maps/<name>.vis first, then <gamedir>.vis for the episode-wide form.
=================
*/
static FILE *Mod_FindVisibilityExternal (void)
{
	vispatch_t	header;
	char		visfilename[MAX_QPATH];
	const char	*shortname;
	unsigned int	path_id;
	FILE		*f;
	long		pos;
	size_t		r;

	q_snprintf (visfilename, sizeof(visfilename), "maps/%s.vis", loadname);
	if (FS_OpenFile (visfilename, &f, &path_id) < 0)
	{
		Con_DPrintf ("%s not found, trying ", visfilename);
		q_snprintf (visfilename, sizeof(visfilename), "%s.vis", fs_gamedir_nopath);
		Con_DPrintf ("%s\n", visfilename);
		if (FS_OpenFile (visfilename, &f, &path_id) < 0)
		{
			Con_DPrintf ("external vis not found\n");
			return NULL;
		}
	}

	/* Same rule external_ents uses: only honour a patch from the map's own
	 * gamedir or one ranked above it, so a stale file in data1 cannot
	 * override a mod's own map. */
	if (path_id < loadmodel->path_id)
	{
		fclose (f);
		Con_DPrintf ("ignored %s from a gamedir with lower priority\n", visfilename);
		return NULL;
	}

	Con_DPrintf ("Found external VIS %s\n", visfilename);

	shortname = COM_SkipPath (loadmodel->name);
	pos = 0;
	while ((r = fread (&header, 1, VISPATCH_HEADER_LEN, f)) == VISPATCH_HEADER_LEN)
	{
		header.filelen = LittleLong (header.filelen);
		if (header.filelen <= 0)
		{	/* a bad record means the rest of the chain is unreachable */
			fclose (f);
			return NULL;
		}
		header.mapname[sizeof(header.mapname) - 1] = '\0';
		if (!q_strcasecmp (header.mapname, shortname))
			break;
		pos += header.filelen + VISPATCH_HEADER_LEN;
		fseek (f, pos, SEEK_SET);
	}

	if (r != VISPATCH_HEADER_LEN)
	{
		fclose (f);
		Con_DPrintf ("%s not found in %s\n", shortname, visfilename);
		return NULL;
	}

	return f;
}

static byte *Mod_LoadVisibilityExternal (FILE *f)
{
	int	mark, filelen;
	byte	*visdata;

	filelen = 0;
	if (fread (&filelen, 4, 1, f) != 1)
		return NULL;
	filelen = LittleLong (filelen);
	if (filelen <= 0)
		return NULL;

	Con_DPrintf ("...%d bytes visibility data\n", filelen);
	mark = Hunk_LowMark ();
	visdata = (byte *) Hunk_AllocName (filelen, "EXT_VIS");
	if (fread (visdata, filelen, 1, f) != 1)
	{
		Hunk_FreeToLowMark (mark);
		return NULL;
	}
	return visdata;
}

static void Mod_LoadLeafsExternal (FILE *f)
{
	int	mark, filelen;
	void	*in;

	filelen = 0;
	if (fread (&filelen, 4, 1, f) != 1)
	{
		Con_Printf ("Couldn't read external leaf data length\n");
		return;
	}
	filelen = LittleLong (filelen);
	if (filelen <= 0)
		return;

	Con_DPrintf ("...%d bytes leaf data\n", filelen);
	mark = Hunk_LowMark ();
	in = Hunk_AllocName (filelen, "EXT_LEAF");
	if (fread (in, filelen, 1, f) != 1)
	{
		Hunk_FreeToLowMark (mark);
		return;
	}
	Mod_ProcessLeafs_V29 ((dleaf_t *)in, filelen);
}

/*
=================
Mod_LoadClipnodes
=================
*/
static void Mod_MakeHulls (int count);
#ifndef ENABLE_BSP2
#define Mod_LoadClipnodes(_l, _v) Mod_LoadClipnodes_V29((_l))
#else
static void Mod_LoadClipnodes_BSP2(lump_t *l);
static void Mod_LoadClipnodes_V29 (lump_t *l);
static void Mod_LoadClipnodes (lump_t *l, qboolean bsp2)
{
	if (bsp2) Mod_LoadClipnodes_BSP2(l);
	else	  Mod_LoadClipnodes_V29 (l);
}

static void Mod_LoadClipnodes_BSP2(lump_t *l)
{
	dclipnode2_t	*in;
	mclipnode_t	*out;
	int			i, count;

	in = (dclipnode2_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mclipnode_t *) Hunk_AllocName (count * sizeof(*out), "clipnodes");

	loadmodel->clipnodes = out;
	loadmodel->numclipnodes = count;

	for (i = 0; i < count; i++, out++, in++)
	{
		out->planenum = LittleLong(in->planenum);
		out->children[0] = LittleLong(in->children[0]);
		out->children[1] = LittleLong(in->children[1]);
	}

	Mod_MakeHulls(count);
}
#endif

static void Mod_LoadClipnodes_V29 (lump_t *l)
{
	dclipnode_t	*in;
	mclipnode_t	*out;
	int			i, count;

	in = (dclipnode_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mclipnode_t *) Hunk_AllocName (count * sizeof(*out), "clipnodes");

	loadmodel->clipnodes = out;
	loadmodel->numclipnodes = count;

	for (i = 0; i < count; i++, out++, in++)
	{
		out->planenum = LittleLong(in->planenum);
		out->children[0] = LittleShort(in->children[0]);
		out->children[1] = LittleShort(in->children[1]);
	}

	Mod_MakeHulls(count);
}

static void Mod_MakeHulls (int count)
{
	hull_t		*hull;

//player
	hull = &loadmodel->hulls[1];
	hull->clipnodes = loadmodel->clipnodes;
	hull->firstclipnode = 0;
	hull->lastclipnode = count-1;
	hull->planes = loadmodel->planes;
	hull->clip_mins[0] = -16;
	hull->clip_mins[1] = -16;
	hull->clip_mins[2] = -24;
	hull->clip_maxs[0] = 16;
	hull->clip_maxs[1] = 16;
	hull->clip_maxs[2] = 32;

//scorpion
	hull = &loadmodel->hulls[2];
	hull->clipnodes = loadmodel->clipnodes;
	hull->firstclipnode = 0;
	hull->lastclipnode = count-1;
	hull->planes = loadmodel->planes;
	hull->clip_mins[0] = -24;
	hull->clip_mins[1] = -24;
	hull->clip_mins[2] = -20;
	hull->clip_maxs[0] = 24;
	hull->clip_maxs[1] = 24;
	hull->clip_maxs[2] = 20;

//crouch
	hull = &loadmodel->hulls[3];
	hull->clipnodes = loadmodel->clipnodes;
	hull->firstclipnode = 0;
	hull->lastclipnode = count-1;
	hull->planes = loadmodel->planes;
	hull->clip_mins[0] = -16;
	hull->clip_mins[1] = -16;
	hull->clip_mins[2] = -12;
	hull->clip_maxs[0] = 16;
	hull->clip_maxs[1] = 16;
	hull->clip_maxs[2] = 16;

//hydra -changing in MP to '-8 -8 -8', '8 8 8' for pentacles
/* "MP" is Raven's mission pack, not multiplayer: Portals of Praevus's
 * pentacles take HULL_HYDRA, so the 1.11 Hexen II engine shrank this hull
 * from the original +-40 to +-8.  HexenWorld forked from the engine before
 * that and still builds +-40, hence the H2W arm keeping the old box.  Both
 * are each engine's shipped behaviour; gamecode's constant.hc says the same.
 * GitHub #284. */
	hull = &loadmodel->hulls[4];
	hull->clipnodes = loadmodel->clipnodes;
	hull->firstclipnode = 0;
	hull->lastclipnode = count-1;
	hull->planes = loadmodel->planes;
#ifdef H2W
	hull->clip_mins[0] = -40;
	hull->clip_mins[1] = -40;
	hull->clip_mins[2] = -42;
	hull->clip_maxs[0] = 40;
	hull->clip_maxs[1] = 40;
	hull->clip_maxs[2] = 42;
#else
	hull->clip_mins[0] = -8;
	hull->clip_mins[1] = -8;
	hull->clip_mins[2] = -8;
	hull->clip_maxs[0] = 8;
	hull->clip_maxs[1] = 8;
	hull->clip_maxs[2] = 8;
#endif

//golem - maybe change to '-28 -28 -40', '28 28 40' for Yakman
	hull = &loadmodel->hulls[5];
	hull->clipnodes = loadmodel->clipnodes;
	hull->firstclipnode = 0;
	hull->lastclipnode = count-1;
	hull->planes = loadmodel->planes;
#if 0	//use yak sizes
	hull->clip_mins[0] = -28;
	hull->clip_mins[1] = -28;
	hull->clip_mins[2] = -40;
	hull->clip_maxs[0] = 28;
	hull->clip_maxs[1] = 28;
	hull->clip_maxs[2] = 40;
#else
	hull->clip_mins[0] = -48;
	hull->clip_mins[1] = -48;
	hull->clip_mins[2] = -50;
	hull->clip_maxs[0] = 48;
	hull->clip_maxs[1] = 48;
	hull->clip_maxs[2] = 50;
#endif
}

/*
=================
Mod_MakeHull0

Duplicate the drawing hull structure as a clipping hull
=================
*/
static void Mod_MakeHull0 (void)
{
	mnode_t		*in, *child;
	mclipnode_t	*out;
	int			i, j, count;
	hull_t		*hull;

	hull = &loadmodel->hulls[0];

	in = loadmodel->nodes;
	count = loadmodel->numnodes;
	out = (mclipnode_t *) Hunk_AllocName (count * sizeof(*out), "hull0");

	hull->clipnodes = out;
	hull->firstclipnode = 0;
	hull->lastclipnode = count-1;
	hull->planes = loadmodel->planes;

	for (i = 0; i < count; i++, out++, in++)
	{
		out->planenum = in->plane - loadmodel->planes;
		for (j = 0; j < 2; j++)
		{
			child = in->children[j];
			if (child->contents < 0)
				out->children[j] = child->contents;
			else
				out->children[j] = child - loadmodel->nodes;
		}
	}
}

/*
=================
Mod_LoadMarksurfaces
=================
*/
#ifndef ENABLE_BSP2
#define Mod_LoadMarksurfaces(_l, _v) Mod_LoadMarksurfaces_V29((_l))
#else
static void Mod_LoadMarksurfaces_BSP2(lump_t *l);
static void Mod_LoadMarksurfaces_V29 (lump_t *l);
static void Mod_LoadMarksurfaces (lump_t *l, qboolean bsp2)
{
	if (bsp2) Mod_LoadMarksurfaces_BSP2(l);
	else	  Mod_LoadMarksurfaces_V29 (l);
}

static void Mod_LoadMarksurfaces_BSP2(lump_t *l)
{
	int		i, j, count;
	int		*in;
	msurface_t	**out;

	in = (int *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (msurface_t **) Hunk_AllocName (count * sizeof(*out), "marksurfaces");

	loadmodel->marksurfaces = out;
	loadmodel->nummarksurfaces = count;

	for (i = 0; i < count; i++)
	{
		j = LittleLong(in[i]);
		if (j >= loadmodel->numsurfaces)
			Sys_Error ("%s: bad surface number", __thisfunc__);
		out[i] = loadmodel->surfaces + j;
	}
}
#endif

static void Mod_LoadMarksurfaces_V29 (lump_t *l)
{
	int		i, j, count;
	unsigned short		*in;
	msurface_t	**out;

	in = (unsigned short *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (msurface_t **) Hunk_AllocName (count * sizeof(*out), "marksurfaces");

	loadmodel->marksurfaces = out;
	loadmodel->nummarksurfaces = count;

	for (i = 0; i < count; i++)
	{
		j = (unsigned short)LittleShort(in[i]);
		if (j >= loadmodel->numsurfaces)
			Sys_Error ("%s: bad surface number", __thisfunc__);
		out[i] = loadmodel->surfaces + j;
	}
}

/*
=================
Mod_LoadSurfedges
=================
*/
static void Mod_LoadSurfedges (lump_t *l)
{
	int		i, count;
	int		*in, *out;

	in = (int *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (int *) Hunk_AllocName (count * sizeof(*out), "surfedges");

	loadmodel->surfedges = out;
	loadmodel->numsurfedges = count;

	for (i = 0; i < count; i++)
		out[i] = LittleLong (in[i]);
}


/*
=================
Mod_LoadPlanes
=================
*/
static void Mod_LoadPlanes (lump_t *l)
{
	int			i, j;
	mplane_t	*out;
	dplane_t	*in;
	int			count;
	int			bits;

	in = (dplane_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mplane_t *) Hunk_AllocName (count * 2 * sizeof(*out), "planes");

	loadmodel->planes = out;
	loadmodel->numplanes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		bits = 0;
		for (j = 0; j < 3; j++)
		{
			out->normal[j] = LittleFloat (in->normal[j]);
			if (out->normal[j] < 0)
				bits |= 1<<j;
		}

		out->dist = LittleFloat (in->dist);
		out->type = LittleLong (in->type);
		out->signbits = bits;
	}
}

/*
=================
RadiusFromBounds
=================
*/
static float RadiusFromBounds (const vec3_t mins, const vec3_t maxs)
{
	int		i;
	vec3_t	corner;
	vec_t	a, b;

	for (i = 0; i < 3; i++)
	{
		b = fabs(maxs[i]);
		a = fabs(mins[i]);
		corner[i] = (a > b)? a : b;
	}

	return VectorLength (corner);
}

/*
=================
Mod_SetupBSPX

Finds the BSPX directory (#1304 L4), after the header's lumps have been
swapped and bounds-checked.
=================
*/
static void Mod_SetupBSPX (const qmodel_t *mod, const void *buffer, long filesize,
			   const dheader_t *header)
{
	switch (BSPX_Setup (&mod_bspx, buffer, filesize,
			    (const int *) header->lumps, HEADER_LUMPS))
	{
	case BSPX_OK:
		Con_DPrintf ("%s: %d BSPX lumps\n", mod->name, mod_bspx.numlumps);
		break;
	case BSPX_BAD:
		Con_Printf ("%s: BSPX lump directory runs past the end of the file; ignored\n",
			    mod->name);
		break;
	case BSPX_NONE:
		break;
	}
}

/*
=================
Mod_LoadBrushModel
=================
*/
static void Mod_LoadBrushModel (qmodel_t *mod, void *buffer, long filesize)
{
	int			i, j;
	dheader_t	*header;
	dmodel_t	*bm;
	qboolean	bsp2 = false;

	loadmodel->type = mod_brush;

	/* The header read below is the first of many unchecked ones: every
	 * lump loader dereferences mod_base + lump.fileofs for lump.filelen
	 * bytes.  Nothing here used to know how big the file was, so a
	 * crafted header pointed those reads (and the in-place endian
	 * writes) anywhere.  The caller has the size; check the header and
	 * every lump against it before any lump is touched. */
	if (filesize < (long) sizeof(dheader_t))
		Sys_Error ("%s: %s is too small to be a BSP (%ld bytes)",
			   __thisfunc__, mod->name, filesize);

	header = (dheader_t *)buffer;

	i = LittleLong (header->version);
#ifndef ENABLE_BSP2
	(void) bsp2;
#else
	if (i == BSP2VERSION)
		bsp2 = true;
	else
#endif
	if (i != BSPVERSION)
		Sys_Error ("%s: %s has unsupported version %i", __thisfunc__, mod->name, i);

// swap all the lumps
	mod_base = (byte *)header;

	for (i = 0; i < (int) sizeof(dheader_t) / 4; i++)
		((int *)header)[i] = LittleLong ( ((int *)header)[i]);

	for (i = 0; i < HEADER_LUMPS; i++)
	{
		lump_t	*l = &header->lumps[i];

		/* An empty lump's offset is never dereferenced, and some
		 * compilers leave it past EOF; only its sign is checked. */
		if (l->fileofs < 0 || l->filelen < 0 ||
		    (l->filelen > 0 &&
		     (l->fileofs > filesize || l->filelen > filesize - l->fileofs)))
			Sys_Error ("%s: %s lump %i (%i+%i) is outside the file (%ld bytes)",
				   __thisfunc__, mod->name, i, l->fileofs, l->filelen,
				   filesize);
	}

	Mod_SetupBSPX (mod, buffer, filesize, header);

// load into heap
	/* Mod_SetDrawingFlags raises this while reading the faces below; a
	 * reused mod_known slot may still carry the previous map's answer. */
	loadmodel->haslitwater = false;
	loadmodel->haslit = false;

	Mod_LoadVertexes (&header->lumps[LUMP_VERTEXES]);
	Mod_LoadEdges (&header->lumps[LUMP_EDGES], bsp2);
	Mod_LoadSurfedges (&header->lumps[LUMP_SURFEDGES]);
	Mod_LoadTextures (&header->lumps[LUMP_TEXTURES]);
	Mod_LoadLighting (&header->lumps[LUMP_LIGHTING]);
	Mod_LoadDeluxemap ();
	Mod_LoadPlanes (&header->lumps[LUMP_PLANES]);
	Mod_LoadTexinfo (&header->lumps[LUMP_TEXINFO]);
	Mod_LoadFaces (&header->lumps[LUMP_FACES], bsp2);
	if (mod_facelms)
		Con_DPrintf ("%s: BSPX lightmaps: %d faces scaled (LMSHIFT), %d on their own axes "
			     "(DECOUPLED_LM), %d fell back to their own\n",
			     mod->name, mod_lmshifted, mod_lmdecoupled, mod_lmfellback);
	Mod_LoadMarksurfaces (&header->lumps[LUMP_MARKSURFACES], bsp2);
	/* An external .vis replaces both the visdata AND the leaf array -- leaf
	 * visofs values index into the vis data, so patched vis against the BSP's
	 * own leafs is meaningless.  Try it BEFORE the embedded lumps rather than
	 * loading them and overwriting: the hunk has no free-in-the-middle, so
	 * loading first would strand the embedded copies for the map's lifetime.
	 *
	 * Only for the world model of the map the server is actually running: the
	 * format keys on map name, so a submodel or a precached-but-inactive map
	 * would match the wrong record.  Guarded on !bsp2 because the format's
	 * leaf records are dleaf_t and it has no way to say it carries dleaf2_t. */
	{
		qboolean	got_external = false;

		if (!bsp2 && external_vis.integer
		    && sv.modelname[0] && !q_strcasecmp (loadname, sv.name))
		{
			FILE	*fvis;

			Con_DPrintf ("trying to open external vis file\n");
			fvis = Mod_FindVisibilityExternal ();
			if (fvis)
			{
				int	mark = Hunk_LowMark ();

				loadmodel->leafs = NULL;
				loadmodel->numleafs = 0;
				Con_DPrintf ("found valid external .vis file for map\n");
				loadmodel->visdata = Mod_LoadVisibilityExternal (fvis);
				if (loadmodel->visdata)
					Mod_LoadLeafsExternal (fvis);
				fclose (fvis);

				if (loadmodel->visdata && loadmodel->leafs && loadmodel->numleafs)
					got_external = true;
				else
				{
					/* Half a patch is worse than none, so give the hunk
					 * back and fall through to the map's own lumps. */
					Hunk_FreeToLowMark (mark);
					Con_DPrintf ("External VIS data failed, using standard vis.\n");
				}
			}
		}

		if (!got_external)
		{
			Mod_LoadVisibility (&header->lumps[LUMP_VISIBILITY]);
			Mod_LoadLeafs (&header->lumps[LUMP_LEAFS], bsp2);
		}
	}

	/* Classify turb textures by liquid CONTENTS of the leaves that use
	 * them.  Lets R_LiquidAlpha disambiguate textures whose names alone
	 * are ambiguous across maps (e.g. *lowlight: opaque illusionary in
	 * Arena.bsp vs. translucent water in Keep.bsp).  uhexen2-8nvj. */
	Mod_ClassifyLiquidTextures (loadmodel);

	/* Heal liquid-to-liquid joins and pin liquid-to-wall rims once all
	 * faces are subdivided, before sharing them with the submodels. */
	GL_FinishTurbSurfaces (loadmodel);

	Mod_LoadNodes (&header->lumps[LUMP_NODES], bsp2);
	Mod_LoadClipnodes (&header->lumps[LUMP_CLIPNODES], bsp2);
	Mod_LoadEntities (&header->lumps[LUMP_ENTITIES]);
	Mod_LoadSubmodels (&header->lumps[LUMP_MODELS]);

	Mod_MakeHull0 ();

	mod->numframes = 2;		// regular and alternate animation

//
// set up the submodels (FIXME: this is confusing)
//
	for (i = 0; i < mod->numsubmodels; i++)
	{
		bm = &mod->submodels[i];

		if (!i && (unsigned)bm->headnode[0] >= (unsigned)mod->numnodes)
			Sys_Error ("%s: invalid world BSP root for %s", __thisfunc__, mod->name);
		mod->hulls[0].firstclipnode = bm->headnode[0];
		for (j = 1; j < MAX_MAP_HULLS; j++)
		{
			mod->hulls[j].firstclipnode = bm->headnode[j];
			mod->hulls[j].lastclipnode = mod->numclipnodes-1;
		}

		mod->firstmodelsurface = bm->firstface;
		mod->nummodelsurfaces = bm->numfaces;

		/* Cache "any sky surface" so Sky_ProcessEntities can skip
		 * the full submodel scan for the (typical) case of doors /
		 * platforms / decorative brushes that have no sky. */
		{
			int sj;
			mod->has_sky_surf = false;
			for (sj = 0; sj < bm->numfaces; sj++)
			{
				if (mod->surfaces[bm->firstface + sj].flags & SURF_DRAWSKY)
				{
					mod->has_sky_surf = true;
					break;
				}
			}
		}

		VectorCopy (bm->maxs, mod->maxs);
		VectorCopy (bm->mins, mod->mins);

		mod->radius = RadiusFromBounds (mod->mins, mod->maxs);

		mod->numleafs = bm->visleafs;

		if (i < mod->numsubmodels-1)
		{	// duplicate the basic information
			char	name[10];

			q_snprintf (name, sizeof(name), "*%i", i+1);
			loadmodel = Mod_FindName (name);
			*loadmodel = *mod;
			strcpy (loadmodel->name, name);
			/* The submodels are finished right here; nobody loads them
			 * again.  Mod_LoadModel only marks the model it was handed,
			 * and Mod_FindName just set these to NL_NEEDS_LOADED, so say
			 * so explicitly -- otherwise a later Mod_ForName("*1") tries
			 * to open a file called "*1" and returns NULL.  uhexen2-pc83. */
			loadmodel->needload = NL_PRESENT;
			mod = loadmodel;
		}
	}

	/* The directory points into the load buffer, which the caller frees. */
	memset (&mod_bspx, 0, sizeof(mod_bspx));
	memset (&mod_lmlumps, 0, sizeof(mod_lmlumps));
	mod_facelms = NULL;
}

/*
==============================================================================

ALIAS MODELS

==============================================================================
*/

aliashdr_t	*pheader;

stvert_t	stverts[MAXALIASVERTS];
mtriangle_t	triangles[MAXALIASTRIS];

// a pose is a single set of vertexes.  a frame may be
// an animating sequence of poses
trivertx_t	*poseverts[MAXALIASFRAMES];
static int		posenum;

byte		player_8bit_texels[MAX_PLAYER_CLASS][620*245];

static float	aliastransform[3][4];

static void R_AliasTransformVector (vec3_t in, vec3_t out)
{
	out[0] = DotProduct(in, aliastransform[0]) + aliastransform[0][3];
	out[1] = DotProduct(in, aliastransform[1]) + aliastransform[1][3];
	out[2] = DotProduct(in, aliastransform[2]) + aliastransform[2][3];
}

/*
=================
Mod_LoadAliasFrame
=================
*/
static void *Mod_LoadAliasFrame (void *pin, maliasframedesc_t *frame)
{
	trivertx_t	*pinframe;
	int		i, j;
	daliasframe_t	*pdaliasframe;
	vec3_t		in, out;

	pdaliasframe = (daliasframe_t *)pin;

	/* Both fields are char[16] and the file's need not hold a NUL:
	 * strcpy read on into the vertex data and wrote past frame->name. */
	memcpy (frame->name, pdaliasframe->name, sizeof(frame->name) - 1);
	frame->name[sizeof(frame->name) - 1] = '\0';
	frame->firstpose = posenum;
	frame->numposes = 1;

	for (i = 0; i < 3; i++)
	{
	// these are byte values, so we don't have to worry about
	// endianness
		frame->bboxmin.v[i] = pdaliasframe->bboxmin.v[i];
		frame->bboxmax.v[i] = pdaliasframe->bboxmax.v[i];
	}

	pinframe = (trivertx_t *)(pdaliasframe + 1);

	aliastransform[0][0] = pheader->scale[0];
	aliastransform[1][1] = pheader->scale[1];
	aliastransform[2][2] = pheader->scale[2];
	aliastransform[0][3] = pheader->scale_origin[0];
	aliastransform[1][3] = pheader->scale_origin[1];
	aliastransform[2][3] = pheader->scale_origin[2];

	for (j = 0; j < pheader->numverts; j++)
	{
		in[0] = pinframe[j].v[0];
		in[1] = pinframe[j].v[1];
		in[2] = pinframe[j].v[2];
		R_AliasTransformVector(in, out);
		for (i = 0; i < 3; i++)
		{
			if (aliasmins[i] > out[i])
				aliasmins[i] = out[i];
			if (aliasmaxs[i] < out[i])
				aliasmaxs[i] = out[i];
		}
	}
	if (posenum >= MAXALIASFRAMES)
		Sys_Error ("%s: too many poses", __thisfunc__);
	poseverts[posenum] = pinframe;
	posenum++;

	pinframe += pheader->numverts;

	return (void *)pinframe;
}


/*
=================
Mod_LoadAliasGroup
=================
*/
static void *Mod_LoadAliasGroup (void *pin,  maliasframedesc_t *frame)
{
	daliasgroup_t		*pingroup;
	int			i, j, k, numframes;
	daliasinterval_t	*pin_intervals;
	void			*ptemp;
	vec3_t			in, out;

	pingroup = (daliasgroup_t *)pin;

	numframes = LittleLong (pingroup->numframes);

	/* A negative count walked pin_intervals backwards into the
	 * previous frame's data; a huge one is bounded by the pose cap
	 * the loop below already enforces one pose at a time. */
	if (numframes < 1 || numframes > MAXALIASFRAMES - posenum)
		Sys_Error ("%s: Invalid # of group frames: %d", __thisfunc__, numframes);

	frame->firstpose = posenum;
	frame->numposes = numframes;

	for (i = 0; i < 3; i++)
	{
	// these are byte values, so we don't have to worry about endianness
		frame->bboxmin.v[i] = pingroup->bboxmin.v[i];
		frame->bboxmax.v[i] = pingroup->bboxmax.v[i];
	}

	pin_intervals = (daliasinterval_t *)(pingroup + 1);

	frame->interval = LittleFloat (pin_intervals->interval);

	pin_intervals += numframes;

	ptemp = (void *)pin_intervals;

	aliastransform[0][0] = pheader->scale[0];
	aliastransform[1][1] = pheader->scale[1];
	aliastransform[2][2] = pheader->scale[2];
	aliastransform[0][3] = pheader->scale_origin[0];
	aliastransform[1][3] = pheader->scale_origin[1];
	aliastransform[2][3] = pheader->scale_origin[2];

	for (i = 0; i < numframes; i++)
	{
		if (posenum >= MAXALIASFRAMES)
			Sys_Error ("%s: too many poses", __thisfunc__);
		poseverts[posenum] = (trivertx_t *)((daliasframe_t *)ptemp + 1);

		for (j = 0; j < pheader->numverts; j++)
		{
			in[0] = poseverts[posenum][j].v[0];
			in[1] = poseverts[posenum][j].v[1];
			in[2] = poseverts[posenum][j].v[2];
			R_AliasTransformVector(in, out);
			for (k = 0; k < 3; k++)
			{
				if (aliasmins[k] > out[k])
					aliasmins[k] = out[k];
				if (aliasmaxs[k] < out[k])
					aliasmaxs[k] = out[k];
			}
		}

		posenum++;

		ptemp = (trivertx_t *)((daliasframe_t *)ptemp + 1) + pheader->numverts;
	}

	return ptemp;
}

//=========================================================

/*
=================
Mod_FloodFillSkin

Fill background pixels so mipmapping doesn't have haloes - Ed
=================
*/

typedef struct
{
	short		x, y;
} floodfill_t;

// must be a power of 2
#define	FLOODFILL_FIFO_SIZE		0x1000
#define	FLOODFILL_FIFO_MASK		(FLOODFILL_FIFO_SIZE - 1)

#define FLOODFILL_STEP( off, dx, dy )				\
do {								\
	if (pos[(off)] == fillcolor)				\
	{							\
		pos[(off)] = 255;				\
		fifo[inpt].x = x + (dx), fifo[inpt].y = y + (dy); \
		inpt = (inpt + 1) & FLOODFILL_FIFO_MASK;	\
	}							\
	else if (pos[(off)] != 255)				\
		fdc = pos[(off)];				\
} while (0)

static void Mod_FloodFillSkin (byte *skin, int skinwidth, int skinheight, const unsigned int *pal)
{
	byte		fillcolor = *skin; // assume this is the pixel to fill
	floodfill_t	fifo[FLOODFILL_FIFO_SIZE];
	int			inpt = 0, outpt = 0;
	int			filledcolor = -1;
	int			i;

	if (filledcolor == -1)
	{
		filledcolor = 0;
		// attempt to find opaque black
		for (i = 0; i < 256; ++i)
		{
			if (pal[i] == (255 << 0)) // alpha 1.0
			{
				filledcolor = i;
				break;
			}
		}
	}

	// can't fill to filled color or to transparent color (used as visited marker)
	if ((fillcolor == filledcolor) || (fillcolor == 255))
	{
		//printf( "not filling skin from %d to %d\n", fillcolor, filledcolor );
		return;
	}

	/* A single-colour skin has no background edge to bleed into it.
	 * Filling it would erase the entire skin, including every colour
	 * of the Force Cube beam (stclrbm.mdl). */
	if (!memcmp (skin, skin + 1, (size_t)skinwidth * skinheight - 1))
		return;

	fifo[inpt].x = 0, fifo[inpt].y = 0;
	inpt = (inpt + 1) & FLOODFILL_FIFO_MASK;

	while (outpt != inpt)
	{
		int		x = fifo[outpt].x, y = fifo[outpt].y;
		int		fdc = filledcolor;
		byte	*pos = &skin[x + skinwidth * y];

		outpt = (outpt + 1) & FLOODFILL_FIFO_MASK;

		if (x > 0)
		{
			FLOODFILL_STEP( -1, -1, 0 );
		}
		if (x < skinwidth - 1)
		{
			FLOODFILL_STEP( 1, 1, 0 );
		}
		if (y > 0)
		{
			FLOODFILL_STEP( -skinwidth, 0, -1 );
		}
		if (y < skinheight - 1)
		{
			FLOODFILL_STEP( skinwidth, 0, 1 );
		}
		skin[x + skinwidth * y] = fdc;
	}
}

/*
===============
Mod_LoadFullbrightTexture

Keep emissive pixels from an indexed skin or brush texture, making the rest
transparent. Returns 0 if no fullbright pixels are found.
===============
*/
static GLuint Mod_LoadFullbrightTexture (const char *name, const byte *data, int width, int height, int flags)
{
	int	i, j, s;
	byte	*fbdata;
	int	first = flags & TEX_QUAKE_PALETTE ? 224 : vid.fullbright;
	int	end = flags & TEX_QUAKE_PALETTE ? 256 : 255;

	if (first < 1 || first > 255 || !(Mod_ActiveTextureSettings () & R_TEX_PENDING_FULLBRIGHTS))
		return 0;

	s = width * height;

	/* Quick scan: any fullbright pixels? */
	for (i = 0; i < s; i++)
	{
		if (data[i] >= first && data[i] < end)
			break;
	}

	if (i == s)
		return 0;

	j = Hunk_LowMark();
	if (flags & TEX_QUAKE_PALETTE)
	{
		/* Opaque Quake skins and walls use all 32 bright colors. Index
		 * 255 is a color here, so it cannot double as the mask key.
		 * The rest is opaque black, not transparent: GL_Upload32 floods
		 * every alpha-0 texel of an RGBA upload with its nearest opaque
		 * colour, and the world shaders add the mask's rgb without
		 * reading alpha, so a transparent rest lit a whole Quake brush
		 * face in its fullbright colour (the red b_explob, #1167).
		 * Black adds nothing to the world, nor to the alias pass's
		 * GL_ONE, GL_ONE blend. */
		unsigned int *rgba = (unsigned int *)Hunk_AllocName (s * sizeof(*rgba), "fb_skin");
		for (i = 0; i < s; i++)
			rgba[i] = data[i] >= first ? (gl_quakepalette[data[i]] | MASK_a) : MASK_a;
		i = GL_LoadTexture (name, (byte *)rgba, width, height, TEX_MIPMAP | TEX_ALPHA | TEX_RGBA | flags);
		Hunk_FreeToLowMark(j);
		return i;
	}

	/* Hexen II reserves index 255 for transparency. */
	fbdata = (byte *) Hunk_AllocName(s, "fb_skin");
	for (i = 0; i < s; i++)
	{
		if (data[i] >= first && data[i] < 255)
			fbdata[i] = data[i];
		else
			fbdata[i] = 255;	/* transparent */
	}

	i = GL_LoadTexture (name, fbdata, width, height, TEX_MIPMAP | TEX_ALPHA | flags);
	Hunk_FreeToLowMark(j);
	return i;
}

/*
===============
Mod_ReplacementIsFullyOpaque

Does this replacement say anything at all about the model's transparency?

"Anything" is deliberately weak: a single texel below 255.  A pack that shipped
a fully opaque skin for a model the author flagged EF_TRANSPARENT has expressed
nothing, and rebuilding its alpha from the palette gives it back the
translucency the format could not carry.  A pack that shipped so much as one
partial texel has made a choice, and we must not overwrite it.

Deliberately NOT IMG_ReplacementHasSoftAlpha, which asks a different and much
stricter question -- at least a tenth of the image partial AND at most a
twentieth opaque -- because it exists to decide whether a whole EF_HOLEY skin
is a translucency ramp rather than a cutout.  A spellbook whose cover is
translucent on an otherwise opaque skin fails that test, and so would a pack
that put real alpha on a third of its texels; using it here would clobber
exactly the authors we are trying to respect.  uhexen2-5dit
===============
*/
static qboolean Mod_ReplacementIsFullyOpaque (const imgreplace_t *r)
{
	int	i, n;

	if (!r || !r->rgba)
		return false;		/* nothing we can inspect or rewrite */
	if (!r->has_alpha)
		return true;		/* no alpha channel at all: says nothing */

	n = r->width * r->height;
	if (n <= 0)
		return false;

	for (i = 0; i < n; i++)
	{
		if (r->rgba[i*4 + 3] != 255)
			return false;
	}
	return true;
}


/*
===============
Mod_RestoreIndexAlpha

Hexen II does not store an alias model's translucency in its skin COLOURS, it
stores it in the palette INDEX of every texel, and GL_Upload8 turns that index
into alpha: 0 is a hole, an odd index uses model opacity, everything else is
solid, and EF_SPECIAL_TRANS reads a ramp out of ColorPercent[].  An RGBA
replacement has no indices left, so the external branch of Mod_LoadAllSkins
carries only EF_HOLEY across and the other two modes are dropped: those models
draw fully opaque once a replacement pack is installed.  That is the
Necromancer spellbook's cover drawing as a black slab across the open page and
its hand glow as solid magenta, both confirmed texel by texel from
capture_black_page_rectangle_purple_hand.rdc.

Rebuild the alpha channel from the embedded skin the replacement displaced and
keep the replacement's colour.  The index map is point-sampled even against a
larger replacement: alpha here is a per-texel classification, not a continuous
signal, and filtering between "solid" and "hole" would invent a translucency
the model never had.  EF_SPECIAL_TRANS's vanilla RGB substitution is
deliberately NOT reapplied -- the replacement's colour is the whole reason a
pack is installed; only the translucency it could not express is restored.

Returns false, having freed *rep, when the mode cannot be honoured: a
block-compressed container's payload goes to the driver untouched, so there are
no texels to rewrite.  The caller falls back to the embedded skin, because a
correct low-res flame beats an opaque high-res one.

Originally uhexen2-93a8 / 6ac3f19c7, which applied this to every replacement
and so changed 82 models on a data1+portals+sot install.  It was then lost off
master as collateral in 3b98a4d4f (see uhexen2-7ujj -- a revert whose message
claims to be about the chase camera).  Re-landed here behind
Mod_ReplacementIsFullyOpaque, which is what bounds the blast radius: only a
pack that expressed nothing gets rewritten.  uhexen2-5dit
===============
*/
/*
===============
Mod_LegacySpecialTransAlpha

r6303 -- and every engine before uhexen2-3z3e -- drew EF_SPECIAL_TRANS with a
REVERSED blend func:

    glBlendFunc_fp (GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA);   r6303 gl_rmain.c:963

The source factor is then (1 - srcAlpha), so for those engines a replacement
skin's alpha meant TRANSPARENCY: 0 drew opaque, 255 drew invisible.  uhexen2-3z3e
moved to the ordinary func so alpha means OPACITY, which is what every exporter
writes and the only thing weighted-blended OIT can composite -- OIT has no blend
func to reverse, so the old convention could not survive it.

The destination is right.  The migration was silent, and it inverted every
EF_SPECIAL_TRANS replacement skin authored against the old behaviour.  That is
BloodShot's sword: his file is alpha 0 across 94.5% of the model's UV coverage,
which r6303 drew solid and current master draws away to nothing.  Confirmed by
complementing his channel and changing nothing else, which restores the model
exactly.  uhexen2-4y6w

Complement at load so the rest of the pipeline sees opacity and needs no further
special case.  Note this runs BEFORE Mod_ReplacementIsFullyOpaque, so the guard
and any rebuild downstream reason about a channel that already means what they
assume it means.

ON BY DEFAULT, because every EF_SPECIAL_TRANS replacement skin measured on a
retail data1 + SoT install is authored to the legacy convention, and none to the
current one.  Storm over Thyrion is the case that decides it: ray1.mdl (12 skins)
and ray2.mdl (2) carry alpha ~236-246 where the art is BLACK and ~91-143 where it
is BRIGHT, which is a transparency, and on current master they therefore draw a
near-opaque black quad with the light shaft faint inside it.  The same pack's
ray3.mdl is EF_TRANSPARENT and is authored the other way round -- alpha 6 where
dark, 86 where bright, an opacity -- and this function does not touch it.  One
author, one era, each flag matched to the blend func it had in r6303.

3z3e is recent, so content authored against the current convention is the case
that barely exists yet; the installed base predates it.  A pack that does want
opacity semantics sets this to 0.

Deliberately still a switch rather than a heuristic.  Nothing in an individual
file distinguishes the two readings -- an all-zero channel is "fully opaque"
under one and "fully invisible" under the other -- and this bead's own strongest
finding is that such intent is not recoverable from the data.  The dark-vs-bright
correlation above is evidence about a corpus, not a per-file test worth wiring
into the loader.

Skipped for a file that carries no alpha at all.  A 24-bit replacement has none;
IMG_LoadTGA fills it with 255, and complementing that would turn a file that
expressed nothing into a wholly invisible model.
===============
*/
static void Mod_LegacySpecialTransAlpha (imgreplace_t *rep, int mdl_flags)
{
	int	i, n;

	if (!(Mod_ActiveTextureSettings () & R_TEX_PENDING_LEGACY_ALPHA))
		return;
	if (!(mdl_flags & EF_SPECIAL_TRANS))
		return;
	/* blocks: a block-compressed payload goes to the driver untouched, so
	 * there are no texels here to complement. */
	if (!rep || !rep->rgba || rep->blocks || !rep->has_alpha)
		return;

	n = rep->width * rep->height;
	for (i = 0; i < n; i++)
		rep->rgba[i*4 + 3] = (byte)(255 - rep->rgba[i*4 + 3]);
}


/*
===============
Mod_SkinIsHole

Is this skin texel index 0 -- a hole -- with strictly isolated specks removed?

The cutout is point-sampled from a low-res index map onto a replacement that
is typically a 4x upscale, so ONE stray texel in the original becomes a 4x4
block in the result.  models/vorpshok.mdl is the case that matters: its
300x139 skin carries 1014 strictly isolated texels, which at 4x paint about
16k texels of black confetti around the Vorpal shockwave and pinhole the
lightning.  The other affected skins are nearly clean (vorpswip 0, axblade 0,
xhair 1), so this is one noisy piece of source art rather than a systemic
flaw, but it is the noisiest of the six and it is the one on screen.

STRICTLY isolated -- every in-bounds neighbour disagrees -- and not a 3x3
majority, which was the first thing tried and is wrong here.  A majority
filter erases any one-texel-wide feature, and these skins are lightning: a
lone filament has 8 disagreeing neighbours in a 3x3 window and would vanish.
Requiring ALL FOUR orthogonal neighbours to disagree cannot erase a connected
feature, because any texel with a like neighbour is left alone.

Out-of-bounds neighbours are skipped rather than counted as disagreeing, or a
corner texel with only two real neighbours could be called isolated on the
strength of the two that do not exist.  uhexen2-4y6w
===============
*/
static qboolean Mod_SkinIsHole (const byte *skin, int skinw, int skinh,
				int sx, int sy)
{
	static const int	nx[4] = {  1, -1,  0,  0 };
	static const int	ny[4] = {  0,  0,  1, -1 };
	qboolean	me = (skin[(size_t)sy * skinw + sx] == 0);
	int		i, seen = 0, agree = 0;

	for (i = 0; i < 4; i++)
	{
		int	ax = sx + nx[i], ay = sy + ny[i];

		if (ax < 0 || ay < 0 || ax >= skinw || ay >= skinh)
			continue;
		seen++;
		if ((skin[(size_t)ay * skinw + ax] == 0) == me)
			agree++;
	}

	if (seen > 0 && agree == 0)
		return !me;	/* a speck: flip it into its surroundings */
	return me;
}


static qboolean Mod_RestoreIndexAlpha (imgreplace_t *rep, const byte *skin,
				       int skinw, int skinh, const qmodel_t *mod)
{
	int	x, y, wateralpha, mode;
	int	mdl_flags = mod->flags;

	/* Mirrors the tex_mode chain in Mod_LoadAllSkins, so a model carrying
	 * two bits resolves to the same mode on both paths.  EF_HOLEY needs
	 * nothing from us: the replacement branch already passes TEX_HOLEY
	 * down and the file's own alpha is the cutout. */
	if (mdl_flags & EF_TRANSPARENT)
		mode = EF_TRANSPARENT;
	else if (mdl_flags & EF_HOLEY)
		return true;
	else if (mdl_flags & EF_SPECIAL_TRANS)
		mode = EF_SPECIAL_TRANS;
	else
		return true;

	if (!rep->rgba || rep->blocks || skinw < 1 || skinh < 1
	    || rep->width < 1 || rep->height < 1)
	{
		IMG_FreeReplacement (rep);
		return false;
	}

	wateralpha = GL_WaterAlphaByte ();

	for (y = 0; y < rep->height; y++)
	{
		int		sy  = y * skinh / rep->height;
		const byte	*row = skin + (size_t)sy * skinw;
		byte		*dst = rep->rgba + (size_t)y * rep->width * 4 + 3;

		for (x = 0; x < rep->width; x++, dst += 4)
		{
			int	sx = x * skinw / rep->width;
			int	p  = row[sx];

			if (mode == EF_TRANSPARENT)
				/* Despeckled hole test rather than a bare
				 * p == 0: see Mod_SkinIsHole.  The wateralpha
				 * arm is NOT despeckled -- that is a per-texel
				 * translucency classification, not a cutout,
				 * and smoothing it would invent a translucency
				 * the model never had. */
				*dst = Mod_SkinIsHole (skin, skinw, skinh, sx, sy) ? 0
				     : (p & 1) ? (byte)wateralpha : 255;
			else
				/* Complemented, because alpha means OPACITY
				 * since uhexen2-3z3e -- ColorPercent is a
				 * transparency and the 8-bit upload now stores
				 * 255 - it.  Writing the raw value here would
				 * hand the blender the inverse. */
				*dst = (byte)(255 - (ColorPercent[p & 15] & 0xff));
		}
	}

	rep->has_alpha = true;

	/* Which models the reconstruction is actually holding up is the whole
	 * question on uhexen2-4y6w, and it is not answerable by looking at a
	 * frame: the affected models are transient weapon effects.  Name them
	 * as they load so a developer-mode run produces the list directly. */
	Con_DPrintf ("Mod_RestoreIndexAlpha: %s (%s, %dx%d <- skin %dx%d)\n",
		     mod->name,
		     (mode == EF_TRANSPARENT) ? "EF_TRANSPARENT" : "EF_SPECIAL_TRANS",
		     rep->width, rep->height, skinw, skinh);

	return true;
}

/* Translation can be requested before anything draws the player. Keep the
 * indexed pixels available at precache, even when the upload is deferred. */
static byte *Mod_PlayerSkin (const char *name, int size)
{
	static const char *const models[] = {
		"models/paladin.mdl", "models/crusader.mdl", "models/necro.mdl",
		"models/assassin.mdl", "models/succubus.mdl",
#if defined(H2W)
		"models/hank.mdl",
#endif
	};
	size_t i;

	for (i = 0; i < sizeof(models) / sizeof(models[0]); i++)
	{
		if (strcmp (models[i], name))
			continue;
		if (size > (int)sizeof(player_8bit_texels[0]))
			Sys_Error ("Player skin too large");
		return player_8bit_texels[i];
	}
	return NULL;
}

/* Single skins and group members differ only in naming and slot selection. */
static void Mod_UploadAliasSkin (qmodel_t *mod, aliashdr_t *hdr, int i, int slot,
				 const char *name, byte *pixels, int tex_mode)
{
	imgreplace_t	rep;
	qboolean	have_rep;
	char		fbname[MAX_QPATH];
	int		w = hdr->skinwidth, h = hdr->skinheight;

	q_snprintf (fbname, sizeof(fbname), "%s_fb", name);
	have_rep = IMG_LoadReplacement (name, NULL, !(mod->flags & EF_HOLEY), &rep);
	if (have_rep)
	{
		Mod_LegacySpecialTransAlpha (&rep, mod->flags);
		/* Never overwrite even partially authored transparency. */
		if (r_replacement_restore_alpha.integer &&
		    (mod->flags & (EF_TRANSPARENT | EF_SPECIAL_TRANS)) &&
		    Mod_ReplacementIsFullyOpaque (&rep))
			have_rep = Mod_RestoreIndexAlpha (&rep, pixels, w, h, mod);
	}

	if (have_rep)
	{
		int flags = TEX_MIPMAP;
		if (mod->flags & EF_HOLEY)
		{
			/* TEX_HOLEY binarizes alpha; keep authored ramps intact. */
			flags |= TEX_ALPHA;
			if (IMG_ReplacementHasSoftAlpha (&rep))
				mod->skin_soft_alpha = true;
			else
				flags |= TEX_HOLEY;
		}
		mod->skin_replaced = true;
		hdr->gl_texturenum[i][slot] = GL_LoadReplacement (name, &rep, flags);
		IMG_FreeReplacement (&rep);

		/* The palette fullbrights are gone. Only a sidecar can glow. */
		hdr->gl_fb_texturenum[i][slot] = 0;
		if ((Mod_ActiveTextureSettings () & R_TEX_PENDING_FULLBRIGHTS) &&
		    IMG_LoadReplacementGlow (name, NULL, &rep))
		{
			hdr->gl_fb_texturenum[i][slot] =
				GL_LoadReplacement (fbname, &rep, TEX_MIPMAP | TEX_ALPHA);
			IMG_FreeReplacement (&rep);
		}
	}
	else
	{
		hdr->gl_texturenum[i][slot] = GL_LoadTexture (name, pixels, w, h, tex_mode);
		hdr->gl_fb_texturenum[i][slot] = Mod_LoadFullbrightTexture (fbname, pixels, w, h, tex_mode);
	}
	/* An embedded diffuse can still have material maps. */
	Mod_LoadMaterialMaps (name, NULL, &hdr->gl_norm_texturenum[i][slot],
			      &hdr->gl_gloss_texturenum[i][slot], &hdr->gl_orm[i][slot]);
	hdr->gl_reflect_texturenum[i][slot] = Mod_LoadReflectMap (name);	/* #31 */
	if (hdr->gl_reflect_texturenum[i][slot])
		mod->envmap_skin = true;
}

static daliasskintype_t *Mod_LoadAllSkins (qmodel_t *mod, aliashdr_t *hdr,
					    daliasskintype_t *start, qboolean defer)
{
	int		i, j, count, size;
	/* Deferred uploads can run long after loadmodel has changed. */
	int		palette = Mod_UsesQuakePalette (mod) ? TEX_QUAKE_PALETTE : 0;
	int		tex_mode = TEX_DEFAULT | TEX_MIPMAP | palette;
	char		base[MAX_QPATH], name[MAX_QPATH], *dot;
	byte		*player = NULL;
	daliasskintype_t *type = start;

	if (hdr->numskins < 1 || hdr->numskins > MAX_SKINS)
		Sys_Error ("%s: Invalid # of skins: %d", __thisfunc__, hdr->numskins);
	if (hdr->skinheight <= 0 || hdr->skinwidth <= 0 ||
	    hdr->skinwidth > INT_MAX / hdr->skinheight)
		Sys_Error ("model %s has invalid skin dimensions", mod->name);
	size = hdr->skinwidth * hdr->skinheight;
	if (!mod->pending_skins)
		player = Mod_PlayerSkin (mod->name, size);
	if (!defer)
	{
		mod->skin_soft_alpha = mod->skin_replaced = false;
		mod->envmap_skin = false;
		q_strlcpy (base, mod->name, sizeof(base));
		dot = strrchr (base, '.');
		if (dot)
			*dot = '\0';
		if (mod->flags & EF_TRANSPARENT)
			tex_mode |= TEX_TRANSPARENT;
		else if (mod->flags & EF_HOLEY)
			tex_mode |= TEX_ALPHA | TEX_HOLEY;
		else if (mod->flags & EF_SPECIAL_TRANS)
			tex_mode |= TEX_SPECIAL_TRANS;
	}

	for (i = 0; i < hdr->numskins; i++)
	{
		qboolean group = LittleLong (type->type) != ALIAS_SKIN_SINGLE;
		byte *pixels = (byte *)(type + 1);
		count = 1;
		if (group)
		{
			daliasskingroup_t *g = (daliasskingroup_t *)pixels;
			count = LittleLong (g->numskins);
			if (count < 1)
				Sys_Error ("%s: Invalid # of group skins: %d", __thisfunc__, count);
			pixels = (byte *)((daliasskininterval_t *)(g + 1) + count);
		}
		for (j = 0; j < count; j++, pixels += size)
		{
			/* Pending records have already been prepared. Flood-fill
			 * each member's own pixels exactly once (#154, #202). */
			if (!mod->pending_skins)
			{
				Mod_FloodFillSkin (pixels, hdr->skinwidth, hdr->skinheight,
						   palette ? gl_quakepalette : d_8to24table);
				if (!group && player)
					memcpy (player, pixels, size);
			}
			if (defer)
				continue;
			if (group)
				q_snprintf (name, sizeof(name), "%s_%i_%i", mod->name, i, j);
			else
				q_snprintf (name, sizeof(name), "%s_%i", base, i);
			Mod_UploadAliasSkin (mod, hdr, i, j & 3, name, pixels, tex_mode);
		}
		type = (daliasskintype_t *)pixels;
		if (!defer)
		{
			for (; j < 4; j++)
			{
				hdr->gl_texturenum[i][j] = hdr->gl_texturenum[i][j - count];
				hdr->gl_fb_texturenum[i][j] = hdr->gl_fb_texturenum[i][j - count];
				hdr->gl_norm_texturenum[i][j] = hdr->gl_norm_texturenum[i][j - count];
				hdr->gl_gloss_texturenum[i][j] = hdr->gl_gloss_texturenum[i][j - count];
				hdr->gl_orm[i][j] = hdr->gl_orm[i][j - count];
				hdr->gl_reflect_texturenum[i][j] = hdr->gl_reflect_texturenum[i][j - count];
			}
		}
	}

	if (defer && !mod->pending_skins)
	{
		/* Keep only the indexed section, not the model file. Neither a
		 * temp-hunk pointer nor a cache pointer survives texture uploads. */
		size_t bytes = (byte *)type - (byte *)start;
		mod->pending_skins = (daliasskintype_t *)malloc (bytes);
		if (!mod->pending_skins)
			Sys_Error ("%s: out of memory for %s", __thisfunc__, mod->name);
		memcpy (mod->pending_skins, start, bytes);
	}
	return type;
}

static daliasskintype_t *Mod_PrepareAliasSkins (qmodel_t *mod, daliasskintype_t *skins)
{
	return Mod_LoadAllSkins (mod, pheader, skins, mod->pending_skins || Mod_StreamAliasSkins ());
}

/* GL uploads grow the low hunk and can move or evict a cached MDL. Build
 * the texture slots off-cache and reacquire the header before writing them
 * back. Only a draw needs the geometry back immediately after eviction. */
static aliashdr_t *Mod_UpdateAliasSkins (qmodel_t *mod, const aliashdr_t *hdr,
					 daliasskintype_t *skins)
{
	aliashdr_t	work, *live;

	work.numskins = hdr->numskins;
	work.skinwidth = hdr->skinwidth;
	work.skinheight = hdr->skinheight;
	Mod_LoadAllSkins (mod, &work, skins, false);
	if (mod->pending_skins)
	{
		live = (aliashdr_t *)Mod_Extradata (mod);
		Mod_FreePendingSkins (mod);
	}
	else
		live = (aliashdr_t *)Cache_Check (&mod->cache);
	if (live)
	{
		int n = work.numskins;
		memcpy (live->gl_texturenum, work.gl_texturenum, n * sizeof(work.gl_texturenum[0]));
		memcpy (live->gl_fb_texturenum, work.gl_fb_texturenum, n * sizeof(work.gl_fb_texturenum[0]));
		memcpy (live->gl_norm_texturenum, work.gl_norm_texturenum, n * sizeof(work.gl_norm_texturenum[0]));
		memcpy (live->gl_gloss_texturenum, work.gl_gloss_texturenum, n * sizeof(work.gl_gloss_texturenum[0]));
		memcpy (live->gl_orm, work.gl_orm, n * sizeof(work.gl_orm[0]));
		memcpy (live->gl_reflect_texturenum, work.gl_reflect_texturenum, n * sizeof(work.gl_reflect_texturenum[0]));
	}
	return live;
}

/* Geometry-only users (translation, attachments, debug overlays) must not
 * demand textures. Both actual draw paths call this after culling. */
aliashdr_t *Mod_AliasForDraw (qmodel_t *mod)
{
	aliashdr_t *hdr = (aliashdr_t *)Mod_Extradata (mod);

	if (mod->cache_is_hunk)
	{
		Mod_EnsureMeshSkin (hdr, mod->name);
		if (hdr->gl_reflect_texturenum[0][0])
			mod->envmap_skin = true;	/* #31 */
	}
	else if (mod->pending_skins)
		hdr = Mod_UpdateAliasSkins (mod, hdr, mod->pending_skins);
	return hdr;
}

/* Re-read the model file and re-upload alias skins with current mod->flags.
 * Called from PF_pimpmodel when EF_HOLEY is newly added to a model that was
 * originally uploaded without it, and from Mod_WaterAlphaChanged when the
 * alpha baked into an EF_TRANSPARENT skin moves (#124).  TexMgr detects the TEX_HOLEY flag
 * mismatch on the existing gltexture_t and re-uploads with correct alpha. */
void Mod_ReuploadAliasSkins (qmodel_t *mod)
{
	daliasskintype_t *skins;
	aliashdr_t	*live;
	byte		*buf = NULL;
	int		mod_type;
	int		want_flags;
	aliashdr_t	*saved_pheader;
	qmodel_t	*saved_loadmodel;

	if (!mod || mod->type != mod_alias)
		return;
	/* An MD5/MD3 substitute lives on the hunk with an aliashdr_t of its own
	 * (one skin, no skinwidth): running the .mdl's skins over it replaces
	 * the material it picked with a 0x0 upload. Its external skin does
	 * not bake the MDL flags. Pending skins will use the current flags
	 * and water alpha on demand. */
	if (mod->cache_is_hunk || mod->pending_skins)
		return;

	saved_pheader = pheader;
	saved_loadmodel = loadmodel;

	/* Mod_Extradata() reloads the model when the cache entry has been
	 * evicted, and Mod_LoadAliasModel() overwrites mod->flags from the MDL
	 * header on that path -- which would drop the EF_HOLEY the caller just
	 * granted and make the re-upload below a no-op.  Carry the caller's
	 * flags across and put them back. */
	want_flags = mod->flags;
	live = (aliashdr_t *)Mod_Extradata(mod);
	mod->flags = want_flags;
	if (mod->cache_is_hunk || mod->pending_skins)
		goto restore;

	/* The source must also stay put during GL's hunk allocations. */
	buf = FS_LoadMallocFile(mod->name, NULL);
	if (!buf)
	{
		Con_Printf("Mod_ReuploadAliasSkins: couldn't reload %s\n", mod->name);
		goto restore;
	}

	mod_type = buf[0] | (buf[1] << 8) | (buf[2] << 16) | (buf[3] << 24);

	if (mod_type == IDPOLYHEADER)
		skins = (daliasskintype_t *)((mdl_t *)buf + 1);
	else if (mod_type == RAPOLYHEADER)
		skins = (daliasskintype_t *)((newmdl_t *)buf + 1);
	else
	{
		Con_Printf("Mod_ReuploadAliasSkins: %s is not an alias file\n", mod->name);
		goto restore;
	}

	Con_DPrintf ("Mod_ReuploadAliasSkins: %s, %d skin(s), flags 0x%x\n",
		     mod->name, live->numskins, mod->flags);
	Mod_UpdateAliasSkins (mod, live, skins);

restore:
	free (buf);
	pheader = saved_pheader;
	loadmodel = saved_loadmodel;
}

/*
=================
Mod_WaterAlphaChanged -- r_model_alpha and r_wateralpha callback

GL_Upload8 and Mod_RestoreIndexAlpha bake model opacity into odd palette
indices. Only follow water changes while the model override is off.

Re-upload the skins of every EF_TRANSPARENT alias model that is loaded now.
The texture cache keys an indexed TEX_TRANSPARENT skin on the baked byte too
(gltexture_t.wateralpha), and a rebuilt replacement's rgba changes with it, so
both kinds miss the cache and go up again; everything else hits it and stays.
A model whose cache has been evicted is left alone rather than reloaded for
this: its next load goes through the same cache test and picks up the value
current then.

EF_TRANSPARENT is the whole set.  It wins the tex_mode chain in
Mod_LoadAllSkins and in Mod_RestoreIndexAlpha, and nothing else bakes the cvar.

The callback only notes the time; Mod_WaterAlphaFrame does the work once the
value has held still for WATERALPHA_SETTLE.  The Rendering menu's slider moves
the cvar 0.05 a key press, so a drag is a burst of a dozen sets, and each pass
re-reads every affected .mdl and re-decodes its replacement, glow, normal and
gloss images: nothing for retail skins, a visible hitch per step for a pack of
2K PNGs.  A burst now costs one pass, a quarter second after it ends.
=================
*/
#define WATERALPHA_SETTLE	0.25	/* seconds */

static double	wateralpha_changed = -1;	/* realtime of a change not yet applied */

void Mod_WaterAlphaChanged (cvar_t *var)
{
	if (var == &r_wateralpha && r_model_alpha.value >= 0)
		return;

	/* Fires for config.cfg before anything is loaded. */
	if (!host_initialized)
		return;
	wateralpha_changed = realtime;
}

/* Called once a frame from R_RenderView. */
void Mod_WaterAlphaFrame (void)
{
	static int	applied = -1;	/* byte the loaded skins were baked with */
	int		i, now, count = 0;
	qmodel_t	*mod;

	if (wateralpha_changed < 0 || realtime - wateralpha_changed < WATERALPHA_SETTLE)
		return;
	wateralpha_changed = -1;

	/* A burst that ended where it started, or a set that leaves the clamped
	 * byte where it was, has nothing to re-upload. */
	now = GL_WaterAlphaByte ();
	if (now == applied)
		return;
	applied = now;

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (mod->type != mod_alias || !mod->name[0])
			continue;
		if (!(mod->flags & EF_TRANSPARENT))
			continue;
		if (mod->needload != NL_PRESENT)
			continue;
		/* An MD5/MD3 substitute owns no engine skins (see
		 * Mod_ReuploadAliasSkins), and an evicted model bakes the
		 * current value when it next loads. */
		if (mod->cache_is_hunk || !Cache_Check (&mod->cache))
			continue;
		Mod_ReuploadAliasSkins (mod);
		count++;
	}

	Con_DPrintf ("Model opacity: re-uploaded %d EF_TRANSPARENT model(s) at alpha %d\n",
		     count, now);
}

//=========================================================================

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

/*
=================
Mod_ComputeFlipbookRatio  uhexen2-f807

Compute the worst-case (per-vertex peak displacement) / (bbox diagonal)
ratio across every pose pair R_AliasResolveLerp actually blends:

  - intra-multi-pose-group adjacent pairs, including the wrap from the
    last pose in the group back to the first (the group cycles)
  - adjacent single-pose-frame pairs (consecutive frames are the typical
    walk/idle/death tick targets the QC steps through)

A flipbook (flames, torches, waterfalls, explosions whose 'frames' are
unrelated geometry sheets) has pose deltas comparable to the model's
own size, so the ratio approaches 1.0.  Real deforming animations
(walk, swing, breathe) have small per-tick deltas, so the ratio is
small.  The worst is stored on mod->flipbook_max_ratio (for `modellist`), and
every measured pair on mod->lerp_next / lerp_ratio, which R_AliasResolveLerp
reads against the threshold cvar -- so the cvar still tunes at runtime without
re-reading pose data, and a model loses blending only on the pairs that are
too far apart rather than everywhere (GitHub #94).

Callers must invoke this BEFORE Hunk_FreeToLowMark in the load path,
while the poseverts[] global still points into the working buffer.
=================
*/
/*
=================
Mod_FramesAreSequential  uhexen2-aqm0

True if `b' is the next frame of the same animation as `a' -- same stem, and a
trailing number one higher.  Hexen II frame names are <stem><number>
("pain13", "pain14", "deathA22", "draw1"), and the QC steps self.frame through
one such run at a time.

Mod_ComputeFlipbookRatio needs this because the frames of every animation a
model has sit end-to-end in one array, so "frame f and frame f+1" silently
includes the seam between the last frame of one animation and the first of the
next -- poses that are never blended into each other at runtime and that differ
about as much as two unrelated models would.
=================
*/
static qboolean Mod_FramesAreSequential (const char *a, const char *b)
{
	size_t	na, nb;

	if (!a || !b || !*a || !*b)
		return false;

	na = strlen(a);
	nb = strlen(b);
	while (na > 0 && a[na-1] >= '0' && a[na-1] <= '9') na--;
	while (nb > 0 && b[nb-1] >= '0' && b[nb-1] <= '9') nb--;

	/* No trailing number on either side means it isn't part of a run. */
	if (na == strlen(a) || nb == strlen(b))
		return false;

	if (na != nb || strncmp(a, b, na))
		return false;		/* different animation */

	return (atoi(b + nb) == atoi(a + na) + 1);
}

/* No measured pairs: nothing snaps by the heuristic.  GitHub #94. */
static void Mod_ClearLerpPairs (qmodel_t *mod)
{
	int	i;

	mod->flipbook_max_ratio = 0.0f;
	mod->lerp_states_only = false;
	for (i = 0; i < MAXALIASFRAMES; i++)
	{
		mod->lerp_next[i] = -1;
		mod->lerp_ratio[i] = 0;
	}
}

/*
=================
Mod_ComputeAliasTriSize

Pose 0's median longest triangle edge and flatness (MdlWarp_Measure), stored
on mod->alias_warp.  R_AliasWarp reads it to keep r_softemu_mdl_warp's affine
mapping off scenery planes built as models; mdl_warp_math.h has the rule and
the measurements behind its thresholds.

Like Mod_ComputeFlipbookRatio, call it BEFORE Hunk_FreeToLowMark, while
poseverts[] and triangles[] still hold this model.
=================
*/
static void Mod_ComputeAliasTriSize (qmodel_t *mod, const aliashdr_t *hdr)
{
	extern trivertx_t *poseverts[];
	static float	scratch[MAXALIASTRIS];

	mod->alias_warp.size = 0.0f;
	mod->alias_warp.flat = 1.0f;
	if (!hdr || hdr->numposes < 1 || !poseverts[0])
		return;

	mod->alias_warp = MdlWarp_Measure (
		(const unsigned char *)poseverts[0]->v, sizeof(trivertx_t), hdr->numverts,
		(const unsigned char *)triangles[0].vertindex, sizeof(mtriangle_t),
		hdr->numtris < MAXALIASTRIS ? hdr->numtris : MAXALIASTRIS,
		hdr->scale, hdr->scale_origin, scratch);
}

static void Mod_ComputeFlipbookRatio (qmodel_t *mod, aliashdr_t *hdr)
{
	extern trivertx_t *poseverts[];
	int   f, i, v, numverts;
	int   pass, measured = 0;
	qboolean states_only = false;
	float max_ratio = 0.0f;
	float bbox_diag, dx, dy, dz;
	float sx, sy, sz;

	if (!mod)
		return;
	Mod_ClearLerpPairs (mod);

	if (mod->type != mod_alias || !hdr)
		return;
	if (hdr->numposes < 2 || hdr->numverts < 1)
		return;

	dx = mod->maxs[0] - mod->mins[0];
	dy = mod->maxs[1] - mod->mins[1];
	dz = mod->maxs[2] - mod->mins[2];
	bbox_diag = sqrtf (dx*dx + dy*dy + dz*dz);
	if (bbox_diag < 1.0f)	/* degenerate; ratio would be meaningless */
		return;

	sx = hdr->scale[0];
	sy = hdr->scale[1];
	sz = hdr->scale[2];
	numverts = hdr->numverts;

	/* Pass 0 measures only pose pairs the QC can actually blend.  Pass 1
	 * repeats without the sequential-name requirement, and runs ONLY when
	 * pass 0 found nothing at all to measure.
	 *
	 * A model with animations always yields something in pass 0: any run
	 * of two or more <stem><number> frames is a sequential pair.  Zero
	 * measurable pairs therefore means the model has no animation runs --
	 * every frame is a standalone state, and adjacent standalone states
	 * are exactly what a flipbook is.  Skipping them left such models
	 * reporting a ratio of 0.0, indistinguishable from "measured, and
	 * perfectly smooth", so they silently gained interpolation they had
	 * never had: models/barrel.mdl is ['resting1', 'onside1'], an upright
	 * barrel and a knocked-over one, and scores 0.469 across that pair --
	 * blending it morphs the barrel as it tips.  SoT's
	 * stalactite_ice2.mdl (['frame01', 'Key 2'], 0.659) is the same shape.
	 * uhexen2-aqm0 */
	for (pass = 0; pass < 2; pass++)
	{
		if (pass == 1 && measured > 0)
			break;
		if (pass == 1)
			states_only = true;	/* pass 0 found no animation runs */

		for (f = 0; f < hdr->numframes; f++)
		{
			int first = hdr->frames[f].firstpose;
			int n     = hdr->frames[f].numposes;
			int pairs;

			if (n > 1)
			{
				/* Multi-pose group: pose K -> K+1, with wrap. */
				pairs = n;
			}
			else if (f + 1 < hdr->numframes &&
				 hdr->frames[f+1].numposes == 1 &&
				 (pass == 1 ||
				  Mod_FramesAreSequential (hdr->frames[f].name,
							   hdr->frames[f+1].name)))
			{
				/* Single pose, next frame also single, and the two
				 * are consecutive frames of one named animation: a
				 * tick target the QC actually steps through.
				 * Without the name check this also measured
				 * animation seams, which are never blended and
				 * which dominate the max -- models/archer.mdl
				 * scored 0.410 on deathA22 -> draw1 alone and lost
				 * frame interpolation across every animation it
				 * plays, against 0.242 for its worst real pair
				 * (fire1 -> fire2).  uhexen2-aqm0 */
				pairs = 1;
			}
			else
			{
				continue;
			}

			for (i = 0; i < pairs; i++)
			{
				int a, b;
				trivertx_t *va, *vb;
				float max_d2 = 0.0f;
				float ratio;

				if (n > 1)
				{
					a = first + i;
					b = first + ((i + 1) % n);
				}
				else
				{
					a = first;
					b = hdr->frames[f+1].firstpose;
				}
				va = poseverts[a];
				vb = poseverts[b];
				if (!va || !vb)
					continue;

				for (v = 0; v < numverts; v++)
				{
					float ax = (float)va[v].v[0] * sx;
					float ay = (float)va[v].v[1] * sy;
					float az = (float)va[v].v[2] * sz;
					float bx = (float)vb[v].v[0] * sx;
					float by = (float)vb[v].v[1] * sy;
					float bz = (float)vb[v].v[2] * sz;
					float dvx = bx - ax;
					float dvy = by - ay;
					float dvz = bz - az;
					float d2  = dvx*dvx + dvy*dvy + dvz*dvz;
					if (d2 > max_d2)
						max_d2 = d2;
				}

				ratio = sqrtf (max_d2) / bbox_diag;
				measured++;
				if (ratio > max_ratio)
					max_ratio = ratio;
				if (a >= 0 && a < MAXALIASFRAMES)
				{
					float q = ratio * 10000.0f + 0.5f;
					mod->lerp_next[a] = (short) b;
					mod->lerp_ratio[a] = (q >= 65535.0f) ? 65535 : (unsigned short) q;
				}
			}
		}
	}

	mod->flipbook_max_ratio = max_ratio;
	/* Everything measured came from pass 1: standalone states only. */
	mod->lerp_states_only = states_only && measured > 0;
}

/*
=================
Mod_SetExtraFlags -- Ironwail (johnfitz)

Apply engine-side flags to an alias model from cvar-driven lists
(currently r_nolerp_list).  Called at model load and on cvar change.

The geometry heuristic (r_lerp_autodetect) no longer sets MOD_NOLERP here: it
used to, for the whole model, whenever its worst pose pair crossed the
threshold, so one violent death frame took blending away from the idle, walk
and run too (models/golem_i.mdl lost it all over Rpound11 -> Rpound12, while
golem_s, at 0.345 on the same animation, kept it).  It is decided per pose
pair in R_AliasResolveLerp now (GitHub #94).  r_nolerp_list still turns a
whole model off by name.
=================
*/
void Mod_SetExtraFlags (qmodel_t *mod)
{
	extern cvar_t r_nolerp_list;
	extern cvar_t r_noshadow_list;

	if (!mod || mod->type != mod_alias)
		return;

	/* Strip prior engine-set bits (preserve everything in the EF_* range). */
	mod->flags &= ~(MOD_NOLERP | MOD_NOSHADOW);

	if (nameInList (r_nolerp_list.string, mod->name))
		mod->flags |= MOD_NOLERP;

	/* Ironwail's r_noshadow_list, uhexen2-a5nn.11.  Resolved here rather
	 * than compared per draw: the two shadow call sites run once per
	 * shadow-casting entity per frame, and this runs once per model per
	 * load or cvar change. */
	if (nameInList (r_noshadow_list.string, mod->name))
		mod->flags |= MOD_NOSHADOW;
}

/*
=================
Mod_FixupMissingModelFlags

Patch transparency flags that Raven left out of a shipped MDL header.

models/ball.mdl -- the Necromancer's magic missile -- is an eight-vertex,
four-triangle EF_FACE_VIEW billboard whose skin is a radial glow painted on
palette index 0, built exactly like its siblings star.mdl, glowball.mdl and
handfx.mdl.  All three of those declare EF_HOLEY; the base-game ball.mdl in
data1/pak0.pak declares only EF_FACE_VIEW | EF_MAGICMISSILE (0x00090000).
With no transparency bit Mod_LoadAllSkins picks an opaque tex_mode and
R_DrawAliasModel takes the opaque branch, so the index-0 background draws as
a black square around the missile.

Raven caught this themselves: the copy in the Portal of Praevus mission pack
(portals/pak3.pak) is flagged EF_HOLEY | EF_MAGICMISSILE (0x00084000).  That
copy wins whenever portals/ is on the searchpath, which is why the black box
only shows up for players running the base game without the mission pack.
Patch the flag in at load time so both configurations match.

Applied only when the loaded copy declares no transparency mode at all, so a
mod shipping its own ball.mdl -- already fixed like Storm over Thyrion's, or
deliberately using a different mode -- is left alone.  Must run before
Mod_LoadAllSkins, which reads mod->flags to choose the skin's tex_mode.
=================
*/
static void Mod_FixupMissingModelFlags (qmodel_t *mod)
{
	if (mod->flags & (EF_TRANSPARENT | EF_HOLEY | EF_SPECIAL_TRANS))
		return;

	if (!q_strcasecmp (mod->name, "models/ball.mdl"))
		mod->flags |= EF_HOLEY;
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

/*
=================
Mod_LoadAliasModelNew
reads extra field for num ST verts, and extra index list of them
=================
*/
static void Mod_LoadAliasModelNew (qmodel_t *mod, void *buffer)
{
	int			i, j;
	newmdl_t		*pinmodel;
	stvert_t		*pinstverts;
	dnewtriangle_t		*pintriangles;
	int			version, numframes;
	int			size;
	daliasframetype_t	*pframetype;
	daliasskintype_t	*pskintype;
	int			start, end, total;

	Mod_SetAliasModelExtraFlags (mod);

	/* A reload after the cache evicted this model: its previous GPU mesh is
	 * unreachable now, so give the slot back.  GitHub #387. */
	GL_ReleaseAliasGPUMesh (mod->gpu_mesh_slot, mod->gpu_mesh_slot_gen);
	mod->gpu_mesh_slot_gen = 0;

	start = Hunk_LowMark ();

	pinmodel = (newmdl_t *)buffer;

	version = LittleLong (pinmodel->version);
	if (version != ALIAS_NEWVERSION)
		Sys_Error ("%s has wrong version number (%i should be %i)",
				 mod->name, version, ALIAS_NEWVERSION);

//	Con_Printf("Loading NEW model %s\n",mod->name);
//
// allocate space for a working header, plus all the data except the frames,
// skin and group info
//
	/* Validate before the count sizes the allocation: near 2^27 the
	 * int size wrapped small and the frame loop then wrote far past
	 * it.  MAXALIASFRAMES is not a new limit -- every frame carries
	 * at least one pose and poses already cap there. */
	numframes = LittleLong (pinmodel->numframes);
	if (numframes < 1 || numframes > MAXALIASFRAMES)
		Sys_Error ("%s: Invalid # of frames: %d", __thisfunc__, numframes);

	size = 	sizeof (aliashdr_t)
			+ (numframes - 1) * sizeof (pheader->frames[0]);
	pheader = (aliashdr_t *) Hunk_AllocName (size, loadname);

	mod->flags = LittleLong (pinmodel->flags);
	Mod_FixupMissingModelFlags (mod);	/* Raven's missing EF_HOLEY */
	Mod_SetExtraFlags (mod);	/* Ironwail r_nolerp_list */

//
// endian-adjust and copy the data, starting with the alias model header
//
	pheader->boundingradius = LittleFloat (pinmodel->boundingradius);
	pheader->numskins = LittleLong (pinmodel->numskins);
	pheader->skinwidth = LittleLong (pinmodel->skinwidth);
	pheader->skinheight = LittleLong (pinmodel->skinheight);

	if (pheader->skinheight > MAX_SKIN_HEIGHT)
		Sys_Error ("model %s has a skin taller than %d", mod->name, MAX_SKIN_HEIGHT);

	pheader->numverts = LittleLong (pinmodel->numverts);
	pheader->version = LittleLong (pinmodel->num_st_verts);	//hide num_st in version

	if (pheader->numverts <= 0)
		Sys_Error ("model %s has no vertices", mod->name);

	if (pheader->numverts > MAXALIASVERTS)
		Sys_Error ("model %s has too many vertices", mod->name);

	if (pheader->version <= 0)
		Sys_Error ("model %s has no ST vertices", mod->name);

	if (pheader->version > MAXALIASVERTS)
		Sys_Error ("model %s has too many ST vertices", mod->name);

	pheader->numtris = LittleLong (pinmodel->numtris);

	if (pheader->numtris <= 0)
		Sys_Error ("model %s has no triangles", mod->name);

	if (pheader->numtris > MAXALIASTRIS)
		Sys_Error ("model %s has too many triangles", mod->name);

	pheader->numframes = LittleLong (pinmodel->numframes);
	numframes = pheader->numframes;
	if (numframes < 1)
		Sys_Error ("%s: Invalid # of frames: %d", __thisfunc__, numframes);

	pheader->size = LittleFloat (pinmodel->size) * ALIAS_BASE_SIZE_RATIO;
	mod->synctype = (synctype_t) LittleLong (pinmodel->synctype);
	mod->numframes = pheader->numframes;

	for (i = 0; i < 3; i++)
	{
		pheader->scale[i] = LittleFloat (pinmodel->scale[i]);
		pheader->scale_origin[i] = LittleFloat (pinmodel->scale_origin[i]);
		pheader->eyeposition[i] = LittleFloat (pinmodel->eyeposition[i]);
	}

//
// load the skins
//
	pskintype = (daliasskintype_t *)&pinmodel[1];
	pskintype = Mod_PrepareAliasSkins (mod, pskintype);

//
// load base s and t vertices
//
	pinstverts = (stvert_t *)pskintype;

	for (i = 0; i < pheader->version; i++)	//version holds num_st_verts
	{
		stverts[i].onseam = LittleLong (pinstverts[i].onseam);
		stverts[i].s = LittleLong (pinstverts[i].s);
		stverts[i].t = LittleLong (pinstverts[i].t);
	}

//
// load triangle lists
//
	pintriangles = (dnewtriangle_t *)&pinstverts[pheader->version];

	for (i = 0; i < pheader->numtris; i++)
	{
		triangles[i].facesfront = LittleLong (pintriangles[i].facesfront);

		for (j = 0; j < 3; j++)
		{
			triangles[i].vertindex[j] = LittleShort (pintriangles[i].vertindex[j]);
			triangles[i].stindex[j]	  = LittleShort (pintriangles[i].stindex[j]);
			/* Counts are capped, indices were not: consumers
			 * index poseverts/stverts with these unchecked. */
			if (triangles[i].vertindex[j] >= pheader->numverts ||
			    triangles[i].stindex[j] >= pheader->version)
				Sys_Error ("model %s has a triangle index out of range", mod->name);
		}
	}

//
// load the frames
//
	posenum = 0;
	pframetype = (daliasframetype_t *)&pintriangles[pheader->numtris];

	aliasmins[0] = aliasmins[1] = aliasmins[2] = 32768;
	aliasmaxs[0] = aliasmaxs[1] = aliasmaxs[2] = -32768;

	for (i = 0; i < numframes; i++)
	{
		aliasframetype_t	frametype;

		frametype = (aliasframetype_t) LittleLong (pframetype->type);

		if (frametype == ALIAS_SINGLE)
		{
			pframetype = (daliasframetype_t *)
					Mod_LoadAliasFrame (pframetype + 1, &pheader->frames[i]);
		}
		else
		{
			pframetype = (daliasframetype_t *)
					Mod_LoadAliasGroup (pframetype + 1, &pheader->frames[i]);
		}
	}

	//Con_Printf("Model is %s\n",mod->name);
	//Con_Printf("   Mins is %5.2f, %5.2f, %5.2f\n",aliasmins[0],aliasmins[1],aliasmins[2]);
	//Con_Printf("   Maxs is %5.2f, %5.2f, %5.2f\n",aliasmaxs[0],aliasmaxs[1],aliasmaxs[2]);

	pheader->numposes = posenum;

	mod->type = mod_alias;

// FIXME: do this right
//	mod->mins[0] = mod->mins[1] = mod->mins[2] = -16;
//	mod->maxs[0] = mod->maxs[1] = mod->maxs[2] = 16;
	mod->mins[0] = aliasmins[0] - 10;
	mod->mins[1] = aliasmins[1] - 10;
	mod->mins[2] = aliasmins[2] - 10;
	mod->maxs[0] = aliasmaxs[0] + 10;
	mod->maxs[1] = aliasmaxs[1] + 10;
	mod->maxs[2] = aliasmaxs[2] + 10;

//
// build the draw lists
//
	GL_MakeAliasModelDisplayLists (mod, pheader);
	mod->gpu_mesh_slot = pheader->gpu_mesh;
	mod->gpu_mesh_slot_gen = pheader->gpu_mesh_gen;

//
// move the complete, relocatable alias model to the cache
//
	end = Hunk_LowMark ();
	total = end - start;

	if (!mod->cache.data)
		Cache_Alloc (&mod->cache, total, loadname);
	if (!mod->cache.data)
		return;
	memcpy (mod->cache.data, pheader, total);

	/* uhexen2-f807: flipbook heuristic — compute BEFORE the hunk free
	 * (poseverts[] points into the working buffer) and re-apply the
	 * MOD_NOLERP bit now that mod->flipbook_max_ratio is known. */
	Mod_ComputeFlipbookRatio (mod, pheader);
	Mod_ComputeAliasTriSize (mod, pheader);
	Mod_SetExtraFlags (mod);

	Hunk_FreeToLowMark (start);

	/* Snapshot defaults for PimpModel restore-on-map-change. uhexen2-oq0a. */
	Mod_SaveAliasModelDefaults (mod);
}

/*
=================
Mod_LoadAliasModel
=================
*/
static void Mod_LoadAliasModel (qmodel_t *mod, void *buffer)
{
	int			i, j;
	mdl_t			*pinmodel;
	stvert_t		*pinstverts;
	dtriangle_t		*pintriangles;
	int			version, numframes;
	int			size;
	daliasframetype_t	*pframetype;
	daliasskintype_t	*pskintype;
	int			start, end, total;

	Mod_SetAliasModelExtraFlags (mod);

	/* A reload after the cache evicted this model: its previous GPU mesh is
	 * unreachable now, so give the slot back.  GitHub #387. */
	GL_ReleaseAliasGPUMesh (mod->gpu_mesh_slot, mod->gpu_mesh_slot_gen);
	mod->gpu_mesh_slot_gen = 0;

	start = Hunk_LowMark ();

	pinmodel = (mdl_t *)buffer;

	version = LittleLong (pinmodel->version);
	if (version != ALIAS_VERSION_H2 && version != 6)
		Sys_Error ("%s has wrong version number (%i, expected %i or 6)",
				 mod->name, version, ALIAS_VERSION_H2);

//
// allocate space for a working header, plus all the data except the frames,
// skin and group info
//
	/* Validate before the count sizes the allocation: near 2^27 the
	 * int size wrapped small and the frame loop then wrote far past
	 * it.  MAXALIASFRAMES is not a new limit -- every frame carries
	 * at least one pose and poses already cap there. */
	numframes = LittleLong (pinmodel->numframes);
	if (numframes < 1 || numframes > MAXALIASFRAMES)
		Sys_Error ("%s: Invalid # of frames: %d", __thisfunc__, numframes);

	size = 	sizeof (aliashdr_t)
			+ (numframes - 1) * sizeof (pheader->frames[0]);
	pheader = (aliashdr_t *) Hunk_AllocName (size, loadname);

	mod->flags = LittleLong (pinmodel->flags);
	Mod_FixupMissingModelFlags (mod);	/* Raven's missing EF_HOLEY */
	Mod_SetExtraFlags (mod);	/* Ironwail r_nolerp_list */

//
// endian-adjust and copy the data, starting with the alias model header
//
	pheader->boundingradius = LittleFloat (pinmodel->boundingradius);
	pheader->numskins = LittleLong (pinmodel->numskins);
	pheader->skinwidth = LittleLong (pinmodel->skinwidth);
	pheader->skinheight = LittleLong (pinmodel->skinheight);

	if (pheader->skinheight > MAX_SKIN_HEIGHT)
		Sys_Error ("model %s has a skin taller than %d", mod->name, MAX_SKIN_HEIGHT);

	pheader->numverts = LittleLong (pinmodel->numverts);
	pheader->version = pheader->numverts;	//hide num_st in version

	if (pheader->numverts <= 0)
		Sys_Error ("model %s has no vertices", mod->name);

	if (pheader->numverts > MAXALIASVERTS)
		Sys_Error ("model %s has too many vertices", mod->name);

	pheader->numtris = LittleLong (pinmodel->numtris);

	if (pheader->numtris <= 0)
		Sys_Error ("model %s has no triangles", mod->name);

	if (pheader->numtris > MAXALIASTRIS)
		Sys_Error ("model %s has too many triangles", mod->name);

	pheader->numframes = LittleLong (pinmodel->numframes);
	numframes = pheader->numframes;
	if (numframes < 1)
		Sys_Error ("%s: Invalid # of frames: %d", __thisfunc__, numframes);

	pheader->size = LittleFloat (pinmodel->size) * ALIAS_BASE_SIZE_RATIO;
	mod->synctype = (synctype_t) LittleLong (pinmodel->synctype);
	mod->numframes = pheader->numframes;

	for (i = 0; i < 3; i++)
	{
		pheader->scale[i] = LittleFloat (pinmodel->scale[i]);
		pheader->scale_origin[i] = LittleFloat (pinmodel->scale_origin[i]);
		pheader->eyeposition[i] = LittleFloat (pinmodel->eyeposition[i]);
	}

//
// load the skins
//
	pskintype = (daliasskintype_t *)&pinmodel[1];
	pskintype = Mod_PrepareAliasSkins (mod, pskintype);

//
// load base s and t vertices
//
	pinstverts = (stvert_t *)pskintype;

	for (i = 0; i < pheader->version; i++)	//version holds num_st_verts
	{
		stverts[i].onseam = LittleLong (pinstverts[i].onseam);
		stverts[i].s = LittleLong (pinstverts[i].s);
		stverts[i].t = LittleLong (pinstverts[i].t);
	}

//
// load triangle lists
//
	pintriangles = (dtriangle_t *)&pinstverts[pheader->numverts];

	for (i = 0; i < pheader->numtris; i++)
	{
		triangles[i].facesfront = LittleLong (pintriangles[i].facesfront);

		for (j = 0; j < 3; j++)
		{
			int	index = LittleLong (pintriangles[i].vertindex[j]);

			/* Range-check the file's int before the cast
			 * truncates it into a plausible-looking index. */
			if (index < 0 || index >= pheader->numverts)
				Sys_Error ("model %s has a triangle index out of range", mod->name);
			triangles[i].vertindex[j] = (unsigned short)index;
			triangles[i].stindex[j]	  = triangles[i].vertindex[j];
		}
	}

//
// load the frames
//
	posenum = 0;
	pframetype = (daliasframetype_t *)&pintriangles[pheader->numtris];

	aliasmins[0] = aliasmins[1] = aliasmins[2] = 32768;
	aliasmaxs[0] = aliasmaxs[1] = aliasmaxs[2] = -32768;

	for (i = 0; i < numframes; i++)
	{
		aliasframetype_t	frametype;

		frametype = (aliasframetype_t) LittleLong (pframetype->type);

		if (frametype == ALIAS_SINGLE)
		{
			pframetype = (daliasframetype_t *)
					Mod_LoadAliasFrame (pframetype + 1, &pheader->frames[i]);
		}
		else
		{
			pframetype = (daliasframetype_t *)
					Mod_LoadAliasGroup (pframetype + 1, &pheader->frames[i]);
		}
	}

	//Con_Printf("Model is %s\n",mod->name);
	//Con_Printf("   Mins is %5.2f, %5.2f, %5.2f\n",aliasmins[0],aliasmins[1],aliasmins[2]);
	//Con_Printf("   Maxs is %5.2f, %5.2f, %5.2f\n",aliasmaxs[0],aliasmaxs[1],aliasmaxs[2]);

	pheader->numposes = posenum;

	mod->type = mod_alias;

// FIXME: do this right
//	mod->mins[0] = mod->mins[1] = mod->mins[2] = -16;
//	mod->maxs[0] = mod->maxs[1] = mod->maxs[2] = 16;

	mod->mins[0] = aliasmins[0] - 10;
	mod->mins[1] = aliasmins[1] - 10;
	mod->mins[2] = aliasmins[2] - 10;
	mod->maxs[0] = aliasmaxs[0] + 10;
	mod->maxs[1] = aliasmaxs[1] + 10;
	mod->maxs[2] = aliasmaxs[2] + 10;

//
// build the draw lists
//
	GL_MakeAliasModelDisplayLists (mod, pheader);
	mod->gpu_mesh_slot = pheader->gpu_mesh;
	mod->gpu_mesh_slot_gen = pheader->gpu_mesh_gen;

//
// move the complete, relocatable alias model to the cache
//
	end = Hunk_LowMark ();
	total = end - start;

	if (!mod->cache.data)
		Cache_Alloc (&mod->cache, total, loadname);
	if (!mod->cache.data)
		return;
	memcpy (mod->cache.data, pheader, total);

	/* uhexen2-f807: see matching note in Mod_LoadAliasModelNew. */
	Mod_ComputeFlipbookRatio (mod, pheader);
	Mod_ComputeAliasTriSize (mod, pheader);
	Mod_SetExtraFlags (mod);

	Hunk_FreeToLowMark (start);

	/* Snapshot defaults for PimpModel restore-on-map-change. uhexen2-oq0a. */
	Mod_SaveAliasModelDefaults (mod);
}

//=============================================================================

/* A miss keeps the indexed fallback and is just as final as a hit. */
void Mod_EnsureSpriteFrame (const char *modelname, mspriteframe_t *frame)
{
	int		framenum = frame->pending_frame;
	int		flags = TEX_MIPMAP | TEX_ALPHA;
	char		name[MAX_QPATH];
	imgreplace_t	rep;

	frame->pending_frame = -1;
	if (!IMG_LoadSpriteFrameReplacement (modelname, framenum, &rep))
		return;
	if (!IMG_ReplacementHasSoftAlpha (&rep))
		flags |= TEX_HOLEY;
	q_snprintf (name, sizeof(name), "%s_%i", modelname, framenum);
	frame->gl_texturenum = GL_LoadReplacement (name, &rep, flags);
	frame->indexed = false;
	IMG_FreeReplacement (&rep);
}

/*
=================
Mod_LoadSpriteFrame
=================
*/
static void *Mod_LoadSpriteFrame (void *pin, mspriteframe_t **ppframe, int framenum)
{
	dspriteframe_t		*pinframe;
	mspriteframe_t		*pspriteframe;
	int			width, height, size, origin[2];
	char			name[MAX_QPATH];

	pinframe = (dspriteframe_t *)pin;

	width = LittleLong (pinframe->width);
	height = LittleLong (pinframe->height);
	size = width * height;

	if (spr_reload_only && (*ppframe))
	{
		pspriteframe = *ppframe;
	}
	else
	{
		pspriteframe = (mspriteframe_t *) Hunk_AllocName(sizeof(mspriteframe_t), loadname);
		*ppframe = pspriteframe;
	}

	pspriteframe->width = width;
	pspriteframe->height = height;
	origin[0] = LittleLong (pinframe->origin[0]);
	origin[1] = LittleLong (pinframe->origin[1]);

	pspriteframe->up = origin[1];
	pspriteframe->down = origin[1] - height;
	pspriteframe->left = origin[0];
	pspriteframe->right = width + origin[0];

	pspriteframe->indexed = true;
	pspriteframe->pending_frame = framenum;
	if (!r_texture_streaming.integer || !r_external_textures.integer)
		Mod_EnsureSpriteFrame (loadmodel->name, pspriteframe);
	if (pspriteframe->indexed)
	{
		q_snprintf (name, sizeof(name), "%s_%i", loadmodel->name, framenum);
		pspriteframe->gl_texturenum = GL_LoadTexture (name, (byte *)(pinframe + 1),
						width, height, TEX_MIPMAP | TEX_ALPHA |
						(Mod_UsesQuakePalette (loadmodel) ? TEX_QUAKE_PALETTE : TEX_HOLEY));
	}

	return (void *)((byte *)pinframe + sizeof (dspriteframe_t) + size);
}


/*
=================
Mod_LoadSpriteGroup
=================
*/
static void *Mod_LoadSpriteGroup (void *pin, mspriteframe_t **ppframe, int framenum)
{
	dspritegroup_t		*pingroup;
	mspritegroup_t		*pspritegroup;
	int			i, numframes;
	dspriteinterval_t	*pin_intervals;
	float			*poutintervals;
	void			*ptemp;

	pingroup = (dspritegroup_t *)pin;

	numframes = LittleLong (pingroup->numframes);

	/* mspritegroup_t.numframes is a short; past that the count the
	 * allocation is sized from and the count stored disagree, and
	 * near 2^28 the int size wrapped outright. */
	if (numframes < 1 || numframes > 32767)
		Sys_Error ("%s: Invalid # of group frames: %d", __thisfunc__, numframes);

	if (spr_reload_only && (*ppframe))
	{
		pspritegroup = (mspritegroup_t *)(*ppframe);
	}
	else
	{
		pspritegroup = (mspritegroup_t *) Hunk_AllocName(sizeof(mspritegroup_t) + (numframes - 1) * sizeof(pspritegroup->frames[0]), loadname);
		*ppframe = (mspriteframe_t *)pspritegroup;
	}

	pspritegroup->numframes = numframes;

	pin_intervals = (dspriteinterval_t *)(pingroup + 1);

	if (spr_reload_only && pspritegroup->intervals)
	{
		poutintervals = pspritegroup->intervals;
	}
	else
	{
		poutintervals = (float *) Hunk_AllocName (numframes * sizeof (float), loadname);
		pspritegroup->intervals = poutintervals;
	}

	for (i = 0; i < numframes; i++)
	{
		*poutintervals = LittleFloat (pin_intervals->interval);
		if (*poutintervals <= 0.0)
			Sys_Error ("%s: interval <= 0", __thisfunc__);

		poutintervals++;
		pin_intervals++;
	}

	ptemp = (void *)pin_intervals;

	for (i = 0; i < numframes; i++)
	{
		ptemp = Mod_LoadSpriteFrame (ptemp, &pspritegroup->frames[i], framenum * 100 + i);
	}

	return ptemp;
}


/*
=================
Mod_LoadSpriteModel
=================
*/
static void Mod_LoadSpriteModel (qmodel_t *mod, void *buffer)
{
	int			i;
	int			version;
	dsprite_t		*pin;
	msprite_t		*psprite;
	int			numframes;
	int			size;
	dspriteframetype_t	*pframetype;

	pin = (dsprite_t *)buffer;

	version = LittleLong (pin->version);
	if (version != SPRITE_VERSION)
		Sys_Error ("%s has wrong version number "
				 "(%i should be %i)", mod->name, version, SPRITE_VERSION);

	numframes = LittleLong (pin->numframes);

	/* Before the count sizes the allocation, for the reason on
	 * Mod_LoadSpriteGroup: msprite_t.numframes is a short. */
	if (numframes < 1 || numframes > 32767)
		Sys_Error ("%s: Invalid # of frames: %d", __thisfunc__, numframes);

	size = sizeof (msprite_t) + (numframes - 1) * sizeof (psprite->frames);

	// Pa3PyX: if the pointer is set and needload == NL_NEEDS_LOADED,
	// we are just reloading textures, and are already allocated
	if (spr_reload_only && mod->cache.data)
	{
		psprite = (msprite_t *) mod->cache.data;
	}
	else
	{
		psprite = (msprite_t *) Hunk_AllocName (size, loadname);
		mod->cache.data = psprite;
		/* Every reader asks cache_is_hunk, not the type, whether cache.data
		 * may go to Cache_Check; a hunk address there dies in
		 * Cache_UnlinkLRU.  GH #128. */
		mod->cache_is_hunk = true;
	}

	psprite->type = LittleLong (pin->type);
	psprite->maxwidth = LittleLong (pin->width);
	psprite->maxheight = LittleLong (pin->height);
	psprite->beamlength = LittleFloat (pin->beamlength);
	mod->synctype = (synctype_t) LittleLong (pin->synctype);
	psprite->numframes = numframes;

	mod->mins[0] = mod->mins[1] = -psprite->maxwidth/2;
	mod->maxs[0] = mod->maxs[1] = psprite->maxwidth/2;
	mod->mins[2] = -psprite->maxheight/2;
	mod->maxs[2] = psprite->maxheight/2;

//
// load the frames
//
	if (numframes < 1)
		Sys_Error ("%s: Invalid # of frames: %d", __thisfunc__, numframes);

	mod->numframes = numframes;

	pframetype = (dspriteframetype_t *)(pin + 1);

	for (i = 0; i < numframes; i++)
	{
		spriteframetype_t	frametype;

		frametype = (spriteframetype_t) LittleLong (pframetype->type);
		psprite->frames[i].type = frametype;

		if (frametype == SPR_SINGLE)
		{
			pframetype = (dspriteframetype_t *)
					Mod_LoadSpriteFrame (pframetype + 1, &psprite->frames[i].frameptr, i);
		}
		else
		{
			pframetype = (dspriteframetype_t *)
					Mod_LoadSpriteGroup (pframetype + 1, &psprite->frames[i].frameptr, i);
		}
	}

	mod->type = mod_sprite;
}

//=============================================================================

/*
================
Mod_Print
================
*/
#if defined(__GNUC__) && !(defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L)
#define MOD_Printf(FH, fmt, args...)		\
    do {					\
	if ((FH)) fprintf((FH), fmt, ##args);	\
	else Con_Printf(fmt, ##args);		\
    } while (0)
#else
#define MOD_Printf(FH, ...)			\
    do {					\
	if ((FH)) fprintf((FH), __VA_ARGS__);	\
	else Con_Printf(__VA_ARGS__);		\
    } while (0)
#endif

static void Mod_Print (void)
{
	int		i, counter;
	FILE		*FH = NULL;
	qmodel_t	*mod;

	i = Cmd_Argc();
	for (counter = 1; counter < i; counter++)
	{
		if (q_strcasecmp(Cmd_Argv(counter),"save") == 0)
		{
			FH = Sys_fopen(FS_MakePath(FS_USERDIR,NULL,"mcache.txt"), "w");
			break;
		}
	}

	MOD_Printf (FH, "Cached models:\n");
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		MOD_Printf (FH, "%4i (%8p): %s", i, mod->cache.data, mod->name);
		if (mod->needload & NL_UNREFERENCED)
			MOD_Printf (FH, " (!R)");
		if (mod->needload & NL_NEEDS_LOADED)
			MOD_Printf (FH, " (!P)");
		/* uhexen2-f807: flipbook ratio + MOD_NOLERP state, for tuning
		 * r_lerp_autodetect_threshold against actual loaded models. */
		if (mod->type == mod_alias && mod->flipbook_max_ratio > 0.0f)
			MOD_Printf (FH, " flipratio=%.3f", mod->flipbook_max_ratio);
		if (mod->type == mod_alias && (mod->flags & MOD_NOLERP))
			MOD_Printf (FH, " NOLERP");
		/* r_softemu_mdl_warp's measure (mdl_warp_math.h), and whether the
		 * model is exempt at scale 1. */
		if (mod->type == mod_alias && mod->alias_warp.size > 0.0f)
			MOD_Printf (FH, " warpsize=%.1f flat=%.3f%s", mod->alias_warp.size,
				    mod->alias_warp.flat,
				    MdlWarp_Exempt (mod->alias_warp, 0, 0) ? " NOWARP" : "");
		/* Pairs r_lerp_autodetect snaps instead of blending (GitHub #94). */
		if (mod->type == mod_alias)
		{
			extern cvar_t r_lerp_autodetect, r_lerp_autodetect_threshold;
			int	p, snapped = 0;
			for (p = 0; p < MAXALIASFRAMES; p++)
				if (mod->lerp_next[p] >= 0 &&
				    mod->lerp_ratio[p] > r_lerp_autodetect_threshold.value * 10000.0f)
					snapped++;
			if (snapped && r_lerp_autodetect.integer)
				MOD_Printf (FH, " snaps=%d", snapped);
		}
		/* Engine-assigned light/glow group, so a modder can confirm an
		 * r_dlight_model_list entry actually took -- without this there is
		 * no way to tell a mistyped model name from a light that is being
		 * suppressed elsewhere.  uhexen2-vdmz */
		if (mod->type == mod_alias && mod->ex_flags)
		{
			if (mod->ex_flags & XF_TORCH_GLOW)	MOD_Printf (FH, " TORCH_GLOW");
			if (mod->ex_flags & XF_GLOW)		MOD_Printf (FH, " GLOW");
			if (mod->ex_flags & XF_MISSILE_GLOW)	MOD_Printf (FH, " MISSILE_GLOW");
			if (mod->ex_flags & EF_ILLUMINATE)	MOD_Printf (FH, " ILLUMINATE");
			if (mod->ex_flags & XF_NO_DLIGHT)	MOD_Printf (FH, " NO_DLIGHT");
			if (mod->ex_flags & XF_ENVMAP)		MOD_Printf (FH, " ENVMAP");
		}
		/* A loaded _reflect mask: the other route to cubemap chrome (#31). */
		if (mod->type == mod_alias && mod->envmap_skin)
			MOD_Printf (FH, " REFLECT_MASK");
		MOD_Printf (FH, "\n");
	}
	if (FH)
	{
		fclose(FH);
		Con_Printf ("Wrote to mcache.txt\n");
	}
}

