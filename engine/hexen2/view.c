/*
 * view.c -- player eye positioning
 *
 * The view is allowed to move slightly from it's true position
 * for bobbing, but if it exceeds 8 pixels linear distance
 * (spherical, not box), the list of entities sent from the server
 * may not include everything in the pvs, especially when crossing
 * a water boudnary.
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
#include "quake_stats.h"
#include "input.h"
#include "cl_muzzle.h"
#include "texteff.h"	/* the blood screen state (#808) */
#if defined(H2W_INTEGRATED)
#include "cl_hw.h"
#endif

extern cvar_t scr_ofsx, scr_ofsy, scr_ofsz;

/* Archived as in Ironwail, as is cl_rollangle below: both are Game Options
 * sliders, and an unarchived slider resets on restart (#1268). */
static	cvar_t	cl_bob = {"cl_bob", "0.02", CVAR_ARCHIVE};
static	cvar_t	cl_bobcycle = {"cl_bobcycle", "0.6", CVAR_NONE};
static	cvar_t	cl_bobup = {"cl_bobup", "0.5", CVAR_NONE};
static	cvar_t	cl_gun_fovscale = {"cl_gun_fovscale", "1", CVAR_ARCHIVE};
static	cvar_t	cl_gun_x = {"cl_gun_x", "0", CVAR_ARCHIVE};
static	cvar_t	cl_gun_y = {"cl_gun_y", "0", CVAR_ARCHIVE};
static	cvar_t	cl_gun_z = {"cl_gun_z", "0", CVAR_ARCHIVE};

extern cvar_t v_kicktime, v_kickroll, v_kickpitch;

extern cvar_t v_iyaw_cycle, v_iroll_cycle, v_ipitch_cycle;
extern cvar_t v_iyaw_level, v_iroll_level, v_ipitch_level, v_idlescale;

cvar_t	cl_rollspeed = {"cl_rollspeed", "200", CVAR_NONE};
cvar_t	cl_rollangle = {"cl_rollangle", "2.0", CVAR_ARCHIVE};

cvar_t	crosshair = {"crosshair", "0", CVAR_ARCHIVE};
cvar_t	cl_crossx = {"cl_crossx", "0", CVAR_ARCHIVE};
cvar_t	cl_crossy = {"cl_crossy", "0", CVAR_ARCHIVE};
cvar_t	crosshaircolor = {"crosshaircolor", "75", CVAR_ARCHIVE}; // 79 seemed too bright

/* TextEff blood screen: off, native full-screen fade, or jsHexen2's
 * view-rectangle countdown.  Both styles share the time/alpha controls. */
cvar_t	r_bloodscreen = {"r_bloodscreen", "0", CVAR_ARCHIVE};
cvar_t	r_bloodscreen_time = {"r_bloodscreen_time", "1", CVAR_ARCHIVE};
cvar_t	r_bloodscreen_alpha = {"r_bloodscreen_alpha", "1", CVAR_ARCHIVE};
static	cvar_t	alias_bloodscr = {"bloodscr", "0", CVAR_NONE};
static	cvar_t	alias_bloodscrtime = {"bloodscrtime", "1", CVAR_NONE};
static	cvar_t	alias_bloodscralpha = {"bloodscralpha", "1", CVAR_NONE};
texteff_blood_t	v_bloodscreen;

/* v_gunkick -- ported from Ironwail / QuakeSpasm (johnfitz).  uhexen2-g7a9
 *   0  no weapon kick at all
 *   1  vanilla: add cl.punchangle straight to the view
 *   2  blend between the last two punchangle values over 0.1s
 * The server sends punchangle as whole degrees in a char, so mode 1 steps the
 * view in integer jumps; mode 2 is what smooths that out.  Default 2 to match
 * upstream -- the value people's configs and expectations already carry. */
cvar_t	v_gunkick = {"v_gunkick", "2", CVAR_ARCHIVE};

/* r_viewmodel_quake -- Ironwail's (MarkV's) switch for the viewsize-keyed
 * gun-height fudge in V_CalcRefdef.  Ironwail removes the fudge by default
 * and keeps this to restore it; here the default is 1, because the fudge is
 * how Raven's Hexen II has always placed the weapon, and 0 is upstream's
 * look on request.  GitHub #1274. */
cvar_t	r_viewmodel_quake = {"r_viewmodel_quake", "1", CVAR_ARCHIVE};

extern void V_ApplyPunchAngle (vec3_t angles, float mode);

extern cvar_t v_centermove, v_centerspeed, v_centerrollspeed;
extern void V_PositionView (vec3_t eye, vec3_t angles, float amount, float period, float up);
extern void V_IntermissionView (vec3_t eye, vec3_t angles);

/*
==============================================================================

PALETTE FLASHES

==============================================================================
*/

cshift_t	cshift_empty = { {130,80,50}, 0 };

#ifndef GLQUAKE
/* GL owns these in gl_rmain.c and applies them in R_PolyBlend. */
static	cvar_t	gl_polyblend = {"gl_polyblend", "1", CVAR_NONE};
static	cvar_t	gl_cshiftpercent = {"gl_cshiftpercent", "100", CVAR_ARCHIVE};
#endif

/* Scale each source before combining it, as in Ironwail. Raven's extra
 * shift slot, CSHIFT_INTERVENTION, has no per-source control. */
static	cvar_t	gl_cshiftpercent_contents = {"gl_cshiftpercent_contents", "100", CVAR_ARCHIVE};
static	cvar_t	gl_cshiftpercent_damage = {"gl_cshiftpercent_damage", "100", CVAR_ARCHIVE};
static	cvar_t	gl_cshiftpercent_bonus = {"gl_cshiftpercent_bonus", "100", CVAR_ARCHIVE};
static	cvar_t	gl_cshiftpercent_powerup = {"gl_cshiftpercent_powerup", "100", CVAR_ARCHIVE};
static cvar_t *const cshiftpercent[NUM_CSHIFTS] =
{
	&gl_cshiftpercent_contents,
	&gl_cshiftpercent_damage,
	&gl_cshiftpercent_bonus,
	&gl_cshiftpercent_powerup,
	NULL
};

cvar_t		v_gamma = {"gamma", "1", CVAR_ARCHIVE};
cvar_t		v_contrast = {"contrast", "1", CVAR_ARCHIVE};
static cvar_t	r_watercolor = {"r_watercolor", "0", CVAR_ARCHIVE};
/* 0=classic brown, 1=blue, 2=green, 3=clear */

byte		gammatable[256];	// palette is sent through this

extern void V_GammaTable (byte *table, unsigned short (*rows)[3][256], float gamma, float contrast);

static void V_ShiftScales (float scale[NUM_CSHIFTS])
{
	for (int i = 0; i < NUM_CSHIFTS; i++)
		scale[i] = cshiftpercent[i] ? cshiftpercent[i]->value : 100;
}

/*
==================
V_cshift_f
==================
*/
static void V_cshift_f (void)
{
	cshift_empty.destcolor[0] = atoi(Cmd_Argv(1));
	cshift_empty.destcolor[1] = atoi(Cmd_Argv(2));
	cshift_empty.destcolor[2] = atoi(Cmd_Argv(3));
	cshift_empty.percent = atoi(Cmd_Argv(4));
}

/*
==================
V_BonusFlash_f

When you run over an item, the server sends this command
==================
*/
static void V_BonusFlash_f (void)
{
	cl.cshifts[CSHIFT_BONUS].destcolor[0] = 215;
	cl.cshifts[CSHIFT_BONUS].destcolor[1] = 186;
	cl.cshifts[CSHIFT_BONUS].destcolor[2] = 69;
	cl.cshifts[CSHIFT_BONUS].percent = 50;
}

static void V_DarkFlash_f (void)
{
	cl.cshifts[CSHIFT_BONUS].destcolor[0] = 0;
	cl.cshifts[CSHIFT_BONUS].destcolor[1] = 0;
	cl.cshifts[CSHIFT_BONUS].destcolor[2] = 0;
	cl.cshifts[CSHIFT_BONUS].percent = 255;
}

static void V_WhiteFlash_f (void)
{
	cl.cshifts[CSHIFT_BONUS].destcolor[0] = 255;
	cl.cshifts[CSHIFT_BONUS].destcolor[1] = 255;
	cl.cshifts[CSHIFT_BONUS].destcolor[2] = 255;
	cl.cshifts[CSHIFT_BONUS].percent = 255;
}

extern void V_ContentsShift (cshift_t *out, int contents, float water, const cshift_t *empty);
extern void V_UpdateShifts (cshift_t shifts[NUM_CSHIFTS], int active, int quake,
		int items, float artifacts, double dt);

void V_SetContentsColor (int contents)
{
	V_ContentsShift (&cl.cshifts[CSHIFT_CONTENTS], contents, r_watercolor.value, &cshift_empty);
}

static void V_UpdateColorShifts (void)
{
	V_UpdateShifts (cl.cshifts, cls.state == ca_active, cl.stats[STAT_QUAKEHUD],
			cl.items, cl.v.artifact_active, host_frametime);
}

/*
=============
V_CalcBlend
=============
*/
#ifdef	GLQUAKE
float	v_blend[4];	// rgba 0.0 - 1.0

void V_CalcBlend (void)
{
	extern void V_BlendShifts (cshift_t *shifts, const float *scale, float *blend);
	float scale[NUM_CSHIFTS];
	V_ShiftScales (scale);
	V_BlendShifts (cl.cshifts, scale, v_blend);
}
#endif	/* GLQUAKE */

/*
=============
V_UpdatePalette
=============
*/
#ifdef	GLQUAKE

unsigned short	ramps[3][256];

void V_UpdatePalette (void)
{
	V_UpdateColorShifts ();

	if (v_gamma.flags & CVAR_CHANGED)
	{
		if (v_gamma.value > 1.0 || v_gamma.value < (1.0 / GAMMA_MAX))
			Cvar_SetQuick (&v_gamma, "1");
		v_gamma.flags &= ~CVAR_CHANGED;
		vid.recalc_refdef = 1;
		V_GammaTable (gammatable, &ramps, v_gamma.value, 1);
		VID_ShiftPalette(NULL);
	}
}

#else	/* !GLQUAKE */

extern int V_ShiftsChanged (const cshift_t *shifts, cshift_t *previous, double master,
		int master_changed, unsigned int changed);
extern void V_MixPalette (const byte *base, byte *dest, const cshift_t *shifts,
		const float *scale, double master, const byte *gamma);

void V_UpdatePalette (void)
{
	unsigned int changed = 0;
	qboolean	is_new;
	qboolean	master_changed;
	double		master = gl_cshiftpercent.value;
	float scale[NUM_CSHIFTS];
	byte		pal[768];

	V_UpdateColorShifts ();

	if (!gl_polyblend.integer || !(master > 0))
		master = 0;
	else if (master > 100)
		master = 100;
	master_changed = ((gl_polyblend.flags | gl_cshiftpercent.flags) & CVAR_CHANGED) != 0;
	gl_polyblend.flags &= ~CVAR_CHANGED;
	gl_cshiftpercent.flags &= ~CVAR_CHANGED;
	for (int i = 0; i < NUM_CSHIFTS; i++)
	{
		if (cshiftpercent[i] && (cshiftpercent[i]->flags & CVAR_CHANGED))
		{
			changed |= 1u << i;
			cshiftpercent[i]->flags &= ~CVAR_CHANGED;
		}
	}
	is_new = V_ShiftsChanged (cl.cshifts, cl.prev_cshifts, master, master_changed, changed);

	if ((v_gamma.flags | v_contrast.flags) & CVAR_CHANGED)
	{
		if (!(v_gamma.value >= 1.0 / GAMMA_MAX && v_gamma.value <= 1.0))
			Cvar_SetQuick (&v_gamma, "1");
		if (v_gamma.flags & CVAR_CHANGED)
			vid.recalc_refdef = 1;		// force a surface cache flush
		v_gamma.flags &= ~CVAR_CHANGED;
		v_contrast.flags &= ~CVAR_CHANGED;
		V_GammaTable (gammatable, NULL, v_gamma.value, v_contrast.value);
		is_new = true;
	}

	if (!is_new)
		return;

	V_ShiftScales (scale);
	V_MixPalette (host_basepal, pal, cl.prev_cshifts, scale, master, gammatable);
	VID_ShiftPalette (pal);
}
#endif	/* !GLQUAKE */


/*
==============================================================================

VIEW RENDERING

==============================================================================
*/

/* Both renderers and the drawn muzzle need the same local side/up scale.
 * Use the player's FOV, not the aspect-adjusted projection: at full
 * correction the gun keeps its apparent size as FOV rises above 90. */
float V_GunFovScale (void)
{
	float	scale;

	if (scr_fov.value <= 90.f || !cl_gun_fovscale.value)
		return 1.f;
	scale = tan(scr_fov.value * (0.5f * M_PI / 180.f));
	return 1.f + (scale - 1.f) * cl_gun_fovscale.value;
}

/* Ironwail pairs each screen control (right, up, forward) with its own
 * scale index, not the axis it moves along. Return model-local coordinates
 * (forward, left, up) for translation before entity rotation. */
void V_GunOffset (const vec3_t scale, float fovscale, vec3_t offset)
{
	offset[0] = cl_gun_z.value * scale[2];
	offset[1] = -cl_gun_x.value * scale[0] * fovscale;
	offset[2] = cl_gun_y.value * scale[1] * fovscale;
}

/*
==================
V_CalcRefdef

==================
*/
static void V_CalcRefdef (void)
{
	entity_t *ent = &cl_entities[cl.viewentity], *view = &cl.viewent;
	static float oldz = 0;

	V_PositionView (r_refdef.vieworg, r_refdef.viewangles, cl_bob.value, cl_bobcycle.value, cl_bobup.value);

	if (r_viewmodel_quake.value)
	{
		if (scr_viewsize.integer >= 110)
			view->origin[2] += 1;
		else if (scr_viewsize.integer == 100)
			view->origin[2] += 2;
		else if (scr_viewsize.integer == 90)
			view->origin[2] += 1;
		else if (scr_viewsize.integer == 80)
			view->origin[2] += 0.5;
	}

	/* Reset alias-lerp state when the viewmodel changes — view->currentpose
	 * is a pose index in the previous model and would otherwise be reused
	 * to seed previouspose on the first frame after the swap, producing
	 * one render frame of cross-model pose blending (uhexen2-43f8). */
	{
		struct qmodel_s *newmodel = cl.model_precache[cl.stats[STAT_WEAPON]];
#if defined(H2W_INTEGRATED)
		/* HexenWorld communicates death through PF_DEAD rather than a zero
		 * weapon stat.  Keep its weapon hidden while dead without changing
		 * the normal Hexen II clientdata path. */
		if (HWCL_Active () && !HWCL_ViewModelVisible ())
			newmodel = NULL;
#endif
		if (view->model != newmodel)
			view->lerpflags |= LERP_RESETANIM;
		view->model = newmodel;
	}
	view->frame = cl.stats[STAT_WEAPONFRAME];
	if (!view->colorshade)
	{
		view->colormap = vid.colormap;
	}
	else
	{
#ifdef GLQUAKE
		view->colormap = vid.colormap;
#else
		view->colormap = globalcolormap;
#endif
	}

	// Place weapon in powered up mode
	if ((ent->drawflags & MLS_MASKIN) == MLS_POWERMODE)
		view->drawflags = (view->drawflags & MLS_MASKOUT) | MLS_POWERMODE;
	else
		view->drawflags = (view->drawflags & MLS_MASKOUT) | 0;

	// set up the refresh position
	V_ApplyPunchAngle (r_refdef.viewangles, v_gunkick.value);

	// smooth out stair step ups
	if (cl.onground && ent->origin[2] - oldz > 0)
	{
		float steptime;

		steptime = host_frametime;
		if (steptime < 0)
			steptime = 0;

		oldz += steptime * 80;
		if (oldz > ent->origin[2])
			oldz = ent->origin[2];
		if (ent->origin[2] - oldz > 12)
			oldz = ent->origin[2] - 12;
		r_refdef.vieworg[2] += oldz - ent->origin[2];
		view->origin[2] += oldz - ent->origin[2];
	}
	else
		oldz = ent->origin[2];

	if (chase_active.integer)
		r_refdef.viewangles[PITCH] = Chase_Update (cl.worldmodel->hulls, cl.viewangles, r_refdef.vieworg);
}

/*
==================
V_RenderView

The player's clipping box goes from (-16 -16 -24) to (16 16 32) from
the entity origin, so any view position inside that will be valid
==================
*/
void V_RenderView (void)
{
	if (con_forcedup)
		return;

	/* Not connected: there is no world to render, only the one the client
	 * just left.  con_forcedup does not cover this.  Host_Map_f disconnects
	 * (shutting the local server down) and then puts the loading plaque up,
	 * and SCR_SetUpToDrawConsole decides nothing while the plaque is up, so
	 * con_forcedup keeps its in-game false and this used to draw the old
	 * map one more time, after the disconnect.  The frame never shows it --
	 * with signon reset the plaque draws the opaque menu backdrop over the
	 * whole screen -- but on NVIDIA (offscreen EGL, Tesla P4) that draw left
	 * the driver faulting inside the very next draw call.  GitHub #204. */
	if (cls.state != ca_connected)
		return;

	// don't allow cheats in multiplayer
	if (cl.maxclients > 1)
	{
		Cvar_SetQuick (&scr_ofsx, "0");
		Cvar_SetQuick (&scr_ofsy, "0");
		Cvar_SetQuick (&scr_ofsz, "0");
	}
	if (cl.intermission)
	{	// intermission / finale rendering
		V_IntermissionView (r_refdef.vieworg, r_refdef.viewangles);
	}
	else
	{
		if (!cl.paused /*&& (cl.maxclients > 1 || Key_GetDest() == key_game)*/)
		{
			V_CalcRefdef ();
			CL_Muzzle_ViewReady ();
		}
	}

	R_PushDlights ();

	R_RenderView ();
}

//============================================================================

/*
=============
V_Init
=============
*/
void V_Init (void)
{
	Cmd_AddCommand ("v_cshift", V_cshift_f);
	Cmd_AddCommand ("bf", V_BonusFlash_f);
	Cmd_AddCommand ("df", V_DarkFlash_f);
	Cmd_AddCommand ("wf", V_WhiteFlash_f);

	Cmd_AddCommand ("centerview", V_StartPitchDrift);

#ifndef GLQUAKE
	Cvar_RegisterVariable (&gl_polyblend);
	Cvar_RegisterVariable (&gl_cshiftpercent);
#endif
	Cvar_RegisterVariable (&gl_cshiftpercent_contents);
	Cvar_RegisterVariable (&gl_cshiftpercent_damage);
	Cvar_RegisterVariable (&gl_cshiftpercent_bonus);
	Cvar_RegisterVariable (&gl_cshiftpercent_powerup);
	Cvar_RegisterVariable (&v_centermove);
	Cvar_RegisterVariable (&v_centerspeed);
	Cvar_RegisterVariable (&v_centerrollspeed);

	Cvar_RegisterVariable (&v_iyaw_cycle);
	Cvar_RegisterVariable (&v_iroll_cycle);
	Cvar_RegisterVariable (&v_ipitch_cycle);
	Cvar_RegisterVariable (&v_iyaw_level);
	Cvar_RegisterVariable (&v_iroll_level);
	Cvar_RegisterVariable (&v_ipitch_level);

	Cvar_RegisterVariable (&v_idlescale);
	Cvar_RegisterVariable (&v_gunkick);
	Cvar_RegisterVariable (&r_viewmodel_quake);
	Cvar_RegisterVariable (&cl_gun_fovscale);
	Cvar_RegisterVariable (&cl_gun_x);
	Cvar_RegisterVariable (&cl_gun_y);
	Cvar_RegisterVariable (&cl_gun_z);
	Cvar_RegisterVariable (&crosshair);
	Cvar_RegisterVariable (&cl_crossx);
	Cvar_RegisterVariable (&cl_crossy);
	Cvar_RegisterVariable (&crosshaircolor);
	Cvar_RegisterVariable (&r_bloodscreen);
	Cvar_RegisterVariable (&r_bloodscreen_time);
	Cvar_RegisterVariable (&r_bloodscreen_alpha);
	Cvar_RegisterAlias (&alias_bloodscr, &r_bloodscreen);
	Cvar_RegisterAlias (&alias_bloodscrtime, &r_bloodscreen_time);
	Cvar_RegisterAlias (&alias_bloodscralpha, &r_bloodscreen_alpha);
	TextEff_BloodReset (&v_bloodscreen);

	Cvar_RegisterVariable (&scr_ofsx);
	Cvar_RegisterVariable (&scr_ofsy);
	Cvar_RegisterVariable (&scr_ofsz);
	Cvar_RegisterVariable (&cl_rollspeed);
	Cvar_RegisterVariable (&cl_rollangle);
	Cvar_RegisterVariable (&cl_bob);
	Cvar_RegisterVariable (&cl_bobcycle);
	Cvar_RegisterVariable (&cl_bobup);

	Cvar_RegisterVariable (&v_kicktime);
	Cvar_RegisterVariable (&v_kickroll);
	Cvar_RegisterVariable (&v_kickpitch);

	Cvar_RegisterVariable (&v_gamma);
	Cvar_RegisterVariable (&v_contrast);
	Cvar_RegisterVariable (&r_watercolor);

#ifdef GLQUAKE
	V_GammaTable (gammatable, &ramps, 1, 1);
#else
	V_GammaTable (gammatable, NULL, 1, 1);
#endif
}

