/*
 * sv_user.c -- server code for moving users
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

/* Check the entire suffix in the selected dialect before applying the
 * first move. A Raven peer can append nine bytes of real commands, so
 * total packet length cannot identify a float-angle move (#904). */
static qboolean SV_ValidMoveStream (void)
{
	/* Time, angles, movement shorts, buttons, impulse, light. */
	const int move_bytes = 4 + (H2_JSProtocol19 (sv_protocol) ? 12 : 3) + 3*2 + 3;
	int pos = msg_readcount + move_bytes;
	const byte *data = net_message.data;

	while (pos < net_message.cursize)
	{
		switch (data[pos++])
		{
		case clc_nop:
		case clc_disconnect:
			break;
		case clc_move:
			pos += move_bytes;
			break;
		case clc_stringcmd:
			while (pos < net_message.cursize && data[pos])
				pos++;
			pos++;	/* terminating NUL */
			break;
		case clc_inv_select:
			pos++;
			break;
		case clc_frame:
			pos += 2;
			break;
		default:
			return false;
		}
	}
	return pos == net_message.cursize;
}

/*
===================
SV_ReadClientMove
===================
*/
static void SV_ReadClientMove (usercmd_t *move)
{
	int		i;
	vec3_t	angle;
	int		bits;

	float timestamp = MSG_ReadFloat ();
	for (i = 0; i < 3; i++)
		angle[i] = H2_ReadAngle (sv_protocol);
	if (msg_badread)
		return;

	host_client->ping_times[host_client->num_pings%NUM_PING_TIMES] = sv.time - timestamp;
	host_client->num_pings++;

	VectorCopy (angle, host_client->edict->v.v_angle);

	// read movement
	move->forwardmove = MSG_ReadShort ();
	move->sidemove = MSG_ReadShort ();
	move->upmove = MSG_ReadShort ();

	// read buttons
	bits = MSG_ReadByte ();
	host_client->edict->v.button0 = bits & 1;
	host_client->edict->v.button2 = (bits & 2)>>1;

	if (bits & 4)	// crouched?
		host_client->edict->v.flags2 = ((int)host_client->edict->v.flags2) | FL2_CROUCHED;
	else
		host_client->edict->v.flags2 = ((int)host_client->edict->v.flags2) & (~FL2_CROUCHED);

	i = MSG_ReadByte ();
	if (i)
		host_client->edict->v.impulse = i;

	// read light level
	host_client->edict->v.light_level = MSG_ReadByte ();
}


/*
===================
SV_ReadClientMessage

Returns false if the client should be killed
===================
*/
static qboolean SV_ReadClientMessage (void)
{
	int		ret;
	int		ccmd;
	const char	*s;
	qboolean	check_moves;

	do
	{
nextmsg:
		ret = NET_GetMessage (host_client->netconnection);
		if (ret == -1)
		{
			Sys_Printf ("%s: NET_GetMessage failed\n", __thisfunc__);
			return false;
		}
		if (!ret)
			return true;

		MSG_BeginReading ();
		check_moves = (sv_protocol == PROTOCOL_RAVEN_112);

		while (1)
		{
			if (!host_client->active)
				return false;	// a command caused an error

			if (msg_badread)
			{
				Sys_Printf ("%s: badread\n", __thisfunc__);
				return false;
			}

			ccmd = MSG_ReadChar ();

			switch (ccmd)
			{
			case -1:
				goto nextmsg;	// end of message

			default:
				Sys_Printf ("%s: unknown command char\n", __thisfunc__);
				return false;

			case clc_nop:
			//	Sys_Printf ("clc_nop\n");
				break;

			case clc_stringcmd:
				s = MSG_ReadString ();
				ret = 0;
				if (q_strncasecmp(s, "status", 6) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "god", 3) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "notarget", 8) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "fly", 3) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "name", 4) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "playerclass", 11) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "noclip", 6) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "setpos", 6) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "say", 3) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "say_team", 8) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "tell", 4) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "color", 5) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "kill", 4) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "pause", 5) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "spawn", 5) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "begin", 5) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "prespawn", 8) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "kick", 4) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "ping", 4) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "give", 4) == 0)
					ret = 1;
				else if (q_strncasecmp(s, "ban", 3) == 0)
					ret = 1;

				if (ret == 1)
					Cmd_ExecuteString (s, src_client);
				else
					Con_DPrintf("%s tried to %s\n", host_client->name, s);
				break;

			case clc_disconnect:
			//	Sys_Printf ("%s: client disconnected\n", __thisfunc__);
				return false;

			case clc_move:
				if (check_moves)
				{
					if (!SV_ValidMoveStream ())
					{
						const char *reason = H2_JSProtocol19 (sv_protocol)
							? "Invalid jsHexen2 protocol 19 move. Expected float angles.\n"
							: "Invalid Raven protocol 19 move. "
							  "jsHexen2 float angles are incompatible; use -jsprotocol19 on both ends.\n";
						Con_Printf ("%s: %s", host_client->name, reason);
						SV_ClientPrintf (0, "%s", reason);
						return false;
					}
					check_moves = false;
				}
				SV_ReadClientMove (&host_client->cmd);
				break;

			case clc_inv_select:
				host_client->edict->v.inventory = MSG_ReadByte();
				break;

			case clc_frame:
				host_client->last_frame = MSG_ReadByte();
				host_client->last_sequence = MSG_ReadByte();
				break;
			}
		}
	} while (ret == 1);

	return true;
}


/*
==================
SV_RunClients
==================
*/
void SV_RunClients (void)
{
	int				i;

	for (i = 0, host_client = svs.clients; i < svs.maxclients; i++, host_client++)
	{
		if (!host_client->active)
			continue;

		sv_player = host_client->edict;

		if (!SV_ReadClientMessage ())
		{
			SV_DropClient (false);	// client misbehaved...
			continue;
		}

		if (!host_client->spawned)
		{
		// clear client movement until a new packet is received
			memset (&host_client->cmd, 0, sizeof(host_client->cmd));
			continue;
		}

		// always pause in single player if in console or menus
#if defined(SERVERONLY)
		if (!sv.paused)
#else
		if (!sv.paused && (svs.maxclients > 1 || Key_GetDest() == key_game))
#endif
			SV_ClientThink ();
	}
}


/*
==============
SV_UserInit
==============
*/
void SV_UserInit (void)
{
	/* Both listen and dedicated servers, before SV_Init processes
	 * -protocol. An explicit number still wins over the default 19. */
	svs.js_protocol19 = COM_CheckParm ("-jsprotocol19") != 0;
	if (svs.js_protocol19)
	{
		sv_protocol = PROTOCOL_RAVEN_112;
		sv_protocol_userset = true;
	}
#if !defined(SERVERONLY)
	if (!isDedicated)
		return;
#endif	/* SERVERONLY */
	Cvar_RegisterVariable (&cl_rollspeed);
	Cvar_RegisterVariable (&cl_rollangle);
}

