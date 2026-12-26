/*
 * Copyright (C) 2026 Hexenwail contributors.
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

/* Frozen cl_hw_predict.inc and HWCL_FrameMsec from cl_hw.c. */
/*
 * HexenWorld client movement prediction: the command ring, the replay from
 * the acknowledged server state, and the correction blend.  GitHub #650.
 * Shared with the fixture in tools/test_hw_predict_replay.py; the including
 * translation unit supplies qboolean, vec3_t, VectorCopy, VectorSubtract,
 * VectorClear, VectorLength, exp and hwcl_usercmd_t.
 *
 * The protocol carries no command number in svc_playerinfo.  What it does
 * carry is the netchan header: every server packet names the newest client
 * packet the server had received when it built it (incoming_acknowledged).
 * hwsv runs each clc_move as it reads it (SV_RunCmd) and writes the player
 * records at the end of its frame, so the local player's record in a packet
 * is the state after every command sent in a packet numbered <= that ack.
 * The ring is keyed on the outgoing sequence each command went out with.
 *
 * Commands are kept in send order, not indexed by sequence: not every packet
 * carries one (HWCL_Frame's empty packets before signon, HWCL_Disconnect's
 * "drop", a move a reliable message crowded out), so a sequence-indexed ring
 * would alias.
 *
 * The replay runs a round trip of commands, so it must collide with what the
 * server collides with: HWCL_PredSelectSolids picks the doors, plats, trains
 * and other players near the player (pmove's physents, as hwsv's
 * AddLinksToPmove does).  What the client cannot know -- a solid brush entity
 * it draws as non-solid, a mover the server has moved since -- shows up as a
 * repeated large error, and HWCL_PredAck then drops to the single step for a
 * while rather than drawing the player through it.
 */

#define HWCL_PRED_RING		128	/* commands; ~1.7 s of 72 Hz ticks */
#define HWCL_PRED_SNAP_DIST	64.0f	/* a correction this large is a teleport */
#define HWCL_PRED_MAX_MSEC	50	/* SV_RunCmd halves anything longer */
/* Beyond coord rounding and velocity truncation (a few tenths).  A lost
 * command is about 4.5 units but one ack only; something solid the client
 * does not know about errs by a command's move on every ack. */
#define HWCL_PRED_BAD_ERROR	2.0f
#define HWCL_PRED_BAD_STREAK	3	/* that many in a row and the replay stands down */
#define HWCL_PRED_CLAMP_TIME	0.5	/* seconds of single step after that */
#define HWCL_PRED_REACH		256.0f	/* AddLinksToPmove's box around the player */
#define HWCL_PRED_TELEPORT_HOLD	2.0	/* s; Raven's client: cl.v.teleport_time = realtime + 2 */

typedef struct
{
	vec3_t		origin;
	vec3_t		velocity;
	qboolean	onground;
	/* hwsv keeps this per client (host_client->oldbuttons) and never sends
	 * it, so the seed comes from what our own replay produced for the
	 * acknowledged command. */
	int		oldbuttons;
	/* A water jump's timer.  hwsv keeps it between commands (pmove's own
	 * state, never sent), so the seed comes from our replay as oldbuttons'
	 * does; PlayerMove zeroes it on landing or once falling, so a wrong seed
	 * lasts one jump. */
	float		waterjumptime;
} hwcl_pred_state_t;

/* PlayerMove inputs the server owns.  These are taken from the newest
 * authoritative state, not snapshotted per command: anything captured at send
 * time is older than the record the replay starts from. */
typedef struct
{
	qboolean	dead;
	qboolean	crouched;
	qboolean	spectator;
	int		movetype;
	float		hasted;
	/* The server's .teleport_time is still ahead, so PM_AirMove ignores
	 * the move keys.  See cl_hw.c's HWCL_ParseInventoryUpdate. */
	qboolean	teleported;
} hwcl_pred_flags_t;

typedef struct
{
	int			sequence;	/* netchan outgoing sequence it was sent in */
	hwcl_usercmd_t		cmd;
	qboolean		predicted;	/* after is valid */
	hwcl_pred_state_t	after;		/* our prediction after running it */
} hwcl_pred_cmd_t;

typedef void (*hwcl_pred_step_t) (hwcl_pred_state_t *state,
		const hwcl_pred_flags_t *flags, const hwcl_usercmd_t *cmd,
		void *ctx);

typedef struct
{
	hwcl_pred_cmd_t		ring[HWCL_PRED_RING];
	int			head;		/* next write */
	int			count;		/* valid entries, <= HWCL_PRED_RING */
	qboolean		overflowed;	/* a command was overwritten since reset */

	qboolean		have_ack;
	int			ack;		/* incoming_acknowledged with ack_state */
	hwcl_pred_state_t	ack_state;
	hwcl_pred_flags_t	ack_flags;

	/* Drawn origin = prediction + offset.  A correction moves the
	 * prediction; the offset takes the same step the other way and decays,
	 * so the camera glides instead of jumping. */
	vec3_t			offset;

	/* trace: the error measured at the most recent ack */
	qboolean		error_valid;
	vec3_t			error;

	/* A tick whose command was choked (never sent) since the last record:
	 * the partial step holds what it last drew instead of starting over. */
	qboolean		choked;
	int			held_partial_msec;

	int			bad_streak;	/* consecutive acks over HWCL_PRED_BAD_ERROR */
	double			clamp_until;	/* single step until then */
} hwcl_predict_t;

static void HWCL_PredReset (hwcl_predict_t *p)
{
	memset (p, 0, sizeof(*p));
}

static hwcl_pred_cmd_t *HWCL_PredAt (hwcl_predict_t *p, int age)
{
	/* age 0 is the newest, count - 1 the oldest */
	return &p->ring[(p->head - 1 - age + HWCL_PRED_RING * 2) % HWCL_PRED_RING];
}

static void HWCL_PredRecord (hwcl_predict_t *p, int sequence,
		const hwcl_usercmd_t *cmd)
{
	hwcl_pred_cmd_t *slot = &p->ring[p->head];

	slot->sequence = sequence;
	slot->cmd = *cmd;
	slot->predicted = false;
	p->choked = false;
	p->head = (p->head + 1) % HWCL_PRED_RING;
	if (p->count == HWCL_PRED_RING)
		p->overflowed = true;
	else
		p->count++;
}

/* The newest recorded command the server had when it built a state acked at
 * ack, or NULL if the ring holds none. */
static hwcl_pred_cmd_t *HWCL_PredLastAcked (hwcl_predict_t *p, int ack)
{
	int age;

	for (age = 0; age < p->count; age++)
	{
		hwcl_pred_cmd_t *c = HWCL_PredAt (p, age);
		if (c->sequence <= ack)
			return c;
	}
	return NULL;
}

static void HWCL_PredSnap (hwcl_predict_t *p)
{
	VectorClear (p->offset);
}

/* A tick's command did not leave (the netchan was choked). */
static void HWCL_PredChoke (hwcl_predict_t *p)
{
	p->choked = true;
}

static qboolean HWCL_PredClamped (const hwcl_predict_t *p, double now)
{
	return now < p->clamp_until;
}

/* A new authoritative state for the local player.  Measures how far the
 * prediction for the same point in the command stream was off, and moves the
 * correction into the offset.  oldbuttons is the caller's current value, the
 * seed when no replayed command says better.  Returns true if the error could
 * be measured. */
static qboolean HWCL_PredAck (hwcl_predict_t *p, int ack,
		const vec3_t origin, const vec3_t velocity,
		const hwcl_pred_flags_t *flags, int oldbuttons, double now,
		float snap_dist)
{
	hwcl_pred_cmd_t *last;
	qboolean respawned;
	int age;

	/* The netchan drops stale and duplicate packets, so this only guards a
	 * caller feeding the same packet twice. */
	if (p->have_ack && ack < p->ack)
		return false;

	respawned = p->have_ack && p->ack_flags.dead != flags->dead;
	last = HWCL_PredLastAcked (p, ack);

	p->error_valid = false;
	if (last && last->predicted)
	{
		VectorSubtract (last->after.origin, origin, p->error);
		p->error_valid = true;
		p->ack_state.oldbuttons = last->after.oldbuttons;
		p->ack_state.onground = last->after.onground;
		p->ack_state.waterjumptime = last->after.waterjumptime;
		/* Settled: the server may send several states acking the same
		 * command, and each must count only what moved since this one. */
		VectorCopy (origin, last->after.origin);
		VectorCopy (velocity, last->after.velocity);
		/* The newer commands were predicted on the old trajectory.  Move
		 * them by the same correction, or a second ack in this frame
		 * (before any replay) measures this error again. */
		for (age = 0; age < p->count; age++)
		{
			hwcl_pred_cmd_t *c = HWCL_PredAt (p, age);

			if (c == last)
				break;
			if (c->predicted)
				VectorSubtract (c->after.origin, p->error, c->after.origin);
		}
	}
	else
	{
		if (last)
			/* Never predicted (the first ack after a reset): a held jump
			 * in the acknowledged command means the server's oldbuttons
			 * has it. */
			p->ack_state.oldbuttons = last->cmd.buttons & 2;
		else
			p->ack_state.oldbuttons = oldbuttons;
		p->ack_state.waterjumptime = 0;
	}

	if (p->error_valid)
	{
		if (VectorLength (p->error) > HWCL_PRED_BAD_ERROR)
			p->bad_streak++;
		else
			p->bad_streak = 0;
		if (p->bad_streak >= HWCL_PRED_BAD_STREAK)
		{
			p->bad_streak = 0;
			p->clamp_until = now + HWCL_PRED_CLAMP_TIME;
		}
	}

	if (respawned || !p->error_valid || VectorLength (p->error) > snap_dist)
		HWCL_PredSnap (p);
	else
	{
		p->offset[0] += p->error[0];
		p->offset[1] += p->error[1];
		p->offset[2] += p->error[2];
		if (VectorLength (p->offset) > snap_dist)
			HWCL_PredSnap (p);
	}

	p->have_ack = true;
	p->ack = ack;
	VectorCopy (origin, p->ack_state.origin);
	VectorCopy (velocity, p->ack_state.velocity);
	p->ack_flags = *flags;
	return p->error_valid;
}

/* SV_RunCmd's chop, mirrored exactly: msec / 2 twice, odd millisecond lost,
 * impulse only on the first half. */
static void HWCL_PredRunCmd (hwcl_pred_state_t *state,
		const hwcl_pred_flags_t *flags, const hwcl_usercmd_t *cmd,
		hwcl_pred_step_t step, void *ctx)
{
	if (cmd->msec > HWCL_PRED_MAX_MSEC)
	{
		hwcl_usercmd_t half = *cmd;

		half.msec = cmd->msec / 2;
		HWCL_PredRunCmd (state, flags, &half, step, ctx);
		half.msec = cmd->msec / 2;
		half.impulse = 0;
		HWCL_PredRunCmd (state, flags, &half, step, ctx);
		return;
	}
	step (state, flags, cmd, ctx);
}

/* Re-simulate every command newer than the ack from the acknowledged state.
 * Returns how many commands ran (0 is a valid answer: everything is acked),
 * or -1 when there is no ack yet or the ring lost commands the server has
 * not acknowledged -- the caller falls back to single-step prediction. */
static int HWCL_PredReplay (hwcl_predict_t *p, hwcl_pred_step_t step,
		void *ctx, hwcl_pred_state_t *out)
{
	hwcl_pred_state_t state;
	int age;
	int oldest_unacked;
	int ran = 0;

	if (!p->have_ack)
		return -1;

	/* Walk back to the first command the server has not acked. */
	for (oldest_unacked = 0; oldest_unacked < p->count; oldest_unacked++)
		if (HWCL_PredAt (p, oldest_unacked)->sequence <= p->ack)
			break;
	/* Every stored command is unacked and some were overwritten: the
	 * commands between the ack and the ring's oldest entry are gone. */
	if (oldest_unacked == p->count && p->overflowed)
		return -1;

	state = p->ack_state;
	for (age = oldest_unacked - 1; age >= 0; age--)
	{
		hwcl_pred_cmd_t *c = HWCL_PredAt (p, age);

		HWCL_PredRunCmd (&state, &p->ack_flags, &c->cmd, step, ctx);
		c->after = state;
		c->predicted = true;
		ran++;
	}
	*out = state;
	return ran;
}

/* The render frame sits part-way into the next tick.  Run the newest command's
 * input for that fraction from the replayed state, so the drawn position
 * moves every frame instead of every tick.  Nothing is stored: the real
 * command for this interval is sent, and replayed, at the next tick.
 *
 * A choked tick sent nothing, so the base did not advance; starting the
 * partial over from the new tick boundary would step the player backwards.
 * Hold the last partial until a command is recorded again. */
static void HWCL_PredPartial (hwcl_predict_t *p,
		const hwcl_pred_state_t *base, int msec, hwcl_pred_step_t step,
		void *ctx, hwcl_pred_state_t *out)
{
	hwcl_usercmd_t cmd;

	if (p->choked)
		msec = p->held_partial_msec;
	else
		p->held_partial_msec = msec;
	*out = *base;
	if (msec < 1 || p->count == 0)
		return;
	cmd = p->ring[(p->head - 1 + HWCL_PRED_RING) % HWCL_PRED_RING].cmd;
	cmd.msec = msec;
	cmd.impulse = 0;
	HWCL_PredRunCmd (out, &p->ack_flags, &cmd, step, ctx);
}

/* Exponential decay of the correction offset; time_constant <= 0 snaps. */
static void HWCL_PredDecay (hwcl_predict_t *p, double frametime,
		double time_constant)
{
	float k;

	if (time_constant <= 0)
	{
		HWCL_PredSnap (p);
		return;
	}
	if (frametime <= 0)
		return;
	k = (float)exp (-frametime / time_constant);
	p->offset[0] *= k;
	p->offset[1] *= k;
	p->offset[2] *= k;
	if (VectorLength (p->offset) < 0.01f)
		HWCL_PredSnap (p);
}

/* The old prediction: the server's record advanced by the one command being
 * sent, no chop, no ring.  hw_predict 0 and every fallback run exactly this. */
static void HWCL_PredSingle (const vec3_t origin, const vec3_t velocity,
		int oldbuttons, const hwcl_pred_flags_t *flags,
		const hwcl_usercmd_t *cmd, hwcl_pred_step_t step, void *ctx,
		hwcl_pred_state_t *out)
{
	memset (out, 0, sizeof(*out));
	VectorCopy (origin, out->origin);
	VectorCopy (velocity, out->velocity);
	out->oldbuttons = oldbuttons;
	step (out, flags, cmd, ctx);
}

/* ---- what the server reads back from HWCL_WriteUsercmd ---- */

static int HWCL_PredMoveByte (int move)
{
	if (move > 508)
		return 127;
	if (move < -512)
		return -128;
	return (int)(move * 0.25f);
}

static int HWCL_PredAngle16 (float angle)
{
	int value;

	if (angle >= 0)
		value = (int)(angle * (65536.0f / 360.0f) + 0.5f);
	else
		value = (int)(angle * (65536.0f / 360.0f) - 0.5f);
	return value & 65535;
}

static float HWCL_PredAngle16Decode (int bits)
{
	/* MSG_ReadAngle16: a signed short */
	return (float)(short)bits * (360.0f / 65536.0f);
}

/* The command as MSG_ReadUsercmd decodes it on the server: moves in steps of
 * four and clamped, angles to 1/65536 of a turn.  The ring holds this, so
 * the replay runs what the server runs. */
static void HWCL_PredWireCmd (const hwcl_usercmd_t *in, hwcl_usercmd_t *out)
{
	*out = *in;
	out->angles[0] = HWCL_PredAngle16Decode (HWCL_PredAngle16 (in->angles[0]));
	out->angles[1] = HWCL_PredAngle16Decode (HWCL_PredAngle16 (in->angles[1]));
	out->angles[2] = HWCL_PredAngle16Decode (HWCL_PredAngle16 (in->angles[2]));
	out->forwardmove = HWCL_PredMoveByte (in->forwardmove) * 4;
	out->sidemove = HWCL_PredMoveByte (in->sidemove) * 4;
	out->upmove = HWCL_PredMoveByte (in->upmove) * 4;
	out->buttons = in->buttons & 255;
	out->impulse = in->impulse & 255;
	out->msec = in->msec & 255;
}

/* ---- what the replay collides with ---- */

typedef struct
{
	int		info;		/* entity number */
	const void	*model;		/* a brush model; NULL for a box */
	vec3_t		origin;
	vec3_t		angles;
	vec3_t		mins, maxs;	/* a box's bounds, relative to origin */
	vec3_t		absmin, absmax;	/* world-space bounds, for the selection */
} hwcl_pred_solid_t;

/* How far from the acknowledged origin the replay can reach: AddLinksToPmove's
 * 256 units around each command's start, plus the furthest the unacked
 * commands can carry the player (a generous 1000 units/s). */
static float HWCL_PredReach (hwcl_predict_t *p)
{
	int age;
	int msec = 0;

	for (age = 0; age < p->count; age++)
	{
		const hwcl_pred_cmd_t *c = HWCL_PredAt (p, age);

		if (p->have_ack && c->sequence <= p->ack)
			break;
		msec += c->cmd.msec;
	}
	return HWCL_PRED_REACH + msec * 1.0f;
}

/* Up to max candidates whose bounds touch center +- reach, nearest first;
 * indices into in[] go to out[].  Returns how many. */
static int HWCL_PredSelectSolids (const hwcl_pred_solid_t *in, int n,
		const vec3_t center, float reach, int max, int *out)
{
	int count = 0;
	int i, j, k;
	float dist[256];

	if (max > 256)
		max = 256;
	for (i = 0; i < n; i++)
	{
		float d = 0;

		for (k = 0; k < 3; k++)
		{
			float gap = 0;

			if (in[i].absmin[k] > center[k] + reach ||
					in[i].absmax[k] < center[k] - reach)
				break;
			if (in[i].absmin[k] > center[k])
				gap = in[i].absmin[k] - center[k];
			else if (in[i].absmax[k] < center[k])
				gap = center[k] - in[i].absmax[k];
			d += gap * gap;
		}
		if (k != 3)
			continue;
		/* insertion into the nearest-first list */
		for (j = count; j > 0 && dist[j - 1] > d; j--)
		{
			if (j < max)
			{
				dist[j] = dist[j - 1];
				out[j] = out[j - 1];
			}
		}
		if (j < max)
		{
			dist[j] = d;
			out[j] = i;
			if (count < max)
				count++;
		}
	}
	return count;
}

static int HWCL_FrameMsec (double seconds)
{
	int msec = (int)(seconds * 1000.0 + 0.5);

	if (msec < 1)
		msec = 1;
	if (msec > 255)
		msec = 255;
	return msec;
}
