/* SPDX-License-Identifier: GPL-2.0-or-later
 * Unit, boundary, and ASan/UBSan fuzz tests for BSPX LIGHTGRID_OCTREE (#1304 L4).
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bspx_lightgrid.h"

static int fails;
#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		fprintf (stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
		fprintf (stderr, __VA_ARGS__); \
		fprintf (stderr, "\n"); \
		fails++; \
	} \
} while (0)

static int nearf (float a, float b, float eps)
{
	return isfinite (a) && isfinite (b) && fabsf (a - b) <= eps;
}

typedef struct
{
	unsigned char	*buf;
	size_t		len;
	size_t		cap;
} wbuf_t;

static void w_reserve (wbuf_t *w, size_t extra)
{
	if (w->len + extra > w->cap)
	{
		size_t ncap = w->cap ? w->cap * 2u : 256u;
		while (ncap < w->len + extra)
			ncap *= 2u;
		w->buf = (unsigned char *)realloc (w->buf, ncap);
		if (!w->buf)
			abort ();
		w->cap = ncap;
	}
}

static void w_u8 (wbuf_t *w, unsigned char v)
{
	w_reserve (w, 1u);
	w->buf[w->len++] = v;
}

static void w_u32 (wbuf_t *w, uint32_t v)
{
	w_reserve (w, 4u);
	w->buf[w->len++] = (unsigned char)(v & 0xffu);
	w->buf[w->len++] = (unsigned char)((v >> 8) & 0xffu);
	w->buf[w->len++] = (unsigned char)((v >> 16) & 0xffu);
	w->buf[w->len++] = (unsigned char)((v >> 24) & 0xffu);
}

static void w_i32 (wbuf_t *w, int32_t v)
{
	w_u32 (w, (uint32_t)v);
}

static void w_f32 (wbuf_t *w, float f)
{
	uint32_t u;
	memcpy (&u, &f, sizeof(u));
	w_u32 (w, u);
}

static void w_cell_missing (wbuf_t *w)
{
	w_u8 (w, 0xffu);
}

static void w_cell_dark (wbuf_t *w)
{
	w_u8 (w, 0u);
}

static void w_cell_1 (wbuf_t *w, unsigned char style, unsigned char r, unsigned char g, unsigned char b)
{
	w_u8 (w, 1u);
	w_u8 (w, style);
	w_u8 (w, r);
	w_u8 (w, g);
	w_u8 (w, b);
}

static void w_cell_2 (wbuf_t *w,
		      unsigned char s0, unsigned char r0, unsigned char g0, unsigned char b0,
		      unsigned char s1, unsigned char r1, unsigned char g1, unsigned char b1)
{
	w_u8 (w, 2u);
	w_u8 (w, s0); w_u8 (w, r0); w_u8 (w, g0); w_u8 (w, b0);
	w_u8 (w, s1); w_u8 (w, r1); w_u8 (w, g1); w_u8 (w, b1);
}

static void w_header (wbuf_t *w,
		      float sx, float sy, float sz,
		      int32_t nx, int32_t ny, int32_t nz,
		      float mx, float my, float mz,
		      unsigned char numstyles,
		      uint32_t rootnode, uint32_t numnodes)
{
	w_f32 (w, sx); w_f32 (w, sy); w_f32 (w, sz);
	w_i32 (w, nx); w_i32 (w, ny); w_i32 (w, nz);
	w_f32 (w, mx); w_f32 (w, my); w_f32 (w, mz);
	w_u8 (w, numstyles);
	w_u32 (w, rootnode);
	w_u32 (w, numnodes);
}

static void w_node (wbuf_t *w, uint32_t mx, uint32_t my, uint32_t mz, const uint32_t child[8])
{
	int i;
	w_u32 (w, mx); w_u32 (w, my); w_u32 (w, mz);
	for (i = 0; i < 8; i++)
		w_u32 (w, child[i]);
}

static void *test_alloc (size_t bytes, void *ctx)
{
	int *calls = (int *)ctx;
	if (calls)
		(*calls)++;
	return malloc (bytes);
}

/* Parse an exact-sized heap copy so ASan traps any 1-byte overread. */
static bspxlightgrid_t *parse_exact (const unsigned char *data, size_t len, int *alloc_calls)
{
	unsigned char *exact = (unsigned char *)malloc (len ? len : 1u);
	bspxlightgrid_t *grid;

	if (!exact)
		abort ();
	if (len)
		memcpy (exact, data, len);
	grid = BSPX_LightGridParse (exact, len, test_alloc, alloc_calls);
	free (exact);
	return grid;
}

static void test_single_leaf_trilinear_and_styles (void)
{
	wbuf_t w = {0};
	bspxlightgrid_t *g;
	int styles[256];
	float out[3];
	int allocs = 0, i;

	for (i = 0; i < 256; i++)
		styles[i] = 256;

	/* 2x2x2 single-leaf grid, step=(16,16,32), mins=(-16, 0, 10) */
	w_header (&w, 16.0f, 16.0f, 32.0f, 2, 2, 2, -16.0f, 0.0f, 10.0f, 2, BSPX_LGNODE_LEAF | 0u, 0u);
	w_u32 (&w, 1u); /* numleafs */
	w_i32 (&w, 0); w_i32 (&w, 0); w_i32 (&w, 0); /* leaf mins */
	w_i32 (&w, 2); w_i32 (&w, 2); w_i32 (&w, 2); /* leaf size */

	/* Order: x fastest, then y, then z:
	 * (0,0,0): style 0 (100, 20, 10) + style 3 (40, 80, 120)
	 * (1,0,0): style 0 (200, 40, 20)
	 * (0,1,0): missing (0xff)
	 * (1,1,0): style 0 (200, 40, 20)
	 * (0,0,1): valid dark cell (stylecount == 0)
	 * (1,0,1): style 0 (0, 200, 0)
	 * (0,1,1): missing (0xff)
	 * (1,1,1): missing (0xff)
	 */
	w_cell_2 (&w, 0, 100, 20, 10, 3, 40, 80, 120);
	w_cell_1 (&w, 0, 200, 40, 20);
	w_cell_missing (&w);
	w_cell_1 (&w, 0, 200, 40, 20);
	w_cell_dark (&w);
	w_cell_1 (&w, 0, 0, 200, 0);
	w_cell_missing (&w);
	w_cell_missing (&w);

	g = parse_exact (w.buf, w.len, &allocs);
	CHECK (g != NULL && allocs == 1, "single-leaf valid lump failed to parse");
	if (!g)
	{
		free (w.buf);
		return;
	}

	/* Exact corner (0,0,0) at world (-16, 0, 10), style 0=256 (1.0), style 3=128 (0.5) */
	styles[0] = 256;
	styles[3] = 128;
	{
		const float p[3] = {-16.0f, 0.0f, 10.0f};
		CHECK (BSPX_LightGridSample (g, p, styles, 256, out) == 1, "corner (0,0,0) failed");
		CHECK (nearf (out[0], 120.0f, 1e-4f) && nearf (out[1], 60.0f, 1e-4f) && nearf (out[2], 70.0f, 1e-4f),
		       "corner (0,0,0) multi-style got (%g,%g,%g) want (120,60,70)", out[0], out[1], out[2]);
	}

	/* Animate style 3 to 512 (2.0): same grid immediately reflects live style change */
	styles[3] = 512;
	{
		const float p[3] = {-16.0f, 0.0f, 10.0f};
		CHECK (BSPX_LightGridSample (g, p, styles, 256, out) == 1, "animated style failed");
		CHECK (nearf (out[0], 180.0f, 1e-4f) && nearf (out[1], 180.0f, 1e-4f) && nearf (out[2], 250.0f, 1e-4f),
		       "animated style got (%g,%g,%g) want (180,180,250)", out[0], out[1], out[2]);
	}

	/* Style 3 off (0): only style 0 contributes */
	styles[3] = 0;
	{
		/* Midpoint in XY on z=0 plane: (0,0,0)=(100,20,10), (1,0,0)=(200,40,20),
		 * (0,1,0)=missing, (1,1,0)=(200,40,20).
		 * Weights on z=0: 3 valid corners with equal weight 0.25 each -> total 0.75.
		 * Renormalized mean = ((100,20,10) + (200,40,20) + (200,40,20)) / 3. */
		const float p[3] = {-8.0f, 8.0f, 10.0f};
		CHECK (BSPX_LightGridSample (g, p, styles, 256, out) == 1, "renormalized missing corner failed");
		CHECK (nearf (out[0], 500.0f / 3.0f, 1e-3f) &&
		       nearf (out[1], 100.0f / 3.0f, 1e-3f) &&
		       nearf (out[2], 50.0f / 3.0f, 1e-3f),
		       "missing corner renormalize got (%g,%g,%g)", out[0], out[1], out[2]);
	}

	/* Contrast missing (0xff) vs valid dark (stylecount==0):
	 * Between (0,0,1)=dark(0,0,0) and (1,0,1)=(0,200,0) at x=0.5, y=0, z=1:
	 * dark cell MUST contribute weight 0.5 -> result must be (0, 100, 0), NOT (0, 200, 0)! */
	{
		const float p[3] = {-8.0f, 0.0f, 42.0f};
		CHECK (BSPX_LightGridSample (g, p, styles, 256, out) == 1, "dark cell interp failed");
		CHECK (nearf (out[0], 0.0f, 1e-4f) && nearf (out[1], 100.0f, 1e-4f) && nearf (out[2], 0.0f, 1e-4f),
		       "dark cell weight got (%g,%g,%g) want (0,100,0)", out[0], out[1], out[2]);
	}

	/* Exact missing cell (0,1,0) at frac=(0,0,0) -> weight 0 -> returns 0 and leaves out untouched */
	{
		const float p[3] = {-16.0f, 16.0f, 10.0f};
		out[0] = 11.0f; out[1] = 22.0f; out[2] = 33.0f;
		CHECK (BSPX_LightGridSample (g, p, styles, 256, out) == 0, "missing exact corner should return 0");
		CHECK (out[0] == 11.0f && out[1] == 22.0f && out[2] == 33.0f, "out modified on miss");
	}

	/* Point slightly outside lower bound (-0.25 cells in X) still blends against x=0 boundary */
	{
		const float p[3] = {-20.0f, 0.0f, 10.0f};
		CHECK (BSPX_LightGridSample (g, p, styles, 256, out) == 1, "boundary clamp -0.25 failed");
		CHECK (nearf (out[0], 100.0f, 1e-4f) && nearf (out[1], 20.0f, 1e-4f) && nearf (out[2], 10.0f, 1e-4f),
		       "boundary clamp got (%g,%g,%g) want (100,20,10)", out[0], out[1], out[2]);
	}

	/* Far outside bounds and NaN/Inf points -> return 0 cleanly */
	{
		const float far_neg[3] = {-100.0f, 0.0f, 10.0f};
		const float far_pos[3] = {100.0f, 0.0f, 10.0f};
		const float nan_pt[3] = {NAN, 0.0f, 10.0f};
		const float inf_pt[3] = {INFINITY, 0.0f, 10.0f};
		CHECK (BSPX_LightGridSample (g, far_neg, styles, 256, out) == 0, "far_neg should miss");
		CHECK (BSPX_LightGridSample (g, far_pos, styles, 256, out) == 0, "far_pos should miss");
		CHECK (BSPX_LightGridSample (g, nan_pt, styles, 256, out) == 0, "nan_pt should miss");
		CHECK (BSPX_LightGridSample (g, inf_pt, styles, 256, out) == 0, "inf_pt should miss");
	}

	free (g);
	free (w.buf);
}

static void test_octree_routing_and_missing_octants (void)
{
	wbuf_t w = {0};
	bspxlightgrid_t *g;
	int styles[256];
	float out[3];
	int i;

	for (i = 0; i < 256; i++)
		styles[i] = 256;

	/* 4x4x4 grid split at mid=(2,2,2) into 8 octants:
	 * child bit order = ((x>=mid[0])<<2) | ((y>=mid[1])<<1) | ((z>=mid[2])<<0)
	 * Give 4 distinct leaves on octants 0, 1 (z>=2), 2 (y>=2), 4 (x>=2),
	 * and mark octant 7 (x>=2,y>=2,z>=2) + others as LGNODE_MISSING! */
	{
		const uint32_t children[8] = {
			BSPX_LGNODE_LEAF | 0u,	/* 000: x<2, y<2, z<2 */
			BSPX_LGNODE_LEAF | 1u,	/* 001: x<2, y<2, z>=2 */
			BSPX_LGNODE_LEAF | 2u,	/* 010: x<2, y>=2, z<2 */
			BSPX_LGNODE_MISSING,	/* 011 */
			BSPX_LGNODE_LEAF | 3u,	/* 100: x>=2, y<2, z<2 */
			BSPX_LGNODE_MISSING,	/* 101 */
			BSPX_LGNODE_MISSING,	/* 110 */
			BSPX_LGNODE_MISSING	/* 111 */
		};
		w_header (&w, 10.0f, 10.0f, 10.0f, 4, 4, 4, 0.0f, 0.0f, 0.0f, 1, 0u, 1u);
		w_node (&w, 2u, 2u, 2u, children);
	}
	w_u32 (&w, 4u); /* numleafs */

	/* Leaf 0 at mins=(0,0,0), size=(2,2,2): pure red (200,0,0) */
	w_i32 (&w, 0); w_i32 (&w, 0); w_i32 (&w, 0);
	w_i32 (&w, 2); w_i32 (&w, 2); w_i32 (&w, 2);
	for (i = 0; i < 8; i++) w_cell_1 (&w, 0, 200, 0, 0);

	/* Leaf 1 at mins=(0,0,2), size=(2,2,2): pure blue (0,0,200) -> tests z bit (<<0) */
	w_i32 (&w, 0); w_i32 (&w, 0); w_i32 (&w, 2);
	w_i32 (&w, 2); w_i32 (&w, 2); w_i32 (&w, 2);
	for (i = 0; i < 8; i++) w_cell_1 (&w, 0, 0, 0, 200);

	/* Leaf 2 at mins=(0,2,0), size=(2,2,2): pure green (0,200,0) -> tests y bit (<<1) */
	w_i32 (&w, 0); w_i32 (&w, 2); w_i32 (&w, 0);
	w_i32 (&w, 2); w_i32 (&w, 2); w_i32 (&w, 2);
	for (i = 0; i < 8; i++) w_cell_1 (&w, 0, 0, 200, 0);

	/* Leaf 3 at mins=(2,0,0), size=(2,2,2): yellow (200,200,0) -> tests x bit (<<2) */
	w_i32 (&w, 2); w_i32 (&w, 0); w_i32 (&w, 0);
	w_i32 (&w, 2); w_i32 (&w, 2); w_i32 (&w, 2);
	for (i = 0; i < 8; i++) w_cell_1 (&w, 0, 200, 200, 0);

	g = parse_exact (w.buf, w.len, NULL);
	CHECK (g != NULL, "multi-node octree failed to parse");
	if (!g)
	{
		free (w.buf);
		return;
	}

	/* Verify each octant routes to the exact right leaf (catches x/y/z child-bit swaps) */
	{
		const float p0[3] = {5.0f, 5.0f, 5.0f};   /* leaf 0: red */
		const float pz[3] = {5.0f, 5.0f, 25.0f};  /* leaf 1: blue */
		const float py[3] = {5.0f, 25.0f, 5.0f};  /* leaf 2: green */
		const float px[3] = {25.0f, 5.0f, 5.0f};  /* leaf 3: yellow */
		const float pm[3] = {30.0f, 30.0f, 30.0f}; /* missing octant 7 */
		const float p_seam[3] = {15.0f, 5.0f, 5.0f}; /* midpoint between leaf 0 (x=1) and leaf 3 (x=2) */

		CHECK (BSPX_LightGridSample (g, p0, styles, 256, out) == 1 &&
		       nearf (out[0], 200.0f, 1e-4f) && nearf (out[1], 0.0f, 1e-4f) && nearf (out[2], 0.0f, 1e-4f),
		       "octant 000 got (%g,%g,%g)", out[0], out[1], out[2]);
		CHECK (BSPX_LightGridSample (g, pz, styles, 256, out) == 1 &&
		       nearf (out[0], 0.0f, 1e-4f) && nearf (out[1], 0.0f, 1e-4f) && nearf (out[2], 200.0f, 1e-4f),
		       "octant 001 (z>=mid) got (%g,%g,%g)", out[0], out[1], out[2]);
		CHECK (BSPX_LightGridSample (g, py, styles, 256, out) == 1 &&
		       nearf (out[0], 0.0f, 1e-4f) && nearf (out[1], 200.0f, 1e-4f) && nearf (out[2], 0.0f, 1e-4f),
		       "octant 010 (y>=mid) got (%g,%g,%g)", out[0], out[1], out[2]);
		CHECK (BSPX_LightGridSample (g, px, styles, 256, out) == 1 &&
		       nearf (out[0], 200.0f, 1e-4f) && nearf (out[1], 200.0f, 1e-4f) && nearf (out[2], 0.0f, 1e-4f),
		       "octant 100 (x>=mid) got (%g,%g,%g)", out[0], out[1], out[2]);
		CHECK (BSPX_LightGridSample (g, pm, styles, 256, out) == 0,
		       "missing octant 111 should return 0");
		CHECK (BSPX_LightGridSample (g, p_seam, styles, 256, out) == 1 &&
		       nearf (out[0], 200.0f, 1e-4f) && nearf (out[1], 100.0f, 1e-4f) && nearf (out[2], 0.0f, 1e-4f),
		       "cross-leaf seam interp got (%g,%g,%g) want (200,100,0)", out[0], out[1], out[2]);
	}

	free (g);
	free (w.buf);
}

static void build_minimal_valid (wbuf_t *w)
{
	const uint32_t children[8] = {
		BSPX_LGNODE_LEAF | 0u, BSPX_LGNODE_MISSING, BSPX_LGNODE_MISSING, BSPX_LGNODE_MISSING,
		BSPX_LGNODE_MISSING, BSPX_LGNODE_MISSING, BSPX_LGNODE_MISSING, BSPX_LGNODE_MISSING
	};
	w->len = 0;
	w_header (w, 16.0f, 16.0f, 16.0f, 2, 2, 2, 0.0f, 0.0f, 0.0f, 1, 0u, 1u);
	w_node (w, 1u, 1u, 1u, children);
	w_u32 (w, 1u); /* numleafs */
	w_i32 (w, 0); w_i32 (w, 0); w_i32 (w, 0);
	w_i32 (w, 1); w_i32 (w, 1); w_i32 (w, 1);
	w_cell_1 (w, 0, 128, 64, 32);
}

static void put_u32_at (unsigned char *buf, size_t ofs, uint32_t v)
{
	buf[ofs + 0] = (unsigned char)(v & 0xffu);
	buf[ofs + 1] = (unsigned char)((v >> 8) & 0xffu);
	buf[ofs + 2] = (unsigned char)((v >> 16) & 0xffu);
	buf[ofs + 3] = (unsigned char)((v >> 24) & 0xffu);
}

static void put_f32_at (unsigned char *buf, size_t ofs, float f)
{
	uint32_t u;
	memcpy (&u, &f, sizeof(u));
	put_u32_at (buf, ofs, u);
}

static void test_malformed_and_cycles (void)
{
	wbuf_t base = {0};
	int allocs;
	bspxlightgrid_t *g;

	build_minimal_valid (&base);
	allocs = 0;
	g = parse_exact (base.buf, base.len, &allocs);
	CHECK (g != NULL && allocs == 1, "minimal valid lump must parse");
	free (g);

	/* NULL / short / truncated / trailing byte */
	allocs = 0;
	CHECK (BSPX_LightGridParse (NULL, 100, test_alloc, &allocs) == NULL && allocs == 0, "NULL data");
	CHECK (parse_exact (base.buf, 0, &allocs) == NULL && allocs == 0, "0-byte lump");
	CHECK (parse_exact (base.buf, 48, &allocs) == NULL && allocs == 0, "48-byte lump");
	CHECK (parse_exact (base.buf, base.len - 1u, &allocs) == NULL && allocs == 0, "1-byte truncated lump");
	{
		unsigned char *extra = (unsigned char *)malloc (base.len + 1u);
		memcpy (extra, base.buf, base.len);
		extra[base.len] = 0;
		CHECK (parse_exact (extra, base.len + 1u, &allocs) == NULL && allocs == 0, "trailing byte rejected");
		free (extra);
	}

	/* Bad step (0, negative, NaN, Inf, subnormal reciprocal overflow) */
	{
		const float bad_steps[] = {0.0f, -0.0f, -16.0f, NAN, INFINITY, -INFINITY, 1e-40f};
		size_t k;
		for (k = 0; k < sizeof(bad_steps) / sizeof(bad_steps[0]); k++)
		{
			wbuf_t t = {0};
			build_minimal_valid (&t);
			put_f32_at (t.buf, 4u, bad_steps[k]);
			allocs = 0;
			CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "bad step[%zu]", k);
			free (t.buf);
		}
	}

	/* Bad gridsize (0, negative) and bad mins (NaN, Inf) */
	{
		wbuf_t t = {0};
		build_minimal_valid (&t);
		put_u32_at (t.buf, 12u, 0u);
		allocs = 0;
		CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "zero gridsize");
		put_u32_at (t.buf, 12u, (uint32_t)-4);
		CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "negative gridsize");
		build_minimal_valid (&t);
		put_f32_at (t.buf, 24u, NAN);
		CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "NaN mins");
		put_f32_at (t.buf, 28u, -INFINITY);
		CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "Inf mins");
		free (t.buf);
	}

	/* Bad rootnode, bad numnodes, bad numleafs, bad child refs, self-loop */
	{
		const uint32_t bad_refs[] = {
			1u,					/* internal >= numnodes(1) */
			BSPX_LGNODE_LEAF | 1u,			/* leaf >= numleafs(1) */
			BSPX_LGNODE_LEAF | BSPX_LGNODE_MISSING,	/* both bits set */
			BSPX_LGNODE_MISSING | 1u		/* stray bit with MISSING */
		};
		size_t k;
		for (k = 0; k < sizeof(bad_refs) / sizeof(bad_refs[0]); k++)
		{
			wbuf_t t = {0};
			build_minimal_valid (&t);
			put_u32_at (t.buf, 37u, bad_refs[k]); /* rootnode */
			allocs = 0;
			CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "bad rootnode[%zu]", k);

			build_minimal_valid (&t);
			put_u32_at (t.buf, 45u + 12u, bad_refs[k]); /* node[0].child[0] */
			CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "bad child[%zu]", k);
			free (t.buf);
		}

		/* Direct self-loop node[0].child[0] = 0 */
		{
			wbuf_t t = {0};
			build_minimal_valid (&t);
			put_u32_at (t.buf, 45u + 12u, 0u);
			allocs = 0;
			CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "self-loop node rejected");
			free (t.buf);
		}

		/* Huge numnodes overflow */
		{
			wbuf_t t = {0};
			build_minimal_valid (&t);
			put_u32_at (t.buf, 41u, 0xffffffffu);
			allocs = 0;
			CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "overflow numnodes");
			free (t.buf);
		}

		/* numleafs == 0 and huge numleafs */
		{
			wbuf_t t = {0};
			build_minimal_valid (&t);
			put_u32_at (t.buf, 45u + 44u, 0u);
			allocs = 0;
			CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "zero numleafs");
			put_u32_at (t.buf, 45u + 44u, 0xffffffffu);
			CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "overflow numleafs");
			free (t.buf);
		}
	}

	/* Bad leaf bounds: negative mins, zero/negative size, mins+size > gridsize, 32-bit cell mul overflow */
	{
		size_t leaf_ofs = 45u + 44u + 4u;
		wbuf_t t = {0};
		allocs = 0;

		build_minimal_valid (&t);
		put_u32_at (t.buf, leaf_ofs + 0u, (uint32_t)-1); /* lmins[0] = -1 */
		CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "negative leaf mins");

		build_minimal_valid (&t);
		put_u32_at (t.buf, leaf_ofs + 12u, 0u); /* lsize[0] = 0 */
		CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "zero leaf size");

		build_minimal_valid (&t);
		put_u32_at (t.buf, leaf_ofs + 0u, 2u); /* lmins[0]=2, lsize[0]=1 > gridsize[0]=2 */
		CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "leaf past gridsize");

		build_minimal_valid (&t);
		put_u32_at (t.buf, 12u, 0x7fffffffu);
		put_u32_at (t.buf, 16u, 0x7fffffffu);
		put_u32_at (t.buf, 20u, 0x7fffffffu);
		put_u32_at (t.buf, leaf_ofs + 12u, 65536u);
		put_u32_at (t.buf, leaf_ofs + 16u, 65536u);
		put_u32_at (t.buf, leaf_ofs + 20u, 65536u);
		CHECK (parse_exact (t.buf, t.len, &allocs) == NULL && allocs == 0, "leaf ncells overflow");

		free (t.buf);
	}

	/* 2-node mutual cycle (0 -> 1 -> 0): traversal MUST terminate and return 0 */
	{
		wbuf_t t = {0};
		uint32_t c0[8], c1[8];
		int i, styles[256];
		float out[3] = {5.0f, 6.0f, 7.0f};
		const float p[3] = {4.0f, 4.0f, 4.0f};

		for (i = 0; i < 8; i++) { c0[i] = 1u; c1[i] = 0u; }
		for (i = 0; i < 256; i++) styles[i] = 256;

		w_header (&t, 16.0f, 16.0f, 16.0f, 2, 2, 2, 0.0f, 0.0f, 0.0f, 1, 0u, 2u);
		w_node (&t, 1u, 1u, 1u, c0);
		w_node (&t, 1u, 1u, 1u, c1);
		w_u32 (&t, 1u);
		w_i32 (&t, 0); w_i32 (&t, 0); w_i32 (&t, 0);
		w_i32 (&t, 1); w_i32 (&t, 1); w_i32 (&t, 1);
		w_cell_1 (&t, 0, 100, 100, 100);

		g = parse_exact (t.buf, t.len, NULL);
		if (g)
		{
			CHECK (BSPX_LightGridSample (g, p, styles, 256, out) == 0, "mutual cycle must return 0");
			CHECK (out[0] == 5.0f && out[1] == 6.0f && out[2] == 7.0f, "mutual cycle touched out");
			free (g);
		}
		free (t.buf);
	}

	/* INT32_MAX gridsize: (float)0x7fffffff rounds up to 2^31 (2147483648.0f),
	 * so sampling at g == 2^31 must return 0 cleanly without float-cast-overflow UB. */
	{
		wbuf_t t = {0};
		int i, styles[256];
		float out[3] = {9.0f, 8.0f, 7.0f};
		const float p_exact[3] = {2147483648.0f, 0.0f, 0.0f};
		const float p_scaled[3] = {2147.483648f, 0.0f, 0.0f};

		for (i = 0; i < 256; i++)
			styles[i] = 256;

		w_header (&t, 1.0f, 16.0f, 16.0f, 0x7fffffff, 2, 2, 0.0f, 0.0f, 0.0f,
			  1, BSPX_LGNODE_LEAF | 0u, 0u);
		w_u32 (&t, 1u);
		w_i32 (&t, 0); w_i32 (&t, 0); w_i32 (&t, 0);
		w_i32 (&t, 1); w_i32 (&t, 1); w_i32 (&t, 1);
		w_cell_1 (&t, 0, 100, 100, 100);

		g = parse_exact (t.buf, t.len, NULL);
		CHECK (g != NULL, "INT32_MAX gridsize (step=1) with 1x1x1 leaf should parse");
		if (g)
		{
			CHECK (BSPX_LightGridSample (g, p_exact, styles, 256, out) == 0,
			       "INT32_MAX exact 2^31 upper edge must return 0 without UB");
			CHECK (out[0] == 9.0f && out[1] == 8.0f && out[2] == 7.0f,
			       "INT32_MAX upper edge touched out");
			free (g);
		}

		put_f32_at (t.buf, 0u, 1e-6f);
		g = parse_exact (t.buf, t.len, NULL);
		CHECK (g != NULL, "INT32_MAX gridsize (step=1e-6) should parse");
		if (g)
		{
			CHECK (BSPX_LightGridSample (g, p_scaled, styles, 256, out) == 0,
			       "INT32_MAX scaled 2^31 upper edge must return 0 without UB");
			free (g);
		}
		free (t.buf);
	}

	free (base.buf);
}

static void test_fuzz_corruptions (void)
{
	wbuf_t base = {0};
	uint32_t rng = 13042026u;
	int styles[256];
	int iter, i;

	for (i = 0; i < 256; i++)
		styles[i] = 256;

	/* Build a rich multi-node lump and fuzz 2000 random mutations under ASan */
	{
		const uint32_t children[8] = {
			BSPX_LGNODE_LEAF | 0u, BSPX_LGNODE_LEAF | 1u, BSPX_LGNODE_MISSING, BSPX_LGNODE_MISSING,
			BSPX_LGNODE_MISSING, BSPX_LGNODE_MISSING, BSPX_LGNODE_MISSING, BSPX_LGNODE_MISSING
		};
		w_header (&base, 16.0f, 16.0f, 16.0f, 4, 4, 4, -32.0f, -32.0f, -32.0f, 2, 0u, 1u);
		w_node (&base, 2u, 2u, 2u, children);
		w_u32 (&base, 2u);
		w_i32 (&base, 0); w_i32 (&base, 0); w_i32 (&base, 0);
		w_i32 (&base, 2); w_i32 (&base, 2); w_i32 (&base, 2);
		for (i = 0; i < 8; i++)
			w_cell_2 (&base, 0, 50, 60, 70, 1, 10, 20, 30);
		w_i32 (&base, 0); w_i32 (&base, 0); w_i32 (&base, 2);
		w_i32 (&base, 2); w_i32 (&base, 2); w_i32 (&base, 2);
		for (i = 0; i < 8; i++)
			w_cell_1 (&base, 0, 100, 120, 140);
	}

	for (iter = 0; iter < 2000; iter++)
	{
		unsigned char *mut = (unsigned char *)malloc (base.len);
		size_t len = base.len;
		int nflips;
		bspxlightgrid_t *g;

		memcpy (mut, base.buf, base.len);
		rng = rng * 1664525u + 1013904223u;
		if ((rng & 3u) == 0u)
			len = (size_t)(rng % (base.len + 1u));
		nflips = 1 + (int)((rng >> 8) & 3u);
		for (i = 0; i < nflips && len > 0u; i++)
		{
			rng = rng * 1664525u + 1013904223u;
			mut[rng % len] ^= (unsigned char)(1u << ((rng >> 16) & 7u));
		}

		g = parse_exact (mut, len, NULL);
		if (g)
		{
			float out[3] = {0, 0, 0};
			const float pts[3][3] = {
				{-24.0f, -24.0f, -24.0f},
				{0.0f, 0.0f, 0.0f},
				{100.0f, -100.0f, 0.0f}
			};
			for (i = 0; i < 3; i++)
				(void)BSPX_LightGridSample (g, pts[i], styles, 256, out);
			free (g);
		}
		free (mut);
	}

	free (base.buf);
}

int main (void)
{
	test_single_leaf_trilinear_and_styles ();
	test_octree_routing_and_missing_octants ();
	test_malformed_and_cycles ();
	test_fuzz_corruptions ();

	if (fails)
	{
		fprintf (stderr, "%d failures\n", fails);
		return 1;
	}
	printf ("ok\n");
	return 0;
}
