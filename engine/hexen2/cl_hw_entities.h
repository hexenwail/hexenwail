/* SPDX-License-Identifier: GPL-2.0-or-later
 * HexenWorld signon and packet state shared with cl_entities_hw.rs.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#ifndef CL_HW_ENTITIES_H
#define CL_HW_ENTITIES_H

#define HWCL_MAX_ENTITIES 768
#define HWCL_MAX_CLIENTS 32

typedef struct
{
	int active;
	int modelindex;
	int frame;
	int colormap;
	int skinnum;
	int weaponframe;
	int scale;
	int drawflags;
	int abslight;
	int alpha;
	int effects;
	float origin[3];
	float angles[3];
	float velocity[3];
	int playerflags;	/* svc_playerinfo's PF_ bits; players only */
} hwcl_entity_state_t;

_Static_assert(sizeof(hwcl_entity_state_t) == 84 && HWCL_MAX_ENTITIES == 768 && HWCL_MAX_CLIENTS == 32,
               "cl_entities_hw.rs entity layout");

typedef struct
{
	int entity, slot, height; /* slot -1 leaves player camera fields alone */
} hwcl_camera_t;

hwcl_camera_t HWCL_Camera (int view, int local, int spectator, int crouched, int dead);
struct entity_s;
hwcl_camera_t HWCL_ApplyCamera (const hwcl_entity_state_t *players, int view, int local,
                                int spectator, int crouched, int dead, struct entity_s *weapon,
                                int model_index, int viewflags);

/* Zero at frame start. A null state clears a stale slot. The highest
 * active number excludes clears and stays zero for a world-only frame. */
typedef struct
{
	const hwcl_entity_state_t *state;
	int number, highest, player, announce;
} hwcl_entity_cursor_t;

int HWCL_NextEntity (const hwcl_entity_state_t *players, const hwcl_entity_state_t *entities,
                     hwcl_entity_cursor_t *cursor, unsigned int *seen);
int HWCL_FindOrigin (const hwcl_entity_state_t *players, const hwcl_entity_state_t *entities,
                     int number, int local, const vec3_t predicted, vec3_t out);
void HWCL_ParseMuzzleFlash (const hwcl_entity_state_t *players, const hwcl_entity_state_t *entities);

void HWCL_ReadBaseline (hwcl_entity_state_t (*table)[HWCL_MAX_ENTITIES]);
struct hwcl_clock_s;
void HWCL_ReadPacketEntities (hwcl_entity_state_t *entities, const hwcl_entity_state_t *baselines,
                              int *sequence, int incoming, int delta, struct hwcl_clock_s *clock, double now);
void HWCL_PublishPlayerView (const hwcl_entity_state_t *players, int view);
#endif
