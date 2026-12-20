/* sv_model.c -- model loading and caching
 * models are the only shared resource between a client and server
 * running on the same machine.
 *
 * This version of model.[ch] are based on the quake dedicated server
 * application lhnqserver by Forest 'LordHavoc' Hale, with simplified
 * data structures and loading only brush models without the textures.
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
#include "bspx.h"

static qmodel_t*	loadmodel;
static char	loadname[MAX_QPATH];	/* for hunk tags */

static void Mod_LoadBrushModel (qmodel_t *mod, void *buffer, long filesize);
static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash);

static cvar_t	external_ents = {"external_ents", "1", CVAR_ARCHIVE};

/* Sidecar .vis, same as the GL loader's.  It matters more here than it looks:
 * a dedicated server uses vis for PVS entity culling (Mod_LeafPVS below, via
 * SV_AddToFatPVS), so a map with broken vis culls entities wrongly for every
 * connected client, not merely draws wrongly for one. */
static cvar_t	external_vis  = {"external_vis", "1", CVAR_ARCHIVE};

static byte	mod_novis[(MAX_MAP_LEAFS+7)/8];
static int	*surfedges;
static medge_t	*edges;

#define	MAX_MOD_KNOWN	2048
static qmodel_t	mod_known[MAX_MOD_KNOWN];
static int	mod_numknown;


/*
===============
Mod_Init
===============
*/
void Mod_Init (void)
{
	Cvar_RegisterVariable (&external_ents);
	Cvar_RegisterVariable (&external_vis);

	memset (mod_novis, 0xff, sizeof(mod_novis));
}

/*
===============
Mod_PointInLeaf
===============
*/
mleaf_t *Mod_PointInLeaf (vec3_t p, qmodel_t *model)
{
	mnode_t		*node;

	node = model->nodes;
	if (node->contents < 0)
		return (mleaf_t *)node;
	while (1)
	{
		node = node->children[(node->plane->type < 3 ? p[node->plane->type] : DotProduct (p,node->plane->normal)) < node->plane->dist];
		if (node->contents < 0)
			return (mleaf_t *)node;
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
	int		i;
	qmodel_t	*mod;

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
			mod->needload = NL_NEEDS_LOADED;
}

/*
==================
Mod_FindName

==================
*/
qmodel_t *Mod_FindName (const char *name)
{
	int		i;
	qmodel_t	*mod;

	if (!name[0])
		Host_Error ("%s: NULL name", __thisfunc__);

//
// search the currently loaded models
//
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (!strcmp (mod->name, name) )
			break;
	}

	if (i == mod_numknown)
	{
		if (mod_numknown == MAX_MOD_KNOWN)
			Host_Error ("mod_numknown == MAX_MOD_KNOWN");
		q_strlcpy (mod->name, name, MAX_QPATH);
		mod->needload = NL_NEEDS_LOADED;
		mod_numknown++;
	}

	return mod;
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
	long	filesize;

	if (mod->needload == NL_PRESENT)
		return mod;

//
// load the file
//
	buf = FS_LoadTempFile (mod->name, & mod->path_id);
	filesize = fs_filesize;	/* describes the call above and nothing else */
	if (!buf)
	{
		if (crash)
			Host_Error ("%s: %s not found", __thisfunc__, mod->name);
		return NULL;
	}

//
// allocate a new model
//
	COM_FileBase (mod->name, loadname, sizeof(loadname));

	loadmodel = mod;

//
// fill it in
//

// call the apropriate loader
	/* NL_PRESENT is set once a loader has actually finished, never before it
	 * starts: marking the slot loaded up front leaves any load that does not
	 * complete cached forever as a model that claims to be present and holds
	 * nothing, and the NL_PRESENT early-out above then hands that empty struct
	 * to every later Mod_ForName for the name.  uhexen2-pc83. */

	Mod_LoadBrushModel (mod, buf, filesize);

	mod->needload = NL_PRESENT;

	return mod;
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

	return Mod_LoadModel (mod, crash);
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


/*
=================
Mod_LoadLighting
=================
*/
static void Mod_LoadLighting (lump_t *l)
{
	mod_lightsamples = l->filelen;
	if (!l->filelen)
	{
		/* light -novanilla writes no white lump, only BSPX lighting
		 * (#1304 L4); make the white one from it, as the compiler
		 * would have. */
		const byte	*rgb, *packed = NULL;
		long		n = BSPX_RGBLighting (&mod_bspx, 0, &rgb);

		if (n <= 0)
			n = BSPX_PackedLighting (&mod_bspx, 0, &packed);

		if (n > 0)
		{
			mod_lightsamples = n;
			loadmodel->lightdata = (byte *) Hunk_AllocName (n, "light");
			if (rgb)
				BSPX_RGBToMono (rgb, loadmodel->lightdata, n);
			else
				BSPX_UnpackLighting (packed, loadmodel->lightdata, n, true);
			return;
		}
		loadmodel->lightdata = NULL;
		return;
	}
	loadmodel->lightdata = (byte *) Hunk_AllocName ( l->filelen, "light");
	memcpy (loadmodel->lightdata, mod_base + l->fileofs, l->filelen);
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
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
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
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / stride;
	out = (dmodel_t *) Hunk_AllocName (count * sizeof(*out), "submodels");

	loadmodel->submodels = out;
	loadmodel->numsubmodels = count;

	for (i = 0; i < count; i++, in += stride, out++)
		BSP_ReadSubmodel (in, stride, out);
#ifdef H2W
	/* SV_CalcPHS visits leafs[1..visleafs]. Check the physical lump
	 * count before replacing it with the world model's visible count. */
	if (!count || loadmodel->submodels[0].visleafs >= lim.numleafs)
		Host_Error ("%s: missing world leaf in %s", __thisfunc__, loadmodel->name);
#endif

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
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (medge_t *) Hunk_AllocName ((count + 1) * sizeof(*out), "edges");

//	loadmodel->edges = out;
//	loadmodel->numedges = count;
	edges = out;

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
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (medge_t *) Hunk_AllocName ((count + 1) * sizeof(*out), "edges");

//	loadmodel->edges = out;
//	loadmodel->numedges = count;
	edges = out;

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

	in = (texinfo_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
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
		out->flags = LittleLong (in->flags);
	}
}

/*
================
CalcSurfaceExtents

Fills in s->texturemins[] and s->extents[]
================
*/
static void CalcSurfaceExtents (msurface_t *s, int firstedge, int numedges)
{
	float	mins[2], maxs[2], val;
	int		i, j, e;
	mvertex_t	*v;
	mtexinfo_t	*tex;
	int		bmins[2], bmaxs[2];

	mins[0] = mins[1] = 9999999;	/* FIXME: change these two to FLT_MAX/-FLT_MAX */
	maxs[0] = maxs[1] = -9999999;

	tex = s->texinfo;

	for (i = 0; i < numedges; i++)
	{
		e = surfedges[firstedge+i];
		if (e >= 0)
			v = &loadmodel->vertexes[edges[e].v[0]];
		else
			v = &loadmodel->vertexes[edges[-e].v[1]];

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
		bmins[i] = (int) floor(mins[i]/16);
		bmaxs[i] = (int) ceil(maxs[i]/16);

		s->texturemins[i] = bmins[i] * 16;
		s->extents[i] = (bmaxs[i] - bmins[i]) * 16;
		if ( !(tex->flags & TEX_SPECIAL) && s->extents[i] > 512 /* 256 */ )
			Host_Error ("Bad surface extents");
	}
}


/*
=================
Mod_LoadFaces
=================
*/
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
	bspx_lmlumps_t	lm;
	int			count, surfnum;
	int			planenum, side;
	int			firstedge, numedges;

	in = (dface2_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (msurface_t *) Hunk_AllocName (count * sizeof(*out), "faces");

	loadmodel->surfaces = out;
	loadmodel->numsurfaces = count;
	BSPX_LightmapLumps (&mod_bspx, count, &lm);

	for (surfnum = 0; surfnum < count; surfnum++, in++, out++)
	{
		firstedge = LittleLong(in->firstedge);
		numedges = LittleLong(in->numedges);
		out->flags = 0;

		planenum = LittleLong(in->planenum);
		side = LittleLong(in->side);
		if (side)
			out->flags |= SURF_PLANEBACK;

		out->plane = loadmodel->planes + planenum;

		out->texinfo = loadmodel->texinfo + LittleLong (in->texinfo);

		CalcSurfaceExtents (out, firstedge, numedges);

		memcpy (out->styles, in->styles, sizeof(out->styles));
		out->samples = BSPX_MonoSamples (&lm, surfnum, LittleLong(in->lightofs),
				out->styles, out->extents, loadmodel->lightdata, mod_lightsamples);
	}
}
#endif

static void Mod_LoadFaces_V29 (lump_t *l)
{
	dface_t		*in;
	msurface_t	*out;
	bspx_lmlumps_t	lm;
	int			count, surfnum;
	int			planenum, side;
	int			firstedge, numedges;

	in = (dface_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (msurface_t *) Hunk_AllocName (count * sizeof(*out), "faces");

	loadmodel->surfaces = out;
	loadmodel->numsurfaces = count;
	BSPX_LightmapLumps (&mod_bspx, count, &lm);

	for (surfnum = 0; surfnum < count; surfnum++, in++, out++)
	{
		firstedge = LittleLong(in->firstedge);
		numedges = LittleShort(in->numedges);
		out->flags = 0;

		planenum = LittleShort(in->planenum);
		side = LittleShort(in->side);
		if (side)
			out->flags |= SURF_PLANEBACK;

		out->plane = loadmodel->planes + planenum;

		out->texinfo = loadmodel->texinfo + LittleShort (in->texinfo);

		CalcSurfaceExtents (out, firstedge, numedges);

		memcpy (out->styles, in->styles, sizeof(out->styles));
		out->samples = BSPX_MonoSamples (&lm, surfnum, LittleLong(in->lightofs),
				out->styles, out->extents, loadmodel->lightdata, mod_lightsamples);
	}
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
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mnode_t *) Hunk_AllocName (count * sizeof(*out), "nodes");

	loadmodel->nodes = out;
	loadmodel->numnodes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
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
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mnode_t *) Hunk_AllocName (count * sizeof(*out), "nodes");

	loadmodel->nodes = out;
	loadmodel->numnodes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		p = LittleLong(in->planenum);
		out->plane = loadmodel->planes + p;

		out->firstsurface = LittleShort (in->firstface);
		out->numsurfaces = LittleShort (in->numfaces);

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
	int			i, count, p;

	in = (dleaf2_t *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mleaf_t *) Hunk_AllocName (count * sizeof(*out), "leafs");

	loadmodel->leafs = out;
	loadmodel->numleafs = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		p = LittleLong(in->contents);
		out->contents = p;

		p = LittleLong(in->visofs);
		if (p == -1)
			out->compressed_vis = NULL;
		else
			out->compressed_vis = loadmodel->visdata + p;
	}
}
#endif

/* Split out so external .vis leafs, which arrive in a buffer rather than at an
 * offset into the BSP, go through the same conversion. */
static void Mod_ProcessLeafs_V29 (dleaf_t *in, int filelen)
{
	mleaf_t		*out;
	int			i, count, p;

	if (filelen % sizeof(*in))
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = filelen / sizeof(*in);
	out = (mleaf_t *) Hunk_AllocName (count * sizeof(*out), "leafs");

	loadmodel->leafs = out;
	loadmodel->numleafs = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		p = LittleLong(in->contents);
		out->contents = p;

		p = LittleLong(in->visofs);
		if (p == -1)
			out->compressed_vis = NULL;
		else
			out->compressed_vis = loadmodel->visdata + p;
	}
}

static void Mod_LoadLeafs_V29 (lump_t *l)
{
	Mod_ProcessLeafs_V29 ((dleaf_t *)(mod_base + l->fileofs), l->filelen);
}

/*
=================
External .vis support -- see the matching block in gl_model.c for the format.
=================
*/
typedef struct vispatch_s
{
	char	mapname[32];
	int	filelen;
} vispatch_t;
#define VISPATCH_HEADER_LEN	36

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
		q_snprintf (visfilename, sizeof(visfilename), "%s.vis", fs_gamedir_nopath);
		if (FS_OpenFile (visfilename, &f, &path_id) < 0)
		{
			Con_DPrintf ("external vis not found\n");
			return NULL;
		}
	}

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
		{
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
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mclipnode_t *) Hunk_AllocName (count * sizeof(*out), "clipnodes");

	loadmodel->clipnodes = out;
	loadmodel->numclipnodes = count;

	for (i = 0; i < count; i++, out++, in++)
	{
		out->planenum = LittleLong(in->planenum);
		out->children[0] = LittleLong(in->children[0]);
		out->children[1] = LittleLong(in->children[1]);
		if (out->children[0] >= count || out->children[1] >= count)
			Host_Error("Corrupt clipping hull (out of range child)\n");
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
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (mclipnode_t *) Hunk_AllocName (count * sizeof(*out), "clipnodes");

	loadmodel->clipnodes = out;
	loadmodel->numclipnodes = count;

	for (i = 0; i < count; i++, out++, in++)
	{
		out->planenum = LittleLong(in->planenum);
		out->children[0] = LittleShort(in->children[0]);
		out->children[1] = LittleShort(in->children[1]);
		if (out->children[0] >= count || out->children[1] >= count)
			Host_Error("Corrupt clipping hull (out of range child)\n");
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
Mod_LoadSurfedges
=================
*/
static void Mod_LoadSurfedges (lump_t *l)
{
	int		i, count;
	int		*in, *out;

	in = (int *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = (int *) Hunk_AllocName (count * sizeof(*out), "surfedges");

//	loadmodel->surfedges = out;
//	loadmodel->numsurfedges = count;
	surfedges = out;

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
		Host_Error ("%s: funny lump size in %s", __thisfunc__, loadmodel->name);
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

	/* Same guard as gl_model.c's loader: every lump loader below
	 * dereferences mod_base + lump.fileofs for lump.filelen bytes,
	 * and nothing here used to know how big the file was.  A hostile
	 * map reaches this loader on a dedicated server, too. */
	if (filesize < (long) sizeof(dheader_t))
		Host_Error ("%s: %s is too small to be a BSP (%ld bytes)",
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
		Host_Error ("%s: %s has unsupported version %i", __thisfunc__, mod->name, i);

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
			Host_Error ("%s: %s lump %i (%i+%i) is outside the file (%ld bytes)",
				    __thisfunc__, mod->name, i, l->fileofs, l->filelen,
				    filesize);
	}

	if (BSPX_Setup (&mod_bspx, buffer, filesize, (const int *) header->lumps,
			HEADER_LUMPS) == BSPX_BAD)
		Con_Printf ("%s: BSPX lump directory runs past the end of the file; ignored\n",
			    mod->name);

// load into heap
	Mod_LoadVertexes (&header->lumps[LUMP_VERTEXES]);
	Mod_LoadEdges (&header->lumps[LUMP_EDGES], bsp2);
	Mod_LoadSurfedges (&header->lumps[LUMP_SURFEDGES]);
	Mod_LoadLighting (&header->lumps[LUMP_LIGHTING]);
	Mod_LoadPlanes (&header->lumps[LUMP_PLANES]);
	Mod_LoadTexinfo (&header->lumps[LUMP_TEXINFO]);
	Mod_LoadFaces (&header->lumps[LUMP_FACES], bsp2);
	surfedges = NULL;
	edges = NULL;
	/* Try the sidecar before the embedded lumps -- the hunk has no
	 * free-in-the-middle, so loading first would strand them.  See the
	 * matching block in gl_model.c. */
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
				loadmodel->visdata = Mod_LoadVisibilityExternal (fvis);
				if (loadmodel->visdata)
					Mod_LoadLeafsExternal (fvis);
				fclose (fvis);

				if (loadmodel->visdata && loadmodel->leafs && loadmodel->numleafs)
					got_external = true;
				else
				{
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

		mod->hulls[0].firstclipnode = bm->headnode[0];
		for (j = 1; j < MAX_MAP_HULLS; j++)
		{
			mod->hulls[j].firstclipnode = bm->headnode[j];
			mod->hulls[j].lastclipnode = mod->numclipnodes-1;
		}

		mod->firstmodelsurface = bm->firstface;
		mod->nummodelsurfaces = bm->numfaces;

		VectorCopy (bm->maxs, mod->maxs);
		VectorCopy (bm->mins, mod->mins);

		mod->numleafs = bm->visleafs;

		if (i < mod->numsubmodels-1)
		{	// duplicate the basic information
			char	name[10];

			q_snprintf (name, sizeof(name), "*%i", i+1);
			loadmodel = Mod_FindName (name);
			*loadmodel = *mod;
			strcpy (loadmodel->name, name);
			/* Finished right here; nobody loads a submodel again, and
			 * Mod_FindName just set it to NL_NEEDS_LOADED.  uhexen2-pc83. */
			loadmodel->needload = NL_PRESENT;
			mod = loadmodel;
		}
	}

	/* The directory points into the load buffer, which the caller frees. */
	memset (&mod_bspx, 0, sizeof(mod_bspx));
}
