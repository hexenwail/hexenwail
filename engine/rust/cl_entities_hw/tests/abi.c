/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Read consecutive records through the integrated client's actual declarations.
 */
#include "quakedef.h"
#include "cl_hw_entities.h"
#include "cl_hw_projectiles.inc"
#include <assert.h>

sizebuf_t net_message;
static hwcl_entity_state_t baselines[HWCL_MAX_ENTITIES], entities[HWCL_MAX_ENTITIES];
static hwcl_entity_state_t players[HWCL_MAX_CLIENTS], discard;

static void test_event_origins(void)
{
	/* A player slot shadows the same numbered packet entity even when inactive. */
	entities[1].active = entities[0].active = 1;
	assert(!HWCL_EventOrigin(players, entities, 1));
	players[0].active = players[31].active = 1;
	entities[33].active = entities[767].active = 1;
	assert(HWCL_EventOrigin(players, entities, 1) == players[0].origin);
	assert(HWCL_EventOrigin(players, entities, 32) == players[31].origin);
	assert(HWCL_EventOrigin(players, entities, 33) == entities[33].origin);
	assert(HWCL_EventOrigin(players, entities, 767) == entities[767].origin);
	assert(!HWCL_EventOrigin(players, entities, 34));
	assert(!HWCL_EventOrigin(players, entities, -1));
	assert(!HWCL_EventOrigin(players, entities, 0));
	assert(!HWCL_EventOrigin(players, entities, 768));
}

int main(void)
{
	byte wire[] = {
		255,1, 44,1, 1,2,3,4,5,6, 8,0,32, 224,255,192, 64,0,224, /* baseline 511 */
		255,1, 0,0, /* copy baseline */
		31,0,6, 8,0,16,0,24,0, 42, /* last player, dead and crouched */
		1, 0,8,128,0,24, /* missile type 1 at the origin */
		0, 1, 0,8,128,0,72,192, /* second raven group */
		1, 0,8,128,0,8,0 /* truncated: missing second count */
	};
	int sequence = -1;
	net_message.data = wire;
	net_message.cursize = sizeof(wire);
	MSG_BeginReading();
	HWCL_ReadBaseline(baselines, 1);
	assert(HWCL_ReadPacketEntities(entities, baselines, &sequence, 17, 0) == 1);
	assert(sequence == 17 && entities[511].active && entities[511].modelindex == 300);
	assert(entities[511].origin[1] == -4 && entities[511].angles[2] == -45);
	assert(HWCL_ReadPlayer(players, &discard) == 31);
	assert(players[31].frame == 42 && players[31].playerflags == 0x600);
	assert(!msg_badread && msg_readcount == sizeof(wire) - (6 + 8 + 7));
	HWCL_ParsePackedMissiles();
	assert(hwcl_num_packed_missiles == 1 && hwcl_packed_missiles[0].type == 1);
	assert(hwcl_packed_missiles[0].origin[1] == 0);
	HWCL_ParseNails();
	assert(!msg_badread && hwcl_num_packed_ravens == 1);
	assert(hwcl_packed_ravens[0].model == HWCL_RAVEN2_MODEL);
	assert(hwcl_packed_ravens[0].angles[0] == 90 && hwcl_packed_ravens[0].angles[1] == 270);
	HWCL_ParseNails();
	assert(msg_badread && msg_readcount == sizeof(wire));
	assert(hwcl_num_packed_ravens == 1 && hwcl_packed_ravens[0].model == HWCL_RAVEN2_MODEL);
	test_event_origins();
	return 0;
}
