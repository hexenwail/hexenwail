/*
 * r_surf.c -- surface-related refresh code
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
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

#include "quakedef.h"
#include "render_vis.h"
#include "bsp_liquid.h"
#include "bmodel_vbo.h"
#include "gl_sky.h"
#include "gl_shader.h"
#include "gl_uniforms.h"
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "gl_matrix.h"
#include "gl_postprocess.h"
#include "gl_lightcluster.h"
#include "r_dlightmark.h"
#include "lm_ceiling.h"
#include "lm_hdr.h"
#include "texteff.h"
#include "gl_texteff.h"		/* R_TextEff_BindWorldTexture (#809) */
#include "gl_waterreflect.h"	/* R_WaterReflect_Refracts (#1304 W2) */
#ifdef USE_SDL_GPU
#include "rg_device.h"		/* RG_Finish, R_GPU (#77) */
#endif
#ifdef __SSE2__
#include <emmintrin.h>
extern cvar_t r_simd;
#endif

const dlightmark_layout_t r_dlightmark_layout = DLIGHTMARK_LAYOUT;

/* fog globals from gl_fog.c */
extern float r_fog_density;
extern float r_fog_color[3];

int		gl_lightmap_format = GL_RGBA;
cvar_t		gl_lightmapfmt = {"gl_lightmapfmt", "GL_RGBA", CVAR_NONE};
cvar_t		r_lightmap_format = {"r_lightmap_format", "", CVAR_ARCHIVE};
static int	lm_active_fmt = LM_HDR_FMT_RGBA8;
static int	lightmap_bytes = 4;	/* 4 for RGBA8/RGB9_E5, 8 for RGBA16F */
static int	lightmap_internalformat = GL_RGBA8;	/* GL_RGBA8, GL_RGB9_E5, or GL_RGBA16F */
static GLenum	lightmap_upload_format = GL_RGBA;	/* GL_RGBA or GL_RGB (RGB9_E5) */
static GLenum	lightmap_upload_type = GL_UNSIGNED_BYTE;/* UBYTE, UINT_5_9_9_9_REV, or HALF_FLOAT */
GLuint		lightmap_textures[MAX_LIGHTMAPS];

static qboolean GL_LM_IsHDR (void)
{
	return lm_active_fmt != LM_HDR_FMT_RGBA8;
}

static void RSurf_Finish (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
		RG_Finish ();
	else
#endif
		glFinish_fp ();
}

static GLenum LM_GetError (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU ())
		return GL_NO_ERROR;
#endif
	return glGetError_fp ();
}

/* Bindless texture SSBO for draw call data */

/* uhexen2-iihz/SoT crash fix: blocklightscolor is sized for
 * the lightmap atlas page (BLOCK_WIDTH * BLOCK_HEIGHT), not the legacy
 * 18*18 Quake surface cap.  AllocBlock won't place a single surface
 * larger than one atlas page anyway, so this is a hard ceiling.  SoT
 * has surfaces with extents > 256 world units (smax*tmax > 324) that
 * overflowed the old buffer the moment my R_RecursiveWorldNode hook
 * exposed them to R_BuildLightMap — caught by glibc fortified memset
 * as a SIGABRT during SoT map load on r7.
 *
 * uhexen2-vfvh: raised 128 -> 256 to match MAX_SURFACE_LIGHTMAP (255), the
 * largest surface Mod_CalcSurfaceExtents will admit.  The two had disagreed
 * since MAX_SURFACE_LIGHTMAP was raised for SoT: a surface between 129 and
 * 255 luxels across loaded fine and then died in AllocBlock, which could
 * not place it in any page however many pages existed — reported as the
 * misleading "AllocBlock: full".  The page must be at least as big as the
 * biggest surface the loader accepts, or the loader's limit is a lie.
 * Costs 768 KB more in the working buffer below; pages themselves are
 * allocated on demand. */
/* uhexen2-jwzf: 256 -> 260 to make room for LM_GUTTER on both sides of the
 * largest surface the loader will admit.  MAX_SURFACE_LIGHTMAP is 255, so a
 * padded worst case is 255 + 2*2 = 259 and the page must be at least that or
 * AllocBlock would start rejecting surfaces it accepts today.  Nothing here
 * requires a power of two -- every use of these is a multiply or an add, the
 * atlas carries no mipmaps and samples GL_LINEAR/GL_CLAMP_TO_EDGE, and NPOT is
 * core in both GL 3+ and ES 3.0.  Costs about 40 KB across blocklightscolor
 * and allocated[], plus 8 KB per page actually allocated. */
#define	BLOCK_WIDTH	260
#define	BLOCK_HEIGHT	260

/* Luxels of padding reserved around every surface's lightmap rect.
 *
 * Bilinear needs none: LM_SurfaceLightmapUV's "+ 8" half-luxel inset centres
 * the sample so a +/-0.5 texel footprint stays inside the rect, which is
 * exactly what that inset was sized for and no more.  Bicubic
 * (r_lightmap_bicubic, engine/shaders/bicubic_lm.inc) has the 4x4 B-spline
 * support, so from the edge luxels it reaches one luxel before the rect and
 * two past it.
 * AllocBlock packed surfaces edge to edge, so those taps landed on an
 * unrelated surface -- or, at a page edge with the atlas on, on an unrelated
 * PAGE -- and drew bright or dark seams along surface boundaries.
 *
 * 2 rather than the strictly-needed 1-before/2-after: a single symmetric
 * number keeps AllocBlock, the dirty rect and the gutter fill all agreeing
 * without three off-by-one opportunities, and the extra luxel is free next to
 * the rounding the allocator does anyway. */
#define	LM_GUTTER	2

static unsigned int	blocklightscolor[BLOCK_WIDTH*BLOCK_HEIGHT*3];	// colored light support. *3 for RGB to the definitions at the top

static glpoly_t	*lightmap_polys[MAX_LIGHTMAPS];
static qboolean	lightmap_modified[MAX_LIGHTMAPS];

/* Atlas pages pushed to the GPU this frame; reported by r_speeds 2 beside
 * the `lmup` timer.  This is the acceptance measure for clustered dynamic
 * lighting (uhexen2-26bm): with the froxel path shading the world a torch
 * no longer dirties a lightmap page, so a scene whose only moving light is
 * dynamic reads 0 here where it used to read a page per torch per frame.
 * A count and not just the timer beside it because "is it zero" is the
 * question and 0.0 ms rounds.  Defined here rather than with the other
 * rprof_* counters further down because R_UpdateLightmaps writes it and
 * comes first in the file.  Read by gl_rmain.c via extern. */
int	rprof_lm_pages_uploaded;

/* GPU lightstyles (GitHub #439).  When on, the atlas holds each surface's
 * FIRST style's raw samples, not the CPU's combined light, and three layer
 * atlases at the same UVs hold styles 2-4.  The world shader sums the layers
 * weighted by LightStyles[] from the light-cluster SSBO, so an animated light
 * costs neither a rebuild nor an upload.  Every layer's alpha carries its
 * own style index, 255 meaning "no style here" (the layers are cleared to
 * it): an index is constant over a surface's rect and its gutter, so no
 * filter tap ever blends two.  lm_gpu_styles is the mode the lightmaps were
 * BUILT in; R_LightStyles_FrameSetup rebuilds them when the wanted mode
 * changes.  Ironwail's design, with same-UV layer textures instead of its
 * side-by-side atlas packing. */
static qboolean	lm_gpu_styles;
static GLuint	lm_style_layers[3];
static void LM_DeleteStyleLayers (void);
/* Deluxemaps (#1304 L3): light-direction textures at the lightmap's UVs
 * (LM_BuildDeluxemap) — a single atlas when lm_atlas_texture is live, or
 * per-page textures mirroring lightmap_textures[0..lm_pages_used-1] when
 * gl_lmatlas is 0 (or atlas stitching fell back).  Zero / 0 pages when no
 * model of the map came with a deluxemap. */
static GLuint	lm_deluxe_texture;
static GLuint	lm_deluxe_pages_tex[MAX_LIGHTMAPS];
static int	lm_deluxe_pages;
static void LM_DeleteDeluxemap (void);
static void LM_RebuildSurfaces (void);
void R_RebuildAllLightmaps (void);

/* Dirty rect per lightmap page for sub-image uploads */
static int	lightmap_rectmin[MAX_LIGHTMAPS][2]; /* x, y */
static int	lightmap_rectmax[MAX_LIGHTMAPS][2]; /* x, y */

/* Every caller passes a surface's own rect.  The gutter around it is rebuilt
 * whenever the rect is (see LM_FillGutter), so it has to travel to the GPU with
 * it -- expanding here rather than at six call sites keeps the two definitions
 * of "this surface's footprint" from drifting apart.  Clamped to the page: a
 * surface at the very edge has its gutter inside the page by construction, but
 * the arithmetic should not depend on that being true.  uhexen2-jwzf. */
static void LM_ExpandDirtyRect (int page, int x, int y, int w, int h)
{
	x -= LM_GUTTER;
	y -= LM_GUTTER;
	w += LM_GUTTER * 2;
	h += LM_GUTTER * 2;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > BLOCK_WIDTH)  w = BLOCK_WIDTH  - x;
	if (y + h > BLOCK_HEIGHT) h = BLOCK_HEIGHT - y;
	if (w <= 0 || h <= 0)
		return;

	if (!lightmap_modified[page])
	{
		lightmap_modified[page] = true;
		lightmap_rectmin[page][0] = x;
		lightmap_rectmin[page][1] = y;
		lightmap_rectmax[page][0] = x + w;
		lightmap_rectmax[page][1] = y + h;
	}
	else
	{
		if (x < lightmap_rectmin[page][0])
			lightmap_rectmin[page][0] = x;
		if (y < lightmap_rectmin[page][1])
			lightmap_rectmin[page][1] = y;
		if (x + w > lightmap_rectmax[page][0])
			lightmap_rectmax[page][0] = x + w;
		if (y + h > lightmap_rectmax[page][1])
			lightmap_rectmax[page][1] = y + h;
	}
}

static int	allocated[MAX_LIGHTMAPS][BLOCK_WIDTH];

// the lightmap texture data needs to be kept in
// main memory so texsubimage can update properly
//
/* Grown on demand by AllocBlock rather than declared at the MAX_LIGHTMAPS
 * worst case: 512 pages of 256x256 would be 128 MB of BSS carried by every
 * map however small, which is dead weight on desktop and fatal to the
 * WASM build's linear memory.  Sized at 4 bytes/texel regardless of the
 * current lightmap_bytes, because gl_lightmapfmt can change lightmap_bytes
 * at runtime and every index into this buffer scales by it.  uhexen2-vfvh. */
static size_t		lightmap_page_bytes = BLOCK_WIDTH * BLOCK_HEIGHT * 4;
static byte		*lightmaps;
static unsigned int	lightmap_pages_alloced;
static float		*blocklightshdr;	/* allocated on first HDR lightmap build (#1304 L5) */

/* Lightmap atlas — all pages in one 2D texture, a fixed 8 columns wide by
 * however many rows the loaded map needs (256x256 pages, so 2048 x N*256).
 * The row count is deliberately NOT a compile-time constant: surface UVs are
 * baked against the atlas height, so a fixed worst-case height would force
 * every map to allocate the full 2048x16384 texture.  Sizing to the pages
 * actually used keeps ordinary maps well under their old footprint while
 * letting a huge map grow.  Set once per map load, before any UVs are baked.
 *
 * The column count is chosen to hold the atlas width at 2048 now that pages
 * are 256 wide: WebGL2 only guarantees GL_MAX_TEXTURE_SIZE 2048, and the
 * WASM build has to keep fitting.  Height is the axis we grow instead. */
#define LM_ATLAS_COLS	8
#define LM_ATLAS_WIDTH	(LM_ATLAS_COLS * BLOCK_WIDTH)	/* 2048 */
GLuint	lm_atlas_texture;	/* non-static — accessed by gl_worldcull.c */
static int	lm_pages_used;		/* lightmap pages the current map filled */
static int	lm_atlas_rows;		/* atlas rows covering lm_pages_used */
static int	lm_atlas_height;	/* lm_atlas_rows * BLOCK_HEIGHT */
static size_t	lm_atlas_lit_texels;	/* non-black texels in the last stitch */
qboolean	lm_atlas_enabled;	/* false = fall back to per-surface binds */

/*
==================
LM_EnsurePages

Make sure the lightmaps[] backing store covers `pages` pages, growing
geometrically.  Returns false only if the allocation fails.  Callers must
not hold a pointer into lightmaps[] across this — it reallocates.
==================
*/
static qboolean LM_EnsurePages (unsigned int pages)
{
	byte		*grown;
	unsigned int	want;
	size_t		need_page_bytes = (size_t)BLOCK_WIDTH * BLOCK_HEIGHT * (size_t)lightmap_bytes;
	qboolean	bpp_grew = (need_page_bytes > lightmap_page_bytes);
	size_t		new_page_bytes = bpp_grew ? need_page_bytes : lightmap_page_bytes;

	if (pages <= lightmap_pages_alloced && !bpp_grew)
		return true;
	if (pages > MAX_LIGHTMAPS)
		return false;

	want = lightmap_pages_alloced ? lightmap_pages_alloced : 32;
	while (want < pages)
		want *= 2;
	if (want > MAX_LIGHTMAPS)
		want = MAX_LIGHTMAPS;

	grown = (byte *) realloc (lightmaps, (size_t)want * new_page_bytes);
	if (!grown)
		return false;

	/* Zero the fresh tail (or the whole store when page pitch grew from
	 * 4 to 8 bytes/texel): gaps between packed surfaces are never written
	 * by R_BuildLightMap but can still be reached by bilinear taps. */
	if (bpp_grew)
		memset (grown, 0, (size_t)want * new_page_bytes);
	else
		memset (grown + (size_t)lightmap_pages_alloced * new_page_bytes, 0,
			(size_t)(want - lightmap_pages_alloced) * new_page_bytes);

	lightmaps = grown;
	lightmap_page_bytes = new_page_bytes;
	lightmap_pages_alloced = want;
	return true;
}

static inline void GL_BindDiffuse (GLuint texnum)
{
	R_BindTextureSlot (0, texnum);
}

static inline void GL_BindFullbright (GLuint texnum)
{
	R_BindTextureSlot (2, texnum);
}

/* Initialized by R_NewMap and vid_restart; the first visible streamed
 * sidecar can switch it on after R_SetupFrame has already run. */
qboolean gl_materialmaps_present;

/*
===============
GL_MaterialParams

The world shader's vec3(normalmap intensity, gloss intensity, gloss exponent),
into out[3].  Both intensities zero switches the whole material path off inside
the shader, which is the state every map without material maps runs in.

Called at frame setup and on the first streamed material: the intensities are
global cvars, and whether a PARTICULAR texture has maps is expressed by what is
bound at units 3 and 4 -- the flat-normal and black-gloss sentinels are the
identity for this maths, so a texture without maps comes out unchanged without
needing a value of its own.  The result goes into the world frame record
(R_SetWorldFrame), which every world draw copies into WorldFrag (#450 W2).
uhexen2-mfql.
===============
*/
void GL_MaterialParams (float *out)
{
	float	nrm, gls;

	if (gl_materialmaps_present && r_materialmaps.integer)
	{
		nrm = r_normalmap_intensity.value;
		gls = r_gloss_intensity.value;
		if (nrm < 0.0f) nrm = 0.0f;
		if (gls < 0.0f) gls = 0.0f;
	}
	else
	{
		nrm = gls = 0.0f;
	}

	/* pow() with a zero or negative exponent returns 1 for every angle, so
	 * a mistyped r_gloss_exponent would flood the screen with flat white
	 * specular rather than doing nothing.  Floor it at 1. */
	out[0] = nrm;
	out[1] = gls;
	out[2] = q_max(1.0f, r_gloss_exponent.value);
}

/*
===============
GL_OffsetMapParams

The world shader's vec2(offset mapping mode, depth), into out[2]: mode 0 off,
1 offset, 2 relief, from r_offsetmapping, rounded down and held to that range so
a stray value picks a real mode rather than a branch nothing tests.

Off with the material maps, because the height is the normal map's alpha: a map
that loaded no sidecar has only the flat sentinel to read, whose height of 1
moves nothing, so the reads would be pure cost.  A first streamed sidecar turns
it on from the next frame, which GL_BindMaterialMaps' immediate flush does not
cover; one frame of a texture that is itself still streaming in.  #1304 M1.
===============
*/
void GL_OffsetMapParams (float *out)
{
	float	v = r_offsetmapping.value;

	/* Compared, not cast: (int) of a NaN or a huge value is undefined. */
	if (!gl_materialmaps_present || !r_materialmaps.integer || !(v >= 1.0f))
		out[0] = 0.0f;
	else
		out[0] = (v >= 2.0f) ? 2.0f : 1.0f;
	out[1] = r_offsetmapping_scale.value;
}

/*
===============
GL_BindMaterialMaps

Bind a texture's normal and gloss maps at units 3 and 4, falling back to the
sentinels when the pack shipped none.  Leaves TU0 active, like its fullbright
sibling above.  uhexen2-mfql.
===============
*/
void GL_BindMaterialMaps (const texture_t *t)
{
	float mat[3];
	qboolean activate = !gl_materialmaps_present &&
			    (t->gl_norm_texturenum || t->gl_gloss_texturenum);

	if (activate)
	{
		gl_materialmaps_present = true;
		GL_MaterialParams (mat);
	}
	R_BindTextureSlot (3,
		t->gl_norm_texturenum ? t->gl_norm_texturenum : gl_flat_normal_texture);
	R_BindTextureSlot (4,
		t->gl_gloss_texturenum ? t->gl_gloss_texturenum : gl_null_gloss_texture);
	R_BindWorldMaterial (t->gl_orm && r_materialmaps.integer, activate ? mat : NULL);
	/* The texture's jsHexen2 shine and overlay ride the same per-texture
	 * bind (#809): units 16 / 17 and WorldFrag, flushed when they change. */
	if (r_texeff_live)
		R_TextEff_BindWorldTexture (t);
}

/* Sentinels at units 3 and 4, for the world-state setup sites.  Every fragment
 * samples both when the material path is live, so something has to be bound
 * even before the first per-texture transition.  uhexen2-mfql. */
void GL_BindMaterialDefaults (void)
{
	R_BindTextureSlot (3, gl_flat_normal_texture);
	R_BindTextureSlot (4, gl_null_gloss_texture);
	R_BindWorldMaterial (false, NULL);
	if (r_texeff_live)
		R_TextEff_BindWorldClass (TEXEFF_SURF_NONE);	/* #809 */
}

/*
===============
R_LitWaterSurface

Does this liquid face render through the lightmapped world program?

DRAWTURB without DRAWTILED is precisely "liquid face that kept its lightmap":
Mod_SetDrawingFlags is the only place that decides it, GL_CreateSurfaceLightmap
packs exactly that set, and GL_BuildLightmaps bakes UVs for exactly that set.
Asking the surface rather than the model keeps a brush model loaded from its own
.bsp honest -- cl.worldmodel->haslitwater says nothing about that one.
uhexen2-a5nn.2.
===============
*/
qboolean R_LitWaterSurface (const msurface_t *fa)
{
	if (!r_litwater.integer)
		return false;
	if ((fa->flags & (SURF_DRAWTURB | SURF_DRAWTILED)) != SURF_DRAWTURB)
		return false;
	/* Turning the atlas off is a fallback, not a mode: the per-page texture
	 * is still bound below, so this only guards the case where lightmap
	 * building failed outright and there is nothing to sample. */
	return lightmap_textures[0] != 0 || lm_atlas_texture != 0;
}

/* Bind unit 1 (lightmap) and, on the per-page path when deluxemaps are live,
 * DELUXEMAP_TMU (matching direction page) for a surface (#1304 L3). */
static void LM_BindSurfaceMaps (const msurface_t *fa)
{
	if (lm_atlas_texture)
		R_BindTextureSlot (1, lm_atlas_texture);
	else
	{
		const int	page = fa->lightmaptexturenum;

		R_BindTextureSlot (1, lightmap_textures[page]);
		if (lm_deluxe_pages > 0 && r_deluxemapping.integer &&
		    page >= 0 && page < lm_deluxe_pages)
			R_BindTextureSlot (DELUXEMAP_TMU, lm_deluxe_pages_tex[page]);
	}
}

/*
===============
R_LitWaterBindTextures

Units 1..4 for a lit liquid face, the same set the world program gets from
DrawTextureChains.  Called from EmitWaterPolys rather than from its three
callers, so every path that emits a liquid surface is bound the same way and
none of them has to know which program was chosen.  Leaves TU0 active, like its
siblings above -- the diffuse is the caller's business.  uhexen2-a5nn.2.
===============
*/
void R_LitWaterBindTextures (const msurface_t *fa)
{
	const texture_t *t = fa->texinfo->texture;

	LM_BindSurfaceMaps (fa);

	/* The animated frame is not consulted for the mask.  R_DrawWaterSurfaces
	 * binds the chain's own texture at TU0 without animating it either, and
	 * a liquid miptex with an animation group is not a thing Hexen II ships. */
	R_BindTextureSlot (2,
		t->gl_fb_texturenum ? t->gl_fb_texturenum : gl_null_fb_texture);
	GL_BindMaterialMaps (t);
}

/*
===============
R_LitWaterReleaseTextures

Hand TU2 back in the state DrawTextureChains' teardown leaves it in.  TU1 is
deliberately left holding the lightmap, which is what every world path wants
anyway.  uhexen2-a5nn.2.
===============
*/
void R_LitWaterReleaseTextures (void)
{
	GL_BindFullbright (gl_null_fb_texture);
}

/*
===============
R_AddDynamicLights
===============
*/
static void R_AddDynamicLights (msurface_t *surf)
{
	int			word, lnum;
	unsigned int	pending;
	int			sd, td;
	float		dist, rad, minlight;
	vec3_t		impact, local, lorg;
	float		step[2];
	int			s, t;
	int			i;
	int			smax, tmax;
	mtexinfo_t	*tex;
	// vars for lit support
	float		cred, cgreen, cblue, brightness;
	unsigned int	*bl;
	qboolean	known;

	smax = SURF_LMWIDTH (surf);
	tmax = SURF_LMHEIGHT (surf);
	tex = surf->texinfo;
	/* luxels apart, in the units local[] is in: texture units, or world
	 * units on a BSPX DECOUPLED_LM face (#1304 L4) */
	if (surf->lm && surf->lm->decoupled)
	{
		step[0] = surf->lm->unitsper[0];
		step[1] = surf->lm->unitsper[1];
	}
	else
		step[0] = step[1] = surf->lm ? (float)(1 << surf->lm->shift) : 16.0f;

	for (word = 0; word < DLIGHTBITS_WORDS; word++)
	for (pending = surf->dlightbits[word]; pending; pending &= pending - 1)
	{
		int first = 0, end = smax;

		lnum = word * 32 + R_FirstDlightBit (pending);

		rad = cl_dlights[lnum].radius;
		/* The plane is in the surface's model space; so must the light
		 * be, for a door or plat that has moved (GitHub #495) -- the
		 * space of the entity the light came in through, when two share
		 * this submodel (#496).  false: that is not known, so the
		 * one-sided test below must not judge it. */
		known = R_DlightSurfaceOrigin (surf, lnum, cl_dlights[lnum].origin, lorg);
		dist = DotProduct (lorg, surf->plane->normal) - surf->plane->dist;
		/* One-sided (GitHub #97): a light behind the face's front plane --
		 * the BSP plane, flipped for a SURF_PLANEBACK face -- does not
		 * light it.  Liquids keep vanilla's both sides.  R_MarkLights
		 * makes the same call so such a face is not even rebuilt; this
		 * is the one that decides what lands in the lightmap. */
		if (known && r_dlight_occlusion.integer >= 1 && !(surf->flags & SURF_DRAWTURB) &&
		    ((surf->flags & SURF_PLANEBACK) ? -dist : dist) < -DLIGHT_PLANE_EPSILON)
			continue;
		rad -= fabs(dist);
		minlight = cl_dlights[lnum].minlight;
		if (rad < minlight)
			continue;
		minlight = rad - minlight;

		for (i = 0; i < 3; i++)
		{
			impact[i] = lorg[i] - surf->plane->normal[i]*dist;
		}

		if (surf->lm && surf->lm->decoupled)
		{
			local[0] = (DotProduct (impact, surf->lm->vecs[0]) + surf->lm->vecs[0][3]) * step[0];
			local[1] = (DotProduct (impact, surf->lm->vecs[1]) + surf->lm->vecs[1][3]) * step[1];
		}
		else
		{
			local[0] = DotProduct (impact, tex->vecs[0]) + tex->vecs[0][3];
			local[1] = DotProduct (impact, tex->vecs[1]) + tex->vecs[1][3];

			local[0] -= surf->texturemins[0];
			local[1] -= surf->texturemins[1];
		}

		/* Every row uses the same horizontal distances. Trim columns
		 * that cannot contribute even on the nearest row, truncating
		 * before comparison just as the luxel loop does. */
		while (first < end && (int)(local[0] - first * step[0]) >= minlight)
			first++;
		while (end > first && (int)((end - 1) * step[0] - local[0]) >= minlight)
			end--;
		if (first == end)
			continue;

		cred = cl_dlights[lnum].color[0] * 256.0f;
		cgreen = cl_dlights[lnum].color[1] * 256.0f;
		cblue = cl_dlights[lnum].color[2] * 256.0f;

		for (t = 0; t < tmax; t++)
		{
			td = local[1] - t*step[1];
			if (td < 0)
				td = -td;
			/* The distance below is at least td across the entire row. */
			if (td >= minlight)
				continue;
			bl = blocklightscolor + 3 * (t * smax + first);
			s = first;
#ifdef __SSE2__
			/* Four additive luxels occupy exactly three RGB vectors.
			 * Leave subtractive lights on the clamping path below. */
			if (r_simd.integer && !cl_dlights[lnum].dark && end - first >= 4)
			{
				const __m128i dy = _mm_set1_epi32 (td);
				const __m128 rgb0 = _mm_setr_ps (cred, cgreen, cblue, cred);
				const __m128 rgb1 = _mm_setr_ps (cgreen, cblue, cred, cgreen);
				const __m128 rgb2 = _mm_setr_ps (cblue, cred, cgreen, cblue);
				__m128 cols = _mm_setr_ps (s, s+1, s+2, s+3);

				for (; s + 4 <= end; s += 4, bl += 12, cols = _mm_add_ps (cols, _mm_set1_ps (4)))
				{
					/* Truncate before halving the minor axis, as in the
					 * scalar distance. Select the larger axis with a mask. */
					__m128 delta = _mm_sub_ps (_mm_set1_ps (local[0]), _mm_mul_ps (cols, _mm_set1_ps (step[0])));
					__m128i dx = _mm_cvttps_epi32 (_mm_and_ps (delta, _mm_castsi128_ps (_mm_set1_epi32 (0x7fffffff))));
					__m128i swap = _mm_and_si128 (_mm_cmpgt_epi32 (dx, dy), _mm_xor_si128 (dx, dy));
					__m128i major = _mm_xor_si128 (dy, swap);
					__m128i minor = _mm_xor_si128 (dx, swap);
					__m128 d = _mm_cvtepi32_ps (_mm_add_epi32 (major, _mm_srli_epi32 (minor, 1)));
					__m128 v = _mm_and_ps (_mm_cmplt_ps (d, _mm_set1_ps (minlight)), _mm_sub_ps (_mm_set1_ps (rad), d));
					__m128i *dst = (__m128i *)bl;
					__m128 a = _mm_shuffle_ps (v, v, _MM_SHUFFLE (1, 0, 0, 0));
					__m128 b = _mm_shuffle_ps (v, v, _MM_SHUFFLE (2, 2, 1, 1));
					__m128 c = _mm_shuffle_ps (v, v, _MM_SHUFFLE (3, 3, 3, 2));
					_mm_storeu_si128 (dst, _mm_add_epi32 (_mm_loadu_si128 (dst), _mm_cvttps_epi32 (_mm_mul_ps (a, rgb0))));
					_mm_storeu_si128 (dst+1, _mm_add_epi32 (_mm_loadu_si128 (dst+1), _mm_cvttps_epi32 (_mm_mul_ps (b, rgb1))));
					_mm_storeu_si128 (dst+2, _mm_add_epi32 (_mm_loadu_si128 (dst+2), _mm_cvttps_epi32 (_mm_mul_ps (c, rgb2))));
				}
			}
#endif
			for (; s < end; s++)
			{
				sd = local[0] - s*step[0];
				if (sd < 0)
					sd = -sd;
				if (sd > td)
					dist = sd + (td>>1);
				else
					dist = td + (sd>>1);
				if (dist < minlight)
				{
					brightness = rad - dist;
					if (cl_dlights[lnum].dark)
					{
						// clamp to 0
						bl[0] -= (int)(((brightness * cred) < bl[0]) ? (brightness * cred) : bl[0]);
						bl[1] -= (int)(((brightness * cgreen) < bl[1]) ? (brightness * cgreen) : bl[1]);
						bl[2] -= (int)(((brightness * cblue) < bl[2]) ? (brightness * cblue) : bl[2]);
					}
					else
					{
						bl[0] += (int)(brightness * cred);
						bl[1] += (int)(brightness * cgreen);
						bl[2] += (int)(brightness * cblue);
					}
				}

				bl += 3;
			}
		}
	}
}


/*
===============
GL_SetupLightmapFmt

Used to setup the lightmap_format and lightmap_bytes
during init from VID_Init() and at every level change
from Mod_LoadLighting().
===============
*/
void GL_SetupLightmapFmt (void)
{
	qboolean	want_luminance;

	/* GL_LUMINANCE is not a core GL 4.3 format, so glTexImage2D rejects it
	 * and the atlas samples black -- an unlit world.  Nothing in the GLSL
	 * pipeline wants it either: the shader multiplies tex*lm, while the
	 * 1-byte store this format fed wrote inverted luxels for the old
	 * GL_BLEND texenv.  Warn and use RGBA rather than refuse to start, so
	 * old configs and -lm_1 shortcuts still launch.  uhexen2-q3j7. */
	want_luminance = !q_strcasecmp(gl_lightmapfmt.string, "GL_LUMINANCE");

	if (!host_initialized) // check for cmdline overrides
	{
		if (COM_CheckParm ("-lm_1"))
			want_luminance = true;
		else if (COM_CheckParm ("-lm_4"))
			want_luminance = false;
	}

	if (want_luminance)
		Con_Printf ("gl_lightmapfmt GL_LUMINANCE not supported in the GL4 pipeline, using GL_RGBA\n");

	if (q_strcasecmp(gl_lightmapfmt.string, "GL_RGBA"))
		Cvar_SetQuick (&gl_lightmapfmt, "GL_RGBA");

	gl_lightmap_format = GL_RGBA;
	lightmap_internalformat = GL_RGBA8;
	lightmap_upload_format = GL_RGBA;
	lightmap_upload_type = GL_UNSIGNED_BYTE;
	lightmap_bytes = 4;
	lm_active_fmt = LM_HDR_FMT_RGBA8;
}

static qboolean LM_HasHDRLightdata (void)
{
	int	j;

	for (j = 1; j < MAX_MODELS; j++)
	{
		qmodel_t *m = cl.model_precache[j];
		if (!m)
			break;
		if (m->name[0] != '*' && m->type == mod_brush && m->lightdata_hdr)
			return true;
	}
	return false;
}

static int LM_IsSDLGPU (void)
{
#ifdef USE_SDL_GPU
	return R_GPU () ? 1 : 0;
#else
	return 0;
#endif
}

static void LM_ApplyFormat (int fmt)
{
	lm_active_fmt = fmt;
	lightmap_bytes = LM_HDR_FormatBytes (fmt);
	switch (fmt)
	{
	case LM_HDR_FMT_RGB9_E5:
		lightmap_internalformat = GL_RGB9_E5;
		lightmap_upload_format = GL_RGB;
		lightmap_upload_type = GL_UNSIGNED_INT_5_9_9_9_REV;
		break;
	case LM_HDR_FMT_RGBA16F:
		lightmap_internalformat = GL_RGBA16F;
		lightmap_upload_format = GL_RGBA;
		lightmap_upload_type = GL_HALF_FLOAT;
		break;
	default:
		lm_active_fmt = LM_HDR_FMT_RGBA8;
		lightmap_bytes = 4;
		lightmap_internalformat = GL_RGBA8;
		lightmap_upload_format = GL_RGBA;
		lightmap_upload_type = GL_UNSIGNED_BYTE;
		break;
	}
}

static void LM_SelectFormat (void)
{
	int	parsed = LM_HDR_ParseFormat (r_lightmap_format.string);
	int	is_gpu = LM_IsSDLGPU ();
	int	resolved;

	if (parsed < 0)
	{
		Con_Printf ("Unknown r_lightmap_format \"%s\" (expected auto, rgba8, rgb9e5, rgba16f); using auto\n",
			    r_lightmap_format.string);
		parsed = LM_HDR_FMT_AUTO;
	}
	if (parsed == LM_HDR_FMT_RGB9_E5 && is_gpu)
		Con_DPrintf ("r_lightmap_format rgb9e5: using RGBA16F on SDL_GPU\n");

	resolved = LM_HDR_ResolveFormat (parsed, LM_HasHDRLightdata () ? 1 : 0, is_gpu);
	LM_ApplyFormat (resolved);
}

/*
===============
R_BuildLightMap

Combine and scale multiple lightmaps into the 8.8 format in blocklightscolor
===============
*/
/*
================
LM_FillGutter

Replicate a surface's edge luxels outward into the LM_GUTTER border AllocBlock
reserved for it, so the taps bicubic makes outside the rect read this surface's
own light instead of whatever was packed next to it.

Edge extension rather than anything cleverer on purpose: it is what
GL_CLAMP_TO_EDGE would have done had the rect been its own texture, so the
filter behaves at a surface boundary exactly as it does against the atlas
border, and no new discontinuity is invented.

Runs on every rebuild, not just at load: the block is re-written whenever a
dlight or a light style touches it, and a stale gutter next to fresh luxels
would be its own seam.  Cost is the perimeter, against the area the caller has
already written.  uhexen2-jwzf.
================
*/
static void LM_FillGutterBpp (byte *block, int stride, int smax, int tmax, int bpp)
{
	const size_t	padw = (size_t)(smax + LM_GUTTER * 2) * bpp;
	byte		*row, *last;
	int		i, g;

	if (smax <= 0 || tmax <= 0)
		return;

	/* Sides first, so the corners come free with the rows below. */
	for (i = 0; i < tmax; i++)
	{
		row  = block + (size_t)i * stride;
		last = row + (size_t)(smax - 1) * bpp;
		for (g = 1; g <= LM_GUTTER; g++)
		{
			memcpy (row  - (size_t)g * bpp, row,  bpp);
			memcpy (last + (size_t)g * bpp, last, bpp);
		}
	}

	/* Top and bottom: whole padded rows, corners included. */
	row = block - (size_t)LM_GUTTER * bpp;
	for (g = 1; g <= LM_GUTTER; g++)
		memcpy (row - (size_t)g * stride, row, padw);

	last = block + (size_t)(tmax - 1) * stride - (size_t)LM_GUTTER * bpp;
	for (g = 1; g <= LM_GUTTER; g++)
		memcpy (last + (size_t)g * stride, last, padw);
}

static void LM_FillGutter (byte *block, int stride, int smax, int tmax)
{
	LM_FillGutterBpp (block, stride, smax, tmax, lightmap_bytes);
}

/* One style's raw samples for a surface, at 1x, into a block that has the
 * LM_GUTTER border around it, then the gutter itself.  The shape of
 * R_BuildLightMap's layer 0, for map index `map`. */
static void LM_BuildRawLayer (const msurface_t *surf, int map, byte *block, int stride)
{
	const int	smax = SURF_LMWIDTH (surf);
	const int	tmax = SURF_LMHEIGHT (surf);
	const byte	*src = surf->samples ? surf->samples + (size_t)map * smax * tmax * 3 : NULL;
	byte		*dest;
	int		i, j, r, g, b;

	for (i = 0; i < tmax; i++)
	{
		dest = block + (size_t)i * stride;
		for (j = 0; j < smax; j++, dest += 4)
		{
			r = src ? src[0] : 0;
			g = src ? src[1] : 0;
			b = src ? src[2] : 0;
			if (src)
				src += 3;
			if (!gl_coloredlight.integer)
				r = g = b = (r + g + b) / 3;
			dest[0] = r;
			dest[1] = g;
			dest[2] = b;
			dest[3] = surf->styles[map];
		}
	}
	LM_FillGutterBpp (block, stride, smax, tmax, 4);
}

/* CPU dynamic lights into the floating-point HDR accumulator (#1304 L5), used
 * on GLES3/WebGL2 or when clustered lighting is off.  Matches R_AddDynamicLights'
 * geometry and brightness scale (1.0 == 127.5 in 8-bit lightmap units, so
 * 255 == 2.0) without 8-bit saturation or integer overflow. */
static void LM_AddDynamicLightsHDR (msurface_t *surf, float *hdr)
{
	int		lnum, sd, td;
	float		dist, rad, minlight;
	vec3_t		impact, hlocal, lorg;
	int		s, t, i, smax, tmax;
	mtexinfo_t	*tex;
	float		hstep[2];
	qboolean	known;
	int		word;
	unsigned int	pending;
	const float	scale = 1.0f / 127.5f;

	smax = SURF_LMWIDTH (surf);
	tmax = SURF_LMHEIGHT (surf);
	tex = surf->texinfo;
	if (surf->lm && surf->lm->decoupled)
	{
		hstep[0] = surf->lm->unitsper[0];
		hstep[1] = surf->lm->unitsper[1];
	}
	else
	{
		float sstep = surf->lm ? (float)(1 << surf->lm->shift) : 16.0f;
		hstep[0] = sstep;
		hstep[1] = sstep;
	}

	for (word = 0; word < DLIGHTBITS_WORDS; word++)
	for (pending = surf->dlightbits[word]; pending; pending &= pending - 1)
	{
		float	cr, cg, cb;

		lnum = word * 32 + R_FirstDlightBit (pending);
		rad = cl_dlights[lnum].radius;
		known = R_DlightSurfaceOrigin (surf, lnum, cl_dlights[lnum].origin, lorg);
		dist = DotProduct (lorg, surf->plane->normal) - surf->plane->dist;
		if (known && r_dlight_occlusion.integer >= 1 && !(surf->flags & SURF_DRAWTURB) &&
		    ((surf->flags & SURF_PLANEBACK) ? -dist : dist) < -DLIGHT_PLANE_EPSILON)
			continue;
		rad -= fabs (dist);
		minlight = cl_dlights[lnum].minlight;
		if (rad < minlight)
			continue;
		minlight = rad - minlight;

		for (i = 0; i < 3; i++)
			impact[i] = lorg[i] - surf->plane->normal[i] * dist;

		if (surf->lm && surf->lm->decoupled)
		{
			hlocal[0] = (DotProduct (impact, surf->lm->vecs[0]) + surf->lm->vecs[0][3]) * hstep[0];
			hlocal[1] = (DotProduct (impact, surf->lm->vecs[1]) + surf->lm->vecs[1][3]) * hstep[1];
		}
		else
		{
			hlocal[0] = DotProduct (impact, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
			hlocal[1] = DotProduct (impact, tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];
		}

		cr = cl_dlights[lnum].color[0] * scale;
		cg = cl_dlights[lnum].color[1] * scale;
		cb = cl_dlights[lnum].color[2] * scale;

		for (t = 0; t < tmax; t++)
		{
			float *bl;
			td = (int)(hlocal[1] - t * hstep[1]);
			if (td < 0) td = -td;
			if (td >= minlight)
				continue;
			bl = hdr + (size_t)t * smax * 3;
			for (s = 0; s < smax; s++, bl += 3)
			{
				sd = (int)(hlocal[0] - s * hstep[0]);
				if (sd < 0) sd = -sd;
				dist = (float)((sd > td) ? (sd + (td >> 1)) : (td + (sd >> 1)));
				if (dist < minlight)
				{
					float b = rad - dist;
					if (cl_dlights[lnum].dark)
					{
						bl[0] = fmaxf (0.0f, bl[0] - b * cr);
						bl[1] = fmaxf (0.0f, bl[1] - b * cg);
						bl[2] = fmaxf (0.0f, bl[2] - b * cb);
					}
					else
					{
						bl[0] += b * cr;
						bl[1] += b * cg;
						bl[2] += b * cb;
					}
				}
			}
		}
	}
}

/* HDR lightmap builder for GL_RGB9_E5 and GL_RGBA16F (#1304 L5).
 * Accumulates BSPX LIGHTING_E5BGR9 (or LDR fallback samples when forced via
 * r_lightmap_format) in unclamped linear float, adds CPU dlights if needed,
 * applies the shader overbright pre-scale (0.5 when gl_overbright is on so
 * lm * u_overbright == linear light), packs without clamping, and fills the
 * LM_GUTTER border. */
static void LM_BuildHDRLightMap (msurface_t *surf, byte *dest, int stride)
{
	byte		*block = dest;
	const int	smax = SURF_LMWIDTH (surf);
	const int	tmax = SURF_LMHEIGHT (surf);
	const int	size = smax * tmax;
	const float	out_scale = (gl_overbright.integer && !r_fullbright.integer) ? 0.5f : 1.0f;
	int		i, j, maps;
	float		*bl;

	if (!blocklightshdr)
	{
		blocklightshdr = (float *) malloc ((size_t)BLOCK_WIDTH * BLOCK_HEIGHT * 3 * sizeof(float));
		if (!blocklightshdr)
			Sys_Error ("LM_BuildHDRLightMap: out of memory");
	}

	surf->cached_dlight = (surf->dlightframe == r_framecount);

	if (r_fullbright.integer || !cl.worldmodel->lightdata)
	{
		const float fb = 1.0f / out_scale;
		for (i = 0; i < size * 3; i++)
			blocklightshdr[i] = fb;
	}
	else
	{
		memset (blocklightshdr, 0, (size_t)size * 3 * sizeof(float));
		if (surf->samples_hdr && surf->styles[0] != 255)
		{
			const unsigned int *src = surf->samples_hdr;
			for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
			{
				const float fscale = (float)d_lightstylevalue[surf->styles[maps]] * (1.0f / 256.0f);
				for (i = 0; i < size; i++)
				{
					float rgb[3];
					LM_HDR_UnpackE5BGR9 (src[i], rgb);
					blocklightshdr[i * 3 + 0] += rgb[0] * fscale;
					blocklightshdr[i * 3 + 1] += rgb[1] * fscale;
					blocklightshdr[i * 3 + 2] += rgb[2] * fscale;
				}
				src += size;
			}
		}
		else if (surf->samples && surf->styles[0] != 255)
		{
			const byte *src = surf->samples;
			const int channels = size * 3;
			for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
			{
				const float fscale = (float)d_lightstylevalue[surf->styles[maps]] * (1.0f / (127.5f * 256.0f));
				for (i = 0; i < channels; i++)
					blocklightshdr[i] += (float)src[i] * fscale;
				src += channels;
			}
		}

		if (!lm_gpu_styles && r_dynamic.integer && surf->dlightframe == r_framecount)
			LM_AddDynamicLightsHDR (surf, blocklightshdr);
	}

	bl = blocklightshdr;
	for (i = 0; i < tmax; i++)
	{
		byte *row = block + (size_t)i * stride;
		for (j = 0; j < smax; j++, bl += 3)
		{
			float r = bl[0] * out_scale;
			float g = bl[1] * out_scale;
			float b = bl[2] * out_scale;

			if (!gl_coloredlight.integer)
				r = g = b = (r + g + b) * (1.0f / 3.0f);

			if (lm_active_fmt == LM_HDR_FMT_RGB9_E5)
			{
				uint32_t packed = LM_HDR_PackE5BGR9 (r, g, b);
				memcpy (row, &packed, 4);
				row += 4;
			}
			else
			{
				uint16_t half4[4];
				LM_HDR_PackRGBA16F (half4, r, g, b, 1.0f);
				memcpy (row, half4, 8);
				row += 8;
			}
		}
	}

	LM_FillGutter (block, stride, smax, tmax);
}

static void R_BuildLightMap (msurface_t *surf, byte *dest, int stride)
{
	byte		*block = dest;	/* dest is walked by the writers below */
	int		smax, tmax;
	int		t, r, s, q;
	int		i, j, size;
	byte		*lightmap;
	unsigned int	scale;
	int		maps;
	unsigned int	*blcr;
	/* GPU lightstyles: layer 0 is the first style's raw samples, at 1x
	 * (scale 256, shift 8), with that style's index in alpha. */
	const qboolean	layered = lm_gpu_styles;
	const byte	lm_alpha = layered ? (surf->styles[0] == 255 ? 0 : surf->styles[0]) : 255;

	/* Sky/turb/tiled surfaces carry placeholder extents (16384, set in
	 * Mod_SetDrawingFlags) and no lightmap samples.  A dynamic light marking
	 * a water surface near the player can reach here and drive the memset
	 * below past blocklightscolor[] (smax*tmax = 1025*1025), aborting via
	 * _FORTIFY_SOURCE.  Tiled surfaces never sample a lightmap, so skip.
	 * (uhexen2-dcz8 / SoT crash) */
	if (surf->flags & SURF_DRAWTILED)
		return;

	if (lm_active_fmt != LM_HDR_FMT_RGBA8)
	{
		for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
			surf->cached_light[maps] = d_lightstylevalue[surf->styles[maps]];
		LM_BuildHDRLightMap (surf, dest, stride);
		return;
	}

	surf->cached_dlight = (surf->dlightframe == r_framecount);

	smax = SURF_LMWIDTH (surf);
	tmax = SURF_LMHEIGHT (surf);
	size = smax*tmax;
	lightmap = surf->samples;

// set to full bright if no light data
	if (r_fullbright.integer || !cl.worldmodel->lightdata)
	{
		for (i = 0; i < size; i++)
		{
			blocklightscolor[i*3+0] =
			blocklightscolor[i*3+1] =
			blocklightscolor[i*3+2] = 65280;
		}
		goto store;
	}

	/* The shader applies the style scale and dynamic lights. Write layer
	 * zero just like the other raw layers, without an 8.8 round trip. */
	if (layered && surf->styles[0] != 255 && gl_lightmap_format == GL_RGBA)
	{
		if (lightmap)
			surf->cached_light[0] = d_lightstylevalue[surf->styles[0]];
		LM_BuildRawLayer (surf, 0, block, stride);
		return;
	}

	/* Initialize directly from the first RGB style. Only surfaces with
	 * no baked contribution need a clear before adding dynamic lights. */
	if (lightmap && surf->styles[0] != 255)
	{
		const int channels = size * 3;

		scale = d_lightstylevalue[surf->styles[0]];
		surf->cached_light[0] = scale;
		for (i = 0; i < channels; i++)
			blocklightscolor[i] = lightmap[i] * scale;

		for (maps = 1; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
		{
			lightmap += channels;
			scale = d_lightstylevalue[surf->styles[maps]];
			surf->cached_light[maps] = scale;
			for (i = 0; i < channels; i++)
				blocklightscolor[i] += lightmap[i] * scale;
		}
	}
	else
		memset (blocklightscolor, 0, size * 3 * sizeof(unsigned int));

// add all the dynamic lights (only when r_dynamic is enabled)
	if (!layered && r_dynamic.integer && surf->dlightframe == r_framecount)
		R_AddDynamicLights (surf);

// bound, invert, and shift
store:
	switch (gl_lightmap_format)
	{
	case GL_RGBA:
		blcr = &blocklightscolor[0];

		/* Ironwail-style overbright: when gl_overbright is on, build the
		 * lightmap at "1x" range (shift 8) so the fragment shader has
		 * headroom to multiply tex*lm by 2.0 before clamping at the
		 * framebuffer.  When off, fall back to the legacy "2x pre-baked"
		 * shift 7 (which clamps at the atlas).  uhexen2-f29y. */
		{
		const int lmshift = layered ? 8 : 7 + (gl_overbright.integer ? 1 : 0);
		/* What the writers below add to dest at the end of a row, which is
		 * the row stride less the smax pixels they just walked it over.  A
		 * separate name because `stride` stays the caller's row stride all
		 * the way down to LM_FillGutter, which needs the real thing: this
		 * used to decrement `stride` in place and the gutter fill then
		 * walked rows by the leftover, scattering edge luxels across other
		 * surfaces' light.  uhexen2-jwzf. */
		const int dest_step = stride - (smax << 2);
		if (gl_coloredlight.integer)
		{
			for (i = 0; i < tmax; i++, dest += dest_step)
			{
				for (j = 0; j < smax; j++)
				{
					/* scaled as a whole past 255, not per
					 * channel: lm_ceiling.h, #1310 */
					LM_CeilLuxel (blcr, lmshift, dest);
					dest[3] = lm_alpha;
					dest += 4;
					blcr += 3;
				}
			}
		}
		else
		{
			for (i = 0; i < tmax; i++, dest += dest_step)
			{
				for (j = 0; j < smax; j++)
				{
					q = blcr[0] >> lmshift; if (q > 255) q = 255;
					r = blcr[1] >> lmshift; if (r > 255) r = 255;
					s = blcr[2] >> lmshift; if (s > 255) s = 255;
					t = (q + r + s) / 3;
					if (t > 255) t = 255;
					dest[0] = t;
					dest[1] = t;
					dest[2] = t;
					dest[3] = lm_alpha;
					dest += 4;
					blcr += 3;
				}
			}
		}
		}
		break;

	default:
		Sys_Error ("Bad lightmap format");
	}

	/* The block is written; extend it into the padding AllocBlock reserved
	 * around it.  uhexen2-jwzf. */
	LM_FillGutter (block, stride, smax, tmax);
}


/*
===============
R_TextureAnimation

Returns the proper texture for a given time and base texture
===============
*/
texture_t *R_TextureAnimation (entity_t *e, texture_t *base)
{
	int		reletive;
	int		count;

	if (e->frame)
	{
		if (base->alternate_anims)
			base = base->alternate_anims;
	}

	if (base->anim_total)
	{
		reletive = (int)(cl.time*10) % base->anim_total;
		count = 0;
		while (base->anim_min > reletive || base->anim_max <= reletive)
		{
			base = base->anim_next;
			if (!base)
				Sys_Error ("%s: broken cycle", __thisfunc__);
			if (++count > 100)
				Sys_Error ("%s: infinite cycle", __thisfunc__);
		}
	}

	if (base->pending_bsp)
		Mod_UploadPendingTexture (base);
	return base;
}


/*
=============================================================

BRUSH MODELS

=============================================================
*/

/*
================
DrawGLWaterPoly

Warp the vertex coordinates
================
*/
static void DrawGLWaterPoly (glpoly_t *p)
{
	int	i;
	float	*v;
	vec3_t	nv;

	GL_ImmBegin ();
	/* color inherited from caller (R_RenderBrushPoly sets intensity/alpha) */
	v = p->verts[0];
	for (i = 0; i < p->numverts; i++, v+= VERTEXSIZE)
	{
		GL_ImmTexCoord2f (v[3], v[4]);

		if (!r_js_display.integer && r_waterwarp.integer && !GL_PostProcess_Active())
		{
			float	wamt = 8 * R_WaterWarpAmount();
			float	wt = realtime * R_WaterWarpSpeed();

			nv[0] = v[0] + wamt*sin(v[1]*0.05+wt)*sin(v[2]*0.05+wt);
			nv[1] = v[1] + wamt*sin(v[0]*0.05+wt)*sin(v[2]*0.05+wt);
			nv[2] = v[2];
			GL_ImmVertex3f (nv[0], nv[1], nv[2]);
		}
		else
		{
			GL_ImmVertex3f (v[0], v[1], v[2]);
		}
	}
	{
		const glprogram_t *prog = OIT_InPass() ? &gl_shader_alias_oit : &gl_shader_alias;
		/* An underwater wall, not a liquid (those go to EmitWaterPolys):
		 * D_DrawSpans8's cell, as DrawGLPoly (#176). */
		R_SetSpanCell (prog, R_SpanCell (false));
		GL_ImmEnd (GL_TRIANGLE_FAN, prog);
		R_SetSpanCell (prog, 0.0f);
	}
}

static void DrawGLWaterPolyMTexLM (glpoly_t *p)
{
	int	i;
	float	*v;
	vec3_t	nv;

	GL_ImmBegin ();
	/* color inherited from caller (R_RenderBrushPoly sets intensity/alpha) */
	v = p->verts[0];
	for (i = 0; i < p->numverts; i++, v+= VERTEXSIZE)
	{
		GL_ImmTexCoord2f (v[3], v[4]);
		GL_ImmLMCoord2f (v[5], v[6]);

		if (!r_js_display.integer && r_waterwarp.integer && !GL_PostProcess_Active())
		{
			float	wamt = 8 * R_WaterWarpAmount();
			float	wt = realtime * R_WaterWarpSpeed();

			nv[0] = v[0] + wamt*sin(v[1]*0.05+wt)*sin(v[2]*0.05+wt);
			nv[1] = v[1] + wamt*sin(v[0]*0.05+wt)*sin(v[2]*0.05+wt);
			nv[2] = v[2];
			GL_ImmVertex3f (nv[0], nv[1], nv[2]);
		}
		else
		{
			GL_ImmVertex3f (v[0], v[1], v[2]);
		}
	}
	/* An underwater wall on the world program, which already holds the
	 * world's span cell for the frame (#176). */
	GL_ImmEnd (GL_TRIANGLE_FAN, OIT_InPass() ? &gl_shader_world_oit : &gl_shader_world);
}

static qboolean R_DrawBrushIndexed (msurface_t *const *faces, int count, const glprogram_t *prog);

static inline void R_BrushVertex (const float *v, qboolean lightmapped)
{
	GL_ImmTexCoord2f (v[3], v[4]);
	if (lightmapped)
		GL_ImmLMCoord2f (v[5], v[6]);
	GL_ImmVertex3f (v[0], v[1], v[2]);
}

/* Keep lone fans, all-triangle lists and the static 012,023 quad path.
 * Only mixed or larger polygons need streamed indices. */
static void DrawGLPoly (msurface_t *const *faces, int count, qboolean lightmapped)
{
	GLenum mode = GL_POLYGON;
	qboolean indexed = false;
	int i, j;
	const glprogram_t *prog;

	if (lightmapped)
		prog = OIT_InPass() ? &gl_shader_world_oit : &gl_shader_world;
	else
	{
		/* A translucent or ABSLIGHT brush face: D_DrawSpans8 in 1997 (#176). */
		prog = OIT_InPass() ? &gl_shader_alias_oit : &gl_shader_alias;
		R_SetSpanCell (prog, R_SpanCell (false));
	}
	if (R_DrawBrushIndexed (faces, count, prog))
		goto done;

	if (count > 1)
	{
		int size = faces[0]->polys->numverts;
		for (i = 1; i < count && faces[i]->polys->numverts == size; i++)
			;
		mode = i == count && size == 4 ? GL_QUADS : GL_TRIANGLES;
		indexed = i != count || size > 4;
	}
	GL_ImmBegin ();
	for (i = 0; i < count; i++)
	{
		const glpoly_t *p = faces[i]->polys;
		const float *v = p->verts[0];
		if (indexed)
			GL_ImmFan (p->numverts);
		for (j = 0; j < p->numverts; j++, v += VERTEXSIZE)
			R_BrushVertex (v, lightmapped);
	}
	GL_ImmEnd (mode, prog);
done:
	if (!lightmapped)
		R_SetSpanCell (prog, 0.0f);
}



/* Public so R_DrawBrushInstanced can flush dirty rects produced by
 * R_CollectBrushInstances *this frame* before the MDI dispatch — without
 * a second upload, brush-ent surfaces sample the previous frame's atlas
 * and, on rotating ents (drawbridge / pendulum), shimmer. */
void R_UpdateLightmaps (qboolean Translucent)
{
	unsigned int		i;
	glpoly_t	*p;

	if (r_fullbright.integer)
		return;

	if (! lightmap_textures[0])
	{
		// if lightmaps were hosed in a video mode change, make
		// sure we allocate new slots for lightmaps, otherwise
		// we'll probably overwrite some other existing textures.
		R_GenTextures(MAX_LIGHTMAPS, lightmap_textures);
	}

	/* Bounded by the pages this map filled, not MAX_LIGHTMAPS: the page
	 * textures are all generated up front, so the old !lightmap_textures[i]
	 * break never fired and this walked every slot.  That was merely
	 * wasteful when lightmaps[] was a full-size static array; now that it
	 * is grown to fit, indexing an unused page would read past the
	 * allocation.  uhexen2-vfvh. */
	for (i = 0; i < (unsigned int)lm_pages_used; i++)
	{
		if (lightmap_modified[i])
		{
			int rx = lightmap_rectmin[i][0];
			int ry = lightmap_rectmin[i][1];
			int rw = lightmap_rectmax[i][0] - rx;
			int rh = lightmap_rectmax[i][1] - ry;
			byte *src;

			/* Clamp to page bounds */
			if (rx < 0) rx = 0;
			if (ry < 0) ry = 0;
			if (rx + rw > BLOCK_WIDTH)  rw = BLOCK_WIDTH - rx;
			if (ry + rh > BLOCK_HEIGHT) rh = BLOCK_HEIGHT - ry;

			lightmap_modified[i] = false;
			rprof_lm_pages_uploaded++;	/* uhexen2-26bm */

			src = lightmaps + i*BLOCK_WIDTH*BLOCK_HEIGHT*lightmap_bytes
			    + ry * BLOCK_WIDTH * lightmap_bytes
			    + rx * lightmap_bytes;

			if (lm_atlas_enabled)
			{
				/* Atlas mode: upload only to atlas, skip per-page texture */
				if (lm_atlas_texture)
				{
					int col = i % LM_ATLAS_COLS;
					int row = i / LM_ATLAS_COLS;
					R_BindTextureSlot (0, lm_atlas_texture);
					R_TexSubImage2DRows (GL_TEXTURE_2D, lm_atlas_texture, 0,
							col * BLOCK_WIDTH + rx,
							row * BLOCK_HEIGHT + ry,
							rw, rh, BLOCK_WIDTH,
							lightmap_upload_format, lightmap_upload_type, src);
				}
			}
			else
			{
				/* Per-page mode: upload to individual page texture */
				R_BindTextureSlot (0, lightmap_textures[i]);
				R_TexSubImage2DRows (GL_TEXTURE_2D, lightmap_textures[i], 0,
						rx, ry, rw, rh, BLOCK_WIDTH,
						lightmap_upload_format, lightmap_upload_type, src);
			}
		}
	}
}


/*
================
R_WorldOverbright

The overbright factor every world draw path passes R_SetWorldFrag: 2 with
gl_overbright, 1 without, and 1 under r_fullbright.  One value for all of them,
or r_fullbright draws the batched world and lit water / fences at different
brightness (GitHub #489).

r_fullbright makes the lightmap sample 1.0 (R_BuildLightMap fills it white, the
shader's u_lightdebug.x mixes it to white), so with the doubling kept it would
draw every texture at 2x.  Ironwail lands on 1x: it binds a 50% grey lightmap
under r_fullbright and keeps its doubling, 127/255 * 2 ~ 1
(Quake/r_world.c:464 `r_fullbright_cheatsafe ? greytexture : lightmap_texture`,
Quake/gl_shaders.h:714 `total_light *= 2.0;`).  Our white sample with the
doubling dropped is the same unlit-texture brightness, and R_BrushAbsLight
below takes 1 under r_fullbright for the same reason.
================
*/
float R_WorldOverbright (void)
{
	return (gl_overbright.integer && !r_fullbright.integer) ? 2.0f : 1.0f;
}

/*
================
R_BrushAbsLight

The intensity of a brush entity drawn at a fixed light level (MLS_ABSLIGHT --
a mapper's "abslight", e.g. romeric6's breakable pillars at 0.3).

The 1997 software renderer treats abslight A exactly as a lightmap sample of
value A: r_surf.c fills blocklights with (255 - A) << VID_CBITS, the very
expression a lightmap sample goes through, so A lands on the same colormap row
-- about 2A/255 of the texture, since row 32 of 64 is 1x.  The GL path drew
A/255, half that, because it bypasses the lightmap and with it the overbright
factor every lightmapped surface gets: "dark pillars" on romeric6 and
wherever a mapper used abslight on a brush.  GitHub #326.

So: the scale a lightmap sample of value A gets here.  2A/255 with
gl_overbright (the shader output saturates above 1, as the world's does);
without it, the same capped at 1, as the lightmap upload caps it; and 1 under
r_fullbright, like every lightmapped surface.
================
*/
static float R_BrushAbsLight (const entity_t *e)
{
	float	v = 2.0f * (float)e->abslight / 255.0f;

	if (r_fullbright.integer)
		return 1.0f;
	if (!gl_overbright.integer && v > 1.0f)
		v = 1.0f;
	return v;
}

/*
================
R_RenderBrushPoly
================
*/
static float R_LiquidAlpha (const texture_t *t); /* forward decl */
void R_LightmapRebuildIfDirty (msurface_t *surf);	/* defined below */

brush_render_state_t R_BrushEntityRenderState (const entity_t *e,
	brush_surface_kind_t surface_kind, float default_alpha)
{
	brush_render_state_input_t input;

	input.has_explicit_alpha = e->alpha != ENTALPHA_DEFAULT;
	/* Protocol decoding belongs to the renderer adapter, not the shared
	 * classifier: Hexen II and HexenWorld may carry the same canonical value
	 * through different parsers. */
	input.explicit_alpha = input.has_explicit_alpha ?
		ENTALPHA_DECODE(e->alpha) : 1.0f;
	input.default_alpha = default_alpha;
	input.drawflag_translucent = (e->drawflags & DRF_TRANSLUCENT) != 0;
	input.surface_kind = surface_kind;

	return h2_rs_brush (&input);
}

static void R_BrushPolyLightmap (msurface_t *fa)
{
	byte	*base;
	int	maps;

	// add the poly to the proper lightmap chain
	fa->polys->chain = lightmap_polys[fa->lightmaptexturenum];
	lightmap_polys[fa->lightmaptexturenum] = fa->polys;

	// check for lightmap modification
	for (maps = 0; !lm_gpu_styles && maps < MAXLIGHTMAPS && fa->styles[maps] != 255; maps++)
	{
		if (d_lightstylevalue[fa->styles[maps]] != fa->cached_light[maps])
			goto dynamic;
	}

	if (fa->dlightframe == r_framecount	// dynamic this frame
		|| fa->cached_dlight)		// dynamic previously
	{
dynamic:
		/* Always rebuild: r_dynamic only gates new dlight addition
		 * (inside R_BuildLightMap via dlightframe check), not cleanup.
		 * Skipping the rebuild leaves stale bright squares when r_dynamic
		 * is toggled off after a light was applied. */
		LM_ExpandDirtyRect(fa->lightmaptexturenum, fa->light_s, fa->light_t,
				   SURF_LMWIDTH (fa), SURF_LMHEIGHT (fa));
		base = lightmaps + fa->lightmaptexturenum*lightmap_bytes*BLOCK_WIDTH*BLOCK_HEIGHT;
		base += fa->light_t * BLOCK_WIDTH * lightmap_bytes + fa->light_s * lightmap_bytes;
		R_BuildLightMap (fa, base, BLOCK_WIDTH*lightmap_bytes);
	}
}

static void R_RenderBrushPolys (entity_t *e, msurface_t *const *faces, int count, qboolean override)
{
	msurface_t	*fa = faces[0];
	texture_t	*t;
	int		i;
	float		intensity, alpha_val;
	qboolean	entity_translucent;
	brush_render_state_t render_state;
	const int turb = fa->flags & SURF_DRAWTURB;
	const brush_draw_t plan = h2_rs_brush_draw (e->alpha, e->drawflags,
		turb, fa->flags & SURF_DRAWFENCE, turb ? R_LiquidAlpha (fa->texinfo->texture) : 1.0f,
		r_brush_alpha.value, r_wateralpha.value, OIT_InPass (), r_alphatocoverage.integer);

	render_state = plan.state;
	if (!render_state.visible)
		return;

	/* Counted after the visibility test: a zero-alpha surface is never
	 * drawn, so counting it first inflates r_speeds. */
	c_brush_polys += count;

	intensity = 1.0f;
	alpha_val = render_state.alpha;
	entity_translucent = render_state.translucent;

	if (entity_translucent)
	{
		R_SetBlend (true);
		/* Translucent surfaces must not write depth — otherwise the
		 * alpha-blended brush ent occludes anything drawn after it
		 * (e.g. world lava in the R_DrawWaterSurfaces pass behind a
		 * func_illusionary).  uhexen2-t4kt.  Blend func gated for OIT
		 * pass. */
		if (plan.blend_func)
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		R_SetDepthMask (false);
	}
	{
		int mls = e->drawflags & MLS_MASKIN;
		if (mls == MLS_ABSLIGHT)
		{
			// ent->abslight   0 - 255, lit as a lightmap sample of it
			intensity = R_BrushAbsLight (e);
		}
		else if (mls != MLS_NONE)
		{
			/* MLS_FULLBRIGHT (1) / POWERMODE (2) / TORCH (3) /
			 * TOTALDARK (4): same dispatch as R_DrawAliasModel
			 * (gl_rmain.c:919-947) — sample the corresponding
			 * pre-baked lightstyle slot.  Without this brush ents
			 * with MLS_TORCH wouldn't flicker, MLS_FULLBRIGHT
			 * surfaces rendered as ordinary lightmap-lit, etc.
			 * uhexen2-j7rp. */
			intensity = (float)d_lightstylevalue[24 + mls] / 255.0f;
		}
	}

	/* override: the caller has set the colour.  R_Mirror alone, whose
	 * r_mirroralpha this would otherwise replace with the world's opaque 1,
	 * hiding the reflection under the mirror's own texture (#340 P3d). */
	if (!override)
		GL_ImmColor4f(intensity, intensity, intensity, alpha_val);

	if (fa->flags & SURF_DRAWSKY)
	{	// warp texture, no lightmaps
		EmitBothSkyLayers (fa);
		/* Restore the translucent prelude state — the cleanup at
		 * the bottom of this function is bypassed by this early return
		 * and a leaked DepthMask=0 / BLEND-on would corrupt the next
		 * draw call.  uhexen2-j001.  Gated for OIT pass. */
		if (entity_translucent && plan.restore)
		{
			R_SetDepthMask (true);
			R_SetBlend (false);
		}
		return;
	}

	t = R_TextureAnimation (e, fa->texinfo->texture);
	R_BindTextureSlot (0, t->gl_texturenum);
	/* Bind per-miptex fullbright mask at TU2.  R_RenderBrushPoly runs
	 * through gl_shader_world, so without this brush-ent surfaces inherit
	 * whatever TU2 the previous caller left (DrawTextureChains' teardown
	 * resets to null_fb, so brush ents otherwise render dim — missing the
	 * additive contribution that world surfaces of the same miptex get).
	 * Harmless on the turb early-return below (EmitWaterPolys uses
	 * gl_shader_alias, which doesn't sample u_texture2).  uhexen2-61bb. */
	R_BindTextureSlot (2,
		t->gl_fb_texturenum ? t->gl_fb_texturenum : gl_null_fb_texture);
	GL_BindMaterialMaps (t);		/* uhexen2-mfql */

	if (fa->flags & SURF_DRAWTURB)
	{	// warp texture — apply per-liquid alpha + light tinting
		/* The prelude already set up translucent draws. An opaque lava
		 * face must still occlude geometry on a DRF_TRANSLUCENT entity. */
		if (plan.opaque)
		{
			R_SetBlend (false);
			R_SetDepthMask (true);
		}
		/* Self-emissive turb textures (lava, teleporters, custom mod
		 * liquids) ignore the surrounding lightmap — they are their
		 * own light source.  Without this a func_illusionary lava
		 * brush in a dim pit gets multiplied by ambient lightmap
		 * brightness and reads as a brown smear instead of bright
		 * orange.  World turbs (drawn via R_DrawWaterSurfaces) already
		 * use (1,1,1,1) unconditionally — this restores parity for
		 * the brush-ent path.
		 *
		 * Original 086x scope was *lava/*tele only; uhexen2-6697
		 * widens to "anything starting with *, except *water*" so SoT
		 * mod content (*magic*, *lightnings, *skulls, *lowlight*, plus
		 * any other custom turb name) gets the same treatment without
		 * a per-name allowlist.  *water keeps the existing dim
		 * behavior since real water IS lit by its surroundings. */
		{
			texture_t *_t = fa->texinfo->texture;
			qboolean is_water =
				(_t->name[0] == '*' &&
				 !q_strncasecmp(_t->name + 1, "water", 5));
			qboolean self_emissive =
				(_t->name[0] == '*' && !is_water);

			/* Lit water already carries the light it should have.  The
			 * point-sample tint below is the stand-in for exactly the
			 * lightmap this face now has, so running both multiplies
			 * the surrounding brightness in twice.  uhexen2-a5nn.2. */
			if (R_LitWaterSurface (fa))
			{
				GL_ImmColor4f(1.0f, 1.0f, 1.0f, alpha_val);
			}
			else if (fa->polys && !r_fullbright.integer &&
			    intensity >= 1.0f && !self_emissive)
			{
				extern vec3_t lightcolor;
				vec3_t saved_lc;
				float *v = fa->polys->verts[0];
				vec3_t mid;
				float lv;
				VectorCopy(lightcolor, saved_lc);
				mid[0] = v[0]; mid[1] = v[1]; mid[2] = v[2];
				R_LightPointColor(mid, NULL);
				lv = (lightcolor[0] + lightcolor[1] + lightcolor[2]) / (3.0f * 200.0f);
				if (lv > 1.0f) lv = 1.0f;
				if (lv < 0.15f) lv = 0.15f;
				GL_ImmColor4f(lv, lv, lv, alpha_val);
				VectorCopy(saved_lc, lightcolor);
			}
			else if (self_emissive)
			{
				/* A self-emissive liquid is its own light source, so the
				 * entity's light level must not scale it either -- the
				 * lightmap exemption above is pointless if MLS_ABSLIGHT
				 * (intensity = R_BrushAbsLight) or an MLS_* lightstyle slot
				 * dims the very same texel a line later.  uhexen2-nqwl:
				 * SoT docks.bsp carries its sewer slime on a brush ent
				 * with abslight 25, and the RenderDoc capture shows every
				 * vertex of the *lowlight6 batch at 25/255 = 0.098, which
				 * multiplies the channel down to black.  Both sibling
				 * paths already agree: R_DrawSequentialPoly forces
				 * intensity = 1.0 for SURF_DRAWTURB, and
				 * R_DrawWaterSurfaces emits (1,1,1,a) unconditionally.
				 * *water is deliberately left on the intensity path --
				 * real water is lit by its surroundings, so an abslight
				 * brush ent dimming it is the mapper's intent. */
				GL_ImmColor4f(1.0f, 1.0f, 1.0f, alpha_val);
			}
			else
				GL_ImmColor4f(intensity, intensity, intensity, alpha_val);
		}
		EmitWaterPolys (fa, fa);
		if (plan.restore)
		{
			R_SetDepthMask (true);
			R_SetBlend (false);
		}
		return;
	}

	if (render_state.cutout)
	{
		/* Alpha-tested cutout texels are opaque under the legacy drawflag,
		 * but an explicit entity alpha must still modulate the surviving
		 * pixels.  Keep blending/no-depth-write in that case.  uhexen2-t4kt.
		 * Gated for OIT pass. */
		if (plan.opaque)
		{
			R_SetBlend (false);
			R_SetDepthMask (true);
		}
		GL_SetAlphaThreshold (plan.threshold);
		if (plan.coverage >= 0)
			R_SetAlphaToCoverage (plan.coverage);
	}

	/* MLS_ABSLIGHT skip restored from pre-90265f406. Brush entities with
	 * an absolute-light value (typically have no baked lightmap samples)
	 * must use the single-pass path: lightmap_atlas × abslight would be
	 * 0 × abslight = 0 (black) for any surface without samples, which is
	 * what bit pillars on romeric6 and similar maps. Vanilla Hexen II
	 * behavior — uniform abslight intensity, no per-texel variation.
	 * uhexen2-mxkm.
	 *
	 * Extended to any MLS_MASKIN != MLS_NONE (FULLBRIGHT / POWERMODE /
	 * TORCH / TOTALDARK) so the intensity computed above is what the
	 * surface actually renders — going through the MTex lightmap path
	 * would multiply intensity by the baked lightmap and the effect
	 * would be lost.  uhexen2-j7rp. */
	if (entity_translucent ||
	    (e->drawflags & MLS_MASKIN) != MLS_NONE)
	{
		if (!entity_translucent)
			R_TextEff_UnlitBrush (fa);
		if (fa->flags & SURF_UNDERWATER)
			DrawGLWaterPoly (fa->polys);
		else
			DrawGLPoly (faces, count, false);
		if (!entity_translucent)
			R_TextEff_EndUnlitBrush ();
	}
	else
	{
		LM_BindSurfaceMaps (fa);

		if (fa->flags & SURF_UNDERWATER)
			DrawGLWaterPolyMTexLM (fa->polys);
		else
			DrawGLPoly (faces, count, true);
	}

	for (i = 0; i < count; i++)
		R_BrushPolyLightmap (faces[i]);

	if (plan.restore)
	{
		R_SetDepthMask (true);
		R_SetBlend (false);
	}

	if (fa->flags & SURF_DRAWFENCE)
	{
		GL_SetAlphaThreshold(0.01f);
		if (plan.coverage >= 0)
			R_SetAlphaToCoverage (false);
	}
}

void R_RenderBrushPoly (entity_t *e, msurface_t *fa, qboolean override)
{
	R_RenderBrushPolys (e, &fa, 1, override);
}

void R_RenderBrushPolyMTex (entity_t *e, msurface_t *fa, qboolean override)
{
	texture_t	*t;
	float		intensity, alpha_val;

	/* Translucent entities are routed through R_RenderBrushPoly (the non-MTex
	 * sibling) by their caller; DrawTextureChains also branches on
	 * (DRF_TRANSLUCENT || ABSLIGHT).  This MTex path is the opaque else.  Dead
	 * DRF_TRANSLUCENT prelude + cleanup blocks (which had the same
	 * depth-state leak the j001 fix repaired in R_RenderBrushPoly) were
	 * removed in uhexen2-a5es. */
	c_brush_polys++;

	intensity = 1.0f;
	alpha_val = 1.0f;

	/* KIERO: Seems it's enabled when we enter here.  Gated for OIT pass. */
	if (!OIT_InPass())
		R_SetBlend (false);

	if ((e->drawflags & MLS_ABSLIGHT) == MLS_ABSLIGHT)
	{
		intensity = R_BrushAbsLight (e);	/* GitHub #326 */
	}

	if (fa->flags & SURF_DRAWTURB)
	{
		if (!OIT_InPass())
			R_SetBlend (false);

		intensity = 1.0;
	}

	if (!override)
		GL_ImmColor4f(intensity, intensity, intensity, alpha_val);

	if (fa->flags & SURF_DRAWSKY)
	{	// warp texture, no lightmaps
		EmitBothSkyLayers (fa);
		return;
	}

	t = R_TextureAnimation (e, fa->texinfo->texture);
	R_BindTextureSlot (0, t->gl_texturenum);
	/* Bind per-miptex fullbright mask at TU2 — same rationale as the
	 * sibling in R_RenderBrushPoly.  uhexen2-61bb. */
	R_BindTextureSlot (2,
		t->gl_fb_texturenum ? t->gl_fb_texturenum : gl_null_fb_texture);
	GL_BindMaterialMaps (t);		/* uhexen2-mfql */

	if (fa->flags & SURF_DRAWFENCE)
	{
		/* uhexen2-t4kt — see R_RenderBrushPoly.  Gated for OIT pass. */
		if (!OIT_InPass())
		{
			R_SetBlend (false);
			R_SetDepthMask (true);
		}
		GL_SetAlphaThreshold(0.666f);
		if (r_alphatocoverage.integer)
			R_SetAlphaToCoverage (true);
	}

	if (fa->flags & SURF_DRAWTURB)
	{
		const brush_draw_t plan = h2_rs_brush_draw (ENTALPHA_DEFAULT, 0, true, false,
			R_LiquidAlpha (fa->texinfo->texture), 0, 0, OIT_InPass (), false);
		if (plan.state.translucent)
		{
			R_SetBlend (true);
			if (plan.blend_func)
				R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			R_SetDepthMask (false);
		}
		GL_ImmColor4f(1.0f, 1.0f, 1.0f, plan.state.translucent ? plan.state.alpha : alpha_val);
		EmitWaterPolys (fa, fa);
		if (plan.state.translucent && plan.restore)
		{
			/* See R_RenderBrushPoly's matching cleanup. */
			R_SetDepthMask (true);
			R_SetBlend (false);
		}
		//return;
	}
	else
	{
		/* MLS_ABSLIGHT skip restored from pre-90265f406 — see
		 * R_RenderBrushPoly for the full reasoning. uhexen2-mxkm. */
		if ((e->drawflags & MLS_ABSLIGHT) == MLS_ABSLIGHT)
		{
			R_TextEff_UnlitBrush (fa);
			if (fa->flags & SURF_UNDERWATER)
				DrawGLWaterPoly (fa->polys);
			else
				DrawGLPoly (&fa, 1, false);
			R_TextEff_EndUnlitBrush ();
		}
		else
		{
			LM_BindSurfaceMaps (fa);

			if (fa->flags & SURF_UNDERWATER)
				DrawGLWaterPolyMTexLM (fa->polys);
			else
				DrawGLPoly (&fa, 1, true);
		}

		R_BrushPolyLightmap (fa);
	}

	if (fa->flags & SURF_DRAWFENCE)
	{
		GL_SetAlphaThreshold(0.01f);
		if (r_alphatocoverage.integer)
			R_SetAlphaToCoverage (false);
	}
}


/*
================
R_MirrorChain
================
*/
static void R_MirrorChain (msurface_t *s)
{
	if (mirror)
		return;
	mirror = true;
	mirror_plane = s->plane;
}


/*
================
R_DrawWaterSurfaces
================
*/
/* Per-liquid alpha: returns the appropriate alpha for a turb texture.
 *
 * Primary signal: texture->content_class, set at BSP load from the
 * CONTENTS of the brush volume(s) that use this texture (uhexen2-8nvj).
 * Disambiguates same-named textures across maps (e.g. *lowlight =
 * translucent water in Keep.bsp vs. opaque illusionary in Arena.bsp).
 *
 * Fallback: name substring match.  Used for brush-entity submodels
 * (which don't have BSP leaf assignment, so content_class stays 0)
 * and for unclassified turb textures sitting in CONTENTS_EMPTY/SOLID
 * volumes (illusionary brushes). */
static float R_LiquidAlpha (const texture_t *t)
{
	const liquid_alpha_t a = {r_wateralpha.value, r_lavaalpha.value,
		r_slimealpha.value, r_telealpha.value, r_turbalpha.value};

	/* A water-named brush submodel without a liquid leaf (*coldwater in
	 * winter.bsp) follows Water Alpha; the stock prefixes do not, so
	 * Arena's illusionary *lowlight stays opaque. */
	return Mod_LiquidAlpha (t, t->name[0] != '*' || t->translucent_turb,
		t->name[0] == '*' && Mod_HasWaterSubstring (t), &a);
}

/* Only world liquids with known contents can opt in. Never replace an
 * authored transparent surface, a per-liquid override or a brush entity's
 * alpha. The original force switch leaves 40% opacity when brush blending
 * is enabled; r_brush_alpha -1 follows the water slider here too. */
static float R_ForcedLiquidAlpha (const texture_t *t)
{
	return h2_rs_forced_liquid (t->content_class, t->translucent_turb,
		r_force_liquid_transparency.integer, r_viewleaf && r_viewleaf->compressed_vis,
		r_wateralpha.value, r_lavaalpha.value, r_slimealpha.value, r_brush_alpha.value);
}

/* Test this boundary, not just whether some water elsewhere on the map
 * sees air. R_MarkLeaves stamps the current PVS before world traversal.
 * Check every subdivision from both sides (BSP faces are convex); cache
 * the result until the view leaf changes. Never expand the PVS. */
static qboolean R_LiquidVisible (msurface_t *s)
{
	const glpoly_t *p;
	int contents = s->texinfo->texture->content_class;

	if (s->liquid_visframe == r_visframecount)
		return true;
	if (s->liquid_visframe == -r_visframecount)
		return false;
	s->liquid_visframe = -r_visframecount;
	for (p = s->polys; p; p = p->next)
	{
		vec3_t center = {0, 0, 0}, point;
		mleaf_t *front, *back;
		int i;

		if (p->numverts < 3)
			continue;
		for (i = 0; i < p->numverts; i++)
			VectorAdd (center, p->verts[i], center);
		VectorScale (center, 1.0f / p->numverts, center);
		VectorMA (center, 0.125f, s->plane->normal, point);
		front = Mod_PointInLeaf (point, cl.worldmodel);
		VectorMA (center, -0.125f, s->plane->normal, point);
		back = Mod_PointInLeaf (point, cl.worldmodel);
		if (front->visframe != r_visframecount || back->visframe != r_visframecount)
			return false;
		if (!((front->contents == CONTENTS_EMPTY && back->contents == contents) ||
		      (back->contents == CONTENTS_EMPTY && front->contents == contents)))
			return false;
	}
	s->liquid_visframe = r_visframecount;
	return true;
}

static void R_OpaqueWaterState (void)
{
	R_SetBlend (false);
	R_SetDepthMask (true);
	GL_SetForceOpaqueAlpha (1.0f);
	GL_ImmColor4f (1,1,1,1);
}

/* A texture can span unrelated pools. Drain only the blocked faces into
 * opaque depth, leaving a normal chain for both possible OIT passes. */
static void R_DrawBlockedLiquids (texture_t *t)
{
	msurface_t **link = &t->texturechain;
	qboolean bound = false;
	while (*link)
	{
		msurface_t *s = *link;
		if (R_LiquidVisible (s))
		{
			link = &s->texturechain;
			continue;
		}
		if (!bound)
		{
			R_OpaqueWaterState ();
			R_BindTextureSlot (0, t->gl_texturenum);
			bound = true;
		}
		EmitWaterPolys (s, s);
		*link = s->texturechain;
	}
}

float R_LiquidDrawAlpha (const texture_t *t)
{
	float	a = R_LiquidAlpha (t);

	return a >= 1.0f ? R_ForcedLiquidAlpha (t) : a;
}

/* r_water_refract (#1304 W2): the refracting faces show what is under them
 * from the refraction target, so they cover it, alpha 1 out of the shader,
 * and are drawn with the opaque liquids, writing depth.  Behind a blended
 * surface the scene under it would show twice, and a translucent entity or
 * particle above the water, drawn before the translucent liquids, would be
 * painted over.  Like R_DrawBlockedLiquids, only those faces leave the
 * chain: the texture's others draw translucent as before.  The shader
 * still gets the liquid's alpha a, to mix the surface over the refraction
 * as the blend would have mixed it over the scene. */
static void R_DrawRefractingLiquids (texture_t *t, float a)
{
	msurface_t **link = &t->texturechain;
	qboolean bound = false;
	while (*link)
	{
		msurface_t *s = *link;
		if (!R_WaterReflect_Refracts (s))
		{
			link = &s->texturechain;
			continue;
		}
		if (!bound)
		{
			R_OpaqueWaterState ();
			GL_ImmColor4f (1, 1, 1, a);
			R_BindTextureSlot (0, t->gl_texturenum);
			R_WaterReflect_RefractDraw (true);
			bound = true;
		}
		EmitWaterPolys (s, s);
		*link = s->texturechain;
	}
	if (bound)
	{
		R_WaterReflect_RefractDraw (false);
		GL_ImmColor4f (1, 1, 1, 1);
	}
}

void R_DrawWaterSurfaces (int phase)
{
	int			i;
	msurface_t	*s;
	texture_t	*t;

	if (r_wateralpha.value < 0.1)
		r_wateralpha.value = 0.1;
	if (r_wateralpha.value > 1)
		r_wateralpha.value = 1;
	/* The previous early-return ("all liquid alphas == 1, drawn in
	 * main pass") was wrong — DrawTextureChains' fast path skips
	 * SURF_DRAWTURB and nulls the chain, so opaque turb (default
	 * lava) was never drawn anywhere.  Always run; the per-texture
	 * branch below handles both opaque and translucent liquids. */

	//
	// go back to the world matrix
	//
	GL_LoadMatrixf (r_world_matrix);

	/* Lit water samples the atlas like any other lit surface, so a dlight or
	 * a lightstyle that touched a liquid face has to reach the atlas before
	 * that face is drawn.  It cannot ride the world's update: R_UpdateLightmaps
	 * has already run for this frame by the time the liquid pass starts, so a
	 * rebuild issued inside the draw loop below would land a frame late and
	 * the highlight would trail the light source.  Rebuild first, upload, then
	 * draw -- the same shape R_DrawBrushInstanced uses for its own late
	 * surfaces.  Skipped entirely on a map without lit water.  uhexen2-a5nn.2. */
	if (r_litwater.integer && cl.worldmodel->haslitwater)
	{
		qboolean	any = false;

		for (i = 0; i < cl.worldmodel->numtextures; i++)
		{
			t = cl.worldmodel->textures[i];
			if (!t)
				continue;
			for (s = t->texturechain; s; s = s->texturechain)
			{
				/* Per surface, not per texture: lit-ness comes
				 * from the face's own lightofs, and one miptex can
				 * carry both a lit face and an unlit one. */
				if (!R_LitWaterSurface (s))
					continue;
				R_LightmapRebuildIfDirty (s);
				any = true;
			}
		}

		if (any)
			R_UpdateLightmaps (false);
	}

	GL_SetAlphaThreshold(0.0f);	/* don't discard translucent water */

	for (i = 0; i < cl.worldmodel->numtextures; i++)
	{
		float		a;
		qboolean	forced;
		water_pass_t	pass;

		t = cl.worldmodel->textures[i];
		if (!t)
			continue;
		s = t->texturechain;
		if (!s)
			continue;
		if (!(s->flags & SURF_DRAWTURB))
			continue;
		/* Liquids use the chain directly, not R_TextureAnimation.
		 * Resolve before the opaque blocked-face pass too. */
		if (t->pending_bsp)
			Mod_UploadPendingTexture (t);

		a = R_LiquidAlpha(t);
		forced = a >= 1.0f;
		if (forced)
			a = R_ForcedLiquidAlpha (t);
		pass = h2_rs_water_pass (a, forced, phase, OIT_InPass ());
		if (pass.blocked)
		{
			R_DrawBlockedLiquids (t);
			s = t->texturechain;
			if (!s)
				continue;
		}
		if (pass.refract && R_WaterReflect_RefractReady ())
		{
			R_DrawRefractingLiquids (t, a);
			s = t->texturechain;
			if (!s)
				continue;
		}

		/* Phase gate: opaque liquids draw BEFORE OIT_BeginTranslucency
		 * (writes depth, no blend, scene FBO).  Translucent liquids
		 * draw INSIDE the OIT pass.  WATER_PHASE_ALL keeps the legacy
		 * "do both" behavior for the mirror code path. */
		if (!pass.draw)
			continue;

		if (pass.opaque)
			R_OpaqueWaterState ();
		else
		{
			/* translucent liquid: draw with blend, no depth write.
			 * Blend func gated for OIT pass. */
			R_SetBlend (true);
			if (pass.blend_func)
				R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			R_SetDepthMask (false);
			/* Said rather than inherited.  The blend stage needs the
			 * real src.a, and the last program-level value could have
			 * come from anywhere -- the brush-instanced fence pass sets
			 * gl_shader_world's to 1 by hand, and lit water draws
			 * through that very program (uhexen2-a5nn.2).  Inert in the
			 * OIT pass, which ignores the uniform, but the mirror path
			 * runs this outside OIT. */
			GL_SetForceOpaqueAlpha (0.0f);
			GL_ImmColor4f (1,1,1, a);
		}

		// set modulate mode explicitly
		R_BindTextureSlot (0, t->gl_texturenum);

		/* Consecutive unlit world faces on one plane share the reflection
		 * and warp state. Never sort a blended chain or cross a lightmap. */
		while (s)
		{
			msurface_t *last = s;
			if (!R_LitWaterSurface (s))
				while (last->texturechain && last->texturechain->plane == s->plane &&
				       !R_LitWaterSurface (last->texturechain))
					last = last->texturechain;
			EmitWaterPolys (s, last);
			s = last->texturechain;
		}

		/* Only NULL the chain for textures we actually drained — the
		 * phase-gated skips above leave their chains intact for the
		 * companion phase to process -- and not on the r_oit 2 moment
		 * pass, which is drawn again (GitHub #87). */
		if (!OIT_KeepChains ())
			t->texturechain = NULL;
	}

	GL_ImmColor4f (1,1,1,1);
	GL_SetAlphaThreshold(0.01f);	/* restore default */
	GL_SetForceOpaqueAlpha (0.0f);	/* ...and the value it was paired with */
	/* Blend/depth-mask cleanup gated for OIT pass. */
	if (!OIT_InPass())
	{
		R_SetBlend (false);
		R_SetDepthMask (true);
	}
}

/*
================
DrawTextureChains
================
*/
/*
================
R_BatchEmitSurface

Convert a polygon (triangle fan) to triangles and add to the
current immediate-mode batch. Flushes and restarts if the batch
is nearly full. Handles lightmap dirty checks inline.
================
*/
static void R_BatchEmitSurface (msurface_t *fa)
{
	glpoly_t	*p = fa->polys;
	float		*v;
	int		j, nverts;
	byte		*base;
	int		maps;

	nverts = p->numverts;
	if (nverts < 3)
		return;

	/* Check if we need to flush before adding this surface.
	 * Each polygon of N verts produces (N-2)*3 triangle verts. */
	if (GL_ImmCount() + (nverts - 2) * 3 >= GL_IMM_MAX_VERTS - 6)
	{
		/* Flush current batch */
		GL_ImmEnd (GL_TRIANGLES, &gl_shader_world);
		GL_ImmBegin ();
	}

	/* No lightmap rebind needed — atlas UVs already point to the
	 * correct page within the single atlas texture */

	/* Emit as triangles (fan → triangles: v0-v1-v2, v0-v2-v3, ...) */
	v = p->verts[0];
	for (j = 2; j < nverts; j++)
	{
		float *v0 = p->verts[0];
		float *v1 = p->verts[j - 1];
		float *v2 = p->verts[j];

		GL_ImmTexCoord2f (v0[3], v0[4]);
		GL_ImmLMCoord2f (v0[5], v0[6]);
		GL_ImmVertex3f (v0[0], v0[1], v0[2]);

		GL_ImmTexCoord2f (v1[3], v1[4]);
		GL_ImmLMCoord2f (v1[5], v1[6]);
		GL_ImmVertex3f (v1[0], v1[1], v1[2]);

		GL_ImmTexCoord2f (v2[3], v2[4]);
		GL_ImmLMCoord2f (v2[5], v2[6]);
		GL_ImmVertex3f (v2[0], v2[1], v2[2]);
	}

	c_brush_polys++;

	/* Add to lightmap chain and check for dynamic updates */
	fa->polys->chain = lightmap_polys[fa->lightmaptexturenum];
	lightmap_polys[fa->lightmaptexturenum] = fa->polys;

	for (maps = 0; !lm_gpu_styles && maps < MAXLIGHTMAPS && fa->styles[maps] != 255; maps++)
	{
		if (d_lightstylevalue[fa->styles[maps]] != fa->cached_light[maps])
			goto dynamic_batch;
	}
	if (fa->dlightframe == r_framecount || fa->cached_dlight)
	{
dynamic_batch:
		LM_ExpandDirtyRect(fa->lightmaptexturenum, fa->light_s, fa->light_t,
				   SURF_LMWIDTH (fa), SURF_LMHEIGHT (fa));
		base = lightmaps + fa->lightmaptexturenum*lightmap_bytes*BLOCK_WIDTH*BLOCK_HEIGHT;
		base += fa->light_t * BLOCK_WIDTH * lightmap_bytes + fa->light_s * lightmap_bytes;
		R_BuildLightMap (fa, base, BLOCK_WIDTH*lightmap_bytes);
	}
}

cvar_t r_gpucull = {"r_gpucull", "1", CVAR_ARCHIVE};	/* GPU compute world surface culling */

/* World VBO state (non-static — accessed by gl_worldcull.c) */
GLuint	world_vbo;
GLuint	world_ibo;
GLuint	world_vao;
int	world_num_verts;
int	world_num_indices;
/* Retained CPU copy of the world IBO contents.  gl_worldcull.c uploads this
 * verbatim as cull_src_ibo; it must never re-derive the indices, because the
 * fan rules here (surf->numedges) and the ones in BuildSurfaceDisplayList
 * (poly->numverts, co-linear points stripped when gl_keeptjunctions 0) can
 * disagree, which would misalign surf->vbo_firstindex offsets.  (uhexen2-vh5w) */
unsigned int	*world_index_data;

/* R_BrushRunLength already groups compatible faces in draw order. Use
 * their static indices directly if adjacent, otherwise gather the exact
 * same triangles in a single streamed draw, never one draw per gap. */
static qboolean R_DrawBrushIndexed (msurface_t *const *faces, int count, const glprogram_t *prog)
{
	static unsigned int gathered[3 * (GL_IMM_MAX_VERTS - 2)];
	const int first = faces[0]->vbo_firstindex;
	int i, n = 0;
	qboolean contiguous = true;

	if (!world_vao || !world_ibo)
		return false;
	for (i = 0; i < count; i++)
	{
		const msurface_t *s = faces[i];
		/* A stripped T-junction changes the fan; keep the whole batch
		 * immediate then, as for missing geometry and oversized singles. */
		if (!(s->polys->flags & POLY_VBO_IDENTICAL) ||
		    s->polys->numverts > GL_IMM_MAX_VERTS)
			return false;
		if (s->vbo_firstindex != first + n)
			contiguous = false;
		n += s->vbo_numtris * 3;
	}
	if (!contiguous)
	{
		unsigned int *out = gathered;
		for (i = 0; i < count; i++)
		{
			const msurface_t *s = faces[i];
			int size = s->vbo_numtris * 3;
			memcpy (out, world_index_data + s->vbo_firstindex, size * sizeof(*out));
			out += size;
		}
	}
	GL_ImmDrawBrush (prog, world_vao, world_ibo, first, n, contiguous ? NULL : gathered);
	return true;
}

/* Sky stencil VBO — defined later, but referenced from DrawTextureChains. */
extern GLuint	sky_stencil_vbo;
extern GLuint	sky_stencil_ibo;
extern GLuint	sky_stencil_vao;
extern int	sky_stencil_total_indices;

/* Brush-batch session: when active, R_DrawBrushModel skips its
 * per-entity world-VBO state setup and uses the shared bind set
 * up by R_BeginBrushBatch.  R_DrawEntitiesOnList brackets the
 * brush-model loop with these calls so 100+ entities share one
 * shader/VAO/atlas/fog/alpha_threshold bind. */
qboolean brush_batch_active = false;

/* Monotonic id for R_DrawBrushModel's special-surface handoff.  Stamping
 * surf->visframe with a per-pass id instead of a sticky -1 sentinel means a
 * mark left by an earlier frame, or by another entity sharing this submodel,
 * can never be mistaken for one made during this pass -- backface culling
 * leaves the field untouched, so the old sentinel kept redrawing surfaces
 * that had since turned away.  uhexen2-gkuh. */
static int	brush_special_pass = 0;

/* Walk a brush submodel's surfaces and render only the special ones
 * (sky / turb / fence / underwater) via the legacy R_RenderBrushPoly.
 * Used when the brush-instance collector has already drawn this
 * submodel's regular surfaces via R_DrawBrushInstanced. */
void R_DrawBrushModelSpecialOnly (entity_t *e)
{
	int i;
	msurface_t *psurf;
	float dot;
	qmodel_t *clmodel = e->model;
	vec3_t modelorg_local;

	if (!clmodel)
		return;
	if (!R_BrushEntityRenderState(e, BRUSH_SURFACE_REGULAR, 1.0f).visible)
		return;
	/* uhexen2-view-dep: guarantee GL_BLEND is disabled on entry (same fix as
	 * R_DrawBrushModel). Prevent stale blending state from world rendering. */
	R_SetBlend (false);
	R_DlightModelOrigin (e, r_refdef.vieworg, modelorg_local);

	GL_PushMatrix ();
	R_RotateForEntity (e, 0);

	psurf = &clmodel->surfaces[clmodel->firstmodelsurface];
	for (i = 0; i < clmodel->nummodelsurfaces; i++, psurf++)
	{
		mplane_t *pp;
		int spec = psurf->flags &
			(SURF_DRAWSKY | SURF_DRAWTURB |
			 SURF_DRAWFENCE | SURF_UNDERWATER);
		/* Pure-fence surfaces are handled by R_DrawBrushInstanced's
		 * fence pass, not here.  Skip them unless paired with another
		 * special flag (sky/turb/underwater) that needs legacy emit. */
		if (spec == 0 || spec == SURF_DRAWFENCE)
			continue;
		pp = psurf->plane;
		dot = DotProduct (modelorg_local, pp->normal) - pp->dist;
		if (((psurf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
		    (!(psurf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON)))
		{
			R_RenderBrushPoly (e, psurf, false);
		}
	}

	GL_PopMatrix ();
}

int	rprof_chains_n_lmrebuilt;
double	rprof_cpu_chains_lmbuild;

/* Rebuild a single surface's lightmap atlas tile if its lightstyles
 * changed or a dlight touched it.  Exposed for the brush-instance
 * collector in gl_rmain.c which walks surfaces directly without going
 * through DrawTextureChains' normal path. */
static int R_TryLightmapRebuild (msurface_t *surf)
{
	int maps;
	qboolean style_changed = false;
	if (lm_gpu_styles || !surf || !surf->polys)
		return 1;
	/* Tiled (sky/turb) surfaces have no lightmap and carry placeholder
	 * extents — skip the rebuild + dirty-rect entirely.  See R_BuildLightMap. */
	if (surf->flags & SURF_DRAWTILED)
		return 1;
	for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
	{
		if (d_lightstylevalue[surf->styles[maps]] != surf->cached_light[maps])
		{
			style_changed = true;
			break;
		}
	}
	if (!(style_changed || surf->dlightframe == r_framecount || surf->cached_dlight))
		return 1;
	{
		double start = r_speeds.integer >= 2 ? Sys_DoubleTime () : 0;
		byte *base = lightmaps +
		    surf->lightmaptexturenum * lightmap_bytes * BLOCK_WIDTH * BLOCK_HEIGHT;
		base += surf->light_t * BLOCK_WIDTH * lightmap_bytes
		    + surf->light_s * lightmap_bytes;
		if (gl_lightmap_format != GL_RGBA)
			return 0;
		R_BuildLightMap (surf, base, BLOCK_WIDTH * lightmap_bytes);
		LM_ExpandDirtyRect (surf->lightmaptexturenum,
		    surf->light_s, surf->light_t,
		    SURF_LMWIDTH (surf), SURF_LMHEIGHT (surf));
		rprof_chains_n_lmrebuilt++;
		if (r_speeds.integer >= 2)
			rprof_cpu_chains_lmbuild += Sys_DoubleTime () - start;
	}
	return 1;
}

void R_LightmapRebuildIfDirty (msurface_t *surf)
{
	if (!R_TryLightmapRebuild (surf))
		Sys_Error ("Bad lightmap format");
}

void R_BeginBrushBatch (void)
{
	if (!world_vao || !lm_atlas_enabled || !lm_atlas_texture || !world_ibo)
		return;
	/* Brush-batch fast path emits opaque non-special surfaces only — fence
	 * and underwater fall through to legacy.  Bind the early_fragment_tests
	 * variant for Hi-Z.  uhexen2-5c6r. */
	R_BindVertexArray(world_vao);
	R_VertexAttrib4f(ATTR_COLOR, 1.0f, 1.0f, 1.0f, 1.0f);
	R_UseProgram (gl_shader_world_opaque.program);
	/* No uniforms here: R_DrawBrushModel writes the program's whole block
	 * set before each of its draws (#450 W1, W2). */
	R_BindTextureSlot (1, lm_atlas_texture);
	R_BindTextureSlot (2, gl_null_fb_texture);	/* sjvf: default fb */
	GL_BindMaterialDefaults ();		/* uhexen2-mfql */
	brush_batch_active = true;
}

void R_EndBrushBatch (void)
{
	if (!brush_batch_active)
		return;
	R_BindVertexArray(0);
	R_UseProgram (0);
	brush_batch_active = false;
}

/* CPU sub-pass timers + counters for r_speeds >= 2.
 * Defined here so DrawTextureChains and R_DrawWorld can both write to them;
 * read by R_ProfileReport in gl_rmain.c via extern. */
double	rprof_cpu_bsp;
double	rprof_cpu_lmupload;
double	rprof_cpu_gpucull;
double	rprof_cpu_chains;
double	rprof_cpu_chains_skystencil;
double	rprof_cpu_chains_skyproc;
double	rprof_cpu_chains_loop;
double	rprof_cpu_chains_deferred;
int	rprof_chains_n_surfwalk;
/* rprof_lm_pages_uploaded belongs to this set but is defined up with the
 * lightmap page state instead: R_UpdateLightmaps writes it and sits above
 * here in the file. */
double	rprof_cpu_chains_surfwalk;
double	rprof_cpu_chains_gpufinish;
int	rprof_chains_n_fast;
int	rprof_chains_n_imm;
int	rprof_chains_n_slow;
int	rprof_chains_n_skypoly;

/* The matrices and fog DrawTextureChains_BindWorldState saw, which
 * DrawTextureChains_FlushBatch writes to VertParams and FragParams before
 * every batch.  sworld_vert reads u_mvp / u_modelview from VertParams since
 * #450 W1, sworld_opaque_frag its fog from FragParams since W2, and a block
 * member is global where the loose uniforms were this program's own: a
 * GL_ImmEnd on any other program between the bind and a batch would leave its
 * own values there.  Re-writing the bind-time values per batch keeps exactly
 * the loose semantics (the value set at bind time is the value drawn with). */
static float	world_state_mvp[16];
static float	world_state_mv[16];
static float	world_state_fog_density;
static float	world_state_fog_color[3];

/* Bind the per-frame world-VBO render state (VAO, shader, the MVP/MV/fog its
 * batches draw with, lightmap atlas on TU1, color attribute white, TU0 sticky). Called
 * once before the texture loop and again from inside the fast-path branch if
 * a sibling branch (mirror/translucent/sky-no-skybox) invalidated state. */
static void DrawTextureChains_BindWorldState (void)
{
	/* Fast path emits opaque non-special surfaces (fence/water/sky/turb get
	 * sorted into separate buffers and the deferred section rebinds the
	 * cutout variant explicitly).  Use the early_fragment_tests variant
	 * here.  uhexen2-5c6r. */
	glprogram_t *prog = &gl_shader_world_opaque;
	R_BindVertexArray(world_vao);
	R_VertexAttrib4f(ATTR_COLOR, 1.0f, 1.0f, 1.0f, 1.0f);
	R_UseProgram (prog->program);
	GL_GetMVP(world_state_mvp);
	GL_GetModelview(world_state_mv);
	world_state_fog_density = r_fog_density;
	VectorCopy (r_fog_color, world_state_fog_color);
	R_BindTextureSlot (1, lm_atlas_texture);
	/* TU2 is the fullbright mask sampled by sworld_frag.  Default to the
	 * 1x1 black sentinel so unit 2 always has SOMETHING bound when the
	 * shader samples; per-texture transitions in DrawTextureChains will
	 * override with the real fullbright mask when the diffuse has fb
	 * pixels.  uhexen2-sjvf. */
	R_BindTextureSlot (2, gl_null_fb_texture);
	GL_BindMaterialDefaults ();		/* uhexen2-mfql */
}

/*
=================
DrawTextureChains_FlushBatch

Merges the batch's contiguous IBO ranges and issues one glDrawElements per
run.  Split out of the chain loop so a chain holding more surfaces than
batch_surfs can take is drawn in several batches instead of losing the
overflow.  Every surface in a batch shares the diffuse bind and world state
the caller set up, so a mid-chain flush draws exactly what the terminal one
would.  uhexen2-cj1s.
=================
*/
/* FlushBatch's run arrays: one run per surface at most, and DrawTextureChains'
 * batches (MAX_BATCH_SURFS) hold no more (#340 P6h). */
#define DTC_FLUSH_MAX	4096

static void DrawTextureChains_FlushBatch (qboolean world_state_set, msurface_t **batch_surfs, int batch_count)
{
	/* one run per surface at most; the caller's batches hold no more */
	static GLsizei		fb_counts[DTC_FLUSH_MAX];
	static const void	*fb_offsets[DTC_FLUSH_MAX];
	int	fb_nruns;
	int	run_start = 0;
	int	run_first_idx, run_total_idx;
	int	k;

	/* world_state_mvp / _mv belong to this DrawTextureChains call only while
	 * its BindWorldState is live; otherwise they hold the previous call's
	 * (the previous frame's, or the mirror view's).  #450 W1 review. */
	if (!world_state_set)
		Sys_Error ("%s: world state not bound", __thisfunc__);
	if (batch_count > DTC_FLUSH_MAX)
		Sys_Error ("%s: batch of %d surfaces, %d at most", __thisfunc__, batch_count, DTC_FLUSH_MAX);

	if (batch_count <= 0)
		return;

	/* sworld_opaque_frag's whole set, with the fog
	 * DrawTextureChains_BindWorldState captured and the values it used to
	 * upload by hand (#450 W2); then sworld_vert's VertParams, from the same
	 * capture (W1). */
	R_SetWorldFrag (world_state_fog_density, world_state_fog_color, 0.01f, 1.0f,
			R_WorldOverbright (), 0.0f, 0.0f);
	R_SetMVP (world_state_mvp);
	R_SetModelView (world_state_mv);
	R_FlushUniforms ();

	run_first_idx = batch_surfs[0]->vbo_firstindex;
	run_total_idx = batch_surfs[0]->vbo_numtris * 3;
	fb_nruns = 0;

	/* The runs, merged where contiguous, go out as one multi-draw: one state,
	 * so -gpu records one draw and its run list instead of a whole draw per
	 * run, ~5,900 a frame on courtyard (#340 P6h).  GL draws them as the
	 * glDrawElements loop did; the ES tier, which has no multi-draw, loops. */
	for (k = 1; k < batch_count; k++)
	{
		int expected = run_first_idx + run_total_idx;
		if (batch_surfs[k]->vbo_firstindex == expected)
		{
			run_total_idx += batch_surfs[k]->vbo_numtris * 3;
		}
		else
		{
			if (run_first_idx + run_total_idx <= world_num_indices && run_first_idx >= 0 && run_total_idx > 0)
			{
				fb_counts[fb_nruns] = run_total_idx;
				fb_offsets[fb_nruns] = (const void *)((size_t)run_first_idx * sizeof(unsigned int));
				fb_nruns++;
				c_brush_polys += (k - run_start);
			}
			run_start = k;
			run_first_idx = batch_surfs[k]->vbo_firstindex;
			run_total_idx = batch_surfs[k]->vbo_numtris * 3;
		}
	}
	if (run_first_idx + run_total_idx <= world_num_indices && run_first_idx >= 0 && run_total_idx > 0)
	{
		fb_counts[fb_nruns] = run_total_idx;
		fb_offsets[fb_nruns] = (const void *)((size_t)run_first_idx * sizeof(unsigned int));
		fb_nruns++;
		c_brush_polys += (batch_count - run_start);
	}
	if (fb_nruns > 0)
	{
#ifndef USE_GLES
		R_MultiDrawElements (GL_TRIANGLES, fb_counts, GL_UNSIGNED_INT, fb_offsets, fb_nruns);
#else
		for (k = 0; k < fb_nruns; k++)
			R_DrawElements (GL_TRIANGLES, fb_counts[k], GL_UNSIGNED_INT, fb_offsets[k]);
#endif
	}
}

/*
=================
R_ChainIsSky / R_AnySkyChain

Whether a texture's visible chain is sky, keyed on the surfaces instead of
on skytexturenum.  That index only ever remembers the LAST sky* texture a
map declared, so on a map with more than one every other sky chain missed
the sky path, fell into the atlas fast path (which skips SURF_DRAWSKY) and
was then nulled without ever being drawn.  Mod_SetDrawingFlags stamps
SURF_DRAWSKY on every surface of a sky* texture, so the chain head answers
for the whole chain.  uhexen2-kjxf.
=================
*/
static qboolean R_ChainIsSky (const texture_t *t)
{
	return (t->texturechain && (t->texturechain->flags & SURF_DRAWSKY)) ? true : false;
}

static qboolean R_AnySkyChain (void)
{
	int	i;

	for (i = 0; i < cl.worldmodel->numtextures; i++)
	{
		texture_t *t = cl.worldmodel->textures[i];
		if (t && R_ChainIsSky (t))
			return true;
	}
	return false;
}

/* One (firstindex, numindices) span in the pre-baked sky stencil IBO. */
typedef struct {
	int	first;
	int	count;
} skyrun_t;

/*
=================
R_EmitSkyStencilRuns

Sorts a batch of sky index spans, collapses the contiguous ones, and issues
a glDrawElements per collapsed run.  Callable more than once per frame so a
chain with more visible sky surfaces than the run array holds still writes
depth+stencil for all of them; without that the skybox bleeds through walls
wherever the cap was hit.  Sorting per batch only costs merge opportunities
across the split, never correctness.  uhexen2-cj1s.
=================
*/
static void R_EmitSkyStencilRuns (skyrun_t *runs, int n_runs, qboolean *bound)
{
	int	j;

	if (n_runs <= 0)
		return;

	/* tiny insertion sort by firstindex */
	for (j = 1; j < n_runs; j++)
	{
		skyrun_t key = runs[j];
		int i2 = j - 1;
		while (i2 >= 0 && runs[i2].first > key.first)
		{
			runs[i2+1] = runs[i2];
			i2--;
		}
		runs[i2+1] = key;
	}

	/* The scene dispatcher does not promise a program on entry. Bind at
	 * the draw site; the state cache elides the bind on overflow batches. */
	R_UseProgram (gl_shader_flat.program);
	if (!*bound)
	{
		float mvp[16];
		R_BindVertexArray(sky_stencil_vao);
		GL_GetMVP(mvp);
		/* sflat's u_mvp is a member of the shared VertParams block, so
		 * there is no loose location to write and glGetUniformLocation
		 * reports -1.  This path draws with glDrawElements rather than
		 * GL_ImmEnd, so it has to flush the block itself. */
		R_SetMVP(mvp);
		R_FlushUniforms();
		/* a_color attribute disabled in this VAO -> uses generic value */
		R_VertexAttrib4f(ATTR_COLOR, 1.0f, 1.0f, 1.0f, 1.0f);
		*bound = true;
	}

	{
		int run_first = runs[0].first;
		int run_count = runs[0].count;
		for (j = 1; j < n_runs; j++)
		{
			if (runs[j].first == run_first + run_count)
			{
				run_count += runs[j].count;
				continue;
			}
			R_DrawElements(GL_TRIANGLES, run_count, GL_UNSIGNED_INT,
					  (const void *)(uintptr_t)(run_first * sizeof(unsigned int)));
			run_first = runs[j].first;
			run_count = runs[j].count;
		}
		R_DrawElements(GL_TRIANGLES, run_count, GL_UNSIGNED_INT,
				  (const void *)(uintptr_t)(run_first * sizeof(unsigned int)));
	}
}

/* Stable VBO order lets adjacent surfaces share a draw. Keep insertion
 * sort for small groups, but bound the work on a full 4096-surface queue.
 * The partitioned input queue is now free to hold the left merge run. */
static void R_SortDeferred (msurface_t **surfs, int count, msurface_t **scratch)
{
	int i, left, right, mid;

	for (i = 1; i < count; i++)
		if (surfs[i-1]->vbo_firstindex > surfs[i]->vbo_firstindex)
			break;
	if (i >= count)
		return;

	if (count <= 16)
	{
		for (; i < count; i++)
		{
			msurface_t *key = surfs[i];
			int j = i;
			while (j && surfs[j-1]->vbo_firstindex > key->vbo_firstindex)
			{
				surfs[j] = surfs[j-1];
				j--;
			}
			surfs[j] = key;
		}
		return;
	}

	mid = count / 2;
	if (i < mid)
		R_SortDeferred (surfs, mid, scratch);
	R_SortDeferred (surfs + mid, count - mid, scratch);
	if (surfs[mid-1]->vbo_firstindex <= surfs[mid]->vbo_firstindex)
		return;

	memcpy (scratch, surfs, mid * sizeof(*scratch));
	left = 0;
	right = mid;
	for (i = 0; left < mid && right < count; i++)
	{
		if (scratch[left]->vbo_firstindex <= surfs[right]->vbo_firstindex)
			surfs[i] = scratch[left++];
		else
			surfs[i] = surfs[right++];
	}
	/* Any remaining right-hand surfaces are already in place. */
	if (left < mid)
		memcpy (surfs + i, scratch + left, (mid - left) * sizeof(*scratch));
}

/*
=================
DrawTextureChains_DrawDeferred

Draws the fence / underwater surfaces the fast path set aside.  Split out of
DrawTextureChains so the collector can drain a full queue mid-loop instead of
dropping the overflow.  Binds and tears down its own VBO state, so the caller
must re-establish the hoisted world state afterwards.  uhexen2-cj1s.
=================
*/
static void DrawTextureChains_DrawDeferred (entity_t *e, msurface_t **deferred, int count)
{
	extern qboolean GL_PostProcess_Active(void);
	extern float r_fog_density;
	extern float r_fog_color[3];
	qboolean warp_active = (!r_js_display.integer && r_waterwarp.integer && !GL_PostProcess_Active());
	int d;

	if (count <= 0)
		return;

	if (e == &r_worldentity && lm_atlas_enabled && lm_atlas_texture && world_vao && world_ibo)
	{
		static msurface_t *fence_buf[4096];
		static msurface_t *water_buf[4096];
		int fence_n = 0, water_n = 0, legacy_n = 0;

		/* Partition.  A surface that's both fence and underwater
		 * with active warp goes legacy (rare). */
		for (d = 0; d < count; d++)
		{
			msurface_t *ds = deferred[d];
			if (!ds->polys || ds->vbo_numtris <= 0)
			{
				R_RenderBrushPolyMTex (e, ds, false);
				legacy_n++;
				continue;
			}
			if (warp_active && (ds->flags & SURF_UNDERWATER))
			{
				/* CPU vertex warp — only the legacy path
				 * does that. */
				R_RenderBrushPolyMTex (e, ds, false);
				legacy_n++;
				continue;
			}
			if (ds->flags & SURF_DRAWFENCE)
			{
				if (fence_n < (int)(sizeof(fence_buf)/sizeof(fence_buf[0])))
					fence_buf[fence_n++] = ds;
			}
			else
			{
				/* SURF_UNDERWATER without warp = treat as
				 * a regular world surface. */
				if (water_n < (int)(sizeof(water_buf)/sizeof(water_buf[0])))
					water_buf[water_n++] = ds;
			}
		}

		if (fence_n > 0 || water_n > 0)
		{
			float mvp[16], mv[16];
			R_SortDeferred (fence_buf, fence_n, deferred);
			R_SortDeferred (water_buf, water_n, deferred);

			/* Bind world VBO + shader once. */
			R_BindVertexArray(world_vao);
			R_VertexAttrib4f(ATTR_COLOR, 1.0f, 1.0f, 1.0f, 1.0f);
			R_UseProgram (gl_shader_world.program);
			GL_GetMVP(mvp);
			GL_GetModelview(mv);
			R_BindTextureSlot (1, lm_atlas_texture);
			R_BindTextureSlot (2, gl_null_fb_texture);	/* sjvf: default fb */
			GL_BindMaterialDefaults ();		/* uhexen2-mfql */
			/* sworld_vert reads both from VertParams (#450 W1).  Nothing
			 * between here and EMIT_BATCH's draws writes the block;
			 * EMIT_BATCH flushes again for its own fragment set, which
			 * leaves VertParams as it is. */
			R_SetMVP (mvp);
			R_SetModelView (mv);
			R_FlushUniforms ();

			/* Emit one batched draw per texture run.  When the
			 * texture changes we flush the running glDrawElements
			 * coalescing of contiguous IBO ranges.  Also rebind
			 * fullbright mask at TU2.  uhexen2-sjvf. */
#define BIND_TEX_WITH_FB(_T_) do { \
	R_BindTextureSlot (0, (_T_)->gl_texturenum); \
	R_BindTextureSlot (2, \
		(_T_)->gl_fb_texturenum ? (_T_)->gl_fb_texturenum : gl_null_fb_texture); \
	GL_BindMaterialMaps (_T_);	/* uhexen2-mfql */ \
} while (0)
/* sworld_frag's whole set per batch (#450 W2): its own alpha threshold, the
 * fog and overbright the bind above used to upload by hand, and opaque output
 * alpha -- fences and underwater surfaces are opaque world, as the brush
 * fence pass says outright.  (No write here set it before; the program held
 * its last writer's value: usually 0, GL_ImmEnd's resting value, 1 when the
 * brush fence pass ran last.  Only output alpha reads it: blending is off and
 * nothing reads destination alpha, so it shows only under r_alphatocoverage
 * with MSAA, as harder fence edges.) */
#define EMIT_BATCH(BUF, N, ALPHA_T, A2C_ON) do { \
	if ((N) <= 0) break; \
	R_SetWorldFrag (r_fog_density, r_fog_color, (ALPHA_T), 1.0f, \
			R_WorldOverbright (), 0.0f, 0.0f); \
	R_FlushUniforms (); \
	if (A2C_ON) \
		R_SetAlphaToCoverage (true); \
	else \
		R_SetAlphaToCoverage (false); \
	texture_t *cur_tex_ = NULL; \
	int run_first_ = 0, run_total_ = 0, count_run_ = 0; \
	int kk_; \
	for (kk_ = 0; kk_ < (N); kk_++) \
	{ \
		msurface_t *_s = (BUF)[kk_]; \
		texture_t *_t = R_TextureAnimation(e, _s->texinfo->texture); \
		int _next = _s->vbo_firstindex; \
		int _len  = _s->vbo_numtris * 3; \
		if (cur_tex_ == _t && (run_first_ + run_total_) == _next) \
		{ \
			run_total_ += _len; \
			count_run_++; \
			continue; \
		} \
		if (cur_tex_ && run_total_ > 0) \
		{ \
			BIND_TEX_WITH_FB(cur_tex_); \
			R_DrawElements(GL_TRIANGLES, run_total_, GL_UNSIGNED_INT, \
			    (void *)((size_t)run_first_ * sizeof(unsigned int))); \
			c_brush_polys += count_run_; \
		} \
		cur_tex_   = _t; \
		run_first_ = _next; \
		run_total_ = _len; \
		count_run_ = 1; \
	} \
	if (cur_tex_ && run_total_ > 0) \
	{ \
		BIND_TEX_WITH_FB(cur_tex_); \
		R_DrawElements(GL_TRIANGLES, run_total_, GL_UNSIGNED_INT, \
		    (void *)((size_t)run_first_ * sizeof(unsigned int))); \
		c_brush_polys += count_run_; \
	} \
} while (0)

			EMIT_BATCH(fence_buf, fence_n, 0.666f, r_alphatocoverage.integer);
			EMIT_BATCH(water_buf, water_n, 0.01f,  false);
#undef EMIT_BATCH

			/* Tear down */
			R_SetAlphaToCoverage (false);
			R_BindVertexArray(0);
			R_UseProgram (0);
		}
	}
	else
	{
		/* Legacy per-surface fallback */
		for (d = 0; d < count; d++)
			R_RenderBrushPolyMTex (e, deferred[d], false);
	}
}

static void DrawTextureChains (entity_t *e)
{
	int		i;
	msurface_t	*s;
	texture_t	*t;
	double		_t0;
	qboolean	world_state_set = false;
	static msurface_t *world_deferred[4096];
	int		world_deferred_count = 0;

	/* Reset per-frame path counters for r_speeds */
	if (e == &r_worldentity)
	{
		rprof_chains_n_fast = 0;
		rprof_chains_n_imm = 0;
		rprof_chains_n_slow = 0;
		rprof_chains_n_skypoly = 0;
		rprof_cpu_chains_skystencil = 0;
		rprof_cpu_chains_skyproc = 0;
		rprof_cpu_chains_loop = 0;
		rprof_cpu_chains_deferred = 0;
		rprof_chains_n_surfwalk = 0;
		rprof_cpu_chains_surfwalk = 0;
		rprof_cpu_chains_gpufinish = 0;
	}

	/* Validate world model before iterating textures */
	if (!cl.worldmodel || !cl.worldmodel->textures) {
		Con_SafePrintf("ERROR: DrawTextureChains - null worldmodel or textures\n");
		return;
	}

	/* Diagnostic: drain GPU before any chain work. If `gpufinish` time
	 * eats most of `chains`, the CPU was waiting on GPU prior work
	 * (compute cull / indirect draws / sky stencil pre-pass) before we
	 * could submit anything else. Toggleable via cvar so it stays cheap
	 * in non-profiling runs. */
	{
		extern cvar_t r_speeds_gpufinish;
		if (r_speeds.integer >= 2 && e == &r_worldentity && r_speeds_gpufinish.integer)
		{
			double _t0gf = Sys_DoubleTime();
			RSurf_Finish ();
			rprof_cpu_chains_gpufinish = Sys_DoubleTime() - _t0gf;
		}
	}

	/* Sky depth+stencil pre-pass: write sky surface polys to depth buffer
	 * (occludes geometry behind sky walls) and mark stencil=1 so skybox
	 * only draws in sky areas.
	 *
	 * Indices for every world sky surface are pre-baked into a static
	 * VBO/IBO at map load (R_BuildSkyStencilVBO).  Per frame we walk the
	 * visible sky chain, sort by index offset, and collapse contiguous
	 * runs into a single glDrawElements call each.  No triangulation, no
	 * buffer upload — this used to be the dominant CPU cost on large
	 * maps.  Falls back to the imm path when the VBO isn't available
	 * (e.g. WebGL2 init failure). */
	if ((have_stencil || r_skyroom_active) && R_AnySkyChain ())
	{
		msurface_t *sky;
		int	ti;
		_t0 = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
		if (have_stencil)
		{
			R_SetStencilTest (true);
			R_SetStencilFunc (GL_ALWAYS, 1, 0xFF);
			R_SetStencilOp (GL_KEEP, GL_KEEP, GL_REPLACE);
		}
		R_SetDepthMask (true);	/* ensure depth writes are on */
		R_SetColorMask (false, false, false, false);

		if (sky_stencil_vao && sky_stencil_ibo && sky_stencil_total_indices > 0)
		{
			/* Fast path: collect (firstindex, numindices) for every
			 * visible sky surface, sort, collapse contiguous runs,
			 * issue one glDrawElements per run. */
			static skyrun_t sky_runs[8192];
			int n_runs = 0;
			qboolean sky_bound = false;

			for (ti = 0; ti < cl.worldmodel->numtextures; ti++)
			{
				texture_t *st = cl.worldmodel->textures[ti];
				if (!st || !R_ChainIsSky (st))
					continue;
				for (sky = st->texturechain; sky; sky = sky->texturechain)
				{
					if (sky->sky_numindices <= 0) continue;
					if (n_runs == (int)(sizeof(sky_runs)/sizeof(sky_runs[0])))
					{
						R_EmitSkyStencilRuns (sky_runs, n_runs, &sky_bound);
						n_runs = 0;
					}
					sky_runs[n_runs].first = sky->sky_firstindex;
					sky_runs[n_runs].count = sky->sky_numindices;
					n_runs++;
					if (e == &r_worldentity) rprof_chains_n_skypoly++;
				}
			}

			R_EmitSkyStencilRuns (sky_runs, n_runs, &sky_bound);

			if (sky_bound)
			{
				R_BindVertexArray(0);
				R_UseProgram (0);
				/* Force the chain loop's hoisted world-state bind to redo
				 * itself; we just stomped on VAO + program. */
				world_state_set = false;
			}
		}
		else
		{
			/* Fallback: original per-frame triangulation through imm batcher. */
			GL_ImmBegin();
			for (ti = 0; ti < cl.worldmodel->numtextures; ti++)
			{
				texture_t *st = cl.worldmodel->textures[ti];
				if (!st || !R_ChainIsSky (st))
					continue;
				for (sky = st->texturechain; sky; sky = sky->texturechain)
				{
					glpoly_t *p;
					for (p = sky->polys; p; p = p->next)
					{
						int j;
						if (p->numverts < 3)
							continue;
						if (GL_ImmCount() + (p->numverts - 2) * 3 >= GL_IMM_MAX_VERTS - 6)
						{
							GL_ImmEnd(GL_TRIANGLES, &gl_shader_flat);
							GL_ImmBegin();
						}
						for (j = 2; j < p->numverts; j++)
						{
							GL_ImmVertex3f(p->verts[0][0], p->verts[0][1], p->verts[0][2]);
							GL_ImmVertex3f(p->verts[j-1][0], p->verts[j-1][1], p->verts[j-1][2]);
							GL_ImmVertex3f(p->verts[j][0], p->verts[j][1], p->verts[j][2]);
						}
						if (e == &r_worldentity) rprof_chains_n_skypoly++;
					}
				}
			}
			GL_ImmEnd(GL_TRIANGLES, &gl_shader_flat);
		}

		R_SetColorMask (true, true, true, true);
		/* Leave stencil test ON: any world geometry that draws
		 * closer than the sky surface resets stencil to 0,
		 * so the skybox only fills truly visible sky pixels. */
		if (have_stencil)
		{
			R_SetStencilFunc (GL_ALWAYS, 0, 0xFF);
			R_SetStencilOp (GL_KEEP, GL_KEEP, GL_REPLACE);
		}
		if (r_speeds.integer >= 2 && e == &r_worldentity)
			rprof_cpu_chains_skystencil = Sys_DoubleTime() - _t0;
	}

	/* Hoist world VBO state out of the per-chain loop. Each visible
	 * texture chain previously did glUseProgram + 5 uniform uploads +
	 * VAO bind + lightmap bind on its own. Bind once here; the fast-path
	 * branch reuses the bound state. Mirror / translucent / non-skybox
	 * sky chains invalidate it via world_state_set=false and the fast
	 * path then re-binds via DrawTextureChains_BindWorldState. */
	/* Special surfaces and any opaque faces the indirect pass could
	 * not cover still need the chain pass. */
	if (e == &r_worldentity && lm_atlas_enabled && lm_atlas_texture && world_vao)
	{
		DrawTextureChains_BindWorldState();
		world_state_set = true;
	}

	{
	double _t0loop = (r_speeds.integer >= 2 && e == &r_worldentity) ? Sys_DoubleTime() : 0;
	for (i = 0; i < cl.worldmodel->numtextures; i++)
	{
		t = cl.worldmodel->textures[i];
		if (!t)
			continue;
		s = t->texturechain;
		if (!s)
			continue;
		if (R_ChainIsSky (t))
		{
			if (r_skyroom_active)
			{
				t->texturechain = NULL;
				continue;
			}
			{
			double _t0sp = (r_speeds.integer >= 2 && e == &r_worldentity) ? Sys_DoubleTime() : 0;
			/* r_fastsky takes the flat fill in R_DrawSkyChain on a
			 * skybox map too: Sky_DrawSky skips the box and
			 * Sky_ProcessPoly returns early, so nothing else would
			 * cover the sky pixels (GitHub #323). */
			extern cvar_t r_fastsky;
			if (skybox_name[0] && !r_fastsky.value)
			{
				/* Sky_ProcessPoly is data-only; world state stays valid. */
				msurface_t *sky;
				for (sky = s; sky; sky = sky->texturechain)
					Sky_ProcessPoly (sky->polys);
			}
			else
			{
				if (world_state_set)
				{
					R_BindVertexArray(0);
					R_UseProgram (0);
					world_state_set = false;
				}
				if (have_stencil)
					R_SetStencilFunc (GL_ALWAYS, 1, 0xFF);
				R_DrawSkyChain (s);
				if (have_stencil)
					R_SetStencilFunc (GL_ALWAYS, 0, 0xFF);
			}
			if (r_speeds.integer >= 2 && e == &r_worldentity)
				rprof_cpu_chains_skyproc = Sys_DoubleTime() - _t0sp;
			}
			t->texturechain = NULL;
			continue;
		}
		else if (i == mirrortexturenum && r_mirroralpha.value != 1.0)
		{
			if (world_state_set)
			{
				R_BindVertexArray(0);
				R_UseProgram (0);
				world_state_set = false;
			}
			R_MirrorChain (s);
			continue;
		}
		else
		{
			if (s->flags & SURF_DRAWTURB)
				continue;	/* turb (water/lava/slime/teleport)
						 * always drawn by R_DrawWaterSurfaces;
						 * the fast/imm/slow paths below skip
						 * DRAWTURB anyway and would null the
						 * texturechain before R_DrawWaterSurfaces
						 * sees it.  Opaque liquids (default
						 * r_wateralpha=1, r_lavaalpha=0) need
						 * EmitWaterPolys for the warp UVs. */

			if (R_BrushEntityRenderState(e, BRUSH_SURFACE_REGULAR, 1.0f).translucent ||
				(e->drawflags & MLS_MASKIN) != MLS_NONE)
			{
				if (world_state_set)
				{
					R_BindVertexArray(0);
					R_UseProgram (0);
					world_state_set = false;
				}
				for ( ; s ; s = s->texturechain)
					R_RenderBrushPoly (e, s, false);
			}
			else if (lm_atlas_enabled && lm_atlas_texture && world_vao && e == &r_worldentity)
			{
				if (e == &r_worldentity) rprof_chains_n_fast++;
				/* Static VBO path: world state was hoisted before the loop;
				 * if a sibling branch invalidated it, rebind now. Per-chain
				 * we only update the diffuse texture and emit merged
				 * glDrawElements runs. The visibility walk already
				 * rebuilt dirty tiles before the atlas upload. */
				#define MAX_BATCH_SURFS 4096
				static msurface_t *batch_surfs[MAX_BATCH_SURFS];
				/* FlushBatch's run arrays hold a whole batch (#340 P6h) */
				COMPILE_TIME_ASSERT (dtc_flush_fits, MAX_BATCH_SURFS <= DTC_FLUSH_MAX);
				int batch_count = 0;

				if (!world_state_set)
				{
					DrawTextureChains_BindWorldState();
					world_state_set = true;
				}
				{
					texture_t *tt = R_TextureAnimation (e, s->texinfo->texture);
					GL_BindDiffuse(tt->gl_texturenum);
					GL_BindFullbright(tt->gl_fb_texturenum ? tt->gl_fb_texturenum : gl_null_fb_texture);
					GL_BindMaterialMaps (tt);	/* uhexen2-mfql */
				}

				{
				double _t0sw = (r_speeds.integer >= 2 && e == &r_worldentity) ? Sys_DoubleTime() : 0;
				for ( ; s ; s = s->texturechain)
				{
					if (e == &r_worldentity) rprof_chains_n_surfwalk++;
					if (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB))
						continue;

					if (s->flags & (SURF_DRAWFENCE | SURF_UNDERWATER))
					{
						if (world_deferred_count == (int)(sizeof(world_deferred)/sizeof(world_deferred[0])))
						{
							/* Queue full: drain it now rather than drop the
							 * rest.  The deferred pass binds its own VBO
							 * state, so re-establish both the world state
							 * and this chain's diffuse bind afterwards. */
							R_BindVertexArray(0);
							R_UseProgram (0);
							world_state_set = false;
							DrawTextureChains_DrawDeferred (e, world_deferred, world_deferred_count);
							world_deferred_count = 0;

							DrawTextureChains_BindWorldState();
							world_state_set = true;
							{
								texture_t *tt = R_TextureAnimation (e, s->texinfo->texture);
								GL_BindDiffuse(tt->gl_texturenum);
								GL_BindFullbright(tt->gl_fb_texturenum ? tt->gl_fb_texturenum : gl_null_fb_texture);
					GL_BindMaterialMaps (tt);	/* uhexen2-mfql */
							}
						}
						world_deferred[world_deferred_count++] = s;
						continue;
					}

					if (s->vbo_numtris > 0)
					{
						if (batch_count == MAX_BATCH_SURFS)
						{
							DrawTextureChains_FlushBatch (world_state_set, batch_surfs, batch_count);
							batch_count = 0;
						}
						batch_surfs[batch_count++] = s;
					}
				}
				if (r_speeds.integer >= 2 && e == &r_worldentity)
					rprof_cpu_chains_surfwalk += Sys_DoubleTime() - _t0sw;
				}

				/* Merge contiguous IBO ranges and draw */
				DrawTextureChains_FlushBatch (world_state_set, batch_surfs, batch_count);
				/* No per-chain teardown — state is reused by the next
				 * fast-path chain and torn down once after the loop. */
			}
			else if (lm_atlas_enabled && lm_atlas_texture)
			{
				if (e == &r_worldentity) rprof_chains_n_imm++;
				if (world_state_set)
				{
					R_BindVertexArray(0);
					R_UseProgram (0);
					world_state_set = false;
				}
				/* ImmBegin fallback for non-world brush entities */
				GL_ImmColor4f (1, 1, 1, 1);

				{
					texture_t *tt = R_TextureAnimation (e, s->texinfo->texture);
					R_BindTextureSlot (0, tt->gl_texturenum);
					GL_BindMaterialMaps (tt);
				}
				R_BindTextureSlot (1, lm_atlas_texture);

				GL_ImmBegin ();

				for ( ; s ; s = s->texturechain)
				{
					if (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB |
							SURF_DRAWFENCE | SURF_UNDERWATER))
					{
						GL_ImmEnd (GL_TRIANGLES, &gl_shader_world);
						R_RenderBrushPolyMTex (e, s, false);
						{
							texture_t *tt = R_TextureAnimation (e, s->texinfo->texture);
							R_BindTextureSlot (0, tt->gl_texturenum);
							GL_BindMaterialMaps (tt);
						}
						GL_ImmBegin ();
						continue;
					}

					R_BatchEmitSurface (s);
				}

				GL_ImmEnd (GL_TRIANGLES, &gl_shader_world);
			}
			else
			{
				if (e == &r_worldentity) rprof_chains_n_slow++;
				if (world_state_set)
				{
					R_BindVertexArray(0);
					R_UseProgram (0);
					world_state_set = false;
				}
				/* No atlas — per-surface lightmap binds */
				for ( ; s ; s = s->texturechain)
					R_RenderBrushPolyMTex (e, s, false);
			}
		}

		t->texturechain = NULL;
	}
	if (r_speeds.integer >= 2 && e == &r_worldentity)
		rprof_cpu_chains_loop = Sys_DoubleTime() - _t0loop;
	}

	/* Render fence / underwater surfs collected from every fast-path
	 * chain.  Batched VBO path: partition by alpha-cutout vs opaque
	 * underwater, sort by texture, emit one glDrawElements per
	 * (group, texture) instead of one GL_ImmBegin/End per surface.
	 * Legacy R_RenderBrushPolyMTex still handles the rare warp-active
	 * underwater case (r_waterwarp && !GL_PostProcess_Active). */
	{
	double _t0def = (r_speeds.integer >= 2 && e == &r_worldentity) ? Sys_DoubleTime() : 0;
	if (world_deferred_count > 0)
	{
		if (world_state_set)
		{
			R_BindVertexArray(0);
			R_UseProgram (0);
			world_state_set = false;
		}

		DrawTextureChains_DrawDeferred (e, world_deferred, world_deferred_count);
	}
	if (r_speeds.integer >= 2 && e == &r_worldentity)
		rprof_cpu_chains_deferred = Sys_DoubleTime() - _t0def;
	}

	/* Final teardown of hoisted world state. */
	if (world_state_set)
	{
		R_BindVertexArray(0);
		R_UseProgram (0);
		world_state_set = false;
	}

	/* Reset TU2 fullbright sampler to the null sentinel.  Subsequent
	 * paths that reuse gl_shader_world (brush-ent legacy R_RenderBrushPoly,
	 * sky stencil pre-pass) won't pick up a stale per-texture fb mask
	 * from the chain we just finished.  uhexen2-sjvf. */
	R_BindTextureSlot (2, gl_null_fb_texture);
	GL_BindMaterialDefaults ();		/* uhexen2-mfql */

	if (have_stencil)
		R_SetStencilTest (false);
}

/* Only consecutive visible faces of one entity and pass. This fixes the
 * transform, alpha, MLS intensity, OIT and depth/blend policy. Compare the
 * source texture before animation: it selects detail as well as the same
 * animated material, and resolving ahead could upload a pending texture.
 * Cutouts have their own draw plan; sky, liquids and warped walls stay
 * singletons. Every fan now consumes exactly its original vertex count. */
static int R_BrushRunLength (msurface_t *const *faces, int count)
{
	const msurface_t *first = faces[0];
	int i, remaining = GL_IMM_MAX_VERTS;

	for (i = 0; i < count; i++)
	{
		const msurface_t *s = faces[i];
		if ((s->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_UNDERWATER)) ||
		    ((s->flags ^ first->flags) & SURF_DRAWFENCE) ||
		    s->texinfo->texture != first->texinfo->texture ||
		    (!lm_atlas_texture && s->lightmaptexturenum != first->lightmaptexturenum) ||
		    s->polys->numverts < 3 || s->polys->numverts > remaining)
			break;
		remaining -= s->polys->numverts;
	}
	return i ? i : 1;
}

/* A nonzero stamp selects just the VBO pass's already-culled exceptions. */
static void R_DrawBrushFaces (entity_t *e, int special_pass)
{
	qmodel_t *m = e->model;
	msurface_t *s = &m->surfaces[m->firstmodelsurface];
	int left = m->nummodelsurfaces;

	while (left > 0)
	{
		msurface_t *faces[64];
		int count = 0, i, n;
		for (; left && count < (int)(sizeof(faces) / sizeof(faces[0])); left--, s++)
		{
			if (special_pass)
			{
				if (s->visframe != special_pass)
					continue;
			}
			else
			{
				const mplane_t *plane = s->plane;
				float dot = DotProduct (modelorg, plane->normal) - plane->dist;
				if (!((s->flags & SURF_PLANEBACK) ? dot < -BACKFACE_EPSILON : dot > BACKFACE_EPSILON))
					continue;
			}
			faces[count++] = s;
		}
		for (i = 0; i < count; i += n)
		{
			n = R_BrushRunLength (faces + i, count - i);
			R_RenderBrushPolys (e, faces + i, n, false);
		}
	}
}

/*
=================
R_DrawBrushModel
=================
*/
void R_DrawBrushModel (entity_t *e, qboolean Translucent)
{
	int		i, k;
	vec3_t		mins, maxs;
	float		dot;
	mplane_t	*pplane;
	qmodel_t	*clmodel;
	brush_render_state_t render_state;

	R_ResetTextureBindings ();
	/* uhexen2-view-dep: guarantee GL_BLEND is disabled on entry. Different
	 * world surfaces leave GL_BLEND in different states depending on what's
	 * visible from the current angle. Without this reset, brush entities
	 * inherit stale blending state and render with view-dependent artifacts
	 * (transparency changing as you rotate the camera). */
	R_SetBlend (false);

	clmodel = e->model;
	render_state = R_BrushEntityRenderState(e, BRUSH_SURFACE_REGULAR, 1.0f);
	if (!render_state.visible)
		return;

	if (e->angles[0] || e->angles[1] || e->angles[2])
	{
		for (i = 0; i < 3; i++)
		{
			mins[i] = e->origin[i] - clmodel->radius;
			maxs[i] = e->origin[i] + clmodel->radius;
		}
	}
	else
	{
		VectorAdd (e->origin, clmodel->mins, mins);
		VectorAdd (e->origin, clmodel->maxs, maxs);
	}

	if (R_CullBox (mins, maxs))
		return;

	GL_ImmColor3f (1,1,1);
	memset (lightmap_polys, 0, sizeof(lightmap_polys));

	/* Backface culling and light marking use the same model space. */
	R_DlightModelOrigin (e, r_refdef.vieworg, modelorg);

// calculate dynamic lighting for bmodel if it's not an
// instanced model
	/* R_LightCluster_ShadesWorld: the froxel grid lights brush entities too
	 * -- they draw through the same world programs -- so marking here would
	 * double-light them and re-dirty their lightmap pages.  The shader works
	 * from the fragment's real world position, so it needs none of the
	 * model-space transform this path does below.  uhexen2-26bm. */
	if (clmodel->firstmodelsurface != 0 && r_dynamic.integer && !gl_flashblend.integer &&
	    !R_LightCluster_ShadesWorld ())
	{
		for (k = 0; k < MAX_DLIGHTS; k++)
		{
			dlight_t	local;

			if ((cl_dlights[k].die < cl.time) || (!cl_dlights[k].radius))
				continue;

			/* The node tree is the model's, so the light goes into
			 * model space -- moved as well as rotated (GitHub #495). */
			local = cl_dlights[k];
			R_DlightModelOrigin (e, cl_dlights[k].origin, local.origin);
			R_MarkLights (&local, k,
					clmodel->nodes + clmodel->hulls[0].firstclipnode, e);
		}
	}

	GL_PushMatrix();
	/* Leave coplanar brushes visible to mappers in map_checks mode. */
	R_RotateForEntity (e, gl_zfix.integer && !map_checks.integer ? -DIST_EPSILON : 0);

	/* Fast path: VBO-batched submodel rendering.  Group visible non-
	 * special surfaces by texture, emit one glDrawElements per group
	 * via the shared world VBO/IBO.  Special surfaces (sky / turb /
	 * fence / underwater / translucent) fall through to the legacy
	 * immediate path which handles them. */
	if (world_vao && lm_atlas_enabled && lm_atlas_texture && world_ibo &&
	    h2_rs_batch_brush (&render_state, e->drawflags, e->model->flags, Translucent))
	{
		#define MAX_BMODEL_BATCH 4096
		static msurface_t *batch_surfs[MAX_BMODEL_BATCH];
		int batch_count = 0;
		int n_special = 0;
		int special_pass;
		float mvp[16], mv[16];
		int s_idx;
		texture_t *cur_tex = NULL;
		extern float r_fog_density;
		extern float r_fog_color[3];

		/* Always re-bind VAO + shader + lightmap atlas: the legacy
		 * fall-through pass for special surfaces (sky / turb /
		 * fence / underwater) inside this very function may bind one of
		 * the sky programs and leave it active when it returns.  Mesa
		 * fast-paths redundant binds to the same object so this is
		 * cheap when nothing changed.  When a brush batch is active
		 * we still skip the color attribute, which persists.
		 * Fast path emits opaque non-special surfaces only; bind the
		 * early_fragment_tests variant.  uhexen2-5c6r. */
		glprogram_t *prog = &gl_shader_world_opaque;
		R_BindVertexArray(world_vao);
		R_UseProgram (prog->program);
		R_BindTextureSlot (1, lm_atlas_texture);
		/* Default fb to null sentinel — brush ent fast path doesn't
		 * carry per-texture fb info, so brush ents render without fb
		 * additive contribution.  uhexen2-sjvf. */
		R_BindTextureSlot (2, gl_null_fb_texture);
		GL_BindMaterialDefaults ();		/* uhexen2-mfql */
		if (!brush_batch_active)
		{
			R_VertexAttrib4f(ATTR_COLOR, 1.0f, 1.0f, 1.0f, 1.0f);
		}
		/* sworld_opaque_frag's whole set (#450 W2) -- the fog, alpha and
		 * overbright this path, or R_BeginBrushBatch for it, used to upload
		 * by hand -- and the entity transform R_RotateForEntity pushed, for
		 * sworld_vert's VertParams (W1).  Written every call, brush batch or
		 * not: the blocks are global, so the last entity's (or any other
		 * program's) values are still in them.  Nothing between here and
		 * the batched draws below writes a block. */
		GL_GetMVP(mvp);
		GL_GetModelview(mv);
		R_SetWorldFrag (r_fog_density, r_fog_color, 0.01f, 1.0f,
				R_WorldOverbright (), 0.0f, 0.0f);
		R_SetMVP (mvp);
		R_SetModelView (mv);
		R_FlushUniforms ();

		/* Claim an id for this pass's special-surface handoff.  Ids stay
		 * negative so they never collide with the r_framecount stamp the
		 * same field carries for surfaces drawn below. */
		if (++brush_special_pass < 0)
			brush_special_pass = 1;
		special_pass = -brush_special_pass;

		/* Build texture chains by walking surfaces in texturechain
		 * order via the model's textures.  Each chain is processed,
		 * issuing a single batched glDrawElements per texture. */
		for (s_idx = 0; s_idx < clmodel->nummodelsurfaces; s_idx++)
		{
			msurface_t *surf = &clmodel->surfaces[clmodel->firstmodelsurface + s_idx];
			pplane = surf->plane;
			dot = DotProduct (modelorg, pplane->normal) - pplane->dist;

			/* Backface cull */
			if (!(((surf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
			      (!(surf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON))))
				continue;

			/* Special surfaces fall to legacy path */
			if (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB |
					   SURF_DRAWFENCE | SURF_UNDERWATER))
			{
				surf->visframe = special_pass;	/* mark for legacy pass */
				n_special++;
				continue;
			}
			if (surf->vbo_numtris <= 0)
				continue;

			surf->visframe = r_framecount;	/* mark drawn here */

			/* Texture-grouped batching: when texture changes,
			 * flush current batch then start new one. */
			texture_t *t = R_TextureAnimation(e, surf->texinfo->texture);
			if (cur_tex != t && batch_count > 0)
			{
				/* Flush previous group */
				int run_start = 0;
				int run_first = batch_surfs[0]->vbo_firstindex;
				int run_total = batch_surfs[0]->vbo_numtris * 3;
				int kk;
				R_BindTextureSlot (0, cur_tex->gl_texturenum);
				for (kk = 1; kk < batch_count; kk++)
				{
					int expected = run_first + run_total;
					if (batch_surfs[kk]->vbo_firstindex == expected)
						run_total += batch_surfs[kk]->vbo_numtris * 3;
					else
					{
						R_DrawElements(GL_TRIANGLES, run_total,
						    GL_UNSIGNED_INT,
						    (void *)((size_t)run_first * sizeof(unsigned int)));
						c_brush_polys += (kk - run_start);
						run_start = kk;
						run_first = batch_surfs[kk]->vbo_firstindex;
						run_total = batch_surfs[kk]->vbo_numtris * 3;
					}
				}
				R_DrawElements(GL_TRIANGLES, run_total,
				    GL_UNSIGNED_INT,
				    (void *)((size_t)run_first * sizeof(unsigned int)));
				c_brush_polys += (batch_count - run_start);
				batch_count = 0;
			}
			cur_tex = t;

			/* Lightmap rebuild for surfaces touched by lightstyle
			 * change or dynamic light. */
			if (surf->polys)
			{
				int maps;
				qboolean style_changed = false;
				surf->polys->chain = lightmap_polys[surf->lightmaptexturenum];
				lightmap_polys[surf->lightmaptexturenum] = surf->polys;
				for (maps = 0; !lm_gpu_styles && maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
				{
					if (d_lightstylevalue[surf->styles[maps]] != surf->cached_light[maps])
					{
						style_changed = true;
						break;
					}
				}
				if (style_changed ||
				    surf->dlightframe == r_framecount ||
				    surf->cached_dlight)
				{
					byte *base = lightmaps +
					    surf->lightmaptexturenum *
					    lightmap_bytes * BLOCK_WIDTH * BLOCK_HEIGHT;
					base += surf->light_t * BLOCK_WIDTH * lightmap_bytes
					    + surf->light_s * lightmap_bytes;
					R_BuildLightMap (surf, base, BLOCK_WIDTH * lightmap_bytes);
					LM_ExpandDirtyRect(surf->lightmaptexturenum,
					    surf->light_s, surf->light_t,
					    SURF_LMWIDTH (surf),
					    SURF_LMHEIGHT (surf));
				}
			}

			if (batch_count >= MAX_BMODEL_BATCH)
			{
				/* Batch full — flush to make room before appending */
				int run_start = 0;
				int run_first = batch_surfs[0]->vbo_firstindex;
				int run_total = batch_surfs[0]->vbo_numtris * 3;
				int kk;
				R_BindTextureSlot (0, cur_tex->gl_texturenum);
				for (kk = 1; kk < batch_count; kk++)
				{
					int expected = run_first + run_total;
					if (batch_surfs[kk]->vbo_firstindex == expected)
						run_total += batch_surfs[kk]->vbo_numtris * 3;
					else
					{
						R_DrawElements(GL_TRIANGLES, run_total,
						    GL_UNSIGNED_INT,
						    (void *)((size_t)run_first * sizeof(unsigned int)));
						c_brush_polys += (kk - run_start);
						run_start = kk;
						run_first = batch_surfs[kk]->vbo_firstindex;
						run_total = batch_surfs[kk]->vbo_numtris * 3;
					}
				}
				R_DrawElements(GL_TRIANGLES, run_total,
				    GL_UNSIGNED_INT,
				    (void *)((size_t)run_first * sizeof(unsigned int)));
				c_brush_polys += (batch_count - run_start);
				batch_count = 0;
			}
			batch_surfs[batch_count++] = surf;
		}

		/* Flush final batch */
		if (batch_count > 0 && cur_tex)
		{
			int run_start = 0;
			int run_first = batch_surfs[0]->vbo_firstindex;
			int run_total = batch_surfs[0]->vbo_numtris * 3;
			int kk;
			R_BindTextureSlot (0, cur_tex->gl_texturenum);
			for (kk = 1; kk < batch_count; kk++)
			{
				int expected = run_first + run_total;
				if (batch_surfs[kk]->vbo_firstindex == expected)
					run_total += batch_surfs[kk]->vbo_numtris * 3;
				else
				{
					R_DrawElements(GL_TRIANGLES, run_total,
					    GL_UNSIGNED_INT,
					    (void *)((size_t)run_first * sizeof(unsigned int)));
					c_brush_polys += (kk - run_start);
					run_start = kk;
					run_first = batch_surfs[kk]->vbo_firstindex;
					run_total = batch_surfs[kk]->vbo_numtris * 3;
				}
			}
			R_DrawElements(GL_TRIANGLES, run_total,
			    GL_UNSIGNED_INT,
			    (void *)((size_t)run_first * sizeof(unsigned int)));
			c_brush_polys += (batch_count - run_start);
		}

		/* Tear down VBO state only when no batch session is open;
		 * otherwise R_EndBrushBatch handles it after the loop. */
		if (!brush_batch_active)
		{
			R_BindVertexArray(0);
			R_UseProgram (0);
		}

		/* Legacy path for any special surfaces marked above */
		if (n_special > 0)
			R_DrawBrushFaces (e, special_pass);
		#undef MAX_BMODEL_BATCH
	}
	else
		R_DrawBrushFaces (e, 0);

	GL_PopMatrix();
}


/*
=============================================================

WORLD MODEL

=============================================================
*/

static void R_WalkWorld (const byte *covered)
{
	const vis_world_t world = VIS_WORLD (cl.worldmodel, r_farclip.value);
	/* Water reflection/refraction retains the main view's stamp. Keep
	 * every mark for secondary views and the diagnostic wireframe. */
	const vis_gl_t gl = VIS_GL (cl.worldmodel, lm_gpu_styles ? NULL : R_TryLightmapRebuild, covered,
		r_showtris.value || r_water_planar.value || (mirrortexturenum >= 0 && r_mirroralpha.value != 1));
	int bad;
	switch (RenderVis_WalkGL (&world, cl.worldmodel->nodes, frustum, &gl, &bad))
	{
	case VIS_BAD_ENTITY:
		Sys_Error ("R_StoreEfrags: Bad entity type %d\n", bad);
	case VIS_BAD_LIGHTMAP:
		Sys_Error ("Bad lightmap format");
	}
}

/* ------------------------------------------------------------------ */
/* Static world VBO — upload all world BSP surfaces at map load time   */
/* ------------------------------------------------------------------ */

/* Vertex: pos(3) + texcoord(2) + lmcoord(2) = 7 floats */
typedef struct {
	float	pos[3];
	float	st[2];		/* diffuse texture coords */
	float	lm[2];		/* lightmap atlas coords */
} worldvert_t;

static void LM_SurfaceLightmapUV (const msurface_t *fa, const float *vec,
				  float *s_out, float *t_out);

/* The world first, then every brush model with surfaces of its own (#1167).
 * The world's index ranges come out exactly where they did when the VBO held
 * the world alone, so gl_worldcull.c's retained copy and the shadow pass read
 * the same offsets they always have. */
static int R_VBOModels (qmodel_t **out)
{
	static const char	*names[MAX_MODELS];
	static int		is_brush[MAX_MODELS];
	static int		slots[MAX_MODELS];
	int		j, n, world = -1;

	for (j = 0; j < MAX_MODELS; j++)
	{
		qmodel_t	*pm = j ? cl.model_precache[j] : NULL;

		names[j] = pm ? pm->name : NULL;
		is_brush[j] = pm && pm->type == mod_brush;
		if (pm && pm == cl.worldmodel)
			world = j;
	}

	out[0] = cl.worldmodel;
	n = BModel_ExternalSlots (names, is_brush, MAX_MODELS, world, slots);
	for (j = 0; j < n; j++)
		out[j + 1] = cl.model_precache[slots[j]];
	return n + 1;
}

void R_BuildWorldVBO (void)
{
	static qmodel_t	*models[MAX_MODELS + 1];
	qmodel_t	*m;
	msurface_t	*surf;
	worldvert_t	*verts;
	unsigned int	*indices;
	int		i, j, k, lindex, v_pos, idx_pos;
	int		nummodels;
	int		total_verts = 0, total_tris = 0;
	int		lnumverts;
	medge_t		*pedge;
	mvertex_t	*pvert;
	float		s, t;
	vec3_t		vec;

	if (!cl.worldmodel)
		return;

	/* Free old VBO if reloading */
	if (world_vbo) { R_DeleteBuffers(1, &world_vbo); world_vbo = 0; }
	if (world_ibo) { R_DeleteBuffers(1, &world_ibo); world_ibo = 0; }
	if (world_vao) { R_DeleteVertexArrays(1, &world_vao); world_vao = 0; }
	if (world_index_data) { free(world_index_data); world_index_data = NULL; }

	nummodels = R_VBOModels (models);

	/* Pass 1: count vertices and triangles from BSP surfaces */
	for (k = 0; k < nummodels; k++)
	{
		m = models[k];
		for (i = 0; i < m->numsurfaces; i++)
		{
			surf = &m->surfaces[i];
			/* Skip sky and warped surfaces — they have special rendering */
			if (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB))
				continue;
			lnumverts = surf->numedges;
			if (lnumverts < 3)
				continue;
			total_verts += lnumverts;
			total_tris += lnumverts - 2;
		}
	}

	if (total_verts == 0)
		return;

	verts = (worldvert_t *) malloc(total_verts * sizeof(worldvert_t));
	indices = (unsigned int *) malloc(total_tris * 3 * sizeof(unsigned int));
	if (!verts || !indices)
	{
		free(verts);
		free(indices);
		return;
	}

	/* Pass 2: reconstruct vertices directly from BSP data */
	v_pos = 0;
	idx_pos = 0;
	for (k = 0; k < nummodels; k++)
	{
		m = models[k];
		for (i = 0; i < m->numsurfaces; i++)
		{
			surf = &m->surfaces[i];
			if (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB))
				continue;
			lnumverts = surf->numedges;
			if (lnumverts < 3)
				continue;

			surf->vbo_firstvert = v_pos;
			surf->vbo_firstindex = idx_pos;
			surf->vbo_numtris = lnumverts - 2;

			/* Reconstruct vertices from surfedges/edges/vertexes */
			for (j = 0; j < lnumverts; j++)
			{
				lindex = m->surfedges[surf->firstedge + j];

				/* Get vertex position from edge lookup */
				if (lindex > 0) {
					pedge = &m->edges[lindex];
					pvert = &m->vertexes[pedge->v[0]];
				} else {
					pedge = &m->edges[-lindex];
					pvert = &m->vertexes[pedge->v[1]];
				}
				VectorCopy(pvert->position, vec);

				/* Compute diffuse texture coordinates */
				s = DotProduct(vec, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3];
				s /= surf->texinfo->texture->width;
				t = DotProduct(vec, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3];
				t /= surf->texinfo->texture->height;

				verts[v_pos].pos[0] = vec[0];
				verts[v_pos].pos[1] = vec[1];
				verts[v_pos].pos[2] = vec[2];
				verts[v_pos].st[0] = s;
				verts[v_pos].st[1] = t;

				LM_SurfaceLightmapUV (surf, vec, &verts[v_pos].lm[0], &verts[v_pos].lm[1]);
				v_pos++;
			}
			/* The immediate and VBO bakers can differ even on an
			 * unstripped fan (e.g. UV rounding). Establish exact
			 * equality once, including on each video restart. */
			if (surf->polys)
			{
				glpoly_t *p = surf->polys;
				p->flags &= ~POLY_VBO_IDENTICAL;
				if (p->numverts == lnumverts &&
				    !memcmp (p->verts, verts + surf->vbo_firstvert, lnumverts * sizeof(*verts)))
					p->flags |= POLY_VBO_IDENTICAL;
			}


			/* Emit triangle fan indices */
			for (j = 2; j < lnumverts; j++)
			{
				indices[idx_pos++] = surf->vbo_firstvert;
				indices[idx_pos++] = surf->vbo_firstvert + j - 1;
				indices[idx_pos++] = surf->vbo_firstvert + j;
			}
		}
	}

	/* Create GPU objects */
	R_GenVertexArrays(1, &world_vao);
	R_BindVertexArray(world_vao);

	R_GenBuffers(1, &world_vbo);
	GL_BindBuffer(GL_ARRAY_BUFFER, world_vbo);
	R_BufferData(GL_ARRAY_BUFFER, v_pos * sizeof(worldvert_t),
			verts, GL_STATIC_DRAW);

	/* pos = location 0 */
	R_EnableVertexAttribArray(ATTR_POSITION);
	R_VertexAttribPointer(ATTR_POSITION, 3, GL_FLOAT, GL_FALSE,
				 sizeof(worldvert_t), (void *)0);
	/* texcoord = location 1 */
	R_EnableVertexAttribArray(ATTR_TEXCOORD);
	R_VertexAttribPointer(ATTR_TEXCOORD, 2, GL_FLOAT, GL_FALSE,
				 sizeof(worldvert_t), (void *)(3 * sizeof(float)));
	/* lmcoord = location 2 */
	R_EnableVertexAttribArray(ATTR_LMCOORD);
	R_VertexAttribPointer(ATTR_LMCOORD, 2, GL_FLOAT, GL_FALSE,
				 sizeof(worldvert_t), (void *)(5 * sizeof(float)));

	R_GenBuffers(1, &world_ibo);
	GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, world_ibo);
	R_BufferData(GL_ELEMENT_ARRAY_BUFFER, idx_pos * sizeof(unsigned int),
			indices, GL_STATIC_DRAW);

	R_BindVertexArray(0);

	world_num_verts = v_pos;
	world_num_indices = idx_pos;

	free(verts);
	/* Keep the index array — gl_worldcull.c needs a byte-identical CPU copy
	 * of the world IBO for its compute source SSBO (uhexen2-vh5w). */
	world_index_data = indices;

	Con_Diagf (MAP, "World geometry: %s vertices, %s triangles\n",
		   Con_Count (world_num_verts), Con_Count (world_num_indices / 3));
	if (nummodels > 1)
		Con_Diagf (MAP, "Additional brush models: %s\n", Con_Count (nummodels - 1));
}

void R_FreeWorldVBO (void)
{
	if (world_vbo) { R_DeleteBuffers(1, &world_vbo); world_vbo = 0; }
	if (world_ibo) { R_DeleteBuffers(1, &world_ibo); world_ibo = 0; }
	if (world_vao) { R_DeleteVertexArrays(1, &world_vao); world_vao = 0; }
	if (world_index_data) { free(world_index_data); world_index_data = NULL; }
	if (lm_atlas_texture) { R_DeleteTextures (1, &lm_atlas_texture); lm_atlas_texture = 0; }
	LM_DeleteStyleLayers ();
	LM_DeleteDeluxemap ();
	lm_atlas_enabled = false;
	world_num_verts = 0;
	world_num_indices = 0;
}

/*
=============
Sky stencil VBO — pre-baked fan triangulation of every world sky surface.
The depth/stencil pre-pass walks the visible sky chain and issues a
glDrawElements per surface (or per merged contiguous run); no per-frame
triangulation, no per-frame buffer upload.  Replaces ~0.9ms of GL_ImmBegin
work on big maps.
=============
*/
GLuint	sky_stencil_vbo;
GLuint	sky_stencil_ibo;
GLuint	sky_stencil_vao;
int	sky_stencil_total_indices;

void R_FreeSkyStencilVBO (void)
{
	if (sky_stencil_vbo) { R_DeleteBuffers(1, &sky_stencil_vbo); sky_stencil_vbo = 0; }
	if (sky_stencil_ibo) { R_DeleteBuffers(1, &sky_stencil_ibo); sky_stencil_ibo = 0; }
	if (sky_stencil_vao) { R_DeleteVertexArrays(1, &sky_stencil_vao); sky_stencil_vao = 0; }
	sky_stencil_total_indices = 0;
}

void R_BuildSkyStencilVBO (void)
{
	qmodel_t	*m;
	msurface_t	*surf;
	glpoly_t	*p;
	float		*verts;
	unsigned int	*indices;
	int		i, j, v_pos, idx_pos;
	int		total_verts = 0, total_idx = 0;

	R_FreeSkyStencilVBO();

	if (!cl.worldmodel)
		return;

	/* Only the worldmodel renders through the texture-chain sky pre-pass.
	 * Brush submodel sky goes through Sky_ProcessEntities (drawn at
	 * a different point in the frame), and we don't optimize that here. */
	m = cl.worldmodel;
	for (i = 0; i < m->numsurfaces; i++)
	{
		surf = &m->surfaces[i];
		surf->sky_firstindex = -1;
		surf->sky_numindices = 0;
		if (!(surf->flags & SURF_DRAWSKY)) continue;
		for (p = surf->polys; p; p = p->next)
		{
			if (p->numverts < 3) continue;
			total_verts += p->numverts;
			total_idx += (p->numverts - 2) * 3;
		}
	}

	if (total_verts == 0 || total_idx == 0)
		return;

	verts = (float *) malloc(total_verts * 3 * sizeof(float));
	indices = (unsigned int *) malloc(total_idx * sizeof(unsigned int));
	if (!verts || !indices)
	{
		free(verts);
		free(indices);
		return;
	}

	/* Pass 2: emit verts + per-surface fan-triangulated index runs */
	v_pos = 0;
	idx_pos = 0;
	for (i = 0; i < m->numsurfaces; i++)
	{
		int surf_start_idx;
		surf = &m->surfaces[i];
		if (!(surf->flags & SURF_DRAWSKY)) continue;
		surf_start_idx = idx_pos;
		for (p = surf->polys; p; p = p->next)
		{
			int p_first_vert = v_pos;
			if (p->numverts < 3) continue;
			for (j = 0; j < p->numverts; j++)
			{
				verts[v_pos*3 + 0] = p->verts[j][0];
				verts[v_pos*3 + 1] = p->verts[j][1];
				verts[v_pos*3 + 2] = p->verts[j][2];
				v_pos++;
			}
			for (j = 2; j < p->numverts; j++)
			{
				indices[idx_pos++] = p_first_vert;
				indices[idx_pos++] = p_first_vert + j - 1;
				indices[idx_pos++] = p_first_vert + j;
			}
		}
		if (idx_pos > surf_start_idx)
		{
			surf->sky_firstindex = surf_start_idx;
			surf->sky_numindices = idx_pos - surf_start_idx;
		}
	}

	R_GenVertexArrays(1, &sky_stencil_vao);
	R_BindVertexArray(sky_stencil_vao);

	R_GenBuffers(1, &sky_stencil_vbo);
	GL_BindBuffer(GL_ARRAY_BUFFER, sky_stencil_vbo);
	R_BufferData(GL_ARRAY_BUFFER, v_pos * 3 * sizeof(float),
			verts, GL_STATIC_DRAW);

	R_EnableVertexAttribArray(ATTR_POSITION);
	R_VertexAttribPointer(ATTR_POSITION, 3, GL_FLOAT, GL_FALSE,
				 3 * sizeof(float), (void *)0);

	R_GenBuffers(1, &sky_stencil_ibo);
	GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, sky_stencil_ibo);
	R_BufferData(GL_ELEMENT_ARRAY_BUFFER, idx_pos * sizeof(unsigned int),
			indices, GL_STATIC_DRAW);

	R_BindVertexArray(0);
	sky_stencil_total_indices = idx_pos;

	free(verts);
	free(indices);

	Con_Diagf (MAP, "Sky stencil: %s vertices, %s triangles\n",
		   Con_Count (v_pos), Con_Count (idx_pos / 3));
}

/*
=============
R_DrawWorld
=============
*/
void R_DrawWorld (void)
{
	double t0;
	static qboolean first_world_draw = true;
#define DW_BEGIN()	(t0 = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0)
#define DW_END(slot)	do { if (r_speeds.integer >= 2) (slot) = Sys_DoubleTime() - t0; } while (0)

	VectorCopy (r_refdef.vieworg, modelorg);

	R_ResetTextureBindings ();

	GL_ImmColor4f (1.0f,1.0f,1.0f,1.0f);
	memset (lightmap_polys, 0, sizeof(lightmap_polys));

#ifdef QUAKE2
	R_ClearSkyBox ();
#endif

	// Reset sky bounds for new frame
	{
		int i;
		extern float skymins[2][6], skymaxs[2][6];
		for (i = 0; i < 6; i++)
		{
			skymins[0][i] = skymins[1][i] = 9999;
			skymaxs[0][i] = skymaxs[1][i] = -9999;
		}
	}

	/* CPU lighting must rebuild even expired lights before upload.
	 * Layered lightmaps instead use clustered lights and shader styles;
	 * switching modes rebuilds the atlas in R_LightStyles_FrameSetup.
	 * With no pending texture uploads we can walk *after* submission
	 * and omit only the opaque faces the GPU actually handles. */
#ifndef USE_GLES
	const int pass = RenderVis_WorldPass (R_WorldCullAvailable (), r_gpucull.integer,
		lm_atlas_enabled, lm_atlas_texture, r_drawworld.integer, mirror,
		r_waterpass || r_envmap || r_skyroom_pass,
		mirrortexturenum, r_mirroralpha.value, gl_cull.integer);
	const qboolean late_walk = pass == VIS_DISPATCH && lm_gpu_styles && !r_texture_streaming.integer;
#else
	const qboolean late_walk = false;
#endif
	rprof_chains_n_lmrebuilt = 0;
	rprof_cpu_chains_lmbuild = 0;
	if (!late_walk)
	{
		DW_BEGIN();
		R_WalkWorld (NULL);
		DW_END(rprof_cpu_bsp);
	}

	/* Upload any dirty lightmap rects BEFORE drawing — the GPU cull path
	 * and VBO batch path both read the atlas texture directly. */
	/* Counter reset lives here rather than with its siblings in
	 * DrawTextureChains: that runs after this pass and would zero the
	 * very uploads it is meant to report.  uhexen2-26bm. */
	rprof_lm_pages_uploaded = 0;
	DW_BEGIN();
	R_UpdateLightmaps (false);
	DW_END(rprof_cpu_lmupload);

	DW_BEGIN();
#ifndef USE_GLES
	const byte *covered = NULL;
	if (pass == VIS_DISPATCH)
	{
		/* No coverage on a dropped dispatch or a temporal Hi-Z pass. */
		R_DispatchWorldCull();
		covered = R_DrawWorldCulled ();
	}
	else if (pass == VIS_FORGET)
		R_HiZ_ForgetView ();
#endif
	DW_END(rprof_cpu_gpucull);
#ifndef USE_GLES
	if (late_walk)
	{
		DW_BEGIN();
		R_WalkWorld (covered);
		DW_END(rprof_cpu_bsp);
	}
#endif

	/* r_drawworld gates the DRAW, not the walk.  R_WalkWorld above
	 * is what stores efrags, and efrags are what decide which entities are
	 * visible -- skipping it would take the entities away with the world and
	 * leave an empty screen, which is the opposite of what a "hide the world
	 * so I can see the entities" switch is for.  Upstream can skip its whole
	 * R_DrawWorld because its marking lives in a separate R_MarkSurfaces.
	 * uhexen2-a5nn.11. */
	DW_BEGIN();
	if (r_drawworld.integer)
		DrawTextureChains (&r_worldentity);
	DW_END(rprof_cpu_chains);
	/* Marks the boundary between "renderer never got that far" and "renderer
	 * drew something you cannot see" in a user's console log.  d2c46f078.
	 * Developer-only: it is a diagnostic for a black-screen report, and it
	 * was printing into every player's console on every map load, which is
	 * noise for the 99% of loads that work.  Keep it behind developer 2 with
	 * the other renderer bring-up details.  Still one-shot per session either
	 * way -- the flag clears whether or not the line was printed. */
	if (first_world_draw)
	{
		Con_Tracef ("First world draw completed\n");
		first_world_draw = false;
	}
#undef DW_BEGIN
#undef DW_END

#ifdef QUAKE2
	R_DrawSkyBox ();
#endif
}


/*
=============================================================================

LIGHTMAP ALLOCATION

=============================================================================
*/

/* Declared here rather than down by BuildSurfaceDisplayList so AllocBlock
 * can name the offending model when it runs out of room. */
static mvertex_t	*r_pcurrentvertbase;
static qmodel_t		*currentmodel;

static unsigned int last_lightmap_allocated = 0;

// returns a texture number and the position inside it
/* Takes the surface's own luxel dimensions and returns the position of the
 * surface's own top-left luxel.  What it RESERVES is that rect grown by
 * LM_GUTTER on all four sides, so the padding belongs to this surface and no
 * other allocation can be placed in it -- which is the entire point, since
 * bicubic reads into it (uhexen2-jwzf).  Callers keep passing and receiving
 * unpadded coordinates and do not need to know.  */
static unsigned int AllocBlock (int w, int h, int *x, int *y)
{
	int		i, j;
	int		best, best2;
	unsigned int	texnum;
	const int	padw = w + LM_GUTTER * 2;
	const int	padh = h + LM_GUTTER * 2;

	/* No page will ever hold this surface, however many we have.  Caught
	 * up front so it reports as its own failure instead of masquerading
	 * as page exhaustion — the two need completely different fixes (a
	 * smaller qbsp subdivide size vs. a bigger engine budget), and the
	 * old shared "full" message could not tell them apart.
	 *
	 * Tested on the PADDED size, and BLOCK_* was raised to keep the padded
	 * worst case fitting, so this still admits exactly the surfaces it
	 * admitted before the gutter existed. */
	if (padw > BLOCK_WIDTH || padh > BLOCK_HEIGHT)
		Sys_Error ("%s: surface in %s needs a %dx%d luxel lightmap, "
			   "larger than the %dx%d page size — rebuild the map "
			   "with a smaller qbsp subdivide size",
			   __thisfunc__,
			   currentmodel ? currentmodel->name : "?",
			   w, h, BLOCK_WIDTH, BLOCK_HEIGHT);

	for (texnum = last_lightmap_allocated; texnum < MAX_LIGHTMAPS; texnum++)
	{
		best = BLOCK_HEIGHT;

		/* <=, not <: at i == BLOCK_WIDTH - padw the last sampled column
		 * is BLOCK_WIDTH - 1, still in bounds.  The stock < rejected any
		 * surface exactly one page wide even on a completely empty page.
		 * Packing works in PADDED units throughout -- the reserved region
		 * is what must not overlap anything else. */
		for (i = 0; i <= BLOCK_WIDTH - padw; i++)
		{
			/* Scan from the right. A column at least as high as best
			 * rules out every start through that column, ties included.
			 * On success the rightmost peak does the same for the new
			 * best. The loop increment resumes just beyond it. */
			int peak = i;
			best2 = 0;
			for (j = i + padw - 1; j >= i; j--)
			{
				int height = allocated[texnum][j];
				if (height > best2)
				{
					peak = j;
					best2 = height;
					if (best2 >= best)
						break;
				}
			}
			if (best2 < best)
			{
				*x = i;
				*y = best = best2;
				if (!best)
					break;
			}
			i = peak;
		}

		if (best + padh > BLOCK_HEIGHT)
			continue;

		/* Grow the backing store before handing the page out — the
		 * caller indexes lightmaps[] with the number we return. */
		if (!LM_EnsurePages (texnum + 1))
			Sys_Error ("%s: out of memory for lightmap page %u (%u KB/page)",
				   __thisfunc__, texnum, (unsigned int)(lightmap_page_bytes >> 10));

		for (i = 0; i < padw; i++)
			allocated[texnum][*x + i] = best + padh;

		/* Reserved the padded region; hand back where the surface's own
		 * luxels go, which is LM_GUTTER in from that corner. */
		*x += LM_GUTTER;
		*y += LM_GUTTER;

		last_lightmap_allocated = texnum;
		return texnum;
	}

	Sys_Error ("%s: out of lightmap pages — %s needs more than the %d "
		   "%dx%d pages this engine allows (%d luxels). Raise "
		   "MAX_LIGHTMAPS or split the map",
		   __thisfunc__, currentmodel ? currentmodel->name : "?",
		   MAX_LIGHTMAPS, BLOCK_WIDTH, BLOCK_HEIGHT,
		   MAX_LIGHTMAPS * BLOCK_WIDTH * BLOCK_HEIGHT);
	return -1;	// shut up the compiler
}


#define	COLINEAR_EPSILON	0.001

/*
================
LM_SurfaceLightmapUV

The lightmap texture coordinate for one vertex of a surface, in whichever
space the current atlas decision calls for.  A pure function of the vertex
world position and the surface's texinfo / light_s / light_t /
lightmaptexturenum, which is what lets the restart path below recompute it
without re-deriving the polygon.  Shared with BuildSurfaceDisplayList so the
two cannot drift apart.  uhexen2-u06s.
================
*/
static void LM_SurfaceLightmapUV (const msurface_t *fa, const float *vec,
				  float *s_out, float *t_out)
{
	float	s, t;

	if (fa->lm && fa->lm->decoupled)
	{	/* BSPX DECOUPLED_LM (#1304 L4): the face's own axes, in luxels */
		s = DotProduct (vec, fa->lm->vecs[0]) + fa->lm->vecs[0][3];
		s += fa->light_s + 0.5f;
		s /= BLOCK_WIDTH;

		t = DotProduct (vec, fa->lm->vecs[1]) + fa->lm->vecs[1][3];
		t += fa->light_t + 0.5f;
		t /= BLOCK_HEIGHT;
	}
	else if (fa->lm)
	{	/* BSPX LMSHIFT: a luxel every 1 << shift texture units */
		const int	shift = fa->lm->shift;

		s = DotProduct (vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s -= fa->texturemins[0];
		s += fa->light_s << shift;
		s += (1 << shift) * 0.5f;
		s /= BLOCK_WIDTH << shift;

		t = DotProduct (vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t -= fa->texturemins[1];
		t += fa->light_t << shift;
		t += (1 << shift) * 0.5f;
		t /= BLOCK_HEIGHT << shift;
	}
	else
	{
		s = DotProduct (vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s -= fa->texturemins[0];
		s += fa->light_s*16;
		s += 8;
		s /= BLOCK_WIDTH*16;

		t = DotProduct (vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t -= fa->texturemins[1];
		t += fa->light_t*16;
		t += 8;
		t /= BLOCK_HEIGHT*16;
	}

	/* Remap page-local UV to atlas position (if atlas enabled) */
	if (lm_atlas_enabled)
	{
		int col = fa->lightmaptexturenum % LM_ATLAS_COLS;
		int row = fa->lightmaptexturenum / LM_ATLAS_COLS;
		s = (col + s) / (float)LM_ATLAS_COLS;
		t = (row + t) / (float)lm_atlas_rows;
	}

	/* Luxels are inset by half a texel and a gutter, so both coordinates
	 * are positive. Carry two per-face bits in their signs. sworld_vert
	 * restores the exact UV before interpolation. This works for mixed
	 * batches (even wet and dry faces sharing one texture) without new
	 * vertex storage or splitting draws. Liquids are not wet walls. */
	*s_out = (fa->flags & SURF_UNDERWATER) && !(fa->flags & SURF_DRAWTURB) ? -s : s;
	*t_out = TextEff_DetailMaterial (fa->texinfo->texture->texeff_class) ? t : -t;
}


/*
================
LM_RebakeSurfaceLightmapUVs

Rewrite an existing surface's lightmap UVs for the current atlas decision,
in place.  Used on a video restart, where BuildSurfaceDisplayList must not
run again — it allocates a fresh glpoly_t from the hunk and prepends it, so
a second call would leak a whole duplicate set of polygons and chain them
onto the first.

Skipping the bake entirely, which is what the restart path used to do, left
the UVs in whatever space they were baked in at map load while
GL_BuildLightmaps re-read gl_lmatlas and possibly chose the other one.  The
world position each UV derives from is already sitting in verts[i][0..2],
so there is nothing to reconstruct.  uhexen2-u06s.
================
*/
static void LM_RebakeSurfaceLightmapUVs (msurface_t *fa)
{
	glpoly_t	*poly;
	int		i;

	for (poly = fa->polys; poly; poly = poly->next)
	{
		for (i = 0; i < poly->numverts; i++)
			LM_SurfaceLightmapUV (fa, poly->verts[i],
					      &poly->verts[i][5], &poly->verts[i][6]);
	}
}


/*
================
BuildSurfaceDisplayList
================
*/
static void BuildSurfaceDisplayList (msurface_t *fa)
{
	int		i, lindex, lnumverts;
	medge_t		*pedges, *r_pedge;
	float		*vec;
	float		s, t;
	glpoly_t	*poly;

// reconstruct the polygon
	pedges = currentmodel->edges;
	lnumverts = fa->numedges;

	//
	// draw texture
	//
	poly = (glpoly_t *) Hunk_AllocName (sizeof(glpoly_t) + (lnumverts-4) * VERTEXSIZE*sizeof(float), "poly");
	poly->next = fa->polys;
	poly->flags = fa->flags;
	fa->polys = poly;
	poly->numverts = lnumverts;

	for (i = 0; i < lnumverts; i++)
	{
		lindex = currentmodel->surfedges[fa->firstedge + i];

		if (lindex > 0)
		{
			r_pedge = &pedges[lindex];
			vec = r_pcurrentvertbase[r_pedge->v[0]].position;
		}
		else
		{
			r_pedge = &pedges[-lindex];
			vec = r_pcurrentvertbase[r_pedge->v[1]].position;
		}
		s = DotProduct (vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s /= fa->texinfo->texture->width;

		t = DotProduct (vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t /= fa->texinfo->texture->height;

		VectorCopy (vec, poly->verts[i]);
		poly->verts[i][3] = s;
		poly->verts[i][4] = t;

		//
		// lightmap texture coordinates — mapped into atlas
		//
		LM_SurfaceLightmapUV (fa, vec, &poly->verts[i][5], &poly->verts[i][6]);
	}

	//
	// remove co-linear points - Ed
	//
	if (!gl_keeptjunctions.integer && !(fa->flags & SURF_UNDERWATER))
	{
		for (i = 0; i < lnumverts; ++i)
		{
			vec3_t	v1, v2;
			float	*prev, *curr, *next;

			prev = poly->verts[(i + lnumverts - 1) % lnumverts];
			curr = poly->verts[i];
			next = poly->verts[(i + 1) % lnumverts];

			VectorSubtract(curr, prev, v1);
			VectorNormalize(v1);
			VectorSubtract(next, prev, v2);
			VectorNormalize(v2);

			// skip co-linear points
			if ((fabs(v1[0] - v2[0]) <= COLINEAR_EPSILON) &&
			    (fabs(v1[1] - v2[1]) <= COLINEAR_EPSILON) &&
			    (fabs(v1[2] - v2[2]) <= COLINEAR_EPSILON))
			{
				int		j, k;
				for (j = i + 1; j < lnumverts; ++j)
				{
					for (k = 0; k < VERTEXSIZE; ++k)
						poly->verts[j - 1][k] = poly->verts[j][k];
				}
				--lnumverts;
				// retry next vertex next time, which is now current vertex
				--i;
			}
		}
	}

	poly->numverts = lnumverts;

	/* Cache the world-space bbox for downstream culling
	 * (Sky_ProcessPoly / R_DrawSkyChain frustum reject). */
	if (lnumverts > 0)
	{
		float *v0 = poly->verts[0];
		int j, k;
		VectorCopy (v0, poly->mins);
		VectorCopy (v0, poly->maxs);
		for (j = 1; j < lnumverts; j++)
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
========================
GL_CreateSurfaceLightmap
========================
*/
static void GL_CreateSurfaceLightmap (msurface_t *surf)
{
	int	smax, tmax;
	byte	*base;

	/* SURF_DRAWTILED, not (DRAWSKY|DRAWTURB): the two used to be the same
	 * set, and are not since lit water (uhexen2-a5nn.2).  DRAWTILED is the
	 * flag that actually means "no lightmap, ever" -- it still covers sky and
	 * every unlit liquid face, and now correctly lets a lit one through.
	 * Those carry real extents, so the smax/tmax below are the surface's own
	 * luxel dimensions rather than the 1025x1025 placeholder. */
	if (surf->flags & SURF_DRAWTILED)
		return;

	smax = SURF_LMWIDTH (surf);
	tmax = SURF_LMHEIGHT (surf);

	surf->lightmaptexturenum = AllocBlock (smax, tmax, &surf->light_s, &surf->light_t);
	base = lightmaps + surf->lightmaptexturenum*lightmap_bytes*BLOCK_WIDTH*BLOCK_HEIGHT;
	base += (surf->light_t * BLOCK_WIDTH + surf->light_s) * lightmap_bytes;
	/* GL_BuildLightmaps restarts the frame counter even on vid_restart,
	 * where the surfaces (and otherwise their old marks) survive. */
	surf->dlightframe = 0;
	R_BuildLightMap (surf, base, BLOCK_WIDTH*lightmap_bytes);
}


/*
==================
LM_StitchAtlas

Copy every used lightmap page from the lightmaps[] CPU buffer into the
single atlas texture, creating lm_atlas_texture if needed.  Shared by
GL_BuildLightmaps (initial build) and R_RebuildAllLightmaps (gl_overbright
toggle) — without a common path a runtime rebuild would zero the atlas
and nothing would ever re-create it, leaving every atlas fast-path
disabled until the next map load.  No-op when atlas mode is off.
uhexen2-f29y.
==================
*/
static qboolean LM_StitchAtlas (void)
{
	byte	*atlas;
	int	page, row, col, y;
	size_t	i, atlas_size;
	int	page_stride = BLOCK_WIDTH * lightmap_bytes;
	int	atlas_stride = LM_ATLAS_WIDTH * lightmap_bytes;

	lm_atlas_lit_texels = 0;

	if (!lm_atlas_enabled)
		return false;
	if (lm_atlas_rows < 1 || !lightmaps)
		return false;		/* nothing allocated yet — no map loaded */

	atlas_size = (size_t)LM_ATLAS_WIDTH * lm_atlas_height * lightmap_bytes;
	atlas = (byte *) calloc(1, atlas_size);
	if (!atlas)
	{
		Con_Printf ("Lightmap atlas: out of memory for a %dx%d staging buffer\n",
			    LM_ATLAS_WIDTH, lm_atlas_height);
		return false;
	}

	for (page = 0; page < lm_pages_used; page++)
	{
		col = page % LM_ATLAS_COLS;
		row = page / LM_ATLAS_COLS;
		for (y = 0; y < BLOCK_HEIGHT; y++)
		{
			byte *src = lightmaps + page * BLOCK_WIDTH * BLOCK_HEIGHT * lightmap_bytes
					     + y * page_stride;
			byte *dst = atlas + (row * BLOCK_HEIGHT + y) * atlas_stride
					  + col * page_stride;
			memcpy(dst, src, page_stride);
		}
	}

	/* Counted so `renderer_status` and the warning in GL_BuildLightmaps can
	 * tell an all-black world apart from an atlas that never got uploaded --
	 * they look identical on screen but need opposite fixes.  d2c46f078. */
	for (i = 0; i + lightmap_bytes <= atlas_size; i += lightmap_bytes)
	{
		if (lm_active_fmt == LM_HDR_FMT_RGB9_E5)
		{
			uint32_t w;
			memcpy (&w, atlas + i, 4);
			if (w & 0x07FFFFFFu)
				lm_atlas_lit_texels++;
		}
		else if (lm_active_fmt == LM_HDR_FMT_RGBA16F)
		{
			uint16_t h[4];
			memcpy (h, atlas + i, 8);
			if ((h[0] & 0x7FFFu) || (h[1] & 0x7FFFu) || (h[2] & 0x7FFFu))
				lm_atlas_lit_texels++;
		}
		else if (atlas[i] || atlas[i + 1] || atlas[i + 2])
			lm_atlas_lit_texels++;
	}

	if (!lm_atlas_texture)
		R_GenTextures(1, &lm_atlas_texture);
	R_BindTextureSlot (0, lm_atlas_texture);
	R_TexSetFilter(GL_TEXTURE_2D, lm_atlas_texture, GL_LINEAR, GL_LINEAR);
	R_TexSetWrap(GL_TEXTURE_2D, lm_atlas_texture, GL_CLAMP_TO_EDGE);
	while (LM_GetError () != GL_NO_ERROR)
		;	/* drop anything already pending so the test below is ours */
	R_TexImage2D(GL_TEXTURE_2D, lm_atlas_texture, 0, lightmap_internalformat,
			LM_ATLAS_WIDTH, lm_atlas_height,
			lightmap_upload_format, lightmap_upload_type, atlas);
	free(atlas);

	/* GL_BuildLightmaps has already ruled out the dimensions the driver is
	 * required to reject, so an error here is something we could not
	 * predict — VRAM, or an internalformat this driver dislikes at this
	 * size.  Believing it worked is the expensive mistake: level 0 would be
	 * left undefined while every draw path kept binding the texture, since
	 * they all key on lm_atlas_texture being non-zero.
	 *
	 * Report and return false, but leave lm_atlas_texture alone — only the
	 * caller knows whether abandoning the atlas is still possible.  For a
	 * failed glTexImage2D GL leaves the texture's existing contents intact,
	 * so R_RebuildAllLightmaps keeps a stale-but-correctly-shaped atlas,
	 * which is the better of its two bad options. */
	if (LM_GetError () != GL_NO_ERROR)
	{
		Con_Printf ("Lightmap atlas: driver rejected a %dx%d texture\n",
			    LM_ATLAS_WIDTH, lm_atlas_height);
		R_ResetTextureBindings ();
		return false;
	}

	/* The bind above goes through the module now, so the shadow knows the
	 * atlas is bound -- but the bare call from R_RebuildAllLightmaps (live
	 * gl_overbright toggle) runs outside the frame's bind sequence, so
	 * forget the shadow anyway rather than trusting it across that
	 * boundary.  The next slot-0 atlas bind re-issues. */
	R_ResetTextureBindings ();

	return true;
}


/*
==================
GPU lightstyles: the layer atlases  (GitHub #439)
==================
*/
static void LM_DeleteStyleLayers (void)
{
	int	k;

	for (k = 0; k < 3; k++)
	{
		if (lm_style_layers[k])
		{
			R_DeleteTextures (1, &lm_style_layers[k]);
			lm_style_layers[k] = 0;
		}
	}
	R_ResetTextureBindings ();
}

/* Is the GPU path wanted?  Desktop clustered lighting only: its SSBO is what
 * carries LightStyles[] to the world shader, and its per-pixel dlights are
 * what lets layer 0 stay free of baked dynamic light.  The atlas has to be
 * on, because the layers share its UVs.  Every input is stable within a
 * frame, the same contract R_LightCluster_ShadesWorld keeps. */
static qboolean LM_GpuStylesWanted (void)
{
#ifdef USE_GLES
	return false;
#else
	return r_gpulightstyles.integer != 0 && lm_atlas_enabled &&
	       R_LightCluster_ShadesWorld ();
#endif
}

/* Create the three layer atlases, cleared to "no style" (alpha 255), with
 * styles 2-4 of every surface that has them at that surface's own atlas
 * rect.  Each layer is composed in client memory and uploaded whole, once:
 * one glTexSubImage2D per surface and style was some 17,000 uploads on a
 * big map, which under -gpu is that many copy regions into one texture and
 * stalled egypt's load past ten minutes with sync validation on (#340 P5b).
 * The surfaces are written in the order the per-surface uploads made, so a
 * gutter two blocks share ends up as it did.  False on any GL error, or a
 * rect outside the atlas (which glTexSubImage2D refused with an error), and
 * the caller falls back. */
static qboolean LM_BuildStyleLayers (void)
{
	static byte	blockbuf[BLOCK_WIDTH * BLOCK_HEIGHT * 4];
	const size_t	stride = (size_t)LM_ATLAS_WIDTH * 4;
	size_t		atlas_size, n;
	byte		*layer;
	int		i, j, k, map, row;
	qboolean	outside = false;
	qmodel_t	*m;

	if (!lm_atlas_texture || lm_atlas_height <= 0)
		return false;

	atlas_size = stride * lm_atlas_height;
	layer = (byte *) malloc (atlas_size);
	if (!layer)
		return false;

	while (LM_GetError () != GL_NO_ERROR)
		;
	for (k = 0; k < 3; k++)
	{
		for (n = 0; n < atlas_size; n += 4)
		{
			layer[n] = layer[n + 1] = layer[n + 2] = 0;
			layer[n + 3] = 255;
		}
		for (j = 1; j < MAX_MODELS; j++)
		{
			m = cl.model_precache[j];
			if (!m)
				break;
			if (m->name[0] == '*' || m->type != mod_brush)
				continue;
			for (i = 0; i < m->numsurfaces; i++)
			{
				const msurface_t *surf = m->surfaces + i;
				const int	smax = SURF_LMWIDTH (surf);
				const int	tmax = SURF_LMHEIGHT (surf);
				const int	w = smax + LM_GUTTER * 2, h = tmax + LM_GUTTER * 2;
				const int	page = surf->lightmaptexturenum;
				const int	x0 = (page % LM_ATLAS_COLS) * BLOCK_WIDTH + surf->light_s - LM_GUTTER;
				const int	y0 = (page / LM_ATLAS_COLS) * BLOCK_HEIGHT + surf->light_t - LM_GUTTER;

				if (surf->flags & SURF_DRAWTILED)
					continue;
				for (map = 1; map < MAXLIGHTMAPS && surf->styles[map] != 255; map++)
				{
					if (map - 1 != k)
						continue;
					if (x0 < 0 || y0 < 0 || x0 + w > LM_ATLAS_WIDTH || y0 + h > lm_atlas_height)
					{
						outside = true;
						continue;
					}
					LM_BuildRawLayer (surf, map, blockbuf + ((size_t)LM_GUTTER * w + LM_GUTTER) * 4, w * 4);
					for (row = 0; row < h; row++)
						memcpy (layer + (size_t)(y0 + row) * stride + (size_t)x0 * 4,
							blockbuf + (size_t)row * w * 4, (size_t)w * 4);
				}
			}
		}
		if (!lm_style_layers[k])
			R_GenTextures (1, &lm_style_layers[k]);
		R_BindTextureSlot (0, lm_style_layers[k]);
		R_TexSetFilter (GL_TEXTURE_2D, lm_style_layers[k], GL_LINEAR, GL_LINEAR);
		R_TexSetWrap (GL_TEXTURE_2D, lm_style_layers[k], GL_CLAMP_TO_EDGE);
		R_TexImage2D (GL_TEXTURE_2D, lm_style_layers[k], 0, GL_RGBA8,
				 LM_ATLAS_WIDTH, lm_atlas_height,
				 GL_RGBA, GL_UNSIGNED_BYTE, layer);
	}
	free (layer);
	R_ResetTextureBindings ();
	if (LM_GetError () != GL_NO_ERROR || outside)
	{
		Con_Printf ("GPU lightstyles: the driver rejected the layer atlases\n");
		return false;
	}
	return true;
}

/*
==================
Deluxemaps: direction atlas or per-page textures  (GitHub #1304 L3)
==================
*/
static void LM_DeleteDeluxemap (void)
{
	qboolean	deleted = false;

	if (lm_deluxe_texture)
	{
		R_DeleteTextures (1, &lm_deluxe_texture);
		lm_deluxe_texture = 0;
		deleted = true;
	}
	if (lm_deluxe_pages > 0)
	{
		R_DeleteTextures (lm_deluxe_pages, lm_deluxe_pages_tex);
		memset (lm_deluxe_pages_tex, 0, sizeof(lm_deluxe_pages_tex));
		lm_deluxe_pages = 0;
		deleted = true;
	}
	if (deleted)
		R_ResetTextureBindings ();
}

/* A surface's light directions, at 1x, into a block that has the LM_GUTTER
 * border around it, then the gutter: what material.inc WorldLightDir reads.
 * `dir` is the surface's first direction in its model's deluxdata, or NULL.
 *
 * One direction per luxel, as FTEQW's Surf_BuildDeluxMap makes it: the sum of
 * every style's direction weighted by that style's sample brightness, then
 * normalised, so the light that dominates a luxel decides where it comes
 * from.  Each style counts at full value -- the atlas is built once, at load,
 * and an animated style does not swing the direction as it flickers.  ericw's
 * byte is (x + 1) * 128, so 128 is zero (FTEQW subtracts 127).  ericw's frame
 * is the texture's s axis, its t axis negated and the face normal; the
 * shader's is u, v and the normal, so y changes sign here, and nowhere else.
 * A luxel no light reaches points straight out of the face, as ericw writes
 * it.  rgb is the direction as (d + 1) / 2; alpha 255 says the face has one,
 * 0 that it has none (no samples, or no deluxemap) and keeps the fixed one. */
static void LM_BuildDeluxemapBlock (const msurface_t *surf, const byte *dir, byte *block, int stride)
{
	const int	smax = SURF_LMWIDTH (surf);
	const int	tmax = SURF_LMHEIGHT (surf);
	const size_t	size = (size_t)smax * tmax;
	const byte	*lm = dir ? surf->samples : NULL;
	byte		*dest;
	int		i, j, k, map, sum[3];
	float		v[3], len;

	for (i = 0; i < tmax; i++)
	{
		dest = block + (size_t)i * stride;
		for (j = 0; j < smax; j++, dest += 4)
		{
			const size_t	n = (size_t)i * smax + j;

			if (!lm)
			{
				dest[0] = dest[1] = 128;
				dest[2] = 255;
				dest[3] = 0;
				continue;
			}
			sum[0] = sum[1] = sum[2] = 0;
			for (map = 0; map < MAXLIGHTMAPS && surf->styles[map] != 255; map++)
			{
				const byte	*s = lm + (map * size + n) * 3;
				const byte	*d = dir + (map * size + n) * 3;
				const int	w = s[0] + s[1] + s[2];

				for (k = 0; k < 3; k++)
					sum[k] += w * (d[k] - 128);
			}
			v[0] = (float) sum[0];
			v[1] = (float) -sum[1];
			v[2] = (float) sum[2];
			len = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
			if (len > 0.0f)
			{
				len = 1.0f / sqrtf (len);
				for (k = 0; k < 3; k++)
					v[k] *= len;
			}
			else
			{
				v[0] = v[1] = 0.0f;
				v[2] = 1.0f;
			}
			for (k = 0; k < 3; k++)
			{
				int	b = (int) floorf ((v[k] + 1.0f) * 127.5f + 0.5f);

				dest[k] = (byte) (b < 0 ? 0 : b > 255 ? 255 : b);
			}
			dest[3] = 255;
		}
	}
	LM_FillGutterBpp (block, stride, smax, tmax, 4);
}

/* After the lightmap atlas is stitched (or per-page lightmaps are chosen):
 * compose the direction texture(s) in client memory, every surface at its own
 * atlas or page rect, and upload whole, as LM_BuildStyleLayers does its layers
 * and for the same reason.  Nothing to build when no model of the map has a
 * deluxemap: then the world programs never read it and draw exactly as without
 * this. */
static void LM_BuildDeluxemap (void)
{
	static byte	blockbuf[BLOCK_WIDTH * BLOCK_HEIGHT * 4];
	qboolean	atlas, any = false, outside = false;
	size_t		stride, page_size, buf_size, n;
	byte		*buf;
	int		i, j, row, faces = 0;
	qmodel_t	*m;

	LM_DeleteDeluxemap ();
	for (j = 1; j < MAX_MODELS && cl.model_precache[j]; j++)
	{
		m = cl.model_precache[j];
		if (m->name[0] != '*' && m->type == mod_brush && m->deluxdata)
			any = true;
	}
	if (!any)
		return;

	atlas = (lm_atlas_texture != 0);
	if (atlas)
	{
		if (lm_atlas_height <= 0)
			return;
		stride = (size_t)LM_ATLAS_WIDTH * 4;
		page_size = 0;
		buf_size = stride * (size_t)lm_atlas_height;
	}
	else
	{
		if (lm_pages_used <= 0 || lm_pages_used > MAX_LIGHTMAPS)
			return;
		stride = (size_t)BLOCK_WIDTH * 4;
		page_size = stride * BLOCK_HEIGHT;
		buf_size = page_size * (size_t)lm_pages_used;
	}

	buf = (byte *) malloc (buf_size);
	if (!buf)
		return;
	for (n = 0; n < buf_size; n += 4)
	{
		buf[n] = buf[n + 1] = 128;
		buf[n + 2] = 255;
		buf[n + 3] = 0;
	}
	for (j = 1; j < MAX_MODELS; j++)
	{
		m = cl.model_precache[j];
		if (!m)
			break;
		if (m->name[0] == '*' || m->type != mod_brush)
			continue;
		for (i = 0; i < m->numsurfaces; i++)
		{
			const msurface_t *surf = m->surfaces + i;
			const int	smax = SURF_LMWIDTH (surf);
			const int	tmax = SURF_LMHEIGHT (surf);
			const int	w = smax + LM_GUTTER * 2, h = tmax + LM_GUTTER * 2;
			const int	page = surf->lightmaptexturenum;
			const byte	*dir;
			byte		*dst;
			int		x0, y0;

			if (surf->flags & SURF_DRAWTILED)
				continue;
			if (atlas)
			{
				x0 = (page % LM_ATLAS_COLS) * BLOCK_WIDTH + surf->light_s - LM_GUTTER;
				y0 = (page / LM_ATLAS_COLS) * BLOCK_HEIGHT + surf->light_t - LM_GUTTER;
				if (page < 0 || x0 < 0 || y0 < 0 || x0 + w > LM_ATLAS_WIDTH || y0 + h > lm_atlas_height)
				{
					outside = true;
					continue;
				}
				dst = buf;
			}
			else
			{
				x0 = surf->light_s - LM_GUTTER;
				y0 = surf->light_t - LM_GUTTER;
				if (page < 0 || page >= lm_pages_used ||
				    x0 < 0 || y0 < 0 || x0 + w > BLOCK_WIDTH || y0 + h > BLOCK_HEIGHT)
				{
					outside = true;
					continue;
				}
				dst = buf + (size_t)page * page_size;
			}
			/* deluxdata is indexed as lightdata and exactly as long
			 * (Mod_LoadDeluxemap), and the face loader kept samples
			 * inside lightdata, so dir is inside deluxdata. */
			dir = (m->deluxdata && surf->samples) ?
				m->deluxdata + (surf->samples - m->lightdata) : NULL;
			if (dir)
				faces++;
			LM_BuildDeluxemapBlock (surf, dir, blockbuf + ((size_t)LM_GUTTER * w + LM_GUTTER) * 4, w * 4);
			for (row = 0; row < h; row++)
				memcpy (dst + (size_t)(y0 + row) * stride + (size_t)x0 * 4,
					blockbuf + (size_t)row * w * 4, (size_t)w * 4);
		}
	}

	while (LM_GetError () != GL_NO_ERROR)
		;
	if (atlas)
	{
		R_GenTextures (1, &lm_deluxe_texture);
		R_BindTextureSlot (0, lm_deluxe_texture);
		R_TexSetFilter (GL_TEXTURE_2D, lm_deluxe_texture, GL_LINEAR, GL_LINEAR);
		R_TexSetWrap (GL_TEXTURE_2D, lm_deluxe_texture, GL_CLAMP_TO_EDGE);
		R_TexImage2D (GL_TEXTURE_2D, lm_deluxe_texture, 0, GL_RGBA8,
				 LM_ATLAS_WIDTH, lm_atlas_height,
				 GL_RGBA, GL_UNSIGNED_BYTE, buf);
	}
	else
	{
		R_GenTextures (lm_pages_used, lm_deluxe_pages_tex);
		lm_deluxe_pages = lm_pages_used;
		for (i = 0; i < lm_pages_used; i++)
		{
			R_BindTextureSlot (0, lm_deluxe_pages_tex[i]);
			R_TexSetFilter (GL_TEXTURE_2D, lm_deluxe_pages_tex[i], GL_LINEAR, GL_LINEAR);
			R_TexSetWrap (GL_TEXTURE_2D, lm_deluxe_pages_tex[i], GL_CLAMP_TO_EDGE);
			R_TexImage2D (GL_TEXTURE_2D, lm_deluxe_pages_tex[i], 0, GL_RGBA8,
				      BLOCK_WIDTH, BLOCK_HEIGHT,
				      GL_RGBA, GL_UNSIGNED_BYTE, buf + (size_t)i * page_size);
		}
	}
	free (buf);
	R_ResetTextureBindings ();
	if (LM_GetError () != GL_NO_ERROR || outside)
	{
		Con_Printf ("Deluxemap: the driver rejected the direction %s\n",
			    atlas ? "atlas" : "pages");
		LM_DeleteDeluxemap ();
		return;
	}
	if (atlas)
		Con_Diagf (MAP, "Deluxemap atlas: %s faces with light direction\n", Con_Count (faces));
	else
		Con_Diagf (MAP, "Deluxemap pages: %d pages, %s faces with light direction\n",
			   lm_deluxe_pages, Con_Count (faces));
}

/* A successful stitch uploads every page, including any outstanding dirty
 * rects. Only a per-page map or a failed stitch still needs subimages. */
static void LM_RebuildAtlas (void)
{
	int i;

	LM_RebuildSurfaces ();
	if (LM_StitchAtlas ())
	{
		memset (lightmap_modified, 0, sizeof(lightmap_modified));
		return;
	}
	for (i = 0; i < lm_pages_used; i++)
	{
		lightmap_modified[i] = true;
		lightmap_rectmin[i][0] = lightmap_rectmin[i][1] = 0;
		lightmap_rectmax[i][0] = BLOCK_WIDTH;
		lightmap_rectmax[i][1] = BLOCK_HEIGHT;
	}
}

/* After lightmaps[] and the atlas are built in the current mode: make the
 * layers match it.  If the GPU path cannot get its layers, fall back to the
 * CPU mode for good (until the next map), rebuilding what was just built. */
static void LM_SettleStyleLayers (void)
{
	if (!lm_gpu_styles)
	{
		LM_DeleteStyleLayers ();
		return;
	}
	if (LM_BuildStyleLayers ())
		return;

	LM_DeleteStyleLayers ();
	lm_gpu_styles = false;
	LM_RebuildAtlas ();
}

/* Once per frame, before the world draws: rebuild when the wanted mode moved
 * (a cvar, r_lightclusters), then bind the layers and tell the world programs
 * which mode their lightmap is in -- through the world frame record, which
 * every world draw copies into WorldFrag (#450 W2).  u_lmstyles.y is the CPU
 * path's shift turned into a factor: x2 at gl_overbright 0, where it shifted
 * by 7. */
void R_LightStyles_FrameSetup (void)
{
	qboolean	want, deluxe;
	int		i;

	want = LM_GpuStylesWanted () && lm_atlas_texture != 0 && !GL_LM_IsHDR ();
	if (cl.worldmodel && lm_pages_used > 0 && want != lm_gpu_styles)
	{
		lm_gpu_styles = want;
		Con_Tracef ("GPU lightstyles: %s, rebuilding lightmaps\n", want ? "on" : "off");
		R_RebuildAllLightmaps ();
	}

	if (lm_gpu_styles)
	{
		for (i = 0; i < 3; i++)
			R_BindTextureSlot (LMSTYLE_TMU + i, lm_style_layers[i]);
	}
	/* The deluxemap shares the lightmap's UVs — either the stitched atlas
	 * or the per-page fallback when gl_lmatlas is 0 (#1304 L3). */
	deluxe = r_deluxemapping.integer &&
		((lm_atlas_texture && lm_deluxe_texture) ||
		 (!lm_atlas_texture && lm_deluxe_pages > 0));
	if (deluxe)
		R_BindTextureSlot (DELUXEMAP_TMU, lm_atlas_texture ?
			lm_deluxe_texture : lm_deluxe_pages_tex[0]);
	R_SetWorldLMStyles (lm_gpu_styles ? 1.0f : 0.0f, gl_overbright.integer ? 1.0f : 2.0f,
			    deluxe ? 1.0f : 0.0f);
}

/*
==================
GL_BuildLightmaps

Builds the lightmap texture
with all the surfaces from all brush models
==================
*/
void GL_BuildLightmaps (void)
{
	int		i, j;
	qmodel_t	*m;
	qboolean	atlas_ok;

	memset (allocated, 0, sizeof(allocated));
	memset (lightmap_modified, 0, sizeof(lightmap_modified));
	memset (lightmap_polys, 0, sizeof(lightmap_polys));
	last_lightmap_allocated = 0;

	r_framecount = 1;		// no dlightcache

	if (! lightmap_textures[0])
	{
		R_GenTextures(MAX_LIGHTMAPS, lightmap_textures);
	}

	/* Resolve lightmap texture format BEFORE sizing pages or building surfaces (#1304 L5) */
	LM_SelectFormat ();
	/* Decide atlas mode BEFORE building surfaces (UVs depend on it) */
	lm_atlas_enabled = (Cvar_VariableValue("gl_lmatlas") != 0);
	/* And the lightstyle mode, which R_BuildLightMap reads (#439).
	 * HDR lightmaps combine styles on CPU so RGB9_E5 (no alpha) and unclamped
	 * HDR values work identically across GL 4.3, GLES3/WebGL2, and SDL_GPU. */
	lm_gpu_styles = LM_GpuStylesWanted () && !GL_LM_IsHDR ();

	/* Keep page 0 backed even if this map turns out to have no lit surfaces
	 * at all (everything sky or liquid).  Several draw paths compute
	 * lightmaps + surf->lightmaptexturenum * ... unconditionally, and those
	 * surfaces carry a zero page number; the static array this replaced was
	 * always valid to index, a null pointer is not. */
	if (!LM_EnsurePages (1))
		Sys_Error ("GL_BuildLightmaps: out of memory for the lightmap buffer");
	memset (lightmaps, 0, (size_t)lightmap_pages_alloced * lightmap_page_bytes);

	/* Pass 1: pack every surface into a lightmap page.  This has to finish
	 * before a single UV is baked.  The atlas is now only as tall as the
	 * pages the map actually used, and BuildSurfaceDisplayList normalises
	 * the t coordinate against that height — baking as we went, the way
	 * this used to, would normalise the early surfaces against a height
	 * that the later ones then changed.  uhexen2-vfvh. */
	for (j = 1; j < MAX_MODELS; j++)
	{
		m = cl.model_precache[j];
		if (!m)
			break;
		if (m->name[0] == '*')
			continue;

		r_pcurrentvertbase = m->vertexes;
		currentmodel = m;

		for (i = 0; i < m->numsurfaces; i++)
			GL_CreateSurfaceLightmap (m->surfaces + i);
	}

	//
	// size the atlas to the pages this map actually filled
	//
	lm_pages_used = 0;
	for (i = 0; i < MAX_LIGHTMAPS; i++)
	{
		if (!allocated[i][0])
			break;		// no more used
		lm_pages_used++;
	}
	lm_atlas_rows = (lm_pages_used + LM_ATLAS_COLS - 1) / LM_ATLAS_COLS;
	if (lm_atlas_rows < 1)
		lm_atlas_rows = 1;	/* keep the UV divisor sane on a lightmap-less map */
	lm_atlas_height = lm_atlas_rows * BLOCK_HEIGHT;

	/* The atlas is now only as tall as the map needs, so on a big enough map
	 * it can outgrow what the driver will accept.  512 pages 8 to a row of
	 * 256 is 2048x16384, which fits the 16384 a modern desktop reports but
	 * not the 8192 or 4096 of older parts, and nowhere near the 2048 WebGL2
	 * guarantees — and 2048 caps us at 64 pages, which is the entire luxel
	 * budget of the 256-page 128x128 layout this replaced.  So a WASM user
	 * on any map that filled the old engine would land here.  uhexen2-6yzs. */
	if (lm_atlas_enabled &&
	    (LM_ATLAS_WIDTH > gl_hardware_max_size || lm_atlas_height > gl_hardware_max_size))
	{
		Con_Printf ("Lightmap atlas %dx%d exceeds this driver's %d texture "
			    "limit — using per-page lightmaps\n",
			    LM_ATLAS_WIDTH, lm_atlas_height, (int)gl_hardware_max_size);
		lm_atlas_enabled = false;
	}

	/* Stitch BEFORE pass 2, not after.  Both UV bakers — BuildSurfaceDisplay-
	 * List below and R_BuildWorldVBO, which runs after us — remap into atlas
	 * space whenever lm_atlas_enabled is set, and every draw path falls back
	 * to per-page binds when lm_atlas_texture is 0.  Stitching afterwards
	 * meant a failure left those two disagreeing: surfaces carrying UVs
	 * scaled into an 8-by-N-page atlas, sampled against a single 256x256
	 * page, so each one read a small corner of its own lightmap.  The
	 * fallback rendered wrong rather than merely slower.  Stitching first
	 * costs nothing — it reads only lightmaps[], which pass 1 has already
	 * filled — and lets the failure turn the atlas off while that still
	 * means something.  uhexen2-6yzs. */
	/* The atlas can still be refused above (driver size limit); the GPU
	 * lightstyle mode needs it, so rebuild in the CPU mode before stitching
	 * the per-page or failed case.  #439. */
	if (lm_gpu_styles && !lm_atlas_enabled)
	{
		lm_gpu_styles = false;
		LM_RebuildSurfaces ();
	}
	atlas_ok = LM_StitchAtlas ();
	if (!atlas_ok && GL_LM_IsHDR ())
	{
		Con_Printf ("Lightmap atlas: driver rejected %s, falling back to RGBA8\n",
			    LM_HDR_FormatName (lm_active_fmt));
		LM_ApplyFormat (LM_HDR_FMT_RGBA8);
		memset (lightmaps, 0, (size_t)lm_pages_used * BLOCK_WIDTH * BLOCK_HEIGHT * lightmap_bytes);
		lm_gpu_styles = LM_GpuStylesWanted ();
		LM_RebuildSurfaces ();
		atlas_ok = LM_StitchAtlas ();
	}
	if (!atlas_ok && lm_gpu_styles)
	{
		lm_gpu_styles = false;
		LM_RebuildSurfaces ();
		atlas_ok = LM_StitchAtlas ();
	}
	if (atlas_ok)
	{
		LM_SettleStyleLayers ();
	}
	else
	{
		LM_DeleteStyleLayers ();
		/* Drop the texture as well as the flag: a name left non-zero is
		 * exactly what the draw-path guards read, and after a failed
		 * upload its level 0 holds either nothing or the previous map's
		 * atlas.  Deleting it is what makes the per-page path reachable. */
		lm_atlas_enabled = false;
		if (lm_atlas_texture)
		{
			R_DeleteTextures (1, &lm_atlas_texture);
			lm_atlas_texture = 0;
			R_ResetTextureBindings ();
		}
	}
	LM_BuildDeluxemap ();

	/* Pass 2: bake polygon UVs, now that the atlas decision and height are
	 * both settled.
	 *
	 * On a video restart the polys survive the context loss and must not be
	 * rebuilt — BuildSurfaceDisplayList allocates from the hunk and prepends,
	 * so a second call would leak a duplicate set and chain it onto the
	 * first.  This used to skip the pass outright, which left the UVs in
	 * whatever space they were baked in at map load while the gl_lmatlas
	 * re-read above was free to pick the other one: toggle the cvar, change
	 * resolution, and every surface samples a corner of its own lightmap
	 * until the next map load.  Rewriting the UVs in place costs nothing and
	 * allocates nothing.  uhexen2-u06s. */
	for (j = 1; j < MAX_MODELS; j++)
	{
		m = cl.model_precache[j];
		if (!m)
			break;
		if (m->name[0] == '*')
			continue;

		r_pcurrentvertbase = m->vertexes;
		currentmodel = m;

		for (i = 0; i < m->numsurfaces; i++)
		{
			if (m->surfaces[i].flags & SURF_DRAWTURB)
			{
				/* A lit liquid face already HAS its polygons --
				 * GL_SubdivideSurface built them at load, because the
				 * warp needs them cut up whether or not they are lit.
				 * What SubdividePolygon does not fill is verts[5..6]:
				 * light_s / light_t and the atlas decision are both
				 * settled only here.  So bake onto the existing chain
				 * rather than building a second one.  uhexen2-a5nn.2. */
				if (!(m->surfaces[i].flags & SURF_DRAWTILED))
					LM_RebakeSurfaceLightmapUVs (m->surfaces + i);
				continue;
			}
#ifndef QUAKE2
			if (m->surfaces[i].flags & SURF_DRAWSKY)
				continue;
#endif
			if (draw_reinit)
				LM_RebakeSurfaceLightmapUVs (m->surfaces + i);
			else
				BuildSurfaceDisplayList (m->surfaces + i);
		}
	}

	//
	// upload all lightmaps that were filled
	//
	// The atlas above already holds this data when it took: nothing samples
	// lightmap_textures[] while lm_atlas_texture is live, since every draw
	// path binds the atlas and only falls back to the per-page texture when
	// lm_atlas_texture is 0.  Uploading both duplicated the entire lightmap
	// set in VRAM, and at 256x256 pages that is 256 KB apiece — tens of MB
	// on a large map, for data nothing reads.  The fallback still has to
	// work when stitching fails, so this is skipped rather than deleted.
	// uhexen2-ez0w.
	//
	for (i = 0; i < lm_pages_used; i++)
	{
		lightmap_modified[i] = false;

		if (atlas_ok)
			continue;	/* atlas is live — per-page copy is dead weight */

		R_BindTextureSlot (0, lightmap_textures[i]);
		R_TexSetFilter(GL_TEXTURE_2D, lightmap_textures[i], GL_LINEAR, GL_LINEAR);
		R_TexImage2D (GL_TEXTURE_2D, lightmap_textures[i], 0, lightmap_internalformat, BLOCK_WIDTH,
				BLOCK_HEIGHT, lightmap_upload_format, lightmap_upload_type,
				lightmaps + i*BLOCK_WIDTH*BLOCK_HEIGHT*lightmap_bytes);
	}

	/* Always report the page count, atlas or not.  When a map dies in
	 * AllocBlock the next question is always "how close was it?", and
	 * before this there was no way to answer it from a user's console
	 * log.  uhexen2-vfvh. */
	Con_Diagf (MAP, "Lightmaps: %d/%d pages, %dx%d per page (%s)\n",
		   lm_pages_used, MAX_LIGHTMAPS, BLOCK_WIDTH, BLOCK_HEIGHT,
		   LM_HDR_FormatName (lm_active_fmt));
	Con_Diagf (MAP, "Lightmap atlas: %s, %s lightstyles\n",
		   lm_atlas_enabled && lm_atlas_texture ? va ("%dx%d", LM_ATLAS_WIDTH, lm_atlas_height) : "off",
		   lm_gpu_styles ? "GPU" : "CPU");

	if (lm_atlas_enabled && lm_pages_used > 0 && !lm_atlas_lit_texels)
		Con_Printf ("[RENDERER] WARNING: lightmap atlas contains no lit texels\n");
}


/*
===============
GL_ReportLightmapStatus

Backs `renderer_status`.  A dark world has several unrelated causes that all
look the same on screen -- the atlas never uploaded, the atlas uploaded but is
all zeroes, or a legacy lightmap format silently migrated -- and this separates
them.  Ported from alextnewman/hexenwail d2c46f078.
===============
*/
void GL_ReportLightmapStatus (void)
{
	Con_Printf ("[RENDERER] lightmaps: format=%s internal=0x%x bytes=%d "
		    "atlas=%s texture=%u pages=%d lit-texels=%lu\n",
		    LM_HDR_FormatName (lm_active_fmt),
		    (unsigned int)lightmap_internalformat, lightmap_bytes,
		    lm_atlas_enabled ? "enabled" : "per-page fallback",
		    (unsigned int)lm_atlas_texture, lm_pages_used,
		    (unsigned long)lm_atlas_lit_texels);
	/* Which lightstyle path, and when it is the CPU one, why (#439). */
	Con_Printf ("[RENDERER] lightstyles: %s%s\n",
		    lm_gpu_styles ? "gpu" : "cpu",
		    lm_gpu_styles ? "" :
#ifdef USE_GLES
		    " (ES tier: no SSBO)"
#else
		    GL_LM_IsHDR () ? " (HDR lightmap)" :
		    !r_gpulightstyles.integer ? " (r_gpulightstyles 0)" :
		    !lm_atlas_enabled ? " (no atlas)" :
		    !R_LightCluster_ShadesWorld () ? " (clustered lighting off or unavailable)" :
		    " (the layer atlases could not be built)"
#endif
		    );
}


/*
===============
R_RebuildAllLightmaps

Walk every brush surface that has a lightmap allocation and rebuild
its samples at the current gl_overbright shift.  Marks every used
lightmap page fully dirty (for the atlas-disabled per-page path) and,
if gl_lmatlas is on, re-stitches the atlas immediately via
LM_StitchAtlas so it stays in sync with the new shift.  uhexen2-f29y.
===============
*/
/* Rebuild every lightmapped surface into lightmaps[], in the current mode
 * (lm_gpu_styles).  SURF_DRAWTILED is the skip, as in
 * GL_CreateSurfaceLightmap: it used to skip DRAWSKY|DRAWTURB, which since
 * lit water (uhexen2-a5nn.2) also skipped every LIT liquid face, so a
 * gl_overbright toggle left the water lit at the old scale (#439). */
static void LM_RebuildSurfaces (void)
{
	int		i, j;
	qmodel_t	*m;

	for (j = 1; j < MAX_MODELS; j++)
	{
		m = cl.model_precache[j];
		if (!m)
			break;
		if (m->name[0] == '*')
			continue;
		if (m->type != mod_brush)
			continue;

		for (i = 0; i < m->numsurfaces; i++)
		{
			msurface_t *surf = m->surfaces + i;
			byte *base;
			if (surf->flags & SURF_DRAWTILED)
				continue;
			base = lightmaps + surf->lightmaptexturenum*lightmap_bytes*BLOCK_WIDTH*BLOCK_HEIGHT;
			base += (surf->light_t * BLOCK_WIDTH + surf->light_s) * lightmap_bytes;
			R_BuildLightMap (surf, base, BLOCK_WIDTH*lightmap_bytes);
		}
	}
}

void R_RebuildAllLightmaps (void)
{
	if (!cl.worldmodel)
		return;

	LM_RebuildAtlas ();
	LM_SettleStyleLayers ();
}


/*
===============
R_OverbrightChanged

Cvar callback for gl_overbright.  Rebuilds all lightmaps so they
match the new shift on the next frame.  uhexen2-f29y.
===============
*/
void R_OverbrightChanged (cvar_t *var)
{
	(void)var;
	R_RebuildAllLightmaps ();
}

/*
===============
R_LightmapFormatChanged

Cvar callback for r_lightmap_format (#1304 L5).  Re-resolves the active
lightmap format (RGBA8 / RGB9_E5 / RGBA16F), grows the CPU backing buffer if
switching from 4 to 8 bytes/texel, and re-uploads the atlas or per-page
textures with the new GPU internal format.
===============
*/
void R_LightmapFormatChanged (cvar_t *var)
{
	int	old_fmt = lm_active_fmt;
	int	i;

	(void)var;
	if (!cl.worldmodel || lm_pages_used <= 0)
		return;

	LM_SelectFormat ();
	if (lm_active_fmt == old_fmt)
		return;

	if (!LM_EnsurePages ((unsigned int)lm_pages_used))
	{
		Con_Printf ("r_lightmap_format: out of memory for %s lightmaps, keeping %s\n",
			    LM_HDR_FormatName (lm_active_fmt), LM_HDR_FormatName (old_fmt));
		LM_ApplyFormat (old_fmt);
		return;
	}
	memset (lightmaps, 0, (size_t)lm_pages_used * BLOCK_WIDTH * BLOCK_HEIGHT * lightmap_bytes);

	lm_gpu_styles = LM_GpuStylesWanted () && lm_atlas_enabled && !GL_LM_IsHDR ();
	if (lm_atlas_enabled)
	{
		LM_RebuildSurfaces ();
		if (LM_StitchAtlas ())
		{
			memset (lightmap_modified, 0, sizeof(lightmap_modified));
		}
		else
		{
			Con_Printf ("r_lightmap_format: driver rejected %s, keeping %s\n",
				    LM_HDR_FormatName (lm_active_fmt), LM_HDR_FormatName (old_fmt));
			LM_ApplyFormat (old_fmt);
			memset (lightmaps, 0, (size_t)lm_pages_used * BLOCK_WIDTH * BLOCK_HEIGHT * lightmap_bytes);
			lm_gpu_styles = LM_GpuStylesWanted () && lm_atlas_enabled && !GL_LM_IsHDR ();
			LM_RebuildAtlas ();
		}
	}
	else
	{
		LM_RebuildSurfaces ();
		for (i = 0; i < lm_pages_used; i++)
		{
			lightmap_modified[i] = false;
			R_BindTextureSlot (0, lightmap_textures[i]);
			R_TexSetFilter (GL_TEXTURE_2D, lightmap_textures[i], GL_LINEAR, GL_LINEAR);
			R_TexImage2D (GL_TEXTURE_2D, lightmap_textures[i], 0, lightmap_internalformat,
				      BLOCK_WIDTH, BLOCK_HEIGHT, lightmap_upload_format, lightmap_upload_type,
				      lightmaps + (size_t)i * BLOCK_WIDTH * BLOCK_HEIGHT * lightmap_bytes);
		}
		R_ResetTextureBindings ();
	}
	LM_SettleStyleLayers ();
}

