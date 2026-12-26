/*
 * Copyright (C) 2026 Hexenwail contributors.
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

/* Frozen client integration from cl_hw.c. */
/* What hwsv's AddLinksToPmove would hand PlayerMove, from what the client
 * has: brush-model entities (doors, plats, trains -- the client cannot see
 * .solid, so every inline brush model it is sent counts, as in QuakeWorld's
 * CL_SetSolidEntities) and the other living players as boxes. */
static void HWCL_PredBuildSolids (const vec3_t center, float reach)
{
	static hwcl_pred_solid_t cand[HWCL_MAX_ENTITIES];
	static int pick[MAX_PHYSENTS];
	int n = 0;
	int picked;
	int i;
	int k;

	HWCL_PredWorldOnly ();

	for (i = HWCL_MAX_CLIENTS + 1; i < HWCL_MAX_ENTITIES; i++)
	{
		const hwcl_entity_state_t *e = &hwcl_server_state.entities[i];
		qmodel_t *m;

		if (!e->active || e->modelindex <= 0 || e->modelindex >= MAX_MODELS)
			continue;
		m = cl.model_precache[e->modelindex];
		if (!m || m->type != mod_brush || m->name[0] != '*')
			continue;
		memset (&cand[n], 0, sizeof(cand[n]));
		cand[n].info = i;
		cand[n].model = m;
		VectorCopy (e->origin, cand[n].origin);
		VectorCopy (e->angles, cand[n].angles);
		for (k = 0; k < 3; k++)
		{
			if (e->angles[0] || e->angles[1] || e->angles[2])
			{
				cand[n].absmin[k] = e->origin[k] - m->radius;
				cand[n].absmax[k] = e->origin[k] + m->radius;
			}
			else
			{
				cand[n].absmin[k] = e->origin[k] + m->mins[k];
				cand[n].absmax[k] = e->origin[k] + m->maxs[k];
			}
		}
		n++;
	}
	for (i = 0; i < HWCL_MAX_CLIENTS; i++)
	{
		const hwcl_entity_state_t *e = &hwcl_server_state.players[i];

		/* PF_DEAD: a corpse is not solid to the living */
		if (i == hwcl_playernum || !e->active || (e->playerflags & (1 << 9)))
			continue;
		memset (&cand[n], 0, sizeof(cand[n]));
		cand[n].info = i + 1;
		VectorCopy (e->origin, cand[n].origin);
		VectorCopy (player_mins, cand[n].mins);
		/* PF_CROUCH */
		VectorCopy ((e->playerflags & (1 << 10)) ? player_maxs_crouch :
				player_maxs, cand[n].maxs);
		for (k = 0; k < 3; k++)
		{
			cand[n].absmin[k] = e->origin[k] + cand[n].mins[k];
			cand[n].absmax[k] = e->origin[k] + cand[n].maxs[k];
		}
		n++;
	}

	picked = HWCL_PredSelectSolids (cand, n, center, reach,
			MAX_PHYSENTS - 1, pick);
	for (i = 0; i < picked; i++)
	{
		const hwcl_pred_solid_t *c = &cand[pick[i]];
		physent_t *pe = &hwcl_pred_physents[hwcl_pred_numphysents++];

		memset (pe, 0, sizeof(*pe));
		pe->model = (qmodel_t *)c->model;
		VectorCopy (c->origin, pe->origin);
		VectorCopy (c->angles, pe->angles);
		VectorCopy (c->mins, pe->mins);
		VectorCopy (c->maxs, pe->maxs);
		pe->info = c->info;
	}
	hwcl_pred_trace_solids = picked;
}

/* Called from HWCL_ApplyState, every rendered frame, after the packets that
 * arrived this frame were parsed. */
static void HWCL_PredictFrame (void)
{
	hwcl_pred_state_t base;
	hwcl_pred_state_t drawn;
	int slot;
	int ran;
	int msec;

	hwcl_pred_replay_ok = false;
	slot = HWCL_LocalPlayerSlot ();
	if (slot < 0 || slot != hwcl_playernum || !cl.worldmodel ||
			cls.signon != SIGNONS ||
			!hwcl_server_state.players[slot].active ||
			!cl_entities[hwcl_server_state.viewentity].model)
	{
		/* Nothing of ours to draw: never leave a stale origin around. */
		hwcl_predicted_valid = false;
		HWCL_PredSnap (&hwcl_pred);
		return;
	}
	/* hw_predict 0: the single step in HWCL_PredictUsercmd draws. */
	if (!hw_predict.integer)
	{
		HWCL_PredSnap (&hwcl_pred);
		return;
	}

	HWCL_PmoveReady ();
	HWCL_PredBuildSolids (hwcl_pred.ack_state.origin,
			HWCL_PredReach (&hwcl_pred));
	ran = HWCL_PredReplay (&hwcl_pred, HWCL_PredStepPmove, NULL, &base);
	if (ran < 0)
		return;
	/* The replay stood down after repeated errors (something solid we
	 * cannot see): the single step draws.  The replay above still ran, so
	 * the next acks keep measuring, and the stand-down lasts as long as the
	 * errors do. */
	if (HWCL_PredClamped (&hwcl_pred, realtime))
	{
		HWCL_PredSnap (&hwcl_pred);
		return;
	}

	msec = (int)(host_tick_remainder * 1000.0 + 0.5);
	HWCL_PredPartial (&hwcl_pred, &base, msec, HWCL_PredStepPmove, NULL,
			&drawn);
	HWCL_PredDecay (&hwcl_pred, host_frametime, hw_predict_smooth.value);

	VectorAdd (drawn.origin, hwcl_pred.offset, hwcl_predicted_origin);
	VectorCopy (drawn.velocity, hwcl_predicted_velocity);
	hwcl_predicted_onground = drawn.onground;
	hwcl_predicted_valid = true;
	hwcl_pred_replay_ok = true;
	hwcl_pred_trace_ran = ran;
	hwcl_pred_trace_part = hwcl_pred.choked ? hwcl_pred.held_partial_msec : msec;
}

/* The single-step fallback: the last server state advanced by the command
 * being sent, against the static world only, exactly as before #650.  Runs
 * once per tick, from CL_SendCmd, only when the last frame could not replay,
 * and only for our own player: our commands say nothing about anyone we are
 * tracking. */
void HWCL_PredictUsercmd (const usercmd_t *cmd, int buttons, int impulse)
{
	const hwcl_entity_state_t *state;
	hwcl_pred_state_t pstate;
	hwcl_pred_flags_t flags;
	hwcl_usercmd_t ucmd;
	entity_t *ent;
	int slot;

	if (hwcl_pred_replay_ok)
		return;
	slot = HWCL_LocalPlayerSlot ();
	if (slot < 0 || slot != hwcl_playernum || !cl.worldmodel ||
			cls.signon != SIGNONS)
		return;
	state = &hwcl_server_state.players[slot];
	if (!state->active)
		return;
	ent = &cl_entities[hwcl_server_state.viewentity];
	if (!ent->model)
		return;

	HWCL_PmoveReady ();
	HWCL_PredWorldOnly ();
	HWCL_LocalPredFlags (&flags);

	memset (&ucmd, 0, sizeof(ucmd));
	VectorCopy (cl.viewangles, ucmd.angles);
	ucmd.forwardmove = (int)cmd->forwardmove;
	ucmd.sidemove = (int)cmd->sidemove;
	ucmd.upmove = (int)cmd->upmove;
	ucmd.buttons = buttons;
	ucmd.impulse = impulse;
	ucmd.lightlevel = cmd->lightlevel;
	ucmd.msec = HWCL_FrameMsec (host_frametime);

	HWCL_PredSingle (state->origin, state->velocity, hwcl_pmove_oldbuttons,
			&flags, &ucmd, HWCL_PredStepPmove, NULL, &pstate);

	hwcl_pmove_oldbuttons = pstate.oldbuttons;

	VectorCopy (pstate.origin, hwcl_predicted_origin);
	VectorCopy (pstate.velocity, hwcl_predicted_velocity);
	hwcl_predicted_onground = pstate.onground;
	hwcl_predicted_valid = true;

	cl.onground = hwcl_predicted_onground;
	VectorCopy (hwcl_predicted_velocity, cl.velocity);
	VectorCopy (hwcl_predicted_origin, ent->msg_origins[0]);
	VectorCopy (hwcl_predicted_origin, ent->baseline.origin);
	ent->msgtime = cl.mtime[0];
}
