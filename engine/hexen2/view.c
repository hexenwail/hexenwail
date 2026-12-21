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

static	float	v_dmg_time, v_dmg_roll, v_dmg_pitch;

static	cvar_t	scr_ofsx = {"scr_ofsx", "0", CVAR_NONE};
static	cvar_t	scr_ofsy = {"scr_ofsy", "0", CVAR_NONE};
static	cvar_t	scr_ofsz = {"scr_ofsz", "0", CVAR_NONE};

/* Archived as in Ironwail, as is cl_rollangle below: both are Game Options
 * sliders, and an unarchived slider resets on restart (#1268). */
static	cvar_t	cl_bob = {"cl_bob", "0.02", CVAR_ARCHIVE};
static	cvar_t	cl_bobcycle = {"cl_bobcycle", "0.6", CVAR_NONE};
static	cvar_t	cl_bobup = {"cl_bobup", "0.5", CVAR_NONE};
static	cvar_t	cl_gun_fovscale = {"cl_gun_fovscale", "1", CVAR_ARCHIVE};
static	cvar_t	cl_gun_x = {"cl_gun_x", "0", CVAR_ARCHIVE};
static	cvar_t	cl_gun_y = {"cl_gun_y", "0", CVAR_ARCHIVE};
static	cvar_t	cl_gun_z = {"cl_gun_z", "0", CVAR_ARCHIVE};

static	cvar_t	v_kicktime = {"v_kicktime", "0.5", CVAR_NONE};
static	cvar_t	v_kickroll = {"v_kickroll", "0.6", CVAR_NONE};
static	cvar_t	v_kickpitch = {"v_kickpitch", "0.6", CVAR_NONE};

static	cvar_t	v_iyaw_cycle = {"v_iyaw_cycle", "2", CVAR_NONE};
static	cvar_t	v_iroll_cycle = {"v_iroll_cycle", "0.5", CVAR_NONE};
static	cvar_t	v_ipitch_cycle = {"v_ipitch_cycle", "1", CVAR_NONE};
static	cvar_t	v_iyaw_level = {"v_iyaw_level", "0.3", CVAR_NONE};
static	cvar_t	v_iroll_level = {"v_iroll_level", "0.1", CVAR_NONE};
static	cvar_t	v_ipitch_level = {"v_ipitch_level", "0.3", CVAR_NONE};

static	cvar_t	v_idlescale = {"v_idlescale", "0", CVAR_NONE};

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
static unsigned int	v_bloodscreen_rng = 0x2545F491u;	/* TextEff_Rand, not rand (): see texteff.h */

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

/* Copied from cl.punchangle by CL_ParseClientdata: [0] current, [1] previous. */
vec3_t	v_punchangles[2];

/* HexenWorld's svc_smallkick / svc_bigkick are one-shot events, unlike the
 * maintained Hexen II clientdata punchangle.  Update the same interpolation
 * history used by clientdata, so v_gunkick retains its documented behavior. */
void V_ResetPunchAngle (void)
{
	/* CL_ClearState clears cl at every connection/map boundary while this
	 * interpolation history is global.  Rebase both samples to the new state
	 * before a kick can compare against stale samples from the prior level. */
	VectorCopy (cl.punchangle, v_punchangles[0]);
	VectorCopy (cl.punchangle, v_punchangles[1]);
	cl.punchtime = cl.time;
}

void V_SetPunchAngle (float pitch)
{
	if (v_punchangles[0][PITCH] == pitch &&
		v_punchangles[0][YAW] == 0 && v_punchangles[0][ROLL] == 0)
		return;
	VectorCopy (v_punchangles[0], v_punchangles[1]);
	VectorClear (cl.punchangle);
	cl.punchangle[PITCH] = pitch;
	VectorCopy (cl.punchangle, v_punchangles[0]);
	cl.punchtime = cl.time;
}

void V_DecayPunchAngle (void)
{
	float pitch = cl.punchangle[PITCH];

	if (pitch < 0)
	{
		pitch += 10 * host_frametime;
		if (pitch > 0)
			pitch = 0;
		V_SetPunchAngle (pitch);
	}
}


//=============================================================================

/*
===============
V_CalcRoll

Used by view and sv_user
===============
*/
float V_CalcRoll (vec3_t angles, vec3_t velocity)
{
	vec3_t	forward, right, up;
	float	sign;
	float	side;
	float	value;

	AngleVectors (angles, forward, right, up);
	side = DotProduct (velocity, right);
	sign = side < 0 ? -1 : 1;
	side = fabs(side);

	value = cl_rollangle.value;
//	if (cl.inwater)
//		value *= 6;

	if (side < cl_rollspeed.value)
		side = side * value / cl_rollspeed.value;
	else
		side = value;

	return side*sign;
}


/*
===============
V_CalcBob

===============
*/
static float V_CalcBob (void)
{
	float	bob;
	float	cycle;

	cycle = cl.time - (int)(cl.time/cl_bobcycle.value)*cl_bobcycle.value;
	cycle /= cl_bobcycle.value;
	if (cycle < cl_bobup.value)
		cycle = M_PI * cycle / cl_bobup.value;
	else
		cycle = M_PI + M_PI*(cycle-cl_bobup.value)/(1.0 - cl_bobup.value);

	// bob is proportional to velocity in the xy plane
	// (don't count Z, or jumping messes it up)

	bob = Q_sqrt(cl.velocity[0]*cl.velocity[0] + cl.velocity[1]*cl.velocity[1]) * cl_bob.value;
	bob = bob*0.3 + bob*0.7*q_sinrad(cycle);
	if (bob > 4)
		bob = 4;
	else if (bob < -7)
		bob = -7;
	return bob;
}


//=============================================================================


static	cvar_t	v_centermove = {"v_centermove", "0.15", CVAR_NONE};
static	cvar_t	v_centerspeed = {"v_centerspeed", "500", CVAR_NONE};
static	cvar_t	v_centerrollspeed = {"v_centerrollspeed", "125", CVAR_NONE};

void V_StartPitchDrift (void)
{
#if 1
	if (cl.laststop == cl.time)
		return;		// something else is keeping it from drifting
#endif
	if (cl.nodrift || !cl.pitchvel)
	{
		cl.pitchvel = v_centerspeed.value;
		cl.nodrift = false;
		cl.driftmove = 0;
	}
}

void V_StopPitchDrift (void)
{
	cl.laststop = cl.time;
	cl.nodrift = true;
	cl.pitchvel = 0;
}

/*
===============
V_DriftPitch

Moves the client pitch angle towards cl.idealpitch sent by the server.

If the user is adjusting pitch manually, either with lookup/lookdown,
mlook and mouse, or klook and keyboard, pitch drifting is constantly stopped.

Drifting is enabled when the center view key is hit, mlook is released and
lookspring is non 0, or when 
===============
*/
static void V_DriftPitch (void)
{
	float		delta, move;

	if (!cl.onground || cl.v.movetype == MOVETYPE_FLY || cl.v.movetype == MOVETYPE_NOCLIP || cls.demoplayback)
	{
		cl.driftmove = 0;
		cl.pitchvel = 0;
		return;
	}

	// don't count small mouse motion
	if (cl.nodrift)
	{
		if ( fabs(cl.cmd.forwardmove) < (cl.v.hasted*cl_forwardspeed.value)-10)
			cl.driftmove = 0;
		else
			cl.driftmove += host_frametime;

		if ( cl.driftmove > v_centermove.value)
		{
			if (lookspring.integer)
				V_StartPitchDrift ();
		}
		return;
	}

	delta = cl.idealpitch - cl.viewangles[PITCH];

	if (!delta)
	{
		cl.pitchvel = 0;
		return;
	}

	move = host_frametime * cl.pitchvel;
	cl.pitchvel += host_frametime * v_centerspeed.value;

	if (delta > 0)
	{
		if (move > delta)
		{
			cl.pitchvel = 0;
			move = delta;
		}
		cl.viewangles[PITCH] += move;
	}
	else if (delta < 0)
	{
		if (move > -delta)
		{
			cl.pitchvel = 0;
			move = -delta;
		}
		cl.viewangles[PITCH] -= move;
	}
}


/*
===============
V_DriftRoll

Moves the client pitch angle towards cl.idealroll sent by the server.

If the user is adjusting pitch manually, either with lookup/lookdown,
mlook and mouse, or klook and keyboard, pitch drifting is constantly stopped.
===============
*/
static void V_DriftRoll (void)
{
	float		delta, move;

	if (cl.v.movetype == MOVETYPE_NOCLIP || cls.demoplayback)
	{
		return;
	}

	delta = cl.idealroll - cl.viewangles[ROLL];

	if (!delta)
	{
		cl.rollvel = 0;
		return;
	}

	move = host_frametime * cl.rollvel;
	cl.rollvel += host_frametime * v_centerrollspeed.value;

	if (delta > 0)
	{
		if (move > delta)
		{
			cl.rollvel = 0;
			move = delta;
		}
		cl.viewangles[ROLL] += move;
	}
	else if (delta < 0)
	{
		if (move > -delta)
		{
			cl.rollvel = 0;
			move = -delta;
		}
		cl.viewangles[ROLL] -= move;
	}
}


/*
==============================================================================

PALETTE FLASHES

==============================================================================
*/

cshift_t	cshift_empty = { {130,80,50}, 0 };
cshift_t	cshift_water = { {130,80,50}, 128 };
cshift_t	cshift_slime = { {0,25,5}, 150 };
cshift_t	cshift_lava = { {255,80,0}, 150 };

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

static void BuildGammaTable (float g)
{
	int		i;
	double		contrast = 1;

#ifndef GLQUAKE
	/* GL applies contrast in the final shader. In software fold the same
	 * gain into the post-shift table, before gamma's half-step and power. */
	if (v_contrast.value > 1)
		contrast = v_contrast.value < 2 ? v_contrast.value : 2;
#endif

	if (g == 1.0 && contrast == 1)
	{
		for (i = 0; i < 256; i++)
			gammatable[i] = i;
		return;
	}

	for (i = 0; i < 256; i++)
	{
		double value = i * contrast;
		if (value >= 255)
			value = 255;
		else if (g != 1.0)
			value = 255 * pow ((value + 0.5) / 255.5, g);
		gammatable[i] = (byte)(value + 0.5);
	}
}


/*
===============
V_ParseDamage
===============
*/
void V_ParseDamage (void)
{
	int		armor, blood;
	vec3_t	from;
	int		i;
	vec3_t	forward, right, up;
	entity_t	*ent;
	float	side;
	float	count;

	armor = MSG_ReadByte ();
	blood = MSG_ReadByte ();
	for (i = 0; i < 3; i++)
		from[i] = MSG_ReadCoord ();

	count = blood*0.5 + armor*0.5;
	if (count < 10)
		count = 10;

	cl.faceanimtime = cl.time + 0.2;	// put sbar face into pain frame

	/* Roll once per message, independent of damage and of the server RNG.
	 * As before, record native hits even with the overlay switched off. */
	TextEff_BloodHit (&v_bloodscreen, r_bloodscreen.integer, cl.time, armor, blood,
			  r_bloodscreen_time.value, (int) (TextEff_Rand (&v_bloodscreen_rng) >> 1));

	cl.cshifts[CSHIFT_DAMAGE].percent += 3 * count;
	if (cl.cshifts[CSHIFT_DAMAGE].percent < 0)
		cl.cshifts[CSHIFT_DAMAGE].percent = 0;
	else if (cl.cshifts[CSHIFT_DAMAGE].percent > 150)
		cl.cshifts[CSHIFT_DAMAGE].percent = 150;

	if (armor > blood)
	{
		cl.cshifts[CSHIFT_DAMAGE].destcolor[0] = 200;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[1] = 100;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[2] = 100;
	}
	else if (armor)
	{
		cl.cshifts[CSHIFT_DAMAGE].destcolor[0] = 220;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[1] = 50;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[2] = 50;
	}
	else
	{
		cl.cshifts[CSHIFT_DAMAGE].destcolor[0] = 255;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[1] = 0;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[2] = 0;
	}

//
// calculate view angle kicks
//
	ent = &cl_entities[cl.viewentity];

	VectorSubtract (from, ent->origin, from);
	VectorNormalizeFast (from);

	AngleVectors (ent->angles, forward, right, up);

	side = DotProduct (from, right);
	v_dmg_roll = count*side*v_kickroll.value;

	side = DotProduct (from, forward);
	v_dmg_pitch = count*side*v_kickpitch.value;

	v_dmg_time = v_kicktime.value;

	/* Gamepad rumble on damage — scale intensity by damage amount */
	{
		float intensity = count / 80.0f;
		if (intensity > 1.0f) intensity = 1.0f;
		IN_GPRumble (intensity, intensity * 0.6f, (unsigned int)(100 + count * 2));
	}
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

/*
=============
V_SetContentsColor

Underwater, lava, etc each has a color shift
=============
*/
void V_SetContentsColor (int contents)
{
	switch (contents)
	{
	case CONTENTS_EMPTY:
	case CONTENTS_SOLID:
		cl.cshifts[CSHIFT_CONTENTS] = cshift_empty;
		break;
	case CONTENTS_LAVA:
		cl.cshifts[CSHIFT_CONTENTS] = cshift_lava;
		break;
	case CONTENTS_SLIME:
		cl.cshifts[CSHIFT_CONTENTS] = cshift_slime;
		break;
	default:
		switch ((int)r_watercolor.value)
		{
		case 1: /* blue */
			cl.cshifts[CSHIFT_CONTENTS].destcolor[0] = 30;
			cl.cshifts[CSHIFT_CONTENTS].destcolor[1] = 60;
			cl.cshifts[CSHIFT_CONTENTS].destcolor[2] = 120;
			cl.cshifts[CSHIFT_CONTENTS].percent = 128;
			break;
		case 2: /* green */
			cl.cshifts[CSHIFT_CONTENTS].destcolor[0] = 20;
			cl.cshifts[CSHIFT_CONTENTS].destcolor[1] = 100;
			cl.cshifts[CSHIFT_CONTENTS].destcolor[2] = 50;
			cl.cshifts[CSHIFT_CONTENTS].percent = 128;
			break;
		case 3: /* clear (minimal tint) */
			cl.cshifts[CSHIFT_CONTENTS].destcolor[0] = 1;
			cl.cshifts[CSHIFT_CONTENTS].destcolor[1] = 1;
			cl.cshifts[CSHIFT_CONTENTS].destcolor[2] = 1;
			cl.cshifts[CSHIFT_CONTENTS].percent = 1;
			break;
		default: /* classic brown */
			cl.cshifts[CSHIFT_CONTENTS] = cshift_water;
			break;
		}
	}
}

/*
=============
V_CalcPowerupCshift
=============
*/
/* Quake's player code: Quake's four powerup tints from cl.items, as Ironwail
 * Quake/view.c V_CalcPowerupCshift (origin/master d5979e289c78) has them.
 * #997 */
static void V_CalcQuakePowerupCshift (void)
{
	cshift_t	*cs = &cl.cshifts[CSHIFT_POWERUP];

	if (cl.items & IT_QUAD)
	{
		cs->destcolor[0] = 0;
		cs->destcolor[1] = 0;
		cs->destcolor[2] = 255;
		cs->percent = 30;
	}
	else if (cl.items & IT_SUIT)
	{
		cs->destcolor[0] = 0;
		cs->destcolor[1] = 255;
		cs->destcolor[2] = 0;
		cs->percent = 20;
	}
	else if (cl.items & IT_INVISIBILITY)
	{
		cs->destcolor[0] = 100;
		cs->destcolor[1] = 100;
		cs->destcolor[2] = 100;
		cs->percent = 100;
	}
	else if (cl.items & IT_INVULNERABILITY)
	{
		cs->destcolor[0] = 255;
		cs->destcolor[1] = 255;
		cs->destcolor[2] = 0;
		cs->percent = 30;
	}
	else
		cs->percent = 0;
}

static void V_CalcPowerupCshift(void)
{
	if (cl.stats[STAT_QUAKEHUD])
	{
		V_CalcQuakePowerupCshift ();
		return;
	}
	if ((int)cl.v.artifact_active&ARTFLAG_DIVINE_INTERVENTION)
	{
		cl.cshifts[CSHIFT_BONUS].destcolor[0] = 255;
		cl.cshifts[CSHIFT_BONUS].destcolor[1] = 255;
		cl.cshifts[CSHIFT_BONUS].destcolor[2] = 255;
		cl.cshifts[CSHIFT_BONUS].percent = 256;
	}

	if ((int)cl.v.artifact_active&ARTFLAG_FROZEN)
	{
		cl.cshifts[CSHIFT_POWERUP].destcolor[0] = 20;
		cl.cshifts[CSHIFT_POWERUP].destcolor[1] = 70;
		cl.cshifts[CSHIFT_POWERUP].destcolor[2] = 255;
		cl.cshifts[CSHIFT_POWERUP].percent = 65;
	}
	else if ((int)cl.v.artifact_active&ARTFLAG_STONED)
	{
		cl.cshifts[CSHIFT_POWERUP].destcolor[0] = 205;
		cl.cshifts[CSHIFT_POWERUP].destcolor[1] = 205;
		cl.cshifts[CSHIFT_POWERUP].destcolor[2] = 205;
		//cl.cshifts[CSHIFT_POWERUP].percent = 80;
		cl.cshifts[CSHIFT_POWERUP].percent = 11000;
	}
	else if ((int)cl.v.artifact_active&ART_INVISIBILITY)
	{
		cl.cshifts[CSHIFT_POWERUP].destcolor[0] = 100;
		cl.cshifts[CSHIFT_POWERUP].destcolor[1] = 100;
		cl.cshifts[CSHIFT_POWERUP].destcolor[2] = 100;
		cl.cshifts[CSHIFT_POWERUP].percent = 100;
	}
	else if ((int)cl.v.artifact_active&ART_INVINCIBILITY)
	{
		cl.cshifts[CSHIFT_POWERUP].destcolor[0] = 255;
		cl.cshifts[CSHIFT_POWERUP].destcolor[1] = 255;
		cl.cshifts[CSHIFT_POWERUP].destcolor[2] = 0;
		cl.cshifts[CSHIFT_POWERUP].percent = 30;
	}
	else
	{
		cl.cshifts[CSHIFT_POWERUP].percent = 0;
	}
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
	float	r, g, b, a, a2;
	int		j;

	r = 0;
	g = 0;
	b = 0;
	a = 0;

	for (j = 0; j < NUM_CSHIFTS; j++)
	{
		if (cl.cshifts[j].percent > 10000)
		{ // Set percent for grayscale
			cl.cshifts[j].percent = 80;
		}

		a2 = cl.cshifts[j].percent / 255.0;
		if (cshiftpercent[j])
			a2 *= cshiftpercent[j]->value / 100.0;

		if (a2 <= 0)
			continue;

		a = a + a2*(1-a);
	//	Con_Printf ("j:%i a:%f\n", j, a);
		a2 = a2/a;
		r = r*(1-a2) + cl.cshifts[j].destcolor[0]*a2;
		g = g*(1-a2) + cl.cshifts[j].destcolor[1]*a2;
		b = b*(1-a2) + cl.cshifts[j].destcolor[2]*a2;
	}

	v_blend[0] = r / 255.0;
	v_blend[1] = g / 255.0;
	v_blend[2] = b / 255.0;
	v_blend[3] = a;
	if (v_blend[3] > 1)
		v_blend[3] = 1;
	else if (v_blend[3] < 0)
		v_blend[3] = 0;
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
	int		i, j;
	unsigned int	t;

	if (cls.state == ca_active)
		V_CalcPowerupCshift ();

	for (i = 0; i < NUM_CSHIFTS; i++)
	{
		if (cl.cshifts[i].percent != cl.prev_cshifts[i].percent)
			cl.prev_cshifts[i].percent = cl.cshifts[i].percent;

		for (j = 0; j < 3; j++)
		{
			if (cl.cshifts[i].destcolor[j] != cl.prev_cshifts[i].destcolor[j])
				cl.prev_cshifts[i].destcolor[j] = cl.cshifts[i].destcolor[j];
		}
	}

	// drop the damage value
	cl.cshifts[CSHIFT_DAMAGE].percent -= host_frametime * 150;
	if (cl.cshifts[CSHIFT_DAMAGE].percent <= 0)
		cl.cshifts[CSHIFT_DAMAGE].percent = 0;

	// drop the bonus value
	cl.cshifts[CSHIFT_BONUS].percent -= host_frametime * 100;
	if (cl.cshifts[CSHIFT_BONUS].percent <= 0)
		cl.cshifts[CSHIFT_BONUS].percent = 0;

	if (v_gamma.flags & CVAR_CHANGED)
	{
		if (v_gamma.value > 1.0 || v_gamma.value < (1.0 / GAMMA_MAX))
			Cvar_SetQuick (&v_gamma, "1");
		v_gamma.flags &= ~CVAR_CHANGED;
		vid.recalc_refdef = 1;
		BuildGammaTable (v_gamma.value);
		for (i = 0; i < 256; i++)
		{
			t = gammatable[i] << 8;
			ramps[0][i] = t;
			ramps[1][i] = t;
			ramps[2][i] = t;
		}
		VID_ShiftPalette(NULL);
	}
}

#else	/* !GLQUAKE */

void V_UpdatePalette (void)
{
	int		i, j;
	qboolean	is_new;
	qboolean	master_changed;
	double		master = gl_cshiftpercent.value;
	byte	*basepal, *newpal;
	byte	pal[768];
	int		weight[NUM_CSHIFTS];
	int		active[NUM_CSHIFTS], nactive = 0;
	int		r, g, b;

	if (cls.state == ca_active)
		V_CalcPowerupCshift ();

	// drop the damage value
	cl.cshifts[CSHIFT_DAMAGE].percent -= host_frametime * 150;
	if (cl.cshifts[CSHIFT_DAMAGE].percent <= 0)
		cl.cshifts[CSHIFT_DAMAGE].percent = 0;

	// drop the bonus value
	cl.cshifts[CSHIFT_BONUS].percent -= host_frametime * 100;
	if (cl.cshifts[CSHIFT_BONUS].percent <= 0)
		cl.cshifts[CSHIFT_BONUS].percent = 0;

	if (!gl_polyblend.integer || !(master > 0))
		master = 0;
	else if (master > 100)
		master = 100;
	master_changed = ((gl_polyblend.flags | gl_cshiftpercent.flags) & CVAR_CHANGED) != 0;
	gl_polyblend.flags &= ~CVAR_CHANGED;
	gl_cshiftpercent.flags &= ~CVAR_CHANGED;
	is_new = false;

	for (i = 0; i < NUM_CSHIFTS; i++)
	{
		if (master_changed && (cl.cshifts[i].percent || cl.prev_cshifts[i].percent))
			is_new = true;
		if (cshiftpercent[i] && (cshiftpercent[i]->flags & CVAR_CHANGED))
		{
			cshiftpercent[i]->flags &= ~CVAR_CHANGED;
			if (master && cl.cshifts[i].percent)
				is_new = true;
		}
		if (cl.cshifts[i].percent != cl.prev_cshifts[i].percent)
		{
			if (master)
				is_new = true;
			cl.prev_cshifts[i].percent = cl.cshifts[i].percent;
		}
		for (j = 0; j < 3; j++)
		{
			/* v_cshift accepts arbitrary channel values. */
			int color = CLAMP (0, cl.cshifts[i].destcolor[j], 255);
			if (color != cl.prev_cshifts[i].destcolor[j])
			{
				if (master)
					is_new = true;
				cl.prev_cshifts[i].destcolor[j] = color;
			}
		}
	}

	if ((v_gamma.flags | v_contrast.flags) & CVAR_CHANGED)
	{
		if (!(v_gamma.value >= 1.0 / GAMMA_MAX && v_gamma.value <= 1.0))
			Cvar_SetQuick (&v_gamma, "1");
		if (v_gamma.flags & CVAR_CHANGED)
			vid.recalc_refdef = 1;		// force a surface cache flush
		v_gamma.flags &= ~CVAR_CHANGED;
		v_contrast.flags &= ~CVAR_CHANGED;
		BuildGammaTable (v_gamma.value);
		is_new = true;
	}

	if (!is_new)
		return;

	if (!master)
	{
		for (i = 0; i < 768; i++)
			pal[i] = gammatable[host_basepal[i]];
		VID_ShiftPalette (pal);
		return;
	}

	/* Scale after decay, never the stored flash or the grayscale marker.
	 * Bound the 8-bit fixed-point mix before converting to int. */
	for (i = 0; i < NUM_CSHIFTS; i++)
	{
		int percent = cl.cshifts[i].percent;
		double amount = percent > 10000 ? 256 : percent;
		if (cshiftpercent[i])
			amount *= cshiftpercent[i]->value / 100.0;
		weight[i] = !(amount > 0) ? 0 : amount >= 256 ? 256 : (int)amount;
		if (weight[i])
			active[nactive++] = i;
	}

	basepal = host_basepal;
	newpal = pal;

	for (i = 0; i < 256; i++)
	{
		r = basepal[0];
		g = basepal[1];
		b = basepal[2];

		for (j = 0; j < nactive; j++)
		{
			int dr, dg, db;
			int shift = active[j];
			if (cl.cshifts[shift].percent > 10000)
				dr = dg = db = (r*76 + g*141 + b*38) / 256;
			else
			{
				dr = cl.prev_cshifts[shift].destcolor[0];
				dg = cl.prev_cshifts[shift].destcolor[1];
				db = cl.prev_cshifts[shift].destcolor[2];
			}
			r += (weight[shift] * (dr - r)) >> 8;
			g += (weight[shift] * (dg - g)) >> 8;
			b += (weight[shift] * (db - b)) >> 8;
		}

		/* Fade the combined result, including grayscale, before gamma. */
		if (master < 100)
		{
			r = (basepal[0] * (100 - master) + r * master) / 100;
			g = (basepal[1] * (100 - master) + g * master) / 100;
			b = (basepal[2] * (100 - master) + b * master) / 100;
		}
		basepal += 3;

		newpal[0] = gammatable[r];
		newpal[1] = gammatable[g];
		newpal[2] = gammatable[b];
		newpal += 3;
	}

	VID_ShiftPalette (pal);
}
#endif	/* !GLQUAKE */


/*
==============================================================================

VIEW RENDERING

==============================================================================
*/

static float angledelta (float a)
{
	a = anglemod(a);
	if (a > 180)
		a -= 360;
	return a;
}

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
CalcGunAngle
==================
*/
static void CalcGunAngle (void)
{
	float	yaw, pitch, move;
	static float oldyaw = 0;
	static float oldpitch = 0;

	yaw = r_refdef.viewangles[YAW];
	pitch = -r_refdef.viewangles[PITCH];

	yaw = angledelta(yaw - r_refdef.viewangles[YAW]) * 0.4;
	if (yaw > 10)
		yaw = 10;
	else if (yaw < -10)
		yaw = -10;
	pitch = angledelta(-pitch - r_refdef.viewangles[PITCH]) * 0.4;
	if (pitch > 10)
		pitch = 10;
	else if (pitch < -10)
		pitch = -10;
	move = host_frametime * 20;
	if (yaw > oldyaw)
	{
		if (oldyaw + move < yaw)
			yaw = oldyaw + move;
	}
	else
	{
		if (oldyaw - move > yaw)
			yaw = oldyaw - move;
	}

	if (pitch > oldpitch)
	{
		if (oldpitch + move < pitch)
			pitch = oldpitch + move;
	}
	else
	{
		if (oldpitch - move > pitch)
			pitch = oldpitch - move;
	}

	oldyaw = yaw;
	oldpitch = pitch;

	cl.viewent.angles[YAW] = r_refdef.viewangles[YAW] + yaw;
	cl.viewent.angles[PITCH] = - (r_refdef.viewangles[PITCH] + pitch);

	if (v_idlescale.value == 0)
		return;

	cl.viewent.angles[ROLL] -= v_idlescale.value * q_sinrad(cl.time*v_iroll_cycle.value) * v_iroll_level.value;
	cl.viewent.angles[PITCH] -= v_idlescale.value * q_sinrad(cl.time*v_ipitch_cycle.value) * v_ipitch_level.value;
	cl.viewent.angles[YAW] -= v_idlescale.value * q_sinrad(cl.time*v_iyaw_cycle.value) * v_iyaw_level.value;
}

/*
==============
V_BoundOffsets
==============
*/
static void V_BoundOffsets (void)
{
	entity_t	*ent;

	ent = &cl_entities[cl.viewentity];

	// absolutely bound refresh reletive to entity clipping hull
	// so the view can never be inside a solid wall

	if (r_refdef.vieworg[0] < ent->origin[0] - 14)
		r_refdef.vieworg[0] = ent->origin[0] - 14;
	else if (r_refdef.vieworg[0] > ent->origin[0] + 14)
		r_refdef.vieworg[0] = ent->origin[0] + 14;

	if (r_refdef.vieworg[1] < ent->origin[1] - 14)
		r_refdef.vieworg[1] = ent->origin[1] - 14;
	else if (r_refdef.vieworg[1] > ent->origin[1] + 14)
		r_refdef.vieworg[1] = ent->origin[1] + 14;

	if (r_refdef.vieworg[2] < ent->origin[2] - 0)
		r_refdef.vieworg[2] = ent->origin[2] - 0;
	else if (r_refdef.vieworg[2] > ent->origin[2] + 86)
		r_refdef.vieworg[2] = ent->origin[2] + 86;
}

/*
==============
V_AddIdle

Idle swaying
==============
*/
static void V_AddIdle (void)
{
	if (v_idlescale.value == 0)
		return;

	r_refdef.viewangles[ROLL] += v_idlescale.value * q_sinrad(cl.time*v_iroll_cycle.value) * v_iroll_level.value;
	r_refdef.viewangles[PITCH] += v_idlescale.value * q_sinrad(cl.time*v_ipitch_cycle.value) * v_ipitch_level.value;
	r_refdef.viewangles[YAW] += v_idlescale.value * q_sinrad(cl.time*v_iyaw_cycle.value) * v_iyaw_level.value;
}


/*
==============
V_CalcViewRoll

Roll is induced by movement and damage
==============
*/
static void V_CalcViewRoll (void)
{
	float		side;

	side = V_CalcRoll (cl_entities[cl.viewentity].angles, cl.velocity);
	r_refdef.viewangles[ROLL] += side;

	if (v_dmg_time > 0)
	{
		r_refdef.viewangles[ROLL] += v_dmg_time / v_kicktime.value * v_dmg_roll;
		r_refdef.viewangles[PITCH] += v_dmg_time / v_kicktime.value * v_dmg_pitch;
		v_dmg_time -= host_frametime;
	}

	if (cl.v.health <= 0)
	{
		r_refdef.viewangles[ROLL] = 80;	// dead view angle
		return;
	}
}


/*
==================
V_CalcIntermissionRefdef

==================
*/
static void V_CalcIntermissionRefdef (void)
{
	entity_t	*ent, *view;
	float		old;

	// ent is the player model (visible when out of body)
	ent = &cl_entities[cl.viewentity];
	// view is the weapon model (only visible from inside body)
	view = &cl.viewent;

	VectorCopy (ent->origin, r_refdef.vieworg);
	VectorCopy (ent->angles, r_refdef.viewangles);
	view->model = NULL;
	r_refdef.vieworg[2] += cl.crouch;

	// always idle in intermission
	old = v_idlescale.value;
	v_idlescale.value = 1;
	V_AddIdle ();
	v_idlescale.value = old;
}

/*
==================
V_CalcRefdef

==================
*/
static void V_CalcRefdef (void)
{
	entity_t	*ent, *view;
	int			i;
	vec3_t		forward, right, up;
	vec3_t		angles;
	float		bob;
	static float oldz = 0;

	if (!cl.v.cameramode)
	{
		V_DriftPitch ();
		V_DriftRoll ();
	}

	// ent is the player model (visible when out of body)
	ent = &cl_entities[cl.viewentity];
	// view is the weapon model (only visible from inside body)
	view = &cl.viewent;

	// transform the view offset by the model's matrix to get the
	// offset from model origin for the view

	// the model should face the view dir
	ent->angles[YAW] = cl.viewangles[YAW];
	ent->angles[PITCH] = -cl.viewangles[PITCH];

	if (cl.v.movetype != MOVETYPE_FLY)
		bob = V_CalcBob ();
	else  // no bobbing when you fly
		bob = 1;

	// refresh position (interpolated by CL_RelinkEntities every frame)
	VectorCopy (ent->origin, r_refdef.vieworg);

	// smooth viewheight transitions (crouch/uncrouch)
	if (cl.crouch != cl.viewheight)
	{
		float step = host_frametime * 150;	// 150 units/sec
		if (cl.crouch > cl.viewheight)
		{
			cl.crouch -= step;
			if (cl.crouch < cl.viewheight)
				cl.crouch = cl.viewheight;
		}
		else
		{
			cl.crouch += step;
			if (cl.crouch > cl.viewheight)
				cl.crouch = cl.viewheight;
		}
	}
	r_refdef.vieworg[2] += cl.crouch + bob;

	// never let it sit exactly on a node line, because a water plane can
	// dissapear when viewed with the eye exactly on it.
	// the server protocol only specifies to 1/16 pixel, so add 1/32 in
	// each axis
	r_refdef.vieworg[0] += 1.0/32;
	r_refdef.vieworg[1] += 1.0/32;
	r_refdef.vieworg[2] += 1.0/32;

	VectorCopy (cl.viewangles, r_refdef.viewangles);
	V_CalcViewRoll ();
	V_AddIdle ();

	// offsets
	angles[PITCH] = -ent->angles[PITCH];	// because entity pitches are
						//  actually backward
	angles[YAW] = ent->angles[YAW];
	angles[ROLL] = ent->angles[ROLL];

	AngleVectors (angles, forward, right, up);

	for (i = 0; i < 3; i++)
		r_refdef.vieworg[i] += scr_ofsx.value*forward[i]
					+ scr_ofsy.value*right[i]
					+ scr_ofsz.value*up[i];

	V_BoundOffsets ();

	// set up gun position
	VectorCopy (cl.viewangles, view->angles);

	CalcGunAngle ();

	VectorCopy (ent->origin, view->origin);
	view->origin[2] += cl.crouch;

	for (i = 0; i < 3; i++)
	{
		view->origin[i] += forward[i]*bob*0.4;
//		view->origin[i] += right[i]*bob*0.4;
//		view->origin[i] += up[i]*bob*0.8;
	}

	view->origin[2] += bob;

	// fudge position around to keep amount of weapon visible
	// roughly equal with different FOV
#if 0
	if (cl.model_precache[cl.stats[STAT_WEAPON]] && strcmp (cl.model_precache[cl.stats[STAT_WEAPON]]->name,  "progs/v_shot2.mdl"))
#endif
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
	if (v_gunkick.value == 1)		/* vanilla kick */
		VectorAdd (r_refdef.viewangles, cl.punchangle, r_refdef.viewangles);
	else if (v_gunkick.value == 2)		/* blended kick */
	{
		float	punchblend = (float)((cl.time - cl.punchtime) / 0.1);
		int	i;

		if (punchblend < 0.0f)
			punchblend = 0.0f;
		if (punchblend > 1.0f)
			punchblend = 1.0f;

		for (i = 0; i < 3; i++)
			r_refdef.viewangles[i] += v_punchangles[1][i] +
				(v_punchangles[0][i] - v_punchangles[1][i]) * punchblend;
	}
	/* v_gunkick 0 adds nothing.  uhexen2-g7a9 */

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
		Chase_Update ();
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
		V_CalcIntermissionRefdef ();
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
/* Demo rewind (cl_demo.c, GitHub #76): the damage kick and punch a message
 * sets, and the empty-contents shift a stuffed v_cshift sets. */
void V_SaveState (demostate_t *s)
{
	DemoState_Put (s, &v_dmg_time, sizeof(v_dmg_time));
	DemoState_Put (s, &v_dmg_roll, sizeof(v_dmg_roll));
	DemoState_Put (s, &v_dmg_pitch, sizeof(v_dmg_pitch));
	DemoState_Put (s, v_punchangles, sizeof(v_punchangles));
	DemoState_Put (s, &cshift_empty, sizeof(cshift_empty));
}

void V_RestoreState (const byte **cur)
{
	DemoState_Get (cur, &v_dmg_time, sizeof(v_dmg_time));
	DemoState_Get (cur, &v_dmg_roll, sizeof(v_dmg_roll));
	DemoState_Get (cur, &v_dmg_pitch, sizeof(v_dmg_pitch));
	DemoState_Get (cur, v_punchangles, sizeof(v_punchangles));
	DemoState_Get (cur, &cshift_empty, sizeof(cshift_empty));
}

void V_Init (void)
{
	unsigned int	i;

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

/* no gamma yet */
	for (i = 0; i < 256; i++)
	{
		gammatable[i] = i;
#ifdef	GLQUAKE
		ramps[0][i] = i << 8;
		ramps[1][i] = i << 8;
		ramps[2][i] = i << 8;
#endif
	}
}

