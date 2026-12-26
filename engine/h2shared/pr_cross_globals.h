/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */
/* Return the first bad statement and its original offset, or -1. */
static int PR_CrossOperands (dstatement_t *statements, int numstatements,
			     const int *remap, int words, int base, int *invalid)
{
#ifdef PR_EXEC_LIVE
	extern int VM_CrossOperands (dstatement_t *, int, const int *, int, int, int *);
	return VM_CrossOperands (statements, numstatements, remap, words, base, invalid);
#else
	int i, k;

	for (i = 0; i < numstatements; i++)
	{
		dstatement_t *st = &statements[i];
		int *operand[3] = { &st->a, &st->b, &st->c };
		/* Quake passes all arguments in the reserved parameter block. */
		int count = st->op >= OP_CALL0 && st->op <= OP_CALL8 ? 1 : 3;
		for (k = 0; k < count; k++)
		{
			int role = pr_operandrole[st->op][k];
			int ofs = *operand[k];
			if (role == PRO_UNUSED || role == PRO_JUMP)
				continue;
			if ((unsigned)ofs >= (unsigned)words ||
			    remap[ofs] > base + words - (role == PRO_VECTOR ? 3 : 1))
			{
				*invalid = ofs;
				return i;
			}
			*operand[k] = remap[ofs];
		}
	}
	return -1;
#endif
}

/* Both images have passed PR_ValidateBytecode and their ABI bindings are
 * still live. Only statement operands move here, not the stored values. */
static void PR_CrossGlobals (pr_vmstate_t *q)
{
	const int base = progs->numglobals, words = q->progs->numglobals;
	int i, k, invalid, mark = Hunk_LowMark ();
	int *remap;

	if (words < RESERVED_OFS || words > INT_MAX / (int)sizeof(*remap) - base)
		Host_Error ("Invalid crossover globals size");
	remap = (int *)Hunk_AllocName (words * sizeof(*remap), "qglobals");
	for (i = 0; i < words; i++)
		remap[i] = i < RESERVED_OFS ? i : base + i;

	/* Use the engine bindings, not names stripped by the H2 compiler.
	 * Map every word so scalar accesses to vector components agree. */
#define SHARE(m) do { \
	int src = (float *)q->sv_globals.m - q->globals; \
	int dst = (float *)sv_globals.m - pr_globals; \
	int width = sizeof(*sv_globals.m) / sizeof(*pr_globals); \
	if (src < RESERVED_OFS || src > words - width || dst < RESERVED_OFS || dst > base - width) \
		Host_Error ("Invalid crossover global " #m); \
	for (k = 0; k < width; k++) \
		remap[src + k] = dst + k; \
} while (0)
	SHARE(self);
	SHARE(other);
	SHARE(world);
	SHARE(time);
	SHARE(frametime);
	SHARE(force_retouch);
	SHARE(mapname);
	SHARE(deathmatch);
	SHARE(coop);
	SHARE(teamplay);
	SHARE(serverflags);
	SHARE(total_secrets);
	SHARE(total_monsters);
	SHARE(found_secrets);
	SHARE(killed_monsters);
	SHARE(v_forward);
	SHARE(v_up);
	SHARE(v_right);
	SHARE(trace_allsolid);
	SHARE(trace_startsolid);
	SHARE(trace_fraction);
	SHARE(trace_endpos);
	SHARE(trace_plane_normal);
	SHARE(trace_plane_dist);
	SHARE(trace_ent);
	SHARE(trace_inopen);
	SHARE(trace_inwater);
	SHARE(msg_entity);
	SHARE(main);
	SHARE(StartFrame);
	SHARE(PlayerPreThink);
	SHARE(PlayerPostThink);
	SHARE(ClientKill);
	SHARE(ClientConnect);
	SHARE(PutClientInServer);
	SHARE(ClientDisconnect);
#undef SHARE

	/* H2 stores parm1, parm2, parm4..16, then a string parm3. Keep
	 * Quake's numeric parm3 private rather than aliasing a string. */
	for (i = 0; i < NUM_SPAWN_PARMS; i++)
		if (i != 2)
			remap[q->sv_globals.parm - q->globals + i] =
				sv_globals.parm - pr_globals + i - (i > 2);

	/* H2 owns StartFrame and the shared .takedamage field. Quake's
	 * DAMAGE_AIM (2) triggers grenade impacts, whereas H2 explicitly
	 * exempts 2. Bind the named constants, not numeric literals. */
	for (i = 0; i < q->progs->numglobaldefs; i++)
	{
		const ddef_t *d = &q->globaldefs[i];
		const char *name;
		if ((unsigned)d->s_name >= (unsigned)q->stringssize)
			Host_Error ("Invalid crossover global name");
		if ((d->type & ~DEF_SAVEGLOBAL) != ev_float)
			continue;
		name = q->strings + d->s_name;
		if (!strcmp (name, "skill"))
			q->globals[d->ofs] = skill.value;
		else if (!strcmp (name, "DAMAGE_AIM"))
			q->globals[d->ofs] = DAMAGE_YES;
		else if (!strcmp (name, "DAMAGE_YES"))
			q->globals[d->ofs] = DAMAGE_NO_GRENADE;
	}

	i = PR_CrossOperands (q->statements, q->progs->numstatements, remap, words, base, &invalid);
	if (i >= 0)
		Host_Error ("Invalid crossover global %d at Quake statement %d", invalid, i);

	/* Do not serialize the unused Quake copies of H2-owned globals. */
	for (i = 0; i < q->progs->numglobaldefs; i++)
	{
		ddef_t *d = &q->globaldefs[i];
		if ((d->type & DEF_SAVEGLOBAL) && remap[d->ofs] < base)
			d->type &= ~DEF_SAVEGLOBAL;
	}
	Hunk_FreeToLowMark (mark);
}
