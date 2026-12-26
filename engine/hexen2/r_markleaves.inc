/* BSP visibility marking for both renderers.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */
void RenderVis_InitEfrags (mleaf_t *, int);
void RenderVis_MarkLeaves (qmodel_t *, mleaf_t *, int, mleaf_t *, mleaf_t *,
			   int, int, int, int *, int *, byte *(*)(mleaf_t *, qmodel_t *));

void R_InitEfrags (void)
{
	RenderVis_InitEfrags (cl.worldmodel->leafs, cl.worldmodel->numleafs);
}

static void R_MarkLeaves (void)
{
	static int was_novis;
	RenderVis_MarkLeaves (cl.worldmodel, cl.worldmodel->leafs, cl.worldmodel->numleafs,
			r_viewleaf, r_oldviewleaf, r_novis.integer,
#ifdef GLQUAKE
			mirror, r_waterpass,
#else
			0, 0,
#endif
			&was_novis, &r_visframecount, Mod_LeafPVS);
}
