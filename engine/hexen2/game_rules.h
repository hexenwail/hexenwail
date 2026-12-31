/* Client rules shared by the H2 and integrated HW presentation paths.
 * Include after quakedef.h. Class IDs are one-based; zero is not a class. */
#ifndef GAME_RULES_H
#define GAME_RULES_H

#define NUM_DIFFLEVELS 4

typedef struct
{
	const char *name, *title, *model;
	const char *difficulty[NUM_DIFFLEVELS];
	int amulet, bracer, breastplate, helmet;
} game_class_t;

extern const game_class_t game_classes[MAX_PLAYER_CLASS];

qboolean Game_HasPortals (void);
qboolean Game_PortalsMod (void);
const char *Game_StartMap (qboolean intro, const char *override_map,
			   const char *quake_map, const char *mod_map);
int Game_ClassLimit (qboolean allow_portals);
qboolean Game_ClassAvailable (int id);
int Game_ArmorClass (int id, float amulet, float bracer, float breastplate, float helmet);
int Game_ManaHeight (int mana, int maximum);
int Game_RingWidth (float health); /* -1 hides the icon; zero still draws it */

typedef struct { int index[2]; } ability_lines_t;
typedef struct { int count, advance; } ability_label_t;
ability_lines_t Game_AbilityLines (int base, int player_class, int flags, int strings);
ability_label_t Game_AbilityLabel (const char *text);

/* A negative page count disables software page caching. */
typedef struct { int updates, redraw, mini, expanded; } hud_frame_t;
hud_frame_t Game_HudFrame (float height, float top, int viewsize, int menu, int updates, int pages);
float Game_HudSlide (float position, float target, float speed, double frametime);
float Game_HealthChain (float position, float health, float maximum, double frametime, qboolean immediate);

/* Zero hides an icon; rings store y, artifacts store distance from the right. */
typedef struct { unsigned char frame, offset[6]; } active_effects_t;
active_effects_t Game_ActiveEffects (int rings, int artifacts, double time);

typedef struct { int x, y, label_x, label_y; } puzzle_layout_t;
puzzle_layout_t Game_PuzzleLayout (int piece, qboolean overlay, int label_bytes);

/* Mode zero is the full scoreboard; nonzero modes are compact frag lists. */
typedef struct { int x, y, width, rows; } frag_layout_t;
frag_layout_t Game_FragLayout (int mode, int width, int height, int bar_top, int players);

#define INV_MAX_ICON 6
typedef struct {
	int x, y;
	unsigned char visible, commit, slots[INV_MAX_ICON];
} inventory_strip_t;
inventory_strip_t Game_InventoryStrip (int start, int count, float bar, int lift,
				      double now, float deadline, float alpha);

typedef struct { int selected, start; } inventory_cursor_t;
/* Direction zero repairs the cursor after the inventory order is rebuilt. */
inventory_cursor_t Game_InventoryCursor (int selected, int start, int count, int width, int direction);

typedef struct { int count, selected; } inventory_order_t;
inventory_order_t Game_RebuildInventory (int order[15], int count, int selected, int sticky, unsigned int owned);
int Game_RebuildInventoryPages (int *orders[8], int count, const unsigned int owned[8]);

int Game_SetupClass (int id);
int Game_NextClass (int id, int direction, int limit);

#endif
