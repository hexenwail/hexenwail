/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026  Contributors of the uHexen2 project
 * Frozen before the render_vis port. */

/* engine/hexen2/render.h */
static inline qboolean R_BeyondFarClip (const float bounds[6], const vec3_t eye, float clip_sq)
{
	vec3_t delta;
	int i;

	for (i = 0; i < 3; i++)
		delta[i] = eye[i] - CLAMP (bounds[i], eye[i], bounds[i+3]);
	return DotProduct (delta, delta) > clip_sq;
}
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

#ifdef GLQUAKE

/* engine/hexen2/gl_rmain.c */
static int SignbitsForPlane (mplane_t *out)
{
	int	bits, j;

	// for fast box on planeside test

	bits = 0;
	for (j = 0; j < 3; j++)
	{
		if (out->normal[j] < 0)
			bits |= 1<<j;
	}
	return bits;
}

static void TurnVector (vec3_t out, const vec3_t forward, const vec3_t side, float angle)
{
	float	scale_forward, scale_side;

	scale_forward = cos(angle * M_PI / 180.0);
	scale_side = sin(angle * M_PI / 180.0);

	out[0] = scale_forward*forward[0] + scale_side*side[0];
	out[1] = scale_forward*forward[1] + scale_side*side[1];
	out[2] = scale_forward*forward[2] + scale_side*side[2];
}

void R_BuildFrustum (const vec3_t origin, const vec3_t pn, const vec3_t right,
		     const vec3_t up, float fov_x, float fov_y, mplane_t out[4])
{
	int		i;

	if (fov_x == 90)
	{
		// front side is visible
		VectorAdd (pn, right, out[0].normal);
		VectorSubtract (pn, right, out[1].normal);
		VectorAdd (pn, up, out[2].normal);
		VectorSubtract (pn, up, out[3].normal);
	}
	else
	{
		TurnVector(out[0].normal, pn, right, fov_x/2 - 90);	// left plane
		TurnVector(out[1].normal, pn, right, 90 - fov_x/2);	// right plane
		TurnVector(out[2].normal, pn, up,    90 - fov_y/2);	// bottom plane
		TurnVector(out[3].normal, pn, up,    fov_y/2 - 90);	// top plane
	}

	for (i = 0; i < 4; i++)
	{
		out[i].type = PLANE_ANYZ;
		out[i].dist = DotProduct (origin, out[i].normal);
		out[i].signbits = SignbitsForPlane (&out[i]);
	}
}

qboolean R_CullBox (vec3_t mins, vec3_t maxs)
{
	int		i;

	for (i = 0; i < 4; i++)
	{
		/* As in Ironwail, only the corner farthest along the normal
		 * matters. A box touching the plane must remain visible. */
		const mplane_t *p = &frustum[i];
		vec3_t corner;

		corner[0] = (p->signbits & 1) ? mins[0] : maxs[0];
		corner[1] = (p->signbits & 2) ? mins[1] : maxs[1];
		corner[2] = (p->signbits & 4) ? mins[2] : maxs[2];
		if (DotProduct (p->normal, corner) < p->dist)
			return true;
	}
	return false;
}

/* engine/h2shared/gl_worldcull.c */
static void WC_MarkLeaves (const qmodel_t *m)
{
	qboolean oldsky = r_oldskyleaf.integer != 0;
	qboolean same_pvs = wc_last_leaf && wc_visframe == r_visframecount && wc_last_oldskyleaf == oldsky;
	float clip_sq = r_farclip.value * r_farclip.value;
	const float *bounds = m->nodes->minmaxs;
	vec3_t farthest;
	qboolean whole_world;
	int i;

	if (same_pvs && wc_last_clip_sq == clip_sq && VectorCompare (wc_last_origin, r_origin))
		return;

	for (i = 0; i < 3; i++)
		farthest[i] = q_max (r_origin[i] - bounds[i], bounds[i+3] - r_origin[i]);
	whole_world = DotProduct (farthest, farthest) <= clip_sq;

	/* Keep the verifier's inputs current even when reusing the mask. */
	wc_last_clip_sq = clip_sq;
	VectorCopy (r_origin, wc_last_origin);
	if (same_pvs && whole_world && wc_last_whole_world)
		return;

	memset (vis_bits, 0, vis_bytes);
	for (i = 1; i <= m->numleafs; i++)
	{
		const mleaf_t *leaf = &m->leafs[i];
		if (leaf->visframe == r_visframecount && (oldsky || leaf->contents != CONTENTS_SKY) &&
		    (whole_world || !R_BeyondFarClip (leaf->minmaxs, r_origin, clip_sq)))
			vis_bits[i >> 5] |= 1u << (i & 31);
	}
	wc_visframe = r_visframecount;
	wc_last_oldskyleaf = oldsky;
	wc_last_novis = r_novis.integer != 0;
	wc_last_whole_world = whole_world;
}

/* engine/h2shared/gl_refrag.c */
void R_StoreEfrags (efrag_t **ppefrag)
{
	entity_t	*pent;
	qmodel_t	*clmodel;
	efrag_t		*pefrag;

	while ((pefrag = *ppefrag) != NULL)
	{
		pent = pefrag->entity;
		clmodel = pent->model;

		switch (clmodel->type)
		{
		case mod_alias:
		case mod_brush:
		case mod_sprite:
			pent = pefrag->entity;

			if ((pent->visframe != r_framecount) &&
				(cl_numvisedicts < MAX_VISEDICTS))
			{
				cl_visedicts[cl_numvisedicts++] = pent;

			// mark that we've recorded this entity for this frame
				pent->visframe = r_framecount;
			}

			ppefrag = &pefrag->leafnext;
			break;

		default:
			Sys_Error ("%s: Bad entity type %d\n", __thisfunc__, clmodel->type);
		}
	}
}

/* engine/hexen2/gl_rsurf.c */
static void R_RecursiveWorldNode (mnode_t *node)
{
	int		c, side;
	mplane_t	*plane;
	msurface_t	*surf, **mark;
	mleaf_t		*pleaf;
	double		dot;

	if (node->contents == CONTENTS_SOLID)
		return;

	if (node->visframe != r_visframecount)
		return;
	if (R_CullBox (node->minmaxs, node->minmaxs+3))
		return;

	if (R_BeyondFarClip (node->minmaxs, r_origin, r_farclip.value * r_farclip.value))
		return;

	if (node->contents < 0)
	{
		pleaf = (mleaf_t *)node;
		mark = pleaf->firstmarksurface;
		c = pleaf->nummarksurfaces;
		/* r_oldskyleaf 0 (default, and upstream's) skips the surfaces of
		 * a CONTENTS_SKY leaf.  Those faces bound the sky volume, which
		 * the player cannot stand inside, and every one of them that is
		 * visible from playable space is also referenced by the leaf on
		 * the other side of it -- so this drops work, not geometry.  1
		 * restores the pre-FitzQuake behaviour for a map that turns out
		 * to depend on it.  uhexen2-a5nn.11.
		 * The compute path applies the same rule to its leaf mask. */
		if (pleaf->contents == CONTENTS_SKY && !r_oldskyleaf.integer)
			c = 0;
		if (c)
		{
			do
			{
				(*mark)->visframe = r_framecount;
				mark++;
			} while (--c);
		}
		if (pleaf->efrags)
			R_StoreEfrags (&pleaf->efrags);
		return;
	}

	plane = node->plane;
	switch (plane->type)
	{
	case PLANE_X: dot = modelorg[0] - plane->dist; break;
	case PLANE_Y: dot = modelorg[1] - plane->dist; break;
	case PLANE_Z: dot = modelorg[2] - plane->dist; break;
	default: dot = DotProduct(modelorg, plane->normal) - plane->dist; break;
	}
	side = (dot >= 0) ? 0 : 1;

	R_RecursiveWorldNode (node->children[side]);

	c = node->numsurfaces;
	if (c)
	{
		surf = cl.worldmodel->surfaces + node->firstsurface;
		if (dot < 0 -BACKFACE_EPSILON)
			side = SURF_PLANEBACK;
		else if (dot > BACKFACE_EPSILON)
			side = 0;

		for ( ; c ; c--, surf++)
		{
			if (surf->visframe != r_framecount)
				continue;
			/* Skip the BSP-side backface cull for SURF_DRAWTURB
			 * (water / lava / slime / teleporter) and SURF_UNDERWATER —
			 * these are always added to the texturechain regardless of
			 * which side the camera is on.  Bare `dot < 0` flips sign
			 * frame-to-frame when the camera is co-planar with the
			 * surface (player standing at lava waterline / head-bob),
			 * which used to drop the entire liquid chain for one frame
			 * and showed straight through to the lake bottom.
			 * uhexen2-w01k. */
			if (!(surf->flags & (SURF_UNDERWATER | SURF_DRAWTURB)) &&
			    ((dot < 0) ^ !!(surf->flags & SURF_PLANEBACK)))
				continue;
			/* uhexen2-iihz: pre-rebuild here, BEFORE R_UpdateLightmaps
			 * at the top of R_DrawWorld flushes dirty rects.  Without
			 * this, dlight rebuilds happened during DrawTextureChains
			 * AFTER R_DispatchWorldCull / R_DrawWorldCulled already drew
			 * with stale atlas pixels — so the just-expired lightning
			 * dlight was visible for one extra frame, and gl_overbright's
			 * shader *2 amplified the latched-in clamp into a sticky
			 * bright patch.  The gate is cheap and only does work when
			 * the surf is dlight-dirty or had a lightstyle change. */
			R_LightmapRebuildIfDirty (surf);
			if (!mirror || surf->texinfo->texture != cl.worldmodel->textures[mirrortexturenum])
			{
				surf->texturechain = surf->texinfo->texture->texturechain;
				surf->texinfo->texture->texturechain = surf;
			}
		}
	}

	R_RecursiveWorldNode (node->children[!side]);
}

/* R_DrawWorld, at the backend boundary. */
static int WorldPass (void)
{
	int gpu_cull_active = R_WorldCullAvailable() && r_gpucull.integer &&
			  lm_atlas_enabled && lm_atlas_texture &&
			  r_drawworld.integer && !mirror && !r_waterpass &&
			  !(mirrortexturenum >= 0 && r_mirroralpha.value != 1.0 &&
			    !gl_cull.integer);
	if (gpu_cull_active)
		return VIS_DISPATCH;
	else if (!mirror && !r_waterpass)
		return VIS_FORGET;
	return VIS_KEEP;
}
#else

/* engine/hexen2/r_misc.c */

/* engine/h2shared/r_efrag.c */
void R_SplitEntityOnNode2 (mnode_t *node)
{
	mplane_t	*splitplane;
	int			sides;

	if (node->visframe != r_visframecount)
		return;

	if (node->contents < 0)
	{
		if (node->contents != CONTENTS_SOLID)
			r_pefragtopnode = node;	// we've reached a non-solid leaf, so it's
						// visible and not BSP clipped
		return;
	}

	splitplane = node->plane;
	sides = BOX_ON_PLANE_SIDE(r_emins, r_emaxs, splitplane);

	if (sides == 3)
	{
	// remember first splitter
		r_pefragtopnode = node;
		return;
	}

// not split yet; recurse down the contacted side
	if (sides & 1)
		R_SplitEntityOnNode2 (node->children[0]);
	else
		R_SplitEntityOnNode2 (node->children[1]);
}
void R_TransformFrustum (void)
{
	int		i;
	vec3_t	v, v2;

	for (i = 0 ; i < 4 ; i++)
	{
		v[0] = screenedge[i].normal[2];
		v[1] = -screenedge[i].normal[0];
		v[2] = screenedge[i].normal[1];

		v2[0] = v[1]*vright[0] + v[2]*vup[0] + v[0]*vpn[0];
		v2[1] = v[1]*vright[1] + v[2]*vup[1] + v[0]*vpn[1];
		v2[2] = v[1]*vright[2] + v[2]*vup[2] + v[0]*vpn[2];

		VectorCopy (v2, view_clipplanes[i].normal);

		view_clipplanes[i].dist = DotProduct (modelorg, v2);
	}
}

static void R_SetUpFrustumIndexes (void)
{
	int		i, j, *pindex;

	pindex = r_frustum_indexes;

	for (i = 0 ; i < 4 ; i++)
	{
		for (j = 0 ; j < 3 ; j++)
		{
			if (view_clipplanes[i].normal[j] < 0)
			{
				pindex[j] = j;
				pindex[j+3] = j+3;
			}
			else
			{
				pindex[j] = j+3;
				pindex[j+3] = j;
			}
		}

	// FIXME: do just once at start
		pfrustum_indexes[i] = pindex;
		pindex += 6;
	}
}

/* engine/hexen2/r_main.c */
static int R_BmodelCheckBBox (qmodel_t *clmodel, float *minmaxs)
{
	int		i, *pindex, clipflags;
	vec3_t		acceptpt, rejectpt;
	double		d;

	clipflags = 0;

	if (currententity->angles[0] || currententity->angles[1]
		|| currententity->angles[2])
	{
		for (i = 0; i < 4; i++)
		{
			d = DotProduct (currententity->origin, view_clipplanes[i].normal);
			d -= view_clipplanes[i].dist;

			if (d <= -clmodel->radius)
				return BMODEL_FULLY_CLIPPED;

			if (d <= clmodel->radius)
				clipflags |= (1<<i);
		}
	}
	else
	{
		for (i = 0; i < 4; i++)
		{
		// generate accept and reject points
		// FIXME: do with fast look-ups or integer tests based on the sign bit
		// of the floating point values

			pindex = pfrustum_indexes[i];

			rejectpt[0] = minmaxs[pindex[0]];
			rejectpt[1] = minmaxs[pindex[1]];
			rejectpt[2] = minmaxs[pindex[2]];

			d = DotProduct (rejectpt, view_clipplanes[i].normal);
			d -= view_clipplanes[i].dist;

			if (d <= 0)
				return BMODEL_FULLY_CLIPPED;

			acceptpt[0] = minmaxs[pindex[3+0]];
			acceptpt[1] = minmaxs[pindex[3+1]];
			acceptpt[2] = minmaxs[pindex[3+2]];

			d = DotProduct (acceptpt, view_clipplanes[i].normal);
			d -= view_clipplanes[i].dist;

			if (d <= 0)
				clipflags |= (1<<i);
		}
	}

	return clipflags;
}

static void ScreenEdges (void)
{
	int i;
	screenedge[0].normal[0] = -1.0 / (xOrigin*r_refdef.horizontalFieldOfView);
	screenedge[0].normal[1] = 0;
	screenedge[0].normal[2] = 1;
	screenedge[0].type = PLANE_ANYZ;

// right side clip
	screenedge[1].normal[0] = 1.0 / ((1.0-xOrigin)*r_refdef.horizontalFieldOfView);
	screenedge[1].normal[1] = 0;
	screenedge[1].normal[2] = 1;
	screenedge[1].type = PLANE_ANYZ;

// top side clip
	screenedge[2].normal[0] = 0;
	screenedge[2].normal[1] = -1.0 / (yOrigin*verticalFieldOfView);
	screenedge[2].normal[2] = 1;
	screenedge[2].type = PLANE_ANYZ;

// bottom side clip
	screenedge[3].normal[0] = 0;
	screenedge[3].normal[1] = 1.0 / ((1.0-yOrigin)*verticalFieldOfView);
	screenedge[3].normal[2] = 1;
	screenedge[3].type = PLANE_ANYZ;

	for (i = 0; i < 4; i++)
		VectorNormalize (screenedge[i].normal);
}

/* engine/h2shared/r_efrag.c */
void R_StoreEfrags (efrag_t **ppefrag)
{
	entity_t	*pent;
	qmodel_t	*clmodel;
	efrag_t		*pefrag;

	while ((pefrag = *ppefrag) != NULL)
	{
		pent = pefrag->entity;
		clmodel = pent->model;

		switch (clmodel->type)
		{
		case mod_alias:
		case mod_brush:
		case mod_sprite:
			pent = pefrag->entity;

			if ((pent->visframe != r_framecount) &&
				(cl_numvisedicts < MAX_VISEDICTS))
			{
				cl_visedicts[cl_numvisedicts++] = pent;

			// mark that we've recorded this entity for this frame
				pent->visframe = r_framecount;
			}

			ppefrag = &pefrag->leafnext;
			break;

		default:
			Sys_Error ("%s: Bad entity type %d", __thisfunc__, clmodel->type);
		}
	}
}

/* engine/h2shared/r_bsp.c */
static void R_RecursiveWorldNode (mnode_t *node, int clipflags, qboolean drawworld)
{
	int			i, c, side, *pindex;
	vec3_t		acceptpt, rejectpt;
	mplane_t	*plane;
	msurface_t	*surf, **mark;
	mleaf_t		*pleaf;
	double		d, dot;

	if (node->contents == CONTENTS_SOLID)
		return;		// solid

	if (node->visframe != r_visframecount)
		return;

// cull the clipping planes if not trivial accept
// FIXME: the compiler is doing a lousy job of optimizing
//	  here; it could be twice as fast in ASM
	if (clipflags)
	{
		for (i = 0 ; i < 4 ; i++)
		{
			if (! (clipflags & (1<<i)) )
				continue;	// don't need to clip against it

		// generate accept and reject points
		// FIXME: do with fast look-ups or integer tests based
		//	  on the sign bit of the floating point values

			pindex = pfrustum_indexes[i];

			rejectpt[0] = (float)node->minmaxs[pindex[0]];
			rejectpt[1] = (float)node->minmaxs[pindex[1]];
			rejectpt[2] = (float)node->minmaxs[pindex[2]];

			d = DotProduct (rejectpt, view_clipplanes[i].normal);
			d -= view_clipplanes[i].dist;

			if (d <= 0)
				return;

			acceptpt[0] = (float)node->minmaxs[pindex[3+0]];
			acceptpt[1] = (float)node->minmaxs[pindex[3+1]];
			acceptpt[2] = (float)node->minmaxs[pindex[3+2]];

			d = DotProduct (acceptpt, view_clipplanes[i].normal);
			d -= view_clipplanes[i].dist;

			if (d >= 0)
				clipflags &= ~(1<<i);	// node is entirely on screen
		}
	}

#ifdef WEBSOFT
	if (R_BeyondFarClip (node->minmaxs, r_origin, r_farclip.value * r_farclip.value))
		return;
#endif

// if a leaf node, draw stuff
	if (node->contents < 0)
	{
		pleaf = (mleaf_t *)node;

		// Skip only sky leaf marks; ordinary leaves still mark shared faces.
		if (drawworld && pleaf->nummarksurfaces &&
		    (pleaf->contents != CONTENTS_SKY || r_oldskyleaf.integer))
		{
			mark = pleaf->firstmarksurface;
			c = pleaf->nummarksurfaces;
			do
			{
				(*mark)->visframe = r_framecount;
				mark++;
			} while (--c);
		}

	// deal with model fragments in this leaf
		if (pleaf->efrags)
		{
			R_StoreEfrags (&pleaf->efrags);
		}

		pleaf->key = r_currentkey;
		r_currentkey++;	// all bmodels in a leaf share the same key
	}
	else
	{
	// node is just a decision point, so go down the apropriate sides
	// find which side of the node we are on
		plane = node->plane;

		switch (plane->type)
		{
		case PLANE_X:
			dot = modelorg[0] - plane->dist;
			break;
		case PLANE_Y:
			dot = modelorg[1] - plane->dist;
			break;
		case PLANE_Z:
			dot = modelorg[2] - plane->dist;
			break;
		default:
			dot = DotProduct (modelorg, plane->normal) - plane->dist;
			break;
		}

		if (dot >= 0)
			side = 0;
		else
			side = 1;

	// recurse down the children, front side first
		R_RecursiveWorldNode (node->children[side], clipflags, drawworld);

	// draw stuff
		c = node->numsurfaces;

		if (drawworld && c)
		{
			surf = cl.worldmodel->surfaces + node->firstsurface;

			if (dot < -BACKFACE_EPSILON)
			{
				do
				{
					if ((surf->flags & SURF_PLANEBACK) &&
						(surf->visframe == r_framecount))
					{
#if 0
						if (r_drawpolys)
						{
							if (r_worldpolysbacktofront)
							{
								if (numbtofpolys < MAX_BTOFPOLYS)
								{
									pbtofpolys[numbtofpolys].clipflags = clipflags;
									pbtofpolys[numbtofpolys].psurf = surf;
									numbtofpolys++;
								}
							}
							else
							{
								R_RenderPoly (surf, clipflags);
							}
						}
						else
#endif
						{
							R_RenderFace (surf, clipflags);
						}
					}

					surf++;
				} while (--c);
			}
			else if (dot > BACKFACE_EPSILON)
			{
				do
				{
					if (!(surf->flags & SURF_PLANEBACK) &&
						(surf->visframe == r_framecount))
					{
#if 0
						if (r_drawpolys)
						{
							if (r_worldpolysbacktofront)
							{
								if (numbtofpolys < MAX_BTOFPOLYS)
								{
									pbtofpolys[numbtofpolys].clipflags = clipflags;
									pbtofpolys[numbtofpolys].psurf = surf;
									numbtofpolys++;
								}
							}
							else
							{
								R_RenderPoly (surf, clipflags);
							}
						}
						else
#endif
						{
							R_RenderFace (surf, clipflags);
						}
					}

					surf++;
				} while (--c);
			}
		}

	// Keep brush model ordering keys unchanged even when hiding world faces.
		if (node->numsurfaces)
			r_currentkey++;

	// recurse down the back side
		R_RecursiveWorldNode (node->children[!side], clipflags, drawworld);
	}
}
#endif
