/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997 Id Software, Inc.
 * Copyright (C) 1997-1998 Raven Software Corp.
 *
 * PF_walkmove from pr_cmds.c. The movement harness exercises the returning
 * callback ABI without installing it in the live void builtin table. */
#ifdef VM_CALLBACKS
#include "callback_test.h"
static int PF_TryWalkMove (void)
#else
static void PF_walkmove (void)
#endif
{
	const qboolean quake = PF_QuakeProgs ();
	edict_t *ent = PROG_TO_EDICT(*sv_globals.self);
	int moved = 0;

	if ((int)ent->v.flags & (FL_ONGROUND|FL_FLY|FL_SWIM))
	{
		float yaw = G_FLOAT(OFS_PARM0) * M_PI * 2 / 360;
		float dist = G_FLOAT(OFS_PARM1);
		vec3_t move;
		/* Quake takes only yaw and distance; fliers and swimmers can
		 * adjust their height relative to their enemy. */
		qboolean set_trace = quake ? false : G_FLOAT(OFS_PARM2);
		dfunction_t *oldf = pr_xfunction;
		int oldself = *sv_globals.self;

		move[0] = cos(yaw) * dist;
		move[1] = sin(yaw) * dist;
		move[2] = 0;
#ifdef VM_CALLBACKS
		/* A cancelled touch owns the diagnostic frame. Do not resume the
		 * caller or turn cancellation into a blocked move in OFS_RETURN. */
		if (Move_TryStep (ent, move, true, !quake, set_trace, &moved))
			return 1;
#else
		moved = SV_movestep (ent, move, true, !quake, set_trace);
#endif
		pr_xfunction = oldf;
		*sv_globals.self = oldself;
	}
	G_FLOAT(OFS_RETURN) = moved;
#ifdef VM_CALLBACKS
	return 0;
#endif
}
