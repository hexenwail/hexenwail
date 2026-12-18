/* Included after pr_quake_abi.h. Both images have validated definitions;
 * Quake's engine fields already address entvars_t, and H2 is the active VM. */
static void PR_CrossFields (pr_vmstate_t *q)
{
	/* H2 damage and targeting code must see Quake's monster callbacks and
	 * AI state. A matching name alone doesn't make inventory or timers
	 * for player powerups interchangeable. */
	static const struct {
		const char	*name;
		etype_t		type;
	} shared[] = {
		{ "th_stand", ev_function },
		{ "th_walk", ev_function },
		{ "th_run", ev_function },
		{ "th_melee", ev_function },
		{ "th_missile", ev_function },
		{ "th_pain", ev_function },
		{ "th_die", ev_function },
		{ "oldenemy", ev_entity },
		{ "movetarget", ev_entity },
		{ "speed", ev_float },
		{ "lefty", ev_float },
		{ "attack_state", ev_float },
		{ "attack_finished", ev_float },
		{ "pain_finished", ev_float },
		{ "search_time", ev_float },
		{ "show_hostile", ev_float },
		{ "pausetime", ev_float },
		{ "air_finished", ev_float },
		{ "dmgtime", ev_float },
		{ "dmg", ev_float },
		{ "deathtype", ev_string },
		{ "killtarget", ev_string },
		{ "delay", ev_float },
		{ "wait", ev_float },
		/* Quake's teleporter faces arrivals along the destination's
		 * mangle, which H2's info_teleport_destination sets. */
		{ "mangle", ev_vector }
	};
	const int fixed = (int)((sizeof(entvars_t) + 3) / 4);
	const int limit = (INT_MAX / MAX_EDICTS - (int)sizeof(edict_t)) / 4;
	const int words = q->progs->entityfields;
	int next = progs->entityfields;
	int i, j, k, mark, *remap;

	if (words < fixed || words > limit || next < fixed || next > limit)
		Host_Error ("Invalid crossover field counts (%d, %d)", next, words);
	mark = Hunk_LowMark ();
	remap = (int *) Hunk_AllocName (words * sizeof(*remap), "crossfields");
	for (i = 0; i < words; i++)
		remap[i] = i < fixed ? i : -1;

	for (i = 0; i < q->progs->numfielddefs; i++)
	{
		const ddef_t *d = &q->fielddefs[i];
		const char *name;

		if (d->ofs < 0 || d->ofs > words - type_size[d->type])
			Host_Error ("Invalid Quake field offset %d", d->ofs);
		if (d->ofs < fixed)
			continue;
		if (d->s_name < 0 || d->s_name >= q->stringssize ||
		    !memchr (q->strings + d->s_name, 0, q->stringssize - d->s_name))
			Host_Error ("Invalid Quake field name at %d", d->s_name);
		name = q->strings + d->s_name;
		for (j = 0; j < (int)(sizeof(shared) / sizeof(shared[0])); j++)
		{
			const ddef_t *h;

			if (d->type != shared[j].type || strcmp (name, shared[j].name))
				continue;
			h = ED_FindField (name);
			if (!h || h->type != d->type)
				break;
			for (k = 0; k < type_size[d->type]; k++)
			{
				if (remap[d->ofs + k] != -1 && remap[d->ofs + k] != h->ofs + k)
					Host_Error ("Overlapping crossover field %s", name);
				remap[d->ofs + k] = h->ofs + k;
			}
			break;
		}
	}

	/* Assign private words in order, not per definition: vector components
	 * have their own definitions and field constants but alias the vector. */
	for (i = fixed; i < words; i++)
		if (remap[i] == -1)
			remap[i] = next++;
	if (next > limit)
		Host_Error ("Too many crossover entity fields (%d)", next);
	for (i = 0; i < q->progs->numfielddefs; i++)
	{
		ddef_t *d = &q->fielddefs[i];

		for (j = 1; j < type_size[d->type]; j++)
			if (remap[d->ofs + j] != remap[d->ofs] + j)
				Host_Error ("Split crossover vector at field %d", d->ofs);
		d->ofs = remap[d->ofs];
	}
	for (i = 0; i < q->progs->numglobaldefs; i++)
	{
		const ddef_t *d = &q->globaldefs[i];
		int offset;

		if ((d->type & ~DEF_SAVEGLOBAL) != ev_field)
			continue;
		memcpy (&offset, &q->globals[d->ofs], sizeof(offset));
		if (offset < 0 || offset >= words)
			Host_Error ("Bad Quake field constant %d at global %d", offset, d->ofs);
		if (offset >= fixed)
			memcpy (&q->globals[d->ofs], &remap[offset], sizeof(offset));
	}
	progs->entityfields = next;
	Hunk_FreeToLowMark (mark);
}
