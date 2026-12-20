/* r_misc.c --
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
#include "screen.h"
#include "gl_fbo.h"
#include "gl_matrix.h"
#include "particle_profile.h"
#include "gl_lightcluster.h"
#include "gl_shadow.h"
#include "r_rtlights.h"
#include "gl_coronas.h"	/* r_coronas (#1304 L6) */
#include "gl_ssao.h"
#include "hashindex.h"
#include "img_load.h"
#include "gl_sky.h"
#include "gl_pipeline.h"	/* R_SetClearColor */
#include "gl_texteff.h"	/* R_TextEff_Init, R_TextEff_Apply after a purge (#808) */
#include "gl_envmap.h"	/* R_EnvMap_Init (#31) */
#include "r_dlightvis.h"
#include "gl_waterreflect.h"	/* r_water_planar (#30) */
#include "r_dlightmark.h"
#include "menu_quake.h"	/* MQ_ArtPurged */

/* gl_fog.c */
void Fog_Init (void);
void Fog_NewMap (void);

/* gl_rsurf.c */
void R_OverbrightChanged (cvar_t *var);

byte			*playerTranslation;
const int	color_offsets[MAX_PLAYER_CLASS] =
{
		2 * 14 * 256,
		0,
		1 * 14 * 256,
		2 * 14 * 256,
		2 * 14 * 256
#if defined(H2W)
		,
		2 * 14 * 256
#endif
};

cvar_t			gl_purge_maptex = {"gl_purge_maptex", "1", CVAR_NONE};

/* Developer diagnostic for stale texture-handle aliasing (uhexen2-0fsq):
 * 0 = silent (default)
 * 1 = log every GL_LoadTexture rebind (handle reissued via glDelete+glGen)
 *     and every D_ClearOpenGLTextures batch.  Watch the console while
 *     Mathuzzz reproes the random-corruption symptom; mid-map rebinds
 *     of skins or world textures are the suspect path. */
cvar_t			gl_log_texgen = {"gl_log_texgen", "0", CVAR_NONE};

qboolean		flush_textures;
int			gl_texlevel;
extern int		menu_numcachepics;
extern cachepic_t	menu_cachepics[MAX_CACHED_PICS];
extern hashindex_t	hash_gltextures;
extern hashindex_t	hash_cachepics;

extern void R_InitBubble (void);

/*
==================
R_InitTextures
==================
*/
void	R_InitTextures (void)
{
	int		x, y, m;
	byte	*dest;

// create a simple checkerboard texture for the default
	r_notexture_mip = (texture_t *) Hunk_AllocName (sizeof(texture_t) + 16*16+8*8+4*4+2*2, "notexture");

	r_notexture_mip->width = r_notexture_mip->height = 16;
	r_notexture_mip->offsets[0] = sizeof(texture_t);
	r_notexture_mip->offsets[1] = r_notexture_mip->offsets[0] + 16*16;
	r_notexture_mip->offsets[2] = r_notexture_mip->offsets[1] + 8*8;
	r_notexture_mip->offsets[3] = r_notexture_mip->offsets[2] + 4*4;

	for (m = 0; m < 4; m++)
	{
		dest = (byte *)r_notexture_mip + r_notexture_mip->offsets[m];

		for (y = 0; y < (16 >> m); y++)
		{
			for (x = 0; x < (16 >> m); x++)
			{
				if ( (y < (8 >> m)) ^ (x < (8 >> m)) )
					*dest++ = 0;
				else
					*dest++ = 0xff;
			}
		}
	}
}


#define	TEXSIZE		16	/* was 8 */
/*
static byte dottexture[TEXSIZE][TEXSIZE] =
{
	{0,1,1,0,0,0,0,0},
	{1,1,1,1,0,0,0,0},
	{1,1,1,1,0,0,0,0},
	{0,1,1,0,0,0,0,0},
	{0,0,0,0,1,0,0,0},
	{0,0,0,0,1,0,0,1},
	{0,0,0,0,0,0,1,0},
	{0,0,0,1,0,0,0,1},
};
*/

static byte dottexture[TEXSIZE][TEXSIZE] =
{
	{0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},//1
	{0,0,0,1,0,1,0,0,0,0,0,0,1,1,0,0},
	{0,0,0,0,1,0,0,0,0,0,0,1,1,1,1,0},
	{0,1,0,1,1,1,0,1,0,0,0,1,1,1,1,0},//4
	{0,0,1,1,1,1,1,0,0,0,0,0,1,1,0,0},
	{0,1,0,1,1,1,0,1,0,0,0,0,0,0,0,0},
	{0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0},
	{0,0,0,1,0,1,0,0,0,0,0,0,0,0,0,0},//8
	{0,0,0,0,0,0,0,0,0,0,1,1,1,0,0,0},
	{0,0,0,0,0,0,0,0,0,1,1,1,0,1,0,0},
	{0,0,0,0,0,0,0,0,1,1,0,1,1,0,1,0},
	{0,0,0,1,0,0,0,0,1,1,1,1,1,0,1,0},//12
	{0,1,1,1,0,0,0,0,1,1,0,1,1,0,1,0},
	{0,0,1,1,1,0,0,0,0,1,1,1,0,1,0,0},
	{0,0,1,0,0,0,0,0,0,0,1,1,1,0,0,0},
	{0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},//16
};

static cvar_t r_particle_jsatlas = {"r_particle_jsatlas", "0", CVAR_ARCHIVE};
static GLuint js_particletexture;

GLuint R_JSParticleTexture (void)
{
	return r_particle_jsatlas.integer ? js_particletexture : 0;
}

/* Keep this 1 KiB atlas in the static set, even when disabled. Loading it
 * on demand puts it above gl_texlevel where map changes delete it, and
 * changes the number of static textures rebuilt on vid_restart (#1018). */
static void R_InitJSParticleAtlas (void)
{
	byte data[TEXSIZE][TEXSIZE][4];
	int x, y;

	memset (data, 255, sizeof(data));
	for (y = 0; y < TEXSIZE; ++y)
		for (x = 0; x < TEXSIZE; ++x)
			data[y][x][3] = Particle_AtlasAlpha (x, y);
	js_particletexture = GL_LoadTexture ("", (byte *)data, TEXSIZE, TEXSIZE,
					    TEX_ALPHA | TEX_RGBA | TEX_LINEAR);
}

void R_InitParticleTexture (void)
{
	int		x, y;
	byte	data[TEXSIZE][TEXSIZE][4];
	byte	*external_data;
	int		ext_width, ext_height;
	qboolean	has_alpha;

	R_InitDecalTexture ();

	// Try external particle texture first
	// Check common particle texture names
	external_data = IMG_LoadExternalTexture("particle", &ext_width, &ext_height, &has_alpha);
	if (!external_data)
		external_data = IMG_LoadExternalTexture("particles/particle", &ext_width, &ext_height, &has_alpha);
	if (!external_data)
		external_data = IMG_LoadExternalTexture("particles/blood", &ext_width, &ext_height, &has_alpha);

	if (external_data)
	{
		Con_Printf ("Loaded external particle texture\n");
		particletexture = GL_LoadTexture("particle", external_data, ext_width, ext_height,
					TEX_ALPHA | TEX_RGBA | TEX_LINEAR);
		free(external_data);
	}
	else
	{
		// Fall back to procedurally generated particle texture
		for (x = 0; x < TEXSIZE; x++)
		{
			for (y = 0; y < TEXSIZE; y++)
			{
				data[y][x][0] = 255;
				data[y][x][1] = 255;
				data[y][x][2] = 255;
				data[y][x][3] = dottexture[x][y]*255;
			}
		}

		particletexture = GL_LoadTexture("", (byte *)data, TEXSIZE, TEXSIZE, TEX_ALPHA | TEX_RGBA | TEX_LINEAR);
	}

	R_InitJSParticleAtlas ();
}

void R_InitExtraTextures (void)
{
	int	i;

	for (i = 0; i < MAX_EXTRA_TEXTURES; i++)
		gl_extra_textures[i] = GL_UNUSED_TEXTURE;

	// see R_TranslatePlayerSkin() below
	R_GenTextures(MAX_CLIENTS, playertextures);
}

qboolean r_envmap;

/* A separate single-sample colour target avoids front-buffer reads (not
 * available on ES), window size limits, postprocessing and HUD overlays.
 * Give each face a frame slot as in timerefresh, but never present it. */
enum { ENV_SIZE = 256 };

static int R_EnvmapFaces (byte *pixels)
{
	static const vec3_t angles[] = {
		{0, 0, 0}, {0, 90, 0}, {0, 180, 0}, {0, 270, 0}, {-90, 0, 0}, {90, 0, 0}
	};
	char name[] = "env0.rgb";
	GLuint	fbo, color, depth, prev;
	GLint	vp[4];
	int	i = 0;

	GL_BeginRendering (&glx, &gly, &glwidth, &glheight);
	R_GetViewport (vp);
	prev = R_FramebufferBinding (GL_FRAMEBUFFER_BINDING);

	R_GenTextures (1, &color);
	R_BindTextureForEdit (GL_TEXTURE_2D, color);
	R_TexImage2D (GL_TEXTURE_2D, color, 0, GL_RGBA8, ENV_SIZE, ENV_SIZE,
		      GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	R_TexSetFilter (GL_TEXTURE_2D, color, GL_NEAREST, GL_NEAREST);
	R_BindTextureForEdit (GL_TEXTURE_2D, 0);
	R_GenRenderbuffers (1, &depth);
	R_BindRenderbuffer (GL_RENDERBUFFER, depth);
	R_RenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, ENV_SIZE, ENV_SIZE);
	R_BindRenderbuffer (GL_RENDERBUFFER, 0);
	R_GenFramebuffers (1, &fbo);
	R_BindFramebuffer (GL_FRAMEBUFFER, fbo);
	R_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
	R_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
	if (R_CheckFramebufferStatus (GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		goto done;
	for (; i < 6; ++i)
	{
		if (i)
		{
			R_BindFramebuffer (GL_FRAMEBUFFER, prev);
			GL_EndRendering ();
			GL_BeginRendering (&glx, &gly, &glwidth, &glheight);
			R_BindFramebuffer (GL_FRAMEBUFFER, fbo);
		}
		glwidth = glheight = ENV_SIZE;
		name[3] = '0' + i;
		VectorCopy (angles[i], r_refdef.viewangles);
		R_ClearBuffers (GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
		R_PushDlights ();
		R_RenderView ();
#ifndef USE_GLES
		/* This view has no matching occlusion pyramid. */
		R_HiZ_ForgetView ();
#endif
		if (!R_ReadPixels (0, 0, ENV_SIZE, ENV_SIZE, GL_RGBA, GL_UNSIGNED_BYTE, pixels) ||
		    FS_WriteFile (name, pixels, ENV_SIZE * ENV_SIZE * 4))
			break;
	}
done:
	R_BindFramebuffer (GL_FRAMEBUFFER, prev);
	R_DeleteFramebuffers (1, &fbo);
	R_DeleteRenderbuffers (1, &depth);
	R_DeleteTextures (1, &color);
	R_SetViewport (vp[0], vp[1], vp[2], vp[3]);
	GL_EndRendering ();
	return i;
}

static void R_Envmap_f (void)
{
	const refdef_t view = r_refdef;
	const int x = glx, y = gly, w = glwidth, h = glheight;
	const qboolean skip = scr_skipupdate;
	char path[FS_WRITEPATH_SIZE];
	byte *pixels;
	int i, err;

	if (cmd_source != src_command)
		return;
	if (cls.state != ca_connected || cls.signon != SIGNONS ||
	    !cl.worldmodel || !r_worldentity.model || r_norefresh.integer)
	{
		Con_Printf ("envmap: need an active world view\n");
		return;
	}
	FS_MakePath_BUF (FS_USERDIR, &err, path, sizeof(path), "env0.rgb");
	if (err)
	{
		Con_Printf ("envmap: output path too long\n");
		return;
	}
	pixels = (byte *) malloc (ENV_SIZE * ENV_SIZE * 4);
	if (!pixels)
	{
		Con_Printf ("envmap: out of memory\n");
		return;
	}

	scr_skipupdate = r_envmap = true;
	/* R_SetupGL scales this logical rectangle to glwidth by glheight. */
	r_refdef.vrect.x = r_refdef.vrect.y = 0;
	r_refdef.vrect.width = vid.width;
	r_refdef.vrect.height = vid.height;
	r_refdef.fov_x = r_refdef.fov_y = 90;
	GL_MatrixMode (GL_MAT_PROJECTION);
	GL_PushMatrix ();
	GL_MatrixMode (GL_MAT_MODELVIEW);
	GL_PushMatrix ();
	i = R_EnvmapFaces (pixels);
	GL_MatrixMode (GL_MAT_PROJECTION);
	GL_PopMatrix ();
	GL_MatrixMode (GL_MAT_MODELVIEW);
	GL_PopMatrix ();
	r_refdef = view;
	AngleVectors (view.viewangles, vpn, vright, vup);
	glx = x; gly = y; glwidth = w; glheight = h;
	scr_skipupdate = skip;
	r_envmap = false;
	free (pixels);
	if (i == 6)
		Con_Printf ("envmap: wrote env0.rgb through env5.rgb\n");
	else
		Con_Printf ("envmap: could not capture env%d.rgb\n", i);
}

/*
====================
R_TimeRefresh_f

For program optimization
====================
*/
static void R_TimeRefresh_f (void)
{
	int		i;
	double		start, stop, time;

	if (cls.state != ca_connected)
	{
		Con_Printf("Not connected to a server\n");
		return;
	}

	start = Sys_DoubleTime ();
	for (i = 0; i < 128; i++)
	{
		GL_BeginRendering(&glx, &gly, &glwidth, &glheight);
		r_refdef.viewangles[1] = i/128.0*360.0;
		R_RenderView ();
		GL_EndRendering ();
	}

	glFinish_fp ();
	stop = Sys_DoubleTime ();
	time = stop-start;
	Con_Printf ("%f seconds (%f fps)\n", time, 128/time);
}

/*
====================
R_SetClearColor_f -- johnfitz
====================
*/
static void R_SetClearColor_f (cvar_t *var)
{
	int s = var->integer & 0xFF;
	byte *rgb = (byte *)(d_8to24table + s);
	R_SetClearColor (rgb[0]/255.0, rgb[1]/255.0, rgb[2]/255.0, 0);
}

/*
===============
R_Model_ExtraFlags_List_f -- Ironwail (johnfitz)

Re-apply engine-set extra flags (MOD_NOLERP, MOD_NOSHADOW) to every
cached model when r_nolerp_list or r_noshadow_list changes at runtime.
===============
*/
static void R_Model_ExtraFlags_List_f (cvar_t *var)
{
	int i;
	for (i = 0; i < MAX_MODELS; i++)
		Mod_SetExtraFlags (cl.model_precache[i]);
}

/*
===============
R_Init
===============
*/
void R_Init (void)
{
	static cvar_t alias_force_liquid = {"gl_force_liguid_transparency", "0", CVAR_NONE};

	Cmd_AddCommand ("timerefresh", R_TimeRefresh_f);
	Cmd_AddCommand ("envmap", R_Envmap_f);
	Cmd_AddCommand ("pointfile", R_ReadPointFile_f);
	Cmd_AddCommand ("r_aliasinfo", R_AliasInfo_f);	/* uhexen2-khsa diagnostic */
	Cmd_AddCommand ("r_glowinfo", R_GlowInfo_f);	/* #518 */
	R_DlightVis_Init ();	/* GitHub #97 */

	Cvar_RegisterVariable (&r_norefresh);
	Cvar_RegisterVariable (&r_lightmap);
	Cvar_RegisterVariable (&r_fullbright);
	Cvar_RegisterVariable (&r_waterwarp);
	Cvar_RegisterVariable (&r_drawentities);
	Cvar_RegisterVariable (&r_drawviewmodel);
	Cvar_RegisterVariable (&r_shadows);
	Cvar_RegisterVariable (&gl_shadowalpha);
	Cvar_RegisterVariable (&gl_shadowstencil);
	Cvar_RegisterVariable (&r_brush_alpha);
	Cvar_RegisterVariable (&r_model_alpha);
	Cvar_SetCallback (&r_model_alpha, Mod_WaterAlphaChanged);
	Cvar_RegisterVariable (&r_fx_alpha);
	Cvar_RegisterVariable (&gl_spritealpha);
	Cvar_RegisterVariable (&r_force_liquid_transparency);
	Cvar_RegisterAlias (&alias_force_liquid, &r_force_liquid_transparency);
	Cvar_RegisterVariable (&r_mirroralpha);
	Cvar_RegisterVariable (&r_wateralpha);
	Cvar_SetCallback (&r_wateralpha, Mod_WaterAlphaChanged);
	Cvar_RegisterVariable (&r_litwater);
	Cvar_RegisterVariable (&r_skyalpha);
	Cvar_RegisterVariable (&r_dynamic);
	R_LightCluster_Init ();	/* uhexen2-a5nn.1 phase A */
	R_Shadow_Init ();	/* GitHub #97, the cube shadow maps */
	R_RTLights_Init ();	/* GitHub #158, the map's realtime lights */
	R_Coronas_Init ();	/* r_coronas, #1304 L6 */
	R_SSAO_Init ();		/* GitHub #188 */
	R_WaterReflect_Init ();	/* GitHub #30 */
	Cvar_RegisterVariable (&r_lerplightstyles);
	/* Ironwail parity toggles, uhexen2-a5nn.11 */
	Cvar_RegisterVariable (&r_drawworld);
	Cvar_RegisterVariable (&r_flatlightstyles);
	Cvar_RegisterVariable (&r_oldskyleaf);
	Cvar_RegisterVariable (&r_drawparticles);
	Cvar_RegisterVariable (&r_noshadow_list);
	/* Same callback r_nolerp_list uses: it re-runs Mod_SetExtraFlags over
	 * every cached model, and Mod_SetExtraFlags now resolves both lists. */
	Cvar_SetCallback (&r_noshadow_list, R_Model_ExtraFlags_List_f);
	Cvar_RegisterVariable (&r_farclip);
	Cvar_RegisterVariable (&r_entdist);
	Cvar_RegisterVariable (&r_viewmodel_fov);
	Cvar_RegisterVariable (&r_menupanel_dist);
	Cvar_RegisterVariable (&r_menupanel_lift);
	Cvar_RegisterVariable (&r_lavaalpha);
	Cvar_RegisterVariable (&r_slimealpha);
	Cvar_RegisterVariable (&r_telealpha);
	Cvar_RegisterVariable (&r_turbalpha);
	Cvar_RegisterVariable (&r_turbtjunc);
	Cvar_RegisterVariable (&r_caustics);
	Cvar_RegisterVariable (&r_caustics_intensity);
	R_TextEff_Init ();	/* after r_caustics_intensity, which it aliases (#808) */
	R_EnvMap_Init ();	/* #31 */
	Cvar_RegisterVariable (&r_novis);
	Cvar_RegisterVariable (&r_lerpmodels);
	Cvar_RegisterVariable (&r_lerpmodels_quake);
	Cvar_RegisterVariable (&r_lerp_viewmodel);
	Cvar_RegisterVariable (&r_lerp_fixed);
	Cvar_RegisterVariable (&r_lerp_muzzle);
	Cvar_RegisterVariable (&r_lerp_model_light);
	Cvar_RegisterVariable (&r_lightprobes);
	Cvar_RegisterVariable (&r_lerp_complete);
	Cvar_RegisterVariable (&r_nolerp_list);
	Cvar_SetCallback (&r_nolerp_list, R_Model_ExtraFlags_List_f);
	Cvar_RegisterVariable (&r_lerp_autodetect);
	Cvar_SetCallback (&r_lerp_autodetect, R_Model_ExtraFlags_List_f);
	Cvar_RegisterVariable (&r_lerp_autodetect_threshold);
	Cvar_SetCallback (&r_lerp_autodetect_threshold, R_Model_ExtraFlags_List_f);
	Cvar_RegisterVariable (&r_showbboxes);
	Cvar_RegisterVariable (&r_showskel);
	Cvar_RegisterVariable (&r_showtris);
	Cvar_RegisterVariable (&r_showbboxes_think);
	Cvar_RegisterVariable (&r_showbboxes_health);
	Cvar_RegisterVariable (&r_showbboxes_targets);
	Cvar_RegisterVariable (&r_showbboxes_links);
	Cvar_RegisterVariable (&r_showfields);
	Cvar_RegisterVariable (&r_showfields_align);
	R_ShowBBoxes_InitCommands ();
	Cvar_RegisterVariable (&r_pointfile_depthtest);
	Cvar_RegisterVariable (&r_speeds);
	{ extern cvar_t r_speeds_gpufinish; Cvar_RegisterVariable (&r_speeds_gpufinish); }
	Cvar_RegisterVariable (&gl_finish);
	Cvar_RegisterVariable (&r_wholeframe);
	Cvar_RegisterVariable (&r_alphasort);
	Cvar_RegisterVariable (&r_vm_watch);
	Cvar_RegisterVariable (&r_clearcolor);
	Cvar_SetCallback (&r_clearcolor, R_SetClearColor_f);
	Cvar_RegisterVariable (&r_external_textures);
	Cvar_RegisterVariable (&r_texture_streaming);
	Cvar_RegisterVariable (&r_texture_external);	/* deprecated; uhexen2-yz1b */
	Cvar_SetCallback (&r_texture_external, R_TextureExternal_Deprecated);
	Cvar_RegisterVariable (&r_texture_external_hud);
	Cvar_SetCallback (&r_texture_external_hud, Draw_ExternalHud_f);
	Cvar_RegisterVariable (&r_materialmaps);
	Cvar_RegisterVariable (&r_normalmap_intensity);
	Cvar_RegisterVariable (&r_gloss_intensity);
	Cvar_RegisterVariable (&r_gloss_exponent);
	Cvar_RegisterVariable (&r_offsetmapping);
	Cvar_RegisterVariable (&r_offsetmapping_scale);
	Cvar_RegisterVariable (&r_deluxemapping);

	Cvar_RegisterVariable (&gl_clear);
	{
		extern cvar_t r_gpucull;
		Cvar_RegisterVariable (&r_gpucull);
	}
#ifndef USE_GLES
	{
		extern cvar_t gl_hiz_cull;
		extern cvar_t gl_hiz_stats;
		Cvar_RegisterVariable (&gl_hiz_cull);
		Cvar_RegisterVariable (&gl_hiz_stats);
	}
	R_WorldCull_Init ();
#endif
	Cvar_RegisterVariable (&gl_cull);
	Cvar_RegisterVariable (&gl_smoothmodels);
	Cvar_RegisterVariable (&gl_polyblend);
	Cvar_RegisterVariable (&gl_cshiftpercent);
	Cvar_RegisterVariable (&gl_flashblend);
	Cvar_RegisterVariable (&gl_playermip);
	Cvar_RegisterVariable (&gl_nocolors);
	Cvar_RegisterVariable (&gl_waterripple);
	Cvar_RegisterVariable (&gl_subdivide_size);
	Cvar_RegisterVariable (&r_dlight_model_list);	/* uhexen2-vdmz */
	Cvar_RegisterVariable (&r_dlight_occlusion);	/* GitHub #97 */
	Cvar_RegisterVariable (&r_water_pixel_warp);	/* uhexen2-9o7u */
	Cvar_RegisterVariable (&gl_waterwarp_speed);
	Cvar_RegisterVariable (&gl_waterwarp_amount);
	Cvar_RegisterVariable (&gl_particles);

	Cvar_RegisterVariable (&gl_zfix);
	Cvar_RegisterVariable (&gl_purge_maptex);
	Cvar_RegisterVariable (&gl_log_texgen);

	Cvar_RegisterVariable (&gl_keeptjunctions);
	Cvar_RegisterVariable (&gl_reporttjunctions);

	Cvar_RegisterVariable (&gl_fullbrights);
	Cvar_RegisterVariable (&gl_overbright_models);
	Cvar_RegisterVariable (&gl_overbright);
	Cvar_SetCallback (&gl_overbright, R_OverbrightChanged);
	Cvar_RegisterVariable (&r_lightmap_bicubic);
	Cvar_RegisterVariable (&gl_fxaa);
	Cvar_RegisterVariable (&gl_lmatlas);
	Cvar_RegisterVariable (&r_gpulightstyles);
	Cvar_RegisterVariable (&r_motionblur);
	Cvar_RegisterVariable (&r_alias_gpu);
	{ extern cvar_t r_brush_inst; Cvar_RegisterVariable (&r_brush_inst); }
	{ extern cvar_t r_brush_inst_offset; Cvar_RegisterVariable (&r_brush_inst_offset); }
	Cvar_RegisterVariable (&r_alphatocoverage);
	{ extern cvar_t r_alias_minlight; Cvar_RegisterVariable (&r_alias_minlight); }
	Cvar_RegisterVariable (&gl_glows);
	Cvar_RegisterVariable (&gl_missile_glows);
	Cvar_RegisterVariable (&gl_torch_dlight);
	Cvar_RegisterVariable (&gl_glow_intensity);
	Cvar_RegisterVariable (&gl_flashintensity);
	Cvar_RegisterVariable (&gl_other_glows);

	Cvar_RegisterVariable (&gl_coloredlight);
	Cvar_RegisterVariable (&gl_extra_dynamic_lights);

	R_InitBubble();

	TexMgr_Init ();
	R_InitParticles ();
	R_InitDecals ();
	Cvar_RegisterVariable (&r_particle_jsatlas);
	R_InitParticleTexture ();
	R_InitExtraTextures ();
	Sky_Init ();
	Fog_Init ();

	R_SetClearColor_f (&r_clearcolor);

	playerTranslation = (byte *)FS_LoadHunkFile ("gfx/player.lmp", NULL);
	if (!playerTranslation)
		Sys_Error ("Couldn't load gfx/player.lmp");
}

/*
===============
R_TranslatePlayerSkin

Translates a skin texture by the per-player color lookup
===============
*/
extern	byte	player_8bit_texels[MAX_PLAYER_CLASS][620*245];

void R_TranslatePlayerSkin (int playernum)
{
	int		top, bottom;
	byte		translate[256];
	unsigned int	translate32[256];
	unsigned int	i, j;
	qmodel_t	*model;
	aliashdr_t	*paliashdr;
	byte		*original;
	unsigned int	pixels[512*256], *out;
	unsigned int	scaled_width, scaled_height;
	int		inwidth, inheight;
	byte		*inrow;
	unsigned int	frac, fracstep;
	byte		*sourceA, *sourceB, *colorA, *colorB;
	int		playerclass = (int)cl.scores[playernum].playerclass;
	int		s;
//	char		texname[20];

	/* Only Hexen II class skins have saved translation texels. */
	model = cl_entities[1+playernum].model;
	if (!model || !model->path_id || playerclass < 1 || playerclass > MAX_PLAYER_CLASS)
		return;

	for (i = 0; i < 256; i++)
		translate[i] = i;

	top = (cl.scores[playernum].colors & 0xf0) >> 4;
	bottom = (cl.scores[playernum].colors & 15);

	if (top > 10)
		top = 0;
	if (bottom > 10)
		bottom = 0;

	top -= 1;
	bottom -= 1;

	colorA = playerTranslation + 256 + color_offsets[playerclass-1];
	colorB = colorA + 256;
	sourceA = colorB + 256 + (top * 256);
	sourceB = colorB + 256 + (bottom * 256);
	for (i = 0; i < 256; i++, colorA++, colorB++, sourceA++, sourceB++)
	{
		if (top >= 0 && (*colorA != 255))
			translate[i] = *sourceA;
		if (bottom >= 0 && (*colorB != 255))
			translate[i] = *sourceB;
	}

	//
	// locate the original skin pixels
	//
	// class limit is mission pack dependant
	s = (gameflags & GAME_PORTALS) ? MAX_PLAYER_CLASS : MAX_PLAYER_CLASS - PORTALS_EXTRA_CLASSES;
	if (playerclass >= 1 && playerclass <= s)
		original = player_8bit_texels[playerclass-1];
	else	original = player_8bit_texels[0];

	paliashdr = (aliashdr_t *)Mod_Extradata (model);
	s = paliashdr->skinwidth * paliashdr->skinheight;
	if (s & 3)
		Sys_Error ("%s: s&3", __thisfunc__);

	for (i = 0; i < 256; i++)
		translate32[i] = d_8to24table[translate[i]];
	scaled_width  = gl_max_size < 512 ? gl_max_size : 512;
	scaled_height = gl_max_size < 256 ? gl_max_size : 256;

	// allow users to crunch sizes down even more if they want
	scaled_width >>= gl_playermip.integer;
	scaled_height >>= gl_playermip.integer;

	inwidth = paliashdr->skinwidth;
	inheight = paliashdr->skinheight;
	out = pixels;
	fracstep = inwidth*0x10000/scaled_width;
	for (i = 0; i < scaled_height; i++, out += scaled_width)
	{
		inrow = original + inwidth*(i*inheight/scaled_height);
		frac = fracstep >> 1;
		for (j = 0; j < scaled_width; j += 4)
		{
			out[j] = translate32[inrow[frac>>16]];
			frac += fracstep;
			out[j+1] = translate32[inrow[frac>>16]];
			frac += fracstep;
			out[j+2] = translate32[inrow[frac>>16]];
			frac += fracstep;
			out[j+3] = translate32[inrow[frac>>16]];
			frac += fracstep;
		}
	}

// playertextures doesn't like GL_LoadTexture() and its associated glDeleteTextures()
// call, not sure why for now, so I have to do this the old way until I figure it out.
//	q_snprintf(texname, 19, "player%i", playernum);
//	playertextures[playernum] = GL_LoadTexture(texname, (byte *)pixels, scaled_width, scaled_height, TEX_RGBA|TEX_LINEAR);
	R_BindTextureSlot (0, playertextures[playernum]);
	R_TexImage2D(GL_TEXTURE_2D, playertextures[playernum], 0, gl_solid_format, scaled_width, scaled_height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	R_TexSetFilter(GL_TEXTURE_2D, playertextures[playernum], GL_LINEAR, GL_LINEAR);
}

/*
===============
R_NewMap
===============
*/
void R_NewMap (void)
{
	int		i;


	for (i = 0; i < 256; i++)
		d_lightstylevalue[i] = 264;		// normal light value

	/* Restore alias model defaults BEFORE clearing per-entity overrides:
	 * the next map's misc_modelpimp entities will re-pimp from clean
	 * MDL state, and any flag/glow mutation from the previous map's
	 * pimpmodel calls is rolled back here.  uhexen2-oq0a. */
	Mod_RestoreAliasModelDefaults ();
	R_ClearPimpOverrides ();

	memset (&r_worldentity, 0, sizeof(r_worldentity));
	r_worldentity.model = cl.worldmodel;

	/* Streamed sidecars can also enable the material path at first bind. */
	gl_materialmaps_present = Mod_MaterialMapsPresent ();

	if (!cl.worldmodel) {
		return;
	}

	/* Set draw distance based on protocol — mod maps (protocol 21)
	 * tend to be larger and need more draw distance */
	{
		extern int sv_protocol;
		if (sv_protocol >= 21)
			Cvar_SetValue ("r_farclip", 16384);
		else
			Cvar_SetValue ("r_farclip", 8192);
	}

	R_InitEfrags ();
	r_viewleaf = NULL;
	R_ClearParticles ();
	R_ClearDecals ();
	R_ClearLightProbes ();
	R_ClearPointFile ();

	/* A world with no visdata is a world vis never ran on -- most often
	 * because qbsp found a leak and stopped, which is exactly when the
	 * mapper wants the .pts path.  Say so and load it without being asked;
	 * `pointfile leak` stays quiet if there is no .pts to load, so a map
	 * that simply shipped unvis'd costs one warning line and nothing else.
	 * Ironwail 26902e0e2. */
	if (!cl.worldmodel->visdata)
	{
		Con_Printf ("Warning: %s has no visibility data -- the map leaked, or vis was never run.\n",
			    cl.worldmodel->name);
		Cbuf_AddText ("pointfile leak\n");
	}

	/* Ahead of R_BuildWorldCull, which leaves the mirror's surfaces out
	 * of the compute cull (#517). */
	mirrortexturenum = -1;
	for (i = 0; i < cl.worldmodel->numtextures; i++)
	{
		if (cl.worldmodel->textures[i] &&
		    !strncmp(cl.worldmodel->textures[i]->name,"window02_1",10) )
			mirrortexturenum = i;
	}

	GL_BuildLightmaps ();
	R_BuildWorldVBO ();
	R_BuildSkyStencilVBO ();
#ifndef USE_GLES
	R_BuildWorldCull ();
#endif

	// identify sky texture
	skytexturenum = -1;
	Sky_NewMap ();
	Fog_NewMap ();
	R_DlightVis_NewMap ();	/* GitHub #97 */
	R_DlightMark_NewMap ();	/* GitHub #496 */
	R_Shadow_NewMap ();	/* GitHub #97: the maps are of the old world */
	R_RTLights_NewMap ();	/* GitHub #158 */
	for (i = 0; i < cl.worldmodel->numtextures; i++)
	{
		if (!cl.worldmodel->textures[i])
			continue;
		if (!strncmp(cl.worldmodel->textures[i]->name,"sky",3) )
			skytexturenum = i;
	}
#ifdef QUAKE2
	R_LoadSkys ();
#endif
}


/* D_ClearOpenGLTexture
   this procedure (called by Host_ClearMemory/SV_SpawnServer in hexen2 on new
   map, or by CL_ClearState/CL_ParseServerData in HW on new connection) will
   purge all OpenGL textures beyond static ones (console, menu, etc, whatever
   was loaded at initialization time). This will save a lot of video memory,
   because the textures won't keep accumulating from map to map, thus bloating
   more and more the more time the client is running, which gets pretty nasty
   on 8-16-32M machines with OpenGL drivers like nVidia, which cache all
   textures in system memory. (Pa3PyX)
*/
void D_ClearOpenGLTextures (int last_tex)
{
	int		i, key;

	if (gl_log_texgen.integer)
		Con_Printf ("[texgen] f=%d D_ClearOpenGLTextures: freeing %d handles "
			    "(keep first %d, total before %d)\n",
			    host_framecount, numgltextures - last_tex,
			    last_tex, numgltextures);

	// Delete OpenGL textures
	for (i = last_tex; i < numgltextures; i++)
	{
		/* A slot GL_LoadTexture retired already had its name deleted and its
		 * hash entry removed; the name may since have been recycled to a live
		 * texture, so do not delete it a second time.  uhexen2-owyq. */
		if (gltextures[i].texnum == GL_UNUSED_TEXTURE)
			continue;
		if (gl_log_texgen.integer >= 2)
			Con_Printf ("[texgen]    drop %lu '%s'\n",
				    (unsigned long)gltextures[i].texnum,
				    gltextures[i].identifier);
		R_DeleteTextures (1, &(gltextures[i].texnum));
		key = Hash_GenerateKeyString (&hash_gltextures, gltextures[i].identifier, true);
		Hash_Remove(&hash_gltextures, key, i);
	}

	memset(&(gltextures[last_tex]), 0, (numgltextures - last_tex) * sizeof(gltexture_t));
	numgltextures = last_tex;

	// Clear menu pic cache
	memset(menu_cachepics, 0, menu_numcachepics * sizeof(cachepic_t));
	menu_numcachepics = 0;
	Hash_Clear(&hash_cachepics);

	/* Quake's status bar loads its art late, above gl_texlevel, so this
	 * range just took it; it reloads the next time it draws.  #997 */
	SbarQ_TexturesPurged ();
	/* ...and so do the Quake menus' (#1227) */
	MQ_ArtPurged ();
	/* ...and r_particledesc's textures (#1304 R1) */
	R_PartScript_TexturesPurged ();

	Con_DPrintf ("Purged OpenGL textures\n");
}

void D_FlushCaches (void)
{
	if (numgltextures - gl_texlevel > 0 && flush_textures && gl_purge_maptex.integer)
	{
		D_ClearOpenGLTextures (gl_texlevel);
		/* The font/conback overrides were loaded after the watermark
		 * and just went with the range; without this the fonts keep
		 * names the driver hands to the next map's textures.  #785 */
		Draw_ApplyExternalFonts ();
		/* The TextEff images went with it too, for the same reason.  #808 */
		R_TextEff_Apply ();
	}
}

