/*
 * bmodel_vbo.h -- which precached brush models own surfaces of their own
 *
 * A Hexen II map's brush entities are inline submodels ("*1", "*2", ...):
 * copies of the world's qmodel_t that point into the world's surface array,
 * so building the world's static VBO covers them too.  A brush model loaded
 * from its own .bsp file -- Quake's maps/b_explob.bsp exploding box, the
 * maps/b_*.bsp item boxes -- has a surface array of its own, and nothing
 * covered it: its surfaces kept vbo_numtris 0 and every VBO draw path skipped
 * them, so the entity collided and took damage but was never drawn (#1167).
 * GL_BuildLightmaps already walked every non-'*' precached model; this is the
 * matching walk for the VBO, Ironwail's GL_BuildBModelVertexBuffer set.
 *
 * Header-only and engine-free, so engine/tests/bmodel_vbo_test.c can drive
 * it without the engine.
 */
#ifndef H2_BMODEL_VBO_H
#define H2_BMODEL_VBO_H

#include <stddef.h>

/* A precached model whose surfaces nothing else's VBO range covers. */
static inline int BModel_OwnsSurfaces (const char *name, int is_brush)
{
	return is_brush && name != NULL && name[0] != '\0' && name[0] != '*';
}

/* The precache slots, other than the world's, whose brush surfaces the
 * shared VBO must hold, in precache order.  names[] and is_brush[] mirror
 * cl.model_precache[]: slot 0 is never used, and the first empty slot ends
 * the list, as it does in GL_BuildLightmaps.  `world` is the world's slot
 * (or -1); the caller puts the world first itself, so its index ranges stay
 * where gl_worldcull.c and the shadow pass expect them.  Returns how many
 * slots were written to out[], which must hold `count` entries. */
static inline int BModel_ExternalSlots (const char *const *names, const int *is_brush,
					int count, int world, int *out)
{
	int	i, n = 0;

	for (i = 1; i < count; i++)
	{
		if (names[i] == NULL)
			break;
		if (i == world || !BModel_OwnsSurfaces (names[i], is_brush[i]))
			continue;
		out[n++] = i;
	}
	return n;
}

#endif	/* H2_BMODEL_VBO_H */
