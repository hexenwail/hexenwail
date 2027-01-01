/*
 * sv_init.c -- server spawning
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

extern int host_hunklevel;
extern char localmodels[MAX_MODELS][8];

/* The C original of engine/rust/src/sv_spawn_hw.rs (#1136), frozen from
 * hexenworld/server/sv_init.c at #1147, after #1131's SV_CalcPHS fix.  The
 * harness prefixes each function with c_; keep the diagnostics unchanged.
 * The harness supplies the server globals and inline model names. */
#undef __thisfunc__
#define __thisfunc__ (__func__ + 2)


/*
================
SV_ModelIndex

================
*/
int SV_ModelIndex (const char *name)
{
	int		i;

	if (!name || !name[0])
		return 0;

	for (i = 0; i < MAX_MODELS && sv.model_precache[i]; i++)
	{
		if (!strcmp(sv.model_precache[i], name))
			return i;
	}

	if (i == MAX_MODELS || !sv.model_precache[i])
		SV_Error ("%s: model %s not precached", __thisfunc__, name);

	return i;
}

/*
================
SV_FlushSignon

Moves to the next signon buffer if needed
================
*/
void SV_FlushSignon (void)
{
	if (sv.signon.cursize < sv.signon.maxsize - 100)
		return;

	if (sv.num_signon_buffers == MAX_SIGNON_BUFFERS-1)
		SV_Error ("sv.num_signon_buffers == MAX_SIGNON_BUFFERS-1");

	sv.signon_buffer_size[sv.num_signon_buffers-1] = sv.signon.cursize;
	sv.signon.data = sv.signon_buffers[sv.num_signon_buffers];
	sv.num_signon_buffers++;
	sv.signon.cursize = 0;
}

/*
================
SV_CreateBaseline

Entity baselines are used to compress the update messages
to the clients -- only the fields that differ from the
baseline will be transmitted
================
*/
static void SV_CreateBaseline (void)
{
	int			i;
	edict_t			*svent;
	int				entnum;

	for (entnum = 0; entnum < sv.num_edicts ; entnum++)
	{
		svent = EDICT_NUM(entnum);
		if (svent->free)
			continue;
		// create baselines for all player slots,
		// and any other edict that has a visible model
		if (entnum > MAX_CLIENTS && !svent->v.modelindex)
			continue;

	//
	// create entity baseline
	//
		VectorCopy (svent->v.origin, svent->baseline.origin);
		VectorCopy (svent->v.angles, svent->baseline.angles);
		svent->baseline.frame = svent->v.frame;
		svent->baseline.skinnum = svent->v.skin;
		if (entnum > 0 && entnum <= MAX_CLIENTS)
		{
			svent->baseline.colormap = entnum;
			svent->baseline.modelindex = SV_ModelIndex("models/paladin.mdl");
		}
		else
		{
			svent->baseline.colormap = 0;
			svent->baseline.modelindex =
				SV_ModelIndex(PR_GetString(svent->v.model));
		}

		svent->baseline.scale = (int)(svent->v.scale*100.0)&255;
		svent->baseline.drawflags = svent->v.drawflags;
		svent->baseline.abslight = (int)(svent->v.abslight*255.0)&255;

		/* DO NOT add "svent->baseline.alpha = ..." here.  The Hexen II arm does
		 * exactly that (engine/hexen2/sv_main.c, SV_CreateBaseline) and copying it
		 * for symmetry with the three lines above silently breaks entity alpha on
		 * this arm.
		 *
		 * Why: the baseline goes into the one shared sv.signon buffer, which every
		 * client replays verbatim, so it cannot be gated per client the way the
		 * delta in SV_WriteDelta can -- and svc_spawnbaseline below carries no
		 * alpha byte, because adding one would change the wire for stock 24-26
		 * clients too.  So a client builds its baseline with alpha zeroed, and the
		 * server's copy has to agree: baseline.alpha must stay 0
		 * (== ENTALPHA_DEFAULT, which is why that constant is 0).  Hunk_AllocName
		 * zeroes sv.edicts on every SV_SpawnServer and nothing else writes the
		 * field, so today it does.
		 *
		 * Set it, and an entity with .alpha 0.5 standing in the map at load time
		 * has to->alpha == from->alpha on its first delta, U_ALPHA never gets set,
		 * and every protocol-100 client renders it opaque for the whole map.  There
		 * is no HexenWorld client in this tree to catch that. */

		//
		// flush the signon message out to a seperate buffer if
		// nearly full
		//
		SV_FlushSignon ();

		//
		// add to the message
		//
		MSG_WriteByte (&sv.signon,svc_spawnbaseline);
		MSG_WriteShort (&sv.signon,entnum);

		MSG_WriteShort (&sv.signon, svent->baseline.modelindex);
		MSG_WriteByte (&sv.signon, svent->baseline.frame);
		MSG_WriteByte (&sv.signon, svent->baseline.colormap);
		MSG_WriteByte (&sv.signon, svent->baseline.skinnum);
		MSG_WriteByte (&sv.signon, svent->baseline.scale);
		MSG_WriteByte (&sv.signon, svent->baseline.drawflags);
		MSG_WriteByte (&sv.signon, svent->baseline.abslight);
		for (i = 0; i < 3; i++)
		{
			MSG_WriteCoord(&sv.signon, svent->baseline.origin[i]);
			MSG_WriteAngle(&sv.signon, svent->baseline.angles[i]);
		}
	}
}


/*
================
SV_GetLevelname

Return the full levelname
================
*/
const char *SV_GetLevelname (void)
{
	int idx = (int)sv.edicts->v.message;
	if (idx > 0 && idx <= host_string_count)
		return Host_GetString(idx - 1);

/*	return "";*/
/* Use netname on map if there is one, so they don't have to edit strings.txt */
	return PR_GetString(sv.edicts->v.netname);
}


/*
================
SV_SaveSpawnparms

Grabs the current state of the progs serverinfo flags
and each client for saving across the
transition to another level
================
*/
void SV_SaveSpawnparms (void)
{
	int		i, j;

	if (!sv.state)
		return;		// no progs loaded yet

	// serverflags is the only game related thing maintained
	svs.serverflags = *sv_globals.serverflags;

	for (i = 0, host_client = svs.clients; i < MAX_CLIENTS; i++, host_client++)
	{
		if (host_client->state != cs_spawned)
			continue;

		// needs to reconnect
		host_client->state = cs_connected;

		// call the progs to get default spawn parms for the new client
		*sv_globals.self = EDICT_TO_PROG(host_client->edict);
		PR_ExecuteProgram (*sv_globals.SetChangeParms, "SetChangeParms");
		for (j = 0; j < NUM_SPAWN_PARMS; j++)
			host_client->spawn_parms[j] = sv_globals.parm[j];
	}
}

/*
================
SV_CalcPHS

Expands the PVS and calculates the PHS
(Potentially Hearable Set)
================
*/
static void SV_CalcPHS (void)
{
	int		rowbytes, rowwords;
	int		i, j, k, l, idx, num;
	int		bitbyte;
	unsigned int	*dest, *src;
	byte	*scan;
	unsigned int	count, vcount;

	Con_Printf ("Building PHS...\n");

	num = sv.worldmodel->numleafs;
	if (num < 1 || num > MAX_MAP_LEAFS)
		SV_Error ("%s: invalid visible leaf count %d", __thisfunc__, num);
	/* #1131: rows are indexed by actual BSP leaf, 0..num, so the last
	 * visible leaf has a row of its own. Bits start with leaf 1; solid
	 * leaf 0 has no bit, and its row (mod_novis) sees every leaf. */
	rowwords = (num+31)>>5;
	rowbytes = rowwords*4;

	sv.pvs = (byte *) Hunk_AllocName (rowbytes*(num+1), "pvs");
	scan = sv.pvs;
	vcount = 0;
	for (i = 0; i <= num; i++, scan += rowbytes)
	{
		memcpy (scan, Mod_LeafPVS(sv.worldmodel->leafs+i, sv.worldmodel),
			(num+7)>>3);
		if (num & 7)	/* mod_novis is all ones: no bits past leaf num */
			scan[num>>3] &= (1<<(num&7)) - 1;
		if (i == 0)
			continue;
		for (j = 0; j < num; j++)
		{
			if ( scan[j>>3] & (1<<(j&7)) )
			{
				vcount++;
			}
		}
	}

	sv.phs = (byte *) Hunk_AllocName (rowbytes*(num+1), "phs");
	count = 0;
	/* Row zero is already all-visible. Only expand real source rows. */
	memcpy (sv.phs, sv.pvs, rowbytes);
	scan = sv.pvs + rowbytes;
	dest = (unsigned int *)sv.phs + rowwords;
	for (i = 1; i <= num; i++, dest += rowwords, scan += rowbytes)
	{
		memcpy (dest, scan, rowbytes);
		for (j = 0; j < rowbytes; j++)
		{
			bitbyte = scan[j];
			if (!bitbyte)
				continue;
			for (k = 0; k < 8; k++)
			{
				if (! (bitbyte & (1<<k)) )
					continue;
				// or this pvs row into the phs
				// +1 because pvs is 1 based
				idx = ((j<<3) + k + 1);
				if (idx > num)
					continue;
				src = (unsigned int *)sv.pvs + idx*rowwords;
				for (l = 0; l < rowwords; l++)
					dest[l] |= src[l];
			}
		}

		for (j = 0; j < num; j++)
		{
			if ( ((byte *)dest)[j>>3] & (1<<(j&7)) )
				count++;
		}
	}

	Con_Printf ("Average leafs visible / hearable / total: %u / %u / %i\n",
						vcount/num, count/num, num);
}

/*
================
SV_SpawnServer

Change the server to a new map, taking all connected
clients along with it.

This is only called from the SV_Map_f() function.
================
*/
void SV_SpawnServer (const char *server, const char *startspot)
{
	static char	dummy[8] = { 0,0,0,0,0,0,0,0 };
	edict_t		*ent;
	int			i;

	Con_DPrintf ("%s: %s\n", __thisfunc__, server);

	SV_SaveSpawnparms ();

	svs.spawncount++;	// any partially connected client will be
				// restarted

	sv.state = ss_dead;

	Mod_ClearAll ();
	Hunk_FreeToLowMark (host_hunklevel);

	// wipe the entire per-level structure
	memset (&sv, 0, sizeof(sv));

	SZ_Init (&sv.datagram, sv.datagram_buf, sizeof(sv.datagram_buf));
	sv.datagram.allowoverflow = true;

	SZ_Init (&sv.reliable_datagram, sv.reliable_datagram_buf, sizeof(sv.reliable_datagram_buf));
	SZ_Init (&sv.multicast, sv.multicast_buf, sizeof(sv.multicast_buf));
	SZ_Init (&sv.master, sv.master_buf, sizeof(sv.master_buf));
	SZ_Init (&sv.signon, sv.signon_buffers[0], sizeof(sv.signon_buffers[0]));
	sv.num_signon_buffers = 1;

	q_strlcpy (sv.name, server, sizeof(sv.name));
	if (startspot)
		q_strlcpy(sv.startspot, startspot, sizeof(sv.startspot));

	// load progs to get entity field count
	// which determines how big each edict is
	PR_LoadProgs ();
	SV_ResolveAlphaField ();	// must follow PR_LoadProgs: reads the field table
	/* HexenWorld's own table, never data1's or portals': a plain lookup on
	 * a retail install with the mission pack found portals' 562 lines, and
	 * PF_print_indexed PR_RunErrored on every obituary from 563 to 592
	 * (incinerated, electrocuted, lava, slime, drowning ...).  The
	 * compiled-in fallback means a bare retail install needs nothing
	 * installed; only a corrupt build could leave it empty.  #214. */
	if (!Host_LoadHWStrings ())
		Host_Error ("%s: no HexenWorld string table", __thisfunc__);

	// allocate edicts
	sv.edicts = (edict_t *) Hunk_AllocName (MAX_EDICTS*pr_edict_size, "edicts");

	// leave slots at start for clients only
	sv.num_edicts = MAX_CLIENTS + 1 + max_temp_edicts.integer;
	for (i = 0; i < MAX_CLIENTS; i++)
	{
		ent = EDICT_NUM(i+1);
		svs.clients[i].edict = ent;
		//ZOID - make sure we update frags right
		svs.clients[i].old_frags = 0;
	}

	sv.time = 1.0;

	q_strlcpy (sv.name, server, sizeof(sv.name));
	q_snprintf (sv.modelname, sizeof(sv.modelname), "maps/%s.bsp", server);
	sv.worldmodel = Mod_ForName (sv.modelname, true);
	SV_CalcPHS ();

	//
	// clear physics interaction links
	//
	SV_ClearWorld ();

	sv.sound_precache[0] = dummy;
	sv.model_precache[0] = dummy;
	sv.model_precache[1] = sv.modelname;
	sv.models[1] = sv.worldmodel;
	for (i = 1; i < sv.worldmodel->numsubmodels; i++)
	{
		sv.model_precache[1+i] = localmodels[i];
		sv.models[i+1] = Mod_ForName (localmodels[i], false);
	}

	//
	// spawn the rest of the entities on the map
	//

	// precache and static commands can be issued during
	// map initialization
	sv.state = ss_loading;

	ent = EDICT_NUM(0);
	ent->free = false;
	ent->v.model = PR_SetEngineString(sv.worldmodel->name);
	ent->v.modelindex = 1;	// world model
	ent->v.solid = SOLID_BSP;
	ent->v.movetype = MOVETYPE_PUSH;

	if (coop.integer)
		Cvar_Set ("deathmatch", "0");

	*sv_globals.coop = coop.value;
	*sv_globals.deathmatch = deathmatch.value;
	*sv_globals.randomclass = randomclass.value;
	*sv_globals.damageScale = damageScale.value;
	*sv_globals.shyRespawn = shyRespawn.value;
	if (sv_globals.spartanPrint)	/* need v0.12 or newer */
		*sv_globals.spartanPrint = spartanPrint.value;
	*sv_globals.meleeDamScale = meleeDamScale.value;
	*sv_globals.manaScale = manaScale.value;
	*sv_globals.tomeMode = tomeMode.value;
	*sv_globals.tomeRespawn = tomeRespawn.value;
	*sv_globals.w2Respawn = w2Respawn.value;
	*sv_globals.altRespawn = altRespawn.value;
	*sv_globals.fixedLevel = fixedLevel.value;
	*sv_globals.autoItems = autoItems.value;
	*sv_globals.dmMode = dmMode.value;
	*sv_globals.easyFourth = easyFourth.value;
	*sv_globals.patternRunner = patternRunner.value;
	if (sv_globals.max_players)	/* need v0.12 or newer */
		*sv_globals.max_players = maxclients.value;

	*sv_globals.startspot = PR_SetEngineString(sv.startspot);

	sv.current_skill = skill.integer;
	if (sv.current_skill < 0)
		sv.current_skill = 0;
	if (sv.current_skill > 3)
		sv.current_skill = 3;

	Cvar_SetValue ("skill", sv.current_skill);

	*sv_globals.mapname = PR_SetEngineString(sv.name);
	// serverflags are for cross level information (sigils)
	*sv_globals.serverflags = svs.serverflags;

	// run the frame start qc function to let progs check cvars
	SV_ProgStartFrame ();

	// load and spawn all other entities
	ED_LoadFromFile (sv.worldmodel->entities);

	// look up some model indexes for specialized message compression
	SV_FindModelNumbers ();

	// all spawning is completed, any further precache statements
	// or prog writes to the signon message are errors
	sv.state = ss_active;

	// run two frames to allow everything to settle
	host_frametime = HX_FRAME_TIME;
	// increment realtime merely by a fraction, otherwise the two
	// SV_Physics() calls actually return immediately without doing
	// anything and that used to result in the long- and well-known
	// server crash for the romeric5 map. -- Thomas.
	// FIXME: revisit the dozens of time variables some day. -- O.S.
	realtime += HX_FRAME_TIME;
	SV_Physics ();
	realtime += HX_FRAME_TIME;
	SV_Physics ();

	// save movement vars
	SV_SetMoveVars();

	// create a baseline for more efficient communications
	SV_CreateBaseline ();
	sv.signon_buffer_size[sv.num_signon_buffers-1] = sv.signon.cursize;

	Info_SetValueForKey (svs.info, "map", sv.name, MAX_SERVERINFO_STRING);
	Con_DPrintf ("Server spawned.\n");

	svs.changelevel_issued = false;	// now safe to issue another
}

