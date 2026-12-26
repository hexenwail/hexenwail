/* SPDX-License-Identifier: GPL-2.0-or-later
 * Brush texture storage for gl_model.c and model.c's different texture_t's.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "cl_texture.h"

static void Mod_TextureTable (lump_t *l)
{
	int count, status;

	loadmodel->textures = NULL;
	loadmodel->numtextures = 0;
	if (!l->filelen)
		return;
	status = CL_TextureCount (mod_base + l->fileofs, l->filelen, &count);
	if (status < 0)
		Sys_Error ("Mod_LoadTextures: %s texture lump is too small (%i bytes)", loadmodel->name, l->filelen);
	if (!status)
		Sys_Error ("Mod_LoadTextures: %s has %i textures in a %i byte lump", loadmodel->name, count, l->filelen);
	loadmodel->numtextures = count;
	loadmodel->textures = (texture_t **) Hunk_AllocName (count * sizeof(*loadmodel->textures), "texture");
}

#ifdef WAL_TEXTURES
static void Mod_TryWal (cl_miptex_t *mip)
{
	char name[MAX_QPATH];
	int mark, version, status;
	const byte *data;

	q_snprintf (name, sizeof(name), "textures/%.16s.wal", mip->name);
	if (name[sizeof(WAL_EXT_DIRNAME)] == '*')
		name[sizeof(WAL_EXT_DIRNAME)] = WAL_REPLACE_ASTERIX;
	mark = Hunk_LowMark ();
	data = (const byte *) FS_LoadHunkFile (name, NULL);
	if (!data)
		return;
	status = CL_TextureWal (data, fs_filesize, &version, mip);
	if (status == CL_TEX_OK)
		return;
	Hunk_FreeToLowMark (mark);
	if (status == CL_TEX_BAD_WAL)
		Sys_Printf ("Mod_LoadTextures: %s is not a valid WAL file\n", name);
	else if (status == CL_TEX_WAL_VERSION)
		Sys_Printf ("Mod_LoadTextures: WAL file %s has unsupported version (%d)\n", name, version);
	else
		Sys_Printf ("Texture %s is not 16 aligned", name);
}
#endif

static texture_t *Mod_ReadTexture (lump_t *l, int i, int external, const byte *remap, cl_miptex_t *mip)
{
	int j, offset;
	texture_t *tx;

	switch (CL_TextureRead (mod_base + l->fileofs, l->filelen, i, &offset, mip))
	{
	case CL_TEX_MISSING:
		return NULL;
	case CL_TEX_OUTSIDE:
		Con_DPrintf ("%s: texture %i offset %i is outside the lump\n", loadmodel->name, i, offset);
		return NULL;
	case CL_TEX_UNALIGNED:
		Sys_Error ("Texture %.16s is not 16 aligned", mip->name);
	case CL_TEX_OVERSIZE:
		Con_Printf ("%s: texture %.16s is %ux%u, ignored\n", loadmodel->name, mip->name, mip->width, mip->height);
		return NULL;
	}
	if (mip->available < mip->pixels)
		Con_DPrintf ("%s: texture %.16s extends past the end of the lump\n", loadmodel->name, mip->name);
	for (j = 0; j < MIPLEVELS; j++)
		if (mip->repaired & (1 << j))
			Con_DPrintf ("%s: texture %.16s mip %i offset is out of range\n", loadmodel->name, mip->name, j);
#ifdef WAL_TEXTURES
	if (external)
		Mod_TryWal (mip);
#else
	(void) external;
#endif
	tx = (texture_t *) Hunk_AllocName (sizeof(*tx) + mip->pixels, "texture");
	loadmodel->textures[i] = tx;
	memcpy (tx->name, mip->name, sizeof(tx->name));
	tx->name[sizeof(tx->name) - 1] = '\0';
	tx->width = mip->width;
	tx->height = mip->height;
	for (j = 0; j < MIPLEVELS; j++)
		tx->offsets[j] = sizeof(*tx) + mip->offsets[j];
	CL_TexturePixels (mip, (byte *)(tx + 1), remap);
	return tx;
}

static void Mod_SequenceTextures (void)
{
	int i, j, n;
	cl_texframe_t frames[20];

	for (i = 0; i < loadmodel->numtextures; i++)
	{
		texture_t **textures = loadmodel->textures + i;
		texture_t *first = textures[0];
		if (!first || first->name[0] != '+' || first->anim_next)
			continue;
		n = CL_TextureAnimation (textures, loadmodel->numtextures - i, frames);
		if (n == -1)
			Sys_Error ("Bad animating texture %s", first->name);
		if (n < 0)
			Sys_Error ("Missing frame %i of %s", -2 - n, first->name);
		for (j = 0; j < n; j++)
		{
			const cl_texframe_t *frame = &frames[j];
			texture_t *tx = textures[frame->index];
			tx->anim_total = frame->total;
			tx->anim_min = frame->min;
			tx->anim_max = frame->max;
			tx->anim_next = textures[frame->next];
			if (frame->alternate >= 0)
				tx->alternate_anims = textures[frame->alternate];
		}
	}
}
