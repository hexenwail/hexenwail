/*
 * sv_main_hw_h4a.c -- the C original of HexenWorld's client drop and the
 * frame helpers around it, moved verbatim out of
 * engine/hexenworld/server/sv_main.c: the timeout, zombietime, password and
 * spectator_password cvars, SV_DropClient, SV_CheckTimeouts,
 * SV_GetConsoleCommands and SV_CheckVars.  SVC_DirectConnect (slice H4b,
 * sv_main_hw_h4b.c), SV_ReadPackets and SV_Frame, which sit among them, are
 * not here.
 * The differential harness beside this file includes it; no engine target
 * compiles it.  The engine's implementation is engine/rust/src/sv_main_hw.rs
 * (#469 slice H4a).
 *
 * (from sv_main.c -- hexenworld server main program)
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

/* sv_main.c's own includes, quakedef.h and huffman.h, come from the harness
 * (huffman.h is not needed here), and so do svs, sv, sv_globals, realtime,
 * dmMode, SpectatorDisconnect and the engine functions these call. */

static	cvar_t	timeout = {"timeout", "65", CVAR_NONE};		// seconds without any message
static	cvar_t	zombietime = {"zombietime", "2", CVAR_NONE};	// seconds to sink messages
								// after disconnect

static	cvar_t	password = {"password", "", CVAR_NONE};		// password for entering the game
static	cvar_t	spectator_password = {"spectator_password", "", CVAR_NONE};	// password for entering as a sepctator


/*
=====================
SV_DropClient

Called when the player is totally leaving the server, either willingly
or unwillingly.  This is NOT called if the entire server is quiting
or crashing.
=====================
*/
void SV_DropClient (client_t *drop)
{
	// add the disconnect
	MSG_WriteByte (&drop->netchan.message, svc_disconnect);

	if (drop->state == cs_spawned)
	{
		if (!drop->spectator)
		{
			// call the prog function for removing a client
			// this will set the body to a dead frame, among other things
			*sv_globals.self = EDICT_TO_PROG(drop->edict);
			PR_ExecuteProgram (*sv_globals.ClientDisconnect, "ClientDisconnect");
		}
		else if (SpectatorDisconnect)
		{
			// call the prog function for removing a client
			// this will set the body to a dead frame, among other things
			*sv_globals.self = EDICT_TO_PROG(drop->edict);
			PR_ExecuteProgram (SpectatorDisconnect, "SpectatorDisconnect");
		}
	}
	else if (dmMode.integer == DM_SIEGE && SV_PROGS_HAVE_SIEGE)
	{
		if (*PR_GetString(drop->edict->v.puzzle_inv1) != '\0')
		{
			// this guy has a puzzle piece, call this function anyway
			// to make sure he leaves it behind
			Con_Printf("Client in unspawned state had puzzle piece, forcing drop\n");
			*sv_globals.self = EDICT_TO_PROG(drop->edict);
			PR_ExecuteProgram (*sv_globals.ClientDisconnect, "ClientDisconnect");
		}
	}

	if (drop->spectator)
		Con_Printf ("Spectator %s removed\n",drop->name);
	else
		Con_Printf ("Client %s removed\n",drop->name);

	if (drop->download)
	{
		fclose (drop->download);
		drop->download = NULL;
	}

	drop->state = cs_zombie;		// become free in a few seconds
	drop->connection_started = realtime;	// for zombie timeout

	drop->old_frags = 0;
	drop->edict->v.frags = 0;
	drop->name[0] = 0;
	memset (drop->userinfo, 0, sizeof(drop->userinfo));

	// send notification to all remaining clients
	SV_FullClientUpdate (drop, &sv.reliable_datagram);
}


/*
==================
SV_CheckTimeouts

If a packet has not been received from a client in timeout.value
seconds, drop the conneciton.

When a client is normally dropped, the client_t goes into a zombie state
for a few seconds to make sure any final reliable message gets resent
if necessary
==================
*/
static void SV_CheckTimeouts (void)
{
	int		i;
	client_t	*cl;
	float	droptime;

	droptime = realtime - timeout.value;

	for (i = 0, cl = svs.clients; i < MAX_CLIENTS; i++, cl++)
	{
		if ( (cl->state == cs_connected || cl->state == cs_spawned)
			&& cl->netchan.last_received < droptime)
		{
			SV_BroadcastPrintf (PRINT_HIGH, "%s timed out\n", cl->name);
			SV_DropClient (cl);
			cl->state = cs_free;	// don't bother with zombie state
		}
		if (cl->state == cs_zombie && realtime - cl->connection_started > zombietime.value)
		{
			cl->state = cs_free;	// can now be reused
		}
	}
}


/*
===================
SV_GetConsoleCommands

Add them exactly as if they had been typed at the console
===================
*/
static void SV_GetConsoleCommands (void)
{
	const char	*cmd;

	while (1)
	{
		cmd = Sys_ConsoleInput ();
		if (!cmd)
			break;
		Cbuf_AddText (cmd);
	}
}


/*
===================
SV_CheckVars

===================
*/
static void SV_CheckVars (void)
{
	int	v;

	if (! ((password.flags | spectator_password.flags) & CVAR_CHANGED))
		return;

	password.flags &= ~CVAR_CHANGED;
	spectator_password.flags &= ~CVAR_CHANGED;

	v = 0;
	if (password.string[0] && strcmp(password.string, "none"))
		v |= 1;
	if (spectator_password.string[0] && strcmp(spectator_password.string, "none"))
		v |= 2;

	Con_Printf ("Updated needpass.\n");
	if (!v)
		Info_SetValueForKey (svs.info, "needpass", "", MAX_SERVERINFO_STRING);
	else
		Info_SetValueForKey (svs.info, "needpass", va("%i",v), MAX_SERVERINFO_STRING);
}
