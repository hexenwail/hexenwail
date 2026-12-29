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
byte **const V_Colormap = &vid.colormap;
vec3_t *const V_ViewOrigin = &r_refdef.vieworg;
vec3_t *const V_ViewAngles = &r_refdef.viewangles;

/*
==============================================================================

PALETTE FLASHES

==============================================================================
*/

#ifndef GLQUAKE
/* GL owns these in gl_rmain.c and applies them in R_PolyBlend. */
cvar_t	gl_polyblend = {"gl_polyblend", "1", CVAR_NONE};
cvar_t	gl_cshiftpercent = {"gl_cshiftpercent", "100", CVAR_ARCHIVE};
#endif

extern cvar_t r_watercolor;
extern int V_UpdateGamma (int gl);
extern void V_ContentsShift (cshift_t *out, int contents, float water);
extern void V_UpdateShifts (cshift_t shifts[NUM_CSHIFTS], int active, int quake,
		int items, float artifacts, double dt);

void V_SetContentsColor (int contents)
{
	V_ContentsShift (&cl.cshifts[CSHIFT_CONTENTS], contents, r_watercolor.value);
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
void V_CalcBlend (void)
{
	extern void V_BlendShifts (cshift_t *shifts);
	V_BlendShifts (cl.cshifts);
}
#endif	/* GLQUAKE */

/*
=============
V_UpdatePalette
=============
*/
#ifdef	GLQUAKE

void V_UpdatePalette (void)
{
	V_UpdateColorShifts ();

	if (V_UpdateGamma (1))
	{
		vid.recalc_refdef = 1;
		VID_ShiftPalette(NULL);
	}
}

#else	/* !GLQUAKE */
extern int V_SoftwarePalette (const cshift_t *shifts, cshift_t *previous,
		cvar_t *blend, cvar_t *percent, const byte *base, byte *out, int force);

void V_UpdatePalette (void)
{
	byte pal[768];
	int gamma;

	V_UpdateColorShifts ();
	gamma = V_UpdateGamma (0);
	if (gamma & 2)
		vid.recalc_refdef = 1;
	if (V_SoftwarePalette (cl.cshifts, cl.prev_cshifts, &gl_polyblend,
			&gl_cshiftpercent, host_basepal, pal, gamma))
		VID_ShiftPalette (pal);
}
#endif	/* !GLQUAKE */
