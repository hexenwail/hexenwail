/* World impact projection.  Included after quakedef.h by the GL renderer. */
#ifndef GL_DECAL_PROJECT_H
#define GL_DECAL_PROJECT_H

typedef struct
{
	vec3_t	xyz;
	float	s, t;
} decal_vertex_t;

typedef struct
{
	const msurface_t *hit;
	vec3_t	center, s_axis, t_axis;
	float	range, back_limit, size, inv_size;
	decal_vertex_t *out;
	int	count, capacity;
} decal_projection_t;

/* The perpendicular foot must lie inside the convex winding, not just
 * inside its bounds.  The edge tests are independent of winding order. */
static qboolean Decal_Contains (const glpoly_t *poly, const vec3_t point, const vec3_t normal)
{
	const float *a = poly->verts[poly->numverts - 1];
	int i, side = 0;

	for (i = 0; i < poly->numverts; i++)
	{
		const float *b = poly->verts[i];
		vec3_t edge, delta, cross;
		float d;

		VectorSubtract (b, a, edge);
		VectorSubtract (point, a, delta);
		CrossProduct (edge, delta, cross);
		d = DotProduct (cross, normal);
		if (d > 0) side |= 1;
		if (d < 0) side |= 2;
		if (side == 3)
			return false;
		a = b;
	}
	return side != 0;
}

typedef struct { float uv[2]; } decal_uv_t;

/* One Sutherland-Hodgman pass against an edge of the unit square. */
static int Decal_ClipEdge (const decal_uv_t *in, int count, decal_uv_t *out, int axis, int bound)
{
	const decal_uv_t *a = &in[count - 1];
	float da = a->uv[axis] - bound;
	int i, n = 0;

	for (i = 0; i < count; i++)
	{
		const decal_uv_t *b = &in[i];
		float db = b->uv[axis] - bound;
		if ((da < 0 && db > 0) || (da > 0 && db < 0))
		{
			float f = da / (da - db);
			out[n].uv[axis] = bound;
			out[n].uv[!axis] = a->uv[!axis] + f * (b->uv[!axis] - a->uv[!axis]);
			n++;
		}
		if (bound ? db <= 0 : db >= 0)
			out[n++] = *b;
		a = b;
		da = db;
	}
	return n;
}

static decal_vertex_t Decal_Vertex (const decal_projection_t *mark, decal_uv_t p)
{
	decal_vertex_t v;
	v.s = p.uv[0];
	v.t = p.uv[1];
	VectorMA (mark->center, (v.s - 0.5f) * mark->size, mark->s_axis, v.xyz);
	VectorMA (v.xyz, (v.t - 0.5f) * mark->size, mark->t_axis, v.xyz);
	return v;
}

static void Decal_ClipPoly (decal_projection_t *mark, const glpoly_t *poly)
{
	/* Split unusually long windings into consecutive pieces of the same
	 * fan.  A convex clip adds at most one vertex; even with roundoff
	 * breaking convexity a pass grows by at most 50% (12 -> 18 -> 27 -> 40 -> 60). */
	decal_uv_t buf[2][60];
	int start;

	for (start = 1; start < poly->numverts - 1; start += 10)
	{
		decal_vertex_t first, prev;
		int i, n = poly->numverts - start + 1;
		if (n > 12)
			n = 12;
		for (i = 0; i < n; i++)
		{
			vec3_t delta;
			VectorSubtract (poly->verts[i ? start + i - 1 : 0], mark->center, delta);
			buf[0][i].uv[0] = 0.5f + DotProduct (delta, mark->s_axis) * mark->inv_size;
			buf[0][i].uv[1] = 0.5f + DotProduct (delta, mark->t_axis) * mark->inv_size;
		}
		for (i = 0; i < 4 && n >= 3; i++)
			n = Decal_ClipEdge (buf[i & 1], n, buf[!(i & 1)], i >> 1, i & 1);
		if (n < 3)
			continue;

		/* Clipping retains the world polygon's winding, including PLANEBACK. */
		first = Decal_Vertex (mark, buf[0][0]);
		prev = Decal_Vertex (mark, buf[0][1]);
		for (i = 2; i < n; i++)
		{
			decal_vertex_t v = Decal_Vertex (mark, buf[0][i]);
			if ((prev.s - first.s) * (v.t - first.t) != (v.s - first.s) * (prev.t - first.t))
			{
				mark->out[mark->count++] = first;
				mark->out[mark->count++] = prev;
				mark->out[mark->count++] = v;
				if (mark->capacity - mark->count < 3)
					return;
			}
			prev = v;
		}
	}
}

/* All faces of a BSP node lie on its splitter.  The first walk tightens
 * the search sphere to the closest eligible face; the second gathers the
 * whole footprint, including pieces separated by earlier BSP splits. */
static void Decal_Walk (const qmodel_t *world, const mnode_t *node, const vec3_t point,
			decal_projection_t *mark)
{
	while (node->contents >= 0 && mark->capacity - mark->count >= 3)
	{
		const mplane_t *plane = node->plane;
		float d = DotProduct (point, plane->normal) - plane->dist;
		float distance = fabs (d);
		int side = d <= 0;
		vec3_t impact;
		unsigned int i;

		if (distance > mark->range)
		{
			node = node->children[side];
			continue;
		}
		Decal_Walk (world, node->children[side], point, mark);
		if (distance > mark->range || mark->capacity - mark->count < 3)
			return;

		if (!mark->out)
			VectorMA (point, -d, plane->normal, impact);
		else if (plane->dist != mark->hit->plane->dist ||
			 !VectorCompare (plane->normal, mark->hit->plane->normal))
		{
			node = node->children[!side];
			continue;
		}
		else
			VectorCopy (point, impact);

		for (i = 0; i < node->numsurfaces; i++)
		{
			unsigned int index = node->firstsurface + i;
			const msurface_t *surf;
			const glpoly_t *poly;
			float pad;
			int j;

			if (index - world->firstmodelsurface >= (unsigned int)world->nummodelsurfaces)
				continue;
			surf = world->surfaces + index;
			if (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWTILED |
					   SURF_DRAWFENCE | SURF_TRANSLUCENT))
				continue;
			if (mark->out ? ((surf->flags ^ mark->hit->flags) & SURF_PLANEBACK) :
			    ((surf->flags & SURF_PLANEBACK) ? -d : d) < -mark->back_limit)
				continue;

			/* Only warped surfaces have more than one display polygon. */
			poly = surf->polys;
			if (!poly || poly->numverts < 3)
				continue;
			pad = mark->out ? mark->range : 0.01f;
			for (j = 0; j < 3; j++)
				if (impact[j] < poly->mins[j] - pad || impact[j] > poly->maxs[j] + pad)
					break;
			if (j != 3)
				continue;
			if (mark->out)
			{
				Decal_ClipPoly (mark, poly);
				if (mark->capacity - mark->count < 3)
					return;
			}
			else if (Decal_Contains (poly, impact, plane->normal))
			{
				mark->hit = surf;
				mark->range = distance;
				VectorCopy (impact, mark->center);
				break;
			}
		}
		node = node->children[!side];
	}
}

/* Returns complete GL_TRIANGLES vertices only.  Depth bias is a draw state. */
static int R_ProjectDecal (const qmodel_t *world, const vec3_t origin, float radius, float reach,
			   decal_vertex_t *out, int capacity)
{
	decal_projection_t mark = {0};
	const mnode_t *leaf;
	const mplane_t *plane;

	if (!world || !world->nodes || radius <= 0 || reach < 0 || capacity < 3)
		return 0;

	/* H2 melee impacts can arrive four units into a wall.  Never grant
	 * that leeway to an impact in open space, e.g. behind a thin wall. */
	leaf = world->nodes;
	while (leaf->contents >= 0)
	{
		plane = leaf->plane;
		leaf = leaf->children[DotProduct (origin, plane->normal) <= plane->dist];
	}
	mark.back_limit = leaf->contents == CONTENTS_SOLID ? 4.2f : 0.1f;
	mark.capacity = capacity;
	mark.range = reach;
	Decal_Walk (world, world->nodes, origin, &mark);
	if (!mark.hit)
		return 0;

	/* One orthonormal frame for every face, regardless of texture axes. */
	plane = mark.hit->plane;
	if (fabs (plane->normal[2]) > 0.9f)
		VectorSet (mark.s_axis, plane->normal[2], 0, -plane->normal[0]);
	else
		VectorSet (mark.s_axis, -plane->normal[1], plane->normal[0], 0);
	VectorNormalize (mark.s_axis);
	CrossProduct (plane->normal, mark.s_axis, mark.t_axis);
	mark.size = 2 * radius;
	mark.inv_size = 1 / mark.size;
	mark.range = radius * 1.414214f;
	mark.out = out;
	Decal_Walk (world, world->nodes, mark.center, &mark);
	return mark.count;
}

#endif
