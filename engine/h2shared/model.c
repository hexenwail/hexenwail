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

#include "quakedef.h"
#include "bsp_submodels.h"
#include "bsp_vis.h"
#include "bsp_palette.h"
#include "bsp_liquid.h"
#include "bsp_point.h"
#include "hashindex.h"
#include "hwal.h"
#include "r_local.h"	/* MAXALIASVERTS, ALIAS_BASE_SIZE_RATIO */
#include "mod_placeholder.h"
#include "mod_alias_glow.h"
#include "bspx.h"
#include "bspx_lightgrid.h"

/* gl_model.h's alias caps, mirrored: this loader must refuse the same
 * models the GL one does, or a map/model that is safe on one renderer
 * is a buffer overflow on the other. */
#ifndef MAXALIASFRAMES
#define MAXALIASFRAMES	256
#endif
#ifndef MAXALIASTRIS
#define MAXALIASTRIS	2048
#endif

static qmodel_t*	loadmodel;
static char	loadname[MAX_QPATH];	/* for hunk tags */

static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash);
static qmodel_t *Mod_LoadModelBatched (qmodel_t *mod, qboolean crash);
static void Mod_LoadSpriteModel (qmodel_t *mod, const byte *buffer, long filesize);
static void Mod_LoadBrushModel (qmodel_t *mod, void *buffer, long filesize);
static void Mod_LoadAliasModel (qmodel_t *mod, void *buffer, long filesize);

static void Mod_Print (void);

static cvar_t	external_ents = {"external_ents", "1", CVAR_ARCHIVE};

/* Sidecar .vis, the third and last of this engine's brush loaders to get it
 * (gl_model.c under uhexen2-a5nn.8, sv_model.c after it, this one under
 * uhexen2-a5nn.21).  This file is the software renderer's loader and compiles
 * only for the emscripten WEB_RENDERER=software target, so the drift was easy
 * to miss: `scripts/wasm-build.sh software` is the only build that reaches it. */
static cvar_t	external_vis  = {"external_vis", "1", CVAR_ARCHIVE};
extern cvar_t	r_lightgrid;

static byte	mod_novis[(MAX_MAP_LEAFS+7)/8];

#define	MAX_MOD_KNOWN	2048
static qmodel_t	mod_known[MAX_MOD_KNOWN];
static int	mod_numknown;
static hashindex_t	hash_mod;

int		entity_file_size;


/*
===============
Mod_Init
===============
*/
void Mod_Init (void)
{
	Cvar_RegisterVariable (&external_ents);
	Cvar_RegisterVariable (&external_vis);
	Cvar_RegisterVariable (&r_lightgrid);
	Cmd_AddCommand ("mcache", Mod_Print);

	memset (mod_novis, 0xff, sizeof(mod_novis));

	Hash_Allocate (&hash_mod, MAX_MOD_KNOWN);
}

#include "cl_model_registry.h"

/*
===============
Mod_PointInLeaf
===============
*/
mleaf_t *Mod_PointInLeaf (vec3_t p, qmodel_t *model)
{
	return BSP_PointLeaf (p, model, NULL);
}


byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)
{
	if (leaf == model->leafs)
		return mod_novis;
	return Mod_DecompressVis (leaf->compressed_vis, model);
}

#include "cl_content.h"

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
===============================================================================

					BRUSHMODEL LOADING

===============================================================================
*/

static byte	*mod_base;
/* The BSPX directory of the BSP being loaded (#1304 L4): points into the
 * load buffer, so it lives only as long as Mod_LoadBrushModel does. */
static bspx_t	mod_bspx;
static long	mod_lightsamples;


#include "cl_texture.inc"

/*
=================
Mod_LoadTextures
=================
*/
static void Mod_LoadTextures (lump_t *l)
{
	int i, external = 0;
	const byte *pal = Mod_QuakePalette (loadmodel->path_id);
	byte remap[256];

	Mod_TextureTable (l);
	if (pal && loadmodel->numtextures)
		CL_TexturePalette (pal, host_basepal, remap);
#ifdef WAL_TEXTURES
	external = r_external_textures.integer;
#endif
	for (i = 0; i < loadmodel->numtextures; i++)
	{
		cl_miptex_t mip;
		texture_t *tx = Mod_ReadTexture (l, i, external, pal ? remap : NULL, &mip);
		if (tx && mip.sky)
			R_InitSky (tx);
	}
	Mod_SequenceTextures ();
}

/*
=================
Mod_LoadLighting
=================
*/
static void Mod_LoadLighting (lump_t *l)
{
	cl_light_t plan = CL_LightPlan (&mod_bspx, l->filelen, 0, true);

	mod_lightsamples = plan.samples;
	loadmodel->lightdata = NULL;
	if (!plan.bytes)
		return;
	loadmodel->lightdata = (byte *) Hunk_AllocName (plan.bytes, "light");
	CL_LightRead (&plan, l->filelen ? mod_base + l->fileofs : NULL, loadmodel->lightdata);
}

static void *Mod_LightGridHunkAlloc (size_t bytes, void *ctx)
{
	(void) ctx;
	return Hunk_AllocName ((int)bytes, "lightgrid");
}

static void Mod_LoadLightGrid (void)
{
	const unsigned char	*lump;
	long			size;

	loadmodel->lightgrid = NULL;
	lump = BSPX_FindLump (&mod_bspx, "LIGHTGRID_OCTREE", &size);
	if (!lump || size <= 0)
		return;
	loadmodel->lightgrid = BSPX_LightGridParse (lump, (size_t)size, Mod_LightGridHunkAlloc, NULL);
	if (!loadmodel->lightgrid)
		Con_Printf ("%s: invalid BSPX LIGHTGRID_OCTREE lump (%ld bytes); ignored\n",
			    loadmodel->name, size);
	else
		Con_DPrintf ("Lightgrid: BSPX LIGHTGRID_OCTREE (%u nodes, %u leafs)\n",
			     loadmodel->lightgrid->numnodes, loadmodel->lightgrid->numleafs);
}

static void Mod_SetDrawingFlags(msurface_t *out)
{
	int		i;

	if (!strncmp(out->texinfo->texture->name,"sky",3))	// sky
	{
		out->flags |= (SURF_DRAWSKY | SURF_DRAWTILED);
		return;
	}

	if (out->texinfo->texture->name[0] == '*')		// turbulent
	{
		if (!strncmp(out->texinfo->texture->name, "*BLACK", 6))
		{
			out->flags |= (SURF_DRAWTILED | SURF_DRAWBLACK);
			return;
		}

		out->flags |= (SURF_DRAWTURB | SURF_DRAWTILED);
		for (i = 0; i < 2; i++)
		{
			out->extents[i] = 16384;
			out->texturemins[i] = -8192;
		}

		if (Mod_TranslucentTurb (out->texinfo->texture))
			out->flags |= SURF_TRANSLUCENT;

		return;
	}

	if (out->texinfo->texture->anim_total)
		return;
	// BSzili: for D_DrawSolidSurface optimization:
	if (!strncmp(out->texinfo->texture->name, "rtex", 4))	// solid color
	{
		const texture_t *texture = out->texinfo->texture;
		const byte *pixels = (byte *)texture + texture->offsets[0];
		const int size = texture->width * texture->height;

		for (i = 1; i < size; i++)
		{
			if (pixels[i] != pixels[0])
				return;
		}
		out->flags |= SURF_DRAWSOLID;
	}
}

#include "cl_brush.h"

/*
==============================================================================

ALIAS MODELS

==============================================================================
*/

#include "cl_alias.h"

static int Mod_AliasIntervals (qmodel_t *mod, aliashdr_t *hdr, const byte *src, int count)
{
	float *dst = (float *) Hunk_AllocName (count * sizeof(float), loadname);
	Mod_AliasCheck (mod, CL_AliasIntervals (src, count, dst));
	return (byte *)dst - (byte *)hdr;
}

static void Mod_LoadAliasSkins (qmodel_t *mod, aliashdr_t *hdr, alias_reader_t *reader,
				const newmdl_t *model)
{
	int i, j, k, size = model->skinwidth * model->skinheight;
	maliasskindesc_t *skins;

	if (r_pixbytes != 1 && r_pixbytes != 2)
		Sys_Error ("%s: driver set invalid r_pixbytes: %d", __thisfunc__, r_pixbytes);
	if (size > INT_MAX / r_pixbytes || (size_t)model->numskins > INT_MAX / sizeof(*skins))
		Sys_Error ("model %s: skins too large", mod->name);
	skins = (maliasskindesc_t *) Hunk_AllocName (model->numskins * sizeof(*skins), loadname);
	hdr->skindesc = (byte *)skins - (byte *)hdr;
	for (i = 0; i < model->numskins; ++i)
	{
		alias_skin_t skin;
		maliasskindesc_t *dst = &skins[i];
		Mod_AliasCheck (mod, CL_AliasSkin (reader, size, &skin));
		dst->type = (aliasskintype_t)skin.type;
		if (skin.type != ALIAS_SKIN_SINGLE)
		{
			maliasskingroup_t *group;
			if ((size_t)skin.count > (INT_MAX - offsetof(maliasskingroup_t, skindescs)) / sizeof(*dst))
				Sys_Error ("model %s: skin group too large", mod->name);
			group = (maliasskingroup_t *) Hunk_AllocName (sizeof(*group) +
					(skin.count - 1) * sizeof(*dst), loadname);
			dst->skin = (byte *)group - (byte *)hdr;
			group->numskins = skin.count;
			group->intervals = Mod_AliasIntervals (mod, hdr, skin.intervals, skin.count);
			dst = group->skindescs;
		}
		for (j = 0; j < skin.count; ++j, skin.pixels += size)
		{
			byte *pixels = (byte *) Hunk_AllocName (size * r_pixbytes, loadname);
			dst[j].skin = pixels - (byte *)hdr;
			if (r_pixbytes == 1)
				memcpy (pixels, skin.pixels, size);
			else
				for (k = 0; k < size; ++k)
					((unsigned short *)pixels)[k] = d_8to16table[skin.pixels[k]];
		}
	}
}

static void Mod_LoadAliasFrames (qmodel_t *mod, aliashdr_t *hdr, alias_reader_t *reader,
				 const newmdl_t *model)
{
	alias_pose_t poses[MAXALIASFRAMES];
	int i, j, bytes = model->numverts * sizeof(trivertx_t);
	for (i = 0; i < model->numframes; ++i)
	{
		alias_frame_t frame;
		maliasframedesc_t *dst = &hdr->frames[i];
		maliasgroup_t *group = NULL;
		Mod_AliasCheck (mod, CL_AliasFrame (reader, model, &frame, poses));
		dst->type = (aliasframetype_t)frame.type;
		dst->bboxmin = frame.bboxmin;
		dst->bboxmax = frame.bboxmax;
		memcpy (dst->name, frame.name, sizeof(dst->name));
		if (frame.type != ALIAS_SINGLE)
		{
			group = (maliasgroup_t *) Hunk_AllocName (sizeof(*group) +
					(frame.count - 1) * sizeof(group->frames[0]), loadname);
			dst->frame = (byte *)group - (byte *)hdr;
			group->numframes = frame.count;
			group->intervals = Mod_AliasIntervals (mod, hdr, frame.intervals, frame.count);
		}
		for (j = 0; j < frame.count; ++j)
		{
			byte *verts = (byte *) Hunk_AllocName (bytes, loadname);
			memcpy (verts, poses[j].verts, bytes);
			if (group)
			{
				group->frames[j].frame = verts - (byte *)hdr;
				group->frames[j].bboxmin = poses[j].bboxmin;
				group->frames[j].bboxmax = poses[j].bboxmax;
			}
			else
				dst->frame = verts - (byte *)hdr;
		}
	}
}

static void Mod_LoadAliasModel (qmodel_t *mod, void *buffer, long filesize)
{
	alias_reader_t reader = { .data = buffer, .left = filesize, .software = 1 };
	newmdl_t model, *cached;
	aliashdr_t *hdr;
	stvert_t *st;
	mtriangle_t *tris;
	int size, total, start = Hunk_LowMark ();

	Mod_AliasCheck (mod, CL_AliasHeader (&reader, &model));
	size = sizeof(*hdr) + (model.numframes - 1) * sizeof(hdr->frames[0]);
	hdr = (aliashdr_t *) Hunk_AllocName (size + sizeof(*cached) +
			model.num_st_verts * sizeof(*st) + model.numtris * sizeof(*tris), loadname);
	hdr->model = size;
	cached = (newmdl_t *)((byte *)hdr + size);
	*cached = model;
	/* These fields live on the qmodel, not in the software cache image. */
	cached->ident = cached->version = cached->flags = 0;
	cached->synctype = ST_SYNC;
	mod->flags = model.flags;
	mod->synctype = model.synctype;
	mod->numframes = model.numframes;

	Mod_LoadAliasSkins (mod, hdr, &reader, &model);
	st = (stvert_t *)(cached + 1);
	tris = (mtriangle_t *)(st + model.num_st_verts);
	hdr->stverts = (byte *)st - (byte *)hdr;
	hdr->triangles = (byte *)tris - (byte *)hdr;
	Mod_AliasCheck (mod, CL_AliasMesh (&reader, &model, st, tris));
	Mod_LoadAliasFrames (mod, hdr, &reader, &model);

	mod->type = mod_alias;
	Mod_SetAliasModelExtraFlags (mod);
	Mod_SaveAliasModelDefaults (mod);
	VectorCopy (reader.mins, mod->mins);
	VectorCopy (reader.maxs, mod->maxs);
	total = Hunk_LowMark () - start;
	Cache_Alloc (&mod->cache, total, mod->name);
	if (!mod->cache.data)
		return;
	memcpy (mod->cache.data, hdr, total);
	Hunk_FreeToLowMark (start);
}

//=============================================================================

#include "cl_sprite.h"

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
		if (mod->type == mod_alias && (mod->ex_flags & XF_TORCH_GLOW))
			MOD_Printf (FH, " TORCH_GLOW");
		if (mod->needload & NL_UNREFERENCED)
			MOD_Printf (FH, " (!R)");
		if (mod->needload & NL_NEEDS_LOADED)
			MOD_Printf (FH, " (!P)");
		MOD_Printf (FH, "\n");
	}
	if (FH)
	{
		fclose(FH);
		Con_Printf ("Wrote to mcache.txt\n");
	}
}
