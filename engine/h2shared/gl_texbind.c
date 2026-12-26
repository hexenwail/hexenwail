/* gl_texbind.c -- texture binding, shaped like a descriptor set
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#include "quakedef.h"
#include "sdl_inc.h"
#include "gl_texbind.h"
#ifdef USE_SDL_GPU
#include "rg_device.h"
#endif

typedef struct {
	GLuint bound[RT_MAX_TEXTURE_UNITS][4];
	GLuint active;
} texture_bindings_t;
_Static_assert(RT_MAX_TEXTURE_UNITS == 21, "Rust texture slot count");
static texture_bindings_t bindings;
extern int h2_rs_activate (texture_bindings_t *, GLuint);
extern int h2_rs_texture (texture_bindings_t *, GLuint, GLenum, GLuint);
extern GLuint h2_rs_edit_texture (const texture_bindings_t *, GLenum);
extern void h2_rs_reset_textures (texture_bindings_t *);

/* The cursor.  Kept private so the invariant in the header -- unit 0 active on
 * return from every entry point -- is this file's problem and nobody else's. */
static void RT_Activate (GLuint slot)
{
	if (!h2_rs_activate (&bindings, slot))
		return;
#ifdef USE_SDL_GPU
	/* No cursor under -gpu: RT_Bind names the unit to the backend. */
	if (R_GPU ())
		return;
#endif
	glActiveTexture_fp (GL_TEXTURE0 + slot);
}

static void RT_Bind (GLuint slot, GLenum target, GLuint texture)
{
#ifdef USE_SDL_GPU
	/* Ahead of the fold below: the backend keeps its own exact table, so a
	 * shadow reset or an untracked target cannot make it guess.  The shadow
	 * still moves, for R_EditBinding. */
	if (R_GPU ())
	{
		RG_BindTexture (slot, target, texture);
		h2_rs_texture (&bindings, slot, target, texture);
		c_texbinds++;
		return;
	}
#endif
	if (!h2_rs_texture (&bindings, slot, target, texture))
		return;

	RT_Activate (slot);
	/* c_texbinds is the im9g measurement: real glBindTexture calls issued
	 * this frame.  It lives here, next to the one surviving call, so the
	 * converted population is counted exactly once and a folded bind is
	 * never counted. */
	c_texbinds++;
	glBindTexture_fp (target, texture);
}

void R_BindTextures (GLuint first, GLsizei count, const GLuint *textures)
{
	GLsizei i;

	for (i = 0; i < count; i++)
		RT_Bind (first + i, GL_TEXTURE_2D, textures[i]);

	RT_Activate (0);
}

void R_BindTextureSlot (GLuint slot, GLuint texture)
{
	RT_Bind (slot, GL_TEXTURE_2D, texture);
	RT_Activate (0);
}

void R_BindTextureTarget (GLuint slot, GLenum target, GLuint texture)
{
	RT_Bind (slot, target, texture);
	RT_Activate (0);
}

void R_BindTextureForEdit (GLenum target, GLuint texture)
{
	RT_Bind (0, target, texture);
	RT_Activate (0);
}

GLuint R_EditBinding (GLenum target)
{
	return h2_rs_edit_texture (&bindings, target);
}

void R_BindImageTexture (GLuint unit, GLuint texture, GLint level, GLboolean layered,
			 GLint layer, GLenum access, GLenum format)
{
#ifdef USE_SDL_GPU
	/* The image unit, shadowed: the dispatch binds what unit N holds at its
	 * stage's storage image N (#340 P5a-2). */
	if (R_GPU ())
	{
		RG_BindImageTexture (unit, texture, level, layered, layer, access, format);
		return;
	}
#endif
	glBindImageTexture_fp (unit, texture, level, layered, layer, access, format);
}

/* Zero is a real binding -- it means "nothing bound" -- so clearing the shadow
 * to zero would claim the units are already unbound when they are not.  Use the
 * sentinel no texture name can take. */
void R_ResetTextureBindings (void)
{
	h2_rs_reset_textures (&bindings);
}

void R_DeleteTextures (GLsizei n, const GLuint *textures)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
	{
		RG_DeleteTextures (n, textures);
		R_ResetTextureBindings ();
		return;
	}
#endif
	glDeleteTextures_fp (n, textures);
	R_ResetTextureBindings ();
}

void R_TexBind_Init (void)
{
	R_ResetTextureBindings ();
	bindings.active = 0;
#ifdef USE_SDL_GPU
	if (R_GPU ())
		return;
#endif
	glActiveTexture_fp (GL_TEXTURE0);
}

void R_TexBind_Shutdown (void)
{
	R_ResetTextureBindings ();
}
