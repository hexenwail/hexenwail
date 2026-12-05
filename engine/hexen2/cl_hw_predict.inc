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
 * Commands are kept in send order, not indexed by sequence: HWCL_Frame also
 * sends empty keepalive/reliable packets, so sequence numbers advance faster
 * than commands and a sequence-indexed ring would alias.
 */

#define HWCL_PRED_RING		128	/* commands; ~1.7 s of 72 Hz ticks */
#define HWCL_PRED_SNAP_DIST	64.0f	/* a correction this large is a teleport */
#define HWCL_PRED_MAX_MSEC	50	/* SV_RunCmd halves anything longer */

typedef struct
{
	vec3_t		origin;
	vec3_t		velocity;
	qboolean	onground;
	/* hwsv keeps this per client (host_client->oldbuttons) and never sends
	 * it, so the seed comes from what our own replay produced for the
	 * acknowledged command. */
	int		oldbuttons;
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

/* A new authoritative state for the local player.  Measures how far the
 * prediction for the same point in the command stream was off, and moves the
 * correction into the offset.  Returns true if the error could be measured. */
static qboolean HWCL_PredAck (hwcl_predict_t *p, int ack,
		const vec3_t origin, const vec3_t velocity,
		const hwcl_pred_flags_t *flags, float snap_dist)
{
	hwcl_pred_cmd_t *last;
	qboolean respawned;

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
		/* Settled: the server may send several states acking the same
		 * command, and each must count only what moved since this one. */
		VectorCopy (origin, last->after.origin);
		VectorCopy (velocity, last->after.velocity);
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
 * command for this interval is sent, and replayed, at the next tick. */
static void HWCL_PredPartial (const hwcl_predict_t *p,
		const hwcl_pred_state_t *base, int msec, hwcl_pred_step_t step,
		void *ctx, hwcl_pred_state_t *out)
{
	hwcl_usercmd_t cmd;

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
