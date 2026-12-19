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
static int qp_quad_ofs;		/* Quake's .super_damage_finished */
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

static int PR_QuakePlayerFindH2 (const char *name)
{
	int i;
	for (i = 1; i < pr_cross_first; i++)
		if (!strcmp (PR_GetString (pr_functions[i].s_name), name) &&
		    pr_functions[i].first_statement > 0)
			return i;
	Host_Error ("-quakeplayer needs Hexen II function %s", name);
	return 0;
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
	const ddef_t *quad;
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
	/* PR_CrossSaveDefs published Quake's private fields as "qc.<name>". */
	quad = ED_FindField ("qc.super_damage_finished");
	if (!quad || quad->type != ev_float)
		Host_Error ("-quakeplayer needs Quake field super_damage_finished");
	qp_quad_ofs = quad->ofs;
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

/* PR_ExecuteProgram: a server entry point named by a Hexen II global. */
func_t PR_QuakePlayerEntry (func_t fnum)
{
	edict_t *self;

	if (progs != pr_qplayer_image || !sv_globals.self || !*sv_globals.self)
		return fnum;
	if (fnum == qp_routes.h2_reenter)
	{
		/* Hub arrival or "restart restore": the restored edict carries
		 * the loadout. Quake moves it between levels through its parms,
		 * clamping health and dropping keys and powerups as it would. */
		qboolean dead;
		self = PROG_TO_EDICT(*sv_globals.self);
		dead = self->v.health <= 0;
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
