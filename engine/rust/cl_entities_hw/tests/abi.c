/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Read consecutive records through the integrated client's actual declarations.
 */
#include "quakedef.h"
#include "cl_hw_entities.h"
#include "cl_hw_predict.inc"
#include "cl_hw_projectiles.inc"
#include "cl_hw_clock.inc"
#include <assert.h>
#include <stdarg.h>
#include "../../cl_parse_h2/tests/fields.h"

static int view = 1;
static entity_t rendered[2];
const parse_fields_t H2_ParseFields = {
	.viewentity = &view, .entities = rendered, .stride = sizeof(entity_t),
	.offsets = {[0] = offsetof(entity_t, baseline)}
};
static int traced;
int Host_TryPacketPrint(const char *text)
{
	assert(!strncmp(text, "hwpredack ", 10));
	traced++;
	return 0;
}
int q_snprintf(char *out, size_t size, const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	int n = vsnprintf(out, size, fmt, args);
	va_end(args);
	return n;
}

sizebuf_t net_message;
static hwcl_entity_state_t baselines[HWCL_MAX_ENTITIES], entities[HWCL_MAX_ENTITIES];
static hwcl_entity_state_t players[HWCL_MAX_CLIENTS];
static hwcl_predict_t pred;
static hwcl_pred_flags_t flags;

static int read_sample(int local, int ack, double now)
{
	traced = 0;
	assert(!HWCL_TryPlayerInfo(players, local, &flags, &pred, ack, 2, now, 5,
			HWCL_PRED_SNAP_DIST, 1, true, 12));
	return traced;
}

static void test_event_origins(void)
{
	vec3_t origin;
	/* A player slot shadows the same numbered packet entity even when inactive. */
	entities[1].active = entities[0].active = 1;
	players[0].active = 0;
	assert(!HWCL_FindOrigin(players, entities, 1, -1, NULL, origin));
	players[0].active = players[31].active = 1;
	entities[33].active = entities[767].active = 1;
	players[0].origin[0] = 1;
	players[31].origin[0] = 32;
	entities[33].origin[0] = 33;
	entities[767].origin[0] = 767;
	assert(HWCL_FindOrigin(players, entities, 1, -1, NULL, origin) && origin[0] == 1);
	assert(HWCL_FindOrigin(players, entities, 32, -1, NULL, origin) && origin[0] == 32);
	assert(HWCL_FindOrigin(players, entities, 33, -1, NULL, origin) && origin[0] == 33);
	assert(HWCL_FindOrigin(players, entities, 767, -1, NULL, origin) && origin[0] == 767);
	assert(!HWCL_FindOrigin(players, entities, 34, -1, NULL, origin));
	assert(!HWCL_FindOrigin(players, entities, -1, -1, NULL, origin));
	assert(!HWCL_FindOrigin(players, entities, 0, -1, NULL, origin));
	assert(!HWCL_FindOrigin(players, entities, 768, -1, NULL, origin));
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
	flags.crouched = flags.spectator = 1;
	net_message.data = wire;
	net_message.cursize = sizeof(wire);
	MSG_BeginReading();
	assert(!read_sample(1, 7, 4));
	assert(!pred.have_ack && !flags.dead && flags.crouched && players[0].velocity[0] == -2);
	assert(MSG_ReadByte() == 0xab && !msg_badread);

	for (int cut = 0; cut < 12; ++cut) {
		net_message.cursize = cut;
		MSG_BeginReading();
		flags.dead = flags.crouched = 0;
		assert(!read_sample(0, 7, 4) && !pred.have_ack);
		assert(msg_badread && msg_readcount <= cut);
		assert(flags.dead == (cut != 0) && flags.crouched == (cut == 1 || cut == 2));
	}
	net_message.cursize = sizeof(wire);
	MSG_BeginReading();
	msg_badread = true;
	assert(!read_sample(0, 7, 4) && !pred.have_ack);
	assert(msg_badread && msg_readcount == 12 && flags.dead && !flags.crouched);
	MSG_BeginReading();
	assert(read_sample(0, 7, 4));
	assert(flags.dead && !flags.crouched && players[0].origin[2] == 3 && players[0].velocity[0] == -2);
	assert(pred.have_ack && pred.ack == 7 && pred.ack_state.oldbuttons == 2);
	assert(pred.ack_state.origin[2] == 3 && pred.ack_state.velocity[0] == -2);
	assert(pred.ack_flags.dead && pred.ack_flags.spectator && pred.ack_flags.teleported);
	assert(pred.ack_flags.hasted == 1 && flags.hasted == 0);
	assert(MSG_ReadByte() == 0xab && !msg_badread);

	wire[0] = 32;
	wire[2] = 4;
	MSG_BeginReading();
	assert(read_sample(32, 6, 5));
	assert(!flags.dead && flags.crouched && pred.ack == 7 && pred.ack_flags.dead);
	MSG_BeginReading();
	assert(read_sample(32, 8, 5));
	assert(pred.ack == 8 && pred.ack_state.velocity[0] == -2 && pred.ack_flags.crouched);
	assert(!pred.ack_flags.teleported);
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
	HWCL_ReadBaseline(&baselines);
	hwcl_clock_t clock = {0, 0, 17.0};
	HWCL_ReadPacketEntities(entities, baselines, &sequence, 17, 0, &clock, 3.5);
	assert(clock.update_pending && clock.update_time == 3.5 && clock.server_time_offset == 17.0);
	assert(sequence == 17 && entities[511].active && entities[511].modelindex == 300);
	assert(entities[511].origin[1] == -4 && entities[511].angles[2] == -45);
	assert(read_sample(31, 9, 6));
	assert(flags.dead && flags.crouched && pred.ack == 9);
	assert(players[31].frame == 42 && players[31].playerflags == 0x600);
	assert(!msg_badread && msg_readcount == sizeof(wire) - (6 + 8 + 7));
	HWCL_ReadPackedMissiles (hwcl_packed_missiles, &hwcl_num_packed_missiles);
	assert(hwcl_num_packed_missiles == 1 && hwcl_packed_missiles[0].type == 1);
	assert(hwcl_packed_missiles[0].origin[1] == 0);
	HWCL_ReadPackedRavens (hwcl_packed_ravens, &hwcl_num_packed_ravens);
	assert(!msg_badread && hwcl_num_packed_ravens == 1);
	assert(hwcl_packed_ravens[0].model == HWCL_RAVEN2_MODEL);
	assert(hwcl_packed_ravens[0].angles[0] == 90 && hwcl_packed_ravens[0].angles[1] == 270);
	HWCL_ReadPackedRavens (hwcl_packed_ravens, &hwcl_num_packed_ravens);
	assert(msg_badread && msg_readcount == sizeof(wire));
	assert(hwcl_num_packed_ravens == 1 && hwcl_packed_ravens[0].model == HWCL_RAVEN2_MODEL);
	test_event_origins();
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
