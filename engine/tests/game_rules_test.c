/* Class selection crosses the one-based cvar / zero-based menu boundary. */
#include <ctype.h>
#include "quakedef.h"
#include "game_rules.h"

unsigned int gameflags;
char fs_gamedir_nopath[MAX_QPATH];

int q_strcasecmp (const char *a, const char *b)
{
	while (*a && tolower ((byte)*a) == tolower ((byte)*b)) { a++; b++; }
	return tolower ((byte)*a) - tolower ((byte)*b);
}

#define CHECK(expr) do { if (!(expr)) { \
	fprintf (stderr, "game_rules:%d: %s\n", __LINE__, #expr); exit (1); \
} } while (0)

static void Cycle (int limit, int count)
{
	int i, id = CLASS_PALADIN;
	for (i = 0; i < count; i++)
	{
		int next = Game_NextClass (id, 1, limit);
		CHECK (Game_ClassAvailable (next));
		CHECK (Game_NextClass (next, -1, limit) == id);
		CHECK ((next == CLASS_PALADIN) == (i == count - 1));
		id = next;
	}
}

int main (void)
{
	gameflags = GAME_OLD_DEMO;
	CHECK (Game_SetupClass (CLASS_CRUSADER) == CLASS_PALADIN);
	CHECK (Game_NextClass (CLASS_PALADIN, 1, Game_ClassLimit (true)) == CLASS_ASSASSIN);
	CHECK (!Game_ClassAvailable (CLASS_NECROMANCER));
	Cycle (Game_ClassLimit (true), 2);

	gameflags = GAME_REGISTERED;
	strcpy (fs_gamedir_nopath, "data1");
	CHECK (!Game_ClassAvailable (0) && !Game_ClassAvailable (6));
	CHECK (Game_SetupClass (0) == CLASS_ASSASSIN);
	CHECK (Game_SetupClass (CLASS_DEMON) == CLASS_ASSASSIN);
	Cycle (Game_ClassLimit (true), 4);
	gameflags |= GAME_PORTALS;
	CHECK (!Game_PortalsMod ());
	strcpy (fs_gamedir_nopath, "Portals");
	CHECK (!Game_PortalsMod ());
	CHECK (Game_SetupClass (-1) == CLASS_DEMON);
	Cycle (Game_ClassLimit (false), 4);
	Cycle (Game_ClassLimit (true), 5);
	strcpy (fs_gamedir_nopath, "custom");
	CHECK (Game_PortalsMod ());
	CHECK (!strcmp (Game_StartMap (true, NULL, NULL, "mod1"), "mod1"));
	CHECK (!strcmp (Game_StartMap (true, NULL, NULL, ""), "keep1"));
	CHECK (!strcmp (Game_StartMap (false, NULL, "start", "mod1"), "start"));
	CHECK (!strcmp (Game_StartMap (false, "cli", "start", "mod1"), "cli"));
	gameflags &= ~GAME_PORTALS;
	CHECK (!Game_PortalsMod () && !Game_ClassAvailable (CLASS_DEMON));
	strcpy (fs_gamedir_nopath, "data1");
	CHECK (!strcmp (Game_StartMap (false, NULL, NULL, ""), "demo1"));
	Cycle (Game_ClassLimit (true), 4);
	return 0;
}
