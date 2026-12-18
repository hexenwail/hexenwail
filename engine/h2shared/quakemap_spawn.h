/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What a Quake map's entities become under Hexen II gamecode.
 *
 * -quakemaps mounts a Quake PAK's maps/*.bsp.  With Hexen II's own gamecode
 * (no -quakecross, no -quakeprogs) that is "mode 3" (GitHub #1175): the four
 * Hexen II classes against Hexen II's monsters on Quake's geometry.  Quake's
 * classnames mean nothing to that gamecode, so ED_TranslateQuakeSpawn in
 * pr_edict.c renames each entity by these tables before its spawn function
 * is looked up.  -quakecross (mode 1, #998) runs Quake's own monsters, so it
 * uses only qm_items: its player is a Hexen II class too.
 *
 * Editing: one row per Quake class.  The first row whose classname matches
 * and whose `when` bits are all set in the Quake spawnflags is used, so put
 * the conditional rows first.  h2[] lists Hexen II spawn functions in order
 * of preference; the first one the running gamecode defines wins, so a row
 * can name a mission-pack monster with a base-game fallback.  QM_REMOVE in
 * h2[] removes the entity, without a "No spawn function" line, when no
 * name before it is defined.  A row with no defined name and no QM_REMOVE
 * keeps the Quake classname, so the miss is reported.
 * tools/test_quakemap_tables.py checks every name here against the h2 and
 * portals gamecode, and that every Quake monster and pickup has a row.
 *
 * Quake spawnflags 256..2048 (not in easy/normal/hard/deathmatch) are moved
 * to Hexen II's bits before this table is consulted.  `keep` says which of
 * Quake's bits 1..128 survive; `add` sets Hexen II bits.
 */

#ifndef QUAKEMAP_SPAWN_H
#define QUAKEMAP_SPAWN_H

enum
{
	QM_KEEP_AT = 0,	/* the origin means the same thing in both games */
	QM_FEET,	/* Quake's origin is 24 units above the feet, Hexen II's at them */
	QM_CORNER	/* Quake's origin is the low corner of a 32x32 box */
};

typedef struct
{
	const char	*quake;		/* Quake classname */
	int		when;		/* Quake spawnflags this row needs */
	const char	*h2[3];		/* Hexen II spawn functions, first defined wins */
	int		keep;		/* Quake spawnflags 1..128 carried over */
	int		add;		/* Hexen II spawnflags set */
	int		place;		/* QM_* */
	const char	*puzzle;	/* puzzle_id, for puzzle_piece rows */
	const char	*netname;	/* pickup name, for puzzle_piece rows */
} qm_spawn_t;

#define QM_REMOVE	""	/* in h2[]: drop the entity */

/* Monsters, matched by role and toughness rather than by name.  Quake's
 * monster spawnflag 1 is AMBUSH, which is bit 1 in Hexen II as well.
 * Hexen II's world collision on a Quake BSP is the player hull for every
 * size (sv_model.c), so a larger Hexen II monster still fits any spot a
 * Quake one did; it only looks bigger. */
static const qm_spawn_t qm_monsters[] =
{
	/* Grunt: weak hitscan soldier -> Hexen II's weak ranged soldier */
	{ "monster_army",	0, { "monster_archer" },		1, 0, QM_FEET },
	/* Rottweiler: fast weak biter */
	{ "monster_dog",	0, { "monster_spider_red_small" },	1, 0, QM_FEET },
	/* Knight: foot soldier, melee only */
	{ "monster_knight",	0, { "monster_scorpion_yellow" },	1, 0, QM_FEET },
	/* Death Knight: melee elite */
	{ "monster_hell_knight", 0, { "monster_werejaguar" },		1, 0, QM_FEET },
	/* Ogre: slow, lobs from range -> heavy ranged soldier */
	{ "monster_ogre",	0, { "monster_archer_lord" },		1, 0, QM_FEET },
	{ "monster_ogre_marksman", 0, { "monster_archer_lord" },	1, 0, QM_FEET },
	/* Scrag: common flying spitter.  HOVER, or the imp perches on the
	 * ground first; Quake's scrags wait in the air. */
	{ "monster_wizard",	0, { "monster_imp_fire" },		0, 2, QM_FEET },
	/* Fiend: leaping melee killer */
	{ "monster_demon1",	0, { "monster_werepanther" },		1, 0, QM_FEET },
	/* Shambler: big, tough, ranged and melee */
	{ "monster_shambler",	0, { "monster_golem_iron" },		1, 0, QM_FEET },
	/* Crucified zombie: scenery that never fights.  Hexen II has none. */
	{ "monster_zombie",	1, { QM_REMOVE } },
	/* Zombie: slow undead that throws from range and is hard to put down */
	{ "monster_zombie",	0, { "monster_mummy" },			0, 0, QM_FEET },
	/* Enforcer: armoured ranged soldier */
	{ "monster_enforcer",	0, { "monster_skull_wizard" },		1, 0, QM_FEET },
	/* Vore: heavy caster */
	{ "monster_shalrath",	0, { "monster_skull_wizard_lord" },	1, 0, QM_FEET },
	/* Spawn: small jumper */
	{ "monster_tarbaby",	0, { "monster_spider_yellow_large" },	1, 0, QM_FEET },
	/* Rotfish: water biter.  Both games put a swimmer's origin mid-body. */
	{ "monster_fish",	0, { "monster_hydra" },			0, 0, QM_KEEP_AT },
	/* Chthon: a boss that rises from the lava when its targetname fires
	 * and dies to the event_lightning electrodes.  The fallen angel lord
	 * flies, so the pit does not hold it, and keeps its targetname when
	 * used, so event_lightning (a trap_lightning aimed at it below) still
	 * finds it.  Its origin is 41 above its feet: Quake's spot, unmoved,
	 * leaves it just under the lava as Chthon is.  Not the imp lord: that
	 * one is the Summon Imp artifact's, and unsummoned it dies at once. */
	{ "monster_boss",	0, { "monster_fallen_angel_lord" },	0, 0, QM_KEEP_AT },
	/* Shub-Niggurath (registered end.bsp, untested): a stand-in boss.
	 * Quake kills it by telefrag; this one has to be fought. */
	{ "monster_oldone",	0, { "monster_golem_bronze" },		0, 0, QM_FEET },
	{ NULL }
};

/* Pickups.  Shared with -quakecross.  Each class gets its own weapons from
 * the wp_ pickups; ammunition becomes mana, armor the class armor pieces,
 * powerups artifacts, keys and sigils puzzle pieces. */
static const qm_spawn_t qm_items[] =
{
	{ "weapon_supershotgun",	0, { "wp_weapon2" },		0, 0, QM_KEEP_AT },
	{ "weapon_nailgun",		0, { "wp_weapon3" },		0, 0, QM_KEEP_AT },
	{ "weapon_supernailgun",	0, { "wp_weapon3" },		0, 0, QM_KEEP_AT },
	{ "weapon_grenadelauncher",	0, { "wp_weapon4_head" },	0, 0, QM_KEEP_AT },
	{ "weapon_rocketlauncher",	0, { "wp_weapon4_staff" },	0, 0, QM_KEEP_AT },
	{ "weapon_lightning",		0, { "wp_weapon4_staff" },	0, 0, QM_KEEP_AT },
	/* Quake's big box (1) is Hexen II's BIG mana (2). */
	{ "item_shells",	1, { "item_mana_blue" },	0, 2, QM_CORNER },
	{ "item_shells",	0, { "item_mana_blue" },	0, 0, QM_CORNER },
	{ "item_spikes",	1, { "item_mana_green" },	0, 2, QM_CORNER },
	{ "item_spikes",	0, { "item_mana_green" },	0, 0, QM_CORNER },
	{ "item_rockets",	1, { "item_mana_both" },	0, 2, QM_CORNER },
	{ "item_rockets",	0, { "item_mana_both" },	0, 0, QM_CORNER },
	{ "item_cells",		1, { "item_mana_both" },	0, 2, QM_CORNER },
	{ "item_cells",		0, { "item_mana_both" },	0, 0, QM_CORNER },
	/* Megahealth (2) is the Mystic Urn; rotten (1) and normal boxes heal. */
	{ "item_health",	2, { "art_SuperHBoost" },	0, 0, QM_CORNER },
	{ "item_health",	0, { "item_health" },		0, 0, QM_CORNER },
	{ "item_armor1",	0, { "item_armor_amulet" },	0, 0, QM_KEEP_AT },
	{ "item_armor2",	0, { "item_armor_breastplate" }, 0, 0, QM_KEEP_AT },
	{ "item_armorInv",	0, { "item_armor_helmet" },	0, 0, QM_KEEP_AT },
	{ "item_artifact_super_damage",	   0, { "art_tomeofpower" },	  0, 0, QM_KEEP_AT },
	{ "item_artifact_invulnerability", 0, { "art_invincibility" },	  0, 0, QM_KEEP_AT },
	{ "item_artifact_invisibility",	   0, { "art_invisibility" },	  0, 0, QM_KEEP_AT },
	{ "item_artifact_envirosuit",	   0, { "Ring_WaterBreathing" },  0, 0, QM_KEEP_AT },
	/* Keys open the doors whose Quake spawnflags ask for them
	 * (ED_CrossDoor), and the door takes the key. */
	{ "item_key1",	0, { "puzzle_piece" }, 0, 0, QM_KEEP_AT, "cskey", "Silver Key" },
	{ "item_key2",	0, { "puzzle_piece" }, 0, 0, QM_KEEP_AT, "trkey", "Gold Key" },
	/* One rune per episode, by spawnflag.  Its target still fires on
	 * pickup (E1M7's wakes the boss).  No serverflags: the start map's
	 * gates read none in a fresh Hexen II game. */
	{ "item_sigil",	1, { "puzzle_piece" }, 0, 0, QM_KEEP_AT, "earth", "Rune of Earth Magic" },
	{ "item_sigil",	2, { "puzzle_piece" }, 0, 0, QM_KEEP_AT, "r8",	  "Rune of Black Magic" },
	{ "item_sigil",	4, { "puzzle_piece" }, 0, 0, QM_KEEP_AT, "fire",  "Rune of Hell Magic" },
	{ "item_sigil",	8, { "puzzle_piece" }, 0, 0, QM_KEEP_AT, "r6",	  "Rune of Elder Magic" },
	{ "item_sigil",	0, { "puzzle_piece" }, 0, 0, QM_KEEP_AT, "earth", "Rune of Earth Magic" },
	{ NULL }
};

/* Level furniture Hexen II names differently or lacks.  Classes both games
 * share (func_door, trigger_once, light, path_corner, ...) need no row. */
static const qm_spawn_t qm_world[] =
{
	/* Hexen II's trigger_secret spawn function is commented out, but
	 * multi_trigger still counts and announces one; ED_CrossSecret. */
	{ "trigger_secret",	0, { "trigger_multiple" },	1, 0, QM_KEEP_AT },
	/* Rewritten by ED_QuakeOnlyRegistered: a trigger_once that opens the
	 * episode when the PAK has its maps, else one that says so. */
	{ "trigger_onlyregistered", 0, { "trigger_once" },	0, 0, QM_KEEP_AT },
	/* The start map's skill halls.  The mission pack's version reads the
	 * skill from "noise"; base-game gamecode has none, and the skill
	 * stays what the game was started with. */
	{ "trigger_setskill",	0, { "trigger_setskill", QM_REMOVE },	0, 0, QM_KEEP_AT },
	/* Walls that close a finished episode.  A fresh game has none. */
	{ "func_episodegate",	0, { QM_REMOVE } },
	/* Stays shut until all four runes, which this mode cannot collect. */
	{ "func_bossgate",	0, { "func_wall" },		0, 0, QM_KEEP_AT },
	/* Chthon's electrodes: aimed at the boss stand-in after load. */
	{ "event_lightning",	0, { "trap_lightning" },	0, 0, QM_KEEP_AT },
	{ "misc_explobox",	0, { "obj_barrel_exploding" },	0, 0, QM_CORNER },
	{ "misc_explobox2",	0, { "obj_barrel_exploding" },	0, 0, QM_CORNER },
	{ "light_fluoro",	0, { "light" },			1, 0, QM_KEEP_AT },
	{ "light_fluorospark",	0, { "light" },			1, 0, QM_KEEP_AT },
	{ "light_flame_small_white", 0, { "light_flame_small_yellow" }, 1, 0, QM_KEEP_AT },
	/* Hexen II's air_bubbles is commented out. */
	{ "air_bubbles",	0, { QM_REMOVE } },
	/* Quake's ambient loops, as Hexen II's nearest sound_ambient
	 * (qm_ambient below holds the soundtype). */
	{ "ambient_drip",	0, { "sound_ambient" },		0, 0, QM_KEEP_AT },
	{ "ambient_swamp1",	0, { "sound_ambient" },		0, 0, QM_KEEP_AT },
	{ "ambient_swamp2",	0, { "sound_ambient" },		0, 0, QM_KEEP_AT },
	{ "ambient_drone",	0, { "sound_ambient" },		0, 0, QM_KEEP_AT },
	{ "ambient_comp_hum",	0, { "sound_ambient" },		0, 0, QM_KEEP_AT },
	{ "ambient_suck_wind",	0, { "sound_ambient" },		0, 0, QM_KEEP_AT },
	{ "ambient_thunder",	0, { "sound_ambient" },		0, 0, QM_KEEP_AT },
	/* No Hexen II sound is close to a fluorescent buzz. */
	{ "ambient_light_buzz",	0, { QM_REMOVE } },
	{ "ambient_flouro_buzz", 0, { QM_REMOVE } },
	{ NULL }
};

/* sound_ambient soundtype for each Quake ambient (gamecode sound.hc):
 * 3 dripping water, 4 wind, 5 night sounds, 10 water gurgle, 11 metal. */
static const struct { const char *quake; int soundtype; } qm_ambient[] =
{
	{ "ambient_drip",	3 },
	{ "ambient_swamp1",	5 },
	{ "ambient_swamp2",	10 },
	{ "ambient_drone",	4 },
	{ "ambient_comp_hum",	11 },
	{ "ambient_suck_wind",	4 },
	{ "ambient_thunder",	4 },
	{ NULL }
};

/* Quake movers and triggers pick their sounds with "sounds", Hexen II's
 * with "soundtype".  soundtype[n] is what Quake's sounds n becomes; -1
 * leaves Hexen II's default.  A Quake 0 that its spawn function treats as
 * another value is mapped as that value.  The Hexen II values are listed
 * in each spawn function's QUAKED comment.  -quakecross plays Quake's own
 * files instead (ED_CrossSounds). */
#define QM_SOUNDS	5
static const struct { const char *classname; int soundtype[QM_SOUNDS]; } qm_sounds[] =
{
	/* Quake: silent, stone, base hydraulic, stone chain, screechy metal.
	 * Hexen II: 0 silent, 2 stone sliding, 6 drawbridge, 8 metal sliding. */
	{ "func_door",		{ 0, 2, 8, 6, 8 } },
	/* Quake: (0 is 3), medieval, metal, base.  Hexen II as above. */
	{ "func_door_secret",	{ 8, 2, 8, 8, -1 } },
	/* Steam metal, wooden clunk, metallic click, in-out: the same list. */
	{ "func_button",	{ 0, 1, 2, 3, -1 } },
	/* Quake: (0 is 2), base, chain.  Hexen II: 1 pulley, 2 chain. */
	{ "func_plat",		{ 2, 1, 2, -1, -1 } },
	/* Silent, ratchet metal: the same list. */
	{ "func_train",		{ 0, 1, -1, -1, -1 } },
	/* Silent, secret, beep, large switch: the same list. */
	{ "trigger_multiple",	{ 0, 1, 2, 3, -1 } },
	{ "trigger_once",	{ 0, 1, 2, 3, -1 } },
	/* Quake: (0 is 1), secret, beep. */
	{ "trigger_secret",	{ 1, 1, 2, -1, -1 } },
	{ NULL }
};

/* Quake's movers under Hexen II's spawn functions (GitHub #1193), in both
 * crossover modes: what each of Quake's spawnflags 1..128 becomes.  A
 * class listed here gets exactly these bits; a Quake bit with no row means
 * nothing to Quake and is dropped, so it cannot switch on a Hexen II
 * feature the map never asked for.  quake 0 is a Hexen II bit every Quake
 * mover of the class gets.  Values are Quake's doors.qc / plats.qc and
 * Hexen II's doors.hc / plats.hc / buttons.hc constants;
 * tools/test_quake_movers.py checks them by name against both. */
static const struct { const char *classname; int quake, h2; } qm_mover_flags[] =
{
	{ "func_door",		1,	1 },	/* START_OPEN -> DOOR_START_OPEN */
	{ "func_door",		4,	4 },	/* DONT_LINK -> DOOR_DONT_LINK */
	/* Hexen II's door glides to a stop (door_slide) unless NORMAL, and
	 * overshoots by twice the gap a tick at Quake's fast door speeds;
	 * Quake's doors move at one speed (SUB_CalcMove), as NORMAL does. */
	{ "func_door",		0,	32 },	/* -> DOOR_NORMAL */
	{ "func_door",		8,	64 },	/* GOLD_KEY -> DOOR_REMOVE_PP; the piece is the gold key */
	{ "func_door",		16,	64 },	/* SILVER_KEY -> DOOR_REMOVE_PP; the piece is the silver key */
	{ "func_door",		32,	8 },	/* TOGGLE -> DOOR_TOGGLE */
	{ "func_door_secret",	1,	1 },	/* OPEN_ONCE -> SECRET_OPEN_ONCE */
	{ "func_door_secret",	2,	2 },	/* 1ST_LEFT -> SECRET_1ST_LEFT */
	{ "func_door_secret",	4,	4 },	/* 1ST_DOWN -> SECRET_1ST_DOWN */
	{ "func_door_secret",	8,	8 },	/* NO_SHOOT -> SECRET_NO_SHOOT */
	{ "func_door_secret",	16,	16 },	/* ALWAYS_SHOOT -> SECRET_YES_SHOOT */
	{ "func_plat",		1,	1 },	/* LOW_TRIGGER -> PLAT_LOW_TRIGGER */
	{ "func_button",	0,	0 },	/* Quake has none; 1 deactivates in Hexen II */
	{ "func_train",		0,	0 },	/* Quake has none; Hexen II's glow, wait, return */
	{ NULL }
};

/* Quake's func_button with health has no touch: it is shot, never pressed.
 * Hexen II's button keeps its touch unless FIREONLY (buttons.hc). */
#define QM_BUTTON_FIREONLY	2

#endif	/* QUAKEMAP_SPAWN_H */
