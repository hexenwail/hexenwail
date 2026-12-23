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
#include "host_class.h"
#include "q_ctype.h"

static	double	old_svtime;
	/* sv.time of prev. level when changing levels, saved by changelevel2().
	 * used for adjusting time globalvars of progs by RestoreClients() when
	 * travelling levels back and forth (see clients.hc::ClientReEnter().  */

static int LoadGamestate (const char *level, const char *startspot, int ClientsMode);
static void RestoreClients (int ClientsMode);

/*
==================
Host_Quit_f
==================
*/

void Host_Quit_f (void)
{
	Host_ShutdownServer(false);
	Sys_Quit ();
}


#include "host_status.inc"

static void Host_Status_f (void)
{
	if (cmd_source == src_command && !sv.active)
	{
		Con_Printf ("Server not active\n");
		return;
	}
	Host_PrintStatus (cmd_source == src_command ? CON_Printf : SV_ClientPrintf, 2);
}


/* The dedicated console has no local player to forward commands for. */
static qboolean Host_PlayerCommand (void)
{
	return cmd_source != src_command;
}

static qboolean Host_DedicatedConsole (void)
{
	return true;
}

static const char *Host_KickOperator (void)
{
	if (!sv.active)
	{
		Con_Printf ("Server not active\n");
		return NULL;
	}
	return "Console";
}

#include "host_admin.inc"


/*
==================
Host_Ping_f

==================
*/
static void Host_Ping_f (void)
{
	if (cmd_source == src_command)
		return;
	Host_PrintPings ();
}

/*
===============================================================================

SERVER TRANSITIONS

===============================================================================
*/

static qboolean Host_CanChangelevel (void)
{
	if (!sv.active)
	{
		Con_Printf ("Server not active\n");
		return false;
	}
	return true;
}

#include "host_map.inc"

/* map <levelname> starts a new server, kicking off active clients. */
static void Host_Map_f (void)
{
	char	name[MAX_QPATH];

	if (Cmd_Argc() < 2)	//no map name given
	{
		Con_Printf ("map <levelname>: start a new server\n");
		if (sv.active)
		{
			Con_Printf ("Current level: %s [ %s ]\n",
					SV_GetLevelname(), sv.name);
		}
		return;
	}

	if (cmd_source != src_command)
		return;

	Host_ShutdownServer(false);

	q_strlcpy (name, Cmd_Argv(1), sizeof(name));
	Host_BeginMap ();
	SV_SpawnServer (name, NULL);
}

/*
==================
Host_Restart_f

Restarts the current server for a dead player
==================
*/
static void Host_Restart_f (void)
{
	if (cmd_source != src_command)
		return;

	if (!Host_CanChangelevel ())
		return;

	Host_Restart (__thisfunc__);
}

/*
===============================================================================

LOAD / SAVE GAME

===============================================================================
*/

#include "host_save.h"

/*
===============
Host_Savegame_f
===============
*/
static void Host_Savegame_f (void)
{
	FILE	*f;
	int		error_state;
	char		savedest[MAX_OSPATH];
	savedata_t	sd;
	const char	*p;

	if (cmd_source != src_command)
		return;

	if (!sv.active)
	{
		Con_Printf ("Server not active\n");
		return;
	}

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("save <savename> : save a game\n");
		return;
	}

	p = Cmd_Argv(1);
	if (!Host_CanSave(p) || !Host_PrepareSave(p, savedest, __thisfunc__))
		return;

	Host_RemoveGIPFiles(savedest);
	Host_UnlinkClientSave ();
	Con_Printf ("Saving game to %s...\n", savedest);

	error_state = Host_CopyFiles(FS_GetUserdir(), "*.gip", savedest);
	if (error_state)
		goto finish;

	FS_MakePath_VABUF (FS_USERDIR, &error_state, savedest, sizeof(savedest), "%s/info.dat", p);
	if (error_state)
	{
		Host_Error ("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
		return;
	}
	f = Sys_fopen (savedest, "w");
	if (!f)
	{
		error_state = 1;
		Con_Printf ("%s: Unable to open %s for writing!\n", __thisfunc__, savedest);
		goto finish;
	}

	/* h2ded writes the server clock directly and a dummy local class. */
	Host_SnapshotSave (&sd, sv.time, 1.0f);
	Host_WriteInfoDat (f, &sd);

	error_state = ferror(f);
	fclose(f);

finish:
	if (error_state)
		Host_Error ("%s: The game could not be saved properly!", __thisfunc__);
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

	if (cmd_source == src_command)
		return;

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

static void Host_Class_f (void)
{
	float	newClass;
	const char	*error;

	if (cmd_source == src_command)
		return;

	if (Cmd_Argc () == 2)
		newClass = atof(Cmd_Argv(1));
	else
		newClass = atof(Cmd_Args());

	error = Host_ClassError (newClass, gameflags, sv.active ? progs : NULL);
	if (error)
	{
		Con_Printf ("%s\n", error);
		return;
	}

	newClass = Host_ResolveClass (newClass, sv.loadgame, host_client->playerclass,
				      host_client->edict->v.playerclass);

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

/*
==================
Host_Color_f
==================
*/
static void Host_Color_f (void)
{
	int		top, bottom;
	int		playercolor;

	if (cmd_source == src_command)
		return;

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

	host_client->colors = playercolor;
	host_client->edict->v.team = bottom + 1;

// send notification to all clients
	MSG_WriteByte (&sv.reliable_datagram, svc_updatecolors);
	MSG_WriteByte (&sv.reliable_datagram, host_client - svs.clients);
	MSG_WriteByte (&sv.reliable_datagram, host_client->colors);
}

//===========================================================================

#include "host_signon.inc"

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
	Cmd_AddCommand ("god", Host_God_f);
	Cmd_AddCommand ("notarget", Host_Notarget_f);
	Cmd_AddCommand ("map", Host_Map_f);
	Cmd_AddCommand ("restart", Host_Restart_f);
	Cmd_AddCommand ("changelevel", Host_Changelevel_f);
	Cmd_AddCommand ("changelevel2", Host_Changelevel2_f);
	Cmd_AddCommand ("name", Host_Name_f);
	Cmd_AddCommand ("playerclass", Host_Class_f);
	Cmd_AddCommand ("noclip", Host_Noclip_f);
	Cmd_AddCommand ("fly", Host_Fly_f);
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
}

