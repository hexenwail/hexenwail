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

static inline float Mod_ClampLiquidAlpha (float a)
{
	return a < 0.1f ? 0.1f : a > 1.0f ? 1.0f : a;
}

/* Leaf contents decide first, so a pool keeps one opacity even when its
 * name suggests another liquid. Names only classify textures that touch no
 * water, lava or slime leaf (brush entities, illusionary turbs). marked
 * selects water alpha inside water leaves (unmarked: *rtex346 stays
 * opaque); unclassified_water does the same where contents are unknown. */
static inline float Mod_LiquidAlpha (const texture_t *t, qboolean marked,
	qboolean unclassified_water, const liquid_alpha_t *a)
{
	switch (t->content_class)
	{
	case CONTENTS_WATER:
		return marked ? Mod_ClampLiquidAlpha (a->water) : 1.0f;
	case CONTENTS_LAVA:	/* 0 (the default) keeps lava opaque */
		return a->lava <= 0 ? 1.0f : Mod_ClampLiquidAlpha (a->lava);
	case CONTENTS_SLIME:
		return a->slime <= 0 ? 1.0f : Mod_ClampLiquidAlpha (a->slime);
	}

	if (unclassified_water)
		return Mod_ClampLiquidAlpha (a->water);
	if (t->name[0] == '*')
	{
		const char *n = t->name + 1;
		if (!q_strncasecmp (n, "lava", 4))
			return a->lava <= 0 ? 1.0f : Mod_ClampLiquidAlpha (a->lava);
		if (!q_strncasecmp (n, "slime", 5))
			return a->slime <= 0 ? 1.0f : Mod_ClampLiquidAlpha (a->slime);
		if (!q_strncasecmp (n, "tele", 4))
			return a->tele <= 0 ? 0.7f : Mod_ClampLiquidAlpha (a->tele);
	}
	/* r_turbalpha defaults to 1: Arena's double-layer turbs stay opaque
	 * (uhexen2-6697). */
	return Mod_ClampLiquidAlpha (a->turb);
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
