/*
 * sv_main_hw_h4b.c -- the C original of HexenWorld's connection request,
 * moved verbatim out of engine/hexenworld/server/sv_main.c: SVC_DirectConnect.
 * sv_protocol, which it reads, stays in sv_main.c (SV_Init sets it) and is
 * not here.  The differential harness beside this file includes it; no
 * engine target compiles it.  The engine's implementation is
 * engine/rust/src/sv_main_hw.rs (#469 slice H4b).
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
 * (huffman.h is not needed here), and so do svs, sv_globals, net_from,
 * sv_protocol, the password, spectator_password, sv_highchars, maxclients
 * and maxspectators cvars, and the engine functions this calls. */

/*
==================
SVC_DirectConnect

A connection request that did not come from the master
==================
*/
void SVC_DirectConnect (void)
{
	char		userinfo[1024];
	static		int	userid;
	netadr_t	adr;
	int			i;
	client_t	*cl, *newcl;
	client_t	temp;
	edict_t		*ent;
	int			edictnum;
	const char		*s;
	int			clients, spectators;
	qboolean	spectator;

	q_strlcpy (userinfo, Cmd_Argv(2), sizeof(userinfo));

	// check for password or spectator_password
	s = Info_ValueForKey (userinfo, "spectator");
	if (s[0] && strcmp(s, "0"))
	{
		if (spectator_password.string[0] && 
			q_strcasecmp(spectator_password.string, "none") &&
			strcmp(spectator_password.string, s) )
		{	// failed
			Con_Printf ("%s:spectator password failed\n", NET_AdrToString (&net_from));
			Netchan_OutOfBandPrint (&net_from, "%c\nrequires a spectator password\n\n", A2C_PRINT);
			return;
		}
		Info_SetValueForStarKey (userinfo, "*spectator", "1", MAX_INFO_STRING);
		spectator = true;
		Info_RemoveKey (userinfo, "spectator"); // remove passwd
	}
	else
	{
		s = Info_ValueForKey (userinfo, "password");
		if (password.string[0] && 
			q_strcasecmp(password.string, "none") &&
			strcmp(password.string, s) )
		{
			Con_Printf ("%s:password failed\n", NET_AdrToString (&net_from));
			Netchan_OutOfBandPrint (&net_from, "%c\nserver requires a password\n\n", A2C_PRINT);
			return;
		}
		spectator = false;
		Info_RemoveKey (userinfo, "password"); // remove passwd
	}

	adr = net_from;
	userid++;	// so every client gets a unique id

	newcl = &temp;
	memset (newcl, 0, sizeof(client_t));

	newcl->userid = userid;
	newcl->portals = atoi(Cmd_Argv(1));

	// works properly
	if (!sv_highchars.integer)
	{
		byte	*p, *q;

		for (p = (byte *)newcl->userinfo, q = (byte *)userinfo;
			*q && p < (byte *)newcl->userinfo + sizeof(newcl->userinfo)-1; q++)
		{
			if (*q > 31 && *q <= 127)
				*p++ = *q;
		}
	}
	else
	{
		q_strlcpy (newcl->userinfo, userinfo, sizeof(newcl->userinfo));
	}

	// if there is already a slot for this ip, drop it
	for (i = 0, cl = svs.clients; i < MAX_CLIENTS; i++, cl++)
	{
		if (cl->state == cs_free)
			continue;
		if (NET_CompareAdr (&adr, &cl->netchan.remote_address))
		{
			Con_Printf ("%s:reconnect\n", NET_AdrToString (&adr));
			SV_DropClient (cl);
			break;
		}
	}

	// count up the clients and spectators
	clients = 0;
	spectators = 0;
	for (i = 0, cl = svs.clients; i < MAX_CLIENTS; i++, cl++)
	{
		if (cl->state == cs_free)
			continue;
		if (cl->spectator)
			spectators++;
		else
			clients++;
	}

	// if at server limits, refuse connection
	if (maxclients.integer > MAX_CLIENTS)
		Cvar_SetValueQuick (&maxclients, MAX_CLIENTS);
	if (maxspectators.integer > MAX_CLIENTS)
		Cvar_SetValueQuick (&maxspectators, MAX_CLIENTS);
	if (maxspectators.integer + maxclients.integer > MAX_CLIENTS)
		Cvar_SetValueQuick (&maxspectators, MAX_CLIENTS - maxspectators.integer + maxclients.integer);
	if ( (spectator && spectators >= maxspectators.integer)
		|| (!spectator && clients >= maxclients.integer) )
	{
		Con_Printf ("%s:full connect\n", NET_AdrToString (&adr));
		Netchan_OutOfBandPrint (&adr, "%c\nserver is full\n\n", A2C_PRINT);
		return;
	}

	// find a client slot
	newcl = NULL;
	for (i = 0, cl = svs.clients; i < MAX_CLIENTS; i++, cl++)
	{
		if (cl->state == cs_free)
		{
			newcl = cl;
			break;
		}
	}
	if (!newcl)
	{
		Con_Printf ("WARNING: miscounted available clients\n");
		return;
	}

	// build a new connection
	// accept the new client
	// this is the only place a client_t is ever initialized
	*newcl = temp;

	if (sv_protocol != 0)
		newcl->protocol = sv_protocol;
	else {
		s = Info_ValueForKey(userinfo, "*cap");
		/* "A" advertises PROTOCOL_VERSION_HEXENWAIL_1, and is tested before "c"
		 * because 100 supersedes 26 -- a client claiming "A" is claiming every
		 * behaviour 26 has (the chunked modellist/soundlist in sv_user.c gates on
		 * >= PROTOCOL_VERSION_EXT and will fire for it) plus U_ALPHA.  A client
		 * that advertises neither still lands on 25, exactly as before, and
		 * Info_ValueForKey returns "" rather than NULL when the key is absent, so
		 * strstr always has a string to walk.
		 *
		 * The stock client sets this key to exactly "c" -- one lowercase char, see
		 * the since-deleted engine/hexenworld/client/cl_main.c in "hexenworld: if
		 * the client sends '*caps' userinfo with a 'c', the server now returns
		 * protocol 26 instead of 25..." (13b511e88 at time of writing) -- so it
		 * cannot reach this branch.  What makes a *third-party* client safe is not
		 * the choice of letter: SV_New_f puts host_client->protocol into
		 * svc_serverdata (sv_user.c), and that client's CL_ParseServerData accepts
		 * only 24/25/26 and calls Host_EndGame("Server returned unsupported
		 * protocol %i") otherwise.  So a client that somehow advertised "A" without
		 * meaning it gets a loud disconnect at connect time, before a single entity
		 * delta is parsed -- never a silently corrupted one. */
		if (strstr(s, "A"))
			newcl->protocol = PROTOCOL_VERSION_HEXENWAIL_1;
		else if (strstr(s, "c"))
			newcl->protocol = PROTOCOL_VERSION_EXT;
		else	newcl->protocol = PROTOCOL_VERSION;
	}

	Netchan_OutOfBandPrint (&adr, "%c", S2C_CONNECTION );

	edictnum = (newcl-svs.clients)+1;

	Netchan_Setup (&newcl->netchan, &adr);

	newcl->state = cs_connected;

	SZ_Init (&newcl->datagram, newcl->datagram_buf, sizeof(newcl->datagram_buf));
	newcl->datagram.allowoverflow = true;

	// spectator mode can ONLY be set at join time
	newcl->spectator = spectator;

	ent = EDICT_NUM(edictnum);
	newcl->edict = ent;
	ED_ClearEdict (ent);

	// parse some info from the info strings
	SV_ExtractFromUserinfo (newcl);

	// JACK: Init the floodprot stuff.
	for (i = 0; i < 10; i++)
		newcl->whensaid[i] = 0.0;
	newcl->whensaidhead = 0;
	newcl->lockedtill = 0;

	// call the progs to get default spawn parms for the new client
	PR_ExecuteProgram (*sv_globals.SetNewParms, "SetNewParms");
	for (i = 0; i < NUM_SPAWN_PARMS; i++)
		newcl->spawn_parms[i] = sv_globals.parm[i];

	if (newcl->spectator)
		Con_Printf ("Spectator %s connected\n", newcl->name);
	else
		Con_DPrintf ("Client %s connected\n", newcl->name);
}
