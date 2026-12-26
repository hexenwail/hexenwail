/* Translucent entity ordering for both renderers.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */
typedef struct sortedent_s {
	entity_t	*ent;
	vec_t		len;
} sortedent_t;

void h2_rs_sort (sortedent_t *list, sortedent_t *scratch, int count,
	size_t origin_offset, const float eye[3]);

static void R_AlphaSortRadix (sortedent_t *ents, int n)
{
	static sortedent_t tmp[MAX_VISEDICTS];
	h2_rs_sort (ents, tmp, n, offsetof(entity_t, origin), r_origin);
}
