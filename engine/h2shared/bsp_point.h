/* Client BSP point queries. Inline models share nodes but not the root. */
#ifndef BSP_POINT_H
#define BSP_POINT_H

#include <float.h>

/* For vertically falling rain also find an exclusive lower Z limit for
 * the current leaf along this column. Ordinary queries pass NULL. */
static inline mleaf_t *BSP_PointLeaf (const vec3_t p, qmodel_t *model, float *floor_z)
{
	mnode_t *node;

	if (!model)
		Sys_Error ("Mod_PointInLeaf: NULL model");
	if (!model->nodes)
		Sys_Error ("Mod_PointInLeaf: model w/o nodes : %s", model->name);
	if ((unsigned)model->hulls[0].firstclipnode >= (unsigned)model->numnodes)
		Sys_Error ("Mod_PointInLeaf: invalid BSP root for %s", model->name);

	if (floor_z)
		*floor_z = -FLT_MAX;
	node = model->nodes + model->hulls[0].firstclipnode;
	while (node->contents >= 0)
	{
		const mplane_t *plane = node->plane;
		int axis = plane->type;
		float d = axis < 3 ? p[axis] : DotProduct (p, plane->normal);
		/* Descending can only cross a tilted split if the Z normal
		 * points into our half-space. Try a conservative lower endpoint
		 * and verify it with the same point test, not a rounded intercept. */
		if (floor_z && axis >= 3 && (d > plane->dist ?
		    plane->normal[2] > 0 : plane->normal[2] < 0))
		{
			float gap = d > plane->dist ? d - plane->dist : plane->dist - d;
			vec3_t end = {p[0], p[1], p[2] - gap};
			if (end[2] > *floor_z)
				*floor_z = (DotProduct (end, plane->normal) > plane->dist) ==
					(d > plane->dist) ? end[2] : p[2];
		}
		if (d > plane->dist)
		{
			if (floor_z && axis == 2 && plane->dist > *floor_z)
				*floor_z = plane->dist;
			node = node->children[0];
		}
		else
			node = node->children[1];
	}
	return (mleaf_t *)node;
}

/* Cache only empty intervals. On a split the client takes the back child. */
static inline int BSP_RainInEmpty (const vec3_t p, qmodel_t *world, float *lo, float *hi)
{
	if (p[2] > *lo && p[2] <= *hi)
		return 1;
	*hi = p[2];
	if (BSP_PointLeaf (p, world, lo)->contents == CONTENTS_EMPTY)
		return 1;
	*lo = *hi;
	return 0;
}

#endif
