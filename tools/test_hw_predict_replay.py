#!/usr/bin/env python3
"""HexenWorld prediction replays every unacknowledged command (GitHub #650).

HWCL_PredictUsercmd seeded pmove from the last server record for the local
player and ran the one command being sent.  The record only changes when a
packet arrives, so the camera moved in steps at packet arrival, about one
round trip behind, and stood still on the frames between.  Floor movement
read as stutter.

engine/hexen2/cl_hw_predict.inc now keeps the sent commands in a ring keyed
on the netchan outgoing sequence, takes the server's record together with the
netchan ack it arrived under, re-runs every newer command from it each
rendered frame, adds the newest command's input for the part of a tick the
frame is into, and blends corrections out over hw_predict_smooth seconds.

This compiles the .inc as is (hwcl_usercmd_t lifted from cl_hw.c) against a
simulated session -- a client at 144 fps sending 72 Hz commands plus the
empty netchan packets HWCL_Frame sends, a server running each command it
receives and answering at 72 Hz, 50 ms each way -- with a deterministic stand-in
for PlayerMove, and checks:

  * the bug: the old single-step model holds still on most frames of a
    constant-speed walk and trails the replay by about a round trip;
  * the replay draws a new position every frame, at the walk speed, and with
    identical physics its post-ack error is the protocol's 1/8-unit coord
    rounding (of the seed and of the record) and nothing more;
  * a command the server never ran is corrected by the next ack, and the
    blend spreads it over frames (unsmoothed, the same frame jumps);
  * a teleport (error over 64 units) and a respawn snap instead of blending;
  * a state that acks the same command twice is not counted twice;
  * acks that land on an empty keepalive packet still split the ring right;
  * no ack yet, or a ring overrun past the ack, returns -1 (the caller's
    single-step fallback), and a stale ack is ignored;
  * SV_RunCmd's chop of msec > 50 is mirrored (recursive halves, odd
    milliseconds lost, impulse on the first piece only);
  * irregular server sends that land several acks in one frame count each
    correction once (three acks after a lost command: offset 1.0, no move);
  * a choked tick (nothing sent) never steps the drawn player backwards;
  * a closed door both sides know stops the drawn player within 2 units of
    its face at 50 and 100 ms round trips, through HWCL_PredSelectSolids
    (and a client that ignores it is seen drawing past it);
  * a solid only the server knows makes the replay stand down to the single
    step after three bad acks, and it stays down while the errors last;
  * hw_predict 0 is the pre-#650 single step exactly;
  * the ring holds commands as MSG_ReadUsercmd decodes them (moves in steps
    of four, clamped; angles as signed Angle16), and the first ack after a
    reset seeds oldbuttons from a held jump or the caller's value;
  * the decay: time constant 0 snaps, tau seconds leaves 1/e.

and pins the wiring in cl_hw.c and host.c (source checks): the ack comes from
hwcl_netchan.incoming_acknowledged, a command is recorded under the sequence
it was transmitted with and only if it left, the replay runs in
HWCL_ApplyState before the predicted origin is re-applied, the ring is reset
on disconnect, svc_serverdata and "changing", the chop threshold matches
the server's C replay oracle, pmove.angles is the command's angles, host.c publishes
the tick remainder the partial step reads, PlayerMove gets the frame's
physents (brush models and living players), the fallback is the old single
step for our own player only, chokes reach the ring, and the wire encoders
and msg_io.c's decoder still agree.

Stock python3 and a C compiler; compatibility.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CLHW = ROOT / "engine/hexen2/cl_hw.c"
INC = ROOT / "engine/hexen2/cl_hw_predict.inc"
HOST = ROOT / "engine/hexen2/host.c"
SVUSER = ROOT / "engine/rust/sv_user_hw/tests/sv_user_replay.c"
MSGIO = ROOT / "engine/h2shared/msg_io.c"

PRELUDE = r'''
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
typedef float vec_t;
typedef vec_t vec3_t[3];
#define VectorCopy(a,b)		((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define VectorSubtract(a,b,c)	((c)[0] = (a)[0] - (b)[0], (c)[1] = (a)[1] - (b)[1], (c)[2] = (a)[2] - (b)[2])
#define VectorClear(a)		((a)[0] = (a)[1] = (a)[2] = 0)
#define VectorLength(a)		sqrt ((a)[0] * (a)[0] + (a)[1] * (a)[1] + (a)[2] * (a)[2])
'''

HARNESS = r'''
static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf ("FAIL line %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); failures++; } } while (0)

/* ---- a deterministic stand-in for PlayerMove ----
 * forwardmove is the x speed in units/s, applied over cmd->msec; the
 * velocity is carried; button 2 (jump) sets oldbuttons as pmove does.  A
 * solid in the world stops the player 16 units (the box half-width) short
 * of its near face, the way a door does. */
typedef struct { const hwcl_pred_solid_t *solids; int n; const int *pick; } world_t;
static int step_calls, step_msec[64], step_impulse[64];
static void fake_step (hwcl_pred_state_t *s, const hwcl_pred_flags_t *f,
		const hwcl_usercmd_t *cmd, void *ctx)
{
	const world_t *w = ctx;
	int i;

	if (step_calls < 64)
	{
		step_msec[step_calls] = cmd->msec;
		step_impulse[step_calls] = cmd->impulse;
	}
	step_calls++;
	if (f->dead)
		return;
	s->velocity[0] = (float)cmd->forwardmove;
	s->origin[0] += s->velocity[0] * cmd->msec * 0.001f;
	for (i = 0; w && i < w->n; i++)
	{
		const hwcl_pred_solid_t *so = &w->solids[w->pick ? w->pick[i] : i];
		float face = so->absmin[0] - 16;
		if (s->origin[0] > face && s->origin[0] - s->velocity[0] * cmd->msec * 0.001f <= face + 0.001f)
		{
			s->origin[0] = face;
			s->velocity[0] = 0;
		}
	}
	s->oldbuttons = cmd->buttons & 2;
	s->onground = true;
}

/* MSG_WriteCoord: 1/8 unit; velocity is a short */
static float qcoord (float v) { return (float)floor (v * 8.0 + 0.5) / 8.0f; }

static unsigned rng = 12345;
static unsigned lcg (void) { rng = rng * 1103515245u + 12345u; return (rng >> 16) & 0x7fff; }

/* ---- a session ---- */
#define US		1000000LL
#define MAXPK		16384
typedef struct { long long arrive; int seq; int has_cmd; hwcl_usercmd_t cmd; } uppk_t;
typedef struct { long long arrive; int ack; vec3_t origin, velocity; int dead; } downpk_t;

typedef struct
{
	/* knobs */
	int		speed;		/* forwardmove */
	long long	latency;	/* one way, microseconds */
	int		drop_every;	/* the server never gets every Nth command */
	int		choke_every;	/* every Nth tick is choked: nothing sent */
	int		irregular;	/* server sends at random 0-20 ms intervals */
	long long	teleport_at;	/* server moves the player +500 x then */
	long long	die_at, respawn_at;
	float		door_x;		/* a solid both sides know; 0 none */
	float		wall_x;		/* a solid only the server knows; 0 none */
	int		client_ignores_door;	/* mutation probe for the harness itself */
	double		tau;		/* hw_predict_smooth */
	int		empty_packets;	/* HWCL_Frame's keepalive each frame */
	int		replay;		/* 0: hw_predict 0, the single step */
	long long	duration;

	/* results */
	int		frames;
	int		still_frames;	/* drawn x did not move */
	double		max_step_dev;	/* max |frame step - speed*dt| */
	double		max_back;	/* largest backwards frame step */
	double		max_err;	/* post-ack error, measured */
	int		errs;
	int		multi_ack_frames;	/* frames that parsed 2+ acks */
	double		lag_sum;	/* truth x - drawn x, summed */
	int		fallbacks;
	double		final_drawn, final_truth;
	double		max_offset;
	double		max_past_door;	/* drawn beyond the door/wall face, steady state */
	int		clamped_frames;
	double		single_mismatch;	/* hw_predict 0 vs the pre-#650 single step */
} session_t;

static hwcl_predict_t pr;
static uppk_t up[MAXPK];
static downpk_t down[MAXPK];

static void run_session (session_t *S)
{
	const long long frame_dt = US / 144, tick = US / 72;
	long long now, accum = 0, next_sv_send = 3000;
	int nup = 0, nup_done = 0, ndown = 0, ndown_done = 0;
	int out_seq = 1, sv_incoming = 0, cmd_packets = 0, ticks = 0;
	hwcl_pred_state_t sv;		/* authoritative */
	hwcl_pred_state_t record;	/* the newest server record the client has */
	hwcl_pred_flags_t flags;
	hwcl_usercmd_t last;
	hwcl_pred_solid_t sv_solids[2], cl_solids[1];
	int n_sv = 0, n_cl = 0, pick[8];
	world_t sv_world, cl_world;
	double prev_drawn = 0;
	int have_prev = 0;
	int sv_dead = 0;
	int legacy_oldbuttons = 0;

	HWCL_PredReset (&pr);
	memset (&sv, 0, sizeof(sv));
	memset (&record, 0, sizeof(record));
	memset (&flags, 0, sizeof(flags));
	flags.hasted = 1;
	memset (&last, 0, sizeof(last));
	memset (sv_solids, 0, sizeof(sv_solids));
	memset (cl_solids, 0, sizeof(cl_solids));
	if (S->door_x)
	{
		sv_solids[n_sv].info = 100;
		sv_solids[n_sv].absmin[0] = S->door_x; sv_solids[n_sv].absmax[0] = S->door_x + 8;
		sv_solids[n_sv].absmin[1] = sv_solids[n_sv].absmin[2] = -64;
		sv_solids[n_sv].absmax[1] = sv_solids[n_sv].absmax[2] = 64;
		cl_solids[n_cl++] = sv_solids[n_sv++];
	}
	if (S->wall_x)
	{
		sv_solids[n_sv].info = 101;
		sv_solids[n_sv].absmin[0] = S->wall_x; sv_solids[n_sv].absmax[0] = S->wall_x + 8;
		sv_solids[n_sv].absmin[1] = sv_solids[n_sv].absmin[2] = -64;
		sv_solids[n_sv].absmax[1] = sv_solids[n_sv].absmax[2] = 64;
		n_sv++;
	}
	sv_world.solids = sv_solids; sv_world.n = n_sv; sv_world.pick = NULL;
	S->frames = S->still_frames = S->errs = S->fallbacks = S->multi_ack_frames = S->clamped_frames = 0;
	S->max_step_dev = S->max_back = S->max_err = S->lag_sum = S->max_offset = 0;
	S->max_past_door = -1e9;
	S->single_mismatch = 0;

	for (now = frame_dt; now <= S->duration; now += frame_dt)
	{
		hwcl_pred_state_t base, drawn;
		double drawn_x;
		int ran, acks_this_frame = 0;
		float face = S->door_x ? S->door_x - 16 : (S->wall_x ? S->wall_x - 16 : 0);

		/* the server: commands that have arrived, then its sends */
		while (nup_done < nup && up[nup_done].arrive <= now)
		{
			uppk_t *p = &up[nup_done++];
			if (p->has_cmd && !sv_dead)
				HWCL_PredRunCmd (&sv, &flags, &p->cmd, fake_step, &sv_world);
			sv_incoming = p->seq;
		}
		if (S->teleport_at && now >= S->teleport_at)
		{
			sv.origin[0] += 500;
			S->teleport_at = 0;
		}
		if (S->die_at && now >= S->die_at) { sv_dead = 1; S->die_at = 0; }
		if (S->respawn_at && now >= S->respawn_at) { sv_dead = 0; sv.origin[0] -= 40; S->respawn_at = 0; }
		while (now >= next_sv_send)
		{
			downpk_t *d = &down[ndown++];
			d->arrive = next_sv_send + S->latency;
			d->ack = sv_incoming;
			d->origin[0] = qcoord (sv.origin[0]); d->origin[1] = d->origin[2] = 0;
			d->velocity[0] = (float)(int)sv.velocity[0]; d->velocity[1] = d->velocity[2] = 0;
			d->dead = sv_dead;
			next_sv_send += S->irregular ? (long long)(lcg () % 20000) : US / 72;
		}

		/* the client: CL_SendCmd at the tick rate, before reading */
		accum += frame_dt;
		while (accum >= tick)
		{
			hwcl_usercmd_t c, sent;
			accum -= tick;
			ticks++;
			memset (&c, 0, sizeof(c));
			c.forwardmove = S->speed;
			c.msec = 14;
			c.angles[1] = 90.003f;
			last = c;
			if (S->choke_every && ticks % S->choke_every == 0)
			{
				HWCL_PredChoke (&pr);
				continue;
			}
			HWCL_PredWireCmd (&c, &sent);
			cmd_packets++;
			if (!(S->drop_every && cmd_packets % S->drop_every == 0))
			{
				uppk_t *p = &up[nup++];
				p->arrive = now + S->latency; p->seq = out_seq; p->has_cmd = 1; p->cmd = sent;
			}
			HWCL_PredRecord (&pr, out_seq, &sent);
			out_seq++;
		}
		/* HWCL_Frame: parse, then the keepalive */
		while (ndown_done < ndown && down[ndown_done].arrive <= now)
		{
			downpk_t *d = &down[ndown_done++];
			hwcl_pred_flags_t f = flags;
			f.dead = d->dead;
			acks_this_frame++;
			if (HWCL_PredAck (&pr, d->ack, d->origin, d->velocity, &f, 0, now / (double)US, HWCL_PRED_SNAP_DIST))
			{
				double e = fabs (pr.error[0]);
				if (e > S->max_err)
					S->max_err = e;
				S->errs++;
			}
			VectorCopy (d->origin, record.origin);
			VectorCopy (d->velocity, record.velocity);
		}
		if (acks_this_frame > 1)
			S->multi_ack_frames++;
		if (S->empty_packets)
		{
			uppk_t *p = &up[nup++];
			p->arrive = now + S->latency; p->seq = out_seq++; p->has_cmd = 0;
		}

		/* HWCL_ApplyState: what the client knows of the world, then the replay */
		cl_world.solids = cl_solids;
		cl_world.pick = pick;
		cl_world.n = S->client_ignores_door ? 0 :
			HWCL_PredSelectSolids (cl_solids, n_cl, pr.ack_state.origin, HWCL_PredReach (&pr), 8, pick);
		ran = -1;
		if (S->replay)
			ran = HWCL_PredReplay (&pr, fake_step, &cl_world, &base);
		if (S->replay && ran >= 0 && !HWCL_PredClamped (&pr, now / (double)US))
		{
			HWCL_PredPartial (&pr, &base, (int)((accum + 500) / 1000), fake_step, &cl_world, &drawn);
			HWCL_PredDecay (&pr, frame_dt / (double)US, S->tau);
			drawn_x = drawn.origin[0] + pr.offset[0];
		}
		else
		{
			/* HWCL_PredictUsercmd: the single step, world only */
			hwcl_pred_state_t s, ref;
			int oldbuttons_before = legacy_oldbuttons;
			if (S->replay && ran < 0)
				S->fallbacks++;
			if (S->replay && ran >= 0)
			{
				S->clamped_frames++;
				HWCL_PredSnap (&pr);
			}
			HWCL_PredSingle (record.origin, record.velocity, legacy_oldbuttons, &flags, &last, fake_step, NULL, &s);
			legacy_oldbuttons = s.oldbuttons;
			drawn_x = s.origin[0];
			/* the pre-#650 HWCL_PredictUsercmd, written out */
			memset (&ref, 0, sizeof(ref));
			VectorCopy (record.origin, ref.origin);
			VectorCopy (record.velocity, ref.velocity);
			ref.oldbuttons = oldbuttons_before;
			fake_step (&ref, &flags, &last, NULL);
			if (fabs (ref.origin[0] - s.origin[0]) > S->single_mismatch)
				S->single_mismatch = fabs (ref.origin[0] - s.origin[0]);
		}
		if (fabs (pr.offset[0]) > S->max_offset)
			S->max_offset = fabs (pr.offset[0]);

		/* measured over the steady walk: after start-up, away from events */
		if (have_prev && now > 400000)
		{
			double stepx = drawn_x - prev_drawn;
			double dev = fabs (stepx - S->speed * (frame_dt / (double)US));
			S->frames++;
			if (fabs (stepx) < 1e-4)
				S->still_frames++;
			if (dev > S->max_step_dev)
				S->max_step_dev = dev;
			if (-stepx > S->max_back)
				S->max_back = -stepx;
		}
		if (face && now > S->duration / 2 && drawn_x - face > S->max_past_door)
			S->max_past_door = drawn_x - face;
		S->lag_sum += (cmd_packets * 14 * 0.001 * S->speed) - drawn_x;
		prev_drawn = drawn_x;
		have_prev = 1;
		S->final_drawn = drawn_x;
		S->final_truth = sv.origin[0];
	}
}

static session_t base_session (void)
{
	session_t S;
	memset (&S, 0, sizeof(S));
	S.speed = 320;
	S.latency = 50000;
	S.tau = 0.1;
	S.empty_packets = 1;
	S.replay = 1;
	S.duration = 3 * US;
	return S;
}

int main (void)
{
	session_t S, L, D, R, T, Z, I, C, M;
	hwcl_pred_state_t st;
	hwcl_pred_flags_t f;
	hwcl_usercmd_t c, w;
	vec3_t o = {0, 0, 0}, v = {0, 0, 0};
	int i, rtt;

	/* 1. the bug, in the old single-step model (hw_predict 0) */
	L = base_session ();
	L.replay = 0;
	run_session (&L);
	CHECK (L.still_frames * 3 > L.frames,
		"the old single-step model should stand still on most frames (%d of %d)",
		L.still_frames, L.frames);
	CHECK (L.single_mismatch == 0, "hw_predict 0 must be the pre-#650 single step exactly (off by %g)", L.single_mismatch);

	/* 2. the replay: moves every frame, at the walk speed, error = quantisation */
	S = base_session ();
	run_session (&S);
	CHECK (S.fallbacks < 30, "replay should be up within a round trip (%d fallback frames)", S.fallbacks);
	CHECK (S.still_frames == 0, "replay: %d of %d frames did not move", S.still_frames, S.frames);
	CHECK (S.max_step_dev < 0.25, "replay: a frame stepped %.3f units off the walk speed", S.max_step_dev);
	CHECK (S.errs > 100, "replay: only %d acks measured an error", S.errs);
	/* the seed and the measured record are each rounded to 1/8 unit */
	CHECK (S.max_err <= 0.1251, "replay: post-ack error %.4f beyond two 1/16-unit coord roundings", S.max_err);
	CHECK (S.lag_sum / 432.0 < L.lag_sum / 432.0 - 25.0,
		"replay should trail the sent commands by far less than the old model (%.1f vs %.1f)",
		S.lag_sum / 432.0, L.lag_sum / 432.0);
	CHECK (S.clamped_frames == 0, "a clean walk never stands the replay down (%d frames)", S.clamped_frames);

	/* 3. a command the server never ran: corrected, and blended */
	D = base_session ();
	D.drop_every = 37;
	run_session (&D);
	CHECK (D.max_err > 4.0 && D.max_err < 5.0,
		"a dropped 14 ms command at 320 u/s is a 4.48-unit error (got %.3f)", D.max_err);
	CHECK (D.max_step_dev < 1.6, "smoothed: a correction jumped %.3f units in one frame", D.max_step_dev);
	Z = D;
	Z.tau = 0;
	run_session (&Z);
	CHECK (Z.max_step_dev > 4.0, "unsmoothed (hw_predict_smooth 0) the same correction is one jump (%.3f)", Z.max_step_dev);
	CHECK (Z.max_offset == 0, "hw_predict_smooth 0 never holds an offset (%.3f)", Z.max_offset);
	CHECK (fabs (D.final_drawn - Z.final_drawn) < 0.5,
		"the blend converges to the same place (%.3f vs %.3f)", D.final_drawn, Z.final_drawn);

	/* 4. irregular acks (often several in one frame) plus lost commands:
	 * each correction counted once, so the blend stays as smooth */
	I = base_session ();
	I.irregular = 1;
	I.drop_every = 37;
	run_session (&I);
	CHECK (I.multi_ack_frames > 50, "the irregular server should land 2+ acks in a frame often (%d)", I.multi_ack_frames);
	CHECK (I.max_err > 4.0 && I.max_err < 5.0, "irregular acks: one lost command is one 4.48-unit error (got %.3f)", I.max_err);
	CHECK (I.max_offset < 5.0, "irregular acks: offset %.2f, a correction was counted twice", I.max_offset);
	CHECK (I.max_step_dev < 1.6, "irregular acks: a correction jumped %.3f units in one frame", I.max_step_dev);
	CHECK (I.clamped_frames == 0, "isolated lost commands never stand the replay down (%d)", I.clamped_frames);

	/* 5. chokes: a tick that sends nothing never moves the player backwards */
	C = base_session ();
	C.choke_every = 5;
	run_session (&C);
	CHECK (C.max_back < 0.02, "a choked tick stepped the drawn player %.3f units backwards", C.max_back);
	CHECK (C.max_err <= 0.1251, "a choked tick is not an error (got %.3f)", C.max_err);

	/* 6. a closed door ahead, both sides know it: the drawn player stops at
	 * its face, at 50 and 100 ms round trips */
	for (rtt = 50; rtt <= 100; rtt += 50)
	{
		session_t W = base_session ();
		W.latency = rtt * 500LL;
		W.door_x = 400;
		run_session (&W);
		CHECK (W.max_past_door < 2.0 && W.max_past_door > -2.0,
			"RTT %d ms: drawn %.2f units from the door face once at it", rtt, W.max_past_door);
		CHECK (W.clamped_frames == 0, "RTT %d ms: a known door never stands the replay down", rtt);
	}
	/* and the harness can see the bug: a client that ignores the door */
	M = base_session ();
	M.latency = 50000;
	M.door_x = 400;
	M.client_ignores_door = 1;
	run_session (&M);
	CHECK (M.max_past_door > 2.0, "probe: ignoring the door should draw past it (%.2f)", M.max_past_door);

	/* 7. a solid only the server knows: after a few bad acks the replay
	 * stands down to the single step instead of drawing through it */
	M = base_session ();
	M.latency = 50000;
	M.wall_x = 400;
	run_session (&M);
	CHECK (M.clamped_frames > 100, "an unknown wall should clamp to the single step (%d frames)", M.clamped_frames);
	CHECK (M.max_past_door < 5.0, "clamped: drawn %.2f units past the wall (one command is 4.48)", M.max_past_door);

	/* 8. teleport snaps */
	T = base_session ();
	T.teleport_at = 1500000;
	run_session (&T);
	CHECK (T.max_offset < HWCL_PRED_SNAP_DIST, "a teleport must snap, not blend (offset %.1f)", T.max_offset);
	CHECK (fabs (T.final_drawn - T.final_truth) < 64, "after the teleport the drawn origin is the new place (%.1f, truth %.1f)",
		T.final_drawn, T.final_truth);

	/* 9. respawn snaps even for a move a blend would take */
	R = base_session ();
	R.die_at = 1000000;
	R.respawn_at = 1600000;
	R.duration = 1600000 + 50000 + 20000;	/* just past the respawn's ack */
	run_session (&R);
	CHECK (fabs (pr.offset[0]) < 0.5, "respawn left a %.2f-unit offset to blend", pr.offset[0]);
	CHECK (R.max_err > 30, "the session saw the 40-unit respawn move as an error (%.1f)", R.max_err);

	/* 10. unit checks on the ring */
	HWCL_PredReset (&pr);
	memset (&f, 0, sizeof(f));
	f.hasted = 1;
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == -1, "no ack: -1");
	memset (&c, 0, sizeof(c));
	c.forwardmove = 100;
	c.msec = 10;
	for (i = 1; i <= 5; i++)
		HWCL_PredRecord (&pr, i * 2, &c);	/* odd sequences are empty packets */
	HWCL_PredAck (&pr, 0, o, v, &f, 0, 0, 64);
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == 5, "ack 0 replays all 5");
	CHECK (fabs (st.origin[0] - 5.0) < 1e-4, "5 x 10 ms at 100 u/s is 5 units (%.4f)", st.origin[0]);
	o[0] = 3.0f; v[0] = 100;
	CHECK (HWCL_PredAck (&pr, 7, o, v, &f, 0, 0, 64), "ack 7 (an empty packet) measures against command 6");
	CHECK (fabs (pr.error[0]) < 1e-4, "commands 2,4,6 predicted 3.0 exactly (err %.4f)", pr.error[0]);
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == 2, "ack 7 leaves commands 8 and 10");
	/* the same command acked again with the server 1 unit further: only that unit */
	o[0] = 4.0f;
	HWCL_PredAck (&pr, 7, o, v, &f, 0, 0, 64);
	CHECK (fabs (fabs (pr.offset[0]) - 1.0) < 1e-4, "a repeat ack adds only what moved since (offset %.4f)", pr.offset[0]);
	HWCL_PredAck (&pr, 7, o, v, &f, 0, 0, 64);
	CHECK (fabs (fabs (pr.offset[0]) - 1.0) < 1e-4, "the same state twice adds nothing (offset %.4f)", pr.offset[0]);
	CHECK (!HWCL_PredAck (&pr, 5, o, v, &f, 0, 0, 64) && pr.ack == 7, "a stale ack is ignored");

	/* the server lost command 1; acks for 2, 3 and 4 land in one frame,
	 * before any replay: the error is counted once and nothing moves */
	HWCL_PredReset (&pr);
	o[0] = 0; v[0] = 0;
	HWCL_PredAck (&pr, 0, o, v, &f, 0, 0, 64);
	for (i = 1; i <= 4; i++)
		HWCL_PredRecord (&pr, i, &c);	/* 1 unit each */
	HWCL_PredReplay (&pr, fake_step, NULL, &st);
	{
		double before = st.origin[0] + pr.offset[0];
		for (i = 2; i <= 4; i++)
		{
			o[0] = (float)(i - 1); v[0] = 100;
			HWCL_PredAck (&pr, i, o, v, &f, 0, 0, 64);
		}
		CHECK (fabs (pr.offset[0] - 1.0) < 1e-4, "three acks in one frame: offset %.4f, want 1.0", pr.offset[0]);
		HWCL_PredReplay (&pr, fake_step, NULL, &st);
		CHECK (fabs (st.origin[0] + pr.offset[0] - before) < 1e-4,
			"three acks in one frame: the drawn player moved %.4f", st.origin[0] + pr.offset[0] - before);
	}

	/* repeated large errors stand the replay down; a clean ack does not */
	HWCL_PredReset (&pr);
	o[0] = 0; v[0] = 0;
	HWCL_PredAck (&pr, 0, o, v, &f, 0, 10.0, 64);
	for (i = 1; i <= 6; i++)
		HWCL_PredRecord (&pr, i, &c);
	for (i = 1; i <= 3; i++)
	{
		HWCL_PredReplay (&pr, fake_step, NULL, &st);
		o[0] = -20.0f * i;	/* the server keeps the player well behind */
		HWCL_PredAck (&pr, i, o, v, &f, 0, 10.0 + i * 0.01, 64);
		CHECK ((i < 3) == !HWCL_PredClamped (&pr, 10.0 + i * 0.01),
			"clamp after exactly %d bad acks (ack %d)", HWCL_PRED_BAD_STREAK, i);
	}
	CHECK (!HWCL_PredClamped (&pr, 10.03 + HWCL_PRED_CLAMP_TIME + 0.01), "the clamp expires");

	/* oldbuttons: the first ack after a reset seeds from what we know */
	HWCL_PredReset (&pr);
	c.buttons = 2;
	HWCL_PredRecord (&pr, 1, &c);
	HWCL_PredAck (&pr, 1, o, v, &f, 0, 0, 64);
	CHECK (pr.ack_state.oldbuttons == 2, "a held jump in the acked, never-predicted command seeds oldbuttons");
	HWCL_PredReset (&pr);
	HWCL_PredAck (&pr, 1, o, v, &f, 2, 0, 64);
	CHECK (pr.ack_state.oldbuttons == 2, "with no command acked, the caller's oldbuttons carries over");
	c.buttons = 0;

	/* overrun: more unacked commands than the ring holds */
	HWCL_PredReset (&pr);
	o[0] = 0;
	HWCL_PredAck (&pr, 0, o, v, &f, 0, 0, 64);
	for (i = 1; i <= HWCL_PRED_RING + 3; i++)
		HWCL_PredRecord (&pr, i, &c);
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == -1, "ring overrun past the ack: -1");
	HWCL_PredAck (&pr, 10, o, v, &f, 0, 0, 64);
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == HWCL_PRED_RING + 3 - 10,
		"an ack inside the ring replays from it");

	/* the wire: MSG_ReadUsercmd's view of a command */
	memset (&c, 0, sizeof(c));
	c.forwardmove = 201; c.sidemove = 600; c.upmove = -700;
	c.angles[0] = -12.3456f; c.angles[1] = 359.999f; c.angles[2] = 0;
	HWCL_PredWireCmd (&c, &w);
	CHECK (w.forwardmove == 200 && w.sidemove == 508 && w.upmove == -512,
		"moves go as char * 4, clamped (%d %d %d)", w.forwardmove, w.sidemove, w.upmove);
	CHECK (fabs (w.angles[0] - (float)(short)(int)(-12.3456f * 65536.0f / 360.0f - 0.5f) * 360.0f / 65536.0f) < 1e-6,
		"pitch is a signed Angle16 (%f)", w.angles[0]);
	CHECK (fabs (w.angles[1]) < 0.01f, "yaw 359.999 wraps to a short near 0 (%f)", w.angles[1]);

	/* the solids: within reach, nearest first, capped */
	{
		hwcl_pred_solid_t so[5];
		int out[5], n;
		vec3_t ctr = {0, 0, 0};
		memset (so, 0, sizeof(so));
		for (i = 0; i < 5; i++)
		{
			so[i].info = i;
			so[i].absmin[0] = 100.0f * (4 - i) + 10; so[i].absmax[0] = so[i].absmin[0] + 8;
			so[i].absmin[1] = so[i].absmin[2] = -8; so[i].absmax[1] = so[i].absmax[2] = 8;
		}
		n = HWCL_PredSelectSolids (so, 5, ctr, 256, 5, out);
		CHECK (n == 3 && out[0] == 4 && out[1] == 3 && out[2] == 2,
			"within 256: the three nearest, nearest first (%d: %d %d %d)", n, out[0], out[1], out[2]);
		n = HWCL_PredSelectSolids (so, 5, ctr, 1000, 2, out);
		CHECK (n == 2 && out[0] == 4 && out[1] == 3, "capped at max, keeping the nearest (%d: %d %d)", n, out[0], out[1]);
	}

	/* SV_RunCmd's chop */
	HWCL_PredReset (&pr);
	memset (&st, 0, sizeof(st));
	memset (&c, 0, sizeof(c));
	c.forwardmove = 100;
	c.msec = 120; c.impulse = 7;
	step_calls = 0;
	HWCL_PredRunCmd (&st, &f, &c, fake_step, NULL);
	CHECK (step_calls == 4 && step_msec[0] == 30 && step_msec[1] == 30 && step_msec[2] == 30 && step_msec[3] == 30,
		"120 ms: 4 x 30 as SV_RunCmd recurses (%d calls: %d %d %d %d)", step_calls,
		step_msec[0], step_msec[1], step_msec[2], step_msec[3]);
	CHECK (step_impulse[0] == 7 && !step_impulse[1] && !step_impulse[2] && !step_impulse[3],
		"impulse only on the first piece");
	c.msec = 255;
	step_calls = 0;
	HWCL_PredRunCmd (&st, &f, &c, fake_step, NULL);
	{
		int sum = 0;
		for (i = 0; i < step_calls; i++)
			sum += step_msec[i];
		/* 255 -> 127+127 -> 4 x 63 -> 8 x 31, exactly as SV_RunCmd recurses */
		CHECK (step_calls == 8 && sum == 248, "255 ms runs 8 x 31 = 248 as on the server, got %d in %d", sum, step_calls);
		for (i = 0; i < step_calls; i++)
			CHECK (step_msec[i] <= HWCL_PRED_MAX_MSEC, "no piece over 50 ms");
	}
	c.msec = 50;
	step_calls = 0;
	HWCL_PredRunCmd (&st, &f, &c, fake_step, NULL);
	CHECK (step_calls == 1, "50 ms is not chopped");

	/* decay */
	pr.offset[0] = 10;
	HWCL_PredDecay (&pr, 0.1, 0.1);
	CHECK (fabs (pr.offset[0] - 10 * exp (-1.0)) < 1e-3, "tau seconds leaves 1/e (%.4f)", pr.offset[0]);
	HWCL_PredDecay (&pr, 0.01, 0);
	CHECK (pr.offset[0] == 0, "time constant 0 snaps");

	printf ("old model still %d/%d frames, lag %.1f; replay still %d/%d, max step dev %.3f, "
		"post-ack err max %.4f over %d acks, lag %.1f; dropped cmd err %.2f, smoothed step %.2f vs %.2f snapped; "
		"irregular acks %d multi-ack frames, offset max %.2f; choke max back %.3f; unknown wall %.2f past after clamp\n",
		L.still_frames, L.frames, L.lag_sum / 432.0, S.still_frames, S.frames, S.max_step_dev,
		S.max_err, S.errs, S.lag_sum / 432.0, D.max_err, D.max_step_dev, Z.max_step_dev,
		I.multi_ack_frames, I.max_offset, C.max_back, M.max_past_door);
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def usercmd_typedef(src):
    m = re.search(r"^typedef struct\n\{\n\tvec3_t angles;\n.*?^\} hwcl_usercmd_t;", src, re.S | re.M)
    if not m:
        raise ValueError("hwcl_usercmd_t typedef not found in cl_hw.c")
    return m.group(0) + "\n"


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def source_checks(clhw, inc, host, svuser, msgio):
    errs = []
    if "move->forwardmove = MSG_ReadChar () * 4;" not in msgio or "return MSG_ReadShort() * (360.0f/65536.0f);" not in msgio:
        errs.append("MSG_ReadUsercmd's decoding changed: HWCL_PredWireCmd must follow it")
    ack = re.search(r"HWCL_PredAck \(&hwcl_pred, hwcl_netchan\.incoming_acknowledged,", clhw)
    if not ack:
        errs.append("cl_hw.c must ack the local player's record with hwcl_netchan.incoming_acknowledged")
    try:
        ppi = function_body(clhw, "HWCL_ParsePlayerInfo")
        if "HWCL_PredAck" not in ppi or "playernum == hwcl_playernum" not in ppi:
            errs.append("HWCL_ParsePlayerInfo must ack only the local player's record")
        send = function_body(clhw, "HWCL_SendCmd")
        if not re.search(r"sequence = hwcl_netchan\.outgoing_sequence;\n(?:\t/\*.*\n(?:\t \*.*\n)*)?"
                         r"\tif \(HWNetchan_Transmit \(&hwcl_netchan, buf\.cursize, buf\.data\)\)\n\t\{\n"
                         r"\t\thwcl_usercmd_t sent;\n\n\t\tHWCL_PredWireCmd \(&current, &sent\);\n"
                         r"\t\tHWCL_PredRecord \(&hwcl_pred, sequence, &sent\);", send):
            errs.append("HWCL_SendCmd must record the command as the server decodes it, under the sequence it was "
                        "transmitted with, only if it left")
        if not re.search(r"if \(!HWNetchan_CanPacket \(&hwcl_netchan\)\)\n\t\{\n\t\tHWCL_PredChoke \(&hwcl_pred\);\n\t\treturn;", send):
            errs.append("HWCL_SendCmd must tell the ring when a tick is choked")
        if "MSG_WriteShort (buf, HWCL_PredAngle16 (angle));" not in clhw or "return HWCL_PredMoveByte (move);" not in clhw:
            errs.append("HWCL_WriteUsercmd must encode with the .inc's HWCL_PredAngle16 / HWCL_PredMoveByte")
        apply_ = function_body(clhw, "HWCL_ApplyState")
        i = apply_.find("HWCL_PredictFrame ();")
        j = apply_.find("VectorCopy (hwcl_predicted_origin, pent->msg_origins[0]);")
        if i < 0 or j < 0 or i > j:
            errs.append("HWCL_ApplyState must run HWCL_PredictFrame before re-applying the predicted origin")
        if "if (hwcl_predicted_valid && viewentity == hwcl_playernum + 1)" not in apply_:
            errs.append("HWCL_ApplyState must write the predicted origin onto our own player only")
        for fn in ("HWCL_Disconnect", "HWCL_ParseServerData", "HWCL_Changing"):
            if "HWCL_PredReset (&hwcl_pred);" not in function_body(clhw, fn):
                errs.append("%s must reset the prediction ring" % fn)
        step = function_body(clhw, "HWCL_PredStepPmove")
        if "VectorCopy (cmd->angles, pmove.angles);" not in step or "PlayerMove ();" not in step:
            errs.append("HWCL_PredStepPmove must run PlayerMove with the command's angles, as SV_RunCmd does")
        if not re.search(r"pmove\.numphysent = hwcl_pred_numphysents;\n\tmemcpy \(pmove\.physents, hwcl_pred_physents,", step):
            errs.append("HWCL_PredStepPmove must hand PlayerMove the frame's physents, not the world alone")
        solids = function_body(clhw, "HWCL_PredBuildSolids")
        for needle in ("m->type != mod_brush || m->name[0] != '*'", "hwcl_server_state.players[i]",
                       "i == hwcl_playernum", "(1 << 9)", "HWCL_PredSelectSolids (cand, n, center, reach,\n\t\t\tMAX_PHYSENTS - 1, pick);"):
            if needle.replace("\\n", "\n").replace("\\t", "\t") not in solids:
                errs.append("HWCL_PredBuildSolids lost %r" % needle)
        frame = function_body(clhw, "HWCL_PredictFrame")
        for needle in ("HWCL_PredReplay (&hwcl_pred", "HWCL_PredPartial (&hwcl_pred", "host_tick_remainder",
                       "HWCL_PredDecay (&hwcl_pred, host_frametime, hw_predict_smooth.value);",
                       "slot != hwcl_playernum", "HWCL_PredClamped (&hwcl_pred, realtime)",
                       "\t\thwcl_predicted_valid = false;\n"):
            if needle not in frame:
                errs.append("HWCL_PredictFrame lost %r" % needle)
        b = frame.find("HWCL_PredBuildSolids (hwcl_pred.ack_state.origin,")
        r = frame.find("HWCL_PredReplay (&hwcl_pred")
        k = frame.find("HWCL_PredClamped (&hwcl_pred, realtime)")
        if b < 0 or b > r:
            errs.append("HWCL_PredictFrame must build the solids before the replay")
        if k < r:
            errs.append("HWCL_PredictFrame must replay before honouring the clamp, so acks keep measuring")
        fallback = function_body(clhw, "HWCL_PredictUsercmd")
        if "if (hwcl_pred_replay_ok)\n\t\treturn;" not in fallback:
            errs.append("HWCL_PredictUsercmd is the fallback and must stand down while the replay runs")
        if "slot != hwcl_playernum" not in fallback or "HWCL_PredWorldOnly ();" not in fallback or \
                "HWCL_PredSingle (state->origin, state->velocity, hwcl_pmove_oldbuttons," not in fallback or \
                "ucmd.msec = HWCL_FrameMsec (host_frametime);" not in fallback:
            errs.append("HWCL_PredictUsercmd must be the pre-#650 single step (HWCL_PredSingle, world only, "
                        "our own player only)")
        if "hwcl_pmove_oldbuttons, realtime, HWCL_PRED_SNAP_DIST);" not in ppi:
            errs.append("HWCL_ParsePlayerInfo must pass the current oldbuttons and the time to HWCL_PredAck")
        for cv in ('"hw_predict", "1"', '"hw_predict_smooth", "0.1"', '"hw_predict_trace", "0"'):
            if cv not in clhw:
                errs.append("cvar default changed or missing: %s" % cv)
        for cv in ("hw_predict", "hw_predict_smooth", "hw_predict_trace"):
            if "Cvar_RegisterVariable (&%s);" % cv not in clhw:
                errs.append("%s is not registered" % cv)
    except ValueError as e:
        errs.append(str(e))
    m = re.search(r"// chop up very long commands\n\tif \(cmd\.msec > (\d+)\)", svuser)
    n = re.search(r"#define HWCL_PRED_MAX_MSEC\s+(\d+)", inc)
    if not m or not n or m.group(1) != n.group(1):
        errs.append("HWCL_PRED_MAX_MSEC must equal SV_RunCmd's chop threshold")
    # The host tick differential exercises the prediction remainder on
    # accumulated and fixed steps; here check the actual output destination.
    if not re.search(r"Host_PlanTicks \(&phys_accum,[^;]*&host_tick_remainder\);", host):
        errs.append("host.c must publish the tick planner's prediction remainder")
    return errs


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    clhw = CLHW.read_text()
    inc = INC.read_text()
    errs = source_checks(clhw, inc, HOST.read_text(), SVUSER.read_text(), MSGIO.read_text())
    for e in errs:
        print("FAIL: " + e)
    if errs:
        sys.exit(1)
    try:
        src = PRELUDE + usercmd_typedef(clhw) + inc + HARNESS
    except ValueError as e:
        sys.exit("FAIL: %s" % e)
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "h.c"
        c.write_text(src)
        exe = Path(td) / "h"
        r = subprocess.run([cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-o", str(exe), str(c), "-lm"],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: cl_hw_predict.inc does not build against the harness:\n" + r.stderr[-4000:])
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode or "ok" not in r.stdout.splitlines():
            sys.exit("FAIL: HexenWorld prediction:\n" + r.stdout[-4000:])
    info = r.stdout.splitlines()[0]
    print("PASS HexenWorld prediction replays every unacknowledged command (#650): " + info)


if __name__ == "__main__":
    main()
