/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Shared MDL reader (engine/rust/src/cl_content/alias.rs). The cursor borrows
 * a file, or just the deferred skin records. Returned pointers are into that
 * buffer; no Rust frame spans a hunk allocation, upload or engine error. */
#ifndef H2_CL_ALIAS_H
#define H2_CL_ALIAS_H

_Static_assert(sizeof(newmdl_t) == 88 && sizeof(stvert_t) == 12 &&
	       sizeof(mtriangle_t) == 16 && sizeof(trivertx_t) == 4 &&
	       MAXALIASVERTS == 2000 && MAXALIASTRIS == 2048 && MAXALIASFRAMES == 256,
	       "alias reader ABI");
#ifdef GLQUAKE
_Static_assert(MAX_SKINS == 32 && MAX_SKIN_HEIGHT == 2048, "GL alias limits");
#else
_Static_assert(MAX_SKIN_HEIGHT == 480, "software alias limits");
#endif

typedef struct {
	byte *data;
	size_t left;
	int software, poses;
	vec3_t mins, maxs;
} alias_reader_t;

typedef struct {
	int type, count;
	const byte *intervals;
	byte *pixels;
} alias_skin_t;

typedef struct {
	trivertx_t bboxmin, bboxmax;
	trivertx_t *verts;
} alias_pose_t;

typedef struct {
	int type, firstpose, count;
	float interval;
	const byte *intervals;
	trivertx_t bboxmin, bboxmax;
	char name[16];
} alias_frame_t;

/* NULL means success. Consume header, skins, mesh and frames in order.
 * CL_AliasIntervals takes the count and pointer from a decoded group. */
extern const char *CL_AliasHeader (alias_reader_t *, newmdl_t *);
extern const char *CL_AliasSkin (alias_reader_t *, int skinsize, alias_skin_t *);
extern const char *CL_AliasMesh (alias_reader_t *, const newmdl_t *, stvert_t *, mtriangle_t *);
extern const char *CL_AliasFrame (alias_reader_t *, const newmdl_t *, alias_frame_t *,
				  alias_pose_t poses[MAXALIASFRAMES]);
extern const char *CL_AliasIntervals (const byte *, int count, float *);

static inline void Mod_AliasCheck (qmodel_t *mod, const char *error)
{
	if (error)
		Sys_Error ("model %s: %s", mod->name, error);
}
#endif
