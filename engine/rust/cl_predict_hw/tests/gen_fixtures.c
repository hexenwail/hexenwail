/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Use cl_hw.c's native layouts, world and PlayerMove adapter. Only the
 * preserved original.inc and original_frame.inc supply prediction here. */
#include "cl_hw.c"

/* The frozen frame uses the pre-port haste and lock rules, not the archive. */
hwcl_pred_flags_t HWCL_PredFlags (const hwcl_pred_flags_t *local, double now, double until)
{
	hwcl_pred_flags_t flags = *local;
	flags.hasted = local->hasted > 0 ? local->hasted : 1.0f;
	flags.teleported = now < until;
	return flags;
}

/* Keep the original slot check and native command casts independent of
 * the Rust target and movement adapters used by the shipping client. */
static int HWCL_LocalPlayerSlot (void)
{
	int view = hwcl_server_state.viewentity;
	return view >= 1 && view <= HWCL_MAX_CLIENTS ? view - 1 : -1;
}

void HWCL_PmoveCmd (const hwcl_usercmd_t *cmd, hw_usercmd_t *move)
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
