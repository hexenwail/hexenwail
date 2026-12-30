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

/* Numbered: a complete table; otherwise a single static. */
void HWCL_ReadBaseline (hwcl_entity_state_t *out, int numbered);
int HWCL_ReadPacketEntities (hwcl_entity_state_t *entities, const hwcl_entity_state_t *baselines,
                             int *sequence, int incoming, int delta);
/* Only a complete local record returns a prediction sample. */
const hwcl_entity_state_t *HWCL_ReadPlayer (hwcl_entity_state_t *players,
		hwcl_entity_state_t *discard, int local, int *dead, int *crouched);
void HWCL_PublishPlayerView (const hwcl_entity_state_t *players, int view);
/* Active packet origin, or NULL. Borrowed until the next state update. */
const float *HWCL_EventOrigin (const hwcl_entity_state_t *players,
                               const hwcl_entity_state_t *entities, int number);
#endif
