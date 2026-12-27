/* r_dlightmark.h -- which entity brought each dynamic light to a surface (GitHub #496)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef R_DLIGHTMARK_H
#define R_DLIGHTMARK_H

#include <stddef.h>

struct msurface_s;
struct entity_s;

/* Lowest marked light in a nonempty mask word. Visit low bits first:
 * subtractive lights clamp to zero, so accumulation order matters. */
static inline int R_FirstDlightBit (unsigned int bits)
{
#if defined(__GNUC__) || defined(__clang__)
	return __builtin_ctz (bits);
#else
	int bit = 0;
	while (!(bits & 1u))
	{
		bits >>= 1;
		++bit;
	}
	return bit;
#endif
}

/* One entity's lights on one surface, this frame.  Only made when a second
 * entity marks a surface another already marked: two entities sharing a `*N`
 * submodel share its surfaces.  See lightmap_policy.rs. */
typedef struct dlightmark_s
{
	const struct entity_s	*ent;
	unsigned int		bits[4];	/* as msurface_t.dlightbits */
	struct dlightmark_s	*next;
} dlightmark_t;

/* The GL and software surface layouts differ. Export the native offsets
 * and the same transform used to mark the face, including GL draw pitch. */
typedef struct {
	size_t bits, entity, marks, plane, texinfo, mins, extents;
	void (*model_origin) (const struct entity_s *, const vec3_t, vec3_t);
} dlightmark_layout_t;
#define DLIGHTMARK_LAYOUT { \
	offsetof(msurface_t, dlightbits), offsetof(msurface_t, dlightent), \
	offsetof(msurface_t, dlightmarks), offsetof(msurface_t, plane), \
	offsetof(msurface_t, texinfo), offsetof(msurface_t, texturemins), \
	offsetof(msurface_t, extents), R_DlightModelOrigin }
_Static_assert (sizeof(((msurface_t *)0)->dlightbits) == 16 &&
		sizeof(((msurface_t *)0)->texturemins) == 8 &&
		sizeof(((msurface_t *)0)->extents) == 8 &&
		offsetof(mtexinfo_t, vecs) == 0 && sizeof(mplane_t) == 20,
		"lightmap_policy surface ABI");

/* A new map: r_framecount starts over, so the pool's frame stamp must too. */
void	R_DlightMark_NewMap (void);

/* R_MarkLights, on a surface already marked this frame by surf->dlightent or
 * by more than one entity, before it sets lnum's bit in surf->dlightbits. */
void	R_DlightMark_Shared (struct msurface_s *surf, int lnum, const struct entity_s *ent, int frame);

/* R_AddDynamicLights: cl_dlights[lnum]'s origin `world`, in the model space of
 * the entity that brought it to this surface.  false when that cannot be told
 * (the pool ran out): lorg is then in surf->dlightent's space, and the caller
 * skips the one-sided test rather than drop a light on a guess. */
qboolean R_DlightSurfaceOrigin (const struct msurface_s *surf, int lnum, const vec3_t world, vec3_t lorg);

#endif	/* R_DLIGHTMARK_H */
