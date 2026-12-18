/* Static fog brushes.  Include after quakedef.h. */
#ifndef GL_FOGVOLUME_H
#define GL_FOGVOLUME_H

static qboolean FogVolume_Contains (const qmodel_t *world, int model,
				   const vec3_t origin, const vec3_t eye)
{
	const dmodel_t *brush;
	const mnode_t *node;
	vec3_t point;
	int i, head, remaining;

	if (!world || !world->submodels || !world->nodes ||
	    model <= 0 || model >= world->numsubmodels)
		return false;

	/* BSP_ReadSubmodel pads these bounds.  Only hull zero can decide
	 * membership, including slopes and gaps between separate brushes. */
	brush = &world->submodels[model];
	for (i = 0; i < 3; i++)
	{
		point[i] = eye[i] - origin[i];
		if (point[i] < brush->mins[i] || point[i] > brush->maxs[i])
			return false;
	}

	head = brush->headnode[0];
	if (head < 0 || head >= world->numnodes)
		return false;
	node = &world->nodes[head];
	/* Match Mod_PointInLeaf's side on the plane, but start at *N and
	 * bound the walk so a cyclic submodel cannot hang the renderer. */
	remaining = world->numnodes;
	while (node && node->contents >= 0)
	{
		const mplane_t *plane = node->plane;
		if (!remaining-- || !plane)
			return false;
		node = node->children[DotProduct (point, plane->normal) > plane->dist ? 0 : 1];
	}
	return node && node->contents == CONTENTS_SOLID;
}

#endif
