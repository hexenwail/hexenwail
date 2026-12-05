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
  * the decay: time constant 0 snaps, tau seconds leaves 1/e.

and pins the wiring in cl_hw.c and host.c (source checks): the ack comes from
hwcl_netchan.incoming_acknowledged, a command is recorded under the sequence
it was transmitted with and only if it left, the replay runs in
HWCL_ApplyState before the predicted origin is re-applied, the ring is reset
on disconnect, svc_serverdata and "changing", the chop threshold matches
hwsv's SV_RunCmd, pmove.angles is the command's angles, and host.c publishes
the tick remainder the partial step reads.

Stock python3 and a C compiler; lint.yml.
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
SVUSER = ROOT / "engine/hexenworld/server/sv_user.c"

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
 * velocity is carried; button 2 (jump) sets oldbuttons as pmove does. */
static int step_calls, step_msec[64], step_impulse[64];
static void fake_step (hwcl_pred_state_t *s, const hwcl_pred_flags_t *f,
		const hwcl_usercmd_t *cmd, void *ctx)
{
	(void) ctx;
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
	s->oldbuttons = cmd->buttons & 2;
	s->onground = true;
}

/* MSG_WriteCoord: 1/8 unit; velocity is a short */
static float qcoord (float v) { return (float)floor (v * 8.0 + 0.5) / 8.0f; }

/* ---- a session ---- */
#define US		1000000LL
#define MAXPK		8192
typedef struct { long long arrive; int seq; int has_cmd; hwcl_usercmd_t cmd; } uppk_t;
typedef struct { long long arrive; int ack; vec3_t origin, velocity; int dead; } downpk_t;

typedef struct
{
	/* knobs */
	int		speed;		/* forwardmove */
	long long	latency;	/* one way, microseconds */
	int		drop_every;	/* drop every Nth command packet, 0 none */
	long long	teleport_at;	/* server moves the player +500 x then */
	long long	die_at, respawn_at;
	double		tau;		/* hw_predict_smooth */
	int		empty_packets;	/* HWCL_Frame's keepalive each frame */
	int		replay;		/* 0: the old single-step model */
	long long	duration;

	/* results */
	int		frames;
	int		still_frames;	/* drawn x did not move */
	double		max_step_dev;	/* max |frame step - speed*dt| */
	double		max_err;	/* post-ack error, measured */
	int		errs;
	double		lag_sum;	/* truth x - drawn x, summed */
	int		fallbacks;
	double		final_drawn, final_truth;
	double		max_offset;
} session_t;

static hwcl_predict_t pr;
static uppk_t up[MAXPK];
static downpk_t down[MAXPK];

static void run_session (session_t *S)
{
	const long long frame_dt = US / 144, tick = US / 72, sv_tick = US / 72;
	long long now, accum = 0, next_sv_send = 3000;
	int nup = 0, nup_done = 0, ndown = 0, ndown_done = 0;
	int out_seq = 1, sv_incoming = 0, cmd_packets = 0;
	hwcl_pred_state_t sv;		/* authoritative */
	hwcl_pred_state_t legacy;	/* the old model's latest server record */
	hwcl_pred_flags_t flags;
	hwcl_usercmd_t last;
	double prev_drawn = 0;
	int have_prev = 0;
	int sv_dead = 0;

	HWCL_PredReset (&pr);
	memset (&sv, 0, sizeof(sv));
	memset (&legacy, 0, sizeof(legacy));
	memset (&flags, 0, sizeof(flags));
	flags.hasted = 1;
	memset (&last, 0, sizeof(last));
	S->frames = S->still_frames = S->errs = S->fallbacks = 0;
	S->max_step_dev = S->max_err = S->lag_sum = S->max_offset = 0;

	for (now = frame_dt; now <= S->duration; now += frame_dt)
	{
		hwcl_pred_state_t base, drawn;
		double drawn_x;
		int ran;

		/* the server: commands that have arrived, then its 72 Hz send */
		while (nup_done < nup && up[nup_done].arrive <= now)
		{
			uppk_t *p = &up[nup_done++];
			if (p->has_cmd && !sv_dead)
				fake_step (&sv, &flags, &p->cmd, NULL);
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
			next_sv_send += sv_tick;
		}

		/* the client: CL_SendCmd at the tick rate, before reading */
		accum += frame_dt;
		while (accum >= tick)
		{
			hwcl_usercmd_t c;
			accum -= tick;
			memset (&c, 0, sizeof(c));
			c.forwardmove = S->speed;
			c.msec = 14;
			last = c;
			cmd_packets++;
			if (!(S->drop_every && cmd_packets % S->drop_every == 0))
			{
				uppk_t *p = &up[nup++];
				p->arrive = now + S->latency; p->seq = out_seq; p->has_cmd = 1; p->cmd = c;
			}
			HWCL_PredRecord (&pr, out_seq, &c);
			out_seq++;
		}
		/* HWCL_Frame: parse, then the keepalive */
		while (ndown_done < ndown && down[ndown_done].arrive <= now)
		{
			downpk_t *d = &down[ndown_done++];
			hwcl_pred_flags_t f = flags;
			f.dead = d->dead;
			if (HWCL_PredAck (&pr, d->ack, d->origin, d->velocity, &f, HWCL_PRED_SNAP_DIST))
			{
				double e = fabs (pr.error[0]);
				if (e > S->max_err)
					S->max_err = e;
				S->errs++;
			}
			legacy.origin[0] = d->origin[0];
			legacy.velocity[0] = d->velocity[0];
		}
		if (S->empty_packets)
		{
			uppk_t *p = &up[nup++];
			p->arrive = now + S->latency; p->seq = out_seq++; p->has_cmd = 0;
		}

		/* HWCL_ApplyState */
		if (S->replay)
		{
			ran = HWCL_PredReplay (&pr, fake_step, NULL, &base);
			if (ran < 0)
			{
				S->fallbacks++;
				continue;
			}
			HWCL_PredPartial (&pr, &base, (int)((accum + 500) / 1000), fake_step, NULL, &drawn);
			HWCL_PredDecay (&pr, frame_dt / (double)US, S->tau);
			drawn_x = drawn.origin[0] + pr.offset[0];
		}
		else
		{
			hwcl_pred_state_t s = legacy;
			fake_step (&s, &flags, &last, NULL);
			drawn_x = s.origin[0];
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
		}
		/* truth: where every command sent so far puts the player */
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
	session_t S, L, D, R, T, Z;
	hwcl_pred_state_t st;
	hwcl_pred_flags_t f;
	hwcl_usercmd_t c;
	vec3_t o = {0, 0, 0}, v = {0, 0, 0};
	int i;

	/* 1. the bug, in the old single-step model */
	L = base_session ();
	L.replay = 0;
	run_session (&L);
	CHECK (L.still_frames * 3 > L.frames,
		"the old single-step model should stand still on most frames (%d of %d)",
		L.still_frames, L.frames);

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

	/* 4. teleport snaps */
	T = base_session ();
	T.teleport_at = 1500000;
	run_session (&T);
	CHECK (T.max_offset < HWCL_PRED_SNAP_DIST, "a teleport must snap, not blend (offset %.1f)", T.max_offset);
	CHECK (fabs (T.final_drawn - T.final_truth) < 64, "after the teleport the drawn origin is the new place (%.1f, truth %.1f)",
		T.final_drawn, T.final_truth);

	/* 5. respawn snaps even for a move a blend would take */
	R = base_session ();
	R.die_at = 1000000;
	R.respawn_at = 1600000;
	R.duration = 1600000 + 50000 + 20000;	/* just past the respawn's ack */
	run_session (&R);
	CHECK (fabs (pr.offset[0]) < 0.5, "respawn left a %.2f-unit offset to blend", pr.offset[0]);
	CHECK (R.max_err > 30, "the session saw the 40-unit respawn move as an error (%.1f)", R.max_err);

	/* 6. unit checks on the ring */
	HWCL_PredReset (&pr);
	memset (&f, 0, sizeof(f));
	f.hasted = 1;
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == -1, "no ack: -1");
	memset (&c, 0, sizeof(c));
	c.forwardmove = 100;
	c.msec = 10;
	for (i = 1; i <= 5; i++)
		HWCL_PredRecord (&pr, i * 2, &c);	/* odd sequences are empty packets */
	HWCL_PredAck (&pr, 0, o, v, &f, 64);
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == 5, "ack 0 replays all 5");
	CHECK (fabs (st.origin[0] - 5.0) < 1e-4, "5 x 10 ms at 100 u/s is 5 units (%.4f)", st.origin[0]);
	o[0] = 3.0f; v[0] = 100;
	CHECK (HWCL_PredAck (&pr, 7, o, v, &f, 64), "ack 7 (an empty packet) measures against command 6");
	CHECK (fabs (pr.error[0]) < 1e-4, "commands 2,4,6 predicted 3.0 exactly (err %.4f)", pr.error[0]);
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == 2, "ack 7 leaves commands 8 and 10");
	/* the same command acked again with the server 1 unit further: only that unit */
	o[0] = 4.0f;
	HWCL_PredAck (&pr, 7, o, v, &f, 64);
	CHECK (fabs (pr.offset[0] - 1.0) < 1e-4 || fabs (pr.offset[0] + 1.0) < 1e-4,
		"a repeat ack adds only what moved since (offset %.4f)", pr.offset[0]);
	HWCL_PredAck (&pr, 7, o, v, &f, 64);
	CHECK (fabs (fabs (pr.offset[0]) - 1.0) < 1e-4, "the same state twice adds nothing (offset %.4f)", pr.offset[0]);
	CHECK (!HWCL_PredAck (&pr, 5, o, v, &f, 64) && pr.ack == 7, "a stale ack is ignored");

	/* overrun: more unacked commands than the ring holds */
	HWCL_PredReset (&pr);
	o[0] = 0;
	HWCL_PredAck (&pr, 0, o, v, &f, 64);
	for (i = 1; i <= HWCL_PRED_RING + 3; i++)
		HWCL_PredRecord (&pr, i, &c);
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == -1, "ring overrun past the ack: -1");
	HWCL_PredAck (&pr, 10, o, v, &f, 64);
	CHECK (HWCL_PredReplay (&pr, fake_step, NULL, &st) == HWCL_PRED_RING + 3 - 10,
		"an ack inside the ring replays from it");

	/* SV_RunCmd's chop */
	HWCL_PredReset (&pr);
	memset (&st, 0, sizeof(st));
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
		"post-ack err max %.4f over %d acks, lag %.1f; dropped cmd err %.2f, smoothed step %.2f vs %.2f snapped\n",
		L.still_frames, L.frames, L.lag_sum / 432.0, S.still_frames, S.frames, S.max_step_dev,
		S.max_err, S.errs, S.lag_sum / 432.0, D.max_err, D.max_step_dev, Z.max_step_dev);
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


def source_checks(clhw, inc, host, svuser):
    errs = []
    ack = re.search(r"HWCL_PredAck \(&hwcl_pred, hwcl_netchan\.incoming_acknowledged,", clhw)
    if not ack:
        errs.append("cl_hw.c must ack the local player's record with hwcl_netchan.incoming_acknowledged")
    try:
        ppi = function_body(clhw, "HWCL_ParsePlayerInfo")
        if "HWCL_PredAck" not in ppi or "playernum == hwcl_playernum" not in ppi:
            errs.append("HWCL_ParsePlayerInfo must ack only the local player's record")
        send = function_body(clhw, "HWCL_SendCmd")
        if not re.search(r"sequence = hwcl_netchan\.outgoing_sequence;\n\tHWNetchan_Transmit \(&hwcl_netchan, buf\.cursize, buf\.data\);"
                         r"\n.*\n\tif \(hwcl_netchan\.outgoing_sequence != sequence\)\n\t\tHWCL_PredRecord \(&hwcl_pred, sequence, &current\);", send):
            errs.append("HWCL_SendCmd must record the command under the sequence it was transmitted with, only if it left")
        apply_ = function_body(clhw, "HWCL_ApplyState")
        i = apply_.find("HWCL_PredictFrame ();")
        j = apply_.find("VectorCopy (hwcl_predicted_origin, pent->msg_origins[0]);")
        if i < 0 or j < 0 or i > j:
            errs.append("HWCL_ApplyState must run HWCL_PredictFrame before re-applying the predicted origin")
        for fn in ("HWCL_Disconnect", "HWCL_ParseServerData", "HWCL_Changing"):
            if "HWCL_PredReset (&hwcl_pred);" not in function_body(clhw, fn):
                errs.append("%s must reset the prediction ring" % fn)
        step = function_body(clhw, "HWCL_PredStepPmove")
        if "VectorCopy (cmd->angles, pmove.angles);" not in step or "PlayerMove ();" not in step:
            errs.append("HWCL_PredStepPmove must run PlayerMove with the command's angles, as SV_RunCmd does")
        frame = function_body(clhw, "HWCL_PredictFrame")
        for needle in ("HWCL_PredReplay (&hwcl_pred", "HWCL_PredPartial (&hwcl_pred", "host_tick_remainder",
                       "HWCL_PredDecay (&hwcl_pred, host_frametime, hw_predict_smooth.value);",
                       "slot != hwcl_playernum"):
            if needle not in frame:
                errs.append("HWCL_PredictFrame lost %r" % needle)
        fallback = function_body(clhw, "HWCL_PredictUsercmd")
        if "if (hwcl_pred_replay_ok)\n\t\treturn;" not in fallback:
            errs.append("HWCL_PredictUsercmd is the fallback and must stand down while the replay runs")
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
    if not re.search(r"plan = Host_PlanTicks \(&phys_accum,.*\n.*\n(?:\t/\*.*\n(?:\t \*.*\n)*)?"
                     r"\thost_tick_remainder = \(host_framerate\.value > 0\) \? 0 : phys_accum;", host):
        errs.append("host.c must publish host_tick_remainder right after Host_PlanTicks")
    return errs


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    clhw = CLHW.read_text()
    inc = INC.read_text()
    errs = source_checks(clhw, inc, HOST.read_text(), SVUSER.read_text())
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
