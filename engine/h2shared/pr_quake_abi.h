/* Quake v6 server ABI. Included by pr_edict.c after the definition lookups.
 * The loader has swapped the globals and validated both definition tables
 * against their original sizes before we change any offsets. */

static void PR_RemapQuakeFields (void)
{
	/* Only fields with the same meaning and type belong in entvars_t.
	 * Quake's string .message, for example, isn't H2's numeric string ID. */
#define FIELD(t,m) { #m, ev_##t, (int)offsetof(entvars_t, m) / 4 }
	static const struct {
		const char	*name;
		etype_t		type;
		int		offset;
	} shared[] = {
		FIELD(float, modelindex),
		FIELD(vector, absmin),
		FIELD(vector, absmax),
		FIELD(float, ltime),
		FIELD(float, movetype),
		FIELD(float, solid),
		FIELD(vector, origin),
		FIELD(vector, oldorigin),
		FIELD(vector, velocity),
		FIELD(vector, angles),
		FIELD(vector, avelocity),
		FIELD(vector, punchangle),
		FIELD(string, classname),
		FIELD(string, model),
		FIELD(float, frame),
		FIELD(float, skin),
		FIELD(float, effects),
		FIELD(vector, mins),
		FIELD(vector, maxs),
		FIELD(vector, size),
		FIELD(function, touch),
		FIELD(function, use),
		FIELD(function, think),
		FIELD(function, blocked),
		FIELD(float, nextthink),
		FIELD(entity, groundentity),
		FIELD(float, health),
		FIELD(float, frags),
		FIELD(float, weapon),
		FIELD(string, weaponmodel),
		FIELD(float, weaponframe),
		FIELD(float, items),
		FIELD(float, takedamage),
		FIELD(entity, chain),
		FIELD(float, deadflag),
		FIELD(vector, view_ofs),
		FIELD(float, button0),
		FIELD(float, button1),
		FIELD(float, button2),
		FIELD(float, impulse),
		FIELD(float, fixangle),
		FIELD(vector, v_angle),
		FIELD(float, idealpitch),
		FIELD(string, netname),
		FIELD(entity, enemy),
		FIELD(float, flags),
		FIELD(float, colormap),
		FIELD(float, team),
		FIELD(float, max_health),
		FIELD(float, teleport_time),
		FIELD(float, armortype),
		FIELD(float, armorvalue),
		FIELD(float, waterlevel),
		FIELD(float, watertype),
		FIELD(float, ideal_yaw),
		FIELD(float, yaw_speed),
		FIELD(entity, goalentity),
		FIELD(float, spawnflags),
		FIELD(string, target),
		FIELD(string, targetname),
		FIELD(float, dmg_take),
		FIELD(float, dmg_save),
		FIELD(entity, dmg_inflictor),
		FIELD(entity, owner),
		FIELD(vector, movedir),
		FIELD(string, noise),
		FIELD(string, noise1),
		FIELD(string, noise2),
		FIELD(string, noise3)
	};
#undef FIELD
	int	i, j, mark = Hunk_LowMark ();
	int	words = progs->entityfields;
	int	next = (int)((sizeof(entvars_t) + 3) / 4);
	int	*remap = (int *) Hunk_AllocName (words * sizeof(*remap), "qfields");

	/* Map words, not declarations: a vector and its _x, _y, _z aliases
	 * share storage, including for fields known only to QuakeC. */
	for (i = 0; i < words; i++)
		remap[i] = -1;
	for (i = 0; i < (int)(sizeof(shared) / sizeof(shared[0])); i++)
	{
		const ddef_t *d = ED_FindField (shared[i].name);

		if (!d || d->type != shared[i].type)
			Host_Error ("Invalid Quake field %s", shared[i].name);
		for (j = 0; j < type_size[d->type]; j++)
		{
			if (remap[d->ofs + j] != -1)
				Host_Error ("Overlapping Quake field %s", shared[i].name);
			remap[d->ofs + j] = shared[i].offset + j;
		}
	}
	for (i = 0; i < words; i++)
		if (remap[i] == -1)
			remap[i] = next++;
	if (next > (INT_MAX / MAX_EDICTS - (int)sizeof(edict_t)) / 4)
		Host_Error ("Too many remapped Quake entity fields (%d)", next);

	/* Map/save parsing uses the definitions. OP_LOAD_* and OP_ADDRESS
	 * instead read the field constants qcc emitted into the globals. */
	for (i = 0; i < progs->numfielddefs; i++)
	{
		ddef_t *d = &pr_fielddefs[i];

		for (j = 1; j < type_size[d->type]; j++)
			if (remap[d->ofs + j] != remap[d->ofs] + j)
				Host_Error ("Split Quake vector field %s", PR_GetString(d->s_name));
		d->ofs = remap[d->ofs];
	}
	for (i = 0; i < progs->numglobaldefs; i++)
	{
		const ddef_t *d = &pr_globaldefs[i];
		int offset;

		if ((d->type & ~DEF_SAVEGLOBAL) != ev_field)
			continue;
		offset = G_INT(d->ofs);
		if (offset < 0 || offset >= words)
			Host_Error ("Bad Quake field constant %d at global %d", offset, d->ofs);
		G_INT(d->ofs) = remap[offset];
	}
	progs->entityfields = next;
	Hunk_FreeToLowMark (mark);
}

static void *PR_QuakeGlobal (const char *name, etype_t type)
{
	const ddef_t *d = ED_FindGlobal (name);

	if (!d || (d->type & ~DEF_SAVEGLOBAL) != type)
		Host_Error ("Invalid Quake global %s", name);
	if (type == ev_function && (G_FUNCTION(d->ofs) <= 0 || G_FUNCTION(d->ofs) >= progs->numfunctions))
		Host_Error ("Invalid Quake function %s", name);
	return &G_FLOAT(d->ofs);
}

/* Ironwail's PR_HasGlobal: a float global `name' holding `value'. */
static qboolean PR_QuakeHasGlobal (const char *name, float value)
{
	const ddef_t *d = ED_FindGlobal (name);

	return d && (d->type & ~DEF_SAVEGLOBAL) == ev_float && G_FLOAT(d->ofs) == value;
}

static void PR_BindQuakeABI (void)
{
	PR_RemapQuakeFields ();
	PR_BindQuakeBuiltins ();	/* the 2021 rerelease's (#1291) */
	/* Ironwail's PR_FindSupportedEffects: the rerelease's progs, and so its
	 * quad and pent lights (quake_effects.h, #1291). */
	pr_quake_qex_effects = PR_QuakeHasGlobal ("EF_QUADLIGHT", QEX_EF_QUADLIGHT) &&
		(PR_QuakeHasGlobal ("EF_PENTLIGHT", QEX_EF_PENTALIGHT) ||
		 PR_QuakeHasGlobal ("EF_PENTALIGHT", QEX_EF_PENTALIGHT));

#define BIND(t,m) sv_globals.m = PR_QuakeGlobal (#m, ev_##t)
	BIND(entity, self);
	BIND(entity, other);
	BIND(entity, world);
	BIND(float, time);
	BIND(float, frametime);
	BIND(float, force_retouch);
	BIND(string, mapname);
	BIND(float, deathmatch);
	BIND(float, coop);
	BIND(float, teamplay);
	BIND(float, serverflags);
	BIND(float, total_secrets);
	BIND(float, total_monsters);
	BIND(float, found_secrets);
	BIND(float, killed_monsters);
	sv_globals.parm = PR_QuakeGlobal ("parm1", ev_float);
	if (sv_globals.parm - pr_globals > progs->numglobals - NUM_SPAWN_PARMS)
		Host_Error ("Truncated Quake spawn parameters");
	BIND(vector, v_forward);
	BIND(vector, v_up);
	BIND(vector, v_right);
	BIND(float, trace_allsolid);
	BIND(float, trace_startsolid);
	BIND(float, trace_fraction);
	BIND(vector, trace_endpos);
	BIND(vector, trace_plane_normal);
	BIND(float, trace_plane_dist);
	BIND(entity, trace_ent);
	BIND(float, trace_inopen);
	BIND(float, trace_inwater);
	BIND(entity, msg_entity);
	BIND(function, main);
	BIND(function, StartFrame);
	BIND(function, PlayerPreThink);
	BIND(function, PlayerPostThink);
	BIND(function, ClientKill);
	BIND(function, ClientConnect);
	BIND(function, PutClientInServer);
	BIND(function, ClientDisconnect);
#undef BIND

	/* H2 server code writes these even when the gamecode doesn't use them.
	 * Keep each in its own word outside the VM and reset it on every load. */
#define H2_ONLY(t,m) do { static t cell; cell = 0; sv_globals.m = &cell; } while (0)
	H2_ONLY(string_t, startspot);
	H2_ONLY(float, randomclass);
	H2_ONLY(float, cl_playerclass);
	H2_ONLY(float, chunk_cnt);
	H2_ONLY(float, done_precache);
	H2_ONLY(float, cycle_wrapped);
	H2_ONLY(float, crouch_cnt);
	H2_ONLY(float, modelindex_assassin);
	H2_ONLY(float, modelindex_crusader);
	H2_ONLY(float, modelindex_paladin);
	H2_ONLY(float, modelindex_necromancer);
	H2_ONLY(float, modelindex_sheep);
	H2_ONLY(float, num_players);
	H2_ONLY(float, exp_mult);
	H2_ONLY(func_t, ClientReEnter);
	H2_ONLY(func_t, ClassChangeWeapon);
#undef H2_ONLY
}
