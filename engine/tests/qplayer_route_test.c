/*
 * Gate test for engine/h2shared/qplayer_route.h: mode 2, -quakeplayer
 * (GitHub #1174), the Quake player on Hexen II maps.
 *
 * Both programs are linked into one VM and each keeps its own T_Damage.
 * Which one runs decides armor, pain, obituaries, kill counts and Hexen
 * II resistances, so the rule is pinned here: the target picks, not the
 * caller.  Also pinned: the entry-point swap, Quad surviving the hand-off
 * to Hexen II, FL_ALIVE for Hexen II's AI, and the maintainer's axe-only
 * start.
 */
#include <stdio.h>
#include <string.h>

#include "qplayer_route.h"

static int	failures;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) \
		{ \
			fprintf(stderr, "qplayer_route: " __VA_ARGS__); \
			fputc('\n', stderr); \
			failures++; \
		} \
	} while (0)

/* Hexen II functions low, Quake's appended after them, as in pr_cross.h. */
static qp_routes_t routes (void)
{
	qp_routes_t r;
	int i;

	memset (&r, 0, sizeof(r));
	r.h2_damage = 120;
	r.q_damage = 2400;
	for (i = 0; i < QP_NUM_ENTRIES; i++)
	{
		r.h2_entry[i] = 300 + i;
		r.q_entry[i] = 2600 + i;
	}
	r.h2_reenter = 310;
	return r;
}

static void test_damage_routing (void)
{
	const qp_routes_t r = routes ();

	/* Hexen II monster hits the Quake player: Quake armor and pain. */
	CHECK(QP_RouteDamage (&r, r.h2_damage, 1) == r.q_damage, "H2 attack on the player must run Quake's T_Damage");
	/* Quake weapon hits a Hexen II monster: H2 resistances, kill count. */
	CHECK(QP_RouteDamage (&r, r.q_damage, 0) == r.h2_damage, "Quake weapon on a monster must run Hexen II's T_Damage");
	/* Each game's own case is left alone. */
	CHECK(QP_RouteDamage (&r, r.q_damage, 1) == r.q_damage, "Quake self-damage (rocket splash, drowning) stays Quake's");
	CHECK(QP_RouteDamage (&r, r.h2_damage, 0) == r.h2_damage, "H2 damage to H2 entities stays H2's");
	/* Every other call passes through untouched. */
	CHECK(QP_RouteDamage (&r, 121, 1) == 121, "unrelated call must not be routed");
	CHECK(QP_RouteDamage (&r, 0, 1) == 0, "the null function must not be routed");
}

static void test_unresolved_routes (void)
{
	qp_routes_t r;

	/* An unlinked table (zeroes) routes nothing, even function 0. */
	memset (&r, 0, sizeof(r));
	CHECK(QP_RouteDamage (&r, 0, 1) == 0, "zero table must not route the null function");
	CHECK(QP_RouteEntry (&r, 0) == 0, "zero table must not route entry 0");
	CHECK(QP_RouteEntry (&r, 55) == 55, "zero table must pass entries through");
}

static void test_entry_routing (void)
{
	const qp_routes_t r = routes ();
	int i;

	for (i = 0; i < QP_NUM_ENTRIES; i++)
		CHECK(QP_RouteEntry (&r, r.h2_entry[i]) == r.q_entry[i], "entry %d must run Quake's function", i);
	CHECK(QP_RouteEntry (&r, 42) == 42, "a think or touch function is not an entry point");
	/* ClientReEnter has its own path (SetChangeParms first). */
	CHECK(QP_RouteEntry (&r, r.h2_reenter) == r.h2_reenter, "ClientReEnter is not a plain swap");
	CHECK(QP_RouteEntry (&r, r.q_entry[0]) == r.q_entry[0], "Quake's own functions are never re-routed");
}

static void test_quad (void)
{
	CHECK(QP_QuadDamage (20, 10.5f, 10.0f) == 80, "Quad active must quadruple");
	CHECK(QP_QuadDamage (20, 10.0f, 10.0f) == 20, "Quad expiring this instant is off, as in Quake (>)");
	CHECK(QP_QuadDamage (20, 0, 10.0f) == 20, "no Quad, no change");
}

static void test_alive (void)
{
	CHECK(QP_AliveFlags2 (0, 100, 0) == QP_FL2_ALIVE, "living player is FL_ALIVE");
	CHECK(QP_AliveFlags2 (QP_FL2_ALIVE | 1, 0, 0) == 1, "zero health clears only FL_ALIVE");
	CHECK(QP_AliveFlags2 (QP_FL2_ALIVE, 50, 1) == 0, "dying (deadflag) clears FL_ALIVE");
	CHECK(QP_AliveFlags2 (16, -5, 2) == 16, "dead player keeps other flags2 bits");
}

static void test_start_loadout (void)
{
	/* Hexen II's numeric parameter block: parm1, parm2, parm4..parm16.
	 * Filled the way Quake's SetNewParms leaves it, through the alias. */
	float parm[16];
	int i;

	for (i = 0; i < 16; i++)
		parm[i] = -1;
	parm[QP_ParmSlot (0)] = 4096 | 1;	/* IT_AXE | IT_SHOTGUN */
	parm[QP_ParmSlot (1)] = 100;		/* health */
	parm[QP_ParmSlot (3)] = 25;		/* shells */
	parm[QP_ParmSlot (7)] = 1;		/* IT_SHOTGUN */
	parm[QP_ParmSlot (8)] = 0;		/* armortype */

	QP_StartLoadout (parm);

	CHECK(parm[QP_ParmSlot (QP_PARM_ITEMS)] == QP_IT_AXE, "start with the axe only");
	CHECK(parm[QP_ParmSlot (QP_PARM_WEAPON)] == QP_IT_AXE, "axe is the current weapon");
	CHECK(parm[QP_ParmSlot (QP_PARM_SHELLS)] == 0, "no shells");
	CHECK(parm[QP_ParmSlot (QP_PARM_NAILS)] == 0, "no nails");
	CHECK(parm[QP_ParmSlot (QP_PARM_ROCKETS)] == 0, "no rockets");
	CHECK(parm[QP_ParmSlot (QP_PARM_CELLS)] == 0, "no cells");
	CHECK(parm[QP_ParmSlot (QP_PARM_HEALTH)] == 100, "health stays Quake's");
	CHECK(parm[QP_ParmSlot (8)] == 0, "armortype stays Quake's");
	for (i = QP_ParmSlot (9); i < 16; i++)
		CHECK(parm[i] == -1, "slot %d outside Quake's parameters must not be written", i);

	/* The alias skips H2's string parm3 (slot of Quake parm3 is none). */
	CHECK(QP_ParmSlot (0) == 0 && QP_ParmSlot (1) == 1, "parm1, parm2 keep their slots");
	CHECK(QP_ParmSlot (3) == 2 && QP_ParmSlot (7) == 6, "parm4 and up shift down by one");
}

static void test_monster_names (void)
{
	CHECK(!strcmp (QP_MonsterName ("monster_archer"), "an archer"), "archer");
	CHECK(!strcmp (QP_MonsterName ("monster_archer_lord"), "an archer"), "archer lord shares the archer's name");
	CHECK(!strcmp (QP_MonsterName ("monster_imp_ice"), "an imp"), "ice imp");
	CHECK(!strcmp (QP_MonsterName ("monster_spider_yellow_small"), "a spider"), "spider");
	CHECK(!strcmp (QP_MonsterName ("monster_ratnest"), "rats"), "ratnest before rat");
	CHECK(!strcmp (QP_MonsterName ("monster_rat"), "a rat"), "rat");
	CHECK(!strcmp (QP_MonsterName ("monster_werejaguar"), "a were-beast"), "were-jaguar");
	CHECK(!strcmp (QP_MonsterName ("monster_unknown"), "a monster"), "unknown monster falls back");
	CHECK(!strcmp (QP_MonsterName (NULL), "a monster"), "NULL classname falls back");
}

int main (void)
{
	test_monster_names ();
	test_damage_routing ();
	test_unresolved_routes ();
	test_entry_routing ();
	test_quad ();
	test_alive ();
	test_start_loadout ();
	if (failures)
	{
		fprintf (stderr, "qplayer_route: %d failure(s)\n", failures);
		return 1;
	}
	printf ("qplayer_route: all checks passed\n");
	return 0;
}
