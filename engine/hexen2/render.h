/*
 * refresh.h -- public interface to refresh functions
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

#ifndef RENDER_H_
#define RENDER_H_

#define	MAXCLIPPLANES	11

#define	TOP_RANGE	16			// soldier uniform colors
#define	BOTTOM_RANGE	96

//=============================================================================

typedef struct efrag_s
{
	struct mleaf_s		*leaf;
	struct efrag_s		*leafnext;
	struct entity_s		*entity;
	struct efrag_s		*entnext;
} efrag_t;


// render-time interpolation flags
#define LERP_MOVESTEP	(1<<0)	// entity uses step-based movement (monsters, doors)
#define LERP_RESETMOVE	(1<<1)	// reset movement lerp (teleport, spawn)
#define LERP_RESETANIM	(1<<2)	// reset animation lerp
#define LERP_RESETANIM2	(1<<3)	// defer animation lerp one more pose change (Ironwail)
#define LERP_FINISH	(1<<4)	// explicit deadline from this entity's latest update
#define LERP_MUZZLE	(1<<5)	// new flash: snap now, then arm RESETANIM2
#define LERP_FLASH_HELD	(1<<6)	// retained EF_MUZZLEFLASH, not another shot

/*
 * Alias light-trace cache (Ironwail e2f39505, adapted).
 *
 * Caches the *result of the BSP downtrace* -- which lightmap texel the
 * entity's sample point landed on -- not the resulting colour.  The
 * interpolation is still re-run every frame from d_lightstylevalue, so
 * flickering/pulsing lightstyles keep animating on a cache hit.
 *
 * `spot` is the Hexenwail-specific part: upstream has no lightspot at all,
 * but GL_DrawAliasShadow() consumes it as the floor height under the model.
 * Skipping the trace would leave the global holding some other entity's
 * floor, so the value is saved with the trace and restored on a hit.
 */
typedef struct lightcache_s
{
	int			surfidx;	// <0: surface with no samples; 0: no cache; >0: 1+index into worldmodel->surfaces
	vec3_t			pos;		// sample point the trace was run from
	vec3_t			spot;		// lightspot as of that trace (feeds GL_DrawAliasShadow)
	int			ds, dt;		// lightmap texel coords within the surface
} lightcache_t;

typedef struct entity_s
{
	qboolean		forcelink;	// model changed

	int			update_type;

	entity_state3_t		baseline;	// to fill in defaults in updates

	double			msgtime;	// time of last update
	vec3_t			msg_origins[2];	// last two updates (0 is newest)
	vec3_t			origin;
	vec3_t			msg_angles[2];	// last two updates (0 is newest)
	vec3_t			angles;
	struct qmodel_s		*model;		// NULL = no model
	struct efrag_s		*efrag;		// linked list of efrags
	int			frame;
	float			syncbase;	// for client-side animations
	byte			*colormap, *sourcecolormap;
	byte			colorshade;
	int			effects;	// light, particals, etc
	int			skinnum;	// for Alias models
	int			scale;		// for Alias models
	int			drawflags;	// for Alias models
	int			abslight;	// for Alias models
	byte			alpha;		// per-entity alpha (ENTALPHA encoding)
	int			visframe;	// last frame this entity was
						// found in an active leaf

	int			dlightframe;	// dynamic lighting
	unsigned int		dlightbits[4];	/* one bit per dlight, MAX_DLIGHTS bits; see DLIGHTBIT_* in client.h. uhexen2-liqz */

// FIXME: could turn these into a union
	int			trivial_accept;
	struct mnode_s		*topnode;	// for bmodels, first world node
						// that splits bmodel, or NULL if
						// not split

	// render-time movement interpolation
	vec3_t			previousorigin;
	vec3_t			currentorigin;
	vec3_t			previousangles;
	vec3_t			currentangles;
	double			movelerpstart;	// time movement lerp began
	float			movelerptime;	// adaptive window duration (measured
						// interval between thinks, cl_steplerp.h)
	double			movethinktime;	// msgtime of the last think seen
	int			lerpflags;
	double			lerpfinish;	// absolute server time, valid with LERP_FINISH

	// animation interpolation (Ironwail pose-driven: lerp tracked between
	// previouspose and currentpose, advanced at render time when posenum
	// changes — works for single-pose-per-frame and multi-pose anims alike).
	int			previouspose;
	int			currentpose;
	float			lerpstart;	// animation lerp start time
	float			lerptime;	// animation lerp duration

#ifdef GLQUAKE
	lightcache_t		lightcache;	// alias light trace cache (uhexen2-ayrn)
#endif
	struct qmodel_s		*lightmodel;	// NULL until a filtered sample exists
	unsigned int		lightframe;
#ifdef GLQUAKE
	vec3_t			light_history;	// RGB
#else
	float			light_history[2];	// ambient and directional
#endif
} entity_t;

extern	cvar_t	r_lerp_model_light;

/* Blend only consecutive displayed samples. Another pass in this host
 * frame reuses the first result. Authored and disabled draws break history. */
static inline void R_LerpAliasLight (entity_t *e, float *light, qboolean sampled)
{
	unsigned int frame = host_framecount;

	if (!r_lerp_model_light.integer || !sampled)
	{
		e->lightmodel = NULL;
		return;
	}
	if (e->lightmodel == e->model && !(e->lerpflags & LERP_RESETANIM))
	{
		if (e->lightframe == frame)
		{
			memcpy (light, e->light_history, sizeof(e->light_history));
			return;
		}
		if (e->lightframe == frame - 1)
		{
			for (size_t i = 0; i < sizeof(e->light_history) / sizeof(float); i++)
				light[i] = (light[i] + e->light_history[i]) * 0.5f;
		}
	}
	memcpy (e->light_history, light, sizeof(e->light_history));
	e->lightmodel = e->model;
	e->lightframe = frame;
}

/* Caller clamps the fraction. A deadline may have passed before the first
 * render, and a transmitted interval of zero is legal. */
static inline float R_DeadlineBlend (double now, double start, double finish)
{
	return finish <= start ? 1.0f : (float)((now - start) / (finish - start));
}

/* A subtree can reach the camera even when its centre is far away.
 * Use the nearest point of the BSP bounds on every rendering path. */
static inline qboolean R_BeyondFarClip (const float bounds[6], const vec3_t eye, float clip_sq)
{
	vec3_t delta;
	int i;

	for (i = 0; i < 3; i++)
		delta[i] = eye[i] - CLAMP (bounds[i], eye[i], bounds[i+3]);
	return DotProduct (delta, delta) > clip_sq;
}


// !!! if this is changed, it must be changed in asm_draw.h too !!!
typedef struct
{
	vrect_t		vrect;		// subwindow in video for refresh
					// FIXME: not need vrect next field here?

	vrect_t		aliasvrect;	// scaled Alias version

	int		vrectright, vrectbottom;
					// right & bottom screen coords
	int		aliasvrectright, aliasvrectbottom;
					// scaled Alias versions

	float		vrectrightedge;	// rightmost right edge we care about,
					// for use in edge list

	float		fvrectx, fvrecty;
					// for floating-point compares

	float		fvrectx_adj, fvrecty_adj;
					// left and top edges, for clamping

	int		vrect_x_adj_shift20;
					// (vrect.x + 0.5 - epsilon) << 20

	int		vrectright_adj_shift20;
					// (vrectright + 0.5 - epsilon) << 20

	float		fvrectright_adj, fvrectbottom_adj;
					// right and bottom edges, for clamping

	float		fvrectright;	// rightmost edge, for Alias clamping
	float		fvrectbottom;	// bottommost edge, for Alias clamping
	float		horizontalFieldOfView;
					// at Z = 1.0, this many X is visible
					// 2.0 = 90 degrees

	float		xOrigin;	// should probably always be 0.5
	float		yOrigin;	// between be around 0.3 to 0.5

	vec3_t		vieworg;
	vec3_t		viewangles;

	float		fov_x, fov_y;

	int		ambientlight;
} refdef_t;


//
// refresh
//
ASM_LINKAGE_BEGIN
extern	refdef_t	r_refdef;
extern	vec3_t		r_origin, vpn, vright, vup;
ASM_LINKAGE_END

extern	struct texture_s	*r_notexture_mip;

extern	entity_t	r_worldentity;

extern	cvar_t	r_showfields, r_showfields_align;
extern	int	r_showfields_edict;	/* current view's focused edict, 0 = none */
qboolean R_ShowFieldsActive (void);

void R_Init (void);
void R_InitTextures (void);
void R_InitEfrags (void);
void R_RenderView (void);	// must set r_refdef first

void R_ViewChanged (float aspect);
				// called whenever r_refdef or vid change
#if !defined(GLQUAKE)
extern	cvar_t	r_viewmodel_fov;
void R_GunProjectionScale (float *side, float *up);
#endif

void R_NewMap (void);

void R_InitSky (struct texture_s *mt);	// called at level load

extern	cvar_t	r_lerplightstyles, r_flatlightstyles;
void R_AnimateLight (void);
void R_PushDlights (void);

void R_AddEfrags (entity_t *ent);
void R_LerpEntity (entity_t *e, vec3_t out_origin, vec3_t out_angles);
void R_RemoveEfrags (entity_t *ent);


//
// surface cache related
//
extern	qboolean	r_cache_thrash;
				// set if thrashing the surface cache

int  D_SurfaceCacheForRes (int width, int height);
void D_FlushCaches (void);
void D_DeleteSurfaceCache (void);
void D_InitCaches (void *buffer, int size);
void R_SetVrect (vrect_t *pvrect, vrect_t *pvrectin, int lineadj);

#endif	/* RENDER_H_ */

