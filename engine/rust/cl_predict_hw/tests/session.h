/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Deterministic scenario shared by two separate executables. The generator
 * supplies the original C predictors, the native check the shipping client.
 * Neither executable links both implementations. */
#include <inttypes.h>
#include <setjmp.h>
#include <time.h>

client_state_t cl;
client_static_t cls;
entity_t cl_entities[MAX_EDICTS];
double realtime, host_frametime, host_tick_remainder;
playermove_t pmove;
int onground;
vec3_t player_mins = {-16, -16, -24}, player_maxs = {16, 16, 32};
vec3_t player_maxs_crouch = {16, 16, 16};

static int frame, calls, init_calls, interrupt_at, jumps;
static float reach;
static uint64_t observations;
static jmp_buf recovery;
static qmodel_t world, door, decoration;

#define FNV_OFFSET UINT64_C(14695981039346656037)
static uint64_t digest (uint64_t h, const void *p, size_t n)
{
	const unsigned char *bytes = p;
	while (n--)
		h = (h ^ *bytes++) * UINT64_C(1099511628211);
	return h;
}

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
	if (frame < 430) {
		/* Keep the whole input, even the unused slots. Replace ASLR-dependent
		 * model addresses with exact identities, not a presence bit. */
		playermove_t input;
		byte models[MAX_PHYSENTS];
		memcpy (&input, &pmove, sizeof(input));
		CHECK (calls < HWCL_PRED_RING * 8 + 8);
		for (int i = 0; i < MAX_PHYSENTS; i++) {
			qmodel_t *m = input.physents[i].model;
			CHECK (!m || m == &world || m == &door || m == &decoration);
			models[i] = !m ? 0 : m == &world ? 1 : m == &door ? 2 : 3;
			input.physents[i].model = NULL;
		}
		observations = digest (observations, models, sizeof(models));
		observations = digest (observations, &input, sizeof(input));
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
	uint64_t h = FNV_OFFSET;
	for (int i = -1024; i <= 1024; i++) {
		float angle = i * (360.0f / 65536) * 0.5f;
		hwcl_usercmd_t cmd = {{angle, 360 + angle, -179.995f},
			i, -i, i / 2, i, i * 2, i + 1, i & 255};
		hwcl_usercmd_t out;
		int msec = HWCL_FrameMsec (i * 0.0005);
		HWCL_PredWireCmd (&cmd, &out);
		h = digest (h, &out, sizeof(out));
		h = digest (h, &msec, sizeof(msec));
	}
	printf ("wire 2049 %016" PRIx64 "\n", h);
}

static void selection (void)
{
	hwcl_pred_solid_t input[320] = {0};
	vec3_t origin = {20, -5, 30};
	int picks[320];
	const int limits[] = {-1, 0, 1, 8, MAX_PHYSENTS - 1, 256, 320};
	for (int i = 0; i < 320; i++) {
		for (int k = 0; k < 3; k++) {
			input[i].absmin[k] = (float)((319 - i) % (117 + k)) - 8;
			input[i].absmax[k] = input[i].absmin[k] + 16;
		}
	}
	for (size_t j = 0; j < sizeof(limits)/sizeof(*limits); j++) {
		for (int radius = 0; radius <= 160; radius += 16) {
			memset (picks, 0xa5, sizeof(picks));
			int count = HWCL_PredSelectSolids (input, 320, origin, radius, limits[j], picks);
			printf ("select %d %d %d %016" PRIx64 "\n", limits[j], radius, count,
				digest (FNV_OFFSET, picks, sizeof(picks)));
		}
	}
}

/* The entire wrapped predictor is fingerprinted separately, so it can
 * also be checked by the Rust-only replay. */
typedef struct {
	int ready, oldbuttons, valid, ground, replay_ok, ran, part, solids;
	vec3_t origin, velocity;
	int cl_ground;
	vec3_t cl_velocity, msg_origin, baseline;
	double msgtime;
	int inits, errors;
} snapshot_t;

static void save (snapshot_t *s)
{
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
		HWCL_PredReset (&hwcl_pred);
	if (frame % 12 == 6 || frame % 12 == 7) {
		HWCL_PredChoke (&hwcl_pred);
	} else {
		HWCL_PredWireCmd (&cmd, &sent);
		HWCL_PredRecord (&hwcl_pred, seq, &sent);
	}
	/* Empty sequence numbers, clustered, repeated and stale acks. Hold the
	 * ack past a complete wrap, then resume inside the retained history. */
	if (frame >= 2 && (frame < 100 || frame > 260)) {
		int ack = seq - 15;
		for (int i = frame % 5 == 0 ? -3 : 0; i <= 0; i += 3) {
			HWCL_PredAck (&hwcl_pred, ack + i, local->origin, local->velocity,
				&flags, 2, realtime, HWCL_PRED_SNAP_DIST);
		}
		if (frame % 7 == 0)
			HWCL_PredAck (&hwcl_pred, ack - 1, local->velocity, local->origin,
				&flags, 0, realtime, HWCL_PRED_SNAP_DIST);
	}
	reach = HWCL_PredReach (&hwcl_pred);
	calls = 0;
	if (setjmp (recovery)) {
		jumps++;
		return;
	}
	HWCL_PredictFrame ();
	HWCL_PredictUsercmd (&single, frame & 3, frame & 255);
}

static void session (void)
{
	static snapshot_t snapshot;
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
		observations = FNV_OFFSET;
		tick ();
		save (&snapshot);
		printf ("frame %d %.0f %d %016" PRIx64 " %016" PRIx64 "\n",
			frame, reach, calls, digest (FNV_OFFSET, &hwcl_pred, sizeof(hwcl_pred)),
			digest (observations, &snapshot, sizeof(snapshot)));
		total += calls;
	}
	CHECK (jumps == 2);
	fprintf (stderr, "HW prediction: %d frames, %d pmove inputs, %d callback recoveries\n",
		frame, total, jumps);
}

static double benchmark (void)
{
	clock_t start = clock ();
	for (int i = 0; i < 5000; i++) {
		calls = 0;
		HWCL_PredictFrame ();
	}
	CHECK (calls == 8);
	return 1e9 * (clock () - start) / CLOCKS_PER_SEC / 5000;
}

static void exercise (const char *implementation)
{
	wire ();
	selection ();
	scene ();
	session ();
	/* A steady 7-command round trip plus the render remainder. */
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
	fprintf (stderr, "HW prediction frame: %s %.0f ns\n", implementation, benchmark ());
}
