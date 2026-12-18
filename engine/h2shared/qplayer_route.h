/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Mode 2 (-quakeplayer, GitHub #1174): the Quake player on Hexen II maps.
 *
 * Hexen II gamecode owns the world, monsters and puzzles; Quake's player,
 * weapons and damage rules are appended as a second image (pr_cross.h).
 * The rules that decide which image runs live here, with no engine
 * includes, so engine/tests/qplayer_route_test.c can pin them. */
#ifndef QPLAYER_ROUTE_H
#define QPLAYER_ROUTE_H

#include <string.h>

/* Engine entry points the server calls by global. Each Hexen II function
 * is swapped for the Quake function at the same index. */
enum {
	QP_PLAYERPRETHINK,
	QP_PLAYERPOSTTHINK,
	QP_CLIENTCONNECT,
	QP_PUTCLIENTINSERVER,
	QP_CLIENTDISCONNECT,
	QP_CLIENTKILL,
	QP_NUM_ENTRIES
};

typedef struct
{
	int	h2_damage;	/* Hexen II T_Damage */
	int	q_damage;	/* Quake T_Damage */
	int	h2_entry[QP_NUM_ENTRIES];
	int	q_entry[QP_NUM_ENTRIES];
	int	h2_reenter;	/* Hexen II ClientReEnter: hub arrival, restart restore */
} qp_routes_t;

/* Damage goes by target, not by who fired: the Quake player takes hits
 * through Quake's armor, powerups, pain and obituary; everything else,
 * Hexen II monsters and breakables included, through Hexen II's
 * resistances, kill count and experience. Function numbers are never 0
 * for a resolved route, so 0 never matches a real call. */
static inline int QP_RouteDamage (const qp_routes_t *r, int callee, int targ_is_client)
{
	if (callee == r->h2_damage && targ_is_client)
		return r->q_damage;
	if (callee == r->q_damage && !targ_is_client)
		return r->h2_damage;
	return callee;
}

/* Quake's T_Damage applies Quad itself; Hexen II's knows nothing of it.
 * Quake weapons hitting a Hexen II target keep the multiplier. */
static inline float QP_QuadDamage (float damage, float quad_finished, float now)
{
	return quad_finished > now ? damage * 4 : damage;
}

static inline int QP_RouteEntry (const qp_routes_t *r, int fnum)
{
	int i;
	for (i = 0; i < QP_NUM_ENTRIES; i++)
		if (r->h2_entry[i] && fnum == r->h2_entry[i])
			return r->q_entry[i];
	return fnum;
}

/* Quake's items and spawn parameters (defs.qc, client.qc). */
#define QP_IT_AXE		4096
#define QP_PARM_ITEMS		0	/* parm1 */
#define QP_PARM_HEALTH		1	/* parm2 */
#define QP_PARM_SHELLS		3	/* parm4 */
#define QP_PARM_NAILS		4	/* parm5 */
#define QP_PARM_ROCKETS		5	/* parm6 */
#define QP_PARM_CELLS		6	/* parm7 */
#define QP_PARM_WEAPON		7	/* parm8 */

/* Where Quake's parm<i+1> lives in the joined image: pr_cross_globals.h
 * aliases it to Hexen II's numeric parameters, which skip H2's string
 * parm3. Quake's own parm3 (armor) has no slot there; it is a private
 * global that the same spawn reads back, and the loadout leaves it alone. */
static inline int QP_ParmSlot (int quake_index)
{
	return quake_index - (quake_index > 2);
}

/* The maintainer's starting loadout for mode 2, the one place it is set:
 * the axe only, no shotgun and no shells. Quake's SetNewParms gives the
 * shotgun with 25 shells; every other weapon is found on the map. Applied
 * to Hexen II's parameter block right after Quake's SetNewParms writes it,
 * so health and the rest stay Quake's. */
static inline void QP_StartLoadout (float *h2parm)
{
	h2parm[QP_ParmSlot (QP_PARM_ITEMS)] = QP_IT_AXE;
	h2parm[QP_ParmSlot (QP_PARM_SHELLS)] = 0;
	h2parm[QP_ParmSlot (QP_PARM_NAILS)] = 0;
	h2parm[QP_ParmSlot (QP_PARM_ROCKETS)] = 0;
	h2parm[QP_ParmSlot (QP_PARM_CELLS)] = 0;
	h2parm[QP_ParmSlot (QP_PARM_WEAPON)] = QP_IT_AXE;
}

/* Hexen II's AI drops an enemy without FL_ALIVE in .flags2 (ai.hc), and
 * Quake's player code never sets it. */
#define QP_FL2_ALIVE	8
static inline int QP_AliveFlags2 (int flags2, float health, float deadflag)
{
	if (health > 0 && deadflag == 0)
		return flags2 | QP_FL2_ALIVE;
	return flags2 & ~QP_FL2_ALIVE;
}

/* Quake's ClientObituary names only Quake monsters and prints nothing,
 * not even the newline after the victim's name, for any other. The
 * engine prints this obituary instead when a Hexen II monster kills the
 * Quake player. First match wins, so longer prefixes come first. */
static inline const char *QP_MonsterName (const char *classname)
{
	static const struct { const char *prefix, *name; } names[] = {
		{ "monster_archer", "an archer" },
		{ "monster_imp", "an imp" },
		{ "monster_spider", "a spider" },
		{ "monster_golem", "a golem" },
		{ "monster_skull_wizard", "a skull wizard" },
		{ "monster_scorpion", "a scorpion" },
		{ "monster_medusa", "a medusa" },
		{ "monster_mummy", "a mummy" },
		{ "monster_fallen_angel", "a fallen angel" },
		{ "monster_were", "a were-beast" },
		{ "monster_mezzoman", "a were-beast" },
		{ "monster_hydra", "a hydra" },
		{ "monster_ratnest", "rats" },
		{ "monster_rat", "a rat" },
		{ "monster_fish", "a fish" },
		{ "monster_snake", "a snake" },
		{ "monster_eidolon", "Eidolon" },
		{ "monster_sheep", "a sheep" }
	};
	size_t i;

	if (classname)
		for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
			if (!strncmp (classname, names[i].prefix, strlen (names[i].prefix)))
				return names[i].name;
	return "a monster";
}

#endif /* QPLAYER_ROUTE_H */
