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
