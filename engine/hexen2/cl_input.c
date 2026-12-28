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
cvar_t	m_fullangles = {"m_fullangles", "0", CVAR_ARCHIVE};
cvar_t	m_accel = {"m_accel", "0", CVAR_ARCHIVE};
cvar_t	m_accelscale = {"m_accelscale", "1", CVAR_ARCHIVE};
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

_Static_assert(SIGNONS == 4 && MOVETYPE_FLY == 5, "keyboard movement");
const struct {
	vec3_t *angles;
	float *roll;
	const float *movetype, *haste;
	const int *camera, *intermission, *light, *signon;
} CL_Motion = {
	&cl.viewangles, &cl.idealroll, &cl.v.movetype, &cl.v.hasted,
	&cl.v.cameramode, &cl.intermission, &cl.light_level, &cls.signon
};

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
