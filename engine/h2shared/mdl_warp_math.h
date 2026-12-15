/*
 * mdl_warp_math.h -- which alias models r_softemu_mdl_warp leaves alone
 *
 * Header-only and dependency-free, like cl_muzzle_math.h, so
 * engine/tests/mdl_warp_test.c can pin both the measurement and the rule
 * without linking the client.
 *
 * r_softemu_mdl_warp draws model textures affinely, as the 1997 software
 * rasteriser did.  The swim that produces grows with a triangle's size and
 * depth spread on screen: on a creature, whose triangles are small, it is the
 * intended wobble; on a scenery plane built as a .mdl it is the whole texture
 * sliding across the surface as the view turns.  Storm over Thyrion's
 * fog_90.mdl is the reported case: 18 triangles over a 576x1152 floor, median
 * longest edge 813 units, the gray mist in demo1's portal chamber.
 *
 * Each model carries two numbers measured at load from pose 0 with the header
 * scale applied (MdlWarp_Measure):
 *   size  the median over its triangles of each triangle's longest edge.  The
 *         median, so a few long slivers (a cape, a spear, a fence rail) do not
 *         make a creature look like scenery, and a plane is long throughout.
 *   flat  smallest bounding-box extent over largest.  0 for a perfect plane.
 * and MdlWarp_Exempt keeps perspective-correct mapping for
 *   size > MDLWARP_MAX_TRI_EDGE, any shape, or
 *   size > MDLWARP_MAX_FLAT_TRI_EDGE and flat <= MDLWARP_FLAT, a sheet:
 *         a floor or wall quad is affine mapping's worst case (seen
 *         obliquely, one triangle spans a large depth range), so sheets
 *         are exempted at half the size.
 *
 * The thresholds come from measuring 1025 models: retail data1 pak0/pak1,
 * portals pak3 and SoT's models/.
 *   - Every creature, player class, boss and mount has a size of 15 or less
 *     (boss/chaosorb 14.2, golem_b 13.3, bigeido 10.5, paladin 5.4) and a
 *     flatness of 0.3 or more: none is a sheet.
 *   - Props run on from there with no gap (chest1 31.8, tree2 57, bellring
 *     68), so size alone cannot stop at "not a creature" without taking
 *     every chest and throne; 64 is four times the largest creature.  Props
 *     over 64 (bellring, SoT's windows and big trees, 64.5-72) lose the
 *     effect along with the planes.
 *   - Sheets over 32 (twice the largest creature): SoT bloodpool1 53,
 *     curtains 38-51, shards 33-51, retail ball 49, fence 46, powersh 40.
 *   - Exempt by size: SoT fog, ray, glow and rockwall planes (100-813),
 *     retail boss/shaft 297, megaweb 293, boss/circle 106, star 97, blast 89.
 */
#ifndef H2_MDL_WARP_MATH_H
#define H2_MDL_WARP_MATH_H

#include <math.h>
#include <stddef.h>
#include <stdlib.h>

#define MDLWARP_MAX_TRI_EDGE		64.0f
#define MDLWARP_MAX_FLAT_TRI_EDGE	32.0f
#define MDLWARP_FLAT			(1.0f / 16.0f)

/* Hexen II drawflags scale types (quakedef.h SCALE_TYPE_*), repeated so this
 * header stays dependency-free; the test pins them against quakedef.h. */
#define MDLWARP_SCALE_TYPE_MASK		24
#define MDLWARP_SCALE_TYPE_UNIFORM	0
#define MDLWARP_SCALE_TYPE_XYONLY	8
#define MDLWARP_SCALE_TYPE_ZONLY	16

typedef struct
{
	float	size;	/* median longest triangle edge, model units */
	float	flat;	/* min bbox extent / max bbox extent; 1 when unmeasured */
} mdlwarp_measure_t;

static inline int MdlWarp_CmpFloat (const void *a, const void *b)
{
	float	x = *(const float *)a, y = *(const float *)b;
	return (x > y) - (x < y);
}

/* Longest of a triangle's three edges.  Points are plain float[3]. */
static inline float MdlWarp_LongestEdge (const float *a, const float *b, const float *c)
{
	float	d0[3], d1[3], d2[3], l0, l1, l2;
	int	i;

	for (i = 0; i < 3; i++)
	{
		d0[i] = b[i] - a[i];
		d1[i] = c[i] - b[i];
		d2[i] = a[i] - c[i];
	}
	l0 = d0[0]*d0[0] + d0[1]*d0[1] + d0[2]*d0[2];
	l1 = d1[0]*d1[0] + d1[1]*d1[1] + d1[2]*d1[2];
	l2 = d2[0]*d2[0] + d2[1]*d2[1] + d2[2]*d2[2];
	if (l1 > l0) l0 = l1;
	if (l2 > l0) l0 = l2;
	return sqrtf(l0);
}

/* Median of edges[0..n-1], which it sorts in place.  0 for n <= 0, so a model
 * with no triangles never counts as large.  An even count takes the mean of
 * the two middle values. */
static inline float MdlWarp_Median (float *edges, int n)
{
	if (n <= 0)
		return 0.0f;
	qsort(edges, (size_t)n, sizeof(*edges), MdlWarp_CmpFloat);
	if (n & 1)
		return edges[n / 2];
	return 0.5f * (edges[n / 2 - 1] + edges[n / 2]);
}

/*
 * Measure one pose of a .mdl.  The engine's own structs are passed as bytes
 * and strides so this header needs none of them:
 *   verts    the pose's first trivertx_t; xyz are its first three bytes,
 *            one vertex every vstride bytes
 *   idx      the first triangle's vertindex[0] (unsigned short[3]), one
 *            triangle every istride bytes
 *   scale, origin  the header's scale and scale_origin: model units are
 *            byte * scale + origin, as Mod_LoadAliasFrame transforms them
 *   scratch  room for numtris floats
 * A triangle naming a vertex outside [0, numverts) is skipped, not trusted.
 */
static inline mdlwarp_measure_t MdlWarp_Measure (const unsigned char *verts, size_t vstride,
		int numverts, const unsigned char *idx, size_t istride, int numtris,
		const float *scale, const float *origin, float *scratch)
{
	mdlwarp_measure_t	m;
	float	mn[3], mx[3], ext[3], p[3][3];
	int	t, k, j, n = 0;

	m.size = 0.0f;
	m.flat = 1.0f;
	if (!verts || !idx || numverts < 1 || numtris < 1)
		return m;

	for (j = 0; j < 3; j++)
	{
		mn[j] = mx[j] = verts[j] * scale[j] + origin[j];
	}
	for (k = 1; k < numverts; k++)
	{
		const unsigned char	*v = verts + (size_t)k * vstride;

		for (j = 0; j < 3; j++)
		{
			float	c = v[j] * scale[j] + origin[j];
			if (c < mn[j]) mn[j] = c;
			if (c > mx[j]) mx[j] = c;
		}
	}

	for (t = 0; t < numtris; t++)
	{
		const unsigned short	*tri = (const unsigned short *)(idx + (size_t)t * istride);

		for (k = 0; k < 3; k++)
		{
			int			vi = tri[k];
			const unsigned char	*v;

			if (vi >= numverts)
				break;
			v = verts + (size_t)vi * vstride;
			for (j = 0; j < 3; j++)
				p[k][j] = v[j] * scale[j] + origin[j];
		}
		if (k < 3)
			continue;
		scratch[n++] = MdlWarp_LongestEdge(p[0], p[1], p[2]);
	}
	m.size = MdlWarp_Median(scratch, n);

	for (j = 0; j < 3; j++)
		ext[j] = mx[j] - mn[j];
	{
		float	lo = ext[0], hi = ext[0];

		for (j = 1; j < 3; j++)
		{
			if (ext[j] < lo) lo = ext[j];
			if (ext[j] > hi) hi = ext[j];
		}
		m.flat = (hi > 0.0f) ? lo / hi : 1.0f;
	}
	return m;
}

/* The factor the entity's scale applies to triangle size.  e->scale is the
 * raw network byte; 0 and 100 both mean 1.0 (gl_rmain.c's entScale).  Only a
 * uniform scale is applied: XYONLY and ZONLY stretch some axes and not
 * others, and a median edge length does not say which axes its edges lie
 * along, so those are measured at the model's own size. */
static inline float MdlWarp_EntScale (int scale, int drawflags)
{
	if (scale == 0 || scale == 100)
		return 1.0f;
	/* XYONLY (8) or ZONLY (16).  Both bits (24) is undefined and the
	 * renderer reads it as uniform (#174 f), so this does too. */
	switch (drawflags & MDLWARP_SCALE_TYPE_MASK)
	{
	case MDLWARP_SCALE_TYPE_XYONLY:
	case MDLWARP_SCALE_TYPE_ZONLY:
		return 1.0f;
	default:
		break;
	}
	return (float)scale / 100.0f;
}

/* True when this model, drawn with this entity scale, keeps
 * perspective-correct texture mapping even with r_softemu_mdl_warp on. */
static inline int MdlWarp_Exempt (mdlwarp_measure_t m, int ent_scale, int drawflags)
{
	float	s = m.size * MdlWarp_EntScale(ent_scale, drawflags);

	if (s > MDLWARP_MAX_TRI_EDGE)
		return 1;
	return m.flat <= MDLWARP_FLAT && s > MDLWARP_MAX_FLAT_TRI_EDGE;
}

#endif /* H2_MDL_WARP_MATH_H */
