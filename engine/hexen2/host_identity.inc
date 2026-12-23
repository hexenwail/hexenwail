/*
 * host_identity.inc -- H2 player name, class and color commands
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

/* h2ded ignores console commands. Only the client can query or change
 * local preferences; both hosts apply commands from connected players. */
#include "host_class.h"

static void Host_Name_f (void)
{
	char	newName[32];
	char	*pdest;

#ifdef SERVERONLY
	if (cmd_source == src_command)
		return;
#else
	if (Cmd_Argc () == 1)
	{
		Con_Printf ("\"name\" is \"%s\"\n", cl_name.string);
		return;
	}
#endif
	if (Cmd_Argc () == 2)
		q_strlcpy (newName, Cmd_Argv(1), sizeof(newName));
	else
		q_strlcpy (newName, Cmd_Args(), sizeof(newName));
	newName[15] = 0;	// client_t structure actually says name[32].

	// A brace in a player name would corrupt the saved entity data.
	pdest = strchr(newName,'{');
	if (pdest)
	{
		*pdest = 0;	//zap the brace
		Con_Printf ("Illegal char in name removed!\n");
	}

#ifndef SERVERONLY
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
#endif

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

#ifdef SERVERONLY
	if (cmd_source == src_command)
		return;
#else
	if (Cmd_Argc () == 1)
	{
		Con_Printf("\"playerclass\" is %d (\"%s\")\n", cl_playerclass.integer,
			   (cl_playerclass.integer < 1 || cl_playerclass.integer > MAX_PLAYER_CLASS) ?
			   "unknown" : game_classes[cl_playerclass.integer - 1].name);
		return;
	}
#endif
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

#ifndef SERVERONLY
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
#endif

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

static void Host_Color_f (void)
{
	int		top, bottom;
	int		playercolor;

#ifdef SERVERONLY
	if (cmd_source == src_command)
		return;
#else
	if (Cmd_Argc() == 1)
	{
		Con_Printf ("\"color\" is \"%i %i\"\n", cl_color.integer >> 4, cl_color.integer & 0x0f);
		Con_Printf ("color <0-10> [0-10]\n");
		return;
	}
#endif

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

#ifndef SERVERONLY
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
#endif

	host_client->colors = playercolor;
	host_client->edict->v.team = bottom + 1;

// send notification to all clients
	MSG_WriteByte (&sv.reliable_datagram, svc_updatecolors);
	MSG_WriteByte (&sv.reliable_datagram, host_client - svs.clients);
	MSG_WriteByte (&sv.reliable_datagram, host_client->colors);
}
