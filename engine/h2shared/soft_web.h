/*
 * soft_web.h -- shared declarations for the web software-renderer build.
 *
 * The web port is built with either Hexenwail's GL renderer on the ES 3.0
 * tier (WEB_RENDERER=webgl2, the default and shipping configuration) or the
 * restored classic 8bpp software rasterizer (WEB_RENDERER=software). Shared
 * client code (menu.c, sbar.c, console.c, ...) is written against a handful
 * of symbols the GL renderer publishes through glquake.h and
 * gl_postprocess.h. This header is the
 * software-renderer counterpart: quakeinc.h pulls it in when WEBSOFT is
 * defined, in place of the glquake.h/gl_model.h set.
 *
 * See docs/web/SOFTWARE_RENDERER.md for the design.
 *
 * Copyright (C) 2025-2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef __HX2_SOFT_WEB_H
#define __HX2_SOFT_WEB_H

/* Screen extents in framebuffer pixels. The software renderer draws
 * straight into vid.buffer, so the "GL" viewport is simply the whole
 * framebuffer. Kept under these names because shared client code (menu.c)
 * refers to them unconditionally. */
extern int	glwidth, glheight;

/* Origin of the 2D canvas selected by GL_SetCanvas, in framebuffer
 * pixels. Every 2D primitive in draw.c adds it, which is what puts the
 * status bar canvas at the bottom of the screen and centres the menu
 * canvas. Defined in draw_soft_web.c. */
extern int	draw_canvas_x, draw_canvas_y;

/* Player colour-translation table, loaded by R_Init() in r_main.c and
 * consumed by cl_parse.c / menu.c / sbar.c. */
extern byte		*playerTranslation;
extern const int	color_offsets[MAX_PLAYER_CLASS];

/* Renderer-policy cvars shared with the WebGL2 build (r_soft_web.c). */
extern cvar_t	gl_missile_glows;
extern cvar_t	gl_torch_dlight;
extern cvar_t	r_dlight_model_list;
extern cvar_t	gl_flashintensity;
extern cvar_t	gl_extra_dynamic_lights;
extern cvar_t	r_scale;
extern cvar_t	r_softemu;
extern cvar_t	r_softemu_mdl_warp;	/* uhexen2-a5nn.3: menu.c reads this one */
extern cvar_t	r_softemu_dither_screen;
extern cvar_t	r_softemu_dither_texture;
extern cvar_t	r_softemu_lightmap_banding;
extern cvar_t	r_softemu_metric;
extern cvar_t	r_dither;
extern cvar_t	r_lightmap_bicubic;
extern cvar_t	gl_particles;
extern cvar_t	r_drawparticles;	/* the off switch; gl_particles is the style */
extern cvar_t	gl_fullbrights;
extern cvar_t	r_wateralpha;
extern cvar_t	gl_glows;
extern cvar_t	gl_glow_intensity;
extern cvar_t	gl_fxaa;
extern cvar_t	r_hdr;
extern cvar_t	r_hdr_exposure;
extern cvar_t	gl_overbright_models;
extern cvar_t	gl_coloredlight;
extern cvar_t	r_softparticles;
extern cvar_t	r_softparticles_scale;
extern cvar_t	gl_waterwarp_speed;
extern cvar_t	gl_waterwarp_amount;
extern cvar_t	r_renderer;	/* "software" here; "opengl"/"gles" on the GL builds */

/* Real software-renderer cvars, defined in r_main.c. */
extern cvar_t	r_dynamic;
extern cvar_t	r_fx_alpha, gl_spritealpha;
extern cvar_t	r_waterwarp;

void R_SoftWebInitCvars (void);
void GL_PostProcess_ResetWaterwarpPreview (void);
void GL_PostProcess_RequestWaterwarpPreview (float duration);

/* svc_fog handler. The software renderer has no fog, so this only drains
 * the message payload; gl_fog.c is the GL counterpart. */
void Fog_ParseServerMessage (void);

/* Skin re-upload after a pimpmodel() flag change (pr_cmds.c) and skybox
 * loading (cl_parse.c) are GL concepts; r_soft_web.c answers both. */
void Mod_ReuploadAliasSkins (qmodel_t *mod);
void Sky_LoadSkyBox (const char *name);

/* Implemented by draw_soft_web.c; called once from Draw_Init(). */
void Draw_SoftWebInit (void);
void Draw_SoftConsolePic (const qpic_t *pic, int lines);

/* draw.c: re-apply scr_conchars_yellow to the loaded charset. */
void Draw_RefreshCharset (void);

/* Use the same screen-aligned 4x4 stipple for pictures, fills and glyphs.
 * Convert alpha to the number of surviving pixels once per draw state. */
static inline int Stipple_Threshold (float alpha)
{
	if (alpha >= 1.0f)
		return 16;
	if (alpha <= 0.0f)
		return 0;
	return (int)(alpha * 16.0f + 0.5f);
}

static inline qboolean Stipple_Passes (int x, int y, int threshold)
{
	static const byte stipple4x4[16] =
	{
		 0,  8,  2, 10,
		12,  4, 14,  6,
		 3, 11,  1,  9,
		15,  7, 13,  5
	};

	return stipple4x4[((y & 3) << 2) | (x & 3)] < threshold;
}

/* Signed change from the native water tint in a 4x4 tile. Below the
 * default, leave some background untouched; above it, replace some
 * tinted pixels with the original texel. */
static inline int R_WaterCoverage (float alpha)
{
	const float native = 0.33f;
	if (alpha < native)
		return Stipple_Threshold (alpha / native) - 16;
	return Stipple_Threshold ((alpha - native) / (1.0f - native));
}

/* Match GL's override order for embedded sprites. Keep the unquantized
 * alpha until after any intersection fade. Negative selects the original
 * palette tint (including odd-index blending). */
static inline float R_SpriteAlpha (const entity_t *e)
{
	qboolean translucent = (e->drawflags & DRF_TRANSLUCENT) || (e->model->flags & EF_TRANSPARENT);

	if (e->alpha != ENTALPHA_DEFAULT)
		return ENTALPHA_DECODE(e->alpha);
	if (translucent && r_fx_alpha.value >= 0)
		return r_fx_alpha.value > 1 ? 1 : r_fx_alpha.value;
	if (gl_spritealpha.value >= 0)
	{
		if (e->model->flags & EF_TRANSPARENT)
			return 127.0f / 255.0f;
		return gl_spritealpha.value >= 255 ? 1.0f : (int)gl_spritealpha.value / 255.0f;
	}
	return translucent ? -1.0f : 1.0f;
}

static inline int R_SpriteCoverage (float alpha)
{
	return alpha < 0 ? -1 : Stipple_Threshold (alpha);
}

static inline qboolean R_SoftSpritesEnabled (int enabled, float distance)
{
	return enabled && distance >= 1.0f && isfinite (distance);
}

/* Alias skins with their own palette effects keep them unless the
 * entity selects DRF_TRANSLUCENT. For visible entities EF_SPECIAL_TRANS wins, as on
 * GL. A negative result keeps the original software draw mode. */
extern cvar_t	r_model_alpha;
extern int	r_alias_coverage;

static inline int R_AliasCoverage (const entity_t *e)
{
	/* Direct draws bypass the invisible-entity filter in CL_RelinkEntities. */
	if (e->alpha == ENTALPHA_ZERO)
		return 0;
	if (e->model->flags & EF_SPECIAL_TRANS)
		return -1;
	if (e->drawflags & DRF_TRANSLUCENT)
	{
		if (e->alpha != ENTALPHA_DEFAULT)
			return Stipple_Threshold (ENTALPHA_DECODE(e->alpha));
		return r_model_alpha.value >= 0 ? Stipple_Threshold (r_model_alpha.value) : -1;
	}
	/* Direct draws need not pass through the client's drawflag bridge. */
	if ((e->model->flags & (EF_TRANSPARENT | EF_HOLEY)) == EF_HOLEY &&
	    !ENTALPHA_OPAQUE(e->alpha))
		return Stipple_Threshold (ENTALPHA_DECODE(e->alpha));
	if (e->model->flags & (EF_TRANSPARENT | EF_HOLEY))
		return -1;
	return e->alpha == ENTALPHA_DEFAULT ? 16 : Stipple_Threshold (ENTALPHA_DECODE(e->alpha));
}

#endif	/* __HX2_SOFT_WEB_H */
