/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Native storage borrowed by the visibility pass, never retained by Rust. */
#ifndef RENDER_VIS_H
#define RENDER_VIS_H

#include <stddef.h>

_Static_assert (sizeof(mplane_t) == 20 && NUM_AMBIENTS == 4 &&
		CONTENTS_SOLID == -2 && CONTENTS_SKY == -6 && PLANE_ANYZ == 5 &&
		SURF_PLANEBACK == 2 && offsetof(msurface_t, visframe) == 0 &&
		mod_brush == 0 && mod_sprite == 1 && mod_alias == 2 &&
		sizeof(((qmodel_t *)0)->type) == sizeof(int) &&
		offsetof(efrag_t, leafnext) == sizeof(void *) &&
		offsetof(efrag_t, entity) == 2 * sizeof(void *), "render_vis ABI");

typedef struct {
	msurface_t *surfaces;
	size_t stride, flags, model, stamp, type;
	entity_t **visible;
	int *count;
	int capacity, frame, visframe, oldsky;
	const float *eye, *modelorg;
	float farclip;
} vis_world_t;

#define VIS_WORLD(world, distance) { \
	(world)->surfaces, sizeof(msurface_t), offsetof(msurface_t, flags), \
	offsetof(entity_t, model), offsetof(entity_t, visframe), offsetof(qmodel_t, type), \
	cl_visedicts, &cl_numvisedicts, MAX_VISEDICTS, r_framecount, r_visframecount, \
	r_oldskyleaf.integer, r_origin, modelorg, distance }

enum { VIS_OK, VIS_BAD_ENTITY, VIS_BAD_LIGHTMAP };

#ifdef GLQUAKE
_Static_assert (SURF_DRAWTURB == 0x10 && SURF_UNDERWATER == 0x200, "render_vis GL flags");
void RenderVis_BuildFrustum (const vec3_t, const vec3_t, const vec3_t, const vec3_t,
			     float, float, mplane_t *);
int RenderVis_CullBox (const mplane_t *, const vec3_t, const vec3_t);

typedef struct {
	size_t texinfo, texture, surface_chain, texture_chain;
	texture_t **textures;
	int mirror, mirror_index;
	int (*rebuild)(msurface_t *);	/* NULL for shader-lit layers */
	const byte *covered;	/* one byte per surface, NULL for the complete CPU walk */
	int keep_stamps;	/* showtris or a later pass can read the main view's marks */
} vis_gl_t;
#define VIS_GL(world, rebuild, covered, keep_stamps) { \
	offsetof(msurface_t, texinfo), offsetof(mtexinfo_t, texture), \
	offsetof(msurface_t, texturechain), offsetof(texture_t, texturechain), \
	(world)->textures, mirror, mirrortexturenum, rebuild, covered, keep_stamps }
int RenderVis_WalkGL (const vis_world_t *, mnode_t *, const mplane_t *, const vis_gl_t *, int *);

typedef struct {
	int visframe, novis, oldsky, whole_world;
	vec3_t origin;
	float clip_sq;
	float pvs_bounds[6];
} vis_cache_t;
void RenderVis_Mask (vis_cache_t *, const mleaf_t *, int, const float *, const vec3_t,
		     float, int, int, int, const mleaf_t *, unsigned int *);
enum { VIS_KEEP, VIS_DISPATCH, VIS_FORGET };
int RenderVis_WorldPass (int, int, int, unsigned int, int, int, int, int, float, int);
#else
_Static_assert (BMODEL_FULLY_CLIPPED == 16, "render_vis clip flags");
void RenderVis_ScreenEdges (float, float, float, float, mplane_t *);
void RenderVis_TransformFrustum (const mplane_t *, const vec3_t, const vec3_t,
				 const vec3_t, const vec3_t, clipplane_t *);
void RenderVis_FrustumIndexes (const clipplane_t *, int *, int **);
mnode_t *RenderVis_TopNode (mnode_t *, int, float *, int (*)(vec3_t, vec3_t, mplane_t *));
int RenderVis_Bmodel (const clipplane_t *, int *const *, const float *, const vec3_t,
		      const vec3_t, float);
int RenderVis_WalkSoft (const vis_world_t *, mnode_t *, const clipplane_t *, int *const *,
			int, int, int *, void (*)(msurface_t *, int), int *);
#endif
#endif
