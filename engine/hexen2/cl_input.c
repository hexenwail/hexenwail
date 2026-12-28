/*
 * cl.input.c -- builds an intended movement command to send to the server
 *
 * Quake is a trademark of Id Software, Inc., (c) 1996 Id Software, Inc.
 * All rights reserved.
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
_Static_assert(key_game == 0 && K_MWHEELUP == 203 && K_MWHEELDOWN == 204, "button inputs");
float *const cl_wheel_pitch = &cl.wheel_pitch;
extern kbutton_t in_left, in_right, in_forward, in_back, in_up, in_down;
extern kbutton_t in_lookup, in_lookdown, in_moveleft, in_moveright;
extern float CL_KeyState (kbutton_t *button);
extern void CL_InitButtons (void);


//==========================================================================

cvar_t	cl_upspeed = {"cl_upspeed", "200", CVAR_NONE};
cvar_t	cl_forwardspeed = {"cl_forwardspeed", "200", CVAR_ARCHIVE};
cvar_t	cl_backspeed = {"cl_backspeed", "200", CVAR_ARCHIVE};
cvar_t	cl_sidespeed = {"cl_sidespeed", "225", CVAR_NONE};

/* Raven's CL_BaseMove hardcodes the side and back speeds, so these two are
 * never read.  Making them live would change Hexen II movement; a Quake
 * habit like `cl_sidespeed 350` should at least hear that it did nothing.
 * #1273 */
void CL_FixedSpeedChanged (cvar_t *var)
{
	if (!Cvar_HasValue (var, var->default_string))
		Con_Printf ("%s has no effect in Hexen II; movement speeds are fixed\n", var->name);
}
cvar_t	cl_movespeedkey = {"cl_movespeedkey", "2.0", CVAR_NONE};
cvar_t	cl_alwaysrun = {"cl_alwaysrun", "0", CVAR_ARCHIVE};	/* 1 = always run; +speed acts as slow key */
cvar_t	cl_maxpitch = {"cl_maxpitch", "80", CVAR_ARCHIVE};	/* max look-down pitch (degrees) */
cvar_t	cl_minpitch = {"cl_minpitch", "-70", CVAR_ARCHIVE};	/* min look-up pitch (degrees) */
static cvar_t	m_fullangles = {"m_fullangles", "0", CVAR_ARCHIVE};
static cvar_t	m_accel = {"m_accel", "0", CVAR_ARCHIVE};
static cvar_t	m_accelscale = {"m_accelscale", "1", CVAR_ARCHIVE};
cvar_t	cl_yawspeed = {"cl_yawspeed", "140", CVAR_NONE};
cvar_t	cl_pitchspeed = {"cl_pitchspeed", "150", CVAR_NONE};
cvar_t	cl_anglespeedkey = {"cl_anglespeedkey", "1.5", CVAR_NONE};
/* Degrees of pitch one wheel notch is worth when +lookup / +lookdown are bound
 * to MWHEELUP / MWHEELDOWN.  The wheel has no held state -- it delivers a down
 * and an up in the same instant -- so cl_pitchspeed, which is degrees per
 * second of holding a key, has nothing to work with.  Ironwail's answer is to
 * bank an amount on the release and pay it out over the following frames at
 * cl_pitchspeed, so the wheel and the keyboard feel like the same control.
 * Name and default (5) verbatim.
 *
 * Zero does NOT make the wheel inert, here or upstream, and that is worth
 * knowing before someone reports it as broken.  A notch is a press and a
 * release inside one frame, which CL_KeyState scores 0.25, so the ordinary
 * held-look path still turns the view by 0.25 * frametime * cl_pitchspeed --
 * measured at about a degree per notch on the headless box.  cl_mwheelpitch
 * controls the banked amount on top of that; unbind the wheel to make it do
 * nothing at all.  uhexen2-a5nn.34 */
cvar_t	cl_mwheelpitch = {"cl_mwheelpitch", "5", CVAR_ARCHIVE};

/* All look sources use the same limits. Full angles temporarily overrides
 * the player's custom range without changing either archived setting. */
void CL_ClampPitch (void)
{
	float	upper = m_fullangles.value ? 90.0f : cl_maxpitch.value;
	float	lower = m_fullangles.value ? -90.0f : cl_minpitch.value;

	if (cl.viewangles[PITCH] > upper)
		cl.viewangles[PITCH] = upper;
	if (cl.viewangles[PITCH] < lower)
		cl.viewangles[PITCH] = lower;
}

/* jsHexen2 adds speed to sensitivity, measured from this frame's raw
 * travel, not the filtered delta. At zero frame time it uses distance. */
float CL_MouseAccel (int mx, int my)
{
	double	speed;

	if (!m_accel.value || !m_accelscale.value)
		return 0;

	speed = sqrt ((double)mx * mx + (double)my * my);
	if (host_frametime > 0)
		speed /= 200.0 * host_frametime;
	return (float)(speed * m_accelscale.value);
}

/*
================
CL_AdjustAngles

Moves the local angle positions
================
*/
void CL_AdjustAngles (void)
{
	float	speed;
	float	up, down;

	/* During intermission / cutscene the player has no control over
	 * the camera. Stop any in-flight pitch drift and skip all the
	 * +look* / +mlook bindings so the cinematic camera stays put.
	 * (Ironwail commit 0a6084a applies the same guard for Quake.) */
	if (cl.intermission)
	{
		V_StopPitchDrift ();
		return;
	}

	if ((in_speed.state & 1) ^ cl_alwaysrun.integer)
		speed = host_frametime * cl_anglespeedkey.value;
	else	speed = host_frametime;

	if (!(in_strafe.state & 1))
	{
		cl.viewangles[YAW] -= speed*cl_yawspeed.value*CL_KeyState (&in_right);
		cl.viewangles[YAW] += speed*cl_yawspeed.value*CL_KeyState (&in_left);
		cl.viewangles[YAW] = anglemod(cl.viewangles[YAW]);
	}
	if (in_klook.state & 1)
	{
		V_StopPitchDrift ();
		cl.viewangles[PITCH] -= speed*cl_pitchspeed.value * CL_KeyState (&in_forward);
		cl.viewangles[PITCH] += speed*cl_pitchspeed.value * CL_KeyState (&in_back);
	}

// FIXME: This is a cheap way of doing this, it belongs in V_CalcViewRoll
// but I don't see where I can get the yaw velocity.
	cl.idealroll = 0;
	if (cl.v.movetype == MOVETYPE_FLY)
	{
		if (CL_KeyState (&in_left) != 0)
			cl.idealroll = -10;
		else if (CL_KeyState (&in_right) != 0)
			cl.idealroll = 10;
	}

	up = CL_KeyState (&in_lookup);
	down = CL_KeyState(&in_lookdown);

	cl.viewangles[PITCH] -= speed*cl_pitchspeed.value * up;
	cl.viewangles[PITCH] += speed*cl_pitchspeed.value * down;

	if (up || down || cl.wheel_pitch)
		V_StopPitchDrift ();

	/* Pay out whatever the wheel banked, at the same rate a held key turns,
	 * so a notch is a short smooth sweep rather than a snap. */
	if (cl.wheel_pitch)
	{
		float	delta = speed*cl_pitchspeed.value;

		if (cl.wheel_pitch > 0.0f)
		{
			cl.viewangles[PITCH] += (delta < cl.wheel_pitch) ? delta : cl.wheel_pitch;
			cl.wheel_pitch -= delta;
			if (cl.wheel_pitch < 0.0f)
				cl.wheel_pitch = 0.0f;
		}
		else
		{
			cl.viewangles[PITCH] -= (delta < -cl.wheel_pitch) ? delta : -cl.wheel_pitch;
			cl.wheel_pitch += delta;
			if (cl.wheel_pitch > 0.0f)
				cl.wheel_pitch = 0.0f;
		}
	}

	CL_ClampPitch ();

	if (cl.viewangles[ROLL] > 50)
		cl.viewangles[ROLL] = 50;
	if (cl.viewangles[ROLL] < -50)
		cl.viewangles[ROLL] = -50;
}

/*
================
CL_BaseMove

Send the intended movement message to the server
================
*/
void CL_BaseMove (usercmd_t *cmd)
{
	if (cls.signon != SIGNONS)
		return;
	if (cl.v.cameramode)	// stuck in a different camera so don't move
	{
		memset (cmd, 0, sizeof(*cmd));
		return;
	}

	// CL_AdjustAngles is now called every render frame from host.c

	memset (cmd, 0, sizeof(*cmd));

	if (in_strafe.state & 1)
	{
//		cmd->sidemove += cl_sidespeed.value * CL_KeyState (&in_right);
//		cmd->sidemove -= cl_sidespeed.value * CL_KeyState (&in_left);
		cmd->sidemove += 225 * CL_KeyState (&in_right);
		cmd->sidemove -= 225 * CL_KeyState (&in_left);
	}

//	cmd->sidemove += cl_sidespeed.value * CL_KeyState (&in_moveright);
//	cmd->sidemove -= cl_sidespeed.value * CL_KeyState (&in_moveleft);
	cmd->sidemove += 225 * CL_KeyState (&in_moveright);
	cmd->sidemove -= 225 * CL_KeyState (&in_moveleft);

	cmd->upmove += cl_upspeed.value * CL_KeyState (&in_up);
	cmd->upmove -= cl_upspeed.value * CL_KeyState (&in_down);

	if (! (in_klook.state & 1))
	{
//		cmd->forwardmove += cl_forwardspeed.value * CL_KeyState (&in_forward);
		cmd->forwardmove += 200 * CL_KeyState (&in_forward);
//		cmd->forwardmove -= cl_backspeed.value * CL_KeyState (&in_back);
		cmd->forwardmove -= 200 * CL_KeyState (&in_back);
	}

// adjust for speed key; with cl_alwaysrun enabled, +speed acts as slow key
	if ( ((in_speed.state & 1) ^ cl_alwaysrun.integer)
					     && (cl.v.hasted <= 1) )
	{
		cmd->forwardmove *= cl_movespeedkey.value;
		cmd->sidemove *= cl_movespeedkey.value;
		cmd->upmove *= cl_movespeedkey.value;
	}

// Hasted player?
	if (cl.v.hasted)
	{
		cmd->forwardmove = cmd->forwardmove * cl.v.hasted;
		cmd->sidemove = cmd->sidemove * cl.v.hasted;
		cmd->upmove = cmd->upmove * cl.v.hasted;
	}

	cmd->lightlevel = cl.light_level;
}

_Static_assert(clc_frame == 6 && clc_move == 3, "movement packet opcodes");
const struct {
	int *messages;
	const qboolean *playback;
	struct qsocket_s *const *socket;
	const byte *reference, *sequence;
	const double *timestamp;
	const vec3_t *angles;
} CL_MoveFields = {
	&cl.movemessages, &cls.demoplayback, &cls.netcon,
	&cl.reference_frame, &cl.current_sequence, cl.mtime, &cl.viewangles
};
extern int CL_TransmitMove (const usercmd_t *cmd, int buttons, int impulse);

void CL_SendMove (const usercmd_t *cmd)
{
	int bits;

	cl.cmd = *cmd;
	bits = CL_GetButtonBits (NULL);
	if (CL_TransmitMove (cmd, bits, CL_GetImpulse ()) == -1)
	{
		Con_Printf ("%s: lost server connection\n", __thisfunc__);
		CL_Disconnect ();
	}
}


/*
============
CL_InitInput
============
*/
void CL_InitInput (void)
{
	Cvar_RegisterVariable (&m_fullangles);
	Cvar_RegisterVariable (&m_accel);
	Cvar_RegisterVariable (&m_accelscale);
	CL_InitButtons ();
}
