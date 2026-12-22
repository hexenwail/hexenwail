/*
 * host_admin.inc -- H2 player, chat and operator commands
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

/* Included by both host_cmd.c files. Each host owns console routing,
 * operator identity and command registration. */
static qboolean Host_CheatAllowed (qboolean allow_coop)
{
	return Host_PlayerCommand() && !*sv_globals.deathmatch &&
		(allow_coop || !*sv_globals.coop) && skill.integer <= 2;
}

static void Host_God_f (void)
{
	if (!Host_CheatAllowed(false))
		return;

	sv_player->v.flags = (int)sv_player->v.flags ^ FL_GODMODE;
	SV_ClientPrintf (0, "godmode %s\n", (int)sv_player->v.flags & FL_GODMODE ? "ON" : "OFF");
}

static void Host_Notarget_f (void)
{
	if (!Host_CheatAllowed(true))
		return;

	sv_player->v.flags = (int)sv_player->v.flags ^ FL_NOTARGET;
	SV_ClientPrintf (0, "notarget %s\n", (int)sv_player->v.flags & FL_NOTARGET ? "ON" : "OFF");
}

static void Host_Noclip_f (void)
{
	qboolean	on;

	if (!Host_CheatAllowed(false))
		return;

	on = sv_player->v.movetype != MOVETYPE_NOCLIP;
	sv_player->v.movetype = on ? MOVETYPE_NOCLIP : MOVETYPE_WALK;
	SV_ClientPrintf (0, "noclip %s\n", on ? "ON" : "OFF");
}

/* Only the movetype changes. Raven's impulse 39 also pushes the player
 * upward and adds a hover bob; the Ring of Flight has its own timer. Keep
 * both independent of this toggle and its explicit 1/0 forms (#1274). */
static void Host_Fly_f (void)
{
	qboolean	on;

	if (!Host_CheatAllowed(false))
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

static void Host_Give_f (void)
{
	char	item;

	if (!Host_CheatAllowed(true))
		return;

	item = Cmd_Argv(1)[0];
	if (item >= '2' && item <= '9')
		sv_player->v.items = (int)sv_player->v.items | (IT_SHOTGUN << (item - '2'));
	else if (item == 'h')
		sv_player->v.health = atoi (Cmd_Argv(2));
}

/* Keep the raw argument tail (including the recipient for tell). Only
 * public chat has a leading color byte. Leave room for one newline. */
static void Host_ChatText (char *text, size_t size, qboolean tell)
{
	const char	*p = Cmd_Args();
	qboolean	quoted = (*p == '"');
	size_t		len;

	if (quoted)
		p++;
	if (tell)
		q_snprintf (text, size, "%s: %s", host_client->name, p);
	else if (cmd_source == src_command)
		q_snprintf (text, size, "\001<%s> %s", hostname.string, p);
	else
		q_snprintf (text, size, "\001%s: %s", host_client->name, p);

	len = strlen(text);
	if (len == size - 1)
		len--;
	else
	{
		while (len && (text[len-1] == '\r' || text[len-1] == '\n' ||
				(quoted && text[len-1] == '"')))
		{
			if (text[len-1] == '"')
				quoted = false;
			len--;
		}
	}
	text[len] = '\n';
	text[len+1] = '\0';
}

static void Host_Say (qboolean teamonly)
{
	int		j;
	client_t	*client, *save;
	char		text[64];
	qboolean	dedicated = Host_DedicatedConsole();

	if (!dedicated && !Host_PlayerCommand())
		return;
	if (Cmd_Argc() < 2)
		return;
	if (cmd_source == src_command)
		teamonly = false;

	Host_ChatText (text, sizeof(text), false);
	save = host_client;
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

	if (dedicated)
		Sys_Printf ("%s", &text[1]);
}

static void Host_Say_f (void)
{
	Host_Say (false);
}

static void Host_Say_Team_f (void)
{
	Host_Say (true);
}

static void Host_Tell_f (void)
{
	int		j;
	client_t	*client, *save;
	char		text[64];

	if (!Host_PlayerCommand() || Cmd_Argc() < 3)
		return;

	Host_ChatText (text, sizeof(text), true);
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

static void Host_Kill_f (void)
{
	if (!Host_PlayerCommand())
		return;

	if (sv_player->v.health <= 0 && sv_player->v.deadflag != DEAD_NO)
	{
		SV_ClientPrintf (0, "Can't suicide -- already dead!\n");
		return;
	}

	*sv_globals.time = sv.time;
	*sv_globals.self = EDICT_TO_PROG(sv_player);
	PR_ExecuteProgram (*sv_globals.ClientKill, "ClientKill");
}

static void Host_Pause_f (void)
{
	if (!Host_PlayerCommand())
		return;
	if (!pausable.integer)
	{
		SV_ClientPrintf (0, "Pause not allowed.\n");
		return;
	}

	sv.paused ^= 1;
	SV_BroadcastPrintf ("%s %s the game\n", PR_GetString(sv_player->v.netname),
			    sv.paused ? "paused" : "unpaused");
	MSG_WriteByte (&sv.reliable_datagram, svc_setpause);
	MSG_WriteByte (&sv.reliable_datagram, sv.paused);
}

static client_t *Host_KickTarget (qboolean byNumber)
{
	int	i;

	if (byNumber)
	{
		i = atof(Cmd_Argv(2)) - 1;
		if (i < 0 || i >= svs.maxclients || !svs.clients[i].active)
			return NULL;
		return &svs.clients[i];
	}

	for (i = 0; i < svs.maxclients; i++)
	{
		if (svs.clients[i].active && !q_strcasecmp(svs.clients[i].name, Cmd_Argv(1)))
			return &svs.clients[i];
	}
	return NULL;
}

static void Host_Kick_f (void)
{
	const char	*who, *message;
	client_t	*save, *target;
	qboolean	byNumber;

	if (cmd_source == src_command)
	{
		who = Host_KickOperator();
		if (!who)
			return;
	}
	else
	{
		if (*sv_globals.deathmatch)
			return;
		who = host_client->name;
	}

	byNumber = Cmd_Argc() > 2 && !strcmp(Cmd_Argv(1), "#");
	target = Host_KickTarget (byNumber);
	if (!target || target == host_client)
		return;

	save = host_client;
	host_client = target;
	if (Cmd_Argc() > 2)
	{
		message = COM_Parse(Cmd_Args());
		if (byNumber)
		{
			message++;			// skip the space after #
			while (*message == ' ')
				message++;
			message += strlen(Cmd_Argv(2));	// skip the number
		}
		while (*message == ' ')
			message++;
		SV_ClientPrintf (0, "Kicked by %s: %s\n", who, message);
	}
	else
		SV_ClientPrintf (0, "Kicked by %s\n", who);
	SV_DropClient (false);
	host_client = save;
}
