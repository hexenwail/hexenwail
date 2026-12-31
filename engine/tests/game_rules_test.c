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

static void Armor (void)
{
	const float amounts[] = {0.5f, 4.99f, 5.0f, 19.75f};
	for (int id = 1; id <= MAX_PLAYER_CLASS; id++)
	{
		const game_class_t *player = &game_classes[id - 1];
		const int base[] = {player->amulet, player->bracer, player->breastplate, player->helmet};
		for (int mask = 0; mask < 16; mask++)
		{
			float worn[4];
			int expected = 0;
			for (int i = 0; i < 4; i++)
			{
				worn[i] = (mask & (1 << i)) ? amounts[i] : 0;
				if (worn[i] > 0)
				{
					expected += base[i];
					expected += worn[i] / 5;
				}
			}
			CHECK (Game_ArmorClass (id, worn[0], worn[1], worn[2], worn[3]) == expected);
		}
		CHECK (Game_ArmorClass (id, -1, -2, -3, -4) == 0);
	}
	CHECK (Game_ArmorClass (0, 5, 0, 0, 0) == Game_ArmorClass (CLASS_PALADIN, 5, 0, 0, 0));
}

static void Gauges (void)
{
	CHECK (Game_ManaHeight (0, 0) == 0);
	for (int maximum = 1; maximum <= 255; maximum++)
		for (int mana = 0; mana <= maximum; mana++)
			CHECK (Game_ManaHeight (mana, maximum) == (int)((mana * 18.0) / (float)maximum + 0.5));

	CHECK (Game_RingWidth (-1) == -1);
	CHECK (Game_RingWidth (0) == -1);
	CHECK (Game_RingWidth (0.5f) == 0);
	for (int health = 1; health <= 255; health++)
	{
		int percent = health > 100 ? 100 : health;
		int width = (int)(26 * (percent / 100.0f));
		CHECK (Game_RingWidth (health) == width);
		CHECK (Game_RingWidth (health + 0.75f) == width);
	}
}

int main (void)
{
	Armor ();
	Gauges ();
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
