/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Mode 2, -quakeplayer (GitHub #1174): the Quake player on Hexen II maps.
 * Included by pr_edict.c after pr_cross.h.
 *
 * The same two-image link as -quakecross, but the other way round for
 * the player: Hexen II's image keeps the world, monsters, triggers and
 * puzzles, and the server's player entry points run Quake's functions.
 * Hexen II's own player code is never entered. qplayer_route.h holds the
 * rules; this file binds them to the linked image. */
#include "qplayer_route.h"

dprograms_t *pr_qplayer_image;
static qp_routes_t qp_routes;
static int qp_setnewparms, qp_setchangeparms, qp_putclient;
static int qp_obituary, qp_null;
static int qp_weapon_touch, qp_w_setcurrentammo, qp_h2_usetargets;
static int qp_h2_mana_touch, qp_h2_artifact_touch, qp_h2_armor_touch, qp_h2_backpack_touch;
static int qp_quad_ofs, qp_super_time_ofs;
static int qp_invinc_ofs, qp_invinc_time_ofs;
static int qp_invis_ofs, qp_invis_time_ofs;
static int qp_shells_ofs, qp_nails_ofs, qp_rockets_ofs, qp_cells_ofs;
static int qp_flight_time_ofs, qp_count_ofs, qp_spawn_health_ofs;
static int qp_ignore_time_ofs, qp_ignore_owner_time_ofs;
static int qp_activator_ofs;
static qboolean qp_in_weapon_touch;
static int qp_pickup_func[QP_NUM_PICKUPS];	/* qp_pickups[i].quake, resolved */

static int PR_QuakePlayerFind (const char *name)
{
	int i;
	for (i = pr_cross_first; i < progs->numfunctions; i++)
		if (!strcmp (PR_GetString (pr_functions[i].s_name), name))
		{
			if (pr_functions[i].first_statement <= 0)
				break;
			return i;
		}
	Host_Error ("-quakeplayer needs Quake function %s", name);
	return 0;
}

static int PR_QuakePlayerTryH2 (const char *name)
{
	int i;
	for (i = 1; i < pr_cross_first; i++)
		if (!strcmp (PR_GetString (pr_functions[i].s_name), name) &&
		    pr_functions[i].first_statement > 0)
			return i;
	return 0;
}

static int PR_QuakePlayerFindH2 (const char *name)
{
	int i = PR_QuakePlayerTryH2 (name);
	if (i > 0)
		return i;
	Host_Error ("-quakeplayer needs Hexen II function %s", name);
	return 0;
}

static int PR_QuakePlayerField (const char *name, qboolean required)
{
	const ddef_t *d = ED_FindField (name);
	if (d && d->type == ev_float)
		return d->ofs;
	if (required)
		Host_Error ("-quakeplayer needs float field %s", name);
	return -1;
}

/* After PR_CrossLink: both images are joined and validated. */
static void PR_QuakePlayerLink (void)
{
	static const char *const names[QP_NUM_ENTRIES] = {
		"PlayerPreThink", "PlayerPostThink", "ClientConnect",
		"PutClientInServer", "ClientDisconnect", "ClientKill"
	};
	func_t *const h2[QP_NUM_ENTRIES] = {
		sv_globals.PlayerPreThink, sv_globals.PlayerPostThink,
		sv_globals.ClientConnect, sv_globals.PutClientInServer,
		sv_globals.ClientDisconnect, sv_globals.ClientKill
	};
	const ddef_t *act;
	int i;

	memset (&qp_routes, 0, sizeof(qp_routes));
	for (i = 0; i < QP_NUM_ENTRIES; i++)
	{
		if (*h2[i] <= 0 || *h2[i] >= pr_cross_first)
			Host_Error ("-quakeplayer needs Hexen II %s", names[i]);
		qp_routes.h2_entry[i] = *h2[i];
		qp_routes.q_entry[i] = PR_QuakePlayerFind (names[i]);
	}
	qp_routes.h2_damage = PR_QuakePlayerFindH2 ("T_Damage");
	qp_routes.q_damage = PR_QuakePlayerFind ("T_Damage");
	if (pr_functions[qp_routes.h2_damage].numparms != 4 ||
	    pr_functions[qp_routes.q_damage].numparms != 4)
		Host_Error ("-quakeplayer needs four-argument T_Damage in both programs");
	qp_routes.h2_reenter = *sv_globals.ClientReEnter;
	qp_routes.q_spawnpoint = PR_QuakePlayerFind ("SelectSpawnPoint");
	qp_routes.h2_spawnpoint = PR_QuakePlayerFindH2 ("SelectSpawnPoint");
	/* Quake's call is routed to Hexen II's, so only Hexen II's must take
	 * no arguments.  The 2021 rerelease's takes one, forceSpawn, which
	 * Hexen II's spot then ignores (#1291). */
	if (pr_functions[qp_routes.h2_spawnpoint].numparms)
		Host_Error ("-quakeplayer needs an argument-free Hexen II SelectSpawnPoint");
	qp_routes.q_respawn = PR_QuakePlayerFind ("respawn");
	qp_setnewparms = PR_QuakePlayerFind ("SetNewParms");
	qp_setchangeparms = PR_QuakePlayerFind ("SetChangeParms");
	qp_putclient = qp_routes.q_entry[QP_PUTCLIENTINSERVER];
	qp_obituary = PR_QuakePlayerFind ("ClientObituary");
	qp_null = PR_QuakePlayerFind ("SUB_Null");
	qp_weapon_touch = PR_QuakePlayerFind ("weapon_touch");
	qp_w_setcurrentammo = PR_QuakePlayerFind ("W_SetCurrentAmmo");
	qp_h2_usetargets = PR_QuakePlayerTryH2 ("SUB_UseTargets");
	qp_h2_mana_touch = PR_QuakePlayerTryH2 ("mana_touch");
	qp_h2_artifact_touch = PR_QuakePlayerTryH2 ("artifact_touch");
	qp_h2_armor_touch = PR_QuakePlayerTryH2 ("armor_touch");
	qp_h2_backpack_touch = PR_QuakePlayerTryH2 ("BackpackTouch");
	/* PR_CrossSaveDefs published Quake's private fields as "qc.<name>". */
	qp_quad_ofs = PR_QuakePlayerField ("qc.super_damage_finished", true);
	qp_super_time_ofs = PR_QuakePlayerField ("qc.super_time", true);
	qp_invinc_ofs = PR_QuakePlayerField ("qc.invincible_finished", true);
	qp_invinc_time_ofs = PR_QuakePlayerField ("qc.invincible_time", true);
	qp_invis_ofs = PR_QuakePlayerField ("qc.invisible_finished", true);
	qp_invis_time_ofs = PR_QuakePlayerField ("qc.invisible_time", true);
	qp_shells_ofs = PR_QuakePlayerField ("qc.ammo_shells", true);
	qp_nails_ofs = PR_QuakePlayerField ("qc.ammo_nails", true);
	qp_rockets_ofs = PR_QuakePlayerField ("qc.ammo_rockets", true);
	qp_cells_ofs = PR_QuakePlayerField ("qc.ammo_cells", true);
	qp_flight_time_ofs = PR_QuakePlayerField ("ring_flight_time", false);
	qp_count_ofs = PR_QuakePlayerField ("count", false);
	qp_spawn_health_ofs = PR_QuakePlayerField ("spawn_health", false);
	qp_ignore_time_ofs = PR_QuakePlayerField ("artifact_ignore_time", false);
	qp_ignore_owner_time_ofs = PR_QuakePlayerField ("artifact_ignore_owner_time", false);
	act = ED_FindGlobal ("activator");
	qp_activator_ofs = (act && (act->type & ~DEF_SAVEGLOBAL) == ev_entity) ? act->ofs : -1;
	qp_in_weapon_touch = false;
	/* Resolved up front, so a Quake progs without one fails at load,
	 * not halfway through spawning a map. */
	for (i = 0; i < QP_NUM_PICKUPS; i++)
		qp_pickup_func[i] = PR_QuakePlayerFind (qp_pickups[i].quake);
	pr_qplayer_image = progs;
	Con_Printf ("Quake player: Quake player and weapons, Hexen II world and monsters\n");
}

/* OP_CALL: the arguments are already in OFS_PARM0..3. */
func_t PR_QuakePlayerCall (func_t target)
{
	edict_t *targ;
	func_t routed;

	if (target == qp_obituary)
	{
		edict_t *attacker = G_EDICT(OFS_PARM1);
		if (!((int)attacker->v.flags & FL_MONSTER))
			return target;
		/* What Quake's own monster branch does, then a name it lacks. */
		targ = G_EDICT(OFS_PARM0);
		targ->v.frags -= 1;
		SV_BroadcastPrintf ("%s was slain by %s\n", PR_GetString (targ->v.netname),
				    QP_MonsterName (PR_GetString (attacker->v.classname)));
		return qp_null;
	}
	if (QP_RespawnRestores (&qp_routes, target, coop.integer, deathmatch.integer))
	{
		Cbuf_AddText ("restart restore\n");
		return qp_null;
	}
	if (target == qp_routes.q_spawnpoint)
		return QP_RouteSpawnPoint (&qp_routes, target);
	if (target != qp_routes.h2_damage && target != qp_routes.q_damage)
		return target;
	targ = G_EDICT(OFS_PARM0);
	routed = QP_RouteDamage (&qp_routes, target, ((int)targ->v.flags & FL_CLIENT) != 0);
	if (target == qp_routes.q_damage && routed == qp_routes.h2_damage)
	{
		edict_t *attacker = G_EDICT(OFS_PARM2);
		G_FLOAT(OFS_PARM3) = QP_QuadDamage (G_FLOAT(OFS_PARM3),
				((float *)&attacker->v)[qp_quad_ofs], *sv_globals.time);
	}
	return routed;
}

/* Hexen II fields its world code reads from any player. Class 0 keeps
 * class-specific damage, decapitation and level-ups out; strength 11 is
 * T_Damage's neutral melee modifier. */
static void PR_QuakePlayerFields (edict_t *ent)
{
	ent->v.playerclass = 0;
	ent->v.strength = 11;
	ent->v.flags2 = QP_AliveFlags2 ((int)ent->v.flags2, ent->v.health, ent->v.deadflag);
}

/* Hexen II's crouch, before Quake's PlayerPreThink: qplayer_route.h. */
static void PR_QuakePlayerCrouch (edict_t *ent)
{
	const int alive = ent->v.health > 0 && !ent->v.deadflag;
	const int crouched = QP_IsCrouched (ent->v.maxs[2] - ent->v.mins[2]);
	int room = 1, want;
	vec3_t maxs;

	VectorCopy (ent->v.maxs, maxs);
	if (crouched && alive && !((int)ent->v.flags2 & FL2_CROUCHED))
	{
		trace_t tr;
		maxs[2] = ent->v.mins[2] + QP_STAND_HEIGHT;
		tr = SV_Move (ent->v.origin, ent->v.mins, maxs, ent->v.origin, MOVE_NORMAL, ent);
		room = !tr.startsolid && !tr.allsolid;
	}
	want = QP_WantCrouch (crouched, (int)ent->v.flags2, alive, room);
	if (alive)
		ent->v.hasted = want ? QP_CROUCH_HASTED : 0;
	if (want == crouched)
		return;
	maxs[2] = ent->v.mins[2] + (want ? QP_CROUCH_HEIGHT : QP_STAND_HEIGHT);
	VectorCopy (maxs, ent->v.maxs);
	VectorSubtract (ent->v.maxs, ent->v.mins, ent->v.size);
	ent->v.view_ofs[2] += want ? -QP_CROUCH_EYE_DROP : QP_CROUCH_EYE_DROP;
	SV_LinkEdict (ent, false);
}

static void PR_QuakePlayerCenterPrint (edict_t *client, const char *text)
{
	int n = NUM_FOR_EDICT (client);

	if (n < 1 || n > svs.maxclients)
		return;
	MSG_WriteChar (&svs.clients[n - 1].message, svc_centerprint);
	MSG_WriteString (&svs.clients[n - 1].message, text);
}

static void PR_QuakePlayerSprint (edict_t *client, const char *text)
{
	int n = NUM_FOR_EDICT (client);

	if (n < 1 || n > svs.maxclients)
		return;
	MSG_WriteChar (&svs.clients[n - 1].message, svc_print);
	MSG_WriteString (&svs.clients[n - 1].message, text);
}

static void PR_QuakePlayerStuff (edict_t *client, const char *text)
{
	int n = NUM_FOR_EDICT (client);

	if (n < 1 || n > svs.maxclients)
		return;
	MSG_WriteChar (&svs.clients[n - 1].message, svc_stufftext);
	MSG_WriteString (&svs.clients[n - 1].message, text);
}

static void PR_QuakePlayerRefreshAmmo (edict_t *player)
{
	int saved_self = *sv_globals.self;

	*sv_globals.self = EDICT_TO_PROG (player);
	PR_ExecuteProgram (qp_w_setcurrentammo, "W_SetCurrentAmmo");
	*sv_globals.self = saved_self;
}

static void PR_QuakePlayerFireTargets (edict_t *item, edict_t *player)
{
	int saved_self, saved_act = 0;

	if (!qp_h2_usetargets)
		return;
	saved_self = *sv_globals.self;
	*sv_globals.self = EDICT_TO_PROG (item);
	if (qp_activator_ofs >= 0)
	{
		saved_act = G_INT(qp_activator_ofs);
		G_INT(qp_activator_ofs) = EDICT_TO_PROG (player);
	}
	PR_ExecuteProgram (qp_h2_usetargets, "SUB_UseTargets");
	if (qp_activator_ofs >= 0)
		G_INT(qp_activator_ofs) = saved_act;
	*sv_globals.self = saved_self;
}

/* Ring of Flight expiry and hub-reentry clear (#1264): qplayer_route.h. */
static void PR_QuakePlayerClearFlight (edict_t *ent)
{
	int rings = (int)ent->v.rings;
	int active = (int)ent->v.rings_active;
	int low = (int)ent->v.rings_low;
	float flight = ent->v.ring_flight;
	float ftime = qp_flight_time_ofs >= 0 ? ((float *)&ent->v)[qp_flight_time_ofs] : 0.0f;

	QP_FlightClear (&rings, &active, &low, &flight, &ftime);
	ent->v.rings = (float)rings;
	ent->v.rings_active = (float)active;
	ent->v.rings_low = (float)low;
	ent->v.ring_flight = flight;
	if (qp_flight_time_ofs >= 0)
		((float *)&ent->v)[qp_flight_time_ofs] = ftime;
}

static void PR_QuakePlayerRings (edict_t *ent)
{
	int rings = (int)ent->v.rings;
	int active = (int)ent->v.rings_active;
	int low = (int)ent->v.rings_low;
	float flight = ent->v.ring_flight;
	float ftime = qp_flight_time_ofs >= 0 ? ((float *)&ent->v)[qp_flight_time_ofs] : 0.0f;
	int alive = ent->v.health > 0 && !ent->v.deadflag;
	int ev;

	ev = QP_FlightTick (alive, &rings, &active, &low, &flight, &ftime, *sv_globals.time);
	if (ev == QP_FLIGHT_NONE)
		return;
	ent->v.rings = (float)rings;
	ent->v.rings_active = (float)active;
	ent->v.rings_low = (float)low;
	ent->v.ring_flight = flight;
	if (qp_flight_time_ofs >= 0)
		((float *)&ent->v)[qp_flight_time_ofs] = ftime;
	if (ev == QP_FLIGHT_LOW)
	{
		PR_QuakePlayerCenterPrint (ent, "Ring of Flight is running low");
		SV_StartSound (ent, 4 /* CHAN_BODY */, "misc/comm.wav", 255, 1 /* ATTN_NORM */);
	}
	else if (ev == QP_FLIGHT_EXPIRED && (int)ent->v.movetype == MOVETYPE_FLY)
	{
		ent->v.movetype = MOVETYPE_WALK;
	}
}

/* Campaign weapon progression at pickup time (#1264): returns true when
 * handled here so the caller substitutes qp_null for weapon_touch. */
static qboolean PR_QuakePlayerWeaponTouch (edict_t *pickup, edict_t *player)
{
	const char *upgrade, *netname = NULL;

	if (qp_in_weapon_touch)
		return false;
	if (!((int)player->v.flags & FL_CLIENT) || player->v.health <= 0)
		return false;
	upgrade = QP_WeaponUpgrade (PR_GetString (pickup->v.classname),
				    (int)player->v.items, deathmatch.integer, &netname);
	if (!upgrade)
		return false;
	if (!strcmp (upgrade, "weapon_shotgun"))
	{
		int items = (int)player->v.items;
		float *shells = &((float *)&player->v)[qp_shells_ofs];

		player->v.items = (float)(items | QP_IT_SHOTGUN);
		QP_AddAmmo (shells, QP_SHOTGUN_SHELLS, QP_MAX_SHELLS);
		if (!player->v.weapon || (int)player->v.weapon == QP_IT_AXE)
			player->v.weapon = QP_IT_SHOTGUN;
		PR_QuakePlayerRefreshAmmo (player);
		PR_QuakePlayerSprint (player, "You got the Shotgun\n");
		SV_StartSound (player, 3 /* CHAN_ITEM */, "weapons/pkup.wav", 255, 1 /* ATTN_NORM */);
		PR_QuakePlayerStuff (player, "bf\n");
		PR_QuakePlayerFireTargets (pickup, player);
		if (!coop.integer)
		{
			pickup->v.solid = SOLID_NOT;
			pickup->v.model = 0;
			SV_LinkEdict (pickup, false);
		}
		return true;
	}
	{
		string_t old_class = pickup->v.classname;
		string_t old_netname = pickup->v.netname;

		pickup->v.classname = PR_SetEngineString (upgrade);
		if (netname)
			pickup->v.netname = PR_SetEngineString (netname);
		qp_in_weapon_touch = true;
		PR_ExecuteProgram (qp_weapon_touch, "weapon_touch");
		qp_in_weapon_touch = false;
		if (coop.integer || deathmatch.integer)
		{
			pickup->v.classname = old_class;
			pickup->v.netname = old_netname;
		}
	}
	return true;
}

static void PR_QuakePlayerGrantPowerup (edict_t *player, int bit, int fin_ofs, int time_ofs)
{
	player->v.items = (float)((int)player->v.items | bit);
	((float *)&player->v)[time_ofs] = 1.0f;
	((float *)&player->v)[fin_ofs] = *sv_globals.time + 30.0f;
}

/* Convert runtime-dropped Hexen II items (DropBackpack / item_spawner) into
 * Quake loot when touched by the Quake player (#1264). */
static qboolean PR_QuakePlayerDropTouch (func_t fnum, edict_t *item, edict_t *player)
{
	int changed_ammo = 0, took = 0;
	const char *sound_name = "weapons/lock4.wav";

	if (fnum != qp_h2_mana_touch && fnum != qp_h2_artifact_touch &&
	    fnum != qp_h2_armor_touch && fnum != qp_h2_backpack_touch)
		return false;
	if (!((int)player->v.flags & FL_CLIENT) || player->v.health <= 0)
		return false;
	if (qp_ignore_time_ofs >= 0 && ((float *)&item->v)[qp_ignore_time_ofs] > *sv_globals.time)
		return true;
	if (qp_ignore_owner_time_ofs >= 0 && item->v.owner == EDICT_TO_PROG (player) &&
	    ((float *)&item->v)[qp_ignore_owner_time_ofs] > *sv_globals.time)
		return true;

	if (fnum == qp_h2_mana_touch)
	{
		const char *cls = PR_GetString (item->v.classname);
		float cnt = qp_count_ofs >= 0 ? ((float *)&item->v)[qp_count_ofs] : 15.0f;
		int big = cnt >= 30.0f;

		if (!strcmp (cls, "item_mana_blue"))
			changed_ammo = QP_AddAmmo (&((float *)&player->v)[qp_shells_ofs], big ? 40.0f : 20.0f, QP_MAX_SHELLS);
		else if (!strcmp (cls, "item_mana_green"))
			changed_ammo = QP_AddAmmo (&((float *)&player->v)[qp_nails_ofs], big ? 50.0f : 25.0f, QP_MAX_NAILS);
		else if (!strcmp (cls, "item_mana_both"))
			changed_ammo = QP_AddAmmo (&((float *)&player->v)[qp_rockets_ofs], big ? 10.0f : 5.0f, QP_MAX_ROCKETS);
		if (!changed_ammo)
			return true;
		took = 1;
	}
	else if (fnum == qp_h2_armor_touch)
	{
		const char *cls = PR_GetString (item->v.classname);
		int items = (int)player->v.items;
		float at = player->v.armortype, av = player->v.armorvalue;

		if (!strcmp (cls, "item_armor_breastplate"))
			took = QP_ApplyArmor (&at, &av, &items, 0.8f, 200.0f, QP_IT_ARMOR3);
		else if (!strcmp (cls, "item_armor_helmet"))
			took = QP_ApplyArmor (&at, &av, &items, 0.6f, 150.0f, QP_IT_ARMOR2);
		else
			took = QP_ApplyArmor (&at, &av, &items, 0.3f, 100.0f, QP_IT_ARMOR1);
		if (!took)
			return true;
		player->v.armortype = at;
		player->v.armorvalue = av;
		player->v.items = (float)items;
		sound_name = "items/armor1.wav";
	}
	else if (fnum == qp_h2_artifact_touch)
	{
		int kind = QP_DropArtifactKind (PR_GetString (item->v.model));

		switch (kind)
		{
		case QP_DROP_HEALTH:
			if (player->v.health >= 100.0f)
				return true;
			player->v.health += 25.0f;
			if (player->v.health > 100.0f)
				player->v.health = 100.0f;
			sound_name = "items/health1.wav";
			took = 1;
			break;
		case QP_DROP_MEGAHEALTH:
			if (player->v.health >= 200.0f)
				return true;
			player->v.health += 100.0f;
			if (player->v.health > 200.0f)
				player->v.health = 200.0f;
			sound_name = "items/r_item2.wav";
			took = 1;
			break;
		case QP_DROP_CELLS:
			changed_ammo = QP_AddAmmo (&((float *)&player->v)[qp_cells_ofs], 12.0f, QP_MAX_CELLS);
			if (!changed_ammo)
				return true;
			took = 1;
			break;
		case QP_DROP_QUAD:
			PR_QuakePlayerGrantPowerup (player, QP_IT_QUAD, qp_quad_ofs, qp_super_time_ofs);
			sound_name = "items/damage.wav";
			took = 1;
			break;
		case QP_DROP_INVULN:
			PR_QuakePlayerGrantPowerup (player, QP_IT_INVULNERABILITY, qp_invinc_ofs, qp_invinc_time_ofs);
			sound_name = "items/protect.wav";
			took = 1;
			break;
		case QP_DROP_INVIS:
			PR_QuakePlayerGrantPowerup (player, QP_IT_INVISIBILITY, qp_invis_ofs, qp_invis_time_ofs);
			sound_name = "items/inv1.wav";
			took = 1;
			break;
		case QP_DROP_FLIGHT:
			player->v.rings = (float)((int)player->v.rings | QP_RING_FLIGHT);
			player->v.rings_active = (float)((int)player->v.rings_active | QP_RING_FLIGHT);
			player->v.rings_low = (float)((int)player->v.rings_low & ~QP_RING_FLIGHT);
			player->v.ring_flight = 100.0f;
			if (qp_flight_time_ofs >= 0)
				((float *)&player->v)[qp_flight_time_ofs] = *sv_globals.time + 1.0f;
			player->v.movetype = MOVETYPE_FLY;
			sound_name = "items/ringpkup.wav";
			took = 1;
			break;
		default:
			/* Unmapped Hexen II-only artifact: discard silently. */
			break;
		}
	}
	else if (fnum == qp_h2_backpack_touch)
	{
		int items = (int)player->v.items;
		float at = player->v.armortype, av = player->v.armorvalue;

		if (item->v.bluemana > 0 && item->v.greenmana > 0)
			changed_ammo |= QP_AddAmmo (&((float *)&player->v)[qp_rockets_ofs], 5.0f, QP_MAX_ROCKETS);
		else if (item->v.bluemana > 0)
			changed_ammo |= QP_AddAmmo (&((float *)&player->v)[qp_shells_ofs], 20.0f, QP_MAX_SHELLS);
		else if (item->v.greenmana > 0)
			changed_ammo |= QP_AddAmmo (&((float *)&player->v)[qp_nails_ofs], 25.0f, QP_MAX_NAILS);
		if (item->v.cnt_mana_boost > 0)
			changed_ammo |= QP_AddAmmo (&((float *)&player->v)[qp_cells_ofs], 12.0f * item->v.cnt_mana_boost, QP_MAX_CELLS);
		if ((item->v.cnt_h_boost > 0 || (qp_spawn_health_ofs >= 0 && ((float *)&item->v)[qp_spawn_health_ofs] > 0)) &&
		    player->v.health < 100.0f)
		{
			player->v.health += 25.0f;
			if (player->v.health > 100.0f)
				player->v.health = 100.0f;
			took = 1;
		}
		if (item->v.cnt_sh_boost > 0 && player->v.health < 200.0f)
		{
			player->v.health += 100.0f;
			if (player->v.health > 200.0f)
				player->v.health = 200.0f;
			took = 1;
		}
		if (item->v.cnt_tome > 0)
		{
			PR_QuakePlayerGrantPowerup (player, QP_IT_QUAD, qp_quad_ofs, qp_super_time_ofs);
			items = (int)player->v.items;
			took = 1;
		}
		if (item->v.cnt_invincibility > 0)
		{
			PR_QuakePlayerGrantPowerup (player, QP_IT_INVULNERABILITY, qp_invinc_ofs, qp_invinc_time_ofs);
			items = (int)player->v.items;
			took = 1;
		}
		if (item->v.cnt_invisibility > 0)
		{
			PR_QuakePlayerGrantPowerup (player, QP_IT_INVISIBILITY, qp_invis_ofs, qp_invis_time_ofs);
			items = (int)player->v.items;
			took = 1;
		}
		if (item->v.armor_breastplate > 0)
			took |= QP_ApplyArmor (&at, &av, &items, 0.8f, 200.0f, QP_IT_ARMOR3);
		if (item->v.armor_helmet > 0)
			took |= QP_ApplyArmor (&at, &av, &items, 0.6f, 150.0f, QP_IT_ARMOR2);
		if (item->v.armor_amulet > 0 || item->v.armor_bracer > 0)
			took |= QP_ApplyArmor (&at, &av, &items, 0.3f, 100.0f, QP_IT_ARMOR1);
		player->v.armortype = at;
		player->v.armorvalue = av;
		player->v.items = (float)items;
		took |= changed_ammo;
	}

	if (changed_ammo)
		PR_QuakePlayerRefreshAmmo (player);
	if (took)
	{
		SV_StartSound (player, 3 /* CHAN_ITEM */, sound_name, 255, 1 /* ATTN_NORM */);
		PR_QuakePlayerStuff (player, "bf\n");
	}
	PR_QuakePlayerFireTargets (item, player);
	item->v.solid = SOLID_NOT;
	item->v.model = 0;
	SV_LinkEdict (item, false);
	return true;
}

/* PR_ExecuteProgram: a server entry point named by a Hexen II global. */
func_t PR_QuakePlayerEntry (func_t fnum)
{
	edict_t *self;

	if (progs != pr_qplayer_image || !sv_globals.self || !*sv_globals.self)
		return fnum;
	if (fnum == qp_weapon_touch && sv_globals.other && *sv_globals.other)
	{
		if (PR_QuakePlayerWeaponTouch (PROG_TO_EDICT(*sv_globals.self),
					       PROG_TO_EDICT(*sv_globals.other)))
			return qp_null;
		return fnum;
	}
	if (sv_globals.other && *sv_globals.other &&
	    PR_QuakePlayerDropTouch (fnum, PROG_TO_EDICT(*sv_globals.self),
				     PROG_TO_EDICT(*sv_globals.other)))
		return qp_null;
	if (fnum == qp_routes.h2_reenter)
	{
		/* Hub arrival or "restart restore": the restored edict carries
		 * the loadout. Quake moves it between levels through its parms,
		 * clamping health and dropping keys and powerups as it would.
		 * Puzzle pieces stay on the edict; Ring of Flight clears on
		 * level transition as Hexen II's ClientReEnter clears it. */
		qboolean dead;
		self = PROG_TO_EDICT(*sv_globals.self);
		dead = self->v.health <= 0;
		PR_QuakePlayerClearFlight (self);
		PR_ExecuteProgram (qp_setchangeparms, "SetChangeParms");
		if (dead)	/* SetChangeParms fell back to SetNewParms */
			QP_StartLoadout (sv_globals.parm);
		fnum = qp_putclient;
	}
	else
	{
		func_t routed = QP_RouteEntry (&qp_routes, fnum);
		if (routed == fnum)
			return fnum;
		fnum = routed;
	}
	self = PROG_TO_EDICT(*sv_globals.self);
	PR_QuakePlayerFields (self);
	if (fnum == qp_routes.q_entry[QP_PLAYERPRETHINK])
		PR_QuakePlayerCrouch (self);
	if (fnum == qp_routes.q_entry[QP_PLAYERPRETHINK])
		PR_QuakePlayerRings (self);
	return fnum;
}

/* Host_Spawn_f, on a fresh spawn. */
qboolean PR_QuakePlayerSpawnParms (void)
{
	if (progs != pr_qplayer_image)
		return false;
	PR_ExecuteProgram (qp_setnewparms, "SetNewParms");
	QP_StartLoadout (sv_globals.parm);
	memcpy (host_client->spawn_parms, sv_globals.parm, sizeof(host_client->spawn_parms));
	return true;
}

/* ED_LoadFromFile: Hexen II spawns every map entity except the pickups
 * qp_pickups swaps for Quake's. Any other classname only Quake defines
 * (or only a Quake player helper) spawns nothing. */
static dfunction_t *ED_QuakePlayerSpawn (edict_t *ent, dfunction_t *func)
{
	int pick;

	if (progs != pr_qplayer_image)
		return func;
	pick = QP_PickupIndex (PR_GetString (ent->v.classname));
	if (pick >= 0)
	{
		dfunction_t *quake = &pr_functions[qp_pickup_func[pick]];
		ent->v.spawnflags = QP_PickupSpawnflags (&qp_pickups[pick], (int)ent->v.spawnflags);
		/* Quake's weapon, armor and powerup touches branch on their own
		 * classname; the spawn function's name is that classname. */
		ent->v.classname = quake->s_name;
		return quake;
	}
	if (func && func - pr_functions >= pr_cross_first)
		return NULL;
	return func;
}

/* After Hexen II's worldspawn, with self still the world. */
static void ED_QuakePlayerWorld (void)
{
	PR_ExecuteProgram (PR_QuakePlayerFind ("W_Precache"), "W_Precache");
	PR_QuakePlayerPrecache (PR_QuakePlayerFind ("worldspawn"));
}
