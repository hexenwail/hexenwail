/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * The production client and engine archive, without the frozen predictor. */
#include <limits.h>
#include "cl_hw.c"
#include "session.h"
#include "../../cl_parse_h2/tests/fields.h"

const parse_fields_t H2_ParseFields = {
	.signon = &cls.signon, .world = &cl.worldmodel,
	.live_velocity = &cl.velocity, .ground = &cl.onground, .mtime = cl.mtime,
	.entities = cl_entities, .stride = sizeof(entity_t),
	.offsets = {
		[0] = offsetof(entity_t, baseline), [2] = offsetof(entity_t, msgtime),
		[3] = offsetof(entity_t, msg_origins), [7] = offsetof(entity_t, model),
	}
};

/* msg_io's default buffer is H2's, not the integrated transport alias. */
#undef net_message
sizebuf_t net_message;
extern void MSG_WriteUsercmd (sizebuf_t *, const hw_usercmd_t *, qboolean);
extern void MSG_ReadUsercmd (hw_usercmd_t *, qboolean);

/* Decoding alone can't distinguish absent fields from present zero bytes. */
static void wire_boundaries (void)
{
	const float half = 180.0f / 65536;
	const hwcl_usercmd_t empty = {.angles = {-0.0f, 0, -0.0f}, .lightlevel = 99};
	const hwcl_usercmd_t tiny = {{half / 2, 360, -half / 2},
		1, -2, 3, 256, -256, 512, 99};
	const hwcl_usercmd_t full = {{half, 180, -half},
		INT_MIN, INT_MAX, -7, 0x181, 0x142, 0x10d, 0xa7};
	const byte expected[] = {
		3,
		0, 0, 0,
		0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
		0xff, 0xa7, 1, 0, 0, 0x80, 0xff, 0xff, 0x80, 0x7f, 0xff, 0x81, 0x42, 13
	};
	byte bytes[HWCL_MOVE_BYTES] = {0};
	sizebuf_t buf = {.data = bytes, .maxsize = sizeof(bytes)};
	hwcl_move_history_t history = {.backups = {empty, tiny}, .ready = true};
	buf.cursize = HWCL_MovePacket (&history, &full, bytes);
	CHECK (buf.cursize == sizeof(expected) && !memcmp (bytes, expected, sizeof(expected)));

	/* The server echoes signed shorts without the client's movement clamp. */
	const hw_usercmd_t echo = {.forwardmove = 512, .sidemove = -516, .upmove = -3};
	const byte echoed[] = {0x1c, 0, 0, 0x80, 0x7f, 0};
	buf.cursize = 0;
	MSG_WriteUsercmd (&buf, &echo, false);
	CHECK (buf.cursize == sizeof(echoed) && !memcmp (bytes, echoed, sizeof(echoed)));
}

static hw_usercmd_t movement_command (const hwcl_usercmd_t *cmd)
{
	hwcl_pred_state_t state = {0};
	hwcl_pred_flags_t flags = {0};
	playermove_t move = {0};
	HWCL_PredPrepareMove (&move, &state, &flags, cmd, 0, &world, NULL, 0);
	return move.cmd;
}

static void roundtrip (void)
{
	byte bytes[HWCL_MOVE_BYTES] = {0};
	sizebuf_t buf = {.data = bytes, .maxsize = sizeof(bytes)};
	for (int i = -1024; i <= 1024; i++) {
		float angle = i * (360.0f / 65536) * 0.5f;
		hwcl_usercmd_t cmd = {{angle, 360 + angle, -179.995f},
			i, -i, i / 2, i, i * 2, i + 1, i & 255};
		hwcl_usercmd_t rs;
		hw_usercmd_t decoded;
		HWCL_PredWireCmd (&cmd, &rs);
		hw_usercmd_t move = movement_command (&rs);
		CHECK (!memcmp (move.angles, rs.angles, sizeof(vec3_t)));
		CHECK (move.forwardmove == rs.forwardmove && move.sidemove == rs.sidemove);
		CHECK (move.upmove == rs.upmove && move.light_level == (byte)rs.lightlevel);
		CHECK (move.msec == (byte)rs.msec && move.buttons == (byte)rs.buttons);
		CHECK (move.impulse == (byte)rs.impulse);
		hwcl_move_history_t history = {.backups = {cmd, cmd}, .ready = true};
		buf.cursize = HWCL_MovePacket (&history, &cmd, bytes);
		if (i == 2)
			CHECK (buf.cursize == sizeof(bytes));
		MSG_BeginReadingFrom (&buf);
		CHECK (MSG_ReadByte () == 3);
		for (int slot = 0; slot < 3; slot++) {
			int full = slot == 2;
			MSG_ReadUsercmd (&decoded, full);
			CHECK (!memcmp (rs.angles, decoded.angles, sizeof(vec3_t)));
			CHECK (decoded.forwardmove == rs.forwardmove && decoded.sidemove == rs.sidemove);
			CHECK (decoded.upmove == rs.upmove && decoded.buttons == rs.buttons);
			CHECK (decoded.impulse == rs.impulse && decoded.msec == rs.msec);
			CHECK (decoded.light_level == (full ? rs.lightlevel : 0));
		}
		CHECK (!msg_badread && msg_readcount == buf.cursize);
	}
}

static void prediction_flags (void)
{
	hwcl_pred_flags_t local = {.dead = 1, .crouched = 1, .spectator = true, .movetype = 5};
	hwcl_pred_flags_t ack = HWCL_PredFlags (&local, 9.999, 10);
	CHECK (ack.teleported && ack.hasted == 1 && local.hasted == 0 && !local.teleported);
	CHECK (ack.dead && ack.crouched && ack.spectator && ack.movetype == 5);
	local.hasted = 1.5f;
	hwcl_pred_flags_t step = HWCL_PredFlags (&local, 10, 10);
	CHECK (!step.teleported && step.hasted == 1.5f && ack.teleported && ack.hasted == 1);
	local.hasted = -2;
	CHECK (HWCL_PredFlags (&local, 11, 10).hasted == 1 && local.hasted == -2);
}

static void raw_move (void)
{
	const vec3_t angles = {-17.125f, 359.999f, 3.25f};
	hwcl_usercmd_t raw = HWCL_BuildMove (angles, 513.75f, -7.875f, -0.5f, 3, 17, 231, 0.0135);
	hwcl_usercmd_t wire;
	CHECK (!memcmp (raw.angles, angles, sizeof(angles)));
	CHECK (raw.forwardmove == 513 && raw.sidemove == -7 && raw.upmove == 0);
	CHECK (raw.buttons == 3 && raw.impulse == 17 && raw.lightlevel == 231 && raw.msec == 14);
	HWCL_PredWireCmd (&raw, &wire);
	CHECK (wire.forwardmove == 508 && wire.sidemove == -4 && wire.upmove == 0);
	hw_usercmd_t move = movement_command (&raw);
	CHECK (move.forwardmove == 513 && move.sidemove == -7);
	CHECK (!memcmp (move.angles, angles, sizeof(angles)));
	raw.forwardmove = 32768;
	raw.sidemove = -32769;
	raw.upmove = 65535;
	raw.buttons = -1;
	raw.msec = 257;
	raw.impulse = 258;
	raw.lightlevel = 259;
	move = movement_command (&raw);
	CHECK (move.forwardmove == -32768 && move.sidemove == 32767 && move.upmove == -1);
	CHECK (move.buttons == 255 && move.msec == 1 && move.impulse == 2 && move.light_level == 3);
	CHECK (HWCL_BuildMove (angles, 0, 0, 0, 0, 0, 0, 0).msec == 1);
	CHECK (HWCL_BuildMove (angles, 0, 0, 0, 0, 0, 0, 0.3).msec == 255);
}

static entity_t *target (void)
{
	hwcl_single_step_t step;
	return HWCL_PrepareSingle (hwcl_server_state.players, hwcl_server_state.viewentity,
			hwcl_playernum, &hwcl_result, &hwcl_local, 0, 0, cl.viewangles,
			0, 0, 0, 0, 0, 0, 0.01, &step);
}

static void prediction_target (void)
{
	hwcl_playernum = HWCL_MAX_CLIENTS - 1;
	cls.signon = SIGNONS;
	cl.worldmodel = &world;
	hwcl_server_state.viewentity = HWCL_MAX_CLIENTS;
	hwcl_server_state.players[hwcl_playernum].active = true;
	hwcl_result.replayed = false;
	CHECK (!target ());
	cl_entities[HWCL_MAX_CLIENTS].model = &decoration;
	CHECK (target () == &cl_entities[HWCL_MAX_CLIENTS]);
	hwcl_pred_result_t result = {.valid = 1, .replayed = 1};
	hwcl_frame_plan_t plan = HWCL_PredStartFrame (&hwcl_pred, hwcl_server_state.players,
			hwcl_server_state.viewentity, hwcl_playernum, false, &result);
	CHECK (!plan.reach && result.valid && !result.replayed);
	hwcl_server_state.viewentity = 1;
	CHECK (!target ());
	plan = HWCL_PredStartFrame (&hwcl_pred, hwcl_server_state.players,
			hwcl_server_state.viewentity, hwcl_playernum, true, &result);
	CHECK (!plan.reach && !result.valid);
	hwcl_server_state.viewentity = 0;
	CHECK (!target ());
	result.valid = 1;
	plan = HWCL_PredStartFrame (&hwcl_pred, hwcl_server_state.players,
			hwcl_server_state.viewentity, hwcl_playernum, false, &result);
	CHECK (!plan.reach && !result.valid);
	hwcl_server_state.viewentity = HWCL_MAX_CLIENTS;
	hwcl_server_state.players[hwcl_playernum].active = false;
	CHECK (!target ());
	cl_entities[HWCL_MAX_CLIENTS].model = NULL;
}

static void player_solids (void)
{
	hwcl_entity_state_t *players = hwcl_server_state.players;
	physent_t *out = hwcl_pred_colliders;
	const vec3_t center = {0};
	memset (&hwcl_server_state, 0, sizeof(hwcl_server_state));
	hwcl_playernum = -1;
	cl.model_precache[1] = &door;
	hwcl_server_state.entities[100].active = true;
	hwcl_server_state.entities[100].modelindex = 1;
	for (int i = 0; i < HWCL_MAX_CLIENTS; i++) {
		players[i].active = true;
		players[i].origin[2] = i;
	}
	HWCL_PredBuildSolids (center, 256);
	CHECK (hwcl_pred_collider_count == HWCL_MAX_CLIENTS + 1);
	CHECK (out[0].info == 100 && out[32].info == 32);
	players[0].active = false;
	players[2].playerflags = 1 << 9;
	players[3].playerflags = 1 << 10;
	hwcl_playernum = 1;
	HWCL_PredBuildSolids (center, 256);
	CHECK (hwcl_pred_collider_count == HWCL_MAX_CLIENTS - 2);
	CHECK (out[0].info == 100 && out[1].info == 4 && out[1].origin[2] == 3);
	CHECK (!out[1].model && out[1].maxs[2] == player_maxs_crouch[2]);
	CHECK (out[2].info == 5 && out[2].origin[2] == 4 && out[2].maxs[2] == player_maxs[2]);
	CHECK (out[29].info == 32 && out[30].info == 30);
}

static void prediction_brushes (void)
{
	hwcl_entity_state_t *entities = hwcl_server_state.entities;
	physent_t *out = hwcl_pred_colliders;
	const vec3_t center = {0};
	static qmodel_t brush, prop;
	const int first = HWCL_MAX_CLIENTS + 1, last = HWCL_MAX_ENTITIES - 1;
	const int models[] = {1, -1, 0, MAX_MODELS, 2, 3, 4};
	memset (&hwcl_server_state, 0, sizeof(hwcl_server_state));

	brush.type = mod_brush;
	brush.name[0] = '*';
	brush.radius = 40;
	brush.mins[0] = -4;
	prop.type = mod_alias;
	prop.name[0] = '*';
	cl.model_precache[1] = &brush;
	cl.model_precache[2] = NULL;
	cl.model_precache[3] = &prop;
	cl.model_precache[4] = &decoration; /* non-inline brush */
	for (int i = 0; i < HWCL_MAX_ENTITIES; i++)
		entities[i].modelindex = 1;
	entities[first - 1].active = true;
	for (size_t i = 0; i < sizeof(models) / sizeof(models[0]); i++)
	{
		entities[first + i].active = true;
		entities[first + i].modelindex = models[i];
	}
	entities[last].active = true;
	entities[last].origin[0] = 10;
	entities[last].angles[1] = 45;
	HWCL_PredBuildSolids (center, 256);
	CHECK (hwcl_pred_collider_count == 2);
	CHECK (out[0].info == first && out[0].model == &brush);
	CHECK (out[1].info == last && out[1].angles[1] == 45);
	/* Rotated bounds reach x=50; the unrotated brush stops at x=0. */
	const vec3_t edge = {50, 0, 0};
	HWCL_PredBuildSolids (edge, 0);
	CHECK (hwcl_pred_collider_count == 1 && out[0].info == last);
	entities[last].angles[1] = 0;
	HWCL_PredBuildSolids (edge, 0);
	CHECK (hwcl_pred_collider_count == 0);
}

static void prediction_physents (void)
{
	hwcl_entity_state_t *entities = hwcl_server_state.entities;
	physent_t *out = hwcl_pred_colliders;
	playermove_t move = {0};
	hwcl_pred_state_t state = {0};
	hwcl_pred_flags_t flags = {0};
	hwcl_usercmd_t cmd = {0};
	const vec3_t center = {0};
	out[0].info = -1;
	memset (&hwcl_server_state, 0, sizeof(hwcl_server_state));
	HWCL_PredBuildSolids (center, 256);
	CHECK (hwcl_pred_collider_count == 0);
	CHECK (out[0].info == -1);
	HWCL_PredPrepareMove (&move, &state, &flags, &cmd, 0, &world, out, 0);
	CHECK (move.numphysent == 1 && move.physents[0].model == &world);
	/* Equal distances fill the remaining slots in input order. */
	cl.model_precache[1] = &door;
	hwcl_playernum = -1;
	for (int i = 0; i < HWCL_MAX_CLIENTS; i++)
		hwcl_server_state.players[i].active = true;
	for (int i = HWCL_MAX_CLIENTS + 1; i < HWCL_MAX_ENTITIES; i++) {
		entities[i].active = true;
		entities[i].modelindex = 1;
	}
	entities[HWCL_MAX_CLIENTS + 1].angles[1] = 45;
	HWCL_PredBuildSolids (center, 256);
	CHECK (hwcl_pred_collider_count == MAX_PHYSENTS - 1);
	HWCL_PredPrepareMove (&move, &state, &flags, &cmd, 0, &world, out, MAX_PHYSENTS - 1);
	CHECK (move.numphysent == MAX_PHYSENTS && move.physents[0].model == &world);
	CHECK (move.physents[1].model == &door && move.physents[1].angles[1] == 45);
	CHECK (move.physents[2].model == &door && !move.physents[2].angles[1]);
	for (int i = 1; i < MAX_PHYSENTS; i++)
		CHECK (move.physents[i].info == HWCL_MAX_CLIENTS + i);
	/* Later, nearer players evict the farthest brushes. Preserve both
	 * groups' tie order and keep each slot paired with its own model. */
	for (int i = HWCL_MAX_CLIENTS + 1; i < HWCL_MAX_ENTITIES; i++) {
		entities[i].angles[1] = 0;
		entities[i].origin[0] = 100;
	}
	HWCL_PredBuildSolids (center, 256);
	CHECK (hwcl_pred_collider_count == MAX_PHYSENTS - 1);
	for (int i = 0; i < HWCL_MAX_CLIENTS; i++)
		CHECK (out[i].info == i + 1 && !out[i].model && out[i].origin[0] == 0);
	for (int i = HWCL_MAX_CLIENTS; i < MAX_PHYSENTS - 1; i++)
		CHECK (out[i].info == i + 1 && out[i].model == &door && out[i].origin[0] == 100);
	/* Reuse the full replay buffer for a world-only fallback. A previous
	 * movement callback may have left contacts and modified the world slot. */
	move.numtouch = 1;
	move.touchindex[0] = 7;
	move.physents[0].origin[0] = 20;
	HWCL_PredPrepareMove (&move, &state, &flags, &cmd, 0, &world, NULL, MAX_PHYSENTS - 1);
	CHECK (move.numphysent == 1 && move.physents[0].model == &world && !move.physents[1].model);
	CHECK (!move.numtouch && !move.touchindex[0] && !move.physents[0].origin[0]);
	CHECK (!move.physents[MAX_PHYSENTS - 1].model && !move.physents[MAX_PHYSENTS - 1].info);
}

static void prediction_level_reset (void)
{
	byte bytes[HWCL_MOVE_BYTES] = {0};
	sizebuf_t buf = {.data = bytes, .maxsize = sizeof(bytes)};
	hwcl_usercmd_t cmd = {.forwardmove = 200, .buttons = 2, .impulse = 7, .msec = 14};
	hw_usercmd_t decoded;

	HWCL_MovePacket (&hwcl_cmd_history, &cmd, bytes);
	HWCL_PredRecord (&hwcl_pred, 123, &cmd);
	hwcl_result.valid = hwcl_result.replayed = true;
	hwcl_result.oldbuttons = 2;
	hwcl_local.dead = hwcl_local.crouched = 1;
	hwcl_local.movetype = MOVETYPE_FLY;
	hwcl_local.teleported = true;
	hwcl_local.hasted = 2;
	CHECK (!HWCL_PrepareMovePacket (&hwcl_pred, &hwcl_cmd_history, 3, 8, false,
			cl.viewangles, 0, 0, 0, 3, 0, 0.014, &cmd, bytes));
	CHECK (hwcl_pred.choked && hwcl_cmd_history.presses == 3 && hwcl_cmd_history.impulse == 8);
	CHECK (cmd.forwardmove == 200 && cmd.impulse == 7);
	hwcl_teleport_until = 100;
	HWCL_ResetPrediction (true);
	CHECK (!hwcl_pred.count && !hwcl_pred.have_ack && !hwcl_pred.choked);
	CHECK (!hwcl_result.valid && !hwcl_result.replayed && !hwcl_result.oldbuttons);
	CHECK (!hwcl_cmd_history.presses && !hwcl_cmd_history.impulse && !hwcl_teleport_until);
	CHECK (hwcl_local.spectator && !hwcl_local.dead && !hwcl_local.crouched);
	CHECK (hwcl_local.movetype == MOVETYPE_WALK && hwcl_local.hasted == 1);
	CHECK (!hwcl_local.teleported);

	cmd.forwardmove = -40;
	cmd.buttons = 0;
	buf.cursize = HWCL_MovePacket (&hwcl_cmd_history, &cmd, bytes);
	MSG_BeginReadingFrom (&buf);
	CHECK (MSG_ReadByte () == 3);
	for (int i = 0; i < 3; i++) {
		MSG_ReadUsercmd (&decoded, i == 2);
		CHECK (decoded.forwardmove == -40 && !decoded.buttons);
		CHECK (decoded.impulse == (i == 2 ? 7 : 0));
	}
	CHECK (!msg_badread && msg_readcount == buf.cursize);

	/* Changing maps keeps spectator mode but drops the old inventory. */
	hwcl_local.movetype = MOVETYPE_FLY;
	hwcl_local.hasted = 2;
	hwcl_teleport_until = 100;
	HWCL_ResetPrediction (hwcl_local.spectator);
	CHECK (hwcl_local.spectator && hwcl_local.movetype == MOVETYPE_WALK);
	CHECK (hwcl_local.hasted == 1 && !hwcl_teleport_until);
	HWCL_ResetPrediction (false);
	CHECK (!hwcl_local.spectator);
}

int main (void)
{
	raw_move ();
	prediction_flags ();
	wire_boundaries ();
	roundtrip ();
	exercise ("Rust");
	prediction_target ();
	player_solids ();
	prediction_brushes ();
	prediction_physents ();
	prediction_level_reset ();
	return 0;
}
