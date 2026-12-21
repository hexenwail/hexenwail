/*
 * cl_main.c -- hexen2 client main loop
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
#include "bgmusic.h"
#include "cdaudio.h"
#include "cl_csqc.h"
#include "cl_muzzle.h"
#include "cl_hw.h"
#include "texteff.h"	/* TextEff_BloodReset (#808) */
#include "quake_effects.h"

// we need to declare some mouse variables here, because the menu system
// references them even when on a unix system.

// these two are not intended to be set directly
cvar_t	cl_name = {"_cl_name", "player", CVAR_ARCHIVE};
cvar_t	cl_color = {"_cl_color", "0", CVAR_ARCHIVE};
cvar_t	cl_playerclass = {"_cl_playerclass", "1", CVAR_ARCHIVE};

cvar_t	cl_shownet = {"cl_shownet", "0", CVAR_NONE};	// can be 0, 1, or 2
cvar_t	cl_nolerp = {"cl_nolerp", "0", CVAR_NONE};
/* Render-time movement lerp for step-movers (MOVETYPE_STEP monsters,
 * doors, plats — flagged with U_NOLERP in the network protocol).  These
 * entities think every 0.1s, which is several server ticks (sv_physfps
 * defaults to 72), so the default per-tick msg_origins lerp leaves them
 * idle for most of them — visible as "move-pause-move-pause" stutter,
 * especially at 144 Hz.
 * When enabled, those entities skip the cl_main msg_origins path and
 * instead blend each new position over one think interval at render
 * time -- Ironwail-style, except that Ironwail's server sends the interval
 * and here the client measures it between thinks (cl_steplerp.h, #1196). */
cvar_t	r_lerpmove = {"r_lerpmove", "1", CVAR_ARCHIVE};
static cvar_t r_dlight_profiles = {"r_dlight_profiles", "0", CVAR_ARCHIVE};

cvar_t	cl_showunbound = {"cl_showunbound", "0", CVAR_ARCHIVE};

cvar_t	cfg_unbindall = {"cfg_unbindall", "1", CVAR_ARCHIVE};

#if defined(H2W_INTEGRATED)
/* A control-packet accept is not enough to identify H2: an HW endpoint (or a
 * stale listener beside it) can produce bytes that satisfy that tiny reply.
 * Keep plain joins provisional until the first real H2 server message. */
#define CL_AUTO_H2_CONFIRM_TIMEOUT 5.0
static qboolean cl_auto_h2_pending;
static double cl_auto_h2_started;
static char cl_auto_h2_host[MAX_QPATH];

static qboolean CL_AutoProtocolFallback (qboolean force)
{
	char host[MAX_QPATH];

	if (!cl_auto_h2_pending ||
	    (!force && realtime - cl_auto_h2_started < CL_AUTO_H2_CONFIRM_TIMEOUT))
		return false;
	q_strlcpy (host, cl_auto_h2_host, sizeof(host));
	cl_auto_h2_pending = false;
	Con_Printf ("Hexen II accepted but sent no signon data; trying HexenWorld...\n");
	CL_Disconnect ();
	if (!HWCL_Connect (host))
		Host_Error ("Invalid multiplayer server address");
	return true;
}
#endif

/* Always-on mouselook, the name every Quake-lineage engine uses.  A config or
 * mod written for one of them says `freelook 1` and, until now, got "Unknown
 * command" and no mouselook setting at all.
 *
 * DEFAULT 0 on the desktop, not upstream's 1, and deliberately.  Quake's
 * shipped behaviour is always-on mouselook; Hexen II's is hold-MOUSE3, and the
 * desktop build has shipped that for its whole life.  Defaulting to 1 would
 * silently change how the game controls for every existing player, while
 * defaulting to 0 closes the compat gap just as completely -- a config that
 * asks for freelook 1 now gets it.
 *
 * The web build defaults to 1 instead.  A browser player arrives expecting
 * what every other in-browser game does -- the mouse looks -- and a first
 * visit will not go looking in the Options menu for a row to tick.  The
 * hold-MOUSE3 habit is also a poor fit on the web: MOUSE3 is the right
 * button, and right-click in a page has the browser's own meanings.  The
 * phone's look pad was already always free look whatever this cvar said
 * (IN_TouchLook), so the captured mouse was the only pointer path still on
 * hold-MOUSE3.  CVAR_ARCHIVE still decides for returning players: whoever
 * unticked the Options row keeps it unticked, because the value their
 * config.cfg carries is set after registration.
 */
#ifdef __EMSCRIPTEN__
cvar_t	freelook = {"freelook", "1", CVAR_ARCHIVE};
#else
cvar_t	freelook = {"freelook", "0", CVAR_ARCHIVE};
#endif
/* Whether the startup demo loop runs at all: 0 goes straight to the main menu
 * instead.  QuakeSpasm's customization, carried by Ironwail, and the name a
 * config from either of them uses.
 *
 * Narrower here than it is upstream, and worth saying so.  Retail Hexen II
 * ships the `startdemos` line in data1/hexen.rc COMMENTED OUT -- in the
 * mission pack's copy too -- so this engine does not autoplay demos by default
 * and never has (see cmd.c, which reproduces that file for the browser build
 * and keeps the line out for the same reason).  What this gates is the case
 * where the loop IS enabled: a player who uncommented it, or a mod shipping
 * its own hexen.rc that starts one.  There, turning it off used to mean
 * editing a .rc file.
 *
 * Costs nothing when the loop is off, and an imported config that says
 * `cl_startdemos 0` stops being an "Unknown command".  uhexen2-a5nn.34 */
cvar_t	cl_startdemos = {"cl_startdemos", "1", CVAR_ARCHIVE};
/* Ironwail's cl_startmenu (08d57813, after our parity baseline): 0 starts at
 * the console (or straight into the demo loop) instead of the main menu.
 * Hexen II's hexen.rc opens the menu itself -- `menu_main` after
 * autoexec.cfg, which Quake's quake.rc does not have -- so this gates that
 * call too (M_Menu_Main_Cmd_f), as well as upstream's in Host_Startdemos_f.
 * The default, 1, is how this engine already started.  GitHub #273. */
cvar_t	cl_startmenu = {"cl_startmenu", "1", CVAR_ARCHIVE};
cvar_t	lookspring = {"lookspring", "0", CVAR_ARCHIVE};
cvar_t	lookstrafe = {"lookstrafe", "0", CVAR_ARCHIVE};
cvar_t	sensitivity = {"sensitivity", "3", CVAR_ARCHIVE};
/* Wheel travel, in WHEEL_DELTA units, that has to accumulate before one
 * K_MWHEELUP / K_MWHEELDOWN pair is emitted.  Read by IN_MouseWheel in
 * in_sdl.c -- which it was NOT until uhexen2-a5nn.38: it had been declared
 * and archived here for years with no reader at all, so setting it did
 * nothing while reading it back told you it had worked.  120 is one detent,
 * so the default reproduces a plain wheel exactly; the setting is for the
 * precision wheels and trackpads that send fractions of one. */
cvar_t	mwheelthreshold = {"mwheelthreshold", "120", CVAR_ARCHIVE};

cvar_t	m_pitch = {"m_pitch", "0.022", CVAR_ARCHIVE};
cvar_t	m_yaw = {"m_yaw", "0.022", CVAR_ARCHIVE};
cvar_t	m_forward = {"m_forward", "1", CVAR_ARCHIVE};
cvar_t	m_side = {"m_side", "0.8", CVAR_ARCHIVE};


client_static_t	cls;
client_state_t	cl;
// FIXME: put these on hunk?
efrag_t		cl_efrags[MAX_EFRAGS];
entity_t	cl_entities[MAX_EDICTS];
entity_t	cl_static_entities[MAX_STATIC_ENTITIES];
lightstyle_t	cl_lightstyle[MAX_LIGHTSTYLES];
dlight_t	cl_dlights[MAX_DLIGHTS];

int		cl_numvisedicts;

devstats_t	dev_stats, dev_peakstats;
/* Not archived: a diagnostic overlay you switch on to answer a question, the
 * same as r_speeds.  uhexen2-a5nn.34 */
cvar_t		devstats = {"devstats", "0", CVAR_NONE};
entity_t	*cl_visedicts[MAX_VISEDICTS];
static int	cl_relinks;	/* CL_RelinkEntities calls: one a client frame */

/* Before each render: the entity list as this client frame built it.  The
 * renderer appends the static entities its world walk reaches
 * (R_StoreEfrags) and only the next client frame empties the list, so a
 * frame rendered again without one -- timerefresh's 128 views, envmap's six
 * -- stored every static entity again for each view and drew them all,
 * 8 ms a frame more for each timerefresh run on sot's mill (#1315). */
void CL_VisEdictsForRender (void)
{
	static int	relinks = -1, count;

	if (relinks != cl_relinks)
	{
		relinks = cl_relinks;
		count = cl_numvisedicts;
	}
	else if (cl_numvisedicts > count)
		cl_numvisedicts = count;
}


/*
=====================
CL_ClearState

=====================
*/
void CL_ClearState (void)
{
	int	i;

	CL_ShutdownCSProgs ();

	if (!sv.active)
		Host_ClearMemory ();

// wipe the entire cl structure
	memset (&cl, 0, sizeof(cl));
	V_ResetPunchAngle ();
	/* cl.time restarts with the level, so a hit timed on the last one would
	 * come back once the clock caught up with it.  #808 */
	TextEff_BloodReset (&v_bloodscreen);
	CL_DemoKeys_Clear ();	/* keyframes belong to the level they were taken on (#76) */

	SZ_Clear (&cls.message);

// clear other arrays
	memset (cl_efrags, 0, sizeof(cl_efrags));
	memset (cl_entities, 0, sizeof(cl_entities));
	memset (cl_dlights, 0, sizeof(cl_dlights));
	memset (cl_lightstyle, 0, sizeof(cl_lightstyle));
	CL_ClearTEnts();
	CL_ClearEffects();
	CL_Muzzle_Clear ();

// allocate the efrags and chain together into a free list
	cl.free_efrags = cl_efrags;
	for (i = 0; i < MAX_EFRAGS-1; i++)
		cl.free_efrags[i].entnext = &cl.free_efrags[i+1];
	cl.free_efrags[i].entnext = NULL;

	cl.current_frame = cl.current_sequence = 99;
	cl.reference_frame = cl.last_frame = cl.last_sequence = 199;
	cl.need_build = 2;

	SCR_SetPlaqueMessage("");

	SB_InvReset();
}

/*
=====================
CL_Disconnect

Sends a disconnect message to the server
This is also called on Host_Error, so it shouldn't cause any errors
=====================
*/
void CL_Disconnect (void)
{
#if defined(H2W_INTEGRATED)
	cl_auto_h2_pending = false;
	HWCL_Disconnect ();
#endif
// don't get stuck in chat mode
	if (Key_GetDest() == key_message)
		Key_EndChat ();

// reset any active palette shift
	memset (cl.cshifts, 0, sizeof(cl.cshifts));

//jfm: need to clear parts because some now check world
	R_ClearParticles ();

// stop sounds (especially looping!)
	S_StopAllSounds (true);
	BGM_Stop();
	CDAudio_Stop();
	loading_stage = 0;

// bring the console down and fade the colors back to normal
//	SCR_BringDownConsole ();

// if running a local server, shut it down
	if (cls.demoplayback)
	{
		CL_StopPlayback ();
	}
	else if (cls.state == ca_connected)
	{
		if (cls.demorecording)
			CL_Stop_f ();

		Con_DPrintf ("Sending clc_disconnect\n");
		SZ_Clear (&cls.message);
		MSG_WriteByte (&cls.message, clc_disconnect);
		NET_SendUnreliableMessage (cls.netcon, &cls.message);
		SZ_Clear (&cls.message);
		NET_Close (cls.netcon);

		cls.state = ca_disconnected;
		if (sv.active)
			Host_ShutdownServer(false);

		Host_RemoveGIPFiles(NULL);
	}

	cls.demoplayback = cls.timedemo = false;
	cls.signon = 0;
	cl.intermission = 0;
}

void CL_Disconnect_f (void)
{
	CL_Disconnect ();
	if (sv.active)
		Host_ShutdownServer (false);
}

/*
=====================
CL_EstablishConnection

Host should be either "local" or a net address to be passed on
=====================
*/
void CL_EstablishConnection (const char *host)
{
#if defined(H2W_INTEGRATED)
	qboolean auto_protocol = true;
	qboolean return_onerror;
#endif
	if (cls.state == ca_dedicated)
		return;

	if (cls.demoplayback)
		return;

	CL_Disconnect ();

#if defined(H2W_INTEGRATED)
	/* Explicit schemes bypass detection. Plain addresses try the bounded H2
	 * handshake first, then HW only if H2 did not answer (not if rejected). */
	if (!q_strncasecmp(host, "hw://", 5))
	{
		if (!HWCL_Connect (host + 5))
			Host_Error ("Invalid HexenWorld server address");
		return;
	}
	if (!q_strncasecmp(host, "h2://", 5))
	{
		host += 5;
		auto_protocol = false;
	}
	if (!*host || !q_strcasecmp(host, "local"))
		auto_protocol = false;
	/* A failed H2 probe must not return to the menu while HW is joining. */
	return_onerror = m_return_onerror;
	if (auto_protocol)
		m_return_onerror = false;
#endif

	cls.netcon = NET_Connect (host);
#if defined(H2W_INTEGRATED)
	if (!cls.netcon && auto_protocol && net_connect_no_response)
	{
		Con_Printf ("No Hexen II response; trying HexenWorld...\n");
		if (!HWCL_Connect (host))
			Host_Error ("Invalid multiplayer server address");
		return;
	}
	if (!cls.netcon)
		m_return_onerror = return_onerror;
#endif
	if (!cls.netcon)
		Host_Error ("%s: connect failed", __thisfunc__);
	Con_DPrintf ("%s: connected to %s\n", __thisfunc__, host);

#if defined(H2W_INTEGRATED)
	if (auto_protocol)
	{
		q_strlcpy (cl_auto_h2_host, host, sizeof(cl_auto_h2_host));
		cl_auto_h2_started = realtime;
		cl_auto_h2_pending = true;
	}
#endif
	cls.demonum = -1;			// not in the demo loop now
	cls.state = ca_connected;
	cls.signon = 0;				// need all the signon messages before playing
	if (!NET_IsLocalConnection (cls.netcon))
		SCR_SetLoadingStatus ("Waiting for server info");

	MSG_WriteByte (&cls.message, clc_nop);	// fixes connection getting stuck after displaying
								// the "Connection accepted" msg..
}

/*
=====================
CL_SignonReply

An svc_signonnum has been received, perform a client side setup
=====================
*/
void CL_SignonReply (void)
{
	char	str[8192];
	/* Single player signs on over loopback too, and a demo has no server.
	 * The plaque names these stages for a remote join; locally it gets
	 * neutral words, not "Signon n/4". */
	qboolean	local = cls.demoplayback || NET_IsLocalConnection (cls.netcon);

	Con_DPrintf ("%s: %i\n", __thisfunc__, cls.signon);

	switch (cls.signon)
	{
	case 1:
		MSG_WriteByte (&cls.message, clc_stringcmd);
		/* Older servers ignore prespawn arguments. No wire format change. */
		MSG_WriteString (&cls.message, "prespawn printcmds");
		SCR_SetLoadingStatus (local ? "Spawning" : "Signon 1/4: receiving entities");
		break;

	case 2:
		/* Everything the signon list carried has arrived by now: the
		 * server appends svc_signonnum 2 after the last buffer.  Pair
		 * this with the server's "Signon: %d bytes in %d/%d buffers"
		 * line -- together they say whether a client actually received
		 * what was built for it, which is the one question a signon
		 * report cannot otherwise answer.  uhexen2-z5wt. */
		Con_DPrintf ("Signon received: %d static entities\n", cl.num_statics);

		MSG_WriteByte (&cls.message, clc_stringcmd);
		MSG_WriteString (&cls.message, va("name \"%s\"\n", cl_name.string));

		MSG_WriteByte (&cls.message, clc_stringcmd);
		MSG_WriteString (&cls.message, va("playerclass %i\n", cl_playerclass.integer));

		MSG_WriteByte (&cls.message, clc_stringcmd);
		MSG_WriteString (&cls.message, va("color %i %i\n", cl_color.integer >> 4, cl_color.integer & 15));

		MSG_WriteByte (&cls.message, clc_stringcmd);
		q_snprintf (str, sizeof(str), "spawn %s", cls.spawnparms);
		MSG_WriteString (&cls.message, str);
		SCR_SetLoadingStatus (local ? "Spawning" : "Signon 2/4: spawning");
		break;

	case 3:
		MSG_WriteByte (&cls.message, clc_stringcmd);
		MSG_WriteString (&cls.message, "begin");
		SCR_SetLoadingStatus (local ? "Entering game" : "Signon 3/4: entering game");
		Cache_Report ();		// print remaining memory
		break;

	case 4:
		SCR_EndLoadingPlaque ();	// allow normal screen updates
		CL_LoadCSProgs ();
		break;
	}
}

/*
=====================
CL_NextDemo

Called to play the next demo in the demo loop
=====================
*/
void CL_NextDemo (void)
{
	char	str[sizeof("wait\nwait\nwait\nplaydemo \"\"\n") + MAX_DEMONAME - 1];

	Con_DPrintf("CL_NextDemo: demonum=%d\n", cls.demonum);

	if (cls.demonum == -1)
	{
		Con_DPrintf("CL_NextDemo: demonum == -1, not playing demos\n");
		return;		// don't play demos
	}

	if (cls.demonum == MAX_DEMOS || !cls.demos[cls.demonum][0])
	{
		Con_DPrintf("CL_NextDemo: Reached end of demo list, wrapping to start\n");
		cls.demonum = 0;
		if (!cls.demos[cls.demonum][0])
		{
			Con_Printf ("No demos listed with startdemos\n");
			cls.demonum = -1;
			CL_Disconnect();
			return;
		}
	}

	Con_DPrintf("CL_NextDemo: Playing demo #%d: '%s'\n", cls.demonum, cls.demos[cls.demonum]);

	SCR_BeginLoadingPlaque ();

	/* brief delay so the menu renders before the demo starts loading */
	q_snprintf (str, sizeof(str), "wait\nwait\nwait\nplaydemo \"%s\"\n", cls.demos[cls.demonum]);
	Cbuf_InsertText (str);
	cls.demonum++;
}

/*
==============
CL_Dlightinfo_f -- dump active dynamic lights with their source entity.
Diagnostic for sticky weapon dlights (uhexen2-43f8 follow-up).
==============
*/
static void CL_Dlightinfo_f (void)
{
	dlight_t	*dl;
	entity_t	*ent;
	int	i, active = 0;

	if (cls.state != ca_connected)
		return;

	Con_Printf ("--- r_dlightinfo: cl.time=%.2f ---\n", cl.time);
	dl = cl_dlights;
	for (i = 0; i < MAX_DLIGHTS; i++, dl++)
	{
		if (dl->die < cl.time || dl->radius == 0)
			continue;
		active++;
		Con_Printf ("[%2d] key=%-4d r=%5.1f ttl=%6.3f col=(%.2f,%.2f,%.2f) org=(%.0f,%.0f,%.0f)",
			i, dl->key, dl->radius, dl->die - (float)cl.time,
			dl->color[0], dl->color[1], dl->color[2],
			dl->origin[0], dl->origin[1], dl->origin[2]);
		if (dl->key > 0 && dl->key < cl.num_entities)
		{
			ent = &cl_entities[dl->key];
			if (ent->model)
				Con_Printf (" ent=%s ef=%08x be=%02x",
					ent->model->name, ent->effects,
					ent->baseline.flags);
			else
				Con_Printf (" ent=<no model>");
		}
		Con_Printf ("\n");
	}
	Con_Printf ("--- %d active dlights ---\n", active);
}

/*
==============
CL_PrintEntities_f
==============
*/
static void CL_PrintEntities_f (void)
{
	entity_t	*ent;
	int	i;

	if (cls.state != ca_connected)
		return;

	for (i = 0, ent = cl_entities; i < cl.num_entities; i++, ent++)
	{
		Con_Printf ("%3i:",i);
		if (!ent->model)
		{
			Con_Printf ("EMPTY\n");
			continue;
		}
		Con_Printf ("%s:%2i  (%5.1f,%5.1f,%5.1f) [%5.1f %5.1f %5.1f]\n",
				ent->model->name, ent->frame,
				ent->origin[0], ent->origin[1],
				ent->origin[2], ent->angles[0],
				ent->angles[1], ent->angles[2]);
	}
}

/*
=============
CL_Viewpos_f -- display client's position and angles
		from FitzQuake
=============
*/
void CL_Viewpos_f (void)
{
	if (cls.state != ca_connected)
		return;
#if 0
	//camera position
	Con_Printf ("Viewpos: (%i %i %i) %i %i %i\n",
		(int)r_refdef.vieworg[0],
		(int)r_refdef.vieworg[1],
		(int)r_refdef.vieworg[2],
		(int)r_refdef.viewangles[PITCH],
		(int)r_refdef.viewangles[YAW],
		(int)r_refdef.viewangles[ROLL]);
#else
	//player position
	Con_Printf ("Viewpos: (%i %i %i) %i %i %i\n",
		(int)cl_entities[cl.viewentity].origin[0],
		(int)cl_entities[cl.viewentity].origin[1],
		(int)cl_entities[cl.viewentity].origin[2],
		(int)cl.viewangles[PITCH],
		(int)cl.viewangles[YAW],
		(int)cl.viewangles[ROLL]);
#endif
}

/*
=============
CL_Tracepos_f -- FitzQuake's tracepos, by way of Ironwail

viewpos answers "where am I"; tracepos answers "what am I looking at" -- it
traces the view forward against the world hull and prints where it stopped.
That is the coordinate to ask a field tester for when the report is "there is
a hole in the wall over here" and all you have otherwise is a screenshot.

World hull only (hull 0 of cl.worldmodel), so brush models, monsters and items
are not hit.  That is upstream's behaviour and the useful one: the question is
almost always about level geometry.

Not routed through chase.c's TraceLine, which memsets the trace and passes it
straight in.  SV_RecursiveHullCheck returns early on a miss without ever
writing endpos or fraction, so that helper reports a miss as the world origin
and cannot distinguish it from a real hit there.  The trace is initialised the
way SV_ClipMoveToEntity initialises it instead, and the miss is read off
fraction, which is what fraction is for.
=============
*/
static void CL_Tracepos_f (void)
{
	vec3_t	forward, end;
	trace_t	trace;

	if (cls.state != ca_connected || !cl.worldmodel)
	{
		Con_Printf ("Tracepos: not connected\n");
		return;
	}

	AngleVectors (cl.viewangles, forward, NULL, NULL);
	VectorMA (r_refdef.vieworg, 8192, forward, end);

	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (end, trace.endpos);

	SV_RecursiveHullCheck (cl.worldmodel->hulls, 0, 0, 1,
			       r_refdef.vieworg, end, &trace);

	if (trace.fraction == 1)
		Con_Printf ("Tracepos: trace didn't hit anything\n");
	else
		Con_Printf ("Tracepos: (%i %i %i)\n",
			    (int)trace.endpos[0],
			    (int)trace.endpos[1],
			    (int)trace.endpos[2]);
}


/*
===============
SetPal

Debugging tool, just flashes the screen
===============
*/
static void SetPal (int i)
{
#if 0
	static int old;
	byte	pal[768];
	int		c;

	if (i == old)
		return;
	old = i;

	if (i == 0)
		VID_SetPalette (host_basepal);
	else if (i == 1)
	{
		for (c = 0; c < 768; c += 3)
		{
			pal[c] = 0;
			pal[c+1] = 255;
			pal[c+2] = 0;
		}
		VID_SetPalette (pal);
	}
	else
	{
		for (c = 0; c < 768; c += 3)
		{
			pal[c] = 0;
			pal[c+1] = 0;
			pal[c+2] = 255;
		}
		VID_SetPalette (pal);
	}
#endif
}

/* A handover is only allowed between two clearly separated populations: a
 * newcomer must be inside DLIGHT_NEAR, and the incumbent it displaces must be
 * outside DLIGHT_FAR.  The gap between them is what makes the exchange
 * one-way.  A simple "is the newcomer nearer?" test -- with or without a
 * dead-band -- cannot work here: demand on a map like meso is 74 lights for
 * 32 slots, so every light a newcomer displaces becomes a newcomer itself on
 * the very next frame and wins the slot back off someone else.  The set then
 * rotates forever and the torches stutter.  That is cache thrashing, and the
 * cure is not a bigger margin but a rule the displaced light cannot satisfy:
 * having just been evicted for being beyond DLIGHT_FAR, it cannot re-enter
 * until it is inside DLIGHT_NEAR, which needs real movement, not jitter.
 *
 * Lights between the two thresholds neither evict nor are evicted, so the
 * mid-field is completely stable.  Once no incumbent is left beyond
 * DLIGHT_FAR, eviction stops happening at all.  uhexen2-ck6h */
#define DLIGHT_NEAR	600.0f
#define DLIGHT_FAR	1200.0f

/* Handed back when a light loses the contest for a slot outright.  It is
 * deliberately NOT part of cl_dlights[], so R_PushDlights never sees it and
 * the caller can fill it in exactly as it would a real light.  Every caller
 * writes to the returned pointer and drops it, so nothing observes that the
 * light went nowhere.  uhexen2-ck6h */
static dlight_t	cl_dlight_discard;

/*
===============
CL_AllocDlight

A slot is reserved by key, so an entity that already owns a light keeps it
from frame to frame.  That stability is what stops the visible set churning,
and everything below is about preserving it when the pool runs out.

CL_AllocDlightAt takes the owner's position, org, for the pool-full contest
(NULL: no owner, never refused).  CL_AllocDlight reads it off the client
entity, which a self-only misc_modelpimp controller does not have.  #522
===============
*/
static dlight_t *CL_AllocDlightAt (int key, const float *org)
{
	/* Relinks usually refresh the same owners.  Keep the table sparse to
	 * limit collisions, and always check the key: a slot can be reused
	 * or the whole pool cleared without invalidating these hints. */
	enum { NUM_HINTS = 4 * MAX_DLIGHTS };
	static unsigned short hints[NUM_HINTS];
	unsigned int	hash = (unsigned int)key % NUM_HINTS;
	dlight_t	*end = cl_dlights + MAX_DLIGHTS;
	int		i;
	dlight_t	*dl;
	int		victim;
	float		worst_score, worst_dist;
	vec3_t		delta;

	if (key)
	{
		dl = &cl_dlights[hints[hash]];
		if (dl->key == key)
			goto done;
	}

	for (dl = cl_dlights; dl < end; dl++)
	{
		if (key && dl->key == key)
			goto found;
		if (dl->die < cl.time)
		{
			dlight_t *expired = dl;
			if (!key)
				goto done;

			/* Only a matching key can beat the first expired
			 * slot, even if that owner's slot has expired too. */
			while (++dl < end)
				if (dl->key == key)
					goto found;
			dl = expired;
			goto found;
		}
	}

	/* Every slot is live.  The historical behaviour here was
	 *
	 *	dl = &cl_dlights[0];
	 *
	 * which is not a choice at all.  On a map with more light-emitting
	 * entities than slots -- SoT's meso sits at 32/32 permanently and
	 * overflows this path about 1200 times a second -- every over-quota
	 * entity in turn stomps slot 0, so slot 0's owner changes several
	 * dozen times per frame, each new owner's key match fails on the next
	 * frame, and which lights survive keeps changing.  That churn is the
	 * flicker, and because slot 0 is picked blindly it will drop the torch
	 * at the player's feet as readily as one across the map.  uhexen2-ck6h
	 *
	 * Evict the least useful light instead, scored as the eye's distance
	 * outside the light's own reach.  A light whose sphere still contains
	 * the eye scores negative and is effectively immune; a small light far
	 * away scores highest and goes first.  The nearby lights then hold
	 * their slots frame after frame, which turns a flicker into a stable
	 * omission of the lights least likely to be missed.
	 *
	 * r_origin is the previous frame's eye, and that is fine here in a way
	 * it was NOT in R_PushDlights (uhexen2-137k): this only ranks
	 * candidates, so a frame of lag can pick a slightly wrong victim but
	 * can never make a light wink out on its own. */
	/* A distant newcomer cannot displace any live light, regardless of
	 * the victim's score. Skip ranking the pool in that case. */
	if (org)
	{
		VectorSubtract (org, r_origin, delta);
		if (VectorLength (delta) > DLIGHT_NEAR)
		{
			dl = &cl_dlight_discard;
			goto done;
		}
	}

	victim = 0;
	VectorSubtract (cl_dlights[0].origin, r_origin, delta);
	worst_dist = VectorLength (delta);
	worst_score = worst_dist - fabs (cl_dlights[0].radius);

	for (i = 1; i < MAX_DLIGHTS; i++)
	{
		float	dist, score;

		VectorSubtract (cl_dlights[i].origin, r_origin, delta);
		dist = VectorLength (delta);
		score = dist - fabs (cl_dlights[i].radius);
		if (score > worst_score)
		{
			worst_score = score;
			worst_dist = dist;
			victim = i;
		}
	}

	/* Don't let a newcomer evict something better than itself.  org is
	 * where its owner stands: the client entity's for every light
	 * CL_RelinkEntities allocates, a self-only controller's recorded origin
	 * for CL_PimpSelfLights.  The entity's origin has already been
	 * interpolated for this frame by the time we are called, so the
	 * newcomer's position is known exactly --
	 * unlike its radius, which the caller fills in after we return.  Judge
	 * it on distance alone: it may only take the slot if it is itself
	 * inside DLIGHT_NEAR and the incumbent it would displace is outside
	 * DLIGHT_FAR (see above for why the gap, rather than a margin, is what
	 * stops the set rotating).
	 *
	 * org NULL: never refused.  That is key 0, a temporary entity
	 * (explosions, impacts), brief and always near something the player
	 * just did, and a key with no client entity. */
	if (org && worst_dist < DLIGHT_FAR)
	{
		dl = &cl_dlight_discard;
		goto done;
	}

	dl = &cl_dlights[victim];
found:
	if (key)
		hints[hash] = dl - cl_dlights;
done:
	memset (dl, 0, sizeof(*dl));
	dl->key = key;
	dl->color[0] = dl->color[1] = dl->color[2] = dl->color[3] = 1.0;
	return dl;
}

dlight_t *CL_AllocDlight (int key)
{
	return CL_AllocDlightAt (key, (key > 0 && key < cl.num_entities)
					? cl_entities[key].origin : NULL);
}


/*
===============
CL_DecayLights

===============
*/
void CL_DecayLights (void)
{
	dlight_t	*dl;
	float	time;
	int	i;

	time = host_frametime;	// use render frametime, not physics timestep

	dl = cl_dlights;
	for (i = 0; i < MAX_DLIGHTS; i++, dl++)
	{
		if (dl->die < cl.time || !dl->decay || !dl->radius)
			continue;

		if (dl->radius > 0)
		{
			dl->radius -= time*dl->decay;
			if (dl->radius < 0)
				dl->radius = 0;
		}
		else
		{
			dl->radius += time*dl->decay;
			if (dl->radius > 0)
				dl->radius = 0;
		}
	}
}


/*
===============
CL_LerpPoint

Determines the fraction between the last two messages that the objects
should be put at.
===============
*/
static float CL_LerpPoint (void)
{
	float	f, frac;

	f = cl.mtime[0] - cl.mtime[1];

	if (!f || cl_nolerp.integer || cls.timedemo)
	{
		cl.time = cl.mtime[0];
		return 1;
	}

	if (f > 0.1)
	{	// dropped packet, or start of demo
		cl.mtime[1] = cl.mtime[0] - 0.1;
		f = 0.1;
	}
	frac = (cl.time - cl.mtime[1]) / f;
	if (frac < 0)
	{
		if (frac < -0.01)
			cl.time = cl.mtime[1];
		frac = 0;
	}
	else if (frac > 2)
	{
		// cap extrapolation to 1 tick ahead to prevent runaway
		cl.time = cl.mtime[0] + f;
		frac = 2;
	}

	return frac;
}


/* XL lights use the renderer's normal linear falloff, all the way to
 * zero (CL_AllocDlight clears minlight and decay). The short lifetime
 * is refreshed on each relink, not a fading explosion. */
static void CL_ProfileLight (int key, const entity_t *ent, const model_light_t *profile)
{
	static unsigned int seed;	/* independent of a listen server's rand() */
	dlight_t *dl = CL_AllocDlight (key);

	VectorCopy (ent->origin, dl->origin);
	if (ent->model->flags & EF_ROTATE)
		dl->origin[2] += sin (ent->origin[0] + ent->origin[1] + cl.time * 3) * 16;
	dl->radius = profile->radius;
	if (profile->jitter)
		dl->radius -= TextEff_Rand (&seed) % profile->jitter;
	dl->die = cl.time + 0.01;
	if (gl_coloredlight.integer)
		VectorCopy (profile->color, dl->color);
}

static void CL_TrailLight (int key, const vec3_t origin, int radius, double lifetime,
			   float red, float green, float blue)
{
	dlight_t *dl = CL_AllocDlight (key);
	VectorCopy (origin, dl->origin);
	dl->radius = radius - rand() % 20;
	dl->die = cl.time + lifetime;
	dl->color[0] = red;
	dl->color[1] = green;
	dl->color[2] = blue;
	dl->color[3] = 0.7f;
}

/*
===============
CL_PimpCastLight

Inky's misc_modelpimp cast light (EF_ILLUMINATE), keyed to key, at org plus the
orb offset, coloured and sized by the pimp glow settings gs.  One function for
a visible entity and a self-only controller, so the two lights cannot drift.
===============
*/
static void CL_PimpCastLight (int key, const float *org, const float *gs)
{
	dlight_t	*dl;
	int		k, l;
	float		intensity;

	dl = CL_AllocDlightAt (key, org);
	VectorCopy (org, dl->origin);
	dl->origin[0] += gs[ORB_OFFSET_X];
	dl->origin[1] += gs[ORB_OFFSET_Y];
	dl->origin[2] += gs[ORB_OFFSET_Z];
	dl->radius = (gs[LIGHT_RADIUS] >= 1.0f) ? gs[LIGHT_RADIUS] : 200;
	dl->die = cl.time + 0.001;
	dl->color[0] = (gs[COLOR_R] != 0.0f) ? gs[COLOR_R] : 1.0f;
	dl->color[1] = (gs[COLOR_G] != 0.0f) ? gs[COLOR_G] : 1.0f;
	dl->color[2] = (gs[COLOR_B] != 0.0f) ? gs[COLOR_B] : 1.0f;
	dl->color[3] = (gs[COLOR_A] != 0.0f) ? gs[COLOR_A] : 1.0f;
	/* Apply light style flicker.  The style is the map's "style" key,
	 * unchecked: one outside [0, MAX_LIGHTSTYLES) is no style. */
	k = (int)(cl.time * 10);
	l = (int)gs[LIGHT_STYLE];
	if (l <= 0 || l >= MAX_LIGHTSTYLES || !cl_lightstyle[l].length)
		intensity = 1.0f;
	else
	{
		l = cl_lightstyle[l].map[k % cl_lightstyle[l].length] - 'a';
		intensity = (float)(l * 22) / 255.0f;
	}
	dl->color[0] *= intensity;
	dl->color[1] *= intensity;
	dl->color[2] *= intensity;
}

/*
===============
CL_PimpSelfLights

A self-only cast light (misc_modelpimp spawnflags 8 + 16) stays on the
controller, and Inky's controllers have effects exactly EF_NODRAW, which the
server never sends: CL_RelinkEntities never sees them, so the light was never
allocated.  Light each registered one from its override instead, at the origin
its last pimpmodel call recorded, exactly as a visible entity carrying the same
override would be lit.  #522

Only for a slot the client has never had an entity in on this map: msgtime is
written by every entity update (CL_ParseUpdate) and nowhere else, and
CL_ClearState zeroes cl_entities on each serverinfo (new map, savegame load).
A prop pimped 8 + 16 that the client does have is lit by CL_RelinkEntities,
and when it leaves the PVS, or QC hides it with EF_NODRAW, its light goes with
it as it always did.  Not the baseline: SV_CreateBaseline sends one for every
edict with a model, controllers included.  The cost: a controller spawned
mid-map into a recycled slot that once held a sent entity stays dark.
===============
*/
static void CL_PimpSelfLights (void)
{
	const int	*list;
	int		k, n;

	n = R_GetPimpSelfOnly (&list);
	for (k = 0; k < n; k++)
	{
		int		entnum = list[k];
		pimp_override_t	*pimp = R_GetPimpOverride (entnum);
		int		pflags;

		if (!pimp || !pimp->self_light)
			continue;
		/* The client has had it: CL_RelinkEntities lights it while it is
		 * there, and nothing should once it is gone.  Also what keeps a
		 * visible one to a single light. */
		if (cl_entities[entnum].msgtime != 0)
			continue;
		/* R_GetPimpFlags' combination, with the override's model */
		pflags = pimp->ex_flags | (pimp->model ? pimp->model->ex_flags : 0);
		if (pflags & XF_NO_DLIGHT)
			continue;
		CL_PimpCastLight (entnum, pimp->origin, pimp->glow_settings);
	}
}

/*
===============
CL_RelinkEntities
===============
*/
static void CL_RelinkEntities (void)
{
	entity_t	*ent;
	int		i, j;
	float		frac, f, d;
	vec3_t		delta;
	vec3_t		oldorg;
	dlight_t	*dl;
	float		*pimp_gs;
	int		pflags;
	qboolean	nodlight;
	const model_light_t *profile;
	int		qexlights, effects;

// determine partial update time
#if defined(H2W_INTEGRATED)
	if (HWCL_Active ())
		frac = HWCL_LerpPoint ();
	else
#endif
	frac = CL_LerpPoint ();

	CL_Muzzle_BeginFrame ();

	cl_numvisedicts = 0;
	cl_relinks++;

// interpolate player info
	for (i = 0; i < 3; i++)
		cl.velocity[i] = cl.mvelocity[1][i] + frac * (cl.mvelocity[0][i] - cl.mvelocity[1][i]);

	if (cls.demoplayback && !intro_playing)
	{
	// interpolate the angles
		for (j = 0; j < 3; j++)
		{
			d = cl.mviewangles[0][j] - cl.mviewangles[1][j];
			if (d > 180)
				d -= 360;
			else if (d < -180)
				d += 360;
			cl.viewangles[j] = cl.mviewangles[1][j] + frac*d;
		}
	}

// start on the entity after the world
	for (i = 1, ent = cl_entities+1; i < cl.num_entities; i++, ent++)
	{
		if (!ent->model)
		{	// empty slot
			if (ent->forcelink)
				R_RemoveEfrags (ent);	// just became empty
			continue;
		}

// if the object wasn't included in the last packet, remove it
		if (ent->msgtime != cl.mtime[0] && !(ent->baseline.flags & BE_ON))
		{
			ent->model = NULL;
			/* Whatever reuses this slot, or brings this entity back, has
			 * nothing to lerp from: CL_ParseUpdate reads this as "no
			 * previous frame".  svc_reference can restore ->model for an
			 * entity still in the reference frame, so ->model alone does
			 * not say the client dropped it. */
			ent->forcelink = true;
			continue;
		}

		VectorCopy (ent->origin, oldorg);

		/* Hexen II delta-codes entities against the acknowledged reference
		 * frame and skips the ones that have not changed, so an entity with
		 * BE_ON that is missing from the last message is being held, not
		 * lost: msgtime != cl.mtime[0] is the normal state of anything that
		 * stands still.  Quake keyed the lerp reset on that test because
		 * there every visible entity is in every packet; here it reset the
		 * pose lerp of every held model on every frame it was held, so a
		 * pose change never got to blend (#494).  Only a real (re)appearance
		 * -- forcelink, from CL_ParseUpdate, svc_clear_edicts or the drop
		 * above -- resets the lerps. */
		if (ent->forcelink)
		{	// no previous frame: move to the final spot
			VectorCopy (ent->msg_origins[0], ent->origin);
			VectorCopy (ent->msg_angles[0], ent->angles);
			ent->lerpflags |= LERP_RESETMOVE | LERP_RESETANIM;
		}
		else if (r_lerpmove.integer && (ent->lerpflags & LERP_MOVESTEP) && i != cl.viewentity)
		{	// Grounded monsters often move only on 0.1s think ticks,
			// but a jumping monster moves on every physics tick.
			// A held entity's msg_origins pair is from its last update,
			// already acted on: re-testing it would reset every frame.
			qboolean teleport = false;
			for (j = 0; j < 3 && ent->msgtime == cl.mtime[0]; j++)
			{
				delta[j] = ent->msg_origins[0][j] - ent->msg_origins[1][j];
				if (delta[j] > 100 || delta[j] < -100)
					teleport = true;
			}
			if (teleport)
				ent->lerpflags |= LERP_RESETMOVE | LERP_RESETANIM;

			if (ent->lerpflags & LERP_RESETMOVE)
			{	// snap previous/current to latest server position so the
				// next move can lerp cleanly without an initial jump
				ent->movelerpstart = 0;
				ent->movelerptime  = 0.1f;	// default until measured
				VectorCopy (ent->msg_origins[0], ent->previousorigin);
				VectorCopy (ent->msg_origins[0], ent->currentorigin);
				VectorCopy (ent->msg_angles[0], ent->previousangles);
				VectorCopy (ent->msg_angles[0], ent->currentangles);
				ent->lerpflags &= ~LERP_RESETMOVE;
			}

			// Advance the old window before retargeting. Otherwise a new
			// position every render frame restarts at blend zero forever.
			{
				float window = ent->movelerptime > 0.0f ? ent->movelerptime : 0.1f;
				float blend = (ent->lerpflags & LERP_FINISH)
					? R_DeadlineBlend (cl.time, ent->movelerpstart, ent->lerpfinish)
					: (float)((cl.time - ent->movelerpstart) / window);
				vec3_t dorg, dang;
				if (blend < 0.0f) blend = 0.0f;
				else if (blend > 1.0f) blend = 1.0f;

				VectorSubtract (ent->currentorigin, ent->previousorigin, dorg);
				VectorSubtract (ent->currentangles, ent->previousangles, dang);
				for (j = 0; j < 3; j++)
				{
					if (dang[j] >  180) dang[j] -= 360;
					if (dang[j] < -180) dang[j] += 360;
				}
				for (j = 0; j < 3; j++)
				{
					ent->origin[j] = ent->previousorigin[j] + dorg[j] * blend;
					ent->angles[j] = ent->previousangles[j] + dang[j] * blend;
				}
			}

			if (!VectorCompare(ent->msg_origins[0], ent->currentorigin) ||
			    !VectorCompare(ent->msg_angles[0], ent->currentangles))
			{
				/* The window is the think interval CL_ParseUpdate
				 * measured, not the time since the last origin change:
				 * that spans every think that did not move (#1196). */
				if (ent->movelerptime <= 0.0f)
					ent->movelerptime = 0.1f;
				ent->movelerpstart = cl.time;
				VectorCopy (ent->origin,         ent->previousorigin);
				VectorCopy (ent->msg_origins[0], ent->currentorigin);
				VectorCopy (ent->angles,         ent->previousangles);
				VectorCopy (ent->msg_angles[0],  ent->currentangles);
			}
		}
		else if (ent->msgtime != cl.mtime[0])
		{	// held by the delta scheme: it is where its last update put
			// it.  Not the msg_origins[1] -> [0] lerp: that pair is the
			// last update's, and frac is the last *message's* interval,
			// so lerping it would pull the entity back to [1] each message.
			VectorCopy (ent->msg_origins[0], ent->origin);
			VectorCopy (ent->msg_angles[0], ent->angles);
		}
		else
		{	// if the delta is large, assume a teleport and don't lerp.
			// Cap viewentity extrapolation (frac>1) — camera/weapon must
			// not overshoot then snap back.  Step-movers are handled by
			// the LERP_MOVESTEP branch above; everything else (continuous
			// movers, projectiles) keeps the per-tick msg_origins lerp.
			f = (i == cl.viewentity && frac > 1) ? 1 : frac;
			for (j = 0; j < 3; j++)
			{
				delta[j] = ent->msg_origins[0][j] - ent->msg_origins[1][j];

				if (delta[j] > 100 || delta[j] < -100)
				{
					f = 1;		// assume a teleportation, not a motion
					ent->lerpflags |= LERP_RESETMOVE | LERP_RESETANIM;
				}
			}

		// interpolate the origin and angles
			for (j = 0; j < 3; j++)
			{
				ent->origin[j] = ent->msg_origins[1][j] + f*delta[j];

				d = ent->msg_angles[0][j] - ent->msg_angles[1][j];
				if (d > 180)
					d -= 360;
				else if (d < -180)
					d += 360;
				ent->angles[j] = ent->msg_angles[1][j] + f*d;
			}

		}

		/* Your own new shot is drawn from the gun from here on, lights
		 * and trail included; oldorg becomes where its trail starts.  A
		 * shot not yet proven to be one is not drawn at all. */
		if (!CL_Muzzle_Apply (ent, oldorg))
		{
			ent->forcelink = false;
			continue;
		}

	//	if (ent->effects & EF_BRIGHTFIELD);
	//		R_EntityParticles (ent);

		/* The 2021 Quake rerelease's quad and pent lights, where Quake's
		 * reading of bits 16 and 32 applies (quake_effects.h, #1291);
		 * `effects' is what is left for Hexen II's. */
		qexlights = QuakeEffects_ClientLights (FS_QuakeMode (), i, cl.maxclients) ?
			ent->effects & (QEX_EF_QUADLIGHT | QEX_EF_PENTALIGHT) : 0;
		effects = ent->effects & ~qexlights;

		if (effects & EF_DARKFIELD)
			R_DarkFieldParticles (ent);

		/* Per-entity dynamic-light gate, hoisted above the whole dlight run
		 * below.  XF_NO_DLIGHT is misc_modelpimp spawnflag 64, documented as
		 * "cast no dynamic light at all" -- but until uhexen2-vyfi it was only
		 * tested by the torch-glow and EF_ILLUMINATE branches, so a mapper who
		 * set it on a model whose entities also carry EF_LIGHT or EF_DIMLIGHT
		 * still got a light, with nothing to explain why.
		 *
		 * EF_MUZZLEFLASH is deliberately NOT gated.  The flag exists so a
		 * mapper can stop a prop's standing light from bleeding through a wall;
		 * a muzzle flash is a 0.1s event belonging to the act of firing, not to
		 * the model's own lighting, and it already has its own switch in
		 * gl_missile_glows.  Suppressing it would change weapon feel for any
		 * model that happens to be pimped.  Revisit if a mapper asks.
		 *
		 * One lookup serves every branch; pimp_gs is the glow_settings block
		 * the torch and cast-light branches read their colour and radius from.
		 */
		profile = NULL;
		if (r_dlight_profiles.integer && r_dynamic.integer && gl_extra_dynamic_lights.integer &&
		    ent->model->type == mod_alias && ent->model->light_profile &&
		    (i != cl.viewentity || chase_active.integer) && !(ent->effects & EF_NODRAW) &&
		    ent->alpha != ENTALPHA_ZERO &&
		    (!ent->model->light_profile->torch || gl_torch_dlight.integer))
			profile = ent->model->light_profile;

		pflags = R_GetPimpFlags (ent, &pimp_gs);
		nodlight = (pflags & XF_NO_DLIGHT) != 0;

#ifdef GLQUAKE
		if ((ent->effects & EF_MUZZLEFLASH) || (ent->lerpflags & LERP_FLASH_HELD))
			R_AliasMuzzleFlash (i, false);
#endif
		if ((ent->effects & EF_MUZZLEFLASH) && gl_missile_glows.integer)
		{
			vec3_t		fv, rv, uv;

			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin,  dl->origin);
			dl->origin[2] += 16;
			AngleVectors (ent->angles, fv, rv, uv);
			VectorMA (dl->origin, 18, fv, dl->origin);
			dl->radius = (200 + (rand() & 31)) * gl_flashintensity.value;
			dl->minlight = 32;
			dl->die = cl.time + 0.1;
			// Make the dynamic light yellow
			dl->color[0] = 1.0;
			dl->color[1] = 1.0;
			dl->color[2] = 0.5;
			dl->color[3] = 0.7;
		}
		if ((ent->effects & EF_BRIGHTLIGHT) && !nodlight)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin,  dl->origin);
			dl->origin[2] += 16;
			dl->radius = (400 + (rand() & 31)) * gl_flashintensity.value;
			dl->die = cl.time + 0.001;
			dl->color[0] = 0.8;
			dl->color[1] = 0.8;
			dl->color[2] = 1.0;
			dl->color[3] = 0.7;
		}
		if ((ent->effects & EF_DIMLIGHT) && !nodlight)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin,  dl->origin);
			dl->radius = (200 + (rand() & 31)) * gl_flashintensity.value;
			dl->die = cl.time + 0.001;
			dl->color[0] = 0.8;
			dl->color[1] = 0.6;
			dl->color[2] = 0.2;
			dl->color[3] = 0.7;
		}

		/* Ironwail's colours (cl_main.c CL_RelinkEntities), at
		 * EF_DIMLIGHT's radius as here */
		if ((qexlights & QEX_EF_QUADLIGHT) && !nodlight)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin,  dl->origin);
			dl->radius = (200 + (rand() & 31)) * gl_flashintensity.value;
			dl->die = cl.time + 0.001;
			dl->color[0] = 0.25;
			dl->color[1] = 0.25;
			dl->color[2] = 1.0;
			dl->color[3] = 0.7;
		}
		if ((qexlights & QEX_EF_PENTALIGHT) && !nodlight)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin,  dl->origin);
			dl->radius = (200 + (rand() & 31)) * gl_flashintensity.value;
			dl->die = cl.time + 0.001;
			dl->color[0] = 1.0;
			dl->color[1] = 0.25;
			dl->color[2] = 0.25;
			dl->color[3] = 0.7;
		}

		if ((effects & EF_DARKLIGHT) && !nodlight)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin,  dl->origin);
			dl->radius = 200.0 + (rand() & 31);
			dl->die = cl.time + 0.001;
			dl->dark = true;
		}
		if ((ent->effects & EF_LIGHT) && !nodlight)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin,  dl->origin);
			dl->radius = 200;	/* torch: fixed radius, not scaled by gl_flashintensity */
			dl->die = cl.time + 0.001;
			dl->color[0] = 0.8;
			dl->color[1] = 0.4;
			dl->color[2] = 0.2;
			dl->color[3] = 0.7;
		}

		/* Wall torch dynamic lights — cast small dlight for
		 * torch-flagged models so they illuminate nearby entities */
		{
			float *gs = pimp_gs;
			if (gl_torch_dlight.integer && (pflags & XF_TORCH_GLOW) && !nodlight &&
			    !profile && !(pflags & EF_ILLUMINATE))
			{
				dl = CL_AllocDlight (i);
				VectorCopy (ent->origin, dl->origin);
				dl->origin[2] += 8;
				dl->radius = 150;
				dl->die = cl.time + 0.001;
				dl->color[0] = gs[COLOR_R];
				dl->color[1] = gs[COLOR_G];
				dl->color[2] = gs[COLOR_B];
				dl->color[3] = 0.7f;
			}
		}

		/* Inky: misc_modelpimp cast light */
		if ((pflags & EF_ILLUMINATE) && !nodlight)
			CL_PimpCastLight (i, ent->origin, pimp_gs);

		/* Use per-entity trail flags from PimpModel overrides if set,
		 * otherwise fall back to the shared model flags */
		{
		int mflags = R_GetEntityModelFlags(ent);

		/* A single owner for the entity's light. Explicit gamecode lights
		 * and mapper decisions win; the profile replaces only automatic
		 * torch/trail lighting, never the particle trail itself. */
		if (profile && !nodlight && !(pflags & EF_ILLUMINATE) &&
		    !(ent->effects & (EF_BRIGHTLIGHT | EF_DIMLIGHT | EF_DARKLIGHT | EF_LIGHT)) &&
		    !((ent->effects & EF_MUZZLEFLASH) && gl_missile_glows.integer))
			CL_ProfileLight (i, ent, profile);

		if (mflags & EF_GIB)
			R_RocketTrail (oldorg, ent->origin, 2);
		else if (mflags & EF_ZOMGIB)
			R_RocketTrail (oldorg, ent->origin, 4);
		else if (mflags & EF_BLOODSHOT)
			R_RocketTrail (oldorg, ent->origin, 17);
		else if (mflags & EF_TRACER)
			R_RocketTrail (oldorg, ent->origin, 3);
		else if (mflags & EF_TRACER2)
			R_RocketTrail (oldorg, ent->origin, 5);
		else if (mflags & EF_ROCKET)
			R_RocketTrail (oldorg, ent->origin, 0);
		else if (mflags & EF_FIREBALL)
		{
			R_RocketTrail (oldorg, ent->origin, rt_fireball);
			if (!profile)
				CL_TrailLight (i, ent->origin, 120, 0.01, 0.8f, 0.2f, 0.2f);
		}
		else if (mflags & EF_ACIDBALL)
		{
			R_RocketTrail (oldorg, ent->origin, rt_acidball);
			if (!profile)
				CL_TrailLight (i, ent->origin, 120, 0.01, 0.2f, 0.8f, 0.2f);
		}
		else if (mflags & EF_ICE)
		{
			R_RocketTrail (oldorg, ent->origin, rt_ice);
		}
		else if (mflags & EF_SPIT)
		{
			R_RocketTrail (oldorg, ent->origin, rt_spit);
			if (!profile)
				CL_TrailLight (i, ent->origin, -120, 0.05, 0.2f, 0.6f, 0.2f);
		}
		else if (mflags & EF_SPELL)
		{
			R_RocketTrail (oldorg, ent->origin, rt_spell);
		}
		else if (mflags & EF_GRENADE)
			R_RocketTrail (oldorg, ent->origin, 1);
		else if (mflags & EF_TRACER3)
			R_RocketTrail (oldorg, ent->origin, 6);
		else if (mflags & EF_VORP_MISSILE)
		{
			R_RocketTrail (oldorg, ent->origin, rt_vorpal);
			if (!profile && gl_extra_dynamic_lights.integer)
				CL_TrailLight (i, ent->origin, 240, 0.01, 0.3f, 0.3f, 0.8f);
		}
		else if (mflags & EF_SET_STAFF)
		{
			R_RocketTrail (oldorg, ent->origin,rt_setstaff);
		}
		else if (mflags & EF_MAGICMISSILE)
		{
			if ((rand() & 3) < 1)
				R_RocketTrail (oldorg, ent->origin, rt_magicmissile);
			if (!profile && gl_extra_dynamic_lights.integer)
				CL_TrailLight (i, ent->origin, 240, 0.01, 0.1f, 0.1f, 0.8f);
		}
		else if (mflags & EF_BONESHARD)
		{
			R_RocketTrail (oldorg, ent->origin, rt_boneshard);
		}
		else if (mflags & EF_SCARAB)
		{
			R_RocketTrail (oldorg, ent->origin, rt_scarab);
			if (!profile && gl_extra_dynamic_lights.integer)
				CL_TrailLight (i, ent->origin, 240, 0.01, 0.9f, 0.6f, 0.1f);
		}
		} /* end mflags block */

		ent->forcelink = false;

		if (i == cl.viewentity && !chase_active.integer)
			continue;

		if (ent->effects & EF_NODRAW)
			continue;

#ifndef GLQUAKE
		/* Brushes select their edge pass later. WEBSOFT also reads sprite
		 * and alias alpha directly: synthesizing a persistent drawflag
		 * would change skin blending and survive the end of a fade. */
		if (!ent->model || ent->model->type != mod_brush)
		{
			if (ent->alpha == ENTALPHA_ZERO)
				continue;
#ifndef WEBSOFT
			if (ent->alpha != ENTALPHA_DEFAULT && !ENTALPHA_OPAQUE(ent->alpha))
				ent->drawflags |= DRF_TRANSLUCENT;
#endif
		}
#endif

		if (cl_numvisedicts < MAX_VISEDICTS)
		{
			cl_visedicts[cl_numvisedicts] = ent;
			cl_numvisedicts++;
		}
	}

	/* Once per frame, after the loop: the controllers it never sees */
	CL_PimpSelfLights ();
}


/*
===============
CL_UpdateDevStats

Sample the per-frame client counts, and remember the high-water mark.

Sampled here rather than at each pool's own update because that is the one
point where all of them have finished moving for this frame -- CL_UpdateEffects
and CL_UpdateTEnts are what create and retire effects and streams, so counting
before them would report last frame's numbers under this frame's name.

The efrag and stream counts come from the code that owns those pools
(r_efrag.c, cl_tent.c); only the ones that are a plain walk of a fixed array
are counted here.  The server's two -- edicts and packet size -- are filled in
by the server, and stay at their last value while a client is connected to a
remote one, which is the truth about what this process knows.
===============
*/
static void CL_UpdateDevStats (void)
{
	int	i, effects, dlights;

	if (!devstats.integer)
		return;

	for (i = effects = 0; i < MAX_EFFECTS; i++)
		if (cl.Effects[i].type)
			effects++;

	for (i = dlights = 0; i < MAX_DLIGHTS; i++)
		if (cl_dlights[i].die >= cl.time && cl_dlights[i].radius)
			dlights++;

	dev_stats.visedicts = cl_numvisedicts;
	dev_stats.effects   = effects;
	dev_stats.dlights   = dlights;
	dev_stats.efrags    = cl.num_efrags;

	if (dev_stats.visedicts > dev_peakstats.visedicts) dev_peakstats.visedicts = dev_stats.visedicts;
	if (dev_stats.effects   > dev_peakstats.effects)   dev_peakstats.effects   = dev_stats.effects;
	if (dev_stats.dlights   > dev_peakstats.dlights)   dev_peakstats.dlights   = dev_stats.dlights;
	if (dev_stats.efrags    > dev_peakstats.efrags)    dev_peakstats.efrags    = dev_stats.efrags;
	if (dev_stats.streams   > dev_peakstats.streams)   dev_peakstats.streams   = dev_stats.streams;
	if (dev_stats.edicts    > dev_peakstats.edicts)    dev_peakstats.edicts    = dev_stats.edicts;
	if (dev_stats.packetsize > dev_peakstats.packetsize) dev_peakstats.packetsize = dev_stats.packetsize;
}

/*
===============
CL_ReadFromServer

Read all incoming data from the server
===============
*/
int CL_ReadFromServer (void)
{
	int	ret;

#if defined(H2W_INTEGRATED)
	HWCL_Frame ();
	if (HWCL_Active ())
	{
		CL_Muzzle_HWAck (HWCL_IncomingAcknowledged ());
		/* HexenWorld owns its socket and netchan; do not ask the Hexen II
		 * qsocket layer to read a null cls.netcon.  Its retained snapshots
		 * feed the maintained renderer through the same relink path as H2. */
		CL_AdvanceTime ();
		HWCL_ApplyState ();
		CL_RelinkEntities ();
		HWCL_LinkPackedProjectiles ();
		CL_UpdateEffects ();
		CL_Muzzle_ApplyEffects ();	/* idle unless cl_muzzle_hw slid one */
		CL_UpdateTEnts ();
		HWCL_UpdateTempEntities ();
		CL_UpdateDevStats ();
		return 0;
	}
	/* Only a live network game needs a qsocket.  Demo playback has none --
	 * CL_GetMessage reads cls.demofh -- so gating on cls.netcon alone froze
	 * every demo at the loading plaque until "load timeout".  That is the
	 * whole menu for mods that drive their front end from startdemos (Storm
	 * of the Thyrion, Shadows of Chaos), so it read as "mod loading broken".
	 * GitHub #209. */
	if (!cls.netcon && !cls.demoplayback)
		return 0;
#endif

	/* Demo playback runs this clock at cls.demospeed, which is what pause,
	 * slow motion and fast-forward actually are.  uhexen2-ofl9. */
	CL_AdvanceTime ();

	do
	{
		ret = CL_GetMessage ();
		if (ret == -1)
		{
#if defined(H2W_INTEGRATED)
			/* A provisional qsocket that dies before one H2 message is no
			 * stronger evidence than one that stays silent. */
			if (CL_AutoProtocolFallback (true))
				return 0;
#endif
			Host_Error ("%s: lost server connection", __thisfunc__);
		}
		if (!ret)
			break;

		/* Serverinfo clears cl during parsing. Publish the arrival time
		 * afterwards so the network indicator survives a map change. */
		const double received = realtime;
		CL_ParseServerMessage ();
		cl.last_received_message = received;
		CL_DemoKeyframe ();	/* demo rewind, GitHub #76 */
#if defined(H2W_INTEGRATED)
		/* Control traffic and svc_nop do not prove the server will speak H2.
		 * Commit only once the ordinary parser advances H2 signon. */
		if (cls.signon > 0)
			cl_auto_h2_pending = false;
#endif
	} while (ret && cls.state == ca_connected);

#if defined(H2W_INTEGRATED)
	/* Drain a signon packet already waiting in the socket before applying the
	 * deadline. This matters after a long render/filesystem stall. */
	if (CL_AutoProtocolFallback (false))
		return 0;
#endif
	if (cl_shownet.integer)
		Con_Printf ("\n");

	CL_RelinkEntities ();
	CL_UpdateEffects ();
	CL_Muzzle_ApplyEffects ();
	CL_UpdateTEnts ();

	CL_UpdateDevStats ();

// bring the links up to date
	return 0;
}

/*
=================
CL_LatchFixAngle

Remember the view angle the server just forced, and when.

QC sets .fixangle to pin the view -- death cams, scripted cameras, custom
menus -- and it does so once per QC think, which is every HX_FRAME_TIME
(0.05s) at best.  The engine samples mouse, pad and gyro every render frame
now, so between two forces there are several frames of unopposed input that
the renderer sees.  Vanilla could not hit this: one server frame per render
frame meant a setangle landed after input on every frame.  uhexen2-g8lb
=================
*/
void CL_LatchFixAngle (void)
{
	VectorCopy (cl.viewangles, cl.fixangle_angles);
	cl.fixangle_time = realtime;
}

/*
=================
CL_FixAngleHeld

True while a forced angle is still in force, i.e. recent enough that the
server is presumed to still be setting .fixangle rather than to have set it
once and stopped.

`hold` is a duration, not a tick count, and it deliberately exceeds one
server tick: the forces arrive at the QC think cadence (0.05s), not at the
tick rate, so a window of one or two ticks would expire between them at any
sv_physfps above 20 and let the view drift -- which is the bug.  It is a
heuristic because the protocol carries no "still forcing" state: QC sets the
field per think and the engine clears it on send, so neither end knows the
intended duration.  Erring long costs a one-shot fixangle (a teleport) a few
tens of milliseconds of held view, which is what vanilla's 20 Hz server frame
did anyway.
=================
*/
qboolean CL_FixAngleHeld (double hold)
{
	if (hold <= 0 || cl.fixangle_time <= 0)
		return false;

	return (realtime - cl.fixangle_time) < hold;
}

/*
=================
CL_SendCmd
=================
*/
void CL_SendCmd (void)
{
	usercmd_t	cmd;
#if defined(H2W_INTEGRATED)
	int		buttons, edges, impulse;
#endif

#if defined(H2W_INTEGRATED)
	if (HWCL_Active ())
	{
		if (cls.signon != SIGNONS)
			return;

		CL_BaseMove (&cmd);
		cmd.forwardmove += cl.pendingcmd.forwardmove;
		cmd.sidemove += cl.pendingcmd.sidemove;
		cmd.upmove += cl.pendingcmd.upmove;
		memset (&cl.pendingcmd, 0, sizeof(cl.pendingcmd));
		cmd.forwardmove += cl.analogmove.forwardmove;
		cmd.sidemove += cl.analogmove.sidemove;
		cmd.upmove += cl.analogmove.upmove;
		/* Sampled once: both of these clear the input state they read. */
		buttons = CL_GetButtonBits (&edges);
		impulse = CL_GetImpulse ();
		HWCL_PredictUsercmd (&cmd, buttons, impulse);
		/* cl_muzzle_hw's round trip; a choked tick's stamp is
		 * overwritten by the send that really spends the sequence */
		CL_Muzzle_HWSent (HWCL_OutgoingSequence ());
		HWCL_SendCmd (&cmd, buttons, edges, impulse);
		return;
	}
#endif

	if (cls.state != ca_connected)
		return;

	if (cls.signon == SIGNONS)
	{
	// get basic movement from keyboard
		CL_BaseMove (&cmd);

	// merge accumulated mouse movement from render-rate sampling, then the
	// analog sticks' latest sample.  The two are drained differently on
	// purpose: pendingcmd holds deltas, so a tick consumes them and they are
	// cleared; analogmove holds a rate, so it is added and LEFT ALONE, and
	// IN_Move re-samples it each render frame.  Clearing it here would make
	// the commanded speed depend on render_fps / sv_physfps -- see the field
	// comment in client.h.
		cmd.forwardmove += cl.pendingcmd.forwardmove;
		cmd.sidemove += cl.pendingcmd.sidemove;
		cmd.upmove += cl.pendingcmd.upmove;
		memset (&cl.pendingcmd, 0, sizeof(cl.pendingcmd));

		cmd.forwardmove += cl.analogmove.forwardmove;
		cmd.sidemove += cl.analogmove.sidemove;
		cmd.upmove += cl.analogmove.upmove;

	// send the unreliable message
		CL_SendMove (&cmd);
	}

	if (cls.demoplayback)
	{
		SZ_Clear (&cls.message);
		return;
	}

// send the reliable message
	if (!cls.message.cursize)
		return;		// no message at all

	if (!NET_CanSendMessage (cls.netcon))
	{
		Con_DPrintf ("%s: can't send\n", __thisfunc__);
		return;
	}

	if (NET_SendMessage (cls.netcon, &cls.message) == -1)
		Host_Error ("%s: lost server connection", __thisfunc__);

	SZ_Clear (&cls.message);
}

static void CL_Sensitivity_save_f (void)
{
	static float save_sensitivity = 3;
	if (Cmd_Argc() != 2)
	{
		Con_Printf ("sensitivity_save <save/restore>\n");
	}
	else if (q_strcasecmp(Cmd_Argv(1),"save") == 0)
	{
		save_sensitivity = sensitivity.value;
	}
	else if (q_strcasecmp(Cmd_Argv(1),"restore") == 0)
	{
		Cvar_SetValueQuick (&sensitivity, save_sensitivity);
	}
}

/*
=================
CL_TestFixtureAllowed

The gate on testparticles (r_part.c) and testentity, which put fixed content
in front of the camera for the GL-against-SDL_GPU sweeps (#340 P3b,
tools/sweep-particles-gpu.steps): every effect in the game spawns from rand ()
and the frame time, so no two runs see the same particles.  Cheat-gated on
noclip's conditions (no deathmatch, no coop, skill 2 or under) plus a server
in this process, since both commands act on the local client alone.
=================
*/
qboolean CL_TestFixtureAllowed (void)
{
	if (cls.state != ca_connected || !cl.worldmodel || !sv.active ||
	    *sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)
	{
		Con_Printf ("%s: single player only, skill 2 or under\n", Cmd_Argv (0));
		return false;
	}
	return true;
}

/*
=================
CL_TestEntity_f

`testentity <model> <x> <y> <z> [<pitch> <yaw> <roll> [<frame> [<drawflags>]]]'
adds a sprite or alias model as a static entity, as a map's makestatic does,
which lasts until the next map.  The particle sweep's sprites are these: an oriented one flush with a
wall is decided by the sprite's polygon offset alone.
=================
*/
static void CL_TestEntity_f (void)
{
	entity_t	*ent;
	qmodel_t	*mod;
	fshandle_t	fh;
	byte		id[4];
	unsigned int	ident;
	size_t		n;
	int		i, argc = Cmd_Argc ();

	if (argc != 5 && argc != 8 && argc != 9 && argc != 10)
	{
		Con_Printf ("usage: testentity <model> <x> <y> <z> "
			    "[<pitch> <yaw> <roll> [<frame> [<drawflags>]]]\n");
		return;
	}
	if (!CL_TestFixtureAllowed ())
		return;
	if (cl.num_statics >= MAX_STATIC_ENTITIES)
	{
		Con_Printf ("testentity: too many static entities\n");
		return;
	}
	/* By the file's ident, which is what Mod_LoadModel dispatches on: any
	 * other file loads as a brush model, and a .bsp loaded mid-map renames
	 * the map's own inline models ("*1"..) to its submodels, under every
	 * entity already pointing at them. */
	if (FS_OpenFileHandle (Cmd_Argv (1), &fh, NULL) < 0)
	{
		Con_Printf ("testentity: can't find %s\n", Cmd_Argv (1));
		return;
	}
	n = FS_fread (id, 1, 4, &fh);
	FS_fclose (&fh);
	ident = id[0] | (id[1] << 8) | (id[2] << 16) | ((unsigned int) id[3] << 24);
	if (n != 4 || (ident != IDSPRITEHEADER && ident != IDPOLYHEADER && ident != RAPOLYHEADER))
	{
		Con_Printf ("testentity: %s is not a sprite or an alias model\n", Cmd_Argv (1));
		return;
	}
	mod = Mod_ForName (Cmd_Argv (1), false);
	if (!mod || (mod->type != mod_sprite && mod->type != mod_alias))
	{
		Con_Printf ("testentity: can't load %s\n", Cmd_Argv (1));
		return;
	}

	ent = &cl_static_entities[cl.num_statics++];
	memset (ent, 0, sizeof(*ent));
	ent->model = mod;
	ent->colormap = vid.colormap;
	for (i = 0; i < 3; i++)
	{
		ent->origin[i] = atof (Cmd_Argv (2 + i));
		ent->angles[i] = (argc >= 8) ? atof (Cmd_Argv (5 + i)) : 0.0f;
	}
	if (argc >= 9)
		ent->frame = atoi (Cmd_Argv (8));
	if (argc >= 10)
		ent->drawflags = atoi (Cmd_Argv (9));
	VectorCopy (ent->origin, ent->baseline.origin);
	VectorCopy (ent->angles, ent->baseline.angles);
	ent->baseline.frame = ent->frame;
	ent->baseline.drawflags = ent->drawflags;
	R_AddEfrags (ent);
}

/*
=================
CL_Init
=================
*/
void CL_Init (void)
{
	SZ_Init (&cls.message, NULL, 1024);

	CL_InitInput ();
	CL_InitTEnts ();
	CL_InitEffects();
	CL_Muzzle_Init ();
	CSQC_RegisterCvars ();
	CSQC_InitBuiltins ();
#if defined(H2W_INTEGRATED)
	HWCL_Init ();
#endif

//
// register our commands
//
	Cvar_RegisterVariable (&cl_name);
	Cvar_RegisterVariable (&cl_color);
	Cvar_RegisterVariable (&cl_playerclass);
	Cvar_RegisterVariable (&cl_language);
	Cvar_RegisterVariable (&cl_upspeed);
	Cvar_RegisterVariable (&cl_forwardspeed);
	Cvar_RegisterVariable (&cl_backspeed);
	Cvar_RegisterVariable (&cl_sidespeed);
	Cvar_SetCallback (&cl_backspeed, CL_FixedSpeedChanged);
	Cvar_SetCallback (&cl_sidespeed, CL_FixedSpeedChanged);
	Cvar_RegisterVariable (&cl_movespeedkey);
	Cvar_RegisterVariable (&cl_alwaysrun);
	Cvar_RegisterVariable (&cl_maxpitch);
	Cvar_RegisterVariable (&cl_minpitch);
	Cvar_RegisterVariable (&cl_yawspeed);
	Cvar_RegisterVariable (&cl_pitchspeed);
	Cvar_RegisterVariable (&cl_mwheelpitch);
	Cvar_RegisterVariable (&devstats);
	Cvar_RegisterVariable (&cl_anglespeedkey);
	Cvar_RegisterVariable (&cl_shownet);
	Cvar_RegisterVariable (&cl_nolerp);
	Cvar_RegisterVariable (&r_lerpmove);
	Cvar_RegisterVariable (&r_dlight_profiles);
	Cvar_RegisterVariable (&freelook);
	Cvar_RegisterVariable (&cl_startdemos);
	Cvar_RegisterVariable (&cl_startmenu);
	Cvar_RegisterVariable (&lookspring);
	Cvar_RegisterVariable (&lookstrafe);
	Cvar_RegisterVariable (&sensitivity);
	Cvar_RegisterVariable (&mwheelthreshold);

	Cvar_RegisterVariable (&m_pitch);
	Cvar_RegisterVariable (&m_yaw);
	Cvar_RegisterVariable (&m_forward);
	Cvar_RegisterVariable (&m_side);

	Cvar_RegisterVariable (&cfg_unbindall);
	Cvar_RegisterVariable (&cl_showunbound);

	Cmd_AddCommand ("entities", CL_PrintEntities_f);
	Cmd_AddCommand ("r_dlightinfo", CL_Dlightinfo_f);
	Cmd_AddCommand ("disconnect", CL_Disconnect_f);
	Cmd_AddCommand ("record", CL_Record_f);
	Cmd_AddCommand ("stop", CL_Stop_f);
	Cmd_AddCommand ("playdemo", CL_PlayDemo_f);
	CL_InitDemo ();	/* demoseek, GitHub #76 */
	Cmd_AddCommand ("timedemo", CL_TimeDemo_f);
	Cmd_AddCommand ("sensitivity_save", CL_Sensitivity_save_f);

	Cmd_AddCommand ("viewpos", CL_Viewpos_f);
	Cmd_AddCommand ("r_pos", CL_Viewpos_f);
	Cmd_AddCommand ("tracepos", CL_Tracepos_f);
	Cmd_AddCommand ("testentity", CL_TestEntity_f);
	CL_InitPrintCommands ();
}

