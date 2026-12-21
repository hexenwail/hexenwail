/* BSP visibility marking for both renderers.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* A reused BSP still points into the fragment pool CL_ClearState just
 * recycled. Linking the same fragment again would make it its own next
 * link. As in R_MarkLeaves, numleafs excludes the solid leaf at zero. */
void R_InitEfrags (void)
{
	int i;

	for (i = 1; i <= cl.worldmodel->numleafs; i++)
		cl.worldmodel->leafs[i].efrags = NULL;
}

static void R_MarkLeaves (void)
{
	static qboolean was_novis;
	qboolean novis = r_novis.integer != 0;
	const byte *vis;
	int i;

#ifdef GLQUAKE
	if (mirror || r_waterpass)
		return;	/* the reflections use the main view's marks */
#endif

	/* R_SetupFrame remembers the previous camera leaf, not whether we
	 * marked its PVS or the whole map. R_NewMap leaves it NULL for the
	 * first frame, which must mark even if r_novis stayed on. */
	if (r_oldviewleaf && was_novis == novis && (novis || r_oldviewleaf == r_viewleaf))
		return;

	was_novis = novis;
	r_visframecount++;
	vis = novis ? NULL : Mod_LeafPVS (r_viewleaf, cl.worldmodel);
	for (i = 0; i < cl.worldmodel->numleafs; i++)
	{
		mleaf_t *leaf;
		mnode_t *node;

		if (vis && !(vis[i >> 3] & (1 << (i & 7))))
		{
			if (!vis[i >> 3])
				i |= 7;	/* skip the rest of this invisible group */
			continue;
		}

		/* PVS bit zero is leaf one; leaf zero is solid. */
		leaf = &cl.worldmodel->leafs[i + 1];
		leaf->visframe = r_visframecount;
		for (node = leaf->parent; node && node->visframe != r_visframecount; node = node->parent)
			node->visframe = r_visframecount;
	}
}
