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
#include "cl_muzzle.h"

/*
===============================================================================

KEY BUTTONS

Continuous button event tracking is complicated by the fact that two different
input sources (say, mouse button 1 and the control key) can both press the
same button, but the button should only be released when both of the
pressing key have been released.

When a key event issues a button command (+forward, +attack, etc), it appends
its key number as a parameter to the command so it can be matched up with
the release.

state bit 0 is the current state of the key
state bit 1 is edge triggered on the up to down transition
state bit 2 is edge triggered on the down to up transition

===============================================================================
*/

kbutton_t	in_mlook, in_klook;
kbutton_t	in_left, in_right, in_forward, in_back;
kbutton_t	in_lookup, in_lookdown, in_moveleft, in_moveright;
kbutton_t	in_strafe, in_speed, in_use, in_jump, in_attack;
kbutton_t	in_up, in_down, in_crouch;
kbutton_t	in_infoplaque;

int		in_impulse;
qboolean	info_up = false;

static void KeyDown (kbutton_t *b)
{
	int		k;
	const char	*c;

	c = Cmd_Argv(1);
	if (c[0])
		k = atoi(c);
	else	k = -1;		// typed manually at the console for continuous down

	if (k == b->down[0] || k == b->down[1])
		return;		// repeating key

	if (!b->down[0])
		b->down[0] = k;
	else if (!b->down[1])
		b->down[1] = k;
	else
	{
		Con_Printf ("Three keys down for a button!\n");
		return;
	}

	if (b->state & 1)
		return;		// still down
	b->state |= 1 + 2;	// down + impulse down
}

static void KeyUp (kbutton_t *b)
{
	int		k;
	const char	*c;

	c = Cmd_Argv(1);
	if (c[0])
	{
		k = atoi(c);
	}
	else
	{ // typed manually at the console, assume for unsticking, so clear all
		b->down[0] = b->down[1] = 0;
		b->state = 4;	// impulse up
		return;
	}

	if (b->down[0] == k)
		b->down[0] = 0;
	else if (b->down[1] == k)
		b->down[1] = 0;
	else	return;		// key up without coresponding down (menu pass through)

	if (b->down[0] || b->down[1])
		return;		// some other key is still holding it down

	if (!(b->state & 1))
		return;		// still up (this should not happen)

	b->state &= ~1;		// now up
	b->state |= 4; 		// impulse up
}

static void IN_KLookDown (void)
{
	KeyDown(&in_klook);
}

static void IN_KLookUp (void)
{
	KeyUp(&in_klook);
}

qboolean CL_MouseLookActive (void)
{
	return ((in_mlook.state & 1) != 0) || (freelook.integer != 0);
}

/*
 * The BARE form of these -- no key number in argv(1) -- is not a key being
 * held.  It is either typed at the console or, far more often, the line
 * host.c used to append to config.cfg to persist mouselook before freelook
 * existed ("if mlook was down, keep it that way").
 *
 * Latching the button for it is what makes freelook impossible to add
 * naively: in_mlook.state would come up 1 on every existing player's config,
 * the Options row would draw ticked, and unticking it could not clear a key
 * that was never pressed.  Routing the bare form to the cvar instead makes
 * every such config migrate itself on first run -- freelook is archived, the
 * "+mlook" line is no longer written, and the setting is expressible and
 * reversible from then on.  uhexen2-a5nn.25
 */
static void IN_MLookDown (void)
{
	if (!Cmd_Argv(1)[0])
	{
		Cvar_SetQuick (&freelook, "1");
		return;
	}
	KeyDown(&in_mlook);
}

static void IN_MLookUp (void)
{
	if (!Cmd_Argv(1)[0])
		Cvar_SetQuick (&freelook, "0");
	/* KeyUp runs either way: the bare form is also the unstick path, and a
	 * key genuinely stuck down still has to clear. */
	KeyUp(&in_mlook);
	if (!CL_MouseLookActive() && lookspring.integer)
		V_StartPitchDrift();
}

static void IN_UpDown (void)
{
	KeyDown(&in_up);
}

static void IN_UpUp (void)
{
	KeyUp(&in_up);
}

static void IN_DownDown (void)
{
	KeyDown(&in_down);
}

static void IN_DownUp (void)
{
	KeyUp(&in_down);
}

static void IN_LeftDown (void)
{
	KeyDown(&in_left);
}

static void IN_LeftUp (void)
{
	KeyUp(&in_left);
}

static void IN_RightDown (void)
{
	KeyDown(&in_right);
}

static void IN_RightUp (void)
{
	KeyUp(&in_right);
}

static void IN_ForwardDown (void)
{
	KeyDown(&in_forward);
}

static void IN_ForwardUp (void)
{
	KeyUp(&in_forward);
}

static void IN_BackDown (void)
{
	KeyDown(&in_back);
}

static void IN_BackUp (void)
{
	KeyUp(&in_back);
}

static void IN_LookupDown (void)
{
	KeyDown(&in_lookup);
}

/*
================
IN_AccumMWheelPitch

Bank pitch for a wheel notch, on the key-up half of a +lookup / +lookdown pair.

Only for the wheel: bound to an ordinary key the same commands must keep
behaving as a held look, and a release there would otherwise add a kick on top
of the hold.  The key number arrives as the command's argument, the same one
KeyUp matches against b->down[], so this can tell the two cases apart.
================
*/
static void IN_AccumMWheelPitch (float amt)
{
	int	key;

	if (Key_GetDest() != key_game || Cmd_Argc() < 2)
		return;
	key = atoi (Cmd_Argv(1));
	if (key != K_MWHEELUP && key != K_MWHEELDOWN)
		return;

	cl.wheel_pitch += amt;
	if (cl.wheel_pitch < -90.0f)
		cl.wheel_pitch = -90.0f;
	else if (cl.wheel_pitch > 90.0f)
		cl.wheel_pitch = 90.0f;
}

static void IN_LookupUp (void)
{
	KeyUp(&in_lookup);
	IN_AccumMWheelPitch (-cl_mwheelpitch.value);
}

static void IN_LookdownDown (void)
{
	KeyDown(&in_lookdown);
}

static void IN_LookdownUp (void)
{
	KeyUp(&in_lookdown);
	IN_AccumMWheelPitch (cl_mwheelpitch.value);
}

static void IN_MoveleftDown (void)
{
	KeyDown(&in_moveleft);
}

static void IN_MoveleftUp (void)
{
	KeyUp(&in_moveleft);
}

static void IN_MoverightDown (void)
{
	KeyDown(&in_moveright);
}

static void IN_MoverightUp (void)
{
	KeyUp(&in_moveright);
}

static void IN_SpeedDown (void)
{
	KeyDown(&in_speed);
}

static void IN_SpeedUp (void)
{
	KeyUp(&in_speed);
}

static void IN_StrafeDown (void)
{
	KeyDown(&in_strafe);
}

static void IN_StrafeUp (void)
{
	KeyUp(&in_strafe);
}

static void IN_AttackDown (void)
{
	KeyDown(&in_attack);
}

static void IN_AttackUp (void)
{
	KeyUp(&in_attack);
}

static void IN_UseDown (void)
{
	KeyDown(&in_use);
}

static void IN_UseUp (void)
{
	KeyUp(&in_use);
}

static void IN_JumpDown (void)
{
	KeyDown(&in_jump);
}

static void IN_JumpUp (void)
{
	KeyUp(&in_jump);
}

static void IN_Impulse (void)
{
	in_impulse = atoi(Cmd_Argv(1));
}

static void IN_CrouchDown (void)
{
	if (Key_GetDest() == key_game)
	{
//		int state = in_crouch.state;
		KeyDown(&in_crouch);
//		if (!(state & 1) && (in_crouch.state & 1))
//			in_impulse = 22;
	}
}

static void IN_CrouchUp (void)
{
//	if (Key_GetDest() == key_game)
//	{
//		int state = in_crouch.state;
		KeyUp(&in_crouch);
//		if ((state & 1) && !(in_crouch.state & 1))
//			in_impulse = 22;
//	}
}

static void IN_infoPlaqueUp (void)
{
// lower the plaque
//	if (Key_GetDest() == key_game)
//	{
		info_up = false;
		KeyUp(&in_infoplaque);
//	}
}

static void IN_infoPlaqueDown (void)
{
// show the plaque
	if (Key_GetDest() == key_game)
	{
		info_up = true;
		KeyDown(&in_infoplaque);
	}
}

/*
===============
CL_KeyState

Returns 0.25 if a key was pressed and released during the frame,
0.5 if it was pressed and held
0 if held then released, and
1.0 if held for the entire time
===============
*/
static float CL_KeyState (kbutton_t *key)
{
	float		val;
	qboolean	impulsedown, impulseup, down;

	impulsedown = key->state & 2;
	impulseup = key->state & 4;
	down = key->state & 1;
	val = 0;

	if (impulsedown && !impulseup)
	{
		if (down)
			val = 0.5;	// pressed and held this frame
		else	val = 0;
	}
	if (impulseup && !impulsedown)
	{
		if (down)
			val = 0;
		else	val = 0;	// released this frame
	}
	if (!impulsedown && !impulseup)
	{
		if (down)
			val = 1.0;	// held the entire frame
		else	val = 0;	// up the entire frame
	}
	if (impulsedown && impulseup)
	{
		if (down)
			val = 0.75;	// released and re-pressed this frame
		else	val = 0.25;	// pressed and released this frame
	}

	key->state &= 1;		// clear impulses

	return val;
}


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


/* edges, if not NULL, gets the bits a press since the last call set: the
 * state bit cleared here, which a caller that may not send this sample has
 * to keep itself (HWCL_SendCmd, GitHub #659). */
int CL_GetButtonBits (int *edges)
{
	int bits = 0, e = 0;

	if (in_attack.state & 3)
	{
		bits |= 1;
		CL_Muzzle_Attack ();
	}
	if (in_attack.state & 2)
		e |= 1;
	in_attack.state &= ~2;
	if (in_jump.state & 3)
		bits |= 2;
	if (in_jump.state & 2)
		e |= 2;
	in_jump.state &= ~2;
	if (in_crouch.state & 1)
		bits |= 4;
	if (edges)
		*edges = e;
	return bits;
}

int CL_GetImpulse (void)
{
	int impulse = in_impulse;

	in_impulse = 0;
	return impulse;
}

/*
==============
CL_SendMove
==============
*/
void CL_SendMove (const usercmd_t *cmd)
{
	int	i, bits;
	sizebuf_t	buf;
	byte	data[128];

	SZ_Init (&buf, data, sizeof(data));

	cl.cmd = *cmd;

// send the movement message
	MSG_WriteByte (&buf, clc_frame);
	MSG_WriteByte (&buf, cl.reference_frame);
	MSG_WriteByte (&buf, cl.current_sequence);

	MSG_WriteByte (&buf, clc_move);

	MSG_WriteFloat (&buf, cl.mtime[0]);	// so server can get ping times

	for (i = 0; i < 3; i++)
		H2_WriteAngle (&buf, cl.viewangles[i], cl_protocol);

	MSG_WriteShort (&buf, cmd->forwardmove);
	MSG_WriteShort (&buf, cmd->sidemove);
	MSG_WriteShort (&buf, cmd->upmove);

// send button bits
	bits = CL_GetButtonBits (NULL);
	MSG_WriteByte (&buf, bits);
	MSG_WriteByte (&buf, CL_GetImpulse ());

// light level
	MSG_WriteByte (&buf, cmd->lightlevel);

// deliver the message
	if (cls.demoplayback)
		return;

// always dump the first two message, because it may
// contain leftover inputs from the last level
	if (++cl.movemessages <= 2)
		return;

	if (NET_SendUnreliableMessage (cls.netcon, &buf) == -1)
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

	Cmd_AddCommand ("+moveup",IN_UpDown);
	Cmd_AddCommand ("-moveup",IN_UpUp);
	Cmd_AddCommand ("+movedown",IN_DownDown);
	Cmd_AddCommand ("-movedown",IN_DownUp);
	Cmd_AddCommand ("+left",IN_LeftDown);
	Cmd_AddCommand ("-left",IN_LeftUp);
	Cmd_AddCommand ("+right",IN_RightDown);
	Cmd_AddCommand ("-right",IN_RightUp);
	Cmd_AddCommand ("+forward",IN_ForwardDown);
	Cmd_AddCommand ("-forward",IN_ForwardUp);
	Cmd_AddCommand ("+back",IN_BackDown);
	Cmd_AddCommand ("-back",IN_BackUp);
	Cmd_AddCommand ("+lookup", IN_LookupDown);
	Cmd_AddCommand ("-lookup", IN_LookupUp);
	Cmd_AddCommand ("+lookdown", IN_LookdownDown);
	Cmd_AddCommand ("-lookdown", IN_LookdownUp);
	Cmd_AddCommand ("+strafe", IN_StrafeDown);
	Cmd_AddCommand ("-strafe", IN_StrafeUp);
	Cmd_AddCommand ("+moveleft", IN_MoveleftDown);
	Cmd_AddCommand ("-moveleft", IN_MoveleftUp);
	Cmd_AddCommand ("+moveright", IN_MoverightDown);
	Cmd_AddCommand ("-moveright", IN_MoverightUp);
	Cmd_AddCommand ("+speed", IN_SpeedDown);
	Cmd_AddCommand ("-speed", IN_SpeedUp);
	Cmd_AddCommand ("+attack", IN_AttackDown);
	Cmd_AddCommand ("-attack", IN_AttackUp);
	Cmd_AddCommand ("+use", IN_UseDown);
	Cmd_AddCommand ("-use", IN_UseUp);
	Cmd_AddCommand ("+jump", IN_JumpDown);
	Cmd_AddCommand ("-jump", IN_JumpUp);
	Cmd_AddCommand ("impulse", IN_Impulse);
	Cmd_AddCommand ("+klook", IN_KLookDown);
	Cmd_AddCommand ("-klook", IN_KLookUp);
	Cmd_AddCommand ("+mlook", IN_MLookDown);
	Cmd_AddCommand ("-mlook", IN_MLookUp);

	Cmd_AddCommand ("+crouch", IN_CrouchDown);
	Cmd_AddCommand ("-crouch", IN_CrouchUp);

	Cmd_AddCommand ("+infoplaque", IN_infoPlaqueDown);
	Cmd_AddCommand ("-infoplaque", IN_infoPlaqueUp);
}

/*
============
CL_ClearStates
============
*/
#if 0
void CL_ClearStates (void)
{
	in_mlook.state = 0;
	in_klook.state = 0;
	in_left.state = 0;
	in_right.state = 0;
	in_forward.state = 0;
	in_back.state = 0;
	in_lookup.state = 0;
	in_lookdown.state = 0;
	in_moveleft.state = 0;
	in_moveright.state = 0;
	in_strafe.state = 0;
	in_speed.state = 0;
	in_use.state = 0;
	in_jump.state = 0;
	in_attack.state = 0;
	in_up.state = 0;
	in_down.state = 0;
	in_crouch.state = 0;
}
#endif

