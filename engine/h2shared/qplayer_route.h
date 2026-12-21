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
	int	q_spawnpoint;	/* Quake SelectSpawnPoint */
	int	h2_spawnpoint;	/* Hexen II SelectSpawnPoint */
	int	q_respawn;	/* Quake respawn, after death */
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

/* Quake's SelectSpawnPoint knows nothing of Hexen II's hubs: it takes the
 * first info_player_start. Hexen II's matches the spot to the startspot
 * the changelevel named, so a hub return lands at the right door. Both
 * return the spot; Hexen II's takes no arguments, and whatever Quake's
 * caller passed (the 2021 rerelease's forceSpawn) goes unread. */
static inline int QP_RouteSpawnPoint (const qp_routes_t *r, int callee)
{
	if (r->q_spawnpoint && callee == r->q_spawnpoint)
		return r->h2_spawnpoint;
	return callee;
}

/* Death in single player: Quake's respawn runs "restart", which reloads
 * the map from scratch (here, the latest autosave). Hexen II's runs
 * "restart restore", which puts the level back as it was entered, the
 * Quake player's loadout included. Coop and deathmatch respawn in place,
 * as in both games, so Quake's code keeps those. */
static inline int QP_RespawnRestores (const qp_routes_t *r, int callee, int coop, int deathmatch)
{
	return r->q_respawn && callee == r->q_respawn && !coop && !deathmatch;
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

/* Hexen II's crouch, for the Quake player (GitHub #1203).  Hexen II's
 * maps have passages only a crouching class fits, and one of them leads
 * to village2's Lens of Seeing, without which Blackmarsh cannot be
 * finished.  Hexen II's +crouch sets FL2_CROUCHED on every player
 * (sv_input_h2.rs); Hexen II's player code then takes the crouch box
 * (allplay.hc PlayerCrouching) and Quake's ignores it, so the engine does
 * the same for the Quake player, keeping his feet where they are:
 *
 *   - his box shrinks from 56 units tall to 28, which SV_HullForEntity
 *     clips with hull 3, Hexen II's crouch hull;
 *   - his eye drops 26 units, as Hexen II's does from 50 to 24 (CheckCrouch);
 *   - he moves at 0.6 of his speed, as PlayerSpeed_Calc slows a crouched
 *     class, through .hasted, which the client scales the move by;
 *   - letting go stands him up only where there is room, or he stays down
 *     and tries again next frame (PlayerUnCrouching);
 *   - a dead player keeps the box he died in: Quake's death code owns his
 *     view then, and PutClientInServer stands him up again. */
#define QP_FL2_CROUCHED		4096	/* server.h FL2_CROUCHED */
#define QP_STAND_HEIGHT		56.0f
#define QP_CROUCH_HEIGHT	28.0f
#define QP_CROUCH_EYE_DROP	26.0f
#define QP_CROUCH_HASTED	0.6f

static inline int QP_IsCrouched (float height)
{
	return height < (QP_STAND_HEIGHT + QP_CROUCH_HEIGHT) / 2;
}

static inline int QP_WantCrouch (int crouched, int flags2, int alive, int room_to_stand)
{
	if (!alive)
		return crouched;
	if (flags2 & QP_FL2_CROUCHED)
		return 1;
	return crouched && !room_to_stand;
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

/* Hexen II pickups placed by the map, and the Quake pickup that spawns in
 * their place. The defaults await maintainer sign-off (#1174); change a
 * row here and nowhere else. A Quake name of "SUB_Remove" takes the pickup
 * off the map: Quake has nothing like it, and Hexen II's own touch would
 * hand the Quake player Hexen II inventory. Classnames not listed, puzzle
 * pieces among them, stay Hexen II's. Matched exactly, as ED_FindFunction
 * matches the spawn function. */
#define QP_SF_KEEP_BIG	-1	/* Hexen II mana's BIG (2) becomes Quake ammo's big (1) */
typedef struct
{
	const char	*h2;
	const char	*quake;
	int		spawnflags;	/* Quake's low spawnflags, or QP_SF_KEEP_BIG */
} qp_pickup_t;

static const qp_pickup_t qp_pickups[] = {
	{ "wp_weapon2",		"weapon_supershotgun",		0 },
	{ "wp_weapon3",		"weapon_nailgun",		0 },
	{ "wp_weapon4_head",	"weapon_grenadelauncher",	0 },
	{ "wp_weapon4_staff",	"weapon_rocketlauncher",	0 },
	{ "item_mana_blue",	"item_shells",			QP_SF_KEEP_BIG },
	{ "item_mana_green",	"item_spikes",			QP_SF_KEEP_BIG },
	{ "item_mana_both",	"item_rockets",			QP_SF_KEEP_BIG },
	{ "item_armor_amulet",	"item_armor1",			0 },
	{ "item_armor_bracer",	"item_armor1",			0 },
	{ "item_armor_helmet",	"item_armor1",			0 },
	{ "item_armor_breastplate", "item_armor2",		0 },
	{ "item_health",	"item_health",			0 },
	{ "art_HealthBoost",	"item_health",			0 },
	{ "art_SuperHBoost",	"item_health",			2 },	/* megahealth */
	{ "Ring_WaterBreathing", "item_artifact_envirosuit",	0 },
	{ "art_invincibility",	"item_artifact_invulnerability", 0 },
	{ "art_invisibility",	"item_artifact_invisibility",	0 },
	{ "art_tomeofpower",	"item_artifact_super_damage",	0 },
	{ "art_torch",		"SUB_Remove",			0 },
	{ "art_blastradius",	"SUB_Remove",			0 },
	{ "art_manaboost",	"SUB_Remove",			0 },
	{ "art_teleport",	"SUB_Remove",			0 },
	{ "art_summon",		"SUB_Remove",			0 },
	{ "art_glyph",		"SUB_Remove",			0 },
	{ "art_haste",		"SUB_Remove",			0 },
	{ "art_polymorph",	"SUB_Remove",			0 },
	{ "art_cubeofforce",	"SUB_Remove",			0 },
	{ "art_sword_and_crown", "SUB_Remove",			0 }
};
#define QP_NUM_PICKUPS	((int)(sizeof(qp_pickups) / sizeof(qp_pickups[0])))

/* The row for a map classname, or -1 to leave the entity to Hexen II. */
static inline int QP_PickupIndex (const char *classname)
{
	int i;
	if (classname)
		for (i = 0; i < QP_NUM_PICKUPS; i++)
			if (!strcmp (classname, qp_pickups[i].h2))
				return i;
	return -1;
}

/* Both games use the low 8 spawnflags per entity and the high ones for
 * skill and game-mode filters, which ED_LoadFromFile has applied by the
 * time this runs. Hexen II's FLOATING (1) would read as Quake's rotten
 * health or big ammo, so the low byte is rebuilt for Quake. */
static inline int QP_PickupSpawnflags (const qp_pickup_t *p, int h2flags)
{
	int low = p->spawnflags;
	if (low == QP_SF_KEEP_BIG)
		low = (h2flags & 2) ? 1 : 0;
	return (h2flags & ~255) | low;
}

#endif /* QPLAYER_ROUTE_H */
