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
	int i, numleafs;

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
	numleafs = cl.worldmodel->numleafs;
	for (i = 0; i < numleafs; i += 32)
	{
		unsigned int bits = ~0u;
		int remaining = numleafs - i;

		/* PVS bytes need not be aligned. Bit zero names leaf one. */
		if (vis && remaining >= 32)
		{
			memcpy (&bits, vis + (i >> 3), sizeof(bits));
			bits = LittleLong (bits);
		}
		else if (vis)
		{
			int j;
			bits = 0;
			for (j = 0; j < remaining; j += 8)
				bits |= (unsigned int)vis[(i + j) >> 3] << j;
		}
		/* Ignore set padding bits, including the implicit ones for novis. */
		if (remaining < 32)
			bits &= (1u << remaining) - 1;

		for (; bits; bits &= bits - 1)
		{
			mleaf_t *leaf;
			mnode_t *node;

#if defined(__GNUC__) || defined(__clang__)
			int bit = __builtin_ctz (bits);
#else
			int bit = 0;
			while (!(bits & (1u << bit)))
				bit++;
#endif
			leaf = &cl.worldmodel->leafs[i + bit + 1];
			leaf->visframe = r_visframecount;
			for (node = leaf->parent; node && node->visframe != r_visframecount; node = node->parent)
				node->visframe = r_visframecount;
		}
	}
}
