/* gl_shadow.c -- cube shadow maps for the clustered dynamic lights (GitHub #97)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/*
 * Phases P3, P4 and P6 of #97, desktop GL 4.3 with r_lightclusters 1, under
 * r_dlight_occlusion 2.  Ironwail has nothing here; this is ours.
 *
 * WHAT IT FIXES.  P1's one-sided test drops a light behind a face, and P2's CPU
 * visibility (r_dlightvis.c) drops a light that cannot see a face at all -- but
 * on the GPU path a light is shaded per pixel from the froxel grid, and P2 can
 * only answer per surface on the CPU path.  The case left is a face that does
 * face the light, is in its PVS, and has a wall between: tools/dlight-leak-check.sh's
 * scene 2, and its alias scene, a model in a recess the torch's wall hides.
 *
 * HOW.  The top r_shadow_maxlights of the frame's lights each get a cube map:
 * six depth-only passes from the light, one per face, into one layer-face of a
 * GL_TEXTURE_CUBE_MAP_ARRAY (layer = slot * 6 + face, GL's face order).  Each
 * texel stores |P - L| / radius through gl_FragDepth (sshadow_frag): the far
 * side of the first wall a ray from the light enters, or its near side pushed
 * back by twice its depth slope, whichever is nearer.  The receivers
 * (dlshadow.inc) compare their own distance against it.  Anything on the
 * light's side of that wall is nearer than both, and anything beyond it is
 * farther than the pushed near side by about the wall's thickness.  The near
 * side is what keeps a floor meeting the far side of a wall dark right into
 * the corner (GitHub #616): against the far side alone, that floor is at the
 * stored distance and the receiver bias lit a line along it.
 *
 * CASTERS.  The world, from world_vao / world_ibo: the surfaces of every BSP
 * node the light's sphere touches whose own box it touches, merged into
 * contiguous index runs and drawn with one glMultiDrawElements per face.  Then
 * the opaque brush entities whose box the sphere touches, each with its own
 * transform.  Not casters: sky and liquids (not in the world VBO), fences and
 * translucent brush entities (light gets through them).  Liquids and fences
 * are receivers as before.  The brush entities are cl_visedicts' at R_SetupGL
 * time, so ones the server does not send (outside the view's PVS) and static
 * ones (added later, by R_DrawWorld) cast nothing.
 *
 * ALIAS CASTERS (P6), under r_shadow_casters 2: the alias models of
 * cl_visedicts the view draws opaque (SH_AliasEligible -- the same
 * translucency and r_entdist tests, no frustum cull, never the viewmodel),
 * each posed by R_AliasShadowCaster (gl_rmain.c) with the matrix and pose pair
 * its draw will use, and drawn from its own GPU mesh by sshadow_alias_vert:
 * Quake MDL and MD3 from their pose buffers, MD5 meshes skinned from their bone
 * buffer -- all three formats, whichever path (instanced, legacy, skeletal)
 * draws them in the view.  A light never takes a shadow from its own model
 * (SH_AliasCasts): not from the entity it is keyed to, which is how the torch
 * artifact (keyed to the player), a missile and a torch flame are lit, nor from
 * any model whose box holds it.  The alias pass alone still culls with
 * SH_CULL_FACE, so a model stores only its far side; but an alias receiver
 * has no one-sided test to spare that far side from comparing against
 * itself, so the alias pass pushes every vertex SH_ALIAS_PUSH units plus one
 * texel's width further along its ray from the light (sshadow_alias_vert says
 * why that moves no texel).  A wall closer than that behind a model gets no
 * shadow from it there.  Static entities are not in cl_visedicts, as for
 * brush entities.
 *
 * WHICH LIGHTS.  Every light of R_LightCluster_GatherLights, in its order (the
 * order the shader indexes), minus those whose origin is in a solid or sky leaf
 * -- a torch mounted a unit inside its wall would see every face from behind
 * and shadow its whole room -- ranked frustum-visible first, then by radius over
 * distance from the eye.
 *
 * THE CACHE.  A map is drawn into a slot and kept while its light (same
 * cl_dlights[] slot and key) has moved less than SH_SLOP units, its radius sits
 * inside the band the map was drawn for, and the brush entities inside that
 * radius have not moved (a hash of their transforms -- a door opening redraws
 * the map).  A torch therefore costs six passes once.  Under r_shadow_casters
 * 2 the hash also holds every alias caster in range, by its model matrix and
 * pose pair: a monster that walks or animates near a light redraws that light's
 * map every frame it does, within the budget below, and over budget the map is
 * a frame or more behind the monster -- its shadow lags, it does not vanish.
 * A model standing still in a single pose costs nothing after its first map,
 * and neither does one that only turns or bobs on the clock (a pickup's
 * EF_ROTATE): it is keyed by origin, so its shadow keeps the angle it was
 * drawn at.  A model the view does not draw this frame (behind the camera)
 * still casts, but its lerp state is not advanced, so its shadow steps from
 * pose to pose.  The alias pass keeps far sides only, so an open, one-sided
 * mesh casts only from the side whose faces turn away from the light.  Redraws are budgeted at
 * r_shadow_updates a frame, most important light first; a light over budget
 * keeps its stale map if it has one -- read from the origin it was drawn from,
 * so it is late, not wrong (dlshadow.inc) -- and goes unshadowed for a frame
 * if it has none.  0 lifts the budget.  r_shadow_cache 0 bypasses the cache
 * and redraws every map every frame (budget permitting), which is the worst
 * case r_speeds 2 should be read at, and a way to run the drawing path without
 * the cache in the way.
 *
 * TWO HALVES.  R_Shadow_Prepare is the CPU side -- choosing the lights,
 * checking the cache, walking each redrawn map's casters into one set of lists
 * -- and R_Shadow_Draw the GPU side, every face of every map in one burst, then
 * the block.  Split so r_speeds 2 can time them apart: a GPU timestamp pair
 * around a CPU walk measures the walk while the GPU waits for it.
 *
 * STATE.  Runs inside R_SetupGL, between the light-cluster update and the world
 * draw, so everything it changes it puts back: framebuffer, viewport, scissor,
 * depth test/mask/func/range, cull enable/face, stencil, polygon offset.  The
 * program and VAO are left at 0, as the light-cluster pass leaves them; every
 * draw after R_SetupGL binds its own.  Cull face is set explicitly (SH_CULL_FACE) rather than inherited,
 * which keeps the mirror pass's swapped face out of it -- and the mirror pass
 * does not redraw maps at all: the lights are the same, and so is the block.
 */

#include "quakedef.h"
#include "gl_matrix.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_lightcluster.h"
#include "gl_shadow.h"
#include "r_rtlights.h"	/* R_RTLights_Shading: the map lights take maps too (#158) */
#include "gl_vbo.h"	/* the draws, multi-draw included (#340 P6a) */
#include "gl_fbo.h"	/* the layer-face framebuffers (#340 P6a) */
#ifdef USE_SDL_GPU
#include "rg_device.h"	/* R_GPU (), the DlShadow mirror (#340 P2a) */
#define SH_GPU()	R_GPU ()
#else
#define SH_GPU()	false
#endif

/* Cvars exist on every GL tier, so a config written on desktop loads quietly
 * on the web; only desktop reads them. */
cvar_t	r_shadow_resolution = {"r_shadow_resolution", "128", CVAR_ARCHIVE};
cvar_t	r_shadow_maxlights = {"r_shadow_maxlights", "8", CVAR_ARCHIVE};
cvar_t	r_shadow_filter = {"r_shadow_filter", "1", CVAR_ARCHIVE};
cvar_t	r_shadow_updates = {"r_shadow_updates", "2", CVAR_ARCHIVE};
cvar_t	r_shadow_bias = {"r_shadow_bias", "1", CVAR_ARCHIVE};
cvar_t	r_shadow_cache = {"r_shadow_cache", "1", CVAR_NONE};	/* 0: redraw every frame (profiling) */
cvar_t	r_shadow_debug = {"r_shadow_debug", "0", CVAR_NONE};
/* 1: the world and the opaque brush entities cast; 2: the alias models too (P6). */
cvar_t	r_shadow_casters = {"r_shadow_casters", "1", CVAR_ARCHIVE};
/* The map's realtime lights (#158 slice 3), while r_rtworld shades: their
 * own map count and redraw budget, in the same array as the dynamic lights'. */
cvar_t	r_rtworld_shadows = {"r_rtworld_shadows", "1", CVAR_ARCHIVE};
cvar_t	r_rtworld_shadow_maps = {"r_rtworld_shadow_maps", "56", CVAR_ARCHIVE};
cvar_t	r_rtworld_shadow_updates = {"r_rtworld_shadow_updates", "16", CVAR_ARCHIVE};
/* The sun (#158 slice 4, #198): cascades (0 turns the sun off: it is never
 * drawn unshadowed), their size, and how far from the eye they reach (0, the
 * whole map). */
cvar_t	r_rtsun_cascades = {"r_rtsun_cascades", "4", CVAR_ARCHIVE};
cvar_t	r_rtsun_resolution = {"r_rtsun_resolution", "1024", CVAR_ARCHIVE};
cvar_t	r_rtsun_distance = {"r_rtsun_distance", "0", CVAR_ARCHIVE};

#ifndef USE_GLES

/* The three programs are RPROG_SHADOW (sshadow_vert + sshadow_frag),
 * RPROG_SHADOW_DEBUG (sshadowdbg_vert + sshadowdbg_frag) and
 * RPROG_SHADOW_ALIAS (sshadow_alias_vert + sshadow_frag), built by id
 * (gl_shader.c's rprog_defs). */

#ifndef GL_TEXTURE_CUBE_MAP_ARRAY
#define GL_TEXTURE_CUBE_MAP_ARRAY	0x9009
#endif
#ifndef GL_DEPTH_COMPONENT16
#define GL_DEPTH_COMPONENT16		0x81A5
#endif
#ifndef GL_TEXTURE_COMPARE_MODE
#define GL_TEXTURE_COMPARE_MODE		0x884C
#endif
#ifndef GL_TEXTURE_COMPARE_FUNC
#define GL_TEXTURE_COMPARE_FUNC		0x884D
#endif
#ifndef GL_COMPARE_REF_TO_TEXTURE
#define GL_COMPARE_REF_TO_TEXTURE	0x884E
#endif
#ifndef GL_TEXTURE_BASE_LEVEL
#define GL_TEXTURE_BASE_LEVEL		0x813C
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL		0x813D
#endif
#ifndef GL_MAX_CUBE_MAP_TEXTURE_SIZE
#define GL_MAX_CUBE_MAP_TEXTURE_SIZE	0x851C
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE		0x8CD5
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING		0x8CA6
#endif
#ifndef GL_SCISSOR_TEST
#define GL_SCISSOR_TEST			0x0C11
#endif
#ifndef GL_SCISSOR_BOX
#define GL_SCISSOR_BOX			0x0C10
#endif
#ifndef GL_DEPTH
#define GL_DEPTH			0x1801
#endif

/* A map is kept while its light stays within this many units of the origin it
 * was drawn from.  The lookup reads from that origin, not the light's. */
#define SH_SLOP		8.0f
/* Radius band: a map is drawn for the light's radius rounded up to SH_RSTEP
 * plus SH_RSTEP of headroom, and kept while the radius stays within
 * SH_RBAND below what it was drawn for -- so a flickering radius does not
 * redraw it every frame. */
#define SH_RSTEP	32.0f
#define SH_RBAND	96.0f
/* An over-budget light keeps its stale map only while within this many units of
 * where it was drawn: further, and the map is some other place's occlusion
 * (a cl_dlights[] slot reused by a new key-0 light, a missile), so the light
 * goes unshadowed until the budget reaches it. */
#define SH_STALE	32.0f
/* Every face of a cube map. */
#define SH_ALL_FACES	0x3f
/* Constant part of the receiver bias, in units (dlshadow.inc). */
#define SH_BIAS		1.0f
/* How far a receiver's lookup moves off its surface, in texels' width at its
 * distance times r_shadow_bias, where the light grazes it (dlshadow.inc's
 * DlShadowFactor): two, to clear the 2x2 a PCF lookup reads.  Never more
 * than SH_NORMAL_OFFSET_MAX units, dlshadow.inc's DLSHADOW_NORMAL_OFFSET_MAX:
 * a floor's lookup moved that far up skips a curb that high. */
#define SH_NORMAL_OFFSET	2.0f
#define SH_NORMAL_OFFSET_MAX	4.0f
/* Constant part of an alias caster's push along the light ray, in units
 * (sshadow_alias_vert); its per-distance part is the receivers' one. */
#define SH_ALIAS_PUSH	2.0f

/* GL's cube-map face selection (the GL 4.6 core spec, table 8.19): for a
 * direction d, the face whose major axis ma is largest, and within it
 * s = (sc / |ma| + 1) / 2, t = (tc / |ma| + 1) / 2.  Each row is that face's
 * sc, tc and ma as axes of d, in GL_TEXTURE_CUBE_MAP_POSITIVE_X + i order --
 * the layer-face order of a cube-map array.  Drawing a face with clip
 * x = sc.d, y = tc.d, w = ma.d puts every texel where the sampler will look
 * for it.  tools/test_shadow_cube_faces.py checks this table against the spec's.
 *
 * THE WINDING.  Every row triple has determinant -1, and so does the main
 * view's (x, y, w) -- a GL camera looks down -z -- so a face of this table is
 * an ordinary camera, not a mirror: a triangle facing the light comes out with
 * the winding a triangle facing the main camera does.  The main view keeps
 * those by culling GL_FRONT (R_SetupGL, default CCW front face); in this pass
 * the faces turned AWAY from the light are the front ones, so the alias pass,
 * which keeps only those, culls GL_BACK, and sshadow_frag reads
 * !gl_FrontFacing as "faces the light" for the world's.  The test checks
 * that by projecting a triangle through both, so the sign is the engine's
 * answer rather than an argument. */
static const signed char sh_faceaxes[6][3][3] = {
	/*   sc            tc            ma         */
	{ {  0, 0,-1 }, {  0,-1, 0 }, {  1, 0, 0 } },	/* +X */
	{ {  0, 0, 1 }, {  0,-1, 0 }, { -1, 0, 0 } },	/* -X */
	{ {  1, 0, 0 }, {  0, 0, 1 }, {  0, 1, 0 } },	/* +Y */
	{ {  1, 0, 0 }, {  0, 0,-1 }, {  0,-1, 0 } },	/* -Y */
	{ {  1, 0, 0 }, {  0,-1, 0 }, {  0, 0, 1 } },	/* +Z */
	{ { -1, 0, 0 }, {  0,-1, 0 }, {  0, 0,-1 } },	/* -Z */
};
#define SH_CULL_FACE	GL_BACK
/* Clip z = w - SH_ZNEAR_W: never read (the depth is gl_FragDepth), it only
 * has to keep -w <= z <= w (or 0 <= z <= w under glClipControl's zero-to-one,
 * which reversed-Z leaves set) for everything more than a unit from the light. */
#define SH_ZNEAR_W	1.0f

/* Mirrors the std140 ShadowPass block in engine/shaders/sshadow_vert.glsl and
 * sshadow_alias_vert.glsl, one block declared twice. */
typedef struct {
	float	vp[16];		/* light-relative -> clip, one cube face */
	float	model[16];	/* model -> world, minus the light origin */
	float	light[4];	/* x 1 / radius; alias: y push, z push per unit, w pose 0 weight */
	int	pose[4];	/* alias: x pose 0 base, y pose 1 base, z PV_* format */
} r_shadowpass_t;		/* 160 bytes */
COMPILE_TIME_ASSERT(shadowpass_size, sizeof(r_shadowpass_t) == 160);
COMPILE_TIME_ASSERT(shadowpass_size_h, sizeof(r_shadowpass_t) == SHADOWPASS_SIZE);
COMPILE_TIME_ASSERT(shadowpass_pose_format, offsetof(r_shadowpass_t, pose) + 2 * sizeof(int) == SHADOWPASS_POSE_FORMAT_OFS);

/* Mirrors the std140 DlShadow block in engine/shaders/dlshadow.inc. */
typedef struct {
	int	mask[4];			/* bit i & 31 of word i >> 5: light i has a map */
	int	layers[16];			/* 8-bit layer of the k-th mapped light, 4 per int:
						 * SHADOW_MAX_MAPS / 4 */
	float	params[4];			/* x any map, y bias in units, z bias per unit distance,
						 * w normal offset per unit distance */
	float	origin[SHADOW_MAX_MAPS][4];	/* per layer: xyz drawn from, w 1 / radius */
	float	sunvp[SUN_MAX_CASCADES][16];	/* world -> cascade c's (s, t, depth), column-major */
	float	sunsplit[4];			/* the view depth each cascade reaches */
	float	sundir[4];			/* xyz unit toward the sun, w 1 = a sun this frame */
	float	suncolor[4];			/* rgb what it adds square on, w its anglescale */
	float	sunparams[4];			/* x cascades, y depth bias, z normal offset in texels */
	float	suntexel[4];			/* per cascade, a texel's width in world units */
} r_dlshadow_t;					/* 1456 bytes */
COMPILE_TIME_ASSERT(dlshadow_size, sizeof(r_dlshadow_t) == 1456);
COMPILE_TIME_ASSERT(dlshadow_layers, sizeof(((r_dlshadow_t *)0)->layers) * 1 == SHADOW_MAX_MAPS);

/* A map light's cache key (#158): it is keyed by its name, -2 - n, alone,
 * and takes no shadow from a model -- the compiler drew none. */
#define SH_KEY_MAPLIGHT	(-0x7fffffff)
#define SH_MAX_BYTES	(256.0 * 1024.0 * 1024.0)	/* the depth cube array's VRAM ceiling */
/* SDL_GPU binds no layer of a depth texture with more than 255 layers
 * (SDL_GPUDepthStencilTargetInfo.layer is a Uint8): 42 cubes is 252. */
#define SH_GPU_MAX_MAPS	42
static int SH_MapLightMaps (void);

typedef struct {
	qboolean	valid;
	int		dlight;		/* cl_dlights[] slot it was drawn for */
	int		key;		/* and that slot's key then */
	vec3_t		origin;		/* drawn from */
	float		radius;		/* drawn with */
	unsigned int	enthash[6];	/* per face, the casters it was drawn with */
	int		frame;		/* r_framecount it was last assigned */
	int		acasts;		/* alias models drawn into it (r_shadowinfo) */
	int		drawn, drawnframe;	/* the faces last redrawn, and when (r_shadowinfo) */
} shslot_t;

typedef struct {
	int	light;		/* index in the grid's list: the shader's i */
	int	dlight;		/* cl_dlights[] slot */
	float	score;
	int	visible;	/* light sphere intersects the view frustum */
	int	slot;		/* -1 none */
} shcand_t;

static GLuint		sh_prog, sh_dbgprog, sh_dbgvao;
static GLuint		sh_aprog;		/* alias casters; 0 if it failed to build */
static GLuint		sh_tex, sh_ubo;
/* What DLSHADOW_TMU holds on a frame with no maps (#526); see SH_NoneTexture. */
static GLuint		sh_none;
/* One framebuffer per layer-face, attached once at allocation, so a face is a
 * bind rather than an attachment change.  (Measured the same as re-pointing
 * one framebuffer on the P4; kept as the shape drivers expect.) */
static GLuint		sh_fbos[SHADOW_MAX_MAPS * 6];
static int		sh_res, sh_maps;	/* the texture as allocated */
static int		sh_filter = -1;		/* the filter it last got */
static qboolean		sh_failed;		/* programs or FBO failed; never retry */
static shslot_t		sh_slots[SHADOW_MAX_MAPS];
static float		sh_facevp[6][16];
static r_dlshadow_t	sh_block;
#ifdef USE_SDL_GPU
/* ShadowPass under -gpu: SH_Pass's argument is the caller's stack copy, so
 * the registered mirror is this, and each pass is copied in (#340 P6a). */
static r_shadowpass_t	sh_pass_mirror;
#endif
static int		sh_frame_updates, sh_frame_maps, sh_frame_acasts;	/* r_shadowinfo */
static int		sh_frame_faces;		/* cube faces drawn this frame, r_shadowinfo */

/* The map's surface table: per world-model surface, its box (6 floats), and
 * the scratch the caster lists are built in.  sh_counts / sh_offsets hold one
 * map's world runs, every face of them (sh_runcap entries, 6 * sh_nsurf), on
 * their way into the slot's sh_world. */
static qmodel_t		*sh_model;
static int		sh_nsurf;
static float		*sh_sbox;
static int		*sh_list;
static byte		*sh_smask;	/* per surface, the faces of the current map it reaches */
static GLsizei		*sh_counts;
static const void	**sh_offsets;
static int		sh_nlist, sh_runcap;

/* This frame's maps to draw, collected first and drawn in one burst, so the
 * CPU's caster walks do not leave the GPU idle between faces (which a GPU
 * timestamp around the pass would also count).  Brush-entity casters are
 * capped per frame; one past the cap is left out of that frame's maps, not
 * half drawn. */
#define SH_MAX_ENTS	256
#define SH_ENT_RUNS	1024
typedef struct {
	int	slot;
	vec3_t	org;
	float	radius;
	int	faces;			/* the faces drawn: the rest keep what they hold */
	int	wfirst[6], wcount[6];	/* each face's world runs, in sh_world[slot] */
	int	efirst, ecount;		/* brush entities, in sh_ents */
	int	afirst, acount;		/* alias casters, in sh_acasts */
} shdraw_t;
typedef struct {
	float	model[16];		/* entity -> world */
	int	first, runs;		/* in sh_ecounts / sh_eoffsets */
	int	faces;			/* the faces its box reaches */
} shent_t;
static shdraw_t		sh_draws[SHADOW_MAX_MAPS];
static int		sh_ndraws;

/* Each slot's world caster runs, face by face, for the origin and radius
 * they were collected about.  The world does not move, so a map redrawn
 * where it was drawn -- a map light whose brush entity moved, a dynamic
 * light standing still -- draws them again without walking the BSP, which
 * for a light reaching the whole map is most of what a redraw costs on the
 * CPU (#1307). */
typedef struct {
	const qmodel_t	*model;		/* NULL: nothing collected */
	vec3_t		org;
	float		radius;
	int		first[6], count[6];	/* in counts / offsets */
	int		cap;
	GLsizei		*counts;
	const void	**offsets;
} shworld_t;
static shworld_t	sh_world[SHADOW_MAX_MAPS];
static shent_t		sh_ents[SH_MAX_ENTS];
static int		sh_nents;
static GLsizei		sh_ecounts[SH_ENT_RUNS];
static const void	*sh_eoffsets[SH_ENT_RUNS];
static int		sh_neruns;

/* The alias models that may cast this frame (r_shadow_casters 2): those of
 * cl_visedicts the view would draw opaque whose bounding sphere reaches a
 * chosen light, posed on first use, once a frame -- R_AliasShadowCaster's
 * matrix and pose pair, and a hash of both for the cache.  One past the cap
 * leaves every map drawn this frame incomplete, never quietly short. */
#define SH_MAX_ALIAS	2048	/* ~400 KB; one past it leaves every map of the frame incomplete */
#define SH_MAX_ACASTS	4096
typedef struct {
	entity_t	*ent;
	int		num;		/* cl_entities index, -1 if not one: matched against a light's key */
	vec3_t		mins, maxs;	/* the view's cull box, scaled: a light inside it is the model's own */
	vec3_t		center;
	float		radius;		/* bounding sphere, any rotation */
	qboolean	posed, ok;
	unsigned int	hash;
	r_aliascaster_t	c;
} shalias_t;
typedef struct {
	int	alias;			/* in sh_alias */
	int	faces;
} shacast_t;
static shalias_t	sh_alias[SH_MAX_ALIAS];
static int		sh_nalias;
static qboolean		sh_alias_full;
static shacast_t	sh_acasts[SH_MAX_ACASTS];
static int		sh_nacasts;

extern GLuint		world_vao;

/* ------------------------------------------------------------------ */
/* Resources                                                           */
/* ------------------------------------------------------------------ */

static void SH_BuildFaceMatrices (void)
{
	int	f, c;

	for (f = 0; f < 6; f++)
	{
		float *m = sh_facevp[f];
		memset (m, 0, sizeof(sh_facevp[f]));
		for (c = 0; c < 3; c++)	/* column-major: m[col * 4 + row] */
		{
			m[c * 4 + 0] = sh_faceaxes[f][0][c];
			m[c * 4 + 1] = sh_faceaxes[f][1][c];
			m[c * 4 + 2] = sh_faceaxes[f][2][c];
			m[c * 4 + 3] = sh_faceaxes[f][2][c];
		}
		m[14] = -SH_ZNEAR_W;
	}
}

static GLuint SH_LinkProgram (rprog_id_t id)
{
	GLuint p = R_Program_Create (id);
	if (!p)
		Con_Printf ("Shadow maps: the %s program failed to build\n", R_Program_Name (id));
	return p;
}

/* Every way the programs, texture or framebuffers can fail ends here: nothing
 * half-built is left for the next frame to run with, and sh_failed keeps it
 * from being retried (and reported) every frame until vid_restart. */
static qboolean SH_Fail (void)
{
	R_PipelineForgetProgram ();
	if (sh_prog) { glDeleteProgram_fp (sh_prog); sh_prog = 0; }
	if (sh_dbgprog) { glDeleteProgram_fp (sh_dbgprog); sh_dbgprog = 0; }
	if (sh_aprog) { glDeleteProgram_fp (sh_aprog); sh_aprog = 0; }
	sh_failed = true;
	return false;
}

static qboolean SH_BuildPrograms (void)
{
	GLuint	blk;
	GLint	size = 0, loc;

	if (sh_failed)
		return false;
	if (sh_prog)
		return true;
	/* The driver's entry points; under -gpu every call is a seam's. */
	if (!SH_GPU () &&
	    (!glFramebufferTextureLayer_fp || !glMultiDrawElements_fp || !glTexImage3D_fp ||
	     !glClearBufferfv_fp || !glDrawBuffers_fp || !glGetUniformBlockIndex_fp))
	{
		Con_Printf ("Shadow maps: disabled, the driver lacks an entry point they need\n");
		return SH_Fail ();
	}

	sh_prog = SH_LinkProgram (RPROG_SHADOW);
	sh_dbgprog = SH_LinkProgram (RPROG_SHADOW_DEBUG);
	if (!sh_prog || !sh_dbgprog)
		return SH_Fail ();
#ifdef USE_SDL_GPU
	/* The block's slot is fixed in the SPIR-V and found by name at draw
	 * time; SH_Pass flushes each pass's values into this (#340 P6a). */
	if (R_GPU ())
		RG_UniformBlockRegister ("ShadowPass", &sh_pass_mirror, sizeof(sh_pass_mirror));
	else
#endif
	{
		blk = glGetUniformBlockIndex_fp (sh_prog, "ShadowPass");
		if (blk == GL_INVALID_INDEX)
		{
			Con_Printf ("Shadow maps: disabled, no ShadowPass block in the program\n");
			return SH_Fail ();
		}
		glGetActiveUniformBlockiv_fp (sh_prog, blk, GL_UNIFORM_BLOCK_DATA_SIZE, &size);
		if (size != (GLint)sizeof(r_shadowpass_t))
			Con_Printf ("WARNING: uniform block ShadowPass is %d bytes on this driver, "
				    "C mirror is %d -- shadow maps will be wrong\n",
				    (int)size, (int)sizeof(r_shadowpass_t));
		glUniformBlockBinding_fp (sh_prog, blk, UBO_BINDING_SHADOW_PASS);
	}

	/* The alias casters' program is an extra, not a requirement: without it
	 * the maps still hold the world, and r_shadow_casters 2 reads as 1.
	 * Under -gpu its block is the same mirror. */
	sh_aprog = SH_LinkProgram (RPROG_SHADOW_ALIAS);
	if (!SH_GPU ())
	{
		if (sh_aprog)
		{
			blk = glGetUniformBlockIndex_fp (sh_aprog, "ShadowPass");
			size = 0;
			if (blk != GL_INVALID_INDEX)
				glGetActiveUniformBlockiv_fp (sh_aprog, blk, GL_UNIFORM_BLOCK_DATA_SIZE, &size);
			if (blk == GL_INVALID_INDEX || size != (GLint)sizeof(r_shadowpass_t))
			{
				Con_Printf ("Shadow maps: alias casters disabled, their ShadowPass block "
					    "is %d bytes here, C mirror is %d\n", (int)size, (int)sizeof(r_shadowpass_t));
				R_PipelineForgetProgram ();
				glDeleteProgram_fp (sh_aprog);
				sh_aprog = 0;
			}
			else
				glUniformBlockBinding_fp (sh_aprog, blk, UBO_BINDING_SHADOW_PASS);
		}
	}

	R_UseProgram (sh_dbgprog);
	loc = R_ProgramSamplerLoc (sh_dbgprog, "u_shadowdbg");
	R_ProgramSamplerUnit (sh_dbgprog, loc, "u_shadowdbg", DLSHADOW_TMU);
	R_UseProgram (0);
	R_GenVertexArrays (1, &sh_dbgvao);

	SH_BuildFaceMatrices ();
	return true;
}

static void SH_FreeWorldRuns (void);

static void SH_FreeTexture (void)
{
	if (sh_maps > 0 && sh_fbos[0])
		R_DeleteFramebuffers (sh_maps * 6, sh_fbos);
	memset (sh_fbos, 0, sizeof(sh_fbos));
	if (sh_tex)
		R_DeleteTextures (1, &sh_tex);
	sh_tex = 0;
	sh_res = sh_maps = 0;
	sh_filter = -1;
	memset (sh_slots, 0, sizeof(sh_slots));
	SH_FreeWorldRuns ();	/* vid_restart rebuilds the world VBO they index */
}

/* (Re)allocates the array for r_shadow_resolution and r_shadow_maxlights, and
 * keeps its filter in step with r_shadow_filter.  False if there is to be no
 * array this frame. */
static qboolean SH_EnsureTexture (void)
{
	GLint	maxsize;
	GLuint	prevfbo;
	GLenum	status = GL_FRAMEBUFFER_COMPLETE, none = GL_NONE;
	int	i, res = r_shadow_resolution.integer;
	int	maps = q_max (r_shadow_maxlights.integer, 0) + SH_MapLightMaps ();
	int	filter = r_shadow_filter.integer ? 1 : 0;

	if (maps > SHADOW_MAX_MAPS)
		maps = SHADOW_MAX_MAPS;
	if (SH_GPU () && maps > SH_GPU_MAX_MAPS)
		maps = SH_GPU_MAX_MAPS;
	if (maps < 1)
		return false;
	maxsize = R_MaxCubeMapSize ();
	if (res < 16)
		res = 16;
	if (res > 1024)
		res = 1024;
	if (maxsize > 0 && res > maxsize)
		res = maxsize;
	/* 64 cubes at 1024 would be 805 MB; the map's lights made 64 reachable
	 * (#158), and 16 at 1024, the most there was before, still fits. */
	while (res > 16 && (double)maps * 6.0 * res * res * 2.0 > SH_MAX_BYTES)
		res /= 2;

	if (sh_tex && (res != sh_res || maps != sh_maps))
		SH_FreeTexture ();
	if (!sh_tex)
	{
		R_GenTextures (1, &sh_tex);
		R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex);
		R_TexImage3D (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex, 0, GL_DEPTH_COMPONENT16,
				 res, res, maps * 6, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, NULL);
		R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex, GL_TEXTURE_BASE_LEVEL, 0);
		R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex, GL_TEXTURE_MAX_LEVEL, 0);
		R_TexSetWrap (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex, GL_CLAMP_TO_EDGE);
		R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
		R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
		/* Off unit 0 again: the passes render into this array, and nothing
		 * should hold it on a unit but DLSHADOW_TMU when it is sampled. */
		R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP_ARRAY, 0);
		/* PCF's 2x2 footprint across a face edge: without this it clamps
		 * inside the face and draws faint lines along the cube's twelve
		 * edges.  Context-wide in GL; it only ever improves cube sampling,
		 * and nothing enables it before a map is allocated, so
		 * r_dlight_occlusion 0 and 1 are untouched.  Vulkan's cube
		 * sampling is always seamless, so -gpu has nothing to set. */
		if (!SH_GPU ())
			glEnable_fp (GL_TEXTURE_CUBE_MAP_SEAMLESS);
		sh_res = res;
		sh_maps = maps;
		sh_filter = -1;

		/* Layer-face i of the array is framebuffer i's only attachment:
		 * depth, with the draw buffer off. */
		prevfbo = R_FramebufferBinding (GL_FRAMEBUFFER_BINDING);
		R_GenFramebuffers (maps * 6, sh_fbos);
		for (i = 0; i < maps * 6 && status == GL_FRAMEBUFFER_COMPLETE; i++)
		{
			R_BindFramebuffer (GL_FRAMEBUFFER, sh_fbos[i]);
			R_DrawBuffers (1, &none);
			R_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, sh_tex, 0, i);
			status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
		}
		R_BindFramebuffer (GL_FRAMEBUFFER, prevfbo);
		if (status != GL_FRAMEBUFFER_COMPLETE)
		{
			Con_Printf ("Shadow maps: disabled, the %dx%d depth cube array is not "
				    "renderable here (0x%x)\n", res, res, (unsigned int)status);
			SH_FreeTexture ();
			return SH_Fail ();
		}
		if (developer.integer >= 2)
			Con_SafePrintf ("Shadow maps: %d cubes of %dx%d\n", maps, res, res);
	}
	if (filter != sh_filter)
	{
		GLint f = filter ? GL_LINEAR : GL_NEAREST;
		R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex);
		R_TexSetFilter (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex, f, f);
		R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP_ARRAY, 0);
		sh_filter = filter;
	}
	return true;
}

/* A 1x1 depth cube array with the compare on, for DLSHADOW_TMU whenever the
 * frame has no maps (#526).  The world and alias programs declare the
 * samplerCubeArrayShadow whatever the frame holds, and GL validates a
 * sampler against what is bound to its unit at every draw, read or not.
 * Without this the unit held texture 0 -- not a depth format, no compare --
 * on every frame before the first shadow map, so on every frame of
 * r_dynamic 0, r_dlight_occlusion 0 or 1, r_shadow_maxlights 0 or a scene
 * with no dlight yet: one undefined-behaviour report per world and alias
 * draw.  Never sampled: u_dlsparams.x is 0 on such a frame, so the shader
 * takes no lookup.  Its texels are 1.0 all the same, so a gate that ever
 * let a lookup through would read "lit" rather than noise.  GL only: -gpu
 * fills an empty slot with its own shadow placeholder (rg_resource.c). */
static GLuint SH_NoneTexture (void)
{
	/* Six texels, padded for a 4-byte unpack row alignment: every one 1.0
	 * whichever stride the upload reads the layers at. */
	static const unsigned short far_depth[6 * 2] = {
		0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
		0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF
	};

	if (sh_none)
		return sh_none;
	R_GenTextures (1, &sh_none);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP_ARRAY, sh_none);
	R_TexImage3D (GL_TEXTURE_CUBE_MAP_ARRAY, sh_none, 0, GL_DEPTH_COMPONENT16,
			 1, 1, 6, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, far_depth);
	R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_none, GL_TEXTURE_BASE_LEVEL, 0);
	R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_none, GL_TEXTURE_MAX_LEVEL, 0);
	R_TexSetFilter (GL_TEXTURE_CUBE_MAP_ARRAY, sh_none, GL_NEAREST, GL_NEAREST);
	R_TexSetWrap (GL_TEXTURE_CUBE_MAP_ARRAY, sh_none, GL_CLAMP_TO_EDGE);
	R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_none, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
	R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_none, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP_ARRAY, 0);
	return sh_none;
}

/* ------------------------------------------------------------------ */
/* The map's surface table                                             */
/* ------------------------------------------------------------------ */

static void SH_FreeWorldRuns (void)
{
	int	i;

	for (i = 0; i < SHADOW_MAX_MAPS; i++)
	{
		free (sh_world[i].counts);
		free ((void *)sh_world[i].offsets);
	}
	memset (sh_world, 0, sizeof(sh_world));
}

static void SH_FreeSurfaces (void)
{
	SH_FreeWorldRuns ();
	free (sh_sbox);
	free (sh_list);
	free (sh_smask);
	free (sh_counts);
	free ((void *)sh_offsets);
	sh_sbox = NULL;
	sh_list = NULL;
	sh_smask = NULL;
	sh_counts = NULL;
	sh_offsets = NULL;
	sh_model = NULL;
	sh_nsurf = 0;
	sh_runcap = 0;
}

static qboolean SH_ReserveRuns (int used);

static qboolean SH_EnsureSurfaces (void)
{
	qmodel_t	*m = cl.worldmodel;
	int		i, j;

	if (sh_model == m && sh_sbox)
		return true;
	SH_FreeSurfaces ();
	if (!m || m->numsurfaces <= 0)
		return false;

	sh_sbox = (float *) malloc (m->numsurfaces * 6 * sizeof(float));
	sh_list = (int *) malloc (m->numsurfaces * sizeof(int));
	sh_smask = (byte *) malloc (m->numsurfaces);
	sh_counts = (GLsizei *) malloc (m->numsurfaces * sizeof(GLsizei));
	sh_offsets = (const void **) malloc (m->numsurfaces * sizeof(void *));
	if (!sh_sbox || !sh_list || !sh_smask || !sh_counts || !sh_offsets)
	{
		SH_FreeSurfaces ();
		return false;
	}
	for (i = 0; i < m->numsurfaces; i++)
	{
		msurface_t	*s = &m->surfaces[i];
		float		*b = &sh_sbox[i * 6];

		b[0] = b[1] = b[2] = 1e30f;
		b[3] = b[4] = b[5] = -1e30f;
		for (j = 0; j < s->numedges; j++)
		{
			int		e = m->surfedges[s->firstedge + j];
			const float	*v = (e >= 0) ? m->vertexes[m->edges[e].v[0]].position
						      : m->vertexes[m->edges[-e].v[1]].position;
			int		c;
			for (c = 0; c < 3; c++)
			{
				if (v[c] < b[c]) b[c] = v[c];
				if (v[c] > b[3 + c]) b[3 + c] = v[c];
			}
		}
	}
	sh_model = m;
	sh_nsurf = m->numsurfaces;
	sh_runcap = m->numsurfaces;
	return SH_ReserveRuns (0);
}

/* Room for one more map's world runs, six faces of them, after `used`. */
static qboolean SH_ReserveRuns (int used)
{
	GLsizei		*c;
	const void	**o;
	int		cap, need = used + 6 * sh_nsurf;

	if (need <= sh_runcap)
		return true;
	cap = need > 2 * sh_runcap ? need : 2 * sh_runcap;
	c = (GLsizei *) realloc (sh_counts, cap * sizeof(GLsizei));
	if (c)
		sh_counts = c;
	o = (const void **) realloc ((void *)sh_offsets, cap * sizeof(void *));
	if (o)
		sh_offsets = o;
	if (!c || !o)
		return false;
	sh_runcap = cap;
	return true;
}

/* Does the sphere touch the box? */
static qboolean SH_SphereBox (const vec3_t org, float radius, const float *mins, const float *maxs)
{
	float	d2 = 0.0f, d;
	int	c;

	for (c = 0; c < 3; c++)
	{
		if (org[c] < mins[c])		d = mins[c] - org[c];
		else if (org[c] > maxs[c])	d = org[c] - maxs[c];
		else				continue;
		d2 += d * d;
	}
	return d2 <= radius * radius;
}

/* A cube face is reachable if the box extends far enough in that
 * direction to dominate both other axes. The smallest possible maximum
 * absolute coordinate is the distance to the box in the infinity norm.
 * This one threshold works for all six faces: moving from the closest
 * point toward a face can only increase its major coordinate. */
static int SH_FaceMask (const vec3_t org, const float *mins, const float *maxs)
{
	float	pos[3], neg[3], distance = 0.0f;
	int	c;

	for (c = 0; c < 3; c++)
	{
		pos[c] = maxs[c] - org[c];
		neg[c] = org[c] - mins[c];
		if (-pos[c] > distance)
			distance = -pos[c];
		if (-neg[c] > distance)
			distance = -neg[c];
	}

	/* Include ties on cube edges and corners, in GL face order. */
	return ((pos[0] >= distance) << 0) | ((neg[0] >= distance) << 1) |
	       ((pos[1] >= distance) << 2) | ((neg[1] >= distance) << 3) |
	       ((pos[2] >= distance) << 4) | ((neg[2] >= distance) << 5);
}

/* A surface that can cast: in the world VBO and opaque to light. */
static qboolean SH_Caster (const msurface_t *s)
{
	return s->vbo_numtris > 0 &&
	       !(s->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWFENCE | SURF_TRANSLUCENT));
}

static void SH_AddSurface (int idx, int faces)
{
	sh_smask[idx] = (byte)faces;
	sh_list[sh_nlist++] = idx;
}

/* The world surfaces within `radius` of org, on both sides of it: the pass
 * stores a face turned toward the light pushed back and the far side as it is
 * (sshadow_frag).  R_MarkLights' walk; a node's surfaces lie on its plane, so
 * `dist` is also each one's distance from the light. */
static void SH_MarkWorld (mnode_t *node, const vec3_t org, float radius)
{
	while (node->contents >= 0)
	{
		mplane_t	*pl = node->plane;
		float		dist = DotProduct (org, pl->normal) - pl->dist;
		unsigned int	k;

		if (dist > radius)
		{
			node = node->children[0];
			continue;
		}
		if (dist < -radius)
		{
			node = node->children[1];
			continue;
		}
		for (k = 0; k < node->numsurfaces; k++)
		{
			int		idx = (int)node->firstsurface + (int)k, faces;
			msurface_t	*s = &sh_model->surfaces[idx];

			if (!SH_Caster (s))
				continue;
			if (!SH_SphereBox (org, radius, &sh_sbox[idx * 6], &sh_sbox[idx * 6 + 3]))
				continue;
			faces = SH_FaceMask (org, &sh_sbox[idx * 6], &sh_sbox[idx * 6 + 3]);
			if (faces)
				SH_AddSurface (idx, faces);
		}
		SH_MarkWorld (node->children[0], org, radius);
		node = node->children[1];
	}
}

/* R_BuildWorldVBO emits triangles in surface-number order. The BSP walk
 * often preserves that order, so check before doing any sorting. */
static void SH_OrderCasters (void)
{
	int i, shift;

	for (i = 1; i < sh_nlist; i++)
		if (sh_list[i-1] > sh_list[i])
			break;
	if (i >= sh_nlist)
		return;

	if (sh_nlist <= 48)
	{
		for (; i < sh_nlist; i++)
		{
			int key = sh_list[i], j = i;
			while (j && sh_list[j-1] > key)
			{
				sh_list[j] = sh_list[j-1];
				j--;
			}
			sh_list[j] = key;
		}
		return;
	}

	/* Two byte passes for classic maps, four for larger BSPs. Borrow
	 * the unused run counts until SH_BuildRuns starts. An even number
	 * of passes leaves the result in sh_list. */
	for (shift = 0; shift < (sh_nsurf <= 65536 ? 16 : 32); shift += 8)
	{
		int bins[256] = {0}, sum = 0;
		int *src = (shift & 8) ? sh_counts : sh_list;
		int *dst = (shift & 8) ? sh_list : sh_counts;

		for (i = 0; i < sh_nlist; i++)
			bins[(src[i] >> shift) & 255]++;
		for (i = 0; i < 256; i++)
		{
			int count = bins[i];
			bins[i] = sum;
			sum += count;
		}
		for (i = 0; i < sh_nlist; i++)
			dst[bins[(src[i] >> shift) & 255]++] = src[i];
	}
}

/* The surfaces of sorted sh_list[0..sh_nlist) that reach face f -> merged
 * index runs in sh_counts / sh_offsets from `base`; returns the number of
 * runs. */
static int SH_BuildRuns (int base, int f)
{
	int	i, n = base, first = 0, len = 0;

	for (i = 0; i < sh_nlist; i++)
	{
		const msurface_t *s = &sh_model->surfaces[sh_list[i]];
		if (!(sh_smask[sh_list[i]] & (1 << f)))
			continue;
		if (len && s->vbo_firstindex == first + len)
		{
			len += s->vbo_numtris * 3;
			continue;
		}
		if (len)
		{
			sh_counts[n] = len;
			sh_offsets[n] = (const void *)((intptr_t)first * (intptr_t)sizeof(unsigned int));
			n++;
		}
		first = s->vbo_firstindex;
		len = s->vbo_numtris * 3;
	}
	if (!len)
		return 0;
	sh_counts[n] = len;
	sh_offsets[n] = (const void *)((intptr_t)first * (intptr_t)sizeof(unsigned int));
	return n + 1 - base;
}

/* ------------------------------------------------------------------ */
/* Brush entities                                                      */
/* ------------------------------------------------------------------ */

/* An opaque brush entity whose box the sphere touches; the box, in world
 * space, goes to mins / maxs.  A map light (key SH_KEY_MAPLIGHT) takes the
 * shadow only of a brush entity its compiler traced (#1307): Raven's
 * light.exe and jsh2color traced the world model alone, ericw-tools a
 * brush entity only with _shadow 1, so a door, a lift or a mill's sails
 * cast none in the bake.  Drawn anyway, a turning one redrew its lights'
 * maps every frame for a shadow the map never had. */
static qboolean SH_EntityCasts (entity_t *e, const vec3_t org, float radius, int key,
				vec3_t mins, vec3_t maxs)
{
	brush_render_state_t	st;
	qmodel_t		*m = e->model;
	int			c;

	if (!m || m->type != mod_brush || m == cl.worldmodel || m->nummodelsurfaces <= 0)
		return false;
	if (key == SH_KEY_MAPLIGHT && !R_RTLights_BrushCasts (m->name))
		return false;
	if (m->flags & EF_TRANSPARENT)
		return false;
	st = R_BrushEntityRenderState (e, BRUSH_SURFACE_REGULAR, 1.0f);
	if (!st.visible || st.translucent)
		return false;
	if (e->angles[0] || e->angles[1] || e->angles[2])
	{
		for (c = 0; c < 3; c++)
		{
			mins[c] = e->origin[c] - m->radius;
			maxs[c] = e->origin[c] + m->radius;
		}
	}
	else
	{
		VectorAdd (e->origin, m->mins, mins);
		VectorAdd (e->origin, m->maxs, maxs);
	}
	return SH_SphereBox (org, radius, mins, maxs);
}

/* ------------------------------------------------------------------ */
/* Alias models (P6, r_shadow_casters 2)                               */
/* ------------------------------------------------------------------ */

static float SH_MapRadius (float radius);

static unsigned int SH_Fnv (unsigned int h, const void *p, size_t n)
{
	const byte	*b = (const byte *)p;
	size_t		i;

	for (i = 0; i < n; i++)
		h = (h ^ b[i]) * 16777619u;
	return h;
}

static qboolean SH_AliasOn (void)
{
	return r_shadow_casters.integer >= 2 && sh_aprog && r_drawentities.integer;
}

/* An alias entity the view draws opaque, which is what can cast: the tests
 * R_DrawEntitiesOnList and R_CollectAliasInstance make before drawing one --
 * not translucent, inside r_entdist -- minus the frustum cull, since a model
 * behind the camera still shadows what is in front of it.  Never the
 * viewmodel: it is drawn in its own depth range, with FOV compensation, at a
 * place that is not where it would block anything.  (The player's own model is
 * not in cl_visedicts outside chase view, so it casts only there.) */
static qboolean SH_AliasEligible (const entity_t *e)
{
	const qmodel_t	*m = e->model;

	if (!m || m->type != mod_alias || e == &cl.viewent)
		return false;
	/* a Shadows of Chaos menu panel is UI, pinned in front of the eye */
	if (R_IsMenuPanel ((entity_t *)e))
		return false;
	if ((e->drawflags & DRF_TRANSLUCENT) ||
	    (m->flags & (EF_TRANSPARENT | EF_HOLEY | EF_SPECIAL_TRANS)) ||
	    (e->alpha != ENTALPHA_DEFAULT && !ENTALPHA_OPAQUE(e->alpha)))
		return false;
	if (r_entdist.value > 0 && e != &cl_entities[cl.viewentity])
	{
		vec3_t	d;
		VectorSubtract (e->origin, r_origin, d);
		if (DotProduct (d, d) > r_entdist.value * r_entdist.value)
			return false;
	}
	return true;
}

/* Does alias caster a cast into a map of the light (key) at org?  Its sphere
 * reaches the light's, and it is not the light's own model: not the entity
 * the light is keyed to (the torch artifact's light is keyed to the player, a
 * missile's to the missile, a torch flame's to the flame), nor any model whose
 * box holds the light -- an effect's light keyed 0 at its model's origin.  A
 * light inside its own model would shadow its whole radius. */
static qboolean SH_AliasCasts (const shalias_t *a, const vec3_t org, float radius, int key)
{
	vec3_t	d;
	float	r = radius + a->radius;

	if (key > 0 && a->num == key)
		return false;
	if (key == SH_KEY_MAPLIGHT)
		return false;
	if (org[0] >= a->mins[0] && org[0] <= a->maxs[0] &&
	    org[1] >= a->mins[1] && org[1] <= a->maxs[1] &&
	    org[2] >= a->mins[2] && org[2] <= a->maxs[2])
		return false;
	VectorSubtract (a->center, org, d);
	return DotProduct (d, d) <= r * r;
}

/* Posed on first use: R_AliasShadowCaster is the cost, so a model no map
 * reaches is never posed. */
static qboolean SH_AliasPosed (shalias_t *a)
{
	if (!a->posed)
	{
		a->posed = true;
		a->ok = R_AliasShadowCaster (a->ent, &a->c);
		if (a->ok)
		{
			unsigned int h = 2166136261u;
			h = SH_Fnv (h, &a->c.gm, sizeof(a->c.gm));
			/* A pickup turning on the clock would redraw its light's map
			 * every frame for as long as it lies there, and take the budget
			 * from lights that moved; its shadow keeps the angle it was drawn
			 * at until something else redraws the map. */
			if (a->c.spins)
			{
				h = SH_Fnv (h, a->ent->origin, sizeof(vec3_t));
				/* Ignore clock motion, not changes to the entity's scale. */
				if (a->ent->scale != 0 && a->ent->scale != 100)
				{
					int mode = a->ent->drawflags & (SCALE_TYPE_MASKIN | SCALE_ORIGIN_MASKIN);
					h = SH_Fnv (h, &a->ent->scale, sizeof(a->ent->scale));
					h = SH_Fnv (h, &mode, sizeof(mode));
				}
			}
			else
				h = SH_Fnv (h, a->c.model, sizeof(a->c.model));
			h = SH_Fnv (h, &a->c.pose0, sizeof(a->c.pose0));
			h = SH_Fnv (h, &a->c.pose1, sizeof(a->c.pose1));
			h = SH_Fnv (h, &a->c.blend, sizeof(a->c.blend));
			/* The alias vertex shader pushes casters by this bias, so
			 * changing it changes stored depth even for a still pose. */
			h = SH_Fnv (h, &r_shadow_bias.value, sizeof(r_shadow_bias.value));
			a->hash = h;
		}
	}
	return a->ok;
}

/* The box SH_CollectMap culls an alias caster's faces by: its sphere's. */
static void SH_AliasBox (const shalias_t *a, vec3_t lo, vec3_t hi)
{
	int	c;

	for (c = 0; c < 3; c++)
	{
		lo[c] = a->center[c] - a->radius;
		hi[c] = a->center[c] + a->radius;
	}
}

/* This frame's candidates: every eligible alias entity whose sphere comes
 * within reach of one of the `n` lights.  The reach is padded by everything
 * the cache lets a map differ from its light by -- SH_SLOP of movement,
 * SH_RBAND of radius -- so SH_EntityHash about a map's drawn origin and radius
 * sees the same set the collection did. */
static void SH_GatherAlias (const shcand_t *cand, int n)
{
	int	i, j, c;

	sh_nalias = 0;
	sh_alias_full = false;
	if (!SH_AliasOn ())
		return;
	for (i = 0; i < cl_numvisedicts; i++)
	{
		entity_t	*e = cl_visedicts[i];
		shalias_t	*a;
		float		s, extent, r2 = 0.0f;

		if (!SH_AliasEligible (e))
			continue;
		s = (e->scale > 100) ? e->scale / 100.0f : 1.0f;
		for (c = 0; c < 3; c++)
		{
			float m = q_max (fabsf (e->model->mins[c]), fabsf (e->model->maxs[c])) * s;
			r2 += m * m;
		}
		extent = sqrtf (r2);
		for (j = 0; j < n; j++)
		{
			float	org[3], radius, reach;
			int	dl;
			vec3_t	d;

			R_LightCluster_GetLight (cand[j].light, org, &radius, &dl);
			if (dl <= -2)
				continue;	/* a map light takes no model's shadow */
			reach = SH_MapRadius (radius) + SH_RBAND + SH_SLOP + extent + 8.0f;
			VectorSubtract (e->origin, org, d);
			if (DotProduct (d, d) <= reach * reach)
				break;
		}
		if (j == n)
			continue;
		if (sh_nalias >= SH_MAX_ALIAS)
		{
			sh_alias_full = true;
			break;
		}
		a = &sh_alias[sh_nalias++];
		memset (a, 0, sizeof(*a));
		a->ent = e;
		a->num = (e >= cl_entities && e < cl_entities + MAX_EDICTS) ? (int)(e - cl_entities) : -1;
		for (c = 0; c < 3; c++)
		{
			a->mins[c] = e->origin[c] + e->model->mins[c] * s;
			a->maxs[c] = e->origin[c] + e->model->maxs[c] * s;
		}
		VectorCopy (e->origin, a->center);
		/* + the bob R_AliasModelTransform gives a floating model */
		a->radius = extent + 8.0f;
	}
}

/* What a map depends on beyond the world: which brush entities are in range
 * and where they stand, and under r_shadow_casters 2 which alias models and
 * in what pose -- a monster walking or animating in range redraws the map, a
 * barrel standing still does not.
 *
 * One hash per cube face, of the casters SH_CollectMap draws into that face
 * (the same SH_FaceMask of the same box), so a caster that moves redraws only
 * the faces it was in or is in now.  A mill wheel turning in a corner of a
 * light's reach is one face of six, every frame, not the whole map; on sot's
 * mill a 1/x light reaching the whole map (4096 units, 18000 world surfaces)
 * was redrawn about every other frame for its wheels (#1307). */
static void SH_EntityHash (const vec3_t org, float radius, int key, unsigned int h[6])
{
	int		i, k, f, faces;
	vec3_t		mins, maxs;

	for (f = 0; f < 6; f++)
		h[f] = 2166136261u;
	for (i = 0; i < cl_numvisedicts; i++)
	{
		entity_t	*e = cl_visedicts[i];
		unsigned int	w[7];
		float		pitch;

		if (!SH_EntityCasts (e, org, radius, key, mins, maxs))
			continue;
		faces = SH_FaceMask (org, mins, maxs);
		w[0] = (unsigned int)(uintptr_t)e->model;
		pitch = R_EntityDrawPitch (e);
		for (k = 0; k < 3; k++)
		{
			memcpy (&w[1 + k], &e->origin[k], sizeof(float));
			memcpy (&w[4 + k], k == PITCH ? &pitch : &e->angles[k], sizeof(float));
		}
		for (f = 0; f < 6; f++)
			if (faces & (1 << f))
				for (k = 0; k < 7; k++)
					h[f] = (h[f] ^ w[k]) * 16777619u;
	}
	if (key != SH_KEY_MAPLIGHT && SH_AliasOn ())
	{
		for (f = 0; f < 6; f++)
			h[f] = (h[f] ^ 0xa11a5u) * 16777619u;	/* r_shadow_casters 1 -> 2 redraws */
		for (i = 0; i < sh_nalias; i++)
		{
			shalias_t *a = &sh_alias[i];
			if (SH_AliasCasts (a, org, radius, key) && SH_AliasPosed (a))
			{
				SH_AliasBox (a, mins, maxs);
				faces = SH_FaceMask (org, mins, maxs);
				for (f = 0; f < 6; f++)
					if (faces & (1 << f))
						h[f] = (h[f] ^ a->hash) * 16777619u;
			}
		}
	}
}

/* The same unnudged brush transform as the draw, including chase pitch. */
static void SH_EntityMatrix (const entity_t *e, float *out)
{
	GL_MatrixMode (GL_MAT_MODELVIEW);
	GL_PushMatrix ();
	GL_LoadIdentity ();
	R_RotateForEntity (e, 0);
	GL_GetModelview (out);
	GL_PopMatrix ();
}

/* ------------------------------------------------------------------ */
/* Drawing one map                                                     */
/* ------------------------------------------------------------------ */

static void SH_Pass (const r_shadowpass_t *pass)
{
	GLuint		buf;
	GLintptr	ofs;

#ifdef USE_SDL_GPU
	/* The same values, at the same point in the draw stream: every draw
	 * until the next pass reads this copy, as GL's range holds it. */
	if (R_GPU ())
	{
		sh_pass_mirror = *pass;
		RG_UniformBlockFlushed ("ShadowPass");
		return;
	}
#endif
	GL_Upload (GL_UNIFORM_BUFFER, pass, sizeof(*pass), &buf, &ofs);
	GL_BindBufferRange (GL_UNIFORM_BUFFER, UBO_BINDING_SHADOW_PASS, buf, ofs, sizeof(*pass));
}

/* The world's caster runs of a map about org, every face of them, into w:
 * kept from the last time when they were collected about the same place.
 * False if there was no memory for them. */
static qboolean SH_WorldRuns (shworld_t *w, const vec3_t org, float radius)
{
	int	f, n = 0;

	if (w->model == sh_model && VectorCompare (w->org, org) && w->radius == radius)
		return true;
	w->model = NULL;
	sh_nlist = 0;
	SH_MarkWorld (sh_model->nodes, org, radius);
	SH_OrderCasters ();
	for (f = 0; f < 6; f++)
	{
		w->first[f] = n;
		w->count[f] = SH_BuildRuns (n, f);
		n += w->count[f];
	}
	if (n > w->cap)
	{
		GLsizei		*c = (GLsizei *) realloc (w->counts, n * sizeof(GLsizei));
		const void	**o;

		if (c)
			w->counts = c;
		o = (const void **) realloc ((void *)w->offsets, n * sizeof(void *));
		if (o)
			w->offsets = o;
		if (!c || !o)
			return false;
		w->cap = n;
	}
	memcpy (w->counts, sh_counts, n * sizeof(GLsizei));
	memcpy ((void *)w->offsets, sh_offsets, n * sizeof(void *));
	w->model = sh_model;
	VectorCopy (org, w->org);
	w->radius = radius;
	return true;
}

/* Collect map `slot`'s casters for a light at org (keyed `key`), for the faces
 * in `redraw`: the world's runs (SH_WorldRuns), each brush entity's and under
 * r_shadow_casters 2 each alias model's, appended to this frame's lists.
 * False if there was no room; *complete false if a caster in range was left
 * out. */
static qboolean SH_CollectMap (int slot, const vec3_t org, float radius, int key, int redraw,
			       qboolean *complete)
{
	shdraw_t	*d;
	int		i, f;

	if (sh_ndraws >= SHADOW_MAX_MAPS || !SH_WorldRuns (&sh_world[slot], org, radius))
		return false;
	d = &sh_draws[sh_ndraws++];
	d->slot = slot;
	VectorCopy (org, d->org);
	d->radius = radius;
	d->faces = redraw;
	for (f = 0; f < 6; f++)
	{
		d->wfirst[f] = sh_world[slot].first[f];
		d->wcount[f] = (redraw & (1 << f)) ? sh_world[slot].count[f] : 0;
	}

	/* Each entity's: its own surfaces, which are contiguous in the VBO in
	 * model order, merged the same way (a gap is a sky or liquid face, rare
	 * in a brush entity). */
	d->efirst = sh_nents;
	*complete = true;
	for (i = 0; i < cl_numvisedicts; i++)
	{
		entity_t	*e = cl_visedicts[i];
		qmodel_t	*m;
		qboolean	full = false;
		vec3_t		emins, emaxs;
		int		k, first = 0, len = 0, runs = 0, faces;

		if (!SH_EntityCasts (e, org, radius, key, emins, emaxs))
			continue;
		faces = SH_FaceMask (org, emins, emaxs) & redraw;
		if (!faces)
			continue;
		if (sh_nents >= SH_MAX_ENTS)
		{
			*complete = false;
			break;
		}
		m = e->model;
		for (k = 0; k < m->nummodelsurfaces; k++)
		{
			const msurface_t *s = &m->surfaces[m->firstmodelsurface + k];
			if (!SH_Caster (s))
				continue;
			if (len && s->vbo_firstindex == first + len)
			{
				len += s->vbo_numtris * 3;
				continue;
			}
			if (len)
			{
				if (sh_neruns + runs >= SH_ENT_RUNS)
				{
					full = true;
					break;
				}
				sh_ecounts[sh_neruns + runs] = len;
				sh_eoffsets[sh_neruns + runs] = (const void *)((intptr_t)first * (intptr_t)sizeof(unsigned int));
				runs++;
			}
			first = s->vbo_firstindex;
			len = s->vbo_numtris * 3;
		}
		if (full || (len && sh_neruns + runs >= SH_ENT_RUNS))
		{
			*complete = false;
			continue;
		}
		if (!len)
			continue;
		sh_ecounts[sh_neruns + runs] = len;
		sh_eoffsets[sh_neruns + runs] = (const void *)((intptr_t)first * (intptr_t)sizeof(unsigned int));
		runs++;
		sh_ents[sh_nents].first = sh_neruns;
		sh_ents[sh_nents].runs = runs;
		sh_ents[sh_nents].faces = faces;
		SH_EntityMatrix (e, sh_ents[sh_nents].model);
		sh_neruns += runs;
		sh_nents++;
	}
	d->ecount = sh_nents - d->efirst;

	/* The alias models'. */
	d->afirst = sh_nacasts;
	/* Map lights never draw alias models. A full dynamic caster list
	 * cannot make a map light's brush-only shadow incomplete. */
	if (key == SH_KEY_MAPLIGHT)
	{
		d->acount = 0;
		return true;
	}
	if (sh_alias_full)
		*complete = false;
	for (i = 0; i < sh_nalias; i++)
	{
		shalias_t	*a = &sh_alias[i];
		vec3_t		lo, hi;
		int		faces;

		if (!SH_AliasCasts (a, org, radius, key) || !SH_AliasPosed (a))
			continue;
		SH_AliasBox (a, lo, hi);
		faces = SH_FaceMask (org, lo, hi) & redraw;
		if (!faces)
			continue;
		if (sh_nacasts >= SH_MAX_ACASTS)
		{
			*complete = false;
			break;
		}
		sh_acasts[sh_nacasts].alias = i;
		sh_acasts[sh_nacasts].faces = faces;
		sh_nacasts++;
	}
	d->acount = sh_nacasts - d->afirst;
	return true;
}

/* Face f's alias casters of map d, with the alias program, then the world
 * program and VAO back for the next face. */
static void SH_DrawAliasFace (const shdraw_t *d, int f, r_shadowpass_t *pass)
{
	float		t[16];
	int		i, drawn = 0;
	const float	*org = d->org;

	for (i = d->afirst; i < d->afirst + d->acount; i++)
	{
		const shalias_t		*a = &sh_alias[sh_acasts[i].alias];
		const r_aliascaster_t	*c = &a->c;

		if (!(sh_acasts[i].faces & (1 << f)))
			continue;
		if (!drawn++)
		{
			R_UseProgram (sh_aprog);
			R_SetCull (true);	/* alias models keep the far-side-only pass */
		}
		Mat4_Identity (t);
		Mat4_ApplyTranslation (t, -org[0], -org[1], -org[2]);
		Mat4_Multiply (t, c->model, pass->model);
		pass->light[1] = SH_ALIAS_PUSH;
		pass->light[2] = r_shadow_bias.value * 2.0f / (float)sh_res;
		pass->light[3] = c->blend;
		pass->pose[0] = c->pose0;
		pass->pose[1] = c->pose1;
		pass->pose[2] = c->format;
		SH_Pass (pass);
		if (c->format == PV_IQM)
			GL_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 4, c->gm->ssbo_bones);
		else if (c->format == PV_MD3)
			GL_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 3, c->gm->ssbo_pose_md3);
		else
			GL_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 1, c->gm->ssbo_pose);
		R_BindVertexArray (c->gm->vao);
		R_DrawElements (GL_TRIANGLES, c->gm->num_indices, GL_UNSIGNED_SHORT, NULL);
		sh_frame_acasts++;
	}
	pass->light[1] = pass->light[2] = pass->light[3] = 0.0f;
	pass->pose[0] = pass->pose[1] = pass->pose[2] = 0;
	if (drawn)
	{
		R_UseProgram (sh_prog);
		R_BindVertexArray (world_vao);
		R_SetCull (false);
	}
}

/* Draw one collected map: its faces to redraw, the world's runs then each
 * entity's. */
static void SH_DrawMap (const shdraw_t *d)
{
	r_shadowpass_t	pass;
	float		one = 1.0f, t[16];
	int		slot = d->slot, i, f;
	const float	*org = d->org;

	memset (&pass, 0, sizeof(pass));
	pass.light[0] = 1.0f / d->radius;
	for (f = 0; f < 6; f++)
	{
		if (!(d->faces & (1 << f)))
			continue;	/* its casters are as it was drawn with */
		sh_frame_faces++;
		R_BindFramebuffer (GL_FRAMEBUFFER, sh_fbos[slot * 6 + f]);
		R_ClearBufferfv (GL_DEPTH, 0, &one);
		memcpy (pass.vp, sh_facevp[f], sizeof(pass.vp));
		if (d->wcount[f] > 0)
		{
			Mat4_Identity (pass.model);
			Mat4_ApplyTranslation (pass.model, -org[0], -org[1], -org[2]);
			SH_Pass (&pass);
			R_MultiDrawElements (GL_TRIANGLES, &sh_world[slot].counts[d->wfirst[f]], GL_UNSIGNED_INT,
					     &sh_world[slot].offsets[d->wfirst[f]], d->wcount[f]);
		}
		for (i = d->efirst; i < d->efirst + d->ecount; i++)
		{
			if (!(sh_ents[i].faces & (1 << f)))
				continue;
			Mat4_Identity (t);
			Mat4_ApplyTranslation (t, -org[0], -org[1], -org[2]);
			Mat4_Multiply (t, sh_ents[i].model, pass.model);
			SH_Pass (&pass);
			R_MultiDrawElements (GL_TRIANGLES, &sh_ecounts[sh_ents[i].first], GL_UNSIGNED_INT,
					     &sh_eoffsets[sh_ents[i].first], sh_ents[i].runs);
		}
		if (d->acount > 0)
			SH_DrawAliasFace (d, f, &pass);
	}
}

/* ------------------------------------------------------------------ */
/* Per frame                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	GLuint		fbo;
	GLint		vp[4], scissor_box[4];
	qboolean	scissor, depth_test, depth_mask, cull, stencil, poly;
	GLenum		depth_func, cull_face;
	double		znear, zfar;
	float		poly_factor, poly_units;
} shstate_t;

static void SH_SaveState (shstate_t *s)
{
	s->fbo = R_FramebufferBinding (GL_FRAMEBUFFER_BINDING);
	R_GetViewport (s->vp);
	s->scissor = R_GetScissor (s->scissor_box);
	s->depth_test = R_GetDepthTest ();
	s->depth_mask = R_GetDepthMask ();
	s->depth_func = R_GetDepthFunc ();
	R_GetDepthRange (&s->znear, &s->zfar);
	s->cull = R_GetCull ();
	s->cull_face = R_GetCullFace ();
	s->stencil = R_GetStencilTest ();
	s->poly = R_GetPolygonOffsetFill (&s->poly_factor, &s->poly_units);
}

static void SH_RestoreState (const shstate_t *s)
{
	R_BindVertexArray (0);
	R_UseProgram (0);
	R_BindFramebuffer (GL_FRAMEBUFFER, s->fbo);
	R_SetViewport (s->vp[0], s->vp[1], s->vp[2], s->vp[3]);
	/* The passes only disable the test and never move the box, so
	 * re-setting the saved box puts back exactly what was there. */
	if (s->scissor)
		GL_SetScissor (s->scissor_box[0], s->scissor_box[1],
			       s->scissor_box[2], s->scissor_box[3]);
	R_SetDepthTest (s->depth_test);
	R_SetDepthMask (s->depth_mask);
	if (s->depth_func != RP_ENUM_UNKNOWN)
		R_SetDepthFunc (s->depth_func);
	R_SetDepthRange (s->znear, s->zfar);
	R_SetCull (s->cull);
	if (s->cull_face != RP_ENUM_UNKNOWN)
		R_SetCullFace (s->cull_face);
	R_SetStencilTest (s->stencil);
	R_SetPolygonOffsetFill (s->poly, s->poly_factor, s->poly_units);
}

static void SH_PassState (void)
{
	R_SetViewport (0, 0, sh_res, sh_res);
	GL_ResetScissor ();
	R_SetDepthTest (true);
	R_SetDepthMask (true);
	R_SetDepthFunc (GL_LESS);
	R_SetDepthRange (0.0, 1.0);
	R_SetCullFace (SH_CULL_FACE);	/* the alias casters' (SH_DrawAliasFace) */
	R_SetCull (false);		/* the world's and the brush entities': both sides */
	R_SetStencilTest (false);
	R_SetPolygonOffsetFill (false, 0.0f, 0.0f);
	R_UseProgram (sh_prog);
	R_BindVertexArray (world_vao);
}

static int SH_CompareScore (const void *a, const void *b)
{
	const shcand_t *x = a, *y = b;

	/* Adding a large visibility bonus to the float score used to round
	 * distinct radius/distance ratios to the same priority. */
	if (x->visible != y->visible)
		return y->visible - x->visible;
	if (x->score != y->score)
		return x->score > y->score ? -1 : 1;
	return x->light - y->light;
}

static int SH_CompareLight (const void *a, const void *b)
{
	int la = ((const shcand_t *)a)->light, lb = ((const shcand_t *)b)->light;
	return (la > lb) - (la < lb);
}

static float SH_MapRadius (float radius)
{
	return (ceilf (radius / SH_RSTEP) + 1.0f) * SH_RSTEP;
}

/* The cache key of a light by its GetLight name: a dynamic light's slot key,
 * or SH_KEY_MAPLIGHT. */
static int SH_Key (int dlight)
{
	return dlight >= 0 ? cl_dlights[dlight].key : SH_KEY_MAPLIGHT;
}

/* Maps for the map's lights this frame: r_rtworld shading with shadows on. */
static int SH_MapLightMaps (void)
{
	int	n = r_rtworld_shadows.integer ? r_rtworld_shadow_maps.integer : 0;

	if (n <= 0 || !R_RTLights_Shading ())
		return 0;
	return n;
}

/* Which faces of slot s, assigned to cand's light, are not a map of it as it
 * is now: every face once the light has moved or outgrown it, else the faces
 * whose casters moved (hash, SH_EntityHash about the slot's origin). */
static int SH_Stale (const shslot_t *s, const float *org, float radius, const unsigned int hash[6])
{
	vec3_t	d;
	int	f, faces = 0;

	VectorSubtract (org, s->origin, d);
	if (!(DotProduct (d, d) <= SH_SLOP * SH_SLOP &&
	      radius <= s->radius && radius > s->radius - SH_RBAND))
		return SH_ALL_FACES;
	for (f = 0; f < 6; f++)
		if (hash[f] != s->enthash[f])
			faces |= 1 << f;
	return faces;
}

/* Fills sh_block for this frame, and collects the maps to (re)draw within the
 * budget into sh_draws for R_Shadow_Draw. */
static void SH_Select (void)
{
	static shcand_t	cand[MAX_DLIGHTS];
	qboolean	nocache, complete;
	int		n = 0, nl, i, s, take, budget, rtbudget;
	int		rtmaps = SH_MapLightMaps (), ndl, nrt;

	sh_ndraws = sh_nents = sh_neruns = sh_nacasts = 0;
	sh_nalias = 0;
	nl = R_LightCluster_NumLights ();
	for (i = 0; i < nl; i++)
	{
		float		org[3], radius, d, score, fade = 1.0f;
		int		dlight, p;
		mleaf_t		*leaf;
		vec3_t		v;

		if (!R_LightCluster_GetLight (i, org, &radius, &dlight) || dlight == -1)
			continue;
		if (dlight <= -2 && !rtmaps)
			continue;
		if (dlight >= 0 && r_shadow_maxlights.integer <= 0)
			continue;
		if (dlight <= -2)
		{
			const rtlight_t *l = R_RTLights_Get (-2 - dlight);
			if (l->flags & RTL_NOSHADOW)
				continue;
			fade = l->viewfade;
		}
		leaf = Mod_PointInLeaf (org, cl.worldmodel);
		if (leaf->contents == CONTENTS_SOLID || leaf->contents == CONTENTS_SKY)
			continue;
		VectorSubtract (org, r_refdef.vieworg, v);
		d = sqrtf (DotProduct (v, v));
		score = radius * fade / (d > 16.0f ? d : 16.0f);
		for (p = 0; p < 4; p++)
			if (DotProduct (org, frustum[p].normal) - frustum[p].dist < -radius)
				break;
		cand[n].visible = (p == 4);
		cand[n].light = i;
		cand[n].dlight = dlight;
		cand[n].score = score;
		cand[n].slot = -1;
		n++;
	}
	if (n == 0)
		return;
	qsort (cand, n, sizeof(cand[0]), SH_CompareScore);
	/* Best first, up to r_shadow_maxlights dynamic lights and rtmaps map
	 * lights, which sh_maps holds both of (SH_EnsureTexture). */
	for (i = take = ndl = nrt = 0; i < n && take < sh_maps; i++)
	{
		if (cand[i].dlight >= 0 ? ndl >= r_shadow_maxlights.integer : nrt >= rtmaps)
			continue;
		if (cand[i].dlight >= 0)
			ndl++;
		else
			nrt++;
		cand[take++] = cand[i];
	}

	/* First every chosen light finds the slot already drawn for it, so a
	 * redraw below can never take a slot a light kept this frame. */
	for (i = 0; i < take; i++)
	{
		int key = SH_Key (cand[i].dlight);
		for (s = 0; s < sh_maps; s++)
		{
			if (sh_slots[s].valid && sh_slots[s].dlight == cand[i].dlight &&
			    sh_slots[s].key == key && sh_slots[s].frame != r_framecount)
			{
				cand[i].slot = s;
				sh_slots[s].frame = r_framecount;
				break;
			}
		}
	}

	if (ndl)
		SH_GatherAlias (cand, take);

	nocache = !r_shadow_cache.integer;
	budget = r_shadow_updates.integer > 0 ? r_shadow_updates.integer : MAX_DLIGHTS;
	rtbudget = r_rtworld_shadow_updates.integer > 0 ? r_rtworld_shadow_updates.integer : MAX_DLIGHTS;
	for (i = 0; i < take; i++)
	{
		float		org[3], radius, mapr;
		int		dlight, redraw = SH_ALL_FACES, f;
		unsigned int	hash[6];
		shslot_t	*sl;
		int		*left = cand[i].dlight >= 0 ? &budget : &rtbudget;
		int		key = SH_Key (cand[i].dlight);

		R_LightCluster_GetLight (cand[i].light, org, &radius, &dlight);
		mapr = SH_MapRadius (radius);
		if (cand[i].slot >= 0)
		{
			vec3_t	moved;

			sl = &sh_slots[cand[i].slot];
			SH_EntityHash (sl->origin, sl->radius, sl->key, hash);
			if (!nocache)
			{
				redraw = SH_Stale (sl, org, radius, hash);
				if (!redraw)
					continue;
			}
			VectorSubtract (org, sl->origin, moved);
			if (*left <= 0 && DotProduct (moved, moved) > SH_STALE * SH_STALE)
				cand[i].slot = -1;	/* too far from where it was drawn */
			/* Only some faces when the light is exactly where and as
			 * large as the map was drawn (a map light always is): the
			 * redrawn faces must be of the same map as the kept ones. */
			else if (!VectorCompare (org, sl->origin) || mapr != sl->radius)
				redraw = SH_ALL_FACES;
		}
		if (*left <= 0)
			continue;	/* a nearby stale map if it has one, none if not */
		if (cand[i].slot < 0)
		{
			int best = -1;

			redraw = SH_ALL_FACES;
			for (s = 0; s < sh_maps; s++)
			{
				if (sh_slots[s].frame == r_framecount && sh_slots[s].valid)
					continue;
				if (best < 0 || !sh_slots[s].valid ||
				    (sh_slots[best].valid && sh_slots[s].frame < sh_slots[best].frame))
					best = s;
				if (!sh_slots[s].valid)
					break;
			}
			if (best < 0)
				continue;
			cand[i].slot = best;
		}
		sl = &sh_slots[cand[i].slot];
		SH_EntityHash (org, mapr, key, hash);
		if (!SH_CollectMap (cand[i].slot, org, mapr, key, redraw, &complete))
		{
			cand[i].slot = -1;	/* out of list memory: unshadowed this frame */
			sl->valid = false;
			continue;
		}
		sl->valid = true;
		sl->acasts = sh_draws[sh_ndraws - 1].acount;
		sl->dlight = cand[i].dlight;
		sl->key = key;
		VectorCopy (org, sl->origin);
		sl->radius = mapr;
		/* A face that left a caster out (the per-frame caster caps) must
		 * not pass for complete: a hash no frame computes redraws it.  A
		 * face not redrawn keeps the hash it was drawn with. */
		for (f = 0; f < 6; f++)
			if (redraw & (1 << f))
				sl->enthash[f] = complete ? hash[f] : ~hash[f];
		sl->frame = r_framecount;
		sl->drawn = redraw;
		sl->drawnframe = r_framecount;
		(*left)--;
		sh_frame_updates++;
	}

	/* The block: mapped lights in ascending light index, which is the order
	 * the shader counts them in. */
	qsort (cand, take, sizeof(cand[0]), SH_CompareLight);
	for (i = 0, s = 0; i < take; i++)
	{
		int		l = cand[i].light, layer = cand[i].slot;
		shslot_t	*sl;

		if (layer < 0)
			continue;
		sl = &sh_slots[layer];
		if (!sl->valid)
			continue;
		sh_block.mask[l >> 5] |= (int)(1u << (l & 31));
		sh_block.layers[s >> 2] |= (int)((unsigned int)layer << (8 * (s & 3)));
		sh_block.origin[layer][0] = sl->origin[0];
		sh_block.origin[layer][1] = sl->origin[1];
		sh_block.origin[layer][2] = sl->origin[2];
		sh_block.origin[layer][3] = 1.0f / sl->radius;
		s++;
	}
	sh_frame_maps = s;
	if (s > 0)
	{
		sh_block.params[0] = 1.0f;
		sh_block.params[1] = SH_BIAS;
		sh_block.params[2] = r_shadow_bias.value * 2.0f / (float)sh_res;
		sh_block.params[3] = SH_NORMAL_OFFSET * r_shadow_bias.value * 2.0f / (float)sh_res;
	}
}

/* ------------------------------------------------------------------ */
/* The sun: cascaded shadow maps (#158 slice 4, #198)                  */
/* ------------------------------------------------------------------ */

/* light.exe gave a luxel the sun only when the ray toward it reached a sky
 * face.  Here a depth map drawn along the sun's direction holds the nearest
 * world face that is not sky (SH_Caster): a receiver behind one is in
 * shadow, and the sky brushes, drawn by nothing, let the sun through.  The
 * compiler cast no brush entity's shadow and no model's (ericw-tools wants
 * _shadow 1 for a brush entity), so neither do the cascades -- which also
 * makes them static: a cascade is redrawn only when the view moves it.
 *
 * THE DEPTH is sshadow_frag's: the length of the pass's light-relative
 * position.  SUN_Cascade squeezes that position's two lateral axes by
 * SUN_SQUEEZE and the projection stretches them back, so the length is the
 * planar depth along the sun to within SUN_SQUEEZE^2 * r^2 / (2 * SUN_Z0)
 * units (r the cascade's half-width) -- under 0.01 for any cascade a map can
 * have -- and the same program, the same pass state and the same
 * light-facing push (2 x the depth slope) serve the cube maps and the sun. */
#define SUN_SQUEEZE	(1.0f / 8192.0f)
#define SUN_Z0		1024.0f		/* the depth of the nearest caster, in units */
#define SUN_LAMBDA	0.9f		/* PSSM: log splits 9/10, uniform 1/10 */
#define SUN_NEAR	8.0f
#define SUN_BIAS_UNITS	1.0f
#define SUN_NORMAL_TEXELS	1.5f

/* The sun's lateral axes: u = a x L, v = u x L, so u x v = -L, the cube
 * faces' handedness -- a face turned toward the sun rasterizes back-facing
 * and is the one sshadow_frag pushes back. */
static void SUN_Basis (const float L[3], float u[3], float v[3])
{
	float	a[3] = {0.0f, 0.0f, 1.0f}, len;
	int	i;

	if (fabsf (L[2]) > 0.99f)
	{
		a[0] = 1.0f;
		a[2] = 0.0f;
	}
	u[0] = a[1] * L[2] - a[2] * L[1];
	u[1] = a[2] * L[0] - a[0] * L[2];
	u[2] = a[0] * L[1] - a[1] * L[0];
	len = sqrtf (u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
	for (i = 0; i < 3; i++)
		u[i] /= len;
	v[0] = u[1] * L[2] - u[2] * L[1];
	v[1] = u[2] * L[0] - u[0] * L[2];
	v[2] = u[0] * L[1] - u[1] * L[0];
}

/* One cascade's matrices.  L the way the sun's light travels (unit); the
 * eye, tx / ty the tangents of the view's half-angles, f the view depth the
 * cascade reaches; the world's extent along L, dmin..dmax; res texels a
 * side.  Out:
 *   model  world -> the pass's light-relative position (ShadowPass model)
 *   vp     that -> clip (ShadowPass vp); kz = ShadowPass light.x
 *   tex    world -> (s, t, depth) the receiver compares (DlShadow sunvp)
 *   key    what the cascade was drawn for: equal keys draw equal maps
 * and returns a texel's width in world units.  The cascade holds the sphere
 * round the EYE that every point of the view to depth f lies in, so turning
 * never moves it -- no redraw and no shimmer on a turn -- its radius rounded
 * up to 16 units, in a square a quarter wider whose centre snaps to whole
 * steps of an eighth of it in texels: the map does not swim, and moves only
 * when the eye has moved that far. */
static float SUN_Cascade (const float L[3], const float eye[3], float tx, float ty, float f,
			  float dmin, float dmax, int res,
			  float model[16], float vp[16], float tex[16], float *kz, float key[4])
{
	float	u[3], v[3], r, R, texel, step, cu, cv, z;
	int	i;

	SUN_Basis (L, u, v);
	r = ceilf (f * sqrtf (1.0f + tx * tx + ty * ty) / 16.0f) * 16.0f;
	R = r * 1.25f;
	texel = 2.0f * R / (float)res;
	step = texel * floorf (R / 8.0f / texel);
	if (step < texel)
		step = texel;
	cu = floorf ((eye[0] * u[0] + eye[1] * u[1] + eye[2] * u[2]) / step + 0.5f) * step;
	cv = floorf ((eye[0] * v[0] + eye[1] * v[1] + eye[2] * v[2]) / step + 0.5f) * step;
	z = SUN_Z0 + (dmax - dmin) + 16.0f;
	*kz = 1.0f / z;

	/* column-major: m[col * 4 + row] */
	memset (model, 0, 16 * sizeof(float));
	memset (vp, 0, 16 * sizeof(float));
	memset (tex, 0, 16 * sizeof(float));
	for (i = 0; i < 3; i++)
	{
		model[i * 4 + 0] = SUN_SQUEEZE * u[i];
		model[i * 4 + 1] = SUN_SQUEEZE * v[i];
		model[i * 4 + 2] = L[i];
		tex[i * 4 + 0] = u[i] / (2.0f * R);
		tex[i * 4 + 1] = v[i] / (2.0f * R);
		tex[i * 4 + 2] = L[i] * *kz;
	}
	model[12] = -SUN_SQUEEZE * cu;
	model[13] = -SUN_SQUEEZE * cv;
	model[14] = SUN_Z0 - dmin;
	model[15] = 1.0f;
	vp[0] = 1.0f / (SUN_SQUEEZE * R);
	vp[5] = 1.0f / (SUN_SQUEEZE * R);
	vp[10] = *kz;
	vp[15] = 1.0f;
	tex[12] = 0.5f - cu / (2.0f * R);
	tex[13] = 0.5f - cv / (2.0f * R);
	tex[14] = (SUN_Z0 - dmin) * *kz;
	tex[15] = 1.0f;
	key[0] = cu;
	key[1] = cv;
	key[2] = R;
	key[3] = dmin;
	return texel;
}

/* Beyond the world diagonal a larger projection only wastes shadow
 * resolution and can overflow the cascade radius calculation. */
static float SUN_Distance (float requested, float diagonal)
{
	if (IS_NAN (requested) || requested <= 0.0f || requested > diagonal)
		requested = diagonal;
	return requested < SUN_NEAR * 4.0f ? SUN_NEAR * 4.0f : requested;
}

/* The far view depth of cascade i of n, from SUN_NEAR to far. */
static float SUN_Split (int i, int n, float farz)
{
	float	t = (float)(i + 1) / (float)n;
	float	lg = SUN_NEAR * powf (farz / SUN_NEAR, t);
	float	un = SUN_NEAR + (farz - SUN_NEAR) * t;

	return SUN_LAMBDA * lg + (1.0f - SUN_LAMBDA) * un;
}

typedef struct {
	qboolean	valid;
	float		key[4], L[3];
	int		res;
	float		model[16], vp[16], kz;
} suncascade_t;

static GLuint		sun_tex, sun_none;
static GLuint		sun_fbos[SUN_MAX_CASCADES];
static int		sun_res, sun_n;			/* the texture as allocated */
static suncascade_t	sun_c[SUN_MAX_CASCADES];
static int		sun_draw;			/* cascades to (re)draw this frame, a mask */
static qboolean		sun_on;				/* a sun shades this frame */
static int		*sun_list;			/* the world's casters, by first index */
static float		*sun_uv;			/* each one's u / v extent: 4 a caster */
static float		sun_uvL[3];			/* the direction sun_uv was taken along */
static int		sun_nlist;
static GLsizei		*sun_counts;			/* SUN_BuildRuns' output */
static const void	**sun_offsets;
static qmodel_t		*sun_model;
static int		sun_frame_draws;		/* r_shadowinfo */
static GLuint		sun_skyvao, sun_skyvbo, sun_skyibo;	/* the world's sky faces, triangles */
static int		sun_nskyverts;

static void SUN_FreeSky (void)
{
	if (sun_skyvao)
		R_DeleteVertexArrays (1, &sun_skyvao);
	if (sun_skyvbo)
	{
		GL_ForgetBuffer (sun_skyvbo);
		R_DeleteBuffers (1, &sun_skyvbo);
	}
	if (sun_skyibo)
	{
		GL_ForgetBuffer (sun_skyibo);
		R_DeleteBuffers (1, &sun_skyibo);
	}
	sun_skyvao = sun_skyvbo = sun_skyibo = 0;
	sun_nskyverts = 0;
}

/* The world's sky faces as a triangle list in their own buffer: the world
 * VBO leaves sky out.  They are where light.exe's sun rays could end.
 * Indexed, 0..n-1, because SDL_GPU's array draw is bufferless only. */
static void SUN_BuildSky (const qmodel_t *m)
{
	float		*v, *o;
	unsigned int	*idx;
	int		i, j, k, n = 0;

	for (i = 0; i < m->nummodelsurfaces; i++)
	{
		const msurface_t *s = &m->surfaces[m->firstmodelsurface + i];
		if ((s->flags & SURF_DRAWSKY) && s->numedges >= 3)
			n += (s->numedges - 2) * 3;
	}
	if (!n)
		return;
	v = o = (float *) malloc (n * 3 * sizeof(float));
	idx = (unsigned int *) malloc (n * sizeof(unsigned int));
	if (!v || !idx)
	{
		free (v);
		free (idx);
		return;
	}
	for (i = 0; i < n; i++)
		idx[i] = (unsigned int)i;
	for (i = 0; i < m->nummodelsurfaces; i++)
	{
		const msurface_t *s = &m->surfaces[m->firstmodelsurface + i];
		const float	*p[3];

		if (!(s->flags & SURF_DRAWSKY) || s->numedges < 3)
			continue;
		for (j = 0; j < s->numedges; j++)
		{
			int e = m->surfedges[s->firstedge + j];
			const float *pos = (e >= 0) ? m->vertexes[m->edges[e].v[0]].position
						    : m->vertexes[m->edges[-e].v[1]].position;
			if (j == 0)
				p[0] = pos;
			else if (j == 1)
				p[1] = pos;
			else
			{
				p[2] = pos;
				for (k = 0; k < 3; k++, o += 3)
					memcpy (o, p[k], 3 * sizeof(float));
				p[1] = pos;
			}
		}
	}
	R_GenVertexArrays (1, &sun_skyvao);
	R_BindVertexArray (sun_skyvao);
	R_GenBuffers (1, &sun_skyvbo);
	GL_BindBuffer (GL_ARRAY_BUFFER, sun_skyvbo);
	R_BufferData (GL_ARRAY_BUFFER, n * 3 * sizeof(float), v, GL_STATIC_DRAW);
	R_EnableVertexAttribArray (0);
	R_VertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), NULL);
	R_GenBuffers (1, &sun_skyibo);
	GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, sun_skyibo);
	R_BufferData (GL_ELEMENT_ARRAY_BUFFER, n * sizeof(unsigned int), idx, GL_STATIC_DRAW);
	R_BindVertexArray (0);
	GL_BindBuffer (GL_ARRAY_BUFFER, 0);
	free (v);
	free (idx);
	sun_nskyverts = n;
}

static void SUN_FreeRuns (void)
{
	SUN_FreeSky ();
	free (sun_list);
	free (sun_uv);
	free (sun_counts);
	free ((void *)sun_offsets);
	sun_list = NULL;
	sun_uv = NULL;
	sun_counts = NULL;
	sun_offsets = NULL;
	sun_nlist = 0;
	sun_model = NULL;
}

/* The world's casters (SH_Caster), in index order so neighbours merge. */
static qboolean SUN_EnsureList (void)
{
	qmodel_t	*m = cl.worldmodel;
	int		i, k;

	if (sun_model == m && sun_list)
		return true;
	SUN_FreeRuns ();
	sun_list = (int *) malloc (m->numsurfaces * sizeof(int));
	sun_uv = (float *) malloc (m->numsurfaces * 4 * sizeof(float));
	sun_counts = (GLsizei *) malloc (m->numsurfaces * sizeof(GLsizei));
	sun_offsets = (const void **) malloc (m->numsurfaces * sizeof(void *));
	if (!sun_list || !sun_uv || !sun_counts || !sun_offsets)
	{
		SUN_FreeRuns ();
		return false;
	}
	for (i = 0; i < m->nummodelsurfaces; i++)
	{
		k = m->firstmodelsurface + i;
		if (SH_Caster (&m->surfaces[k]))
			sun_list[sun_nlist++] = k;
	}
	/* Already in R_BuildWorldVBO order: no BSP walk here. */
	sun_uvL[0] = sun_uvL[1] = sun_uvL[2] = 0.0f;
	SUN_BuildSky (m);
	sun_model = m;
	return true;
}

/* Each caster's extent across the sun's axes, from its box: once per
 * direction (a map's sun does not move; r_rtsun may). */
static void SUN_ProjectList (const float L[3])
{
	float	axis[2][3];
	int	i, j, k;

	if (!memcmp (sun_uvL, L, sizeof(sun_uvL)))
		return;
	SUN_Basis (L, axis[0], axis[1]);
	for (k = 0; k < 2; k++)
	{
		const float *d = axis[k];
		int lo[3], hi[3];

		/* Each component's sign selects the box corner that
		 * minimizes the dot product. The opposite corner maximizes it. */
		for (j = 0; j < 3; j++)
		{
			lo[j] = j + (d[j] < 0 ? 3 : 0);
			hi[j] = j + (d[j] < 0 ? 0 : 3);
		}
		for (i = 0; i < sun_nlist; i++)
		{
			const float *b = &sh_sbox[sun_list[i] * 6];
			float *o = &sun_uv[i * 4 + k * 2];
			o[0] = b[lo[0]]*d[0] + b[lo[1]]*d[1] + b[lo[2]]*d[2];
			o[1] = b[hi[0]]*d[0] + b[hi[1]]*d[1] + b[hi[2]]*d[2];
		}
	}
	memcpy (sun_uvL, L, sizeof(sun_uvL));
}

/* The casters whose extent meets the square of half-width R round (cu, cv)
 * -- a caster outside it can shadow nothing in it, the rays being parallel
 * -- as merged index runs; returns how many. */
static int SUN_BuildRuns (float cu, float cv, float R)
{
	int	i, n = 0, first = 0, len = 0;

	for (i = 0; i < sun_nlist; i++)
	{
		const float		*o = &sun_uv[i * 4];
		const msurface_t	*s;

		if (o[1] < cu - R || o[0] > cu + R || o[3] < cv - R || o[2] > cv + R)
			continue;
		s = &sun_model->surfaces[sun_list[i]];
		if (len && s->vbo_firstindex == first + len)
		{
			len += s->vbo_numtris * 3;
			continue;
		}
		if (len)
		{
			sun_counts[n] = len;
			sun_offsets[n++] = (const void *)((intptr_t)first * (intptr_t)sizeof(unsigned int));
		}
		first = s->vbo_firstindex;
		len = s->vbo_numtris * 3;
	}
	if (len)
	{
		sun_counts[n] = len;
		sun_offsets[n++] = (const void *)((intptr_t)first * (intptr_t)sizeof(unsigned int));
	}
	return n;
}

static void SUN_FreeTexture (void)
{
	if (sun_n > 0 && sun_fbos[0])
		R_DeleteFramebuffers (sun_n, sun_fbos);
	memset (sun_fbos, 0, sizeof(sun_fbos));
	if (sun_tex)
		R_DeleteTextures (1, &sun_tex);
	sun_tex = 0;
	sun_res = sun_n = 0;
	memset (sun_c, 0, sizeof(sun_c));
}

/* A depth 2D array set up for a sampler2DArrayShadow. */
static void SUN_TexParams (GLuint t, GLint filter)
{
	R_TexParameteri (GL_TEXTURE_2D_ARRAY, t, GL_TEXTURE_BASE_LEVEL, 0);
	R_TexParameteri (GL_TEXTURE_2D_ARRAY, t, GL_TEXTURE_MAX_LEVEL, 0);
	R_TexSetFilter (GL_TEXTURE_2D_ARRAY, t, filter, filter);
	R_TexSetWrap (GL_TEXTURE_2D_ARRAY, t, GL_CLAMP_TO_EDGE);
	R_TexParameteri (GL_TEXTURE_2D_ARRAY, t, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
	R_TexParameteri (GL_TEXTURE_2D_ARRAY, t, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
}

static qboolean SUN_EnsureTexture (int n, int res)
{
	GLuint	prevfbo;
	GLenum	status = GL_FRAMEBUFFER_COMPLETE, none = GL_NONE;
	GLint	maxsize = 0;
	int	i;

	maxsize = R_MaxCubeMapSize ();	/* no larger than a 2D one, and -gpu answers it */
	if (maxsize > 0 && res > maxsize)
		res = maxsize;
	if (sun_tex && (res != sun_res || n != sun_n))
		SUN_FreeTexture ();
	if (sun_tex)
		return true;
	R_GenTextures (1, &sun_tex);
	R_BindTextureForEdit (GL_TEXTURE_2D_ARRAY, sun_tex);
	R_TexImage3D (GL_TEXTURE_2D_ARRAY, sun_tex, 0, GL_DEPTH_COMPONENT16,
		      res, res, n, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, NULL);
	SUN_TexParams (sun_tex, GL_LINEAR);
	R_BindTextureForEdit (GL_TEXTURE_2D_ARRAY, 0);
	sun_res = res;
	sun_n = n;

	prevfbo = R_FramebufferBinding (GL_FRAMEBUFFER_BINDING);
	R_GenFramebuffers (n, sun_fbos);
	for (i = 0; i < n && status == GL_FRAMEBUFFER_COMPLETE; i++)
	{
		R_BindFramebuffer (GL_FRAMEBUFFER, sun_fbos[i]);
		R_DrawBuffers (1, &none);
		R_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, sun_tex, 0, i);
		status = R_CheckFramebufferStatus (GL_FRAMEBUFFER);
	}
	R_BindFramebuffer (GL_FRAMEBUFFER, prevfbo);
	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		Con_Printf ("Sun shadows: disabled, the %dx%d depth array is not renderable here (0x%x)\n",
			    res, res, (unsigned int)status);
		SUN_FreeTexture ();
		return false;
	}
	if (developer.integer >= 2)
		Con_SafePrintf ("Sun shadows: %d cascades of %dx%d\n", n, res, res);
	return true;
}

/* A 1x1 one-layer depth array at 1.0, for SUNSHADOW_TMU on a frame with no
 * sun: GL validates every sampler at every draw (#526).  GL only, as
 * SH_NoneTexture: -gpu takes no depth upload, and fills the empty slot with
 * its own 2D-array shadow placeholder (rg_resource.c). */
static GLuint SUN_NoneTexture (void)
{
	static const unsigned short far_depth[2] = { 0xFFFF, 0xFFFF };

	if (sun_none)
		return sun_none;
	R_GenTextures (1, &sun_none);
	R_BindTextureForEdit (GL_TEXTURE_2D_ARRAY, sun_none);
	R_TexImage3D (GL_TEXTURE_2D_ARRAY, sun_none, 0, GL_DEPTH_COMPONENT16,
		      1, 1, 1, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, far_depth);
	SUN_TexParams (sun_none, GL_NEAREST);
	R_BindTextureForEdit (GL_TEXTURE_2D_ARRAY, 0);
	return sun_none;
}

/* This frame's sun: fills the block's sun half and marks the cascades the
 * view has moved.  After SH_Select (which clears nothing of it). */
static void SUN_Prepare (void)
{
	float	tosun[3], color[3], as, L[3], eye[3], tx, ty, farz, dmin = 1e30f, dmax = -1e30f;
	float	tex[16], model[16], vp[16], kz, key[4], texel;
	int	n = r_rtsun_cascades.integer, res = r_rtsun_resolution.integer, i, c;
	const qmodel_t *w = cl.worldmodel;

	sun_on = false;
	sun_draw = 0;
	if (n <= 0 || !R_RTLights_Sun (tosun, color, &as))
		return;
	if (n > SUN_MAX_CASCADES)
		n = SUN_MAX_CASCADES;
	res = res < 128 ? 128 : res > 4096 ? 4096 : res;
	if (!SUN_EnsureList () || !SUN_EnsureTexture (n, res))
		return;

	for (i = 0; i < 3; i++)
	{
		L[i] = -tosun[i];
		eye[i] = r_origin[i];
	}
	SUN_ProjectList (L);
	for (i = 0; i < 8; i++)
	{
		float d = ((i & 1) ? w->maxs[0] : w->mins[0]) * L[0] +
			  ((i & 2) ? w->maxs[1] : w->mins[1]) * L[1] +
			  ((i & 4) ? w->maxs[2] : w->mins[2]) * L[2];
		dmin = q_min (dmin, d);
		dmax = q_max (dmax, d);
	}
	/* Whole units, so a map's cascades key the same every frame. */
	dmin = floorf (dmin) - 16.0f;
	dmax = ceilf (dmax) + 16.0f;
	{
		vec3_t	d;
		VectorSubtract (w->maxs, w->mins, d);
		farz = SUN_Distance (r_rtsun_distance.value, VectorLength (d));
	}
	tx = tanf (r_refdef.fov_x * (float)(M_PI / 360.0));
	ty = tanf (r_refdef.fov_y * (float)(M_PI / 360.0));

	for (c = 0; c < n; c++)
	{
		suncascade_t	*sc = &sun_c[c];
		float		split = SUN_Split (c, n, farz);

		texel = SUN_Cascade (L, eye, tx, ty, split, dmin, dmax, sun_res,
				     model, vp, tex, &kz, key);
		memcpy (sh_block.sunvp[c], tex, sizeof(tex));
		sh_block.sunsplit[c] = split;
		sh_block.suntexel[c] = texel;
		if (!sc->valid || !r_shadow_cache.integer || sc->res != sun_res ||
		    memcmp (sc->key, key, sizeof(key)) || memcmp (sc->L, L, sizeof(L)))
		{
			sc->valid = true;
			sc->res = sun_res;
			memcpy (sc->key, key, sizeof(key));
			memcpy (sc->L, L, sizeof(L));
			memcpy (sc->model, model, sizeof(model));
			memcpy (sc->vp, vp, sizeof(vp));
			sc->kz = kz;
			sun_draw |= 1 << c;
		}
	}
	sh_block.sundir[0] = tosun[0];
	sh_block.sundir[1] = tosun[1];
	sh_block.sundir[2] = tosun[2];
	sh_block.sundir[3] = 1.0f;
	sh_block.suncolor[0] = color[0];
	sh_block.suncolor[1] = color[1];
	sh_block.suncolor[2] = color[2];
	sh_block.suncolor[3] = as;
	sh_block.sunparams[0] = (float)n;
	sh_block.sunparams[1] = SUN_BIAS_UNITS * r_shadow_bias.value * sun_c[0].kz;
	sh_block.sunparams[2] = SUN_NORMAL_TEXELS * r_shadow_bias.value;
	sun_on = true;
}

/* The cascades SUN_Prepare marked, inside R_Shadow_Draw's saved state.
 *
 * light.exe lit a luxel with the sun when the ray toward it reached a SKY
 * face; a ray that met solid was dark, whether or not a face bounded that
 * solid (a brush touching the sky or the void has no face there).  So a
 * cascade starts dark everywhere (depth 0), the sky faces open their
 * columns (depth SUN_OPEN, beyond every receiver), and then the nearest
 * caster in each column is kept (GL_LESS).  The world and the casters are
 * drawn both sides, sshadow_frag pushing the side turned to the sun back, as
 * the cube maps are. */
#define SUN_OPEN	0.9999f
static void SUN_Draw (void)
{
	r_shadowpass_t	pass;
	float		zero = 0.0f;
	int		c, runs, i;

	R_SetViewport (0, 0, sun_res, sun_res);
	memset (&pass, 0, sizeof(pass));
	for (c = 0; c < sun_n; c++)
	{
		if (!(sun_draw & (1 << c)))
			continue;
		R_BindFramebuffer (GL_FRAMEBUFFER, sun_fbos[c]);
		R_ClearBufferfv (GL_DEPTH, 0, &zero);
		memcpy (pass.vp, sun_c[c].vp, sizeof(pass.vp));
		pass.light[0] = sun_c[c].kz;
		if (sun_nskyverts > 0)
		{
			/* the sky at SUN_OPEN: the depth row zeroed, a constant */
			memcpy (pass.model, sun_c[c].model, sizeof(pass.model));
			for (i = 0; i < 3; i++)
				pass.model[i * 4 + 2] = 0.0f;
			pass.model[14] = SUN_OPEN / sun_c[c].kz;
			SH_Pass (&pass);
			R_SetDepthFunc (GL_ALWAYS);
			R_BindVertexArray (sun_skyvao);
			R_DrawElements (GL_TRIANGLES, sun_nskyverts, GL_UNSIGNED_INT, NULL);
			R_SetDepthFunc (GL_LESS);
			R_BindVertexArray (world_vao);
		}
		memcpy (pass.model, sun_c[c].model, sizeof(pass.model));
		SH_Pass (&pass);
		runs = SUN_BuildRuns (sun_c[c].key[0], sun_c[c].key[1], sun_c[c].key[2]);
		if (runs > 0)
			R_MultiDrawElements (GL_TRIANGLES, sun_counts, GL_UNSIGNED_INT, sun_offsets, runs);
		sun_frame_draws++;
	}
	sun_draw = 0;
}

void R_Shadow_Prepare (void)
{
	memset (&sh_block, 0, sizeof(sh_block));
	sh_frame_updates = sh_frame_maps = sh_frame_acasts = sh_frame_faces = 0;
	sh_ndraws = 0;

	/* Under -gpu the block is a mirror (R_Shadow_Init), not a buffer. */
	if (!sh_ubo && !SH_GPU ())
	{
		R_GenBuffers (1, &sh_ubo);
		GL_BindBuffer (GL_UNIFORM_BUFFER, sh_ubo);
		R_BufferData (GL_UNIFORM_BUFFER, sizeof(sh_block), &sh_block, GL_DYNAMIC_DRAW);
		GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	}

	/* Under -gpu too since #340 P6b: the maps are layer-faces of an
	 * SDL_GPU cube-map array, each a depth-only render pass. */
	if (r_dlight_occlusion.integer >= 2 && !sh_failed && R_LightCluster_Available () &&
	    (r_shadow_maxlights.integer > 0 || SH_MapLightMaps () > 0) && world_vao && cl.worldmodel &&
	    SH_BuildPrograms () && SH_EnsureSurfaces () && SH_EnsureTexture ())
	{
		SH_Select ();
	}
	sun_frame_draws = 0;
	if (!sh_failed && R_LightCluster_Available () && world_vao && cl.worldmodel &&
	    SH_BuildPrograms () && SH_EnsureSurfaces ())
		SUN_Prepare ();
	else
		sun_on = false;
}

void R_Shadow_Draw (void)
{
	shstate_t	saved;
	int		i;

	if (sh_ndraws > 0 || (sun_on && sun_draw))
	{
		SH_SaveState (&saved);
		SH_PassState ();
		for (i = 0; i < sh_ndraws; i++)
			SH_DrawMap (&sh_draws[i]);
		if (sh_frame_acasts > 0)
		{
			/* as GL_DrawAliasSkeletal and the instanced path leave them */
			GL_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 1, 0);
			GL_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 3, 0);
			GL_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 4, 0);
		}
		if (sun_on && sun_draw)
		{
			R_UseProgram (sh_prog);
			R_BindVertexArray (world_vao);
			SUN_Draw ();
		}
		SH_RestoreState (&saved);
		sh_ndraws = 0;
	}
	/* Every frame (#526).  Under -gpu, 0 when there is no map: the backend's
	 * own shadow placeholder fills the slot, with its D32 fallback. */
	R_BindTextureTarget (DLSHADOW_TMU, GL_TEXTURE_CUBE_MAP_ARRAY,
			     sh_frame_maps > 0 ? sh_tex : SH_GPU () ? 0 : SH_NoneTexture ());
	R_BindTextureTarget (SUNSHADOW_TMU, GL_TEXTURE_2D_ARRAY,
			     sun_on ? sun_tex : SH_GPU () ? 0 : SUN_NoneTexture ());

#ifdef USE_SDL_GPU
	/* The same upload for the backend: every draw from here on pushes this
	 * frame's block, as GL's buffer would hold it. */
	if (R_GPU ())
	{
		RG_UniformBlockFlushed ("DlShadow");
		return;
	}
#endif
	GL_BindBuffer (GL_UNIFORM_BUFFER, sh_ubo);
	glBufferData_fp (GL_UNIFORM_BUFFER, sizeof(sh_block), &sh_block, GL_DYNAMIC_DRAW);
	GL_BindBuffer (GL_UNIFORM_BUFFER, 0);
	GL_BindBufferBase (GL_UNIFORM_BUFFER, UBO_BINDING_DLSHADOW, sh_ubo);
}

void R_Shadow_InitProgram (GLuint program)
{
	GLuint	blk;
	GLint	loc, size = 0;
	static qboolean checked;

	if (!program)
		return;
#ifdef USE_SDL_GPU
	/* The block's slot is fixed in the SPIR-V and found by name at draw
	 * time; only the sampler's unit has to be told (#340 P2a). */
	if (R_GPU ())
	{
		loc = R_ProgramSamplerLoc (program, "u_dlshadowmap");
		R_ProgramSamplerUnit (program, loc, "u_dlshadowmap", DLSHADOW_TMU);
		loc = R_ProgramSamplerLoc (program, "u_sunshadowmap");
		R_ProgramSamplerUnit (program, loc, "u_sunshadowmap", SUNSHADOW_TMU);
		return;
	}
#endif
	if (!glGetUniformBlockIndex_fp || !glUniformBlockBinding_fp)
		return;
	blk = glGetUniformBlockIndex_fp (program, "DlShadow");
	if (blk != GL_INVALID_INDEX)
	{
		glUniformBlockBinding_fp (program, blk, UBO_BINDING_DLSHADOW);
		if (!checked && glGetActiveUniformBlockiv_fp)
		{
			checked = true;
			glGetActiveUniformBlockiv_fp (program, blk, GL_UNIFORM_BLOCK_DATA_SIZE, &size);
			if (size != (GLint)sizeof(r_dlshadow_t))
				Con_Printf ("WARNING: uniform block DlShadow is %d bytes on this driver, "
					    "C mirror is %d -- dynamic-light shadows will be wrong\n",
					    (int)size, (int)sizeof(r_dlshadow_t));
		}
	}
	loc = R_ProgramSamplerLoc (program, "u_dlshadowmap");
	R_ProgramSamplerUnit (program, loc, "u_dlshadowmap", DLSHADOW_TMU);
	loc = R_ProgramSamplerLoc (program, "u_sunshadowmap");
	R_ProgramSamplerUnit (program, loc, "u_sunshadowmap", SUNSHADOW_TMU);
}

void R_Shadow_DrawDebug (void)
{
	shstate_t	saved;
	qboolean	blend;
	int		w, h;

	if (!r_shadow_debug.integer || !sh_tex || !sh_dbgprog || !sh_slots[0].valid ||
	    r_dlight_occlusion.integer < 2)
		return;
	SH_SaveState (&saved);
	blend = R_GetBlend ();
	w = (saved.vp[2] / 2) & ~3;
	h = w * 3 / 4;
	if (h > saved.vp[3])
	{
		h = saved.vp[3] - saved.vp[3] % 3;
		w = h * 4 / 3;
	}
	R_SetViewport (saved.vp[0], saved.vp[1], w, h);
	GL_ResetScissor ();
	R_SetDepthTest (false);
	R_SetCull (false);
	R_SetBlend (false);
	R_SetStencilTest (false);
	R_UseProgram (sh_dbgprog);
	R_BindTextureTarget (DLSHADOW_TMU, GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex);
	/* The compare mode is texture state, so it is set through unit 0 and
	 * reaches the DLSHADOW_TMU binding: same texture object. */
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex);
	R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex, GL_TEXTURE_COMPARE_MODE, GL_NONE);
	R_BindVertexArray (sh_dbgvao);
	R_DrawArrays (GL_TRIANGLES, 0, 3);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex);
	R_TexParameteri (GL_TEXTURE_CUBE_MAP_ARRAY, sh_tex, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
	R_BindTextureForEdit (GL_TEXTURE_CUBE_MAP_ARRAY, 0);
	R_SetBlend (blend);
	SH_RestoreState (&saved);
}

static void R_ShadowInfo_f (void)
{
	int s;

	Con_Printf ("--- r_shadowinfo (r_dlight_occlusion %d, %d cubes of %d, "
		    "this frame %d mapped, %d drawn (%d faces), %d alias casts) ---\n",
		    r_dlight_occlusion.integer, sh_maps, sh_res, sh_frame_maps, sh_frame_updates,
		    sh_frame_faces, sh_frame_acasts);
	for (s = 0; s < sh_maps; s++)
	{
		const shslot_t *sl = &sh_slots[s];
		if (!sl->valid)
			continue;
		Con_Printf ("slot %d: dlight %d key %d from=(%.0f,%.0f,%.0f) "
			    "radius %.0f age %d alias %d%s", s, sl->dlight, sl->key,
			    sl->origin[0], sl->origin[1], sl->origin[2], sl->radius,
			    r_framecount - sl->frame, sl->acasts,
			    (sh_block.origin[s][3] > 0.0f) ? " in use" : "");
		if (sl->drawnframe == r_framecount)
			Con_Printf (" faces 0x%02x drawn", sl->drawn);
		Con_Printf ("\n");
	}
}

void R_Shadow_NewMap (void)
{
	memset (sh_slots, 0, sizeof(sh_slots));
	memset (sun_c, 0, sizeof(sun_c));
	SH_FreeSurfaces ();
	SUN_FreeRuns ();
}

void R_Shadow_Shutdown (void)
{
	R_PipelineForgetProgram ();	/* GL reuses program names */
	if (sh_prog) { glDeleteProgram_fp (sh_prog); sh_prog = 0; }
	if (sh_dbgprog) { glDeleteProgram_fp (sh_dbgprog); sh_dbgprog = 0; }
	if (sh_aprog) { glDeleteProgram_fp (sh_aprog); sh_aprog = 0; }
	if (sh_dbgvao) { R_DeleteVertexArrays (1, &sh_dbgvao); sh_dbgvao = 0; }
	if (sh_ubo) { GL_ForgetBuffer (sh_ubo); R_DeleteBuffers (1, &sh_ubo); sh_ubo = 0; }
	SH_FreeTexture ();
	SUN_FreeTexture ();
	SUN_FreeRuns ();
	if (sh_none)
		R_DeleteTextures (1, &sh_none);
	sh_none = 0;
	if (sun_none)
		R_DeleteTextures (1, &sun_none);
	sun_none = 0;
	sun_on = false;
	sh_failed = false;
}

#else	/* USE_GLES: no clustered path on this tier, so nothing to shadow */

void R_Shadow_Prepare (void) {}
void R_Shadow_Draw (void) {}
void R_Shadow_InitProgram (GLuint program) { (void)program; }
void R_Shadow_DrawDebug (void) {}
void R_Shadow_NewMap (void) {}
void R_Shadow_Shutdown (void) {}

#endif	/* !USE_GLES */

void R_Shadow_Init (void)
{
	Cvar_RegisterVariable (&r_shadow_resolution);
	Cvar_RegisterVariable (&r_shadow_maxlights);
	Cvar_RegisterVariable (&r_shadow_filter);
	Cvar_RegisterVariable (&r_shadow_updates);
	Cvar_RegisterVariable (&r_shadow_bias);
	Cvar_RegisterVariable (&r_shadow_cache);
	Cvar_RegisterVariable (&r_shadow_debug);
	Cvar_RegisterVariable (&r_shadow_casters);
	Cvar_RegisterVariable (&r_rtworld_shadows);
	Cvar_RegisterVariable (&r_rtworld_shadow_maps);
	Cvar_RegisterVariable (&r_rtworld_shadow_updates);
	Cvar_RegisterVariable (&r_rtsun_cascades);
	Cvar_RegisterVariable (&r_rtsun_resolution);
	Cvar_RegisterVariable (&r_rtsun_distance);
#ifndef USE_GLES
	Cmd_AddCommand ("r_shadowinfo", R_ShadowInfo_f);
#endif
#ifdef USE_SDL_GPU
	/* After VID_Init, so R_GPU () is settled (-gpu is restart-only).  The
	 * world and alias stages declare DlShadow; without the mirror their
	 * draws would leave its slot unpushed. */
	if (R_GPU ())
		RG_UniformBlockRegister ("DlShadow", &sh_block, sizeof(sh_block));
#endif
}
