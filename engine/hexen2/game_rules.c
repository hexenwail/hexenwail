/* Game data is mounted and unmounted at runtime. Never cache these decisions. */
#include "quakedef.h"
#include "game_rules.h"

/* Player palette: fourteen 256-byte tables per translation group.
 * Paladin, Assassin and Demoness share the third group. */
const int color_offsets[MAX_PLAYER_CLASS] =
{
	2 * 14 * 256, 0, 14 * 256, 2 * 14 * 256, 2 * 14 * 256
};

/* Indexed by H2 class ID minus one. HW's sixth class is server-specific;
 * it has no H2 portrait or armor row. */
const game_class_t game_classes[MAX_PLAYER_CLASS] =
{
	{ "Paladin", "PALADIN", "models/paladin.mdl",
	  { "APPRENTICE", "SQUIRE", "ADEPT", "LORD" }, 8, 6, 2, 4 },
	{ "Crusader", "CRUSADER", "models/crusader.mdl",
	  { "GALLANT", "HOLY AVENGER", "DIVINE HERO", "LEGEND" }, 4, 8, 6, 2 },
	{ "Necromancer", "NECROMANCER", "models/necro.mdl",
	  { "SORCERER", "DARK SERVANT", "WARLOCK", "LICH KING" }, 2, 4, 8, 6 },
	{ "Assassin", "ASSASSIN", "models/assassin.mdl",
	  { "ROGUE", "CUTTHROAT", "EXECUTIONER", "WIDOW MAKER" }, 6, 2, 4, 8 },
	{ "Demoness", "DEMONESS", "models/succubus.mdl",
	  { "LARVA", "SPAWN", "FIEND", "SHE BITCH" }, 6, 2, 4, 8 }
};

qboolean Game_HasPortals (void)
{
	return (gameflags & GAME_PORTALS) != 0;
}

/* Only a mod layered on Portals has two start actions (with/without intro). */
qboolean Game_PortalsMod (void)
{
	return Game_HasPortals () && q_strcasecmp (fs_gamedir_nopath, "portals") &&
		q_strcasecmp (fs_gamedir_nopath, "data1");
}

const char *Game_StartMap (qboolean intro, const char *override_map,
			   const char *quake_map, const char *mod_map)
{
	if (override_map)
		return override_map;
	if (!intro && quake_map)
		return quake_map;
	if (*mod_map)
		return mod_map;
	return intro ? "keep1" : "demo1";
}

int Game_ClassLimit (qboolean allow_portals)
{
	return allow_portals && Game_HasPortals () ? MAX_PLAYER_CLASS :
		MAX_PLAYER_CLASS - PORTALS_EXTRA_CLASSES;
}

qboolean Game_ClassAvailable (int id)
{
	if (gameflags & GAME_OLD_DEMO)
		return id == CLASS_PALADIN || id == CLASS_ASSASSIN;
	return id >= 1 && id <= Game_ClassLimit (true);
}

/* Setup defaults to the last class, unlike the HUD's Paladin fallback. */
int Game_SetupClass (int id)
{
	if (Game_ClassAvailable (id))
		return id;
	return (gameflags & GAME_OLD_DEMO) ? CLASS_PALADIN : Game_ClassLimit (true);
}

int Game_NextClass (int id, int direction, int limit)
{
	if (gameflags & GAME_OLD_DEMO)
		return id == CLASS_PALADIN ? CLASS_ASSASSIN : CLASS_PALADIN;
	if (direction < 0)
		return id <= 1 || id > limit ? limit : id - 1;
	return id < 1 || id >= limit ? 1 : id + 1;
}
