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

static float ReferenceSlide (float position, float target, float speed, double frametime)
{
	float delta = (fabsf (position - target) * speed) * frametime;
	if (delta < 0.5f) delta = 0.5f;
	if (position < target)
		return q_min (position + delta, target);
	return q_max (position - delta, target);
}

static void HudSlide (void)
{
	const float speeds[] = {-1, 0, 1.25f, 5, 100};
	const float targets[] = {144, -23, 46};
	const double frames[] = {0, 1.0 / 144, 1.0 / 72, 0.35};
	for (size_t s = 0; s < sizeof(speeds) / sizeof(speeds[0]); s++)
	{
		float position = 46;
		for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++)
		{
			for (int tick = 0; tick < 336; tick++)
			{
				double dt = frames[tick % 4];
				float expected = ReferenceSlide (position, targets[t], speeds[s], dt);
				position = Game_HudSlide (position, targets[t], speeds[s], dt);
				CHECK (position == expected);
			}
			CHECK (position == targets[t]);
		}
	}
	/* Only the health chain has a dead band. */
	CHECK (Game_HudSlide (46.05f, 46, 5, 0) == 46);
}

static void HealthChain (void)
{
	const double frames[] = {0, 1.0 / 144, 1.0 / 72, 0.1, 0.35};
	const float health[] = {99, 7.25f, 132, -5, 0.05f, 50, 50.01f};
	for (size_t f = 0; f < sizeof(frames) / sizeof(frames[0]); f++)
	{
		float position = 0;
		for (size_t h = 0; h < sizeof(health) / sizeof(health[0]); h++)
		{
			float target = CLAMP (0, health[h], 100) * 195 / 100;
			for (int tick = 0; tick < 48; tick++)
			{
				float expected = position;
				if (fabs (position - target) >= 0.1)
					expected = ReferenceSlide (position, target, 5, frames[f]);
				position = Game_HealthChain (position, health[h], 100, frames[f], false);
				CHECK (position == expected);
			}
		}
	}
	CHECK (Game_HealthChain (30, 0, 0, 0, true) == 30);
	CHECK (Game_HealthChain (30, 5, -1, 0.1, false) == 30);
	CHECK (Game_HealthChain (30, 5, NAN, 0, true) == 30);
	CHECK (Game_HealthChain (30, NAN, 100, 0, true) == 30);
	CHECK (Game_HealthChain (30, 75, 150, 0, true) == 97.5f);
	CHECK (Game_HealthChain (97.55f, 75, 150, 0, true) == 97.55f);
}

static void InventoryCursor (void)
{
	const int counts[] = {1, 3, 6, 7, MAX_INVENTORY, 32, 33, MAX_ITEMS_EX};
	inventory_cursor_t cursor = Game_InventoryCursor (3, 2, 0, 6, 0);
	CHECK (cursor.selected == -1 && cursor.start == 0);
	for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++)
	{
		int count = counts[i], visible = q_min (count, 6);
		for (int start = 0; start < count; start++)
		{
			for (int offset = 0; offset < visible; offset++)
			{
				int selected = (start + offset) % count;
				cursor = Game_InventoryCursor (selected, start, count, 6, -1);
				CHECK (cursor.selected == (selected + count - 1) % count);
				CHECK (cursor.start == (offset == 0 ? cursor.selected : start));
				cursor = Game_InventoryCursor (selected, start, count, 6, 1);
				CHECK (cursor.selected == (selected + 1) % count);
				CHECK (cursor.start == (offset == visible - 1 ? (start + 1) % count : start));
			}
			for (int old = -1; old <= count; old++)
			{
				int selected = CLAMP (0, old, count - 1);
				int offset = selected - start;
				if (offset < 0) offset += count;
				cursor = Game_InventoryCursor (old, start, count, 6, 0);
				CHECK (cursor.selected == selected);
				CHECK (cursor.start == (offset >= 6 ? selected : start));
			}
		}
		cursor = Game_InventoryCursor (count, count, count, 6, 0);
		CHECK (cursor.selected == count - 1 && cursor.start == count - 1);
	}
}

static void InventoryOrder (void)
{
	/* Non-sorted survivors, new pickups, and loss of the selected stack. */
	for (unsigned int owned = 0; owned < (1u << MAX_INVENTORY); owned++)
	{
		int order[MAX_INVENTORY] = {12, 4, 0, 9};
		int expected[MAX_INVENTORY], count = 0, selected = 1;
		qboolean seen[MAX_INVENTORY] = {false};
		for (int i = 0; i < 4; i++)
			if (owned & (1u << order[i]))
			{
				seen[order[i]] = true;
				expected[count++] = order[i];
			}
		for (int i = 0; i < MAX_INVENTORY; i++)
			if (!seen[i] && (owned & (1u << i)))
				expected[count++] = i;
		for (int i = 0; i < count; i++)
			if (expected[i] == 4)
				selected = i;
		inventory_order_t result = Game_RebuildInventory (order, 4, 1, 9, owned);
		CHECK (result.count == count && result.selected == selected);
		CHECK (!memcmp (order, expected, count * sizeof(*order)));
	}

	int order[MAX_INVENTORY] = {0};
	inventory_order_t result = Game_RebuildInventory (order, 0, -1, 7, 0x85);
	CHECK (result.count == 3 && result.selected == 2 && order[2] == 7);
	result = Game_RebuildInventory (order, 0, -1, 7, 5);
	CHECK (result.count == 2 && result.selected == -1);
	inventory_cursor_t cursor = Game_InventoryCursor (result.selected, 0, result.count, 6, 0);
	CHECK (cursor.selected == 0);
}

static void ActiveEffects (void)
{
	for (int rings = 0; rings < 16; rings++)
	for (int artifacts = 0; artifacts < 16; artifacts++)
	{
		active_effects_t effects = Game_ActiveEffects (rings, artifacts, 0.9375);
		int y = 1, x = 50;
		CHECK (effects.offset[0] == ((rings & 8) ? y : 0));
		if (rings & 8) y += 33;
		CHECK (effects.offset[1] == ((rings & 2) ? y : 0));
		if (rings & 2) y += 33;
		CHECK (effects.offset[2] == ((rings & 1) ? y : 0));
		if (rings & (8 | 2 | 1)) x += 50;
		CHECK (effects.offset[3] == ((artifacts & ART_TOMEOFPOWER) ? x : 0));
		if (artifacts & ART_TOMEOFPOWER) x += 50;
		CHECK (effects.offset[4] == ((artifacts & ART_HASTE) ? x : 0));
		if (artifacts & ART_HASTE) x += 50;
		CHECK (effects.offset[5] == ((artifacts & ART_INVINCIBILITY) ? x : 0));
		if (artifacts & ART_INVINCIBILITY) x += 50;
		CHECK (effects.frame == (x > 50 ? 16 : 0));
	}
	for (int tick = -33; tick <= 33; tick++)
	{
		double time = tick / 32.0;
		CHECK (Game_ActiveEffects (1, 0, time).frame == 1 + ((int)(time * 16) & 15));
	}
}

static void PuzzleLayout (void)
{
	const int bar_x[] = {194, 225, 256, 287};
	const int menu_y[] = {40, 72, 104, 136};
	for (int piece = 0; piece < 8; piece++)
	{
		puzzle_layout_t bar = Game_PuzzleLayout (piece, false, 0);
		CHECK (bar.x == bar_x[piece % 4] && bar.y == (piece < 4 ? 51 : 82));
		for (int length = 0; length < 40; length++)
		{
			puzzle_layout_t menu = Game_PuzzleLayout (piece, true, length);
			CHECK (menu.y == menu_y[piece % 4]);
			if (piece < 4)
			{
				CHECK (menu.x == 10 && menu.label_y == menu.y);
				CHECK (menu.label_x == menu.x + 32 + 3);
			}
			else
			{
				CHECK (menu.x + 32 == 310 && menu.label_y == menu.y + 18);
				CHECK (menu.label_x + length * 8 == menu.x - 3);
			}
		}
	}
}

static void FragLayout (void)
{
	for (int players = 0; players <= MAX_SCOREBOARD_SLOTS; players++)
	{
		for (int height = 60; height <= 400; height++)
		{
			int rows = 0;
			frag_layout_t full = Game_FragLayout (0, 641, height, 46, players);
			for (int y = 62; rows < players && y + 10 < height; y += 10)
				rows++;
			CHECK (full.rows == rows && full.y == 62);
			CHECK (full.x == 240 && full.width == 40);
		}
		frag_layout_t upper = Game_FragLayout (1, 320, 200, 46, players);
		frag_layout_t lower = Game_FragLayout (2, 640, 480, 46, players);
		CHECK (upper.x == 10 && upper.y == 46 && upper.width == 28);
		CHECK (lower.x == 10 && lower.y == 434 && lower.width == 28);
		CHECK (upper.rows == q_min (players, 8));
		CHECK (lower.rows == q_min (players, 4));
	}
}

static void InventoryStrip (void)
{
	const int counts[] = {1, 5, 6, MAX_INVENTORY, 33, MAX_ITEMS_EX};
	const float heights[] = {-23, -10.75f, -0.5f, 0, 46, 144};
	for (size_t c = 0; c < sizeof(counts) / sizeof(counts[0]); c++)
	for (int start = 0; start < counts[c]; start++)
	for (size_t h = 0; h < sizeof(heights) / sizeof(heights[0]); h++)
	{
		float bar = heights[h];
		inventory_strip_t strip = Game_InventoryStrip (start, counts[c], bar, 37, 4, 4, 0.5f);
		CHECK (!strip.commit && strip.visible == q_min (counts[c], INV_MAX_ICON));
		CHECK (strip.x == (bar < 0 ? 84 : 64));
		CHECK (strip.y == (bar < 0 ? (int)(bar - 34) : -37));
		for (int i = 0; i < strip.visible; i++)
			CHECK (strip.slots[i] == (start + i) % counts[c]);
	}
	inventory_strip_t strip = Game_InventoryStrip (0, 1, 0, 37, 4, 4, 0);
	CHECK (!strip.visible && !strip.commit);
	strip = Game_InventoryStrip (0, 1, 0, 37, 4.00000001, 4, 0);
	CHECK (!strip.visible && strip.commit);
	strip = Game_InventoryStrip (0, 3, 46, 37, 5, 4, 1);
	CHECK (!strip.visible && strip.commit);
	strip = Game_InventoryStrip (0, 0, 0, 37, 1, 4, 1);
	CHECK (!strip.visible && strip.commit);
}

static void InventoryPages (void)
{
	int storage[8][32] = {{0}}, *orders[8];
	unsigned int owned[8] = {0};
	for (int page = 0; page < 8; page++)
		orders[page] = storage[page];
	CHECK (Game_RebuildInventoryPages (orders, 0, owned) == 0);

	/* A sparse initial pickup crosses both the first and last page edges. */
	owned[0] = 1u << 31;
	owned[1] = 1;
	owned[7] = 1u << 31;
	CHECK (Game_RebuildInventoryPages (orders, 0, owned) == 3);
	CHECK (orders[0][0] == 31 && orders[0][1] == 32 && orders[0][2] == 255);

	/* Fill the list around the original pickups, then remove the first
	 * stack so every page must pull a survivor from the next page. */
	for (int page = 0; page < 8; page++)
		owned[page] = ~0u;
	CHECK (Game_RebuildInventoryPages (orders, 3, owned) == 256);
	owned[0] &= ~(1u << 31);
	CHECK (Game_RebuildInventoryPages (orders, 256, owned) == 255);
	CHECK (orders[0][0] == 32 && orders[0][1] == 255);
	for (int i = 2; i < 255; i++)
		CHECK (orders[i / 32][i % 32] == (i < 33 ? i - 2 : i));

	memset (owned, 0, sizeof(owned));
	CHECK (Game_RebuildInventoryPages (orders, 255, owned) == 0);
}

static void HudFrame (void)
{
	const float heights[] = {-23, -0.25f, 0, 46, 46.25f, 144};
	const int sizes[] = {100, 101, 110, 111, 120, 121};
	for (size_t h = 0; h < sizeof(heights) / sizeof(heights[0]); h++)
	for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++)
	for (int menu = 0; menu <= 1; menu++)
	for (int pages = -1; pages <= 3; pages++)
	{
		int updates = 0;
		for (int tick = 0; tick < 5; tick++)
		{
			hud_frame_t frame = Game_HudFrame (heights[h], 46, sizes[s], menu, updates, pages);
			if (heights[h] > 46 || menu || sizes[s] > 100)
				updates = 0;
			CHECK (frame.redraw == (pages < 0 || updates < pages));
			if (updates < pages)
				updates++;
			CHECK (frame.updates == updates);
			CHECK (frame.mini == (heights[h] < 0 && sizes[s] <= 120));
			CHECK (frame.expanded == (heights[h] > 46));
		}
	}
	/* Opening the menu must invalidate an already complete software cache. */
	hud_frame_t frame = Game_HudFrame (46, 46, 100, true, 3, 3);
	CHECK (frame.redraw && frame.updates == 1);
}

static void Abilities (void)
{
	for (int id = 1; id <= 5; id++)
	for (int mask = 0; mask < 4; mask++)
	{
		int first = ABILITIES_STR_INDEX + 2 * (id - 1);
		int flags = (mask & 1 ? FL_SPECIAL_ABILITY1 : 0) | (mask & 2 ? FL_SPECIAL_ABILITY2 : 0);
		ability_lines_t lines = Game_AbilityLines (ABILITIES_STR_INDEX, id, flags, first + 1);
		CHECK (lines.index[0] == -1 && lines.index[1] == -1);
		lines = Game_AbilityLines (ABILITIES_STR_INDEX, id, flags, first + 2);
		CHECK (lines.index[0] == (mask & 1 ? first : -1));
		CHECK (lines.index[1] == (mask & 2 ? first + 1 : -1));
	}

	for (int length = 0; length <= 21; length++)
	for (int high = 0; high <= length; high++)
	{
		char text[22];
		memset (text, 'a', sizeof(text));
		text[high] = (char)0x80;
		text[length] = 0;
		ability_label_t label = Game_AbilityLabel (text);
		if (high < length && high < 20)
			CHECK (label.advance == 8 && label.count == q_min (length, 15));
		else
			CHECK (label.advance == 6 && label.count == q_min (length, 20));
	}
}

int main (void)
{
	Armor ();
	Gauges ();
	HudSlide ();
	HudFrame ();
	Abilities ();
	HealthChain ();
	InventoryCursor ();
	InventoryStrip ();
	InventoryOrder ();
	InventoryPages ();
	ActiveEffects ();
	PuzzleLayout ();
	FragLayout ();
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
