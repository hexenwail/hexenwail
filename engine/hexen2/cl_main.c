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

/* Continuous mouse look on every client. A saved freelook 0 still wins. */
cvar_t	freelook = {"freelook", "1", CVAR_ARCHIVE};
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
const double *const r_lightstyle_time = &cl.time;	/* client clock for R_AnimateLight */
dlight_t	cl_dlights[MAX_DLIGHTS];

int		cl_numvisedicts;

devstats_t	dev_stats, dev_peakstats;
/* Not archived: a diagnostic overlay you switch on to answer a question, the
 * same as r_speeds.  uhexen2-a5nn.34 */
cvar_t		devstats = {"devstats", "0", CVAR_NONE};
entity_t	*cl_visedicts[MAX_VISEDICTS];

#include "cl_entities.h"

/* cl_inlude.rs publishes all fields before either callback can abort the frame. */
enum { INTERMISSION_READY, INTERMISSION_LOAD_STRINGS, INTERMISSION_BAD_NUMBER };
extern int h2_setup_intermission (int, int, double, double, int *, int *, int *,
				   int *, const char **, int *, int *);

void CL_SetupIntermission (int num)
{
	switch (h2_setup_intermission (num, oem.integer, cl.time, realtime,
		&cl.intermission, &cl.completed_time, &cl.message_index, &cl.intermission_flags,
		&cl.intermission_pic, &cl.lasting_time, &cl.intermission_next))
	{
	case INTERMISSION_LOAD_STRINGS:
		Host_LoadStrings ();
		break;
	case INTERMISSION_BAD_NUMBER:
		Host_Error ("%s: Bad intermission number %d", __thisfunc__, cl.intermission);
	}
}

/*
=====================
CL_ClearState

=====================
*/
void CL_ClearState (void)
{
	CL_ShutdownCSProgs ();

	if (!sv.active)
		Host_ClearMemory ();

	h2_cl_clear (&cl, sizeof(cl), cl_static_entities, cl.num_statics, sizeof(entity_t));
	V_ResetPunchAngle ();
	/* cl.time restarts with the level, so a hit timed on the last one would
	 * come back once the clock caught up with it.  #808 */
	TextEff_BloodReset (&v_bloodscreen);
	CL_DemoKeys_Clear ();	/* keyframes belong to the level they were taken on (#76) */

	SZ_Clear (&cls.message);

	h2_cl_clear_pools (cl_efrags, sizeof(cl_efrags), cl_entities, sizeof(cl_entities),
			   cl_dlights, sizeof(cl_dlights), cl_lightstyle, sizeof(cl_lightstyle));
	CL_ClearTEnts();
	CL_ClearEffects();
	CL_Muzzle_Clear ();

	cl.free_efrags = h2_cl_link_pool (cl_efrags, MAX_EFRAGS, &cl.current_frame,
					&cl.current_sequence, &cl.reference_frame,
					&cl.last_frame, &cl.last_sequence, &cl.need_build);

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

