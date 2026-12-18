/* gl_main.c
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
#include "gl_sky.h"
#include "gl_shader.h"
#include "gl_uniforms.h"
#include "gl_lightcluster.h"
#include "gl_shadow.h"
#include "r_dlightvis.h"
#include "gl_ssao.h"
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "gl_matrix.h"
#include "gl_postprocess.h"
#include "gl_display_math.h"
#include "texteff.h"	/* TextEff_ChromeUV (#809) */
#include "gl_texteff.h"	/* R_TextEff_SetupFrame (#808) */
#include "mdl_warp_math.h"

/* ES 3.0 compatibility */
#ifdef USE_GLES
#ifndef GLdouble
#define GLdouble double
#endif
#endif

/* gl_fog.c */
void Fog_SetupFrame (void);
void Fog_EnableGFog (void);
float Fog_GlowVisibility (float distance, const vec3_t offset);
void Fog_DisableGFog (void);
void Fog_StartAdditive (void);
void Fog_StopAdditive (void);

entity_t	r_worldentity;
vec3_t		modelorg, r_entorigin;

int			r_visframecount;	// bumped when going to a new PVS
int			r_framecount;		// used for dlight push checking

mplane_t	frustum[4];

int			c_brush_polys, c_alias_polys;
int			c_texbinds;	/* glBindTexture calls that survived the redundancy filter (uhexen2-im9g) */

qboolean	r_cache_thrash;			// compatability

GLuint			particletexture;	// little dot for particles
GLuint			playertextures[MAX_CLIENTS];	// up to MAX_CLIENTS color translated skins
GLuint			gl_extra_textures[MAX_EXTRA_TEXTURES];   // generic textures for models

int			mirrortexturenum;	// quake texturenum, not gltexturenum
qboolean	mirror;
mplane_t	*mirror_plane;

static float	model_constant_alpha;
static qboolean	model_fullbright_pass;	// true during fullbright overlay pass
/* Set by R_DrawAliasModel's lighting chain: true when THIS entity's dynamic
 * light was left to the froxel grid instead of being accumulated into
 * lightcolor here.  Only the ordinary arm of that chain ever accumulated any --
 * EF_ROTATE, MLS_ABSLIGHT, model-lightstyle and viewmodel entities take a fixed
 * or separately-computed brightness and never saw a dlight -- so the flag also
 * carries "this entity is eligible at all".  uhexen2-waum. */
static qboolean	model_dlight_gpu;

static float	r_time1;
static float	r_lasttime1 = 0;

extern qmodel_t	*player_models[MAX_PLAYER_CLASS];

//
// view origin
//
vec3_t		vup, vpn, vright, r_origin;

float		r_world_matrix[16];

//
// screen size info
//
refdef_t	r_refdef;
mleaf_t		*r_viewleaf, *r_oldviewleaf;

texture_t	*r_notexture_mip;

int		d_lightstylevalue[256];	// 8.8 fraction of base light value

int		gl_coloredstatic;	// used to store what type of static light
					// we loaded in Mod_LoadLighting()

static	qboolean AlwaysDrawModel;

cvar_t	r_norefresh = {"r_norefresh", "0", CVAR_NONE};
cvar_t	r_drawentities = {"r_drawentities", "1", CVAR_NONE};
cvar_t	r_drawviewmodel = {"r_drawviewmodel", "1", CVAR_NONE};
cvar_t	r_speeds = {"r_speeds", "0", CVAR_NONE};
cvar_t	r_speeds_gpufinish = {"r_speeds_gpufinish", "0", CVAR_NONE};	/* diagnostic: glFinish() at start of chains to attribute GPU sync */
cvar_t	r_waterwarp = {"r_waterwarp", "0", CVAR_ARCHIVE};
cvar_t	r_motionblur = {"r_motionblur", "0", CVAR_ARCHIVE};
/* Default OFF.  GL_SAMPLE_ALPHA_TO_COVERAGE only does anything on a
 * multisampled target, and the main scene FBO force-disables MSAA
 * (gl_postprocess.c PP_CreateFBO).  But with a vanilla config
 * (PP_NeedsPostProcess() false) the world renders straight to the default
 * framebuffer, which IS multisampled when the user enables antialiasing.
 * There, A2C turned the partial alpha of translucent glass/water into a
 * dithered screen-door (horizontal gray lines) — the long-standing "glass"
 * bug that only appeared with AA on (uhexen2-zroc).  A2C buys antialiased
 * cutout edges on alpha-tested fences, but the project relies on FXAA for
 * edge AA, so default it off; users can re-enable with r_alphatocoverage 1. */
cvar_t	r_alphatocoverage = {"r_alphatocoverage", "0", CVAR_ARCHIVE};
/* uhexen2-khsa: Ironwail-style minimum-light floor for alias models.
 * Ironwail itself only floors viewmodel (sum<72) and players (sum<24);
 * Mathuzzz's r7 dump showed CASTLE_TR.MDL sampling at LC=(11,7,5) sum=23,
 * which after the /200 divide renders effectively black and reads as
 * "screen-door" against the dim scene. Default 24 matches Ironwail's
 * player-floor value; 0 disables. */
cvar_t	r_alias_minlight = {"r_alias_minlight", "24", CVAR_ARCHIVE};
static qboolean	r_aliasinfo_request = false;	/* uhexen2-khsa: one-shot diagnostic flag */

/* uhexen2-ac4c follow-up: what R_DrawAliasModel actually did to the viewmodel
 * on its last pass.  Recorded at the draw rather than recomputed in the dump,
 * so the diagnostic cannot drift away from the branch chain it is reporting
 * on -- the whole point is to find out which branch really ran. */
cvar_t	r_vm_watch = {"r_vm_watch", "0", CVAR_NONE};	/* log viewmodel draw-state transitions */
static const char *r_vm_branch		= "(not drawn yet)";
static const char *r_vm_model		= "(none)";
static unsigned int r_vm_mflags		= 0;
static unsigned int r_vm_drawflags	= 0;
static unsigned int r_vm_entalpha	= 0;
static float	r_vm_alpha		= 1.0f;
static qboolean	r_vm_blend		= false;
static qboolean	r_vm_depthmask		= true;
static qboolean	r_vm_fullbright		= false;
static double	r_vm_depth_near		= 0.0;
static double	r_vm_depth_far		= 1.0;
cvar_t	r_fullbright = {"r_fullbright", "0", CVAR_NONE};
cvar_t	r_lightmap = {"r_lightmap", "0", CVAR_NONE};
cvar_t	r_shadows = {"r_shadows", "0", CVAR_NONE};
cvar_t	gl_shadowalpha = {"gl_shadowalpha", "0.5", CVAR_ARCHIVE};
cvar_t	gl_shadowstencil = {"gl_shadowstencil", "1", CVAR_ARCHIVE};
/* Ironwail parity toggles, uhexen2-a5nn.11.
 *
 * r_drawworld suppresses the world DRAW only.  R_RecursiveWorldNode and the
 * lightmap upload still run, because the BSP walk is what stores efrags and so
 * decides which entities are visible at all -- skipping it would take the
 * entities with the world and leave nothing to look at, which is the opposite
 * of what the switch is for.  Upstream can skip its whole R_DrawWorld because
 * its marking lives in a separate R_MarkSurfaces; ours does not.
 *
 * NOT cheat-gated, unlike upstream's r_drawworld_cheatsafe.  This engine has
 * no cheat-safe cvar mechanism at all (the one reference to the idea is a
 * commented-out line in gl_sky.c), and inventing one for a single debug toggle
 * is its own decision, not a side effect of this port.  It is a listen-server
 * and single-player engine in practice; anyone who wants to see through walls
 * already has notarget and noclip. */
cvar_t	r_drawworld = {"r_drawworld", "1", CVAR_NONE};
/* 0 = animate lightstyles normally, 1 = hold each style at its average level,
 * 2 = hold it at its peak.  Flattens the ANIMATION, which is a different thing
 * from r_drawflat (flat-shaded surfaces) and from r_lerplightstyles (smooth
 * the animation); all three exist and none of them is the other. */
cvar_t	r_flatlightstyles = {"r_flatlightstyles", "0", CVAR_NONE};
/* 1 restores the pre-FitzQuake behaviour of marking the surfaces of leaves
 * whose contents are CONTENTS_SKY.  Default 0 skips them, as upstream does. */
cvar_t	r_oldskyleaf = {"r_oldskyleaf", "0", CVAR_NONE};
/* The particle OFF switch, which this engine genuinely lacked.
 *
 * Deliberately NOT named r_particles.  Upstream's r_particles is 0=off,
 * 1/2=style; ours is gl_particles, 0=square, 1=round, with no off state.
 * Importing upstream's name would leave two cvars disagreeing about what 0
 * means, and routing 0 to "off" through the existing path walks straight back
 * into uhexen2-2rxl -- square mode sampled particletexture at the (0.5,0.5)
 * seam and discarded every point, so gl_particles 0 drew no rain, snow, blood
 * or sparks at all.  Garrett reported that against SoT and it is fixed by
 * binding solid white; do not undo it.  A separate boolean adds the missing
 * capability without touching the fixed one. */
cvar_t	r_drawparticles = {"r_drawparticles", "1", CVAR_ARCHIVE};
cvar_t	r_mirroralpha = {"r_mirroralpha", "1", CVAR_NONE};
/* Vanilla's default, restored (issue #250).  Two unrelated things read this
 * cvar and vanilla reads the SAME value for both: the translucent turb
 * allowlist in Mod_SetDrawingFlags (*lowlight, *rtex078) and every
 * DRF_TRANSLUCENT brush entity.  Hexen II's teleporter shells are
 * func_illusionary with spawnflags 1 (gamecode/hc/h2/misc.hc), so defaulting
 * to 1 rendered the portals opaque out of the box where vanilla shows them
 * translucent.  1 still means opaque for both, exactly as in vanilla; the
 * Water Alpha row reaches 0.33 again after the same restore (menu.c). */
cvar_t	r_wateralpha = {"r_wateralpha", "0.33", CVAR_ARCHIVE};
cvar_t	r_brush_alpha = {"r_brush_alpha", "-1", CVAR_ARCHIVE};
cvar_t	r_model_alpha = {"r_model_alpha", "-1", CVAR_ARCHIVE};
cvar_t	r_fx_alpha = {"r_fx_alpha", "-1", CVAR_ARCHIVE};
cvar_t	gl_spritealpha = {"gl_spritealpha", "-1", CVAR_ARCHIVE};
cvar_t	r_force_liquid_transparency = {"r_force_liquid_transparency", "0", CVAR_ARCHIVE};
/* Lightmapped liquid surfaces.  Ironwail default and value set (CVAR_NONE, 1
 * = on).  A map only has lit water if it was compiled with it, so on a vanilla
 * Hexen II map this switch reaches nothing: Mod_SetDrawingFlags leaves every
 * liquid face SURF_DRAWTILED and the unlit path is the only one there is.
 * uhexen2-a5nn.2. */
cvar_t	r_litwater = {"r_litwater", "1", CVAR_NONE};
cvar_t	r_skyalpha = {"r_skyalpha", "0.67", CVAR_ARCHIVE};
cvar_t	r_dynamic = {"r_dynamic", "1", CVAR_ARCHIVE};
cvar_t	r_farclip = {"r_farclip", "4096", CVAR_ARCHIVE};
cvar_t	r_entdist = {"r_entdist", "0", CVAR_ARCHIVE};	/* entity draw distance (0=unlimited) */
cvar_t	r_viewmodel_fov = {"r_viewmodel_fov", "0", CVAR_ARCHIVE};
/* Distance, in units, to re-project a mod's in-view menu panel to.  0 = off,
 * which is vanilla behaviour and the default.  See R_MenuPanelOrigin. */
cvar_t	r_menupanel_dist = {"r_menupanel_dist", "24", CVAR_ARCHIVE};
/* How far above the view centre the panel sits, as a fraction of screen
 * height.  Held in screen terms rather than units so it stays put across fov,
 * aspect and resolution changes.  See R_MenuPanelOrigin. */
cvar_t	r_menupanel_lift = {"r_menupanel_lift", "0.1", CVAR_ARCHIVE};
cvar_t	r_lavaalpha = {"r_lavaalpha", "0", CVAR_ARCHIVE};
cvar_t	r_slimealpha = {"r_slimealpha", "0", CVAR_ARCHIVE};
cvar_t	r_telealpha = {"r_telealpha", "0", CVAR_ARCHIVE};
/* Catch-all turb alpha for custom mod liquid names not matched by the
 * water/ice/glass/lava/slime/tele branches in R_LiquidAlpha.  Default 1
 * (opaque) preserves the uhexen2-6697 fix for Arena.bsp double-layer
 * turbs.  Modders with translucent custom liquids that don't match the
 * substring heuristics can set this to 0.7 in autoexec. */
cvar_t	r_turbalpha = {"r_turbalpha", "1", CVAR_ARCHIVE};
/* Heal T-junctions between adjacent turb (water/lava/slime) surfaces at
 * map load.  Mappers commonly build a lava pool out of many small brushes;
 * each brush is subdivided independently, so adjacent surfaces don't share
 * a common vertex on every shared edge.  The per-vertex sin warp +
 * Z-ripple amplifies the gap at every T-junction into a visible crack.
 * Fix: walk all turb polys after subdivision, find vertices that lie
 * strictly inside another turb poly's edge, and insert them as Steiner
 * points so the warp math produces a continuous output across the seam.
 * uhexen2-9o7u. */
cvar_t	r_turbtjunc = {"r_turbtjunc", "1", CVAR_ARCHIVE};
/* Underwater caustics overlay on world surfaces when r_viewleaf is in
 * CONTENTS_WATER.  Cheap procedural sin-product pattern in the world
 * fragment shader, gated by u_caustics.x.  uhexen2-6bfm. */
cvar_t	r_caustics = {"r_caustics", "1", CVAR_ARCHIVE};
cvar_t	r_caustics_intensity = {"r_caustics_intensity", "0.35", CVAR_ARCHIVE};
cvar_t	r_novis = {"r_novis", "0", CVAR_NONE};
cvar_t	r_wholeframe = {"r_wholeframe", "1", CVAR_ARCHIVE};
cvar_t	r_lerpmodels = {"r_lerpmodels", "0", CVAR_ARCHIVE};	/* smooth model animation interpolation; off by default */
/* Off by default — vanilla Hexen II viewmodels have large pose-to-pose
 * deltas (idle vs attack are very different meshes), so interpolation
 * produces unnatural in-between shapes that read as a stuttery wobble.
 * High-quality mod weapons with denser pose sets benefit from lerp and
 * can opt in. */
cvar_t	r_lerp_viewmodel = {"r_lerp_viewmodel", "0", CVAR_ARCHIVE};
cvar_t	r_lerp_fixed = {"r_lerp_fixed", "0", CVAR_ARCHIVE};
cvar_t	r_lerp_muzzle = {"r_lerp_muzzle", "0", CVAR_ARCHIVE};
cvar_t	r_lerp_model_light = {"r_lerp_model_light", "0", CVAR_ARCHIVE};
cvar_t	r_lightprobes = {"r_lightprobes", "0", CVAR_ARCHIVE};
/* When 1 (default), world-model lerp uses a halved effective duration so
 * the blend completes by the midpoint of the inter-pose interval — the
 * eye then reads a crisp target pose for the remainder.  Matches the
 * viewmodel's existing behavior (gl_rmain.c R_AliasResolveLerp).
 *
 * Why default-on: at 60 Hz vsync (clean 3:1 ratio against 20 Hz physics)
 * with full-duration blends, the per-frame factor is 0.000 / 0.333 /
 * 0.667 / next-pose → the lerp NEVER reaches 1.0 and the model never
 * rests crisply on any keyframe (uhexen2-1bki).  Halving completes the
 * blend in 1.5 frames at 30 Hz, 3.0 at 60, 4.5 at 90, 6.0 at 120, 7.2
 * at 144 — pose lands at every refresh in the 30–144 Hz range.  Set
 * 0 for the legacy buttery full-duration blend.
 *
 * The ratios above were worked out at the old 20 Hz listen-server tick;
 * sv_physfps has been 72 Hz since 0.8.0-beta.r16.  The default holds
 * there for a reason that never depended on the ratio: a full-duration
 * blend reaches 1.0 only at the instant the next pose replaces it, so no
 * frame ever shows the keyframe at any refresh rate.  Simulated at 72 Hz
 * (a 0.1 s think lands every 8 ticks, 0.111 s) for refresh rates from 30
 * to 240 Hz: 0% of frames show the exact keyframe with full blends, 50%
 * with halved ones. */
cvar_t	r_lerp_complete = {"r_lerp_complete", "1", CVAR_ARCHIVE};
/* Comma-separated list of model names that bypass animation lerp — torches
 * and self-animating flames want discrete pose switching to keep the flame
 * shape; v_weapons rely on snap-back on attack frames.  Ironwail johnfitz. */
/* Comma-separated list of extra model names that cast a dynamic light, on top
 * of the engine's built-in group (the rflmtrch / castrch / rometrch / egtorch /
 * flame family in Mod_SetAliasModelExtraFlags).  Empty by default, so nothing
 * shipped changes.
 *
 * This exists because that built-in group is hardcoded in C and a mod cannot
 * join it.  Mathuzzz hit the wall from the other side (uhexen2-vdmz): his light
 * fixtures are assembled from several models rather than being one pimped
 * model, so a per-model spawnflag can never describe them -- "the spawnflag
 * shouldn't be model dependent... similarly to the nolerp group, we could have
 * this group of models that produce dynamic lights.  Vanilla game would have
 * the models mentioned above, but we modders could add our own."
 *
 * Deliberately additive rather than a replacement: the built-in list keeps
 * working untouched, and an entry here grants the same treatment the built-in
 * torch group gets, including its colour and TORCH_STYLE flicker.  A model that
 * already matches a built-in rule keeps that rule's own settings.
 *
 * Entries are whole model names matched case-insensitively, exactly like
 * r_nolerp_list -- "models/mylamp.mdl", not a prefix.  Read at model load, so
 * set it from the mod's autoexec.cfg; changing it mid-session takes effect on
 * the next map load.  gl_torch_dlight 0 still switches the whole group off.
 * uhexen2-vdmz */
cvar_t	r_dlight_model_list = {"r_dlight_model_list", "", CVAR_ARCHIVE};

/* Dynamic-light occlusion (GitHub #97).  0 is vanilla: every tier lit both
 * sides of a face's plane, so a light lit the far side of the wall it stood
 * against.  1 and above drop a light that is more than DLIGHT_PLANE_EPSILON
 * behind a face, on the CPU path (R_AddDynamicLights, R_MarkLights; brush
 * entities too, measured in their model space, #495) and the GPU one
 * (ClusteredDlight), and run the CPU path's visibility (r_dlightvis.c).  2 adds
 * the cube shadow maps on desktop with r_lightclusters 1 (gl_shadow.c), which
 * every other tier treats as 1.
 * Liquids are exempt: they are seen, and lit, from both sides.  The software renderer's copy is in r_soft_web.c.
 *
 * The default is 2 on desktop since P5: the maps measured 0.06 ms GPU a frame
 * redrawing two of them on the Tesla P4, and nothing for a cached one, inside
 * the 0.5 ms the plan allowed the retro presets.  The ES tier keeps 1, the
 * most it can do, so its menu and config say what it renders; the two web
 * builds agree on it (tools/test_soft_cvar_defaults.py).  0 is still vanilla
 * on every tier. */
#ifdef USE_GLES
cvar_t	r_dlight_occlusion = {"r_dlight_occlusion", "1", CVAR_ARCHIVE};
#else
cvar_t	r_dlight_occlusion = {"r_dlight_occlusion", "2", CVAR_ARCHIVE};
#endif

/* Evaluate the liquid warp per pixel in the fragment shader instead of per
 * vertex on the CPU (uhexen2-9o7u).  Default 0 = the legacy per-vertex path.
 *
 * The per-vertex warp samples the sine at gl_subdivide_size tile corners and
 * interpolates linearly, which is a poor reconstruction at any affordable tile
 * size -- 165% peak error at the shipped 64, still 93% at 24, and 24 already
 * costs ~4.9x the turb geometry (tools/warp_recon.py, tools/bsp_subdiv.py).
 * Per-pixel has no reconstruction error at all and makes gl_subdivide_size
 * irrelevant for turb surfaces.
 *
 * Default-off because this has been reverted twice on visual grounds
 * (uhexen2-tlsh, uhexen2-famb) and the band-limiting rewrite that answers both
 * reports has not yet been judged on real content by a human on real hardware.
 * Turn it on, look at sot/Arena's lava at a glancing angle, and compare. */
cvar_t	r_water_pixel_warp = {"r_water_pixel_warp", "0", CVAR_ARCHIVE};

cvar_t	r_nolerp_list = {"r_nolerp_list",
	/* uhexen2-43f8: comprehensive list of flame/torch/candle/fire
	 * variants across H2 + SoT + PoP + soc + later.  These models
	 * cycle through poses whose vertex topology doesn't match,
	 * so lerping between them produces extreme morphing ("big to
	 * small zoom", flicker on movement).  Matched case-insensitively
	 * via q_strcasecmp in nameInList. */
	/* flames — generic + numbered + color/exotic variants */
	"models/flame.mdl,"
	"models/flame1.mdl,"
	"models/flame2.mdl,"
	"models/flame3.mdl,"
	"models/flame4.mdl,"
	"models/flame5.mdl,"
	"models/flame6.mdl,"
	"models/flame7.mdl,"
	"models/flame7_red.mdl,"
	"models/flame7_violet.mdl,"
	"models/flame8.mdl,"
	"models/flame9.mdl,"
	"models/flame9_2.mdl,"
	"models/flame10.mdl,"
	"models/flame11.mdl,"
	"models/flame12.mdl,"
	"models/flame12a.mdl,"
	"models/flame12_violet.mdl,"
	"models/flame13.mdl,"
	"models/iceshot_flame7.mdl,"
	"models/blufire.mdl,"
	"models/blufire_2.mdl,"
	"models/blufire_3.mdl,"
	"models/newflame.mdl,"
	"models/newfire.mdl,"
	"models/newfire2.mdl,"
	"models/purplfire.mdl,"
	"models/fireball.mdl,"
	"models/fireball2.mdl,"
	"models/puzzle/fire.mdl,"
	/* torches */
	"models/torch.mdl,"
	"models/a_torch.mdl,"
	"models/rflmtrch.mdl,"
	"models/cflmtrch.mdl,"
	"models/castrch.mdl,"
	"models/rometrch.mdl,"
	"models/egtorch.mdl,"
	"models/eflmtrch.mdl,"
	"models/spiked_torch2.mdl,"
	/* candles */
	"models/candle.mdl,"
	"models/candle1.mdl,"
	"models/candle1b.mdl,"
	"models/candle1x.mdl,"
	"models/candle2.mdl,"
	"models/candle3.mdl,"
	"models/skullcandle.mdl,"
	"models/later/candle3fl.mdl,"
	"models/firepot.mdl,"
	"models/firepot2.mdl,"
	"models/lavaball.mdl,"
	"models/sm_expld.mdl,"
	/* flowing-liquid sheets — flipbook frames, not deforming meshes */
	"models/waterfall.mdl,"
	"models/waterfall_90.mdl,"
	"models/waterfallt.mdl",
	CVAR_NONE};

/* Per-model exclusion from r_shadows, Ironwail's r_noshadow_list.
 *
 * Upstream's default is six Quake paths (progs/flame*.mdl, progs/bolt*.mdl,
 * progs/laser.mdl) which match nothing in this tree, so the list below is
 * curated from data1's own progs.  Two kinds of model are in it, on one
 * principle: GL_DrawAliasShadow projects the mesh flat onto lightspot, the
 * floor height under the entity, so it only ever looks right for something
 * that is standing on that floor and is opaque.
 *
 *   Light sources -- flames, torches, candles, firepots.  A flame is the thing
 *   casting the light; giving it its own black silhouette on the floor beneath
 *   is backwards, and these are exactly the models r_nolerp_list already names
 *   for the related reason that they are flipbooks rather than meshes.
 *
 *   Airborne projectiles and spell effects.  These are metres above the floor
 *   with nothing under them, so the projection lands as a detached blob that
 *   slides around independently of the thing casting it.
 *
 * models/xhair.mdl is here because the crosshair is not in the world at all.
 *
 * Not exhaustive and not meant to be: mission-pack and mod projectiles are not
 * listed, and the way to add one is this cvar, which is why it exists.  Entries
 * are whole names matched case-insensitively by nameInList, and the flag is
 * applied by Mod_SetExtraFlags at load and on change. */
cvar_t	r_noshadow_list = {"r_noshadow_list",
	/* flames and fires */
	"models/flame.mdl,"
	"models/flame1.mdl,"
	"models/flame2.mdl,"
	"models/flaming.mdl,"
	"models/fireball.mdl,"
	"models/lavaball.mdl,"
	"models/purfir1.mdl,"
	"models/firepot.mdl,"
	"models/firepot2.mdl,"
	/* torches */
	"models/torch.mdl,"
	"models/a_torch.mdl,"
	"models/castrch.mdl,"
	"models/cflmtrch.mdl,"
	"models/eflmtrch.mdl,"
	"models/egtorch.mdl,"
	"models/mesotrch.mdl,"
	"models/mflmtrch.mdl,"
	"models/rflmtrch.mdl,"
	"models/rometrch.mdl,"
	/* candles */
	"models/candle.mdl,"
	"models/candle1.mdl,"
	"models/candle2.mdl,"
	"models/candle3.mdl,"
	"models/skullcandle.mdl,"
	/* airborne projectiles and spell effects */
	"models/ball.mdl,"
	"models/star.mdl,"
	"models/glowball.mdl,"
	"models/handfx.mdl,"
	"models/blast.mdl,"
	"models/balbolt.mdl,"
	"models/birdmisl.mdl,"
	"models/birdmsl2.mdl,"
	"models/bonefx.mdl,"
	"models/boneshot.mdl,"
	"models/boneshrd.mdl,"
	"models/drgnball.mdl,"
	"models/dthball.mdl,"
	"models/eidoball.mdl,"
	"models/fambeam.mdl,"
	"models/famshot.mdl,"
	"models/faspell.mdl,"
	"models/golemmis.mdl,"
	"models/iceshot1.mdl,"
	"models/iceshot2.mdl,"
	"models/meteor.mdl,"
	"models/mumshot.mdl,"
	"models/pestshot.mdl,"
	"models/skulshot.mdl,"
	"models/soulball.mdl,"
	"models/spit.mdl,"
	"models/vindsht1.mdl,"
	"models/vorpshot.mdl,"
	"models/vorpshk2.mdl,"
	"models/teleport.mdl,"
	"models/gemlight.mdl,"
	/* not in the world at all */
	"models/xhair.mdl",
	CVAR_NONE};
/* uhexen2-f807: replace the maintenance treadmill of r_nolerp_list with
 * a geometry heuristic — at load each alias model's pose-pair
 * displacements (world units) are divided by its bbox diagonal, and a
 * pair above the threshold is drawn snapped instead of blended (per
 * pair since GitHub #94; it used to turn the whole model off).  The static
 * list above remains an explicit override (curated entries always win).
 * Threshold tuning happens at runtime: load a map, toggle, observe.
 * Disable with r_lerp_autodetect 0 to fall back to list-only.  Threshold
 * 0.35 is conservative — flipbook frames have ratios near 1.0; combat
 * model walk/death anims sit well below 0.25. */
cvar_t	r_lerp_autodetect = {"r_lerp_autodetect", "1", CVAR_ARCHIVE};
cvar_t	r_lerp_autodetect_threshold = {"r_lerp_autodetect_threshold", "0.35", CVAR_NONE};
cvar_t	r_alphasort = {"r_alphasort", "1", CVAR_ARCHIVE};
cvar_t	r_showbboxes = {"r_showbboxes", "0", CVAR_NONE};
cvar_t	r_showbboxes_think = {"r_showbboxes_think", "0", CVAR_NONE};	/* >0 = thinkers only, <0 = non-thinkers only (Ironwail parity) */
cvar_t	r_showbboxes_health = {"r_showbboxes_health", "0", CVAR_NONE};	/* >0 = health>0 only, <0 = health<=0 only (Ironwail parity) */
cvar_t	r_showbboxes_targets = {"r_showbboxes_targets", "0", CVAR_NONE};	/* 1 = highlight target/targetname matches of the focused entity (Ironwail parity) */
cvar_t	r_showbboxes_links = {"r_showbboxes_links", "0", CVAR_NONE};	/* 1 = draw line segments from the focused edict's entity-typed QC fields to their targets, and from edicts referencing the focused one back to it (uhexen2-4ej9) */
/* r_showfields -- Ironwail (Quake/gl_rmain.c:108).  Live field inspector for
 * the entity under the crosshair.  Shares R_ShowBoundingBoxes' focus pick, so
 * it works with r_showbboxes off; the overlay itself is 2D and is drawn from
 * SCR_DrawShowFields.  r_showfields_align: 0 = at the entity, 1 = bottom-right. */
cvar_t	r_showfields = {"r_showfields", "0", CVAR_NONE};
cvar_t	r_showskel = {"r_showskel", "0", CVAR_NONE};
cvar_t	r_showtris = {"r_showtris", "0", CVAR_NONE};
cvar_t	r_showfields_align = {"r_showfields_align", "1", CVAR_ARCHIVE};
/* Edict index the crosshair is on, republished every frame by
 * R_ShowBoundingBoxes for SCR_DrawShowFields.  0 = nothing focused. */
int	r_showfields_edict = 0;
cvar_t	r_pointfile_depthtest = {"r_pointfile_depthtest", "1", CVAR_NONE};	/* 0 = draw the `pointfile` leak arrows through world geometry (uhexen2-nwx1) */
cvar_t	r_clearcolor = {"r_clearcolor", "0", CVAR_ARCHIVE};
cvar_t	r_external_textures = {"r_external_textures", "1", CVAR_ARCHIVE};	/* HD replacement textures; uhexen2-dbnh, renamed uhexen2-yz1b */
cvar_t	r_texture_streaming = {"r_texture_streaming", "0", CVAR_ARCHIVE};
cvar_t	r_texture_external  = {"r_texture_external", "1", CVAR_NONE};		/* deprecated; uhexen2-yz1b */

/* uhexen2-yz1b: r_texture_external was a DEAD cvar defaulting to 0 -- it gated
 * only the Quake II .wal loader, which h2config.h #undefs -- and it was
 * CVAR_ARCHIVE, so every config.cfg written before 4b47643cf (2026-08-23)
 * saved a meaningless "0".  That commit raised the default to 1 and gave the
 * cvar teeth in the same change, turning all those stale zeroes into a silent
 * "disable every replacement texture in this gamedir".
 *
 * Renaming is the only remedy that is not a heuristic: an archived value cannot
 * be told apart from a deliberate one, so the new name simply does not inherit
 * it.  The old name stays registered so an old config does not spew "Unknown
 * command", but it is CVAR_NONE -- never written back -- so the stale line
 * disappears from config.cfg the first time it is rewritten, and it gates
 * nothing.  The callback is the point: it says the old setting was dropped. */
void R_TextureExternal_Deprecated (cvar_t *var)
{
	Con_Printf ("r_texture_external is deprecated and no longer does anything.\n");
	Con_Printf ("  Use r_external_textures (currently %d) instead.\n",
		    r_external_textures.integer);
	if (!var->integer)
		Con_Printf ("  Your old value of 0 was IGNORED; replacement textures stay on.\n");
}

cvar_t	r_texture_external_hud = {"r_texture_external_hud", "0", CVAR_ARCHIVE};

/* Material sidecars can also accompany the embedded diffuse. The switch
 * gates lookup at load time and shading live; _orm replaces _gloss. */
cvar_t	r_materialmaps = {"r_materialmaps", "1", CVAR_ARCHIVE};
cvar_t	r_normalmap_intensity = {"r_normalmap_intensity", "1", CVAR_ARCHIVE};
cvar_t	r_gloss_intensity = {"r_gloss_intensity", "1", CVAR_ARCHIVE};
cvar_t	r_gloss_exponent = {"r_gloss_exponent", "16", CVAR_ARCHIVE};

cvar_t	gl_clear = {"gl_clear", "1", CVAR_NONE};
cvar_t	gl_cull = {"gl_cull", "1", CVAR_NONE};
cvar_t	gl_zfix = {"gl_zfix", "1", CVAR_ARCHIVE};
cvar_t	gl_smoothmodels = {"gl_smoothmodels", "1", CVAR_NONE};
cvar_t	gl_polyblend = {"gl_polyblend", "1", CVAR_NONE};
cvar_t	gl_cshiftpercent = {"gl_cshiftpercent", "100", CVAR_ARCHIVE};	/* global polyblend intensity 0-100 */
cvar_t	gl_flashblend = {"gl_flashblend", "0", CVAR_ARCHIVE};
cvar_t	gl_playermip = {"gl_playermip", "0", CVAR_NONE};
cvar_t	gl_nocolors = {"gl_nocolors", "0", CVAR_NONE};
cvar_t	gl_keeptjunctions = {"gl_keeptjunctions", "1", CVAR_ARCHIVE};
cvar_t	gl_reporttjunctions = {"gl_reporttjunctions", "0", CVAR_NONE};
/* Z ripple on liquid surfaces, in units of gl_waterwarp_amount.  Downward
 * only: the surface dips up to gl_waterripple * gl_waterwarp_amount below its
 * plane and never rises above it, so a rim against a sloped floor sinks into
 * the floor instead of lifting off it.  R_WaterRipple, GitHub #312. */
cvar_t	gl_waterripple = {"gl_waterripple", "2", CVAR_ARCHIVE};
/* Surface warp on liquids -- the texcoord turb in EmitWaterPolys, the Z
 * ripple beside it, and the underwater wall wobble in DrawGLWaterPoly.
 * Vanilla is 1/1; the defaults here run it at half rate and half throw
 * because the stock warp reads as seasick on a modern framerate and a
 * large liquid surface.  Not to be confused with r_waterwarp, which is the
 * fullscreen distortion applied while the camera is submerged. */
/* Tile size GL_SubdivideSurface cuts liquid surfaces into, and therefore how
 * often the per-vertex warp in EmitWaterPolys is sampled.  Takes effect on the
 * next map load, since the subdivision happens there.  See R_SubdivideSize in
 * gl_warp.c for why 64 is short of Nyquist.  uhexen2-9o7u. */
cvar_t	gl_subdivide_size = {"gl_subdivide_size", "64", CVAR_ARCHIVE};
cvar_t	gl_waterwarp_speed = {"gl_waterwarp_speed", "0.5", CVAR_ARCHIVE};
cvar_t	gl_waterwarp_amount = {"gl_waterwarp_amount", "0.5", CVAR_ARCHIVE};
cvar_t	gl_particles = {"gl_particles", "1", CVAR_ARCHIVE};	// 0=square, 1=round (default)
cvar_t	gl_fullbrights = {"gl_fullbrights", "1", CVAR_ARCHIVE};	// fullbright pixel overlay on models
/* gl_overbright_models: Ironwail semantics — 1 lets alias model lighting
 * use its full natural range (overbright), 0 clamps it to the legacy
 * Hexen II vanilla cap of 192.  Default 1 to match gl_overbright on the
 * world.  (Polarity flipped from upstream uHexen2 in uhexen2-f29y.)
 *
 * 2 additionally doubles the light that reaches the shader, so models span
 * the same range the world does.  Removing the clamp (1) only lets model
 * lighting reach its natural ceiling, which is lower than the world's:
 * lightcolor tops out at 255 and is normalized by 200, so a fully lit model
 * texel maxes at 1.275, while a world surface under gl_overbright is
 * texture * lightmap * 2 and reaches 2.0 before the framebuffer clips it.
 * A bright skin on a brightly lit model therefore cannot go white the way
 * the wall behind it does.  Setting 2 closes that gap.  uhexen2-enbw.
 *
 * Left off by default: it is a look change on every model in the game, and
 * 1 is what the tester has been running.  Meant to be paired with
 * gl_overbright 1 (the default) — with the world's doubling off, 2 makes
 * models brighter than their surroundings rather than equal to them. */
cvar_t	gl_overbright_models = {"gl_overbright_models", "1", CVAR_ARCHIVE};
cvar_t	gl_overbright = {"gl_overbright", "1", CVAR_ARCHIVE};	// world/brush lightmap overbright (Ironwail-style: build at >>(7+gl_overbright), shader multiplies by 1<<gl_overbright)
/* r_lightmap_bicubic: shader-side B-spline bicubic filter for the lightmap
 * atlas sample.  0 = hardware bilinear (default), 1 = 4-tap weighted-bilinear
 * bicubic (Sigg/Hadwiger).  Smooths the 16-luxel lightmap grid on big flat
 * walls — most visible at low render scales.  Cost is ~3 extra texture
 * fetches per world-fragment, gated by a uniform-static branch so the
 * bilinear path is unaffected.  uhexen2-b2f0. */
cvar_t	r_lightmap_bicubic = {"r_lightmap_bicubic", "0", CVAR_ARCHIVE};
cvar_t	gl_fxaa = {"gl_fxaa", "0", CVAR_ARCHIVE};		// FXAA post-process anti-aliasing
cvar_t	gl_lmatlas = {"gl_lmatlas", "1", CVAR_ARCHIVE};	// lightmap atlas (0 to disable)
/* Animate lightstyles on the GPU instead of rebuilding and re-uploading the
 * lightmaps (GitHub #439, Ironwail parity).  Takes effect where clustered
 * lighting shades the world and the atlas is on; elsewhere the CPU path
 * stays.  0 forces the CPU path everywhere. */
cvar_t	r_gpulightstyles = {"r_gpulightstyles", "1", CVAR_ARCHIVE};
cvar_t	gl_glows = {"gl_glows", "1", CVAR_ARCHIVE};
cvar_t	gl_other_glows = {"gl_other_glows", "1", CVAR_ARCHIVE};
cvar_t	gl_missile_glows = {"gl_missile_glows", "1", CVAR_ARCHIVE};
cvar_t	gl_torch_dlight = {"gl_torch_dlight", "1", CVAR_ARCHIVE};
cvar_t	gl_glow_intensity = {"gl_glow_intensity", "1", CVAR_ARCHIVE};
cvar_t	gl_flashintensity = {"gl_flashintensity", "1", CVAR_ARCHIVE};

cvar_t	gl_coloredlight = {"gl_coloredlight", "1", CVAR_ARCHIVE};
cvar_t	gl_extra_dynamic_lights = {"gl_extra_dynamic_lights", "1", CVAR_NONE};

/*
=================
R_LerpEntity

Computes interpolated origin/angles for render-time smoothing.
Called before drawing each entity. Detects when the entity's
physics origin changes (server tick) and blends between the
previous and current positions using cl.lerpfrac.
=================
*/
void R_LerpEntity (entity_t *e, vec3_t out_origin, vec3_t out_angles)
{
	// entities are now interpolated by CL_RelinkEntities via CL_LerpPoint
	// (which runs every render frame). Just pass through the current values.
	VectorCopy (e->origin, out_origin);
	VectorCopy (e->angles, out_angles);
}

//=============================================================================


/*
=================
R_CullBox

Returns true if the box is completely outside the frustom
=================
*/
qboolean R_CullBox (vec3_t mins, vec3_t maxs)
{
	int		i;

	for (i = 0; i < 4; i++)
	{
		if (BoxOnPlaneSide (mins, maxs, &frustum[i]) == 2)
			return true;
	}
	return false;
}


/*
=================
R_RotateForEntity
=================
*/
void R_RotateForEntity (entity_t *e)
{
	GL_Translatef (e->origin[0], e->origin[1], e->origin[2]);
	GL_Rotatef (e->angles[1], 0, 0, 1);
	GL_Rotatef (-e->angles[0], 0, 1, 0);
	GL_Rotatef (-e->angles[2], 1, 0, 0);
}

/* How far out we still consider a panel to be "in your face" and therefore a
 * candidate.  Shadows of Chaos's Menu_Project tops out at 25.5 units, so this
 * covers its whole range with room to spare and still excludes ordinary world
 * geometry.  uhexen2-461l */
#define MENUPANEL_MAXDIST	32.0f

/*
=================
R_MenuPanelOrigin

Shadows of Chaos builds its pop-up menus as world geometry parked directly in
front of the eye: Menu_Project puts a flat, fullbright billboard at
eye + v_forward * (25.5 - 0.15 * fov), which is exactly 12.0 units at the
default fov.  menuoptn.mdl is 128 units wide natively and 32 after its 0.25
entity scale, so at 12 units it subtends 110% of the viewport on both axes and
the menu clips its own text off both margins.

All four terms are measured rather than inferred -- r_aliasinfo reports
scale=25, native 128x80, dist=12.1, fwd=12.0 right=0.0 -- and none of them
differ from what r6303 computes: the entity-scale decode, the alias bbox pad,
the fov cvar and the fov_adapt default are byte-identical between the trees.
Nothing in the projection is wrong; the engine draws precisely what the mod
asks for.  uhexen2-461l

The mod cannot be edited from here, so this re-projects such a panel further
along the same view ray.  The direction from the eye is preserved exactly, so
the panel stays centred where the mod put it and only its apparent size
changes -- at r_menupanel_dist 24 a 32-unit panel drops from 110% of the view
to about 55%, which is the framing SoC's other menus already have.

The signature is deliberately narrow, because this must not touch ordinary
entities that happen to be near the camera: a flat (zero-depth) fullbright
alias model, within arm's reach, dead ahead.  A monster in your face fails
both the flatness and the fullbright test; an item underfoot fails the on-axis
test; and the panel is never pulled closer than the mod placed it.
=================
*/
qboolean R_IsMenuPanel (entity_t *e)
{
	vec3_t	d;
	float	dist, fwd, side, up, depth;

	if (r_menupanel_dist.value <= 0)
		return false;
	if (!e->model || e->model->type != mod_alias)
		return false;
	if ((e->drawflags & MLS_MASKIN) != MLS_FULLBRIGHT)
		return false;

	/* Flat billboard?  Both alias loaders pad mod->mins/maxs by 10 a side
	 * (gl_model.c), so a zero-thickness model reads as exactly 20 deep. */
	depth = (e->model->maxs[0] - e->model->mins[0]) - 20.0f;
	if (depth > 1.0f)
		return false;

	VectorSubtract(e->origin, r_refdef.vieworg, d);
	dist = VectorLength(d);
	if (dist < 0.01f || dist > MENUPANEL_MAXDIST)
		return false;
	if (r_menupanel_dist.value <= dist)
		return false;		/* never pull a panel closer in */

	fwd  = DotProduct(d, vpn);
	side = DotProduct(d, vright);
	up   = DotProduct(d, vup);
	if (fwd <= 0.0f)
		return false;
	if (fabs(side) > 0.5f*fwd || fabs(up) > 0.5f*fwd)
		return false;		/* not dead ahead: not a menu panel */

	return true;
}

/*
=================
R_MenuPanelOrigin

The re-projected origin for a panel R_IsMenuPanel() accepted: pinned to this
frame's view axis, dead centre, at r_menupanel_dist units.

Pinned rather than merely pushed along the mod's own direction, because that
direction is what makes the panel swim.  The mod recomputes the panel once per
server tick from the server-side player origin and angles, while the frame in
front of you is drawn from the client's interpolated, bob-affected vieworg and
the mouse angles of this instant.  Carrying the mod's direction into the
render carries that mismatch with it, so the panel lags every turn and rides
the walk bob.

The measurement says as much: the eye vector read fwd=12.0 right=0.0 up=2.0.
The exact 12.0 and the exact 0.0 are the mod placing the panel precisely along
its own forward with no lateral offset, so the 2.0 of "up" is not an intended
offset -- it is the view bob at the instant of that dump, which is exactly the
vertical drift being complained about.

Consequence worth knowing: the panel now sits centred on the view axis, about
9.5 degrees lower than the direction-preserving version did, since that
version carried the bob offset as a permanent tilt.
=================
*/
static qboolean R_MenuPanelOrigin (entity_t *e, vec3_t out)
{
	float	lift;

	if (!R_IsMenuPanel(e))
		return false;

	VectorMA(r_refdef.vieworg, r_menupanel_dist.value, vpn, out);

	/* Dead centre reads low, because a menu wants to sit above the weapon
	 * rather than behind it.  r_menupanel_lift is a fraction of SCREEN
	 * height, converted here to the world offset that subtends it at this
	 * distance: a point h units up at distance d covers h/(d*tan(fov_y/2))
	 * of half the screen, so a lift of f full-heights needs
	 * h = 2*d*tan(fov_y/2)*f.  Expressed this way it holds still across fov,
	 * aspect and resolution instead of drifting with them.
	 *
	 * Offset along vup rather than world Z so it stays a constant screen
	 * position when the player looks up or down; the panel is pinned to the
	 * view axis, and this keeps it pinned. */
	if (r_menupanel_lift.value != 0.0f)
	{
		lift = 2.0f * r_menupanel_dist.value
		     * (float)tan(r_refdef.fov_y * M_PI / 360.0)
		     * r_menupanel_lift.value;
		VectorMA(out, lift, vup, out);
	}
	return true;
}

/*
=================
R_RotateForEntity2

Same as R_RotateForEntity(), but checks for
EF_ROTATE and modifies yaw appropriately.
=================
*/
static void R_RotateForEntity2 (entity_t *e)
{
	float	forward, yaw, pitch;
	vec3_t			angles;
	vec3_t			panel;
	qboolean		ismenu;

	ismenu = R_MenuPanelOrigin(e, panel);

	if (ismenu)
		GL_Translatef(panel[0], panel[1], panel[2]);
	else
		GL_Translatef(e->origin[0], e->origin[1], e->origin[2]);

	/* Orientation is deliberately left to the mod.  Forcing the panel's +X
	 * toward the viewer -- the EF_FACE_VIEW treatment -- assumes the model is
	 * authored front-on along +X, and menuoptn.mdl is not EF_FACE_VIEW: the
	 * mod orients it explicitly with e->angles, so its front need not be +X
	 * at all.  Overriding it turned a zero-thickness billboard edge-on or
	 * backfacing, i.e. invisible.  Position is pinned, orientation is not.
	 * uhexen2-461l */
	if (e->model->flags & EF_FACE_VIEW)
	{
		VectorSubtract(e->origin,r_origin,angles);
		VectorSubtract(r_origin,e->origin,angles);
		VectorNormalize(angles);

		if (angles[1] == 0 && angles[0] == 0)
		{
			yaw = 0;
			if (angles[2] > 0)
				pitch = 90;
			else
				pitch = 270;
		}
		else
		{
			yaw = (int) (atan2(angles[1], angles[0]) * 180 / M_PI);
			if (yaw < 0)
				yaw += 360;

			forward = sqrt (angles[0]*angles[0] + angles[1]*angles[1]);
			pitch = (int) (atan2(angles[2], forward) * 180 / M_PI);
			if (pitch < 0)
				pitch += 360;
		}

		angles[0] = pitch;
		angles[1] = yaw;
		angles[2] = 0;

		GL_Rotatef (-angles[0], 0, 1, 0);
		GL_Rotatef (angles[1], 0, 0, 1);
		GL_Rotatef (-e->angles[2], 1, 0, 0);
	}
	else
	{
		if ((e->model->flags & EF_ROTATE) ||
		    (R_GetPimpFlags(e, NULL) & EF_SPIN))
		{
			GL_Rotatef (anglemod((e->origin[0] + e->origin[1])*0.8
								+ (108*cl.time)),
						    0, 0, 1);
		}
		else
		{
			GL_Rotatef (e->angles[1], 0, 0, 1);
		}

		GL_Rotatef (-e->angles[0], 0, 1, 0);
		GL_Rotatef (-e->angles[2], 1, 0, 0);
	}
}

/*
=============================================================

SPRITE MODELS

=============================================================
*/

/*
================
R_GetSpriteFrame
================
*/
static mspriteframe_t *R_GetSpriteFrame (entity_t *e)
{
	msprite_t	*psprite;
	mspritegroup_t	*pspritegroup;
	mspriteframe_t	*pspriteframe;
	int			i, numframes, frame;
	float		*pintervals, fullinterval, targettime, time;

	psprite = (msprite_t *) e->model->cache.data;
	frame = e->frame;

	/* A sprite reporting no frames cannot be clamped into range: frame 0 does
	 * not exist either, so the code below would read psprite->frames[0] past
	 * the end of the array and then chase frameptr into whatever it found.
	 * That is an out-of-bounds read followed by a wild pointer dereference --
	 * the same shape as uhexen2-5krx, where an alias mesh with numposes 0 was
	 * clamped to pose 0 and indexed an empty SSBO.
	 *
	 * Observed on sot/models/waterfalls.spr, which logs "no such frame 0" --
	 * and "frame 0 does not exist" can only mean numframes is 0.  Note the
	 * FILE is fine: it is IDSP version 1 (matching SPRITE_VERSION) with
	 * numframes 8, and Mod_LoadSpriteModel Sys_Errors on a version mismatch
	 * rather than loading an empty sprite.  So a zero here means the
	 * msprite_t we are looking at is not the loaded one -- a stale or flushed
	 * model cache entry still referenced by a live entity.  That root cause is
	 * uhexen2-iwdt; this guard only stops it being undefined behaviour.
	 * uhexen2-hv68 */
	if (psprite->numframes <= 0)
	{
		Con_DPrintf ("%s: %s has no frames, not drawing\n", __thisfunc__, e->model->name);
		return NULL;
	}

	if ((frame >= psprite->numframes) || (frame < 0))
	{
		Con_DPrintf ("%s: no such frame %d for %s\n", __thisfunc__, frame, e->model->name);
		frame = 0;
	}

	if (psprite->frames[frame].type == SPR_SINGLE)
	{
		pspriteframe = psprite->frames[frame].frameptr;
	}
	else
	{
		pspritegroup = (mspritegroup_t *)psprite->frames[frame].frameptr;
		pintervals = pspritegroup->intervals;
		numframes = pspritegroup->numframes;
		fullinterval = pintervals[numframes-1];

		time = cl.time + e->syncbase;

	// when loading in Mod_LoadSpriteGroup, we guaranteed all interval values
	// are positive, so we don't have to worry about division by 0
		targettime = time - ((int)(time / fullinterval)) * fullinterval;

		for (i = 0; i < (numframes-1); i++)
		{
			if (pintervals[i] > targettime)
				break;
		}

		pspriteframe = pspritegroup->frames[i];
	}

	return pspriteframe;
}


/*
=================
R_DrawSpriteModel

=================
*/
typedef struct
{
	vec3_t		vup, vright, vpn;	// in worldspace
} spritedesc_t;

/*
=================
R_SoftParticleParams

Coefficients that turn a window-space depth into a positive view-space
distance, as z = zb / (za - d).  Returns false when the soft-particle fade
should not run at all this draw (uhexen2-mf9u).

Derivation: for any perspective projection, z_clip = P22*z_eye + P23 and
w_clip = -z_eye, so the post-divide depth is an affine function of 1/z_eye.
Inverting it gives the two constants below.  The [-1,1] and [0,1] clip
conventions differ only in how z_ndc maps to the depth range, and
glDepthRange is folded in on top, so one expression covers reversed-Z,
forward-Z, and the mirror pass's split ranges without the shader needing to
know which is in play.
=================
*/
static qboolean R_SoftParticleParams (float *inv_dist, float *za, float *zb)
{
	float	proj[16], a, b, range;
	float	dist = r_softparticles_scale.value;

	if (!r_softparticles.integer || !GL_SoftDepth_GetTex())
		return false;
	if (dist < 1.0f)
		return false;

	GL_GetProjection (proj);
	/* Column-major: proj[10] is P22, proj[14] is P23, proj[11] is P32 = -1.
	 * A zero P32 means an orthographic matrix is current, which has no
	 * 1/z relationship to invert. */
	if (proj[11] == 0.0f || proj[14] == 0.0f)
		return false;

	if (gl_clipcontrol_able)
	{
		/* [0,1] clip space: d = z_ndc directly. */
		a = -proj[10];
		b = -proj[14];
	}
	else
	{
		/* [-1,1] clip space: d = 0.5*z_ndc + 0.5. */
		a = 0.5f - 0.5f * proj[10];
		b = -0.5f * proj[14];
	}

	/* Fold glDepthRange in so the shader can feed raw gl_FragCoord.z. */
	range = gldepthmax - gldepthmin;
	if (range == 0.0f)
		return false;
	*za = a * range + gldepthmin;
	*zb = b * range;
	*inv_dist = 1.0f / dist;
	return true;
}

/*
=================
R_SpriteAxes

The frame R_DrawSpriteModel draws and the billboard axes it draws it on, or
NULL where it draws nothing (no frames, or a view too close to the sprite's
own up axis).  Factored out so r_showtris outlines the same quad (GitHub #81).
=================
*/
static mspriteframe_t *R_SpriteAxes (entity_t *e, spritedesc_t *desc)
{
	mspriteframe_t	*frame;
	msprite_t	*psprite;
	vec3_t		tvec;
	float		dot, angle, sr, cr;
	int		i;

	frame = R_GetSpriteFrame (e);
	if (!frame)
		return NULL;	/* sprite carries no frames; uhexen2-hv68 */
	psprite = (msprite_t *) e->model->cache.data;

	if (psprite->type == SPR_FACING_UPRIGHT)
	{
	// generate the sprite's axes, with vup straight up in worldspace, and
	// desc->vright perpendicular to modelorg.
	// This will not work if the view direction is very close to straight up or
	// down, because the cross product will be between two nearly parallel
	// vectors and starts to approach an undefined state, so we don't draw if
	// the two vectors are less than 1 degree apart
		/* From the sprite to the eye, computed here.  This read the global
		 * modelorg, which only R_DrawAliasModel and the brush path set: a
		 * facing-upright sprite turned to face wherever the last model drawn
		 * before it stood.  No retail sprite is SPR_FACING_UPRIGHT, so only
		 * mod sprites ever showed it.  GitHub #81 review. */
		VectorSubtract (e->origin, r_origin, tvec);
		VectorNormalize (tvec);
		dot = tvec[2];	// same as DotProduct (tvec, desc->vup)
				// because desc->vup is 0, 0, 1

		if ((dot > 0.999848) || (dot < -0.999848))	// cos(1 degree) = 0.999848
			return NULL;

		desc->vup[0] = 0;
		desc->vup[1] = 0;
		desc->vup[2] = 1;
		desc->vright[0] = tvec[1];
								// CrossProduct (desc->vup, -modelorg,
		desc->vright[1] = -tvec[0];
								//		 desc->vright)
		desc->vright[2] = 0;
		VectorNormalize (desc->vright);
		desc->vpn[0] = -desc->vright[1];
		desc->vpn[1] = desc->vright[0];
		desc->vpn[2] = 0;
					// CrossProduct (desc->vright, desc->vup,
					//		 desc->vpn)
	}
	else if (psprite->type == SPR_VP_PARALLEL)
	{
	// generate the sprite's axes, completely parallel to the viewplane. There
	// are no problem situations, because the sprite is always in the same
	// position relative to the viewer
		for (i = 0; i < 3; i++)
		{
			desc->vup[i] = vup[i];
			desc->vright[i] = vright[i];
			desc->vpn[i] = vpn[i];
		}
	}
	else if (psprite->type == SPR_VP_PARALLEL_UPRIGHT)
	{
	// generate the sprite's axes, with vup straight up in worldspace, and
	// desc->vright parallel to the viewplane.
	// This will not work if the view direction is very close to straight up or
	// down, because the cross product will be between two nearly parallel
	// vectors and starts to approach an undefined state, so we don't draw if
	// the two vectors are less than 1 degree apart
		dot = vpn[2];	// same as DotProduct (vpn, desc->vup)
				// because desc->vup is 0, 0, 1

		if ((dot > 0.999848) || (dot < -0.999848))	// cos(1 degree) = 0.999848
			return NULL;

		desc->vup[0] = 0;
		desc->vup[1] = 0;
		desc->vup[2] = 1;
		desc->vright[0] = vpn[1];
							// CrossProduct (desc->vup, vpn,
		desc->vright[1] = -vpn[0];	//		 desc->vright)
		desc->vright[2] = 0;
		VectorNormalize (desc->vright);
		desc->vpn[0] = -desc->vright[1];
		desc->vpn[1] = desc->vright[0];
		desc->vpn[2] = 0;
					// CrossProduct (desc->vright, desc->vup,
					//		 desc->vpn)
	}
	else if (psprite->type == SPR_ORIENTED)
	{
	// generate the sprite's axes, according to the sprite's world orientation
		AngleVectors (e->angles, desc->vpn, desc->vright, desc->vup);
	}
	else if (psprite->type == SPR_VP_PARALLEL_ORIENTED)
	{
	// generate the sprite's axes, parallel to the viewplane, but rotated in
	// that plane around the center according to the sprite entity's roll
	// angle. So vpn stays the same, but vright and vup rotate
		angle = e->angles[ROLL] * (M_PI*2 / 360);
		sr = sin(angle);
		cr = cos(angle);

		for (i = 0; i < 3; i++)
		{
			desc->vpn[i] = vpn[i];
			desc->vright[i] = vright[i] * cr + vup[i] * sr;
			desc->vup[i] = vright[i] * -sr + vup[i] * cr;
		}
	}
	else
	{
		Sys_Error ("%s: Bad sprite type %d", "R_DrawSpriteModel", psprite->type);
	}

	return frame;
}

/* jsHexen2 blends even unflagged sprites, using the indexed texture's
 * alpha (normally GL_REPLACE, not another multiplication by r_fx_alpha).
 * Apply the byte at draw time instead: tex.a still masks both hole indices,
 * and a slider change needs neither a reload nor a second texture. */
static float R_SpriteAlpha (const entity_t *e, const mspriteframe_t *frame)
{
	qboolean translucent = (e->drawflags & DRF_TRANSLUCENT) || (e->model->flags & EF_TRANSPARENT);

	if (e->alpha != ENTALPHA_DEFAULT)
		return ENTALPHA_DECODE(e->alpha);
	if (translucent && r_fx_alpha.value >= 0)
		return R_TranslucentAlpha(r_fx_alpha.value);
	if (frame->indexed && gl_spritealpha.value >= 0)
	{
		/* jsHexen2's separate transparent-frame uploader uses a fixed byte. */
		if (e->model->flags & EF_TRANSPARENT)
			return 127.0f / 255.0f;
		return gl_spritealpha.value >= 255 ? 1.0f : (int)gl_spritealpha.value / 255.0f;
	}
	return translucent ? R_TranslucentAlpha(r_fx_alpha.value) : 1.0f;
}

static void R_DrawSpriteModel (entity_t *e)
{
	vec3_t		point;
	mspriteframe_t	*frame;
	spritedesc_t	r_spritedesc;
	float		soft_inv = 0.0f, soft_za = 0.0f, soft_zb = 0.0f;
	qboolean	soft_active;
	float		sprite_alpha;

	frame = R_SpriteAxes (e, &r_spritedesc);
	if (!frame)
		return;
	if (frame->pending_frame >= 0)
	{
		int i;

		if (e->alpha == ENTALPHA_ZERO ||
		    (e->alpha == ENTALPHA_DEFAULT && r_fx_alpha.value == 0 &&
		     ((e->drawflags & DRF_TRANSLUCENT) || (e->model->flags & EF_TRANSPARENT))))
			return;

		/* Sprites reach this pass without a frustum test. Test the actual
		 * billboard (its origin need not be centered) before touching art. */
		for (i = 0; i < 4; i++)
		{
			float up = DotProduct (r_spritedesc.vup, frustum[i].normal);
			float right = DotProduct (r_spritedesc.vright, frustum[i].normal);
			if (DotProduct (e->origin, frustum[i].normal)
			    + up * (up < 0 ? frame->down : frame->up)
			    + right * (right < 0 ? frame->left : frame->right) < frustum[i].dist)
				return;
		}
		Mod_EnsureSpriteFrame (e->model->name, frame);
	}
	sprite_alpha = R_SpriteAlpha (e, frame);
	if (sprite_alpha <= 0.0f)
		return;

	soft_active = R_SoftParticleParams (&soft_inv, &soft_za, &soft_zb);

	/* translucency handling.  Inside an OIT pass the FBO has two
	 * blend-enabled MRT attachments configured by OIT_BeginTranslucency
	 * (accum + revealage).  Disabling GL_BLEND there would clobber both
	 * attachments with REPLACE writes — so opaque sprites must still
	 * keep blend on and just contribute α=1.0 through the OIT formula.
	 *
	 * A soft-particle sprite also needs blend on even when it is nominally
	 * opaque: the fade lands in fragColor.a, and with blending off that
	 * alpha reaches the framebuffer without ever modulating anything.
	 * uhexen2-mf9u. */
	if ((e->drawflags & DRF_TRANSLUCENT) || (e->model->flags & EF_TRANSPARENT) ||
	    sprite_alpha < 1.0f || soft_active || (frame->indexed && gl_spritealpha.value >= 0))
	{
		R_SetBlend (true);
		if (!OIT_InPass())
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}
	else if (!OIT_InPass())
	{
		R_SetBlend (false);
	}

	if (soft_active)
	{
		R_BindTextureSlot (1, GL_SoftDepth_GetTex ());
		GL_SetSoftParticles (soft_inv, soft_za, soft_zb);
	}

	R_BindTextureSlot (0, frame->gl_texturenum);

	R_TexSetWrap(GL_TEXTURE_2D, frame->gl_texturenum, GL_CLAMP_TO_EDGE);

	GL_ImmBegin ();

	{
		GL_ImmColor4f (1.0f, 1.0f, 1.0f, sprite_alpha);
		/* uhexen2-khsa r13 fixup: sprites always need fragColor.a = color.a
		 * (the per-vertex sprite_alpha drives the blend stage's src.a).
		 * Without this, R_DrawAliasModel's restore-to-1.0 from a prior
		 * draw leaks through to this immediate-mode batch and turns
		 * translucent sprites (tele shimmer, smoke, splash) opaque. */
		GL_SetForceOpaqueAlpha (0.0f);
		if (frame->indexed && gl_spritealpha.value >= 0)
			GL_SetAlphaThreshold (0.01f * sprite_alpha);
	}

	GL_ImmTexCoord2f (0, 1);
	VectorMA (e->origin, frame->down, r_spritedesc.vup, point);
	VectorMA (point, frame->left, r_spritedesc.vright, point);
	GL_ImmVertex3f (point[0], point[1], point[2]);

	GL_ImmTexCoord2f (0, 0);
	VectorMA (e->origin, frame->up, r_spritedesc.vup, point);
	VectorMA (point, frame->left, r_spritedesc.vright, point);
	GL_ImmVertex3f (point[0], point[1], point[2]);

	GL_ImmTexCoord2f (1, 0);
	VectorMA (e->origin, frame->up, r_spritedesc.vup, point);
	VectorMA (point, frame->right, r_spritedesc.vright, point);
	GL_ImmVertex3f (point[0], point[1], point[2]);

	GL_ImmTexCoord2f (1, 1);
	VectorMA (e->origin, frame->down, r_spritedesc.vup, point);
	VectorMA (point, frame->right, r_spritedesc.vright, point);
	GL_ImmVertex3f (point[0], point[1], point[2]);

	/* Pull the billboard quad slightly toward the camera so its edges
	 * win the depth test against a wall the origin happens to sit near
	 * — without it, the quad's vup/vright expansion penetrates the wall
	 * plane and the penetrating half is depth-failed, leaving the sprite
	 * looking half-eaten by the wall (uhexen2-rsy9).  Sign flips with
	 * reversed-Z, matching the alias fullbright pass. */
	float spr_offset = gl_clipcontrol_able ? 1.0f : -1.0f;
	R_SetPolygonOffsetFill (true, spr_offset, spr_offset);

	GL_ImmEnd (GL_QUADS, OIT_InPass() ? &gl_shader_alias_oit : &gl_shader_alias);

	R_SetPolygonOffsetFill (false, 0.0f, 0.0f);

	if (soft_active)
	{
		/* Back to the resting state before any alias / warp / brush batch
		 * picks up this program.  uhexen2-mf9u. */
		GL_SetSoftParticles (0.0f, 0.0f, 0.0f);
		R_BindTextureSlot (1, 0);
	}

// restore tex parms
	R_TexSetWrap(GL_TEXTURE_2D, frame->gl_texturenum, GL_REPEAT);

	GL_SetAlphaThreshold(0.01f);
	/* During an OIT pass leave GL_BLEND on and let OIT_EndTranslucency
	 * restore state — disabling it here would break a later draw in
	 * the same OIT pass. */
	if (!OIT_InPass())
		R_SetBlend (false);
}


/*
=============================================================

ALIAS MODELS

=============================================================
*/

static float	shadelight, ambientlight;

// precalculated dot products for quantized angles
#define SHADEDOT_QUANT		16
float	r_avertexnormal_dots[SHADEDOT_QUANT][256] =
{
#include "anorm_dots.h"
};

/* MDL uses the instance's otherwise unused MD3 yaw field for the fraction
 * between shadedot rows, plus one (zero keeps the native, stepped lookup).
 * The same packed value drives the streaming path, including GLES. */
static int R_AliasShadeRow (const entity_t *e)
{
	if (r_lerp_model_light.integer && !r_fullbright.integer)
	{
		int angle = (int)floorf ((e->angles[1] + e->angles[0]) * (65536.0f / 360.0f) + 0.5f) & 65535;
		int step = 65536 / SHADEDOT_QUANT;
		return (angle / step) | (((angle % step) + 1) << ALIAS_INST_YAW_SHIFT);
	}
	return ((int)(e->angles[1] * (SHADEDOT_QUANT / 360.0))) & (SHADEDOT_QUANT - 1);
}

static float R_AliasShadeDot (int packed, int normal, int previous, float blend)
{
	int row = packed & ALIAS_INST_SHADEDOT_ROW_MASK;
	int fraction = packed >> ALIAS_INST_YAW_SHIFT;
	const float *dots = r_avertexnormal_dots[row];
	float l = dots[normal];
	if (fraction)
	{
		const float *next = r_avertexnormal_dots[(row + 1) & (SHADEDOT_QUANT - 1)];
		float a = dots[previous] + blend * (l - dots[previous]);
		float b = next[previous] + blend * (next[normal] - next[previous]);
		l = a + (fraction - 1) * (SHADEDOT_QUANT / 65536.0f) * (b - a);
	}
	return l;
}

static vec3_t	shadevector;

/*
=================
R_AliasProgram / R_SkeletalProgram

As in Ironwail's alias shader table, the output pass (OIT or normal) and
texture interpolation (affine or perspective) are independent. TextEff
chrome adds a third axis: only a chromed model needs its extra varying
and sampler. Both OIT modes use the same row; OitFrag selects the pass.

R_AliasWarp is the per-entity half: r_softemu_mdl_warp's frame-wide answer,
less the models whose triangles are scenery-sized (mdl_warp_math.h).  Affine
mapping on Storm over Thyrion's fog_90.mdl, an 18-triangle floor plane, slid
the whole mist texture across the floor as the view turned.
=================
*/
static qboolean R_AliasWarp (const entity_t *e)
{
	if (!R_SoftEmuMdlWarp())
		return false;
	return !(e && e->model && MdlWarp_Exempt (e->model->alias_warp, e->scale, e->drawflags));
}

static const glprogram_t *R_AliasProgram (const entity_t *e)
{
	static const gl_modelprograms_t passes[] = {
		{ &gl_shader_alias, &gl_shader_alias_np,
		  &gl_shader_alias_texeff, &gl_shader_alias_np_texeff },
		{ &gl_shader_alias_oit, &gl_shader_alias_np_oit,
		  &gl_shader_alias_texeff_oit, &gl_shader_alias_np_texeff_oit }
	};

	return GL_SelectModelProgram (passes, OIT_InPass(), R_AliasWarp(e),
				      r_texeff_live && R_TextEff_AliasChromeOn ());
}

#ifndef USE_GLES
static const glprogram_t *R_SkeletalProgram (const entity_t *e)
{
	static const gl_modelprograms_t passes[] = {
		{ &gl_shader_skeletal, &gl_shader_skeletal_np,
		  &gl_shader_skeletal_texeff, &gl_shader_skeletal_np_texeff },
		{ &gl_shader_skeletal_oit, &gl_shader_skeletal_np_oit,
		  &gl_shader_skeletal_texeff_oit, &gl_shader_skeletal_np_texeff_oit }
	};

	return GL_SelectModelProgram (passes, OIT_InPass(), R_AliasWarp(e),
				      r_texeff_live && R_TextEff_AliasChromeOn ());
}
#endif

/*
=================
R_AliasLightScale

The divisor that turns 0..255 lighting into the shader's 0..1-ish range,
folded together with the gl_overbright_models 2 boost.  Both alias lighting
setups call it at the same point so the legacy and instanced paths cannot
drift apart on brightness.  See the cvar comment for why 2 exists and why
it is not the default.  uhexen2-enbw.
=================
*/
static float R_AliasLightScale (void)
{
	const float boost = (gl_overbright_models.integer >= 2) ? 2.0f : 1.0f;
	return boost * (1.0f / 200.0f);
}

/*
=================
R_AliasDlightScale

What GL_SetAliasDlight should carry for an entity whose lighting chain left its
dynamic light to the froxel grid (`want`), or 0 for one that did not and for
every frame the grid holds nothing worth reading.  Both alias lighting setups
call it so the legacy and instanced paths cannot drift on brightness, the same
reason R_AliasLightScale exists.  uhexen2-waum.
=================
*/
static float R_AliasDlightScale (qboolean want)
{
	if (!want || !R_LightCluster_AliasActive ())
		return 0.0f;
	return R_AliasLightScale ();
}

/*
=================
R_AliasFinishLight

The last step of both alias lighting setups (R_DrawAliasModel, which every
non-instanced path draws through -- MDL, MD3, skeletal and the viewmodel --
and R_CollectAliasInstance for r_alias_gpu): takes lightcolor from 0..255 to
the shader's range, or under r_fullbright replaces it with the flat light that
draws the skin at nominal unlit brightness.  One function, so no alias path can
stay lit under r_fullbright while the others go flat (GitHub #490).

The flat value is 1.0 after scaling.  No alias shader doubles its light, so
texture * 1.0 * shadedot is the unlit skin, and that matches Ironwail, which
sets lightcolor to 0.5 under r_fullbright (Quake/r_alias.c:640-641) and doubles
it in the vertex shader with its default gl_overbright_models 1
(Quake/gl_shaders.h:1158-1160).  The shadedots stay: they are the model's own
fixed shading, not environment light, and Ironwail keeps them too.  The
gl_overbright_models 2 boost is dropped, as R_WorldOverbright drops the
world's 2x, so the model and the floor under it are both at 1x.

It overrides every arm of the chain, MLS_ABSLIGHT and the model lightstyles
included, as R_BrushAbsLight does for an abslight brush: r_fullbright shows
the unlit texture, whatever light the server asked for.  Dynamic light goes
too.  The CPU loops' contribution is overwritten here, and model_dlight_gpu
is cleared so neither GL_SetAliasDlight nor the instance's dlight bit asks the
froxel grid for anything.  R_DrawViewModel's cl.light_level, which monster AI
reads, is computed before this and is unchanged.  The entity's colorshade
tint still applies downstream: it is the entity's colour, not its light.
=================
*/
static void R_AliasFinishLight (entity_t *e, qboolean sampled)
{
	/* Half the new sample, half this entity's last displayed RGB. Do not
	 * average again for a mirror or a second draw in the same host frame.
	 * Discontinuities seed at the new colour, never black or an old slot.
	 * Authored brightness, emissive redraws and cl.light_level stay exact. */
	if (r_lerp_model_light.integer && sampled && !r_fullbright.integer)
	{
		unsigned int frame = host_framecount;
		if (e->lightmodel == e->model && !(e->lerpflags & LERP_RESETANIM))
		{
			if (e->lightframe == frame)
				VectorCopy (e->light_history, lightcolor);
			else if (e->lightframe == frame - 1)
			{
				for (int i = 0; i < 3; i++)
					lightcolor[i] = (lightcolor[i] + e->light_history[i]) * 0.5f;
			}
		}
		VectorCopy (lightcolor, e->light_history);
		e->lightmodel = e->model;
		e->lightframe = frame;
	}
	else
		e->lightmodel = NULL;

	if (r_fullbright.integer)
	{
		lightcolor[0] = lightcolor[1] = lightcolor[2] = 1.0f;
		ambientlight = shadelight = 1.0f;
		model_dlight_gpu = false;
		return;
	}
	{
		const float lightscale = R_AliasLightScale ();
		shadelight *= lightscale;
		VectorScale(lightcolor, lightscale, lightcolor);
	}
}

static int	lastposenum;

/*
=============
GL_DrawAliasSkeletal -- PV_IQM (MD5mesh) draw dispatch.  uhexen2-7ok0.3.

Bone-weighted skinning happens entirely in gl_shader_skeletal: the VAO built
by GL_MakeAliasGPUMesh supplies position / normal / uv / weights / indices,
and ssbo_bones (binding 4) supplies numposes x numbones 3x4 matrices, each
already folded to `anim_world * inv_rest_world` by the loader.  So this
function's whole job is state: pick the pose pair R_AliasResolveLerp
resolved, hand the shader the same lighting and fog the immediate path would
have applied, and issue one indexed draw.

Deliberately NOT routed through GL_ImmEnd.  That path streams CPU vertices
into the shared ring buffer and binds gl_shader_alias; there is no vertex
data to stream here and the program is a different one.
=============
*/
#ifndef USE_GLES
static void GL_DrawAliasSkeletal (entity_t *e, aliashdr_t *paliashdr,
				  int posenum, int prevposenum, float lerpfrac)
{
	alias_gpu_mesh_t	*gm;
	const glprogram_t	*prog;
	float			mvp[16], mv[16], model[16], caustics[2];
	float			r, g, b;
	byte			ColorShade;
	extern float		r_fog_density;
	extern float		r_fog_color[3];

	/* The bones are a storage buffer, and there is no CPU skinning path:
	 * without shader storage nothing is drawn.  -gpu has it since #340 P2e
	 * (rg_buffer.c binds ssbo_bones at the BoneBuffer slot). */
	if (!gl_renderer_caps.shader_storage)
		return;

	gm = GL_GetAliasGPUMesh (paliashdr);
	if (!gm || !gm->valid || !gm->ssbo_bones || !gm->num_indices)
		return;

	prog = R_SkeletalProgram(e);
	if (!prog->program)
		return;

	lastposenum = posenum;

	/* Clamp before scaling: the pose indices come from entity state the
	 * server drives, and a stale e->currentpose from a model swap would
	 * index past the SSBO.  Out-of-bounds SSBO reads are undefined, not
	 * merely wrong-looking. */
	if (posenum     < 0 || posenum     >= gm->numposes) posenum     = 0;
	if (prevposenum < 0 || prevposenum >= gm->numposes) prevposenum = posenum;

	ColorShade = e->colorshade;
	if (ColorShade)
	{
		r = RTint[ColorShade];
		g = GTint[ColorShade];
		b = BTint[ColorShade];
	}
	else
		r = g = b = 1;

	GL_GetMVP (mvp);
	GL_GetModelview (mv);
	GL_GetAliasModelMatrix (model);
	GL_GetAliasCaustics (caustics);

	R_UseProgram (prog->program);

	/* Both stages read blocks since #450 (sskeletal_vert.glsl in slice S4,
	 * salias_frag.glsl in S2).  A block member is shared by every program,
	 * where the loose uniforms these writes replace were this program's own,
	 * so every member either stage reads is written here, every draw, before
	 * the flush: nothing may be inherited from whatever batch drew last
	 * (#19's lesson).  The values are the ones the loose writes made.
	 *
	 * The vertex stage first: VertParams' matrices and pose selection, and
	 * AliasVert's lighting. */
	R_SetMVP (mvp);
	R_SetModelView (mv);
	R_SetModelMatrix (model);
	R_SetSkelPose (posenum * gm->numbones, prevposenum * gm->numbones, lerpfrac);
	/* lightcolor already carries R_AliasLightScale's /200 (and the overbright
	 * boost); the per-entity colorshade tint is the one factor the immediate
	 * path applies per vertex, so fold it in here instead. */
	{
		float	light[4];

		light[0] = lightcolor[0] * r;
		light[1] = lightcolor[1] * g;
		light[2] = lightcolor[2] * b;
		light[3] = model_constant_alpha;
		R_SetSkelLight (shadevector, light, model_fullbright_pass ? 1.0f : 0.0f);
	}
	/* TextEff chrome (#809): the eye in the skinned model's space, for
	 * sskeletal_vert's ChromeUV.  R_SetAliasCausticsU below writes it with
	 * the rest of the entity's chrome (0 strength for a model without). */
	if (r_texeff_live)
	{
		float	cmv[16], eye[3];

		GL_GetModelview (cmv);
		if (R_TextEff_ModelEye (cmv, eye))
			R_TextEff_SetChromeEye (eye);
		else
			R_TextEff_ClearAliasChrome ();	/* no eye to reflect: no chrome, never a stale one */
	}
	/* uhexen2-waum.  This path bypasses GL_ImmEnd -- there is no streamed
	 * vertex data to end -- so it owns pushing the per-batch state itself.
	 * The froxel-lookup constants come from R_LightCluster_BindForAlias once a
	 * frame; only the scale travels with the draw. */
	R_SetAliasDlight (GL_GetAliasDlight ());

	/* Then the fragment stage's FragParams and AliasFrag. */
	R_SetFog (r_fog_density, r_fog_color);
	/* Raw, as the loose writes passed them: by the time a model draws, both
	 * have long been set non-negative, and a -1 would test the same as the 0
	 * GL_ImmEnd resolves it to (alpha is never below 0, and -1 < 0.5). */
	R_SetAlphaMask (GL_GetAlphaThreshold(), GL_GetForceOpaqueAlpha());
	R_SetAliasCausticsU (caustics[0], caustics[1]);
	/* Shared with the sprite path through salias_frag; nothing here wants
	 * the soft-particle fade, and leaving a hot value would dissolve the
	 * model against whatever is behind it. */
	R_SetSoftParams (0.0f, 0.0f, 0.0f);
	/* Same reasoning for the liquid warp (EmitWaterPolys, uhexen2-9o7u) and
	 * the softemu span cell (R_SetSpanCell, #176): this path draws neither
	 * and must not inherit a water poly's (#450, hazards 1 and 2). */
	R_SetAliasTurb (0.0f, 0.0f);
	R_SetAliasSpans (0.0f);
	/* Material maps.  Unlike the three above this is PASSED THROUGH rather
	 * than cleared: R_DrawAliasModel armed it for this entity's skin just
	 * before dispatching here, and the skeletal program's v_matpos is eye
	 * space exactly like salias_vert's, so the direction it staged applies
	 * unchanged.  Read back rather than recomputed for the same reason
	 * GL_GetAliasModelMatrix exists -- replaying the derivation here risks a
	 * different answer than the batch beside it.  uhexen2-4kcb.  Written
	 * as a pair every draw, so neither a world-space direction from the
	 * instanced path nor anyone else's survives into this one (hazard 5). */
	{
		float	mat[4], dir[3];

		GL_GetAliasMaterial (mat);
		GL_GetAliasLightDir (dir);
		R_SetAliasMaterialU (mat[0], mat[1], mat[2], mat[3]);
		R_SetAliasLightDirU (dir);
	}
	R_FlushUniforms ();

	GL_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 4, gm->ssbo_bones);

	R_BindVertexArray (gm->vao);
	R_DrawElements (GL_TRIANGLES, gm->num_indices, GL_UNSIGNED_SHORT, NULL);
	R_BindVertexArray (0);

	GL_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 4, 0);
	R_UseProgram (0);
}
#else
static void GL_DrawAliasSkeletal (entity_t *e, aliashdr_t *paliashdr,
				  int posenum, int prevposenum, float lerpfrac)
{
	/* No shader storage blocks on the ES tier, so gl_shader_skeletal was
	 * never compiled there and there is nothing to dispatch to.  See
	 * GL_Shaders_Init and uhexen2-dfay. */
	(void)e; (void)paliashdr; (void)posenum; (void)prevposenum; (void)lerpfrac;
}
#endif	/* USE_GLES */

/*
=============
GL_AliasChromeSetup

The TextEff chrome inputs for one immediate-path frame (#809): false when the
entity being drawn has no chrome, which includes every fullbright re-draw
(R_DrawAliasModel clears the chrome before its own, and the glow pass after
OIT runs outside any entity's chrome: the glow is emissive).  Otherwise
the eye in the frame's vertex space, from the modelview the vertices go
through, and the uv scale and drift.  The vertices are raw (trivertx bytes,
MD3 shorts), the modelview carries the header's scale and origin, so the eye
comes back in raw space too; GL_AliasChromeUV puts both through `s` and `o`
(the header's scale and origin, or MD3's plain scale) to measure the
reflection in model space, as TextEff_ChromeUV wants.
=============
*/
typedef struct
{
	float	eye[3];
	float	s[3], o[3];
	float	scale, drift[2];
} aliaschrome_t;

static qboolean GL_AliasChromeSetup (const vec3_t s, const vec3_t o, aliaschrome_t *c)
{
	float	mv[16];
	int	k;

	if (!R_TextEff_AliasChrome (&c->scale, c->drift))
		return false;
	GL_GetModelview (mv);
	if (!R_TextEff_ModelEye (mv, c->eye))
		return false;
	for (k = 0; k < 3; k++)
	{
		c->s[k] = s[k];
		c->o[k] = o[k];
	}
	return true;
}

static void GL_AliasChromeUV (const aliaschrome_t *c, const float *raw, const float *normal, float *uv)
{
	float	eye[3], pos[3];
	int	k;

	for (k = 0; k < 3; k++)
	{
		eye[k] = c->eye[k] * c->s[k] + c->o[k];
		pos[k] = raw[k] * c->s[k] + c->o[k];
	}
	TextEff_ChromeUV (eye, pos, normal, c->scale, c->drift, uv);
}

/* Quake's 162 vertex normals, for the chrome's reflection (#809). */
static const float chrome_anorms[162][3] = {
#include "anorms.h"
};

/*
=============
GL_DrawAliasFrameMD3

The CPU streaming path for PV_MD3.  Same command list, same batching, same
strip/fan expansion as GL_DrawAliasFrame -- only the vertex record differs, so
this exists rather than a per-vertex branch inside that loop.

It is not a fallback anyone can opt out of: r_alias_gpu is forced to 0 on the
ES tier (no SSBOs in WebGL2), and even on the desktop the instanced collector
turns away EF_HOLEY, EF_TRANSPARENT and translucent entities.  An .md3 standing
in for one of those would otherwise be drawn by reading its 8-byte vertices as
4-byte trivertx_t.  uhexen2-2ah9.
=============
*/
static void GL_DrawAliasFrameMD3 (entity_t *e, aliashdr_t *paliashdr,
				  int posenum, int prevposenum, float lerpfrac)
{
	const md3Vertex_t	*verts, *verts_prev;
	int			*order;
	int			count;
	float			r, g, b;
	byte			ColorShade;
	qboolean		do_lerp;
	static float		tmp_tc[MAX_ALIAS_STRIP_VERTS][2];	/* GitHub #174 (e) */
	static float		tmp_color[MAX_ALIAS_STRIP_VERTS][4];
	static float		tmp_pos[MAX_ALIAS_STRIP_VERTS][3];
	static float		tmp_chrome[MAX_ALIAS_STRIP_VERTS][2];
	int			vi;
	aliaschrome_t		chrome;
	qboolean		do_chrome;
	static const vec3_t	md3_one = { 1.0f, 1.0f, 1.0f }, md3_zero = { 0.0f, 0.0f, 0.0f };

	lastposenum = posenum;
	/* MD3 positions are already model space once scaled by MD3_XYZ_SCALE,
	 * which tmp_pos applies: unit scale, no origin. */
	do_chrome = r_texeff_live && GL_AliasChromeSetup (md3_one, md3_zero, &chrome);

	verts = (const md3Vertex_t *)((byte *)paliashdr + paliashdr->posedata);
	verts += posenum * paliashdr->poseverts;

	do_lerp = (lerpfrac > 0.0f && lerpfrac < 1.0f && prevposenum != posenum);
	verts_prev = do_lerp
		? (const md3Vertex_t *)((byte *)paliashdr + paliashdr->posedata)
		  + prevposenum * paliashdr->poseverts
		: NULL;

	order = (int *)((byte *)paliashdr + paliashdr->commands);

	ColorShade = e->colorshade;
	if (ColorShade)
	{
		r = RTint[ColorShade];
		g = GTint[ColorShade];
		b = BTint[ColorShade];
	}
	else
		r = g = b = 1;

	GL_ImmBegin ();

	while (1)
	{
		qboolean is_fan;

		count = *order++;
		if (!count)
			break;
		if (count < 0)
		{
			count = -count;
			is_fan = true;
		}
		else
			is_fan = false;

		/* Clamping here used to desynchronise the command walk -- the
		 * skipped s/t pairs were then read as counts.  No strip can exceed
		 * the scratch now (MAX_ALIAS_STRIP_VERTS), so this only guards a
		 * corrupt command list: stop drawing the model rather than walk
		 * it out of step.  GitHub #174 (e). */
		if (count > MAX_ALIAS_STRIP_VERTS)
			break;

		for (vi = 0; vi < count; vi++)
		{
			tmp_tc[vi][0] = ((float *)order)[0];
			tmp_tc[vi][1] = ((float *)order)[1];
			order += 2;

			if (model_fullbright_pass)
			{
				tmp_color[vi][0] = tmp_color[vi][1] =
				tmp_color[vi][2] = tmp_color[vi][3] = 1;
			}
			else
			{
				/* The same 1 + d that r_avertexnormal_dots holds for
				 * the trivertx path, evaluated instead of looked up:
				 * MD3 stores a normal, not an index into the anorm
				 * table.  shadevector is already in model space and
				 * already carries the entity yaw.  The instanced
				 * shader and md5mesh.c's skeletal shader compute the
				 * identical thing. */
				vec3_t	n;
				float	d, l;

				MD3_DecodeNormal (&verts[0], n);
				if (do_lerp)
				{
					/* Blend the two poses' normals, as the
					 * instanced shader does -- taking only the
					 * near pose's would pop the shading a frame
					 * before the geometry catches up. */
					vec3_t	np;
					int	k;

					MD3_DecodeNormal (&verts_prev[0], np);
					for (k = 0; k < 3; k++)
						n[k] = np[k] + (n[k] - np[k]) * lerpfrac;
					VectorNormalize (n);
				}
				d = DotProduct (n, shadevector);
				if (d < 0.0f)
					d *= 0.3f;
				l = 1.0f + d;
				if (l < 0.0f)
					l = 0.0f;

				tmp_color[vi][0] = l * lightcolor[0] * r;
				tmp_color[vi][1] = l * lightcolor[1] * g;
				tmp_color[vi][2] = l * lightcolor[2] * b;
				tmp_color[vi][3] = model_constant_alpha;
			}

			if (do_lerp)
			{
				int k;
				for (k = 0; k < 3; k++)
					tmp_pos[vi][k] = (verts_prev->xyz[k] +
							  (verts->xyz[k] - verts_prev->xyz[k]) * lerpfrac)
							 * MD3_XYZ_SCALE;
				verts_prev++;
			}
			else
			{
				int k;
				for (k = 0; k < 3; k++)
					tmp_pos[vi][k] = verts->xyz[k] * MD3_XYZ_SCALE;
			}
			if (do_chrome)
			{
				/* verts_prev has already stepped when lerping */
				vec3_t	n;

				MD3_DecodeNormal (verts, n);
				if (do_lerp)
				{
					vec3_t	np;
					int	k;

					MD3_DecodeNormal (verts_prev - 1, np);
					for (k = 0; k < 3; k++)
						n[k] = np[k] + (n[k] - np[k]) * lerpfrac;
					VectorNormalize (n);
				}
				GL_AliasChromeUV (&chrome, tmp_pos[vi], n, tmp_chrome[vi]);
			}
			verts++;
		}

		if (GL_ImmCount() + (count - 2) * 3 >= GL_IMM_MAX_VERTS - 6)
		{
			GL_ImmEnd (GL_TRIANGLES, R_AliasProgram(e));
			GL_ImmBegin ();
		}

#define EMIT_VERT(idx) do { \
	GL_ImmTexCoord2f(tmp_tc[idx][0], tmp_tc[idx][1]); \
	if (do_chrome) GL_ImmLMCoord2f(tmp_chrome[idx][0], tmp_chrome[idx][1]); \
	GL_ImmColor4f(tmp_color[idx][0], tmp_color[idx][1], tmp_color[idx][2], tmp_color[idx][3]); \
	GL_ImmVertex3f(tmp_pos[idx][0], tmp_pos[idx][1], tmp_pos[idx][2]); \
} while(0)
		if (is_fan)
		{
			for (vi = 2; vi < count; vi++)
			{
				EMIT_VERT(0);
				EMIT_VERT(vi - 1);
				EMIT_VERT(vi);
			}
		}
		else
		{
			for (vi = 2; vi < count; vi++)
			{
				if (vi & 1)
				{
					EMIT_VERT(vi);
					EMIT_VERT(vi - 1);
					EMIT_VERT(vi - 2);
				}
				else
				{
					EMIT_VERT(vi - 2);
					EMIT_VERT(vi - 1);
					EMIT_VERT(vi);
				}
			}
		}
#undef EMIT_VERT
	}

	GL_ImmEnd (GL_TRIANGLES, R_AliasProgram(e));
}

/*
=============
GL_DrawAliasFrame
=============
*/
static void GL_DrawAliasFrame (entity_t *e, aliashdr_t *paliashdr, int posenum, int prevposenum, float lerpfrac)
{
	float		l;
	trivertx_t	*verts, *verts_prev;
	int		*order;
	int		count;
	float		r, g, b;
	byte		ColorShade;
	qboolean	do_lerp;
	int		shade_row;

	/* Skeletal meshes carry no GL command list (commands == 0) and store
	 * iqmvert_t, not trivertx_t — walking them here would treat the header
	 * itself as a command stream.  R_SetupAliasFrame routes them to
	 * GL_DrawAliasSkeletal before we get here; this stays as the backstop
	 * for any other caller.  uhexen2-zjux / uhexen2-7ok0.3. */
	if (paliashdr->poseverttype == PV_IQM)
	{
		GL_DrawAliasSkeletal (e, paliashdr, posenum, prevposenum, lerpfrac);
		return;
	}
	/* Same reasoning one format over: an md3Vertex_t is eight bytes, a
	 * trivertx_t is four, and the command list is shared -- so this walk
	 * would read the right stream at the wrong stride.  uhexen2-2ah9. */
	if (paliashdr->poseverttype == PV_MD3)
	{
		GL_DrawAliasFrameMD3 (e, paliashdr, posenum, prevposenum, lerpfrac);
		return;
	}

	lastposenum = posenum;
	shade_row = R_AliasShadeRow (e);

	verts = (trivertx_t *)((byte *)paliashdr + paliashdr->posedata);
	verts += posenum * paliashdr->poseverts;

	do_lerp = (lerpfrac > 0.0f && lerpfrac < 1.0f && prevposenum != posenum);
	if (do_lerp)
	{
		verts_prev = (trivertx_t *)((byte *)paliashdr + paliashdr->posedata);
		verts_prev += prevposenum * paliashdr->poseverts;
	}
	else
		verts_prev = NULL;

	order = (int *)((byte *)paliashdr + paliashdr->commands);

	ColorShade = e->colorshade;

	if (ColorShade)
	{
		r = RTint[ColorShade];
		g = GTint[ColorShade];
		b = BTint[ColorShade];
	}
	else
		r = g = b = 1;

	/* Batch all strips/fans as triangles in one draw call.
	 * Converts strips and fans to explicit triangles to avoid
	 * per-primitive GL_ImmBegin/End overhead (5-15x fewer draws). */
	{
	/* Temp arrays for current strip/fan vertices */
	static float tmp_tc[MAX_ALIAS_STRIP_VERTS][2];	/* GitHub #174 (e) */
	static float tmp_color[MAX_ALIAS_STRIP_VERTS][4];
	static float tmp_pos[MAX_ALIAS_STRIP_VERTS][3];
	static float tmp_chrome[MAX_ALIAS_STRIP_VERTS][2];	/* #809 */
	int vi;
	aliaschrome_t	chrome;
	qboolean	do_chrome = r_texeff_live &&
				    GL_AliasChromeSetup (paliashdr->scale, paliashdr->scale_origin, &chrome);

	GL_ImmBegin ();

	while (1)
	{
		qboolean is_fan;

		count = *order++;
		if (!count)
			break;
		if (count < 0)
		{
			count = -count;
			is_fan = true;
		}
		else
			is_fan = false;

		/* Clamping here used to desynchronise the command walk -- the
		 * skipped s/t pairs were then read as counts.  No strip can exceed
		 * the scratch now (MAX_ALIAS_STRIP_VERTS), so this only guards a
		 * corrupt command list: stop drawing the model rather than walk
		 * it out of step.  GitHub #174 (e). */
		if (count > MAX_ALIAS_STRIP_VERTS)
			break;

		/* Collect strip/fan vertices into temp arrays */
		for (vi = 0; vi < count; vi++)
		{
			tmp_tc[vi][0] = ((float *)order)[0];
			tmp_tc[vi][1] = ((float *)order)[1];
			order += 2;

			if (model_fullbright_pass)
			{
				tmp_color[vi][0] = tmp_color[vi][1] = tmp_color[vi][2] = tmp_color[vi][3] = 1;
			}
			else
			{
				l = R_AliasShadeDot (shade_row, verts->lightnormalindex,
						do_lerp ? verts_prev->lightnormalindex : verts->lightnormalindex, lerpfrac);
				tmp_color[vi][0] = l * lightcolor[0] * r;
				tmp_color[vi][1] = l * lightcolor[1] * g;
				tmp_color[vi][2] = l * lightcolor[2] * b;
				tmp_color[vi][3] = model_constant_alpha;
			}

			if (do_lerp)
			{
				tmp_pos[vi][0] = verts_prev->v[0] + (verts->v[0] - verts_prev->v[0]) * lerpfrac;
				tmp_pos[vi][1] = verts_prev->v[1] + (verts->v[1] - verts_prev->v[1]) * lerpfrac;
				tmp_pos[vi][2] = verts_prev->v[2] + (verts->v[2] - verts_prev->v[2]) * lerpfrac;
				verts_prev++;
			}
			else
			{
				tmp_pos[vi][0] = verts->v[0];
				tmp_pos[vi][1] = verts->v[1];
				tmp_pos[vi][2] = verts->v[2];
			}
			if (do_chrome)
			{
				/* jsHexen2 blends the two poses' normals too */
				const float	*n1 = chrome_anorms[verts->lightnormalindex];
				float		n[3];

				if (do_lerp)
				{
					const float	*n0 = chrome_anorms[(verts_prev - 1)->lightnormalindex];
					int		k;

					for (k = 0; k < 3; k++)
						n[k] = n0[k] + (n1[k] - n0[k]) * lerpfrac;
					VectorNormalize (n);
				}
				else
					VectorCopy (n1, n);
				GL_AliasChromeUV (&chrome, tmp_pos[vi], n, tmp_chrome[vi]);
			}
			verts++;
		}

		/* Check buffer space */
		if (GL_ImmCount() + (count - 2) * 3 >= GL_IMM_MAX_VERTS - 6)
		{
			GL_ImmEnd (GL_TRIANGLES, R_AliasProgram(e));
			GL_ImmBegin ();
		}

		/* Convert to triangles and emit */
		if (is_fan)
		{
			for (vi = 2; vi < count; vi++)
			{
#define EMIT_VERT(idx) do { \
	GL_ImmTexCoord2f(tmp_tc[idx][0], tmp_tc[idx][1]); \
	if (do_chrome) GL_ImmLMCoord2f(tmp_chrome[idx][0], tmp_chrome[idx][1]); \
	GL_ImmColor4f(tmp_color[idx][0], tmp_color[idx][1], tmp_color[idx][2], tmp_color[idx][3]); \
	GL_ImmVertex3f(tmp_pos[idx][0], tmp_pos[idx][1], tmp_pos[idx][2]); \
} while(0)
				EMIT_VERT(0);
				EMIT_VERT(vi - 1);
				EMIT_VERT(vi);
			}
		}
		else
		{
			/* triangle strip → triangles */
			for (vi = 2; vi < count; vi++)
			{
				if (vi & 1)
				{
					EMIT_VERT(vi);
					EMIT_VERT(vi - 1);
					EMIT_VERT(vi - 2);
				}
				else
				{
					EMIT_VERT(vi - 2);
					EMIT_VERT(vi - 1);
					EMIT_VERT(vi);
				}
			}
#undef EMIT_VERT
		}
	}

	GL_ImmEnd (GL_TRIANGLES, R_AliasProgram(e));
	}
}


/* r_alias_gpu: 0 = CPU streaming, 1 = SSBO instanced batching */
#ifdef USE_GLES
cvar_t	r_alias_gpu = {"r_alias_gpu", "0", CVAR_NONE};	/* no SSBOs in WebGL2 */
#else
cvar_t	r_alias_gpu = {"r_alias_gpu", "1", CVAR_ARCHIVE};
#endif

/* r_brush_inst: 0 = legacy per-entity R_DrawBrushModel path,
 * 1 = unified-shader collected dispatch via R_DrawBrushInstanced.
 * The 1 path runs through gl_shader_world (same compiled program as
 * world surfaces), so within-shader gl_Position invariance covers
 * coplanar joins between brush ents and the world.  Default on. */
cvar_t	r_brush_inst = {"r_brush_inst", "1", CVAR_ARCHIVE};

/* r_brush_inst_offset: tunable polygon-offset magnitude for the brush-ent
 * dispatch.  Default 0 — with the unified shader (uhexen2-mf45) brush
 * ents and world surfaces share gl_shader_world, so within-shader
 * invariant gl_Position covers coplanar joins and no offset is needed.
 * Kept as a safety net; sign auto-flipped for reversed-Z. */
cvar_t	r_brush_inst_offset = {"r_brush_inst_offset", "0.0", 0};

/* Project in world space, after the alias rotation. The light trace already
 * found the receiving surface; never reuse the last entity's global hit on a
 * miss. A near-vertical plane is not a usable floor. */
static float R_ShadowFloor (entity_t *e, float alpha)
{
	int idx = e->lightcache.surfidx;
	const mplane_t *plane;
	float view[16], project[16], height;

	if (!cl.worldmodel->lightdata || idx <= 0 || idx > cl.worldmodel->numsurfaces)
		return 0.0f;
	plane = cl.worldmodel->surfaces[idx - 1].plane;
	if (fabsf(plane->normal[2]) < 0.25f)
		return 0.0f;
	height = e->origin[2] + e->model->mins[2] - e->lightcache.spot[2];
	if (height >= 128.0f)
		return 0.0f;
	if (height > 0)
		alpha *= 1.0f - height / 128.0f;

	Mat4_Identity(project);
	project[2] = -plane->normal[0] / plane->normal[2];
	project[6] = -plane->normal[1] / plane->normal[2];
	project[10] = 0;
	project[14] = plane->dist / plane->normal[2] + 1.0f;
	GL_GetModelview(view);
	Mat4_Multiply(view, project, view);
	GL_LoadMatrixf(view);
	return alpha;
}

/*
=============
GL_DrawAliasShadow -- sezero projected mesh shadow
=============
*/
static void GL_DrawAliasShadow (entity_t *e, aliashdr_t *paliashdr, int posenum,
			       int prevpose, float blend)
{
	trivertx_t	*verts, *previous;
	float		alpha = gl_shadowalpha.value;
	qboolean	stencil = have_stencil && gl_shadowstencil.integer;
	int		*order;
	vec3_t		point;
	float		height, lheight;
	int		count;

	/* No command list on skeletal meshes -- see GL_DrawAliasFrame. uhexen2-zjux.
	 * MD3 has one, but at the wrong vertex stride for the trivertx walk
	 * below.  A projected blob shadow is worth less than the work to decode
	 * a second format for it, so an .md3 casts none -- the same call the
	 * skeletal path already made.  uhexen2-2ah9. */
	if (paliashdr->poseverttype == PV_IQM || paliashdr->poseverttype == PV_MD3)
		return;

	if (alpha <= 0 || posenum < 0 || posenum >= paliashdr->numposes)
		return;
	if (alpha > 1) alpha = 1;
	if (r_shadows.integer == 2)
	{
		alpha = R_ShadowFloor(e, alpha);
		if (alpha <= 0)
			return;
	}
	else
		blend = 1;
	if (prevpose < 0 || prevpose >= paliashdr->numposes)
		prevpose = posenum;
	R_RotateForEntity2(e);
	lheight = e->origin[2] - lightspot[2];

	height = -lheight + 1.0;
	verts = (trivertx_t *)((byte *)paliashdr + paliashdr->posedata);
	previous = verts + prevpose * paliashdr->poseverts;
	verts += posenum * paliashdr->poseverts;
	order = (int *)((byte *)paliashdr + paliashdr->commands);

	if (stencil)
	{
		R_SetStencilTest (true);
		R_SetStencilFunc (GL_EQUAL, 1, 2);
		R_SetStencilOp (GL_KEEP, GL_KEEP, GL_INCR);
	}

	while (1)
	{
		GLenum mode;

		count = *order++;
		if (!count)
			break;
		if (count < 0)
		{
			count = -count;
			mode = GL_TRIANGLE_FAN;
		}
		else
			mode = GL_TRIANGLE_STRIP;

		GL_ImmBegin();
		GL_ImmColor4f(0, 0, 0, alpha);
		do
		{
			order += 2;	/* skip texture coordinates */

			for (int axis = 0; axis < 3; axis++)
			{
				float v = verts->v[axis];
				if (blend < 1)
					v = previous->v[axis] + blend * (v - previous->v[axis]);
				point[axis] = v * paliashdr->scale[axis] + paliashdr->scale_origin[axis];
			}
			previous++;

			point[0] -= shadevector[0] * (point[2] + lheight);
			point[1] -= shadevector[1] * (point[2] + lheight);
			point[2] = height;

			GL_ImmVertex3f(point[0], point[1], point[2]);

			verts++;
		} while (--count);
		GL_ImmEnd(mode, &gl_shader_flat);
	}

	if (stencil)
		R_SetStencilTest (false);
}


/* HW's svc_muzzleflash is a pulse. EF_MUZZLEFLASH can be held for
 * multiple renders of the same update; only its leading edge is a shot. */
void R_AliasMuzzleFlash (int entitynum, qboolean event)
{
	entity_t *e = &cl_entities[entitynum];
	if (!event)
	{
		if (!(e->effects & EF_MUZZLEFLASH))
		{
			e->lerpflags &= ~LERP_FLASH_HELD;
			return;
		}
		if ((e->lerpflags & LERP_FLASH_HELD) && !e->forcelink)
			return;
		e->lerpflags |= LERP_FLASH_HELD;
	}
	if (!r_lerp_muzzle.integer || !r_lerpmodels.integer)
		return;
	if (entitynum == cl.viewentity)
	{
		if (!r_lerp_viewmodel.integer)
			return;
		e = &cl.viewent;
	}
	e->lerpflags |= LERP_MUZZLE;
}

/*
=================
R_AliasResolveLerp

Ironwail-style pose-driven animation lerp.  Tracks currentpose and
previouspose as actual pose indices and starts a new lerp whenever
the pose changes — works for both single-pose-per-frame anims and
multi-pose group cycles. Explicit wire deadlines apply only to single poses.

Outputs:
  *out_pose1 -- previous pose index (blend from)
  *out_pose2 -- current pose index (blend to)
  *out_blend -- 0.0 = full pose1, 1.0 = full pose2
=================
*/
/* True when r_lerp_autodetect measured the pose pair (either direction: some
 * animations are played backwards) and found it too far apart to blend.  A
 * pair it never measured -- a jump between animations -- blends, as it
 * always did.  So does a skip: a client that never draws pose B blends A -> C
 * straight across a violent B, which the old whole-model flag snapped.  The
 * cost of keeping walk cycles smooth; rare, since a skipped pose is under a
 * frame long.  GitHub #94. */
static qboolean R_AliasPairSnaps (const qmodel_t *m, int a, int b)
{
	float	limit;

	if (!r_lerp_autodetect.integer || a == b)
		return false;
	/* Standalone states only (no animation runs): the QC jumps between them
	 * freely, so pairs go unmeasured -- keep the whole-model verdict. */
	if (m->lerp_states_only)
		return m->flipbook_max_ratio > r_lerp_autodetect_threshold.value;
	limit = r_lerp_autodetect_threshold.value * 10000.0f;
	if (a >= 0 && a < MAXALIASFRAMES && m->lerp_next[a] == b && m->lerp_ratio[a] > limit)
		return true;
	if (b >= 0 && b < MAXALIASFRAMES && m->lerp_next[b] == a && m->lerp_ratio[b] > limit)
		return true;
	return false;
}

static void R_AliasResolveLerp (entity_t *e, aliashdr_t *paliashdr,
				int *out_pose1, int *out_pose2, float *out_blend)
{
	int	frame = e->frame;
	int	posenum, numposes;

	if (frame < 0 || frame >= paliashdr->numframes)
	{
		Con_DPrintf ("%s: no such frame %d for %s\n", __thisfunc__, frame, e->model->name);
		frame = 0;
	}

	posenum  = paliashdr->frames[frame].firstpose;
	numposes = paliashdr->frames[frame].numposes;

	if (numposes > 1)
	{
		/* Multi-pose group anim (flames, torches): pose advances on the
		 * cycle interval; lerp duration equals the interval. */
		float interval = paliashdr->frames[frame].interval;
		e->lerptime = interval;
		posenum += (int)(cl.time / interval) % numposes;
	}
	/* For single-pose frames, e->lerptime is measured from the actual
	 * elapsed time between pose changes (computed below on transition).
	 * Updating it here every frame would corrupt an in-flight blend, so
	 * keep the previous measurement until the next pose change.  Falls
	 * back to 0.05f when no measurement exists yet — set in the reset
	 * path.  That default is the usual Hexen II animation frame length
	 * the progs schedule, not the server tick rate (sv_physfps): do not
	 * "correct" it to the tick interval. */

	/* Treat stale lerp state as an implicit reset.  Entities that come
	 * (back) into PVS after being hidden keep their old previouspose +
	 * currentpose; lerping from those to the cycle-derived posenum
	 * produces ~lerptime seconds of morphing through non-adjacent poses
	 * (uhexen2-43f8: flame zoom/flicker on approach, dlight-flame
	 * stutter/disappear on sidestep).  Ironwail relies on the caller
	 * setting LERP_RESETANIM on entity (re-)allocation, but uHexen2's
	 * cl_main.c only sets it on teleport/respawn — not on visibility
	 * transitions.  Snap to the resolved pose whenever the gap since
	 * the last lerp update exceeds one cycle interval (2*lerptime,
	 * with a 0.1s floor so adaptive single-pose intervals don't drop
	 * the threshold under one normal server tick).  Sidestep can hide
	 * an entity for hundreds of ms — well above the threshold. */
	{
	double stale_threshold = 2.0 * (double)e->lerptime;
	if (stale_threshold < 0.1)
		stale_threshold = 0.1;
	if (numposes == 1 && (e->lerpflags & LERP_FINISH) && e->lerpfinish - e->lerpstart > stale_threshold)
		stale_threshold = e->lerpfinish - e->lerpstart;
	if ((e->lerpflags & (LERP_MUZZLE | LERP_RESETANIM2)) &&
	    (!r_lerp_muzzle.integer || !r_lerpmodels.integer ||
	     (e == &cl.viewent && !r_lerp_viewmodel.integer)))
		e->lerpflags &= ~(LERP_MUZZLE | LERP_RESETANIM2);
	if ((e->lerpflags & (LERP_RESETANIM | LERP_MUZZLE)) ||
	    e->lerpstart == 0.0f ||
	    cl.time - e->lerpstart > stale_threshold)
	{
		/* A flash snaps this pose and the next distinct pose. A normal
		 * reset must not carry that second snap onto a different model. */
		if (e->lerpflags & LERP_MUZZLE)
			e->lerpflags |= LERP_RESETANIM2;
		else if ((e->lerpflags & LERP_RESETANIM) || e->currentpose != posenum)
			e->lerpflags &= ~LERP_RESETANIM2;
		e->lerpstart    = (float)cl.time;
		e->previouspose = posenum;
		e->currentpose  = posenum;
		e->lerpflags &= ~(LERP_RESETANIM | LERP_MUZZLE);
		if (numposes == 1)
			e->lerptime = 0.05f;	/* default until we measure */
	}
	else if (e->currentpose != posenum)
	{
		/* Pose changed -- start a new lerp from the (previously
		 * "current") pose toward the new posenum. */
		if (e->lerpflags & LERP_RESETANIM2)
		{
			/* Anchor here even if the following render changes pose. */
			e->lerpstart    = (float)cl.time;
			e->previouspose = posenum;
			e->currentpose  = posenum;
			e->lerpflags   &= ~LERP_RESETANIM2;
		}
		else
		{
			if (numposes == 1)
			{
				/* Adapt lerp duration to the entity's actual frame
				 * rate.  Single-pose anims that change faster than
				 * the 0.05s default produce stutter when the next
				 * pose arrives mid-lerp; slower anims hold a static
				 * pose with a brief blur tail.  Measuring the
				 * interval keeps the lerp scoped to one inter-frame
				 * gap.  Clamp [0.025, 0.5] to filter same-frame
				 * ticks and pathological idle gaps; outside that
				 * window we keep the prior measurement. */
				float measured = (float)(cl.time - e->lerpstart);
				if (measured >= 0.025f && measured <= 0.5f)
					e->lerptime = measured;
				else if (e->lerptime == 0.0f)
					e->lerptime = 0.05f;
			}
			e->lerpstart    = cl.time;
			e->previouspose = e->currentpose;
			e->currentpose  = posenum;
		}
	}
	}

	if (r_lerpmodels.integer &&
	    !(e->model->flags & MOD_NOLERP) && e->lerptime > 0.0f &&
	    !R_AliasPairSnaps (e->model, e->previouspose, e->currentpose) &&
	    (e != &cl.viewent || r_lerp_viewmodel.integer))
	{
		/* Halve the effective lerp duration so the blend completes in
		 * the first half of the inter-pose gap; the eye then sees the
		 * crisp target pose for the remainder.  Hardcoded for the
		 * viewmodel (large pose-to-pose deltas read as a stuttery
		 * wobble at full lerptime, uhexen2-43f8); driven by
		 * r_lerp_complete for world entities, which at clean
		 * render:physics ratio otherwise stop short of blend=1.0
		 * and never land on a keyframe: a full blend reaches 1.0
		 * only as the next pose replaces it (uhexen2-1bki; see
		 * the cvar's comment). */
		/* The optional 50 ms is the full blend duration, not a new
		 * measurement to halve. Keep tracking cadence for live toggles. */
		float effective_lerptime = (numposes == 1 && r_lerp_fixed.integer)
				? 0.05f
				: (e == &cl.viewent || r_lerp_complete.integer)
					? e->lerptime * 0.5f
					: e->lerptime;
		float blend = (numposes == 1 && (e->lerpflags & LERP_FINISH))
				? R_DeadlineBlend (cl.time, e->lerpstart, e->lerpfinish)
				: (float)(cl.time - e->lerpstart) / effective_lerptime;
		if (blend < 0.0f) blend = 0.0f;
		else if (blend > 1.0f) blend = 1.0f;

		/* Once the lerp finishes, fold the result into previouspose so
		 * the next "currentpose != posenum" check picks up exactly one
		 * pose-change of delta to lerp over. */
		if (blend == 1.0f)
			e->previouspose = e->currentpose;

		*out_pose1 = e->previouspose;
		*out_pose2 = e->currentpose;
		*out_blend = blend;
	}
	else
	{
		/* No lerp: snap to the resolved pose. */
		*out_pose1 = posenum;
		*out_pose2 = posenum;
		*out_blend = 1.0f;
	}
}

/*
=================
R_SetupAliasFrame

Draws the pose pair R_AliasResolveLerp resolved.  R_DrawAliasModel resolves
once and hands the same pair to the base pass and the fullbright pass, so
the glow sits on the mesh it lights mid-lerp, as the instanced path's does
(GitHub #493).
=================
*/
static void R_SetupAliasFrame (entity_t *e, aliashdr_t *paliashdr,
			       int prevpose, int pose, float blend)
{
	/* Skeletal models blend their two poses inside the shader, so they take
	 * the resolved pair as-is rather than going through the three-way
	 * GL_DrawAliasFrame call below (which exists to normalize the trivertx
	 * path's pose selection).  uhexen2-7ok0.3. */
	if (paliashdr->poseverttype == PV_IQM)
	{
		GL_DrawAliasSkeletal (e, paliashdr, pose, prevpose, blend);
		return;
	}
	/* MD3 blends its two poses the same way the trivertx path does, so it
	 * takes the three-way call below rather than needing its own -- it only
	 * differs in how a vertex is read.  uhexen2-2ah9. */

	if (blend > 0.0f && blend < 1.0f && prevpose != pose)
		GL_DrawAliasFrame(e, paliashdr, pose, prevpose, blend);
	else if (blend <= 0.0f && prevpose != pose)
	{
		/* blend 0 means "fully the previous pose", matching the GPU
		 * path's mix(v1, v0, blend) with v1 = prevpose. Drawing pose
		 * here pops one frame forward on every pose change. */
		GL_DrawAliasFrame(e, paliashdr, prevpose, prevpose, 0.0f);
	}
	else
	{
		GL_DrawAliasFrame(e, paliashdr, pose, pose, 0.0f);
	}
}


/*
=================
R_DrawAliasModel

=================
*/
static void AliasModelGetLightInfo (entity_t *e)
{
	vec3_t		adjust_origin;

	VectorCopy(e->origin, adjust_origin);
	adjust_origin[2] += (e->model->mins[2] + e->model->maxs[2]) / 2;
	ambientlight = shadelight = R_LightPointColor (adjust_origin, &e->lightcache);
}

static void AliasModelSampleLight (entity_t *e)
{
	/* With shadows the floor was sampled before the lighting overrides.
	 * Only ordinary world models get the indirect term, never the weapon
	 * (its light level feeds monster AI) or an authored light style. */
	if (!r_shadows.integer)
		AliasModelGetLightInfo (e);
	if (r_lightprobes.integer)
		ambientlight = shadelight = R_AddLightProbe (e->lightcache.pos, ambientlight);
}

/*
===============
R_CausticsIntensity

Camera-based caustics for models and the native world path. With projected
frames only wetted BSP faces participate; absent frames keep this fallback.
===============
*/
static float R_CausticsIntensity (void)
{
	if (!r_caustics.integer || r_surface_caustics)
		return 0.0f;
	if (!r_viewleaf || r_viewleaf->contents != CONTENTS_WATER)
		return 0.0f;
	return r_caustics_intensity.value;
}

/*
===============
R_AliasMaterialLightDir

The direction alias-model relief is lit from.  uhexen2-4kcb.

MODELS HAVE A LIGHT DIRECTION AND WORLD SURFACES DO NOT, which is the whole
reason this is not simply the world half's fixed tangent-space MAT_LIGHTDIR.
An alias model is already shaded per vertex through shadedots, whose direction
is shadevector; lighting its relief from somewhere else would put the bumps and
the shading they sit in at odds on the same surface.

The direction turns out to be a CONSTANT, not per-entity data.  R_DrawAliasModel
builds shadevector as (cos(-yaw), sin(-yaw), 1) normalized, which looks
per-entity but is only yaw-dependent because it is expressed in MODEL space:
rotate it back out by the entity's own yaw and every entity gives (1, 0, 1).
Ironwail reaches the identical vector from the other direction, deriving it in
the vertex shader as (worldX + worldZ)/sqrt(2) from the instance's own world
matrix (gl_shaders.h, alias_vertex_shader) rather than uploading it at all.

That is what makes this cheap enough to do properly.  There is nothing to widen
the instance SSBO with and nothing to upload per entity -- just one constant,
expressed in whichever frame the drawing path's v_matpos already works in:
world for the instanced path, eye for the other two.
===============
*/
static void R_AliasMaterialLightDirWorld (vec3_t out)
{
	/* normalize(1, 0, 1) -- see above.  Written as the construction rather
	 * than as two literals so the derivation stays checkable. */
	out[0] = 1.0f;
	out[1] = 0.0f;
	out[2] = 1.0f;
	VectorNormalize (out);
}

static void R_AliasMaterialLightDirEye (vec3_t out)
{
	vec3_t	w;

	R_AliasMaterialLightDirWorld (w);

	/* Rotate by the view matrix only.  r_world_matrix is captured in
	 * R_SetupGL after the view transform and before any entity transform,
	 * so it is exactly world -> eye; using u_modelview here instead would
	 * fold in whichever entity happened to be drawing.  Column-major, and
	 * the translation row is skipped because this is a direction. */
	out[0] = r_world_matrix[0]*w[0] + r_world_matrix[4]*w[1] + r_world_matrix[8]*w[2];
	out[1] = r_world_matrix[1]*w[0] + r_world_matrix[5]*w[1] + r_world_matrix[9]*w[2];
	out[2] = r_world_matrix[2]*w[0] + r_world_matrix[6]*w[1] + r_world_matrix[10]*w[2];
	VectorNormalize (out);
}

/*
===============
R_SetAliasMaterial

Bind one skin's material maps at units 3 and 4 and arm the shader path, or
leave it at rest when there is nothing to show.  uhexen2-4kcb.

Returns with the material uniform state staged for the next GL_ImmEnd; the
caller is responsible for calling R_ClearAliasMaterial on the way out, the
same contract GL_SetAliasCaustics and GL_SetAliasDlight already have.

The immediate and skeletal paths use eye space. Instanced batches set
their own world-space direction in R_DrawAliasInstanced.
===============
*/
static void R_SetAliasMaterial (GLuint norm, GLuint gloss, qboolean orm)
{
	vec3_t	dir;
	float	nrm, gls;
	GLuint	maps[2];

	if (!r_materialmaps.integer || (!norm && !gloss))
	{
		GL_SetAliasMaterial (0.0f, 0.0f, 1.0f, false);
		return;
	}

	nrm = r_normalmap_intensity.value;
	gls = r_gloss_intensity.value;
	if (nrm < 0.0f) nrm = 0.0f;
	if (gls < 0.0f) gls = 0.0f;
	if (nrm == 0.0f && gls == 0.0f)
	{
		GL_SetAliasMaterial (0.0f, 0.0f, 1.0f, false);
		return;
	}

	/* One or the other may be missing -- a pack that ships relief but no
	 * specular is the common case -- so each falls back to the sentinel that
	 * is the identity for this maths.  Both are bound whenever the path is
	 * armed, because the shader samples both unconditionally once inside the
	 * branch. */
	maps[0] = norm ? norm : gl_flat_normal_texture;
	maps[1] = gloss ? gloss : gl_null_gloss_texture;
	R_BindTextures (3, 2, maps);

	R_AliasMaterialLightDirEye (dir);
	GL_SetAliasLightDir (dir);

	/* pow() with a zero or negative exponent returns 1 for every angle, so a
	 * mistyped r_gloss_exponent would flood the model with flat white rather
	 * than doing nothing.  Floor it at 1, as GL_MaterialParams does. */
	GL_SetAliasMaterial (nrm, gls, q_max(1.0f, r_gloss_exponent.value), orm);
}

static void R_ClearAliasMaterial (void)
{
	GL_SetAliasMaterial (0.0f, 0.0f, 1.0f, false);
}

/*
=================
R_AliasModelTransform

The translate and scale R_DrawAliasModel applies after R_RotateForEntity2:
the header's scale and origin, the entity's own scale (SCALE_TYPE_* about
SCALE_ORIGIN_*), the floating bob, and for the viewmodel the FOV correction
and cl_gun_x/y/z.  Factored out so r_showtris outlines a model exactly where
it draws (GitHub #81); R_DrawAliasModel still issues the same two
GL_Translatef / GL_Scalef calls with the same numbers, so its matrix -- and
the rounding uhexen2-iir3 depends on -- is unchanged.
=================
*/
static void R_AliasModelTransform (entity_t *e, aliashdr_t *paliashdr,
				   float tmatrix[3][4], float mdl_t[3], float mdl_s[3])
{
	float		entScale;
	float		xyfact = 1.0, zfact = 1.0; // avoid compiler warning
	qmodel_t	*clmodel = e->model;

	if (e->scale != 0 && e->scale != 100)
	{
		entScale = (float)e->scale / 100.0f;
		switch (e->drawflags & SCALE_TYPE_MASKIN)
		{
		default:	/* 24, both type bits: undefined; read as 0 (#174 f) */
		case SCALE_TYPE_UNIFORM:
			tmatrix[0][0] = paliashdr->scale[0]*entScale;
			tmatrix[1][1] = paliashdr->scale[1]*entScale;
			tmatrix[2][2] = paliashdr->scale[2]*entScale;
			xyfact = zfact = (entScale-1.0)*127.95;
			break;
		case SCALE_TYPE_XYONLY:
			tmatrix[0][0] = paliashdr->scale[0]*entScale;
			tmatrix[1][1] = paliashdr->scale[1]*entScale;
			tmatrix[2][2] = paliashdr->scale[2];
			xyfact = (entScale-1.0)*127.95;
			zfact = 1.0;
			break;
		case SCALE_TYPE_ZONLY:
			tmatrix[0][0] = paliashdr->scale[0];
			tmatrix[1][1] = paliashdr->scale[1];
			tmatrix[2][2] = paliashdr->scale[2]*entScale;
			xyfact = 1.0;
			zfact = (entScale-1.0)*127.95;
			break;
		}

		switch (e->drawflags & SCALE_ORIGIN_MASKIN)
		{
		default:	/* 96, both origin bits: undefined; read as 0 (#174 f) */
		case SCALE_ORIGIN_CENTER:
			tmatrix[0][3] = paliashdr->scale_origin[0]-paliashdr->scale[0]*xyfact;
			tmatrix[1][3] = paliashdr->scale_origin[1]-paliashdr->scale[1]*xyfact;
			tmatrix[2][3] = paliashdr->scale_origin[2]-paliashdr->scale[2]*zfact;
			break;
		case SCALE_ORIGIN_BOTTOM:
			tmatrix[0][3] = paliashdr->scale_origin[0]-paliashdr->scale[0]*xyfact;
			tmatrix[1][3] = paliashdr->scale_origin[1]-paliashdr->scale[1]*xyfact;
			tmatrix[2][3] = paliashdr->scale_origin[2];
			break;
		case SCALE_ORIGIN_TOP:
			tmatrix[0][3] = paliashdr->scale_origin[0]-paliashdr->scale[0]*xyfact;
			tmatrix[1][3] = paliashdr->scale_origin[1]-paliashdr->scale[1]*xyfact;
			tmatrix[2][3] = paliashdr->scale_origin[2]-paliashdr->scale[2]*zfact*2.0;
			break;
		}
	}
	else
	{
		tmatrix[0][0] = paliashdr->scale[0];
		tmatrix[1][1] = paliashdr->scale[1];
		tmatrix[2][2] = paliashdr->scale[2];
		tmatrix[0][3] = paliashdr->scale_origin[0];
		tmatrix[1][3] = paliashdr->scale_origin[1];
		tmatrix[2][3] = paliashdr->scale_origin[2];
	}

	if ((clmodel->flags & EF_ROTATE) ||
	    (R_GetPimpFlags(e, NULL) & EF_FLOAT))
	{
		// Floating motion
		tmatrix[2][3] += sin(e->origin[0] + e->origin[1] + (cl.time*3)) * 5.5;
	}

	{
		float fovscale = e == &cl.viewent ? V_GunFovScale () : 1.f;

		mdl_t[0] = tmatrix[0][3];
		mdl_t[1] = tmatrix[1][3] * fovscale;
		mdl_t[2] = tmatrix[2][3] * fovscale;
		mdl_s[0] = tmatrix[0][0];
		mdl_s[1] = tmatrix[1][1] * fovscale;
		mdl_s[2] = tmatrix[2][2] * fovscale;

		if (e == &cl.viewent)
		{
			vec3_t	offset;

			V_GunOffset (paliashdr->scale, fovscale, offset);
			VectorAdd (mdl_t, offset, mdl_t);
		}
	}
}

/*
=================
R_AliasShadowCaster

Entity e posed for a dynamic light's cube shadow map (GitHub #97, P6): its GPU
mesh, R_DrawAliasModel's model matrix -- R_RotateForEntity2, then
R_AliasModelTransform's translate and scale, on an identity base, the chain
the caustics matrix replays -- and the pose pair and blend R_AliasResolveLerp
gives the draw.  All three formats draw through that one function, so the
shadow is the model the view shows, whichever path draws it.

On a copy of the entity: the lerp advances the entity's own state, and that
belongs to the draw later this frame.  Run before it, at R_SetupGL time, the
copy sees exactly what the draw will.  The matrix is built from the entity
itself (its misc_modelpimp flags are looked up by its place in cl_entities),
with the chase-camera pitch the draw loops apply to the player (FrikaC's 0.3)
put on for it and taken off again.
=================
*/
qboolean R_AliasShadowCaster (entity_t *e, r_aliascaster_t *out)
{
	static entity_t		tmp;
	static float		tmatrix[3][4];	/* its own; see R_DrawAliasModel */
	aliashdr_t		*hdr;
	alias_gpu_mesh_t	*gm;
	float			mdl_t[3], mdl_s[3], blend, pitch;
	int			pose, prevpose, scale;

	if (!e->model || e->model->type != mod_alias)
		return false;
	/* Resident only, not Mod_Extradata: this runs inside R_SetupGL, and a
	 * load from here would be a load, with its console and screen updates,
	 * in the middle of a frame.  An evicted model casts once the draw has
	 * brought it back. */
	hdr = (aliashdr_t *) (e->model->cache_is_hunk ? e->model->cache.data
						      : Cache_Check (&e->model->cache));
	if (!hdr || hdr->numposes < 1)
		return false;
	gm = GL_GetAliasGPUMesh (hdr);
	if (!gm || !gm->valid || !gm->num_indices || !gm->vao)
		return false;
	switch (gm->poseverttype)
	{
	case PV_QUAKE1:	if (!gm->ssbo_pose) return false;	scale = gm->poseverts;	break;
	case PV_MD3:	if (!gm->ssbo_pose_md3) return false;	scale = gm->poseverts;	break;
	case PV_IQM:	if (!gm->ssbo_bones) return false;	scale = gm->numbones;	break;
	default:	return false;
	}

	tmp = *e;
	R_AliasResolveLerp (&tmp, hdr, &prevpose, &pose, &blend);
	/* the clamp GL_DrawAliasSkeletal and R_CollectAliasInstance apply: the
	 * indices become raw buffer offsets */
	if (pose     < 0 || pose     >= gm->numposes) pose     = 0;
	if (prevpose < 0 || prevpose >= gm->numposes) prevpose = pose;

	GL_MatrixMode (GL_MAT_MODELVIEW);
	GL_PushMatrix ();
	GL_LoadIdentity ();
	/* The transform from the entity itself, not the copy: R_GetPimpFlags
	 * finds a misc_modelpimp's EF_SPIN / EF_FLOAT by the entity's index in
	 * cl_entities, which a copy does not have.  The chase pitch is put on
	 * and taken off again. */
	pitch = e->angles[0];
	if (e == &cl_entities[cl.viewentity])
		e->angles[0] *= 0.3;
	R_RotateForEntity2 (e);
	R_AliasModelTransform (e, hdr, tmatrix, mdl_t, mdl_s);
	e->angles[0] = pitch;
	GL_Translatef (mdl_t[0], mdl_t[1], mdl_t[2]);
	GL_Scalef (mdl_s[0], mdl_s[1], mdl_s[2]);
	GL_GetModelview (out->model);
	GL_PopMatrix ();

	out->gm = gm;
	out->pose0 = pose * scale;
	out->pose1 = prevpose * scale;
	out->blend = (pose == prevpose) ? 1.0f : blend;
	out->format = gm->poseverttype;
	out->spins = (e->model->flags & (EF_ROTATE | EF_FACE_VIEW)) ||
		     (R_GetPimpFlags (e, NULL) & (EF_SPIN | EF_FLOAT));
	return true;
}


static void R_DrawAliasModel (entity_t *e)
{
	int		i;
	int		lnum;
	vec3_t		dist;
	float		add;
	qmodel_t	*clmodel;
	vec3_t		mins, maxs;
	aliashdr_t	*paliashdr;
	float		an;
	int		skinnum;
	int		mls;
	float		mdl_t[3], mdl_s[3];	/* model translate/scale, replayed for the caustics matrix (uhexen2-0gn3) */
	float		caustics = R_CausticsIntensity();
	qboolean	sampled = false;
	/* uhexen2-fc1c: the viewmodel is the one alias entity that keeps
	 * writing depth when it draws blended.  It does NOT ignore its
	 * model's translucency flags -- that was uhexen2-ac4c, reverted; see
	 * the branch chain below.  Otherwise used only for r_aliasinfo /
	 * r_vm_watch capture. */
	qboolean	viewmodel = (e == &cl.viewent);
	const char	*branch_taken = "(none)";	/* for r_aliasinfo */
	int		lerp_prevpose, lerp_pose;
	float		lerp_blend;

	clmodel = e->model;

	VectorAdd (e->origin, clmodel->mins, mins);
	VectorAdd (e->origin, clmodel->maxs, maxs);

	if (!AlwaysDrawModel && R_CullBox (mins, maxs))
		return;
	if (r_model_alpha.value == 0 && (e->drawflags & DRF_TRANSLUCENT) &&
	    e->alpha == ENTALPHA_DEFAULT && !(clmodel->flags & EF_SPECIAL_TRANS))
		return;

	VectorCopy (e->origin, r_entorigin);
	VectorSubtract (r_origin, r_entorigin, modelorg);

	// if shadows are enabled, get lighting information here regardless
	// of special cases below, because R_LightPoint[Color]() calculates
	// lightspot for us which is used by GL_DrawAliasShadow()
	if (r_shadows.integer && e != &cl.viewent)
		AliasModelGetLightInfo (e);

	/* Cleared before the chain, set by the one arm that takes dlights.  The
	 * viewmodel never reaches that arm -- R_DrawViewModel lit it already, and
	 * its own dlight loop is what feeds cl.light_level to monster AI, so it
	 * stays on the CPU path deliberately.  uhexen2-waum. */
	model_dlight_gpu = false;

	mls = e->drawflags & MLS_MASKIN;
	if ((e->model->flags & EF_ROTATE) ||
	    (R_GetPimpFlags(e, NULL) & (EF_SPIN | EF_FLOAT)))
	{
		ambientlight = shadelight =
		lightcolor[0] =
		lightcolor[1] =
		lightcolor[2] =
				60 + 34 + sin(e->origin[0] + e->origin[1] + (cl.time*3.8)) * 34;
	}
	else if (mls == MLS_ABSLIGHT)
	{
		lightcolor[0] =
		lightcolor[1] =
		lightcolor[2] =
		ambientlight =
		shadelight =
				e->abslight;
	}
	else if (mls != MLS_NONE)
	{
		// Use a model light style (25-30)
		lightcolor[0] =
		lightcolor[1] =
		lightcolor[2] =
		ambientlight =
		shadelight =
				d_lightstylevalue[24+mls]/2;
	}
	else if (viewmodel)
		sampled = true;	// R_DrawViewModel already sampled it.
	else
	{
		sampled = true;
		AliasModelSampleLight (e);

		/* THE ONE ARM OF THIS CHAIN THAT TAKES DYNAMIC LIGHT, and so the
		 * only one phase C can move to the GPU (uhexen2-waum).  When the
		 * froxel path is shading models this loop stands down entirely and
		 * salias_frag adds the same lights per pixel instead.
		 *
		 * ambientlight consequently stops seeing dlights too, which is
		 * deliberate and has one visible consequence: the r_alias_minlight
		 * floor below is applied to the static sample alone, so a model
		 * standing in the dark next to a torch now gets BOTH the floor's
		 * lift and the torch, where before the torch could push it past the
		 * floor and suppress the lift.  Reproducing that would mean knowing
		 * the per-pixel result on the CPU, which is the entire thing this
		 * change exists to stop doing.  r_alias_minlight defaults to 0. */
		model_dlight_gpu = R_LightCluster_ShadesAlias ();

		for (lnum = 0; !model_dlight_gpu && lnum < MAX_DLIGHTS; lnum++)
		{
			if (cl_dlights[lnum].die >= cl.time)
			{
				VectorSubtract (e->origin, cl_dlights[lnum].origin, dist);
				add = cl_dlights[lnum].radius - VectorLengthFast(dist);
				/* not through a wall (GitHub #97 P2, r_dlightvis.c).  Not
				 * while the GPU grid lights the world (r_lightclusters 1
				 * with r_lightclusters_models 0): it still lights through
				 * walls until P4, and a model must not disagree with it */
				if (add > 0 && r_dlight_occlusion.integer >= 1 &&
				    !R_LightCluster_ShadesWorld () &&
				    !R_DlightVis_Entity (lnum, e))
					add = 0;
				if (add > 0)
				{
					if (cl_dlights[lnum].dark)
					{
						ambientlight -= add;
						if (ambientlight < 0)
							ambientlight = 0;
						lightcolor[0] -= (cl_dlights[lnum].color[0] * add);
						if (lightcolor[0] < 0)
							lightcolor[0] = 0;
						lightcolor[1] -= (cl_dlights[lnum].color[1] * add);
						if (lightcolor[1] < 0)
							lightcolor[1] = 0;
						lightcolor[2] -= (cl_dlights[lnum].color[2] * add);
						if (lightcolor[2] < 0)
							lightcolor[2] = 0;
					}
					else
					{
						ambientlight += add;
						lightcolor[0] += (cl_dlights[lnum].color[0] * add);
						lightcolor[1] += (cl_dlights[lnum].color[1] * add);
						lightcolor[2] += (cl_dlights[lnum].color[2] * add);
					}
				}
			}
		}

		// Ironwail-style: only clamp when overbright is OFF.  When ON
		// (default), let alias lighting use its full natural range to
		// match the brighter world surfaces.  uhexen2-f29y.
		if (!gl_overbright_models.integer)
		{
			if (ambientlight > 128)
				ambientlight = 128;
			if (ambientlight + shadelight > 192)
				shadelight = 192 - ambientlight;

			// clamp lightcolor channels to match shade clamping
			for (i = 0; i < 3; i++)
			{
				if (lightcolor[i] > 192)
					lightcolor[i] = 192;
			}
		}

		/* uhexen2-khsa: Ironwail-style RGB-sum minlight floor for world
		 * alias ents.  Apply after the dlight pass (so dynamic light can
		 * push a dim sample above the floor before we lift), before the
		 * /200 normalization.  Skipped for viewmodel (R_DrawViewModel
		 * has its own ambientlight<24 clamp at the dedicated path). */
		if (r_alias_minlight.value > 0.0f)
		{
			float minlight = r_alias_minlight.value;
			float sum = lightcolor[0] + lightcolor[1] + lightcolor[2];
			if (sum < minlight)
			{
				float lift = (minlight - sum) / 3.0f;
				lightcolor[0] += lift;
				lightcolor[1] += lift;
				lightcolor[2] += lift;
				if (ambientlight < minlight / 3.0f)
					ambientlight = minlight / 3.0f;
				if (shadelight < minlight / 3.0f)
					shadelight = minlight / 3.0f;
			}
		}
	}

	R_AliasFinishLight (e, sampled);

	an = e->angles[1] / 180 * M_PI;
	shadevector[0] = cos(-an);
	shadevector[1] = sin(-an);
	shadevector[2] = 1;
	VectorNormalize (shadevector);

	//
	// locate the proper data
	//
	paliashdr = Mod_AliasForDraw (clmodel);

	c_alias_polys += paliashdr->numtris;

	//
	// draw all the triangles
	//
	GL_PushMatrix();
	R_RotateForEntity2(e);

	/* static, as it always was: a drawflags value that matches no
	 * SCALE_TYPE_* / SCALE_ORIGIN_* case leaves those entries at the last
	 * draw's.  The r_showtris pass keeps its own, so turning it on cannot
	 * change what this inherits. */
	{
		static float	tmatrix[3][4];
		R_AliasModelTransform (e, paliashdr, tmatrix, mdl_t, mdl_s);
	}

	GL_Translatef (mdl_t[0], mdl_t[1], mdl_t[2]);
	GL_Scalef (mdl_s[0], mdl_s[1], mdl_s[2]);

	/* Caustics sample in world XY, but the stack top here is view*model, so
	 * salias_vert would land vertices in eye space and the pattern would swim
	 * with the camera.  Replay the identical transform chain on an identity
	 * base to recover the model-only matrix.  Done on a scratch push rather
	 * than by restructuring the chain above: the live modelview must keep
	 * accumulating in exactly the order it always has, because the alias
	 * fullbright re-draw depends on its rounding (uhexen2-iir3).
	 * uhexen2-0gn3. */
	if (caustics > 0.0f)
	{
		float	model_matrix[16];

		GL_PushMatrix();
		GL_LoadIdentity();
		R_RotateForEntity2(e);
		GL_Translatef (mdl_t[0], mdl_t[1], mdl_t[2]);
		GL_Scalef (mdl_s[0], mdl_s[1], mdl_s[2]);
		GL_GetModelview(model_matrix);
		GL_PopMatrix();

		GL_SetAliasModelMatrix(model_matrix);
		GL_SetAliasCaustics(caustics, (float)cl.time);
	}

	/* uhexen2-waum.  Unconditional, unlike the caustics push above: this is
	 * per-entity state on a program shared with sprites and particles, and
	 * "the last model happened to set it" is not a state an entity that takes
	 * no dynamic light may inherit.  Zero for every entity whose lighting came
	 * from another arm of the chain, and for every frame the grid is empty. */
	GL_SetAliasDlight (R_AliasDlightScale (model_dlight_gpu));

	/* Blend state pokes gated for OIT pass (OIT_BeginTranslucency owns
	 * blend and depth inside its pass).
	 *
	 * NO BRANCH BELOW TOUCHES THE DEPTH MASK.  uhexen2-gwtq gave this
	 * function ownership of it and had the blended branches call
	 * glDepthMask(0) so a mod's mist would composite instead of clumping;
	 * that was reverted wholesale in uhexen2-130w after two rounds of
	 * field regressions (uhexen2-fc1c, uhexen2-g842) failed to contain
	 * the fallout.  The mask is the caller's again: R_DrawEntitiesOnList
	 * draws with it on, R_DrawTransEntitiesOnList forces it on for every
	 * mod_alias entity, and R_DrawViewModel inherits it on.  The only
	 * pokes left in here are the fullbright and shadow passes, which turn
	 * it off for their own additive draw and put it straight back.
	 *
	 * If the mist is ever worth another attempt, do NOT reach for a
	 * blanket depth-write ban again -- see uhexen2-t9uv for what it
	 * actually needs.
	 *
	 * THE VIEWMODEL HONOURS ITS MODEL'S TRANSLUCENCY FLAGS, and the
	 * branches below are deliberately NOT gated on `viewmodel`
	 * (uhexen2-ac4c, uhexen2-lbkn).  They were, briefly; do not put that
	 * back without reading this.
	 *
	 * Hexen II keeps an alias model's translucency in the palette INDEX
	 * of every texel, and GL_Upload8 turns an ODD index into
	 * r_wateralpha.  uhexen2-93a8 started applying that same rule to
	 * external replacement skins, which had been escaping it and using
	 * the pack's own opaque alpha -- correct for the Necromancer's
	 * spellbook, and ruinous for the gun in your hand: Storm over Thyrion
	 * pins r_wateralpha 0.5, so 10-45% of every weapon's texels went from
	 * alpha 255 to 128 and the weapons turned to glass.
	 *
	 * ac4c answered that by making cl.viewent skip the model-flag
	 * branches and fall through to the opaque path.  That was the wrong
	 * layer.  It assumed a viewmodel's EF_TRANSPARENT is always the
	 * index rule leaking through a replacement skin -- but SoT flags
	 * sot/models/ravenstf.mdl (Cleric weapon 4) EF_TRANSPARENT
	 * deliberately, where the base-game pak1 copy carries no flags at
	 * all.  Forcing it opaque made the parts meant to be see-through
	 * solid: the exact inverse of the bug ac4c was written to fix, and a
	 * confirmed independent cause of uhexen2-gnhh.
	 *
	 * The model flag is authoritative and the skin alpha is derived, so
	 * the discrimination belongs on the SKIN side, at upload, where
	 * "this model declares transparency" and "this skin acquired
	 * transparency from the index rebuild" are still distinguishable.
	 * By the time we are here they are not.  See uhexen2-93a8 for the
	 * blast radius that still needs bounding there.
	 *
	 * DRF_TRANSLUCENT below is entity state the server sets on
	 * cl.viewent through svc_set_view_flags -- how the invisibility ring
	 * fades the weapon -- and is independent of all of the above. */
	if (e->model->flags & EF_SPECIAL_TRANS)
	{
		branch_taken = "EF_SPECIAL_TRANS";
		R_SetBlend (true);
		if (!OIT_InPass())
		{
			/* One func for both skin sources now.  This used to reverse to
			 * (GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA) for legacy skins,
			 * because the 8-bit upload wrote ColorPercent[] -- a
			 * TRANSPARENCY -- into alpha, and keyed on skin_replaced so a
			 * replacement TGA, which carries opacity, was not rendered
			 * inside out (uhexen2-4y6w).
			 *
			 * The upload now stores 255 - ColorPercent, so alpha means
			 * opacity whatever the skin came from and the ordinary func is
			 * correct for both.  Algebraically identical here --
			 * src*(1-CP/255) + dst*(CP/255) either way -- and it fixes the
			 * OIT path for free: weighted-blended OIT has no blend func to
			 * reverse, so it was compositing every legacy EF_SPECIAL_TRANS
			 * model by its inverse.  uhexen2-3z3e */
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		model_constant_alpha = 1.0f;
		R_SetCull (false);
		GL_SetForceOpaqueAlpha(0.0f);	/* needs blend-stage src.a */
	}
	else if (e->drawflags & DRF_TRANSLUCENT)
	{
		branch_taken = "DRF_TRANSLUCENT";
		R_SetBlend (true);
		if (!OIT_InPass())
		{
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		if (e->alpha != ENTALPHA_DEFAULT)
			model_constant_alpha = ENTALPHA_DECODE(e->alpha);
		else
			model_constant_alpha = R_TranslucentAlpha(r_model_alpha.value);
		GL_SetForceOpaqueAlpha(0.0f);	/* needs blend-stage src.a */
	}
	else if (e->model->flags & EF_TRANSPARENT)
	{
		branch_taken = "EF_TRANSPARENT";
		R_SetBlend (true);
		if (!OIT_InPass())
		{
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		model_constant_alpha = 1.0f;
		GL_SetForceOpaqueAlpha(0.0f);	/* needs blend-stage src.a */
	}
	else if ((e->model->flags & EF_HOLEY) && e->model->skin_soft_alpha)
	{
		/* EF_HOLEY, but the replacement skin turned out to carry an
		 * authored translucency ramp rather than a cutout mask, so the
		 * alpha test below would throw most of it away and draw the
		 * remainder solid.  Blend it like EF_TRANSPARENT instead; the
		 * upload already withheld TEX_HOLEY so the ramp survived.
		 * SoT's mist.mdl is the case this exists for.  uhexen2-5zv5 */
		branch_taken = "EF_HOLEY (soft alpha -> blend)";
		R_SetBlend (true);
		if (!OIT_InPass())
		{
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		model_constant_alpha = 1.0f;
		GL_SetForceOpaqueAlpha(0.0f);	/* needs blend-stage src.a */
	}
	else if (e->model->flags & EF_HOLEY)
	{
		branch_taken = "EF_HOLEY (alpha test)";
		if (!OIT_InPass())
		{
			R_SetBlend (false);
		}
		/* Same cutout threshold the brush fence path uses
		 * (R_RenderBrushPoly / R_DrawSequentialPoly in gl_rsurf.c) and
		 * the engine's legacy value, so a grate modelled as an alias
		 * model and one modelled as a brush lose the same texels.
		 *
		 * uhexen2-49m8: this was 0.5 (bba219b22) on the theory that
		 * filtered TEX_HOLEY alpha clusters around 0.5, putting 0.666
		 * in a noisy zone and causing the screen-door shimmer Mathuzzz
		 * reported.  uhexen2-sp7v found that shimmer's real cause —
		 * Sky_DrawSkyBox leaking u_alpha_threshold=1.0 onto the next
		 * entity — so the premise is gone and the split with the
		 * brush path is all that was left of it.
		 *
		 * Note for anyone tuning this under A2C: with r_alphatocoverage
		 * on, the discard below is a floor on the coverage ramp, so a
		 * lower threshold widens it.  That argument applies verbatim to
		 * the two brush fence sites, which enable A2C the same way —
		 * move all three together or not at all. */
		GL_SetAlphaThreshold(0.666f);
		if (r_alphatocoverage.integer)
			R_SetAlphaToCoverage (true);
		model_constant_alpha = 1.0f;
		GL_SetForceOpaqueAlpha(1.0f);	/* cutout survivors are opaque */
	}
	else if (e->alpha != ENTALPHA_DEFAULT)
	{
		branch_taken = "per-entity ENTALPHA";
		R_SetBlend (true);
		if (!OIT_InPass())
		{
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		model_constant_alpha = ENTALPHA_DECODE(e->alpha);
		GL_SetForceOpaqueAlpha(0.0f);	/* needs blend-stage src.a */
	}
	else
	{
		/* uhexen2-khsa r12: defensively reset blend state for opaque draws.
		 * The translucent branches above all enable GL_BLEND, and EF_HOLEY
		 * still sets a non-default func.  EF_SPECIAL_TRANS no longer does
		 * (uhexen2-3z3e retired the reversed func), but an opaque draw that
		 * inherits GL_BLEND=on with someone else's func can still evaluate
		 * to dst — the wall behind showing through every pixel.  Explicitly
		 * disable and reset the func so the opaque path is leak-proof
		 * regardless of what drew before it. */
		if (!OIT_InPass())
		{
			R_SetBlend (false);
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		branch_taken = "opaque";
		model_constant_alpha = 1.0f;
		GL_SetForceOpaqueAlpha(1.0f);	/* opaque alias path */
	}

	/* r_aliasinfo capture (uhexen2-ac4c follow-up).  Read back from the
	 * pipeline shadow rather than inferred from the branch, so the dump
	 * reports the state the GPU will actually see. */
	if (viewmodel)
	{
		r_vm_branch	= branch_taken;
		r_vm_model	= e->model->name;
		r_vm_mflags	= (unsigned int) e->model->flags;
		r_vm_drawflags	= (unsigned int) e->drawflags;
		r_vm_entalpha	= (unsigned int) e->alpha;
		r_vm_alpha	= model_constant_alpha;
		r_vm_blend	= R_GetBlend();
		r_vm_depthmask	= R_GetDepthMask();
		r_vm_fullbright	= false;
		R_GetDepthRange (&r_vm_depth_near, &r_vm_depth_far);

		/* A one-shot dump can only ever catch the weapon at rest, and
		 * the reports that matter are about the instant it fires --
		 * svc_set_view_flags can drop DRF_TRANSLUCENT onto cl.viewent
		 * for exactly the frames a projectile is in the air, which is
		 * indistinguishable from "the effect draws in front of the
		 * weapon" and lasts far too briefly to hit a key on.  Watch
		 * the recorded state instead and print only transitions, so
		 * the log holds the moment rather than a sample near it. */
		if (r_vm_watch.integer)
		{
			static const char *was_branch;
			static unsigned int was_drawflags = ~0u;
			static qboolean was_blend, was_depthmask, first = true;

			if (first || was_branch != r_vm_branch
			    || was_drawflags != r_vm_drawflags
			    || was_blend != r_vm_blend
			    || was_depthmask != r_vm_depthmask)
			{
				Con_Printf("vm: %-20s drawflags=0x%02x alpha=%.3f blend=%s depth=%s  %s\n",
					   r_vm_branch, r_vm_drawflags, r_vm_alpha,
					   r_vm_blend ? "ON " : "off",
					   r_vm_depthmask ? "ON " : "off",
					   r_vm_model);
				was_branch	= r_vm_branch;
				was_drawflags	= r_vm_drawflags;
				was_blend	= r_vm_blend;
				was_depthmask	= r_vm_depthmask;
				first		= false;
			}
		}
	}

	skinnum = e->skinnum;
	if (skinnum >= 100)
	{
		if (skinnum > 255)
			Sys_Error ("skinnum > 255");

		if (gl_extra_textures[skinnum - 100] == GL_UNUSED_TEXTURE) // Need to load it in
		{
			qpic_t		*stonepic;
			glpic_t		*gl;
			char		temp[80];

			q_snprintf (temp, sizeof(temp), "gfx/skin%d.lmp", skinnum);
			stonepic = Draw_CachePic(temp);
			gl = (glpic_t *)stonepic->data;
			gl_extra_textures[skinnum - 100] = gl->texnum;
		}

		R_BindTextureSlot (0, gl_extra_textures[skinnum - 100]);
	}
	else
	{
		int	anim = (int)(cl.time*10) & 3;

		if ((skinnum >= paliashdr->numskins) || (skinnum < 0))
		{
			Con_DPrintf ("%s: no such skin # %d on %s (has %d)\n",
				     __thisfunc__, skinnum,
				     e->model ? e->model->name : "<null>",
				     paliashdr->numskins);
			skinnum = 0;
		}
		R_BindTextureSlot (0, paliashdr->gl_texturenum[skinnum][anim]);

		// we can't dynamically colormap textures, so they are cached
		// seperately for the players.  Heads are just uncolored.
		if (e->colormap != vid.colormap && !gl_nocolors.integer)
		{
			if (e->model == player_models[0] ||
			    e->model == player_models[1] ||
			    e->model == player_models[2] ||
			    e->model == player_models[4] ||
			    e->model == player_models[3])
			{
				i = e - cl_entities - 1;
				if (i >= 0 && i < cl.maxclients)
				{
					R_BindTextureSlot (0, playertextures[i]);
				}
			}
		}
	}

	/* Material maps for this skin (uhexen2-4kcb).  The stone-skin branch above
	 * (skinnum >= 100) draws from gfx/skin*.lmp, which is not a model skin and
	 * has no sidecar to find, so it stays at rest.  R_SetupAliasFrame is what
	 * consumes this, through GL_ImmEnd on the immediate and instanced paths or
	 * the direct uniform push on the skeletal one. */
	if (skinnum >= 0 && skinnum < 100 && skinnum < paliashdr->numskins)
	{
		int	anim_mat = (int)(cl.time*10) & 3;

		R_SetAliasMaterial (paliashdr->gl_norm_texturenum[skinnum][anim_mat],
				    paliashdr->gl_gloss_texturenum[skinnum][anim_mat],
				    paliashdr->gl_orm[skinnum][anim_mat]);
	}
	else
		R_ClearAliasMaterial ();

	/* jsHexen2 TextEff chrome (#809): this entity's category, map and
	 * strength, read by every flush of the base pass below; cleared before
	 * the fullbright re-draw (the glow is emissive) and on the way out. */
	if (r_texeff_live)
		R_TextEff_SetAliasChrome (e);

	/* Once per draw, and both passes draw this pair: the glow has to sit on
	 * the blend the skin under it was drawn at. #493. */
	R_AliasResolveLerp (e, paliashdr, &lerp_prevpose, &lerp_pose, &lerp_blend);

	/* A skin with no opaque texels in it cannot occlude anything, and SoT
	 * draws its mist eight times over the same volume -- with depth writes
	 * on, each instance's own faint edge hard-rejects the next and the
	 * volume collapses into flat slabs.  Suppress the write for exactly
	 * this class.
	 *
	 * This is the content-driven, per-model opt-out uhexen2-t9uv asks for,
	 * NOT the blanket ban on depth writes for every blended alias draw --
	 * that was uhexen2-gwtq, and uhexen2-g842 reverted it because it cost
	 * weapons and attack effects their self-occlusion.  Those have solid
	 * skins and so are not soft-alpha; nothing outside this class changes.
	 * uhexen2-5zv5 */
	{
		qboolean soft = (e->model->flags & EF_HOLEY) && e->model->skin_soft_alpha;

		if (soft && !OIT_InPass())
			R_SetDepthMask (false);

		R_SetupAliasFrame (e, paliashdr, lerp_prevpose, lerp_pose, lerp_blend);

		if (soft && !OIT_InPass())
			R_SetDepthMask (true);
	}

	// Fullbright pass: render fullbright pixels with additive blending.
	// Skip for translucent models and inside the OIT pass (handled by
	// R_DrawAllGlows after OIT_End).
	if (gl_fullbrights.integer && skinnum < 100 && !OIT_InPass() &&
	    !((e->drawflags & DRF_TRANSLUCENT) ||
	      (e->model->flags & (EF_TRANSPARENT | EF_SPECIAL_TRANS)) ||
	      (e->alpha != ENTALPHA_DEFAULT && !ENTALPHA_OPAQUE(e->alpha))))
	{
		int anim_fb = (int)(cl.time*10) & 3;
		GLuint fb_tex;

		if (skinnum >= paliashdr->numskins || skinnum < 0)
			skinnum = 0;
		fb_tex = paliashdr->gl_fb_texturenum[skinnum][anim_fb];

		if (fb_tex && !r_fullbright.integer)
		{
			/* Push fullbright pass toward the camera in NDC so its
			 * depth always wins against the base pass even when the
			 * GLSL compiler reorders gl_Position math (Mesa ignores
			 * the invariant qualifier). Sign flips with reversed-Z:
			 * forward-Z wants smaller Z, reversed-Z wants larger Z.
			 * uhexen2-iir3. */
			float fb_offset = gl_clipcontrol_able ? 1.0f : -1.0f;
			R_BindTextureSlot (0, fb_tex);
			R_SetBlend (true);
			R_SetBlendFunc (GL_ONE, GL_ONE);	// additive
			R_SetDepthMask (false);
			R_SetPolygonOffsetFill (true, fb_offset, fb_offset);
			GL_SetAlphaThreshold(0.01f);

			/* Additive blend: fog must fade to black, or the fog color
			 * gets ADDED over the model's whole silhouette. GL_ImmEnd
			 * uploads r_fog_color, which this temporarily blacks. */
			Fog_StartAdditive ();

			/* The re-draw blends additively over a base pass that has
			 * already taken the dynamic light, and its vertex colour is
			 * a flat white the shader would then add to a second time.
			 * uhexen2-waum. */
			GL_SetAliasDlight (0.0f);
			/* Same argument for the relief: this pass adds a glow
			 * mask over a base pass that has already been shaded by
			 * the material, and its vertex colour is a flat white
			 * that carries no light for a highlight to be weighted
			 * by.  Running it again here would scale the glow by the
			 * relief and add the specular a second time.
			 * uhexen2-4kcb. */
			R_ClearAliasMaterial ();
			if (r_texeff_live)
				R_TextEff_ClearAliasChrome ();	/* #809, same reasoning */

			model_fullbright_pass = true;
			R_SetupAliasFrame (e, paliashdr, lerp_prevpose, lerp_pose, lerp_blend);
			model_fullbright_pass = false;
			if (viewmodel)
				r_vm_fullbright = true;

			Fog_StopAdditive ();

			R_SetPolygonOffsetFill (false, 0.0f, 0.0f);
			R_SetDepthMask (true);
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			R_SetBlend (false);
			GL_SetAlphaThreshold(0.01f);	/* restore default */
		}
	}

// restore params

	model_constant_alpha = 1.0f;

	/* Mirrors the branch chain's predicates exactly -- including the
	 * absence of any viewmodel exemption, which the chain above no longer
	 * has (uhexen2-lbkn).  These two predicate sets must be changed
	 * together: a restore that fires for a branch that never ran is how
	 * an EF_SPECIAL_TRANS viewmodel comes back with culling re-enabled
	 * that nothing had disabled. */
	if ((e->drawflags & DRF_TRANSLUCENT) ||
	    (e->model->flags & EF_SPECIAL_TRANS) ||
	    (e->model->flags & EF_TRANSPARENT) ||
	    (e->alpha != ENTALPHA_DEFAULT && !ENTALPHA_OPAQUE(e->alpha)))
	{
		if (!OIT_InPass())
			R_SetBlend (false);
	}

	if (e->model->flags & EF_SPECIAL_TRANS)
	{
		if (!OIT_InPass())
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		R_SetCull (true);
	}

	if ((e->model->flags & EF_HOLEY) && !e->model->skin_soft_alpha)
	{
		if (r_alphatocoverage.integer)
			R_SetAlphaToCoverage (false);
	}

	GL_SetAlphaThreshold(0.01f);	/* restore default */
	/* uhexen2-khsa r13 fixup: restore to 0 (preserve color.a) — that's
	 * the safer default for any subsequent immediate-mode batch that
	 * forgets to set this explicitly (e.g. translucent sprites).
	 * Confirmed-opaque paths set 1.0 explicitly when they need it. */
	GL_SetForceOpaqueAlpha(0.0f);
	/* Restore the caustics resting state.  gl_shader_alias is also the
	 * sprite / warp-poly / unlit-brush-poly program, and those call sites
	 * never touch this state — leaving it hot would leak the overlay onto
	 * them.  uhexen2-0gn3.
	 *
	 * Unconditional, though the set above is gated on caustics > 0.0f
	 * (uhexen2-9bte).  Nothing leaks today: `caustics` is assigned once at
	 * the top of the function and never reassigned, so set and reset read
	 * the same value and an entity either does both or neither.  What that
	 * safety rests on is the absence of any early return between the two.
	 * Writing the resting state unconditionally costs two stores to
	 * CPU-side shadow variables that the dirty-compare in GL_ImmEnd skips,
	 * and in exchange the pairing invariant stops being something the next
	 * `return` has to know about. */
	{
		float ident[16];
		Mat4_Identity(ident);
		GL_SetAliasCaustics(0.0f, 0.0f);
		GL_SetAliasModelMatrix(ident);
		GL_SetAliasDlight(0.0f);	/* uhexen2-waum, same reasoning */
		R_ClearAliasMaterial();		/* uhexen2-4kcb, same reasoning */
		if (r_texeff_live)
			R_TextEff_ClearAliasChrome ();	/* #809, same reasoning */
	}

	GL_PopMatrix();

	/* Projected mesh shadow — skipped inside the OIT pass, and for models
	 * r_noshadow_list excludes (MOD_NOSHADOW; flames, airborne projectiles). */
	if (r_shadows.integer && e != &cl.viewent && !OIT_InPass() &&
	    !(e->model->flags & MOD_NOSHADOW))
	{
		GL_PushMatrix();
		R_SetBlend (true);
		R_SetDepthMask (false);
		GL_DrawAliasShadow (e, paliashdr, lastposenum, lerp_prevpose, lerp_blend);
		R_SetDepthMask (true);
		R_SetBlend (false);
		GL_PopMatrix();
	}
}

//=============================================================================

typedef struct sortedent_s {
	entity_t	*ent;
	vec_t		len;
} sortedent_t;

static sortedent_t	cl_transvisedicts[MAX_VISEDICTS];
static sortedent_t	cl_transwateredicts[MAX_VISEDICTS];

static int			cl_numtransvisedicts;
static int			cl_numtranswateredicts;

/*
=============
Instanced alias model rendering (ES 3.0 compatible)
=============
*/

static alias_instance_t	alias_instances[MAX_ALIAS_INSTANCES];
static int		num_alias_instances;
/* alias_inst_view_proj — staging for the per-frame view-projection
 * uniform.  Was an SSBO header in the inst_ssbo prefix until uhexen2-8pc2
 * moved it out to a plain uniform mat4 (cleaner GL_Upload migration). */
static float		alias_inst_view_proj[16];
static alias_batch_t	alias_batches[MAX_ALIAS_BATCHES];
static int		num_alias_batches;
/* inst_ssbo removed in uhexen2-8pc2 — the streaming ring (gl_buffer.c)
 * provides per-frame storage with fence-guarded reuse, eliminating the
 * driver-implicit-sync hazard of the old static SSBO + glBufferSubData
 * pattern. */
static qboolean		inst_collected[MAX_VISEDICTS]; /* true if visedict was instanced */

/* Per-entity bookkeeping for shadow/batch passes after instanced draw */
typedef struct {
	entity_t	*ent;
	int		pose;
	int		prevpose;
	float		blend;
	GLuint		skin_tex;	/* resolved skin texture */
	GLuint		fb_tex;		/* fullbright texture (0 if none) */
	GLuint		norm_tex;	/* material sidecars, 0 if none (uhexen2-4kcb) */
	GLuint		gloss_tex;
	qboolean	orm;
} inst_entity_t;
static inst_entity_t	inst_entities[MAX_ALIAS_INSTANCES];
static int		num_inst_entities;

/* Sort key for batch grouping */
typedef struct {
	int	instance_idx;
	qmodel_t *model;
	GLuint	skin_tex;
	GLuint	fb_tex;
	GLuint	norm_tex;	/* uhexen2-4kcb */
	GLuint	gloss_tex;
	qboolean orm;
} inst_sort_t;

/*
=============
Brush-submodel batched rendering (uhexen2-mf45)

R_CollectBrushInstances walks visible brush entities, frustum-culls,
captures a per-entity (mvp, mv) matrix snapshot, and emits one
world_surf_key_t per visible surface tagged with (texture, instance,
firstIndex, count).  The collector writes opaque and SURF_DRAWFENCE
surfaces into separate key arrays — fence draws go through the same
shader with a tighter alpha threshold + optional A2C.

R_DrawBrushInstanced sorts the keys by (instance, texture, first), then
dispatches them through gl_shader_world (the same compiled program as
world surfaces) with per-entity glUniformMatrix4fv + per-(instance,
texture) run-coalesced glDrawElements.  Using the same shader as world
surfaces means within-shader invariant gl_Position covers coplanar joins
between brush ents and the world (drawbridge/ground, portcullis/wall
pocket) — no cross-shader 1-ULP depth drift, no polygon-offset backstop.

Special surfaces (sky / turb / underwater-with-warp) on a brush entity
fall back to the legacy R_DrawBrushModelSpecialOnly path.  Translucent
ents (DRF_TRANSLUCENT, ENTALPHA, EF_TRANSPARENT, MLS_ABSLIGHT) are
skipped here and rendered via R_DrawBrushModel from R_DrawEntitiesOnList
or R_DrawTransEntitiesOnList.
=============
*/

/* Cap matches MAX_VISEDICTS so dense maps don't silently truncate the
 * brush-entity instance list.  uhexen2-l0ac. */
#define MAX_WORLD_INSTANCES	MAX_VISEDICTS
/* Soft caps on per-frame surf-key arrays.  Sized large vs. observed
 * counts (a few hundred opaque, ~1k fence in dense maps); a hit on
 * either is silently dropped. */
#define MAX_WORLD_SURF_KEYS	32768
#define MAX_WORLD_SURF_KEYS_FENCE	8192

typedef struct {
	float	mvp[16];	/* projection * view * entity_transform —
				 * captured per-frame in R_CollectBrushInstances,
				 * applied per-instance via glUniformMatrix4fv. */
	float	mv[16];		/* view * entity_transform — used for u_modelview
				 * (eye-space fog distance). */
} world_instance_t;

static world_instance_t	world_instances[MAX_WORLD_INSTANCES];
static int		num_world_instances;

typedef struct {
	const texture_t *material;	/* resolved animation frame, including all sidecars */
	GLuint		tex;		/* gl_texturenum */
	GLuint		instance;	/* world_instances[] index */
	GLuint		first;		/* surf->vbo_firstindex */
	GLuint		count;		/* surf->vbo_numtris * 3 */
} world_surf_key_t;
static world_surf_key_t	world_surf_keys[MAX_WORLD_SURF_KEYS];
static int		num_world_surf_keys;
static world_surf_key_t	world_surf_keys_fence[MAX_WORLD_SURF_KEYS_FENCE];
static int		num_world_surf_keys_fence;

/* r_speeds counters: surface counts dispatched by the brush-ent passes.
 * Reset in R_DrawEntitiesOnList; written in R_DrawBrushInstanced;
 * read by the format printer. */
int			rprof_brush_inst_opaque;
int			rprof_brush_inst_fence;
/* Track which brush entities still need legacy R_DrawBrushModel for
 * special (sky/turb/underwater-warp) surfaces. */
static qboolean		world_inst_collected[MAX_VISEDICTS];
static qboolean		world_inst_needs_legacy[MAX_VISEDICTS];

extern qboolean		R_CullBox (vec3_t mins, vec3_t maxs);
extern void		R_MarkLights (dlight_t *light, int lnum, mnode_t *node, const entity_t *ent);
extern int		c_brush_polys;
extern GLuint		world_vao;
extern GLuint		world_ibo;
extern GLuint		lm_atlas_texture;
extern qboolean		lm_atlas_enabled;
/* No LM_BLOCK_WIDTH/HEIGHT or lightmaps[] mirror here: both were unused
 * copies of gl_rsurf.c internals, and the 128 they hardcoded silently went
 * stale when the page size changed.  Anything needing page geometry should
 * go through gl_rsurf.c rather than re-declare it.  uhexen2-vfvh. */
extern int		d_lightstylevalue[256];
extern int		r_framecount;
extern void		R_BuildLightMap_Public (msurface_t *surf, byte *dest, int stride);
extern void		LM_ExpandDirtyRect (int lmnum, int x, int y, int w, int h);
/* The above two have static linkage in gl_rsurf.c; we'll wire them
 * via a small "do lightmap rebuild" helper added there. */
extern void		R_LightmapRebuildIfDirty (msurface_t *s);
extern texture_t	*R_TextureAnimation (entity_t *e, texture_t *base);

/* Used only by R_DrawBrushInstanced, whose body is compiled out on the ES
 * tier — same guard as its only caller.  uhexen2-ol6o. */
#ifndef USE_GLES
static int world_surf_key_cmp (const void *a, const void *b)
{
	const world_surf_key_t *sa = (const world_surf_key_t *)a;
	const world_surf_key_t *sb = (const world_surf_key_t *)b;
	/* Sort by (instance, texture, firstIndex).  Iterating per-instance
	 * lets us upload mvp/modelview uniforms once per entity, then walk
	 * its surfaces grouped by texture.  Critical: brush ents now run
	 * through gl_shader_world (not _inst) so within-shader gl_Position
	 * invariance covers BOTH world surfaces and brush-ent surfaces at
	 * coplanar joins (uhexen2-mf45). */
	if (sa->instance != sb->instance)
		return (sa->instance < sb->instance) ? -1 : 1;
	if (sa->tex != sb->tex)
		return (sa->tex < sb->tex) ? -1 : 1;
	if (sa->first != sb->first)
		return (sa->first < sb->first) ? -1 : 1;
	return 0;
}
#endif	/* !USE_GLES */

extern cvar_t r_brush_inst;

qboolean R_BrushInst_Available (void)
{
#ifdef USE_GLES
	/* R_DrawBrushInstanced's whole body is compiled out on the ES tier —
	 * it wants SSBO-fed instance data and the GL 4.3 world programs, and
	 * ES 3.0 has neither.  Claiming the path is available anyway made
	 * R_DrawEntitiesOnList take the instanced branch, collect every brush
	 * entity, mark it as not needing legacy, call an empty function, and
	 * skip the fallback walk — so doors, platforms, buttons and func_walls
	 * were never drawn at all.  Not subtle once you can see it: on demo1
	 * the carved wall panel is simply absent and you look through it.
	 *
	 * The legacy per-entity R_DrawBrushModel walk is tier-agnostic and
	 * already reachable as the r_brush_inst=0 path, so refusing here is
	 * the whole fix.  r_brush_inst stays registered and archived — it just
	 * has no effect on this tier.  uhexen2-gool. */
	return false;
#else
	return r_brush_inst.integer != 0 &&
	       gl_shader_world.program != 0 &&
	       world_vao && world_ibo && lm_atlas_enabled && lm_atlas_texture;
#endif
}

void R_CollectBrushInstances (void)
{
	int		i, k, s_idx;
	entity_t	*e;
	qmodel_t	*clmodel;
	vec3_t		mins, maxs;
	float		modelorg_local[3];
	qboolean	rotated;

	num_world_instances = 0;
	num_world_surf_keys = 0;
	num_world_surf_keys_fence = 0;
	memset(world_inst_collected, 0, sizeof(world_inst_collected));
	memset(world_inst_needs_legacy, 0, sizeof(world_inst_needs_legacy));

	for (i = 0; i < cl_numvisedicts; i++)
	{
		float fwd[3], rt[3], up[3];
		entity_t *eview;
		brush_render_state_t render_state;

		e = cl_visedicts[i];
		if (!e->model || e->model->type != mod_brush)
			continue;

		/* Skip ents the instanced path can't handle: translucent
		 * (drawn via R_DrawTransEntitiesOnList), abslight (uniform
		 * intensity instead of lightmap × tex), and EF_TRANSPARENT
		 * (whole-entity blend).  These leave world_inst_collected[i]
		 * false, and the post-instance walk in R_DrawEntitiesOnList
		 * routes the latter two to the full legacy R_DrawBrushModel
		 * since they're opaque (the trans-edicts pass only sees
		 * actually-translucent ents). */
		render_state = R_BrushEntityRenderState(e,
			BRUSH_SURFACE_REGULAR, 1.0f);
		if (!render_state.visible || render_state.translucent)
			continue;
		if ((e->drawflags & MLS_MASKIN) != MLS_NONE)
			continue;	/* MLS_ABSLIGHT/FULLBRIGHT/POWERMODE/TORCH/TOTALDARK
					 * all need the per-surface intensity treatment that
					 * R_RenderBrushPoly provides — fast path would multiply
					 * the lightmap atlas instead.  uhexen2-j7rp. */
		if (e->model->flags & EF_TRANSPARENT)
			continue;

		clmodel = e->model;
		if (e->angles[0] || e->angles[1] || e->angles[2])
		{
			rotated = true;
			for (k = 0; k < 3; k++)
			{
				mins[k] = e->origin[k] - clmodel->radius;
				maxs[k] = e->origin[k] + clmodel->radius;
			}
		}
		else
		{
			rotated = false;
			VectorAdd (e->origin, clmodel->mins, mins);
			VectorAdd (e->origin, clmodel->maxs, maxs);
		}
		if (R_CullBox (mins, maxs))
			continue;

		/* Compute model-space view origin for backface culling */
		VectorSubtract (r_refdef.vieworg, e->origin, modelorg_local);
		if (rotated)
		{
			vec3_t tmp;
			VectorCopy (modelorg_local, tmp);
			AngleVectors (e->angles, fwd, rt, up);
			modelorg_local[0] =  DotProduct (tmp, fwd);
			modelorg_local[1] = -DotProduct (tmp, rt);
			modelorg_local[2] =  DotProduct (tmp, up);
		}

		/* Mark dlights against this submodel's BSP — only when
		 * a dlight is actually live this frame.  Skipped entirely when
		 * the froxel grid is shading the world programs these surfaces
		 * draw through; see the twin of this loop in gl_rsurf.c's
		 * R_DrawBrushModel.  uhexen2-26bm.  gl_flashblend draws dlights as
		 * blobs instead, so it marks nothing here either, as the twin does. */
		if (clmodel->firstmodelsurface != 0 && !gl_flashblend.integer &&
		    !R_LightCluster_ShadesWorld ())
		{
			for (k = 0; k < MAX_DLIGHTS; k++)
			{
				dlight_t tdl;
				if (cl_dlights[k].die < cl.time || !cl_dlights[k].radius)
					continue;
				/* Into model space, moved as well as rotated: see
				 * R_DlightModelOrigin (GitHub #495). */
				tdl = cl_dlights[k];
				R_DlightModelOrigin (e, cl_dlights[k].origin, tdl.origin);
				R_MarkLights (&tdl, k,
				    clmodel->nodes + clmodel->hulls[0].firstclipnode, e);
			}
		}

		/* Compute the world matrix.  R_RotateForEntity does:
		 *   T(origin) * Rz(yaw) * Ry(-pitch) * Rx(-roll)
		 * Bake that into a 3x4 (transposed mat3x4) row-major. */
		if (num_world_instances >= MAX_WORLD_INSTANCES)
			break;
		eview = e;
		{
			float saved_pitch = e->angles[0];
			float saved_roll  = e->angles[2];
			float mv_save[16];
			world_instance_t *winst = &world_instances[num_world_instances];

			GL_GetModelview (mv_save);
			eview->angles[0] = -saved_pitch;
			eview->angles[2] = -saved_roll;
			/* Match the legacy R_DrawBrushModel z-fight workaround:
			 * shift origin by DIST_EPSILON before applying the
			 * entity transform so brush-entity surfaces don't co-
			 * plane with the world.  Restore origin after. */
			if (gl_zfix.integer)
			{
				eview->origin[0] -= DIST_EPSILON;
				eview->origin[1] -= DIST_EPSILON;
				eview->origin[2] -= DIST_EPSILON;
			}
			/* Post-multiply the entity transform onto the current
			 * view matrix so MV becomes view * entity_transform =
			 * entity-modelview, matching what the legacy
			 * R_DrawBrushModel passes as u_modelview. */
			R_RotateForEntity (eview);
			if (gl_zfix.integer)
			{
				eview->origin[0] += DIST_EPSILON;
				eview->origin[1] += DIST_EPSILON;
				eview->origin[2] += DIST_EPSILON;
			}
			eview->angles[0] = saved_pitch;
			eview->angles[2] = saved_roll;

			/* Capture mv = view * entity_transform and
			 * mvp = projection * mv.  Pre-multiplying on the CPU
			 * gives the shader a single mat4×vec4 multiply for
			 * gl_Position — bit-identical to the legacy world
			 * shader, so depth doesn't flicker on moving ents. */
			GL_GetModelview (winst->mv);
			GL_GetMVP       (winst->mvp);
			GL_LoadMatrixf  (mv_save);
		}
		int instance_idx = num_world_instances++;
		world_inst_collected[i] = true;

		/* Walk surfaces: accept opaque + fence, mark remaining
		 * special flags (sky/turb/underwater) so the legacy pass
		 * renders them.  No CPU backface test — for rotating brush
		 * ents (drawbridges, pendulums) the dot-vs-BACKFACE_EPSILON
		 * test flips frame-to-frame on near-tangent surfaces, which
		 * read as texture popping when those surfaces wink in/out
		 * of the MDI dispatch.  Backface triangles waste rasterizer
		 * work but the cost is negligible compared to the popping. */
		{
			msurface_t *psurf = &clmodel->surfaces[clmodel->firstmodelsurface];
			for (s_idx = 0; s_idx < clmodel->nummodelsurfaces; s_idx++, psurf++)
			{
				int spec = psurf->flags &
					(SURF_DRAWSKY | SURF_DRAWTURB |
					 SURF_DRAWFENCE | SURF_UNDERWATER);
				qboolean is_fence;

				if (spec & (SURF_DRAWSKY | SURF_DRAWTURB |
					    SURF_UNDERWATER))
				{
					world_inst_needs_legacy[i] = true;
					continue;
				}
				is_fence = (spec & SURF_DRAWFENCE) != 0;

				if (psurf->vbo_numtris <= 0)
					continue;

				R_LightmapRebuildIfDirty (psurf);

				if (is_fence)
				{
					if (num_world_surf_keys_fence >= MAX_WORLD_SURF_KEYS_FENCE)
						continue;
					{
						texture_t *t = R_TextureAnimation (e, psurf->texinfo->texture);
						world_surf_key_t *wsk = &world_surf_keys_fence[num_world_surf_keys_fence++];
						wsk->tex      = t->gl_texturenum;
						wsk->material = t;
						wsk->instance = instance_idx;
						wsk->first    = psurf->vbo_firstindex;
						wsk->count    = psurf->vbo_numtris * 3;
					}
				}
				else
				{
					if (num_world_surf_keys >= MAX_WORLD_SURF_KEYS)
						break;
					{
						texture_t *t = R_TextureAnimation (e, psurf->texinfo->texture);
						world_surf_key_t *wsk = &world_surf_keys[num_world_surf_keys++];
						wsk->tex      = t->gl_texturenum;
						wsk->material = t;
						wsk->instance = instance_idx;
						wsk->first    = psurf->vbo_firstindex;
						wsk->count    = psurf->vbo_numtris * 3;
					}
				}
			}
		}
	}

}

/* Walk a sorted-by-(instance, texture, first) key array, writing the
 * per-instance mvp/mv to VertParams once per entity, binding each texture
 * once per (instance, texture) group, and run-coalescing contiguous
 * (firstIndex, count) ranges into single glDrawElements calls.  Used
 * twice — once for the opaque pass, once for the fence pass.  Reuses
 * gl_shader_world (the same shader as world surfaces) so within-shader
 * invariant gl_Position covers both world and brush-ent draws — no
 * cross-shader z-fight, no polygon-offset backstop needed. */
#ifndef USE_GLES
static void R_DispatchBrushInstancedPass (
	const world_surf_key_t *keys, int num_keys, float alpha_threshold)
{
	/* Draws with whichever world program the caller bound; since #450 W1
	 * nothing here is per-program, so the program is not a parameter.  The
	 * pass's alpha threshold is: the two programs share one block set. */
	extern float r_fog_density;
	extern float r_fog_color[3];
	int i = 0;
	while (i < num_keys)
	{
		GLuint inst = keys[i].instance;
		/* The fragment set (#450 W2) -- the fog, alpha threshold and forced
		 * opaque alpha the caller used to upload by hand, and the one world
		 * overbright (R_WorldOverbright, #489) -- and sworld_vert's pair from
		 * VertParams (W1), once per instance. Per-texture material
		 * bindings flush their own WorldFrag changes. */
		R_SetWorldFrag (r_fog_density, r_fog_color, alpha_threshold, 1.0f,
				R_WorldOverbright (), 0.0f, 0.0f);
		R_SetMVP (world_instances[inst].mvp);
		R_SetModelView (world_instances[inst].mv);
		R_FlushUniforms ();
		while (i < num_keys && keys[i].instance == inst)
		{
			GLuint cur_tex = keys[i].tex;
			const texture_t *t = keys[i].material;
			/* Bind the fullbright mask at TU2 first so the matching
			 * sworld_frag sample picks it up for this (instance, tex)
			 * group, then the diffuse at TU0.  uhexen2-61bb. */
			R_BindTextureSlot (2, t->gl_fb_texturenum ? t->gl_fb_texturenum : gl_null_fb_texture);
			R_BindTextureSlot (0, cur_tex);
			GL_BindMaterialMaps (t);
			while (i < num_keys && keys[i].instance == inst &&
			       keys[i].material == t)
			{
				GLuint run_first = keys[i].first;
				GLuint run_count = keys[i].count;
				i++;
				while (i < num_keys && keys[i].instance == inst &&
				       keys[i].material == t &&
				       keys[i].first == run_first + run_count)
				{
					run_count += keys[i].count;
					i++;
				}
				R_DrawElements(GL_TRIANGLES, run_count, GL_UNSIGNED_INT,
				    (void *)((size_t)run_first * sizeof(unsigned int)));
				c_brush_polys++;
			}
		}
	}
}
#endif	/* !USE_GLES */

void R_DrawBrushInstanced (void)
{
#ifndef USE_GLES
	/* Two programs, identical uniform layout: opaque variant carries
	 * layout(early_fragment_tests) for Hi-Z, cutout variant carries
	 * the discard for fence textures.  uhexen2-5c6r. */
	glprogram_t *prog_opaque = &gl_shader_world_opaque;
	glprogram_t *prog_cutout = &gl_shader_world;

	if (!prog_opaque->program || !prog_cutout->program ||
	    num_world_instances == 0 ||
	    (num_world_surf_keys == 0 && num_world_surf_keys_fence == 0))
		return;

	/* Sort by (instance, texture, firstIndex) — see world_surf_key_cmp. */
	if (num_world_surf_keys > 0)
		qsort (world_surf_keys, num_world_surf_keys,
		       sizeof(world_surf_keys[0]), world_surf_key_cmp);
	if (num_world_surf_keys_fence > 0)
		qsort (world_surf_keys_fence, num_world_surf_keys_fence,
		       sizeof(world_surf_keys_fence[0]), world_surf_key_cmp);

	rprof_brush_inst_opaque = num_world_surf_keys;
	rprof_brush_inst_fence  = num_world_surf_keys_fence;

	/* Flush lightmap dirty rects produced by R_CollectBrushInstances —
	 * R_LightmapRebuildIfDirty marks them but R_UpdateLightmaps already
	 * ran before the world phase.  Without this second upload, brush
	 * ents sample last frame's atlas. */
	{
		extern void R_UpdateLightmaps (qboolean Translucent);
		R_UpdateLightmaps (false);
	}

	/* Bind world VAO + WORLD shader (not _inst!) + lightmap atlas +
	 * fog uniforms.  Using gl_shader_world here is the entire point
	 * of uhexen2-mf45: same compiled program for world and brush ents
	 * means the GLSL compiler emits identical instructions for both,
	 * and within-shader invariant gl_Position covers coplanar joins
	 * (drawbridge plank vs. ground, portcullis vs. wall pocket).
	 * gl_shader_world_opaque shares vert+uniform layout with gl_shader_world
	 * so the same invariance covers cross-program coplanar joins too. */
	R_BindVertexArray(world_vao);
	R_VertexAttrib4f(ATTR_COLOR, 1.0f, 1.0f, 1.0f, 1.0f);
	/* Lightmap atlas at TU1, and TU2 seeded with the null fullbright
	 * sentinel.  R_DispatchBrushInstancedPass rebinds TU2 per (instance,
	 * texture) group using the per-key fb_tex stored by
	 * R_CollectBrushInstances, so any brush ent that wraps a miptex with
	 * fullbright pixels (e.g. a torch tex on a func_train) gets the same
	 * additive contribution as the matching world surface.  uhexen2-61bb. */
	{
		const GLuint	units12[2] = { lm_atlas_texture, gl_null_fb_texture };
		R_BindTextures (1, 2, units12);
	}

	/* Optional polygon offset — kept as a tunable safety net (default 0).
	 * With the shader unified, no offset should be needed; bumping the
	 * cvar lets us A/B verify if any residual z-fight remains. */
	if (r_brush_inst_offset.value != 0.0f)
	{
		float mag = r_brush_inst_offset.value;
		float fb_offset = gl_clipcontrol_able ? mag : -mag;
		R_SetPolygonOffsetFill (true, fb_offset, fb_offset);
	}

	/* Opaque pass: opaque program (early_fragment_tests), threshold near
	 * zero (unread -- the shader has no discard), no A2C.  uhexen2-khsa r13:
	 * world opaque passes force fragColor.a=1. */
	if (num_world_surf_keys > 0)
	{
		R_UseProgram (prog_opaque->program);
		R_DispatchBrushInstancedPass(world_surf_keys, num_world_surf_keys, 0.01f);
	}

	/* Fence pass: cutout program (has discard), threshold 0.666, optional
	 * A2C.  uhexen2-khsa r13: surviving fence/cutout fragments are opaque
	 * (the alpha-test discard killed transparent ones), so the forced
	 * fragColor.a=1 holds here too. */
	if (num_world_surf_keys_fence > 0)
	{
		R_UseProgram (prog_cutout->program);
		if (r_alphatocoverage.integer)
			R_SetAlphaToCoverage (true);
		R_DispatchBrushInstancedPass(world_surf_keys_fence, num_world_surf_keys_fence, 0.666f);
		if (r_alphatocoverage.integer)
			R_SetAlphaToCoverage (false);
	}

	if (r_brush_inst_offset.value != 0.0f)
	{
		R_SetPolygonOffsetFill (false, 0.0f, 0.0f);
	}

	R_BindVertexArray(0);
	R_UseProgram (0);
#endif /* !USE_GLES */
}

qboolean R_BrushInst_WasCollected (int visedict_idx)
{
	if (visedict_idx < 0 || visedict_idx >= MAX_VISEDICTS)
		return false;
	return world_inst_collected[visedict_idx];
}

qboolean R_BrushInst_NeedsLegacy (int visedict_idx)
{
	if (visedict_idx < 0 || visedict_idx >= MAX_VISEDICTS)
		return false;
	return world_inst_needs_legacy[visedict_idx];
}

static int inst_sort_cmp (const void *a, const void *b)
{
	const inst_sort_t *sa = (const inst_sort_t *)a;
	const inst_sort_t *sb = (const inst_sort_t *)b;
	if (sa->model != sb->model)
		return (sa->model < sb->model) ? -1 : 1;
	if (sa->skin_tex != sb->skin_tex)
		return (sa->skin_tex < sb->skin_tex) ? -1 : 1;
	return 0;
}

/*
=============
R_CollectAliasInstance

Compute per-entity data and add to the instance list.
Returns true if the entity was collected, false if it should
be drawn the traditional way (translucent, special, etc.)
=============
*/
static qboolean R_CollectAliasInstance (entity_t *e)
{
	alias_instance_t *inst;
	alias_gpu_mesh_t *gm;
	aliashdr_t	*paliashdr;
	qmodel_t	*clmodel;
	vec3_t		mins, maxs;
	int		mls, lnum, skinnum, anim;
	int		pose, prevpose;
	qboolean	sampled = false;
	float		lerpfrac, add, entScale;
	float		xyfact = 1.0, zfact = 1.0;
	/* Switch fall-throughs below leave these uninitialized when
	 * drawflags has unrecognized bits — gcc -Wmaybe-uninitialized
	 * warns under aggressive inlining. */
	float		tscale[3] = {0,0,0}, torigin[3] = {0,0,0};
	float		world[16], saved_mv[16];
	vec3_t		dist;
	byte		cs;

	if (num_alias_instances >= MAX_ALIAS_INSTANCES)
		return false;

	clmodel = e->model;
	if (!clmodel)
		return false;

	/* r_entdist: beyond it, leave the entity to the legacy loop, which
	 * applies the same cull (R_DrawEntitiesOnList).  The instanced path
	 * used to draw it regardless.  GitHub #174 (a). */
	if (r_entdist.value > 0 && e != &cl_entities[cl.viewentity])
	{
		float dx = e->origin[0] - r_origin[0];
		float dy = e->origin[1] - r_origin[1];
		float dz = e->origin[2] - r_origin[2];
		if (dx*dx + dy*dy + dz*dz > r_entdist.value * r_entdist.value)
			return false;
	}

	/* Skip translucent / special blend entities — drawn separately.
	 * Must match the item_trans check in R_DrawEntitiesOnList. */
	if ((e->drawflags & DRF_TRANSLUCENT) ||
	    (clmodel->flags & (EF_TRANSPARENT | EF_HOLEY | EF_SPECIAL_TRANS)) ||
	    (e->alpha != ENTALPHA_DEFAULT && !ENTALPHA_OPAQUE(e->alpha)))
		return false;

	/* Skip viewmodel — drawn separately with FOV compensation */
	if (e == &cl.viewent)
		return false;

	/* TextEff chrome (#809): the immediate path computes the chrome uv from
	 * each vertex's normal, which an MDL instance record does not carry
	 * (only the anorm index for the shadedots lookup), so a chrome model
	 * takes R_DrawAliasModel instead.  Never true with r_chrome 0. */
	if (r_texeff_live && R_TextEff_ChromeWanted (clmodel))
		return false;

	/* The instanced draw picks one program, affine or not, for every batch.
	 * A model R_AliasWarp exempts while the warp is on goes to the legacy
	 * path, which decides per entity. */
	if (R_SoftEmuMdlWarp() && !R_AliasWarp(e))
		return false;

	/* Skip entities with special skin handling (extra textures,
	 * player colormaps) — drawn via R_DrawAliasModel instead. */
	if (e->skinnum >= 100 ||
	    (e->colormap != vid.colormap && !gl_nocolors.integer))
		return false;

	/* Frustum cull */
	VectorAdd(e->origin, clmodel->mins, mins);
	VectorAdd(e->origin, clmodel->maxs, maxs);
	if (R_CullBox(mins, maxs))
		return true;	/* culled, but don't fall back to non-instanced */

	/* Legacy LOD cull (radius * radius * 40000) removed — see the
	 * matching note in the phase-2 alias loop.  Ironwail doesn't
	 * have one and the threshold was too aggressive on dense maps.
	 * uhexen2-l0ac. */

	paliashdr = Mod_AliasForDraw (clmodel);
	gm = GL_GetAliasGPUMesh(paliashdr);
	/* GL_MakeAliasGPUMesh builds one pose buffer per mesh, ssbo_pose for
	 * PV_QUAKE1 and ssbo_pose_md3 for PV_MD3, so admit a mesh on its own
	 * format's.  Testing ssbo_pose alone kept every .md3 out, and with it
	 * the MD3 arms of both passes in R_DrawAliasInstanced.  A skeletal mesh
	 * (PV_IQM) has neither and stays with R_DrawAliasModel, which skins it
	 * on the GPU through GL_DrawAliasSkeletal.  GitHub #492. */
	if (!gm || !gm->valid || gm->poseverttype == PV_IQM ||
	    !(gm->poseverttype == PV_MD3 ? gm->ssbo_pose_md3 : gm->ssbo_pose))
		return false;

	/* A lazy mesh rebuild (e.g. after vid_restart) must publish the new
	 * slot too. Texture uploads can move or evict the CPU header while
	 * collecting other models, but only a reload releases this GPU slot,
	 * and that reload publishes its replacement on the same model. */
	clmodel->gpu_mesh_slot = paliashdr->gpu_mesh;
	clmodel->gpu_mesh_slot_gen = paliashdr->gpu_mesh_gen;

	/* --- Lighting (same as R_DrawAliasModel) --- */
	VectorCopy(e->origin, r_entorigin);
	VectorSubtract(r_origin, r_entorigin, modelorg);

	if (r_shadows.integer)
		AliasModelGetLightInfo(e);

	/* Mirror of the flag R_DrawAliasModel's chain sets, for the mirror of
	 * that chain below.  It rides to the shader in the instance record
	 * rather than in a uniform, because one instanced draw call batches
	 * entities from DIFFERENT arms of this chain and only this one takes
	 * dynamic light.  uhexen2-waum. */
	model_dlight_gpu = false;

	mls = e->drawflags & MLS_MASKIN;
	if ((clmodel->flags & EF_ROTATE) ||
	    (R_GetPimpFlags(e, NULL) & (EF_SPIN | EF_FLOAT)))
	{
		ambientlight = shadelight =
		lightcolor[0] = lightcolor[1] = lightcolor[2] =
			60 + 34 + sin(e->origin[0] + e->origin[1] + (cl.time*3.8)) * 34;
	}
	else if (mls == MLS_ABSLIGHT)
	{
		lightcolor[0] = lightcolor[1] = lightcolor[2] =
		ambientlight = shadelight = e->abslight;
	}
	else if (mls != MLS_NONE)
	{
		lightcolor[0] = lightcolor[1] = lightcolor[2] =
		ambientlight = shadelight = d_lightstylevalue[24+mls]/2;
	}
	else
	{
		sampled = true;
		AliasModelSampleLight (e);

		/* See the twin of this loop in R_DrawAliasModel for why it stands
		 * down and what that costs.  uhexen2-waum. */
		model_dlight_gpu = R_LightCluster_ShadesAlias ();

		for (lnum = 0; !model_dlight_gpu && lnum < MAX_DLIGHTS; lnum++)
		{
			if (cl_dlights[lnum].die >= cl.time)
			{
				VectorSubtract(e->origin, cl_dlights[lnum].origin, dist);
				add = cl_dlights[lnum].radius - VectorLengthFast(dist);
				/* not through a wall (GitHub #97 P2, r_dlightvis.c).  Not
				 * while the GPU grid lights the world (r_lightclusters 1
				 * with r_lightclusters_models 0): it still lights through
				 * walls until P4, and a model must not disagree with it */
				if (add > 0 && r_dlight_occlusion.integer >= 1 &&
				    !R_LightCluster_ShadesWorld () &&
				    !R_DlightVis_Entity (lnum, e))
					add = 0;
				if (add > 0)
				{
					if (cl_dlights[lnum].dark)
					{
						ambientlight -= add;
						if (ambientlight < 0) ambientlight = 0;
						lightcolor[0] -= cl_dlights[lnum].color[0] * add;
						if (lightcolor[0] < 0) lightcolor[0] = 0;
						lightcolor[1] -= cl_dlights[lnum].color[1] * add;
						if (lightcolor[1] < 0) lightcolor[1] = 0;
						lightcolor[2] -= cl_dlights[lnum].color[2] * add;
						if (lightcolor[2] < 0) lightcolor[2] = 0;
					}
					else
					{
						ambientlight += add;
						lightcolor[0] += cl_dlights[lnum].color[0] * add;
						lightcolor[1] += cl_dlights[lnum].color[1] * add;
						lightcolor[2] += cl_dlights[lnum].color[2] * add;
					}
				}
			}
		}

		/* Ironwail-style: only clamp when overbright is OFF.  uhexen2-f29y. */
		if (!gl_overbright_models.integer)
		{
			int i;
			if (ambientlight > 128) ambientlight = 128;
			if (ambientlight + shadelight > 192)
				shadelight = 192 - ambientlight;
			for (i = 0; i < 3; i++)
				if (lightcolor[i] > 192) lightcolor[i] = 192;
		}

		/* uhexen2-khsa: Ironwail-style RGB-sum minlight floor.  Mirror of
		 * the legacy path above so instanced + non-instanced alias draws
		 * see the same floor.  Applied after dlights, before /200. */
		if (r_alias_minlight.value > 0.0f)
		{
			float minlight = r_alias_minlight.value;
			float sum = lightcolor[0] + lightcolor[1] + lightcolor[2];
			if (sum < minlight)
			{
				float lift = (minlight - sum) / 3.0f;
				lightcolor[0] += lift;
				lightcolor[1] += lift;
				lightcolor[2] += lift;
				if (ambientlight < minlight / 3.0f)
					ambientlight = minlight / 3.0f;
				if (shadelight < minlight / 3.0f)
					shadelight = minlight / 3.0f;
			}
		}
	}

	R_AliasFinishLight (e, sampled);

	/* --- Build world matrix with scale/origin baked in --- */
	/* Save current modelview (which is the VIEW matrix), load identity,
	 * apply entity rotation, bake in scale_origin + scale, read result. */
	GL_GetModelview(saved_mv);
	GL_LoadIdentity();
	R_RotateForEntity2(e);

	/* Compute per-entity scale/origin (handles Hexen II entity scaling) */
	if (e->scale != 0 && e->scale != 100)
	{
		entScale = (float)e->scale / 100.0f;
		switch (e->drawflags & SCALE_TYPE_MASKIN)
		{
		default:	/* 24, both type bits: undefined; read as 0 (#174 f) */
		case SCALE_TYPE_UNIFORM:
			tscale[0] = paliashdr->scale[0]*entScale;
			tscale[1] = paliashdr->scale[1]*entScale;
			tscale[2] = paliashdr->scale[2]*entScale;
			xyfact = zfact = (entScale-1.0)*127.95;
			break;
		case SCALE_TYPE_XYONLY:
			tscale[0] = paliashdr->scale[0]*entScale;
			tscale[1] = paliashdr->scale[1]*entScale;
			tscale[2] = paliashdr->scale[2];
			xyfact = (entScale-1.0)*127.95;
			zfact = 1.0;
			break;
		case SCALE_TYPE_ZONLY:
			tscale[0] = paliashdr->scale[0];
			tscale[1] = paliashdr->scale[1];
			tscale[2] = paliashdr->scale[2]*entScale;
			xyfact = 1.0;
			zfact = (entScale-1.0)*127.95;
			break;
		}
		switch (e->drawflags & SCALE_ORIGIN_MASKIN)
		{
		default:	/* 96, both origin bits: undefined; read as 0 (#174 f) */
		case SCALE_ORIGIN_CENTER:
			torigin[0] = paliashdr->scale_origin[0]-paliashdr->scale[0]*xyfact;
			torigin[1] = paliashdr->scale_origin[1]-paliashdr->scale[1]*xyfact;
			torigin[2] = paliashdr->scale_origin[2]-paliashdr->scale[2]*zfact;
			break;
		case SCALE_ORIGIN_BOTTOM:
			torigin[0] = paliashdr->scale_origin[0]-paliashdr->scale[0]*xyfact;
			torigin[1] = paliashdr->scale_origin[1]-paliashdr->scale[1]*xyfact;
			torigin[2] = paliashdr->scale_origin[2];
			break;
		case SCALE_ORIGIN_TOP:
			torigin[0] = paliashdr->scale_origin[0]-paliashdr->scale[0]*xyfact;
			torigin[1] = paliashdr->scale_origin[1]-paliashdr->scale[1]*xyfact;
			torigin[2] = paliashdr->scale_origin[2]-paliashdr->scale[2]*zfact*2.0;
			break;
		}
	}
	else
	{
		VectorCopy(paliashdr->scale, tscale);
		VectorCopy(paliashdr->scale_origin, torigin);
	}

	/* Floating motion */
	if ((clmodel->flags & EF_ROTATE) ||
	    (R_GetPimpFlags(e, NULL) & EF_FLOAT))
		torigin[2] += sin(e->origin[0] + e->origin[1] + (cl.time*3)) * 5.5;

	/* Bake scale_origin and scale into the world matrix:
	 * world = EntityRot * Translate(torigin) * Scale(tscale) */
	GL_Translatef(torigin[0], torigin[1], torigin[2]);
	GL_Scalef(tscale[0], tscale[1], tscale[2]);
	GL_GetModelview(world);

	/* Restore the VIEW matrix */
	GL_LoadMatrixf(saved_mv);

	/* --- Resolve pose and lerp --- */
	{
		float blend_f;
		R_AliasResolveLerp (e, paliashdr, &prevpose, &pose, &blend_f);
		lerpfrac = blend_f;	/* 0 = prev, 1 = curr (semantic matches shader's mix(v1, v0, blend)) */
	}

	/* --- Resolve skin texture --- */
	skinnum = e->skinnum;
	if (skinnum >= paliashdr->numskins || skinnum < 0)
		skinnum = 0;
	anim = (int)(cl.time * 10) & 3;

	/* --- Fill instance data (80 bytes) --- */
	inst = &alias_instances[num_alias_instances];
	Mat4_Transpose4x3(world, inst->worldmatrix);

	/* Store light color.  lightcolor already has full intensity from
	 * R_LightPointColor — don't multiply by shadelight (the CPU path also
	 * skips shadelight). */
	cs = e->colorshade;
	if (cs)
	{
		inst->light_color[0] = lightcolor[0] * RTint[cs];
		inst->light_color[1] = lightcolor[1] * GTint[cs];
		inst->light_color[2] = lightcolor[2] * BTint[cs];
	}
	else
	{
		VectorCopy(lightcolor, inst->light_color);
	}

	inst->alpha = 1.0f;
	/* R_AliasResolveLerp already clamps blend to [0, 1] — GLSL mix()
	 * extrapolates outside this range and would fling vertices outward
	 * from the entity origin (uhexen2-iir3).  Shader does mix(v1, v0, blend)
	 * with v0 = pose0 (current) and v1 = pose1 (previous), so blend=1
	 * yields the current pose. */
	inst->blend = lerpfrac;
	/* Clamp before scaling, exactly as the skeletal path does above.
	 * R_AliasResolveLerp validates e->frame against the CURRENT model, but
	 * on its lerping branch it returns e->previouspose / e->currentpose --
	 * entity state carried from earlier frames, which a model swap leaves
	 * pointing at poses the new model does not have.  These are scaled and
	 * handed to the vertex shader as a raw SSBO offset, so a stale index is
	 * an out-of-bounds read: undefined, not merely wrong-looking, and on
	 * NVIDIA it faults inside the driver rather than returning garbage.
	 * uhexen2-5krx */
	if (pose     < 0 || pose     >= gm->numposes) pose     = 0;
	if (prevpose < 0 || prevpose >= gm->numposes) prevpose = pose;

	inst->pose0 = pose * gm->poseverts;	/* pre-multiply for direct SSBO indexing */
	inst->pose1 = prevpose * gm->poseverts;
	inst->shadedot_row = gm->poseverttype == PV_MD3 ? 0 : R_AliasShadeRow (e);
	/* Bit 8 rides along in the same int rather than widening the 80-byte
	 * instance record, which salias_inst_vert's struct layout hardcodes.  The
	 * row is 0..15, below the dlight bit, the glow mark (bit 9, set only by the
	 * glow pass) and the yaw (bits 16..31); the shader masks them all off
	 * before indexing the shadedots table.  uhexen2-waum. */
	if (model_dlight_gpu)
		inst->shadedot_row |= ALIAS_INST_DLIGHT_BIT;
	/* The entity yaw itself, to 1/65536 of a turn, in the top 16 bits: an
	 * MD3 shades by its real normal against R_DrawAliasModel's unquantized
	 * shadevector (GL_DrawAliasFrameMD3), and rebuilding that vector from the
	 * truncated 16-step row put a turned .md3 up to 22.5 degrees off its CPU
	 * shading. MDL uses the same high bits for its row fraction. #492. */
	if (gm->poseverttype == PV_MD3)
	{
		int yaw = (int)floorf(e->angles[1] * (65536.0f / 360.0f) + 0.5f);
		inst->shadedot_row |= (int)((unsigned int)(yaw & 0xFFFF) << ALIAS_INST_YAW_SHIFT);
	}

	/* Save entity info + resolved skin for shadow/batch passes.
	 * Resolve skin HERE while paliashdr is valid — a second
	 * Mod_Extradata call later might return a different pointer
	 * if cache pressure caused the model to be reloaded. */
	{
		GLuint stex = paliashdr->gl_texturenum[skinnum][anim];
		GLuint ftex = paliashdr->gl_fb_texturenum[skinnum][anim];
		if (!stex) stex = paliashdr->gl_texturenum[skinnum][0];
		if (!ftex) ftex = paliashdr->gl_fb_texturenum[skinnum][0];
		inst_entities[num_alias_instances].skin_tex = stex;
		inst_entities[num_alias_instances].fb_tex = ftex;
		/* Resolved here for the same reason as the two above: paliashdr is
		 * known good at this instant, and a later Mod_Extradata could hand
		 * back a different pointer.  uhexen2-4kcb. */
		inst_entities[num_alias_instances].norm_tex =
			paliashdr->gl_norm_texturenum[skinnum][anim];
		inst_entities[num_alias_instances].gloss_tex =
			paliashdr->gl_gloss_texturenum[skinnum][anim];
		inst_entities[num_alias_instances].orm = paliashdr->gl_orm[skinnum][anim];
	}
	inst_entities[num_alias_instances].ent = e;
	inst_entities[num_alias_instances].pose = pose;
	inst_entities[num_alias_instances].prevpose = prevpose;
	inst_entities[num_alias_instances].blend = lerpfrac;

	c_alias_polys += paliashdr->numtris;
	num_alias_instances++;
	return true;
}

/*
=============
R_BuildAliasBatches

Sort collected instances by (model, skin) and build batch list.
=============
*/
static inst_sort_t inst_sort_keys[MAX_ALIAS_INSTANCES];

static void R_CollectAndBatchAliasInstances (void)
{
	int	i;
	entity_t *e;

	num_alias_instances = 0;
	num_alias_batches = 0;
	num_inst_entities = 0;
	memset(inst_collected, 0, sizeof(inst_collected));

	if (!r_drawentities.integer)
		return;
	if (!gl_shader_alias_inst.program)
		return;

	/* Collect all eligible opaque alias entities */
	for (i = 0; i < cl_numvisedicts; i++)
	{
		e = cl_visedicts[i];
		if (!e->model || e->model->type != mod_alias)
			continue;

		/* chase-cam pitch adj. by FrikaC */
		if (e == &cl_entities[cl.viewentity])
			e->angles[0] *= 0.3;

		int old_count = num_alias_instances;
		if (R_CollectAliasInstance(e))
		{
			/* Record sort key only if instance was actually collected */
			if (num_alias_instances > old_count)
			{
				int idx = num_alias_instances - 1;
				inst_collected[i] = true;
				/* Uploading the next instance's skin can move or evict
				 * any cached header. Key by the stable model, and keep
				 * the texture names resolved during collection. */
				inst_sort_keys[idx].instance_idx = idx;
				inst_sort_keys[idx].model = e->model;
				inst_sort_keys[idx].skin_tex = inst_entities[idx].skin_tex;
				inst_sort_keys[idx].fb_tex = inst_entities[idx].fb_tex;
				inst_sort_keys[idx].norm_tex = inst_entities[idx].norm_tex;
				inst_sort_keys[idx].gloss_tex = inst_entities[idx].gloss_tex;
				inst_sort_keys[idx].orm = inst_entities[idx].orm;
			}
		}
	}

	if (num_alias_instances == 0)
		return;

	/* Save entity count for shadow pass (before sort reorders instances) */
	num_inst_entities = num_alias_instances;

	/* Sort by (model, skin) for batching */
	qsort(inst_sort_keys, num_alias_instances, sizeof(inst_sort_t), inst_sort_cmp);

	/* Reorder instance data to match sort order */
	{
		static alias_instance_t sorted[MAX_ALIAS_INSTANCES];
		for (i = 0; i < num_alias_instances; i++)
			sorted[i] = alias_instances[inst_sort_keys[i].instance_idx];
		memcpy(alias_instances, sorted, num_alias_instances * sizeof(alias_instance_t));
	}

	/* Build batch list */
	{
		alias_batch_t *batch = &alias_batches[0];

		batch->model = inst_sort_keys[0].model;
		batch->skin_tex = inst_sort_keys[0].skin_tex;
		batch->fb_tex = inst_sort_keys[0].fb_tex;
		batch->norm_tex = inst_sort_keys[0].norm_tex;
		batch->gloss_tex = inst_sort_keys[0].gloss_tex;
		batch->orm = inst_sort_keys[0].orm;
		batch->first = 0;
		batch->count = 1;
		num_alias_batches = 1;

		for (i = 1; i < num_alias_instances; i++)
		{
			if (inst_sort_keys[i].model == inst_sort_keys[i-1].model &&
			    inst_sort_keys[i].skin_tex == inst_sort_keys[i-1].skin_tex)
			{
				batch->count++;
			}
			else
			{
				if (num_alias_batches >= MAX_ALIAS_BATCHES)
					break;
				batch = &alias_batches[num_alias_batches++];
				batch->model = inst_sort_keys[i].model;
				batch->skin_tex = inst_sort_keys[i].skin_tex;
				batch->fb_tex = inst_sort_keys[i].fb_tex;
				batch->norm_tex = inst_sort_keys[i].norm_tex;
				batch->gloss_tex = inst_sort_keys[i].gloss_tex;
				batch->orm = inst_sort_keys[i].orm;
				batch->first = i;
				batch->count = 1;
			}
		}
	}
}

/*
=============
R_DrawAliasInstanced

Draw all collected alias instances in batches.
=============
*/
static void R_DrawAliasInstanced (void)
{
	int	b, i;
	/* uhexen2-ktjv: the affine twin when r_softemu_mdl_warp asks for it, and
	 * only if it built. */
	gl_alias_inst_prog_t *prog = (R_SoftEmuMdlWarp() && gl_shader_alias_inst_np.program)
				   ? &gl_shader_alias_inst_np : &gl_shader_alias_inst;
	extern float r_fog_density;
	extern float r_fog_color[3];
	GLuint		inst_buf;
	GLintptr	inst_ofs;
	size_t		inst_bytes;
	static GLuint last_pose_ssbo = 0;

	if (num_alias_instances == 0 || !prog->program)
	{
		/* Reset SSBO cache on early exit */
		last_pose_ssbo = 0;
		return;
	}

	/* View-projection: written into a uniform mat4 (uhexen2-8pc2).
	 * The matrix stack currently has just VIEW, so GetMVP = Proj * View. */
	GL_GetMVP(alias_inst_view_proj);

	/* Stream the instance array into this frame's host ring slot.
	 * Returns (buf, offset) suitable for GL_BindBufferRange at binding 0.
	 * uhexen2-8pc2: replaces glBufferSubData on a long-lived SSBO. */
	inst_bytes = (size_t) num_alias_instances * sizeof(alias_instance_t);
	GL_Upload(GL_SHADER_STORAGE_BUFFER, alias_instances, inst_bytes,
		  &inst_buf, &inst_ofs);
	GL_BindBufferRange(GL_SHADER_STORAGE_BUFFER, 0,
			   inst_buf, inst_ofs, inst_bytes);

	/* Activate instanced shader */
	R_UseProgram (prog->program);

	/* The vertex stage, salias_inst_vert, reads VertParams since #450 slice
	 * S3, where these were its own loose uniforms.  VertParams is every block
	 * program's, and GL_ImmEnd rewrites the eye position and the dlight scale
	 * for each of its batches, so the whole set is written here before the
	 * first batch flushes; the instance base and pose vertex type follow per
	 * batch below. */
	R_SetViewProj (alias_inst_view_proj);
	R_SetEyePos (r_origin);
	/* Clustered dynamic light (uhexen2-waum).  One value for the whole draw:
	 * WHETHER a given instance takes it is bit 8 of its shadedot_row, so what
	 * this carries is only the scale and ceiling, and true is the right
	 * argument here -- the per-entity decision was made in the collector. */
	R_SetAliasDlight (R_AliasDlightScale (true));

	/* The fragment stage, salias_frag, reads FragParams and AliasFrag since
	 * #450 slice S2: blocks every program shares, where these were this
	 * program's own loose uniforms.  So the whole set it reads is written
	 * here, before the first batch flushes, and nothing is inherited from
	 * the draw before -- the instanced path used to lean on its program's
	 * untouched zeros for the warp, the soft fade and the span cell, which a
	 * shared block would have replaced with a water poly's (hazard 1).  Same
	 * values the loose writes and those zeros gave. */
	/* Fog_SetupFrame has already scaled the density for the shader. */
	R_SetFog (r_fog_density, r_fog_color);
	/* R_CollectAliasInstance filters out EF_HOLEY/EF_TRANSPARENT/translucent
	 * entities, so every batch here is opaque. Use the inert 0.01 threshold
	 * (matches Ironwail's ALPHATEST=0 shader variant for non-holey alias) —
	 * a global 0.666 would discard skin pixels whose alpha dips below 2/3 due
	 * to bilinear filtering of palette index 255 or PNG alpha edges, even on
	 * models that were never tagged as cutouts. uhexen2-6eab.
	 * uhexen2-khsa r13: instanced alias batch is opaque-only (collector
	 * filters out DRF_TRANSLUCENT / EF_TRANSPARENT / EF_HOLEY / non-default
	 * ENTALPHA), so we can force an opaque output alpha unconditionally. */
	R_SetAlphaMask (0.01f, 1.0f);
	/* Underwater caustics.  Same intensity source as the world and legacy
	 * alias paths; the instance world matrix already puts v_worldxy in world
	 * space, so nothing else is needed here.  uhexen2-0gn3. */
	R_SetAliasCausticsU (R_CausticsIntensity(), (float)cl.time);
	R_SetSoftParams (0.0f, 0.0f, 0.0f);
	R_SetAliasTurb (0.0f, 0.0f);
	R_SetAliasSpans (0.0f);

	/* Bind shadedots SSBO at binding 2 (matches non-instanced GPU alias path) */
	GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, prog->ubo_shadedots);

	GL_SetAlphaThreshold(0.01f);

	/* uhexen2-khsa r12: defensively reset blend state for the opaque
	 * alias batch.  R_DrawAliasInstanced runs first in
	 * R_DrawEntitiesOnList, before any legacy translucent alias draws,
	 * so the only state that can leak in here comes from the world /
	 * brush passes or from a frame-prior OIT teardown.  Either way we
	 * want a clean opaque baseline before this batch fires — without
	 * it, a stale GL_BLEND plus an inherited non-default func can turn
	 * every fragment in the batch into dst (the wall behind).  The
	 * EF_SPECIAL_TRANS inverted func that first motivated this is gone
	 * (uhexen2-3z3e); EF_HOLEY still sets one, so the reset stays. */
	if (!OIT_InPass())
	{
		R_SetBlend (false);
		R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}

	/* Draw each batch */
	for (b = 0; b < num_alias_batches; b++)
	{
		alias_batch_t	*batch = &alias_batches[b];
		int slot = batch->model->gpu_mesh_slot;
		alias_gpu_mesh_t *gm = slot >= 0 ? &alias_gpu_meshes[slot] : NULL;

		if (!gm || !gm->valid)
			continue;

		/* Check pose SSBO based on vertex format */
		GLuint pose_ssbo = 0;
		if (gm->poseverttype == PV_MD3)
			pose_ssbo = gm->ssbo_pose_md3;
		else
			pose_ssbo = gm->ssbo_pose;

		if (!pose_ssbo)
			continue;

		/* Bind skin texture to unit 0 */
		R_BindTextureSlot (0, batch->skin_tex);

		/* Material maps at units 3 and 4 (uhexen2-4kcb).  Per batch rather
		 * than per frame because a batch IS one (model, skin) pair, which is
		 * exactly the granularity these vary at.
		 *
		 * WORLD space here, unlike the other two alias paths: this program's
		 * v_matpos is world_pos - u_eyepos, because it has no u_modelview and
		 * its only eye-space vector rides u_lightview, which gl_lightcluster.c
		 * uploads only while clustered lighting is live. */
		/* AliasFrag members since #450, so set in the shadow and flushed
		 * with this batch below.  The light direction is written whenever
		 * the material is on, in this path's world frame, and is only read
		 * then (hazard 5). */
		if (prog->ub_afrag >= 0)
		{
			if (r_materialmaps.integer &&
			    (batch->norm_tex || batch->gloss_tex))
			{
				float	nrm = r_normalmap_intensity.value;
				float	gls = r_gloss_intensity.value;
				vec3_t	dir;
				GLuint	maps[2];

				if (nrm < 0.0f) nrm = 0.0f;
				if (gls < 0.0f) gls = 0.0f;

				maps[0] = batch->norm_tex ? batch->norm_tex : gl_flat_normal_texture;
				maps[1] = batch->gloss_tex ? batch->gloss_tex : gl_null_gloss_texture;
				R_BindTextures (3, 2, maps);

				R_SetAliasMaterialU (nrm, gls, q_max(1.0f, r_gloss_exponent.value), batch->orm);
				R_AliasMaterialLightDirWorld (dir);
				R_SetAliasLightDirU (dir);
			}
			else
				R_SetAliasMaterialU (0.0f, 0.0f, 1.0f, 0.0f);
		}

		/* Bind pose SSBO only if changed from last batch */
		if (pose_ssbo != last_pose_ssbo)
		{
			if (gm->poseverttype == PV_MD3)
				GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, pose_ssbo);
			else
				GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, pose_ssbo);
			last_pose_ssbo = pose_ssbo;
		}

		/* VertParams members since #450 S3, written every batch.  The
		 * static "only if changed" cache this used was per-PROGRAM state, so
		 * it could not see a block another pass or program had written; the
		 * shadow's own compare is the change test now (hazard 4: the
		 * instance base differs every batch, so each batch flushes it). */
		R_SetPoseVertType (gm->poseverttype);
		R_SetInstBase (batch->first);

		/* Use model's VAO (texcoords + IBO already set up) */
		R_BindVertexArray(gm->vao);

		/* This batch's blocks.  Free when nothing changed: the shadow only
		 * re-uploads a block it marked dirty. */
		R_FlushUniforms ();

		/* Draw! */
		R_DrawElementsInstanced(GL_TRIANGLES, gm->num_indices,
					   GL_UNSIGNED_SHORT, NULL, batch->count);
	}

	/* Restore state */
	R_BindVertexArray(0);
	R_UseProgram (0);
	GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
	GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, 0);
	GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, 0);
	GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, 0);
	GL_SetAlphaThreshold(0.01f);

	/* Reset SSBO cache for next frame */
	last_pose_ssbo = 0;

	/* Shadow pass — drawn individually per entity */
	if (r_shadows.integer)
	{
		for (i = 0; i < num_inst_entities; i++)
		{
			entity_t *se = inst_entities[i].ent;
			aliashdr_t *shdr;
			int spose = inst_entities[i].pose;
			float an;

			/* r_noshadow_list, same exclusion the per-entity path
			 * applies -- both draw shadows, so both must honour it
			 * or the toggle depends on which path an entity took. */
			if (se->model && (se->model->flags & MOD_NOSHADOW))
				continue;
			shdr = (aliashdr_t *)Mod_Extradata (se->model);

			/* GL_DrawAliasShadow consumes two per-entity globals:
			 * lightspot (floor height, a side effect of R_LightPoint*)
			 * and shadevector. Collection leaves lightspot holding the
			 * last entity's value and never sets shadevector at all, so
			 * recompute both here, matching R_DrawAliasModel. */
			AliasModelGetLightInfo(se);
			an = se->angles[1] / 180 * M_PI;
			shadevector[0] = cos(-an);
			shadevector[1] = sin(-an);
			shadevector[2] = 1;
			VectorNormalize(shadevector);

			GL_PushMatrix();
			R_SetBlend (true);
			R_SetDepthMask (false);
			GL_DrawAliasShadow(se, shdr, spose, inst_entities[i].prevpose, inst_entities[i].blend);
			R_SetDepthMask (true);
			R_SetBlend (false);
			GL_PopMatrix();
		}
	}

	/* Fullbright pass — re-draw instances with fullbright textures,
	 * additive blending, uniform brightness */
	if (gl_fullbrights.integer && !r_fullbright.integer)
	{
		qboolean has_fb = false;
		for (b = 0; b < num_alias_batches && !has_fb; b++)
			if (alias_batches[b].fb_tex)
				has_fb = true;

		if (has_fb)
		{
			/* Flat white, unshaded: the CPU redraw's vertex colour is a
			 * constant 1 (GL_DrawAliasFrame, model_fullbright_pass), and
			 * the bit tells the shader to drop the shadedot term too,
			 * which a light of 1 alone left multiplying the glow by 0.7
			 * to 2.  GitHub #491. */
			for (i = 0; i < num_alias_instances; i++)
			{
				alias_instances[i].light_color[0] = 1.0f;
				alias_instances[i].light_color[1] = 1.0f;
				alias_instances[i].light_color[2] = 1.0f;
				alias_instances[i].shadedot_row |= ALIAS_INST_FULLBRIGHT_BIT;
			}

			/* Re-stream the modified instance data into a fresh
			 * region of the ring; old region is still bound on
			 * the main-pass draw commands which haven't executed
			 * yet — independent allocations keep them safe.
			 * uhexen2-8pc2. */
			{
				size_t fb_bytes = (size_t) num_alias_instances
					* sizeof(alias_instance_t);
				GLuint   fb_buf;
				GLintptr fb_ofs;
				GL_Upload(GL_SHADER_STORAGE_BUFFER,
					  alias_instances, fb_bytes,
					  &fb_buf, &fb_ofs);
				GL_BindBufferRange(GL_SHADER_STORAGE_BUFFER, 0,
						   fb_buf, fb_ofs, fb_bytes);
			}

			R_UseProgram (prog->program);
			/* VertParams, in full, for the same reason as the fragment
			 * blocks below: the shadow pass between the two may have drawn
			 * through GL_ImmEnd, which rewrites the eye position and the
			 * dlight scale (#450 S3). */
			R_SetViewProj (alias_inst_view_proj);
			R_SetEyePos (r_origin);
			/* The dynamic light was already added underneath by the main
			 * pass, and this one's vertex colour is a flat white the shader
			 * would add to a second time.  uhexen2-waum. */
			R_SetAliasDlight (0.0f);
			/* The fragment blocks, in full, as for the main pass (#450,
			 * hazard 3): the shadow pass between the two may have drawn
			 * through GL_ImmEnd, which rewrites FragParams, so nothing
			 * the main pass left there can be assumed to have survived.
			 *
			 * This pass blends GL_ONE,GL_ONE, so fog
			 * must fade to black — a non-black fog color would be ADDED
			 * over the whole silhouette. See Fog_StartAdditive.  Put back
			 * after the pass: FragParams' fog is every block program's. */
			R_SetFog (r_fog_density, vec3_origin);
			/* uhexen2-khsa r13: fullbright pass is additive and we don't
			 * want a garbage output alpha leaking into FB.a. */
			R_SetAlphaMask (0.01f, 1.0f);
			/* The main pass's caustics, which its program used to keep. */
			R_SetAliasCausticsU (R_CausticsIntensity(), (float)cl.time);
			R_SetSoftParams (0.0f, 0.0f, 0.0f);
			R_SetAliasTurb (0.0f, 0.0f);
			R_SetAliasSpans (0.0f);
			/* Same argument as the dlight for the relief, and it matters
			 * more here: the per-batch loop below never writes the
			 * material, so without this the last batch of the MAIN pass
			 * leaves its value hot for every glow batch.  That would scale
			 * the glow mask by the relief and add the specular a second
			 * time.  uhexen2-4kcb.  The light direction is left as the
			 * main pass left it; with the material off nothing reads it. */
			R_SetAliasMaterialU (0.0f, 0.0f, 1.0f, 0.0f);
			R_FlushUniforms ();

			GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, prog->ubo_shadedots);
			R_SetBlend (true);
			R_SetBlendFunc (GL_ONE, GL_ONE);	/* additive */
			R_SetDepthMask (false);
			/* Polygon-offset backstop for the gl_Position non-invariance
			 * z-fight. See R_DrawAliasModel fullbright pass. uhexen2-iir3. */
			{
				float fb_offset = gl_clipcontrol_able ? 1.0f : -1.0f;
				R_SetPolygonOffsetFill (true, fb_offset, fb_offset);
			}
			GL_SetAlphaThreshold(0.01f);

			for (b = 0; b < num_alias_batches; b++)
			{
				alias_batch_t *batch = &alias_batches[b];
				int slot = batch->model->gpu_mesh_slot;
				alias_gpu_mesh_t *gm;
				GLuint pose_ssbo;

				if (!batch->fb_tex)
					continue;

				gm = slot >= 0 ? &alias_gpu_meshes[slot] : NULL;
				if (!gm || !gm->valid)
					continue;

				/* GL_MakeAliasGPUMesh builds one pose buffer per mesh,
				 * ssbo_pose or ssbo_pose_md3, so the buffer, its binding
				 * and the pose type are all this batch's, exactly as in
				 * the main pass.  Testing ssbo_pose alone here skipped
				 * every MD3 batch, and a pose type fixed for the whole
				 * loop would decode one format's buffer as the other's.
				 * GitHub #485. */
				if (gm->poseverttype == PV_MD3)
					pose_ssbo = gm->ssbo_pose_md3;
				else
					pose_ssbo = gm->ssbo_pose;
				if (!pose_ssbo)
					continue;

				R_BindTextureSlot (0, batch->fb_tex);
				GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER,
						  gm->poseverttype == PV_MD3 ? 3 : 1, pose_ssbo);
				R_SetPoseVertType (gm->poseverttype);
				R_SetInstBase (batch->first);	/* hazard 4 */
				R_BindVertexArray(gm->vao);
				R_FlushUniforms ();

				R_DrawElementsInstanced(GL_TRIANGLES, gm->num_indices,
							   GL_UNSIGNED_SHORT, NULL, batch->count);
			}

			R_SetPolygonOffsetFill (false, 0.0f, 0.0f);
			R_SetDepthMask (true);
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			R_SetBlend (false);
			/* The black additive fog went into FragParams, which every
			 * block program reads; the scene's goes back into the shadow
			 * for whichever flushes next (#450, hazard 3). */
			R_SetFog (r_fog_density, r_fog_color);

			R_BindVertexArray(0);
			R_UseProgram (0);
			GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
			GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, 0);
			GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, 0);
			GL_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, 0);
		}
	}
}

/* Sub-timers for R_DrawEntitiesOnList -- declared here so they are
 * visible before the function body; the rprof block below holds the
 * rest of the profiling variables. */
static double	rprof_cpu_ents_collect;
static double	rprof_cpu_ents_inst;
static double	rprof_cpu_ents_loop;
static int	rprof_ents_n_alias_loop;
static int	rprof_ents_n_brush_loop;
/* Finer-grained breakdowns of `loop` so we can tell whether the
 * cost is the legacy alias path, the brush-special legacy path, or
 * loop overhead.  bL counts entities that actually hit
 * R_DrawBrushModelSpecialOnly (subset of b which counts every visible
 * non-translucent brush ent).  inst_fence/inst_opaque (declared
 * earlier near the brush instancer) count surfaces dispatched via
 * the instanced MDI passes. */
static double	rprof_cpu_alias_legacy;
static double	rprof_cpu_brush_legacy;
static int	rprof_ents_n_brush_legacy;
/* Phase-level breakdown of the entity loop.  bC = brush-instance
 * collect, bD = brush-instance dispatch, p1 = post-instance fall-
 * through walk, p2 = alias-fallback + sprite scan. */
static double	rprof_cpu_brush_collect;
static double	rprof_cpu_brush_dispatch;
static double	rprof_cpu_phase1_loop;
static double	rprof_cpu_phase2_loop;

/*
=============
R_AliasInfo_f / R_DumpAliasInfo  (uhexen2-khsa)

Console: `r_aliasinfo` — one-shot dump of every visible alias entity's
model name, model flags (EF_TRANSPARENT/EF_HOLEY/etc), e->alpha (raw
byte + decoded float), drawflags, and origin. Also reports the global
cvars that drive the alias alpha pipeline (r_wateralpha, r_softemu,
r_alphatocoverage). Used to identify which entity Mathuzzz sees as
screen-door-dithered so we know which render path to target.
=============
*/
void R_AliasInfo_f (void)
{
	r_aliasinfo_request = true;
	Con_Printf("r_aliasinfo: dump will print on the next rendered frame\n");
}

static void R_DumpAliasInfo (void)
{
	int		i, count = 0;
	entity_t	*e;
	unsigned int	mflags;
	char		fbuf[160];

	Con_Printf("\n=== r_aliasinfo (uhexen2-khsa) ===\n");
	Con_Printf("r_wateralpha=%g  r_softemu=%d  r_alphatocoverage=%d  r_alias_minlight=%g\n",
		   r_wateralpha.value, r_softemu.integer, r_alphatocoverage.integer,
		   r_alias_minlight.value);
	Con_Printf("gl_lightmap_format=0x%x (RGBA=0x%x, R_LightPointColor path)  worldmodel->lightdata=%s\n",
		   gl_lightmap_format, GL_RGBA,
		   (cl.worldmodel && cl.worldmodel->lightdata) ? "present" : "NULL (fullbright map)");
	Con_Printf("frame=%d  cl_numvisedicts=%d\n", r_framecount, cl_numvisedicts);
	/* The 3D viewport, which is what world-space geometry is sized against.
	 * Below viewsize 100 it is inset inside the window, so a panel that
	 * covers 110%% of the VIEW can still be a small floating rectangle on
	 * screen -- the two percentages below exist to tell those apart. */
	Con_Printf("vrect=%dx%d at (%d,%d)  window=%dx%d  viewsize=%d  sb_lines=%d\n",
		   r_refdef.vrect.width, r_refdef.vrect.height,
		   r_refdef.vrect.x, r_refdef.vrect.y,
		   vid.width, vid.height, scr_viewsize.integer, sb_lines);
	Con_Printf("idx slot model                          flags                          origin                       ambient  lightcolor(r,g,b)\n");

	for (i = 0; i < cl_numvisedicts; i++)
	{
		vec3_t	adjust_origin;
		float	amb;
		float	saved_lc[3];

		e = cl_visedicts[i];
		if (!e || !e->model)
			continue;
		if (e->model->type != mod_alias)
			continue;

		mflags = e->model->flags;
		fbuf[0] = '\0';
		if (mflags & EF_TRANSPARENT)   q_strlcat(fbuf, "TRANSPARENT ", sizeof(fbuf));
		if (mflags & EF_HOLEY)         q_strlcat(fbuf, "HOLEY ", sizeof(fbuf));
		if (mflags & EF_SPECIAL_TRANS) q_strlcat(fbuf, "SPECIAL_TRANS ", sizeof(fbuf));
		if (mflags & EF_FACE_VIEW)     q_strlcat(fbuf, "FACE_VIEW ", sizeof(fbuf));
		if (mflags & EF_ROTATE)        q_strlcat(fbuf, "ROTATE ", sizeof(fbuf));
		if (mflags & EF_NODRAW)        q_strlcat(fbuf, "NODRAW ", sizeof(fbuf));
		/* Engine-set bits, not on-disk MDL flags: which cvar list the
		 * model landed in.  Printed here because r_nolerp_list and
		 * r_noshadow_list are otherwise write-only -- there was no way
		 * to ask whether an entry had actually matched a loaded model,
		 * which is the first thing to check when a list looks ignored. */
		if (mflags & MOD_NOLERP)       q_strlcat(fbuf, "NOLERP ", sizeof(fbuf));
		if (mflags & MOD_NOSHADOW)     q_strlcat(fbuf, "NOSHADOW ", sizeof(fbuf));
		if (!fbuf[0]) q_strlcpy(fbuf, "(none) ", sizeof(fbuf));

		/* Replicate AliasModelGetLightInfo's sample so we can dump the
		 * raw lighting input that v_color is built from (uhexen2-khsa).
		 * R_LightPointColor populates the global lightcolor[] as a side
		 * effect; save and restore so we don't pollute real rendering
		 * if the dump runs after some frame-prep but before draws. */
		VectorCopy(lightcolor, saved_lc);
		VectorCopy(e->origin, adjust_origin);
		adjust_origin[2] += (e->model->mins[2] + e->model->maxs[2]) / 2;
		lightcolor[0] = lightcolor[1] = lightcolor[2] = 0;
		/* NULL cache: a debug dump must not seed or disturb the
		 * entity's real light cache. */
		amb = R_LightPointColor(adjust_origin, NULL);
		if (r_lightprobes.integer)
			amb = R_AddLightProbe (adjust_origin, amb);

		Con_Printf("%3d %4d %-30s %-30s (%7.1f %7.1f %7.1f) amb=%6.1f lc=(%6.1f %6.1f %6.1f)\n",
			   i, (int)(e - cl_entities), e->model->name, fbuf,
			   e->origin[0], e->origin[1], e->origin[2],
			   amb,
			   lightcolor[0], lightcolor[1], lightcolor[2]);

		/* uhexen2-461l: the size chain, measured rather than inferred.
		 * A mod that puts a panel in front of the eye to act as a menu
		 * (Shadows of Chaos) is only correct if scale, model extent and
		 * eye distance combine to subtend less than the rendered fov_x.
		 * All three were previously argued from a progs decompile; print
		 * them so the arithmetic can be checked against a live frame.
		 *
		 * Note e->scale is the raw network byte: 0 and 100 BOTH mean 1.0
		 * (see the entScale decode in R_RotateForEntity2), which is why
		 * the byte is shown next to the decoded factor. */
		{
			/* Both alias loaders store mod->mins/maxs with a 10-unit pad
			 * on every side (gl_model.c, "mod->mins[i] = aliasmins[i] - 10").
			 * Undo it or every model reads 20 units fatter than it draws --
			 * which is small on a tree and decisive on a menu panel. */
			#define ALIAS_BBOX_PAD	10.0f
			vec3_t	d, ext;
			float	entScale = (e->scale != 0 && e->scale != 100) ?
					   (float)e->scale / 100.0f : 1.0f;
			float	dist, tx, tz, wfrac, hfrac;
			int	k;

			for (k = 0; k < 3; k++)
			{
				ext[k] = (e->model->maxs[k] - e->model->mins[k]) - 2.0f*ALIAS_BBOX_PAD;
				if (ext[k] < 0.0f)
					ext[k] = 0.0f;	/* flat billboard: pad was the whole box */
				ext[k] *= entScale;
			}

			VectorSubtract(e->origin, r_refdef.vieworg, d);
			dist = VectorLength(d);

			/* Screen coverage is a ratio of tangents, not of angles.  Model
			 * Y is screen-horizontal and Z screen-vertical for a model that
			 * faces the viewer, so those are the two that can overflow.
			 * Under Hor+ fov_y is a constant 2*atan(0.75) at a given fov,
			 * so the vertical figure does not move with aspect or viewsize.
			 * uhexen2-461l */
			tx = (dist > 0.01f) ? (ext[1]*0.5f) / (dist * (float)tan(r_refdef.fov_x*M_PI/360.0)) : 0.0f;
			tz = (dist > 0.01f) ? (ext[2]*0.5f) / (dist * (float)tan(r_refdef.fov_y*M_PI/360.0)) : 0.0f;

			/* Of the VIEW is what the mod controls through geometry; of the
			 * WINDOW is what the player actually sees, and the two diverge
			 * exactly when viewsize insets the viewport. */
			wfrac = (vid.width  > 0) ? (float)r_refdef.vrect.width  / (float)vid.width  : 1.0f;
			hfrac = (vid.height > 0) ? (float)r_refdef.vrect.height / (float)vid.height : 1.0f;

			Con_Printf("       scale=%d (x%.3f)  size=%.1fw x %.1fd x %.1fh (native %.0fx%.0f)  dist=%.1f  covers %.0f%%/%.0f%% of view, %.0f%%/%.0f%% of window  (fov %.1f/%.1f)\n",
				   (int)e->scale, entScale,
				   ext[1], ext[0], ext[2],
				   (entScale > 0.0f) ? ext[1]/entScale : 0.0f,
				   (entScale > 0.0f) ? ext[2]/entScale : 0.0f,
				   dist,
				   100.0f*tx, 100.0f*tz,
				   100.0f*tx*wfrac, 100.0f*tz*hfrac,
				   r_refdef.fov_x, r_refdef.fov_y);

			/* Decompose the eye->entity vector in view axes.  A panel the mod
			 * parks in front of the player should be almost pure forward with
			 * right/up near zero; anything else means it is anchored somewhere
			 * other than the eye, which changes what "distance" even means
			 * here.  Never actually verified before -- the eye+v_forward*d
			 * placement came from a progs decompile.  uhexen2-461l */
			Con_Printf("         eye->ent: fwd=%.1f right=%.1f up=%.1f   vieworg=(%.1f %.1f %.1f)\n",
				   DotProduct(d, vpn), DotProduct(d, vright), DotProduct(d, vup),
				   r_refdef.vieworg[0], r_refdef.vieworg[1], r_refdef.vieworg[2]);
			#undef ALIAS_BBOX_PAD
		}

		/* uhexen2-khsa r10: entity-level fields that route R_DrawAliasModel
		 * down translucent / lightstyle branches before the shader ever
		 * sees the model.  If e->alpha != 0 (ENTALPHA_DEFAULT), or
		 * drawflags has DRF_TRANSLUCENT or any MLS_*, the model is NOT on
		 * the opaque path and the symptom may be entity-side, not skin
		 * or lighting trace. */
		{
			char	dbuf[160];
			int	mls = e->drawflags & MLS_MASKIN;
			float	decoded_alpha;

			dbuf[0] = '\0';
			if (e->drawflags & DRF_TRANSLUCENT) q_strlcat(dbuf, "TRANSLUCENT ", sizeof(dbuf));
			if (e->drawflags & DRF_ANIMATEONCE) q_strlcat(dbuf, "ANIMATEONCE ", sizeof(dbuf));
			switch (mls)
			{
				case MLS_NONE:       break;
				case MLS_FULLBRIGHT: q_strlcat(dbuf, "MLS_FULLBRIGHT ", sizeof(dbuf)); break;
				case MLS_POWERMODE:  q_strlcat(dbuf, "MLS_POWERMODE ", sizeof(dbuf));  break;
				case MLS_TORCH:      q_strlcat(dbuf, "MLS_TORCH ", sizeof(dbuf));      break;
				case MLS_TOTALDARK:  q_strlcat(dbuf, "MLS_TOTALDARK ", sizeof(dbuf));  break;
				case MLS_ABSLIGHT:   q_strlcat(dbuf, "MLS_ABSLIGHT ", sizeof(dbuf));   break;
				default:             q_strlcat(dbuf, "MLS_? ", sizeof(dbuf));          break;
			}
			if (!dbuf[0]) q_strlcpy(dbuf, "(none) ", sizeof(dbuf));

			decoded_alpha = ENTALPHA_DECODE(e->alpha);
			Con_Printf("       e->alpha=0x%02x (=%.3f%s)  drawflags=0x%02x [%s] colorshade=%d  abslight=%d\n",
				   (unsigned)e->alpha, decoded_alpha,
				   (e->alpha == ENTALPHA_DEFAULT) ? " DEFAULT" : "",
				   (unsigned)e->drawflags, dbuf,
				   (int)e->colorshade, (int)e->abslight);
		}

		VectorCopy(saved_lc, lightcolor);
		count++;
	}

	/* The viewmodel is not in cl_visedicts, so the loop above has never
	 * covered it -- and it is the entity every weapon-transparency report
	 * has actually been about.  These fields are recorded by
	 * R_DrawAliasModel itself (uhexen2-ac4c follow-up) rather than
	 * recomputed here, so they cannot drift from the branch chain.
	 *
	 * One frame stale: R_DumpAliasInfo runs from R_DrawEntitiesOnList,
	 * which is earlier in the frame than R_DrawViewModel, so this reports
	 * the previous frame's draw.  Harmless -- none of it changes at frame
	 * rate -- but it is why the model can read "(not drawn yet)" if you
	 * dump on the very first frame after a map load. */
	Con_Printf("\n--- viewmodel (cl.viewent) ---\n");
	if (!cl.viewent.model)
	{
		Con_Printf("  no viewmodel (chase/dead/r_drawviewmodel 0?)\n");
	}
	else
	{
		char	vbuf[160], dbuf[160];

		vbuf[0] = '\0';
		if (r_vm_mflags & EF_TRANSPARENT)   q_strlcat(vbuf, "TRANSPARENT ", sizeof(vbuf));
		if (r_vm_mflags & EF_HOLEY)         q_strlcat(vbuf, "HOLEY ", sizeof(vbuf));
		if (r_vm_mflags & EF_SPECIAL_TRANS) q_strlcat(vbuf, "SPECIAL_TRANS ", sizeof(vbuf));
		if (!vbuf[0]) q_strlcpy(vbuf, "(none) ", sizeof(vbuf));

		dbuf[0] = '\0';
		if (r_vm_drawflags & DRF_TRANSLUCENT) q_strlcat(dbuf, "TRANSLUCENT ", sizeof(dbuf));
		switch (r_vm_drawflags & MLS_MASKIN)
		{
			case MLS_NONE:       break;
			case MLS_FULLBRIGHT: q_strlcat(dbuf, "MLS_FULLBRIGHT ", sizeof(dbuf)); break;
			case MLS_POWERMODE:  q_strlcat(dbuf, "MLS_POWERMODE ", sizeof(dbuf));  break;
			case MLS_TORCH:      q_strlcat(dbuf, "MLS_TORCH ", sizeof(dbuf));      break;
			case MLS_TOTALDARK:  q_strlcat(dbuf, "MLS_TOTALDARK ", sizeof(dbuf));  break;
			case MLS_ABSLIGHT:   q_strlcat(dbuf, "MLS_ABSLIGHT ", sizeof(dbuf));   break;
			default:             q_strlcat(dbuf, "MLS_? ", sizeof(dbuf));          break;
		}
		if (!dbuf[0]) q_strlcpy(dbuf, "(none) ", sizeof(dbuf));

		Con_Printf("  model      %s\n", r_vm_model);
		Con_Printf("  mflags     0x%08x [%s]\n", r_vm_mflags, vbuf);
		Con_Printf("  drawflags  0x%02x [%s]\n", r_vm_drawflags, dbuf);
		Con_Printf("  e->alpha   0x%02x (=%.3f%s)\n", r_vm_entalpha,
			   ENTALPHA_DECODE(r_vm_entalpha),
			   (r_vm_entalpha == ENTALPHA_DEFAULT) ? " DEFAULT" : "");
		Con_Printf("  branch     %s\n", r_vm_branch);
		Con_Printf("  alpha      %.3f\n", r_vm_alpha);
		Con_Printf("  blend      %s\n", r_vm_blend ? "ON  <-- weapon is translucent" : "off (opaque)");
		Con_Printf("  depthmask  %s\n", r_vm_depthmask ? "ON (writes depth)" : "off  <-- no self-occlusion");
		Con_Printf("  depthrange [%.3f, %.3f]\n", r_vm_depth_near, r_vm_depth_far);
		Con_Printf("  fullbright %s\n", r_vm_fullbright ? "pass ran (additive overlay)" : "skipped");
	}

	/* Effects that draw before the viewmodel can only appear in front of
	 * it if the viewmodel is blended -- R_DrawViewModel is the last thing
	 * in R_RenderScene.  Anything drawn AFTER it is listed here so a
	 * "glow on top of the weapon" report has somewhere to land. */
	Con_Printf("\n--- frame context ---\n");
	Con_Printf("  r_oit %d (active %d)  r_shadows %d\n",
		   r_oit.integer, OIT_Active() ? 1 : 0, r_shadows.integer);
	Con_Printf("  glows: gl_glows %d  gl_missile_glows %d  gl_other_glows %d\n",
		   gl_glows.integer, gl_missile_glows.integer, gl_other_glows.integer);
	Con_Printf("  viewmodel gates: r_drawviewmodel %d  scr_viewsize %d  chase %d  health %d\n",
		   r_drawviewmodel.integer, scr_viewsize.integer,
		   chase_active.integer, (int)cl.v.health);
	Con_Printf("  r_wateralpha %.3f  r_alphasort %d%s\n",
		   r_wateralpha.value, r_alphasort.integer,
		   map_checks.integer ? " (suppressed by map_checks)" : "");
	/* Says so here as well as in the one-shot note, because this readout is
	 * where someone lands when the cvar's value and the picture disagree --
	 * which under map_checks they deliberately do.  uhexen2-a5nn.34 */
	if (map_checks.integer)
		Con_Printf("  map_checks 1: gl_zfix, r_oit and r_alphasort are overridden off\n");
	Con_Printf("  draw order is: particles -> trans ents -> OIT resolve -> glows\n");
	Con_Printf("                 -> VIEWMODEL -> mirror -> polyblend\n");
	Con_Printf("  so an effect can only paint over an OPAQUE viewmodel if it is\n");
	Con_Printf("  drawn after it; check 'blend' above before suspecting ordering.\n");

	Con_Printf("=== end r_aliasinfo (%d alias ents) ===\n\n", count);
	r_aliasinfo_request = false;
}

/*
=============
R_DrawEntitiesOnList
=============
*/
static void R_DrawEntitiesOnList (void)
{
	int			i;
	qboolean	item_trans = false;
	qboolean	use_instancing;
	mleaf_t		*pLeaf;
	entity_t	*e;
	brush_render_state_t brush_state;

	if (r_aliasinfo_request)
		R_DumpAliasInfo();

	cl_numtransvisedicts = 0;
	cl_numtranswateredicts = 0;

	if (r_speeds.integer >= 2)
	{
		rprof_cpu_ents_collect = 0;
		rprof_cpu_ents_inst = 0;
		rprof_cpu_ents_loop = 0;
		rprof_ents_n_alias_loop = 0;
		rprof_ents_n_brush_loop = 0;
		rprof_cpu_alias_legacy = 0;
		rprof_cpu_brush_legacy = 0;
		rprof_ents_n_brush_legacy = 0;
		rprof_brush_inst_opaque = 0;
		rprof_brush_inst_fence = 0;
		rprof_cpu_brush_collect = 0;
		rprof_cpu_brush_dispatch = 0;
		rprof_cpu_phase1_loop = 0;
		rprof_cpu_phase2_loop = 0;
	}

	if (!r_drawentities.integer)
		return;

	/* Instanced alias rendering: collect and batch-draw opaque alias
	 * models via SSBO before the per-entity loop.  Without shader storage
	 * every alias model takes the CPU path below, through GL_ImmEnd; -gpu
	 * has it since #340 P2e. */
	use_instancing = (r_alias_gpu.integer >= 1 && gl_shader_alias_inst.program &&
			  gl_renderer_caps.shader_storage);
	if (use_instancing)
	{
		double _t0c = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
		R_CollectAndBatchAliasInstances();
		if (r_speeds.integer >= 2)
			rprof_cpu_ents_collect = Sys_DoubleTime() - _t0c;

		double _t0d = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
		R_DrawAliasInstanced();
		if (r_speeds.integer >= 2)
			rprof_cpu_ents_inst = Sys_DoubleTime() - _t0d;
	}

	double _t0loop = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;

	/* Two-phase split: brush models first, then alias-fallback +
	 * sprite handling.  This keeps the world-VBO/shader/atlas state
	 * stable across the entire brush phase so R_DrawBrushModel can
	 * skip per-entity rebinds altogether.  The chase-cam pitch
	 * adjustment for cl.viewentity fires exactly once per entity
	 * since each entity belongs to one phase only. */

	/* Phase 1: brush models.  Use the unified-shader brush-ent path
	 * (R_CollectBrushInstances + R_DrawBrushInstanced through
	 * gl_shader_world) when r_brush_inst is set; fall back to the
	 * per-entity legacy R_DrawBrushModel walk otherwise. */
	{
		extern qboolean R_BrushInst_Available(void);
		extern void	R_CollectBrushInstances(void);
		extern void	R_DrawBrushInstanced(void);
		extern qboolean	R_BrushInst_NeedsLegacy(int);
		extern qboolean	R_BrushInst_WasCollected(int);
		extern void	R_DrawBrushModelSpecialOnly(entity_t *e);
		extern void	R_BeginBrushBatch(void);
		extern void	R_EndBrushBatch(void);

		/* Apply chase-cam pitch adjustment for cl.viewentity if it's
		 * a brush model (rare — viewentity is normally alias). */
		if (cl_entities[cl.viewentity].model &&
		    cl_entities[cl.viewentity].model->type == mod_brush)
			cl_entities[cl.viewentity].angles[0] *= 0.3;

		if (R_BrushInst_Available())
		{
			double _t0bc = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
			/* Single instanced dispatch covers every opaque
			 * brush entity's regular surfaces. */
			R_CollectBrushInstances();
			if (r_speeds.integer >= 2)
				rprof_cpu_brush_collect = Sys_DoubleTime() - _t0bc;

			double _t0bd = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
			R_DrawBrushInstanced();
			if (r_speeds.integer >= 2)
				rprof_cpu_brush_dispatch = Sys_DoubleTime() - _t0bd;

			double _t0p1 = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
			/* Legacy fall-through for special surfaces (sky /
			 * turb / fence / underwater) on collected entities,
			 * plus translucent deferral for non-collected. */
			for (i = 0; i < cl_numvisedicts; i++)
			{
				e = cl_visedicts[i];
				if (!e->model || e->model->type != mod_brush)
					continue;

				brush_state = R_BrushEntityRenderState(e,
					BRUSH_SURFACE_REGULAR, 1.0f);
				if (!brush_state.visible)
					continue;
				item_trans = brush_state.translucent;
				if (item_trans)
				{
					pLeaf = Mod_PointInLeaf (e->origin, cl.worldmodel);
					if (pLeaf->contents != CONTENTS_WATER)
						cl_transvisedicts[cl_numtransvisedicts++].ent = e;
					else
						cl_transwateredicts[cl_numtranswateredicts++].ent = e;
					continue;
				}
				if (r_speeds.integer >= 2) rprof_ents_n_brush_loop++;
				if (!R_BrushInst_WasCollected(i))
				{
					/* Ent skipped by collector (MLS_ABSLIGHT,
					 * EF_TRANSPARENT, or frustum-culled).
					 * Render with the full legacy path since
					 * the instanced pass drew nothing for it.
					 * R_DrawBrushModel re-runs the cull cheaply
					 * for the rejected case. */
					double _t0bl = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
					R_DrawBrushModel (e, false);
					if (r_speeds.integer >= 2)
					{
						rprof_cpu_brush_legacy += Sys_DoubleTime() - _t0bl;
						rprof_ents_n_brush_legacy++;
					}
				}
				else if (R_BrushInst_NeedsLegacy(i))
				{
					double _t0bl = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
					R_DrawBrushModelSpecialOnly(e);
					if (r_speeds.integer >= 2)
					{
						rprof_cpu_brush_legacy += Sys_DoubleTime() - _t0bl;
						rprof_ents_n_brush_legacy++;
					}
				}
			}
			if (r_speeds.integer >= 2)
				rprof_cpu_phase1_loop = Sys_DoubleTime() - _t0p1;
		}
		else
		{
			/* Fallback: legacy per-entity path inside a brush
			 * batch session for shared GL state.  Reuses p1 timer
			 * so r_speeds shows the legacy walk's cost when
			 * r_brush_inst=0. */
			double _t0leg = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
			R_BeginBrushBatch();
			for (i = 0; i < cl_numvisedicts; i++)
			{
				e = cl_visedicts[i];
				if (!e->model || e->model->type != mod_brush)
					continue;
				brush_state = R_BrushEntityRenderState(e,
					BRUSH_SURFACE_REGULAR, 1.0f);
				if (!brush_state.visible)
					continue;
				item_trans = brush_state.translucent;
				if (!item_trans)
				{
					if (r_speeds.integer >= 2) rprof_ents_n_brush_loop++;
					R_DrawBrushModel (e, false);
				}
				else
				{
					pLeaf = Mod_PointInLeaf (e->origin, cl.worldmodel);
					if (pLeaf->contents != CONTENTS_WATER)
						cl_transvisedicts[cl_numtransvisedicts++].ent = e;
					else
						cl_transwateredicts[cl_numtranswateredicts++].ent = e;
				}
			}
			R_EndBrushBatch();
			if (r_speeds.integer >= 2)
				rprof_cpu_phase1_loop = Sys_DoubleTime() - _t0leg;
		}
	}

	double _t0p2 = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
	/* Phase 2: alias-fallback + sprite (latter deferred to trans pass) */
	for (i = 0; i < cl_numvisedicts; i++)
	{
		e = cl_visedicts[i];
		if (!e->model || e->model->type == mod_brush)
			continue;
		if (e == &cl_entities[cl.viewentity] && !use_instancing)
			e->angles[0] *= 0.3;	// chase-cam pitch adj. by FrikaC

		switch (e->model->type)
		{
		case mod_alias:
		{
			/* Optional hard entity draw distance (r_entdist).
			 *
			 * The legacy "< 4 px screen size" LOD cull
			 * (radius * radius * 40000) was removed — Ironwail
			 * doesn't have one, and the threshold was too
			 * aggressive for small-radius models (popped in/out as
			 * the player moved on dense maps).  uhexen2-l0ac. */
			if (r_entdist.value > 0)
			{
				float dx = e->origin[0] - r_origin[0];
				float dy = e->origin[1] - r_origin[1];
				float dz = e->origin[2] - r_origin[2];
				float dist_sq = dx*dx + dy*dy + dz*dz;
				if (dist_sq > r_entdist.value * r_entdist.value &&
				    e != &cl_entities[cl.viewentity])
					break;
			}

			item_trans = ((e->drawflags & DRF_TRANSLUCENT) ||
					(e->model->flags & (EF_TRANSPARENT|EF_HOLEY|EF_SPECIAL_TRANS)) ||
					(e->alpha != ENTALPHA_DEFAULT && !ENTALPHA_OPAQUE(e->alpha))) != 0;
			if (!item_trans)
			{
				if (!use_instancing || !inst_collected[i])
				{
					double _t0al = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
					R_DrawAliasModel (e);
					if (r_speeds.integer >= 2)
					{
						rprof_cpu_alias_legacy += Sys_DoubleTime() - _t0al;
						rprof_ents_n_alias_loop++;
					}
				}
			}
			break;
		}

		case mod_sprite:
			item_trans = true;
			break;

		default:
			item_trans = false;
			break;
		}

		if (item_trans)
		{
			pLeaf = Mod_PointInLeaf (e->origin, cl.worldmodel);
			if (pLeaf->contents != CONTENTS_WATER)
				cl_transvisedicts[cl_numtransvisedicts++].ent = e;
			else
				cl_transwateredicts[cl_numtranswateredicts++].ent = e;
		}
	}

	if (r_speeds.integer >= 2)
	{
		rprof_cpu_phase2_loop = Sys_DoubleTime() - _t0p2;
		rprof_cpu_ents_loop = Sys_DoubleTime() - _t0loop;
	}

	/* Clean up GPU alias state left bound across entities */
	GL_UnbindVertexArray ();
	R_UseProgram (0);
}


/*
================
R_DrawTransEntitiesOnList
Implemented by: jack
================
*/

/*
 * R_AlphaSortRadix
 *
 * LSD radix sort over the 4 bytes of the IEEE 754 bit pattern of `len`.
 * `len` is a squared distance (always >= 0), so the unsigned bit pattern
 * compares in the same order as the float value.  Inverting the bits
 * makes the natural ascending sort yield descending output (back-to-
 * front) without an extra reverse pass.  Stable, O(n), matches Ironwail.
 */
static void R_AlphaSortRadix (sortedent_t *ents, int n)
{
	static sortedent_t	tmp[MAX_VISEDICTS];
	uint32_t		hist[4][256];
	int			i, b;
	sortedent_t		*src, *dst, *swap;

	if (n < 2)
		return;

	memset (hist, 0, sizeof (hist));
	for (i = 0; i < n; i++)
	{
		uint32_t bits;
		memcpy (&bits, &ents[i].len, 4);
		bits = ~bits;
		hist[0][(bits      ) & 0xFF]++;
		hist[1][(bits >>  8) & 0xFF]++;
		hist[2][(bits >> 16) & 0xFF]++;
		hist[3][(bits >> 24) & 0xFF]++;
	}

	for (b = 0; b < 4; b++)
	{
		uint32_t s = 0;
		for (i = 0; i < 256; i++)
		{
			uint32_t c = hist[b][i];
			hist[b][i] = s;
			s += c;
		}
	}

	src = ents;
	dst = tmp;
	for (b = 0; b < 4; b++)
	{
		for (i = 0; i < n; i++)
		{
			uint32_t bits;
			memcpy (&bits, &src[i].len, 4);
			bits = ~bits;
			dst[hist[b][(bits >> (b * 8)) & 0xFF]++] = src[i];
		}
		swap = src; src = dst; dst = swap;
	}
	/* 4 swaps -> src is back at `ents`, which holds the final result. */
}

static void R_DrawTransEntitiesOnList (qboolean inwater)
{
	int		i;
	int		numents;
	sortedent_t	*theents;
	entity_t	*e;
	int	depthMaskWrite = 0;
	vec3_t	result;

	theents = (inwater) ? cl_transwateredicts : cl_transvisedicts;
	numents = (inwater) ? cl_numtranswateredicts : cl_numtransvisedicts;

	for (i = 0; i < numents; i++)
	{
		VectorSubtract(theents[i].ent->origin, r_origin, result);
	//	theents[i].len = VectorLength(result);
		theents[i].len = (result[0] * result[0]) + (result[1] * result[1]) + (result[2] * result[2]);
	}

	/* map_checks turns the sort off so a mapper sees the draw order their
	 * translucent brushwork actually produces, rather than the one the
	 * engine rescued.  uhexen2-a5nn.34 */
	if (r_alphasort.integer && !map_checks.integer)
		R_AlphaSortRadix (theents, numents);

	R_SetDepthMask (false);
	for (i = 0; i < numents; i++)
	{
		e = theents[i].ent;

		if (!e->model)
			continue;

		switch (e->model->type)
		{
		case mod_alias:
			/* depth-write toggle gated for OIT pass */
			if (!depthMaskWrite && !OIT_InPass())
			{
				depthMaskWrite = 1;
				R_SetDepthMask (true);
			}
			/* A mod's in-view menu panel is UI wearing world geometry's
			 * clothes, so it has to read like UI: never occluded.  Once
			 * r_menupanel_dist pushes it away from the eye it is far enough
			 * out to intersect a wall in tight geometry, and the depth test
			 * would swallow the menu exactly when the player opened it.
			 * Depth test off for the panel, depth write off with it so the
			 * hole it would otherwise punch does not eat anything drawn
			 * afterwards.  uhexen2-461l */
			if (R_IsMenuPanel(e))
			{
				R_SetDepthTest (false);
				R_SetDepthMask (false);
				R_DrawAliasModel (e);
				R_SetDepthTest (true);
				R_SetDepthMask (depthMaskWrite ? true : false);
			}
			else
			{
				R_DrawAliasModel (e);
			}
			break;
		case mod_brush:
			if (!depthMaskWrite && !OIT_InPass())
			{
				depthMaskWrite = 1;
				R_SetDepthMask (true);
			}
			R_DrawBrushModel (e, true);
			break;
		case mod_sprite:
			if (depthMaskWrite && !OIT_InPass())
			{
				depthMaskWrite = 0;
				R_SetDepthMask (false);
			}
			R_DrawSpriteModel (e);
			break;
		}
	}

	if (!depthMaskWrite && !OIT_InPass())
		R_SetDepthMask (true);

	/* Clean up GPU alias state left bound across entities */
	GL_UnbindVertexArray ();
	R_UseProgram (0);
}

//=============================================================================


// Glow styles. These rely on unchanged game code!
#define	TORCH_STYLE	1	/* Flicker	*/
#define	MISSILE_STYLE	6	/* Flicker	*/
#define	PULSE_STYLE	11	/* Slow pulse	*/

// Per-entity PimpModel overrides, keyed by entity number
static pimp_override_t	pimp_overrides[MAX_EDICTS];

/* The entity numbers whose override carries a self-only orb or cast light
 * (spawnflag 16 with 4 or 8), so neither the glow pass nor the client's light
 * pass need walk all MAX_EDICTS overrides every frame.  An entry outlives its
 * override (ED_Free only clears .active); R_GetPimpSelfOnly drops it then.
 * #518, #522 */
#define	MAX_PIMP_SELF_ONLY	1024
static int	pimp_self_only[MAX_PIMP_SELF_ONLY];
static int	num_pimp_self_only;

void R_ClearPimpOverrides (void)
{
	memset(pimp_overrides, 0, sizeof(pimp_overrides));
	num_pimp_self_only = 0;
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

/* The registered controllers that still carry a self-only orb or light.  An
 * entry whose override was freed, or re-pimped with neither, is dropped here,
 * so the glow pass and CL_PimpSelfLights read the same list. */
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

pimp_override_t *R_GetPimpOverride (int entnum)
{
	if (entnum < 0 || entnum >= MAX_EDICTS)
		return NULL;
	return &pimp_overrides[entnum];
}

// Returns model flags for an entity, with per-entity trail overrides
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

// Returns combined ex_flags for an entity (pimp override | model defaults)
// and sets *gsettings_out to the active glow settings
static float null_glow_settings[GLOW_SETTINGS_COUNT];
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

/* r_glowinfo: every orb the last R_DrawAllGlows drew, the observable
 * tools/pimp-orb-check.sh reads (#518).  Orbs are additive flares a frame
 * cannot attribute to an entity, and nothing else counts them. */
#define	MAX_GLOWINFO	256
typedef struct
{
	int		entnum;		/* -1: not in cl_entities (a static) */
	int		effects;
	const char	*model;
	vec3_t		origin;
	float		radius;
	float		color[3];
} glowinfo_t;
static glowinfo_t	r_glowinfo[MAX_GLOWINFO];
static int		r_numglowinfo;	/* may exceed MAX_GLOWINFO */

static void R_RecordGlow (entity_t *e, int entnum, float radius, const float *gsettings)
{
	glowinfo_t	*g;

	if (r_numglowinfo++ >= MAX_GLOWINFO)
		return;
	g = &r_glowinfo[r_numglowinfo - 1];
	g->entnum = (entnum >= 0 && entnum < MAX_EDICTS) ? entnum : -1;
	g->effects = e->effects;
	g->model = e->model->name;
	VectorCopy (e->origin, g->origin);
	g->radius = radius;
	g->color[0] = gsettings[COLOR_R];
	g->color[1] = gsettings[COLOR_G];
	g->color[2] = gsettings[COLOR_B];
}

void R_GlowInfo_f (void)
{
	int		i, n = q_min(r_numglowinfo, MAX_GLOWINFO);
	glowinfo_t	*g;

	Con_Printf ("--- r_glowinfo: %d orb(s) last frame ---\n", r_numglowinfo);
	for (i = 0, g = r_glowinfo; i < n; i++, g++)
		Con_Printf ("[%3d] num=%-5d ef=%08x r=%5.1f col=(%.2f,%.2f,%.2f) org=(%.0f,%.0f,%.0f) ent=%s\n",
			i, g->entnum, g->effects, g->radius,
			g->color[0], g->color[1], g->color[2],
			g->origin[0], g->origin[1], g->origin[2], g->model);
	Con_Printf ("--- end r_glowinfo ---\n");
}

/* entnum keys the pimp override, and is passed rather than taken from
 * e - cl_entities because a self-only orb has no client entity (#518). */
static void R_DrawGlow (entity_t *e, int entnum)
{
	qmodel_t	*clmodel;
	pimp_override_t	*pimp;

	clmodel = e->model;
	pimp = (entnum >= 0 && entnum < MAX_EDICTS && pimp_overrides[entnum].active)
		? &pimp_overrides[entnum] : NULL;

	float *gsettings = pimp ? pimp->glow_settings : clmodel->glow_settings;
	int glow_flags = (pimp ? pimp->ex_flags : 0) | clmodel->ex_flags;

	// If the orb is firing because of an engine-set XF_*GLOW flag on the
	// model and the per-entity override didn't explicitly request the orb
	// (no EF_GLOW in the override's own ex_flags), use the model's
	// canonical glow color rather than the override's. The override's
	// color was set by the QC for a different effect (e.g. EF_ILLUMINATE
	// dlight color on demo1's misc_modelpimp artifacts) and should not
	// recolor an engine-known orb (red mana, orange torch, etc.).
	if (clmodel)
	{
		int pimp_ex = pimp ? pimp->ex_flags : 0;
		if (!(pimp_ex & EF_GLOW) &&
		    (clmodel->ex_flags & (XF_TORCH_GLOW | XF_GLOW | XF_MISSILE_GLOW)))
		{
			gsettings = clmodel->glow_settings;
		}
	}

	// Torches & Flames
	if ((gl_glows.integer && (glow_flags & XF_TORCH_GLOW)) ||
	    (gl_missile_glows.integer && (glow_flags & XF_MISSILE_GLOW)) ||
	    (gl_other_glows.integer && (glow_flags & (XF_GLOW | EF_GLOW))) )
	{
		// NOTE: It would be better if we batched these up.
		//	 All those state changes are not nice. KH
		vec3_t	lightorigin;		// Origin of torch.
		vec3_t	glow_vect;		// Vector to torch.
		float	radius;			// Radius of torch flare.
		float	distance;		// Vector distance to torch.
		float	intensity;		// Intensity of torch flare.
		int	i, j;
		vec3_t	vp2;

		// NOTE: I don't think this is centered on the model.
		VectorCopy(e->origin, lightorigin);

		radius = 20.0f;

		// for mana, make it bit bigger
		if ( !q_strncasecmp(clmodel->name, "models/i_btmana", 15))
			radius += 5.0f;

		// Use custom radius if set
		if (gsettings[ORB_RADIUS] > 1)
			radius = gsettings[ORB_RADIUS];

		VectorSubtract(lightorigin, r_origin, vp2);

		// See if view is outside the light.
		distance = VectorLengthFast(vp2);

		if (distance > radius)
		{
			float visibility = Fog_GlowVisibility (distance, vp2);
			R_RecordGlow (e, entnum, radius, gsettings);
			VectorNormalizeFast(vp2);
			GL_PushMatrix();

			// Translate the glow to coincide with the flame. KH
			if (glow_flags & XF_TORCH_GLOW)
			{
				if (glow_flags & XF_TORCH_GLOW_EGYPT)	// egypt torch fix
					GL_Translatef (cos(e->angles[1]/180*M_PI)*8.0f + gsettings[ORB_OFFSET_X], sin(e->angles[1]/180*M_PI)*8.0f + gsettings[ORB_OFFSET_Y], 16.0f + gsettings[ORB_OFFSET_Z]);
				else	GL_Translatef (gsettings[ORB_OFFSET_X], gsettings[ORB_OFFSET_Y], 8.0f + gsettings[ORB_OFFSET_Z]);
			}

			// 'floating' movement
			if (clmodel->flags & EF_ROTATE || glow_flags & EF_FLOAT)
				GL_Translatef (gsettings[ORB_OFFSET_X], gsettings[ORB_OFFSET_Y], sin(e->origin[0] + e->origin[1] + (cl.time*3))*5.5 + gsettings[ORB_OFFSET_Z]);

			// Diminish torch flare inversely with distance.
			intensity = (1024.0f - distance) / 1024.0f;

			// Invert (fades as you approach).
			intensity = (1.0f - intensity);

			// Clamp, but don't let the flare disappear.
			if (intensity > 1.0f)
				intensity = 1.0f;
			else if (intensity < 0.0f)
				intensity = 0.0f;

			// Now modulate with flicker using LIGHT_STYLE from glow_settings.
			// Match Shanjaq: only gate on cl_lightstyle[].length (style 0 plays
			// its ramp normally if present).
			j = 0;	// avoid compiler warning
			{
				int style = (int)gsettings[LIGHT_STYLE];
				if (style < 0 || style >= MAX_LIGHTSTYLES)
					style = 0;
				i = (int)(cl.time*10);
				if (!cl_lightstyle[style].length) {
					j = 256;
				}
				else if (r_flatlightstyles.integer == 1 ||
					 r_flatlightstyles.integer == 2)
				{
					/* The corona flicker is a lightstyle animation
					 * like any other, so r_flatlightstyles has to
					 * still it too -- a player who set the cvar to
					 * stop things flashing would not accept "except
					 * the torch flares".  This glow path is ours,
					 * not Ironwail's, so upstream has nothing here
					 * to copy. */
					j = ((r_flatlightstyles.integer == 2
						? cl_lightstyle[style].peak
						: cl_lightstyle[style].average) - 'a') * 22;
				}
				else
				{
					j = i % cl_lightstyle[style].length;
					j = cl_lightstyle[style].map[j] - 'a';
					j = j * 22;
				}
			}

			intensity *= ((float)j / 255.0f);

			// Scale non-torch glows by gl_glow_intensity
			if (!(glow_flags & XF_TORCH_GLOW) && gl_glow_intensity.value < 1.0f)
				intensity *= gl_glow_intensity.value;

			intensity *= visibility;

			GL_ImmBegin ();

			GL_ImmColor4f (gsettings[COLOR_R]*intensity,
					gsettings[COLOR_G]*intensity,
					gsettings[COLOR_B]*intensity,
					gsettings[COLOR_A]);

			for (i = 0; i < 3; i++)
				glow_vect[i] = lightorigin[i] - vp2[i]*radius;

			GL_ImmVertex3f (glow_vect[0], glow_vect[1], glow_vect[2]);

			GL_ImmColor4f (0.0f, 0.0f, 0.0f, 1.0f);

			for (i = 16; i >= 0; i--)
			{
				float a = i / 16.0f * M_PI * 2;

				for (j = 0; j < 3; j++)
					glow_vect[j] = lightorigin[j] + vright[j]*cos(a)*radius + vup[j]*sin(a)*radius;

				GL_ImmVertex3f (glow_vect[0], glow_vect[1], glow_vect[2]);
			}

			GL_ImmEnd (GL_TRIANGLE_FAN, &gl_shader_flat);
			// Restore previous matrix
			GL_PopMatrix();
		}
	}
}

static void R_DrawAllGlows (void)
{
	static byte	drawn[(MAX_EDICTS + 7) / 8];
	const int	*self;
	int		i, n;
	entity_t	*e;

	r_numglowinfo = 0;

	if (!gl_glows.integer && !gl_missile_glows.integer && !gl_other_glows.integer)
		return;

	if (!r_drawentities.integer)
		return;

	R_SetDepthMask (false);
	R_SetBlend (true);
	R_SetBlendFunc (GL_ONE, GL_ONE);

	memset (drawn, 0, sizeof(drawn));
	for (i = 0; i < cl_numvisedicts; i++)
	{
		e = cl_visedicts[i];

		if (e->model && e->model->type == mod_alias)
		{
			int	entnum = (int)(e - cl_entities);

			if (entnum >= 0 && entnum < MAX_EDICTS)
				drawn[entnum >> 3] |= 1 << (entnum & 7);
			R_DrawGlow (e, entnum);
		}
	}

	/* Self-only misc_modelpimp orbs (#518), drawn from the override at the
	 * controller's origin: the controller is EF_NODRAW, so it is never sent
	 * and there is no client entity for it.  One the client does draw (a
	 * visible entity pimped 4+16) already had its orb above. */
	n = R_GetPimpSelfOnly (&self);
	for (i = 0; i < n; i++)
	{
		int		entnum = self[i];
		pimp_override_t	*pimp = &pimp_overrides[entnum];
		entity_t	orb;

		if (!pimp->self_orb)
			continue;	/* a self-only light: CL_PimpSelfLights */
		if (drawn[entnum >> 3] & (1 << (entnum & 7)))
			continue;
		if (!pimp->model || pimp->model->type != mod_alias)
			continue;
		memset (&orb, 0, sizeof(orb));
		orb.model = pimp->model;
		orb.effects = EF_NODRAW;
		VectorCopy (pimp->origin, orb.origin);
		R_DrawGlow (&orb, entnum);
	}

	R_SetBlend (false);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	R_SetDepthMask (true);
}

//=============================================================================


/* Whether the weapon in hand is drawn at all.  Shared by R_DrawViewModel and
 * the r_showtris pass (GitHub #81), so the wireframe outlines exactly the
 * weapon that is on screen. */
static qboolean R_ViewModelVisible (void)
{
	return !r_envmap && cl.viewent.model &&
	       cl.v.health > 0 &&
	       !chase_active.integer &&
//rjr	       !(cl.items & IT_INVISIBILITY) &&
	       r_drawviewmodel.integer &&
	       r_drawentities.integer &&
	       scr_viewsize.integer < 140;
}

/* The viewmodel's own depth slice and weapon FOV, around its draw.  depthrange
 * false keeps the caller's range: r_showtris 1 draws through everything. */
static void R_ViewModelBegin (qboolean depthrange)
{
	// hack the depth range to prevent view model from poking into walls.
	// Reversed-Z: near is gldepthmax (1.0), so the viewmodel slice sits
	// at the upper 30% of the range instead of the lower 30%.
	if (depthrange)
	{
		if (gl_clipcontrol_able)
			R_SetDepthRange (gldepthmax - 0.3*(gldepthmax-gldepthmin), gldepthmax);
		else
			R_SetDepthRange (gldepthmin, gldepthmin + 0.3*(gldepthmax-gldepthmin));
	}

	/* override projection for weapon FOV if set */
	if (r_viewmodel_fov.value > 0)
	{
		float fov = r_viewmodel_fov.value;
		float aspect = (float)r_refdef.vrect.width / (float)r_refdef.vrect.height;
		GLdouble xmax, ymax;
		if (fov < 30) fov = 30;
		if (fov > 170) fov = 170;
		ymax = 4.0 * tan(fov * M_PI / 360.0);
		xmax = ymax * aspect;
		GL_MatrixMode(GL_MAT_PROJECTION);
		GL_PushMatrix();
		GL_LoadIdentity();
		GL_Frustum(-xmax, xmax, -ymax, ymax, 4.0, 16384);
		GL_MatrixMode(GL_MAT_MODELVIEW);
	}
}

static void R_ViewModelEnd (void)
{
	if (r_viewmodel_fov.value > 0)
	{
		GL_MatrixMode(GL_MAT_PROJECTION);
		GL_PopMatrix();
		GL_MatrixMode(GL_MAT_MODELVIEW);
	}

	R_SetDepthRange (gldepthmin, gldepthmax);
}

/*
=============
R_DrawViewModel
=============
*/
static void R_DrawViewModel (void)
{
	int			lnum;
	vec3_t		dist;
	float		add;
	dlight_t	*dl;
	entity_t	*e;

	e = &cl.viewent;

	if (!e->model)
		return;

	ambientlight = R_LightPointColor (e->origin, &e->lightcache);
	if (lightcolor[0] < 24)
		lightcolor[0] = 24;
	if (lightcolor[1] < 24)
		lightcolor[1] = 24;
	if (lightcolor[2] < 24)
		lightcolor[2] = 24;
	if (ambientlight < 24)
		ambientlight = 24;		// always give some light on gun

// add dynamic lights
	if (!r_dynamic.integer)
		goto skip_dlights;
	for (lnum = 0; lnum < MAX_DLIGHTS; lnum++)
	{
		dl = &cl_dlights[lnum];
		if (!dl->radius)
			continue;
		if (dl->die < cl.time)
			continue;

		VectorSubtract (e->origin, dl->origin, dist);
		add = dl->radius - VectorLengthFast(dist);
		if (add > 0)
		{
			lightcolor[0] += (float) (dl->color[0] * add);
			lightcolor[1] += (float) (dl->color[1] * add);
			lightcolor[2] += (float) (dl->color[2] * add);

			ambientlight += add;
		}
	}
skip_dlights:

	cl.light_level = ambientlight;

	if (!R_ViewModelVisible ())
		return;

	R_ViewModelBegin (true);
	AlwaysDrawModel = true;
	R_DrawAliasModel (e);
	AlwaysDrawModel = false;
	R_ViewModelEnd ();
}

//=============================================================================


/*
===============
R_MarkLeaves
===============
*/
static void R_MarkLeaves (void)
{
	byte	*vis;
	mnode_t	*node;
	int		i;
	byte	solid[4096];

	if (r_oldviewleaf == r_viewleaf && !r_novis.integer)
		return;

	if (mirror)
		return;

	r_visframecount++;
	r_oldviewleaf = r_viewleaf;

	if (r_novis.integer)
	{
		vis = solid;
		memset (solid, 0xff, (cl.worldmodel->numleafs+7)>>3);
	}
	else
		vis = Mod_LeafPVS (r_viewleaf, cl.worldmodel);

	for (i = 0; i < cl.worldmodel->numleafs; i++)
	{
		if ( vis[i>>3] & (1<<(i&7)) )
		{
			node = (mnode_t *)&cl.worldmodel->leafs[i+1];
			do
			{
				if (node->visframe == r_visframecount)
					break;
				node->visframe = r_visframecount;
				node = node->parent;
			} while (node);
		}
	}
}

//=============================================================================


/*
=================
GL_DoGamma

Draws a fullscreen quad for gamma correction.  (Its GL_DrawBlendPoly()
helper is gone — R_PolyBlend inlines the same quad because it has a
colour to set, and this block has been #if 0 for as long.)
Idea originally from LordHavoc.
This trick is useful if normal ways of gamma
adjustment fail: In case of 3dfx Voodoo1/2/Rush,
we can't use 3dfx specific extensions in unix,
so this can be our friend at a cost of 4-5 fps.
To be called from R_PolyBlend().
=================
*/
#if 0
static void GL_DoGamma (void)
{
	if (v_gamma.value >= 1)
		return;

	R_SetBlendFunc (GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA);

	GL_ImmBegin ();
	GL_ImmColor4f (1, 1, 1, v_gamma.value);
	GL_ImmVertex3f (10, 100, 100);
	GL_ImmVertex3f (10, -100, 100);
	GL_ImmVertex3f (10, -100, -100);
	GL_ImmVertex3f (10, 100, -100);
	GL_ImmEnd (GL_QUADS, &gl_shader_flat);

	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}
#endif

/*
============
R_PolyBlend
============
*/
static void R_PolyBlend (void)
{
	if (!gl_polyblend.integer || gl_cshiftpercent.value <= 0)
		return;

	if (!v_blend[3])
		return;

	R_SetBlend (true);
	R_SetDepthTest (false);
	GL_SetAlphaThreshold(0.0f);

	GL_LoadIdentity();
	GL_Rotatef(-90, 1, 0, 0);
	GL_Rotatef(90, 0, 0, 1);

	{
		float alpha = v_blend[3] * (gl_cshiftpercent.value / 100.0f);
		if (alpha > 1) alpha = 1;
		GL_ImmBegin ();
		GL_ImmColor4f (v_blend[0], v_blend[1], v_blend[2], alpha);
		GL_ImmVertex3f (10, 100, 100);
		GL_ImmVertex3f (10, -100, 100);
		GL_ImmVertex3f (10, -100, -100);
		GL_ImmVertex3f (10, 100, -100);
		GL_ImmEnd (GL_QUADS, &gl_shader_flat);
	}

	/*GL_DoGamma ();*/

	R_SetBlend (false);
}

//=============================================================================


static int SignbitsForPlane (mplane_t *out)
{
	int	bits, j;

	// for fast box on planeside test

	bits = 0;
	for (j = 0; j < 3; j++)
	{
		if (out->normal[j] < 0)
			bits |= 1<<j;
	}
	return bits;
}

/*
===============
TurnVector -- johnfitz

turn forward towards side on the plane defined by forward and side
if angle = 90, the result will be equal to side
assumes side and forward are perpendicular, and normalized
to turn away from side, use a negative angle
===============
*/
static void TurnVector (vec3_t out, const vec3_t forward, const vec3_t side, float angle)
{
	float	scale_forward, scale_side;

	scale_forward = cos(angle * M_PI / 180.0);
	scale_side = sin(angle * M_PI / 180.0);

	out[0] = scale_forward*forward[0] + scale_side*side[0];
	out[1] = scale_forward*forward[1] + scale_side*side[1];
	out[2] = scale_forward*forward[2] + scale_side*side[2];
}

/*
===============
R_BuildFrustum

The four side planes for one camera, written into `out' instead of into the
frustum[] global.

Split out of R_SetFrustum for R_PushDlights, which has to cull against THIS
frame's camera and runs before R_SetupFrame and R_SetFrustum have written
r_origin and frustum[] -- see the comment there.  Kept as one implementation so
the dlight cull cannot drift away from the planes the renderer actually uses.
uhexen2-137k
===============
*/
void R_BuildFrustum (const vec3_t origin, const vec3_t pn, const vec3_t right,
		     const vec3_t up, float fov_x, float fov_y, mplane_t out[4])
{
	int		i;

	if (fov_x == 90)
	{
		// front side is visible
		VectorAdd (pn, right, out[0].normal);
		VectorSubtract (pn, right, out[1].normal);
		VectorAdd (pn, up, out[2].normal);
		VectorSubtract (pn, up, out[3].normal);
	}
	else
	{
		TurnVector(out[0].normal, pn, right, fov_x/2 - 90);	// left plane
		TurnVector(out[1].normal, pn, right, 90 - fov_x/2);	// right plane
		TurnVector(out[2].normal, pn, up,    90 - fov_y/2);	// bottom plane
		TurnVector(out[3].normal, pn, up,    fov_y/2 - 90);	// top plane
	}

	for (i = 0; i < 4; i++)
	{
		out[i].type = PLANE_ANYZ;
		out[i].dist = DotProduct (origin, out[i].normal);
		out[i].signbits = SignbitsForPlane (&out[i]);
	}
}

static void R_SetFrustum (void)
{
	R_BuildFrustum (r_origin, vpn, vright, vup,
			r_refdef.fov_x, r_refdef.fov_y, frustum);
}


/*
===============
R_SetupWorldFrame

The world fragment stages' per-frame values, from r_viewleaf and the cvars.
R_SetupFrame's, and again R_Mirror's once it has put the view back: the
reflected R_SetupFrame wrote them from the reflected leaf (#517).
===============
*/
static void R_SetupWorldFrame (void)
{
	/* The world fragment stages' per-frame values, into the world frame
	 * record every world draw copies into WorldFrag and FragParams (#450 W2).
	 * Set once per frame (immediately after r_viewleaf updates), as they
	 * were when each was a loose uniform pushed to all three world programs
	 * here -- one write now, because one shared block cannot hold a value
	 * per program, which is also what retires the trap those three uploads
	 * kept documenting: a translucent surface on the OIT twin rendering
	 * uncausticked (uhexen2-uxpp) or flat (uhexen2-mfql) next to the opaque
	 * one.
	 *   caustics    Either the view's intensity or a projected frame
	 *               masked by each BSP face, independent of the camera.
	 *   bicubic     r_lightmap_bicubic (uhexen2-b2f0).
	 *   debug       r_fullbright whites out the lightmap sample, r_lightmap
	 *               the diffuse one and the fullbright mask, so the two
	 *               halves of a world fragment can be looked at separately
	 *               (uhexen2-isq7).
	 *   material    the intensities are global cvars; whether a texture has
	 *               maps is what is bound at units 3 and 4 (uhexen2-mfql).
	 *   softemu     R_SoftEmuParams, all zeros at r_softemu 0, the default
	 *               (uhexen2-a5nn.3).
	 *   span cell   the 1997 span cell (#176), always written, so turning
	 *               the cvar off reaches the next frame; lit water brackets
	 *               its own (R_SetSpanCell).
	 * Overbright is not here: each world draw path passes it per draw,
	 * the one R_WorldOverbright value (see r_worldfrag_t). */
	{
		float	mat[3], se[4];

		R_TextEff_SetupFrame (cl.time);
		GL_MaterialParams (mat);
		R_SoftEmuParams (se);
		R_SetWorldFrame (r_surface_caustics ? r_caustics_intensity.value : R_CausticsIntensity(), (float)cl.time,
				 r_lightmap_bicubic.integer ? 1.0f : 0.0f,
				 r_fullbright.integer ? 1.0f : 0.0f,
				 r_lightmap.integer ? 1.0f : 0.0f, mat, se);
		R_SetWorldSpans (R_SpanCell (false));
		/* Nothing bound on the way out, as when this block ended its
		 * per-program uploads; tools/test_world_vert_block.py's flow pass
		 * counts on it, since the cheat clamp above may run a cvar
		 * callback. */
		R_UseProgram (0);
	}
}

/*
===============
R_SetupFrame
===============
*/
static void R_SetupFrame (void)
{
// don't allow cheats in multiplayer
	if (cl.maxclients > 1)
		Cvar_SetQuick (&r_fullbright, "0");

	R_AnimateLight ();

	r_framecount++;

// build the transformation matrix for the given view angles
	VectorCopy (r_refdef.vieworg, r_origin);

	AngleVectors (r_refdef.viewangles, vpn, vright, vup);

// current viewleaf
	r_oldviewleaf = r_viewleaf;
	r_viewleaf = Mod_PointInLeaf (r_origin, cl.worldmodel);

	V_SetContentsColor (r_viewleaf->contents);
	V_CalcBlend ();

	R_SetupWorldFrame ();

	r_cache_thrash = false;

	/* No counter reset here: this runs for the reflected view too, and
	 * zeroing there dropped the view's own polys from r_speeds (#517).
	 * R_RenderView resets them once a frame. */
}


#define NEARCLIP	4

/* r_speeds 2's shadow-map buckets (#97): the GPU pair is defined with the
 * profiler below; the CPU half, R_Shadow_Prepare, is timed here. */
static void R_ProfileShadowTimestamp (qboolean end);
static double	rprof_cpu_shadow;

/*
=============
R_SetupGL
=============
*/
static void R_SetupGL (void)
{
	int	x, x2, y2, y, w, h;

	/* default: discard fully transparent pixels (alpha=0) but keep
	 * semi-transparent ones. Fence/holey textures set 0.666 where needed. */
	GL_SetAlphaThreshold(0.01f);

	//
	// set up viewpoint
	//
	x  =  r_refdef.vrect.x * glwidth/vid.width;
	x2 = (r_refdef.vrect.x + r_refdef.vrect.width) * glwidth/vid.width;
	y  = (vid.height - r_refdef.vrect.y) * glheight/vid.height;
	y2 = (vid.height - (r_refdef.vrect.y + r_refdef.vrect.height)) * glheight/vid.height;

	// fudge around because of frac screen scale
	if (x > 0)
		x--;
	if (x2 < glwidth)
		x2++;
	if (y2 < 0)
		y2--;
	if (y < glheight)
		y++;

	w = x2 - x;
	h = y - y2;

	R_SetViewport (glx + x, gly + y2, w, h);

	{
		GLdouble xmax = NEARCLIP * tan(r_refdef.fov_x * M_PI / 360.0);
		GLdouble ymax = NEARCLIP * tan(r_refdef.fov_y * M_PI / 360.0);
		/* Far plane from gl_farclip rather than the 16384 that used to be
		 * written here, which left the cvar of that name -- Ironwail's and
		 * QuakeSpasm's name for exactly this -- accepting values and doing
		 * nothing.  Clamped rather than trusted: the low bound keeps a stray
		 * small value from clipping the view into uselessness with no
		 * obvious way back, and the high bound is well inside what
		 * reversed-Z handles without precision loss.  uhexen2-li13. */
		GLdouble zfar = gl_farclip.value;
		if (zfar < 4096.0) zfar = 4096.0;
		else if (zfar > 262144.0) zfar = 262144.0;
		/* The submerged projection only narrows the view, so the normal
		 * frustum remains conservative. Keep refdef intact for the next
		 * frame (including paused views) and the HUD. */
		if (r_js_display.integer && waterscreendeform.value > 0 &&
		    (r_viewleaf->contents == CONTENTS_WATER || r_viewleaf->contents == CONTENTS_SLIME ||
		     r_viewleaf->contents == CONTENTS_LAVA))
			JS_DeformProjection (cl.time, waterscreendeform.value, r_refdef.fov_y,
					     NEARCLIP, &xmax, &ymax);
		GL_MatrixMode(GL_MAT_PROJECTION);
		GL_LoadIdentity();
		GL_Frustum(-xmax, xmax, -ymax, ymax, NEARCLIP, zfar);
	}

	if (mirror)
	{
		if (mirror_plane->normal[2])
			GL_Scalef(1, -1, 1);
		else
			GL_Scalef(-1, 1, 1);
		R_SetCullFace (GL_BACK);
	}
	else
		R_SetCullFace (GL_FRONT);

	GL_MatrixMode(GL_MAT_MODELVIEW);
	GL_LoadIdentity();
	GL_Rotatef(-90, 1, 0, 0);
	GL_Rotatef(90, 0, 0, 1);
	GL_Rotatef(-r_refdef.viewangles[2], 1, 0, 0);
	GL_Rotatef(-r_refdef.viewangles[0], 0, 1, 0);
	GL_Rotatef(-r_refdef.viewangles[1], 0, 0, 1);
	GL_Translatef(-r_refdef.vieworg[0], -r_refdef.vieworg[1], -r_refdef.vieworg[2]);

	GL_GetModelview(r_world_matrix);

	//
	// set drawing parms
	//
	if (gl_cull.integer)
		R_SetCull (true);
	else
		R_SetCull (false);

	R_SetBlend (false);
	R_SetDepthTest (true);

	/* The view and projection are final here, which is what the froxel grid
	 * needs (uhexen2-a5nn.1).  The bind immediately after hands the finished
	 * grid to the three world programs, and has to follow the update in the
	 * same breath: the froxel lookup constants it uploads describe the very
	 * viewport and depth-slice mapping the grid was just clustered against.
	 * uhexen2-26bm. */
	R_LightCluster_Update ();
	R_LightCluster_BindForWorld ();
	R_LightCluster_BindForAlias ();	/* uhexen2-waum, phase C */
	/* The dynamic-light cube shadow maps (#97, P3/P4): after the cluster
	 * update, whose light list their block indexes, and before anything is
	 * drawn.  Not in the mirror pass: its lights and so its block are the
	 * main pass's, already bound, and redrawing maps there would only spend
	 * the frame's update budget twice. */
	if (!mirror)
	{
		double t0 = (r_speeds.integer >= 2) ? Sys_DoubleTime () : 0;
		R_Shadow_Prepare ();
		if (r_speeds.integer >= 2)
			rprof_cpu_shadow = Sys_DoubleTime () - t0;
		R_ProfileShadowTimestamp (false);
		R_Shadow_Draw ();
		R_ProfileShadowTimestamp (true);
	}
	/* After the cluster update, whose SSBO carries LightStyles[]: the GPU
	 * lightstyle mode reads them, and may rebuild the lightmaps here if the
	 * mode it wants has changed (#439). */
	R_LightStyles_FrameSetup ();
}

/*
================
R_RenderScene

r_refdef must be set before the first call
================
*/
/* CPU sub-pass timers for r_speeds >= 2 — used by R_RenderScene below
 * and reported in R_ProfileReport above. */
static double	rprof_cpu_marklv;
static double	rprof_cpu_drawworld;
static double	rprof_cpu_sky;
static double	rprof_cpu_ents;
static double	rprof_cpu_glows;
static double	rprof_cpu_dlights;
/* Defined in gl_rsurf.c — finer breakdown of R_DrawWorld */
extern double	rprof_cpu_bsp;
extern double	rprof_cpu_lmupload;
extern double	rprof_cpu_gpucull;
extern double	rprof_cpu_chains;
extern double	rprof_cpu_chains_skystencil;
extern double	rprof_cpu_chains_skyproc;
extern double	rprof_cpu_chains_loop;
extern double	rprof_cpu_chains_deferred;
extern int	rprof_chains_n_surfwalk;
extern int	rprof_chains_n_lmrebuilt;
extern int	rprof_lm_pages_uploaded;	/* uhexen2-26bm */
extern double	rprof_cpu_chains_lmbuild;
extern double	rprof_cpu_chains_surfwalk;
extern double	rprof_cpu_chains_gpufinish;
extern int	rprof_chains_n_fast;
extern int	rprof_chains_n_imm;
extern int	rprof_chains_n_slow;
extern int	rprof_chains_n_skypoly;

static void R_RenderScene (void)
{
	double t0;
#define RPROF_CPU_BEGIN()	(t0 = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0)
#define RPROF_CPU_END(slot)	do { if (r_speeds.integer >= 2) (slot) = Sys_DoubleTime() - t0; } while (0)

	R_SetupFrame ();

	R_SetFrustum ();

	R_SetupGL ();

	Fog_SetupFrame ();

	RPROF_CPU_BEGIN();
	R_MarkLeaves ();	// done here so we know if we're in water
	RPROF_CPU_END(rprof_cpu_marklv);

	Fog_EnableGFog ();

	RPROF_CPU_BEGIN();
	R_DrawWorld ();		// adds static entities to the list
	R_DrawDecals ();
	RPROF_CPU_END(rprof_cpu_drawworld);

	/* r_ssao: the world's depth, before the sky or any entity writes some
	 * (GitHub #188). */
	R_SSAO_CaptureWorld ();

	RPROF_CPU_BEGIN();
	Sky_DrawSky ();		// render skybox
	RPROF_CPU_END(rprof_cpu_sky);

	S_ExtraUpdate ();	// don't let sound get messed up if going slow

	RPROF_CPU_BEGIN();
	R_DrawEntitiesOnList ();
	RPROF_CPU_END(rprof_cpu_ents);

	/* r_ssao: the occlusion the entities add, onto the world, while the
	 * world's fog is still the one in force (GitHub #188). */
	R_SSAO_Apply ();

	/* R_DrawAllGlows moved to R_RenderView, after OIT_EndTranslucency. */

	Fog_DisableGFog ();

	RPROF_CPU_BEGIN();
	R_RenderDlights ();
	RPROF_CPU_END(rprof_cpu_dlights);

#undef RPROF_CPU_BEGIN
#undef RPROF_CPU_END
}


/*
=============
R_Clear
=============
*/
static void R_Clear (void)
{
	const GLenum dfunc = gl_clipcontrol_able ? GL_GEQUAL : GL_LEQUAL;

	if (r_mirroralpha.value != 1.0)
	{
		if (gl_clear.integer)
			R_ClearBuffers (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		else
			R_ClearBuffers (GL_DEPTH_BUFFER_BIT);
		/* Mirror split: primary view occupies the "near" half of the
		 * window-Z range, mirror reflection the "far" half. Reversed-Z
		 * inverts which half is near (1.0 is near), so the splits flip. */
		if (gl_clipcontrol_able)
		{
			gldepthmin = 0.5f;
			gldepthmax = 1.0f;
		}
		else
		{
			gldepthmin = 0.0f;
			gldepthmax = 0.5f;
		}
		R_SetDepthFunc (dfunc);
	}
	else
	{
		if (gl_clear.integer)
			R_ClearBuffers (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		else
			R_ClearBuffers (GL_DEPTH_BUFFER_BIT);
		gldepthmin = 0;
		gldepthmax = 1;
		R_SetDepthFunc (dfunc);
	}

	R_SetDepthRange (gldepthmin, gldepthmax);

	if (have_stencil)
	{
		R_SetClearStencil (0);
		R_ClearBuffers (GL_STENCIL_BUFFER_BIT);
	}
}


/*
=============
R_Mirror
=============
*/
static float	r_base_world_matrix[16];

static void R_Mirror (void)
{
	float		d;
	msurface_t	*s;
	entity_t	*ent;
	vec3_t		vieworg, viewangles, origin, forward, right, up;
	mleaf_t		*viewleaf;
	cshift_t	contents;
	float		blend[4];

	if (!mirror)
		return;

	memcpy (r_base_world_matrix, r_world_matrix, sizeof(r_base_world_matrix));
	VectorCopy (r_refdef.vieworg, vieworg);
	VectorCopy (r_refdef.viewangles, viewangles);
	VectorCopy (r_origin, origin);
	VectorCopy (vpn, forward);
	VectorCopy (vright, right);
	VectorCopy (vup, up);
	viewleaf = r_viewleaf;
	contents = cl.cshifts[CSHIFT_CONTENTS];
	memcpy (blend, v_blend, sizeof(blend));

	d = DotProduct (r_refdef.vieworg, mirror_plane->normal) - mirror_plane->dist;
	VectorMA (r_refdef.vieworg, -2*d, mirror_plane->normal, r_refdef.vieworg);

	d = DotProduct (vpn, mirror_plane->normal);
	VectorMA (vpn, -2*d, mirror_plane->normal, vpn);

	r_refdef.viewangles[0] = -asin (vpn[2])/M_PI*180;
	r_refdef.viewangles[1] = atan2 (vpn[1], vpn[0])/M_PI*180;
	r_refdef.viewangles[2] = -r_refdef.viewangles[2];

	ent = &cl_entities[cl.viewentity];
	if (cl_numvisedicts < MAX_VISEDICTS)
	{
		cl_visedicts[cl_numvisedicts] = ent;
		cl_numvisedicts++;
	}

	if (gl_clipcontrol_able)
	{
		gldepthmin = 0.0f;
		gldepthmax = 0.5f;
	}
	else
	{
		gldepthmin = 0.5f;
		gldepthmax = 1.0f;
	}
	R_SetDepthRange (gldepthmin, gldepthmax);
	R_SetDepthFunc (gl_clipcontrol_able ? GL_GEQUAL : GL_LEQUAL);

	R_RenderScene ();

	/* Re-snapshot: the mirror view has its own opaque depth and its own
	 * depth range, and R_SoftParticleParams reads both live.  uhexen2-mf9u. */
	GL_SoftDepth_Capture ();

	R_SetDepthMask (false);

	R_DrawParticles ();

// THIS IS THE F*S*D(KCING MIRROR ROUTINE!  Go down!!!
	R_DrawTransEntitiesOnList (true); // This restores the depth mask

	R_DrawWaterSurfaces (WATER_PHASE_ALL);	/* mirror path runs outside OIT — do both */

	R_DrawTransEntitiesOnList (false);

	/* The view back as it was (#340 P3d).  r_refdef: while the game is
	 * paused V_RenderView does not recompute it, so the next frame would
	 * start from the reflection, and every other paused frame showed the
	 * mirror's view full screen.  What the reflected R_SetupFrame derived
	 * from it, because readers after this frame's render take them as the
	 * view's: the listener (host.c S_Update), the motion blur's origin and
	 * the water warp's leaf (gl_postprocess.c), R_PolyBlend's tint, and
	 * the next frame's R_MarkLeaves, which re-marks on any leaf change. */
	VectorCopy (vieworg, r_refdef.vieworg);
	VectorCopy (viewangles, r_refdef.viewangles);
	VectorCopy (origin, r_origin);
	VectorCopy (forward, vpn);
	VectorCopy (right, vright);
	VectorCopy (up, vup);
	r_viewleaf = viewleaf;
	Fog_SetupFrame ();
	cl.cshifts[CSHIFT_CONTENTS] = contents;
	memcpy (v_blend, blend, sizeof(blend));

	if (gl_clipcontrol_able)
	{
		gldepthmin = 0.5f;
		gldepthmax = 1.0f;
	}
	else
	{
		gldepthmin = 0.0f;
		gldepthmax = 0.5f;
	}
	R_SetDepthRange (gldepthmin, gldepthmax);
	R_SetDepthFunc (gl_clipcontrol_able ? GL_GEQUAL : GL_LEQUAL);

	// blend on top
	R_SetBlend (true);
	GL_MatrixMode(GL_MAT_PROJECTION);
	if (mirror_plane->normal[2])
		GL_Scalef (1,-1,1);
	else
		GL_Scalef (-1,1,1);
	R_SetCullFace (GL_FRONT);
	GL_MatrixMode(GL_MAT_MODELVIEW);

	GL_LoadMatrixf (r_base_world_matrix);

	/* What the reflected R_SetupFrame / R_SetupGL derived from the
	 * reflection and the mirror's own surfaces below would draw with
	 * (#517): the world frame record (caustics from the reflected leaf),
	 * the light grid (dlights clustered against the reflected view), and
	 * the view matrix and frustum.  The grid after the matrices, as in
	 * R_SetupGL: it reads the modelview and projection current when it
	 * runs.  Not R_LightStyles_FrameSetup, which reads no view. */
	memcpy (r_world_matrix, r_base_world_matrix, sizeof(r_world_matrix));
	R_SetFrustum ();
	R_SetupWorldFrame ();
	R_LightCluster_Update ();
	R_LightCluster_BindForWorld ();
	R_LightCluster_BindForAlias ();

	/* The mirror's own texture at r_mirroralpha over the reflection, as
	 * GLQuake's glColor4f did: R_RenderBrushPoly keeps this colour when
	 * called with override (#340 P3d). */
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	GL_ImmColor4f (1.0f, 1.0f, 1.0f, r_mirroralpha.value);
	/* ...and its alpha kept to the blend.  Every path that sets the alpha
	 * override to 1 puts it back to 0 on its way out today (R_DrawAliasModel);
	 * defensive: it keeps the mirror's alpha should one ever stop. */
	GL_SetForceOpaqueAlpha (0.0f);
	s = cl.worldmodel->textures[mirrortexturenum]->texturechain;
	for ( ; s ; s = s->texturechain)
		R_RenderBrushPoly (&r_worldentity, s, true);
	cl.worldmodel->textures[mirrortexturenum]->texturechain = NULL;
	GL_ImmColor4f (1.0f, 1.0f, 1.0f, 1.0f);
	R_SetBlend (false);
}


/*
================
R_ShowBoundingBoxes

Draw wireframe axis-aligned bounding boxes around all server entities.
Color-coded by model type: yellow=brush, purple=alias, cyan=sprite, white=other.

r_showbboxes 1 = all entities
r_showbboxes 2 = entities in PVS only (not yet filtered; same as 1 for now)

Filter cvars (Ironwail parity):
r_showbboxes_think  >0 = thinkers only,  <0 = non-thinkers only
r_showbboxes_health >0 = health>0 only,  <0 = health<=0 only
================
*/
static void R_DrawWireBox (vec3_t mins, vec3_t maxs)
{
	/* Bottom face */
	GL_ImmVertex3f (mins[0], mins[1], mins[2]);
	GL_ImmVertex3f (maxs[0], mins[1], mins[2]);

	GL_ImmVertex3f (maxs[0], mins[1], mins[2]);
	GL_ImmVertex3f (maxs[0], maxs[1], mins[2]);

	GL_ImmVertex3f (maxs[0], maxs[1], mins[2]);
	GL_ImmVertex3f (mins[0], maxs[1], mins[2]);

	GL_ImmVertex3f (mins[0], maxs[1], mins[2]);
	GL_ImmVertex3f (mins[0], mins[1], mins[2]);

	/* Top face */
	GL_ImmVertex3f (mins[0], mins[1], maxs[2]);
	GL_ImmVertex3f (maxs[0], mins[1], maxs[2]);

	GL_ImmVertex3f (maxs[0], mins[1], maxs[2]);
	GL_ImmVertex3f (maxs[0], maxs[1], maxs[2]);

	GL_ImmVertex3f (maxs[0], maxs[1], maxs[2]);
	GL_ImmVertex3f (mins[0], maxs[1], maxs[2]);

	GL_ImmVertex3f (mins[0], maxs[1], maxs[2]);
	GL_ImmVertex3f (mins[0], mins[1], maxs[2]);

	/* Vertical edges */
	GL_ImmVertex3f (mins[0], mins[1], mins[2]);
	GL_ImmVertex3f (mins[0], mins[1], maxs[2]);

	GL_ImmVertex3f (maxs[0], mins[1], mins[2]);
	GL_ImmVertex3f (maxs[0], mins[1], maxs[2]);

	GL_ImmVertex3f (maxs[0], maxs[1], mins[2]);
	GL_ImmVertex3f (maxs[0], maxs[1], maxs[2]);

	GL_ImmVertex3f (mins[0], maxs[1], mins[2]);
	GL_ImmVertex3f (mins[0], maxs[1], maxs[2]);
}

/*
================
RayVsAABB

Standard slab test.  Returns true with `*out_t` set to the entry
distance along the ray if the ray (origin + dir*t, t>0) first enters
the box at some t>0.  Returns false if no intersection or if the
camera origin lies inside the box.
================
*/
static qboolean RayVsAABB (const vec3_t origin, const vec3_t dir,
			   const vec3_t mins, const vec3_t maxs, float *out_t)
{
	float	t_near = -1e30f, t_far = 1e30f;
	int	i;

	for (i = 0; i < 3; i++)
	{
		if (fabsf (dir[i]) < 1e-6f)
		{
			if (origin[i] < mins[i] || origin[i] > maxs[i])
				return false;
		}
		else
		{
			float	inv = 1.0f / dir[i];
			float	t1 = (mins[i] - origin[i]) * inv;
			float	t2 = (maxs[i] - origin[i]) * inv;
			if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
			if (t1 > t_near) t_near = t1;
			if (t2 < t_far) t_far = t2;
			if (t_near > t_far)
				return false;
		}
	}
	if (t_near <= 0.0f)
		return false;	/* origin inside or behind box — skip */
	*out_t = t_near;
	return true;
}

/*
================
R_ShowBBoxes_Filter -- Ironwail

    r_showbboxes_filter artifact =trigger_secret #42

Substring by default; '=' anchors an exact classname; '#' matches the edict
index.  Terms are stored back to back as NUL-separated strings, and an empty
filter passes everything.  r_showbboxes_filter_clear resets it.
================
*/
static char	showbboxes_filter[1024];
static qboolean	showbboxes_filter_byindex;

static qboolean R_ShowBBoxes_Filter (edict_t *ed)
{
	char		entnum[16] = "";
	const char	*classname = NULL;
	const char	*p;

	if (!showbboxes_filter[0])
		return true;

	if (showbboxes_filter_byindex)
		q_snprintf (entnum, sizeof(entnum), "%d", NUM_FOR_EDICT (ed));

	if (ed->v.classname)
		classname = PR_GetString (ed->v.classname);

	for (p = showbboxes_filter; *p; p += strlen (p) + 1)
	{
		if (*p == '#')
		{
			if (!strcmp (entnum, p + 1))
				return true;
			continue;
		}
		if (!classname)
			continue;
		if (*p == '=')
		{
			if (!strcmp (classname, p + 1))
				return true;
			continue;
		}
		if (strstr (classname, p) != NULL)
			return true;
	}

	return false;
}

static void R_ShowBBoxesFilter_f (void)
{
	int	i, argc = Cmd_Argc ();
	size_t	used = 0;

	if (argc < 2)
	{
		const char *p;
		if (!showbboxes_filter[0])
		{
			Con_Printf ("r_showbboxes_filter <term> ... : filter shown bboxes\n");
			Con_Printf ("  term      classname substring\n");
			Con_Printf ("  =term     exact classname\n");
			Con_Printf ("  #n        edict index\n");
			Con_Printf ("no filter set\n");
			return;
		}
		Con_Printf ("filter:");
		for (p = showbboxes_filter; *p; p += strlen (p) + 1)
			Con_Printf (" %s", p);
		Con_Printf ("\n");
		return;
	}

	showbboxes_filter[0] = '\0';
	showbboxes_filter_byindex = false;

	for (i = 1; i < argc; i++)
	{
		const char	*a = Cmd_Argv (i);
		size_t		len = strlen (a);

		if (!len)
			continue;
		/* +1 for this term's NUL, +1 for the list terminator */
		if (used + len + 2 > sizeof(showbboxes_filter))
		{
			Con_Printf ("r_showbboxes_filter: too many terms, ignoring the rest\n");
			break;
		}
		memcpy (showbboxes_filter + used, a, len + 1);
		used += len + 1;
		if (*a == '#')
			showbboxes_filter_byindex = true;
	}
	showbboxes_filter[used] = '\0';
}

static void R_ShowBBoxesFilterClear_f (void)
{
	showbboxes_filter[0] = '\0';
	showbboxes_filter_byindex = false;
}

void R_ShowBBoxes_InitCommands (void)
{
	Cmd_AddCommand ("r_showbboxes_filter", R_ShowBBoxesFilter_f);
	Cmd_AddCommand ("r_showbboxes_filter_clear", R_ShowBBoxesFilterClear_f);
}

/* Pass kind for ShowBBoxes_GetColor — first pass surveys, second draws. */
static qboolean ShowBBoxes_EdictPasses (edict_t *ed, vec3_t mins, vec3_t maxs)
{
	if (!ed || ed->free)
		return false;
	if (!R_ShowBBoxes_Filter (ed))
		return false;
	if (r_showbboxes_think.value && (ed->v.nextthink <= 0) == (r_showbboxes_think.value > 0))
		return false;
	if (r_showbboxes_health.value && (ed->v.health <= 0) == (r_showbboxes_health.value > 0))
		return false;

	VectorAdd (ed->v.origin, ed->v.mins, mins);
	VectorAdd (ed->v.origin, ed->v.maxs, maxs);
	if (VectorCompare (mins, maxs))
		return false;	/* zero-size bbox (point ent) */

	return true;
}

static void R_ShowBoundingBoxes (void)
{
	edict_t		*ed, *focused = NULL;
	vec3_t		mins, maxs;
	int		i;
	int		modelindex;
	float		r, g, b, a;
	float		bestdist = 1e30f;
	const char	*focus_target = "", *focus_targetname = "";

	/* Ironwail runs this whole pass when either cvar is on, because
	 * r_showfields needs the focus pick and nothing else here. */
	r_showfields_edict = 0;
	if (!r_showbboxes.integer && !r_showfields.integer)
		return;
	if (cls.state != ca_active)
		return;
	if (!sv.active)
		return;

	/* Pass 1: ray-cast through the screen center to pick the focused
	 * entity (closest AABB hit along vpn from r_origin). */
	for (i = 1; i < sv.num_edicts; i++)
	{
		float	dist;

		ed = EDICT_NUM (i);
		if (!ShowBBoxes_EdictPasses (ed, mins, maxs))
			continue;
		if (RayVsAABB (r_origin, vpn, mins, maxs, &dist) && dist < bestdist)
		{
			bestdist = dist;
			focused = ed;
		}
	}

	/* Hand the pick to the 2D pass; NUM_FOR_EDICT rather than the pointer
	 * so a server frame between here and SCR_DrawShowFields cannot leave
	 * the overlay holding a freed edict. */
	if (focused)
		r_showfields_edict = NUM_FOR_EDICT (focused);

	if (focused && r_showbboxes_targets.integer)
	{
		focus_target     = PR_GetString (focused->v.target);
		focus_targetname = PR_GetString (focused->v.targetname);
		if (!focus_target)     focus_target = "";
		if (!focus_targetname) focus_targetname = "";
	}

	/* Save and disable depth test so boxes show through walls */
	R_SetDepthTest (false);
	R_SetBlend (true);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	/* Pass 2: draw, with color overrides for focused / target-linked
	 * entities and a reddish tint for entities with health.  Skipped when
	 * only r_showfields is on -- that wants the pick, not the boxes. */
	for (i = 1; r_showbboxes.integer && i < sv.num_edicts; i++)
	{
		qboolean is_focused, is_linked;

		ed = EDICT_NUM (i);
		if (!ShowBBoxes_EdictPasses (ed, mins, maxs))
			continue;

		is_focused = (ed == focused);
		is_linked = false;
		if (focused && ed != focused && r_showbboxes_targets.integer)
		{
			const char *ent_target     = PR_GetString (ed->v.target);
			const char *ent_targetname = PR_GetString (ed->v.targetname);
			if (!ent_target)     ent_target = "";
			if (!ent_targetname) ent_targetname = "";
			if ((*focus_targetname && !strcmp (focus_targetname, ent_target)) ||
			    (*focus_target     && !strcmp (focus_target,     ent_targetname)))
				is_linked = true;
		}

		if (is_focused)
		{
			r = 1.0f; g = 1.0f; b = 1.0f; a = 0.85f;	/* white */
		}
		else if (is_linked)
		{
			r = 0.7f; g = 0.7f; b = 0.7f; a = 0.6f;		/* light grey */
		}
		else
		{
			modelindex = (int)ed->v.modelindex;
			if (modelindex > 0 && modelindex < MAX_MODELS && sv.models[modelindex])
			{
				switch (sv.models[modelindex]->type)
				{
					case mod_brush:		r = 1.0f; g = 1.0f; b = 0.0f; a = 0.5f; break;
					case mod_alias:		r = 0.5f; g = 0.25f; b = 1.0f; a = 0.5f; break;
					case mod_sprite:	r = 0.0f; g = 1.0f; b = 1.0f; a = 0.5f; break;
					default:		r = 1.0f; g = 1.0f; b = 1.0f; a = 0.3f; break;
				}
			}
			else
			{
				r = 1.0f; g = 1.0f; b = 1.0f; a = 0.3f;
			}
			/* Health tint: bias toward red for damageable entities
			 * (matches Ironwail's `if (ed->v.health > 0) color = red`). */
			if (ed->v.health > 0)
			{
				r = 1.0f;
				g *= 0.4f;
				b *= 0.4f;
			}
		}

		GL_ImmBegin ();
		GL_ImmColor4f (r, g, b, a);
		R_DrawWireBox (mins, maxs);
		GL_ImmEnd (GL_LINES, &gl_shader_flat);
	}

	/* uhexen2-4ej9: link visualization.  Walk QC entity-typed fields to
	 * find directed references involving the focused edict, and emit a
	 * line segment between their centers.  Outgoing links (focused → X)
	 * use green; incoming links (X → focused) use red.  Cyan when both
	 * directions exist between the same pair, drawn once.  Skips the
	 * `chain` field, which QC uses as a transient findradius/find linked
	 * list and would produce many spurious lines. */
	if (focused && r_showbboxes_links.integer)
	{
		vec3_t	fmin, fmax, fc;
		int	nfd = ED_NumFieldDefs ();
		int	j;
		edict_t	*ed_iter;

		VectorAdd (focused->v.origin, focused->v.mins, fmin);
		VectorAdd (focused->v.origin, focused->v.maxs, fmax);
		fc[0] = 0.5f * (fmin[0] + fmax[0]);
		fc[1] = 0.5f * (fmin[1] + fmax[1]);
		fc[2] = 0.5f * (fmin[2] + fmax[2]);

		GL_ImmBegin ();

		/* Outgoing: walk focused's entity-typed fields. */
		for (j = 0; j < nfd; j++)
		{
			ddef_t		*d = ED_FieldDefAt (j);
			const char	*fname;
			int		progofs;
			edict_t		*tgt;
			vec3_t		tmin, tmax, tc;

			if (!d || (d->type & ~DEF_SAVEGLOBAL) != ev_entity)
				continue;
			fname = PR_GetString (d->s_name);
			if (!fname || !strcmp (fname, "chain"))
				continue;
			progofs = E_INT (focused, d->ofs);
			if (progofs == 0)
				continue;
			tgt = PROG_TO_EDICT (progofs);
			{
				int tgtnum = NUM_FOR_EDICT (tgt);
				if (tgtnum <= 0 || tgtnum >= sv.num_edicts)
					continue;	/* out-of-range progofs */
			}
			if (tgt == focused || tgt->free)
				continue;

			VectorAdd (tgt->v.origin, tgt->v.mins, tmin);
			VectorAdd (tgt->v.origin, tgt->v.maxs, tmax);
			tc[0] = 0.5f * (tmin[0] + tmax[0]);
			tc[1] = 0.5f * (tmin[1] + tmax[1]);
			tc[2] = 0.5f * (tmin[2] + tmax[2]);

			GL_ImmColor4f (0.4f, 1.0f, 0.4f, 0.85f);	/* green: focused → X */
			GL_ImmVertex3f (fc[0], fc[1], fc[2]);
			GL_ImmVertex3f (tc[0], tc[1], tc[2]);
		}

		/* Incoming: for each other edict, scan its entity fields for a
		 * pointer back to `focused`.  O(num_edicts * numfielddefs); fine
		 * for debug viz, ed counts are small. */
		for (i = 1; i < sv.num_edicts; i++)
		{
			ed_iter = EDICT_NUM (i);
			if (!ed_iter || ed_iter == focused || ed_iter->free)
				continue;
			for (j = 0; j < nfd; j++)
			{
				ddef_t		*d = ED_FieldDefAt (j);
				const char	*fname;
				int		progofs;
				vec3_t		omin, omax, oc;

				if (!d || (d->type & ~DEF_SAVEGLOBAL) != ev_entity)
					continue;
				fname = PR_GetString (d->s_name);
				if (!fname || !strcmp (fname, "chain"))
					continue;
				progofs = E_INT (ed_iter, d->ofs);
				if (progofs == 0)
					continue;
				{
					edict_t *ref = PROG_TO_EDICT (progofs);
					int refnum = NUM_FOR_EDICT (ref);
					if (refnum <= 0 || refnum >= sv.num_edicts)
						continue;
					if (ref != focused)
						continue;
				}

				VectorAdd (ed_iter->v.origin, ed_iter->v.mins, omin);
				VectorAdd (ed_iter->v.origin, ed_iter->v.maxs, omax);
				oc[0] = 0.5f * (omin[0] + omax[0]);
				oc[1] = 0.5f * (omin[1] + omax[1]);
				oc[2] = 0.5f * (omin[2] + omax[2]);

				GL_ImmColor4f (1.0f, 0.4f, 0.4f, 0.85f);	/* red: X → focused */
				GL_ImmVertex3f (oc[0], oc[1], oc[2]);
				GL_ImmVertex3f (fc[0], fc[1], fc[2]);
				break;	/* one line per source edict is enough */
			}
		}

		GL_ImmEnd (GL_LINES, &gl_shader_flat);
	}

	R_SetDepthTest (true);
	R_SetBlend (false);
}


/*
================
R_ShowTris -- Ironwail's r_showtris, uhexen2-a5nn.10

Wireframe overlay.  1 draws through walls, 2 only where geometry is visible,
matching upstream's two modes; both carry its multiplayer lockout, because a
wireframe through walls is a wallhack.

NOT a straight port, and the reason is worth recording.  Ironwail's R_ShowTris
re-issues the whole frame from cl_sorted_visedicts with glPolygonMode(GL_LINE),
which it can because its draw is a pure function of that list -- it even puts
worldspawn in the list as the first brush entity so the world comes along.
Ours cannot be replayed that way: DrawTextureChains CONSUMES its input
(`t->texturechain = NULL` at gl_rsurf.c:2394 and :2640), R_DrawWorld cannot be
re-run because its walk also stores efrags and accumulates sky bounds, and
R_DrawEntitiesOnList re-collects the translucent lists.

So this does not re-issue the world *draw*, it re-issues the world *geometry*.
The world VBO is static, every surface already records its span in the shared
index buffer (surf->vbo_firstindex / vbo_numtris), and R_RecursiveWorldNode
already stamps surf->visframe = r_framecount on every marksurface of every
visible leaf (gl_rsurf.c:3175).  That is the visible set, sitting there
unconsumed, so the pass reads it and issues its own draws over the existing
IBO with the flat shader.  Nothing in DrawTextureChains changes.

This is strictly better than the alternative the bead weighed -- teaching
DrawTextureChains a keep-chains mode -- which would preserve and re-walk
per-texture linked lists purely so a second pass could throw the texture
information away.

Alias models, sprites and particles are outlined too (GitHub #81), each by
re-issuing its geometry rather than its draw: R_ShowTris_Alias poses the model
on the CPU with the draw's own pose pair, blend and matrix; R_ShowTris_Sprite
takes the draw's axes from R_SpriteAxes; R_DrawParticles_ShowTris is the
particle draw with the flat shader and no blend.  All white, all unlit, as
upstream forces.  The viewmodel gets its own depth slice in mode 2.

One known gap, deliberate:
  * glPolygonMode does not exist on GLES/WebGL (gl_func.h:212 compiles it to
    a no-op), so this is desktop GL only.  Making it work there means emitting
    real line geometry, which is a different feature.
================
*/
static void R_ShowTris_DrawSurfaceRuns (const msurface_t *surfaces, int first,
					int count, int framemark)
{
	int	i;
	int	run_first = -1, run_total = 0;

	/* Consecutive surfaces are usually consecutive in the index buffer too,
	 * so coalesce them: the wireframe of a big open room becomes one draw
	 * call rather than several hundred. */
	for (i = 0; i < count; i++)
	{
		const msurface_t *surf = &surfaces[first + i];
		qboolean	take = (surf->vbo_numtris > 0) &&
				       (framemark < 0 || surf->visframe == framemark);

		if (take && run_first >= 0 &&
		    surf->vbo_firstindex == run_first + run_total)
		{
			run_total += surf->vbo_numtris * 3;
			continue;
		}

		if (run_total > 0)
			R_DrawElements (GL_TRIANGLES, run_total, GL_UNSIGNED_INT,
					   (void *)(intptr_t)(run_first * sizeof(unsigned int)));

		if (take)
		{
			run_first = surf->vbo_firstindex;
			run_total = surf->vbo_numtris * 3;
		}
		else
		{
			run_first = -1;
			run_total = 0;
		}
	}

	if (run_total > 0)
		R_DrawElements (GL_TRIANGLES, run_total, GL_UNSIGNED_INT,
				   (void *)(intptr_t)(run_first * sizeof(unsigned int)));
}

/* An alias model's triangles, posed on the CPU from its pose data (the draw
 * path poses them in the vertex shader, which a wireframe has no use for):
 * the same pose pair and blend R_AliasResolveLerp hands the draw, the same
 * matrix R_AliasModelTransform builds for it, white.  Quake MDL and MD3
 * poses; an IQM's skeleton has r_showskel.  GitHub #81. */
static void R_ShowTris_Alias (entity_t *e)
{
	aliashdr_t	*hdr;
	vec3_t		mins, maxs;
	float		mdl_t[3], mdl_s[3], blend, pos[3];
	int		pose1, pose2, count, vert, first, i, k, idx[3];
	int		*order;

	if (!e->model || e->model->type != mod_alias)
		return;
	if (e != &cl.viewent)
	{
		/* r_entdist, as the draw applies it: nothing to outline past it. */
		if (r_entdist.value > 0 && e != &cl_entities[cl.viewentity])
		{
			float dx = e->origin[0] - r_origin[0];
			float dy = e->origin[1] - r_origin[1];
			float dz = e->origin[2] - r_origin[2];
			if (dx*dx + dy*dy + dz*dz > r_entdist.value * r_entdist.value)
				return;
		}
		VectorAdd (e->origin, e->model->mins, mins);
		VectorAdd (e->origin, e->model->maxs, maxs);
		if (R_CullBox (mins, maxs))
			return;
	}
	hdr = (aliashdr_t *) Mod_Extradata (e->model);
	if (!hdr || hdr->numposes < 1 || hdr->poseverts < 1 ||
	    (hdr->poseverttype != PV_QUAKE1 && hdr->poseverttype != PV_MD3))
		return;

	R_AliasResolveLerp (e, hdr, &pose1, &pose2, &blend);
	if (pose1 < 0 || pose1 >= hdr->numposes) pose1 = 0;
	if (pose2 < 0 || pose2 >= hdr->numposes) pose2 = 0;

	GL_PushMatrix ();
	R_RotateForEntity2 (e);
	{
		static float	tmatrix[3][4];	/* its own; see R_DrawAliasModel */
		R_AliasModelTransform (e, hdr, tmatrix, mdl_t, mdl_s);
	}
	GL_Translatef (mdl_t[0], mdl_t[1], mdl_t[2]);
	GL_Scalef (mdl_s[0], mdl_s[1], mdl_s[2]);

	GL_ImmBegin ();
	GL_ImmColor4f (1.0f, 1.0f, 1.0f, 1.0f);
	order = (int *)((byte *)hdr + hdr->commands);
	vert = 0;
	while ((count = *order++) != 0)
	{
		qboolean fan = count < 0;

		if (fan)
			count = -count;
		order += count * 2;	/* the s/t pairs: positions come from the pose */
		first = vert;
		for (i = 2; i < count; i++)
		{
			/* The strip winding GL_MakeAliasGPUMesh uses; a wireframe
			 * would not show the difference, a later reader might. */
			if (fan)
			{ idx[0] = first; idx[1] = first + i - 1; idx[2] = first + i; }
			else if (i & 1)
			{ idx[0] = first + i; idx[1] = first + i - 1; idx[2] = first + i - 2; }
			else
			{ idx[0] = first + i - 2; idx[1] = first + i - 1; idx[2] = first + i; }

			if (GL_ImmCount () > GL_IMM_MAX_VERTS - 3)
			{
				GL_ImmEnd (GL_TRIANGLES, &gl_shader_flat);
				GL_ImmBegin ();
			}
			for (k = 0; k < 3; k++)
			{
				int	v = idx[k];

				if (v >= hdr->poseverts)
					v = hdr->poseverts - 1;
				if (hdr->poseverttype == PV_MD3)
				{
					const md3Vertex_t *base = (const md3Vertex_t *)((byte *)hdr + hdr->posedata);
					const md3Vertex_t *a = base + pose1 * hdr->poseverts + v;
					const md3Vertex_t *b = base + pose2 * hdr->poseverts + v;
					pos[0] = (a->xyz[0] + (b->xyz[0] - a->xyz[0]) * blend) * (1.0f / 64.0f);
					pos[1] = (a->xyz[1] + (b->xyz[1] - a->xyz[1]) * blend) * (1.0f / 64.0f);
					pos[2] = (a->xyz[2] + (b->xyz[2] - a->xyz[2]) * blend) * (1.0f / 64.0f);
				}
				else
				{
					const trivertx_t *base = (const trivertx_t *)((byte *)hdr + hdr->posedata);
					const trivertx_t *a = base + pose1 * hdr->poseverts + v;
					const trivertx_t *b = base + pose2 * hdr->poseverts + v;
					pos[0] = a->v[0] + (b->v[0] - a->v[0]) * blend;
					pos[1] = a->v[1] + (b->v[1] - a->v[1]) * blend;
					pos[2] = a->v[2] + (b->v[2] - a->v[2]) * blend;
				}
				GL_ImmVertex3f (pos[0], pos[1], pos[2]);
			}
		}
		vert += count;
	}
	GL_ImmEnd (GL_TRIANGLES, &gl_shader_flat);
	GL_PopMatrix ();
}

/* A sprite's quad, on the axes and frame R_DrawSpriteModel uses.  GitHub #81. */
static void R_ShowTris_Sprite (entity_t *e)
{
	spritedesc_t	desc;
	mspriteframe_t	*frame;
	vec3_t		p;

	frame = R_SpriteAxes (e, &desc);
	if (!frame)
		return;
	GL_ImmBegin ();
	GL_ImmColor4f (1.0f, 1.0f, 1.0f, 1.0f);
	VectorMA (e->origin, frame->down, desc.vup, p);
	VectorMA (p, frame->left, desc.vright, p);
	GL_ImmVertex3f (p[0], p[1], p[2]);
	VectorMA (e->origin, frame->up, desc.vup, p);
	VectorMA (p, frame->left, desc.vright, p);
	GL_ImmVertex3f (p[0], p[1], p[2]);
	VectorMA (e->origin, frame->up, desc.vup, p);
	VectorMA (p, frame->right, desc.vright, p);
	GL_ImmVertex3f (p[0], p[1], p[2]);
	VectorMA (e->origin, frame->down, desc.vup, p);
	VectorMA (p, frame->right, desc.vright, p);
	GL_ImmVertex3f (p[0], p[1], p[2]);
	GL_ImmEnd (GL_QUADS, &gl_shader_flat);
}

static void R_ShowTris (void)
{
	extern GLuint	world_vao, world_ibo;
	float		mvp[16];
	int		i;

	if (r_showtris.value < 1 || r_showtris.value > 2)
		return;
	if (cl.maxclients > 1)
		return;
#ifdef USE_GLES
	/* No glPolygonMode on GLES/WebGL2 (gl_func.h compiles it away), so every
	 * draw below would come out FILLED: the world, then every model, painted
	 * solid white.  Off there until it emits real line geometry. */
	return;
#endif
	if (!cl.worldmodel || !world_vao || !world_ibo)
		return;

	/* Mode 1 is the see-through-walls one.  Upstream squashes the depth
	 * range to ZRANGE_NEAR for it; dropping the depth test is the same
	 * result and is what R_ShowBoundingBoxes here already does. */
	R_SetDepthTest (r_showtris.value != 1);
	R_SetBlend (false);

	/* Mode 2 draws the lines over the very surfaces that wrote the depth
	 * they are being tested against, so without an offset they z-fight into
	 * a dashed mess.  Upstream's OFFSET_SHOWTRIS is -3 units at factor -1,
	 * with the sign flipped under reversed depth -- which this engine also
	 * uses, so the flip is not optional here either. */
	if (r_showtris.value != 1)
	{
		extern qboolean	gl_clipcontrol_able;
		float		units = gl_clipcontrol_able ? 3.0f : -3.0f;

		R_SetPolygonOffsetLine (true, units < 0 ? -1.0f : 1.0f, units);
	}
	R_SetPolygonMode (GL_LINE);

	R_BindVertexArray (world_vao);
	R_UseProgram (gl_shader_flat.program);
	R_VertexAttrib4f (ATTR_COLOR, 1.0f, 1.0f, 1.0f, 1.0f);

	/* World.  visframe was stamped by this frame's R_RecursiveWorldNode.
	 * sflat's u_mvp lives in the shared VertParams block, so there is no
	 * loose location to write; this path draws by hand and must flush it. */
	GL_GetMVP (mvp);
	R_SetMVP (mvp);
	R_FlushUniforms ();
	R_ShowTris_DrawSurfaceRuns (cl.worldmodel->surfaces, 0,
				    cl.worldmodel->nummodelsurfaces, r_framecount);

	/* Brush entities.  Their surfaces live in the same VBO; only the matrix
	 * differs.  Backface state is not consulted -- for a wireframe the far
	 * side of a door is information, not an artifact. */
	for (i = 0; i < cl_numvisedicts; i++)
	{
		entity_t	*e = cl_visedicts[i];
		qmodel_t	*clmodel;

		if (!e || !e->model || e->model->type != mod_brush)
			continue;
		clmodel = e->model;
		if (clmodel->nummodelsurfaces <= 0 || !clmodel->surfaces)
			continue;

		GL_PushMatrix ();
		R_RotateForEntity (e);
		GL_GetMVP (mvp);
		GL_PopMatrix ();
		R_SetMVP (mvp);
		R_FlushUniforms ();

		R_ShowTris_DrawSurfaceRuns (clmodel->surfaces, clmodel->firstmodelsurface,
					    clmodel->nummodelsurfaces, -1);
	}
	R_BindVertexArray (0);

	/* Alias models and sprites, through the immediate path on the flat
	 * shader: GL_ImmEnd pushes the matrix stack's MVP itself.  GitHub #81. */
	if (r_drawentities.integer)
	{
		for (i = 0; i < cl_numvisedicts; i++)
		{
			entity_t	*e = cl_visedicts[i];

			if (!e || !e->model)
				continue;
			if (e->model->type == mod_alias)
				R_ShowTris_Alias (e);
			else if (e->model->type == mod_sprite)
				R_ShowTris_Sprite (e);
		}

		/* The weapon in its own depth slice, as upstream does it in mode 2;
		 * mode 1 already draws through everything. */
		if (R_ViewModelVisible ())
		{
			R_ViewModelBegin (r_showtris.value != 1);
			R_ShowTris_Alias (&cl.viewent);
			R_ViewModelEnd ();
		}
	}

	R_DrawParticles_ShowTris ();

	R_SetPolygonMode (GL_FILL);
	if (r_showtris.value != 1)
	{
		R_SetPolygonOffsetLine (false, 0.0f, 0.0f);
	}
	R_BindVertexArray (0);
	R_UseProgram (0);
	R_SetDepthTest (true);
}

/*
================
R_ShowSkeletons -- Ironwail's r_showskel (upstream 4349da96), uhexen2-a5nn.10

Draws the bone hierarchy of every visible MD5mesh entity as a wireframe, so a
skeleton can be looked at instead of inferred.  The MD5 work (uhexen2-7ok0) and
the winding question uhexen2-2t38 were both verified against synthetic models
and a correlation test precisely because there was no way to just look.

The bone matrices the GPU gets are anim_world x inv_rest_world -- they map a
vertex from its rest position to its animated one, which is what skinning
needs and is useless on its own for finding where a joint *is*.  Multiplying
one by the bind pose cancels the inverse factor and leaves anim_world, whose
translation column is the joint position.  That is why the loader now keeps
the bind pose (md5mesh.c, hdr->bindpose); before this it was freed with
rest_world.
================
*/
static void R_ShowSkel_JointPos (float root[3][4], const bonepose_t *bind,
				 const bonepose_t *anim, vec3_t out)
{
	float	local[3][4], object[3][4], world[3][4];

	memcpy (local, anim->mat, sizeof(local));
	memcpy (object, bind->mat, sizeof(object));
	R_ConcatTransforms (local, object, world);
	memcpy (object, world, sizeof(object));
	R_ConcatTransforms (root, object, world);

	out[0] = world[0][3];
	out[1] = world[1][3];
	out[2] = world[2][3];
}

/* Blend the two poses the draw path picked.  Lerping the positions is exactly
 * equivalent to lerping the matrices the way gl_shader_skeletal does -- matrix
 * product is bilinear and the joint position is a plain translation column --
 * so this cannot drift from what is on screen. */
static void R_ShowSkel_LerpedJointPos (float root[3][4], const bonepose_t *bind,
				       const bonepose_t *prev, const bonepose_t *cur,
				       float blend, vec3_t out)
{
	vec3_t	a, b;
	int	k;

	R_ShowSkel_JointPos (root, bind, prev, a);
	R_ShowSkel_JointPos (root, bind, cur, b);
	for (k = 0; k < 3; k++)
		out[k] = a[k] + blend * (b[k] - a[k]);
}

static void R_ShowSkel_Entity (entity_t *e)
{
	aliashdr_t		*hdr;
	const bonepose_t	*bind, *animdata, *prevframe, *curframe;
	const boneinfo_t	*boneinfo;
	float			mv[16];
	float			root[3][4];
	int			prevpose, pose, i;
	float			blend;

	if (!e || !e->model || e->model->type != mod_alias)
		return;
	hdr = (aliashdr_t *) Mod_Extradata (e->model);
	if (!hdr || hdr->poseverttype != PV_IQM || hdr->numbones <= 0 || !hdr->bindpose)
		return;

	R_AliasResolveLerp (e, hdr, &prevpose, &pose, &blend);

	/* Take the entity transform from the code the draw path uses rather
	 * than rebuilding it: R_RotateForEntity2 carries EF_ROTATE, the
	 * EF_FACE_VIEW billboarding and the menu-panel reprojection, and a
	 * hand-rolled copy here would drift from all three the first time one
	 * of them changed.  Identity first, so what comes back is the entity
	 * transform alone and not view x entity -- the debug lines are handed
	 * to GL_ImmEnd in world space, like R_ShowBoundingBoxes' boxes. */
	GL_PushMatrix ();
	GL_LoadIdentity ();
	R_RotateForEntity2 (e);
	GL_GetModelview (mv);
	GL_PopMatrix ();

	/* Column-major 4x4 -> row-major 3x4, which is what R_ConcatTransforms
	 * and bonepose_t both speak. */
	root[0][0] = mv[0]; root[0][1] = mv[4]; root[0][2] = mv[8];  root[0][3] = mv[12];
	root[1][0] = mv[1]; root[1][1] = mv[5]; root[1][2] = mv[9];  root[1][3] = mv[13];
	root[2][0] = mv[2]; root[2][1] = mv[6]; root[2][2] = mv[10]; root[2][3] = mv[14];

	bind      = (const bonepose_t *)((const byte *)hdr + hdr->bindpose);
	boneinfo  = (const boneinfo_t *)((const byte *)hdr + hdr->boneinfo);
	animdata  = (const bonepose_t *)((const byte *)hdr + hdr->boneposedata);
	prevframe = animdata + hdr->numbones * prevpose;
	curframe  = animdata + hdr->numbones * pose;

	for (i = 0; i < hdr->numbones; i++)
	{
		vec3_t	pos, parentpos;
		int	parent = boneinfo[i].parent;

		if (parent < 0)
			continue;
		/* Upstream skips segments hanging directly off the root, and it
		 * is right to: on a model whose parts all attach there the
		 * starburst of lines back to the origin hides the skeleton it
		 * is meant to show. */
		if (boneinfo[parent].parent < 0)
			continue;

		R_ShowSkel_LerpedJointPos (root, bind + i,
					   prevframe + i, curframe + i, blend, pos);
		R_ShowSkel_LerpedJointPos (root, bind + parent,
					   prevframe + parent, curframe + parent, blend, parentpos);

		GL_ImmVertex3f (pos[0], pos[1], pos[2]);
		GL_ImmVertex3f (parentpos[0], parentpos[1], parentpos[2]);
	}
}

static void R_ShowSkeletons (void)
{
	int	i;

	if (!r_showskel.integer)
		return;
	/* Upstream's multiplayer lockout: a wireframe through walls is a
	 * wallhack, so it stays a single-player tool. */
	if (cl.maxclients > 1)
		return;

	/* Through walls, like the bounding boxes -- a skeleton you can only see
	 * when the mesh is already in front of you shows nothing the mesh did
	 * not. */
	R_SetDepthTest (false);
	R_SetBlend (false);

	GL_ImmBegin ();
	GL_ImmColor4f (1.0f, 0.0f, 1.0f, 1.0f);	/* magenta, upstream's 0xFFFF00FF */
	for (i = 0; i < cl_numvisedicts; i++)
		R_ShowSkel_Entity (cl_visedicts[i]);
	GL_ImmEnd (GL_LINES, &gl_shader_flat);

	R_SetDepthTest (true);
}

/*
================
R_ShowPointFile

Draw the map leak path loaded by the `pointfile` command as a chain of
arrows, so the direction of travel out of the sealed world is readable.
Ported from Ironwail 26902e0e2, which replaced the QuakeSpasm-era
one-particle-per-point trail.

r_pointfile_depthtest 0 draws the whole path through world geometry.
Arrow color comes from the existing leak_color palette index.
================
*/
#define POINTFILE_ARROW_VERTS	6	/* shaft + two head strokes, as GL_LINES */
#define POINTFILE_ARROW_SIZE	8.0f	/* head half-width / length, world units */

static void R_EmitPointFileArrow (const vec3_t from, const vec3_t to, float frac)
{
	vec3_t	center, dir, side, tmp;
	float	len;

	GL_ImmVertex3f (from[0], from[1], from[2]);
	GL_ImmVertex3f (to[0], to[1], to[2]);

	VectorSubtract (to, from, dir);
	len = VectorNormalize (dir);
	if (len < 0.01f)
	{
		VectorCopy (vup, dir);
		VectorCopy (vright, side);
	}
	else
	{
		/* Keep the head strokes facing the viewer: perpendicular to both
		 * the segment and the eye-to-segment vector. */
		VectorSubtract (from, r_origin, tmp);
		CrossProduct (dir, tmp, side);
		VectorNormalize (side);
	}

	/* The head slides from `from` to `to` once a second — that animation is
	 * what conveys direction; a static chevron on a long line does not. */
	center[0] = from[0] + (to[0] - from[0]) * frac;
	center[1] = from[1] + (to[1] - from[1]) * frac;
	center[2] = from[2] + (to[2] - from[2]) * frac;

	VectorMA (center, POINTFILE_ARROW_SIZE, side, tmp);
	VectorMA (tmp, -POINTFILE_ARROW_SIZE, dir, tmp);
	GL_ImmVertex3f (tmp[0], tmp[1], tmp[2]);
	GL_ImmVertex3f (center[0], center[1], center[2]);

	VectorMA (tmp, -2.0f * POINTFILE_ARROW_SIZE, side, tmp);
	GL_ImmVertex3f (tmp[0], tmp[1], tmp[2]);
	GL_ImmVertex3f (center[0], center[1], center[2]);
}

/* Canvas-space position of the leak origin, recomputed each frame by
 * R_ShowPointFile while the 3D matrices are still live and consumed by
 * SCR_DrawPointFileLabel in the 2D pass. */
static qboolean	pointfile_label_valid;
static float	pointfile_label_x, pointfile_label_y;

qboolean R_GetPointFileLabelPos (float *x, float *y)
{
	if (!pointfile_label_valid)
		return false;
	*x = pointfile_label_x;
	*y = pointfile_label_y;
	return true;
}

/*
================
R_ProjectPointFileLabel

Project the first point of the leak path -- where qbsp says the inside of
the map connects to the void -- into CANVAS_DEFAULT coordinates.

The 2D pass has no view matrices left to work with, so this has to run here,
inside the 3D pass.  r_refdef.vrect is already in vid.width/vid.height space
and CANVAS_DEFAULT is ortho 0..vid.width by 0..vid.height over the whole
screen, so the viewport mapping falls out with no extra scaling.
================
*/
static void R_ProjectPointFileLabel (const vec3_t org)
{
	float	mvp[16], clip[4], ndc[2];
	int	i;

	pointfile_label_valid = false;

	GL_GetMVP (mvp);

	/* GL_GetMVP hands back a column-major matrix, so column i is mvp[i*4]. */
	for (i = 0; i < 4; i++)
		clip[i] = mvp[i] * org[0] + mvp[4 + i] * org[1] +
			  mvp[8 + i] * org[2] + mvp[12 + i];

	if (clip[3] <= 0.0f)	/* at or behind the eye -- no sensible screen position */
		return;

	ndc[0] = clip[0] / clip[3];
	ndc[1] = clip[1] / clip[3];

	/* Off-view horizontally or vertically: drawing the label clamped to an
	 * edge would point at the wrong place, so just omit it. */
	if (ndc[0] < -1.0f || ndc[0] > 1.0f || ndc[1] < -1.0f || ndc[1] > 1.0f)
		return;

	pointfile_label_x = r_refdef.vrect.x +
			    (ndc[0] * 0.5f + 0.5f) * r_refdef.vrect.width;
	pointfile_label_y = r_refdef.vrect.y +
			    (0.5f - ndc[1] * 0.5f) * r_refdef.vrect.height;
	pointfile_label_valid = true;
}

static void R_ShowPointFile (void)
{
	const byte	*pal;
	float		r, g, b, frac;
	int		i;

	pointfile_label_valid = false;

	if (r_numpointfile < 2)
		return;

	if (r_pointfile_isleak)
		R_ProjectPointFileLabel (r_pointfile[0]);

	pal = (const byte *) &d_8to24table[leak_color.integer & 255];
	r = pal[0] * (1.0f / 255.0f);
	g = pal[1] * (1.0f / 255.0f);
	b = pal[2] * (1.0f / 255.0f);

	frac = (float)(realtime - floor (realtime));

	if (!r_pointfile_depthtest.integer)
		R_SetDepthTest (false);
	R_SetBlend (true);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	GL_ImmBegin ();
	GL_ImmColor4f (r, g, b, 0.9f);
	for (i = 1; i < r_numpointfile; i++)
	{
		/* GL_ImmVertex3f silently drops anything past GL_IMM_MAX_VERTS, so
		 * flush before emitting a segment that would not fit whole. */
		if (GL_ImmCount () + POINTFILE_ARROW_VERTS > GL_IMM_MAX_VERTS)
		{
			GL_ImmEnd (GL_LINES, &gl_shader_flat);
			GL_ImmBegin ();
			GL_ImmColor4f (r, g, b, 0.9f);
		}
		R_EmitPointFileArrow (r_pointfile[i - 1], r_pointfile[i], frac);
	}
	GL_ImmEnd (GL_LINES, &gl_shader_flat);

	R_SetDepthTest (true);
	R_SetBlend (false);
}


/*
=============
R_PrintTimes
=============
*/
static void R_PrintTimes (void)
{
	float	r_time2;
	float	ms, fps;

	r_lasttime1 = r_time2 = Sys_DoubleTime();

	ms = 1000 * (r_time2 - r_time1);
	fps = 1000 / ms;

	Con_Printf("%3.1f fps %5.0f ms\n%4i wpoly  %4i epoly\n",
			fps, ms, c_brush_polys, c_alias_polys);
}


/*
================
R_RenderView

r_refdef must be set before the first call
================
*/
/* GPU timer query profiler — no glFinish stalls */
#ifndef GL_TIMESTAMP
#define GL_TIMESTAMP		0x8E28
#endif
#ifndef GL_QUERY_RESULT
#define GL_QUERY_RESULT		0x8866
#endif
#ifndef GL_QUERY_RESULT_AVAILABLE
#define GL_QUERY_RESULT_AVAILABLE 0x8867
#endif

#define RPROF_WORLD	0
#define RPROF_PARTICLES	1
#define RPROF_WATER	2
#define RPROF_TRANS	3
#define RPROF_VM	4
#define RPROF_MIRROR	5
#define RPROF_COUNT	6	/* 6 passes = 7 timestamp queries */
/* Plus a pair of its own around R_Shadow_Draw, which runs INSIDE the world
 * bucket (from R_SetupGL), so the report takes it out of `world` and prints
 * it apart; R_Shadow_Prepare, the CPU half, is outside the pair, so the pair
 * is the drawing and not the GPU waiting on the caster walk.  Both are written every r_speeds 2 frame, a frame with nothing to
 * draw included, so the pair is never read unwritten.  #97. */
#define RPROF_SHADOW	(RPROF_COUNT + 1)
#define RPROF_QUERIES	(RPROF_COUNT + 3)
/* Query sets in flight.  One set, re-issued every frame and read the next,
 * only ever reported when the GPU had drained the whole queue by the start of
 * the following frame: a GPU-bound frame (r_ssao's compute passes at 1080p)
 * leaves the driver two or three frames behind, so the set was overwritten
 * before it was ever ready: on a Tesla P4 at 1080p r_speeds 2 reported under 1
 * frame in 10 with r_ssao 0 and under 1 in 100 with r_ssao 1.  Enough
 * sets to cover the driver's queue: each frame writes the next, the report
 * reads the newest one that has landed.  The CPU block printed under it is
 * still the previous frame's, so the GPU line can be up to RPROF_RING frames
 * older than it.  GitHub #503. */
#define RPROF_RING	4

static GLuint	rprof_queries[RPROF_RING][RPROF_QUERIES];
static qboolean	rprof_pending;		/* some set has results not yet reported */
static qboolean	rprof_set_pending[RPROF_RING];	/* written, not yet read back */
static int	rprof_set;		/* the set this frame writes; -1 = none */
static int	rprof_next_set;		/* the set the next frame writes */
static qboolean	rprof_available;	/* queries have been allocated */
static double	rprof_cpu_world;	/* CPU wall-clock for R_RenderScene */
/* sub-pass breakdown — declarations hoisted above R_RenderScene */
static int	rprof_wpoly, rprof_epoly; /* saved from previous frame */
static int	rprof_texbinds;		  /* ditto (uhexen2-im9g) */

/* Where the GPU number comes from — or why there is none.  SDL_GPU has no
 * timer queries, and neither does WebGL2, so on those backends the GPU
 * buckets of r_speeds 2 go dark; the report names the reason instead of
 * printing nothing at all.  GitHub #451. */
typedef enum { RPROF_GPU_TIMER_QUERIES, RPROF_GPU_UNAVAILABLE } rprof_gpu_source_t;
static rprof_gpu_source_t rprof_gpu_source = RPROF_GPU_TIMER_QUERIES;
static const char *rprof_gpu_unavailable_reason = "timer queries not available";
/* The one unavailability this file decides for itself, as opposed to one a
 * backend announced; a new context may have the entry points, so
 * R_ProfileContextLost lifts it (compared by pointer). */
static const char rprof_missing_entry_points[] = "GL timer-query entry points missing";

/*
================
R_ProfileSetGPUUnavailable

Hook for a backend with no GPU timing source (the SDL_GPU backend, #340):
called once at device creation so the r_speeds 2 report can name why the
GPU buckets are dark.  The reason must be a string literal (or otherwise
live for the life of the process) — it is printed, never copied.  Called
by gl_vidsdl.c's GL_Init_NullGL under -gpu.
================
*/
void R_ProfileSetGPUUnavailable (const char *reason)
{
	rprof_gpu_source = RPROF_GPU_UNAVAILABLE;
	if (reason)
		rprof_gpu_unavailable_reason = reason;
}

static void R_ProfileInit (void)
{
#ifdef USE_GLES
	/* WebGL2 has no timer queries; glGenQueries_fp is a no-op macro there
	 * and so cannot be tested as a value.  rprof_available stays false,
	 * which short-circuits the rest of the GPU profiler — R_ProfileReport
	 * names the reason instead (GitHub #451). */
	rprof_gpu_source = RPROF_GPU_UNAVAILABLE;
	rprof_gpu_unavailable_reason = "WebGL2 has no timer queries";
	(void)rprof_queries;
#else
	if (rprof_available)
		return;
	/* A backend that has said it has no timer source keeps saying so, whatever
	 * its table holds: -gpu's null GL installs query stubs that answer
	 * "available" with zeros, which printed "GPU 0.0" in place of the reason
	 * (#540). */
	if (rprof_gpu_source == RPROF_GPU_UNAVAILABLE)
		return;
	if (!glGenQueries_fp)
	{
		/* No timer-query entry points on this driver — name the missing
		 * GPU timing instead of silently skipping the whole report
		 * (GitHub #451). */
		rprof_gpu_source = RPROF_GPU_UNAVAILABLE;
		rprof_gpu_unavailable_reason = rprof_missing_entry_points;
		return;
	}
	glGenQueries_fp(RPROF_RING * RPROF_QUERIES, rprof_queries[0]);
	rprof_available = true;
	rprof_pending = false;
	rprof_set = -1;
#endif
}

/* Claim the set this frame writes.  One still unread is not re-issued, which
 * would throw away a result the driver is about to hand over; the frame goes
 * unmeasured instead. */
static void R_ProfileBeginFrame (void)
{
	rprof_set = -1;
	if (!rprof_available || rprof_set_pending[rprof_next_set])
		return;
	rprof_set = rprof_next_set;
	rprof_next_set = (rprof_next_set + 1) % RPROF_RING;
}

/*
================
R_ProfileContextLost

vid_restart takes the context and the query names with it.  Forget them, so
the next r_speeds 2 frame allocates a fresh set in the new context.  Before,
the profiler kept polling and stamping names the new context never generated:
NVIDIA and llvmpipe raise one GL_INVALID_OPERATION ("Query object not found")
and then let glQueryCounter bring the name into being, so the GPU line came
back -- on a driver's leniency, not by the spec, which makes every such call
an error.  Called by gl_vidsdl.c's VID_ChangeVideoMode with the other
context-lost hooks.  #540.
================
*/
void R_ProfileContextLost (void)
{
	int	i;

	rprof_available = false;
	rprof_pending = false;
	/* The ring (#503): a set marked pending holds dead names, and polling
	 * one in the new context is the error this hook exists to avoid. */
	for (i = 0; i < RPROF_RING; i++)
		rprof_set_pending[i] = false;
	rprof_set = -1;
	rprof_next_set = 0;
	if (rprof_gpu_unavailable_reason == rprof_missing_entry_points)
		rprof_gpu_source = RPROF_GPU_TIMER_QUERIES;	/* ask the new context */
}

static void R_ProfileTimestamp (int idx)
{
	if (rprof_available && rprof_set >= 0)
		glQueryCounter_fp(rprof_queries[rprof_set][idx], GL_TIMESTAMP);
}

/* The last timestamp of the frame is in: mark this frame's set for the report. */
static void R_ProfileEndFrame (void)
{
	if (rprof_set >= 0)
		rprof_set_pending[rprof_set] = true;
	rprof_set = -1;	/* nothing after this frame's last stamp may write it */
	rprof_pending = true;
}

static void R_ProfileShadowTimestamp (qboolean end)
{
	if (r_speeds.integer >= 2)
		R_ProfileTimestamp (RPROF_SHADOW + (end ? 1 : 0));
}

/* Free every set that has landed, oldest first, and return the newest of them
 * (-1 if none).  Never GL_QUERY_RESULT on a set whose last timestamp is not
 * available, which is the readback stall; the last being in implies the rest
 * of its set are too. */
static int R_ProfileNewestLanded (void)
{
	GLint ready;
	int n, set, newest = -1;

	for (n = 0; n < RPROF_RING; n++)
	{
		set = (rprof_next_set + n) % RPROF_RING;
		if (!rprof_set_pending[set])
			continue;
		ready = 0;
		glGetQueryObjectiv_fp(rprof_queries[set][RPROF_COUNT], GL_QUERY_RESULT_AVAILABLE, &ready);
		if (!ready)
			break;	/* the GPU retires in order: nothing later is in either */
		rprof_set_pending[set] = false;
		newest = set;
	}
	return newest;
}

static void R_ProfileReport (void)
{
	HWGLuint64 ts[RPROF_QUERIES];
	int i, n, newest;

	if (!rprof_pending)
		return;

	if (rprof_available)
	{
		double ms[RPROF_COUNT], total, shadow;

		newest = R_ProfileNewestLanded ();
		if (newest < 0)
			return;

		for (i = 0; i < RPROF_QUERIES; i++)
			glGetQueryObjectui64v_fp(rprof_queries[newest][i], GL_QUERY_RESULT, &ts[i]);

		for (i = 0; i < RPROF_COUNT; i++)
			ms[i] = (double)(ts[i + 1] - ts[i]) / 1000000.0;

		total = (double)(ts[RPROF_COUNT] - ts[0]) / 1000000.0;
		shadow = (double)(ts[RPROF_SHADOW + 1] - ts[RPROF_SHADOW]) / 1000000.0;

		/* `world` without the shadow maps drawn inside it (#97). */
		Con_Printf("GPU %.1f  CPU %.1f | world %.1f  shadow %.2f  part %.1f  water %.1f  trans %.1f  vm %.1f  mirr %.1f\n",
			   total, rprof_cpu_world * 1000.0,
			   ms[RPROF_WORLD] - shadow, shadow, ms[RPROF_PARTICLES], ms[RPROF_WATER],
			   ms[RPROF_TRANS], ms[RPROF_VM], ms[RPROF_MIRROR]);
	}
	else if (rprof_gpu_source == RPROF_GPU_UNAVAILABLE)
	{
		/* No timer queries on this backend -- name why, instead of
		 * printing nothing at all.  The CPU breakdown below is
		 * collected on every tier, so it prints as usual.
		 * GitHub #451. */
		Con_Printf("GPU timing unavailable (%s) -- CPU timings below are unaffected\n",
			   rprof_gpu_unavailable_reason);
	}
	else
		return;	/* queries not allocated yet; nothing to report */

	Con_Printf("  CPU: marklv %.1f  draw %.1f  sky %.1f  ents %.1f (collect %.1f, inst %.1f, loop %.1f [bC=%.1f bD=%.1f p1=%.1f p2=%.1f] a=%d/%.1fms b=%d bL=%d/%.1fms inst[op=%d fc=%d])  glows %.1f  dlt %.1f  shadow %.2f\n"
		   "  draw: bsp %.1f  lmup %.1f (%d pages)  gcull %.1f  chains %.1f (gpufin %.1f, sky-stencil %.1f, sky-proc %.1f, loop %.1f, defer %.1f)\n"
		   "  chains: fast=%d imm=%d slow=%d skypolys=%d  walk=%d (%.1f ms)  lmrebuild=%d (%.1f ms)\n"
		   "  %4i wpoly  %4i epoly  %4i texbind\n",
		   rprof_cpu_marklv * 1000.0,
		   rprof_cpu_drawworld * 1000.0,
		   rprof_cpu_sky * 1000.0,
		   rprof_cpu_ents * 1000.0,
		   rprof_cpu_ents_collect * 1000.0,
		   rprof_cpu_ents_inst * 1000.0,
		   rprof_cpu_ents_loop * 1000.0,
		   rprof_cpu_brush_collect * 1000.0,
		   rprof_cpu_brush_dispatch * 1000.0,
		   rprof_cpu_phase1_loop * 1000.0,
		   rprof_cpu_phase2_loop * 1000.0,
		   rprof_ents_n_alias_loop,
		   rprof_cpu_alias_legacy * 1000.0,
		   rprof_ents_n_brush_loop,
		   rprof_ents_n_brush_legacy,
		   rprof_cpu_brush_legacy * 1000.0,
		   rprof_brush_inst_opaque,
		   rprof_brush_inst_fence,
		   rprof_cpu_glows * 1000.0,
		   rprof_cpu_dlights * 1000.0,
		   rprof_cpu_shadow * 1000.0,
		   rprof_cpu_bsp * 1000.0,
		   rprof_cpu_lmupload * 1000.0,
		   rprof_lm_pages_uploaded,
		   rprof_cpu_gpucull * 1000.0,
		   rprof_cpu_chains * 1000.0,
		   rprof_cpu_chains_gpufinish * 1000.0,
		   rprof_cpu_chains_skystencil * 1000.0,
		   rprof_cpu_chains_skyproc * 1000.0,
		   rprof_cpu_chains_loop * 1000.0,
		   rprof_cpu_chains_deferred * 1000.0,
		   rprof_chains_n_fast,
		   rprof_chains_n_imm,
		   rprof_chains_n_slow,
		   rprof_chains_n_skypoly,
		   rprof_chains_n_surfwalk,
		   rprof_cpu_chains_surfwalk * 1000.0,
		   rprof_chains_n_lmrebuilt,
		   rprof_cpu_chains_lmbuild * 1000.0,
		   rprof_wpoly, rprof_epoly, rprof_texbinds);

	rprof_pending = false;
	for (n = 0; n < RPROF_RING; n++)
		if (rprof_set_pending[n])
			rprof_pending = true;	/* sets still in flight report later */
}

/*
=============
R_SpanCell / R_SetSpanCell

The span cell width in render-target pixels under r_softemu_spans, or 0.

D_DrawSpans8 stepped every 8 pixels of a 320-wide frame; Turbulent8 every 16.
A fixed 8 framebuffer pixels would be 1/100 of an 800-wide frame and 1/240 of
1080p, and the effect, which is the point, would vanish (measured: a mean
1/255 difference at 800x600).  So the cell keeps 1997's proportion: 8/320 of
the width the scene is rendered at -- glwidth under r_scale, as the post chain
sizes its target -- and twice that for liquids.  At r_scale 0.4 on 800x600
that is exactly 320 wide and 8 pixels.  GitHub #176.
=============
*/
float R_SpanCell (qboolean liquid)
{
	float	scale, cell;

	if (!r_softemu_spans.integer)
		return 0.0f;
	scale = r_scale.value;
	if (scale < 0.25f) scale = 0.25f;
	if (scale > 1.0f) scale = 1.0f;
	/* The width the post chain actually allocates: (int)(glwidth * scale). */
	cell = 8.0f * (float)(int)(glwidth * scale) / 320.0f;
	/* A whole, even number of pixels: boundaries then fall on pixel centres,
	 * where SpanUV is exact, and never inside a 2x2 shading quad, whose
	 * shared derivatives pick the mip (a quad starts on an even column). */
	cell = 2.0f * floorf (cell * 0.5f + 0.5f);
	if (cell < 4.0f)
		cell = 4.0f;
	return liquid ? 2.0f * cell : cell;
}

/* For the immediate-mode draws that override it around one batch: brush polys
 * and liquids through gl_shader_alias, lit liquids through the world program.
 * Nothing when the mode is off, so the default path does no uniform traffic.
 *
 * Two arms (#450), one per block.  salias_frag reads it from AliasFrag, which
 * every alias-family program shares: the cell lands in the shadow and reaches
 * the GPU with the batch's own flush in GL_ImmEnd.  That is the same value at
 * the same draws only because every caller brackets one batch -- set, draw,
 * back to 0 -- so the block holds 0 everywhere else, and the skeletal and
 * instanced draws, which never come through here, write 0 themselves.  The
 * world programs read it from WorldFrag (W2), which every world draw fills
 * from the world frame record, so their arm writes the record: lit water's
 * bracket -- set the liquid cell, draw, back to R_SpanCell (false) -- leaves
 * it at the frame's value for every other world draw, as it left the loose
 * u_spans. */
void R_SetSpanCell (const glprogram_t *p, float cell)
{
	if (!r_softemu_spans.integer || !p->program)
		return;
	if (p->ub_afrag >= 0)
	{
		R_SetAliasSpans (cell);
		return;
	}
	if (p->ub_wfrag >= 0)
		R_SetWorldSpans (cell);
}

void R_RenderView (void)
{
	if (r_norefresh.integer)
		return;

	/* clamp alpha cvars — match gl_rsurf.c floor of 0.1 to prevent invisible water */
	if (r_wateralpha.value < 0.1f) r_wateralpha.value = 0.1f;
	if (r_wateralpha.value > 1.0f) r_wateralpha.value = 1.0f;
	Mod_WaterAlphaFrame ();	/* EF_TRANSPARENT skins catch up, #124 */

	if (!r_worldentity.model || !cl.worldmodel)
		Sys_Error ("%s: NULL worldmodel", __thisfunc__);

	if (r_speeds.integer)
	{
		if (r_wholeframe.integer)
			r_time1 = r_lasttime1;
		else
			r_time1 = Sys_DoubleTime ();
		/* Save counters before reset — GPU profiler reports 1 frame delayed */
		rprof_wpoly = c_brush_polys;
		rprof_epoly = c_alias_polys;
		rprof_texbinds = c_texbinds;
	}
	/* Once a frame, ahead of both passes: R_SetupFrame used to do it,
	 * so the reflected pass zeroed the view's counts (#517). */
	c_brush_polys = 0;
	c_alias_polys = 0;
	c_texbinds = 0;

	if (r_speeds.integer >= 2)
	{
		R_ProfileInit();
		/* Report the newest frame the GPU has finished (non-blocking) */
		R_ProfileReport();
		R_ProfileBeginFrame();
	}

	mirror = false;

	R_Clear ();

	// render normal view
	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_WORLD);
	{
		double cpu_start = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
		R_RenderScene ();
		if (r_speeds.integer >= 2) rprof_cpu_world = Sys_DoubleTime() - cpu_start;
	}
	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_PARTICLES);

	/* Opaque liquids draw before OIT_BeginTranslucency; translucent
	 * water/ice runs inside OIT below. */
	R_DrawWaterSurfaces (WATER_PHASE_OPAQUE);

	/* Last point at which the depth buffer holds opaque geometry only —
	 * snapshot it for the soft-particle fade before translucency starts
	 * layering onto it.  uhexen2-mf9u. */
	GL_SoftDepth_Capture ();

	R_SetDepthMask (false);

	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_WATER);

	OIT_BeginTranslucency();

	/* Once, or twice under r_oit 2: moment-based OIT draws every translucent
	 * into its moment targets and then again into the composite
	 * (OIT_NextPass).  Nothing here may consume what it draws on the first
	 * of two passes; see OIT_KeepChains.  GitHub #87. */
	do
	{
		R_DrawParticles ();

		R_DrawTransEntitiesOnList (r_viewleaf->contents == CONTENTS_EMPTY); // This restores the depth mask

		R_DrawWaterSurfaces (WATER_PHASE_TRANSLUCENT);
		if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_TRANS);

		R_DrawTransEntitiesOnList (r_viewleaf->contents != CONTENTS_EMPTY);
	} while (OIT_NextPass ());

	OIT_EndTranslucency(GL_GetSceneFBO());

	/* Additive glow flares render onto the resolved scene. */
	R_DrawAllGlows();

	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_VM);

	R_DrawViewModel();
	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_MIRROR);

	R_ShowBoundingBoxes ();

	R_ShowSkeletons ();

	R_ShowTris ();

	R_ShowPointFile ();

	// render mirror view
	R_Mirror ();
	if (r_speeds.integer >= 2) { R_ProfileTimestamp(RPROF_COUNT); R_ProfileEndFrame(); }

	R_Shadow_DrawDebug ();	/* r_shadow_debug, #97 */

	R_PolyBlend ();

	if (r_speeds.integer == 1)
		R_PrintTimes ();
}

