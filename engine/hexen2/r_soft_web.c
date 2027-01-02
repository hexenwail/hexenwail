/*
 * r_soft_web.c -- renderer glue for the web software-renderer build.
 *
 * hexenwail's shared client code (cl_main.c, cl_effect.c, cl_parse_h2.rs,
 * menu.c, pr_csqc.c) is written against a handful of renderer-policy
 * symbols that the GL renderer publishes, mostly from gl_rmain.c and
 * gl_postprocess.c. Some of those knobs -- dynamic-light policy in
 * particular -- are meaningful in the software rasteriser too; others
 * describe GPU features that have no software counterpart.
 *
 * This file is the software counterpart of those GL cvar blocks:
 *   - light-policy cvars are real and honoured by the client;
 *   - GPU-only cvars exist so shared code links, and the menu rows that
 *     drive them are hidden under the software renderer (menu.c).
 *
 * See docs/web/SOFTWARE_RENDERER.md.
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

#include "quakedef.h"
#include "soft_colormap.h"

/* --- read by the software build ---------------------------------------
 *
 * Every cvar in this block is honoured here: some translation unit in the
 * software build reads it.  Light policy is read by
 * cl_main.c / cl_effect.c; the others are named where they are read. */
cvar_t	gl_missile_glows = {"gl_missile_glows", "1", CVAR_ARCHIVE};
cvar_t	gl_torch_dlight = {"gl_torch_dlight", "1", CVAR_ARCHIVE};
cvar_t	gl_flashintensity = {"gl_flashintensity", "1", CVAR_ARCHIVE};
cvar_t	gl_extra_dynamic_lights = {"gl_extra_dynamic_lights", "1", CVAR_NONE};
/* Add custom torches at alias model load, just as in GL. */
cvar_t	r_dlight_model_list = {"r_dlight_model_list", "", CVAR_ARCHIVE};

/* Real here too: r_surf.c and r_light.c make the same one-sided test as the
 * GL renderer (GitHub #97).  Default and flags match gl_rmain.c's. */
cvar_t	r_dlight_occlusion = {"r_dlight_occlusion", "1", CVAR_ARCHIVE};

/* Read by r_part.c. */
cvar_t	gl_particles = {"gl_particles", "1", CVAR_ARCHIVE};
/* The particle off switch (uhexen2-a5nn.11).  Real here, not just for
 * linkage: the software R_DrawParticles honours it too. */
cvar_t	r_drawparticles = {"r_drawparticles", "1", CVAR_ARCHIVE};

/* Sprite intersections in d_sprite.c, in view-space world units. */
cvar_t	r_softparticles = {"r_softparticles", "0", CVAR_ARCHIVE};
cvar_t	r_softparticles_scale = {"r_softparticles_scale", "8", CVAR_ARCHIVE};

/* Liquid opacity and surface turbulence, separate from r_waterwarp. */
cvar_t	r_wateralpha = {"r_wateralpha", "0.33", CVAR_ARCHIVE};
cvar_t	gl_waterwarp_speed = {"gl_waterwarp_speed", "0.5", CVAR_ARCHIVE};
cvar_t	gl_waterwarp_amount = {"gl_waterwarp_amount", "0.5", CVAR_ARCHIVE};

/* Read by vid_soft_web.c (VID_RebuildColormap): live fullbright toggle (#12). */
cvar_t	gl_fullbrights = {"gl_fullbrights", "1", CVAR_ARCHIVE};

/* Read by r_main.c (R_PrepareAlias, R_DrawViewModel): model overbright (#12). */
cvar_t	gl_overbright_models = {"gl_overbright_models", "1", CVAR_ARCHIVE};

/* The demo playback bar (uhexen2-itie).  gl_screen.c owns the cvar in the GL
 * build; the software build swaps that file for screen.c, which draws its own
 * copy of the bar (GitHub #123), so the cvar lives here.  Default matches
 * gl_screen.c exactly, or a config round-tripped through the software build
 * would come back to the GL one with the bar turned off. */
cvar_t	scr_demobar_timeout = {"scr_demobar_timeout", "1", CVAR_ARCHIVE};

/* --- GPU-only knobs: present for linkage, hidden in the menu -------
 *
 * Every default here must equal the GL build's, whether or not this build
 * reads the cvar (menu.c reads most of them, to draw rows that are hidden
 * here).  They are CVAR_ARCHIVE, so config.cfg carries them to whichever
 * build reads it next: r_wateralpha "1" and r_dither "0" here used to turn the
 * GL build's water opaque and its dithering off whenever the software build
 * wrote the config first.
 * tools/test_soft_cvar_defaults.py holds every software-only file to the GL
 * definitions, archive flag included. */
cvar_t	r_scale = {"r_scale", "1", CVAR_ARCHIVE};
cvar_t	r_softemu = {"r_softemu", "0", CVAR_ARCHIVE};
cvar_t	r_dither = {"r_dither", "0.5", CVAR_ARCHIVE};
/* The r_softemu sub-cvars (uhexen2-a5nn.3).  Only the one with a menu row
 * has to be here for linkage -- menu.c reads it to draw that row -- but all
 * five are registered so a config written by the GL build round-trips through
 * this one unchanged, which is the same reason r_softemu itself is here. */
cvar_t	r_softemu_mdl_warp = {"r_softemu_mdl_warp", "-1", CVAR_ARCHIVE};
cvar_t	r_softemu_dither_screen = {"r_softemu_dither_screen", "1.0", CVAR_ARCHIVE};
cvar_t	r_softemu_dither_texture = {"r_softemu_dither_texture", "1.0", CVAR_ARCHIVE};
cvar_t	r_softemu_lightmap_banding = {"r_softemu_lightmap_banding", "-1", CVAR_ARCHIVE};
cvar_t	r_softemu_metric = {"r_softemu_metric", "-1", CVAR_ARCHIVE};
cvar_t	r_lightmap_bicubic = {"r_lightmap_bicubic", "0", CVAR_ARCHIVE};
cvar_t	gl_glows = {"gl_glows", "1", CVAR_ARCHIVE};
cvar_t	gl_glow_intensity = {"gl_glow_intensity", "1", CVAR_ARCHIVE};
cvar_t	gl_fxaa = {"gl_fxaa", "0", CVAR_ARCHIVE};
cvar_t	r_hdr = {"r_hdr", "0", CVAR_ARCHIVE};
cvar_t	r_hdr_exposure = {"r_hdr_exposure", "1", CVAR_ARCHIVE};
cvar_t	gl_coloredlight = {"gl_coloredlight", "1", CVAR_ARCHIVE};
/* --- end of the GPU-only knobs --- */

/* The renderer this build runs.  Kept out of the GPU-only block above on
 * purpose: its default deliberately differs from the GL build's ("software"
 * here, "opengl"/"gles" there), because the default names the running
 * backend -- it is per-build identity, not a player setting.  See the
 * EXCEPTIONS entry in tools/test_soft_cvar_defaults.py.  GitHub #103. */
cvar_t	r_renderer = {"r_renderer", "software", CVAR_ARCHIVE};

static void R_Fullbrights_f (cvar_t *var)
{
	(void) var;
	VID_RebuildColormap ();
}

/*
================
R_SoftWebInitCvars

Called from VID_Init(), before Draw_Init()/R_Init(), so that config
execution sees the full cvar set regardless of which renderer is built.
================
*/
void R_SoftWebInitCvars (void)
{
	static qboolean registered = false;

	if (registered)
		return;
	registered = true;

	Cvar_RegisterVariable (&gl_missile_glows);
	Cvar_RegisterVariable (&gl_torch_dlight);
	Cvar_RegisterVariable (&r_dlight_model_list);
	Cvar_RegisterVariable (&gl_flashintensity);
	Cvar_RegisterVariable (&gl_extra_dynamic_lights);
	Cvar_RegisterVariable (&r_dlight_occlusion);

	Cvar_RegisterVariable (&r_scale);
	Cvar_RegisterVariable (&r_softemu);
	Cvar_RegisterVariable (&r_dither);
	Cvar_RegisterVariable (&r_softemu_mdl_warp);
	Cvar_RegisterVariable (&r_softemu_dither_screen);
	Cvar_RegisterVariable (&r_softemu_dither_texture);
	Cvar_RegisterVariable (&r_softemu_lightmap_banding);
	Cvar_RegisterVariable (&r_softemu_metric);
	Cvar_RegisterVariable (&r_lightmap_bicubic);
	Cvar_RegisterVariable (&gl_particles);
	Cvar_RegisterVariable (&r_drawparticles);
	Cvar_RegisterVariable (&gl_fullbrights);
	Cvar_SetCallback (&gl_fullbrights, R_Fullbrights_f);
	Cvar_RegisterVariable (&gl_glows);
	Cvar_RegisterVariable (&gl_glow_intensity);
	Cvar_RegisterVariable (&gl_fxaa);
	Cvar_RegisterVariable (&r_hdr);
	Cvar_RegisterVariable (&r_hdr_exposure);
	Cvar_RegisterVariable (&gl_overbright_models);
	Cvar_RegisterVariable (&gl_coloredlight);
	Cvar_RegisterVariable (&r_softparticles);
	Cvar_RegisterVariable (&r_softparticles_scale);
	Cvar_RegisterVariable (&r_wateralpha);
	Cvar_RegisterVariable (&gl_waterwarp_speed);
	Cvar_RegisterVariable (&gl_waterwarp_amount);
	Cvar_RegisterVariable (&scr_demobar_timeout);
	Cvar_RegisterVariable (&r_renderer);
}

/*
=============================================================================

	per-entity PimpModel overrides

	model.h declares this table as renderer-owned; gl_rmain.c carries the
	GL copy. Behaviour must match exactly, because pr_cmds.c /
	pr_edict.c drive it from QuakeC.

=============================================================================
*/

static pimp_override_t	pimp_overrides[MAX_EDICTS];
static float		null_glow_settings[GLOW_SETTINGS_COUNT];

/* The software renderer draws no glow orbs, but it does cast the pimp light
 * (cl_main.c allocates it), so a self-only light needs the same list as GL:
 * see gl_rmain.c.  #522 */
#define	MAX_PIMP_SELF_ONLY	1024
static int	pimp_self_only[MAX_PIMP_SELF_ONLY];
static int	num_pimp_self_only;

void R_ClearPimpOverrides (void)
{
	memset (pimp_overrides, 0, sizeof(pimp_overrides));
	num_pimp_self_only = 0;
}

pimp_override_t *R_GetPimpOverride (int entnum)
{
	if (entnum < 0 || entnum >= MAX_EDICTS)
		return NULL;
	return &pimp_overrides[entnum];
}

void R_AddPimpSelfOnly (int entnum)
{
	static qboolean	warned;
	int	i;

	if (entnum < 0 || entnum >= MAX_EDICTS)
		return;
	for (i = 0; i < num_pimp_self_only; i++)
	{
		if (pimp_self_only[i] == entnum)
			return;	/* re-pimped every wait */
	}
	if (num_pimp_self_only < MAX_PIMP_SELF_ONLY)
		pimp_self_only[num_pimp_self_only++] = entnum;
	else if (!warned)
	{
		warned = true;
		Con_DPrintf ("R_AddPimpSelfOnly: more than %d self-only controllers, the rest get no orb or light\n",
			     MAX_PIMP_SELF_ONLY);
	}
}

int R_GetPimpSelfOnly (const int **list)
{
	int	i, j;

	for (i = j = 0; i < num_pimp_self_only; i++)
	{
		pimp_override_t	*pimp = &pimp_overrides[pimp_self_only[i]];

		if (!pimp->active || !(pimp->self_orb || pimp->self_light))
			continue;
		pimp_self_only[j++] = pimp_self_only[i];
	}
	num_pimp_self_only = j;
	*list = pimp_self_only;
	return num_pimp_self_only;
}

int R_GetEntityModelFlags (entity_t *e)
{
	int entnum = (int)(e - cl_entities);

	if (entnum >= 0 && entnum < MAX_EDICTS && pimp_overrides[entnum].active
		&& pimp_overrides[entnum].trail_override)
	{
		return pimp_overrides[entnum].trail_flags;
	}
	return e->model ? e->model->flags : 0;
}

int R_GetPimpFlags (entity_t *e, float **gsettings_out)
{
	int entnum = (int)(e - cl_entities);

	if (entnum >= 0 && entnum < MAX_EDICTS && pimp_overrides[entnum].active)
	{
		if (gsettings_out)
			*gsettings_out = pimp_overrides[entnum].glow_settings;
		return pimp_overrides[entnum].ex_flags | (e->model ? e->model->ex_flags : 0);
	}
	if (gsettings_out)
		*gsettings_out = e->model ? e->model->glow_settings : null_glow_settings;
	return e->model ? e->model->ex_flags : 0;
}

/*
================
Fog_ParseServerMessage

svc_fog is a renderer-owned message: cl_parse_h2.rs dispatches it
unconditionally and each renderer supplies the handler (the GL build
does so from gl_fog.c). The software rasteriser has no fog, but the
payload -- [byte] density, [byte] red, [byte] green, [byte] blue,
[short] fade time -- still has to be drained or the rest of the server
message is parsed at the wrong offset.
================
*/
void Fog_ParseServerMessage (void)
{
	MSG_ReadByte();
	MSG_ReadByte();
	MSG_ReadByte();
	MSG_ReadByte();
	MSG_ReadShort();
}

/*
================
GL_PostProcess_ResetWaterwarpPreview

The software renderer's water warp is applied by d_scan.c during
rasterisation, so there is no preview state to reset.
================
*/
void GL_PostProcess_ResetWaterwarpPreview (void)
{
}

void GL_PostProcess_RequestWaterwarpPreview (float duration)
{
	(void) duration;
}

/*
================
Mod_ReuploadAliasSkins

pr_cmds.c calls this when pimpmodel() changes a flag that decides how a skin
was uploaded.  Software skins are never uploaded anywhere -- they stay in the
hunk as palettized texels the rasterizer samples directly -- so there is
nothing to redo.
================
*/
void Mod_ReuploadAliasSkins (qmodel_t *mod)
{
	(void) mod;
}

/*
================
Sky_LoadSkyBox

The software renderer draws the classic two-layer scrolling sky from the
map's sky texture (r_sky.c / d_sky.c).  A six-sided skybox has no rasterizer
behind it, so svc_skybox is accepted and ignored rather than refused.
================
*/
void Sky_LoadSkyBox (const char *name)
{
	(void) name;
}
