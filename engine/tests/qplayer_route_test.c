/*
 * Gate test for engine/h2shared/qplayer_route.h: mode 2, -quakeplayer
 * (GitHub #1174), the Quake player on Hexen II maps.
 *
 * Both programs are linked into one VM and each keeps its own T_Damage.
 * Which one runs decides armor, pain, obituaries, kill counts and Hexen
 * II resistances, so the rule is pinned here: the target picks, not the
 * caller.  Also pinned: the entry-point swap, Quad surviving the hand-off
 * to Hexen II, FL_ALIVE for Hexen II's AI, the maintainer's axe-only
 * start, the pickup table, and Hexen II's crouch for the Quake player
 * (#1203), checked against Hexen II's own numbers in allplay.hc and
 * client.hc.
 *
 * Run with Hexen II's gamecode sources as arguments
 * (every .hc file under gamecode/hc/h2) to check the table against every pickup the
 * gamecode defines.
 */
#include <stdio.h>
#include <stdlib.h>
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
	r.q_spawnpoint = 2700;
	r.h2_spawnpoint = 330;
	r.q_respawn = 2710;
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

static void test_pickup_table (void)
{
	int i, j;
	const qp_pickup_t *p;

	for (i = 0; i < QP_NUM_PICKUPS; i++)
	{
		CHECK(qp_pickups[i].h2 && qp_pickups[i].quake, "row %d is incomplete", i);
		CHECK(QP_PickupIndex (qp_pickups[i].h2) == i, "%s is listed twice", qp_pickups[i].h2);
		CHECK(qp_pickups[i].spawnflags == QP_SF_KEEP_BIG ||
		      (qp_pickups[i].spawnflags >= 0 && qp_pickups[i].spawnflags < 256),
		      "%s sets filter spawnflags", qp_pickups[i].h2);
	}
	CHECK(QP_PickupIndex ("puzzle_piece") < 0, "puzzle pieces stay Hexen II's");
	CHECK(QP_PickupIndex ("monster_archer") < 0, "monsters stay Hexen II's");
	CHECK(QP_PickupIndex ("art_healthboost") < 0, "classnames match exactly, as spawn functions do");
	CHECK(QP_PickupIndex (NULL) < 0, "NULL classname is not a pickup");

	/* No Hexen II pickup hands out a Quake weapon the start lacks except
	 * by being found: the four weapon pieces are the only weapon sources. */
	for (i = 0, j = 0; i < QP_NUM_PICKUPS; i++)
		j += !strncmp (qp_pickups[i].quake, "weapon_", 7);
	CHECK(j == 4, "%d weapon rows, want the four Hexen II weapon pieces", j);

	i = QP_PickupIndex ("Ring_WaterBreathing");
	CHECK(i >= 0 && !strcmp (qp_pickups[i].quake, "item_artifact_envirosuit")
	      && QP_PickupSpawnflags (&qp_pickups[i], 1 | 512) == 512,
	      "water breathing becomes a Quake biosuit, preserving the skill filter");
	i = QP_PickupIndex ("Ring_Regeneration");
	CHECK(i >= 0 && !strcmp (qp_pickups[i].quake, "item_health") && qp_pickups[i].spawnflags == 2,
	      "ring of regeneration becomes megahealth");
	i = QP_PickupIndex ("Ring_Turning");
	CHECK(i >= 0 && !strcmp (qp_pickups[i].quake, "item_artifact_invulnerability"),
	      "ring of turning becomes pentagram");
	CHECK(QP_PickupIndex ("Ring_Flight") < 0,
	      "ring of flight stays Hexen II's and is ticked by PR_QuakePlayerRings");

	i = QP_PickupIndex ("art_manaboost");
	CHECK(i >= 0 && !strcmp (qp_pickups[i].quake, "item_cells") && qp_pickups[i].spawnflags == 1,
	      "Krater of Might becomes large cells for the Thunderbolt");
	i = QP_PickupIndex ("item_armor_helmet");
	CHECK(i >= 0 && !strcmp (qp_pickups[i].quake, "item_armor2"), "helmet is yellow armor");
	i = QP_PickupIndex ("item_armor_breastplate");
	CHECK(i >= 0 && !strcmp (qp_pickups[i].quake, "item_armorInv"), "breastplate is red armor");

	i = QP_PickupIndex ("item_mana_blue");
	CHECK(i >= 0 && !strcmp (qp_pickups[i].quake, "item_shells"), "blue mana is shells");
	p = &qp_pickups[i];
	CHECK(QP_PickupSpawnflags (p, 0) == 0, "small mana is small ammo");
	CHECK(QP_PickupSpawnflags (p, 2) == 1, "BIG mana is big ammo");
	CHECK(QP_PickupSpawnflags (p, 1) == 0, "FLOATING is not Quake's big");
	CHECK(QP_PickupSpawnflags (p, 2 | 256 | 2048) == (1 | 256 | 2048), "skill and mode filters kept");

	p = &qp_pickups[QP_PickupIndex ("item_health")];
	CHECK(QP_PickupSpawnflags (p, 1) == 0, "FLOATING health must not turn rotten");
	p = &qp_pickups[QP_PickupIndex ("art_SuperHBoost")];
	CHECK(!strcmp (p->quake, "item_health") && QP_PickupSpawnflags (p, 1 | 512) == (2 | 512),
	      "super health boost is megahealth");
	p = &qp_pickups[QP_PickupIndex ("art_torch")];
	CHECK(!strcmp (p->quake, "SUB_Remove"), "artifacts with no Quake match are removed");
}

/* Every map pickup Hexen II's gamecode defines is either in the table or
 * deliberately left to Hexen II. A new artifact or ring otherwise spawns
 * as Hexen II inventory the Quake player cannot use or expire. */
static void test_pickups_cover_gamecode (int argc, char **argv)
{
	static const char *const left_to_h2[] = {
		"item_spawner",		/* drops items at run time; converted in DropTouch */
		"Ring_Flight",		/* kept for vertical traversal; ticked by PR_QuakePlayerRings */
		"puzzle_piece", "puzzle_static_piece"
	};
	static const char *const prefixes[] = { "art_", "wp_", "item_", "puzzle_", "Ring_" };
	int a, found = 0;

	for (a = 1; a < argc; a++)
	{
		FILE *f = fopen (argv[a], "rb");
		char line[1024];

		if (!f)
		{
			CHECK(0, "cannot read %s", argv[a]);
			continue;
		}
		while (fgets (line, sizeof(line), f))
		{
			char name[128];
			const char *q = strstr (line, "QUAKED ");
			size_t k, n;
			int want = 0, known = 0;

			if (!q || sscanf (q + 7, "%127[A-Za-z0-9_]", name) != 1)
				continue;
			for (k = 0; k < sizeof(prefixes) / sizeof(prefixes[0]); k++)
				want |= !strncmp (name, prefixes[k], strlen (prefixes[k]));
			if (!want)
				continue;
			found++;
			for (n = 0; n < sizeof(left_to_h2) / sizeof(left_to_h2[0]); n++)
				known |= !strcmp (name, left_to_h2[n]);
			CHECK(known || QP_PickupIndex (name) >= 0,
			      "%s (%s) is a Hexen II pickup with no row in qp_pickups", name, argv[a]);
		}
		fclose (f);
	}
	if (argc > 1)
		CHECK(found >= QP_NUM_PICKUPS, "only %d pickups found in the gamecode", found);
}

static void test_world_rules (void)
{
	qp_routes_t r = routes ();
	qp_routes_t z;

	CHECK(QP_RouteSpawnPoint (&r, r.q_spawnpoint) == r.h2_spawnpoint,
	      "Quake's spawn point choice must be Hexen II's, which honours startspot");
	CHECK(QP_RouteSpawnPoint (&r, r.h2_spawnpoint) == r.h2_spawnpoint, "Hexen II's own call stays");
	CHECK(QP_RouteSpawnPoint (&r, 77) == 77, "unrelated call not routed");

	CHECK(QP_RespawnRestores (&r, r.q_respawn, 0, 0), "single-player death restores the level");
	CHECK(!QP_RespawnRestores (&r, r.q_respawn, 1, 0), "coop respawns in place");
	CHECK(!QP_RespawnRestores (&r, r.q_respawn, 0, 1), "deathmatch respawns in place");
	CHECK(!QP_RespawnRestores (&r, r.q_spawnpoint, 0, 0), "only respawn restores");

	memset (&z, 0, sizeof(z));
	CHECK(QP_RouteSpawnPoint (&z, 0) == 0, "zero table routes nothing");
	CHECK(!QP_RespawnRestores (&z, 0, 0, 0), "zero table never restores");
}

static void test_crouch (void)
{
	/* What SV_HullForEntity picks: hull 3 for a box no taller than 28. */
	CHECK(QP_CROUCH_HEIGHT <= 28 && QP_STAND_HEIGHT > 28, "crouch box must take hull 3, standing hull 1");
	CHECK(QP_IsCrouched (QP_CROUCH_HEIGHT), "a 28-unit box is crouched");
	CHECK(!QP_IsCrouched (QP_STAND_HEIGHT), "a 56-unit box is standing");

	/* alive, button held: down, whatever else */
	CHECK(QP_WantCrouch (0, QP_FL2_CROUCHED, 1, 1), "+crouch crouches a standing player");
	CHECK(QP_WantCrouch (1, QP_FL2_CROUCHED, 1, 1), "+crouch keeps a crouched player down");
	CHECK(QP_WantCrouch (1, QP_FL2_CROUCHED | QP_FL2_ALIVE, 1, 0), "other flags2 bits do not matter");
	/* alive, button released */
	CHECK(!QP_WantCrouch (1, 0, 1, 1), "letting go stands him up where there is room");
	CHECK(QP_WantCrouch (1, 0, 1, 0), "no room: he stays down");
	CHECK(!QP_WantCrouch (0, 0, 1, 0), "a standing player stays up");
	CHECK(!QP_WantCrouch (0, QP_FL2_ALIVE, 1, 1), "FL_ALIVE is not the crouch bit");
	/* dead: whatever box he died in */
	CHECK(QP_WantCrouch (1, 0, 0, 1), "a dead crouched player is left crouched");
	CHECK(!QP_WantCrouch (0, QP_FL2_CROUCHED, 0, 1), "a dead player does not crouch");
}

static char *read_file (const char *path)
{
	FILE *f = fopen (path, "rb");
	char *buf, *o;
	const char *i;
	long n;

	if (!f)
		return NULL;
	fseek (f, 0, SEEK_END);
	n = ftell (f);
	fseek (f, 0, SEEK_SET);
	buf = (char *) malloc (n + 1);
	if (!buf || fread (buf, 1, n, f) != (size_t)n)
	{
		fclose (f);
		free (buf);
		return NULL;
	}
	fclose (f);
	buf[n] = 0;
	/* compare without blanks: Raven spaced these by hand */
	for (i = o = buf; *i; i++)
		if (*i != ' ' && *i != '\t' && *i != '\r')
			*o++ = *i;
	*o = 0;
	return buf;
}

/* The numbers above are Hexen II's own: its crouch and standing boxes
 * (allplay.hc), its eye heights (client.hc CheckCrouch) and its crouched
 * speed (allplay.hc PlayerSpeed_Calc). */
static void test_crouch_matches_gamecode (int argc, char **argv)
{
	int a, seen = 0;
	char want[64];

	for (a = 1; a < argc; a++)
	{
		const char *base = strrchr (argv[a], '/');
		char *text;

		base = base ? base + 1 : argv[a];
		if (strcmp (base, "allplay.hc") && strcmp (base, "client.hc"))
			continue;
		text = read_file (argv[a]);
		if (!text)
		{
			CHECK(0, "cannot read %s", argv[a]);
			continue;
		}
		seen++;
		if (!strcmp (base, "allplay.hc"))
		{
			snprintf (want, sizeof(want), "setsize(self,'-16-160','161628');");
			CHECK(QP_CROUCH_HEIGHT == 28 && strstr (text, want), "allplay.hc crouch box is not 28 tall");
			snprintf (want, sizeof(want), "setsize(self,'-16-160','161656');");
			CHECK(QP_STAND_HEIGHT == 56 && strstr (text, want), "allplay.hc standing box is not 56 tall");
			CHECK(QP_CROUCH_HASTED == 0.6f && strstr (text, "self.hasted*=.6;"),
			      "allplay.hc no longer slows a crouched class to .6");
		}
		else
		{
			CHECK(strstr (text, "self.view_ofs_z=24;") && strstr (text, "self.view_ofs_z=50;") &&
			      QP_CROUCH_EYE_DROP == 50 - 24, "client.hc CheckCrouch eye heights are not 50 and 24");
		}
		free (text);
	}
	if (argc > 1)
		CHECK(seen == 2, "allplay.hc and client.hc must be among the gamecode arguments");
}

static void test_weapon_progression (void)
{
	const char *netname = NULL;
	const char *up;

	/* Hub 1: axe -> first wp_weapon2 gives Shotgun, second gives Super Shotgun. */
	up = QP_WeaponUpgrade ("weapon_supershotgun", QP_IT_AXE, 0, &netname);
	CHECK(up && !strcmp (up, "weapon_shotgun") && netname && !strcmp (netname, "Shotgun"),
	      "first wp_weapon2 upgrades to Shotgun");
	CHECK(QP_WeaponUpgrade ("weapon_supershotgun", QP_IT_AXE | QP_IT_SHOTGUN, 0, &netname) == NULL,
	      "second wp_weapon2 stays Super Shotgun");
	CHECK(QP_WeaponUpgrade ("weapon_supershotgun", QP_IT_AXE | QP_IT_SUPER_SHOTGUN, 0, &netname) == NULL,
	      "already owning SSG does not downgrade");
	CHECK(QP_WeaponUpgrade ("weapon_supershotgun", QP_IT_AXE, 1, &netname) == NULL,
	      "deathmatch keeps map weapon spawns unchanged");

	/* Hub 2: first wp_weapon3 gives Nailgun, second upgrades to Super Nailgun. */
	CHECK(QP_WeaponUpgrade ("weapon_nailgun", QP_IT_AXE | QP_IT_SHOTGUN, 0, &netname) == NULL,
	      "first wp_weapon3 stays Nailgun");
	up = QP_WeaponUpgrade ("weapon_nailgun", QP_IT_AXE | QP_IT_NAILGUN, 0, &netname);
	CHECK(up && !strcmp (up, "weapon_supernailgun") && netname && !strcmp (netname, "Super Nailgun"),
	      "second wp_weapon3 upgrades to Super Nailgun");
	CHECK(QP_WeaponUpgrade ("weapon_nailgun", QP_IT_NAILGUN | QP_IT_SUPER_NAILGUN, 0, &netname) == NULL,
	      "owning SNG stops upgrading");

	/* Hub 2-3: wp_weapon4_head/staff -> GL & RL, then Thunderbolt. */
	CHECK(QP_WeaponUpgrade ("weapon_grenadelauncher", QP_IT_AXE, 0, &netname) == NULL,
	      "first wp_weapon4_head stays Grenade Launcher");
	CHECK(QP_WeaponUpgrade ("weapon_rocketlauncher", QP_IT_GRENADE_LAUNCHER, 0, &netname) == NULL,
	      "first wp_weapon4_staff stays Rocket Launcher");
	up = QP_WeaponUpgrade ("weapon_rocketlauncher", QP_IT_ROCKET_LAUNCHER, 0, &netname);
	CHECK(up && !strcmp (up, "weapon_lightning") && netname && !strcmp (netname, "Thunderbolt"),
	      "second wp_weapon4_staff upgrades to Thunderbolt");
	up = QP_WeaponUpgrade ("weapon_grenadelauncher", QP_IT_GRENADE_LAUNCHER | QP_IT_ROCKET_LAUNCHER, 0, &netname);
	CHECK(up && !strcmp (up, "weapon_lightning") && netname && !strcmp (netname, "Thunderbolt"),
	      "extra wp_weapon4_head after GL+RL upgrades to Thunderbolt");
	CHECK(QP_WeaponUpgrade ("weapon_rocketlauncher", QP_IT_ROCKET_LAUNCHER | QP_IT_LIGHTNING, 0, &netname) == NULL,
	      "owning Thunderbolt stops upgrading");
	CHECK(QP_WeaponUpgrade (NULL, QP_IT_AXE, 0, &netname) == NULL, "NULL classname ignored");
}

static void test_ring_flight (void)
{
	int rings = QP_RING_FLIGHT, active = QP_RING_FLIGHT, low = 0;
	float flight = 100.0f, ftime = 10.0f;
	int i, saw_low = 0, expired = 0;

	CHECK(QP_FlightTick (1, &rings, &active, &low, &flight, &ftime, 9.5f) == QP_FLIGHT_NONE,
	      "before ring_flight_time, no tick");
	CHECK(QP_FlightTick (1, &rings, &active, &low, &flight, &ftime, 10.0f) == QP_FLIGHT_NONE,
	      "strict < comparison matches client.hc");
	for (i = 1; i <= 70; i++)
	{
		int ev = QP_FlightTick (1, &rings, &active, &low, &flight, &ftime, 10.0f + 1.01f * (float)i);
		if (ev == QP_FLIGHT_LOW)
			saw_low++;
		if (ev == QP_FLIGHT_EXPIRED)
		{
			expired = i;
			break;
		}
	}
	CHECK(saw_low == 1, "low warning fires once (got %d)", saw_low);
	CHECK(expired == 60, "flight expires after 60 ticks (got %d)", expired);
	CHECK(rings == 0 && active == 0 && low == 0 && flight == 0.0f && ftime == 0.0f,
	      "expiry clears all flight fields");

	/* Death clears flight immediately. */
	rings = active = QP_RING_FLIGHT;
	flight = 80.0f;
	ftime = 50.0f;
	CHECK(QP_FlightTick (0, &rings, &active, &low, &flight, &ftime, 10.0f) == QP_FLIGHT_EXPIRED,
	      "dead player loses flight immediately");
	CHECK(rings == 0 && active == 0 && flight == 0.0f, "death clears flight state");

	/* Hub reentry clear helper. */
	rings = active = low = QP_RING_FLIGHT | 8;
	flight = 50.0f;
	ftime = 25.0f;
	QP_FlightClear (&rings, &active, &low, &flight, &ftime);
	CHECK(rings == 8 && active == 8 && low == 8 && flight == 0.0f && ftime == 0.0f,
	      "QP_FlightClear clears only RING_FLIGHT");
}

static void test_drop_helpers (void)
{
	float cur = 90.0f, at = 0.3f, av = 100.0f;
	int items = QP_IT_AXE | QP_IT_ARMOR1;

	CHECK(QP_DropArtifactKind ("models/a_hboost.mdl") == QP_DROP_HEALTH, "health flask");
	CHECK(QP_DropArtifactKind ("models/a_shbost.mdl") == QP_DROP_MEGAHEALTH, "mystic urn");
	CHECK(QP_DropArtifactKind ("models/a_mboost.mdl") == QP_DROP_CELLS, "krater -> cells");
	CHECK(QP_DropArtifactKind ("models/a_tome.mdl") == QP_DROP_QUAD, "tome -> quad");
	CHECK(QP_DropArtifactKind ("models/a_invinc.mdl") == QP_DROP_INVULN, "defender -> pent");
	CHECK(QP_DropArtifactKind ("models/a_invis.mdl") == QP_DROP_INVIS, "invis -> ring");
	CHECK(QP_DropArtifactKind ("models/ringft.mdl") == QP_DROP_FLIGHT, "flight ring");
	CHECK(QP_DropArtifactKind ("models/a_blast.mdl") == QP_DROP_REMOVE, "unmapped artifact discarded");
	CHECK(QP_DropArtifactKind (NULL) == QP_DROP_REMOVE, "NULL model discarded");

	CHECK(QP_AddAmmo (&cur, 20.0f, QP_MAX_SHELLS) == 1 && cur == 100.0f, "ammo clamps at cap");
	CHECK(QP_AddAmmo (&cur, 20.0f, QP_MAX_SHELLS) == 0, "ammo at cap refused");

	CHECK(QP_ApplyArmor (&at, &av, &items, 0.3f, 100.0f, QP_IT_ARMOR1) == 0, "equal armor refused");
	CHECK(QP_ApplyArmor (&at, &av, &items, 0.6f, 150.0f, QP_IT_ARMOR2) == 1 &&
	      (items & (QP_IT_ARMOR1 | QP_IT_ARMOR2 | QP_IT_ARMOR3)) == QP_IT_ARMOR2,
	      "yellow replaces green");
	CHECK(QP_ApplyArmor (&at, &av, &items, 0.8f, 200.0f, QP_IT_ARMOR3) == 1 &&
	      (items & (QP_IT_ARMOR1 | QP_IT_ARMOR2 | QP_IT_ARMOR3)) == QP_IT_ARMOR3,
	      "red replaces yellow");
}

static void test_flight_matches_gamecode (int argc, char **argv)
{
	int a, seen = 0;

	for (a = 1; a < argc; a++)
	{
		const char *base = strrchr (argv[a], '/');
		char *text;

		base = base ? base + 1 : argv[a];
		if (strcmp (base, "constant.hc"))
			continue;
		text = read_file (argv[a]);
		if (!text)
		{
			CHECK(0, "cannot read %s", argv[a]);
			continue;
		}
		seen++;
		CHECK(QP_RING_FLIGHT == 1 && strstr (text, "floatRING_FLIGHT=1;"),
		      "constant.hc RING_FLIGHT is not 1");
		CHECK(QP_RING_FLIGHT_MAX == 60.0f && strstr (text, "floatRING_FLIGHT_MAX=60;"),
		      "constant.hc RING_FLIGHT_MAX is not 60");
		free (text);
	}
	if (argc > 1)
		CHECK(seen == 1, "constant.hc must be among the gamecode arguments");
}

int main (int argc, char **argv)
{
	test_monster_names ();
	test_damage_routing ();
	test_unresolved_routes ();
	test_entry_routing ();
	test_quad ();
	test_alive ();
	test_start_loadout ();
	test_world_rules ();
	test_pickup_table ();
	test_pickups_cover_gamecode (argc, argv);
	test_crouch ();
	test_crouch_matches_gamecode (argc, argv);
	test_weapon_progression ();
	test_ring_flight ();
	test_drop_helpers ();
	test_flight_matches_gamecode (argc, argv);
	if (failures)
	{
		fprintf (stderr, "qplayer_route: %d failure(s)\n", failures);
		return 1;
	}
	printf ("qplayer_route: all checks passed\n");
	return 0;
}
