/*
 * gl_warp.c -- sky and water polygons
 * Copyright (C) 1996-1997  Id Software, Inc.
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

#include <stddef.h>
#include "quakedef.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "gl_postprocess.h"
#include "gl_uniforms.h"	/* R_SetWorldLiquid */
#include "texteff.h"
#include "gl_sky.h"	/* R_InitSkyReplacement */
#include "img_load.h"
#include "gl_texteff.h"	/* R_TextEff_BindWater */
#include "gl_waterreflect.h"	/* R_WaterReflect_Surface (#30) */

int		skytexturenum;

static GLuint	solidskytexture, alphaskytexture;

static msurface_t	*warpface;

/*
=============
R_SubdivideSize

Tile size for liquid subdivision, which is also the spacing at which
EmitWaterPolys samples the warp.

Why this is tunable (uhexen2-9o7u).  The warp is
    s = os + amount * turbsin[(int)((ot*0.125 + time) * TURBSCALE) & 255]
with TURBSCALE = 256/2pi, so one full period of turbsin spans
    256 / (0.125 * 256/2pi) = 16pi ~= 50.3 texture units,
which on a standard 1:1 brush is ~50 world units.  Sampling a 50-unit
sinusoid every 64 units is 0.79 samples per period -- below Nyquist, so the
piecewise-linear interpolation between tile corners does not reconstruct the
wave at all, it aliases it.  This is why the artifact does not need small
brushes to appear; small brushes only make it obvious, because
SubdividePolygon's 8-unit sliver guard means a face that no grid line crosses
by at least 8 units is never cut and gets warp samples at its four corners
and nowhere else.

Nyquist wants <= 25; 16 gives ~3.1 samples per period.  The cost is vertex
count on liquid surfaces, which is why this is a cvar with the historical
value as its default rather than a changed constant -- the right setting is
a measurement on real content, not a guess.

Clamped to [16, 256].  The lower bound is not arbitrary: SubdividePolygon
refuses a cut that lands within 8 units of the polygon's own bounds, so below
16 that guard starts rejecting most of the grid and the extra subdivision
does not materialise.

Read once per surface rather than cached, and only at map load -- this runs
from GL_SubdivideSurface, so a mid-game change does nothing until the next
load.
=============
*/
static float R_SubdivideSize (void)
{
	float	v = gl_subdivide_size.value;

	if (v < 16.0f)
		return 16.0f;
	if (v > 256.0f)
		return 256.0f;
	return v;
}

static void BoundPoly (int numverts, float *verts, vec3_t mins, vec3_t maxs)
{
	int		i, j;
	float	*v;

	mins[0] = mins[1] = mins[2] = 9999999;	/* FIXME: change these two to FLT_MAX/-FLT_MAX */
	maxs[0] = maxs[1] = maxs[2] = -9999999;
	v = verts;
	for (i = 0; i < numverts; i++)
	{
		for (j = 0; j < 3; j++, v++)
		{
			if (*v < mins[j])
				mins[j] = *v;
			if (*v > maxs[j])
				maxs[j] = *v;
		}
	}
}

/* Tile counters for the gl_subdivide_size sweep (uhexen2-9o7u).  The sample
 * rate is the only knob on the warp's aliasing, and its whole cost is the
 * vertex count these report -- so the sweep needs both halves, and the perf
 * half should not require a profiler or a tool.  Load a map at each setting
 * with `developer 1` and compare the line GL_ReportSubdivision prints. */
static int	subdiv_surfaces, subdiv_polys, subdiv_verts;

/* Only subdivided liquids carry a byte per vertex after the variable-length
 * winding. Neither lightmap coordinates nor glpoly_t's fixed fields are spare. */
static glpoly_t *AllocWarpPoly (int count, int flags)
{
	size_t bytes = offsetof (glpoly_t, verts) + count * VERTEXSIZE * sizeof(float);
	if (flags & SURF_DRAWTURB)
		bytes += count;
	return (glpoly_t *) Hunk_AllocName (bytes, "subdv_poly");
}

static byte *LiquidRim (glpoly_t *p)
{
	return (byte *)(p->verts + p->numverts);
}

static void SubdividePolygon (int numverts, float *verts)
{
	int		i, j, k;
	vec3_t	mins, maxs;
	float	m;
	float	subdivide = R_SubdivideSize ();
	float	*v;
	vec3_t	front[64], back[64];
	int		f, b;
	float	dist[64];
	float	frac;
	glpoly_t	*poly;
	float	s, t;

	if (numverts > 60)
		Sys_Error ("numverts = %i", numverts);

	BoundPoly (numverts, verts, mins, maxs);

	for (i = 0; i < 3; i++)
	{
		m = (mins[i] + maxs[i]) * 0.5;
		m = subdivide * floor (m/subdivide + 0.5);
		if (maxs[i] - m < 8)
			continue;
		if (m - mins[i] < 8)
			continue;

		// cut it
		v = verts + i;
		for (j = 0; j < numverts; j++, v += 3)
			dist[j] = *v - m;

		// wrap cases
		dist[j] = dist[0];
		v -= i;
		VectorCopy (verts, v);

		f = b = 0;
		v = verts;
		for (j = 0; j < numverts; j++, v += 3)
		{
			if (dist[j] >= 0)
			{
				VectorCopy (v, front[f]);
				f++;
			}
			if (dist[j] <= 0)
			{
				VectorCopy (v, back[b]);
				b++;
			}
			if (dist[j] == 0 || dist[j+1] == 0)
				continue;
			if ( (dist[j] > 0) != (dist[j+1] > 0) )
			{
				// clip point
				frac = dist[j] / (dist[j] - dist[j+1]);
				for (k = 0; k < 3; k++)
					front[f][k] = back[b][k] = v[k] + frac*(v[3+k] - v[k]);
				f++;
				b++;
			}
		}

		SubdividePolygon (f, front[0]);
		SubdividePolygon (b, back[0]);
		return;
	}

	poly = AllocWarpPoly (numverts, warpface->flags);
	poly->next = warpface->polys;
	warpface->polys = poly;
	poly->numverts = numverts;
	subdiv_polys++;
	subdiv_verts += numverts;
	for (i = 0; i < numverts; i++, verts += 3)
	{
		VectorCopy (verts, poly->verts[i]);
		s = DotProduct (verts, warpface->texinfo->vecs[0]);
		t = DotProduct (verts, warpface->texinfo->vecs[1]);
		poly->verts[i][3] = s;
		poly->verts[i][4] = t;
	}

	/* Cache the world-space bbox so Sky_ProcessPoly /
	 * R_DrawSkyChain can frustum-cull this poly without re-walking
	 * verts every frame.  Without this, Hunk_AllocName's zero-init
	 * leaves mins == maxs == (0,0,0), and R_CullBox then rejects
	 * the poly whenever the camera isn't at the world origin —
	 * causing the skybox to disappear at most positions. */
	if (numverts > 0)
	{
		int j, k;
		VectorCopy (poly->verts[0], poly->mins);
		VectorCopy (poly->verts[0], poly->maxs);
		for (j = 1; j < numverts; j++)
		{
			float *v = poly->verts[j];
			for (k = 0; k < 3; k++)
			{
				if (v[k] < poly->mins[k]) poly->mins[k] = v[k];
				if (v[k] > poly->maxs[k]) poly->maxs[k] = v[k];
			}
		}
	}
}

/*
================
GL_SubdivideSurface

Breaks a polygon up along axial 64 unit
boundaries so that turbulent and sky warps
can be done reasonably.
================
*/
void GL_SubdivideSurface (qmodel_t *mod, msurface_t *fa)
{
	subdiv_surfaces++;

	vec3_t		verts[64];
	int		numverts;
	int		i;
	int		lindex;
	float		*vec;

	warpface = fa;

	//
	// convert edges back to a normal polygon
	//
	numverts = 0;
	for (i = 0; i < fa->numedges; i++)
	{
		lindex = mod->surfedges[fa->firstedge + i];

		if (lindex > 0)
			vec = mod->vertexes[mod->edges[lindex].v[0]].position;
		else
			vec = mod->vertexes[mod->edges[-lindex].v[1]].position;
		VectorCopy (vec, verts[numverts]);
		numverts++;
	}

	SubdividePolygon (numverts, verts[0]);
}

//=========================================================


// speed up sin calculations - Ed
static float	turbsin[] =
{
#include "gl_warp_sin.h"
};
#define TURBSCALE (256.0 / (2 * M_PI))

/*
=============
R_WaterWarpSpeed / R_WaterWarpAmount

Rate and throw of the liquid surface warp, clamped in one place so every
warp site agrees: the texcoord turb and Z ripple below, and the underwater
wall wobble in DrawGLWaterPoly / DrawGLWaterPolyMTexLM.  Vanilla Hexen II is
1.0 for both; the shipped defaults halve them because the stock warp reads
as seasick on a large liquid surface at a modern framerate.

Clamped rather than trusted: at speed much above vanilla the texcoords step
more than one turbsin entry per frame and the warp aliases into noise
instead of getting faster.  Distinct from r_waterwarp, which is the
fullscreen distortion applied while the camera is submerged.
=============
*/
float R_WaterWarpSpeed (void)
{
	float	v = gl_waterwarp_speed.value;

	if (v < 0.0f)
		return 0.0f;
	if (v > 4.0f)
		return 4.0f;
	return v;
}

float R_WaterWarpAmount (void)
{
	float	v = gl_waterwarp_amount.value;

	if (v < 0.0f)
		return 0.0f;
	if (v > 4.0f)
		return 4.0f;
	return v;
}

/* Adjacent tiles, fan triangles and both moment OIT passes revisit the same
 * grid lines. Cache only the two separable sines, on demand for unpinned
 * vertices. The exact double argument is the whole key (zero-init is sin(0));
 * hash collisions only evict. Depth, UV warp, material and view-dependent
 * reflection are applied afresh, never carried across draws or map loads. */
static double R_RippleSin (int axis, float coord, float wtime)
{
	static struct ripple_sample {
		double angle, value;
	} samples[2][256];
	struct ripple_sample *sample;
	uint32_t bits;
	double angle = coord * 0.05 + wtime;

	memcpy (&bits, &coord, sizeof(bits));
	sample = &samples[axis][(bits * 2654435769u) >> 24];
	if (sample->angle != angle)
	{
		sample->angle = angle;
		sample->value = sin (angle);
	}
	return sample->value;
}

/*
=============
R_WaterRipple

Z offset of the liquid surface at (x, y): always in [-depth, 0], never above
the rest plane.  A depth of zero or less is a flat surface.  GitHub #312.

A two-sided ripple lifted the rim off sloped floors. Downward motion alone
doesn't seal a pool either: the wall BELOW the liquid can be in a different
leaf, outside the viewer's PVS. Keep vertices shared with the unmoving wall
at rest, including the extra vertices subdivision introduced (#1029).

The trough sits exactly where the old two-sided wave's trough did, so the
surface never dips lower than it already did and no shallow puddle shows its
floor through it.  The price is half the old peak-to-peak height.

Brush entities pass model-space verts, so on a pitched or rolled model "down"
is model -Z, not world down.

Both sines key on the in-plane axes: on a horizontal liquid surface z is
constant, so keying either on it collapses the ripple to 1-D stripes that
flatten whenever that constant term crosses zero.  The offset depends only
on (x, y), so two faces sharing an edge move it together and stay sealed.
=============
*/
static float R_WaterRipple (float x, float y, float wtime, float depth)
{
	if (!(depth > 0))
		return 0;
	return -depth * 0.5f * (1.0f + R_RippleSin (0, x, wtime) * R_RippleSin (1, y, wtime));
}

/*
=============
EmitWaterPolys

Draw an inclusive run of liquid faces with the same bindings and plane.
=============
*/
void EmitWaterPolys (msurface_t *fa, const msurface_t *last)
{
	glpoly_t	*p;
	float		*v;
	int			i;
	float		s, t, os, ot;
	float		nz;
	float		ripple = gl_waterripple.value;
	float		warpamt = R_WaterWarpAmount();
	float		wtime = realtime * R_WaterWarpSpeed();
	/* uhexen2-9o7u: hand the UV warp to the fragment shader, which evaluates
	 * the same sine per pixel with an analytic band-limit instead of sampling
	 * it at tile corners and interpolating linearly.  The Z ripple below stays
	 * here either way -- it displaces the vertex itself, so there is nothing
	 * per-pixel about it.  turbsin's amplitude is 8 texture units; the shader
	 * takes that folded into u_turb.x. */
	qboolean	pixelwarp = (r_water_pixel_warp.integer != 0);
	/* Lit water (uhexen2-a5nn.2): a liquid face that kept its lightmap draws
	 * through the WORLD program instead of the alias one, exactly as Ironwail
	 * does it (Quake/r_world.c:556 picks a third variant of the world shader
	 * rather than tweaking the water shader).  Everything else about the
	 * surface -- the subdivision, the Z ripple, the UV warp, the per-liquid
	 * alpha the caller set -- is unchanged; the only differences are that the
	 * lightmap coordinate goes down the pipe and that the fragment multiplies
	 * by the lightmap it names. */
	qboolean	lit = R_LitWaterSurface (fa);
	const glprogram_t *prog;
	const float	*motion;
	qboolean	planar = false;
	qboolean	ripples = false;

	if (R_WaterReflect_Hidden (fa))
		return;

	if (lit)
	{
		R_LitWaterBindTextures (fa);
		prog = OIT_InPass() ? &gl_shader_world_oit : &gl_shader_world;
	}
	else
		prog = OIT_InPass() ? &gl_shader_alias_oit : &gl_shader_alias;

	/* The planar reflection (#30) takes the Shinywater programs and unit
	 * from it on the face it is drawn on: one reflection is enough. */
	motion = NULL;
	{
		const glprogram_t *water = lit
			? (OIT_InPass() ? &gl_shader_world_water_oit : &gl_shader_world_water)
			: (OIT_InPass() ? &gl_shader_alias_water_oit : &gl_shader_alias_water);

		if (water->program && R_WaterReflect_Surface (fa))
		{
			planar = true;
			prog = water;
		}
		else if (water->program)
		{
			motion = R_TextEff_BindWater ();
			if (motion)
				prog = water;
		}
	}

	if (ripple < 0) ripple = 0;
	else if (ripple > 10) ripple = 10;

	GL_SetTurb (pixelwarp ? warpamt * 8.0f : 0.0f, wtime);
	R_SetSpanCell (prog, R_SpanCell (true));	/* Turbulent8's 16 (#176) */
	/* A liquid is seen, and lit, from both sides: the one-sided dynamic
	 * light test is off for these batches (GitHub #97).  Only the world
	 * program reads it, so the unlit path's bracket is a no-op. */
	R_SetWorldLiquid (true);
	ripples = R_WaterRipple_Surface (fa);

	/* Batch all polygons as triangles in one draw call */
	GL_ImmBegin ();
	for (p = fa->polys; ; p = p->next)
	{
		while (!p)
		{
			if (fa == last)
				goto flush;
			fa = fa->texturechain;
			p = fa->polys;
		}
		if (p->numverts < 3)
			continue;

		/* Check buffer space: (numverts-2)*3 triangle verts */
		if (GL_ImmCount() + (p->numverts - 2) * 3 >= GL_IMM_MAX_VERTS - 6)
		{
			GL_ImmEnd (GL_TRIANGLES, prog);
			GL_ImmBegin ();
		}

		/* Fan → triangles */
		for (i = 2; i < p->numverts; i++)
		{
			int vi;
			for (vi = 0; vi < 3; vi++)
			{
				int idx = (vi == 0) ? 0 : (vi == 1) ? i - 1 : i;
				v = p->verts[idx];
				os = v[3];
				ot = v[4];

				nz = v[2];
				if (ripple > 0 && !LiquidRim (p)[idx])
					nz += R_WaterRipple (v[0], v[1], wtime, ripple * warpamt);

				if (pixelwarp)
				{	/* raw coords; the shader warps them */
					s = os * (1.0/64);
					t = ot * (1.0/64);
				}
				else
				{
					s = os + warpamt * turbsin[(int)((ot*0.125 + wtime) * TURBSCALE) & 255];
					s *= (1.0/64);
					t = ot + warpamt * turbsin[(int)((os*0.125 + wtime) * TURBSCALE) & 255];
					t *= (1.0/64);
				}

				GL_ImmTexCoord2f (s, t);
				/* Baked by GL_BuildLightmaps, from the vertex's
				 * UNwarped position -- the ripple below moves the
				 * water, not the light falling on it. */
				if (lit)
					GL_ImmLMCoord2f (v[5], v[6]);
				if (motion)
				{
					/* Shinywater uses the same projection as chrome,
					 * but (1 + Ry, 1 - Rz) at the unrippled vertex
					 * and a separately animated scale on each axis. */
					static const float zero[2] = {0, 0};
					float uv[2];

					TextEff_ChromeUV (r_refdef.vieworg, v, fa->plane->normal, 2.0f, zero, uv);
					GL_ImmWaterVertex (v[0], v[1], nz, uv[0] * motion[0] + motion[2],
							   uv[1] * motion[1] + motion[2]);
				}
				else
					GL_ImmVertex3f (v[0], v[1], nz);
			}
		}
	}
flush:
	GL_ImmEnd (GL_TRIANGLES, prog);

	/* Back to rest before anything else draws.  gl_shader_alias is shared with
	 * models, sprites and brush polys, and a hot u_turb would warp their
	 * texture lookups too.  uhexen2-9o7u
	 *
	 * The world program used to need more than this, a clear on the program
	 * itself (uhexen2-a5nn.2), because the opaque world paths uploaded their
	 * uniforms by hand and never pushed a u_turb.  Since #450 W2 every one of
	 * them writes the warp as 0 in its own R_SetWorldFrag. */
	GL_SetTurb (0.0f, 0.0f);
	/* Same reason for the span cell (#176): the world program goes back to
	 * the world's, the shared alias program to none. */
	R_SetSpanCell (prog, lit ? R_SpanCell (false) : 0.0f);
	R_SetWorldLiquid (false);
	if (ripples)
		R_WaterRipple_Release ();
	if (planar)
		R_WaterReflect_Release ();

	if (lit)
		R_LitWaterReleaseTextures ();
}


/*
=============
GL_ReportSubdivision  (uhexen2-9o7u)

Print what the current gl_subdivide_size actually cost this model, then reset.
Called once per model right before the T-junction pass, so it covers exactly
the surfaces GL_SubdivideSurface just processed.

Verts per period is the number that matters: the warp's spatial period is
16*pi ~= 50.3 texture units, so anything below 2 is under Nyquist and the
piecewise-linear interpolation between tile corners aliases the sine instead
of reconstructing it.  The stock 64 gives 0.79.
=============
*/
static void GL_ReportSubdivision (qmodel_t *mod)
{
	float	size = R_SubdivideSize ();

	if (subdiv_surfaces)
		Con_Tracef ("Liquid subdivision: %s, size %g (%.2f samples per period)\n"
			    "  %s surfaces, %s polygons, %s vertices\n",
			    mod->name, size, 50.265f / size, Con_Count (subdiv_surfaces),
			    Con_Count (subdiv_polys), Con_Count (subdiv_verts));

	subdiv_surfaces = subdiv_polys = subdiv_verts = 0;
}

/*
=============
GL_HealTurbTJunctions  (uhexen2-9o7u)

Each turb surface is subdivided independently by GL_SubdivideSurface, so
adjacent same-content brush surfaces routinely have T-junctions where one
side has a vertex on a shared edge that the other side treats as a single
straight segment.  The CPU per-vertex sin warp + Z-ripple then displaces
the "vertex" side off the "straight" side's interpolated line, producing
visible cracks/seams (Mathuzzz's small-brush-lava artifact).

Fix: walk every turb poly, find any other turb vertex that lies strictly
inside one of its edges, and insert it as a Steiner point.  After this
pass, every shared world edge between turb surfaces has the same vertex
set on both sides, so any deterministic per-vertex warp matches.

Memory: replaced polys allocate a new glpoly_t on the hunk; the old poly
becomes unreachable (hunk doesn't free, but this runs once at map load).
=============
*/
/* Spatial-hash cell size for the T-junction search below.  Independent of
 * gl_subdivide_size: the edge query walks every cell its bounding box spans
 * (plus a margin), so a finer or coarser subdivision only changes how many
 * points land per bucket, never whether one is found. */
#define TJ_CELL_BITS	6				/* 64 units */
#define TJ_CELL		(1 << TJ_CELL_BITS)
#define TJ_HASH_BITS	14
#define TJ_HASH_SIZE	(1 << TJ_HASH_BITS)
#define TJ_HASH_MASK	(TJ_HASH_SIZE - 1)
#define TJ_EPS		0.5f			/* endpoint coincidence */
#define TJ_EPS_SQ	(TJ_EPS * TJ_EPS)
#define TJ_PERP_EPS	0.5f			/* perpendicular distance to edge */
#define TJ_PERP_EPS_SQ	(TJ_PERP_EPS * TJ_PERP_EPS)
#define TJ_T_MIN	0.001f			/* min/max parametric t along edge */
#define TJ_T_MAX	0.999f
#define TJ_MAX_INSERTS_PER_EDGE	16
#define TJ_MAX_EDGES_PER_POLY	64

static int TJ_HashCell (int cx, int cy, int cz)
{
	unsigned h = ((unsigned)cx * 73856093u) ^
		     ((unsigned)cy * 19349663u) ^
		     ((unsigned)cz * 83492791u);
	return (int)(h & TJ_HASH_MASK);
}

static void GL_HealTurbTJunctions (qmodel_t *mod)
{
	msurface_t	*surf;
	glpoly_t	*p, **prev_link;
	int		i, si, vi, k;
	int		total_verts = 0;
	int		total_polys = 0;
	int		nverts = 0;
	int		healed_edges = 0;
	int		healed_polys = 0;

	vec3_t		*pts = NULL;
	int		*pts_next = NULL;
	int		*cell_head = NULL;

	struct tj_insert {
		float	t;
		float	pos[3];
	} edge_inserts[TJ_MAX_EDGES_PER_POLY][TJ_MAX_INSERTS_PER_EDGE];
	int		n_edge_inserts[TJ_MAX_EDGES_PER_POLY];

	/* Count turb verts to size scratch */
	for (si = 0; si < mod->numsurfaces; si++)
	{
		surf = &mod->surfaces[si];
		if (!(surf->flags & SURF_DRAWTURB))
			continue;
		for (p = surf->polys; p; p = p->next)
		{
			total_verts += p->numverts;
			total_polys++;
		}
	}
	if (total_verts == 0)
		return;

	/* malloc, NOT Z_Malloc, and NOT the hunk either.  uhexen2-oq51.
	 *
	 * These three are scratch, freed at the cleanup label below, but the
	 * first two are sized by the model's TOTAL TURB VERTEX COUNT -- and the
	 * zone is a small fixed pool (ZONE_DEFSIZE, 2 MB on the client) carved
	 * once at startup for small persistent allocations.  Putting a
	 * geometry-proportional array in it makes map loading fail as a function
	 * of gl_subdivide_size: on sot/egypt.bsp at size 24 one model reaches
	 * 118678 turb verts, so pts takes 1.42 MB of the 2 MB zone and pts_next's
	 * 474712 bytes then cannot fit, and Z_Malloc's failure is FATAL.  The
	 * engine died on a value R_SubdivideSize above documents as legal (the
	 * range is [16,256]).
	 *
	 * The hunk is not the answer either, tempting as Hunk_LowMark /
	 * Hunk_FreeToLowMark looks: this function Hunk_AllocName's replacement
	 * glpoly_t storage further down that MUST survive the call, and a
	 * FreeToLowMark taken before that would take the healed polys with it.
	 * malloc has no interaction with either allocator and these buffers do
	 * not outlive the function. */
	pts       = (vec3_t *) malloc (total_verts * sizeof(vec3_t));
	pts_next  = (int *)    malloc (total_verts * sizeof(int));
	cell_head = (int *)    malloc (TJ_HASH_SIZE * sizeof(int));
	if (!pts || !pts_next || !cell_head)
	{
		Con_Printf ("GL_HealTurbTJunctions: out of memory for %d turb verts, "
			    "skipping T-junction heal on %s\n",
			    total_verts, mod->name ? mod->name : "(unnamed)");
		goto cleanup;
	}
	for (i = 0; i < TJ_HASH_SIZE; i++)
		cell_head[i] = -1;

	/* Bucket every turb vertex */
	for (si = 0; si < mod->numsurfaces; si++)
	{
		surf = &mod->surfaces[si];
		if (!(surf->flags & SURF_DRAWTURB))
			continue;
		for (p = surf->polys; p; p = p->next)
		{
			for (i = 0; i < p->numverts; i++)
			{
				float *v = p->verts[i];
				int cx = (int)floor(v[0] / TJ_CELL);
				int cy = (int)floor(v[1] / TJ_CELL);
				int cz = (int)floor(v[2] / TJ_CELL);
				int h  = TJ_HashCell(cx, cy, cz);
				VectorCopy (v, pts[nverts]);
				pts_next[nverts] = cell_head[h];
				cell_head[h]     = nverts;
				nverts++;
			}
		}
	}

	/* Heal each turb surface's poly chain */
	for (si = 0; si < mod->numsurfaces; si++)
	{
		surf = &mod->surfaces[si];
		if (!(surf->flags & SURF_DRAWTURB))
			continue;

		prev_link = &surf->polys;
		p = surf->polys;
		while (p)
		{
			glpoly_t *next = p->next;
			int nv = p->numverts;
			int total_inserts = 0;
			int new_nv;
			glpoly_t *newp;
			int dst;

			if (nv < 3 || nv > TJ_MAX_EDGES_PER_POLY)
			{
				prev_link = &p->next;
				p = next;
				continue;
			}

			for (i = 0; i < nv; i++)
				n_edge_inserts[i] = 0;

			/* For each edge of this poly, query the spatial hash */
			for (i = 0; i < nv; i++)
			{
				float *a, *b;
				vec3_t ab, av, perp, proj;
				float lensq, t, dsq;
				int cxlo, cylo, czlo, cxhi, cyhi, czhi, cx, cy, cz;
				float emins[3], emaxs[3];
				int j = (i + 1) % nv;

				a = p->verts[i];
				b = p->verts[j];
				VectorSubtract (b, a, ab);
				lensq = DotProduct (ab, ab);
				if (lensq < 0.001f)
					continue;

				for (k = 0; k < 3; k++)
				{
					emins[k] = (a[k] < b[k]) ? a[k] : b[k];
					emaxs[k] = (a[k] > b[k]) ? a[k] : b[k];
				}
				/* Over-query by 1 cell to cover verts that hash
				 * to a neighboring cell due to floor() rounding
				 * at a cell boundary. */
				cxlo = (int)floor(emins[0] / TJ_CELL) - 1;
				cylo = (int)floor(emins[1] / TJ_CELL) - 1;
				czlo = (int)floor(emins[2] / TJ_CELL) - 1;
				cxhi = (int)floor(emaxs[0] / TJ_CELL) + 1;
				cyhi = (int)floor(emaxs[1] / TJ_CELL) + 1;
				czhi = (int)floor(emaxs[2] / TJ_CELL) + 1;

				for (cz = czlo; cz <= czhi; cz++)
				for (cy = cylo; cy <= cyhi; cy++)
				for (cx = cxlo; cx <= cxhi; cx++)
				{
					int h = TJ_HashCell(cx, cy, cz);
					int dup;
					float *v;
					for (vi = cell_head[h]; vi != -1; vi = pts_next[vi])
					{
						v = pts[vi];
						VectorSubtract (v, a, av);
						if (DotProduct (av, av) < TJ_EPS_SQ)
							continue;
						{
							vec3_t bv;
							VectorSubtract (v, b, bv);
							if (DotProduct (bv, bv) < TJ_EPS_SQ)
								continue;
						}
						t = DotProduct (av, ab) / lensq;
						if (t < TJ_T_MIN || t > TJ_T_MAX)
							continue;
						proj[0] = a[0] + t * ab[0];
						proj[1] = a[1] + t * ab[1];
						proj[2] = a[2] + t * ab[2];
						VectorSubtract (v, proj, perp);
						dsq = DotProduct (perp, perp);
						if (dsq > TJ_PERP_EPS_SQ)
							continue;
						/* Dedup against verts already
						 * recorded on this edge (the
						 * same world position may live
						 * in many turb polys). */
						dup = 0;
						for (k = 0; k < n_edge_inserts[i]; k++)
						{
							if (fabs(edge_inserts[i][k].t - t) < TJ_T_MIN)
							{
								dup = 1;
								break;
							}
						}
						if (dup)
							continue;
						if (n_edge_inserts[i] >= TJ_MAX_INSERTS_PER_EDGE)
							continue;
						edge_inserts[i][n_edge_inserts[i]].t = t;
						edge_inserts[i][n_edge_inserts[i]].pos[0] = v[0];
						edge_inserts[i][n_edge_inserts[i]].pos[1] = v[1];
						edge_inserts[i][n_edge_inserts[i]].pos[2] = v[2];
						n_edge_inserts[i]++;
						total_inserts++;
					}
				}
			}

			if (total_inserts == 0)
			{
				prev_link = &p->next;
				p = next;
				continue;
			}

			/* Sort each edge's inserts by t (small n, bubble sort) */
			for (i = 0; i < nv; i++)
			{
				int a, c;
				for (a = 0; a < n_edge_inserts[i]; a++)
				for (c = a + 1; c < n_edge_inserts[i]; c++)
				{
					if (edge_inserts[i][c].t < edge_inserts[i][a].t)
					{
						struct tj_insert tmp = edge_inserts[i][a];
						edge_inserts[i][a] = edge_inserts[i][c];
						edge_inserts[i][c] = tmp;
					}
				}
			}

			new_nv = nv + total_inserts;
			newp = AllocWarpPoly (new_nv, surf->flags);
			newp->numverts = new_nv;
			newp->flags    = p->flags;
			VectorCopy (p->mins, newp->mins);
			VectorCopy (p->maxs, newp->maxs);
			newp->chain    = NULL;

			dst = 0;
			for (i = 0; i < nv; i++)
			{
				/* Copy original vertex */
				for (k = 0; k < VERTEXSIZE; k++)
					newp->verts[dst][k] = p->verts[i][k];
				dst++;
				/* Emit Steiner inserts on edge i */
				for (k = 0; k < n_edge_inserts[i]; k++)
				{
					float *nv2 = newp->verts[dst];
					float *pos = edge_inserts[i][k].pos;
					float ts, tt;
					nv2[0] = pos[0];
					nv2[1] = pos[1];
					nv2[2] = pos[2];
					/* Texture coords from texinfo, same
					 * formula as SubdividePolygon */
					ts = DotProduct (pos, surf->texinfo->vecs[0]);
					tt = DotProduct (pos, surf->texinfo->vecs[1]);
					nv2[3] = ts;
					nv2[4] = tt;
					nv2[5] = 0.0f;
					nv2[6] = 0.0f;
					dst++;
				}
			}

			newp->next = next;
			*prev_link = newp;
			prev_link  = &newp->next;
			p          = next;
			healed_edges += total_inserts;
			healed_polys++;
		}
	}

	Con_Tracef ("Liquid seams: %s, %s polygons\n"
		    "  %s vertices inserted into %s polygons\n",
		    mod->name ? mod->name : "(unnamed)", Con_Count (total_polys),
		    Con_Count (healed_edges), Con_Count (healed_polys));

cleanup:
	if (pts)       free (pts);
	if (pts_next)  free (pts_next);
	if (cell_head) free (cell_head);
}

/* Classify after T-junction healing so inserted vertices obey the same
 * constraint. Use BSP adjacency, not a tile's perimeter: interior joins
 * between liquid faces must still move. Mark corners too, since several
 * faces can meet the wall at a single vertex. */
static void GL_PinLiquidRims (qmodel_t *mod)
{
	int si, i, j;
	byte *solid = (byte *)calloc ((size_t)mod->numedges + mod->numvertexes, 1);
	byte *corner;

	if (!solid)
		Sys_Error ("GL_PinLiquidRims: out of memory for %s", mod->name);
	corner = solid + mod->numedges;
	for (si = 0; si < mod->numsurfaces; si++)
	{
		const msurface_t *s = &mod->surfaces[si];
		if (s->flags & SURF_DRAWTURB)
			continue;
		for (i = 0; i < s->numedges; i++)
		{
			int edge = abs (mod->surfedges[s->firstedge + i]);
			const medge_t *e = &mod->edges[edge];
			solid[edge] = 1;
			corner[e->v[0]] = corner[e->v[1]] = 1;
		}
	}

	for (si = 0; si < mod->numsurfaces; si++)
	{
		const msurface_t *s = &mod->surfaces[si];
		if (!(s->flags & SURF_DRAWTURB))
			continue;
		for (i = 0; i < s->numedges; i++)
		{
			int se = mod->surfedges[s->firstedge + i];
			const medge_t *e = &mod->edges[abs (se)];
			const float *a = mod->vertexes[e->v[se < 0]].position;
			const float *b = mod->vertexes[e->v[se >= 0]].position;
			vec3_t ab;
			float len2;
			glpoly_t *p;

			/* For a corner alone test just the start point. The next
			 * directed edge will visit the other end. */
			if (!corner[e->v[se < 0]])
				continue;
			VectorSubtract (b, a, ab);
			len2 = solid[abs (se)] ? DotProduct (ab, ab) : 0;
			for (p = s->polys; p; p = p->next)
			for (j = 0; j < p->numverts; j++)
			{
				vec3_t d;
				VectorSubtract (p->verts[j], a, d);
				if (len2 > 0)
				{
					float t = DotProduct (d, ab) / len2;
					t = CLAMP (0.0f, t, 1.0f);
					VectorMA (d, -t, ab, d);
				}
				if (DotProduct (d, d) < DIST_EPSILON * DIST_EPSILON)
					LiquidRim (p)[j] = 1;
			}
		}
	}
	free (solid);
}

void GL_FinishTurbSurfaces (qmodel_t *mod)
{
	int i;

	GL_ReportSubdivision (mod);
	for (i = 0; i < mod->numsurfaces; i++)
		if (mod->surfaces[i].flags & SURF_DRAWTURB)
		{
			if (r_turbtjunc.integer)
				GL_HealTurbTJunctions (mod);
			GL_PinLiquidRims (mod);
			break;
		}
}


/*
=============
Sky_FastColor

r_fastsky colour for the classic scrolling sky: the fog colour when fog is on,
otherwise the average of the front layer's opaque texels (skyflatcolor, worked
out in R_InitSky).  The same choice Sky_DrawSky makes for the skybox path
and Ironwail makes for both.  GitHub #323.
=============
*/
extern cvar_t	r_fastsky;
extern GLfloat	skyflatcolor[3];
extern float r_fog_density, r_fog_color[3];

static void Sky_FastColor (void)
{
	if (r_fog_density > 0)
	{
		const float *c = r_fog_color;
		GL_ImmColor4f (c[0], c[1], c[2], 1.0f);
	}
	else
		GL_ImmColor4f (skyflatcolor[0], skyflatcolor[1], skyflatcolor[2], 1.0f);
}

/*
=============
Sky_LayerFogAlpha / Sky_LayerFogColor

The two-pass scrolling sky (r_skyalpha < 1) draws with the boxside program,
which has no fog term because skybox faces share it and fog in their own flat
pass.  So the two-pass layers get that flat pass too: Sky_DrawSkyBox's
condition and alpha, blended over the front layer.  Blending the fog colour at
alpha a is mix(dst, fog, a), the same blend the single-pass ssky_layers shader
does with u_skyfog, which Fog_SetupFrame fills with these values.  GitHub #486.
=============
*/
extern float	skyfog;

static float Sky_LayerFogAlpha (void)
{
	if (r_fog_density > 0 && skyfog > 0)
		return CLAMP(0.0f, skyfog, 1.0f);
	return 0.0f;
}

static void Sky_LayerFogColor (float a)
{
	const float *c = r_fog_color;
	GL_ImmColor4f (c[0], c[1], c[2], a);
}

/*
=============
EmitSkyPolysFast

r_fastsky fill for one surface's poly chain (brush-model sky).
=============
*/
static void EmitSkyPolysFast (msurface_t *fa)
{
	glpoly_t	*p;
	float		*v;
	int		i;

	for (p = fa->polys ; p ; p = p->next)
	{
		GL_ImmBegin ();
		Sky_FastColor ();
		for (i = 0, v = p->verts[0]; i < p->numverts; i++, v += VERTEXSIZE)
			GL_ImmVertex3f (v[0], v[1], v[2]);
		GL_ImmEnd (GL_POLYGON, &gl_shader_flat);
	}
}

/*
=============
EmitSkyPolys
=============
*/
static void EmitSkyPolysMulti (msurface_t *fa)
{
	extern cvar_t r_skyspeed_back, r_skyspeed_front;
	glpoly_t	*p;
	float		*v;
	int		i;
	float	s, ss, t, tt;
	vec3_t		dir;
	float		length;
	float		alpha = CLAMP(0.0f, r_skyalpha.value, 1.0f);
	float		bspeed = r_skyspeed_back.value;
	float		fspeed = r_skyspeed_front.value;
	float		fogalpha;

	/* No alpha-threshold save/restore any more.  The sky used to be one
	 * program branching on that engine-global uniform, so this function had to
	 * borrow it and hand it back; uhexen2-nudx is what happened when it did
	 * not.  Two programs now, one per mode -- uhexen2-a5nn.4. */

	if (alpha >= 1.0f)
	{
		/* single-pass multitexture: blend both layers in the shader.
		 * One R_BindTextures call, not a slot-0 bind plus a unit-1 detour:
		 * the old GL_Bind only ever named slot 0, so the second bind above
		 * used to land on TU0 and leave TU1 holding stale contents. */
		{
			const GLuint sky_layers[2] = { solidskytexture, alphaskytexture };
			R_BindTextures (0, 2, sky_layers);
		}

		for (p = fa->polys ; p ; p = p->next)
		{
			GL_ImmBegin ();
			GL_ImmColor4f(1.0f, 1.0f, 1.0f, 1.0f);
			for (i = 0, v = p->verts[0]; i < p->numverts; i++, v += VERTEXSIZE)
			{
				VectorSubtract (v, r_origin, dir);
				dir[2] *= 3;

				length = dir[0]*dir[0] + dir[1]*dir[1] + dir[2]*dir[2];
				length = sqrt (length);
				length = 6*63/length;

				dir[0] *= length;
				dir[1] *= length;

				s = (realtime*bspeed + dir[0]) * (1.0/128);
				t = (realtime*bspeed + dir[1]) * (1.0/128);

				ss = (realtime*fspeed + dir[0]) * (1.0/128);
				tt = (realtime*fspeed + dir[1]) * (1.0/128);

				GL_ImmTexCoord2f (s, t);
				GL_ImmLMCoord2f (ss, tt);
				GL_ImmVertex3f (v[0], v[1], v[2]);
			}
			GL_ImmEnd (GL_POLYGON, &gl_shader_sky_layers);
		}
	}
	else
	{
		/* two-pass: draw back layer opaque, then front layer blended
		 * with r_skyalpha controlling the front layer's opacity */

		/* pass 1: solid (back) layer, fully opaque */
		R_BindTextureSlot (0, solidskytexture);

		for (p = fa->polys ; p ; p = p->next)
		{
			GL_ImmBegin ();
			GL_ImmColor3f(1.0f, 1.0f, 1.0f);
			for (i = 0, v = p->verts[0]; i < p->numverts; i++, v += VERTEXSIZE)
			{
				VectorSubtract (v, r_origin, dir);
				dir[2] *= 3;

				length = dir[0]*dir[0] + dir[1]*dir[1] + dir[2]*dir[2];
				length = sqrt (length);
				length = 6*63/length;

				dir[0] *= length;
				dir[1] *= length;

				s = (realtime*bspeed + dir[0]) * (1.0/128);
				t = (realtime*bspeed + dir[1]) * (1.0/128);

				GL_ImmTexCoord2f (s, t);
				GL_ImmVertex3f (v[0], v[1], v[2]);
			}
			GL_ImmEnd (GL_POLYGON, &gl_shader_sky_boxside);
		}

		/* pass 2: alpha (front) layer, blended at r_skyalpha */
		R_BindTextureSlot (0, alphaskytexture);
		R_SetBlend (true);

		for (p = fa->polys ; p ; p = p->next)
		{
			GL_ImmBegin ();
			GL_ImmColor4f(1.0f, 1.0f, 1.0f, alpha);
			for (i = 0, v = p->verts[0]; i < p->numverts; i++, v += VERTEXSIZE)
			{
				VectorSubtract (v, r_origin, dir);
				dir[2] *= 3;

				length = dir[0]*dir[0] + dir[1]*dir[1] + dir[2]*dir[2];
				length = sqrt (length);
				length = 6*63/length;

				dir[0] *= length;
				dir[1] *= length;

				ss = (realtime*fspeed + dir[0]) * (1.0/128);
				tt = (realtime*fspeed + dir[1]) * (1.0/128);

				GL_ImmTexCoord2f (ss, tt);
				GL_ImmVertex3f (v[0], v[1], v[2]);
			}
			GL_ImmEnd (GL_POLYGON, &gl_shader_sky_boxside);
		}

		/* pass 3: sky fog, blended over both layers */
		if ((fogalpha = Sky_LayerFogAlpha ()) > 0)
		{
			for (p = fa->polys ; p ; p = p->next)
			{
				GL_ImmBegin ();
				Sky_LayerFogColor (fogalpha);
				for (i = 0, v = p->verts[0]; i < p->numverts; i++, v += VERTEXSIZE)
					GL_ImmVertex3f (v[0], v[1], v[2]);
				GL_ImmEnd (GL_POLYGON, &gl_shader_flat);
			}
		}

		R_SetBlend (false);
	}
}

/*
===============
EmitBothSkyLayers

Does a sky warp on the pre-fragmented glpoly_t chain
This will be called for brushmodels, the world
will have them chained together.
===============
*/
void EmitBothSkyLayers (msurface_t *fa)
{
	if (r_fastsky.value)
		EmitSkyPolysFast (fa);
	else
		EmitSkyPolysMulti (fa);
}

#ifndef QUAKE2
extern qboolean R_CullBox (vec3_t mins, vec3_t maxs);

/*
=================
R_DrawSkyChain

Batched sky-chain renderer.  Walks every visible sky surface and
triangulates each glpoly_t fan into a single shared GL_TRIANGLES
batch.  This replaces the old per-poly GL_ImmBegin/GL_ImmEnd loop
which was costing ~12us per cycle on Mesa Iris Xe — with 2256 sky
polys on Coliseum-scale arenas that path was burning ~28ms per
frame just on driver state validation.

The warp UVs are computed inline (same formula as the legacy
EmitSkyPolysMulti); fan vertex 0 is recomputed for each emitted
triangle, but the math is a sqrt + a few multiplies and is dwarfed
by the GL submission savings.

For r_skyalpha < 1 we still take the two-pass legacy path because
batching across two render passes with different blend states is
not a clean refactor and r_skyalpha defaults to 1.
=================
*/
/* Inline sky-warp UV computation.  The macro form is used because we
 * fan-triangulate inline (vertex 0 of each poly is recomputed per
 * triangle) and the math is cheap enough that 3x redundancy is
 * dwarfed by what we save in GL submission overhead. */
#define SKYWARP_DIR(_vp, _dir) do { \
		(_dir)[0] = (_vp)[0] - r_origin[0]; \
		(_dir)[1] = (_vp)[1] - r_origin[1]; \
		(_dir)[2] = ((_vp)[2] - r_origin[2]) * 3.0f; \
		float _len = sqrt((_dir)[0]*(_dir)[0] + (_dir)[1]*(_dir)[1] + (_dir)[2]*(_dir)[2]); \
		_len = 6.0f * 63.0f / _len; \
		(_dir)[0] *= _len; \
		(_dir)[1] *= _len; \
	} while (0)

#define SKYWARP_VERT_MULTI(_v) do { \
		float *_vp = (_v); \
		float _dir[3]; \
		SKYWARP_DIR(_vp, _dir); \
		GL_ImmTexCoord2f((realtime*bspeed + _dir[0]) * (1.0f/128.0f), \
				 (realtime*bspeed + _dir[1]) * (1.0f/128.0f)); \
		GL_ImmLMCoord2f ((realtime*fspeed + _dir[0]) * (1.0f/128.0f), \
				 (realtime*fspeed + _dir[1]) * (1.0f/128.0f)); \
		GL_ImmVertex3f  (_vp[0], _vp[1], _vp[2]); \
	} while (0)

#define SKYWARP_VERT_BACK(_v) do { \
		float *_vp = (_v); \
		float _dir[3]; \
		SKYWARP_DIR(_vp, _dir); \
		GL_ImmTexCoord2f((realtime*bspeed + _dir[0]) * (1.0f/128.0f), \
				 (realtime*bspeed + _dir[1]) * (1.0f/128.0f)); \
		GL_ImmVertex3f  (_vp[0], _vp[1], _vp[2]); \
	} while (0)

#define SKYWARP_VERT_FAST(_v) do { \
		float *_vp = (_v); \
		GL_ImmVertex3f  (_vp[0], _vp[1], _vp[2]); \
	} while (0)

#define SKYWARP_VERT_FRONT(_v) do { \
		float *_vp = (_v); \
		float _dir[3]; \
		SKYWARP_DIR(_vp, _dir); \
		GL_ImmTexCoord2f((realtime*fspeed + _dir[0]) * (1.0f/128.0f), \
				 (realtime*fspeed + _dir[1]) * (1.0f/128.0f)); \
		GL_ImmVertex3f  (_vp[0], _vp[1], _vp[2]); \
	} while (0)

/*
=================
R_DrawSkyChain

Batched sky-chain renderer.  Walks every visible sky surface and
triangulates each glpoly_t fan into one shared GL_TRIANGLES batch
per pass — replaces the old per-poly GL_ImmBegin/GL_ImmEnd loop
which cost ~12us per cycle on Mesa Iris Xe (with 2256 sky polys
on Coliseum-scale arenas, that path was burning ~28ms per frame
on driver state validation alone).

For r_skyalpha >= 1: single multitexture pass (back+front blended
in shader).  For r_skyalpha < 1 (default 0.67): two passes — solid
back layer then alpha-blended front layer, then a flat sky fog pass
when fog and skyfog are on (Sky_LayerFogAlpha).  Both modes batch the
whole chain into 1 (or 2 with overflow) GL_TRIANGLES draws per
pass.
=================
*/
void R_DrawSkyChain (msurface_t *s)
{
	extern cvar_t r_skyspeed_back, r_skyspeed_front;
	msurface_t	*fa;
	glpoly_t	*p;
	int		j;
	float		alpha = CLAMP(0.0f, r_skyalpha.value, 1.0f);
	float		bspeed = r_skyspeed_back.value;
	float		fspeed = r_skyspeed_front.value;
	float		fogalpha;

	/* Per-surface bbox cull: skip surfaces fully outside the view. */
#define EMIT_LOOP(PROG, VERT_MACRO, COLOR_SETUP) \
	do { \
		GL_ImmBegin (); \
		COLOR_SETUP; \
		for (fa = s ; fa ; fa = fa->texturechain) \
		{ \
			/* Per-surface bbox = union of cached per-poly bboxes
			 * (computed once in BuildSurfaceDisplayList). */ \
			vec3_t _mins, _maxs; \
			int _has_bbox = 0; \
			for (p = fa->polys ; p ; p = p->next) \
			{ \
				int _k; \
				if (p->numverts < 3) continue; \
				if (!_has_bbox) { \
					VectorCopy (p->mins, _mins); \
					VectorCopy (p->maxs, _maxs); \
					_has_bbox = 1; \
					continue; \
				} \
				for (_k = 0; _k < 3; _k++) { \
					if (p->mins[_k] < _mins[_k]) _mins[_k] = p->mins[_k]; \
					if (p->maxs[_k] > _maxs[_k]) _maxs[_k] = p->maxs[_k]; \
				} \
			} \
			if (_has_bbox && R_CullBox (_mins, _maxs)) \
				continue; \
			for (p = fa->polys ; p ; p = p->next) \
			{ \
				if (p->numverts < 3) continue; \
				if (GL_ImmCount() + (p->numverts - 2) * 3 >= GL_IMM_MAX_VERTS - 6) { \
					GL_ImmEnd (GL_TRIANGLES, (PROG)); \
					GL_ImmBegin (); \
					COLOR_SETUP; \
				} \
				for (j = 2; j < p->numverts; j++) { \
					VERT_MACRO (p->verts[0]); \
					VERT_MACRO (p->verts[j - 1]); \
					VERT_MACRO (p->verts[j]); \
				} \
			} \
		} \
		GL_ImmEnd (GL_TRIANGLES, (PROG)); \
	} while (0)

	if (r_fastsky.value)
	{
		/* r_fastsky: one flat-colour pass, no textures, no warp UVs.
		 * Before #323 only the skybox path honoured the cvar. */
		EMIT_LOOP (&gl_shader_flat, SKYWARP_VERT_FAST, Sky_FastColor ());
	}
	else if (alpha >= 1.0f)
	{
		/* single-pass: shader blends both layers using TU0/TU1.
		 * One R_BindTextures call -- see the same fix in
		 * EmitSkyPolysMulti above. */
		{
			const GLuint sky_layers[2] = { solidskytexture, alphaskytexture };
			R_BindTextures (0, 2, sky_layers);
		}
		EMIT_LOOP (&gl_shader_sky_layers, SKYWARP_VERT_MULTI,
			   GL_ImmColor4f(1.0f, 1.0f, 1.0f, 1.0f));
	}
	else
	{
		/* two-pass: opaque back, then alpha-blended front.  Each pass is one
		 * texture with vertex UVs, which is the boxside program. */

		/* pass 1: back layer, opaque */
		R_BindTextureSlot (0, solidskytexture);
		EMIT_LOOP (&gl_shader_sky_boxside, SKYWARP_VERT_BACK,
			   GL_ImmColor3f(1.0f, 1.0f, 1.0f));

		/* pass 2: front layer, blended at r_skyalpha */
		R_BindTextureSlot (0, alphaskytexture);
		R_SetBlend (true);
		EMIT_LOOP (&gl_shader_sky_boxside, SKYWARP_VERT_FRONT,
			   GL_ImmColor4f(1.0f, 1.0f, 1.0f, alpha));

		/* pass 3: sky fog, blended over both layers */
		if ((fogalpha = Sky_LayerFogAlpha ()) > 0)
			EMIT_LOOP (&gl_shader_flat, SKYWARP_VERT_FAST,
				   Sky_LayerFogColor (fogalpha));
		R_SetBlend (false);
	}

#undef EMIT_LOOP
}

#undef SKYWARP_VERT_MULTI
#undef SKYWARP_VERT_BACK
#undef SKYWARP_VERT_FRONT
#undef SKYWARP_VERT_FAST
#undef SKYWARP_DIR

#endif


/*
=================================================================
Quake 2 environment sky
=================================================================
*/

#ifdef QUAKE2
static GLuint	sky_tex[6];
/*
=================================================================

PCX Loading

=================================================================
*/

typedef struct
{
	char	manufacturer;
	char	version;
	char	encoding;
	char	bits_per_pixel;
	unsigned short	xmin,ymin,xmax,ymax;
	unsigned short	hres,vres;
	unsigned char	palette[48];
	char	reserved;
	char	color_planes;
	unsigned short	bytes_per_line;
	unsigned short	palette_type;
	char	filler[58];
	unsigned int	data;	// unbounded
} pcx_t;

static byte	*pcx_rgb;

/*
============
LoadPCX
============
*/
void LoadPCX (fshandle_t *f)
{
	pcx_t	*pcx, pcxbuf;
	byte	palette[768];
	byte	*pix;
	int		x, y;
	int		dataByte, runLength;
	int		count;

//
// parse the PCX file
//
	FS_fread(&pcxbuf, 1, sizeof(pcxbuf), f);

	pcx = &pcxbuf;

	if (pcx->manufacturer != 0x0a
		|| pcx->version != 5
		|| pcx->encoding != 1
		|| pcx->bits_per_pixel != 8
		|| pcx->xmax >= 320
		|| pcx->ymax >= 256)
	{
		Con_Printf ("Bad pcx file\n");
		return;
	}

	// seek to palette
	FS_fseek(f, -768, SEEK_END);
	FS_fread(palette, 1, 768, f);

	FS_fseek(f, sizeof(pcxbuf) - 4, SEEK_SET);

	count = (pcx->xmax + 1) * (pcx->ymax + 1);
	pcx_rgb = Hunk_AllocName(count * 4, "pcxfile_data");

	for (y = 0 ; y <= pcx->ymax ; y++)
	{
		pix = pcx_rgb + 4*y*(pcx->xmax + 1);
		for (x = 0 ; x <= pcx->ymax ; )
		{
			dataByte = FS_fgetc(f);

			if ((dataByte & 0xC0) == 0xC0)
			{
				runLength = dataByte & 0x3F;
				dataByte = FS_fgetc(f);
			}
			else
				runLength = 1;

			while (runLength-- > 0)
			{
				pix[0] = palette[dataByte*3];
				pix[1] = palette[dataByte*3+1];
				pix[2] = palette[dataByte*3+2];
				pix[3] = 255;
				pix += 4;
				x++;
			}
		}
	}
}

/*
=========================================================

TARGA LOADING

=========================================================
*/

typedef struct _TargaHeader
{
	unsigned char	id_length, colormap_type, image_type;
	unsigned short	colormap_index, colormap_length;
	unsigned char	colormap_size;
	unsigned short	x_origin, y_origin, width, height;
	unsigned char	pixel_size, attributes;
} TargaHeader;

static TargaHeader	targa_header;
static byte		*targa_rgba;

static int fgetLittleShort (fshandle_t *f)
{
	byte	b1, b2;

	b1 = FS_fgetc(f);
	b2 = FS_fgetc(f);

	return (short)(b1 + b2*256);
}

static int fgetLittleLong (fshandle_t *f)
{
	byte	b1, b2, b3, b4;

	b1 = FS_fgetc(f);
	b2 = FS_fgetc(f);
	b3 = FS_fgetc(f);
	b4 = FS_fgetc(f);

	return b1 + (b2<<8) + (b3<<16) + (b4<<24);
}


/*
=============
LoadTGA
=============
*/
void LoadTGA (fshandle_t *fin)
{
	int		columns, rows, numPixels;
	byte	*pixbuf;
	int		row, column;

	targa_header.id_length = FS_fgetc(fin);
	targa_header.colormap_type = FS_fgetc(fin);
	targa_header.image_type = FS_fgetc(fin);

	targa_header.colormap_index = fgetLittleShort(fin);
	targa_header.colormap_length = fgetLittleShort(fin);
	targa_header.colormap_size = FS_fgetc(fin);
	targa_header.x_origin = fgetLittleShort(fin);
	targa_header.y_origin = fgetLittleShort(fin);
	targa_header.width = fgetLittleShort(fin);
	targa_header.height = fgetLittleShort(fin);
	targa_header.pixel_size = FS_fgetc(fin);
	targa_header.attributes = FS_fgetc(fin);

	if (targa_header.image_type != 2 && targa_header.image_type != 10)
		Sys_Error ("%s: Only type 2 and 10 targa RGB images supported", __thisfunc__);

	if ((targa_header.pixel_size != 32 && targa_header.pixel_size != 24) ||
			targa_header.colormap_type !=0)
		Sys_Error ("%s: Only 32 or 24 bit images supported (no colormaps)", __thisfunc__);

	columns = targa_header.width;
	rows = targa_header.height;
	numPixels = columns * rows;

	targa_rgba = Hunk_AllocName(numPixels * 4, "tgafile_data");

	if (targa_header.id_length != 0)	// skip TARGA image comment
		FS_fseek(fin, targa_header.id_length, SEEK_CUR);

	if (targa_header.image_type == 2)
	{
	// Uncompressed, RGB images
		for (row = rows-1; row >= 0; row--)
		{
			pixbuf = targa_rgba + row*columns*4;
			for (column = 0; column < columns; column++)
			{
				unsigned char	red, green, blue, alphabyte;
				switch (targa_header.pixel_size)
				{
				case 24:
					blue = FS_fgetc(fin);
					green = FS_fgetc(fin);
					red = FS_fgetc(fin);
					*pixbuf++ = red;
					*pixbuf++ = green;
					*pixbuf++ = blue;
					*pixbuf++ = 255;
					break;
				case 32:
					blue = FS_fgetc(fin);
					green = FS_fgetc(fin);
					red = FS_fgetc(fin);
					alphabyte = FS_fgetc(fin);
					*pixbuf++ = red;
					*pixbuf++ = green;
					*pixbuf++ = blue;
					*pixbuf++ = alphabyte;
					break;
				}
			}
		}
	}
	else if (targa_header.image_type == 10)
	{
	// Runlength encoded RGB images
		unsigned char	red, green, blue, alphabyte;
		unsigned char	packetHeader, packetSize, j;
		for (row = rows-1; row >= 0; row--)
		{
			pixbuf = targa_rgba + row*columns*4;
			for (column = 0 ; column < columns ; )
			{
				packetHeader = FS_fgetc(fin);
				packetSize = 1 + (packetHeader & 0x7f);
				if (packetHeader & 0x80)
				{	// run-length packet
					switch (targa_header.pixel_size)
					{
					case 24:
						blue = FS_fgetc(fin);
						green = FS_fgetc(fin);
						red = FS_fgetc(fin);
						alphabyte = 255;
						break;
					case 32:
						blue = FS_fgetc(fin);
						green = FS_fgetc(fin);
						red = FS_fgetc(fin);
						alphabyte = FS_fgetc(fin);
						break;
					}

					for (j = 0; j < packetSize; j++)
					{
						*pixbuf++ = red;
						*pixbuf++ = green;
						*pixbuf++ = blue;
						*pixbuf++ = alphabyte;
						column++;
						if (column == columns)
						{	// run spans across rows
							column = 0;
							if (row > 0)
								row--;
							else
								goto breakOut;
							pixbuf = targa_rgba + row*columns*4;
						}
					}
				}
				else
				{	// non run-length packet
					for (j = 0; j < packetSize; j++)
					{
						switch (targa_header.pixel_size)
						{
						case 24:
							blue = FS_fgetc(fin);
							green = FS_fgetc(fin);
							red = FS_fgetc(fin);
							*pixbuf++ = red;
							*pixbuf++ = green;
							*pixbuf++ = blue;
							*pixbuf++ = 255;
							break;
						case 32:
							blue = FS_fgetc(fin);
							green = FS_fgetc(fin);
							red = FS_fgetc(fin);
							alphabyte = FS_fgetc(fin);
							*pixbuf++ = red;
							*pixbuf++ = green;
							*pixbuf++ = blue;
							*pixbuf++ = alphabyte;
							break;
						}
						column++;
						if (column == columns)
						{	// pixel packet run spans across rows
							column = 0;
							if (row > 0)
								row--;
							else
								goto breakOut;
							pixbuf = targa_rgba + row*columns*4;
						}
					}
				}
			}
			breakOut:;
		}
	}

	FS_fclose(fin);
}


/*
==================
R_LoadSkys
==================
*/

static char	*suf[6] = {"rt", "bk", "lf", "ft", "up", "dn"};

void R_LoadSkys (void)
{
	int	i, mark;
	fshandle_t	fh;
	char	name[64], texname[20];

	for (i = 0; i < 6; i++)
	{
		q_snprintf (name, sizeof(name), "gfx/env/bkgtst%s.tga", suf[i]);
		if (FS_OpenFileHandle (name, &fh, NULL) < 0)
		{
			Con_Printf ("Couldn't load %s\n", name);
			continue;
		}

		mark = Hunk_LowMark();
		LoadTGA (&fh);
	//	LoadPCX (&fh);

		q_snprintf(texname, sizeof(texname), "skybox%i", i);
		sky_tex[i] = GL_LoadTexture(texname, targa_rgba, 256, 256, TEX_RGBA|TEX_LINEAR);
		Hunk_FreeToLowMark(mark);
	}
}


static vec3_t	skyclip[6] =
{
	{  1,  1,  0 },
	{  1, -1,  0 },
	{  0, -1,  1 },
	{  0,  1,  1 },
	{  1,  0,  1 },
	{ -1,  0,  1 }
};

//int	c_sky;

// 1 = s, 2 = t, 3 = 2048
static int	st_to_vec[6][3] =
{
	{  3, -1,  2 },
	{ -3,  1,  2 },

	{  1,  3,  2 },
	{ -1, -3,  2 },

	{ -2, -1,  3 },	// 0 degrees yaw, look straight up
	{  2, -1, -3 }	// look straight down

//	{ -1,  2,  3 },
//	{  1,  2, -3 }
};

// s = [0]/[2], t = [1]/[2]
static int	vec_to_st[6][3] =
{
	{ -2,  3,  1 },
	{  2,  3, -1 },

	{  1,  3,  2 },
	{ -1,  3, -2 },

	{ -2, -1,  3 },
	{ -2,  1, -3 }

//	{ -1,  2,  3 },
//	{  1,  2, -3 }
};

static float	skymins[2][6], skymaxs[2][6];

static void DrawSkyPolygon (int nump, vec3_t vecs)
{
	int		i, j;
	vec3_t	v, av;
	float	s, t, dv;
	int		axis;
	float	*vp;

//	c_sky++;
#if 0
	GL_ImmBegin ();
	for (i = 0; i < nump; i++, vecs += 3)
	{
		VectorAdd(vecs, r_origin, v);
		GL_ImmVertex3f (v[0], v[1], v[2]);
	}
	GL_ImmEnd (GL_POLYGON, &gl_shader_world);
	return;
#endif
	// decide which face it maps to
	VectorClear (v);
	for (i = 0, vp = vecs; i < nump; i++, vp += 3)
	{
		VectorAdd (vp, v, v);
	}
	av[0] = fabs(v[0]);
	av[1] = fabs(v[1]);
	av[2] = fabs(v[2]);
	if (av[0] > av[1] && av[0] > av[2])
	{
		if (v[0] < 0)
			axis = 1;
		else
			axis = 0;
	}
	else if (av[1] > av[2] && av[1] > av[0])
	{
		if (v[1] < 0)
			axis = 3;
		else
			axis = 2;
	}
	else
	{
		if (v[2] < 0)
			axis = 5;
		else
			axis = 4;
	}

	// project new texture coords
	for (i = 0; i < nump; i++, vecs += 3)
	{
		j = vec_to_st[axis][2];
		if (j > 0)
			dv = vecs[j - 1];
		else
			dv = -vecs[-j - 1];

		j = vec_to_st[axis][0];
		if (j < 0)
			s = -vecs[-j -1] / dv;
		else
			s = vecs[j-1] / dv;

		j = vec_to_st[axis][1];
		if (j < 0)
			t = -vecs[-j -1] / dv;
		else
			t = vecs[j-1] / dv;

		if (s < skymins[0][axis])
			skymins[0][axis] = s;
		if (t < skymins[1][axis])
			skymins[1][axis] = t;
		if (s > skymaxs[0][axis])
			skymaxs[0][axis] = s;
		if (t > skymaxs[1][axis])
			skymaxs[1][axis] = t;
	}
}

#define	MAX_CLIP_VERTS	64
static void ClipSkyPolygon (int nump, vec3_t vecs, int stage)
{
	float	*norm;
	float	*v;
	qboolean	front, back;
	float	d, e;
	float	dists[MAX_CLIP_VERTS];
	int		sides[MAX_CLIP_VERTS];
	vec3_t	newv[2][MAX_CLIP_VERTS];
	int		newc[2];
	int		i, j;

	if (nump > MAX_CLIP_VERTS-2)
		Sys_Error ("%s: MAX_CLIP_VERTS", __thisfunc__);
	if (stage == 6)
	{	// fully clipped, so draw it
		DrawSkyPolygon (nump, vecs);
		return;
	}

	front = back = false;
	norm = skyclip[stage];
	for (i = 0, v = vecs; i < nump; i++, v += 3)
	{
		d = DotProduct (v, norm);
		if (d > ON_EPSILON)
		{
			front = true;
			sides[i] = SIDE_FRONT;
		}
		else if (d < ON_EPSILON)
		{
			back = true;
			sides[i] = SIDE_BACK;
		}
		else
			sides[i] = SIDE_ON;
		dists[i] = d;
	}

	if (!front || !back)
	{	// not clipped
		ClipSkyPolygon (nump, vecs, stage+1);
		return;
	}

	// clip it
	sides[i] = sides[0];
	dists[i] = dists[0];
	VectorCopy (vecs, (vecs+(i*3)) );
	newc[0] = newc[1] = 0;

	for (i = 0, v = vecs; i < nump; i++, v += 3)
	{
		switch (sides[i])
		{
		case SIDE_FRONT:
			VectorCopy (v, newv[0][newc[0]]);
			newc[0]++;
			break;
		case SIDE_BACK:
			VectorCopy (v, newv[1][newc[1]]);
			newc[1]++;
			break;
		case SIDE_ON:
			VectorCopy (v, newv[0][newc[0]]);
			newc[0]++;
			VectorCopy (v, newv[1][newc[1]]);
			newc[1]++;
			break;
		}

		if (sides[i] == SIDE_ON || sides[i+1] == SIDE_ON || sides[i+1] == sides[i])
			continue;

		d = dists[i] / (dists[i] - dists[i+1]);
		for (j = 0; j < 3; j++)
		{
			e = v[j] + d*(v[j+3] - v[j]);
			newv[0][newc[0]][j] = e;
			newv[1][newc[1]][j] = e;
		}
		newc[0]++;
		newc[1]++;
	}

	// continue
	ClipSkyPolygon (newc[0], newv[0][0], stage+1);
	ClipSkyPolygon (newc[1], newv[1][0], stage+1);
}

/*
=================
R_DrawSkyChain
=================
*/
extern qboolean R_CullBox (vec3_t mins, vec3_t maxs);

void R_DrawSkyChain (msurface_t *s)
{
	msurface_t	*fa;
	int		i, j;
	vec3_t	verts[MAX_CLIP_VERTS];
	vec3_t	mins, maxs;
	glpoly_t	*p;
	float		*v0;

//	c_sky = 0;
	R_BindTextureSlot (0, solidskytexture);

	// calculate vertex values for sky box
	for (fa = s ; fa ; fa = fa->texturechain)
	{
		for (p = fa->polys ; p ; p = p->next)
		{
			if (p->numverts < 3)
				continue;

			/* Frustum-cull the poly's world-space bbox before
			 * the recursive 6-plane ClipSkyPolygon walk. On big
			 * arena maps with thousands of sky polys (Coliseum
			 * of War: 2256), most are off-screen each frame and
			 * don't contribute to skybox face bounds — same
			 * optimization as Sky_ProcessPoly in gl_sky.c. */
			v0 = p->verts[0];
			VectorCopy (v0, mins);
			VectorCopy (v0, maxs);
			for (i = 1; i < p->numverts; i++)
			{
				float *v = p->verts[i];
				for (j = 0; j < 3; j++)
				{
					if (v[j] < mins[j]) mins[j] = v[j];
					if (v[j] > maxs[j]) maxs[j] = v[j];
				}
			}
			if (R_CullBox (mins, maxs))
				continue;

			for (i = 0; i < p->numverts; i++)
			{
				VectorSubtract (p->verts[i], r_origin, verts[i]);
			}
			ClipSkyPolygon (p->numverts, verts[0], 0);
		}
	}
}


/*
==============
R_ClearSkyBox
==============
*/
void R_ClearSkyBox (void)
{
	int		i;

	for (i = 0; i < 6; i++)
	{
		skymins[0][i] = skymins[1][i] = 9999999;	/* FIXME: change these two to FLT_MAX/-FLT_MAX */
		skymaxs[0][i] = skymaxs[1][i] = -9999999;
	}
}


static void MakeSkyVec (float s, float t, int axis)
{
	vec3_t	v, b;
	int		j, k;

	b[0] = s*2048;
	b[1] = t*2048;
	b[2] = 2048;

	for (j = 0; j < 3; j++)
	{
		k = st_to_vec[axis][j];
		if (k < 0)
			v[j] = -b[-k - 1];
		else
			v[j] = b[k - 1];
		v[j] += r_origin[j];
	}

	// avoid bilerp seam
	s = (s + 1)*0.5;
	t = (t + 1)*0.5;

	if (s < 1.0/512)
		s = 1.0/512;
	else if (s > 511.0/512)
		s = 511.0/512;
	if (t < 1.0/512)
		t = 1.0/512;
	else if (t > 511.0/512)
		t = 511.0/512;

	t = 1.0 - t;
	GL_ImmTexCoord2f (s, t);
	GL_ImmVertex3f (v[0], v[1], v[2]);
}

/*
==============
R_DrawSkyBox
==============
*/
static int	skytexorder[6] = {0, 2, 1, 3, 4, 5};

void R_DrawSkyBox (void)
{
	int		i;

	/* The sky uses the world shader but has no material or shine map. */
	GL_BindMaterialDefaults ();

#if 0
	R_SetBlend (true);
	GL_ImmColor4f (1,1,1,0.5);
	R_SetDepthTest (false);
#endif
	for (i = 0; i < 6; i++)
	{
		if ( (skymins[0][i] >= skymaxs[0][i]) || (skymins[1][i] >= skymaxs[1][i]) )
			continue;

		R_BindTextureSlot (0, sky_tex[skytexorder[i]]);
#if 0
		skymins[0][i] = -1;
		skymins[1][i] = -1;
		skymaxs[0][i] = 1;
		skymaxs[1][i] = 1;
#endif
		GL_ImmBegin ();
		GL_ImmLMCoord2f (0.0f, 0.0f);	/* no surface effects on the sky */
		MakeSkyVec (skymins[0][i], skymins[1][i], i);
		MakeSkyVec (skymins[0][i], skymaxs[1][i], i);
		MakeSkyVec (skymaxs[0][i], skymaxs[1][i], i);
		MakeSkyVec (skymaxs[0][i], skymins[1][i], i);
		GL_ImmEnd (GL_QUADS, &gl_shader_world);
	}
#if 0
	R_SetBlend (false);
	GL_ImmColor4f (1,1,1,0.5);
	R_SetDepthTest (true);
#endif
}

#endif	/* end of Quake2 sky */

//===============================================================


/*
=============
R_InitSky

A sky texture is 256*128, with the right side being a masked overlay
==============
*/
void R_InitSky (texture_t *mt)
{
	int		i, j, p;
	byte		*src;
	unsigned int	trans[128*128];
	unsigned int	transpix;
	int		r, g, b, count;
	unsigned int	*rgba;
	unsigned int *pal = mt->quake_palette ? gl_quakepalette : d_8to24table;

	src = (byte *)mt + mt->offsets[0];

	// make an average value for the back to avoid
	// a fringe on the top level
	r = g = b = 0;
	for (i = 0; i < 128; i++)
	{
		for (j = 0; j < 128; j++)
		{
			p = src[i*256 + j + 128];
			rgba = &pal[p];
			trans[(i*128) + j] = *rgba;
			r += ((byte *)rgba)[0];
			g += ((byte *)rgba)[1];
			b += ((byte *)rgba)[2];
		}
	}

	((byte *)&transpix)[0] = r / (128*128);
	((byte *)&transpix)[1] = g / (128*128);
	((byte *)&transpix)[2] = b / (128*128);
	((byte *)&transpix)[3] = 0;

	solidskytexture = GL_LoadTexture("upsky", (byte *)trans, 128, 128, TEX_RGBA|TEX_LINEAR);

	/* The front layer, plus the r_fastsky colour: the average of its opaque
	 * texels, as Ironwail's Sky_LoadTexture computes it.  The copy of that
	 * function in gl_sky.c is never called, so skyflatcolor stayed zero and
	 * r_fastsky filled the classic sky with black.  GitHub #323. */
	r = g = b = count = 0;
	for (i = 0; i < 128; i++)
	{
		for (j = 0; j < 128; j++)
		{
			p = src[i*256 + j];
			if (p == 0)
				trans[(i*128) + j] = transpix;
			else
			{
				rgba = &pal[p];
				trans[(i*128) + j] = *rgba;
				r += ((byte *)rgba)[0];
				g += ((byte *)rgba)[1];
				b += ((byte *)rgba)[2];
				count++;
			}
		}
	}

	if (count == 0)		/* fully transparent front layer: 0/0 is NaN */
		count = 1;
	skyflatcolor[0] = (float)r / (count * 255);
	skyflatcolor[1] = (float)g / (count * 255);
	skyflatcolor[2] = (float)b / (count * 255);

	alphaskytexture = GL_LoadTexture("lowsky", (byte *)trans, 128, 128, TEX_ALPHA|TEX_RGBA|TEX_LINEAR);
}

/*
=============
R_InitSkyReplacement

Replace the two layers R_InitSky built from the miptex with external images,
the jsHexen2 sky layout (#785): textures/[<map>/]<skyname>_solid and _alpha.
Runs after R_InitSky, so with nothing on disk the embedded sky stands as-is.

The shaders address both layers in normalized texcoords, so a replacement may
be any size.  The r_fastsky colour is re-derived from the new front layer the
way R_InitSky derives it, or the flat sky would keep the old art's tint.
=============
*/
void R_InitSkyReplacement (const char *skyname, const char *modelname)
{
	imgreplace_t	solid, alpha;
	char		ident[MAX_QPATH];

	if (!IMG_LoadSkyReplacement (skyname, modelname, &solid, &alpha))
		return;

	q_snprintf (ident, sizeof(ident), "%s_solid", skyname);
	solidskytexture = GL_LoadReplacement (ident, &solid, TEX_LINEAR);
	q_snprintf (ident, sizeof(ident), "%s_alpha", skyname);
	alphaskytexture = GL_LoadReplacement (ident, &alpha, TEX_LINEAR);

	/* Written in place, and left alone when the layer has no visible
	 * texel (then the embedded sky's colour from R_InitSky stands). */
	IMG_AverageOpaqueColor (&alpha, skyflatcolor);

	IMG_FreeReplacement (&solid);
	IMG_FreeReplacement (&alpha);
}
