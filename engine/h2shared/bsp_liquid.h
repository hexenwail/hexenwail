/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef BSP_LIQUID_H
#define BSP_LIQUID_H

/* Called for '*' textures. Mod names use case-sensitive substrings, also
 * used by GL for brush submodels without a liquid contents assignment. */
static inline qboolean Mod_HasWaterSubstring (const texture_t *tex)
{
	size_t i;

	for (i = 1; i + 3 <= sizeof(tex->name) && tex->name[i]; i++)
	{
		const char *s = tex->name + i;
		if (!memcmp (s, "ice", 3) || (i + 5 <= sizeof(tex->name) &&
		    (!memcmp (s, "water", 5) || !memcmp (s, "glass", 5))))
			return true;
	}
	return false;
}

/* Only these stock prefixes follow Water Alpha. Other turbulent textures
 * (notably *rtex346, the Castle gold pool) remain opaque by default. */
static inline qboolean Mod_TranslucentTurb (const texture_t *tex)
{
	return !q_strncasecmp (tex->name, "*lowlight", 9) ||
	       !q_strncasecmp (tex->name, "*rtex078", 8) ||
	       Mod_HasWaterSubstring (tex);
}

/* Each renderer's liquid cvars. Software folds r_transwater into water. */
typedef struct
{
	float	water, lava, slime, tele, turb;
} liquid_alpha_t;

float h2_rs_liquid (const char name[16], int contents, int marked,
	int unclassified_water, const liquid_alpha_t *a);

/* Leaf contents decide first, so a pool keeps one opacity even when its
 * name suggests another liquid. Names only classify textures that touch no
 * water, lava or slime leaf (brush entities, illusionary turbs). marked
 * selects water alpha inside water leaves (unmarked: *rtex346 stays
 * opaque); unclassified_water does the same where contents are unknown. */
static inline float Mod_LiquidAlpha (const texture_t *t, qboolean marked,
	qboolean unclassified_water, const liquid_alpha_t *a)
{
	return h2_rs_liquid (t->name, t->content_class, marked, unclassified_water, a);
}

/* Tag each turbulent texture with the contents of the first liquid leaf
 * that uses it. Later leaves never reclassify, keeping the result stable
 * on maps that reuse one texture in two liquid types. uhexen2-8nvj. */
static inline void Mod_ClassifyLiquidTextures (qmodel_t *mod)
{
	int li, mi;

	for (li = 0; li < mod->numleafs; li++)
	{
		const mleaf_t *leaf = &mod->leafs[li];
		int c = leaf->contents;
		if (c != CONTENTS_WATER && c != CONTENTS_LAVA && c != CONTENTS_SLIME)
			continue;
		for (mi = 0; mi < leaf->nummarksurfaces; mi++)
		{
			const msurface_t *s = leaf->firstmarksurface[mi];
			texture_t *t;
			if (!(s->flags & SURF_DRAWTURB))
				continue;
			t = s->texinfo->texture;
			if (t && t->content_class == 0)
				t->content_class = c;
		}
	}
}

#endif
