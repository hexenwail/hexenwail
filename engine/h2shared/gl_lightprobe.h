/* World lightmap probes.  Include after quakedef.h. */
#ifndef GL_LIGHTPROBE_H
#define GL_LIGHTPROBE_H

/* Where p falls on a BSPX DECOUPLED_LM face's lightmap (#1304 L4), in
 * sixteenths of a luxel from luxel (0,0)'s centre, the unit a vanilla face's
 * texture-space ds/dt are in.  False off the lightmap, as a vanilla face is
 * off its extents. */
static qboolean R_DecoupledLuxel (const msurface_t *surf, const vec3_t p, int *ds, int *dt)
{
	const msurflm_t	*lm = surf->lm;
	const float	u = DotProduct (p, lm->vecs[0]) + lm->vecs[0][3];
	const float	v = DotProduct (p, lm->vecs[1]) + lm->vecs[1][3];

	/* negated so that a NaN is off the lightmap */
	if (!(u >= 0 && v >= 0 && u <= lm->size[0] - 1 && v <= lm->size[1] - 1))
		return false;
	*ds = (int)(u * 16);
	*dt = (int)(v * 16);
	return true;
}

/* Lightmap rectangles can overlap, even across an opening. Test the convex
 * display polygons in the plane's dominant projection (including all the
 * pieces of a subdivided sky or water face). */
static qboolean LightProbe_Contains (const glpoly_t *poly, const vec3_t p, int type)
{
	int u = (type + 1) % 3, v = (type + 2) % 3;

	for (; poly; poly = poly->next)
	{
		const float *a;
		int i, sides = 0;

		if (poly->numverts < 3 || p[u] < poly->mins[u] || p[u] > poly->maxs[u] ||
		    p[v] < poly->mins[v] || p[v] > poly->maxs[v])
			continue;
		a = poly->verts[poly->numverts - 1];
		for (i = 0; i < poly->numverts; i++)
		{
			const float *b = poly->verts[i];
			float d = (b[u] - a[u]) * (p[v] - a[v]) - (b[v] - a[v]) * (p[u] - a[u]);
			if (d > 0) sides |= 1;
			if (d < 0) sides |= 2;
			if (sides == 3)
				break;
			a = b;
		}
		if (sides == 1 || sides == 2)
			return true;
	}
	return false;
}

/* Zero means clear to continue through the splitter. A blocked ray (-1)
 * must stop the walk just as surely as a lightmapped hit (one-based). */
static int LightProbe_Walk (const qmodel_t *world, const mnode_t *node,
			    const vec3_t start, const vec3_t end, int *ds, int *dt)
{
	vec3_t mid;

	while (node->contents >= 0)
	{
		const mplane_t *plane = node->plane;
		float front, back, frac;
		int side, hit;
		unsigned int i;

		if (plane->type < 3)
		{
			front = start[plane->type] - plane->dist;
			back = end[plane->type] - plane->dist;
		}
		else
		{
			front = DotProduct (start, plane->normal) - plane->dist;
			back = DotProduct (end, plane->normal) - plane->dist;
		}
		/* Merely touching a plane at the limit isn't a crossing. */
		if (front >= 0 && back >= 0)
		{
			node = node->children[0];
			continue;
		}
		if (front <= 0 && back <= 0)
		{
			node = node->children[1];
			continue;
		}

		side = front < 0;
		frac = front / (front - back);
		mid[0] = start[0] + (end[0] - start[0]) * frac;
		mid[1] = start[1] + (end[1] - start[1]) * frac;
		mid[2] = start[2] + (end[2] - start[2]) * frac;
		hit = LightProbe_Walk (world, node->children[side], start, mid, ds, dt);
		if (hit)
			return hit;

		for (i = 0; i < node->numsurfaces; i++)
		{
			unsigned int index = node->firstsurface + i;
			const msurface_t *surf;
			float s, t;

			if (index >= (unsigned int)world->numsurfaces)
				break;
			if (index - world->firstmodelsurface >= (unsigned int)world->nummodelsurfaces)
				continue;
			surf = world->surfaces + index;
			if (!LightProbe_Contains (surf->polys, mid, plane->type))
				continue;
			if ((surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWTILED)) ||
			    !!(surf->flags & SURF_PLANEBACK) != side || !surf->samples || surf->styles[0] == 255)
				return -1;

			if (surf->lm && surf->lm->decoupled)
				return R_DecoupledLuxel (surf, mid, ds, dt) ? (int)index + 1 : -1;
			s = DotProduct (mid, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3];
			t = DotProduct (mid, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3];
			if (s < surf->texturemins[0] || s - surf->texturemins[0] > surf->extents[0] ||
			    t < surf->texturemins[1] || t - surf->texturemins[1] > surf->extents[1])
				return -1;
			/* Truncate before subtracting the origin, as in the floor sample. */
			*ds = (int)s - surf->texturemins[0];
			*dt = (int)t - surf->texturemins[1];
			if (surf->lm)	/* LMSHIFT: texture units -> sixteenths of a luxel */
			{
				*ds = (*ds << 4) >> surf->lm->shift;
				*dt = (*dt << 4) >> surf->lm->shift;
			}
			return (int)index + 1;
		}

		return LightProbe_Walk (world, node->children[!side], mid, end, ds, dt);
	}
	return (node->contents == CONTENTS_SOLID || node->contents == CONTENTS_SKY) ? -1 : 0;
}

static qboolean R_TraceLightProbe (const qmodel_t *world, const vec3_t start, const vec3_t end,
				   int *surfidx, int *ds, int *dt)
{
	int hit = LightProbe_Walk (world, world->nodes, start, end, ds, dt);
	*surfidx = hit > 0 ? hit : 0;
	return hit > 0;
}

#endif
