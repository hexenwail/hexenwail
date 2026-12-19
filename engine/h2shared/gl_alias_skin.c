/* gl_alias_skin.c -- material maps and external skins for alias models
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#include "quakedef.h"
#include "gl_model.h"
#include "img_load.h"
#include "gl_shader.h"
#include "envmap.h"

/* Even embedded BSP and MDL art can have sidecars. Mesh models use the
 * resolved skin path. Keep the GL cache key distinct for each encoding. */
void Mod_LoadMaterialMaps (const char *name, const char *modelname,
			   GLuint *norm_out, GLuint *gloss_out, qboolean *orm_out)
{
	imgreplace_t	mat;
	char		matname[MAX_QPATH];

	*norm_out = *gloss_out = 0;
	*orm_out = false;
	if (!r_materialmaps.integer)
		return;

	if (strlen (name) + sizeof("_norm") <= sizeof(matname) &&
	    IMG_LoadReplacementNormal (name, modelname, &mat))
	{
		q_snprintf (matname, sizeof(matname), "%s_norm", name);
		/* The _bump conversion stores height in alpha. */
		*norm_out = GL_LoadReplacement (matname, &mat, TEX_MIPMAP | TEX_ALPHA);
		IMG_FreeReplacement (&mat);
	}
	if (IMG_LoadReplacementSpecular (name, modelname, &mat, orm_out))
	{
		q_snprintf (matname, sizeof(matname), "%s%s", name, *orm_out ? "_orm" : "_gloss");
		*gloss_out = GL_LoadReplacement (matname, &mat, TEX_MIPMAP);
		IMG_FreeReplacement (&mat);
	}
}

/* DarkPlaces' reflection mask (#31), under the same switch as the other
 * material sidecars: a model skin only, so no modelname, and compressed
 * containers allowed like _gloss, which it stands beside. */
GLuint Mod_LoadReflectMap (const char *name)
{
	imgreplace_t	mat;
	char		matname[MAX_QPATH];
	GLuint		tex = 0;

	if (!r_materialmaps.integer || !EnvMap_MaskName (matname, sizeof(matname), name))
		return 0;
	if (IMG_LoadReplacement (matname, NULL, true, &mat))
	{
		tex = GL_LoadReplacement (matname, &mat, TEX_MIPMAP);
		IMG_FreeReplacement (&mat);
	}
	return tex;
}

/* Exporters may include the source art extension. IMG_LoadExternalTexture
 * appends its own, so drop it, but leave dots in directories alone. */
static void SkinBaseName (char *path, const char *name)
{
	const char *slash = strrchr (name, '/');
	const char *dot = strrchr (slash ? slash : name, '.');
	size_t len = dot ? (size_t)(dot - name) : strlen (name);

	if (len >= MAX_QPATH)
		len = 0;
	memcpy (path, name, len);
	path[len] = '\0';
}

void Mod_LoadMeshSkin (aliashdr_t *hdr, const char *modelname, const char *shader)
{
	if (shader)
		SkinBaseName (hdr->mesh_skin, shader);
	hdr->numskins = 1;
	hdr->mesh_skin_pending = true;
	if (!r_texture_streaming.integer)
		Mod_EnsureMeshSkin (hdr, modelname);
}

void Mod_EnsureMeshSkin (aliashdr_t *hdr, const char *modelname)
{
	char		fallback[MAX_QPATH];
	const char	*path = hdr->mesh_skin;
	byte		*rgba;
	int		w, h, i;
	qboolean	has_alpha, orm = false;
	GLuint		tex, fbtex = 0, norm = 0, gloss = 0, reflect = 0;

	if (!hdr->mesh_skin_pending)
		return;
	hdr->mesh_skin_pending = false;
	rgba = path[0] ? IMG_LoadExternalTexture (path, &w, &h, &has_alpha) : NULL;
	/* A converted MD3 often names an unresolvable Quake III shader but
	 * ships the image alongside the model. MD5 names only its material. */
	if (!rgba && hdr->poseverttype == PV_MD3)
	{
		SkinBaseName (fallback, modelname);
		if (fallback[0] && strcmp (fallback, path))
		{
			path = fallback;
			rgba = IMG_LoadExternalTexture (path, &w, &h, &has_alpha);
		}
	}

	if (rgba)
	{
		imgreplace_t glow;

		tex = GL_LoadTexture (path, rgba, w, h,
				      TEX_MIPMAP | TEX_RGBA | (has_alpha ? TEX_ALPHA : 0));
		free (rgba);

		/* RGBA has no palette fullbrights. Load the glow regardless of
		 * gl_fullbrights: the draw pass checks it every frame. */
		if (strlen (path) + sizeof("_glow") <= MAX_QPATH && IMG_LoadReplacementGlow (path, NULL, &glow))
		{
			char fbname[MAX_QPATH];

			q_snprintf (fbname, sizeof(fbname), "%s_fb", path);
			fbtex = GL_LoadReplacement (fbname, &glow, TEX_MIPMAP | TEX_ALPHA);
			IMG_FreeReplacement (&glow);
		}
		Mod_LoadMaterialMaps (path, NULL, &norm, &gloss, &orm);
		reflect = Mod_LoadReflectMap (path);
	}
	else
	{
		/* The draw path binds a texture unconditionally. Object 0 is
		 * undefined in a core profile, so use the white sentinel. */
		Con_DPrintf ("%s: no skin image for %s (shader \"%s\")\n",
			     hdr->poseverttype == PV_MD3 ? "MD3" : "MD5", modelname, hdr->mesh_skin);
		tex = gl_solid_white_texture;
	}
	if (!tex)
		return;

	/* All alias draw paths index the animation slot by time, even for
	 * a single skin. A missing slot would flicker three frames in four. */
	for (i = 0; i < 4; i++)
	{
		hdr->gl_texturenum[0][i] = tex;
		hdr->gl_fb_texturenum[0][i] = fbtex;
		hdr->gl_norm_texturenum[0][i] = norm;
		hdr->gl_gloss_texturenum[0][i] = gloss;
		hdr->gl_orm[0][i] = orm;
		hdr->gl_reflect_texturenum[0][i] = reflect;
	}
}
