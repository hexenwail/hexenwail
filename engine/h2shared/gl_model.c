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

#include "quakedef.h"
#include "bsp_submodels.h"
#include "bsp_vis.h"
#include "bsp_palette.h"
#include "bsp_liquid.h"
#include "bsp_point.h"
#include "hashindex.h"
#include "hwal.h"
#include "img_load.h"
#include "gl_sky.h"
#include "mod_placeholder.h"
#include "mod_alias_glow.h"
#include "texteff.h"		/* TextEff_AnimSurfaceClass (#809) */
#include "gl_texteff.h"		/* R_TextEff_Apply for per-map packs */
#include "mdl_warp_math.h"
#include "bspx.h"
#include "bspx_lightgrid.h"
#include "lm_hdr.h"
#ifdef USE_SDL_GPU
#include "rg_device.h"
#endif

static qmodel_t*	loadmodel;
static char	loadname[MAX_QPATH];	/* for hunk tags */
static qmodel_t	*mod_texture_world;
static unsigned int mod_mapdirs;	/* IMG_MAP_* directories in the current world */

static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash);
static qmodel_t *Mod_LoadModelBatched (qmodel_t *mod, qboolean crash);
static void Mod_ClearLerpPairs (qmodel_t *mod);
static void Mod_LoadSpriteModel (qmodel_t *mod, const byte *buffer, long filesize);
static void Mod_LoadBrushModel (qmodel_t *mod, void *buffer, long filesize);
static void Mod_LoadAliasModel (qmodel_t *mod, void *buffer, long filesize);
static float RadiusFromBounds (const vec3_t mins, const vec3_t maxs);
static void Mod_FixupMissingModelFlags (qmodel_t *mod);
static void Mod_EnhancedModels_f (cvar_t *cvar);

static void Mod_Print (void);

static cvar_t	external_ents = {"external_ents", "1", CVAR_ARCHIVE};

/* -------------------------------------------------------------------------
 * Enhanced model substitution (Ironwail parity, uhexen2-a5nn.6)
 *
 * QuakeC names progs/foo.mdl and nothing else, so an .md5mesh sitting beside
 * it was unreachable by content no matter how complete the loader was.  With
 * this, loading a .mdl first looks for an enhanced sibling and takes that
 * instead.  Names, defaults and archive flags are Ironwail's (Quake/gl_model.c
 * :42-43) so a config means the same thing in both engines.
 *
 * r_enhancedmodels_priority is Ironwail's "md3,md5", and as of uhexen2-2ah9
 * both tokens name a real loader -- md3 was a dead token for as long as this
 * tree had the MD3 vertex format and no parser for the file.
 * ------------------------------------------------------------------------- */
static cvar_t	r_enhancedmodels = {"r_enhancedmodels", "1", CVAR_ARCHIVE};
static cvar_t	r_enhancedmodels_prio = {"r_enhancedmodels_priority", "md3,md5", CVAR_ARCHIVE};

/* Load visibility from a sidecar .vis when the map's own is missing or wrong.
 * The standard remedy for an unvised third-party map, and it needs no
 * cooperation from whoever built the BSP. */
static cvar_t	external_vis  = {"external_vis", "1", CVAR_ARCHIVE};
extern cvar_t	r_lightgrid;

/* Spoike, Discord 2026-08-31: "replacement textures should be replacement
 * textures, nothing more", "exporters won't be aware of hexen2's rules".
 * Set 0 to take him at his word -- Mod_RestoreIndexAlpha never runs and a
 * replacement skin's own alpha is always what reaches the GPU.
 *
 * Default 1 keeps current behaviour.  This exists to MEASURE what the
 * reconstruction is holding up, because the answer is not obvious: the
 * branch that looks least defensible (a 24-bit file, which could not have
 * expressed alpha) has two dependents, while the one that looks like a
 * clear author statement (32-bit, uniformly opaque) is load-bearing for
 * eleven models including base-game data1 content.  uhexen2-4y6w */
static cvar_t	r_replacement_restore_alpha = {"r_replacement_restore_alpha", "1", CVAR_ARCHIVE};

/* Read an EF_SPECIAL_TRANS replacement skin's alpha as a TRANSPARENCY, the way
 * every engine before uhexen2-3z3e did.  ON by default, because that is what
 * the installed base was authored against; see Mod_LegacySpecialTransAlpha.
 * Set 0 for a pack authored against current semantics.  uhexen2-4y6w */
static cvar_t	r_legacy_special_trans_alpha = {"r_legacy_special_trans_alpha", "1", CVAR_ARCHIVE};

/* A streamed texture can be first seen long after the map was loaded.
 * Keep it on the same settings as its neighbours until the whole set is
 * rebuilt, even if the player changes a setting and then changes it back. */
static unsigned int mod_texture_settings;

static unsigned int Mod_TextureSettings (void)
{
	return (r_external_textures.integer ? R_TEX_PENDING_EXTERNAL : 0) |
	       (r_legacy_special_trans_alpha.integer ? R_TEX_PENDING_LEGACY_ALPHA : 0) |
	       (gl_fullbrights.integer ? R_TEX_PENDING_FULLBRIGHTS : 0);
}

static unsigned int Mod_ActiveTextureSettings (void)
{
	return mod_texture_world ? mod_texture_settings : Mod_TextureSettings ();
}

unsigned int R_TextureSettingsPending (void)
{
	return mod_texture_world ? mod_texture_settings ^ Mod_TextureSettings () : 0;
}

qboolean R_TextureSettingsCanRestart (void)
{
#ifdef __EMSCRIPTEN__
	return false;	/* the browser owns the canvas */
#else
#ifdef USE_SDL_GPU
	if (R_GPU ())
		return false;	/* vid_restart changes the window, not the textures */
#endif
	return true;
#endif
}

static byte	mod_novis[(MAX_MAP_LEAFS+7)/8];

// 650 should be enough with model handle recycling, but.. (Pa3PyX)
#define	MAX_MOD_KNOWN	2048
static qmodel_t	mod_known[MAX_MOD_KNOWN];
static int	mod_numknown;
static hashindex_t	hash_mod;

int		entity_file_size;

static qboolean	spr_reload_only = false;


static qboolean Mod_StreamAliasSkins (void)
{
	return r_texture_streaming.integer && (Mod_ActiveTextureSettings () & R_TEX_PENDING_EXTERNAL);
}

static void Mod_FreePendingSkins (qmodel_t *mod)
{
	free (mod->pending_skins);
	mod->pending_skins = NULL;
	mod->pending_skin_bytes = 0;
	mod->partial_skins = 0;
}

#include "cl_model_registry.h"

/*
===============
Mod_EnhancedModels_f -- r_enhancedmodels / _priority changed

Ironwail's R_ENHANCEDMODELS_f (Quake/gl_model.c:59).  Substitution is decided
once, at load, so a change has to invalidate what is already loaded or it does
nothing until the next map -- which is the whole point of the callback.

Only alias models are touched; nothing else can be substituted.  Note the cost
on the hunk-backed ones: a substituted MD5 lives in the hunk, which cannot be
freed piecemeal, so each toggle away from and back to a substituted model
leaves one model-sized block behind until Host_ClearMemory resets the hunk at
the next map load.  That is bounded and it is the price of honouring the
cvar immediately; it is not a reason to make the user reload the map.
===============
*/
static void Mod_EnhancedModels_f (cvar_t *cvar)
{
	(void) cvar;

	/* Registration order puts this callback in place before config.cfg is
	 * executed, and there is nothing loaded to invalidate at that point. */
	if (!host_initialized)
		return;

	Mod_InvalidateAliasModels ();
}

/*
===============
Mod_Init
===============
*/
void Mod_Init (void)
{
	Cvar_RegisterVariable (&external_ents);
	Cvar_RegisterVariable (&r_enhancedmodels);
	Cvar_RegisterVariable (&r_enhancedmodels_prio);
	Cvar_SetCallback (&r_enhancedmodels, Mod_EnhancedModels_f);
	Cvar_SetCallback (&r_enhancedmodels_prio, Mod_EnhancedModels_f);
	Cvar_RegisterVariable (&external_vis);
	Cvar_RegisterVariable (&r_lightgrid);
	Cvar_RegisterVariable (&r_replacement_restore_alpha);
	Cvar_RegisterVariable (&r_legacy_special_trans_alpha);
	Cmd_AddCommand ("mcache", Mod_Print);

	memset (mod_novis, 0xff, sizeof(mod_novis));

	Hash_Allocate (&hash_mod, MAX_MOD_KNOWN);
}

/*
===============
Mod_PointInLeaf
===============
*/
mleaf_t *Mod_PointInLeaf (vec3_t p, qmodel_t *model)
{
	return BSP_PointLeaf (p, model, NULL);
}


byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)
{
	if (leaf == model->leafs)
		return mod_novis;
	return Mod_DecompressVis (leaf->compressed_vis, model);
}

#include "cl_content.h"

/* Mod_LoadModel inside a lookup batch (#1225): a model's skins, sidecars and
 * substitutes ask for many names that miss, and a batch checks each directory
 * on disk once for all of them. */
static qmodel_t *Mod_LoadModelBatched (qmodel_t *mod, qboolean crash)
{
	qmodel_t	*loaded;

	FS_LookupBatchBegin ();
	loaded = Mod_LoadModel (mod, crash);
	FS_LookupBatchEnd ();
	return loaded;
}

/*
==================
Mod_ForName

Loads in a model for the given name
==================
*/
qmodel_t *Mod_ForName (const char *name, qboolean crash)
{
	qmodel_t	*mod;

	mod = Mod_FindName (name);

	return Mod_LoadModelBatched (mod, crash);
}


/*
===============================================================================

					BRUSHMODEL LOADING

===============================================================================
*/

static byte	*mod_base;
/* The BSPX directory of the BSP being loaded (#1304 L4): points into the
 * load buffer, so it lives only as long as Mod_LoadBrushModel does. */
static bspx_t	mod_bspx;
/* How many RGB samples Mod_LoadLighting left in loadmodel->lightdata, so
 * Mod_LoadFaces can keep every face's lightmap inside them. */
static long	mod_lightsamples;
unsigned int gl_quakepalette[256];
static GLuint Mod_LoadFullbrightTexture (const char *, const byte *, int, int, int);

/* A precached model can be the first Quake asset loaded, before any BSP. */
static qboolean Mod_UsesQuakePalette (const qmodel_t *mod)
{
	static qboolean ready;
	static unsigned int ready_gen;
	const byte *pal;
	int i;

	if (mod->path_id != 0 || mod->is_placeholder)
		return false;
	if (!ready || ready_gen != FS_QuakeGeneration ())
	{
		pal = Mod_QuakePalette (mod->path_id);
		for (i = 0; i < 256; i++)
		{
			byte *rgba = (byte *)&gl_quakepalette[i];
			memcpy (rgba, pal + 3*i, 3);
			rgba[3] = i == 255 ? 0 : 255;
		}
		ready = true;
		ready_gen = FS_QuakeGeneration ();
	}
	return true;
}


/*
=================
Mod_UploadBrushTexture

Upload one brush texture to GL: the sky, the diffuse (an external
replacement if one is installed, else the BSP's own miptex), its glow,
and the material-map sidecars.  Shared by Mod_LoadTextures and
Mod_ReloadTextures so that a vid_restart re-uploads exactly what the
first load did, replacements and material maps included (#430).
=================
*/
static void Mod_UploadBrushTexture (texture_t *tx, const char *modelname)
{
	if (!strncmp(tx->name,"sky",3))
	{
		R_InitSky (tx);
		R_InitSkyReplacement (tx->name, modelname);
	}
	else
	{
		/* An external replacement wins over the miptex data embedded
		 * in the BSP.  IMG_LoadReplacement searches the per-map
		 * directory before the shared pool and prefers a compressed
		 * container over a decoded one; see img_load.c. */
		imgreplace_t	rep;
		int		rep_flags;

		/* true: a '{' fence is recognized inside the loader, which
		 * declines the compressed container for it (uhexen2-r7zu).
		 * Nothing else about a world miptex is alpha-tested. */
		if (IMG_LoadReplacement (tx->name, modelname, true, &rep))
		{
			/* IMG_LoadReplacement already named the winning file.
			 * Add what only this caller knows: the BSP shipped its
			 * own texture under that name and lost.  Printing the
			 * miptex dimensions next to it makes a botched export
			 * legible -- the #lowlight6.tga behind uhexen2-nqwl was
			 * a 64x64 outlier among 256x256 siblings.  uhexen2-0q4f. */
			Con_DPrintf ("IMG: BSP miptex \"%s\" (%dx%d) displaced\n",
				     tx->name, tx->width, tx->height);

			rep_flags = TEX_MIPMAP;
			// Check for fence texture (name starts with '{')
			if (tx->name[0] == '{')
				rep_flags |= (TEX_ALPHA | TEX_FENCE);  // Need TEX_ALPHA for alpha channel!
			tx->gl_texturenum = GL_LoadReplacement (tx->name, &rep, rep_flags);
			IMG_FreeReplacement (&rep);

			/* The fullbright mask is normally extracted from palette
			 * indices >= vid.fullbright, which an RGBA or block
			 * replacement no longer carries -- so once a texture is
			 * replaced its glow can only come from a sidecar file.
			 * Without this, installing a HD pack puts out every torch,
			 * rune and lava highlight in the map (uhexen2-0vgo.1).
			 * Same exclusions as the embedded path below: sky, turb
			 * and fence surfaces never get the additive pass. */
			if (tx->name[0] != '*' && tx->name[0] != '{' &&
			    strncmp(tx->name, "sky", 3) != 0 &&
			    (Mod_ActiveTextureSettings () & R_TEX_PENDING_FULLBRIGHTS))
			{
				imgreplace_t	glow;

				if (IMG_LoadReplacementGlow (tx->name, modelname, &glow))
				{
					char	fbname[MAX_QPATH];

					q_snprintf (fbname, sizeof(fbname), "%s_glow", tx->name);
					tx->gl_fb_texturenum = GL_LoadReplacement (fbname, &glow,
									TEX_MIPMAP | TEX_ALPHA);
					IMG_FreeReplacement (&glow);
				}
			}
		}
		else
		{
			// Fall back to internal BSP texture
			int tex_flags = TEX_MIPMAP | TEX_EMBEDDED_MIPS;
			if (tx->quake_palette)
				tex_flags |= TEX_QUAKE_PALETTE;
			// Check for fence texture (name starts with '{')
			// Per Spoike: index 255 is alpha=0, hexenwail also uses index 0
			if (tx->name[0] == '{')
				tex_flags |= (TEX_ALPHA | TEX_HOLEY | TEX_FENCE);  // Enable alpha testing and binary transparency
			tx->gl_texturenum = GL_LoadTexture(tx->name, (byte *)(tx+1), tx->width, tx->height, tex_flags);

			/* Extract fullbright pixel mask (palette index >= vid.fullbright,
			 * typically 224).  Used for the additive fullbright pass that
			 * makes torches / lava / glow details look bright regardless of
			 * lightmap.  Skip for sky/turb/fence — they don't get the
			 * additive pass anyway.  uhexen2-sjvf. */
			if (tx->name[0] != '*' && tx->name[0] != '{' &&
			    strncmp(tx->name, "sky", 3) != 0)
			{
				char fbname[32];
				q_snprintf(fbname, sizeof(fbname), "%s_glow", tx->name);
				tx->gl_fb_texturenum = Mod_LoadFullbrightTexture (
					fbname, (byte *)(tx+1), tx->width, tx->height, tex_flags & TEX_QUAKE_PALETTE);
			}
		}

		/* Material-map sidecars.  Outside the replaced/embedded
		 * branch above on purpose: unlike the glow, which the
		 * embedded path can recover from palette indices, there
		 * is no in-BSP source for relief or specular, so the
		 * sidecar is the ONLY source either way.  A pack that
		 * adds rtex001_norm.tga to sharpen a stock wall, without
		 * repainting the wall itself, is a normal thing to ship
		 * and DarkPlaces honours it; requiring a diffuse
		 * replacement first would silently ignore that pack.
		 *
		 * Excluded exactly where the world shader does not
		 * run: sky has its own program, and '*' turb goes
		 * through EmitWaterPolys on gl_shader_alias.  A '{'
		 * fence is NOT excluded -- it renders through
		 * gl_shader_world like any other wall and a grate
		 * with relief is a normal thing for a pack to ship.
		 *
		 * r_materialmaps gates the load so a machine that
		 * cannot afford the VRAM does not pay for it; the
		 * cvar also gates the shader, so toggling it off
		 * mid-game stops the effect immediately, while the
		 * memory comes back at the next map load.
		 * uhexen2-mfql. */
		if (tx->name[0] != '*')
			Mod_LoadMaterialMaps (tx->name, modelname, &tx->gl_norm_texturenum,
					      &tx->gl_gloss_texturenum, &tx->gl_orm);
	}
}

/* The BSP already retains all four indexed mip levels. Delay the entire
 * choice of embedded vs external, including its matching sidecars, so a
 * hidden surface costs neither a file search nor a temporary GPU texture.
 * Sky setup also derives map state (including the fast-sky colour). */
static void Mod_PrepareBrushTexture (texture_t *tx, const char *modelname)
{
	tx->gl_texturenum = 0;
	/* A reload finds the names of the dead context here; every branch
	 * below that uploads nothing must leave 0, as the first load did. */
	tx->gl_fb_texturenum = 0;
	tx->gl_norm_texturenum = 0;
	tx->gl_gloss_texturenum = 0;
	tx->gl_orm = false;

	if (r_texture_streaming.integer && (Mod_ActiveTextureSettings () & R_TEX_PENDING_EXTERNAL) &&
	    strncmp (tx->name, "sky", 3))
	{
		/* mod_known owns the name for the lifetime of this texture, also
		 * for inline *N models which share the parent's texture array. */
		tx->pending_bsp = modelname;
		return;
	}
	tx->pending_bsp = NULL;
	Mod_UploadBrushTexture (tx, modelname);
}

void Mod_UploadPendingTexture (texture_t *tx)
{
	const char *name = tx->pending_bsp;
	tx->pending_bsp = NULL;
	/* As at map load, share directory validation with the sidecars. */
	FS_LookupBatchBegin ();
	Mod_UploadBrushTexture (tx, name);
	FS_LookupBatchEnd ();
}

#include "cl_texture.inc"

/*
=================
Mod_LoadTextures
=================
*/
static void Mod_LoadTextures (lump_t *l)
{
	int i, external = 0;
	qboolean quake_palette = Mod_UsesQuakePalette (loadmodel);

	Mod_TextureTable (l);
#ifdef WAL_TEXTURES
	external = Mod_ActiveTextureSettings () & R_TEX_PENDING_EXTERNAL;
#endif
	for (i = 0; i < loadmodel->numtextures; i++)
	{
		cl_miptex_t mip;
		texture_t *tx = Mod_ReadTexture (l, i, external, NULL, &mip);
		if (!tx)
			continue;
		tx->quake_palette = !mip.wal && quake_palette;
		if (cls.state != ca_dedicated)
			Mod_PrepareBrushTexture (tx, loadmodel->name);
	}

	/* The jsHexen2 shine / overlay class (#809), by name, for the WAL and
	 * the BSP texture alike.  A dedicated server never draws, so it skips
	 * the lookup as it skips the upload above. */
	for (i = 0; i < loadmodel->numtextures; i++)
	{
		if (cls.state == ca_dedicated)
			break;
		if (loadmodel->textures[i])
			loadmodel->textures[i]->texeff_class = TextEff_AnimSurfaceClass (loadmodel->textures[i]->name);
	}

	Mod_SequenceTextures ();
}

/*
=================
Mod_ReloadTextures

Pa3PyX: Analogous to Mod_LoadTextures() below, except that we already
have all models and textures allocated, only need to rebind and re-
upload them to OpenGL pipeline. Called when video mode is changed upon
which all OpenGL textures are gone.
=================
*/
static void Mod_ReloadBrushTextures (qmodel_t *mod)
{
	int			j;

	for (j = 0; j < mod->numtextures; j++)
	{
		if (mod->textures[j])
			Mod_PrepareBrushTexture (mod->textures[j], mod->name);
	}
}

#include "cl_reload.h"

void Mod_ReloadTextures (void)
{
	int			j;

	mod_texture_settings = Mod_TextureSettings ();
	if (mod_texture_world)
		mod_mapdirs = IMG_SetTextureMap (mod_texture_world->name);

	/* Every loaded brush model, not just cl.worldmodel.  The server loads
	 * the map -- and uploads its textures -- before the client has parsed
	 * serverdata, so a vid_restart in that window found cl.worldmodel NULL,
	 * skipped the world, and left the cached model holding names from the
	 * dead context; Mod_ForName then handed it to the client as loaded and
	 * the level drew with whatever the new context had recycled those names
	 * to (#430).  The "*N" inline submodels share the world's texture_t
	 * array, so they are skipped rather than uploaded twice.  This also
	 * covers standalone .bsp entity models, which nothing reloaded before. */
	for (j = 0; j < mod_numknown; j++)
	{
		if (mod_known[j].type == mod_brush && mod_known[j].needload == NL_PRESENT &&
		    mod_known[j].name[0] && mod_known[j].name[0] != '*')
			Mod_ReloadBrushTextures (&mod_known[j]);
	}
	gl_materialmaps_present = Mod_MaterialMapsPresent ();

	// Reload alias models and sprites
	for (j = 0; j < mod_numknown; j++)
	{
		/* Streaming keeps pending records across a restart, but none
		 * of their already uploaded variants can keep the old names. */
		mod_known[j].partial_skins = 0;
		Mod_ReloadModel (&mod_known[j]);
	}

	// Reload player skins
	if (cls.state == ca_active)
	{
		for (j = 0; j < cl.maxclients && j < cl.num_entities + 1; j++)
		{
			R_TranslatePlayerSkin(j);
		}
	}
}

/*
=================
Mod_MaterialMapsPresent

Whether any loaded brush model carries a _norm/_bump, _orm or _gloss sidecar.

Rescan on a new map or texture reload: a pack or r_materialmaps may have
changed since the last upload. Worlds without sidecars can skip the material
path altogether.

Scanning rather than tracking a load-time counter because brush models come
and go independently (a .bsp entity model is its own qmodel_t with its own
texture list) and a counter would have to be decremented on unload, which
nothing currently does.
=================
*/
qboolean Mod_MaterialMapsPresent (void)
{
	int	i, j;

	for (i = 0; i < mod_numknown; i++)
	{
		qmodel_t *m = &mod_known[i];

		if (m->type != mod_brush || m->needload != NL_PRESENT || !m->textures)
			continue;

		for (j = 0; j < m->numtextures; j++)
		{
			texture_t *tx = m->textures[j];

			if (tx && (tx->gl_norm_texturenum || tx->gl_gloss_texturenum))
				return true;
		}
	}

	return false;
}

/* A .lit is a replacement for the compiler's lighting. Only consult the
 * map once that replacement has been ruled out. */
static void Mod_LoadMapLighting (lump_t *l)
{
	cl_light_t plan = CL_LightPlan (&mod_bspx, l->filelen, gl_coloredlight.integer, false);
	const char *source = plan.packed ? "LIGHTING_E5BGR9" : "RGBLIGHTING";

	if (plan.bad_rgb)
	{
		long size;
		BSPX_FindLump (&mod_bspx, "RGBLIGHTING", &size);
		Con_Printf ("%s: BSPX RGBLIGHTING is %ld bytes, not %ld; ignored\n",
			    loadmodel->name, size, 3L * l->filelen);
	}
	if (plan.bad_packed)
		Con_Printf ("%s: invalid BSPX LIGHTING_E5BGR9 size; ignored\n", loadmodel->name);
	if (!plan.bytes)
		return;
	if (plan.bytes < 0)
		Sys_Error ("%s: lighting data too large", loadmodel->name);
	loadmodel->lightdata = (byte *) Hunk_AllocName (plan.bytes, "light");
	mod_lightsamples = plan.samples;
	CL_LightRead (&plan, l->filelen ? mod_base + l->fileofs : NULL, loadmodel->lightdata);
	loadmodel->haslit = plan.color;
	if (!plan.data)
		Con_Diagf (MAP, "Lighting: white from the map\n");
	else if (!plan.color)
		Con_Diagf (MAP, "Lighting: white from BSPX %s\n", source);
	else if (plan.blend)
		Con_Diagf (MAP, "Lighting: BSPX %s blended with white\n", source);
	else
		Con_Diagf (MAP, "Lighting: color from BSPX %s\n", source);
}

/*
=================
Mod_LoadLighting
=================
*/
static void Mod_LoadLighting (lump_t *l)
{
	byte *data;

	GL_SetupLightmapFmt();	// setup the lightmap format to reflect any
				// changes via the cvar gl_lightmapfmt

	// bound the gl_coloredlight value
	if (gl_coloredlight.integer < 0)
		Cvar_Set ("gl_coloredlight", "0");
	if (loadmodel == mod_texture_world)
		gl_coloredstatic = gl_coloredlight.integer;

	loadmodel->lightdata = NULL;
	mod_lightsamples = 0;

	if (gl_coloredlight.integer)
	{	// LordHavoc: check for a .lit file
		int		mark;
		char	litfilename[MAX_QPATH];
		unsigned int	path_id;
		long	litsize;
		cl_qlit_t lit;

		q_strlcpy(litfilename, loadmodel->name, sizeof(litfilename));
		COM_StripExtension(litfilename, litfilename, sizeof(litfilename));
		q_strlcat(litfilename, ".lit", sizeof(litfilename));
		Con_Tracef ("Checking for %s\n", litfilename);
		mark = Hunk_LowMark();
		data = (byte*) FS_LoadHunkFile (litfilename, &path_id);
		if (data == NULL)
			goto _load_internal;
		/* fs_filesize describes the call above and nothing else, so
		 * take a copy before anything else touches the FS. */
		litsize = fs_filesize;
		lit = CL_LightSidecar (data, litsize, path_id, loadmodel->path_id, l->filelen);
		if (lit.status != CL_LIT_OK)
		{
			Hunk_FreeToLowMark (mark);
			if (lit.status == CL_LIT_PRIORITY)
				Con_DPrintf ("ignored %s from a gamedir with lower priority\n", litfilename);
			else if (lit.status == CL_LIT_CORRUPT)
				Con_Printf ("Corrupt .lit file (old version?), ignoring\n");
			else if (lit.status == CL_LIT_VERSION)
				Con_Printf ("Unknown .lit file version (%d)\n", lit.version);
			else
				Con_Printf ("Outdated .lit file (%s should be %ld bytes, not %ld)\n",
					    litfilename, 8 + (long)l->filelen * 3, litsize);
			goto _load_internal;
		}
		Con_Diagf (MAP, "Color lighting: %s\n", litfilename);
		loadmodel->haslit = true;
		loadmodel->lightdata = data + 8;
		mod_lightsamples = lit.samples;
		if (gl_coloredlight.integer != 1)
		{
			if (!l->filelen)
				Con_Printf ("No white light data. Using colored only\n");
			else
			{
				CL_LightBlend (loadmodel->lightdata, mod_base + l->fileofs, l->filelen);
				Con_Diagf (MAP, "Lighting: color blended with white\n");
			}
		}
		return;
	}
  _load_internal:
	Mod_LoadMapLighting (l);
}

/*
=================
Mod_LoadHDRLighting

Preserve the raw packed E5BGR9 samples from a BSPX LIGHTING_E5BGR9 lump
alongside the 8-bit lightdata fallback (#1304 L5).  Kept separate from
Mod_LoadLighting so legacy 8-bit paths (deluxemaps, fallback format, software
lighting) continue working unchanged while HDR lightmap formats read the full
unclamped floating-point samples.
=================
*/
static void Mod_LoadHDRLighting (const lump_t *l)
{
	const unsigned char *packed = NULL;
	long n;

	loadmodel->lightdata_hdr = NULL;
	if (mod_lightsamples <= 0 || !loadmodel->lightdata)
		return;
	if (!gl_coloredlight.integer && l->filelen > 0)
		return;

	n = BSPX_PackedLighting (&mod_bspx, l->filelen, &packed);
	if (n < 0)
	{
		long rgbsize = 0;
		/* Mod_LoadMapLighting already warned when RGBLIGHTING was absent. */
		if (BSPX_FindLump (&mod_bspx, "RGBLIGHTING", &rgbsize))
			Con_Printf ("%s: invalid BSPX LIGHTING_E5BGR9 size; ignored\n", loadmodel->name);
		return;
	}
	if (n == 0 || !packed)
		return;
	if (n != mod_lightsamples)
	{
		Con_Printf ("%s: BSPX LIGHTING_E5BGR9 has %ld samples, expected %ld; ignored\n",
			    loadmodel->name, n, mod_lightsamples);
		return;
	}
	if (!LM_HDR_SamplesFit (n))
	{
		Con_Printf ("%s: BSPX LIGHTING_E5BGR9 too large (%ld samples); ignored\n",
			    loadmodel->name, n);
		return;
	}

	loadmodel->lightdata_hdr = (unsigned int *) Hunk_AllocName ((int)(n * 4), "lighthdr");
	LM_HDR_CopyWordsLE (packed, loadmodel->lightdata_hdr, n);
	loadmodel->haslit = true;
	Con_Diagf (MAP, "Lighting: HDR from BSPX LIGHTING_E5BGR9 (%ld samples)\n", n);
}

/*
=================
Mod_LoadDeluxemap

The light direction of every lightmap sample (#1304 L3), for the world
programs' normal and gloss maps (material.inc WorldLightDir).  Looked for as
FTEQW does (gl_model.c Mod_LoadLighting), first found wins: maps/NAME.lux,
luxs/NAME.lux, maps/NAME.dlit (DarkPlaces' name), each a QLIT version 1 file;
then the BSPX LIGHTINGDIR lump, which is the same thing without the header.
ericw-tools writes the files for -lux and the lump for -bspxlux.

A deluxemap is indexed exactly as the lighting is, three bytes a sample, so it
must be exactly as long as the lighting Mod_LoadLighting kept, or every face
would read another compile's directions -- and a short one past its end.
Holding it to that length is also what keeps every face inside it: the face
loader keeps each face's samples inside mod_lightsamples.  FTEQW checks a file
against the white lump and the lump against its own sample count; one rule for
both here, and against the lighting actually loaded, so a colored-only .lit or
an RGBLIGHTING map with no white lump is checked too.

A file from a gamedir below the map's is ignored, as a .lit is.
=================
*/
static void Mod_LoadDeluxemap (void)
{
	static const char	*const fmt[3] = { "%s.lux", "luxs/%s.lux", "%s.dlit" };
	char		base[MAX_QPATH], name[MAX_QPATH];
	const unsigned char	*lump;
	long		size, want;
	int		i, mark;
	unsigned int	path_id;
	byte		*data;
	cl_qlit_t lit;

	loadmodel->deluxdata = NULL;
	if (!loadmodel->lightdata || mod_lightsamples <= 0)
		return;
	want = mod_lightsamples * 3;

	q_strlcpy (base, loadmodel->name, sizeof(base));
	COM_StripExtension (base, base, sizeof(base));
	for (i = 0; i < 3; i++)
	{
		q_snprintf (name, sizeof(name), fmt[i],
			    i == 1 ? COM_SkipPath (base) : base);
		mark = Hunk_LowMark ();
		data = (byte *) FS_LoadHunkFile (name, &path_id);
		if (!data)
			continue;
		size = fs_filesize;	/* before anything else touches the FS */
		lit = CL_LightSidecar (data, size, path_id, loadmodel->path_id, mod_lightsamples);
		if (lit.status == CL_LIT_PRIORITY)
			Con_DPrintf ("ignored %s from a gamedir with lower priority\n", name);
		else if (lit.status == CL_LIT_CORRUPT)
			Con_Printf ("%s is not a deluxemap, ignored\n", name);
		else if (lit.status == CL_LIT_VERSION)
			Con_Printf ("%s is deluxemap version %d, not 1, ignored\n",
				    name, lit.version);
		else if (lit.status == CL_LIT_SIZE)
			Con_Printf ("Outdated deluxemap (%s should be %ld bytes, not %ld), ignored\n",
				    name, 8 + want, size);
		else
		{
			loadmodel->deluxdata = data + 8;
			Con_Diagf (MAP, "Deluxemap: %s\n", name);
			return;
		}
		Hunk_FreeToLowMark (mark);
	}

	lump = BSPX_FindLump (&mod_bspx, "LIGHTINGDIR", &size);
	if (!lump)
		return;
	if (size != want)
	{
		Con_Printf ("%s: BSPX LIGHTINGDIR is %ld bytes, not %ld; ignored\n",
			    loadmodel->name, size, want);
		return;
	}
	loadmodel->deluxdata = (byte *) Hunk_AllocName (want, "deluxe");
	memcpy (loadmodel->deluxdata, lump, want);
	Con_Diagf (MAP, "Deluxemap: BSPX LIGHTINGDIR\n");
}

static void *Mod_LightGridHunkAlloc (size_t bytes, void *ctx)
{
	(void) ctx;
	return Hunk_AllocName ((int)bytes, "lightgrid");
}

static void Mod_LoadLightGrid (void)
{
	const unsigned char	*lump;
	long			size;

	loadmodel->lightgrid = NULL;
	lump = BSPX_FindLump (&mod_bspx, "LIGHTGRID_OCTREE", &size);
	if (!lump || size <= 0)
		return;
	loadmodel->lightgrid = BSPX_LightGridParse (lump, (size_t)size, Mod_LightGridHunkAlloc, NULL);
	if (!loadmodel->lightgrid)
		Con_Printf ("%s: invalid BSPX LIGHTGRID_OCTREE lump (%ld bytes); ignored\n",
			    loadmodel->name, size);
	else
		Con_Diagf (MAP, "Lightgrid: BSPX LIGHTGRID_OCTREE (%u nodes, %u leafs)\n",
			   loadmodel->lightgrid->numnodes, loadmodel->lightgrid->numleafs);
}

/* The BSPX per-face lightmap lumps of the map being loaded (#1304 L4), and
 * a msurflm_t a face for the faces they give a lightmap of their own. */
static bspx_lmlumps_t	mod_lmlumps;
static msurflm_t	*mod_facelms;
static int		mod_lmshifted, mod_lmdecoupled, mod_lmfellback;	/* for developer 1 */

static void Mod_SetupBSPXLightmaps (long numfaces)
{
	const int	bad = BSPX_LightmapLumps (&mod_bspx, numfaces, &mod_lmlumps);

	if (bad & BSPX_BAD_LMSHIFT)
		Con_Printf ("%s: BSPX LMSHIFT is the wrong size; LMSHIFT, LMOFFSET and LMSTYLE ignored\n", loadmodel->name);
	if (bad & BSPX_BAD_LMOFFSET)
		Con_Printf ("%s: BSPX LMOFFSET is the wrong size; ignored\n", loadmodel->name);
	if (bad & BSPX_BAD_LMSTYLE)
		Con_Printf ("%s: BSPX LMSTYLE is the wrong size; ignored\n", loadmodel->name);
	if (bad & BSPX_BAD_DECOUPLED)
		Con_Printf ("%s: BSPX DECOUPLED_LM is the wrong size; ignored\n", loadmodel->name);
	mod_facelms = NULL;
	mod_lmshifted = mod_lmdecoupled = mod_lmfellback = 0;
	if (mod_lmlumps.shifts || mod_lmlumps.decoupled)
		mod_facelms = (msurflm_t *) Hunk_AllocName (numfaces * sizeof(msurflm_t), "faceslm");
}

static void Mod_SetDrawingFlags(msurface_t *out)
{
	int		i;

	if (!strncmp(out->texinfo->texture->name,"sky",3))	// sky
	{
		out->flags |= (SURF_DRAWSKY | SURF_DRAWTILED);
		#ifndef QUAKE2
		GL_SubdivideSurface (loadmodel, out);	// cut up polygon for warps
		#endif
		return;
	}

	if (out->texinfo->texture->name[0] == '*')		// turbulent
	{
		out->flags |= SURF_DRAWTURB;

		/* Lit water.  SURF_DRAWTILED means "no lightmap, ever", and it
		 * used to be set on every liquid face unconditionally -- so a map
		 * compiled with lit water (ericw-tools; on unless -nolitwater)
		 * carried lightmap samples for its liquid faces that this engine
		 * could never reach, and rendered them flat.  Ironwail sets it only
		 * for TEX_SPECIAL (Quake/gl_model.c:1382), which is what vanilla
		 * qbsp marks a liquid face with when it wrote no lightmap for it.
		 * The samples test is the belt to that braces: a non-special liquid
		 * face with lightofs -1 has nothing to sample either.
		 * uhexen2-a5nn.2. */
		if ((out->texinfo->flags & TEX_SPECIAL) || !out->samples)
			out->flags |= SURF_DRAWTILED;
		else
		{
			if (!loadmodel->haslitwater)
				Con_Diagf (MAP, "Water: lightmapped\n");
			loadmodel->haslitwater = true;
		}

		/* The placeholder extents exist so a lightmap-less liquid face
		 * cannot be mistaken for one with a 1025x1025-luxel lightmap (see
		 * R_BuildLightMap).  A lit liquid face has a real lightmap and must
		 * keep the real extents CalcSurfaceExtents just measured, or
		 * AllocBlock would be asked for a page a thousand luxels wide. */
		if (out->flags & SURF_DRAWTILED)
		{
			for (i = 0; i < 2; i++)
			{
				out->extents[i] = 16384;
				out->texturemins[i] = -8192;
			}
			out->lm = NULL;
		}

		GL_SubdivideSurface (loadmodel, out);	// cut up polygon for warps

		/* R_LiquidAlpha needs the same decision at texture level, even
		 * when opaque and translucent textures share a water leaf. */
		if (Mod_TranslucentTurb (out->texinfo->texture))
		{
			out->flags |= SURF_TRANSLUCENT;
			out->texinfo->texture->translucent_turb = true;
		}

		return;
	}

	if (out->texinfo->texture->name[0] == '{')
		out->flags |= SURF_DRAWFENCE;
}

#include "cl_brush.h"

/*
==============================================================================

ALIAS MODELS

==============================================================================
*/

aliashdr_t	*pheader;

stvert_t	stverts[MAXALIASVERTS];
mtriangle_t	triangles[MAXALIASTRIS];

// a pose is a single set of vertexes.  a frame may be
// an animating sequence of poses
trivertx_t	*poseverts[MAXALIASFRAMES];

byte		player_8bit_texels[MAX_PLAYER_CLASS][620*245];

#include "cl_alias.h"

//=========================================================

/*
=================
Mod_FloodFillSkin

Fill background pixels so mipmapping doesn't have haloes - Ed
=================
*/

typedef struct
{
	int		x, y;	/* GL accepts skin widths beyond SHRT_MAX */
} floodfill_t;

// must be a power of 2
#define	FLOODFILL_FIFO_SIZE		0x1000
#define	FLOODFILL_FIFO_MASK		(FLOODFILL_FIFO_SIZE - 1)

#define FLOODFILL_STEP( off, dx, dy )				\
do {								\
	if (pos[(off)] == fillcolor)				\
	{							\
		pos[(off)] = 255;				\
		fifo[inpt].x = x + (dx), fifo[inpt].y = y + (dy); \
		inpt = (inpt + 1) & FLOODFILL_FIFO_MASK;	\
	}							\
	else if (pos[(off)] != 255)				\
		fdc = pos[(off)];				\
} while (0)

static void Mod_FloodFillSkin (byte *skin, int skinwidth, int skinheight, const unsigned int *pal)
{
	byte		fillcolor = *skin; // assume this is the pixel to fill
	floodfill_t	fifo[FLOODFILL_FIFO_SIZE];
	int			inpt = 0, outpt = 0;
	int			filledcolor = -1;
	int			i;

	if (filledcolor == -1)
	{
		filledcolor = 0;
		// attempt to find opaque black
		for (i = 0; i < 256; ++i)
		{
			if (pal[i] == (255 << 0)) // alpha 1.0
			{
				filledcolor = i;
				break;
			}
		}
	}

	// can't fill to filled color or to transparent color (used as visited marker)
	if ((fillcolor == filledcolor) || (fillcolor == 255))
	{
		//printf( "not filling skin from %d to %d\n", fillcolor, filledcolor );
		return;
	}

	/* A single-colour skin has no background edge to bleed into it.
	 * Filling it would erase the entire skin, including every colour
	 * of the Force Cube beam (stclrbm.mdl). */
	if (!memcmp (skin, skin + 1, (size_t)skinwidth * skinheight - 1))
		return;

	fifo[inpt].x = 0, fifo[inpt].y = 0;
	inpt = (inpt + 1) & FLOODFILL_FIFO_MASK;

	while (outpt != inpt)
	{
		int		x = fifo[outpt].x, y = fifo[outpt].y;
		int		fdc = filledcolor;
		byte	*pos = &skin[x + skinwidth * y];

		outpt = (outpt + 1) & FLOODFILL_FIFO_MASK;

		if (x > 0)
		{
			FLOODFILL_STEP( -1, -1, 0 );
		}
		if (x < skinwidth - 1)
		{
			FLOODFILL_STEP( 1, 1, 0 );
		}
		if (y > 0)
		{
			FLOODFILL_STEP( -skinwidth, 0, -1 );
		}
		if (y < skinheight - 1)
		{
			FLOODFILL_STEP( skinwidth, 0, 1 );
		}
		skin[x + skinwidth * y] = fdc;
	}
}

/*
===============
Mod_LoadFullbrightTexture

Keep emissive pixels from an indexed skin or brush texture, making the rest
transparent. Returns 0 if no fullbright pixels are found.
===============
*/
static GLuint Mod_LoadFullbrightTexture (const char *name, const byte *data, int width, int height, int flags)
{
	int	i, j, s;
	byte	*fbdata;
	int	first = flags & TEX_QUAKE_PALETTE ? 224 : vid.fullbright;
	int	end = flags & TEX_QUAKE_PALETTE ? 256 : 255;

	if (first < 1 || first > 255 || !(Mod_ActiveTextureSettings () & R_TEX_PENDING_FULLBRIGHTS))
		return 0;

	s = width * height;

	/* Quick scan: any fullbright pixels? */
	for (i = 0; i < s; i++)
	{
		if (data[i] >= first && data[i] < end)
			break;
	}

	if (i == s)
		return 0;

	j = Hunk_LowMark();
	if (flags & TEX_QUAKE_PALETTE)
	{
		/* Opaque Quake skins and walls use all 32 bright colors. Index
		 * 255 is a color here, so it cannot double as the mask key.
		 * The rest is opaque black, not transparent: GL_Upload32 floods
		 * every alpha-0 texel of an RGBA upload with its nearest opaque
		 * colour, and the world shaders add the mask's rgb without
		 * reading alpha, so a transparent rest lit a whole Quake brush
		 * face in its fullbright colour (the red b_explob, #1167).
		 * Black adds nothing to the world, nor to the alias pass's
		 * GL_ONE, GL_ONE blend. */
		unsigned int *rgba = (unsigned int *)Hunk_AllocName (s * sizeof(*rgba), "fb_skin");
		for (i = 0; i < s; i++)
			rgba[i] = data[i] >= first ? (gl_quakepalette[data[i]] | MASK_a) : MASK_a;
		i = GL_LoadTexture (name, (byte *)rgba, width, height, TEX_MIPMAP | TEX_ALPHA | TEX_RGBA | flags);
		Hunk_FreeToLowMark(j);
		return i;
	}

	/* Hexen II reserves index 255 for transparency. */
	fbdata = (byte *) Hunk_AllocName(s, "fb_skin");
	for (i = 0; i < s; i++)
	{
		if (data[i] >= first && data[i] < 255)
			fbdata[i] = data[i];
		else
			fbdata[i] = 255;	/* transparent */
	}

	i = GL_LoadTexture (name, fbdata, width, height, TEX_MIPMAP | TEX_ALPHA | flags);
	Hunk_FreeToLowMark(j);
	return i;
}

/*
===============
Mod_ReplacementIsFullyOpaque

Does this replacement say anything at all about the model's transparency?

"Anything" is deliberately weak: a single texel below 255.  A pack that shipped
a fully opaque skin for a model the author flagged EF_TRANSPARENT has expressed
nothing, and rebuilding its alpha from the palette gives it back the
translucency the format could not carry.  A pack that shipped so much as one
partial texel has made a choice, and we must not overwrite it.

Deliberately NOT IMG_ReplacementHasSoftAlpha, which asks a different and much
stricter question -- at least a tenth of the image partial AND at most a
twentieth opaque -- because it exists to decide whether a whole EF_HOLEY skin
is a translucency ramp rather than a cutout.  A spellbook whose cover is
translucent on an otherwise opaque skin fails that test, and so would a pack
that put real alpha on a third of its texels; using it here would clobber
exactly the authors we are trying to respect.  uhexen2-5dit
===============
*/
static qboolean Mod_ReplacementIsFullyOpaque (const imgreplace_t *r)
{
	int	i, n;

	if (!r || !r->rgba)
		return false;		/* nothing we can inspect or rewrite */
	if (!r->has_alpha)
		return true;		/* no alpha channel at all: says nothing */

	n = r->width * r->height;
	if (n <= 0)
		return false;

	for (i = 0; i < n; i++)
	{
		if (r->rgba[i*4 + 3] != 255)
			return false;
	}
	return true;
}


/*
===============
Mod_RestoreIndexAlpha

Hexen II does not store an alias model's translucency in its skin COLOURS, it
stores it in the palette INDEX of every texel, and GL_Upload8 turns that index
into alpha: 0 is a hole, an odd index uses model opacity, everything else is
solid, and EF_SPECIAL_TRANS reads a ramp out of ColorPercent[].  An RGBA
replacement has no indices left, so the external branch of Mod_LoadAllSkins
carries only EF_HOLEY across and the other two modes are dropped: those models
draw fully opaque once a replacement pack is installed.  That is the
Necromancer spellbook's cover drawing as a black slab across the open page and
its hand glow as solid magenta, both confirmed texel by texel from
capture_black_page_rectangle_purple_hand.rdc.

Rebuild the alpha channel from the embedded skin the replacement displaced and
keep the replacement's colour.  The index map is point-sampled even against a
larger replacement: alpha here is a per-texel classification, not a continuous
signal, and filtering between "solid" and "hole" would invent a translucency
the model never had.  EF_SPECIAL_TRANS's vanilla RGB substitution is
deliberately NOT reapplied -- the replacement's colour is the whole reason a
pack is installed; only the translucency it could not express is restored.

Returns false, having freed *rep, when the mode cannot be honoured: a
block-compressed container's payload goes to the driver untouched, so there are
no texels to rewrite.  The caller falls back to the embedded skin, because a
correct low-res flame beats an opaque high-res one.

Originally uhexen2-93a8 / 6ac3f19c7, which applied this to every replacement
and so changed 82 models on a data1+portals+sot install.  It was then lost off
master as collateral in 3b98a4d4f (see uhexen2-7ujj -- a revert whose message
claims to be about the chase camera).  Re-landed here behind
Mod_ReplacementIsFullyOpaque, which is what bounds the blast radius: only a
pack that expressed nothing gets rewritten.  uhexen2-5dit
===============
*/
/*
===============
Mod_LegacySpecialTransAlpha

r6303 -- and every engine before uhexen2-3z3e -- drew EF_SPECIAL_TRANS with a
REVERSED blend func:

    glBlendFunc_fp (GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA);   r6303 gl_rmain.c:963

The source factor is then (1 - srcAlpha), so for those engines a replacement
skin's alpha meant TRANSPARENCY: 0 drew opaque, 255 drew invisible.  uhexen2-3z3e
moved to the ordinary func so alpha means OPACITY, which is what every exporter
writes and the only thing weighted-blended OIT can composite -- OIT has no blend
func to reverse, so the old convention could not survive it.

The destination is right.  The migration was silent, and it inverted every
EF_SPECIAL_TRANS replacement skin authored against the old behaviour.  That is
BloodShot's sword: his file is alpha 0 across 94.5% of the model's UV coverage,
which r6303 drew solid and current master draws away to nothing.  Confirmed by
complementing his channel and changing nothing else, which restores the model
exactly.  uhexen2-4y6w

Complement at load so the rest of the pipeline sees opacity and needs no further
special case.  Note this runs BEFORE Mod_ReplacementIsFullyOpaque, so the guard
and any rebuild downstream reason about a channel that already means what they
assume it means.

ON BY DEFAULT, because every EF_SPECIAL_TRANS replacement skin measured on a
retail data1 + SoT install is authored to the legacy convention, and none to the
current one.  Storm over Thyrion is the case that decides it: ray1.mdl (12 skins)
and ray2.mdl (2) carry alpha ~236-246 where the art is BLACK and ~91-143 where it
is BRIGHT, which is a transparency, and on current master they therefore draw a
near-opaque black quad with the light shaft faint inside it.  The same pack's
ray3.mdl is EF_TRANSPARENT and is authored the other way round -- alpha 6 where
dark, 86 where bright, an opacity -- and this function does not touch it.  One
author, one era, each flag matched to the blend func it had in r6303.

3z3e is recent, so content authored against the current convention is the case
that barely exists yet; the installed base predates it.  A pack that does want
opacity semantics sets this to 0.

Deliberately still a switch rather than a heuristic.  Nothing in an individual
file distinguishes the two readings -- an all-zero channel is "fully opaque"
under one and "fully invisible" under the other -- and this bead's own strongest
finding is that such intent is not recoverable from the data.  The dark-vs-bright
correlation above is evidence about a corpus, not a per-file test worth wiring
into the loader.

Skipped for a file that carries no alpha at all.  A 24-bit replacement has none;
IMG_LoadTGA fills it with 255, and complementing that would turn a file that
expressed nothing into a wholly invisible model.
===============
*/
static void Mod_LegacySpecialTransAlpha (imgreplace_t *rep, int mdl_flags)
{
	int	i, n;

	if (!(Mod_ActiveTextureSettings () & R_TEX_PENDING_LEGACY_ALPHA))
		return;
	if (!(mdl_flags & EF_SPECIAL_TRANS))
		return;
	/* blocks: a block-compressed payload goes to the driver untouched, so
	 * there are no texels here to complement. */
	if (!rep || !rep->rgba || rep->blocks || !rep->has_alpha)
		return;

	n = rep->width * rep->height;
	for (i = 0; i < n; i++)
		rep->rgba[i*4 + 3] = (byte)(255 - rep->rgba[i*4 + 3]);
}


/*
===============
Mod_SkinIsHole

Is this skin texel index 0 -- a hole -- with strictly isolated specks removed?

The cutout is point-sampled from a low-res index map onto a replacement that
is typically a 4x upscale, so ONE stray texel in the original becomes a 4x4
block in the result.  models/vorpshok.mdl is the case that matters: its
300x139 skin carries 1014 strictly isolated texels, which at 4x paint about
16k texels of black confetti around the Vorpal shockwave and pinhole the
lightning.  The other affected skins are nearly clean (vorpswip 0, axblade 0,
xhair 1), so this is one noisy piece of source art rather than a systemic
flaw, but it is the noisiest of the six and it is the one on screen.

STRICTLY isolated -- every in-bounds neighbour disagrees -- and not a 3x3
majority, which was the first thing tried and is wrong here.  A majority
filter erases any one-texel-wide feature, and these skins are lightning: a
lone filament has 8 disagreeing neighbours in a 3x3 window and would vanish.
Requiring ALL FOUR orthogonal neighbours to disagree cannot erase a connected
feature, because any texel with a like neighbour is left alone.

Out-of-bounds neighbours are skipped rather than counted as disagreeing, or a
corner texel with only two real neighbours could be called isolated on the
strength of the two that do not exist.  uhexen2-4y6w
===============
*/
static qboolean Mod_SkinIsHole (const byte *skin, int skinw, int skinh,
				int sx, int sy)
{
	static const int	nx[4] = {  1, -1,  0,  0 };
	static const int	ny[4] = {  0,  0,  1, -1 };
	qboolean	me = (skin[(size_t)sy * skinw + sx] == 0);
	int		i, seen = 0, agree = 0;

	for (i = 0; i < 4; i++)
	{
		int	ax = sx + nx[i], ay = sy + ny[i];

		if (ax < 0 || ay < 0 || ax >= skinw || ay >= skinh)
			continue;
		seen++;
		if ((skin[(size_t)ay * skinw + ax] == 0) == me)
			agree++;
	}

	if (seen > 0 && agree == 0)
		return !me;	/* a speck: flip it into its surroundings */
	return me;
}


static qboolean Mod_RestoreIndexAlpha (imgreplace_t *rep, const byte *skin,
				       int skinw, int skinh, const qmodel_t *mod)
{
	int	x, y, wateralpha, mode;
	int	mdl_flags = mod->flags;

	/* Mirrors the tex_mode chain in Mod_LoadAllSkins, so a model carrying
	 * two bits resolves to the same mode on both paths.  EF_HOLEY needs
	 * nothing from us: the replacement branch already passes TEX_HOLEY
	 * down and the file's own alpha is the cutout. */
	if (mdl_flags & EF_TRANSPARENT)
		mode = EF_TRANSPARENT;
	else if (mdl_flags & EF_HOLEY)
		return true;
	else if (mdl_flags & EF_SPECIAL_TRANS)
		mode = EF_SPECIAL_TRANS;
	else
		return true;

	if (!rep->rgba || rep->blocks || skinw < 1 || skinh < 1
	    || rep->width < 1 || rep->height < 1)
	{
		IMG_FreeReplacement (rep);
		return false;
	}

	wateralpha = GL_WaterAlphaByte ();

	for (y = 0; y < rep->height; y++)
	{
		int		sy  = y * skinh / rep->height;
		const byte	*row = skin + (size_t)sy * skinw;
		byte		*dst = rep->rgba + (size_t)y * rep->width * 4 + 3;

		for (x = 0; x < rep->width; x++, dst += 4)
		{
			int	sx = x * skinw / rep->width;
			int	p  = row[sx];

			if (mode == EF_TRANSPARENT)
				/* Despeckled hole test rather than a bare
				 * p == 0: see Mod_SkinIsHole.  The wateralpha
				 * arm is NOT despeckled -- that is a per-texel
				 * translucency classification, not a cutout,
				 * and smoothing it would invent a translucency
				 * the model never had. */
				*dst = Mod_SkinIsHole (skin, skinw, skinh, sx, sy) ? 0
				     : (p & 1) ? (byte)wateralpha : 255;
			else
				/* Complemented, because alpha means OPACITY
				 * since uhexen2-3z3e -- ColorPercent is a
				 * transparency and the 8-bit upload now stores
				 * 255 - it.  Writing the raw value here would
				 * hand the blender the inverse. */
				*dst = (byte)(255 - (ColorPercent[p & 15] & 0xff));
		}
	}

	rep->has_alpha = true;

	/* Which models the reconstruction is actually holding up is the whole
	 * question on uhexen2-4y6w, and it is not answerable by looking at a
	 * frame: the affected models are transient weapon effects.  Name them
	 * as they load so a developer-mode run produces the list directly. */
	Con_DPrintf ("Mod_RestoreIndexAlpha: %s (%s, %dx%d <- skin %dx%d)\n",
		     mod->name,
		     (mode == EF_TRANSPARENT) ? "EF_TRANSPARENT" : "EF_SPECIAL_TRANS",
		     rep->width, rep->height, skinw, skinh);

	return true;
}

/* Translation can be requested before anything draws the player. Keep the
 * indexed pixels available at precache, even when the upload is deferred. */
static byte *Mod_PlayerSkin (const char *name, int size)
{
	static const char *const models[] = {
		"models/paladin.mdl", "models/crusader.mdl", "models/necro.mdl",
		"models/assassin.mdl", "models/succubus.mdl",
	};
	size_t i;

	for (i = 0; i < sizeof(models) / sizeof(models[0]); i++)
	{
		if (strcmp (models[i], name))
			continue;
		if (size > (int)sizeof(player_8bit_texels[0]))
			Sys_Error ("Player skin too large");
		return player_8bit_texels[i];
	}
	return NULL;
}

/* Single skins and group members differ only in naming and slot selection. */
static void Mod_UploadAliasSkin (qmodel_t *mod, aliashdr_t *hdr, int i, int slot,
				 const char *name, byte *pixels, int tex_mode)
{
	imgreplace_t	rep;
	qboolean	have_rep;
	char		fbname[MAX_QPATH];
	int		w = hdr->skinwidth, h = hdr->skinheight;

	q_snprintf (fbname, sizeof(fbname), "%s_fb", name);
	have_rep = IMG_LoadReplacement (name, NULL, !(mod->flags & EF_HOLEY), &rep);
	if (have_rep)
	{
		Mod_LegacySpecialTransAlpha (&rep, mod->flags);
		/* Never overwrite even partially authored transparency. */
		if (r_replacement_restore_alpha.integer &&
		    (mod->flags & (EF_TRANSPARENT | EF_SPECIAL_TRANS)) &&
		    Mod_ReplacementIsFullyOpaque (&rep))
			have_rep = Mod_RestoreIndexAlpha (&rep, pixels, w, h, mod);
	}

	if (have_rep)
	{
		int flags = TEX_MIPMAP;
		if (mod->flags & EF_HOLEY)
		{
			/* TEX_HOLEY binarizes alpha; keep authored ramps intact. */
			flags |= TEX_ALPHA;
			if (IMG_ReplacementHasSoftAlpha (&rep))
				mod->skin_soft_alpha = true;
			else
				flags |= TEX_HOLEY;
		}
		mod->skin_replaced = true;
		hdr->gl_texturenum[i][slot] = GL_LoadReplacement (name, &rep, flags);
		IMG_FreeReplacement (&rep);

		/* The palette fullbrights are gone. Only a sidecar can glow. */
		hdr->gl_fb_texturenum[i][slot] = 0;
		if ((Mod_ActiveTextureSettings () & R_TEX_PENDING_FULLBRIGHTS) &&
		    IMG_LoadReplacementGlow (name, NULL, &rep))
		{
			hdr->gl_fb_texturenum[i][slot] =
				GL_LoadReplacement (fbname, &rep, TEX_MIPMAP | TEX_ALPHA);
			IMG_FreeReplacement (&rep);
		}
	}
	else
	{
		hdr->gl_texturenum[i][slot] = GL_LoadTexture (name, pixels, w, h, tex_mode);
		hdr->gl_fb_texturenum[i][slot] = Mod_LoadFullbrightTexture (fbname, pixels, w, h, tex_mode);
	}
	/* An embedded diffuse can still have material maps. */
	Mod_LoadMaterialMaps (name, NULL, &hdr->gl_norm_texturenum[i][slot],
			      &hdr->gl_gloss_texturenum[i][slot], &hdr->gl_orm[i][slot]);
	hdr->gl_reflect_texturenum[i][slot] = Mod_LoadReflectMap (name);	/* #31 */
	if (hdr->gl_reflect_texturenum[i][slot])
		mod->envmap_skin = true;
}

static void Mod_LoadAllSkins (qmodel_t *mod, aliashdr_t *hdr,
			      alias_reader_t *reader, qboolean defer, int only)
{
	int		i, j, count, size;
	/* Deferred uploads can run long after loadmodel has changed. */
	int		palette = Mod_UsesQuakePalette (mod) ? TEX_QUAKE_PALETTE : 0;
	int		tex_mode = TEX_DEFAULT | TEX_MIPMAP | palette;
	char		base[MAX_QPATH], name[MAX_QPATH], *dot;
	byte		*player = NULL;
	byte		*start = reader->data;

	size = hdr->skinwidth * hdr->skinheight;
	if (!mod->pending_skins)
		player = Mod_PlayerSkin (mod->name, size);
	if (defer)
		mod->partial_skins = 0;	/* new header, including after eviction */
	else
	{
		if (!mod->partial_skins)
		{
			mod->skin_soft_alpha = mod->skin_replaced = false;
			mod->envmap_skin = false;
		}
		hdr->skin_wateralpha = (mod->flags & EF_TRANSPARENT) ? GL_WaterAlphaByte () : 0;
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
		alias_skin_t skin;
		byte *pixels;
		qboolean group;

		Mod_AliasCheck (mod, CL_AliasSkin (reader, size, &skin));
		/* On demand the records have already been validated and filled.
		 * Keep every animation frame and sidecar of the selected row. */
		if (only >= 0 && i != only)
			continue;
		group = skin.type != ALIAS_SKIN_SINGLE;
		count = skin.count;
		pixels = skin.pixels;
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
		if (only >= 0)
			break;
	}

	if (defer && !mod->pending_skins)
	{
		/* Keep only the indexed section, not the model file. Neither a
		 * temp-hunk pointer nor a cache pointer survives texture uploads. */
		size_t bytes = reader->data - start;
		mod->pending_skins = (byte *)malloc (bytes);
		if (!mod->pending_skins)
			Sys_Error ("%s: out of memory for %s", __thisfunc__, mod->name);
		memcpy (mod->pending_skins, start, bytes);
		mod->pending_skin_bytes = bytes;
	}
}

/* GL uploads grow the low hunk and can move or evict a cached MDL. Build
 * the texture slots off-cache and reacquire the header before writing them
 * back. Only a draw needs the geometry back immediately after eviction. */
static aliashdr_t *Mod_UpdateAliasSkins (qmodel_t *mod, const aliashdr_t *hdr,
					 alias_reader_t *skins, int only)
{
	aliashdr_t	work, *live;

	work.numskins = hdr->numskins;
	work.skinwidth = hdr->skinwidth;
	work.skinheight = hdr->skinheight;
	FS_LookupBatchBegin ();
	Mod_LoadAllSkins (mod, &work, skins, false, only);
	FS_LookupBatchEnd ();
	if (mod->pending_skins)
	{
		live = (aliashdr_t *)Mod_Extradata (mod);
		if (only >= 0)
			mod->partial_skins |= 1u << only;
		if (only < 0 || mod->partial_skins == (~0u >> (32 - work.numskins)))
			Mod_FreePendingSkins (mod);
	}
	else
		live = (aliashdr_t *)Cache_Check (&mod->cache);
	if (live)
	{
		int i = only < 0 ? 0 : only;
		int n = only < 0 ? work.numskins : 1;
		live->skin_wateralpha = work.skin_wateralpha;
		memcpy (&live->gl_texturenum[i], &work.gl_texturenum[i], n * sizeof(work.gl_texturenum[0]));
		memcpy (&live->gl_fb_texturenum[i], &work.gl_fb_texturenum[i], n * sizeof(work.gl_fb_texturenum[0]));
		memcpy (&live->gl_norm_texturenum[i], &work.gl_norm_texturenum[i], n * sizeof(work.gl_norm_texturenum[0]));
		memcpy (&live->gl_gloss_texturenum[i], &work.gl_gloss_texturenum[i], n * sizeof(work.gl_gloss_texturenum[0]));
		memcpy (&live->gl_orm[i], &work.gl_orm[i], n * sizeof(work.gl_orm[0]));
		memcpy (&live->gl_reflect_texturenum[i], &work.gl_reflect_texturenum[i], n * sizeof(work.gl_reflect_texturenum[0]));
	}
	return live;
}

/* Geometry-only users (translation, attachments, debug overlays) must not
 * demand textures. Actual draw paths call this after culling. */
aliashdr_t *Mod_AliasForDraw (qmodel_t *mod, int skin)
{
	aliashdr_t *hdr = (aliashdr_t *)Mod_Extradata (mod);

	if (mod->cache_is_hunk)
	{
		Mod_EnsureMeshSkin (hdr, mod->name);
		if (hdr->gl_reflect_texturenum[0][0])
			mod->envmap_skin = true;	/* #31 */
	}
	else if (mod->pending_skins)
	{
		alias_reader_t skins = { .data = mod->pending_skins, .left = mod->pending_skin_bytes };
		_Static_assert (MAX_SKINS <= 32 && ~0u == 0xffffffffu, "partial skin mask");
		/* Alpha classification and water opacity are model-wide. Resolve
		 * these models together, just as on the eager path. */
		if (mod->flags & (EF_TRANSPARENT | EF_HOLEY | EF_SPECIAL_TRANS))
			skin = -1;
		else
		{
			if (skin < 0 || skin >= hdr->numskins)
				skin = 0;
			if (mod->partial_skins & (1u << skin))
				return hdr;
		}
		hdr = Mod_UpdateAliasSkins (mod, hdr, &skins, skin);
	}
	return hdr;
}

/* Re-read the model file and re-upload alias skins with current mod->flags.
 * Called from PF_pimpmodel when EF_HOLEY is newly added to a model that was
 * originally uploaded without it, and from Mod_WaterAlphaChanged when the
 * alpha baked into an EF_TRANSPARENT skin moves (#124).  TexMgr detects the TEX_HOLEY flag
 * mismatch on the existing gltexture_t and re-uploads with correct alpha. */
void Mod_ReuploadAliasSkins (qmodel_t *mod)
{
	alias_reader_t	skins = {0};
	newmdl_t	model;
	aliashdr_t	*live;
	byte		*buf = NULL;
	int		want_flags;
	aliashdr_t	*saved_pheader;
	qmodel_t	*saved_loadmodel;

	if (!mod || mod->type != mod_alias)
		return;
	/* An MD5/MD3 substitute lives on the hunk with an aliashdr_t of its own
	 * (one skin, no skinwidth): running the .mdl's skins over it replaces
	 * the material it picked with a 0x0 upload. Its external skin does
	 * not bake the MDL flags. Pending skins will use the current flags
	 * and water alpha on demand. */
	if (mod->cache_is_hunk)
		return;
	if (mod->pending_skins)
	{
		/* A flag change also invalidates any already uploaded rows. */
		mod->partial_skins = 0;
		return;
	}

	saved_pheader = pheader;
	saved_loadmodel = loadmodel;

	/* Mod_Extradata() reloads the model when the cache entry has been
	 * evicted, and Mod_LoadAliasModel() overwrites mod->flags from the MDL
	 * header on that path -- which would drop the EF_HOLEY the caller just
	 * granted and make the re-upload below a no-op.  Carry the caller's
	 * flags across and put them back. */
	want_flags = mod->flags;
	live = (aliashdr_t *)Mod_Extradata(mod);
	mod->flags = want_flags;
	if (mod->cache_is_hunk || mod->pending_skins)
		goto restore;

	/* The source must also stay put during GL's hunk allocations. */
	buf = FS_LoadMallocFile(mod->name, NULL);
	if (!buf)
	{
		Con_Printf("Mod_ReuploadAliasSkins: couldn't reload %s\n", mod->name);
		goto restore;
	}

	skins.data = buf;
	skins.left = fs_filesize;
	if (CL_AliasHeader (&skins, &model) || model.numskins != live->numskins ||
	    model.skinwidth != live->skinwidth || model.skinheight != live->skinheight)
	{
		Con_Printf ("Mod_ReuploadAliasSkins: invalid or changed alias header for %s\n", mod->name);
		goto restore;
	}

	Con_DPrintf ("Mod_ReuploadAliasSkins: %s, %d skin(s), flags 0x%x\n",
		     mod->name, live->numskins, mod->flags);
	Mod_UpdateAliasSkins (mod, live, &skins, -1);

restore:
	free (buf);
	pheader = saved_pheader;
	loadmodel = saved_loadmodel;
}

/*
=================
Mod_WaterAlphaChanged -- r_model_alpha and r_wateralpha callback

GL_Upload8 and Mod_RestoreIndexAlpha bake model opacity into odd palette
indices. Only follow water changes while the model override is off.

Re-upload only loaded EF_TRANSPARENT alias models baked with a different byte.
The texture cache keys an indexed TEX_TRANSPARENT skin on the baked byte too
(gltexture_t.wateralpha), and a rebuilt replacement's rgba changes with it, so
both kinds miss the cache and go up again; everything else hits it and stays.
A model whose cache has been evicted is left alone rather than reloaded for
this: its next load goes through the same cache test and picks up the value
current then.

EF_TRANSPARENT is the whole set.  It wins the tex_mode chain in
Mod_LoadAllSkins and in Mod_RestoreIndexAlpha, and nothing else bakes the cvar.

The callback only notes the time; Mod_WaterAlphaFrame does the work once the
value has held still for WATERALPHA_SETTLE.  The Rendering menu's slider moves
the cvar 0.05 a key press, so a drag is a burst of a dozen sets, and each pass
re-reads every affected .mdl and re-decodes its replacement, glow, normal and
gloss images: nothing for retail skins, a visible hitch per step for a pack of
2K PNGs.  A burst now costs one pass, a quarter second after it ends.
=================
*/
#define WATERALPHA_SETTLE	0.25	/* seconds */

static double	wateralpha_changed = -1;	/* realtime of a change not yet applied */

void Mod_WaterAlphaChanged (cvar_t *var)
{
	if (var == &r_wateralpha && r_model_alpha.value >= 0)
		return;

	/* Fires for config.cfg before anything is loaded. */
	if (!host_initialized)
		return;
	wateralpha_changed = realtime;
}

/* Called once a frame from R_RenderView. */
void Mod_WaterAlphaFrame (void)
{
	int		i, now, count = 0;
	qmodel_t	*mod;

	if (wateralpha_changed < 0 || realtime - wateralpha_changed < WATERALPHA_SETTLE)
		return;
	wateralpha_changed = -1;

	now = GL_WaterAlphaByte ();
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		aliashdr_t *hdr;

		if (mod->type != mod_alias || !mod->name[0])
			continue;
		if (!(mod->flags & EF_TRANSPARENT))
			continue;
		if (mod->needload != NL_PRESENT)
			continue;
		/* An MD5/MD3 substitute owns no engine skins (see
		 * Mod_ReuploadAliasSkins), and an evicted model bakes the
		 * current value when it next loads. */
		if (mod->cache_is_hunk || mod->pending_skins)
			continue;
		/* A skin loaded while the slider settled may already have the
		 * new byte (notably after map load), or an intermediate byte
		 * even when the slider returned to its original position. */
		hdr = (aliashdr_t *)Cache_Check (&mod->cache);
		if (!hdr || hdr->skin_wateralpha == now)
			continue;
		Mod_ReuploadAliasSkins (mod);
		count++;
	}

	Con_DPrintf ("Model opacity: re-uploaded %d EF_TRANSPARENT model(s) at alpha %d\n",
		     count, now);
}

//=========================================================================

/*
=================
Mod_ComputeFlipbookRatio  uhexen2-f807

Compute the worst-case (per-vertex peak displacement) / (bbox diagonal)
ratio across every pose pair R_AliasResolveLerp actually blends:

  - intra-multi-pose-group adjacent pairs, including the wrap from the
    last pose in the group back to the first (the group cycles)
  - adjacent single-pose-frame pairs (consecutive frames are the typical
    walk/idle/death tick targets the QC steps through)

A flipbook (flames, torches, waterfalls, explosions whose 'frames' are
unrelated geometry sheets) has pose deltas comparable to the model's
own size, so the ratio approaches 1.0.  Real deforming animations
(walk, swing, breathe) have small per-tick deltas, so the ratio is
small.  The worst is stored on mod->flipbook_max_ratio (for `modellist`), and
every measured pair on mod->lerp_next / lerp_ratio, which R_AliasResolveLerp
reads against the threshold cvar -- so the cvar still tunes at runtime without
re-reading pose data, and a model loses blending only on the pairs that are
too far apart rather than everywhere (GitHub #94).

Callers must invoke this BEFORE Hunk_FreeToLowMark in the load path,
while the poseverts[] global still points into the working buffer.
=================
*/
/*
=================
Mod_FramesAreSequential  uhexen2-aqm0

True if `b' is the next frame of the same animation as `a' -- same stem, and a
trailing number one higher.  Hexen II frame names are <stem><number>
("pain13", "pain14", "deathA22", "draw1"), and the QC steps self.frame through
one such run at a time.

Mod_ComputeFlipbookRatio needs this because the frames of every animation a
model has sit end-to-end in one array, so "frame f and frame f+1" silently
includes the seam between the last frame of one animation and the first of the
next -- poses that are never blended into each other at runtime and that differ
about as much as two unrelated models would.
=================
*/
static qboolean Mod_FramesAreSequential (const char *a, const char *b)
{
	size_t	na, nb;

	if (!a || !b || !*a || !*b)
		return false;

	na = strlen(a);
	nb = strlen(b);
	while (na > 0 && a[na-1] >= '0' && a[na-1] <= '9') na--;
	while (nb > 0 && b[nb-1] >= '0' && b[nb-1] <= '9') nb--;

	/* No trailing number on either side means it isn't part of a run. */
	if (na == strlen(a) || nb == strlen(b))
		return false;

	if (na != nb || strncmp(a, b, na))
		return false;		/* different animation */

	return (atoi(b + nb) == atoi(a + na) + 1);
}

/* No measured pairs: nothing snaps by the heuristic.  GitHub #94. */
static void Mod_ClearLerpPairs (qmodel_t *mod)
{
	int	i;

	mod->flipbook_max_ratio = 0.0f;
	mod->lerp_states_only = false;
	for (i = 0; i < MAXALIASFRAMES; i++)
	{
		mod->lerp_next[i] = -1;
		mod->lerp_ratio[i] = 0;
	}
}

/*
=================
Mod_ComputeAliasTriSize

Pose 0's median longest triangle edge and flatness (MdlWarp_Measure), stored
on mod->alias_warp.  R_AliasWarp reads it to keep r_softemu_mdl_warp's affine
mapping off scenery planes built as models; mdl_warp_math.h has the rule and
the measurements behind its thresholds.

Like Mod_ComputeFlipbookRatio, call it BEFORE Hunk_FreeToLowMark, while
poseverts[] and triangles[] still hold this model.
=================
*/
static void Mod_ComputeAliasTriSize (qmodel_t *mod, const aliashdr_t *hdr)
{
	extern trivertx_t *poseverts[];
	static float	scratch[MAXALIASTRIS];

	mod->alias_warp.size = 0.0f;
	mod->alias_warp.flat = 1.0f;
	if (!hdr || hdr->numposes < 1 || !poseverts[0])
		return;

	mod->alias_warp = MdlWarp_Measure (
		(const unsigned char *)poseverts[0]->v, sizeof(trivertx_t), hdr->numverts,
		(const unsigned char *)triangles[0].vertindex, sizeof(mtriangle_t),
		hdr->numtris < MAXALIASTRIS ? hdr->numtris : MAXALIASTRIS,
		hdr->scale, hdr->scale_origin, scratch);
}

static void Mod_ComputeFlipbookRatio (qmodel_t *mod, aliashdr_t *hdr)
{
	extern trivertx_t *poseverts[];
	int   f, i, v, numverts;
	int   pass, measured = 0;
	qboolean states_only = false;
	float max_ratio = 0.0f;
	float bbox_diag, dx, dy, dz;
	float sx, sy, sz;

	if (!mod)
		return;
	Mod_ClearLerpPairs (mod);

	if (mod->type != mod_alias || !hdr)
		return;
	if (hdr->numposes < 2 || hdr->numverts < 1)
		return;

	dx = mod->maxs[0] - mod->mins[0];
	dy = mod->maxs[1] - mod->mins[1];
	dz = mod->maxs[2] - mod->mins[2];
	bbox_diag = sqrtf (dx*dx + dy*dy + dz*dz);
	if (bbox_diag < 1.0f)	/* degenerate; ratio would be meaningless */
		return;

	sx = hdr->scale[0];
	sy = hdr->scale[1];
	sz = hdr->scale[2];
	numverts = hdr->numverts;

	/* Pass 0 measures only pose pairs the QC can actually blend.  Pass 1
	 * repeats without the sequential-name requirement, and runs ONLY when
	 * pass 0 found nothing at all to measure.
	 *
	 * A model with animations always yields something in pass 0: any run
	 * of two or more <stem><number> frames is a sequential pair.  Zero
	 * measurable pairs therefore means the model has no animation runs --
	 * every frame is a standalone state, and adjacent standalone states
	 * are exactly what a flipbook is.  Skipping them left such models
	 * reporting a ratio of 0.0, indistinguishable from "measured, and
	 * perfectly smooth", so they silently gained interpolation they had
	 * never had: models/barrel.mdl is ['resting1', 'onside1'], an upright
	 * barrel and a knocked-over one, and scores 0.469 across that pair --
	 * blending it morphs the barrel as it tips.  SoT's
	 * stalactite_ice2.mdl (['frame01', 'Key 2'], 0.659) is the same shape.
	 * uhexen2-aqm0 */
	for (pass = 0; pass < 2; pass++)
	{
		if (pass == 1 && measured > 0)
			break;
		if (pass == 1)
			states_only = true;	/* pass 0 found no animation runs */

		for (f = 0; f < hdr->numframes; f++)
		{
			int first = hdr->frames[f].firstpose;
			int n     = hdr->frames[f].numposes;
			int pairs;

			if (n > 1)
			{
				/* Multi-pose group: pose K -> K+1, with wrap. */
				pairs = n;
			}
			else if (f + 1 < hdr->numframes &&
				 hdr->frames[f+1].numposes == 1 &&
				 (pass == 1 ||
				  Mod_FramesAreSequential (hdr->frames[f].name,
							   hdr->frames[f+1].name)))
			{
				/* Single pose, next frame also single, and the two
				 * are consecutive frames of one named animation: a
				 * tick target the QC actually steps through.
				 * Without the name check this also measured
				 * animation seams, which are never blended and
				 * which dominate the max -- models/archer.mdl
				 * scored 0.410 on deathA22 -> draw1 alone and lost
				 * frame interpolation across every animation it
				 * plays, against 0.242 for its worst real pair
				 * (fire1 -> fire2).  uhexen2-aqm0 */
				pairs = 1;
			}
			else
			{
				continue;
			}

			for (i = 0; i < pairs; i++)
			{
				int a, b;
				trivertx_t *va, *vb;
				float max_d2 = 0.0f;
				float ratio;

				if (n > 1)
				{
					a = first + i;
					b = first + ((i + 1) % n);
				}
				else
				{
					a = first;
					b = hdr->frames[f+1].firstpose;
				}
				va = poseverts[a];
				vb = poseverts[b];
				if (!va || !vb)
					continue;

				for (v = 0; v < numverts; v++)
				{
					float ax = (float)va[v].v[0] * sx;
					float ay = (float)va[v].v[1] * sy;
					float az = (float)va[v].v[2] * sz;
					float bx = (float)vb[v].v[0] * sx;
					float by = (float)vb[v].v[1] * sy;
					float bz = (float)vb[v].v[2] * sz;
					float dvx = bx - ax;
					float dvy = by - ay;
					float dvz = bz - az;
					float d2  = dvx*dvx + dvy*dvy + dvz*dvz;
					if (d2 > max_d2)
						max_d2 = d2;
				}

				ratio = sqrtf (max_d2) / bbox_diag;
				measured++;
				if (ratio > max_ratio)
					max_ratio = ratio;
				if (a >= 0 && a < MAXALIASFRAMES)
				{
					float q = ratio * 10000.0f + 0.5f;
					mod->lerp_next[a] = (short) b;
					mod->lerp_ratio[a] = (q >= 65535.0f) ? 65535 : (unsigned short) q;
				}
			}
		}
	}

	mod->flipbook_max_ratio = max_ratio;
	/* Everything measured came from pass 1: standalone states only. */
	mod->lerp_states_only = states_only && measured > 0;
}

/*
=================
Mod_SetExtraFlags -- Ironwail (johnfitz)

Apply engine-side flags to an alias model from cvar-driven lists
(currently r_nolerp_list).  Called at model load and on cvar change.

The geometry heuristic (r_lerp_autodetect) no longer sets MOD_NOLERP here: it
used to, for the whole model, whenever its worst pose pair crossed the
threshold, so one violent death frame took blending away from the idle, walk
and run too (models/golem_i.mdl lost it all over Rpound11 -> Rpound12, while
golem_s, at 0.345 on the same animation, kept it).  It is decided per pose
pair in R_AliasResolveLerp now (GitHub #94).  r_nolerp_list still turns a
whole model off by name.
=================
*/
void Mod_SetExtraFlags (qmodel_t *mod)
{
	extern cvar_t r_nolerp_list;
	extern cvar_t r_noshadow_list;

	if (!mod || mod->type != mod_alias)
		return;

	/* Strip prior engine-set bits (preserve everything in the EF_* range). */
	mod->flags &= ~(MOD_NOLERP | MOD_NOSHADOW);

	if (nameInList (r_nolerp_list.string, mod->name))
		mod->flags |= MOD_NOLERP;

	/* Ironwail's r_noshadow_list, uhexen2-a5nn.11.  Resolved here rather
	 * than compared per draw: the two shadow call sites run once per
	 * shadow-casting entity per frame, and this runs once per model per
	 * load or cvar change. */
	if (nameInList (r_noshadow_list.string, mod->name))
		mod->flags |= MOD_NOSHADOW;
}

/*
=================
Mod_FixupMissingModelFlags

Patch transparency flags that Raven left out of a shipped MDL header.

models/ball.mdl -- the Necromancer's magic missile -- is an eight-vertex,
four-triangle EF_FACE_VIEW billboard whose skin is a radial glow painted on
palette index 0, built exactly like its siblings star.mdl, glowball.mdl and
handfx.mdl.  All three of those declare EF_HOLEY; the base-game ball.mdl in
data1/pak0.pak declares only EF_FACE_VIEW | EF_MAGICMISSILE (0x00090000).
With no transparency bit Mod_LoadAllSkins picks an opaque tex_mode and
R_DrawAliasModel takes the opaque branch, so the index-0 background draws as
a black square around the missile.

Raven caught this themselves: the copy in the Portal of Praevus mission pack
(portals/pak3.pak) is flagged EF_HOLEY | EF_MAGICMISSILE (0x00084000).  That
copy wins whenever portals/ is on the searchpath, which is why the black box
only shows up for players running the base game without the mission pack.
Patch the flag in at load time so both configurations match.

Applied only when the loaded copy declares no transparency mode at all, so a
mod shipping its own ball.mdl -- already fixed like Storm over Thyrion's, or
deliberately using a different mode -- is left alone.  Must run before
Mod_LoadAllSkins, which reads mod->flags to choose the skin's tex_mode.
=================
*/
static void Mod_FixupMissingModelFlags (qmodel_t *mod)
{
	if (mod->flags & (EF_TRANSPARENT | EF_HOLEY | EF_SPECIAL_TRANS))
		return;

	if (!q_strcasecmp (mod->name, "models/ball.mdl"))
		mod->flags |= EF_HOLEY;
}

static void Mod_LoadAliasModel (qmodel_t *mod, void *buffer, long filesize)
{
	alias_reader_t reader = { .data = buffer, .left = filesize };
	newmdl_t model;
	alias_pose_t poses[MAXALIASFRAMES];
	int i, j, start, end, total, size;

	Mod_SetAliasModelExtraFlags (mod);

	/* On a reload after cache eviction the previous GPU mesh is unreachable. */
	GL_ReleaseAliasGPUMesh (mod->gpu_mesh_slot, mod->gpu_mesh_slot_gen);
	mod->gpu_mesh_slot_gen = 0;

	start = Hunk_LowMark ();
	Mod_AliasCheck (mod, CL_AliasHeader (&reader, &model));
	size = sizeof(*pheader) + (model.numframes - 1) * sizeof(pheader->frames[0]);
	pheader = (aliashdr_t *) Hunk_AllocName (size, loadname);
	mod->flags = model.flags;
	Mod_FixupMissingModelFlags (mod);
	Mod_SetExtraFlags (mod);
	mod->synctype = model.synctype;
	mod->numframes = model.numframes;

	pheader->boundingradius = model.boundingradius;
	pheader->numskins = model.numskins;
	pheader->skinwidth = model.skinwidth;
	pheader->skinheight = model.skinheight;
	pheader->numverts = model.numverts;
	pheader->version = model.num_st_verts;	/* GL stores the ST count here */
	pheader->numtris = model.numtris;
	pheader->numframes = model.numframes;
	pheader->size = model.size;
	VectorCopy (model.scale, pheader->scale);
	VectorCopy (model.scale_origin, pheader->scale_origin);
	VectorCopy (model.eyeposition, pheader->eyeposition);

	Mod_LoadAllSkins (mod, pheader, &reader, mod->pending_skins || Mod_StreamAliasSkins (), -1);
	Mod_AliasCheck (mod, CL_AliasMesh (&reader, &model, stverts, triangles));
	for (i = 0; i < model.numframes; ++i)
	{
		alias_frame_t frame;
		maliasframedesc_t *dst = &pheader->frames[i];
		Mod_AliasCheck (mod, CL_AliasFrame (&reader, &model, &frame, poses));
		dst->firstpose = frame.firstpose;
		dst->numposes = frame.count;
		dst->interval = frame.interval;
		dst->bboxmin = frame.bboxmin;
		dst->bboxmax = frame.bboxmax;
		memcpy (dst->name, frame.name, sizeof(dst->name));
		for (j = 0; j < frame.count; ++j)
			poseverts[frame.firstpose + j] = poses[j].verts;
	}
	pheader->numposes = reader.poses;
	mod->type = mod_alias;
	for (i = 0; i < 3; ++i)
	{
		mod->mins[i] = reader.mins[i] - 10;
		mod->maxs[i] = reader.maxs[i] + 10;
	}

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

	/* Measure while the working header and borrowed pose data are live. */
	Mod_ComputeFlipbookRatio (mod, pheader);
	Mod_ComputeAliasTriSize (mod, pheader);
	Mod_SetExtraFlags (mod);

	Hunk_FreeToLowMark (start);

	/* Snapshot defaults for PimpModel restore-on-map-change. uhexen2-oq0a. */
	Mod_SaveAliasModelDefaults (mod);
}

//=============================================================================

/* A miss keeps the indexed fallback and is just as final as a hit. */
void Mod_EnsureSpriteFrame (const char *modelname, mspriteframe_t *frame)
{
	int		framenum = frame->pending_frame;
	int		flags = TEX_MIPMAP | TEX_ALPHA;
	char		name[MAX_QPATH];
	imgreplace_t	rep;

	frame->pending_frame = -1;
	if (!IMG_LoadSpriteFrameReplacement (modelname, framenum, &rep))
		return;
	if (!IMG_ReplacementHasSoftAlpha (&rep))
		flags |= TEX_HOLEY;
	q_snprintf (name, sizeof(name), "%s_%i", modelname, framenum);
	frame->gl_texturenum = GL_LoadReplacement (name, &rep, flags);
	frame->indexed = false;
	IMG_FreeReplacement (&rep);
}

#include "cl_sprite.h"

//=============================================================================

/*
================
Mod_Print
================
*/
#if defined(__GNUC__) && !(defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L)
#define MOD_Printf(FH, fmt, args...)		\
    do {					\
	if ((FH)) fprintf((FH), fmt, ##args);	\
	else Con_Printf(fmt, ##args);		\
    } while (0)
#else
#define MOD_Printf(FH, ...)			\
    do {					\
	if ((FH)) fprintf((FH), __VA_ARGS__);	\
	else Con_Printf(__VA_ARGS__);		\
    } while (0)
#endif

static void Mod_Print (void)
{
	int		i, counter;
	FILE		*FH = NULL;
	qmodel_t	*mod;

	i = Cmd_Argc();
	for (counter = 1; counter < i; counter++)
	{
		if (q_strcasecmp(Cmd_Argv(counter),"save") == 0)
		{
			FH = Sys_fopen(FS_MakePath(FS_USERDIR,NULL,"mcache.txt"), "w");
			break;
		}
	}

	MOD_Printf (FH, "Cached models:\n");
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		MOD_Printf (FH, "%4i (%8p): %s", i, mod->cache.data, mod->name);
		if (mod->needload & NL_UNREFERENCED)
			MOD_Printf (FH, " (!R)");
		if (mod->needload & NL_NEEDS_LOADED)
			MOD_Printf (FH, " (!P)");
		/* uhexen2-f807: flipbook ratio + MOD_NOLERP state, for tuning
		 * r_lerp_autodetect_threshold against actual loaded models. */
		if (mod->type == mod_alias && mod->flipbook_max_ratio > 0.0f)
			MOD_Printf (FH, " flipratio=%.3f", mod->flipbook_max_ratio);
		if (mod->type == mod_alias && (mod->flags & MOD_NOLERP))
			MOD_Printf (FH, " NOLERP");
		/* r_softemu_mdl_warp's measure (mdl_warp_math.h), and whether the
		 * model is exempt at scale 1. */
		if (mod->type == mod_alias && mod->alias_warp.size > 0.0f)
			MOD_Printf (FH, " warpsize=%.1f flat=%.3f%s", mod->alias_warp.size,
				    mod->alias_warp.flat,
				    MdlWarp_Exempt (mod->alias_warp, 0, 0) ? " NOWARP" : "");
		/* Pairs r_lerp_autodetect snaps instead of blending (GitHub #94). */
		if (mod->type == mod_alias)
		{
			extern cvar_t r_lerp_autodetect, r_lerp_autodetect_threshold;
			int	p, snapped = 0;
			for (p = 0; p < MAXALIASFRAMES; p++)
				if (mod->lerp_next[p] >= 0 &&
				    mod->lerp_ratio[p] > r_lerp_autodetect_threshold.value * 10000.0f)
					snapped++;
			if (snapped && r_lerp_autodetect.integer)
				MOD_Printf (FH, " snaps=%d", snapped);
		}
		/* Engine-assigned light/glow group, so a modder can confirm an
		 * r_dlight_model_list entry actually took -- without this there is
		 * no way to tell a mistyped model name from a light that is being
		 * suppressed elsewhere.  uhexen2-vdmz */
		if (mod->type == mod_alias && mod->ex_flags)
		{
			if (mod->ex_flags & XF_TORCH_GLOW)	MOD_Printf (FH, " TORCH_GLOW");
			if (mod->ex_flags & XF_GLOW)		MOD_Printf (FH, " GLOW");
			if (mod->ex_flags & XF_MISSILE_GLOW)	MOD_Printf (FH, " MISSILE_GLOW");
			if (mod->ex_flags & EF_ILLUMINATE)	MOD_Printf (FH, " ILLUMINATE");
			if (mod->ex_flags & XF_NO_DLIGHT)	MOD_Printf (FH, " NO_DLIGHT");
			if (mod->ex_flags & XF_ENVMAP)		MOD_Printf (FH, " ENVMAP");
		}
		/* A loaded _reflect mask: the other route to cubemap chrome (#31). */
		if (mod->type == mod_alias && mod->envmap_skin)
			MOD_Printf (FH, " REFLECT_MASK");
		MOD_Printf (FH, "\n");
	}
	if (FH)
	{
		fclose(FH);
		Con_Printf ("Wrote to mcache.txt\n");
	}
}

