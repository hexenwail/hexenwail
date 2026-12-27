/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Read consecutive records through the integrated client's actual declarations.
 */
#include "quakedef.h"
#include "cl_hw_entities.h"
#include <assert.h>

sizebuf_t net_message;
static hwcl_entity_state_t baselines[HWCL_MAX_ENTITIES], entities[HWCL_MAX_ENTITIES];
static hwcl_entity_state_t players[HWCL_MAX_CLIENTS], discard;

int main(void)
{
	byte wire[] = {
		255,1, 44,1, 1,2,3,4,5,6, 8,0,32, 224,255,192, 64,0,224, /* baseline 511 */
		255,1, 0,0, /* copy baseline */
		31,0,6, 8,0,16,0,24,0, 42 /* last player, dead and crouched */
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
	assert(!msg_badread && msg_readcount == sizeof(wire));
	return 0;
}
