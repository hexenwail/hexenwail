/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Use the native client's actual layout, frame and PlayerMove adapters. Run
 * both arms in this process so even model pointers in pmove must agree. */
#include <setjmp.h>
#include <time.h>
#include "cl_hw.c"
#include "reference.inc"

client_state_t cl;
client_static_t cls;
entity_t cl_entities[MAX_EDICTS];
double realtime, host_frametime, host_tick_remainder;
playermove_t pmove;
int onground;
vec3_t player_mins = {-16, -16, -24}, player_maxs = {16, 16, 32};
vec3_t player_maxs_crouch = {16, 16, 16};
/* msg_io's default buffer is H2's, not the integrated transport alias. */
#undef net_message
sizebuf_t net_message;
extern void MSG_ReadUsercmd (hw_usercmd_t *, qboolean);

static int frame, arm, calls, expected_calls, init_calls, interrupt_at, jumps;
static jmp_buf recovery;
static playermove_t steps[HWCL_PRED_RING * 8 + 8];
static qmodel_t world, door, decoration;

void Sys_Error (const char *fmt, ...)
{
	va_list ap;
	fprintf (stderr, "prediction frame %d step %d: ", frame, calls);
	va_start (ap, fmt);
	vfprintf (stderr, fmt, ap);
	va_end (ap);
	fputc ('\n', stderr);
	exit (1);
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	Sys_Error ("unexpected console output %u: %s", flags, fmt);
}

#define CHECK(x) do { if (!(x)) Sys_Error ("%s", #x); } while (0)

void Pmove_Init (void)
{
	init_calls++;
}

/* Observe every field, including the picked physents in order and every
 * command fragment. Waterjump and button state depend on previous steps. */
void PlayerMove (void)
{
	if (arm == 0) {
		CHECK (calls < (int)(sizeof(steps) / sizeof(*steps)));
		steps[calls] = pmove;
	} else if (arm == 1) {
		CHECK (calls < expected_calls);
		CHECK (!memcmp (&steps[calls], &pmove, sizeof(pmove)));
	}
	if (++calls == interrupt_at)
		longjmp (recovery, 1);
	pmove.velocity[0] = pmove.dead ? 0 : pmove.cmd.forwardmove * pmove.hasted;
	pmove.velocity[1] = pmove.cmd.sidemove;
	pmove.velocity[2] = pmove.cmd.upmove;
	for (int k = 0; k < 3; k++)
		pmove.origin[k] += pmove.velocity[k] * pmove.cmd.msec * 0.001f;
	pmove.waterjumptime = pmove.waterjumptime * 0.75f + (pmove.cmd.buttons & 2);
	pmove.oldbuttons = pmove.cmd.buttons & 2;
	onground = pmove.cmd.upmove ? -1 : 0;
}

static void wire (void)
{
	byte bytes[128];
	sizebuf_t buf = {.data = bytes, .maxsize = sizeof(bytes)};
	for (int i = -1024; i <= 1024; i++) {
		float angle = i * (360.0f / 65536) * 0.5f;
		hwcl_usercmd_t cmd = {{angle, 360 + angle, -179.995f},
			i, -i, i / 2, i, i * 2, i + 1, i & 255};
		hwcl_usercmd_t c, rs;
		hw_usercmd_t decoded;
		C_HWCL_PredWireCmd (&cmd, &c);
		HWCL_PredWireCmd (&cmd, &rs);
		CHECK (!memcmp (&c, &rs, sizeof(c)));
		CHECK (C_HWCL_FrameMsec (i * 0.0005) == HWCL_FrameMsec (i * 0.0005));
		for (int full = 0; full <= 1; full++) {
			buf.cursize = 0;
			HWCL_WriteUsercmd (&buf, &cmd, full);
			MSG_BeginReadingFrom (&buf);
			MSG_ReadUsercmd (&decoded, full);
			CHECK (!msg_badread && msg_readcount == buf.cursize);
			CHECK (!memcmp (rs.angles, decoded.angles, sizeof(vec3_t)));
			CHECK (decoded.forwardmove == rs.forwardmove && decoded.sidemove == rs.sidemove);
			CHECK (decoded.upmove == rs.upmove && decoded.buttons == rs.buttons);
			CHECK (decoded.impulse == rs.impulse && decoded.msec == rs.msec);
			CHECK (!full || decoded.light_level == rs.lightlevel);
		}
	}
}

static void selection (void)
{
	hwcl_pred_solid_t input[320] = {0};
	vec3_t origin = {20, -5, 30};
	int c[320], rs[320];
	const int limits[] = {-1, 0, 1, 8, MAX_PHYSENTS - 1, 256, 320};
	for (int i = 0; i < 320; i++) {
		for (int k = 0; k < 3; k++) {
			input[i].absmin[k] = (float)((319 - i) % (117 + k)) - 8;
			input[i].absmax[k] = input[i].absmin[k] + 16;
		}
	}
	for (size_t j = 0; j < sizeof(limits)/sizeof(*limits); j++) {
		for (int radius = 0; radius <= 160; radius += 16) {
			memset (c, 0xa5, sizeof(c));
			memset (rs, 0xa5, sizeof(rs));
			CHECK (C_HWCL_PredSelectSolids (input, 320, origin, radius, limits[j], c) ==
				HWCL_PredSelectSolids (input, 320, origin, radius, limits[j], rs));
			CHECK (!memcmp (c, rs, sizeof(c)));
		}
	}
}

/* Complete connection state touched by prediction. Keep an independent
 * snapshot for each implementation, including the entire wrapped ring. */
typedef struct {
	hwcl_predict_t prediction;
	int ready, oldbuttons, valid, ground, replay_ok, ran, part, solids;
	vec3_t origin, velocity;
	int cl_ground;
	vec3_t cl_velocity, msg_origin, baseline;
	double msgtime;
	int inits, errors;
} snapshot_t;
static snapshot_t sessions[2];

static void restore (const snapshot_t *s)
{
	hwcl_pred = s->prediction;
	hwcl_pmove_ready = s->ready;
	hwcl_pmove_oldbuttons = s->oldbuttons;
	hwcl_predicted_valid = s->valid;
	hwcl_predicted_onground = s->ground;
	hwcl_pred_replay_ok = s->replay_ok;
	hwcl_pred_trace_ran = s->ran;
	hwcl_pred_trace_part = s->part;
	hwcl_pred_trace_solids = s->solids;
	VectorCopy (s->origin, hwcl_predicted_origin);
	VectorCopy (s->velocity, hwcl_predicted_velocity);
	cl.onground = s->cl_ground;
	VectorCopy (s->cl_velocity, cl.velocity);
	VectorCopy (s->msg_origin, cl_entities[1].msg_origins[0]);
	VectorCopy (s->baseline, cl_entities[1].baseline.origin);
	cl_entities[1].msgtime = s->msgtime;
	init_calls = s->inits;
	jumps = s->errors;
}

static void save (snapshot_t *s)
{
	s->prediction = hwcl_pred;
	s->ready = hwcl_pmove_ready;
	s->oldbuttons = hwcl_pmove_oldbuttons;
	s->valid = hwcl_predicted_valid;
	s->ground = hwcl_predicted_onground;
	s->replay_ok = hwcl_pred_replay_ok;
	s->ran = hwcl_pred_trace_ran;
	s->part = hwcl_pred_trace_part;
	s->solids = hwcl_pred_trace_solids;
	VectorCopy (hwcl_predicted_origin, s->origin);
	VectorCopy (hwcl_predicted_velocity, s->velocity);
	s->cl_ground = cl.onground;
	VectorCopy (cl.velocity, s->cl_velocity);
	VectorCopy (cl_entities[1].msg_origins[0], s->msg_origin);
	VectorCopy (cl_entities[1].baseline.origin, s->baseline);
	s->msgtime = cl_entities[1].msgtime;
	s->inits = init_calls;
	s->errors = jumps;
}

static void scene (void)
{
	cl.worldmodel = &world;
	cl.model_precache[1] = &door;
	cl.model_precache[2] = &decoration;
	door.type = mod_brush;
	door.name[0] = '*';
	door.radius = 96;
	door.mins[0] = -4;
	door.maxs[0] = 4;
	decoration.type = mod_brush;
	cl_entities[1].model = &decoration;
	for (int i = HWCL_MAX_CLIENTS + 1; i < HWCL_MAX_CLIENTS + 95; i++) {
		hwcl_entity_state_t *e = &hwcl_server_state.entities[i];
		e->active = true;
		e->modelindex = i % 7 ? 1 : 2;
		e->origin[0] = (i * 53) % 400;
		e->angles[1] = i % 3 ? 0 : 35;
	}
	for (int i = 0; i < HWCL_MAX_CLIENTS; i++) {
		hwcl_entity_state_t *e = &hwcl_server_state.players[i];
		e->active = true;
		e->playerflags = (i % 4) << 9;
		e->origin[0] = i * 4;
	}
}

#define API(name) (arm ? name : C_##name)

static void tick (void)
{
	const int seq = frame * 3 + 2;
	const int msec[] = {0, 1, 14, 49, 50, 51, 100, 101, 120, 255};
	hwcl_usercmd_t cmd = {{-12.5f, 179.99f, 22}, 7, -3, frame % 4 ? 0 : 5,
		frame % 8, frame, msec[frame % 10], 200};
	hwcl_usercmd_t sent;
	usercmd_t single = {.forwardmove = 77.25f, .sidemove = -6, .lightlevel = 140};
	hwcl_pred_flags_t flags = {frame % 79 == 0, frame & 1, frame % 4 == 1,
		MOVETYPE_WALK, 1.25f, frame % 9 == 0};
	hwcl_entity_state_t *local = &hwcl_server_state.players[0];

	if (!frame || frame == 280)
		API(HWCL_PredReset) (&hwcl_pred);
	if (frame % 12 == 6 || frame % 12 == 7) {
		API(HWCL_PredChoke) (&hwcl_pred);
	} else {
		API(HWCL_PredWireCmd) (&cmd, &sent);
		API(HWCL_PredRecord) (&hwcl_pred, seq, &sent);
	}
	/* Empty sequence numbers, clustered, repeated and stale acks. Hold the
	 * ack past a complete wrap, then resume inside the retained history. */
	if (frame >= 2 && (frame < 100 || frame > 260)) {
		int ack = seq - 15;
		for (int i = frame % 5 == 0 ? -3 : 0; i <= 0; i += 3) {
			API(HWCL_PredAck) (&hwcl_pred, ack + i, local->origin, local->velocity,
				&flags, 2, realtime, HWCL_PRED_SNAP_DIST);
		}
		if (frame % 7 == 0)
			API(HWCL_PredAck) (&hwcl_pred, ack - 1, local->velocity, local->origin,
				&flags, 0, realtime, HWCL_PRED_SNAP_DIST);
	}
	CHECK (HWCL_PredReach (&hwcl_pred) == C_HWCL_PredReach (&hwcl_pred));
	calls = 0;
	if (setjmp (recovery)) {
		jumps++;
		return;
	}
	API(HWCL_PredictFrame) ();
	API(HWCL_PredictUsercmd) (&single, frame & 3, frame & 255);
}

static void compare (void)
{
	int total = 0;
	for (frame = 0; frame < 430; frame++) {
		realtime = frame * 0.014;
		cl.mtime[0] = realtime;
		host_frametime = frame % 16 == 0 ? 0 : frame % 16 == 1 ? 0.30 : 0.014;
		host_tick_remainder = frame % 23 == 0 ? 0.115 : (frame % 15) * 0.001;
		hw_predict.integer = frame % 39 != 5;
		hw_predict_smooth.value = frame % 11 ? 0.1f : 0;
		cls.signon = frame % 43 == 4 ? 0 : SIGNONS;
		hwcl_server_state.viewentity = frame % 41 == 26 ? 2 : frame % 41 == 25 ? 0 : 1;
		hwcl_server_state.players[0].origin[0] = frame % 79 == 6 ? 500 : frame % 17;
		hwcl_server_state.players[0].velocity[1] = frame;
		interrupt_at = frame == 18 || frame == 123 ? 3 : 0;
		for (arm = 0; arm < 2; arm++) {
			restore (&sessions[arm]);
			tick ();
			save (&sessions[arm]);
			if (!arm) expected_calls = calls;
		}
		CHECK (calls == expected_calls);
		CHECK (!memcmp (&sessions[0], &sessions[1], sizeof(snapshot_t)));
		total += calls;
	}
	CHECK (jumps == 2);
	printf ("HW prediction: %d matching frames, %d pmove inputs, %d callback recoveries\n",
		frame, total, jumps);
}

static double benchmark (void (*predict)(void))
{
	clock_t start = clock ();
	for (int i = 0; i < 5000; i++) {
		calls = 0;
		predict ();
	}
	CHECK (calls == 8);
	return 1e9 * (clock () - start) / CLOCKS_PER_SEC / 5000;
}

int main (void)
{
	wire ();
	selection ();
	scene ();
	compare ();
	/* A steady 7-command round trip plus the render remainder. */
	arm = 2;
	cls.signon = SIGNONS;
	hwcl_server_state.viewentity = 1;
	hw_predict.integer = 1;
	host_tick_remainder = 0.007;
	hwcl_pred_flags_t flags = {.movetype = MOVETYPE_WALK, .hasted = 1};
	hwcl_usercmd_t cmd = {.msec = 14, .forwardmove = 200};
	vec3_t zero = {0};
	HWCL_PredReset (&hwcl_pred);
	HWCL_PredAck (&hwcl_pred, 0, zero, zero, &flags, 0, 0, 64);
	for (int i = 1; i <= 7; i++) HWCL_PredRecord (&hwcl_pred, i, &cmd);
	double c = benchmark (C_HWCL_PredictFrame);
	double rs = benchmark (HWCL_PredictFrame);
	printf ("HW prediction frame: C %.0f ns, Rust %.0f ns\n", c, rs);
	return 0;
}
