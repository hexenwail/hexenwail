/*
 * sv_quakestats.c -- send Quake's HUD stats to clients when the server runs
 * Quake's player code (#997)
 *
 * quake_stats.h says why these travel as svc_updatestat.  Nothing here runs
 * for Hexen II gamecode, so a Hexen II server's network stream is unchanged.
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
#include "quake_stats.h"

/* Last values sent, per client slot.  Host_Spawn_f resends all of them, so
 * a slot never carries one connection's values into the next. */
static int	sv_qstats_sent[MAX_CLIENTS][QSTAT_COUNT];

/*
==================
SV_QuakeHudActive

Whether the player runs Quake's player code and so needs Quake's HUD.
That is pure Quake (-quakeprogs), where the main image is Quake's v6
progs.dat, progdefs crc 5927, which PR_LoadProgs admits only from the
mounted Quake PAK.  It is also the Quake player on Hexen II's maps
(-quakeplayer, #1174), where Quake's image is linked after Hexen II's.
Crossover (-quakecross) keeps Hexen II's classes, so it keeps Hexen II's
HUD.
==================
*/
qboolean SV_QuakeHudActive (void)
{
	return sv.active && progs && (progs->crc == 5927 || progs == pr_qplayer_image);
}

static float SV_QuakeField (edict_t *ent, const char *name)
{
	eval_t	*val = NULL;

	/* On Hexen II's maps Quake's image is linked second, and the fields
	 * Hexen II lacks are published as "qc.<name>" (pr_cross.h). */
	if (progs == pr_qplayer_image)
		val = GetEdictFieldValue (ent, va("qc.%s", name));
	if (!val)
		val = GetEdictFieldValue (ent, name);

	return val ? val->_float : 0;
}

static void SV_WriteQuakeStats (client_t *client, qboolean force)
{
	edict_t		*ent = client->edict;
	qstat_source_t	src;
	int		stats[QSTAT_COUNT];
	int		*sent = sv_qstats_sent[client - svs.clients];
	int		i;

	src.health = ent->v.health;
	src.currentammo = SV_QuakeField (ent, "currentammo");
	src.ammo_shells = SV_QuakeField (ent, "ammo_shells");
	src.ammo_nails = SV_QuakeField (ent, "ammo_nails");
	src.ammo_rockets = SV_QuakeField (ent, "ammo_rockets");
	src.ammo_cells = SV_QuakeField (ent, "ammo_cells");
	src.weapon = ent->v.weapon;
	src.items = ent->v.items;
	src.serverflags = *sv_globals.serverflags;
	src.hexen2_world = (progs == pr_qplayer_image);
	QStat_Compute (&src, stats);

	for (i = 0; i < QSTAT_COUNT; i++)
	{
		if (!force && stats[i] == sent[i])
			continue;
		sent[i] = stats[i];
		MSG_WriteByte (&client->message, svc_updatestat);
		MSG_WriteByte (&client->message, QStat_Index (i));
		MSG_WriteLong (&client->message, stats[i]);
	}
}

/*
==================
SV_SpawnQuakeStats

Every stat, from Host_Spawn_f: a client's cl.stats[] starts empty at each
signon, and so does a savegame load's.
==================
*/
void SV_SpawnQuakeStats (client_t *client)
{
	if (SV_QuakeHudActive ())
		SV_WriteQuakeStats (client, true);
}

/*
==================
SV_UpdateQuakeStats

The stats that changed this frame, for every spawned client.  Before
SV_SendClientMessages, which flushes client->message.
==================
*/
void SV_UpdateQuakeStats (void)
{
	client_t	*client;
	int		i;

	if (!SV_QuakeHudActive ())
		return;
	for (i = 0, client = svs.clients; i < svs.maxclients; i++, client++)
	{
		if (client->active && client->spawned && client->edict)
			SV_WriteQuakeStats (client, false);
	}
}
