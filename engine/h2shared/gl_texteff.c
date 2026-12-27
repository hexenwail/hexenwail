/* gl_texteff.c -- jsHexen2 TextEff/ effect maps on the GL and SDL_GPU paths
 *
 * Loads a jsHexen2 pack's TextEff/ images and puts them to use: animated
 * underwater caustics, a world detail texture, image crosshairs and the
 * blood screen.  gl_texteff.h has the design; texteff.rs the names and the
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
#include "menu_pointer.h"

/* Caustics.  On by default where the pack has frames: it is the same effect
 * r_caustics already draws, with the pack's art in place of the procedural
 * pattern.  0 keeps the procedural one; 2 uses jsHexen2's timing. */
cvar_t	r_caustics_texture = {"r_caustics_texture", "1", CVAR_ARCHIVE};
static cvar_t	r_caustics_surface = {"r_caustics_surface", "0", CVAR_ARCHIVE};
/* Detail texture: strength 0..1 of the modulate, and repeats per 256 texels
 * of the wall's own texture (caustics.inc DetailUV), so the grain is one size
 * on every wall.  Off by default: it changes how every wall looks. */
cvar_t	r_detail = {"r_detail", "0", CVAR_ARCHIVE};
cvar_t	r_detail_scale = {"r_detail_scale", "8", CVAR_ARCHIVE};
cvar_t	r_detail_alpha = {"r_detail_alpha", "0.5", CVAR_ARCHIVE};
cvar_t	r_water_reflection = {"r_water_reflection", "0", CVAR_ARCHIVE};
/* Image crosshair: zero-based in the loaded set, -1 for the built-in one.
 * Native size multiplies the image on the crosshair canvas.  A nonempty
 * crosshairsize overrides it with a square in framebuffer pixels. */
cvar_t	crosshair_image = {"crosshair_image", "-1", CVAR_ARCHIVE};
cvar_t	crosshair_image_size = {"crosshair_image_size", "1", CVAR_ARCHIVE};
cvar_t	crosshair_image_pixels = {"crosshair_image_pixels", "", CVAR_ARCHIVE};
cvar_t	crosshair_image_alpha = {"crosshair_image_alpha", "1", CVAR_ARCHIVE};

/* Shiny / rusty world surfaces (#809).  Off by default: they change how
 * every classified wall looks.  The other values are jsHexen2's defaults. */
cvar_t	r_shiny = {"r_shiny", "0", CVAR_ARCHIVE};
cvar_t	r_shiny_normalize = {"r_shiny_normalize", "1", CVAR_ARCHIVE};
cvar_t	r_shiny_distance = {"r_shiny_distance", "0.5", CVAR_ARCHIVE};
/* Indexed by TEXEFF_SHINY_*: glass, metal, rusted metal, cracked, stone. */
cvar_t	r_shiny_alpha[TEXEFF_SHINY_GROUPS] = {
	{"r_shiny_glass_alpha", "0.6", CVAR_ARCHIVE},
	{"r_shiny_metal_alpha", "0.9", CVAR_ARCHIVE},
	{"r_shiny_rusted_alpha", "0.6", CVAR_ARCHIVE},
	{"r_shiny_cracked_alpha", "0.5", CVAR_ARCHIVE},
	{"r_shiny_alpha", "0.6", CVAR_ARCHIVE}
};
cvar_t	r_shiny_scale[TEXEFF_SHINY_GROUPS] = {
	{"r_shiny_glass_scale", "8", CVAR_ARCHIVE},
	{"r_shiny_metal_scale", "6", CVAR_ARCHIVE},
	{"r_shiny_rusted_scale", "4", CVAR_ARCHIVE},
	{"r_shiny_cracked_scale", "1", CVAR_ARCHIVE},
	{"r_shiny_scale", "2", CVAR_ARCHIVE}
};
cvar_t	r_rusty = {"r_rusty", "0", CVAR_ARCHIVE};
/* Indexed by TEXEFF_RUSTY_*: glass, metal, stone. */
cvar_t	r_rusty_scale[TEXEFF_RUSTY_GROUPS] = {
	{"r_rusty_glass_scale", "0.5", CVAR_ARCHIVE},
	{"r_rusty_metal_scale", "1", CVAR_ARCHIVE},
	{"r_rusty_scale", "0.5", CVAR_ARCHIVE}
};
/* Chrome alias models (#809): the master switch, off by default, the six
 * strengths by TEXEFF_CHROMEGROUP_*, and the sixteen uv scales by the rule's
 * scale index (TextEff_ChromeScaleName). */
cvar_t	r_chrome = {"r_chrome", "0", CVAR_ARCHIVE};
cvar_t	r_chrome_group[TEXEFF_CHROMEGROUPS] = {
	{"r_chrome_power", "0.8", CVAR_ARCHIVE},
	{"r_chrome_weapon", "0.8", CVAR_ARCHIVE},
	{"r_chrome_bonus", "0.8", CVAR_ARCHIVE},
	{"r_chrome_monster", "0.8", CVAR_ARCHIVE},
	{"r_chrome_interior", "0.8", CVAR_ARCHIVE},
	{"r_chrome_player", "0.8", CVAR_ARCHIVE}
};
cvar_t	r_chrome_scale[TEXEFF_CHROME_SCALES] = {
	{"r_chrome_scale_powerup", "1.4", CVAR_ARCHIVE},
	{"r_chrome_scale_weapon", "8", CVAR_ARCHIVE},
	{"r_chrome_scale_health", "0.12", CVAR_ARCHIVE},
	{"r_chrome_scale_blumana", "1", CVAR_ARCHIVE},
	{"r_chrome_scale_grnmana", "1", CVAR_ARCHIVE},
	{"r_chrome_scale_redmana", "1", CVAR_ARCHIVE},
	{"r_chrome_scale_bonus", "0.1", CVAR_ARCHIVE},
	{"r_chrome_scale_monster", "0.2", CVAR_ARCHIVE},
	{"r_chrome_scale_monstertoxic", "0.1", CVAR_ARCHIVE},
	{"r_chrome_scale_monstershined", "0.2", CVAR_ARCHIVE},
	{"r_chrome_scale_monsterwater", "0.1", CVAR_ARCHIVE},
	{"r_chrome_scale_statue", "0.3", CVAR_ARCHIVE},
	{"r_chrome_scale_arcyellow", "0.2", CVAR_ARCHIVE},
	{"r_chrome_scale_interior", "0.1", CVAR_ARCHIVE},
	{"r_chrome_scale_playerwpn", "0.2", CVAR_ARCHIVE},
	{"r_chrome_scale_puzzle", "0.5", CVAR_ARCHIVE}
};

/* The names jsHexen2 writes to its config.cfg.  Never archived: the
 * Hexenwail name is the one config.cfg keeps (Cvar_RegisterAlias). */
static cvar_t	alias_gl_caustictexture = {"gl_caustictexture", "1", CVAR_NONE};
static cvar_t	alias_gl_causticalpha = {"gl_causticalpha", "0.35", CVAR_NONE};
static cvar_t	alias_gl_detailtexture = {"gl_detailtexture", "0", CVAR_NONE};
static cvar_t	alias_gl_detailscale = {"gl_detailscale", "8", CVAR_NONE};
static cvar_t	alias_gl_detailalpha = {"gl_detailalpha", "0.5", CVAR_NONE};
static cvar_t	alias_gl_water_reflection = {"gl_water_reflection", "0", CVAR_NONE};
static cvar_t	alias_crosshairtype = {"crosshairtype", "-1", CVAR_NONE};
static cvar_t	alias_crosshairsize = {"crosshairsize", "", CVAR_NONE};
static cvar_t	alias_crosshairalpha = {"crosshairalpha", "1", CVAR_NONE};
/* #809's.  The default strings are the targets' (Cvar_RegisterAlias seeds
 * an alias from its target's default), written out so the table reads. */
static cvar_t	alias_gl_shinytexture = {"gl_shinytexture", "0", CVAR_NONE};
static cvar_t	alias_gl_shinynormalize = {"gl_shinynormalize", "1", CVAR_NONE};
static cvar_t	alias_gl_shinydistancefactor = {"gl_shinydistancefactor", "0.5", CVAR_NONE};
static cvar_t	alias_gl_shiny_alpha[TEXEFF_SHINY_GROUPS] = {
	{"gl_shinyglassalpha", "0.6", CVAR_NONE},
	{"gl_shinymetalalpha", "0.9", CVAR_NONE},
	{"gl_shinymetalrustedalpha", "0.6", CVAR_NONE},
	{"gl_shinycrackedalpha", "0.5", CVAR_NONE},
	{"gl_shinyalpha", "0.6", CVAR_NONE}
};
static cvar_t	alias_gl_shiny_scale[TEXEFF_SHINY_GROUPS] = {
	{"gl_shinyglassscale", "8", CVAR_NONE},
	{"gl_shinymetalscale", "6", CVAR_NONE},
	{"gl_shinymetalrustedscale", "4", CVAR_NONE},
	{"gl_shinycrackedscale", "1", CVAR_NONE},
	{"gl_shinyscale", "2", CVAR_NONE}
};
static cvar_t	alias_gl_rustytexture = {"gl_rustytexture", "0", CVAR_NONE};
static cvar_t	alias_gl_rusty_scale[TEXEFF_RUSTY_GROUPS] = {
	{"gl_rustyglassscale", "0.5", CVAR_NONE},
	{"gl_rustymetalscale", "1", CVAR_NONE},
	{"gl_rustyscale", "0.5", CVAR_NONE}
};
static cvar_t	alias_gl_alias_chrome = {"gl_alias_chrome", "0", CVAR_NONE};
static cvar_t	alias_gl_chrome_group[TEXEFF_CHROMEGROUPS] = {
	{"gl_power_chrome", "0.8", CVAR_NONE},
	{"gl_weapon_chrome", "0.8", CVAR_NONE},
	{"gl_bonus_chrome", "0.8", CVAR_NONE},
	{"gl_monster_chrome", "0.8", CVAR_NONE},
	{"gl_interior_chrome", "0.8", CVAR_NONE},
	{"gl_player_chrome", "0.8", CVAR_NONE}
};
static cvar_t	alias_gl_chrome_scale[TEXEFF_CHROME_SCALES] = {
	{"gl_powerup_chromescale", "1.4", CVAR_NONE},
	{"gl_weapon_chromescale", "8", CVAR_NONE},
	{"gl_health_chromescale", "0.12", CVAR_NONE},
	{"gl_blumana_chromescale", "1", CVAR_NONE},
	{"gl_grnmana_chromescale", "1", CVAR_NONE},
	{"gl_redmana_chromescale", "1", CVAR_NONE},
	{"gl_bonus_chromescale", "0.1", CVAR_NONE},
	{"gl_monster_chromescale", "0.2", CVAR_NONE},
	{"gl_monstertoxic_chromescale", "0.1", CVAR_NONE},
	{"gl_monstershined_chromescale", "0.2", CVAR_NONE},
	{"gl_monsterwater_chromescale", "0.1", CVAR_NONE},
	{"gl_statue_chromescale", "0.3", CVAR_NONE},
	{"gl_arcyellow_chromescale", "0.2", CVAR_NONE},
	{"gl_interior_chromescale", "0.1", CVAR_NONE},
	{"gl_playerwpn_chromescale", "0.2", CVAR_NONE},
	{"gl_pazzles_chromescale", "0.5", CVAR_NONE}
};

static GLuint	caust_tex[TEXTEFF_MAX_CAUSTICS];
static int	caust_count;
static GLuint	detail_tex;
static GLuint	cross_tex[TEXTEFF_MAX_CROSSHAIRS];
static int	cross_w[TEXTEFF_MAX_CROSSHAIRS], cross_h[TEXTEFF_MAX_CROSSHAIRS];
static int	cross_count;
static GLuint	blood_tex[TEXTEFF_MAX_BLOOD];
static int	blood_count;

/* Whether units 16 / 17 or WorldFrag's shine and overlay members hold
 * anything but the off state.  While both switches are off and this is
 * false, a texture bind costs nothing here: no lookup, no bind (under -gpu
 * RT_Bind does not fold a repeated bind, so r_speeds would count it), no
 * compare, no flush.  The first bind after the switches go off still runs
 * once, to put the off state back. */
static qboolean	world_shine_live;
qboolean	r_texeff_live;
static qboolean	alias_chrome_live;	/* the same, for unit 16 and the chrome members */

/* What R_TextEff_BindUnits puts on the two units this view; 0 = sentinel. */
static GLuint	cur_caustic, cur_detail;
qboolean	r_surface_caustics;
static float	tile_strength;
static int	tile_repeats;
static qboolean	unlit_detail;

/* The shine, overlay and chrome maps (#809), by TEXEFF_MAP_*; 0 = absent.
 * texeff_loaded has bit (1 << map) set for each one present. */
static GLuint		texeff_map[TEXEFF_MAP_COUNT];
static unsigned int	texeff_loaded;
static float		water_motion[3];

/* The chrome of the alias entity being drawn, set by R_TextEff_SetAliasChrome
 * around its draw and read by every alias-family flush through
 * R_TextEff_BindAliasChrome; strength 0 for everything else. */
static struct
{
	float	strength2;	/* 2 * the category strength, 0 = off */
	GLuint	tex;
	float	scale;
	float	drift[2];
	float	eye[3];		/* the skeletal draw's, R_TextEff_SetChromeEye */
} alias_chrome;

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
	int			cw[TEXTEFF_MAX_CAUSTICS], ch[TEXTEFF_MAX_CAUSTICS];
	double			sum = 0.0, count = 0.0;
	int			i, n, loaded = 0;
	GLuint			tex;

	memset (&c, 0, sizeof(c));
	c.defer = true;
	c.w = cw;
	c.h = ch;
	c.max = TEXTEFF_MAX_CAUSTICS;
	n = TextEff_LoadSequence ("caust", NULL, TEXTEFF_MAX_CAUSTICS, R_TextEff_Load, &c);
	for (i = 0; i < n; i++)
		TextEff_MeanLuma (c.pixels[i], cw[i] * ch[i], &sum, &count);
	for (i = 0; i < n; i++)
	{
		if (count > 0.0)
			TextEff_CenterOnMean (c.pixels[i], cw[i] * ch[i], sum / count);
		tex = GL_LoadTexture (c.names[i], c.pixels[i], cw[i], ch[i],
				      TEX_MIPMAP | TEX_UNCOMPRESSED | TEX_RGBA | (c.alpha[i] ? TEX_ALPHA : 0));
		free (c.pixels[i]);
		if (tex && tex != GL_UNUSED_TEXTURE)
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
	r_surface_caustics = unlit_detail = false;
	tile_strength = 0.0f;
	memset (texeff_map, 0, sizeof(texeff_map));
	texeff_loaded = 0;
	R_TextEff_ClearAliasChrome ();
	R_SetCausticsTexture (0.0f, 1.0f / TEXTEFF_CAUSTIC_TILE);
	R_SetWorldDetail (0.0f, 1.0f);
	if (cls.state == ca_dedicated)
		return;

	caust_count = R_TextEff_LoadCaustics ();
	detail_tex = R_TextEff_Load (TEXTEFF_DIR "detail", &tiled);
	{
		char	name[MAX_QPATH];
		int	i;

		for (i = 0; i < TEXEFF_MAP_COUNT; i++)
		{
			q_snprintf (name, sizeof(name), TEXTEFF_DIR "%s", TextEff_MapName (i));
			texeff_map[i] = R_TextEff_Load (name, &tiled);
			if (texeff_map[i])
				texeff_loaded |= 1u << i;
		}
	}

	screen.w = cross_w;
	screen.h = cross_h;
	screen.max = TEXTEFF_MAX_CROSSHAIRS;
	cross_count = TextEff_LoadSequence ("cross", cross_tex, TEXTEFF_MAX_CROSSHAIRS,
					    R_TextEff_Load, &screen);
	screen.w = screen.h = NULL;
	screen.count = 0;
	screen.max = TEXTEFF_MAX_BLOOD;
	blood_count = TextEff_LoadSequence ("blood", blood_tex, TEXTEFF_MAX_BLOOD,
					    R_TextEff_Load, &screen);

	/* Statics are counted before this runs, and these sit above them.
	 * Print the counts where a field tester's `developer 1` log has them. */
	Con_Diagf (GL, "Texture effects: %d caustic frames, %s\n",
		   caust_count, detail_tex ? "detail texture" : "no detail texture");
	Con_Diagf (GL, "Surface maps: %d of %d (shine, overlay, chrome, water)\n",
		   R_TextEff_MapCount (), TEXEFF_MAP_COUNT);
	Con_Diagf (GL, "Screen textures: %d crosshairs, %d blood screens\n", cross_count, blood_count);
}

int R_TextEff_MapCount (void)
{
	int	i, n = 0;

	for (i = 0; i < TEXEFF_MAP_COUNT; i++)
		n += (texeff_loaded >> i) & 1;
	return n;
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
		    caust_count, !caust_count || !r_caustics_texture.integer ? "procedural" :
		    r_caustics_texture.integer == TEXTEFF_CAUSTIC_JS ? "1 loop/s" : "in use",
		    detail_tex ? "detail texture loaded" : "No detail texture loaded",
		    r_detail.integer ? "on" : "off",
		    cross_count, crosshair_image.integer,
		    blood_count, r_bloodscreen.integer == TEXTEFF_BLOOD_JS ? "jsHexen2" :
		    r_bloodscreen.integer ? "on" : "off");
	Con_Printf ("TextEff: %d of %d shine/overlay/chrome/water maps (r_shiny %s, r_rusty %s, r_chrome %s, r_water_reflection %s)\n",
		    R_TextEff_MapCount (), TEXEFF_MAP_COUNT,
		    r_shiny.integer ? "on" : "off", r_rusty.integer ? "on" : "off",
		    r_chrome.integer ? "on" : "off",
		    !texeff_map[TEXEFF_MAP_SHINYWATER] ? "map missing" : r_water_reflection.integer ? "on" : "off");
}

void R_TextEff_Init (void)
{
	Cvar_RegisterVariable (&r_caustics_texture);
	Cvar_RegisterVariable (&r_caustics_surface);
	Cvar_RegisterVariable (&r_detail);
	Cvar_RegisterVariable (&r_detail_scale);
	Cvar_RegisterVariable (&r_detail_alpha);
	Cvar_RegisterVariable (&r_water_reflection);
	Cvar_RegisterVariable (&crosshair_image);
	Cvar_RegisterVariable (&crosshair_image_size);
	Cvar_RegisterVariable (&crosshair_image_pixels);
	Cvar_RegisterVariable (&crosshair_image_alpha);

	Cvar_RegisterAlias (&alias_gl_caustictexture, &r_caustics_texture);
	Cvar_RegisterAlias (&alias_gl_causticalpha, &r_caustics_intensity);
	Cvar_RegisterAlias (&alias_gl_detailtexture, &r_detail);
	Cvar_RegisterAlias (&alias_gl_detailscale, &r_detail_scale);
	Cvar_RegisterAlias (&alias_gl_detailalpha, &r_detail_alpha);
	Cvar_RegisterAlias (&alias_gl_water_reflection, &r_water_reflection);
	Cvar_RegisterAlias (&alias_crosshairtype, &crosshair_image);
	Cvar_RegisterAlias (&alias_crosshairsize, &crosshair_image_pixels);
	Cvar_RegisterAlias (&alias_crosshairalpha, &crosshair_image_alpha);

	{
		int	i;

		Cvar_RegisterVariable (&r_shiny);
		Cvar_RegisterVariable (&r_shiny_normalize);
		Cvar_RegisterVariable (&r_shiny_distance);
		Cvar_RegisterAlias (&alias_gl_shinytexture, &r_shiny);
		Cvar_RegisterAlias (&alias_gl_shinynormalize, &r_shiny_normalize);
		Cvar_RegisterAlias (&alias_gl_shinydistancefactor, &r_shiny_distance);
		for (i = 0; i < TEXEFF_SHINY_GROUPS; i++)
		{
			Cvar_RegisterVariable (&r_shiny_alpha[i]);
			Cvar_RegisterVariable (&r_shiny_scale[i]);
			Cvar_RegisterAlias (&alias_gl_shiny_alpha[i], &r_shiny_alpha[i]);
			Cvar_RegisterAlias (&alias_gl_shiny_scale[i], &r_shiny_scale[i]);
		}
		Cvar_RegisterVariable (&r_rusty);
		Cvar_RegisterAlias (&alias_gl_rustytexture, &r_rusty);
		for (i = 0; i < TEXEFF_RUSTY_GROUPS; i++)
		{
			Cvar_RegisterVariable (&r_rusty_scale[i]);
			Cvar_RegisterAlias (&alias_gl_rusty_scale[i], &r_rusty_scale[i]);
		}
		Cvar_RegisterVariable (&r_chrome);
		Cvar_RegisterAlias (&alias_gl_alias_chrome, &r_chrome);
		for (i = 0; i < TEXEFF_CHROMEGROUPS; i++)
		{
			Cvar_RegisterVariable (&r_chrome_group[i]);
			Cvar_RegisterAlias (&alias_gl_chrome_group[i], &r_chrome_group[i]);
		}
		for (i = 0; i < TEXEFF_CHROME_SCALES; i++)
		{
			Cvar_RegisterVariable (&r_chrome_scale[i]);
			Cvar_RegisterAlias (&alias_gl_chrome_scale[i], &r_chrome_scale[i]);
		}
	}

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
	loc = R_ProgramSamplerLoc (program, "u_shinytex");
	R_ProgramSamplerUnit (program, loc, "u_shinytex", TEXEFF_SHINY_TMU);
	loc = R_ProgramSamplerLoc (program, "u_rustytex");
	R_ProgramSamplerUnit (program, loc, "u_rustytex", TEXEFF_RUSTY_TMU);
	loc = R_ProgramSamplerLoc (program, "u_watertex");
	R_ProgramSamplerUnit (program, loc, "u_watertex", TEXEFF_RUSTY_TMU);
	loc = R_ProgramSamplerLoc (program, "u_chrometex");
	R_ProgramSamplerUnit (program, loc, "u_chrometex", TEXEFF_SHINY_TMU);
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

const float *R_TextEff_BindWater (void)
{
	if (!r_water_reflection.integer || !texeff_map[TEXEFF_MAP_SHINYWATER])
		return NULL;
	R_BindTextureSlot (TEXEFF_RUSTY_TMU, texeff_map[TEXEFF_MAP_SHINYWATER]);
	return water_motion;
}

/* FragParams.texeff.x: 0 procedural, 1 world XY, 2 base UV. */
static void R_TextEff_CausticParams (void)
{
	R_SetCausticsTexture (r_surface_caustics ? 2.0f : cur_caustic ? 1.0f : 0.0f,
			      1.0f / TEXTEFF_CAUSTIC_TILE);
}

void R_TextEff_SetupFrame (double time)
{
	float	strength;

	/* jeank's jsHexen2 1.21.01, gl_bump.c: EmitWaterPolysReflection.
	 * Wall clock, independent of the liquid warp speed. Drop whole repeats
	 * before interpolation to retain precision on the ES tier. */
	if (r_water_reflection.integer && texeff_map[TEXEFF_MAP_SHINYWATER])
	{
		water_motion[0] = 1.0 + 0.05 * sin (realtime);
		water_motion[1] = 1.0 + 0.05 * cos (realtime);
		water_motion[2] = fmod (realtime * 0.01, 1.0);
	}

	cur_caustic = (r_caustics_texture.integer && caust_count > 0)
		    ? caust_tex[TextEff_CausticFrame (time, caust_count, r_caustics_texture.integer)] : 0;
	r_surface_caustics = cur_caustic && r_caustics_surface.integer && r_caustics.integer;
	R_TextEff_CausticParams ();

	strength = R_TextEff_Clamp (r_detail_alpha.value, 0.0f, 1.0f, 0.0f);
	cur_detail = (r_detail.integer && detail_tex && strength > 0.0f) ? detail_tex : 0;
	tile_strength = cur_detail && r_detail.integer == TEXTEFF_DETAIL_JS ? strength : 0.0f;
	tile_repeats = tile_strength ? TextEff_DetailRepeats (r_detail_scale.value) : 0;
	/* Negative scale selects whole repeats per tile, never per texel. */
	R_SetWorldDetail (cur_detail ? strength : 0.0f, tile_repeats ? -tile_repeats :
			  R_TextEff_Clamp (r_detail_scale.value, 0.01f, 4096.0f, 1.0f));

	/* The world programs for this view (#809): the TextEff twins only while
	 * a shine or overlay map can be drawn, master's pair otherwise. */
	{
		qboolean world = (r_shiny.integer || r_rusty.integer) &&
				 (texeff_loaded & ((1u << TEXEFF_MAP_SHINYMODEL) - 1));
		qboolean chrome = r_chrome.integer &&
				  (texeff_loaded & ((1u << TEXEFF_MAP_SHINYMODEL) | (1u << TEXEFF_MAP_SHINYMODEL2)));

		GL_SelectWorldTexEff (world);
		/* live also while last view's state still has to be put back */
		r_texeff_live = world || chrome || world_shine_live || alias_chrome_live;
	}

	/* No texture is bound yet this view, so nothing may shine: a world
	 * path that draws without R_TextEff_BindWorldTexture must not inherit
	 * the last texture of the previous view. */
	if (r_texeff_live)
		R_TextEff_BindWorldClass (TEXEFF_SURF_NONE);
}

/* Opaque absolute-light brushes use the single-texture alias program.
 * They never need both maps on one face. Reuse its caustic sampler rather
 * than adding a sampler to every model/sprite program and OIT variant. */
void R_TextEff_UnlitBrush (const msurface_t *face)
{
	if (face->flags & SURF_UNDERWATER)
	{
		if (r_surface_caustics)
			GL_SetAliasCaustics (r_caustics_intensity.value, 0.0f);
	}
	else if (tile_strength && !r_lightmap.integer && TextEff_DetailMaterial (face->texinfo->texture->texeff_class))
	{
		unlit_detail = true;
		R_SetCausticsTexture (3.0f, tile_repeats);
		GL_SetAliasCaustics (tile_strength, 0.0f);
	}
}

void R_TextEff_EndUnlitBrush (void)
{
	if (unlit_detail)
	{
		unlit_detail = false;
		R_TextEff_CausticParams ();
	}
	GL_SetAliasCaustics (0.0f, 0.0f);
}

void R_TextEff_BindUnits (void)
{
	R_BindTextureSlot (TEXEFF_CAUSTIC_TMU, unlit_detail ? cur_detail :
			   cur_caustic ? cur_caustic : gl_solid_white_texture);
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

float R_TextEff_CrosshairPixels (void)
{
	return *crosshair_image_pixels.string ?
		R_TextEff_Clamp (crosshair_image_pixels.value, 16.0f, 64.0f, 48.0f) : 0;
}

float R_TextEff_CrosshairOpacity (void)
{
	return R_TextEff_Clamp (crosshair_image_alpha.value, 0.0f, 1.0f, 0.0f);
}

qboolean R_TextEff_DrawCrosshair (int x, int y, int canvas_w, int canvas_h, int preview)
{
	int	i = crosshair_image.integer;
	float	s, a, w, h;

	if (i < 0 || i >= cross_count)
		return false;
	a = R_TextEff_CrosshairOpacity ();
	if (!(a > 0.0f))
		return true;	/* asked for, and asked to be invisible */
	s = R_TextEff_CrosshairPixels ();
	if (s > 0)
	{
		/* Undo the canvas scale on each axis, including pixel aspect and
		 * the rounding of fractional canvas sizes. */
		w = s * canvas_w / glwidth;
		h = s * canvas_h / glheight;
	}
	else
	{
		s = R_TextEff_Clamp (crosshair_image_size.value, 0.01f, 64.0f, 1.0f);
		w = cross_w[i] * s;
		h = cross_h[i] * s;
	}
	if (preview)
	{
		/* Match the in-game pixel footprint even with different menu and
		 * crosshair scales. Only shrink if it would cover another control. */
		menu_canvas_t	c;
		int		left, width;
		float		scale, fit;

		c.glwidth = glwidth;
		c.glheight = glheight;
		SCR_GuiSize (&c.gw, &c.gh);
		c.scale = SCR_CalcUIScale (&scr_menuscale);
		MenuPointer_CanvasFrame (&c, &scale, &left, &width);
		w *= (float)glwidth / canvas_w * 320 / width;
		h *= (float)c.gh / canvas_h / scale;
		fit = q_max (w, h);
		if (fit > preview)
		{
			w *= preview / fit;
			h *= preview / fit;
		}
	}
	R_TextEff_Quad (cross_tex[i], x - w * 0.5f, y - h * 0.5f, w, h, a);
	return true;
}

void R_TextEff_DrawBlood (void)
{
	float	a;
	GLuint	tex;

	if (!blood_count || cl.intermission)
		return;
	a = TextEff_BloodFrame (&v_bloodscreen, r_bloodscreen.integer, cl.time, host_frametime,
				r_bloodscreen_time.value,
				R_TextEff_Clamp (r_bloodscreen_alpha.value, 0.0f, 1.0f, 0.0f));
	if (!(a > 0.0f))
		return;
	tex = blood_tex[v_bloodscreen.pick % blood_count];
	GL_SetCanvas (CANVAS_DEFAULT);
	if (r_bloodscreen.integer == TEXTEFF_BLOOD_JS)
		R_TextEff_Quad (tex, scr_vrect.x, scr_vrect.y, scr_vrect.width, scr_vrect.height, a);
	else
		R_TextEff_Quad (tex, 0, 0, vid.width, vid.height, a);
}

/* ------------------------------------------------------------------------
 * Shiny / rusty world surfaces (#809)
 * ------------------------------------------------------------------------ */


void R_TextEff_BindWorldClass (int surfclass)
{
	const texeff_surfrule_t	*rule;
	float	shiny[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	float	rusty = 0.0f;
	GLuint	env = 0, overlay = 0;
	int	m;

	if (!r_shiny.integer && !r_rusty.integer && !world_shine_live)
		return;
	rule = TextEff_SurfaceRule (surfclass);
	if (rule && r_shiny.integer)
	{
		m = TextEff_PickMap (rule->shiny_maps, 2, texeff_loaded);
		if (m != TEXEFF_MAP_NONE)
		{
			env = texeff_map[m];
			shiny[0] = 2.0f * TextEff_ShinyAlpha (r_shiny_alpha[rule->shiny_group].value);
			shiny[1] = R_TextEff_Clamp (r_shiny_scale[rule->shiny_group].value, -4096.0f, 4096.0f, 1.0f);
			shiny[2] = R_TextEff_Clamp (r_shiny_distance.value, -4096.0f, 4096.0f, 0.5f);
			shiny[3] = r_shiny_normalize.integer ? 1.0f : 0.0f;
		}
	}
	if (rule && r_rusty.integer && rule->rusty_group != TEXEFF_RUSTY_NONE)
	{
		m = TextEff_PickMap (rule->overlay_maps, 3, texeff_loaded);
		if (m != TEXEFF_MAP_NONE)
		{
			overlay = texeff_map[m];
			rusty = TextEff_RustyScale (r_rusty_scale[rule->rusty_group].value);
		}
	}
	R_BindTextureSlot (TEXEFF_SHINY_TMU, env ? env : gl_solid_white_texture);
	R_BindTextureSlot (TEXEFF_RUSTY_TMU, overlay ? overlay : gl_solid_white_texture);
	/* Most world paths flush once per batch and bind per texture after it,
	 * so the write has to reach the block before this texture's draw: flush
	 * here, every time (a flush with nothing dirty is a few compares), so no
	 * caller has to know.  tools/test_world_vert_block.py's flow pass counts
	 * this function as a write and a flush. */
	world_shine_live = (env || overlay);
	R_SetWorldShiny (shiny, rusty);
	R_FlushUniforms ();
}

void R_TextEff_BindWorldTexture (const texture_t *t)
{
	R_TextEff_BindWorldClass (t ? t->texeff_class : TEXEFF_SURF_NONE);
}

/* ------------------------------------------------------------------------
 * Chrome alias models (#809)
 * ------------------------------------------------------------------------ */

/* The deciding rule for a model, NULL when it has none or chrome is off, its
 * group's strength is 0 or there is no Shinymodel map to draw with. */
static const texeff_chromerule_t *R_TextEff_ChromeRuleFor (const qmodel_t *m)
{
	const texeff_chromerule_t	*rule;

	if (!r_chrome.integer || !m || m->type != mod_alias)
		return NULL;
	if (!(texeff_loaded & ((1u << TEXEFF_MAP_SHINYMODEL) | (1u << TEXEFF_MAP_SHINYMODEL2))))
		return NULL;
	rule = TextEff_ChromeRule (TextEff_ModelChrome (m->name));
	if (!rule || !(R_TextEff_Clamp (r_chrome_group[rule->group].value, 0.0f, 4.0f, 0.0f) > 0.0f))
		return NULL;
	return rule;
}

qboolean R_TextEff_ChromeWanted (const qmodel_t *m)
{
	return R_TextEff_ChromeRuleFor (m) != NULL;
}

qboolean R_TextEff_SetAliasChrome (const entity_t *e)
{
	const texeff_chromerule_t	*rule;
	GLuint	tex;

	R_TextEff_ClearAliasChrome ();
	rule = e ? R_TextEff_ChromeRuleFor (e->model) : NULL;
	if (!rule)
		return false;
	/* Shinymodel, or Shinymodel2 when it is the only one; a map2 row puts
	 * Shinymodel2 over it when that loaded, as jsHexen2's pass binds. */
	tex = texeff_map[TEXEFF_MAP_SHINYMODEL] ? texeff_map[TEXEFF_MAP_SHINYMODEL]
						: texeff_map[TEXEFF_MAP_SHINYMODEL2];
	if (rule->map2 && texeff_map[TEXEFF_MAP_SHINYMODEL2])
		tex = texeff_map[TEXEFF_MAP_SHINYMODEL2];
	alias_chrome.strength2 = 2.0f * R_TextEff_Clamp (r_chrome_group[rule->group].value, 0.0f, 4.0f, 0.0f);
	alias_chrome.tex = tex;
	alias_chrome.scale = R_TextEff_Clamp (r_chrome_scale[rule->scale].value, -4096.0f, 4096.0f, 1.0f);
	TextEff_ChromeDrift (rule->spin, cl.time, alias_chrome.drift);
	return true;
}

void R_TextEff_ClearAliasChrome (void)
{
	memset (&alias_chrome, 0, sizeof(alias_chrome));
}

qboolean R_TextEff_AliasChromeOn (void)
{
	return alias_chrome.strength2 > 0.0f;
}

qboolean R_TextEff_AliasChrome (float *scale, float *drift2)
{
	if (!(alias_chrome.strength2 > 0.0f))
		return false;
	*scale = alias_chrome.scale;
	drift2[0] = alias_chrome.drift[0];
	drift2[1] = alias_chrome.drift[1];
	return true;
}

qboolean R_TextEff_ModelEye (const float *mv, float *eye3)
{
	float	a[3][3], inv[3][3], det;
	int	r, c;

	for (r = 0; r < 3; r++)
	{
		for (c = 0; c < 3; c++)
			a[r][c] = mv[c * 4 + r];
	}
	inv[0][0] = a[1][1] * a[2][2] - a[1][2] * a[2][1];
	inv[0][1] = a[0][2] * a[2][1] - a[0][1] * a[2][2];
	inv[0][2] = a[0][1] * a[1][2] - a[0][2] * a[1][1];
	inv[1][0] = a[1][2] * a[2][0] - a[1][0] * a[2][2];
	inv[1][1] = a[0][0] * a[2][2] - a[0][2] * a[2][0];
	inv[1][2] = a[0][2] * a[1][0] - a[0][0] * a[1][2];
	inv[2][0] = a[1][0] * a[2][1] - a[1][1] * a[2][0];
	inv[2][1] = a[0][1] * a[2][0] - a[0][0] * a[2][1];
	inv[2][2] = a[0][0] * a[1][1] - a[0][1] * a[1][0];
	det = a[0][0] * inv[0][0] + a[0][1] * inv[1][0] + a[0][2] * inv[2][0];
	if (!(fabsf (det) > 1e-12f))
		return false;
	for (r = 0; r < 3; r++)
		eye3[r] = -(inv[r][0] * mv[12] + inv[r][1] * mv[13] + inv[r][2] * mv[14]) / det;
	return true;
}

void R_TextEff_SetChromeEye (const float *eye3)
{
	alias_chrome.eye[0] = eye3[0];
	alias_chrome.eye[1] = eye3[1];
	alias_chrome.eye[2] = eye3[2];
}

void R_TextEff_BindAliasChrome (void)
{
	qboolean	on = alias_chrome.strength2 > 0.0f;

	/* r_chrome 0, or an entity without chrome after one without: the unit
	 * and both blocks already hold the off state (see world_shine_live). */
	if (!on && !alias_chrome_live)
		return;
	R_BindTextureSlot (TEXEFF_SHINY_TMU, alias_chrome.tex ? alias_chrome.tex : gl_solid_white_texture);
	R_SetAliasChromeU (alias_chrome.strength2);
	R_SetAliasChromeVert (alias_chrome.eye, alias_chrome.scale, alias_chrome.drift, on);
	alias_chrome_live = on;
}
