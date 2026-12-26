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

/* Frozen gl_model.c alias reader for differential testing. */
static vec3_t aliasmins, aliasmaxs;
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
		mod->pending_skins = malloc (bytes);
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

