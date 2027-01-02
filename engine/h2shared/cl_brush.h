/* SPDX-License-Identifier: GPL-2.0-or-later
 * Client BSP storage and renderer calls shared by gl_model.c and model.c.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * brush.rs owns the format, load order and geometry. Do not call the hunk,
 * renderer or error machinery through Rust: any of them can longjmp.
 */
#ifndef CL_BRUSH_H
#define CL_BRUSH_H

#include <stddef.h>
#include <stdint.h>

typedef struct { int lump, count, stride; } brush_step_t;
typedef struct {
	int plane, flags, first, count, texinfo;
	byte styles[MAXLIGHTMAPS];
	int lightofs;
} brush_face_t;

typedef struct {
	const mvertex_t *vertices;
	const medge_t *edges;
	const int *surfedges;
	int nvertices, nedges, nsurfedges;
} brush_winding_t;
extern int CL_BrushLighting (const brush_winding_t *, int, int, const float [2][4], int, int,
		int *, int *, const bspx_facelm_t *, void *, byte *, long long *);
extern int CL_BrushSamples (int, int, const byte *, long long, long);

extern int CL_BrushPlan (const void *, long, int, dheader_t *, brush_step_t *);
extern int CL_BrushArray (const brush_step_t *, const byte *, void *, msurface_t *, size_t, int);
extern int CL_BrushTexinfo (const byte *, float [2][4], float *, texture_t **, int, texture_t *, texture_t **, int *);
extern int CL_BrushFace (const byte *, int, int, int, brush_face_t *);
extern int CL_BrushVisHeader (const byte *, long, const char *);
extern int CL_BrushVisLength (const byte *, int, int);
extern int CL_BrushLeaves (const byte *, int, int, mleaf_t *, byte *, int, msurface_t **, int, size_t, int);
extern int CL_BrushClips (const byte *, const brush_step_t *, mclipnode_t *, int, int);
extern int CL_BrushNodes (const byte *, const brush_step_t *, mnode_t *, mplane_t *, int,
		mleaf_t *, int, int, mclipnode_t *, int);
extern int CL_BrushModelStride (const byte *, int, int, int, int, int);
extern int CL_BrushModels (const byte *, int, int, dmodel_t *, int, int, int);
extern float CL_BrushHulls (hull_t *, const dmodel_t *, mplane_t *, mclipnode_t *, int, int, int);
extern float CL_BrushRadius (const vec3_t, const vec3_t);

#ifdef GL_MODEL_H
static float RadiusFromBounds (const vec3_t mins, const vec3_t maxs)
{
	return CL_BrushRadius (mins, maxs);
}

static byte *Mod_FaceSamples (const msurface_t *s, long long lightofs)
{
	if (lightofs == -1)
		return NULL;
	if (!loadmodel->lightdata) /* Offset-only marker; R_BuildLightMap checks lightdata. */
		return (byte *)(uintptr_t)(lightofs * 3);
	if (!CL_BrushSamples (SURF_LMWIDTH (s), SURF_LMHEIGHT (s), s->styles, lightofs, mod_lightsamples))
	{
		Con_DPrintf ("%s: a face lightmap at %ld runs outside the %ld light samples\n",
			     loadmodel->name, (long)lightofs, mod_lightsamples);
		return NULL;
	}
	return loadmodel->lightdata + (lightofs * 3);
}
#else
static bspx_lmlumps_t mod_lmlumps;
#endif

static void Mod_FaceLighting (msurface_t *s, long surfnum, const byte *styles, int lightofs)
{
	const brush_winding_t winding = {
		loadmodel->vertexes, loadmodel->edges, loadmodel->surfedges,
		loadmodel->numvertexes, loadmodel->numedges, loadmodel->numsurfedges
	};
	int kind;
	long long offset = lightofs;
#ifdef GL_MODEL_H
	const int limit = MAX_SURFACE_LIGHTMAP;
	bspx_facelm_t face, *override_lm = NULL;
	msurflm_t *lm = mod_facelms ? &mod_facelms[surfnum] : NULL;
	if (mod_lmlumps.shifts || mod_lmlumps.offsets || mod_lmlumps.styles || mod_lmlumps.decoupled)
	{
		BSPX_FaceLightmap (&mod_lmlumps, surfnum, lightofs, &face);
		override_lm = &face;
	}
#else
	const int limit = 17; /* software: 256 texture units at 16 per luxel */
	const bspx_facelm_t *override_lm = NULL;
	void *lm = NULL;
#endif
	memcpy (s->styles, styles, MAXLIGHTMAPS);
	kind = CL_BrushLighting (&winding, s->firstedge, s->numedges, s->texinfo->vecs,
			s->texinfo->flags, limit, s->texturemins, s->extents, override_lm, lm, s->styles, &offset);
	switch (kind)
	{
	case -1: Sys_Error ("CalcSurfaceExtents: invalid face edges in %s", loadmodel->name);
	case -2: Sys_Error ("CalcSurfaceExtents: invalid edge in %s", loadmodel->name);
	case -3: Sys_Error ("CalcSurfaceExtents: invalid edge vertex in %s", loadmodel->name);
	case -4: Sys_Error ("Bad surface extents");
	}
#ifdef GL_MODEL_H
	s->lm = (kind == 1 || kind == 2) ? lm : NULL;
	if (kind == 1)
		mod_lmshifted++;
	else if (kind == 2 && offset != -1)
		mod_lmdecoupled++;
	else if (kind == 3)
	{
		Con_DPrintf ("%s: face %ld: its BSPX lightmap cannot be used, so its own is\n", loadmodel->name, surfnum);
		mod_lmfellback++;
	}
	s->samples = Mod_FaceSamples (s, offset);
#else
	s->samples = BSPX_MonoSamples (&mod_lmlumps, surfnum, lightofs, s->styles,
			s->extents, loadmodel->lightdata, mod_lightsamples);
#endif
}

/* The hunk takes an int, including room for its header and alignment. */
static void *Mod_BrushAlloc (size_t count, size_t width, const char *name)
{
	if (count > (INT_MAX - 64) / width)
		Sys_Error ("%s: %s lump too large in %s", __thisfunc__, name, loadmodel->name);
	return Hunk_AllocName ((int)(count * width), name);
}

static void Mod_BrushFaces (const byte *in, const brush_step_t *step)
{
	int i;
	loadmodel->numsurfaces = step->count;
	loadmodel->surfaces = Mod_BrushAlloc (step->count, sizeof(msurface_t), "faces");
#ifdef GL_MODEL_H
	Mod_SetupBSPXLightmaps (step->count);
#else
	BSPX_LightmapLumps (&mod_bspx, step->count, &mod_lmlumps);
#endif
	for (i = 0; i < step->count; i++, in += step->stride)
	{
		brush_face_t face;
		msurface_t *s = &loadmodel->surfaces[i];
		if (!CL_BrushFace (in, step->stride, loadmodel->numplanes, loadmodel->numtexinfo, &face))
			Sys_Error ("%s: invalid face plane or texinfo in %s", __thisfunc__, loadmodel->name);
		s->firstedge = face.first;
		s->numedges = face.count;
		s->flags = face.flags;
		s->plane = &loadmodel->planes[face.plane];
		s->texinfo = &loadmodel->texinfo[face.texinfo];
		Mod_FaceLighting (s, i, face.styles, face.lightofs);
#ifdef GL_MODEL_H
		s->samples_hdr = (loadmodel->lightdata_hdr && s->samples && loadmodel->lightdata)
			? loadmodel->lightdata_hdr + (s->samples - loadmodel->lightdata) / 3 : NULL;
#endif
		Mod_SetDrawingFlags (s);
	}
#ifdef GL_MODEL_H
	if (mod_facelms)
		Con_Diagf (MAP, "BSPX lightmaps: %s\n"
			   "  Scaled faces: %s\n  Independent axes: %s\n  Original lightmaps used: %s\n",
			   loadmodel->name, Con_Count (mod_lmshifted), Con_Count (mod_lmdecoupled), Con_Count (mod_lmfellback));
	mod_facelms = NULL;
#endif
	memset (&mod_lmlumps, 0, sizeof(mod_lmlumps));
}

static void Mod_LoadEntities (const byte *data, int len)
{
	if (external_ents.integer)
	{
		char path[MAX_QPATH], *ents;
		unsigned int path_id;
		int mark = Hunk_LowMark ();
		COM_StripExtension (loadmodel->name, path, sizeof(path));
		q_strlcat (path, ".ent", sizeof(path));
		Con_Tracef ("Checking for %s\n", path);
		ents = (char *) FS_LoadHunkFile (path, &path_id);
		if (ents && path_id >= loadmodel->path_id)
		{
			loadmodel->entities = ents;
			entity_file_size = fs_filesize;
			Con_Diagf (MAP, "External entities: %s\n", path);
			return;
		}
		if (ents)
		{
			Hunk_FreeToLowMark (mark);
			Con_DPrintf ("ignored %s from a gamedir with lower priority\n", path);
		}
	}
	entity_file_size = len;
	loadmodel->entities = NULL;
	if (len)
	{
		/* A BSP's entity lump need not contain the terminating NUL. */
		loadmodel->entities = Mod_BrushAlloc ((size_t)len + 1, 1, "entities");
		memcpy (loadmodel->entities, data, len);
		loadmodel->entities[len] = '\0';
	}
}

static qboolean Mod_BrushLeaves (mleaf_t *leafs, const byte *in, int count, int stride, byte *vis, int vislen)
{
#ifdef GL_MODEL_H
	const int underwater = SURF_UNDERWATER;
#else
	const int underwater = 0;
#endif
	if (!CL_BrushLeaves (in, count, stride, leafs, vis, vislen, loadmodel->marksurfaces,
			loadmodel->nummarksurfaces, offsetof(msurface_t, flags), underwater))
		return false;
	loadmodel->leafs = leafs;
	loadmodel->numleafs = count;
	loadmodel->visdata = vis;
	return true;
}

/* A vispatch replaces both visdata and its addressing leaf array. Try it
 * before allocating either embedded lump, and roll back the pair together. */
static qboolean Mod_ExternalVis (void)
{
	char path[MAX_QPATH];
	unsigned int path_id;
	fshandle_t fh;
	byte header[36], word[4], *vis, *leaves;
	mleaf_t *out;
	const char *name = COM_SkipPath (loadmodel->name);
	int mark, scratch, left, vislen, leaflen;
	qboolean ok = false;

	q_snprintf (path, sizeof(path), "maps/%s.vis", loadname);
	if (FS_OpenFileHandle (path, &fh, &path_id) < 0)
	{
		q_snprintf (path, sizeof(path), "%s.vis", fs_gamedir_nopath);
		if (FS_OpenFileHandle (path, &fh, &path_id) < 0)
			return false;
	}
	if (path_id < loadmodel->path_id)
	{
		FS_fclose (&fh);
		Con_DPrintf ("ignored %s from a gamedir with lower priority\n", path);
		return false;
	}
	Con_Tracef ("External visibility file: %s\n", path);
	mark = Hunk_LowMark ();
	while (FS_fread (header, 1, sizeof(header), &fh) == sizeof(header))
	{
		left = CL_BrushVisHeader (header, fh.length - FS_ftell (&fh), name);
		if (left < 0)
		{
			if (FS_fseek (&fh, -left, SEEK_CUR))
				break;
			continue;
		}
		if (!left || FS_fread (word, 1, 4, &fh) != 4)
			break;
		vislen = CL_BrushVisLength (word, left, false);
		if (!vislen)
			break;
		vis = Mod_BrushAlloc (vislen, 1, "EXT_VIS");
		if (FS_fread (vis, 1, vislen, &fh) != (size_t)vislen || FS_fread (word, 1, 4, &fh) != 4)
			break;
		leaflen = CL_BrushVisLength (word, left - 4 - vislen, true);
		if (!leaflen)
			break;
		out = Mod_BrushAlloc (leaflen / sizeof(dleaf_t), sizeof(*out), "leafs");
		scratch = Hunk_LowMark ();
		leaves = Mod_BrushAlloc (leaflen, 1, "EXT_LEAF");
		if (FS_fread (leaves, 1, leaflen, &fh) != (size_t)leaflen)
			break;
		ok = Mod_BrushLeaves (out, leaves, leaflen / sizeof(dleaf_t), sizeof(dleaf_t), vis, vislen);
		Hunk_FreeToLowMark (scratch);
		break;
	}
	FS_fclose (&fh);
	if (ok)
		Con_Diagf (MAP, "Visibility: external data\n");
	else
	{
		Hunk_FreeToLowMark (mark);
		Con_DPrintf ("External VIS data failed, using standard vis.\n");
	}
	return ok;
}

static void Mod_BrushModels (qmodel_t *mod, const byte *data, int len)
{
	int i, status;
	int stride = CL_BrushModelStride (data, len, mod->numsurfaces, mod->numleafs, mod->numnodes, mod->numclipnodes);
	if (!stride)
		Sys_Error ("Mod_LoadSubmodels: funny lump size in %s", mod->name);
	mod->numsubmodels = len / stride;
	mod->submodels = Mod_BrushAlloc (mod->numsubmodels, sizeof(dmodel_t), "submodels");
	status = CL_BrushModels (data, mod->numsubmodels, stride, mod->submodels, mod->numnodes, mod->numsurfaces, mod->numleafs);
	if (status < 0)
		Sys_Error ("Mod_LoadBrushModel: invalid world BSP root for %s", mod->name);
	if (!status)
		Sys_Error ("%s: invalid submodel in %s", __thisfunc__, mod->name);
	if (stride == BSP_SUBMODEL_STRIDE_Q1)
		Con_Printf ("%s: Quake BSP; every clip hull but the point one is the player's\n", mod->name);
	mod->numframes = 2;
#ifndef GL_MODEL_H
	mod->flags = 0;
#endif
	BSP_Hull4Bounds (mod->hulls[4].clip_mins, mod->hulls[4].clip_maxs);
	for (i = 0; i < mod->numsubmodels; i++)
	{
		const dmodel_t *bm = &mod->submodels[i];
		if (i)
		{
			char name[16];
			q_snprintf (name, sizeof(name), "*%i", i);
			loadmodel = Mod_FindName (name);
			*loadmodel = *mod;
			strcpy (loadmodel->name, name);
			loadmodel->needload = NL_PRESENT;
			mod = loadmodel;
		}
		mod->radius = CL_BrushHulls (mod->hulls, bm, mod->planes, mod->clipnodes,
				mod->numnodes, mod->numclipnodes, stride == BSP_SUBMODEL_STRIDE_Q1);
		mod->firstmodelsurface = bm->firstface;
		mod->nummodelsurfaces = bm->numfaces;
		VectorCopy (bm->maxs, mod->maxs);
		VectorCopy (bm->mins, mod->mins);
		mod->numleafs = bm->visleafs;
#ifdef GL_MODEL_H
		mod->has_sky_surf = false;
		for (int j = 0; j < bm->numfaces; j++)
			if (mod->surfaces[bm->firstface + j].flags & SURF_DRAWSKY)
			{
				mod->has_sky_surf = true;
				break;
			}
#endif
	}
}

static void Mod_LoadBrushModel (qmodel_t *mod, void *buffer, long filesize)
{
	dheader_t header;
	brush_step_t steps[HEADER_LUMPS];
	const int wide = sizeof(mclipnode_t) == sizeof(dclipnode2_t);
	qboolean patched = false;
	int i, status;

	Mod_ClearVisCache ();
	mod->type = mod_brush;
	status = CL_BrushPlan (buffer, filesize, wide, &header, steps);
	if (status == -1)
		Sys_Error ("%s: %s is too small to be a BSP (%ld bytes)", __thisfunc__, mod->name, filesize);
	if (status == -2)
		Sys_Error ("%s: %s has unsupported version %i", __thisfunc__, mod->name, header.version);
	if (status > 0)
	{
		const lump_t *l = &header.lumps[status - 1];
		Sys_Error ("%s: %s lump %i (%i+%i) is outside the file (%ld bytes)",
			__thisfunc__, mod->name, status - 1, l->fileofs, l->filelen, filesize);
	}
	mod_base = buffer;
	status = BSPX_Setup (&mod_bspx, buffer, filesize, (const int *)header.lumps, HEADER_LUMPS);
	if (status == BSPX_BAD)
		Con_Printf ("%s: BSPX lump directory runs past the end of the file; ignored\n", mod->name);
#ifdef GL_MODEL_H
	if (status == BSPX_OK)
		Con_Diagf (MAP, "%s: %d BSPX lumps\n", mod->name, mod_bspx.numlumps);
	loadmodel->haslitwater = false;
	loadmodel->haslit = false;
#endif
	for (i = 0; i < HEADER_LUMPS; i++)
	{
		const brush_step_t *step = &steps[i];
		lump_t *l = &header.lumps[step->lump];
		const byte *data = l->filelen ? mod_base + l->fileofs : mod_base;
		int n = step->count;
		void *array = NULL;
		if (n < 0 && !(step->lump == LUMP_LEAFS && patched))
			Sys_Error ("%s: funny lump size in %s (lump %d)", __thisfunc__, mod->name, step->lump);
		switch (step->lump)
		{
		case LUMP_VERTEXES:
			mod->numvertexes = n;
			array = mod->vertexes = Mod_BrushAlloc (n, sizeof(mvertex_t), "vertexes");
			break;
		case LUMP_EDGES:
			mod->numedges = n;
			array = mod->edges = Mod_BrushAlloc (n + 1, sizeof(medge_t), "edges");
			break;
		case LUMP_SURFEDGES:
			mod->numsurfedges = n;
			array = mod->surfedges = Mod_BrushAlloc (n, sizeof(int), "surfedges");
			break;
		case LUMP_TEXTURES:
			Mod_LoadTextures (l);
			break;
		case LUMP_LIGHTING:
			Mod_LoadLighting (l);
#ifdef GL_MODEL_H
			Mod_LoadHDRLighting (l);
			Mod_LoadDeluxemap ();
#endif
#ifdef BSPX_LIGHTGRID_H
			Mod_LoadLightGrid ();
#endif
			break;
		case LUMP_PLANES:
			mod->numplanes = n;
			array = mod->planes = Mod_BrushAlloc (n, 2 * sizeof(mplane_t), "planes");
			break;
		case LUMP_TEXINFO:
			mod->numtexinfo = n;
			mod->texinfo = Mod_BrushAlloc (n, sizeof(mtexinfo_t), "texture");
			for (int j = 0; j < n; j++, data += step->stride)
			{
				mtexinfo_t *t = &mod->texinfo[j];
#ifdef GL_MODEL_H
				float *adjust = NULL;
#else
				float *adjust = &t->mipadjust;
#endif
				if (!CL_BrushTexinfo (data, t->vecs, adjust, mod->textures, mod->numtextures,
						r_notexture_mip, &t->texture, &t->flags))
					Sys_Error ("miptex >= loadmodel->numtextures");
			}
			break;
		case LUMP_FACES:
			Mod_BrushFaces (data, step);
			break;
		case LUMP_MARKSURFACES:
			mod->nummarksurfaces = n;
			array = mod->marksurfaces = Mod_BrushAlloc (n, sizeof(msurface_t *), "marksurfaces");
			break;
		case LUMP_VISIBILITY:
			/* The sidecar format cannot describe BSP2 leaves or inactive worlds. */
			patched = header.version == BSPVERSION && external_vis.integer && sv.modelname[0]
				&& !q_strcasecmp (loadname, sv.name) && Mod_ExternalVis ();
			if (!patched)
			{
				mod->visdata = n ? Mod_BrushAlloc (n, 1, "vis") : NULL;
				if (n) memcpy (mod->visdata, data, n);
			}
			break;
		case LUMP_LEAFS:
			if (!patched)
			{
				mleaf_t *out = Mod_BrushAlloc (n, sizeof(*out), "leafs");
				if (!Mod_BrushLeaves (out, data, n, step->stride, mod->visdata, header.lumps[LUMP_VISIBILITY].filelen))
					Sys_Error ("%s: invalid leaf in %s", __thisfunc__, mod->name);
			}
			Mod_ClassifyLiquidTextures (mod);
#ifdef GL_MODEL_H
			GL_FinishTurbSurfaces (mod);
#endif
			break;
		case LUMP_NODES:
			mod->numnodes = n;
			mod->nodes = Mod_BrushAlloc (n, sizeof(mnode_t), "nodes");
			mod->hulls[0].clipnodes = Mod_BrushAlloc (n, sizeof(mclipnode_t), "hull0");
			if (!CL_BrushNodes (data, step, mod->nodes, mod->planes, mod->numplanes,
					mod->leafs, mod->numleafs, mod->numsurfaces, mod->hulls[0].clipnodes, wide))
				Sys_Error ("%s: invalid BSP tree in %s", __thisfunc__, mod->name);
			break;
		case LUMP_CLIPNODES:
			mod->numclipnodes = n;
			mod->clipnodes = Mod_BrushAlloc (n, sizeof(mclipnode_t), "clipnodes");
			if (!CL_BrushClips (data, step, mod->clipnodes, wide, mod->numplanes))
				Sys_Error ("%s: invalid clipnode in %s", __thisfunc__, mod->name);
			break;
		case LUMP_ENTITIES:
			Mod_LoadEntities (data, n);
			break;
		case LUMP_MODELS:
			Mod_BrushModels (mod, data, n);
			break;
		}
		if (array && !CL_BrushArray (step, data, array, mod->surfaces, sizeof(msurface_t), mod->numsurfaces))
			Sys_Error ("%s: bad surface number", __thisfunc__);
	}
	/* The directory points into the load buffer, which the caller frees. */
	memset (&mod_bspx, 0, sizeof(mod_bspx));
}

#endif
