/*
 * sv_main_hw_h1.c -- the C original of HexenWorld's scoreboard and userinfo
 * functions, moved verbatim out of engine/hexenworld/server/sv_main.c:
 * SV_CalcPing, SV_FullClientUpdate and SV_ExtractFromUserinfo.  The two
 * unused globals that sat between SV_FullClientUpdate's comment and its body,
 * defLosses and attLosses, stay in sv_main.c.  The differential harness
 * beside this file includes it; no engine target compiles it.  The engine's
 * implementation is engine/rust/src/sv_main_hw.rs (#469 slice H1).
 *
 * Changes from sv_main.c as it was: SV_ExtractFromUserinfo's duplicate
 * name loop, which could spin forever and read past a short name (#679),
 * and checked spawned clients only, not ones still connecting (#688).
 * The Rust took the same fix, so this stays the reference it is held to.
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
 * (huffman.h is not needed here), and so do svs, sv, realtime, the cvars,
 * sv_globals and the engine functions these call. */

/*
===================
SV_CalcPing

===================
*/
int SV_CalcPing (client_t *cl)
{
	float		ping;
	int			i;
	int			count;
	register	client_frame_t *frame;

	ping = 0;
	count = 0;
	for (frame = cl->frames, i = 0; i < UPDATE_BACKUP; i++, frame++)
	{
		if (frame->ping_time > 0)
		{
			ping += frame->ping_time;
			count++;
		}
	}
	if (!count)
		return 9999;
	ping /= count;

	return ping*1000;
}


/*
===================
SV_FullClientUpdate

Writes all update values to a sizebuf
===================
*/
void SV_FullClientUpdate (client_t *client, sizebuf_t *buf)
{
	int		i;
	char	info[MAX_INFO_STRING];

//	Con_Printf("%s\n", __thisfunc__);
	i = client - svs.clients;

//	Sys_Printf("%s:  Updated frags for client %d\n", __thisfunc__, i);

	MSG_WriteByte (buf, svc_updatedminfo);
	MSG_WriteByte (buf, i);
	MSG_WriteShort (buf, client->old_frags);
	MSG_WriteByte (buf, (client->playerclass<<5)|((int)client->edict->v.level&31));

	if (dmMode.integer == DM_SIEGE && SV_PROGS_HAVE_SIEGE)
	{
		MSG_WriteByte (buf, svc_updatesiegeinfo);
		MSG_WriteByte (buf, (int)ceil(timelimit.value));
		MSG_WriteByte (buf, (int)ceil(fraglimit.value));

		MSG_WriteByte (buf, svc_updatesiegeteam);
		MSG_WriteByte (buf, i);
		MSG_WriteByte (buf, client->siege_team);

		MSG_WriteByte (buf, svc_updatesiegelosses);
		MSG_WriteByte (buf, *sv_globals.defLosses);
		MSG_WriteByte (buf, *sv_globals.attLosses);

		MSG_WriteByte (buf, svc_time);//send server time upon connection
		MSG_WriteFloat (buf, sv.time);
	}

	MSG_WriteByte (buf, svc_updateping);
	MSG_WriteByte (buf, i);
	MSG_WriteShort (buf, SV_CalcPing (client));

	MSG_WriteByte (buf, svc_updateentertime);
	MSG_WriteByte (buf, i);
	MSG_WriteFloat (buf, realtime - client->connection_started);

	strcpy (info, client->userinfo);
	Info_RemovePrefixedKeys (info, '_');	// server passwords, etc

	MSG_WriteByte (buf, svc_updateuserinfo);
	MSG_WriteByte (buf, i);
	MSG_WriteLong (buf, client->userid);
	MSG_WriteString (buf, info);
}


/*
=================
SV_ExtractFromUserinfo

Pull specific info from a newly changed userinfo string
into a more C freindly form.
=================
*/
void SV_ExtractFromUserinfo (client_t *cl)
{
	const char	*val;
	char		*p, *q;
	int		i, dupc = 1;
	client_t	*client;
	char		newname[80];	// 80 > 32 == sizeof(cl->name) because we
							// will be trimming below
	char		name[sizeof(cl->name)];	// the name as cl->name will hold it

	// name for C code
	val = Info_ValueForKey (cl->userinfo, "name");

	// trim user name, and drop every byte that is or filters to a `"': the
	// info string refuses a value with one after its byte filter (#687;
	// with sv_highchars 0 a byte's low seven bits, so 0xa2 is a `"'), and
	// no rename of such a name could ever be stored (#679)
	q_strlcpy(newname, val, sizeof(newname));
	for (p = q = newname; *p; p++)
	{
		if (*p != '"' && (sv_highchars.integer || (*p & 127) != '"'))
			*q++ = *p;
	}
	*q = 0;
	for (p = newname; *p == ' ' && *p; p++)
		;

	if (p != newname && *p)
	{
		for (q = newname; *p; *q++ = *p++)
			;

		*q = 0;
	}

	// (an empty name, which a name of quotes now is, read the byte before
	// newname here: skipped, as the Rust port does)
	if (newname[0])
	{
		for (p = newname + strlen(newname) - 1; p != newname && *p == ' '; p--)
			;

		p[1] = 0;
	}

	if (strcmp(val, newname))
	{
		Info_SetValueForKey (cl->userinfo, "name", newname, MAX_INFO_STRING);
		val = Info_ValueForKey (cl->userinfo, "name");
	}

	if (!val[0] || !q_strcasecmp(val, "console"))
	{
		Info_SetValueForKey (cl->userinfo, "name", "unnamed", MAX_INFO_STRING);
		val = Info_ValueForKey (cl->userinfo, "name");
	}

	// check to see if another user by the same name exists.  The check is
	// on the name as cl->name will hold it, and each pass tests its own
	// rename whether or not the userinfo could store it: every rename is a
	// "(n)" no earlier pass tried and at most MAX_CLIENTS - 1 other clients
	// hold a name, so this ends within MAX_CLIENTS renames.  It retried the
	// userinfo's name, which stays a duplicate when the rename is refused,
	// and spun forever (#679).
	// The name starts as the userinfo's put through Info_SetValueForStarKey's
	// byte filter, less every `"', which the filter can make of a high byte
	// and the setter would refuse; so a stored rename is byte for byte this
	// name (#679).
	for (p = (char *) val, q = name; *p && q < name + sizeof(name) - 1; p++)
	{
		int	c = (unsigned char) *p;	// as the setter reads it

		if (!sv_highchars.integer)
		{
			c &= 127;
			if (c < 32)
				continue;
		}
		if (c != '"' && c > 13)
			*q++ = c;
	}
	*q = 0;
	while (1)
	{
		for (i = 0, client = svs.clients; i < MAX_CLIENTS; i++, client++)
		{
			// spawned or still connecting: two clients joining under one
			// name before either spawned both kept it (#688)
			if ((client->state != cs_spawned && client->state != cs_connected) || client == cl)
				continue;
			if (!q_strcasecmp(client->name, name))
				break;
		}
		if (i != MAX_CLIENTS)
		{	// dup name
			const char	*ptr = name;

			// a "(n)" or "(nn)" prefix, read no further than the name
			// goes: past its end is stale bytes (#679)
			if (name[0] == '(' && name[1])
			{
				if (name[2] == ')')
					ptr = name + 3;
				else if (name[2] && name[3] == ')')
					ptr = name + 4;
			}
			// limit to sizeof(cl->name) here to make it fit
			q_snprintf(newname, sizeof(cl->name), "(%d)%-.40s", dupc++, ptr);
			Info_SetValueForKey (cl->userinfo, "name", newname, MAX_INFO_STRING);
			q_strlcpy(name, newname, sizeof(name));
		}
		else
			break;
	}

	q_strlcpy (cl->name, name, sizeof(cl->name));

	// rate command
	val = Info_ValueForKey (cl->userinfo, "rate");
	if (*val)
	{
		i = atoi(val);
		if (i < 500)
			i = 500;
		if (i > 10000)
			i = 10000;
		cl->netchan.rate = 1.0/i;
	}

	// playerclass command
	val = Info_ValueForKey (cl->userinfo, "playerclass");
	if (*val)
	{
		i = atoi(val);
		if (i > CLASS_DEMON && (dmMode.integer != DM_SIEGE || !SV_PROGS_HAVE_SIEGE))
			i = CLASS_PALADIN;
		if (i < 0 || i > MAX_PLAYER_CLASS || (!cl->portals && i == CLASS_DEMON))
		{
			i = 0;
		}
		cl->next_playerclass = cl->edict->v.next_playerclass = i;

		if (cl->edict->v.health > 0)
		{
			sprintf(newname,"%d",cl->playerclass);
			Info_SetValueForKey (cl->userinfo, "playerclass", newname, MAX_INFO_STRING);
		}
	}

	// msg command
	val = Info_ValueForKey (cl->userinfo, "msg");
	if (*val)
	{
		cl->messagelevel = atoi(val);
	}
}
