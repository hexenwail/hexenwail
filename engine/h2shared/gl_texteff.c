/* gl_texteff.c -- jsHexen2 TextEff/ effect maps on the GL and SDL_GPU paths
 *
 * Loads a jsHexen2 pack's TextEff/ images and puts them to use: animated
 * underwater caustics, a world detail texture, image crosshairs and the
 * blood screen.  gl_texteff.h has the design; texteff.c the names and the
 * timing, shared with the client's damage hook.  #808.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include "quakedef.h"
#include "img_load.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "gl_texbind.h"
#include "gl_uniforms.h"
#include "texteff.h"
#include "gl_texteff.h"

/* Caustics.  On by default where the pack has frames: it is the same effect
 * r_caustics already draws, with the pack's art in place of the procedural
 * pattern.  0 keeps the procedural one. */
cvar_t	r_caustics_texture = {"r_caustics_texture", "1", CVAR_ARCHIVE};
/* Detail texture: strength 0..1 of the modulate, and repeats per 256 texels
 * of the wall's own texture (caustics.inc DetailUV), so the grain is one size
 * on every wall.  Off by default: it changes how every wall looks. */
cvar_t	r_detail = {"r_detail", "0", CVAR_ARCHIVE};
cvar_t	r_detail_scale = {"r_detail_scale", "8", CVAR_ARCHIVE};
cvar_t	r_detail_alpha = {"r_detail_alpha", "0.5", CVAR_ARCHIVE};
/* Image crosshair: the TextEff/crossNN to draw, -1 for the built-in one.
 * Size multiplies the image's own pixel size, on the crosshair canvas
 * (so scr_crosshairscale applies on top). */
cvar_t	crosshair_image = {"crosshair_image", "-1", CVAR_ARCHIVE};
cvar_t	crosshair_image_size = {"crosshair_image_size", "1", CVAR_ARCHIVE};
cvar_t	crosshair_image_alpha = {"crosshair_image_alpha", "1", CVAR_ARCHIVE};

/* The names jsHexen2 writes to its config.cfg.  Never archived: the
 * Hexenwail name is the one config.cfg keeps (Cvar_RegisterAlias). */
static cvar_t	alias_gl_caustictexture = {"gl_caustictexture", "1", CVAR_NONE};
static cvar_t	alias_gl_causticalpha = {"gl_causticalpha", "0.35", CVAR_NONE};
static cvar_t	alias_gl_detailtexture = {"gl_detailtexture", "0", CVAR_NONE};
static cvar_t	alias_gl_detailscale = {"gl_detailscale", "8", CVAR_NONE};
static cvar_t	alias_gl_detailalpha = {"gl_detailalpha", "0.5", CVAR_NONE};
static cvar_t	alias_crosshairtype = {"crosshairtype", "-1", CVAR_NONE};
static cvar_t	alias_crosshairsize = {"crosshairsize", "1", CVAR_NONE};
static cvar_t	alias_crosshairalpha = {"crosshairalpha", "1", CVAR_NONE};

static GLuint	caust_tex[TEXTEFF_MAX_CAUSTICS];
static int	caust_count;
static GLuint	detail_tex;
static GLuint	cross_tex[TEXTEFF_MAX_CROSSHAIRS];
static int	cross_w[TEXTEFF_MAX_CROSSHAIRS], cross_h[TEXTEFF_MAX_CROSSHAIRS];
static int	cross_count;
static GLuint	blood_tex[TEXTEFF_MAX_BLOOD];
static int	blood_count;

/* What R_TextEff_BindUnits puts on the two units this view; 0 = sentinel. */
static GLuint	cur_caustic, cur_detail;

/* What one sequence's loads are uploaded as, and where the sizes go. */
typedef struct
{
	int	flags;		/* GL_LoadTexture flags; TEX_RGBA and TEX_ALPHA added per image */
	qboolean clamp;		/* a screen image, not a tiled one */
	int	*w, *h;		/* per frame, or NULL */
	int	count, max;
	/* Decode only, upload later (the caustics, re-centred on the whole
	 * set's mean first): the frames are kept here and the "handle"
	 * returned is the frame number plus one. */
	qboolean defer;
	byte	*pixels[TEXTEFF_MAX_CAUSTICS];
	char	names[TEXTEFF_MAX_CAUSTICS][MAX_QPATH];
	qboolean alpha[TEXTEFF_MAX_CAUSTICS];
} texeff_load_t;

static unsigned int R_TextEff_Load (const char *name, void *vctx)
{
	texeff_load_t	*ctx = (texeff_load_t *) vctx;
	byte		*data;
	int		w, h, flags;
	qboolean	has_alpha;
	GLuint		tex;

	data = IMG_LoadExternalTexture (name, &w, &h, &has_alpha);
	if (!data)
		return 0;
	if (ctx->defer)
	{
		if (ctx->count >= ctx->max)
		{
			free (data);
			return 0;
		}
		ctx->pixels[ctx->count] = data;
		ctx->alpha[ctx->count] = has_alpha;
		q_strlcpy (ctx->names[ctx->count], name, MAX_QPATH);
		ctx->w[ctx->count] = w;
		ctx->h[ctx->count] = h;
		return (unsigned int) ++ctx->count;
	}
	flags = ctx->flags | TEX_RGBA;
	if (has_alpha)
		flags |= TEX_ALPHA;
	tex = GL_LoadTexture (name, data, w, h, flags);
	free (data);
	if (!tex || tex == GL_UNUSED_TEXTURE)
		return 0;
	if (ctx->clamp)
	{
		R_BindTextureSlot (0, tex);
		R_TexSetWrap (GL_TEXTURE_2D, tex, GL_CLAMP_TO_EDGE);
	}
	if (ctx->w && ctx->count < ctx->max)
	{
		ctx->w[ctx->count] = w;
		ctx->h[ctx->count] = h;
	}
	ctx->count++;
	return tex;
}

/* The caustic frames: decoded, re-centred on the set's mean luminance
 * (TextEff_CenterOnMean, for the shader's CausticsModulate), uploaded. */
static int R_TextEff_LoadCaustics (void)
{
	static texeff_load_t	c;	/* 64 frame names: off the stack */
	unsigned int		handles[TEXTEFF_MAX_CAUSTICS];
	int			cw[TEXTEFF_MAX_CAUSTICS], ch[TEXTEFF_MAX_CAUSTICS];
	double			sum = 0.0, count = 0.0;
	int			i, n, loaded = 0;
	GLuint			tex;

	memset (&c, 0, sizeof(c));
	c.defer = true;
	c.w = cw;
	c.h = ch;
	c.max = TEXTEFF_MAX_CAUSTICS;
	n = TextEff_LoadSequence ("caust", handles, TEXTEFF_MAX_CAUSTICS, R_TextEff_Load, &c);
	for (i = 0; i < n; i++)
		TextEff_MeanLuma (c.pixels[i], cw[i] * ch[i], &sum, &count);
	for (i = 0; i < n; i++)
	{
		if (count > 0.0)
			TextEff_CenterOnMean (c.pixels[i], cw[i] * ch[i], sum / count);
		tex = GL_LoadTexture (c.names[i], c.pixels[i], cw[i], ch[i],
				      TEX_MIPMAP | TEX_UNCOMPRESSED | TEX_RGBA | (c.alpha[i] ? TEX_ALPHA : 0));
		free (c.pixels[i]);
		/* a frame that failed to upload ends the set, as a missing one does */
		if (loaded == i && tex && tex != GL_UNUSED_TEXTURE)
			caust_tex[loaded++] = tex;
	}
	return loaded;
}

void R_TextEff_Apply (void)
{
	static texeff_load_t	tiled, screen;	/* the deferral arrays: off the stack */

	memset (&tiled, 0, sizeof(tiled));
	tiled.flags = TEX_MIPMAP | TEX_UNCOMPRESSED;
	memset (&screen, 0, sizeof(screen));
	screen.flags = TEX_LINEAR | TEX_UNCOMPRESSED;
	screen.clamp = true;

	/* The names held from before this call were purged with the range
	 * they sat in, or are about to be found again by identifier.  The
	 * uniform side forgets them too, so nothing samples a dead name before
	 * the next R_TextEff_SetupFrame. */
	caust_count = cross_count = blood_count = 0;
	detail_tex = cur_caustic = cur_detail = 0;
	R_SetCausticsTexture (0.0f, 1.0f / TEXTEFF_CAUSTIC_TILE);
	R_SetWorldDetail (0.0f, 1.0f);
	if (cls.state == ca_dedicated)
		return;

	caust_count = R_TextEff_LoadCaustics ();
	detail_tex = R_TextEff_Load (TEXTEFF_DIR "detail", &tiled);

	screen.w = cross_w;
	screen.h = cross_h;
	screen.max = TEXTEFF_MAX_CROSSHAIRS;
	cross_count = TextEff_LoadSequence ("cross", cross_tex, TEXTEFF_MAX_CROSSHAIRS,
					    R_TextEff_Load, &screen);
	screen.w = screen.h = NULL;
	blood_count = TextEff_LoadSequence ("blood", blood_tex, TEXTEFF_MAX_BLOOD,
					    R_TextEff_Load, &screen);

	/* Statics are counted before this runs, and these sit above them.
	 * Print the counts where a field tester's `developer 1` log has them. */
	Con_DPrintf ("TextEff: %d caustic frames, %s, %d crosshairs, %d blood screens\n",
		     caust_count, detail_tex ? "detail texture" : "no detail texture",
		     cross_count, blood_count);
}

void R_TextEff_Counts (int *caustics, int *detail, int *crosshairs, int *blood)
{
	*caustics = caust_count;
	*detail = detail_tex ? 1 : 0;
	*crosshairs = cross_count;
	*blood = blood_count;
}

static void R_TextEff_Status_f (void)
{
	Con_Printf ("TextEff: %d caustic frames (%s), %s (%s), %d crosshairs (crosshair_image %d), "
		    "%d blood screens (%s)\n",
		    caust_count, (caust_count && r_caustics_texture.integer) ? "in use" : "procedural",
		    detail_tex ? "detail texture loaded" : "No detail texture loaded",
		    r_detail.integer ? "on" : "off",
		    cross_count, crosshair_image.integer,
		    blood_count, r_bloodscreen.integer ? "on" : "off");
}

void R_TextEff_Init (void)
{
	Cvar_RegisterVariable (&r_caustics_texture);
	Cvar_RegisterVariable (&r_detail);
	Cvar_RegisterVariable (&r_detail_scale);
	Cvar_RegisterVariable (&r_detail_alpha);
	Cvar_RegisterVariable (&crosshair_image);
	Cvar_RegisterVariable (&crosshair_image_size);
	Cvar_RegisterVariable (&crosshair_image_alpha);

	Cvar_RegisterAlias (&alias_gl_caustictexture, &r_caustics_texture);
	Cvar_RegisterAlias (&alias_gl_causticalpha, &r_caustics_intensity);
	Cvar_RegisterAlias (&alias_gl_detailtexture, &r_detail);
	Cvar_RegisterAlias (&alias_gl_detailscale, &r_detail_scale);
	Cvar_RegisterAlias (&alias_gl_detailalpha, &r_detail_alpha);
	Cvar_RegisterAlias (&alias_crosshairtype, &crosshair_image);
	Cvar_RegisterAlias (&alias_crosshairsize, &crosshair_image_size);
	Cvar_RegisterAlias (&alias_crosshairalpha, &crosshair_image_alpha);

	Cmd_AddCommand ("r_texteff", R_TextEff_Status_f);
}

void R_TextEff_InitProgram (GLuint program)
{
	GLint	loc;

	if (!program)
		return;
	loc = R_ProgramSamplerLoc (program, "u_caustictex");
	R_ProgramSamplerUnit (program, loc, "u_caustictex", TEXEFF_CAUSTIC_TMU);
	loc = R_ProgramSamplerLoc (program, "u_detailtex");
	R_ProgramSamplerUnit (program, loc, "u_detailtex", TEXEFF_DETAIL_TMU);
}

/* v in [lo, hi], or fallback when it is not a number at all: every test is
 * written so NaN fails it (a cvar set to "nan" parses as NaN). */
static float R_TextEff_Clamp (float v, float lo, float hi, float fallback)
{
	if (!(v == v))
		return fallback;
	if (!(v >= lo))
		return lo;
	if (!(v <= hi))
		return hi;
	return v;
}

void R_TextEff_SetupFrame (double time)
{
	float	strength;

	cur_caustic = (r_caustics_texture.integer && caust_count > 0)
		    ? caust_tex[TextEff_CausticFrame (time, caust_count)] : 0;
	R_SetCausticsTexture (cur_caustic ? 1.0f : 0.0f, 1.0f / TEXTEFF_CAUSTIC_TILE);

	strength = R_TextEff_Clamp (r_detail_alpha.value, 0.0f, 1.0f, 0.0f);
	cur_detail = (r_detail.integer && detail_tex && strength > 0.0f) ? detail_tex : 0;
	R_SetWorldDetail (cur_detail ? strength : 0.0f,
			  R_TextEff_Clamp (r_detail_scale.value, 0.01f, 4096.0f, 1.0f));
}

void R_TextEff_BindUnits (void)
{
	R_BindTextureSlot (TEXEFF_CAUSTIC_TMU, cur_caustic ? cur_caustic : gl_solid_white_texture);
	R_BindTextureSlot (TEXEFF_DETAIL_TMU, cur_detail ? cur_detail : gl_solid_white_texture);
}

/* One textured quad over (x, y, w, h) of the current canvas, blended at
 * alpha.  The 2D program alpha-tests at 0.666 for cutout HUD art; these
 * images are soft-edged, so the test comes down to nearly nothing for the
 * draw and goes back after, as Draw_PicAlphaBegin / End do. */
static void R_TextEff_Quad (GLuint tex, float x, float y, float w, float h, float alpha)
{
	Draw_FlushCharBatch ();
	R_BindTextureSlot (0, tex);
	R_SetBlend (true);
	GL_SetAlphaThreshold (0.004f);
	GL_ImmBegin ();
	GL_ImmColor4f (1, 1, 1, alpha);
	GL_ImmTexCoord2f (0, 0);
	GL_ImmVertex2f (x, y);
	GL_ImmTexCoord2f (1, 0);
	GL_ImmVertex2f (x + w, y);
	GL_ImmTexCoord2f (1, 1);
	GL_ImmVertex2f (x + w, y + h);
	GL_ImmTexCoord2f (0, 1);
	GL_ImmVertex2f (x, y + h);
	GL_ImmEnd (GL_QUADS, &gl_shader_2d);
	GL_SetAlphaThreshold (0.666f);
	R_SetBlend (false);
}

qboolean R_TextEff_DrawCrosshair (int x, int y)
{
	int	i = crosshair_image.integer;
	float	s, a, w, h;

	if (i < 0 || i >= cross_count)
		return false;
	s = R_TextEff_Clamp (crosshair_image_size.value, 0.01f, 64.0f, 1.0f);
	a = R_TextEff_Clamp (crosshair_image_alpha.value, 0.0f, 1.0f, 0.0f);
	if (!(a > 0.0f))
		return true;	/* asked for, and asked to be invisible */
	w = cross_w[i] * s;
	h = cross_h[i] * s;
	R_TextEff_Quad (cross_tex[i], x - w * 0.5f, y - h * 0.5f, w, h, a);
	return true;
}

void R_TextEff_DrawBlood (void)
{
	float	a;

	if (!r_bloodscreen.integer || !blood_count || cl.intermission)
		return;
	a = TextEff_BloodStrength (&v_bloodscreen, cl.time, r_bloodscreen_time.value)
	  * R_TextEff_Clamp (r_bloodscreen_alpha.value, 0.0f, 1.0f, 0.0f);
	if (!(a > 0.0f))
		return;
	if (a > 1.0f)
		a = 1.0f;
	GL_SetCanvas (CANVAS_DEFAULT);
	R_TextEff_Quad (blood_tex[v_bloodscreen.pick % blood_count], 0, 0, vid.width, vid.height, a);
}
