/*
 * host_cmd.c -- console commands
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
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
#include "q_ctype.h"
#include "cl_hw.h"

static	double	old_svtime;
	/* sv.time of prev. level when changing levels, saved by changelevel2().
	 * used for adjusting time globalvars of progs by RestoreClients() when
	 * travelling levels back and forth (see clients.hc::ClientReEnter().  */

static int LoadGamestate (const char *level, const char *startspot, int ClientsMode);
static void RestoreClients (int ClientsMode);

#define TESTSAVE

/*
==================
Host_Quit_f
==================
*/

/* Ironwail's cl_confirmquit (uhexen2-a5nn.16), with upstream's default.
 * Nonzero keeps the confirmation prompt on the menu's Quit entry, 0 takes
 * that entry straight out.  Read in M_Menu_Quit_f, which is now the only thing
 * that asks.  1 and 2 differ only on pure Quake's quit screen, as upstream's
 * Simple and Classic: 2 picks one of Quake's insults, 1 asks "Leave QUAKE?".
 * Hexen II's own quit screen is the same for both.
 *
 * THE PROMPT BELONGS TO THE MENU, NOT TO THE `quit` COMMAND (GitHub #204).
 * Upstream raises it from here whenever the client is connected and the console
 * is closed, and that catches every scripted quit as well: `quit` in a cfg, in
 * a bind or on the command line opened a modal menu and left the engine
 * running.  A headless run cannot answer that prompt -- no key events arrive,
 * and the console cannot even be opened to retry, because with a connection
 * live the menu takes the grave key.  So every harness run sat in the prompt
 * until its own timeout killed it.  The two lines the hang was always reported
 * with, "Sending clc_disconnect" and "Client player removed", come from the
 * SIGTERM that timeout sends (SDL_EVENT_QUIT -> CL_Disconnect in in_sdl.c):
 * they are printed AFTER the hang, which is what made it look like a blocked
 * shutdown rather than a shutdown that never started.
 *
 * The accident worth guarding -- Escape, Quit, oops -- is reached through the
 * menu, and the menu still asks.  A `quit` command is an instruction, and the
 * dedicated server's own Host_Quit_f (engine/hexen2/server/host_cmd.c) has
 * always treated it as one. */
cvar_t	cl_confirmquit = {"cl_confirmquit", "2", CVAR_ARCHIVE};

void Host_Quit_f (void)
{
	CL_Disconnect ();
	Host_ShutdownServer(false);

	Sys_Quit ();
}


/*
==================
Host_Status_f
==================
*/
static void Host_Status_f (void)
{
	void	(*print_fn) (unsigned int, const char *, ...)
						FUNCP_PRINTF(2,3);
	client_t	*client;
	int			seconds;
	int			minutes;
	int			hours = 0;
	int			j;

	if (cmd_source == src_command)
	{
		if (!sv.active)
		{
			Cmd_ForwardToServer ();
			return;
		}
		print_fn = CON_Printf;
	}
	else
		print_fn = SV_ClientPrintf;

	print_fn (_PRINT_NORMAL, "host:    %s\n", Cvar_VariableString ("hostname"));
	print_fn (_PRINT_NORMAL, "version: %4.4f\n", ENGINE_VERSION);
	if (tcpipAvailable)
		print_fn (_PRINT_NORMAL, "tcp/ip:  %s\n", my_tcpip_address);
	print_fn (_PRINT_NORMAL, "map:     %s\n", sv.name);
	print_fn (_PRINT_NORMAL, "players: %i active (%i max)\n\n",
					net_activeconnections, svs.maxclients);
	for (j = 0, client = svs.clients; j < svs.maxclients; j++, client++)
	{
		if (!client->active)
			continue;
		seconds = (int)(net_time - NET_QSocketGetTime(client->netconnection));
		minutes = seconds / 60;
		if (minutes)
		{
			seconds -= (minutes * 60);
			hours = minutes / 60;
			if (hours)
				minutes -= (hours * 60);
		}
		else
			hours = 0;
		print_fn (_PRINT_NORMAL, "#%-2u %-16.16s  %3i  %2i:%02i:%02i\n",
					j + 1, client->name, (int)client->edict->v.frags,
					hours, minutes, seconds);
		print_fn (_PRINT_NORMAL, "   %s\n", NET_QSocketGetAddressString(client->netconnection));
	}
}


/*
==================
Host_God_f

Sets client to godmode
==================
*/
static void Host_God_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (*sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)
		return;

	sv_player->v.flags = (int)sv_player->v.flags ^ FL_GODMODE;
	if (!((int)sv_player->v.flags & FL_GODMODE) )
		SV_ClientPrintf (0, "godmode OFF\n");
	else
		SV_ClientPrintf (0, "godmode ON\n");
}

static void Host_Notarget_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (*sv_globals.deathmatch || skill.integer > 2)
		return;

	sv_player->v.flags = (int)sv_player->v.flags ^ FL_NOTARGET;
	if (!((int)sv_player->v.flags & FL_NOTARGET) )
		SV_ClientPrintf (0, "notarget OFF\n");
	else
		SV_ClientPrintf (0, "notarget ON\n");
}

static void Host_Noclip_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (*sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)
		return;

	if (sv_player->v.movetype != MOVETYPE_NOCLIP)
	{
		sv_player->v.movetype = MOVETYPE_NOCLIP;
		SV_ClientPrintf (0, "noclip ON\n");
	}
	else
	{
		sv_player->v.movetype = MOVETYPE_WALK;
		SV_ClientPrintf (0, "noclip OFF\n");
	}
}

/*
==================
Host_Fly_f

Ironwail's fly: toggle MOVETYPE_FLY, or set it with `fly 1` / `fly 0`.  Only
the movetype changes, as upstream; Raven's own flight cheat (impulse 39,
player_fly in impulse.hc) also gives a 100 upward push and a hover bob, and
the Ring of Flight keeps its own timer, which still ends in MOVETYPE_WALK.
Neither is touched here, so the three can be mixed without one stranding the
other.  Cheat-gated like noclip and impulse 39, not like upstream's
deathmatch-only test: single player, skill <= 2.  GitHub #1274.
==================
*/
static void Host_Fly_f (void)
{
	qboolean	on;

	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (*sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)
		return;

	switch (Cmd_Argc())
	{
	case 1:
		on = (sv_player->v.movetype != MOVETYPE_FLY);
		break;
	case 2:
		on = (atof (Cmd_Argv(1)) != 0);
		break;
	default:
		SV_ClientPrintf (0, "fly [value] : toggle fly mode. values: 0 = off, 1 = on\n");
		return;
	}
	sv_player->v.movetype = on ? MOVETYPE_FLY : MOVETYPE_WALK;
	SV_ClientPrintf (0, "flymode %s\n", on ? "ON" : "OFF");
}

/*
==================
Host_SetPos_f

Teleport the player, so a specific spot in a map can be reached without
playing to it.  Ironwail and QuakeSpasm both have this; it is here because
uhexen2-nnwb needs a player standing in a named trigger volume before the
mover it arms will run, and "ask the reporter to walk there" is not a repro
anyone can re-run.

One deliberate difference from Ironwail's: this does NOT force MOVETYPE_NOCLIP.
Noclip physics link the player with touch_triggers off, so a player parked
inside a trigger_activate by a noclipping setpos would never fire it -- which
is the entire reason this command exists here.  The link below passes true, so
whatever is at the destination fires on arrival.  Type `noclip` first if you
want to land inside geometry.

Cheat-gated exactly like noclip: single player, skill <= 2.
==================
*/
static void Host_SetPos_f (void)
{
	int	i;

	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (*sv_globals.deathmatch || *sv_globals.coop || skill.integer > 2)
		return;

	if (Cmd_Argc() != 4 && Cmd_Argc() != 7)
	{
		SV_ClientPrintf (0, "usage:\n");
		SV_ClientPrintf (0, "   setpos <x> <y> <z>\n");
		SV_ClientPrintf (0, "   setpos <x> <y> <z> <pitch> <yaw> <roll>\n");
		SV_ClientPrintf (0, "current position is %i %i %i %i %i %i\n",
				 (int)sv_player->v.origin[0],
				 (int)sv_player->v.origin[1],
				 (int)sv_player->v.origin[2],
				 (int)sv_player->v.v_angle[0],
				 (int)sv_player->v.v_angle[1],
				 (int)sv_player->v.v_angle[2]);
		return;
	}

	/* whatever momentum they had belongs to where they were, not to here */
	VectorClear (sv_player->v.velocity);

	for (i = 0; i < 3; i++)
		sv_player->v.origin[i] = atof (Cmd_Argv(1 + i));

	if (Cmd_Argc() == 7)
	{
		for (i = 0; i < 3; i++)
		{
			sv_player->v.angles[i] = atof (Cmd_Argv(4 + i));
			sv_player->v.v_angle[i] = sv_player->v.angles[i];
		}
		/* sv_main.c honours this and sends svc_setangle, so the client's
		 * view follows instead of snapping back on the next usercmd. */
		sv_player->v.fixangle = 1;
	}

	SV_LinkEdict (sv_player, true);
}


/*
==================
Host_Ping_f

==================
*/
static void Host_Ping_f (void)
{
	int		i, j;
	float		total;
	client_t	*client;

	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	SV_ClientPrintf (0, "Client ping times:\n");
	for (i = 0, client = svs.clients; i < svs.maxclients; i++, client++)
	{
		if (!client->active)
			continue;
		total = 0;
		for (j = 0; j < NUM_PING_TIMES; j++)
			total += client->ping_times[j];
		total /= NUM_PING_TIMES;
		SV_ClientPrintf (0, "%4i %s\n", (int)(total*1000), client->name);
	}
}

/*
===============================================================================

SERVER TRANSITIONS

===============================================================================
*/


/*
======================
Host_Map_f

handle a 
map <servername>
command from the console.  Active clients are kicked off.
======================
*/
static void Host_Map_f (void)
{
	int		i;
	char	name[MAX_QPATH];

	if (Cmd_Argc() < 2)	//no map name given
	{
		Con_Printf ("map <levelname>: start a new server\n");
		if (cls.state == ca_disconnected)
			return;
		if (cls.state == ca_connected)
		{
			Con_Printf ("Current level: %s [ %s ]\n",
					cl.levelname, cl.mapname);
			return;
		}
		// (cls.state == ca_dedicated)
		if (sv.active)
		{
			Con_Printf ("Current level: %s [ %s ]\n",
					SV_GetLevelname(), sv.name);
		}
		return;
	}

	if (cmd_source != src_command)
		return;

	cls.demonum = -1;		// stop demo loop in case this fails

	CL_Disconnect ();
	Host_WaitForSaveThread();
	Host_ShutdownServer(false);

	Key_SetDest (key_game);		// remove console or menu
	SCR_BeginLoadingPlaque ();
	SCR_SetLoadingStatus ("Loading map %s", Cmd_Argv(1));

	info_mask = 0;
	if (!coop.integer && deathmatch.integer)
		info_mask2 = 0x80000000;
	else
		info_mask2 = 0;

	svs.serverflags = 0;		// haven't completed an episode yet
	q_strlcpy (name, Cmd_Argv(1), sizeof(name));

	/* The one place the gamecode choice is allowed to change.  This is the
	 * "start a new server" command and it has just torn the old one down, so
	 * nothing is mid-campaign.  changelevel and savegame loads deliberately
	 * do NOT latch: a campaign has to finish on the gamecode it began with,
	 * and a save's progdefs CRC is checked against whatever gets loaded.
	 * uhexen2-vbnx. */
	PR_LatchGamecode ();

	/* A console map bypasses the class menu. Worldspawn needs a class
	 * for precaching before the local client sends its choice at signon. */
	if (svs.maxclients == 1 && !coop.integer && !deathmatch.integer &&
	    (cl_playerclass.integer < CLASS_PALADIN || cl_playerclass.integer > MAX_PLAYER_CLASS ||
	     cl_playerclass.value != cl_playerclass.integer))
	{
		Con_Printf ("Invalid single-player class; using Paladin.\n");
		Cvar_SetValue ("_cl_playerclass", CLASS_PALADIN);
	}

	SV_SpawnServer (name, NULL);

	if (!sv.active)
	{
		/* We set key_dest to key_game above on the assumption the map
		 * would load.  It didn't, so there is no game to have focus:
		 * cls.state is ca_disconnected, con_forcedup is true, and the
		 * console is what's actually on screen.  Leaving key_dest at
		 * key_game made the console key take Con_ToggleConsole_f's
		 * "already up, close it" branch and drop the user into the main
		 * menu instead, from where the console was then unreachable.
		 * Point key_dest at what is being drawn so the error above is
		 * both visible and dismissable.  uhexen2-k490 */
		Key_SetDest (key_console);
		return;
	}

	if (cls.state != ca_dedicated)
	{
		loading_stage = 2;

		memset (cls.spawnparms, 0, MAX_MAPSTRING);
		for (i = 2; i < Cmd_Argc(); i++)
		{
			q_strlcat (cls.spawnparms, Cmd_Argv(i), MAX_MAPSTRING);
			q_strlcat (cls.spawnparms, " ", MAX_MAPSTRING);
		}

		Cmd_ExecuteString ("connect local", src_command);
	}
}

/*
==================
Host_AutoLoad

Ironwail's: on death, load the last save made or loaded on this map instead
of restarting it.  Hexen II dies two ways -- `restart restore`, and with parm7
set a changelevel / changelevel2 back to the same map (client.hc respawn) --
and all three call this first.  sv_autoload 0 is off, 1 asks, 2 loads while
the player is dead, 3 loads on any restart.  Single player only, never during
an intermission.

Two departures, both forced.  Upstream runs the load with a nested
Cbuf_Execute and falls back if it fails; our load Host_Errors on a missing
save rather than returning, so instead the save is checked for here -- a
deleted one falls back to the plain restart -- and the load is queued
in front of whatever the buffer holds next.  And saves are directories, so
"exists" means its info.dat.  GitHub #410.
==================
*/
extern	cvar_t	sv_autoload;

static qboolean Host_AutoLoad (void)
{
	char	info[MAX_OSPATH];
	int	error_state;

	if (!sv_autoload.value || !sv.lastsave[0] || svs.maxclients != 1 || cl.intermission)
		return false;

	Host_WaitForSaveThread ();	/* a save made a moment ago is still being written */
	FS_MakePath_BUF (FS_USERDIR, &error_state, info, sizeof(info),
			 va("%s/info.dat", sv.lastsave));
	if (error_state || Sys_FileType (info) != FS_ENT_FILE)
	{
		sv.lastsave[0] = '\0';
		return false;
	}

	if (sv_autoload.value < 2.f)
	{
		if (!SCR_ModalMessage ("Load last save? (y/n)", 0.f))
		{
			sv.lastsave[0] = '\0';
			return false;
		}
	}
	else if (sv_autoload.value < 3.f && svs.clients[0].edict->v.health > 0.f)
		return false;

	Con_Printf ("Autoloading %s...\n", sv.lastsave);
	Cbuf_InsertText (va("load \"%s\"\n", sv.lastsave));
	return true;
}

/*
==================
Host_Changelevel_f

Goes to a new map, taking all clients along
==================
*/
static void Host_Changelevel_f (void)
{
	char	level[MAX_QPATH];
	char	_startspot[MAX_QPATH];
	char	*startspot;

	if (Cmd_Argc() < 2)
	{
		Con_Printf ("changelevel <levelname> : continue game on a new level\n");
		return;
	}
	if (!sv.active || cls.demoplayback)
	{
		Con_Printf ("Only the server may changelevel\n");
		return;
	}

	q_snprintf (level, sizeof(level), "maps/%s.bsp", Cmd_Argv(1));
	if (!FS_FileExists(level, NULL))
		Host_Error ("%s: cannot find map %s", __thisfunc__, level);

	q_strlcpy (level, Cmd_Argv(1), sizeof(level));
	/* Back to the same map is how a parm7 death restarts (client.hc). */
	if (!q_strcasecmp (sv.name, level) && Host_AutoLoad ())
		return;
	if (Cmd_Argc() == 2)
		startspot = NULL;
	else
	{
		q_strlcpy (_startspot, Cmd_Argv(2), sizeof(_startspot));
		startspot = _startspot;
	}

	SV_SaveSpawnparms ();
	Host_WaitForSaveThread();
	SV_SpawnServer (level, startspot);
	if (!sv.active)
		Host_Error ("%s: cannot run map %s", __thisfunc__, level);
}

/*
==================
Host_Changelevel2_f

changing levels within a unit
==================
*/
static void Host_Changelevel2_f (void)
{
	char	level[MAX_QPATH];
	char	_startspot[MAX_QPATH];
	char	*startspot;

	if (Cmd_Argc() < 2)
	{
		Con_Printf ("changelevel2 <levelname> : continue game on a new level in the unit\n");
		return;
	}
	if (!sv.active || cls.demoplayback)
	{
		Con_Printf ("Only the server may changelevel\n");
		return;
	}

	q_snprintf (level, sizeof(level), "maps/%s.bsp", Cmd_Argv(1));
	if (!FS_FileExists(level, NULL))
		Host_Error ("%s: cannot find map %s", __thisfunc__, level);

	q_strlcpy (level, Cmd_Argv(1), sizeof(level));
	/* Back to the same map is how a parm7 death restarts (client.hc). */
	if (!q_strcasecmp (sv.name, level) && Host_AutoLoad ())
		return;
	if (Cmd_Argc() == 2)
		startspot = NULL;
	else
	{
		q_strlcpy (_startspot, Cmd_Argv(2), sizeof(_startspot));
		startspot = _startspot;
	}

	SV_SaveSpawnparms ();
	Host_WaitForSaveThread();

	// save the current level's state
	old_svtime = sv.time;
	if (SaveGamestate(false) != 0)
		return;

	// try to restore the new level
	if (LoadGamestate(level, startspot, 0) != 0)
	{
		SV_SpawnServer (level, startspot);
		if (!sv.active)
			Host_Error ("%s: cannot run map %s", __thisfunc__, level);
		RestoreClients (0);
	}
}

/*
==================
Host_Restart_f

Restarts the current server for a dead player
==================
*/
static void Host_Restart_f (void)
{
	char	mapname[MAX_QPATH];
	char	startspot[MAX_QPATH];

	if (cls.demoplayback || !sv.active)
		return;

	if (cmd_source != src_command)
		return;

	if (Host_AutoLoad ())
		return;

	q_strlcpy (mapname, sv.name, sizeof(mapname));	// mapname gets cleared in spawnserver
	q_strlcpy (startspot, sv.startspot, sizeof(startspot));

	if (Cmd_Argc() == 2 && q_strcasecmp(Cmd_Argv(1),"restore") == 0)
	{
		if (LoadGamestate(mapname, startspot, 3) != 0)
		{
			SV_SpawnServer (mapname, startspot);
			if (!sv.active)
				Host_Error ("%s: cannot restart map %s", __thisfunc__, mapname);
			RestoreClients (0);
		}
	}
	else
	{
		SV_SpawnServer (mapname, startspot);
		if (!sv.active)
			Host_Error ("%s: cannot restart map %s", __thisfunc__, mapname);
	}
}

/*
==================
Host_Reconnect_f

This command causes the client to wait for the signon messages again.
This is sent just before a server changes levels
==================
*/
static void Host_Reconnect_f (void)
{
	R_ClearParticles ();	//jfm: for restarts which didn't use to clear parts.

	if (oem.integer && cl.intermission == 9)	// Matrox m3D bundle version's ending
	{
		CL_Disconnect();
		return;
	}

	if (cls.demoplayback)	// cross-map demo playback fix from Baker
		return;

	SCR_BeginLoadingPlaque ();
	cls.signon = 0;		// need new connection messages
}

/*
=====================
Host_Connect_f

User command to connect to server
=====================
*/
static void Host_Connect_f (void)
{
	char	name[MAX_QPATH];

	cls.demonum = -1;		// stop demo loop in case this fails
	Key_SetDest (key_game);		// remove console or menu
	if (cls.demoplayback)
	{
		CL_StopPlayback ();
		CL_Disconnect ();
	}
	q_strlcpy (name, Cmd_Argv(1), sizeof(name));
	/* Up before the handshake, so the connect and its retries are on the
	 * plaque's status line too, not just the signon after it.  A failed
	 * connect drops it again through Host_Error.  Disconnect first: leaving
	 * a HexenWorld server ends the plaque (HWCL_Disconnect).  GitHub #571. */
	if (cls.state == ca_connected)
		CL_Disconnect ();
	SCR_BeginLoadingPlaque ();
	/* A local game connects over loopback, instantly: keep "Loading map"
	 * from Host_Map_f rather than show a network stage in single player. */
	if (q_strcasecmp (name, "local"))
		SCR_SetLoadingStatus ("Connecting to %s...", name);
	CL_EstablishConnection (name);
#if defined(H2W_INTEGRATED)
	/* A rejected hw:// address has already reported itself; leaving the
	 * plaque up would only freeze the screen until "load timeout". */
	if (!q_strncasecmp (name, "hw://", 5) && !HWCL_Active ())
	{
		SCR_EndLoadingPlaque ();
		return;
	}
#endif
	Host_Reconnect_f ();
}


/*
===============================================================================

LOAD / SAVE GAME

===============================================================================
*/

static char	savename[MAX_OSPATH], savedest[MAX_OSPATH];

/*
===============
Host_SavegameComment

Writes a SAVEGAME_COMMENT_LENGTH character comment describing the game saved
===============
*/
static void Host_SavegameComment (char *text)
{
	size_t		i;
	char		temp[20];
	const char	*levelname;

	for (i = 0; i < SAVEGAME_COMMENT_LENGTH; i++)
	{
		text[i] = ' ';
	}

/* see SAVEGAME_COMMENT_LENGTH definition in quakedef.h */
	levelname = SV_GetLevelname ();
	i = strlen(levelname);
	if (i > 20)
		i = 20;
	memcpy (text, levelname, i);

	Sys_DateTimeString (temp);
	temp[16] = '\0'; // eliminate seconds
	i = strlen(temp);
	memcpy (text+21, temp, i);

// convert space to _ to make stdio happy
	for (i = 0; i < SAVEGAME_COMMENT_LENGTH; i++)
	{
		if (text[i] == ' ')
			text[i] = '_';
	}

	text[SAVEGAME_COMMENT_LENGTH] = '\0';
}

/*
===============
Host_SaveGameToName

The body of the save command, addressed by name rather than by Cmd_Argv, so
something other than a player at the console can ask for a save.  Split out for
the autosave (uhexen2-a5nn.31), which wants exactly this and no second argument
-- upstream's autosave passes one to its own save command, and growing ours to
match would put an argument at the console that nobody asked for.

Returns false and says why if it declines.  `quiet` suppresses the "Saving game
to ..." line only; refusals are always printed, because a save that did not
happen is worth a line whoever asked for it.
===============
*/
qboolean Host_SaveGameToName (const char *p, qboolean quiet)
{
	int		i, error_state;

	if (!p || !*p || *p == '.' || strstr(p, ".."))
	{
		Con_Printf ("Invalid save name.\n");
		return false;
	}

	for (i = 0; i < svs.maxclients; i++)
	{
		if (svs.clients[i].active && (svs.clients[i].edict->v.health <= 0) )
		{
			Con_Printf ("Can't savegame with a dead player\n");
			return false;
		}
	}

	if (Host_IsSaving()) {
		Con_Printf ("Save: waiting for previous save to finish...\n");
		Host_WaitForSaveThread();
	}

	error_state = SaveGamestate (false);
	// don't bother doing more if SaveGamestate failed
	if (error_state)
		return false;

	FS_MakePath_BUF (FS_USERDIR, &error_state, savename, sizeof(savename), p);
	if (error_state)
	{
		Con_Printf ("%s: save directory name too long\n", __thisfunc__);
		return false;
	}
	if (Sys_mkdir(savename, false) != 0)
	{
		Con_Printf ("Unable to create save directory\n");
		return false;
	}

	/* Unlink stale clients.gip before worker copies */
	{
		char tmppath[MAX_OSPATH];
		FS_MakePath_BUF(FS_USERDIR, NULL, tmppath, sizeof(tmppath), "clients.gip");
		Sys_unlink(tmppath);
	}

	FS_MakePath_BUF (FS_USERDIR, NULL, savedest, sizeof(savedest), p);
	if (!quiet)
		Con_Printf ("Saving game to %s...\n", savedest);

	{
		savedata_t sd;
		memset(&sd, 0, sizeof(sd));
		sd.version        = SAVEGAME_VERSION;
		Host_SavegameComment(sd.comment);
		for (i = 0; i < NUM_SPAWN_PARMS; i++)
			sd.spawn_parms[i] = svs.clients->spawn_parms[i];
		sd.current_skill  = current_skill;
		q_strlcpy(sd.mapname, sv.name, sizeof(sd.mapname));
		sd.sv_time        = (float)sv.time;
		sd.maxclients     = svs.maxclients;
		sd.deathmatch_val = deathmatch.value;
		sd.coop_val       = coop.value;
		sd.teamplay_val   = teamplay.value;
		sd.randomclass_val= randomclass.value;
		sd.playerclass_val= cl_playerclass.value;
		sd.info_mask      = info_mask;
		sd.info_mask2     = info_mask2;
		/* Client-side inventory selection: not an entity field, so this adds
		 * nothing to the .gip entity data and leaves gamecode/fieldsets alone.
		 * The writers append it as the last line of info.dat.  uhexen2-1knr. */
		sd.inv_artifact   = SB_GetSelectedArtifact();
		FS_MakePath_BUF(FS_USERDIR, NULL, sd.savedest, sizeof(sd.savedest), p);
		q_strlcpy(sd.userdir, FS_GetUserdir(), sizeof(sd.userdir));
		Host_SubmitSave(&sd);
	}

	q_strlcpy (sv.lastsave, p, sizeof(sv.lastsave));	/* sv_autoload, #410 */
	return true;
}


/*
===============
Host_Savegame_f
===============
*/
static void Host_Savegame_f (void)
{
	if (cmd_source != src_command)
		return;

	if (!sv.active)
	{
		Con_Printf ("Not playing a local game.\n");
		return;
	}

	if (cl.intermission)
	{
		Con_Printf ("Can't save in intermission.\n");
		return;
	}

#ifndef TESTSAVE
	if (svs.maxclients != 1)
	{
		Con_Printf ("Can't save multiplayer games.\n");
		return;
	}
#endif

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("save <savename> : save a game\n");
		return;
	}

	Host_SaveGameToName (Cmd_Argv(1), false);
}


/*
===============
Host_DeleteSave_f
===============
*/
static void Host_DeleteSave_f (void)
{
	const char	*p;
	int	err;

	if (cmd_source != src_command)
		return;

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("deletesave <savename> : delete a saved game\n");
		return;
	}

	p = Cmd_Argv(1);
	if (*p == '.' || strstr(p, ".."))
	{
		Con_Printf ("Invalid save name.\n");
		return;
	}

	FS_MakePath_BUF (FS_USERDIR, &err, savename, sizeof(savename), p);
	if (!err)
		Host_DeleteSave (savename);
}


/*
===============
Host_Loadgame_f
===============
*/
static void Host_Loadgame_f (void)
{
	FILE	*f;
	char		mapname[MAX_QPATH];
	float		playtime;
	char		str[32768];
	int		version = -1;
	int		i, error_state;
	int		tempi;
	float		tempf;
	edict_t		*ent;
	float		spawn_parms[NUM_SPAWN_PARMS];

	if (cmd_source != src_command)
		return;

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("load <savename> : load a game\n");
		return;
	}

	cls.demonum = -1;		// stop demo loop in case this fails
	CL_Disconnect();
	Host_WaitForSaveThread();
	Host_RemoveGIPFiles(NULL);
	Key_SetDest (key_game);		// remove console or menu

	FS_MakePath_BUF (FS_USERDIR, &error_state, savename, sizeof(savename), Cmd_Argv(1));
	if (error_state)
	{
		Con_Printf ("%s: save directory name too long\n", __thisfunc__);
		return;
	}
	Con_Printf ("Loading game from %s...\n", savename);

	if (q_snprintf(savedest, sizeof(savedest), "%s/info.dat", savename) >= (int)sizeof(savedest))
	{
		Host_Error ("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
		return;
	}

	f = Sys_fopen (savedest, "r");
	if (!f)
	{
		Host_Error ("%s: ERROR: couldn't open savefile", __thisfunc__);
		return;
	}

	if (fscanf (f, "%i\n", &version) != 1 || version != SAVEGAME_VERSION)
	{
		fclose (f);
		Host_Error ("Savegame is version %i, not %i", version, SAVEGAME_VERSION);
		return;
	}
	/* Width-limited: a save is untrusted input, and an unbounded
	 * %s into a stack buffer is a smash, not a parse error.  The
	 * comment itself is discarded; a missing one is caught by the
	 * checked reads below. */
	fscanf (f, "%32767s\n", str);
	for (i = 0; i < NUM_SPAWN_PARMS; i++)
		fscanf (f, "%f\n", &spawn_parms[i]);
// this silliness is so we can load 1.06 save files, which have float skill values
	if (fscanf (f, "%f\n", &tempf) != 1)
	{
		fclose (f);
		Host_Error ("%s: ERROR: truncated savefile", __thisfunc__);
		return;
	}
	current_skill = (int)(tempf + 0.1);
	Cvar_SetValue ("skill", current_skill);

	Cvar_Set ("deathmatch", "0");
	Cvar_Set ("coop", "0");
	Cvar_Set ("teamplay", "0");
	Cvar_Set ("randomclass", "0");

	/* mapname is MAX_QPATH; without the width limit a long token
	 * in info.dat overflowed it, and without the return check a
	 * truncated one left it uninitialised for LoadGamestate(). */
	if (fscanf (f, "%63s\n", mapname) != 1)
	{
		fclose (f);
		Host_Error ("%s: ERROR: truncated savefile", __thisfunc__);
		return;
	}
	fscanf (f, "%f\n", &playtime);

	tempi = -1;
	fscanf (f, "%d\n", &tempi);
	/* svs.clients was allocated for maxclientslimit at startup
	 * (Host_FindMaxClients), and that is the hard limit: a save
	 * asking for more -- a coop save loaded into a single-player
	 * start, or a corrupt count -- walked every client loop past
	 * the allocation.  Clamp to what exists, as MaxPlayers_f
	 * does for the console command. */
	if (tempi >= 1)
		svs.maxclients = tempi > svs.maxclientslimit ? svs.maxclientslimit : tempi;

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
	if (tempf >= 0)
		Cvar_SetValue ("deathmatch", tempf);

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
	if (tempf >= 0)
		Cvar_SetValue ("coop", tempf);

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
	if (tempf >= 0)
		Cvar_SetValue ("teamplay", tempf);

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
	if (tempf >= 0)
		Cvar_SetValue ("randomclass", tempf);

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
	if (tempf >= 0)
		Cvar_SetValue ("_cl_playerclass", tempf);

	// mission pack, objectives strings
	fscanf (f, "%u\n", &info_mask);
	fscanf (f, "%u\n", &info_mask2);

	/* Optional trailing field: the artifact the player had selected when the
	 * save was written.  Appended after info_mask2 rather than given a new
	 * SAVEGAME_VERSION so saves stay interchangeable in both directions -- an
	 * older engine stops reading here and ignores the extra line, and a save
	 * written before this field existed simply hits EOF, so the fscanf fails
	 * and the selection the running session was already carrying stands.  A
	 * value that is present but out of range (a corrupt info.dat) is a no-op
	 * inside SB_SetSelectedArtifact.  uhexen2-1knr. */
	if (fscanf (f, "%d\n", &tempi) == 1)
		SB_SetSelectedArtifact (tempi);

	fclose (f);

	Host_RemoveGIPFiles(FS_GetUserdir());

	FS_MakePath_BUF (FS_USERDIR, NULL, savedest, sizeof(savedest), Cmd_Argv(1));
	error_state = Host_CopyFiles(savedest, "*.gip", FS_GetUserdir());
	if (error_state)
	{
		Host_Error ("%s: The game could not be loaded properly!", __thisfunc__);
		return;
	}

	if (LoadGamestate(mapname, NULL, 2) != 0)
	{
		/* Same trap Host_Map_f had, and the same fix (uhexen2-k490).  We set
		 * key_dest to key_game at the top on the assumption the save would
		 * load; it didn't, so cls.state is disconnected, con_forcedup is true,
		 * and the console -- carrying the "Couldn't load map" LoadGamestate
		 * just printed -- is what is actually on screen, full height.  Leaving
		 * key_dest at key_game meant every keystroke went to a game that does
		 * not exist: the user got a console filling the screen with an error
		 * and no way to type into it, which is exactly how it was reported.
		 * uhexen2-lx4m
		 *
		 * Only here, not inside LoadGamestate: Host_Changelevel2_f and
		 * Host_Restart_f treat a nonzero return as recoverable and go on to
		 * SV_SpawnServer themselves, so pinning key_dest down there would
		 * strand a player in the console mid-campaign after a successful
		 * recovery. */
		Key_SetDest (key_console);
		return;
	}

	SV_SaveSpawnparms ();

	ent = EDICT_NUM(1);

	Cvar_SetValue ("_cl_playerclass", ent->v.playerclass);//this better be the same as above...

	// this may be rudundant with the setting in PR_LoadProgs, but not sure so its here too
	if (sv_globals.cl_playerclass)
		*sv_globals.cl_playerclass = ent->v.playerclass;

	svs.clients->playerclass = ent->v.playerclass;

	sv.paused = true;		// pause until all clients connect
	sv.loadgame = true;
	q_strlcpy (sv.lastsave, Cmd_Argv(1), sizeof(sv.lastsave));	/* sv_autoload, #410 */

	if (cls.state != ca_dedicated)
	{
		CL_EstablishConnection ("local");
		Host_Reconnect_f ();
	}
}

int SaveGamestate (qboolean ClientsOnly)
{
	FILE	*f;
	edict_t		*ent;
	int		i, error_state;
	int		start, end;
	char		comment[SAVEGAME_COMMENT_LENGTH+1];

	if (ClientsOnly)
	{
		start = 1;
		end = svs.maxclients+1;

		FS_MakePath_BUF (FS_USERDIR, &error_state, savename, sizeof(savename), "clients.gip");
		if (error_state)
		{
			Host_Error ("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
			return -1;
		}
	}
	else
	{
		start = 1;
		end = sv.num_edicts;

		FS_MakePath_VABUF (FS_USERDIR, &error_state, savename, sizeof(savename), "%s.gip", sv.name);
		if (error_state)
		{
			Host_Error ("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
			return -1;
		}
	}

	f = Sys_fopen (savename, "w");
	if (!f)
	{
		error_state = -1;
		Con_Printf ("%s: Unable to open %s for writing!\n", __thisfunc__, savename);
		goto finish;
	}

	fprintf (f, "%i\n", SAVEGAME_VERSION);

	if (!ClientsOnly)
	{
		Host_SavegameComment (comment);
		fprintf (f, "%s\n", comment);
	//	for (i = 0; i < NUM_SPAWN_PARMS; i++)
	//		fprintf (f, "%f\n", svs.clients->spawn_parms[i]);
		fprintf (f, "%f\n", skill.value);
		fprintf (f, "%s\n", sv.name);
		fprintf (f, "%f\n", sv.time);

	// write the light styles
		for (i = 0; i < MAX_LIGHTSTYLES; i++)
		{
			if (sv.lightstyles[i])
				fprintf (f, "%s\n", sv.lightstyles[i]);
			else
				fprintf (f, "m\n");
		}
		SV_SaveEffects (f);
		INV_SavePages(f);
		fprintf (f, "-1\n");
		ED_WriteGlobals (f);
	}
	else
		INV_SavePages(f);

	host_client = svs.clients;
	// save the client states
	for (i = start; i < end; i++)
	{
		ent = EDICT_NUM(i);
		if ((int)ent->v.flags & FL_ARCHIVE_OVERRIDE)
			continue;
		if (ClientsOnly)
		{
			if (host_client->active)
			{
				fprintf (f, "%i\n", i);
				ED_Write (f, ent);
				fflush (f);
			}
			host_client++;
		}
		else
		{
			fprintf (f, "%i\n", i);
			ED_Write (f, ent);
			fflush (f);
		}
	}

	error_state = ferror(f);
	fclose (f);

finish:
	if (error_state)
		Host_Error ("%s: The level could not be saved properly!", __thisfunc__);

	return error_state;
}

static void RestoreClients (int ClientsMode)
{
	int		i, j;
	edict_t		*ent;
	double		time_diff;

	if (LoadGamestate(NULL, NULL, 1) != 0)
		return;

/* O.S. -- mode 3 is only in response to the single player game "restart restore"
 * command issued by progs.dat::client.hc::respawn() function.  No level change,
 * just respawning in the same map with the same playtime from when clients.gip
 * was saved, therefore there _CANNOT_ be a time_diff.  See uhexen2 bug #2176023:
 * http://sourceforge.net/tracker/?group_id=124987&atid=701006&aid=2176023&func=detail
 */
	time_diff = (ClientsMode == 3) ? 0 : sv.time - old_svtime;

	for (i = 0, host_client = svs.clients; i < svs.maxclients; i++, host_client++)
	{
		if (host_client->active)
		{
			ent = host_client->edict;

			//ent->v.colormap = NUM_FOR_EDICT(ent);
			ent->v.team = (host_client->colors & 15) + 1;
			ent->v.netname = PR_SetEngineString(host_client->name);
			ent->v.playerclass = host_client->playerclass;

			// copy spawn parms out of the client_t
			for (j = 0; j < NUM_SPAWN_PARMS; j++)
				sv_globals.parm[j] = host_client->spawn_parms[j];
			// call the spawn function
			*sv_globals.time = sv.time;
			*sv_globals.self = EDICT_TO_PROG(ent);
			G_FLOAT(OFS_PARM0) = time_diff;
			PR_ExecuteProgram (*sv_globals.ClientReEnter, "ClientReEnter");

			host_client->ex_inventory = SV_ClientInventoryPage (i);
		}
	}
	SaveGamestate (true);
}

static int LoadGamestate (const char *level, const char *startspot, int ClientsMode)
{
	FILE	*f;
	char		mapname[MAX_QPATH];
	float		playtime, sk;
	char		str[32768];
	const char	*start;
	int		i, r;
	edict_t		*ent;
	int		entnum;
	int		version = -1;
//	float		spawn_parms[NUM_SPAWN_PARMS];
	qboolean	auto_correct = false;

	if (ClientsMode == 1)	/* for RestoreClients() only: map must be active */
	{
		if (!sv.active)
		{
			Con_Printf ("%s: server not active\n", __thisfunc__);
			return -1;
		}
		FS_MakePath_BUF (FS_USERDIR, &r, savename, sizeof(savename), "clients.gip");
		if (r)
		{
			Host_Error ("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
			return -1;
		}
	}
	else
	{
		FS_MakePath_VABUF (FS_USERDIR, &r, savename, sizeof(savename), "%s.gip", level);
		if (r)
		{
			Host_Error ("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
			return -1;
		}

		if (ClientsMode != 2 && ClientsMode != 3)
			Con_Printf ("Loading game from %s...\n", savename);
	}

	f = Sys_fopen (savename, "r");
	if (!f)
	{
		if (ClientsMode == 2) /* caller: Host_Loadgame_f() */
			Host_Error ("%s: ERROR: couldn't open savefile", __thisfunc__);

		return -1;
	}

	if (fscanf (f, "%i\n", &version) != 1 || version != SAVEGAME_VERSION)
	{
		fclose (f);
		Host_Error ("Savegame is version %i, not %i", version, SAVEGAME_VERSION);
		return -1;
	}

	if (ClientsMode != 1)
	{
		/* Width-limited and checked, as in Host_Loadgame_f():
		 * mapname is MAX_QPATH, str is the 32K edict buffer, and
		 * sk/playtime feed Cvar_SetValue and sv.time, so a
		 * truncated .gip must fail here rather than spawn a map
		 * named by stack garbage. */
		fscanf (f, "%32767s\n", str);
	//	for (i = 0; i < NUM_SPAWN_PARMS; i++)
	//		fscanf (f, "%f\n", &spawn_parms[i]);
		if (fscanf (f, "%f\n", &sk) != 1 ||
		    fscanf (f, "%63s\n", mapname) != 1 ||
		    fscanf (f, "%f\n", &playtime) != 1)
		{
			fclose (f);
			Host_Error ("%s: ERROR: truncated savefile", __thisfunc__);
			return -1;
		}
		Cvar_SetValue ("skill", sk);

		SV_SpawnServer (mapname, startspot);
		if (!sv.active)
		{
			fclose (f);
			Con_Printf ("Couldn't load map\n");
			SCR_EndLoadingPlaque ();
			return -1;
		}

		SV_LoadLightstyles (f, str);
		SV_LoadEffects(f);
		SV_LoadInventory(f);
	}
	else if (ClientsMode == 1)
		SV_LoadInventory(f);

// load the edicts out of the savegame file
	ED_ResetDroppedFields ();

	while (!feof(f))
	{
		fscanf (f, "%i\n", &entnum);
		for (i = 0; i < (int) sizeof(str) - 1; i++)
		{
			r = fgetc (f);
			if (r == EOF || !r)
				break;
			str[i] = r;
			if (r == '}')
			{
				i++;
				break;
			}
		}
		if (i == (int) sizeof(str) - 1)
		{
			fclose (f);
			Host_Error ("%s: Loadgame buffer overflow", __thisfunc__);
		}
		str[i] = 0;
		start = str;
		start = COM_Parse(str);
		if (!com_token[0])
			break;		// end of file
		if (strcmp(com_token,"{"))
		{
			fclose (f);
			Host_Error ("%s: First token isn't a brace", __thisfunc__);
		}

		// parse an edict
		if (entnum == -1)
		{
			ED_ParseGlobals (start);
			// Need to restore this
			*sv_globals.startspot = PR_SetEngineString(sv.startspot);
		}
		else
		{
			ent = EDICT_NUM(entnum);
			/* default to active edict: ED_ParseEdict() set it
			 * to free if it really is free.  cf. ED_Write()  */
			ent->free = false;
			/* ED_ParseEdict() will always memset ent->v to 0,
			 * because SaveGamestate() doesn't write entnum 0 */
			ED_ParseEdict (start, ent);

			if (ClientsMode == 1 || ClientsMode == 2 || ClientsMode == 3)
				ent->v.stats_restored = true;

			// link it into the bsp tree
			if (!ent->free)
			{
				if (entnum >= sv.num_edicts)
				{
				/* This is necessary to restore "generated" edicts which were
				 * not available during the map parsing by ED_LoadFromFile().
				 * This includes items dropped by monsters, items "dropped" by
				 * an item_spawner such as the "prizes" in the Temple of Mars
				 * (romeric5), a health sphere generated by the Crusader's
				 * Holy Strength ability, or a respawning-candidate killed
				 * monster in the expansion pack's nightmare mode. -- THOMAS */
				/* Moved this into the if (!ent->free) construct: less debug
				 * chatter.  Even if this skips a free edict in between, the
				 * skipped free edict wasn't parsed by ED_LoadFromFile() and
				 * it will remain as a freed edict. (There is no harm because
				 * we are dealing with extra edicts not originally present in
				 * the map.)  -- O.S. */
					Con_DPrintf("%s: entnum %d >= sv.num_edicts (%d)\n",
							__thisfunc__, entnum, sv.num_edicts);
					sv.num_edicts = entnum + 1;
				}

				SV_LinkEdict (ent, false);
				if (ent->v.modelindex && ent->v.model)
				{
					i = SV_ModelIndex(PR_GetString(ent->v.model));
					if (i != ent->v.modelindex)
					{
						ent->v.modelindex = i;
						auto_correct = true;
					}
				}
			}
		}
	}

	fclose (f);

	/* A savegame carries no fingerprint of the gamecode that wrote it:
	 * Host_Loadgame_f validates SAVEGAME_VERSION and nothing else, and
	 * progs->crc is never consulted on load (it gates CLASS_DEMON and
	 * PR_LoadProgs's globals layout, nothing here).  Entity state is
	 * field-name/value text, so a save crossed onto a progs.dat with a
	 * different field set LOADS -- ED_ParseEdict just skips every key it
	 * cannot place, one Con_Printf at a time, and the player gets their
	 * game back with state missing and no idea why.
	 *
	 * Say it once, plainly, at the end, where it is not buried in the
	 * per-key noise.  Deliberately NOT a refusal: rejecting on a mismatch
	 * would break saves from other engines and from every mod, which is a
	 * far bigger blast radius than the problem.  uhexen2-acew. */
	{
		int dropped = ED_DroppedFields ();
		if (dropped > 0)
			Con_Printf ("WARNING: %d saved field%s could not be restored.\n"
				    "This save was written by different gamecode; some entity state is lost.\n",
				    dropped, (dropped == 1) ? "" : "s");
	}

	if (ClientsMode == 0)
	{
		sv.time = playtime;
		sv.paused = true;
		*sv_globals.serverflags = svs.serverflags;
		RestoreClients (0);
	}
	else if (ClientsMode == 2)
	{
		sv.time = playtime;
	}
	else if (ClientsMode == 3)
	{
		sv.time = playtime;
		*sv_globals.serverflags = svs.serverflags;
		RestoreClients (3);
	}

	if (ClientsMode != 1 && auto_correct)
	{
		Con_DPrintf("*** Auto-corrected model indexes!\n");
	}

//	for (i = 0; i < NUM_SPAWN_PARMS; i++)
//		svs.clients->spawn_parms[i] = spawn_parms[i];

	return 0;
}


//============================================================================

/*
======================
Host_Name_f
======================
*/
static void Host_Name_f (void)
{
	char	newName[32];
	char	*pdest;

	if (Cmd_Argc () == 1)
	{
		Con_Printf ("\"name\" is \"%s\"\n", cl_name.string);
		return;
	}
	if (Cmd_Argc () == 2)
		q_strlcpy (newName, Cmd_Argv(1), sizeof(newName));
	else
		q_strlcpy (newName, Cmd_Args(), sizeof(newName));
	newName[15] = 0;	// client_t structure actually says name[32].

	//this is for the fuckers who put braces in the name causing loadgame to crash.
	pdest = strchr(newName,'{');
	if (pdest)
	{
		*pdest = 0;	//zap the brace
		Con_Printf ("Illegal char in name removed!\n");
	}

	if (cmd_source == src_command)
	{
		if (strcmp(cl_name.string, newName) == 0)
			return;
		Cvar_Set ("_cl_name", newName);
#if defined(H2W_INTEGRATED)
		if (HWCL_Active ())
		{
			HWCL_SetInfo ("name", newName);
			return;
		}
#endif
		if (cls.state == ca_connected)
			Cmd_ForwardToServer ();
		return;
	}

	if (host_client->name[0] && strcmp(host_client->name, "unconnected") )
		if (strcmp(host_client->name, newName) != 0)
			Con_Printf ("%s renamed to %s\n", host_client->name, newName);
	strcpy (host_client->name, newName);
	host_client->edict->v.netname = PR_SetEngineString(host_client->name);

// send notification to all clients
	MSG_WriteByte (&sv.reliable_datagram, svc_updatename);
	MSG_WriteByte (&sv.reliable_datagram, host_client - svs.clients);
	MSG_WriteString (&sv.reliable_datagram, host_client->name);
}

extern const char *ClassNames[MAX_PLAYER_CLASS];	//from menu.c
static void Host_Class_f (void)
{
	float	newClass;

	if (Cmd_Argc () == 1)
	{
		Con_Printf("\"playerclass\" is %d (\"%s\")\n", cl_playerclass.integer,
			   (cl_playerclass.integer < 1 || cl_playerclass.integer > MAX_PLAYER_CLASS) ?
			   "unknown" : ClassNames[cl_playerclass.integer - 1]);
		return;
	}
	if (Cmd_Argc () == 2)
		newClass = atof(Cmd_Argv(1));
	else
		newClass = atof(Cmd_Args());

	if (newClass < 0 || newClass > MAX_PLAYER_CLASS)
	{
		Con_Printf("Invalid player class.\n");
		return;
	}

#if ENABLE_OLD_DEMO
	if (gameflags & GAME_OLD_DEMO && (newClass != CLASS_PALADIN && newClass != CLASS_THEIF))
	{
		Con_Printf("That class is not available in this demo version.\n");
		return;
	}
#endif	/* OLD_DEMO */
	if (newClass == CLASS_DEMON)
	{
		if (!(gameflags & GAME_PORTALS))
		{
			Con_Printf("That class is only available in the mission pack.\n");
			return;
		}
		if (sv.active && (progs->crc != PROGS_V112_CRC))
		{	/* FIXME: This isn't right!!!  A custom progs can actually
			 * support 5 classes and can have v1.11 structures at the
			 * same time.  I don't know a way to detect any such thing,
			 * hence this lame solution! -- O.S.  */
			Con_Printf("progs.dat in use doesn't support that class.\n");
			return;
		}
	}

	if (cmd_source == src_command)
	{
		Cvar_SetValue ("_cl_playerclass", newClass);

		// when class changes after map load, update cl_playerclass,
		// cl_playerclass should probably only be used in worldspawn, though.
		if (sv.active && sv_globals.cl_playerclass)
			*sv_globals.cl_playerclass = newClass;

#if defined(H2W_INTEGRATED)
		if (HWCL_Active ())
		{
			char	val[8];

			q_snprintf (val, sizeof(val), "%d", (int)newClass);
			HWCL_SetInfo ("playerclass", val);
			return;
		}
#endif
		if (cls.state == ca_connected)
			Cmd_ForwardToServer ();
		return;
	}

	if (sv.loadgame || host_client->playerclass)
	{
		if (host_client->edict->v.playerclass)
			newClass = host_client->edict->v.playerclass;
		else if (host_client->playerclass)
			newClass = host_client->playerclass;
	}

	host_client->playerclass = newClass;
	host_client->edict->v.playerclass = newClass;

	// Change the weapon model used
	*sv_globals.self = EDICT_TO_PROG(host_client->edict);
	PR_ChangePlayerWeapon ();

// send notification to all clients
	MSG_WriteByte (&sv.reliable_datagram, svc_updateclass);
	MSG_WriteByte (&sv.reliable_datagram, host_client - svs.clients);
	MSG_WriteByte (&sv.reliable_datagram, (byte)newClass);
}

static void Host_Say (qboolean teamonly)
{
	int		j;
	client_t	*client;
	client_t	*save;
	const char	*p;
	char		text[64], *p2;
	qboolean	quoted;
	qboolean	fromServer = false;

	if (cmd_source == src_command)
	{
		if (cls.state != ca_dedicated)
		{
			Cmd_ForwardToServer ();
			return;
		}
		fromServer = true;
		teamonly = false;
	}

	if (Cmd_Argc () < 2)
		return;

	save = host_client;

	p = Cmd_Args();
// remove quotes if present
	quoted = false;
	if (*p == '\"')
	{
		p++;
		quoted = true;
	}
// turn on color set 1
	if (!fromServer)
		q_snprintf (text, sizeof(text), "\001%s: %s", save->name, p);
	else
		q_snprintf (text, sizeof(text), "\001<%s> %s", hostname.string, p);

// check length & truncate if necessary
	j = (int) strlen(text);
	if (j >= (int) sizeof(text) - 1)
	{
		text[sizeof(text) - 2] = '\n';
		text[sizeof(text) - 1] = '\0';
	}
	else
	{
		p2 = text + j;
		while ((const char *)p2 > (const char *)text &&
			(p2[-1] == '\r' || p2[-1] == '\n' || (p2[-1] == '\"' && quoted)) )
		{
			if (p2[-1] == '\"' && quoted)
				quoted = false;
			p2[-1] = '\0';
			p2--;
		}
		p2[0] = '\n';
		p2[1] = '\0';
	}

	for (j = 0, client = svs.clients; j < svs.maxclients; j++, client++)
	{
		if (!client || !client->active || !client->spawned)
			continue;
		if (teamplay.integer && teamonly && client->edict->v.team != save->edict->v.team)
			continue;
		host_client = client;
		SV_ClientPrintf (0, "%s", text);
	}
	host_client = save;

	if (cls.state == ca_dedicated)
		Sys_Printf("%s", &text[1]);
}


static void Host_Say_f (void)
{
	Host_Say(false);
}


static void Host_Say_Team_f (void)
{
	Host_Say(true);
}


static void Host_Tell_f (void)
{
	int		j;
	client_t	*client;
	client_t	*save;
	const char	*p;
	char		text[64], *p2;
	qboolean	quoted;

	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (Cmd_Argc () < 3)
		return;

	p = Cmd_Args();
// remove quotes if present
	quoted = false;
	if (*p == '\"')
	{
		p++;
		quoted = true;
	}
	q_snprintf (text, sizeof(text), "%s: %s", host_client->name, p);

// check length & truncate if necessary
	j = (int) strlen(text);
	if (j >= (int) sizeof(text) - 1)
	{
		text[sizeof(text) - 2] = '\n';
		text[sizeof(text) - 1] = '\0';
	}
	else
	{
		p2 = text + j;
		while ((const char *)p2 > (const char *)text &&
			(p2[-1] == '\r' || p2[-1] == '\n' || (p2[-1] == '\"' && quoted)) )
		{
			if (p2[-1] == '\"' && quoted)
				quoted = false;
			p2[-1] = '\0';
			p2--;
		}
		p2[0] = '\n';
		p2[1] = '\0';
	}

	save = host_client;
	for (j = 0, client = svs.clients; j < svs.maxclients; j++, client++)
	{
		if (!client->active || !client->spawned)
			continue;
		if (q_strcasecmp(client->name, Cmd_Argv(1)))
			continue;
		host_client = client;
		SV_ClientPrintf (0, "%s", text);
		break;
	}
	host_client = save;
}


/*
==================
Host_Color_f
==================
*/
static void Host_Color_f (void)
{
	int		top, bottom;
	int		playercolor;

	if (Cmd_Argc() == 1)
	{
		Con_Printf ("\"color\" is \"%i %i\"\n", cl_color.integer >> 4, cl_color.integer & 0x0f);
		Con_Printf ("color <0-10> [0-10]\n");
		return;
	}

	if (Cmd_Argc() == 2)
		top = bottom = atoi(Cmd_Argv(1));
	else
	{
		top = atoi(Cmd_Argv(1));
		bottom = atoi(Cmd_Argv(2));
	}

	top &= 15;
	if (top > 13)
		top = 13;
	bottom &= 15;
	if (bottom > 13)
		bottom = 13;

	playercolor = top*16 + bottom;

	if (cmd_source == src_command)
	{
		Cvar_SetValue ("_cl_color", playercolor);
#if defined(H2W_INTEGRATED)
		if (HWCL_Active ())
		{
			char	val[8];

			q_snprintf (val, sizeof(val), "%d", top);
			HWCL_SetInfo ("topcolor", val);
			q_snprintf (val, sizeof(val), "%d", bottom);
			HWCL_SetInfo ("bottomcolor", val);
			return;
		}
#endif
		if (cls.state == ca_connected)
			Cmd_ForwardToServer ();
		return;
	}

	host_client->colors = playercolor;
	host_client->edict->v.team = bottom + 1;

// send notification to all clients
	MSG_WriteByte (&sv.reliable_datagram, svc_updatecolors);
	MSG_WriteByte (&sv.reliable_datagram, host_client - svs.clients);
	MSG_WriteByte (&sv.reliable_datagram, host_client->colors);
}

/*
==================
Host_Kill_f
==================
*/
static void Host_Kill_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (sv_player->v.health <= 0 && sv_player->v.deadflag != DEAD_NO)
	{
		SV_ClientPrintf (0, "Can't suicide -- already dead!\n");
		return;
	}

	*sv_globals.time = sv.time;
	*sv_globals.self = EDICT_TO_PROG(sv_player);
	PR_ExecuteProgram (*sv_globals.ClientKill, "ClientKill");
}


/*
==================
Host_Pause_f
==================
*/
static void Host_Pause_f (void)
{
	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (!pausable.integer)
		SV_ClientPrintf (0, "Pause not allowed.\n");
	else
	{
		sv.paused ^= 1;

		if (sv.paused)
		{
			SV_BroadcastPrintf ("%s paused the game\n", PR_GetString(sv_player->v.netname));
		}
		else
		{
			SV_BroadcastPrintf ("%s unpaused the game\n",PR_GetString(sv_player->v.netname));
		}

	// send notification to all clients
		MSG_WriteByte (&sv.reliable_datagram, svc_setpause);
		MSG_WriteByte (&sv.reliable_datagram, sv.paused);
	}
}

//===========================================================================


/*
==================
Host_PreSpawn_f
==================
*/
static void Host_PreSpawn_f (void)
{
	if (cmd_source == src_command)
	{
		Con_Printf ("prespawn is not valid from the console\n");
		return;
	}

	if (host_client->spawned)
	{
		Con_Printf ("prespawn not valid -- already spawned\n");
		return;
	}

	host_client->printcmds = !strcmp (Cmd_Argv(1), "printcmds");

	/* Start the signon list.  SV_SendSignonBuffer writes this one and
	 * SV_SendClientMessages walks out the rest, one reliable message each,
	 * appending svc_signonnum after the last -- so the client's state only
	 * advances once it has the whole thing.  uhexen2-z5wt. */
	host_client->signon_buffer = 0;
	SV_SendSignonBuffer (host_client);
}

/*
==================
Host_Spawn_f
==================
*/
static void Host_Spawn_f (void)
{
	int		i;
	client_t	*client;
	edict_t		*ent;

	if (cmd_source == src_command)
	{
		Con_Printf ("spawn is not valid from the console\n");
		return;
	}

	if (host_client->spawned)
	{
		Con_Printf ("Spawn not valid -- already spawned\n");
		return;
	}

// send all current names, colors, and frag counts
	SZ_Clear (&host_client->message);

// run the entrance script
	if (sv.loadgame)
	{	// loaded games are fully inited already
		// if this is the last client to be connected, unpause
		sv.paused = false;
	}
	else
	{
		// set up the edict
		ent = host_client->edict;
		sv.paused = false;

		if (!ent->v.stats_restored || deathmatch.integer)
		{
			memset (&ent->v, 0, progs->entityfields * 4);

			//ent->v.colormap = NUM_FOR_EDICT(ent);
			ent->v.team = (host_client->colors & 15) + 1;
			ent->v.netname = PR_SetEngineString(host_client->name);
			ent->v.playerclass = host_client->playerclass;

			PR_InitSpawnParms ();
			// call the spawn function
			*sv_globals.time = sv.time;
			*sv_globals.self = EDICT_TO_PROG(sv_player);
			PR_ExecuteProgram (*sv_globals.ClientConnect, "ClientConnect");

			if ((Sys_DoubleTime() - NET_QSocketGetTime(host_client->netconnection)) <= sv.time)
				Sys_Printf ("%s entered the game\n", host_client->name);

			PR_ExecuteProgram (*sv_globals.PutClientInServer, "PutClientInServer");
		}
	}

// send time of update
	MSG_WriteByte (&host_client->message, svc_time);
	MSG_WriteFloat (&host_client->message, sv.time);

	for (i = 0, client = svs.clients; i < svs.maxclients; i++, client++)
	{
		MSG_WriteByte (&host_client->message, svc_updatename);
		MSG_WriteByte (&host_client->message, i);
		MSG_WriteString (&host_client->message, client->name);

		MSG_WriteByte (&host_client->message, svc_updateclass);
		MSG_WriteByte (&host_client->message, i);
		MSG_WriteByte (&host_client->message, client->playerclass);

		MSG_WriteByte (&host_client->message, svc_updatefrags);
		MSG_WriteByte (&host_client->message, i);
		MSG_WriteShort (&host_client->message, client->old_frags);

		MSG_WriteByte (&host_client->message, svc_updatecolors);
		MSG_WriteByte (&host_client->message, i);
		MSG_WriteByte (&host_client->message, client->colors);
	}

// send all current light styles
	for (i = 0; i < SV_WireLightStyles (); i++)
	{
		MSG_WriteByte (&host_client->message, svc_lightstyle);
		MSG_WriteByte (&host_client->message, (char)i);
		MSG_WriteString (&host_client->message, sv.lightstyles[i]);
	}

//
// send some stats
//
	MSG_WriteByte (&host_client->message, svc_updatestat);
	MSG_WriteByte (&host_client->message, STAT_TOTALSECRETS);
	MSG_WriteLong (&host_client->message, *sv_globals.total_secrets);

	MSG_WriteByte (&host_client->message, svc_updatestat);
	MSG_WriteByte (&host_client->message, STAT_TOTALMONSTERS);
	MSG_WriteLong (&host_client->message, *sv_globals.total_monsters);

	MSG_WriteByte (&host_client->message, svc_updatestat);
	MSG_WriteByte (&host_client->message, STAT_SECRETS);
	MSG_WriteLong (&host_client->message, *sv_globals.found_secrets);

	MSG_WriteByte (&host_client->message, svc_updatestat);
	MSG_WriteByte (&host_client->message, STAT_MONSTERS);
	MSG_WriteLong (&host_client->message, *sv_globals.killed_monsters);

	SV_SpawnQuakeStats (host_client);

	SV_UpdateEffects(&host_client->message);

//
// send a fixangle
// Never send a roll angle, because savegames can catch the server
// in a state where it is expecting the client to correct the angle
// and it won't happen if the game was just loaded, so you wind up
// with a permanent head tilt
	ent = EDICT_NUM( 1 + (host_client - svs.clients) );
	MSG_WriteByte (&host_client->message, svc_setangle);
	for (i = 0; i < 2; i++)
		SV_WriteAngle (&host_client->message, ent->v.angles[i]);
	SV_WriteAngle (&host_client->message, 0);

	SV_WriteClientdataToMessage (host_client, sv_player, &host_client->message);

	MSG_WriteByte (&host_client->message, svc_signonnum);
	MSG_WriteByte (&host_client->message, 3);
	host_client->sendsignon = true;
}

/*
==================
Host_Begin_f
==================
*/
static void Host_Begin_f (void)
{
	if (cmd_source == src_command)
	{
		Con_Printf ("begin is not valid from the console\n");
		return;
	}

	PR_RestoreTorchSound ();
	host_client->spawned = true;
}

//===========================================================================


dfunction_t *ED_FindFunctioni (const char *fn_name);

static int strdiff (const char *s1, const char *s2)
{
	int	L1, L2, i;

	L1 = strlen(s1);
	L2 = strlen(s2);

	for (i = 0; (i < L1 && i < L2); i++)
	{
		if (q_tolower(s1[i]) != q_tolower(s2[i]))
			break;
	}

	return i;
}

static void Host_Create_f (void)
{
	const char	*FindName;
	dfunction_t	*Search, *func;
	edict_t		*ent;
	int		i, fLength, NumFound, Diff, NewDiff;

	if (!sv.active)
	{
		Con_Printf("server is not active!\n");
		return;
	}

	if (svs.maxclients != 1 || skill.integer > 2)
	{
		Con_Printf("can't cheat anymore!\n");
		return;
	}

	if (Cmd_Argc () == 1)
	{
		Con_Printf("create <quake-ed spawn function>\n");
		return;
	}

	FindName = Cmd_Argv(1);

	func = ED_FindFunctioni ( FindName );

	if (!func)
	{
		fLength = strlen(FindName);
		NumFound = 0;

		Diff = 999;

		for (i = 0; i < progs->numfunctions; i++)
		{
			Search = &pr_functions[i];
			if ( !q_strncasecmp(PR_GetString(Search->s_name), FindName, fLength) )
			{
				if (NumFound == 1)
				{
					Con_Printf("   %s\n", PR_GetString(func->s_name));
				}
				if (NumFound)
				{
					Con_Printf("   %s\n", PR_GetString(Search->s_name));
					NewDiff = strdiff(PR_GetString(Search->s_name), PR_GetString(func->s_name));
					if (NewDiff < Diff)
						Diff = NewDiff;
				}

				func = Search;
				NumFound++;
			}
		}

		if (!NumFound)
		{
			Con_Printf("Could not find spawn function\n");
			return;
		}

		if (NumFound != 1)
		{
			q_snprintf(key_lines[edit_line], MAXCMDLINE, ">create %s", PR_GetString(func->s_name));
			key_lines[edit_line][Diff+8] = 0;
			key_linepos = strlen(key_lines[edit_line]);
			return;
		}
	}

	Con_Printf("Executing %s...\n", PR_GetString(func->s_name));

	ent = ED_Alloc ();

	ent->v.classname = func->s_name;
	VectorCopy(r_origin,ent->v.origin);
	ent->v.origin[0] += vpn[0] * 80;
	ent->v.origin[1] += vpn[1] * 80;
	ent->v.origin[2] += vpn[2] * 80;
	VectorCopy(ent->v.origin,ent->v.absmin);
	VectorCopy(ent->v.origin,ent->v.absmax);
	ent->v.absmin[0] -= 16;
	ent->v.absmin[1] -= 16;
	ent->v.absmin[2] -= 16;
	ent->v.absmax[0] += 16;
	ent->v.absmax[1] += 16;
	ent->v.absmax[2] += 16;

	*sv_globals.self = EDICT_TO_PROG(ent);
	ignore_precache = true;
	PR_ExecuteProgram (func - pr_functions, PR_GetString(func->s_name));
	ignore_precache = false;
}

//===========================================================================


/*
==================
Host_Kick_f

Kicks a user off of the server
==================
*/
static void Host_Kick_f (void)
{
	const char	*who;
	const char	*message = NULL;
	client_t	*save;
	int			i;
	qboolean	byNumber = false;

	if (cmd_source == src_command)
	{
		if (!sv.active)
		{
			Cmd_ForwardToServer ();
			return;
		}
	}
	else if (*sv_globals.deathmatch)
		return;

	save = host_client;

	if (Cmd_Argc() > 2 && strcmp(Cmd_Argv(1), "#") == 0)
	{
		i = atof(Cmd_Argv(2)) - 1;
		if (i < 0 || i >= svs.maxclients)
			return;
		if (!svs.clients[i].active)
			return;
		host_client = &svs.clients[i];
		byNumber = true;
	}
	else
	{
		for (i = 0, host_client = svs.clients; i < svs.maxclients; i++, host_client++)
		{
			if (!host_client->active)
				continue;
			if (q_strcasecmp(host_client->name, Cmd_Argv(1)) == 0)
				break;
		}
	}

	if (i < svs.maxclients)
	{
		if (cmd_source == src_command)
		{
			if (cls.state == ca_dedicated)
				who = "Console";
			else
				who = cl_name.string;
		}
		else
			who = save->name;

		// can't kick yourself!
		if (host_client == save)
			return;

		if (Cmd_Argc() > 2)
		{
			message = COM_Parse(Cmd_Args());
			if (byNumber)
			{
				message++;			// skip the #
				while (*message == ' ')		// skip white space
					message++;
				message += strlen(Cmd_Argv(2));	// skip the number
			}
			while (*message && *message == ' ')
				message++;
		}
		if (message)
			SV_ClientPrintf (0, "Kicked by %s: %s\n", who, message);
		else
			SV_ClientPrintf (0, "Kicked by %s\n", who);
		SV_DropClient (false);
	}

	host_client = save;
}

/*
===============================================================================

DEBUGGING TOOLS

===============================================================================
*/

/*
==================
Host_Give_f
==================
*/
static void Host_Give_f (void)
{
	const char	*t;
	int	v;

	if (cmd_source == src_command)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (*sv_globals.deathmatch || skill.integer > 2)
		return;

	t = Cmd_Argv(1);
	v = atoi (Cmd_Argv(2));

	switch (t[0])
	{
		case '0':
		case '1':
		case '2':
		case '3':
		case '4':
		case '5':
		case '6':
		case '7':
		case '8':
		case '9':
			if (t[0] >= '2')
			   sv_player->v.items = (int)sv_player->v.items | (IT_SHOTGUN << (t[0] - '2'));
			break;
		case 's':
		case 'n':
		case 'l':
		case 'r':
		case 'm':
			break;
		case 'h':
			sv_player->v.health = v;
			break;
		case 'c':
		case 'p':
			break;
	}
}

static edict_t *FindViewthing (void)
{
	int		i;
	edict_t	*e;

	/* sv.num_edicts and the edicts outlive a disconnect (#805). */
	for (i = 0; sv.active && i < sv.num_edicts; i++)
	{
		e = EDICT_NUM(i);
		if ( !strcmp (PR_GetString(e->v.classname), "viewthing") )
			return e;
	}
	Con_Printf ("No viewthing on map\n");
	return NULL;
}

/* cl.model_precache[0] is never filled, and PrintFrameName reads an alias
 * header, so the frame commands need an alias model with frames (#805). */
static qmodel_t *ViewthingAliasModel (edict_t *e)
{
	int		i = (int)e->v.modelindex;
	qmodel_t	*m = NULL;

	if (i > 0 && i < MAX_MODELS)
		m = cl.model_precache[i];
	if (!m || m->type != mod_alias || m->numframes <= 0)
	{
		Con_Printf ("viewthing has no alias model\n");
		return NULL;
	}
	return m;
}

static float ClampViewframe (qmodel_t *m, float f)
{
	if (f >= m->numframes)
		f = m->numframes - 1;
	if (!(f >= 0))	/* NaN too */
		f = 0;
	return f;
}

/*
==================
Host_Viewmodel_f
==================
*/
static void Host_Viewmodel_f (void)
{
	edict_t		*e;
	qmodel_t	*m;
	int		i;

	/* Mod_FindName("") is Sys_Error("NULL name"), crash=false or not (#800). */
	if (Cmd_Argc() < 2 || !*Cmd_Argv(1))
	{
		Con_Printf ("usage: viewmodel <modelname>\n");
		return;
	}

	e = FindViewthing ();
	if (!e)
		return;
	i = (int)e->v.modelindex;
	if (i <= 0 || i >= MAX_MODELS)
	{
		Con_Printf ("viewthing has no model slot\n");
		return;
	}

	m = Mod_ForName (Cmd_Argv(1), false);
	if (!m)
	{
		Con_Printf ("Can't load %s\n", Cmd_Argv(1));
		return;
	}

	e->v.frame = 0;
	cl.model_precache[i] = m;
}

/*
==================
Host_Viewframe_f
==================
*/
static void Host_Viewframe_f (void)
{
	edict_t		*e;
	qmodel_t	*m;
	int		f;

	e = FindViewthing ();
	if (!e)
		return;
	m = ViewthingAliasModel (e);
	if (!m)
		return;

	f = atoi(Cmd_Argv(1));
	e->v.frame = ClampViewframe (m, f);
}


static void PrintFrameName (qmodel_t *m, int frame)
{
	aliashdr_t 			*hdr;
	maliasframedesc_t	*pframedesc;

	hdr = (aliashdr_t *)Mod_Extradata (m);
	if (!hdr)
		return;
	pframedesc = &hdr->frames[frame];

	Con_Printf ("frame %i: %s\n", frame, pframedesc->name);
}

/*
==================
Host_Viewnext_f
==================
*/
static void Host_Viewnext_f (void)
{
	edict_t		*e;
	qmodel_t	*m;

	e = FindViewthing ();
	if (!e)
		return;
	m = ViewthingAliasModel (e);
	if (!m)
		return;

	e->v.frame = ClampViewframe (m, e->v.frame + 1);

	PrintFrameName (m, e->v.frame);
}

/*
==================
Host_Viewprev_f
==================
*/
static void Host_Viewprev_f (void)
{
	edict_t		*e;
	qmodel_t	*m;

	e = FindViewthing ();
	if (!e)
		return;
	m = ViewthingAliasModel (e);
	if (!m)
		return;

	e->v.frame = ClampViewframe (m, e->v.frame - 1);

	PrintFrameName (m, e->v.frame);
}

/*
===============================================================================

DEMO LOOP CONTROL

===============================================================================
*/


/*
==================
Host_Startdemos_f
==================
*/
static void Host_Startdemos_f (void)
{
	int		i, c;

	if (cls.state == ca_dedicated)
		return;

	c = Cmd_Argc() - 1;
	if (c > MAX_DEMOS)
	{
		Con_Printf ("Max %i demos in demoloop\n", MAX_DEMOS);
		c = MAX_DEMOS;
	}
	Con_Printf ("%i demo(s) in loop\n", c);

	for (i = 1; i < c + 1; i++)
	{
		const char *name = Cmd_Argv(i);
		if (strpbrk (name, "\"\r\n") ||
		    q_strlcpy (cls.demos[i-1], name, sizeof(cls.demos[0])) >= sizeof(cls.demos[0]))
		{
			Con_Printf ("Invalid or overlong demo name\n");
			cls.demos[0][0] = '\0';
			cls.demonum = -1;
			return;
		}
	}
	if (c < MAX_DEMOS)
		cls.demos[c][0] = '\0';

	if (!sv.active && cls.demonum != -1 && !cls.demoplayback)
	{
		cls.demonum = 0;
		/* Ironwail's order: the menu (unless cl_startmenu 0, GitHub #273),
		 * then the demos (unless cl_startdemos 0).  Inserted rather than
		 * appended so it runs ahead of whatever else the startup script
		 * queued behind this command.  uhexen2-a5nn.34 */
		if (cl_startmenu.integer)
			Cbuf_InsertText ("menu_main\n");
		if (!cl_startdemos.integer)
		{
			cls.demonum = -1;
			return;
		}
		CL_NextDemo ();
	}
	else
		cls.demonum = -1;
}


/*
==================
Host_Demos_f

Return to looping demos
==================
*/
static void Host_Demos_f (void)
{
	if (cls.state == ca_dedicated)
		return;
	if (cls.demonum == -1)
		cls.demonum = 1;
	CL_Disconnect_f ();
	CL_NextDemo ();
}

/*
==================
Host_Stopdemo_f

Return to looping demos
==================
*/
static void Host_Stopdemo_f (void)
{
	if (cls.state == ca_dedicated)
		return;
	if (!cls.demoplayback)
		return;
	CL_StopPlayback ();
	CL_Disconnect ();
}

//=============================================================================

/*
==================
Host_InitCommands
==================
*/
void Host_InitCommands (void)
{
	Cmd_AddCommand ("status", Host_Status_f);
	Cmd_AddCommand ("quit", Host_Quit_f);
	Cvar_RegisterVariable (&cl_confirmquit);
	Cmd_AddCommand ("god", Host_God_f);
	Cmd_AddCommand ("notarget", Host_Notarget_f);
	Cmd_AddCommand ("map", Host_Map_f);
	Cmd_AddCommand ("restart", Host_Restart_f);
	Cmd_AddCommand ("changelevel", Host_Changelevel_f);
	Cmd_AddCommand ("changelevel2", Host_Changelevel2_f);
	Cmd_AddCommand ("connect", Host_Connect_f);
	Cmd_AddCommand ("reconnect", Host_Reconnect_f);
	Cmd_AddCommand ("name", Host_Name_f);
	Cmd_AddCommand ("playerclass", Host_Class_f);
	Cmd_AddCommand ("noclip", Host_Noclip_f);
	Cmd_AddCommand ("fly", Host_Fly_f);
	Cmd_AddCommand ("setpos", Host_SetPos_f);
	Cmd_AddCommand ("say", Host_Say_f);
	Cmd_AddCommand ("say_team", Host_Say_Team_f);
	Cmd_AddCommand ("tell", Host_Tell_f);
	Cmd_AddCommand ("color", Host_Color_f);
	Cmd_AddCommand ("kill", Host_Kill_f);
	Cmd_AddCommand ("pause", Host_Pause_f);
	Cmd_AddCommand ("spawn", Host_Spawn_f);
	Cmd_AddCommand ("begin", Host_Begin_f);
	Cmd_AddCommand ("prespawn", Host_PreSpawn_f);
	Cmd_AddCommand ("kick", Host_Kick_f);
	Cmd_AddCommand ("ping", Host_Ping_f);
	Cmd_AddCommand ("load", Host_Loadgame_f);
	Cmd_AddCommand ("save", Host_Savegame_f);
	Cmd_AddCommand ("deletesave", Host_DeleteSave_f);
	Cmd_AddCommand ("give", Host_Give_f);

	Cmd_AddCommand ("startdemos", Host_Startdemos_f);
	Cmd_AddCommand ("demos", Host_Demos_f);
	Cmd_AddCommand ("stopdemo", Host_Stopdemo_f);

	Cmd_AddCommand ("viewmodel", Host_Viewmodel_f);
	Cmd_AddCommand ("viewframe", Host_Viewframe_f);
	Cmd_AddCommand ("viewnext", Host_Viewnext_f);
	Cmd_AddCommand ("viewprev", Host_Viewprev_f);

	Cmd_AddCommand ("create", Host_Create_f);
}

