/*
 * Integrated HexenWorld prediction boundary (#650, #1735). cl_hw.c owns
 * storage and runs PlayerMove; cl_predict_hw.rs owns the command history,
 * reconciliation, collision selection, replay cursor and correction blend.
 * qboolean and int have the same width on all native client targets.
 */

#define HWCL_PRED_RING		128	/* commands; ~1.7 s of 72 Hz ticks */
#define HWCL_PRED_SNAP_DIST	64.0f	/* a correction this large is a teleport */

typedef struct
{
	vec3_t angles;
	int forwardmove;
	int sidemove;
	int upmove;
	int buttons;
	int impulse;
	int msec;
	int lightlevel;
} hwcl_usercmd_t;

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

typedef struct
{
	vec3_t origin, velocity;
	int onground, oldbuttons;
	int valid, replayed;
	int ran, part;	/* last replay's command count and partial milliseconds */
} hwcl_pred_result_t;

/* PlayerMove inputs the server owns.  These are taken from the newest
 * authoritative state, not snapshotted per command: anything captured at send
 * time is older than the record the replay starts from. */
typedef struct
{
	int		dead;
	int		crouched;
	qboolean	spectator;
	int		movetype;
	float		hasted;
	/* The server's .teleport_time is still ahead, so PM_AirMove ignores
	 * the move keys.  See cl_hw.c's HWCL_ParseInventoryUpdate. */
	qboolean	teleported;
} hwcl_pred_flags_t;

extern void HWCL_PredPacket (double *teleport_until, int reliable);
extern hwcl_pred_flags_t HWCL_PredFlags (const hwcl_pred_flags_t *local,
		double now, double teleport_until);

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

	int			bad_streak;
	double			clamp_until;	/* single step until then */
} hwcl_predict_t;

#ifdef CL_HW_ENTITIES_H
/* Refresh the viewed player after each record unless host output cancels. */
extern int HWCL_TryPlayerInfo (hwcl_entity_state_t players[HWCL_MAX_CLIENTS], int local,
		hwcl_pred_flags_t *flags, hwcl_predict_t *pred, int ack, int oldbuttons,
		double now, double teleport_until, float snap, int view, int trace, int outgoing);
#endif

typedef struct
{
	int		info;		/* entity number */
	const void	*model;		/* a brush model; NULL for a box */
	vec3_t		origin;
	vec3_t		angles;
	vec3_t		mins, maxs;	/* a box's bounds, relative to origin */
	vec3_t		absmin, absmax;	/* world-space bounds, for the selection */
} hwcl_pred_solid_t;

/* C's stack owns the cursor. A callback may abandon a frame via Host_Error;
 * the next frame starts with a fresh cursor, never a pending Rust call. */
typedef struct
{
	hwcl_pred_state_t	state;
	hwcl_usercmd_t		cmd;
	int			remaining;
	int			pieces;
} hwcl_pred_replay_t;

typedef struct
{
	hwcl_usercmd_t oldest, previous;
} hwcl_backups_t;

typedef struct
{
	hwcl_backups_t backups;
	qboolean ready;
	int presses, impulse;
} hwcl_move_history_t;

/* Opcode, two backups and the current command with light level. */
#define HWCL_MOVE_BYTES (1 + 2 * 13 + 14)
extern int HWCL_MovePacket (hwcl_move_history_t *history,
		const hwcl_usercmd_t *current, unsigned char data[HWCL_MOVE_BYTES]);
extern hwcl_usercmd_t HWCL_BuildMove (const vec3_t angles, float forward, float side, float up,
		int buttons, int impulse, int light, double seconds);
extern int HWCL_FrameMsec (double seconds);
extern void HWCL_PredWireCmd (const hwcl_usercmd_t *in, hwcl_usercmd_t *out);
#ifdef __PLAYERMOVE_H
extern void HWCL_PredPrepareMove (playermove_t *move, const hwcl_pred_state_t *state,
		const hwcl_pred_flags_t *flags, const hwcl_usercmd_t *cmd, double now,
		const void *world, const physent_t *colliders, int count);
extern void HWCL_PredFinishMove (hwcl_pred_state_t *state, const playermove_t *move, int ground);
#endif
extern void HWCL_PredReset (hwcl_predict_t *p);
extern void HWCL_PredResetLevel (hwcl_predict_t *p, hwcl_pred_result_t *result,
		hwcl_move_history_t *history, double *teleport_until,
		hwcl_pred_flags_t *local, int spectator);
extern void HWCL_PredRecord (hwcl_predict_t *p, int sequence, const hwcl_usercmd_t *cmd);
extern void HWCL_PredChoke (hwcl_predict_t *p);
extern int HWCL_PrepareMovePacket (hwcl_predict_t *p, hwcl_move_history_t *history,
		int edges, int impulse, qboolean can_packet, const vec3_t angles,
		float forward, float side, float up, int buttons, int light, double seconds,
		hwcl_usercmd_t *current, unsigned char data[HWCL_MOVE_BYTES]);
extern void HWCL_PredDelivery (hwcl_predict_t *p, int sequence, const hwcl_usercmd_t *cmd,
		qboolean delivered, hwcl_move_history_t *history);
extern qboolean HWCL_PredAck (hwcl_predict_t *p, int ack,
		const vec3_t origin, const vec3_t velocity, const hwcl_pred_flags_t *flags,
		int oldbuttons, double now, float snap_dist);
/* Zero reach skips frame setup. Negative remaining still builds the
 * collision set, but leaves movement to the single-step fallback. */
typedef struct
{
	hwcl_pred_replay_t replay;
	float reach;
	int commands;
} hwcl_frame_plan_t;

#ifdef CL_HW_ENTITIES_H
extern hwcl_frame_plan_t HWCL_PredStartFrame (hwcl_predict_t *p, const hwcl_entity_state_t *players,
		int view, int local, int enabled, hwcl_pred_result_t *result);
#endif
extern qboolean HWCL_PredAdvanceFrame (hwcl_predict_t *p, hwcl_frame_plan_t *plan,
		hwcl_pred_result_t *result, double now, double remainder, double dt, double tau);
extern int HWCL_PredBegin (const hwcl_predict_t *p, hwcl_pred_replay_t *r);
extern qboolean HWCL_PredResume (hwcl_predict_t *p, hwcl_pred_replay_t *r);
/* 1: run cmd and resume; 0: draw state; -1: use single-step fallback. */
extern int HWCL_PredDrawStep (hwcl_predict_t *p, hwcl_pred_replay_t *r,
		double now, double remainder, double dt, double tau);
typedef struct
{
	hwcl_pred_state_t state;
	hwcl_pred_flags_t flags;
	hwcl_usercmd_t cmd;
} hwcl_single_step_t;

#ifdef CL_HW_ENTITIES_H
/* A null target leaves the step untouched. */
extern struct entity_s *HWCL_PrepareSingle (const hwcl_entity_state_t *players, int view, int slot,
		const hwcl_pred_result_t *result, const hwcl_pred_flags_t *local, double now, double teleport_until,
		const vec3_t angles, float forward, float side, float up,
		int buttons, int impulse, int light, double seconds, hwcl_single_step_t *step);
#endif
extern float HWCL_PredReach (const hwcl_predict_t *p);
extern int HWCL_PredSelectSolids (const hwcl_pred_solid_t *in, int n,
		const vec3_t center, float reach, int max, int *out);

static inline void HWCL_PredDraw (hwcl_predict_t *p, hwcl_frame_plan_t *plan, hwcl_pred_result_t *result,
		double now, double remainder, double dt, double tau,
		hwcl_pred_step_t step, void *ctx)
{
	while (HWCL_PredAdvanceFrame (p, plan, result, now, remainder, dt, tau))
		step (&plan->replay.state, &p->ack_flags, &plan->replay.cmd, ctx);
}

static inline void HWCL_PredSteps (hwcl_predict_t *p, hwcl_pred_replay_t *r,
		hwcl_pred_step_t step, void *ctx)
{
	while (HWCL_PredResume (p, r))
		step (&r->state, &p->ack_flags, &r->cmd, ctx);
}
