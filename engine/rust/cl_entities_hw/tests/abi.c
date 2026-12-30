/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Read consecutive records through the integrated client's actual declarations.
 */
#include "quakedef.h"
#include "cl_hw_entities.h"
#include "cl_hw_projectiles.inc"
#include "cl_hw_clock.inc"
#include <assert.h>

sizebuf_t net_message;
static hwcl_entity_state_t baselines[HWCL_MAX_ENTITIES], entities[HWCL_MAX_ENTITIES];
static hwcl_entity_state_t players[HWCL_MAX_CLIENTS], discard;

static void test_event_origins(void)
{
	/* A player slot shadows the same numbered packet entity even when inactive. */
	entities[1].active = entities[0].active = 1;
	players[0].active = 0;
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

static void camera_views(void)
{
	hwcl_camera_t camera = HWCL_Camera(0, 31, 0, 1, 1);
	assert(camera.entity == 32 && camera.slot == 31 && camera.height == 24);
	camera = HWCL_Camera(768, 0, 0, 0, 1);
	assert(camera.entity == 1 && camera.slot == 0 && camera.height == 8);
	camera = HWCL_Camera(32, 0, 1, 1, 1);
	assert(camera.entity == 32 && camera.slot == 31 && camera.height == 50);
	camera = HWCL_Camera(1, 31, 0, 0, 0);
	assert(camera.entity == 1 && camera.slot == 0 && camera.height == 50);
	assert(HWCL_Camera(33, 0, 0, 0, 0).slot == -1);
	camera = HWCL_Camera(767, 0, 0, 1, 0);
	assert(camera.entity == 767 && camera.slot == -1);
}

static void prediction_samples(void)
{
	byte wire[] = {0, 4, 2, 8,0, 16,0, 24,0, 42, 0xfe,0xff, 0xab};
	int dead = 0, crouched = 1;
	net_message.data = wire;
	net_message.cursize = sizeof(wire);
	MSG_BeginReading();
	assert(!HWCL_ReadPlayer(players, &discard, 1, &dead, &crouched));
	assert(!dead && crouched && players[0].velocity[0] == -2);
	assert(MSG_ReadByte() == 0xab && !msg_badread);

	for (int cut = 0; cut < 12; ++cut) {
		net_message.cursize = cut;
		MSG_BeginReading();
		dead = crouched = 0;
		assert(!HWCL_ReadPlayer(players, &discard, 0, &dead, &crouched));
		assert(msg_badread && msg_readcount <= cut);
		assert(dead == (cut != 0) && crouched == (cut == 1 || cut == 2));
	}
	net_message.cursize = sizeof(wire);
	MSG_BeginReading();
	msg_badread = true;
	assert(!HWCL_ReadPlayer(players, &discard, 0, &dead, &crouched));
	assert(msg_badread && msg_readcount == 12 && dead && !crouched);
	MSG_BeginReading();
	assert(HWCL_ReadPlayer(players, &discard, 0, &dead, &crouched) == &players[0]);
	assert(dead && !crouched && players[0].origin[2] == 3 && players[0].velocity[0] == -2);
	assert(MSG_ReadByte() == 0xab && !msg_badread);

	wire[0] = 32;
	wire[2] = 4;
	MSG_BeginReading();
	assert(HWCL_ReadPlayer(players, &discard, 32, &dead, &crouched) == &discard);
	assert(!dead && crouched && discard.velocity[0] == -2);
	assert(MSG_ReadByte() == 0xab && !msg_badread);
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
	camera_views();
	int sequence = -1;
	prediction_samples();
	net_message.data = wire;
	net_message.cursize = sizeof(wire);
	MSG_BeginReading();
	HWCL_ReadBaseline(baselines, 1);
	assert(HWCL_ReadPacketEntities(entities, baselines, &sequence, 17, 0) == 1);
	assert(sequence == 17 && entities[511].active && entities[511].modelindex == 300);
	assert(entities[511].origin[1] == -4 && entities[511].angles[2] == -45);
	int dead = 0, crouched = 0;
	assert(HWCL_ReadPlayer(players, &discard, 31, &dead, &crouched) == &players[31]);
	assert(dead && crouched);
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
	hwcl_clock_t clock = {1, 3.5, 17.0};
	for (int cut = 0; cut < 4; ++cut) {
		net_message.cursize = cut;
		MSG_BeginReading();
		HWCL_ReadServerTime(&clock, 12.5);
		assert(msg_badread && msg_readcount == 0);
		assert(clock.server_time_offset == -12.5);
		assert(clock.update_pending && clock.update_time == 3.5);
	}
	return 0;
}
