/* r_main.c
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
#include "r_local.h"
#include "d_local.h"
#include "bsp_liquid.h"
#include "r_dlightvis.h"
#include "r_dlightmark.h"
#include "r_showfields.inc"

//#define	PASSAGES

static vec3_t	viewlightvec;
static alight_t	r_viewlighting = {128, 192, viewlightvec};

ASM_LINKAGE_BEGIN
#if id386
void		*colormap;
#endif
ASM_LINKAGE_END

float		r_time1;
float		r_lasttime1 = 0;

int		r_numallocatededges;

#if 0
qboolean	r_drawpolys;
qboolean	r_drawculledpolys;
qboolean	r_worldpolysbacktofront;
#endif
qboolean	r_recursiveaffinetriangles = true;

int		r_pixbytes = 1;
float		r_aliasuvscale = 1.0;
int		r_outofsurfaces;
int		r_outofedges;

byte		*mainTransTable;
byte		*transTable;	/* the particle table */
byte		*playerTranslation;
const int	color_offsets[MAX_PLAYER_CLASS] =
{
		2 * 14 * 256,
		0,
		1 * 14 * 256,
		2 * 14 * 256,
		2 * 14 * 256
#if defined(H2W)
		,
		2 * 14 * 256
#endif
};

qboolean	r_dowarp, r_dowarpold, r_viewchanged;

int		numbtofpolys;
btofpoly_t	*pbtofpolys;
mvertex_t	*r_pcurrentvertbase;

int		c_surf;
int		r_maxsurfsseen, r_maxedgesseen, r_cnumsurfs;
qboolean	r_surfsonstack;
int		r_clipflags;

byte		*r_warpbuffer;

static byte	*r_stack_start;

qboolean	r_fov_greater_than_90;

entity_t	r_worldentity;

//
// view origin
//
vec3_t		vup, base_vup;
vec3_t		vpn, base_vpn;
vec3_t		vright, base_vright;
vec3_t		r_origin;

//
// screen size info
//
refdef_t	r_refdef;
float		xcenter, ycenter;
float		xscale, yscale;
float		xscaleinv, yscaleinv;
float		xscaleshrink, yscaleshrink;
float		aliasxscale, aliasyscale, aliasxcenter, aliasycenter;

int		screenwidth;

float		pixelAspect;
float		screenAspect;
float		verticalFieldOfView;
float		xOrigin, yOrigin;

mplane_t	screenedge[4];

//
// refresh flags
//
int		r_framecount = 1;	// so frame counts initialized to 0 don't match
int		r_visframecount;
int		d_spanpixcount;
int		r_polycount;
int		r_drawnpolycount;
int		r_wholepolycount;

int		*pfrustum_indexes[4];
int		r_frustum_indexes[4*6];

mleaf_t		*r_viewleaf, *r_oldviewleaf;

texture_t	*r_notexture_mip;

float		r_aliastransition, r_resfudge;

int		d_lightstylevalue[256];	// 8.8 fraction of base light value

float		dp_time1, dp_time2, db_time1, db_time2, rw_time1, rw_time2;
float		se_time1, se_time2, de_time1, de_time2, dv_time1, dv_time2;

static edge_t	*SaveEdges;
static surf_t	*SaveSurfaces;
static int	SaveEdgesCount, SaveSurfacesCount, SaveEdgesSize, SaveSurfacesSize;
static qboolean	AllowTranslucency;

cvar_t	r_draworder = {"r_draworder", "0", CVAR_NONE};
cvar_t	r_oldskyleaf = {"r_oldskyleaf", "0", CVAR_NONE};
#ifdef WEBSOFT
cvar_t	r_farclip = {"r_farclip", "4096", CVAR_ARCHIVE};
cvar_t	r_lightmap = {"r_lightmap", "0", CVAR_NONE};
static cvar_t	r_alphasort = {"r_alphasort", "1", CVAR_ARCHIVE};
cvar_t	r_fx_alpha = {"r_fx_alpha", "-1", CVAR_ARCHIVE};
cvar_t	gl_spritealpha = {"gl_spritealpha", "-1", CVAR_ARCHIVE};
#endif
static cvar_t	r_novis = {"r_novis", "0", CVAR_ARCHIVE};
cvar_t	r_speeds = {"r_speeds", "0", CVAR_NONE};
cvar_t	r_timegraph = {"r_timegraph", "0", CVAR_NONE};
cvar_t	r_graphheight = {"r_graphheight", "10", CVAR_NONE};
cvar_t	r_clearcolor = {"r_clearcolor", "0", CVAR_ARCHIVE};	/* archived as in gl_rmain.c: #104 */
cvar_t	r_waterwarp = {"r_waterwarp", "1", CVAR_ARCHIVE};
cvar_t	r_fullbright = {"r_fullbright", "0", CVAR_NONE};
cvar_t	r_drawentities = {"r_drawentities", "1", CVAR_NONE};
static cvar_t	r_entdist = {"r_entdist", "0", CVAR_ARCHIVE};
static cvar_t	r_alias_minlight = {"r_alias_minlight", "24", CVAR_ARCHIVE};
cvar_t	r_lerp_model_light = {"r_lerp_model_light", "0", CVAR_ARCHIVE};
#ifdef WEBSOFT
cvar_t	r_model_alpha = {"r_model_alpha", "-1", CVAR_ARCHIVE};
#endif
cvar_t	r_drawworld = {"r_drawworld", "1", CVAR_NONE};
cvar_t	r_drawviewmodel = {"r_drawviewmodel", "1", CVAR_NONE};
cvar_t	r_viewmodel_fov = {"r_viewmodel_fov", "0", CVAR_ARCHIVE};
#include "r_menupanel.inc"
cvar_t	r_aliasstats = {"r_polymodelstats", "0", CVAR_NONE};
cvar_t	r_dspeeds = {"r_dspeeds", "0", CVAR_NONE};
cvar_t	r_drawflat = {"r_drawflat", "0", CVAR_NONE};
cvar_t	r_ambient = {"r_ambient", "0", CVAR_NONE};
cvar_t	r_reportsurfout = {"r_reportsurfout", "0", CVAR_NONE};
cvar_t	r_maxsurfs = {"r_maxsurfs", "0", CVAR_NONE};
cvar_t	r_numsurfs = {"r_numsurfs", "0", CVAR_NONE};
cvar_t	r_reportedgeout = {"r_reportedgeout", "0", CVAR_NONE};
cvar_t	r_maxedges = {"r_maxedges", "0", CVAR_NONE};
cvar_t	r_numedges = {"r_numedges", "0", CVAR_NONE};
cvar_t	r_aliastransbase = {"r_aliastransbase", "200", CVAR_NONE};
cvar_t	r_aliastransadj = {"r_aliastransadj", "100", CVAR_NONE};
cvar_t	r_aliasmip = {"r_aliasmip", "80", CVAR_NONE};
cvar_t	r_wholeframe = {"r_wholeframe", "1", CVAR_ARCHIVE};
cvar_t	r_transwater = {"r_transwater", "1", CVAR_ARCHIVE};
#ifdef WEBSOFT
cvar_t	r_brush_alpha = {"r_brush_alpha", "-1", CVAR_ARCHIVE};
/* Same names and defaults as GL (gl_rmain.c), shared through bsp_liquid.h. */
cvar_t	r_lavaalpha = {"r_lavaalpha", "0", CVAR_ARCHIVE};
cvar_t	r_slimealpha = {"r_slimealpha", "0", CVAR_ARCHIVE};
cvar_t	r_telealpha = {"r_telealpha", "0", CVAR_ARCHIVE};
cvar_t	r_turbalpha = {"r_turbalpha", "1", CVAR_ARCHIVE};
#endif
cvar_t	r_external_textures = {"r_external_textures", "1", CVAR_ARCHIVE};	/* HD replacement textures; uhexen2-dbnh, renamed uhexen2-yz1b */
cvar_t	r_texture_external  = {"r_texture_external", "1", CVAR_NONE};		/* deprecated; uhexen2-yz1b */

/* uhexen2-yz1b: r_texture_external was a DEAD cvar defaulting to 0 -- it gated
 * only the Quake II .wal loader, which h2config.h #undefs -- and it was
 * CVAR_ARCHIVE, so every config.cfg written before 4b47643cf (2026-08-23)
 * saved a meaningless "0".  That commit raised the default to 1 and gave the
 * cvar teeth in the same change, turning all those stale zeroes into a silent
 * "disable every replacement texture in this gamedir".
 *
 * Renaming is the only remedy that is not a heuristic: an archived value cannot
 * be told apart from a deliberate one, so the new name simply does not inherit
 * it.  The old name stays registered so an old config does not spew "Unknown
 * command", but it is CVAR_NONE -- never written back -- so the stale line
 * disappears from config.cfg the first time it is rewritten, and it gates
 * nothing.  The callback is the point: it says the old setting was dropped. */
static void R_TextureExternal_Deprecated (cvar_t *var)
{
	Con_Printf ("r_texture_external is deprecated and no longer does anything.\n");
	Con_Printf ("  Use r_external_textures (currently %d) instead.\n",
		    r_external_textures.integer);
	if (!var->integer)
		Con_Printf ("  Your old value of 0 was IGNORED; replacement textures stay on.\n");
}

cvar_t	r_dynamic = {"r_dynamic", "1", CVAR_ARCHIVE};	/* archived as in gl_rmain.c: #104 */

//void CreatePassages (void);
//void SetVisibilityByPassages (void);

//=============================================================================


/*
==================
R_InitTextures
==================
*/
void	R_InitTextures (void)
{
	int		x, y, m;
	byte	*dest;

// create a simple checkerboard texture for the default
	r_notexture_mip = (texture_t *) Hunk_AllocName (sizeof(texture_t) + 16*16+8*8+4*4+2*2, "notexture");

	r_notexture_mip->width = r_notexture_mip->height = 16;
	r_notexture_mip->offsets[0] = sizeof(texture_t);
	r_notexture_mip->offsets[1] = r_notexture_mip->offsets[0] + 16*16;
	r_notexture_mip->offsets[2] = r_notexture_mip->offsets[1] + 8*8;
	r_notexture_mip->offsets[3] = r_notexture_mip->offsets[2] + 4*4;

	for (m = 0; m < 4; m++)
	{
		dest = (byte *)r_notexture_mip + r_notexture_mip->offsets[m];
		for (y = 0; y < (16>>m); y++)
		{
			for (x = 0; x < (16>>m); x++)
			{
				if ( (y < (8>>m)) ^ (x < (8>>m)) )
					*dest++ = 0;
				else
					*dest++ = 0xff;
			}
		}
	}
}


/*
================
R_InitTurb
================
*/
static void R_InitTurb (void)
{
	int		i;

	for (i = 0 ; i < (SIN_BUFFER_SIZE) ; i++)
	{
		intsintable[i]	= AMP2 + sin(i * 3.14159 * 2 / CYCLE) * AMP2;
							// AMP2, not 20
	}
}

/*
===============
R_Init
===============
*/
void R_Init (void)
{
	int		dummy;

// get stack position so we can guess if we are going to overflow
	r_stack_start = (byte *)&dummy;

	R_InitTurb ();

	Cmd_AddCommand ("timerefresh", R_TimeRefresh_f);
	Cmd_AddCommand ("pointfile", R_ReadPointFile_f);
	R_DlightVis_Init ();	/* GitHub #97 */

	Cvar_RegisterVariable (&r_draworder);
	Cvar_RegisterVariable (&r_oldskyleaf);
	Cvar_RegisterVariable (&r_novis);
	Cvar_RegisterVariable (&r_speeds);
	Cvar_RegisterVariable (&r_showfields);
	Cvar_RegisterVariable (&r_showfields_align);
	Cvar_RegisterVariable (&r_timegraph);
	Cvar_RegisterVariable (&r_graphheight);
	Cvar_RegisterVariable (&r_drawflat);
	Cvar_RegisterVariable (&r_ambient);
	Cvar_RegisterVariable (&r_clearcolor);
	Cvar_RegisterVariable (&r_waterwarp);
#ifdef WEBSOFT
	Cvar_RegisterVariable (&r_farclip);
	Cvar_RegisterVariable (&r_lightmap);
	Cvar_RegisterVariable (&r_alphasort);
	Cvar_RegisterVariable (&r_fx_alpha);
	Cvar_RegisterVariable (&gl_spritealpha);
	Cvar_RegisterVariable (&r_fastsky);
	Cvar_RegisterVariable (&r_skyalpha);
	Cvar_RegisterVariable (&r_skyspeed_back);
	Cvar_RegisterVariable (&r_skyspeed_front);
#endif
	Cvar_RegisterVariable (&r_fullbright);
	Cvar_RegisterVariable (&r_drawentities);
	Cvar_RegisterVariable (&r_entdist);
	Cvar_RegisterVariable (&r_alias_minlight);
	Cvar_RegisterVariable (&r_lerp_model_light);
#ifdef WEBSOFT
	Cvar_RegisterVariable (&r_model_alpha);
#endif
	Cvar_RegisterVariable (&r_drawworld);
	Cvar_RegisterVariable (&r_drawviewmodel);
	Cvar_RegisterVariable (&r_viewmodel_fov);
	Cvar_RegisterVariable (&r_menupanel_dist);
	Cvar_RegisterVariable (&r_menupanel_lift);
	Cvar_RegisterVariable (&r_aliasstats);
	Cvar_RegisterVariable (&r_dspeeds);
	Cvar_RegisterVariable (&r_reportsurfout);
	Cvar_RegisterVariable (&r_maxsurfs);
	Cvar_RegisterVariable (&r_numsurfs);
	Cvar_RegisterVariable (&r_reportedgeout);
	Cvar_RegisterVariable (&r_maxedges);
	Cvar_RegisterVariable (&r_numedges);
	Cvar_RegisterVariable (&r_aliastransbase);
	Cvar_RegisterVariable (&r_aliastransadj);
	Cvar_RegisterVariable (&r_aliasmip);
	Cvar_RegisterVariable (&r_wholeframe);
	Cvar_RegisterVariable (&r_transwater);
#ifdef WEBSOFT
	Cvar_RegisterVariable (&r_brush_alpha);
	Cvar_RegisterVariable (&r_lavaalpha);
	Cvar_RegisterVariable (&r_slimealpha);
	Cvar_RegisterVariable (&r_telealpha);
	Cvar_RegisterVariable (&r_turbalpha);
#endif
	Cvar_RegisterVariable (&r_external_textures);
	Cvar_RegisterVariable (&r_texture_external);	/* deprecated; uhexen2-yz1b */
	Cvar_SetCallback (&r_texture_external, R_TextureExternal_Deprecated);
	Cvar_RegisterVariable (&r_dynamic);
	Cvar_RegisterVariable (&r_lerplightstyles);
	Cvar_RegisterVariable (&r_flatlightstyles);

	Cvar_SetValueQuick (&r_maxedges, (float)NUMSTACKEDGES);
	Cvar_SetValueQuick (&r_maxsurfs, (float)NUMSTACKSURFACES);

	view_clipplanes[0].leftedge = true;
	view_clipplanes[1].rightedge = true;
	view_clipplanes[1].leftedge = view_clipplanes[2].leftedge = view_clipplanes[3].leftedge = false;
	view_clipplanes[0].rightedge = view_clipplanes[2].rightedge = view_clipplanes[3].rightedge = false;

	r_refdef.xOrigin = XCENTERING;
	r_refdef.yOrigin = YCENTERING;

	transTable = (byte *)FS_LoadHunkFile ("gfx/tinttab.lmp", NULL);
	if (!transTable)
		Sys_Error ("Couldn't load gfx/tinttab.lmp");
	if (fs_filesize != 65536)
		Sys_Error ("Unexpected file size (%ld) for %s\n", fs_filesize, "gfx/tinttab.lmp");

	mainTransTable = (byte *)FS_LoadHunkFile ("gfx/tinttab2.lmp", NULL);
	if (!mainTransTable)
		Sys_Error ("Couldn't load gfx/tinttab2.lmp");
	if (fs_filesize != 65536)
		Sys_Error ("Unexpected file size (%ld) for %s\n", fs_filesize, "gfx/tinttab2.lmp");

	playerTranslation = (byte *)FS_LoadHunkFile ("gfx/player.lmp", NULL);
	if (!playerTranslation)
		Sys_Error ("Couldn't load gfx/player.lmp");

	R_InitParticles ();

	D_Init ();

#if id386
	Sys_MakeCodeWriteable ((long)R_EdgeCodeStart, (long)R_EdgeCodeEnd - (long)R_EdgeCodeStart);
	Sys_MakeCodeWriteable ((long)R_EdgeCodeStartT, (long)R_EdgeCodeEndT - (long)R_EdgeCodeStartT);

	D_Patch();
	R_TranPatch1();
	R_TranPatch2();
	R_TranPatch6();

	Sys_MakeCodeWriteable ((int)D_Draw16StartT, (int)D_Draw16EndT - (int)D_Draw16StartT);
	R_TranPatch3();

	Sys_MakeCodeWriteable ((int)D_SpriteSpansStartT, (int)D_SpriteSpansEndT - (int)D_SpriteSpansStartT);
	R_TranPatch4();

	Sys_MakeCodeWriteable ((int)D_SpriteSpansStartT2, (int)D_SpriteSpansEndT2 - (int)D_SpriteSpansStartT2);
	R_TranPatch5();

	Sys_MakeCodeWriteable ((int)D_DrawTurbulent8TSpan, (int)D_DrawTurbulent8TSpanEnd - (int)D_DrawTurbulent8TSpan);
	R_TranPatch7();
#endif
}


/*
===============
R_NewMap
===============
*/
void R_NewMap (void)
{
	memset (&r_worldentity, 0, sizeof(r_worldentity));
	r_worldentity.model = cl.worldmodel;

	R_InitEfrags ();
	r_viewleaf = NULL;
#ifdef WEBSOFT
	/* Match GL's longer draw distance for large mod maps. */
	Cvar_SetValue ("r_farclip", sv_protocol >= PROTOCOL_UH2_114 ? 16384 : 8192);
#endif
	/* Roll back any misc_modelpimp mutations from the previous map before
	 * clearing the per-entity overrides (matches gl_rmisc.c:R_NewMap). */
	Mod_RestoreAliasModelDefaults ();
	R_ClearPimpOverrides ();
	R_ClearParticles ();

	r_cnumsurfs = r_maxsurfs.integer;

	if (r_cnumsurfs <= MINSURFACES)
		r_cnumsurfs = MINSURFACES;

	if (r_cnumsurfs > NUMSTACKSURFACES)
	{
		surfaces = (surf_t *) Hunk_AllocName (r_cnumsurfs * sizeof(surf_t), "surfaces");
		surface_p = surfaces;
		surf_max = &surfaces[r_cnumsurfs];
		r_surfsonstack = false;
	// surface 0 doesn't really exist; it's just a dummy because index 0
	// is used to indicate no edge attached to surface
		surfaces--;
#if id386
		R_SurfacePatch ();
#endif
	}
	else
	{
		r_surfsonstack = true;
	}

	SaveSurfacesSize = r_cnumsurfs * sizeof(surf_t);
	SaveSurfaces = (surf_t *) Hunk_AllocName (SaveSurfacesSize, "surfback");

	r_maxedgesseen = 0;
	r_maxsurfsseen = 0;

	r_numallocatededges = r_maxedges.integer;

	if (r_numallocatededges < MINEDGES)
		r_numallocatededges = MINEDGES;

	if (r_numallocatededges <= NUMSTACKEDGES)
	{
		auxedges = NULL;
	}
	else
	{
		auxedges = (edge_t *) Hunk_AllocName (r_numallocatededges * sizeof(edge_t), "edges");
	}

	SaveEdgesSize = r_numallocatededges * sizeof(edge_t);
	SaveEdges = (edge_t *) Hunk_AllocName (SaveEdgesSize, "edgeback");

	r_dowarpold = false;
	r_viewchanged = false;

#ifdef PASSAGES
	CreatePassages ();
#endif

	R_DlightVis_NewMap ();	/* GitHub #97 */
	R_DlightMark_NewMap ();	/* GitHub #496 */
}


/*
===============
R_SetVrect
===============
*/
void R_SetVrect (vrect_t *pvrectin, vrect_t *pvrect, int lineadj)
{
	float		size;
	int		h;

	size = scr_viewsize.integer > 100 ? 100.0 : scr_viewsize.integer;
	if (cl.intermission)
	{
		size = 100.0;	// intermission is always full screen
		lineadj = 0;
	}
	size /= 100.0;

	h = pvrectin->height - lineadj;
	pvrect->width = pvrectin->width * size;
	if (pvrect->width < 96)
	{
		size = 96.0 / pvrectin->width;
		pvrect->width = 96;	// min for icons
	}
	pvrect->width &= ~7;
	pvrect->height = pvrectin->height * size;
	if (pvrect->height > pvrectin->height - lineadj)
		pvrect->height = pvrectin->height - lineadj;

	pvrect->height &= ~1;

	pvrect->x = (pvrectin->width - pvrect->width)/2;
	pvrect->y = (h - pvrect->height)/2;
}


/*
===============
R_ViewChanged

Called every time the vid structure or r_refdef changes.
Guaranteed to be called before the first refresh
===============
*/
#if defined(PLATFORM_DOS) || defined(SVGAQUAKE)
#define NOT_VGA_MODE (vid.aspect <= 1.10f)	/* no Hor+ for weirdass VGA modes */
#elif defined(PLATFORM_AMIGAOS3)
#define NOT_VGA_MODE (!vid.noadapt)	/* no Hor+ for Amiga native chipset modes */
#else
#define NOT_VGA_MODE true
#endif
#define FOV_ADAPTING (scr_fov_adapt.integer && NOT_VGA_MODE)
void R_ViewChanged (float aspect)
{
	int		i;
	float	res_scale;

	r_viewchanged = true;

	r_refdef.horizontalFieldOfView = 2.0 * tan (r_refdef.fov_x/360*M_PI);
	r_refdef.fvrectx = (float)r_refdef.vrect.x;
	r_refdef.fvrectx_adj = (float)r_refdef.vrect.x - 0.5;
	r_refdef.vrect_x_adj_shift20 = (r_refdef.vrect.x<<20) + (1<<19) - 1;
	r_refdef.fvrecty = (float)r_refdef.vrect.y;
	r_refdef.fvrecty_adj = (float)r_refdef.vrect.y - 0.5;
	r_refdef.vrectright = r_refdef.vrect.x + r_refdef.vrect.width;
	r_refdef.vrectright_adj_shift20 = (r_refdef.vrectright<<20) + (1<<19) - 1;
	r_refdef.fvrectright = (float)r_refdef.vrectright;
	r_refdef.fvrectright_adj = (float)r_refdef.vrectright - 0.5;
	r_refdef.vrectrightedge = (float)r_refdef.vrectright - 0.99;
	r_refdef.vrectbottom = r_refdef.vrect.y + r_refdef.vrect.height;
	r_refdef.fvrectbottom = (float)r_refdef.vrectbottom;
	r_refdef.fvrectbottom_adj = (float)r_refdef.vrectbottom - 0.5;

	r_refdef.aliasvrect.x = (int)(r_refdef.vrect.x * r_aliasuvscale);
	r_refdef.aliasvrect.y = (int)(r_refdef.vrect.y * r_aliasuvscale);
	r_refdef.aliasvrect.width = (int)(r_refdef.vrect.width * r_aliasuvscale);
	r_refdef.aliasvrect.height = (int)(r_refdef.vrect.height * r_aliasuvscale);
	r_refdef.aliasvrectright = r_refdef.aliasvrect.x + r_refdef.aliasvrect.width;
	r_refdef.aliasvrectbottom = r_refdef.aliasvrect.y + r_refdef.aliasvrect.height;

	xOrigin = r_refdef.xOrigin;
	yOrigin = r_refdef.yOrigin;

	// 320*200 1.0 pixelAspect = 1.6 screenAspect
	// 320*240 1.0 pixelAspect = 1.3333 screenAspect
	// proper 320*200 pixelAspect = 0.8333333
	if (FOV_ADAPTING)
	{
		pixelAspect = 1;
		verticalFieldOfView = 2.0 * tan (r_refdef.fov_y/360*M_PI);
	}
	else
	{
		pixelAspect = aspect;
		screenAspect = r_refdef.vrect.width*pixelAspect / r_refdef.vrect.height;
		verticalFieldOfView = r_refdef.horizontalFieldOfView / screenAspect;
	}

// values for perspective projection
// if math were exact, the values would range from 0.5 to to range+0.5
// hopefully they wll be in the 0.000001 to range+.999999 and truncate
// the polygon rasterization will never render in the first row or column
// but will definately render in the [range] row and column, so adjust the
// buffer origin to get an exact edge to edge fill
	xcenter = ((float)r_refdef.vrect.width * XCENTERING) + r_refdef.vrect.x - 0.5;
	aliasxcenter = xcenter * r_aliasuvscale;
	ycenter = ((float)r_refdef.vrect.height * YCENTERING) + r_refdef.vrect.y - 0.5;
	aliasycenter = ycenter * r_aliasuvscale;

	xscale = r_refdef.vrect.width / r_refdef.horizontalFieldOfView;
	aliasxscale = xscale * r_aliasuvscale;
	xscaleinv = 1.0 / xscale;
	yscale = (FOV_ADAPTING) ? r_refdef.vrect.height / verticalFieldOfView :
		 xscale * pixelAspect;
	aliasyscale = yscale * r_aliasuvscale;
	yscaleinv = 1.0 / yscale;
	xscaleshrink = (r_refdef.vrect.width-6)/r_refdef.horizontalFieldOfView;
	yscaleshrink = xscaleshrink*pixelAspect;

// left side clip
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

	res_scale = sqrt((double)(r_refdef.vrect.width * r_refdef.vrect.height) / (320.0 * 152.0))
				* (2.0 / r_refdef.horizontalFieldOfView);

	r_aliastransition = r_aliastransbase.value * res_scale;
	r_resfudge = r_aliastransadj.value * res_scale;

	if (scr_fov.integer <= 90.0)
		r_fov_greater_than_90 = false;
	else
		r_fov_greater_than_90 = true;

// TODO: collect 386-specific code in one place
#if	id386
	if (r_pixbytes == 1)
	{
		Sys_MakeCodeWriteable ((long)R_Surf8Start, (long)R_Surf8End - (long)R_Surf8Start);
		colormap = vid.colormap;
		R_Surf8Patch ();
	}
	else
	{
		Sys_MakeCodeWriteable ((long)R_Surf16Start, (long)R_Surf16End - (long)R_Surf16Start);
		colormap = vid.colormap16;
		R_Surf16Patch ();
	}
#endif	/* id386 */

	D_ViewChanged ();
}
#undef NOT_VGA_MODE
#undef FOV_ADAPTING


#include "r_markleaves.inc"


typedef struct
{
	int count;
	int slots[MAX_DLIGHTS];
} aliaslights_t;

static void R_PrepareAlias (aliaslights_t *lights)
{
	int			j;
	int			lnum;
// FIXME: remove and do real lighting
	float		lightvec[3] = {-1, 0, 0};
	alight_t	lighting = {0, 0, lightvec};
	vec3_t		dist;
	float		add;
	vec3_t		adjust_origin;

	VectorCopy (currententity->origin, r_entorigin);
	VectorSubtract (r_origin, r_entorigin, modelorg);

	// Both alias passes come here; keep the chase camera's player visible.
	if (r_entdist.value > 0 && currententity != &cl_entities[cl.viewentity] &&
	    DotProduct (modelorg, modelorg) > r_entdist.value * r_entdist.value)
		return;

	/* Test range at the interpolated position, but draw the panel at
	 * the pinned position. Only the translation changes; the mod's
	 * angles and any face-view calculation still use the real entity. */
	if (R_MenuPanelOrigin (currententity, r_entorigin))
	{
		VectorSubtract (r_origin, r_entorigin, modelorg);
		R_AliasDrawModel (&lighting, true);
		return;
	}

	// see if the bounding box lets us trivially reject, also sets
	// trivial accept status
	if (!R_AliasCheckBBox ())
		return;

	if (!r_fullbright.integer)
	{
		VectorCopy(currententity->origin, adjust_origin);
		adjust_origin[2] += (currententity->model->mins[2] + currententity->model->maxs[2]) / 2;
		j = R_LightPoint (adjust_origin);

		lighting.ambientlight = j;
		lighting.shadelight = j;

		if (r_dynamic.integer)
		{
			/* Both alias passes share one snapshot, built only if a
			 * visible model actually needs dynamic lighting. */
			if (lights->count < 0)
			{
				lights->count = 0;
				for (lnum = 0; lnum < MAX_DLIGHTS; lnum++)
					if (cl_dlights[lnum].die >= cl.time && cl_dlights[lnum].radius)
						lights->slots[lights->count++] = lnum;
			}
			for (j = 0; j < lights->count; j++)
			{
				lnum = lights->slots[j];
				VectorSubtract (currententity->origin, cl_dlights[lnum].origin, dist);

				if (cl_dlights[lnum].radius > 0)
				{
					add = cl_dlights[lnum].radius - VectorLengthFast(dist);

					if (add > 0 && !(r_dlight_occlusion.integer >= 1 &&
					    !R_DlightVis_Entity (lnum, currententity)))
						lighting.ambientlight += add;
				}
				else
				{
					add = VectorLengthFast(dist) + cl_dlights[lnum].radius;

					if (add < 0 && !(r_dlight_occlusion.integer >= 1 &&
					    !R_DlightVis_Entity (lnum, currententity)))
						lighting.ambientlight += add;
				}
			}
		}

		/* GL's floor is an RGB sum. Only lift a still-dark sample after
		 * dynamic lights, rounding up to a whole monochrome light level.
		 * Bound it before converting to int, even for huge cvar values.
		 * R_AliasSetupLighting ignores this sample for pulses and styles. */
		if (r_alias_minlight.value > 0 && lighting.ambientlight * 3.0f < r_alias_minlight.value)
		{
			int minlight = (int)ceilf (q_min (r_alias_minlight.value, 3.0f * 128) / 3.0f);
			lighting.ambientlight = minlight;
			if (lighting.shadelight < minlight)
				lighting.shadelight = minlight;
		}

	// clamp lighting so it doesn't overbright as much
		if (lighting.ambientlight > 128)
			lighting.ambientlight = 128;
		if (lighting.ambientlight < 0)
			lighting.ambientlight = 0;
		if (lighting.ambientlight + lighting.shadelight > 192)
			lighting.shadelight = 192 - lighting.ambientlight;
	}

	R_AliasDrawModel (&lighting, false);
}


#include "r_alphasort.inc"

/*
=============
R_DrawEntitiesOnList
=============
*/
static void R_DrawEntitiesOnList (void)
{
	static sortedent_t	deferred[MAX_VISEDICTS];
	int			count = 0;
	int			i;
	aliaslights_t lights;

	if (!r_drawentities.integer)
		return;

	lights.count = -1;
	for (i = 0; i < cl_numvisedicts; i++)
	{
		currententity = cl_visedicts[i];

		if (currententity == &cl_entities[cl.viewentity] && !chase_active.integer)
			continue;	// don't draw the player in first person

		switch (currententity->model->type)
		{
		case mod_sprite:
#ifdef WEBSOFT
		{
			int coverage = R_SpriteCoverage (R_SpriteAlpha (currententity));
			if (!coverage)
				continue;
			/* Even a solid sprite needs the opaque models' depths
			 * before it can fade against them. */
			if (coverage < 16 || R_SoftSpritesEnabled (r_softparticles.integer, r_softparticles_scale.value))
				break;
		}
#else
			if ((currententity->model->flags & EF_TRANSPARENT) ||
				(currententity->drawflags & DRF_TRANSLUCENT))
				break;
#endif
			VectorCopy (currententity->origin, r_entorigin);
			VectorSubtract (r_origin, r_entorigin, modelorg);
			R_DrawSprite ();
			continue;

		case mod_alias:
#ifdef WEBSOFT
		{
			int coverage = R_AliasCoverage (currententity);
			if (!coverage)
				continue;
			if (coverage < 16)
				break;
		}
#else
			if ((currententity->model->flags & (EF_TRANSPARENT|EF_HOLEY|EF_SPECIAL_TRANS)) ||
				(currententity->drawflags & DRF_TRANSLUCENT))
				break;
#endif
			R_PrepareAlias (&lights);
			continue;

		default:
			continue;
		}

		// Keep the client list intact and defer only translucent draws.
		deferred[count++].ent = currententity;
	}

#ifdef WEBSOFT
	if (r_alphasort.integer && !map_checks.integer)
		R_AlphaSortRadix (deferred, count);
#endif
	for (i = 0; i < count; i++)
	{
		currententity = deferred[i].ent;
		if (currententity->model->type == mod_sprite)
		{
			VectorCopy (currententity->origin, r_entorigin);
			VectorSubtract (r_origin, r_entorigin, modelorg);
			R_DrawSprite ();
		}
		else
			R_PrepareAlias (&lights);
	}
}


/*
=============
R_DrawViewModel
=============
*/
static void R_DrawViewModel (void)
{
// FIXME: remove and do real lighting
	float		lightvec[3] = {-1, 0, 0};
	int			j;
	int			lnum;
	vec3_t		dist;
	float		add;
	dlight_t	*dl;

	currententity = &cl.viewent;

	if (!currententity->model)
		return;

	VectorCopy (currententity->origin, r_entorigin);
	VectorSubtract (r_origin, r_entorigin, modelorg);

	VectorCopy (vup, viewlightvec);
	VectorInverse (viewlightvec);

	j = R_LightPoint (currententity->origin);

	if (j < 24)
		j = 24;		// always give some light on gun

	r_viewlighting.ambientlight = j;
	r_viewlighting.shadelight = j;

// add dynamic lights
	if (r_dynamic.integer)
	{
		for (lnum = 0; lnum < MAX_DLIGHTS; lnum++)
		{
			dl = &cl_dlights[lnum];
			if (!dl->radius)
				continue;
			if (dl->die < cl.time)
				continue;

			VectorSubtract (currententity->origin, dl->origin, dist);

			if (dl->radius > 0)
			{
				add = dl->radius - VectorLengthFast(dist);

				if (add > 0)
					r_viewlighting.ambientlight += add;
			}
			else
			{
				add = VectorLengthFast(dist) + dl->radius;

				if (add < 0)
					r_viewlighting.ambientlight += add;
			}
		}
	}

// clamp lighting so it doesn't overbright as much
	if (r_viewlighting.ambientlight > 128)
		r_viewlighting.ambientlight = 128;
	if (r_viewlighting.ambientlight < 0)
		r_viewlighting.ambientlight = 0;
	if (r_viewlighting.ambientlight + r_viewlighting.shadelight > 192)
		r_viewlighting.shadelight = 192 - r_viewlighting.ambientlight;

	r_viewlighting.plightvec = lightvec;

	cl.light_level = r_viewlighting.ambientlight;

#ifdef WEBSOFT
	if (!r_drawentities.integer || scr_viewsize.integer >= 140)
		return;
#endif

	if ((cl.v.health <= 0)		 ||
	    (chase_active.integer)	 ||
//rjr	    (cl.items & IT_INVISIBILITY) ||
//O.S.	    (r_fov_greater_than_90)	 ||
	    (!r_drawviewmodel.integer))
	{
		return;
	}

	R_AliasDrawModel (&r_viewlighting, false);
}


/*
=============
R_BmodelCheckBBox
=============
*/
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


/*
=============
RotatedBBox

Returns an axially aligned box that contains
the input box at the given rotation
=============
*/
static void RotatedBBox (vec3_t mins, vec3_t maxs, vec3_t angles, vec3_t tmins, vec3_t tmaxs)
{
	vec3_t	tmp, v;
	int		i, j;
	vec3_t	forward, right, up;

	if (!angles[0] && !angles[1] && !angles[2])
	{
		VectorCopy (mins, tmins);
		VectorCopy (maxs, tmaxs);
		return;
	}

	for (i = 0; i < 3; i++)
	{
		tmins[i] = 9999999;	/* FIXME: change these two to FLT_MAX/-FLT_MAX */
		tmaxs[i] = -9999999;
	}

	AngleVectors (angles, forward, right, up);

	for (i = 0; i < 8; i++)
	{
		if ( i & 1 )
			tmp[0] = mins[0];
		else
			tmp[0] = maxs[0];

		if ( i & 2 )
			tmp[1] = mins[1];
		else
			tmp[1] = maxs[1];

		if ( i & 4 )
			tmp[2] = mins[2];
		else
			tmp[2] = maxs[2];

		VectorScale (forward, tmp[0], v);
		VectorMA (v, -tmp[1], right, v);
		VectorMA (v, tmp[2], up, v);

		for (j = 0; j < 3; j++)
		{
			if (v[j] < tmins[j])
				tmins[j] = v[j];
			if (v[j] > tmaxs[j])
				tmaxs[j] = v[j];
		}
	}
}


/* Keep the palette pass unless the material has a numeric opacity.
 * Classify per face: a brush can contain both a portal and a liquid or
 * fence, so only explicit zero can reject the entire entity. */
brush_render_state_t R_SoftwareBrushRenderState (const entity_t *e,
	const msurface_t *surface, int *coverage)
{
	brush_render_state_input_t input;

	*coverage = -1;
	input.has_explicit_alpha = e->alpha != ENTALPHA_DEFAULT;
	input.explicit_alpha = input.has_explicit_alpha ?
		ENTALPHA_DECODE(e->alpha) : 1.0f;
	input.drawflag_translucent = (e->drawflags & DRF_TRANSLUCENT) != 0;
	if (surface->flags & SURF_DRAWTURB)
	{
		input.surface_kind = BRUSH_SURFACE_LIQUID;
		input.default_alpha = 1.0f;
#ifdef WEBSOFT
		{
			brush_render_state_t state;
			/* The liquid cvars supply the material default, not an entity
			 * override. Software keeps its stock water: marked faces follow
			 * Water Alpha even without a water leaf, and r_transwater 0
			 * makes them opaque. */
			const qboolean marked = (surface->flags & SURF_TRANSLUCENT) != 0;
			const liquid_alpha_t a = {r_transwater.integer ? r_wateralpha.value : 1.0f,
				r_lavaalpha.value, r_slimealpha.value, r_telealpha.value, r_turbalpha.value};
			input.default_alpha = Mod_LiquidAlpha (surface->texinfo->texture, marked, marked, &a);
			state = R_ClassifyBrushRenderState (&input);
			*coverage = R_WaterCoverage (state.alpha);
			state.visible = *coverage > -16;
			state.translucent = state.visible && *coverage < 16;
			return state;
		}
#else
		if (surface->flags & SURF_TRANSLUCENT)
			input.default_alpha = 0.5f;
#endif
	}
	else if (surface->texinfo->texture->name[0] == '{')
	{
		input.surface_kind = BRUSH_SURFACE_CUTOUT;
		input.default_alpha = 1.0f;
	}
	else
	{
		input.surface_kind = BRUSH_SURFACE_REGULAR;
		/* Surface and entity translucency share the brush opacity override. */
		if (surface->flags & SURF_TRANSLUCENT)
			input.drawflag_translucent = true;
		input.default_alpha = 1.0f;
	}
#ifdef WEBSOFT
	if (!(surface->flags & (SURF_DRAWSKY | SURF_DRAWBLACK | SURF_DRAWBACKGROUND | SURF_DRAWTILED)) &&
	    (input.has_explicit_alpha || (input.surface_kind == BRUSH_SURFACE_REGULAR &&
	     input.drawflag_translucent && r_brush_alpha.value >= 0)))
	{
		brush_render_state_t state;
		if (!input.has_explicit_alpha)
			input.default_alpha = q_min (r_brush_alpha.value, 1.0f);
		state = R_ClassifyBrushRenderState(&input);
		*coverage = Stipple_Threshold (state.alpha);
		/* Quantize before the edge scan: empty coverage must not hide
		 * a surface behind it, and full coverage must write depth. */
		state.visible = *coverage > 0;
		state.translucent = *coverage > 0 && *coverage < 16;
		return state;
	}
#endif

	return R_ClassifyBrushRenderState(&input);
}

/*
=============
R_DrawBEntitiesOnList
=============
*/
static void R_DrawBEntitiesOnList (void)
{
	int		i, j, k, clipflags;
	vec3_t		oldorigin;
	qmodel_t	*clmodel;
	float		minmaxs[6];
	vec3_t		mins, maxs;

	if (!r_drawentities.integer)
		return;

	VectorCopy (modelorg, oldorigin);
	insubmodel = true;
	r_dlightframecount = r_framecount;

	for (i = 0; i < cl_numvisedicts; i++)
	{
		currententity = cl_visedicts[i];

		switch (currententity->model->type)
		{
		case mod_brush:
			if (currententity->alpha == ENTALPHA_ZERO)
				break;
			clmodel = currententity->model;

			// see if the bounding box lets us trivially reject,
			// also sets trivial accept status
			RotatedBBox (clmodel->mins, clmodel->maxs,
					currententity->angles, mins, maxs);
			VectorAdd (mins, currententity->origin, minmaxs);
			VectorAdd (maxs, currententity->origin, (minmaxs+3));

			clipflags = R_BmodelCheckBBox (clmodel, minmaxs);
			if (clipflags != BMODEL_FULLY_CLIPPED)
			{
				VectorCopy (currententity->origin, r_entorigin);
				VectorSubtract (r_origin, r_entorigin, modelorg);

				r_pcurrentvertbase = clmodel->vertexes;

				// FIXME: stop transforming twice
				R_RotateBmodel ();

				// calculate dynamic lighting for bmodel
				// if it's not an instanced model
				if (r_dynamic.integer)
				{
					if (clmodel->firstmodelsurface != 0)
					{
						for (k = 0; k < MAX_DLIGHTS; k++)
						{
							dlight_t	local;

							if ((cl_dlights[k].die < cl.time) || (!cl_dlights[k].radius))
							{
								continue;
							}

							/* model space, as gl_rsurf.c's twin (GitHub #495) */
							local = cl_dlights[k];
							R_DlightModelOrigin (currententity, cl_dlights[k].origin, local.origin);
							R_MarkLights (&local, k, clmodel->nodes + clmodel->hulls[0].firstclipnode, currententity);
						}
					}
				}

#if 0
				// if the driver wants polygons, deliver those. Z-buffering is on
				// at this point, so no clipping to the world tree is needed, just
				// frustum clipping
				if (r_drawpolys | r_drawculledpolys)
				{
					R_ZDrawSubmodelPolys (clmodel);
				}
				else
#endif
				{
					r_pefragtopnode = NULL;

					for (j = 0; j < 3; j++)
					{
						r_emins[j] = minmaxs[j];
						r_emaxs[j] = minmaxs[3+j];
					}

					R_SplitEntityOnNode2 (cl.worldmodel->nodes);
					if (r_pefragtopnode)
					{
						currententity->topnode = r_pefragtopnode;

						if (r_pefragtopnode->contents >= 0)
						{
							// not a leaf; has to be clipped to the world BSP
							r_clipflags = clipflags;
							R_DrawSolidClippedSubmodelPolygons (clmodel);
						}
						else
						{
							// falls entirely in one leaf, so we just put all the
							// edges in the edge list and let 1/z sorting handle
							// drawing order

							R_DrawSubmodelPolygons (clmodel, clipflags);
						}
						currententity->topnode = NULL;
					}
				}

				// put back world rotation and frustum clipping
				// FIXME: R_RotateBmodel should just work off base_vxx
				VectorCopy (base_vpn, vpn);
				VectorCopy (base_vup, vup);
				VectorCopy (base_vright, vright);
				VectorCopy (base_modelorg, modelorg);
				VectorCopy (oldorigin, modelorg);
				R_TransformFrustum ();
			}
			break;

		default:
			break;
		}
	}

	insubmodel = false;
}


/*
================
R_EdgeDrawing
================
*/
static void R_EdgeDrawing (qboolean Translucent)
{
#if id386
# define static_in_C_ /* nothing */
#else
# define static_in_C_ static
#endif
/* R_EdgeDrawing() is called twice by R_RenderView_():
 * First with Translucent as false, where the three pointers r_edges,
 * surfaces and surf_max are set to the ledges[] and lsurfs[] arrays,
 * and then with Translucent as true in which case R_EdgeDrawing()
 * does *not* set the pointers and the code assumes them to be still
 * valid, but they pointed to variables which went out of scope by
 * that time.
 * The x86 assembler code actually handles that (R_SurfacePatch() ->
 * R_SurfacePatchT(), I think) and if you make those arrays static,
 * then you may as well get a segmentation fault.
 * For C-only code, however, the ledges[] and lsurfs[] arrays *must*
 * be static in order to keep r_edges, surfaces and surf_max pointers
 * valid during the second call of R_EdgeDrawing(true).  */
	static_in_C_ edge_t
		ledges[NUMSTACKEDGES + ((CACHE_SIZE - 1) / sizeof(edge_t)) + 1];
	static_in_C_ surf_t
		lsurfs[NUMSTACKSURFACES + ((CACHE_SIZE - 1) / sizeof(surf_t)) + 1];
	int	EdgesSize, SurfacesSize;

	if (!Translucent)
	{
		if (auxedges)
		{
			r_edges = auxedges;
		}
		else
		{
			r_edges =  (edge_t *) (((intptr_t)&ledges[0] + CACHE_SIZE - 1) & ~(CACHE_SIZE - 1));
		}

		if (r_surfsonstack)
		{
			surfaces = (surf_t *) (((intptr_t)&lsurfs[0] + CACHE_SIZE - 1) & ~(CACHE_SIZE - 1));
			surf_max = &surfaces[r_cnumsurfs];
		// surface 0 doesn't really exist; it's just a dummy because
		// index 0 is used to indicate no edge attached to surface
			surfaces--;
#if id386
			R_SurfacePatch ();
#endif
		}

		R_BeginEdgeFrame ();

		if (r_dspeeds.integer)
		{
			rw_time1 = Sys_DoubleTime ();
		}

		R_RenderWorld ();
	}
	else
	{
		memcpy(r_edges,SaveEdges,SaveEdgesCount * sizeof(edge_t));
		memcpy(surfaces,SaveSurfaces,SaveSurfacesCount * sizeof(surf_t));
	}

#if 0
	if (r_drawculledpolys)
		R_ScanEdges (Translucent);
#endif

// only the world can be drawn back to front with no z reads or compares, just
// z writes, so have the driver turn z compares on now
	if (!Translucent)
	{
		D_TurnZOn ();

		if (r_dspeeds.integer)
		{
			rw_time2 = Sys_DoubleTime ();
			db_time1 = rw_time2;
		}

		/* Both brush paths emit edges now. The opaque scan skips
		 * SURF_TRANSLUCENT; the second scan reuses the saved surfaces
		 * and their coverage to draw just those faces. */
		R_DrawBEntitiesOnList ();

		SaveSurfacesCount = surface_p - surfaces;
		SurfacesSize = SaveSurfacesCount * sizeof(surf_t);
		SaveEdgesCount = edge_p - r_edges;
		EdgesSize = SaveEdgesCount * sizeof(edge_t);

		if (SurfacesSize > SaveSurfacesSize || EdgesSize > SaveEdgesSize)
		{
				Con_Printf("WARNING: Translucency disabled:  %d/%d %d/%d\n",SurfacesSize,SaveSurfacesSize,EdgesSize,SaveEdgesSize);
			AllowTranslucency = false;
		}
		else
		{
			AllowTranslucency = true;
			memcpy(SaveEdges,r_edges,EdgesSize);
			memcpy(SaveSurfaces,surfaces,SurfacesSize);
		}

		if (r_dspeeds.integer)
		{
			db_time2 = Sys_DoubleTime ();
			se_time1 = db_time2;
		}

		if (!r_dspeeds.integer)
		{
			VID_UnlockBuffer ();
			S_ExtraUpdate ();	// don't let sound get messed up if going slow
			VID_LockBuffer ();
		}
	}

#if 0
	if (!(r_drawpolys | r_drawculledpolys))
#endif
		R_ScanEdges (Translucent);
}


/*
================
R_RenderView

r_refdef must be set before the first call
================
*/
static void R_RenderView_ (void)
{
	byte	warpbuffer[WARP_WIDTH * WARP_HEIGHT];

	r_warpbuffer = warpbuffer;

	if (r_timegraph.integer || r_speeds.integer || r_dspeeds.integer)
	{
		if (r_wholeframe.integer)
			r_time1 = r_lasttime1;
		else
			r_time1 = Sys_DoubleTime ();
	}

	R_SetupFrame ();
	if (r_showfields.integer)
		R_PickEdict (false, NULL);

#ifdef PASSAGES
	SetVisibilityByPassages ();
#else
	R_MarkLeaves ();	// done here so we know if we're in water
#endif

// make FDIV fast. This reduces timing precision after we've been running for a
// while, so we don't do it globally.  This also sets chop mode, and we do it
// here so that setup stuff like the refresh area calculations match what's
// done in screen.c
	Sys_LowFPPrecision ();

	if (!r_worldentity.model || !cl.worldmodel)
		Sys_Error ("%s: NULL worldmodel", __thisfunc__);

	if (!r_dspeeds.integer)
	{
		VID_UnlockBuffer ();
		S_ExtraUpdate ();	// don't let sound get messed up if going slow
		VID_LockBuffer ();
	}

	R_EdgeDrawing (false);

	if (!r_dspeeds.integer)
	{
		VID_UnlockBuffer ();
		S_ExtraUpdate ();	// don't let sound get messed up if going slow
		VID_LockBuffer ();
	}

	if (r_dspeeds.integer)
	{
		se_time2 = Sys_DoubleTime ();
		de_time1 = se_time2;
	}

	R_DrawEntitiesOnList ();
	if (TransCount && AllowTranslucency)
		R_EdgeDrawing (true);

	if (r_dspeeds.integer)
	{
		de_time2 = Sys_DoubleTime ();
		dv_time1 = de_time2;
	}

	R_DrawViewModel ();

	if (r_dspeeds.integer)
	{
		dv_time2 = Sys_DoubleTime ();
		dp_time1 = Sys_DoubleTime ();
	}

	R_DrawParticles ();

	if (r_dspeeds.integer)
		dp_time2 = Sys_DoubleTime ();

	if (r_dowarp)
		D_WarpScreen ();

	V_SetContentsColor (r_viewleaf->contents);

	if (r_timegraph.integer)
		R_TimeGraph ();

	if (r_aliasstats.integer)
		R_PrintAliasStats ();

	if (r_speeds.integer)
		R_PrintTimes ();

	if (r_dspeeds.integer)
		R_PrintDSpeeds ();

	if (r_reportsurfout.integer && r_outofsurfaces)
		Con_Printf ("Short %d surfaces\n", r_outofsurfaces);

	if (r_reportedgeout.integer && r_outofedges)
		Con_Printf ("Short roughly %d edges\n", r_outofedges * 2 / 3);

// back to high floating-point precision
	Sys_HighFPPrecision ();
}

void R_RenderView (void)
{
/*	int		dummy;
	int		delta;

	delta = (byte *)&dummy - r_stack_start;
	if (delta < -10000 || delta > 10000)
		Sys_Error ("%s: called without enough stack", __thisfunc__);
*/
	if ( Hunk_LowMark() & 3 )
		Sys_Error ("Hunk is missaligned");

/*	if ( (intptr_t)(&dummy) & 3 )
		Sys_Error ("Stack is missaligned");
*/
	if ( (intptr_t)(&r_warpbuffer) & 3 )
		Sys_Error ("Globals are missaligned");

	CL_VisEdictsForRender ();
	R_RenderView_ ();
}

