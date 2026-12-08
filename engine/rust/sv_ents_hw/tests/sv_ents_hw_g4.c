/*
 * sv_ents_hw_g4.c -- the C original of HexenWorld's player and entity frame
 * updates, moved verbatim out of engine/hexenworld/server/sv_ents.c, the
 * last of it: the sv_playermodel declaration, both arms of
 * SV_WritePlayersToClient with the MGNET arm's cardioid_rating, and
 * SV_WriteEntitiesToClient, with the commented-out nail lines that sit in
 * it.  The differential harness beside this file includes it; no engine
 * target compiles it.  The engine's implementation is
 * engine/rust/src/sv_ents_hw.rs (#469 slice G4), and sv_ents.c is gone.
 *
 * The MGNET arm is here as text only.  h2config.h #undefs MGNET for every
 * build, so hwsv never compiled it, and neither does the harness; it does
 * compile (with MGNET defined after quakedef.h, -Wall, no warnings), but it
 * reads cl_v_psort and the tail of forcevisclient uninitialised and spins
 * forever in its elimination loop once `cl->skipsend' is set.  The port has
 * no MGNET arm.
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

/* sv_ents.c's own include, quakedef.h, comes from the harness, and so do sv,
 * svs, sv_playermodel and the engine functions this calls.  SV_FatPVS,
 * SV_ClearPackedEntities, SV_AddMissileUpdate, SV_EmitPacketEntities and
 * SV_EmitPackedEntities are slices G1 and G2's Rust, as hwsv links them. */

extern	int	sv_playermodel[MAX_PLAYER_CLASS];


#ifdef MGNET
/*
=============
float cardioid_rating (edict_t *targ , edict_t *self)

Determines how important a visclient is- based on offset from
forward angle and distance.  Resultant pattern is a somewhat
extended 3-dimensional cleaved cardioid with each point on
the surface being equal in priority(0) and increasing linearly
towards equal priority(1) along a straight line to the center.
=============
*/
static float cardioid_rating (edict_t *targ , edict_t *self)
{
	vec3_t	vec, spot1, spot2;
	vec3_t	forward, right, up;
	float	dot, dist;

	AngleVectors (self->v.v_angle,forward,right,up);

	VectorAdd(self->v.origin,self->v.view_ofs,spot1);
	VectorSubtract(targ->v.absmax,targ->v.absmin,spot2);
	VectorMA(targ->v.absmin,0.5,spot2,spot2);

	VectorSubtract(spot2,spot1,vec);
	dist = VectorNormalize(vec);
	dot = DotProduct(vec,forward);	//from 1 to -1

	if (dot < -0.3)	//see only from -125 to 125 degrees
		return false;

	if (dot > 0)	//to front of perpendicular plane to forward
		dot *= 31;//much more distance leniency in front, max dist = 2048 directly in front
	dot = (dot + 1) * 64;//64 = base distance if along the perpendicular plane, max is 2048 straight ahead
	if (dist >= dot)//too far away for that angle to be important
		return false;

	//from 0.000000? to almost 1
	return 1 - (dist/dot);//The higher this number is, the more important it is to send this ent
}

#define	MAX_VISCLIENTS	2
/*
=============
SV_WritePlayersToClient

=============
*/
static void SV_WritePlayersToClient (client_t *client, edict_t *clent, byte *pvs, sizebuf_t *msg)
{
	int			i, j;
	client_t	*cl;
	edict_t		*ent;
	int			msec;
	usercmd_t	cmd;
	int			pflags;
	int			invis_level;
	qboolean	playermodel = false;
	// vars for the cardioid_rating/MGNET code
	int			k, l;
	int			visclient[MAX_CLIENTS];
	int			forcevisclient[MAX_CLIENTS];
	int			cl_v_priority[MAX_CLIENTS];
	int			cl_v_psort[MAX_CLIENTS];
	int			numvc, forcevc, totalvc, num_eliminated;

	for (j = 0, cl = svs.clients, numvc = 0, forcevc = 0; j < MAX_CLIENTS; j++, cl++)
	{
		if (cl->state != cs_spawned)
			continue;

		ent = cl->edict;

		// ZOID visibility tracking
		invis_level = false;
		if (ent != clent &&
			!(client->spec_track && client->spec_track - 1 == j))
		{
			if ((int)ent->v.effects & EF_NODRAW)
			{
				if (dmMode.integer == DM_SIEGE && SV_PROGS_HAVE_SIEGE &&
						clent->v.playerclass == CLASS_DWARF)
					invis_level = false;
				else
					invis_level = true; //still can hear
			}
			//could be invisiblenow and still sent, cull out by other methods as well
			if (cl->spectator)
			{
				invis_level = 2; //no vis or weaponsound
			}
			else
			{
				// ignore if not touching a PV leaf
				for (i = 0; i < ent->num_leafs; i++)
				{
					if (pvs[ent->leafnums[i] >> 3] & (1 << (ent->leafnums[i] & 7)) )
						break;
				}

				if (i == ent->num_leafs)
					invis_level = 2; //no vis or weaponsound
			}
		}

		if (invis_level == true)
		{	//ok to send weaponsound
			if (ent->v.wpn_sound)
			{
				MSG_WriteByte (msg, svc_player_sound);
				MSG_WriteByte (msg, j);
				for (i = 0; i < 3; i++)
					MSG_WriteCoord (msg, ent->v.origin[i]);
				MSG_WriteShort (msg, ent->v.wpn_sound);
			}
		}
		if (invis_level > 0)
			continue;

		if (!cl->skipsend && ent != clent)
		{	//don't count self
			visclient[numvc]=j;
			numvc++;
		}
		else
		{	//Self, or Wasn't sent last time, must send this frame
			cl->skipsend = false;
			forcevisclient[forcevc] = j;
			forcevc++;
			continue;
		}
	}

	totalvc = numvc + forcevc;
	if (totalvc > MAX_VISCLIENTS)
	{
		// You have more than 5 clients in your view, cull some out
		// prioritize by
		//	line of sight (20%)
		//	distance (50%)
		//	dot off v_forward (30%)
		// put this in "priority" then sort by priority
		// and send the highest priority
		// number of highest priority sent depends on how
		// many are forced through because they were skipped
		// last send.  Ideally, no more than 5 are sent.
		for (j = 0; j < numvc && totalvc > MAX_VISCLIENTS; j++)
		{	//priority 1 - if behind, cull out
			for (k = 0, cl = svs.clients; k < visclient[j]; k++, cl++);
		//	cl = svs.clients + visclient[j];
			ent = cl->edict;
			cl_v_priority[j] = cardioid_rating(ent, clent);
			if (!cl_v_priority[j])
			{	//% they won't be sent, l represents how many
				// were forced through
				cl->skipsend = true;
				totalvc--;
			}
		}

		if (totalvc > MAX_VISCLIENTS)
		{
			//still more than 5 inside cardioid, sort by priority
			//and drop those after 5

			//CHECK this make sure it works

			for (i = 0; i < numvc; i++)
			{	//do this as many times as there are visclients
				for (j = 0; j < numvc-1-i; j++)
				{	//go through the list
					if (cl_v_priority[j] < cl_v_priority[j+1])
					{
						//store lower one
						k = cl_v_psort[j];
						//put next one in it's spot
						cl_v_psort[j] = cl_v_psort[j+1];
						//put lower one next
						cl_v_psort[j+1] = k;
					}
				}
			}

			num_eliminated = 0;

			while (totalvc > MAX_VISCLIENTS)
			{	//eliminate all over 5 unless not sent last time
				if (!cl->skipsend)
				{
					cl = svs.clients + cl_v_psort[numvc - num_eliminated];
					cl->skipsend = true;
					num_eliminated++;
					totalvc--;
				}
			}
		}

		// Alternate Possibilities: ...?
		// priority 2 - if too many numleafs away, cull out
		// priority 3 - don't send those farthest away, flag for re-send next time
		// priority 4 - flat percentage based on how many over 5
		/*	if (rand() % 10 < (numvc + l - 5))
			{//% they won't be sent, l represents how many were forced through
				cl->skipsend = true;
				numvc--;
			}
		*/
		// priority 5 - send less info on clients
	}

	for (j = 0, l = 0, k = 0, cl = svs.clients; j < MAX_CLIENTS; j++, cl++)
	{	//priority 1 - if behind, cull out
		if (forcevisclient[l] == j && l <= forcevc)
			l++;
		else if (visclient[k] == j && k <= numvc)
			k++;	//clent is always forced
		else
			continue;//not in PVS or forced

		if (cl->skipsend)
		{	//still 2 bytes, but what ya gonna do?
			MSG_WriteByte (msg, svc_playerskipped);
			MSG_WriteByte (msg, j);
			continue;
		}

		ent = cl->edict;

		pflags = PF_MSEC | PF_COMMAND;

		if (ent->v.modelindex != sv_playermodel[0] &&//paladin
		    ent->v.modelindex != sv_playermodel[1] &&//crusader
		    ent->v.modelindex != sv_playermodel[2] &&//necro
		    ent->v.modelindex != sv_playermodel[3] &&//assassin
		    ent->v.modelindex != sv_playermodel[4] &&//succ
		    ent->v.modelindex != sv_playermodel[5])//dwarf
			pflags |= PF_MODEL;
		else
			playermodel = true;

		for (i = 0; i < 3; i++)
		{
			if (ent->v.velocity[i])
				pflags |= PF_VELOCITY1<<i;
		}
		if (((long)ent->v.effects & 0xff))
			pflags |= PF_EFFECTS;
		if (((long)ent->v.effects & 0xff00))
			pflags |= PF_EFFECTS2;
		if (ent->v.skin)
		{
			if (dmMode.integer == DM_SIEGE && SV_PROGS_HAVE_SIEGE &&
						playermodel && ent->v.skin == 1);
			// in siege, don't send skin if 2nd skin and using
			// playermodel, it will know on other side- saves
			// us 1 byte per client per frame!
			else
				pflags |= PF_SKINNUM;
		}
		if (ent->v.health <= 0)
			pflags |= PF_DEAD;
		if (ent->v.hull == HULL_CROUCH)
			pflags |= PF_CROUCH;

		if (cl->spectator)
		{	// only sent origin and velocity to spectators
			pflags &= PF_VELOCITY1 | PF_VELOCITY2 | PF_VELOCITY3;
		}
		else if (ent == clent)
		{	// don't send a lot of data on personal entity
			pflags &= ~(PF_MSEC|PF_COMMAND);
			if (ent->v.weaponframe)
				pflags |= PF_WEAPONFRAME;
		}
		if (ent->v.drawflags)
		{
			pflags |= PF_DRAWFLAGS;
		}
		if (ent->v.scale != 0 && ent->v.scale != 1.0)
		{
			pflags |= PF_SCALE;
		}
		if (ent->v.abslight != 0)
		{
			pflags |= PF_ABSLIGHT;
		}
		if (ent->v.wpn_sound)
		{
			pflags |= PF_SOUND;
		}

		MSG_WriteByte (msg, svc_playerinfo);
		MSG_WriteByte (msg, j);
		MSG_WriteShort (msg, pflags);

		for (i = 0; i < 3; i++)
			MSG_WriteCoord (msg, ent->v.origin[i]);

		MSG_WriteByte (msg, ent->v.frame);

		if (pflags & PF_MSEC)
		{
			msec = 1000*(sv.time - cl->localtime);
			if (msec > 255)
				msec = 255;
			MSG_WriteByte (msg, msec);
		}

		if (pflags & PF_COMMAND)
		{
			cmd = cl->lastcmd;

			if (ent->v.health <= 0)
			{	// don't show the corpse looking around...
				cmd.angles[0] = 0;
				cmd.angles[1] = ent->v.angles[1];
				cmd.angles[0] = 0;
			}

			cmd.buttons = 0;	// never send buttons
			cmd.impulse = 0;	// never send impulses
			MSG_WriteUsercmd (msg, &cmd, false);
		}

		for (i = 0; i < 3; i++)
		{
			if (pflags & (PF_VELOCITY1<<i) )
				MSG_WriteShort (msg, ent->v.velocity[i]);
		}

		// rjr
		if (pflags & PF_MODEL)
			MSG_WriteShort (msg, ent->v.modelindex);

		if (pflags & PF_SKINNUM)
			MSG_WriteByte (msg, ent->v.skin);

		if (pflags & PF_EFFECTS)
			MSG_WriteByte (msg, ((long)ent->v.effects & 0xff));

		if (pflags & PF_EFFECTS2)
			MSG_WriteByte(msg, ((long)ent->v.effects & 0xff00) >> 8);

		if (pflags & PF_WEAPONFRAME)
			MSG_WriteByte (msg, ent->v.weaponframe);

		if (pflags & PF_DRAWFLAGS)
		{
			MSG_WriteByte (msg, ent->v.drawflags);
		}
		if (pflags & PF_SCALE)
		{
			MSG_WriteByte (msg, (int)(ent->v.scale * 100.0) & 255);
		}
		if (pflags & PF_ABSLIGHT)
		{
			MSG_WriteByte (msg, (int)(ent->v.abslight * 100.0) & 255);
		}
		if (pflags & PF_SOUND)
		{
			MSG_WriteShort (msg, ent->v.wpn_sound);
		}
	}
}

/*	End of MGNET code		*/

#else

/*
=============
SV_WritePlayersToClient

=============
*/
static void SV_WritePlayersToClient (client_t *client, edict_t *clent, byte *pvs, sizebuf_t *msg)
{
	int			i, j;
	client_t	*cl;
	edict_t		*ent;
	int			msec;
	usercmd_t	cmd;
	int			pflags;
	int			invis_level;
	qboolean	playermodel = false;

	for (j = 0, cl = svs.clients; j < MAX_CLIENTS; j++, cl++)
	{
		if (cl->state != cs_spawned)
			continue;

		ent = cl->edict;

		// ZOID visibility tracking
		invis_level = false;
		if (ent != clent &&
			!(client->spec_track && client->spec_track - 1 == j))
		{
			if ((int)ent->v.effects & EF_NODRAW)
			{
				if (dmMode.integer == DM_SIEGE && SV_PROGS_HAVE_SIEGE &&
						clent->v.playerclass == CLASS_DWARF)
					invis_level = false;
				else
					invis_level = true; //still can hear
			}
			else if (cl->spectator)
			{
				invis_level = 2; //no vis or weaponsound
			}
			else
			{
				// ignore if not touching a PV leaf
				for (i = 0; i < ent->num_leafs; i++)
				{
					if (pvs[ent->leafnums[i] >> 3] & (1 << (ent->leafnums[i] & 7)) )
						break;
				}

				if (i == ent->num_leafs)
					invis_level = 2; //no vis or weaponsound
			}
		}

		if (invis_level == true)
		{	//ok to send weaponsound
			if (ent->v.wpn_sound)
			{
				MSG_WriteByte (msg, svc_player_sound);
				MSG_WriteByte (msg, j);
				for (i = 0; i < 3; i++)
					MSG_WriteCoord (msg, ent->v.origin[i]);
				MSG_WriteShort (msg, ent->v.wpn_sound);
			}
		}
		if (invis_level > 0)
			continue;

		pflags = PF_MSEC | PF_COMMAND;

		if (ent->v.modelindex != sv_playermodel[0] &&//paladin
		    ent->v.modelindex != sv_playermodel[1] &&//crusader
		    ent->v.modelindex != sv_playermodel[2] &&//necro
		    ent->v.modelindex != sv_playermodel[3] &&//assassin
		    ent->v.modelindex != sv_playermodel[4] &&//succ
		    ent->v.modelindex != sv_playermodel[5])//dwarf
			pflags |= PF_MODEL;
		else
			playermodel = true;

		for (i = 0; i < 3; i++)
		{
			if (ent->v.velocity[i])
				pflags |= PF_VELOCITY1<<i;
		}
		if (((long)ent->v.effects & 0xff))
			pflags |= PF_EFFECTS;
		if (((long)ent->v.effects & 0xff00))
			pflags |= PF_EFFECTS2;
		if (ent->v.skin)
		{
			if (dmMode.integer == DM_SIEGE && SV_PROGS_HAVE_SIEGE &&
						playermodel && ent->v.skin == 1);
			// in siege, don't send skin if 2nd skin and using
			// playermodel, it will know on other side- saves
			// us 1 byte per client per frame!
			else
				pflags |= PF_SKINNUM;
		}
		if (ent->v.health <= 0)
			pflags |= PF_DEAD;
		if (ent->v.hull == HULL_CROUCH)
			pflags |= PF_CROUCH;

		if (cl->spectator)
		{	// only sent origin and velocity to spectators
			pflags &= PF_VELOCITY1 | PF_VELOCITY2 | PF_VELOCITY3;
		}
		else if (ent == clent)
		{	// don't send a lot of data on personal entity
			pflags &= ~(PF_MSEC|PF_COMMAND);
			if (ent->v.weaponframe)
				pflags |= PF_WEAPONFRAME;
		}
		if (ent->v.drawflags)
		{
			pflags |= PF_DRAWFLAGS;
		}
		if (ent->v.scale != 0 && ent->v.scale != 1.0)
		{
			pflags |= PF_SCALE;
		}
		if (ent->v.abslight != 0)
		{
			pflags |= PF_ABSLIGHT;
		}
		if (ent->v.wpn_sound)
		{
			pflags |= PF_SOUND;
		}

		MSG_WriteByte (msg, svc_playerinfo);
		MSG_WriteByte (msg, j);
		MSG_WriteShort (msg, pflags);

		for (i = 0; i < 3; i++)
			MSG_WriteCoord (msg, ent->v.origin[i]);

		MSG_WriteByte (msg, ent->v.frame);

		if (pflags & PF_MSEC)
		{
			msec = 1000*(sv.time - cl->localtime);
			if (msec > 255)
				msec = 255;
			MSG_WriteByte (msg, msec);
		}

		if (pflags & PF_COMMAND)
		{
			cmd = cl->lastcmd;

			if (ent->v.health <= 0)
			{	// don't show the corpse looking around...
				cmd.angles[0] = 0;
				cmd.angles[1] = ent->v.angles[1];
				cmd.angles[0] = 0;
			}

			cmd.buttons = 0;	// never send buttons
			cmd.impulse = 0;	// never send impulses
			MSG_WriteUsercmd (msg, &cmd, false);
		}

		for (i = 0; i < 3; i++)
		{
			if (pflags & (PF_VELOCITY1<<i) )
				MSG_WriteShort (msg, ent->v.velocity[i]);
		}

		// rjr
		if (pflags & PF_MODEL)
			MSG_WriteShort (msg, ent->v.modelindex);

		if (pflags & PF_SKINNUM)
			MSG_WriteByte (msg, ent->v.skin);

		if (pflags & PF_EFFECTS)
			MSG_WriteByte (msg, ((long)ent->v.effects & 0xff));

		if (pflags & PF_EFFECTS2)
			MSG_WriteByte(msg, ((long)ent->v.effects & 0xff00) >> 8);

		if (pflags & PF_WEAPONFRAME)
			MSG_WriteByte (msg, ent->v.weaponframe);

		if (pflags & PF_DRAWFLAGS)
		{
			MSG_WriteByte (msg, ent->v.drawflags);
		}
		if (pflags & PF_SCALE)
		{
			MSG_WriteByte (msg, (int)(ent->v.scale * 100.0) & 255);
		}
		if (pflags & PF_ABSLIGHT)
		{
			MSG_WriteByte (msg, (int)(ent->v.abslight * 100.0) & 255);
		}
		if (pflags & PF_SOUND)
		{
			MSG_WriteShort (msg, ent->v.wpn_sound);
		}
	}
}
#endif

/*
=============
SV_WriteEntitiesToClient

Encodes the current state of the world as
a svc_packetentities messages and possibly
a svc_nails message and
svc_playerinfo messages
=============
*/
void SV_WriteEntitiesToClient (client_t *client, sizebuf_t *msg)
{
	int		e, i;
	byte	*pvs;
	vec3_t	org;
	edict_t	*ent;
	packet_entities_t	*pack;
	edict_t	*clent;
	client_frame_t	*frame;
	entity_state_t	*state;
	float		alpha_val;

	// this is the frame we are creating
	frame = &client->frames[client->netchan.incoming_sequence & UPDATE_MASK];

	// find the client's PVS
	clent = client->edict;
	VectorAdd (clent->v.origin, clent->v.view_ofs, org);
	pvs = SV_FatPVS (org);

	// send over the players in the PVS
	SV_WritePlayersToClient (client, clent, pvs, msg);

	// put other visible entities into either a packet_entities or a nails message
	pack = &frame->entities;
	pack->num_entities = 0;

//	numnails = 0;
	SV_ClearPackedEntities ();

	for (e = MAX_CLIENTS+1, ent = EDICT_NUM(e); e < sv.num_edicts; e++, ent = NEXT_EDICT(ent))
	{
		// ignore ents without visible models
		if (!ent->v.modelindex || !*PR_GetString(ent->v.model))
			continue;

		if ((int)ent->v.effects & EF_NODRAW)
		{
			continue;
		}

		// ignore if not touching a PV leaf
		for (i = 0; i < ent->num_leafs; i++)
		{
			if (pvs[ent->leafnums[i] >> 3] & (1 << (ent->leafnums[i] & 7)) )
				break;
		}

		if (i == ent->num_leafs)
			continue;	// not visible

//		if (SV_AddNailUpdate (ent))
//			continue;
		if (SV_AddMissileUpdate (ent))
			continue;	// added to the special update list

		// add to the packetentities
		if (pack->num_entities == MAX_PACKET_ENTITIES)
			continue;	// all full

		state = &pack->entities[pack->num_entities];
		pack->num_entities++;

		state->number = e;
		state->flags = 0;
		VectorCopy (ent->v.origin, state->origin);
		VectorCopy (ent->v.angles, state->angles);
		state->modelindex = ent->v.modelindex;
		state->frame = ent->v.frame;
		state->colormap = ent->v.colormap;
		state->skinnum = ent->v.skin;
		state->effects = ent->v.effects;
		state->scale = (int)(ent->v.scale * 100.0) & 255;
		state->drawflags = ent->v.drawflags;
		state->abslight = (int)(ent->v.abslight * 255.0) & 255;
		/* Filled in for every client, not just PROTOCOL_VERSION_HEXENWAIL_1 ones,
		 * so that the whole protocol decision stays at the single gate in
		 * SV_WriteDelta.  "alpha" is progs-declared rather than a native entvars_t
		 * field, so it is read through the offset SV_ResolveAlphaField() found at
		 * map load; gamecode that declares no such field leaves every entity at
		 * ENTALPHA_DEFAULT. */
		if (sv_alpha_field_ofs >= 0)
		{
			alpha_val = ((eval_t *)((char *)&ent->v + sv_alpha_field_ofs * 4))->_float;
			state->alpha = ENTALPHA_ENCODE(alpha_val);
		}
		else
			state->alpha = ENTALPHA_DEFAULT;
		//clear sound so it doesn't send twice
		state->wpn_sound = ent->v.wpn_sound;
	}

	// encode the packet entities as a delta from the
	// last packetentities acknowledged by the client

	SV_EmitPacketEntities (client, pack, msg);

	// now add the specialized nail update
//	SV_EmitNailUpdate (msg);
	SV_EmitPackedEntities (msg);
}
