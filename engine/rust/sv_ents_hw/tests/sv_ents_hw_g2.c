/*
 * sv_ents_hw_g2.c -- the C original of HexenWorld's packet entity delta
 * encoding, moved verbatim out of engine/hexenworld/server/sv_ents.c:
 * sv_alpha_field_ofs with its comment, SV_ResolveAlphaField, SV_WriteDelta
 * and SV_EmitPacketEntities.  The differential harness beside this file
 * includes it; no engine target compiles it.  The engine's implementation
 * is engine/rust/src/sv_ents_hw.rs (#469 slice G2).
 *
 * (from sv_ents.c -- server entities handling)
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

/* sv_ents.c's own include, quakedef.h, comes from the harness, and so do the
 * engine functions these call. */

//=============================================================================

/* Offset of the progs-declared "alpha" field, in floats from &ent->v, or -1
 * when the loaded gamecode declares no such field (stock hwprogs does not).
 * Resolved once per map instead of calling GetEdictFieldValue(ent, "alpha")
 * per entity per client per frame: that helper memoises only GEFV_CACHESIZE
 * names and GEFV_CACHESIZE is 2 (h2shared/pr_edict.c), while this server
 * already rotates "gravity" and "maxspeed" through the same two slots every
 * frame (sv_user.c, sv_send.c).  A third name would therefore be evicted every
 * frame and cost a full ED_FindField walk of progs->numfielddefs -- 531 entries
 * for stock hwprogs.dat -- per client per frame, on a server that may have no
 * protocol-100 client on it at all. */
static int sv_alpha_field_ofs = -1;

/*
==================
SV_ResolveAlphaField

Find the gamecode's "alpha" field once, after PR_LoadProgs has built the field
table.  Called from SV_SpawnServer; the result is only valid for the progs that
were loaded, so it must be re-resolved on every map change.
==================
*/
void SV_ResolveAlphaField (void)
{
	int		i, n;
	ddef_t		*d;

	sv_alpha_field_ofs = -1;

	n = ED_NumFieldDefs ();
	for (i = 0; i < n; i++)
	{
		d = ED_FieldDefAt (i);
		if (d && !strcmp (PR_GetString (d->s_name), "alpha"))
		{
			sv_alpha_field_ofs = d->ofs;
			return;
		}
	}
}

/*
==================
SV_WriteDelta

Writes part of a packetentities message.
Can delta from either a baseline or a previous packet_entity
==================
*/
static void SV_WriteDelta (entity_state_t *from, entity_state_t *to, sizebuf_t *msg, qboolean force, edict_t *ent, client_t *client)
{
	int		bits;
	int		i;
	float	miss;
	int		temp_index;
	char	NewName[MAX_QPATH];

// send an update
	bits = 0;

	for (i = 0; i < 3; i++)
	{
		miss = to->origin[i] - from->origin[i];
		if ( miss < -0.1 || miss > 0.1 )
			bits |= U_ORIGIN1<<i;
	}

	if ( to->angles[0] != from->angles[0] )
		bits |= U_ANGLE1;

	if ( to->angles[1] != from->angles[1] )
		bits |= U_ANGLE2;

	if ( to->angles[2] != from->angles[2] )
		bits |= U_ANGLE3;

	if ( to->colormap != from->colormap )
		bits |= U_COLORMAP;

	if ( to->skinnum != from->skinnum)
	{
		bits |= U_SKIN;
	}

	if (to->drawflags != from->drawflags)
		bits |= U_DRAWFLAGS;

	if ( to->frame != from->frame )
		bits |= U_FRAME;

	if ( to->effects != from->effects )
		bits |= U_EFFECTS;

	temp_index = to->modelindex;
	if (((int)ent->v.flags & FL_CLASS_DEPENDENT) && ent->v.model)
	{
		strcpy (NewName, PR_GetString(ent->v.model));
		if (client->playerclass <= 0 || client->playerclass > MAX_PLAYER_CLASS)
		{
			NewName[strlen(NewName)-5] = '1';
		}
		else
		{
			NewName[strlen(NewName)-5] = client->playerclass + 48;
		}
		temp_index = SV_ModelIndex (NewName);
	}

	if (temp_index != from->modelindex )
	{
		bits |= U_MODEL;
		if (temp_index > 255)
		{
			bits |= U_MODEL16;
		}
	}

	if (to->scale != from->scale)
	{
		bits |= U_SCALE;
	}

	if (to->abslight != from->abslight)
	{
		bits |= U_ABSLIGHT;
	}

	/* Protocols 24-26 have no U_ALPHA -- 26 stops at U_ABSLIGHT -- and a client
	 * that does not know to consume the alpha byte reads the next entity's bits
	 * out of the middle of this one.  The gate is on the bit, not on the byte:
	 * with U_ALPHA never set, `bits` is bit-for-bit what it is today, so the
	 * U_MOREBITS2 test below and every write that follows behave identically for
	 * a client on 24-26.  to->alpha is filled in regardless (see
	 * SV_WriteEntitiesToClient), so a client that does negotiate
	 * PROTOCOL_VERSION_HEXENWAIL_1 needs nothing re-derived. */
	if (client->protocol >= PROTOCOL_VERSION_HEXENWAIL_1 && to->alpha != from->alpha)
	{
		bits |= U_ALPHA;
	}

	if (to->wpn_sound)
	{	//not delta'ed, sound gets cleared after send
		bits |= U_SOUND;
	}

	if (bits & 0xff0000)
		bits |= U_MOREBITS2;

	if (bits & 511)
		bits |= U_MOREBITS;

	//
	// write the message
	//
	if (!to->number)
		SV_Error ("Unset entity number");
	if (to->number >= 512)
		SV_Error ("Entity number >= 512");

	if (!bits && !force)
		return;		// nothing to send!
	i = to->number | (bits & ~511);
	if (i & U_REMOVE)
		Sys_Error ("U_REMOVE");
	MSG_WriteShort (msg, i & 0xffff);

	if (bits & U_MOREBITS)
		MSG_WriteByte (msg, bits & 255);
	if (bits & U_MOREBITS2)
		MSG_WriteByte (msg, (bits >> 16) & 0xff);
	if (bits & U_MODEL)
	{
		if (bits & U_MODEL16)
		{
			MSG_WriteShort (msg, temp_index);
		}
		else
		{
			MSG_WriteByte (msg, temp_index);
		}
	}
	if (bits & U_FRAME)
		MSG_WriteByte (msg, to->frame);
	if (bits & U_COLORMAP)
		MSG_WriteByte (msg, to->colormap);
	if (bits & U_SKIN)
		MSG_WriteByte (msg, to->skinnum);
	if (bits & U_DRAWFLAGS)
		MSG_WriteByte (msg, to->drawflags);
	if (bits & U_EFFECTS)
		MSG_WriteLong (msg, to->effects);
	if (bits & U_ORIGIN1)
		MSG_WriteCoord (msg, to->origin[0]);
	if (bits & U_ANGLE1)
		MSG_WriteAngle(msg, to->angles[0]);
	if (bits & U_ORIGIN2)
		MSG_WriteCoord (msg, to->origin[1]);
	if (bits & U_ANGLE2)
		MSG_WriteAngle(msg, to->angles[1]);
	if (bits & U_ORIGIN3)
		MSG_WriteCoord (msg, to->origin[2]);
	if (bits & U_ANGLE3)
		MSG_WriteAngle(msg, to->angles[2]);
	if (bits & U_SCALE)
		MSG_WriteByte (msg, to->scale);
	if (bits & U_ABSLIGHT)
		MSG_WriteByte (msg, to->abslight);
	/* No HexenWorld client in this tree reads this, so the position of the alpha
	 * byte is being *defined* here rather than matched -- whoever writes the
	 * reader must use this order.  Between U_ABSLIGHT and U_SOUND because it is
	 * the one adjacency in this function that respects the bit order (U_ABSLIGHT
	 * is bit 19, U_ALPHA bit 20 -- U_SOUND at bit 17 is already written out of
	 * order), and because it puts alpha directly after the scale/abslight
	 * appearance pair exactly as the Hexen II arm does in SV_WriteEntitiesToClient
	 * (engine/hexen2/sv_main.c). */
	if (bits & U_ALPHA)
		MSG_WriteByte (msg, to->alpha);
	if (bits & U_SOUND)
		MSG_WriteShort (msg, to->wpn_sound);
}

/*
=============
SV_EmitPacketEntities

Writes a delta update of a packet_entities_t to the message.
=============
*/
static void SV_EmitPacketEntities (client_t *client, packet_entities_t *to, sizebuf_t *msg)
{
	edict_t	*ent;
	client_frame_t	*fromframe;
	packet_entities_t *from;
	int		oldindex, newindex;
	int		oldnum, newnum;
	int		oldmax;

	// this is the frame that we are going to delta update from
	if (client->delta_sequence != -1)
	{
		fromframe = &client->frames[client->delta_sequence & UPDATE_MASK];
		from = &fromframe->entities;
		oldmax = from->num_entities;

		MSG_WriteByte (msg, svc_deltapacketentities);
		MSG_WriteByte (msg, client->delta_sequence);
	}
	else
	{
		oldmax = 0;	// no delta update
		from = NULL;

		MSG_WriteByte (msg, svc_packetentities);
	}

	newindex = 0;
	oldindex = 0;
//	Con_Printf ("---%i to %i ----\n", client->delta_sequence & UPDATE_MASK,
//				client->netchan.outgoing_sequence & UPDATE_MASK);
	while (newindex < to->num_entities || oldindex < oldmax)
	{
		newnum = newindex >= to->num_entities ? 9999 : to->entities[newindex].number;
		oldnum = oldindex >= oldmax ? 9999 : from->entities[oldindex].number;

		if (newnum == oldnum)
		{	// delta update from old position
		//	Con_Printf ("delta %i\n", newnum);
			SV_WriteDelta (&from->entities[oldindex], &to->entities[newindex], msg, false, EDICT_NUM(newnum), client);
			oldindex++;
			newindex++;
			continue;
		}

		if (newnum < oldnum)
		{	// this is a new entity, send it from the baseline
			ent = EDICT_NUM(newnum);
		//	Con_Printf ("baseline %i\n", newnum);
			SV_WriteDelta (&ent->baseline, &to->entities[newindex], msg, true, ent, client);
			newindex++;
			continue;
		}

		if (newnum > oldnum)
		{	// the old entity isn't present in the new message
		//	Con_Printf ("remove %i\n", oldnum);
			MSG_WriteShort (msg, oldnum | U_REMOVE);
			oldindex++;
			continue;
		}
	}

	MSG_WriteShort (msg, 0);	// end of packetentities
}
