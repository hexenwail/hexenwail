/* bspx_lightgrid.h -- BSPX LIGHTGRID_OCTREE loader and trilinear sampler
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

/*
 * FTEQW BSPX LIGHTGRID_OCTREE (specs/bspx.txt; written by ericw-tools
 * light -bspx) stores a sparse 3D octree of multi-style RGB ambient samples:
 *
 *	float    step[3];
 *	int32    size[3];
 *	float    mins[3];
 *	uint8    numstyles;   // misaligns everything that follows
 *	uint32   rootnode;
 *	uint32   numnodes;
 *	struct { uint32 mid[3]; uint32 child[8]; } nodes[numnodes];
 *	uint32   numleafs;
 *	struct {
 *		int32 mins[3];
 *		int32 size[3];
 *		// size[0]*size[1]*size[2] cells (X fastest, then Y, then Z):
 *		//   uint8 stylecount;  // 0xff = missing / occluded cell
 *		//   struct { uint8 style; uint8 rgb[3]; } [stylecount];
 *	} leafs[numleafs];
 *
 * Self-contained with no engine dependencies so unit tests and all renderers
 * (GL, GLES/WebGL2, SDL_GPU, WEBSOFT) share the exact same parser and sampler.
 */

#ifndef BSPX_LIGHTGRID_H
#define BSPX_LIGHTGRID_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define BSPX_LGNODE_LEAF	(1u << 31)
#define BSPX_LGNODE_MISSING	(1u << 30)
#define BSPX_LG_MAX_DEPTH	128u
#define BSPX_LG_MAX_BYTES	(32u * 1024u * 1024u)

typedef struct bspxlgnode_s
{
	uint32_t	mid[3];
	uint32_t	child[8];
} bspxlgnode_t;

typedef struct bspxlgsamp_s
{
	unsigned char	style;
	unsigned char	rgb[3];
} bspxlgsamp_t;

typedef struct bspxlgleaf_s
{
	int		mins[3];
	unsigned int	size[3];
	unsigned int	numstyles;
	bspxlgsamp_t	*rgbvalues;
} bspxlgleaf_t;

typedef struct bspxlightgrid_s
{
	float		mins[3];
	float		gridscale[3];	/* 1.0f / step[i] */
	unsigned int	count[3];	/* grid dimensions in cells */
	uint32_t	rootnode;
	uint32_t	numnodes;
	uint32_t	numleafs;
	bspxlgnode_t	*nodes;
	bspxlgleaf_t	*leafs;
} bspxlightgrid_t;

typedef struct
{
	const unsigned char	*data;
	size_t			ofs;
	size_t			size;
	int			error;
} bspx_lg_rctx_t;

static inline unsigned char bspx_lg_u8 (bspx_lg_rctx_t *ctx)
{
	if (ctx->ofs >= ctx->size)
	{
		ctx->error = 1;
		return 0;
	}
	return ctx->data[ctx->ofs++];
}

static inline uint32_t bspx_lg_u32 (bspx_lg_rctx_t *ctx)
{
	const unsigned char	*p;

	if (ctx->size - ctx->ofs < 4u)
	{
		ctx->error = 1;
		return 0;
	}
	p = ctx->data + ctx->ofs;
	ctx->ofs += 4u;
	return (uint32_t)p[0] |
	       ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static inline int32_t bspx_lg_i32 (bspx_lg_rctx_t *ctx)
{
	return (int32_t)bspx_lg_u32 (ctx);
}

static inline float bspx_lg_f32 (bspx_lg_rctx_t *ctx)
{
	uint32_t	u = bspx_lg_u32 (ctx);
	float		f;

	memcpy (&f, &u, sizeof(f));
	return f;
}

static inline int bspx_lg_skip (bspx_lg_rctx_t *ctx, size_t n)
{
	if (n > ctx->size - ctx->ofs)
	{
		ctx->error = 1;
		return 0;
	}
	ctx->ofs += n;
	return 1;
}

static inline int bspx_lg_valid_ref (uint32_t ref, uint32_t numnodes, uint32_t numleafs)
{
	if (ref == BSPX_LGNODE_MISSING)
		return 1;
	if (ref & BSPX_LGNODE_MISSING)
		return 0;
	if (ref & BSPX_LGNODE_LEAF)
		return (ref & ~BSPX_LGNODE_LEAF) < numleafs;
	return ref < numnodes;
}

/* Parse and validate a BSPX LIGHTGRID_OCTREE lump.
 * All validation completes before alloc_fn is called, so malformed lumps never
 * consume Hunk/heap memory.  Returns NULL on any invalid or truncated lump. */
static inline bspxlightgrid_t *BSPX_LightGridParse (const unsigned char *data, size_t size,
					     void *(*alloc_fn)(size_t, void *),
					     void *alloc_ctx)
{
	bspx_lg_rctx_t	ctx;
	float		step[3], gridscale[3], mins[3];
	int32_t		gridsize[3];
	uint32_t	rootnode, numnodes, numleafs, i, j;
	size_t		nodestart, leafstart;
	uint64_t	total_samples = 0, max_samples, bytes;
	bspxlightgrid_t	*grid;
	bspxlgsamp_t	*samp;

	/* Header (36) + numstyles (1) + rootnode (4) + numnodes (4) + numleafs (4) */
	if (!data || !alloc_fn || size < 49u)
		return NULL;

	ctx.data = data;
	ctx.ofs = 0;
	ctx.size = size;
	ctx.error = 0;

	for (j = 0; j < 3u; j++)
		step[j] = bspx_lg_f32 (&ctx);
	for (j = 0; j < 3u; j++)
		gridsize[j] = bspx_lg_i32 (&ctx);
	for (j = 0; j < 3u; j++)
		mins[j] = bspx_lg_f32 (&ctx);
	if (ctx.error)
		return NULL;

	for (j = 0; j < 3u; j++)
	{
		if (!isfinite (step[j]) || step[j] <= 0.0f)
			return NULL;
		gridscale[j] = 1.0f / step[j];
		if (!isfinite (gridscale[j]) || gridscale[j] <= 0.0f)
			return NULL;
		if (gridsize[j] <= 0)
			return NULL;
		if (!isfinite (mins[j]))
			return NULL;
	}

	/* Header numstyles byte (misaligns the rest of the lump); per-leaf max
	 * stylecount is computed directly from the leaf payloads. */
	(void)bspx_lg_u8 (&ctx);
	rootnode = bspx_lg_u32 (&ctx);
	numnodes = bspx_lg_u32 (&ctx);
	if (ctx.error)
		return NULL;

	if (numnodes > (ctx.size - ctx.ofs) / 44u ||
	    numnodes > BSPX_LG_MAX_BYTES / sizeof(bspxlgnode_t))
		return NULL;
	nodestart = ctx.ofs;
	ctx.ofs += (size_t)numnodes * 44u;

	numleafs = bspx_lg_u32 (&ctx);
	if (ctx.error)
		return NULL;
	if (numleafs == 0u ||
	    numleafs > (ctx.size - ctx.ofs) / 24u ||
	    numleafs > BSPX_LG_MAX_BYTES / sizeof(bspxlgleaf_t))
		return NULL;

	if (!bspx_lg_valid_ref (rootnode, numnodes, numleafs))
		return NULL;

	/* Pass 1: validate every leaf's bounds, exact byte stream, and sample count. */
	leafstart = ctx.ofs;
	max_samples = BSPX_LG_MAX_BYTES / sizeof(bspxlgsamp_t);
	for (i = 0; i < numleafs; i++)
	{
		int32_t		lmins[3], lsize[3];
		uint64_t	rem, xy, ncells, c, leaf_samps;
		unsigned int	ms = 1u;

		for (j = 0; j < 3u; j++)
			lmins[j] = bspx_lg_i32 (&ctx);
		for (j = 0; j < 3u; j++)
			lsize[j] = bspx_lg_i32 (&ctx);
		if (ctx.error)
			return NULL;

		for (j = 0; j < 3u; j++)
		{
			if (lsize[j] <= 0 || lmins[j] < 0)
				return NULL;
			if ((uint64_t)(uint32_t)lmins[j] + (uint64_t)(uint32_t)lsize[j] >
			    (uint64_t)(uint32_t)gridsize[j])
				return NULL;
		}

		rem = (uint64_t)(ctx.size - ctx.ofs);
		if ((uint64_t)(uint32_t)lsize[0] > rem)
			return NULL;
		xy = (uint64_t)(uint32_t)lsize[0] * (uint64_t)(uint32_t)lsize[1];
		if (xy > rem)
			return NULL;
		ncells = xy * (uint64_t)(uint32_t)lsize[2];
		if (ncells > rem)
			return NULL;

		for (c = 0; c < ncells; c++)
		{
			unsigned int s = bspx_lg_u8 (&ctx);
			if (ctx.error)
				return NULL;
			if (s == 0xffu)
				continue;
			if (s > ms)
				ms = s;
			if (!bspx_lg_skip (&ctx, (size_t)s * 4u))
				return NULL;
		}

		if (ncells > max_samples / ms)
			return NULL;
		leaf_samps = ncells * ms;
		if (leaf_samps > max_samples - total_samples)
			return NULL;
		total_samples += leaf_samps;
	}

	if (ctx.error || ctx.ofs != ctx.size)
		return NULL;

	/* Validate every node's children before allocating. */
	ctx.ofs = nodestart;
	for (i = 0; i < numnodes; i++)
	{
		if (!bspx_lg_skip (&ctx, 12u))
			return NULL;
		for (j = 0; j < 8u; j++)
		{
			uint32_t ch = bspx_lg_u32 (&ctx);
			if (ctx.error || !bspx_lg_valid_ref (ch, numnodes, numleafs))
				return NULL;
			if (!(ch & (BSPX_LGNODE_LEAF | BSPX_LGNODE_MISSING)) && ch == i)
				return NULL;
		}
	}

	bytes = (uint64_t)sizeof(bspxlightgrid_t) +
		(uint64_t)numleafs * (uint64_t)sizeof(bspxlgleaf_t) +
		(uint64_t)numnodes * (uint64_t)sizeof(bspxlgnode_t) +
		total_samples * (uint64_t)sizeof(bspxlgsamp_t);
	if (bytes > BSPX_LG_MAX_BYTES)
		return NULL;

	grid = (bspxlightgrid_t *)alloc_fn ((size_t)bytes, alloc_ctx);
	if (!grid)
		return NULL;

	grid->leafs = (bspxlgleaf_t *)(grid + 1);
	grid->nodes = numnodes ? (bspxlgnode_t *)(grid->leafs + numleafs) : NULL;
	samp = (bspxlgsamp_t *)((bspxlgnode_t *)(grid->leafs + numleafs) + numnodes);

	for (j = 0; j < 3u; j++)
	{
		grid->mins[j] = mins[j];
		grid->gridscale[j] = gridscale[j];
		grid->count[j] = (unsigned int)gridsize[j];
	}
	grid->rootnode = rootnode;
	grid->numnodes = numnodes;
	grid->numleafs = numleafs;

	/* Pass 2: unpack nodes and compressed leaf payloads. */
	ctx.ofs = nodestart;
	for (i = 0; i < numnodes; i++)
	{
		for (j = 0; j < 3u; j++)
			grid->nodes[i].mid[j] = bspx_lg_u32 (&ctx);
		for (j = 0; j < 8u; j++)
			grid->nodes[i].child[j] = bspx_lg_u32 (&ctx);
	}

	ctx.ofs = leafstart;
	for (i = 0; i < numleafs; i++)
	{
		bspxlgleaf_t	*leaf = &grid->leafs[i];
		size_t		leafdataofs;
		unsigned int	ncells, c, ms = 1u;

		for (j = 0; j < 3u; j++)
			leaf->mins[j] = (int)bspx_lg_i32 (&ctx);
		for (j = 0; j < 3u; j++)
			leaf->size[j] = (unsigned int)bspx_lg_i32 (&ctx);

		ncells = leaf->size[0] * leaf->size[1] * leaf->size[2];
		leafdataofs = ctx.ofs;
		for (c = 0; c < ncells; c++)
		{
			unsigned int s = bspx_lg_u8 (&ctx);
			if (s == 0xffu)
				continue;
			if (s > ms)
				ms = s;
			ctx.ofs += (size_t)s * 4u;
		}
		ctx.ofs = leafdataofs;

		leaf->numstyles = ms;
		leaf->rgbvalues = samp;

		for (c = 0; c < ncells; c++)
		{
			unsigned int s = bspx_lg_u8 (&ctx);
			unsigned int k, dst;

			if (s == 0xffu)
			{
				for (k = 0; k < ms; k++)
				{
					samp[k].style = 0xffu;
					samp[k].rgb[0] = 0;
					samp[k].rgb[1] = 0;
					samp[k].rgb[2] = 0;
				}
			}
			else
			{
				dst = 0;
				for (k = 0; k < s; k++)
				{
					unsigned char st = bspx_lg_u8 (&ctx);
					unsigned char r = bspx_lg_u8 (&ctx);
					unsigned char g = bspx_lg_u8 (&ctx);
					unsigned char b = bspx_lg_u8 (&ctx);

					if (st != 0xffu && dst < ms)
					{
						samp[dst].style = st;
						samp[dst].rgb[0] = r;
						samp[dst].rgb[1] = g;
						samp[dst].rgb[2] = b;
						dst++;
					}
				}
				if (dst == 0)
				{
					/* Valid dark cell (stylecount == 0): keep distinct from
					 * 0xff missing so it still contributes weight. */
					samp[0].style = 0;
					samp[0].rgb[0] = 0;
					samp[0].rgb[1] = 0;
					samp[0].rgb[2] = 0;
					dst = 1;
				}
				for (k = dst; k < ms; k++)
				{
					samp[k].style = 0xffu;
					samp[k].rgb[0] = 0;
					samp[k].rgb[1] = 0;
					samp[k].rgb[2] = 0;
				}
			}
			samp += ms;
		}
	}

	return grid;
}

static inline int BSPX_LightGridSingleCell (const bspxlightgrid_t *grid,
				     int x, int y, int z,
				     const int *stylevalues,
				     int num_stylevalues,
				     float out_rgb[3])
{
	uint32_t		node;
	unsigned int		depth, ux, uy, uz, idx, i;
	const bspxlgleaf_t	*leaf;
	const bspxlgsamp_t	*samp;

	if (x < 0 || y < 0 || z < 0 ||
	    (unsigned int)x >= grid->count[0] ||
	    (unsigned int)y >= grid->count[1] ||
	    (unsigned int)z >= grid->count[2])
		return 0;

	ux = (unsigned int)x;
	uy = (unsigned int)y;
	uz = (unsigned int)z;

	node = grid->rootnode;
	for (depth = 0; !(node & BSPX_LGNODE_LEAF); depth++)
	{
		const bspxlgnode_t *n;

		if (depth >= BSPX_LG_MAX_DEPTH ||
		    (node & BSPX_LGNODE_MISSING) ||
		    node >= grid->numnodes)
			return 0;
		n = &grid->nodes[node];
		node = n->child[((ux >= n->mid[0]) << 2) |
				((uy >= n->mid[1]) << 1) |
				((uz >= n->mid[2]) << 0)];
	}

	if (node & BSPX_LGNODE_MISSING)
		return 0;
	idx = node & ~BSPX_LGNODE_LEAF;
	if (idx >= grid->numleafs)
		return 0;
	leaf = &grid->leafs[idx];

	if (x < leaf->mins[0] || y < leaf->mins[1] || z < leaf->mins[2])
		return 0;
	ux = (unsigned int)(x - leaf->mins[0]);
	uy = (unsigned int)(y - leaf->mins[1]);
	uz = (unsigned int)(z - leaf->mins[2]);
	if (ux >= leaf->size[0] || uy >= leaf->size[1] || uz >= leaf->size[2])
		return 0;

	idx = ux + leaf->size[0] * (uy + leaf->size[1] * uz);
	samp = leaf->rgbvalues + (size_t)idx * leaf->numstyles;
	if (leaf->numstyles == 0 || samp[0].style == 0xffu)
		return 0;

	out_rgb[0] = out_rgb[1] = out_rgb[2] = 0.0f;
	for (i = 0; i < leaf->numstyles; i++)
	{
		unsigned char st = samp[i].style;
		if (st == 0xffu)
			break;
		if ((int)st < num_stylevalues)
		{
			float scale = (float)stylevalues[st] * (1.0f / 256.0f);
			out_rgb[0] += (float)samp[i].rgb[0] * scale;
			out_rgb[1] += (float)samp[i].rgb[1] * scale;
			out_rgb[2] += (float)samp[i].rgb[2] * scale;
		}
	}
	return 1;
}

/* Trilinearly sample the 8 surrounding octree cells at world position `point`,
 * renormalizing across non-missing corners and scaling each style by
 * `stylevalues[style] / 256.0f`.  Returns 1 and writes RGB to `out_rgb`, or
 * returns 0 (leaving `out_rgb` unchanged) if total valid weight is 0. */
static inline int BSPX_LightGridSample (const bspxlightgrid_t *grid,
				 const float point[3],
				 const int *stylevalues,
				 int num_stylevalues,
				 float out_rgb[3])
{
	int	tile[3];
	float	frac[3];
	float	accum[3] = {0.0f, 0.0f, 0.0f};
	float	total_w = 0.0f;
	int	i;

	if (!grid || !point || !stylevalues || num_stylevalues <= 0 || !out_rgb)
		return 0;

	for (i = 0; i < 3; i++)
	{
		float g, fl;

		if (!isfinite (point[i]))
			return 0;
		g = (point[i] - grid->mins[i]) * grid->gridscale[i];
		if (!isfinite (g) || g <= -1.0f || g >= (float)grid->count[i])
			return 0;
		fl = floorf (g);
		tile[i] = (int)fl;
		frac[i] = g - fl;
		if (frac[i] < 0.0f)
			frac[i] = 0.0f;
		else if (frac[i] > 1.0f)
			frac[i] = 1.0f;
	}

	for (i = 0; i < 8; i++)
	{
		float	w = ((i & 1) ? frac[0] : (1.0f - frac[0])) *
			    ((i & 2) ? frac[1] : (1.0f - frac[1])) *
			    ((i & 4) ? frac[2] : (1.0f - frac[2]));
		float	cell_rgb[3];

		if (w <= 0.0f)
			continue;
		if (BSPX_LightGridSingleCell (grid,
					      tile[0] + ((i & 1) ? 1 : 0),
					      tile[1] + ((i & 2) ? 1 : 0),
					      tile[2] + ((i & 4) ? 1 : 0),
					      stylevalues, num_stylevalues, cell_rgb))
		{
			accum[0] += cell_rgb[0] * w;
			accum[1] += cell_rgb[1] * w;
			accum[2] += cell_rgb[2] * w;
			total_w += w;
		}
	}

	if (total_w <= 0.0f)
		return 0;

	out_rgb[0] = accum[0] / total_w;
	out_rgb[1] = accum[1] / total_w;
	out_rgb[2] = accum[2] / total_w;
	return 1;
}

#endif	/* BSPX_LIGHTGRID_H */
