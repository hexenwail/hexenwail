/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Use cl_hw.c's native layouts with the frozen C prediction adapters. */
#include "cl_hw.c"

static physent_t hwcl_pred_physents[MAX_PHYSENTS];
static int hwcl_pred_numphysents;

static void HWCL_PredWorldOnly (void)
{
	memset (&hwcl_pred_physents[0], 0, sizeof(hwcl_pred_physents[0]));
	hwcl_pred_physents[0].model = cl.worldmodel;
	hwcl_pred_numphysents = 1;
}

/* The frozen frame uses the pre-port haste and lock rules, not the archive. */
hwcl_pred_flags_t HWCL_PredFlags (const hwcl_pred_flags_t *local, double now, double until)
{
	hwcl_pred_flags_t flags = *local;
	flags.hasted = local->hasted > 0 ? local->hasted : 1.0f;
	flags.teleported = now < until;
	return flags;
}

static void HWCL_LocalPredFlags (hwcl_pred_flags_t *flags)
{
	*flags = HWCL_PredFlags (&hwcl_local, realtime, hwcl_teleport_until);
}

/* Keep the original slot check and native command casts independent of
 * the Rust target and movement adapters used by the shipping client. */
static int HWCL_LocalPlayerSlot (void)
{
	int view = hwcl_server_state.viewentity;
	return view >= 1 && view <= HWCL_MAX_CLIENTS ? view - 1 : -1;
}

static void HWCL_PmoveCmd (const hwcl_usercmd_t *cmd, hw_usercmd_t *move)
{
	move->msec = (byte)cmd->msec;
	VectorCopy (cmd->angles, move->angles);
	move->forwardmove = (short)cmd->forwardmove;
	move->sidemove = (short)cmd->sidemove;
	move->upmove = (short)cmd->upmove;
	move->buttons = (byte)cmd->buttons;
	move->impulse = (byte)cmd->impulse;
	move->light_level = (byte)cmd->lightlevel;
}

static void C_HWCL_PredStepPmove (hwcl_pred_state_t *state,
		const hwcl_pred_flags_t *flags, const hwcl_usercmd_t *cmd, void *ctx)
{
	(void) ctx;
	memset (&pmove, 0, sizeof(pmove));
	VectorCopy (state->origin, pmove.origin);
	VectorCopy (state->velocity, pmove.velocity);
	/* SV_RunCmd: pmove.angles is v_angle, which is the command's angles. */
	HWCL_PmoveCmd (cmd, &pmove.cmd);
	VectorCopy (pmove.cmd.angles, pmove.angles);
	pmove.oldbuttons = state->oldbuttons;
	pmove.dead = flags->dead;
	pmove.crouched = flags->crouched;
	pmove.movetype = flags->movetype;
	pmove.hasted = flags->hasted;
	pmove.spectator = flags->spectator;
	pmove.waterjumptime = state->waterjumptime;
	/* PM_AirMove compares it with realtime; any time ahead locks.  As a
	 * float it must outlast its own rounding. */
	pmove.teleport_time = flags->teleported ? (float)(realtime + 10.0) : 0;

	if (hwcl_pred_numphysents < 1)
		HWCL_PredWorldOnly ();
	pmove.numphysent = hwcl_pred_numphysents;
	memcpy (pmove.physents, hwcl_pred_physents,
			hwcl_pred_numphysents * sizeof(physent_t));

	PlayerMove ();

	VectorCopy (pmove.origin, state->origin);
	VectorCopy (pmove.velocity, state->velocity);
	state->oldbuttons = pmove.oldbuttons;
	state->waterjumptime = pmove.waterjumptime;
	state->onground = (onground != -1);
}

#include "reference.inc"

#define HWCL_PredReset C_HWCL_PredReset
#define HWCL_PredChoke C_HWCL_PredChoke
#define HWCL_PredWireCmd C_HWCL_PredWireCmd
#define HWCL_PredRecord C_HWCL_PredRecord
#define HWCL_PredAck C_HWCL_PredAck
#define HWCL_PredReach C_HWCL_PredReach
#define HWCL_PredSelectSolids C_HWCL_PredSelectSolids
#define HWCL_PredictFrame C_HWCL_PredictFrame
#define HWCL_PredictUsercmd C_HWCL_PredictUsercmd
#define HWCL_FrameMsec C_HWCL_FrameMsec
#include "session.h"

int main (void)
{
	exercise ("C");
	return 0;
}
