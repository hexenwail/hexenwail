/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Link two validated v6 programs at map load. H2 owns the server entry
 * points. Quake callbacks are ordinary function numbers in the same VM,
 * so nested damage, pain and death calls use the normal interpreter stack. */
#include "pr_cross_fields.h"
#include "pr_cross_globals.h"

static void *PR_CrossJoin (const void *base, int count, const void *extra,
			 int added, size_t width)
{
	byte *out;
	if (added > INT_MAX / (int)width - count)
		Host_Error ("Crossover program too large");
	out = (byte *)Hunk_AllocName ((count + added) * width, "crossvm");
	memcpy (out, base, count * width);
	memcpy (out + count * width, extra, added * width);
	return out;
}

/* Save files identify fields and globals by name, not by offset. Publish
 * only the private words; the H2 definition owns each shared word. */
static int PR_CrossSaveName (const pr_vmstate_t *q, int offset)
{
	char *name;
	int id;
	size_t size;

	if ((unsigned)offset >= (unsigned)q->stringssize)
		Host_Error ("Invalid crossover save name");
	size = sizeof("qc.") + strlen (q->strings + offset);
	if (size > 64)
		Host_Error ("Crossover save name too long");
	id = PR_AllocString (size, &name);
	q_snprintf (name, size, "qc.%s", q->strings + offset);
	return id;
}

static void PR_CrossSaveDefs (pr_vmstate_t *q, int firstfield)
{
	int i, count = 0;
	for (i = 1; i < q->progs->numfielddefs; i++)
	{
		ddef_t d = q->fielddefs[i];
		if (d.ofs < firstfield)
			continue;
		d.s_name = PR_CrossSaveName (q, d.s_name);
		q->fielddefs[count++] = d;
	}
	pr_fielddefs = PR_CrossJoin (pr_fielddefs, progs->numfielddefs,
				q->fielddefs, count, sizeof(*pr_fielddefs));
	progs->numfielddefs += count;

	count = 0;
	for (i = 0; i < q->progs->numglobaldefs; i++)
	{
		ddef_t d = q->globaldefs[i];
		if (!(d.type & DEF_SAVEGLOBAL))
			continue;
		d.s_name = PR_CrossSaveName (q, d.s_name);
		d.ofs += progs->numglobals;
		q->globaldefs[count++] = d;
	}
	pr_globaldefs = PR_CrossJoin (pr_globaldefs, progs->numglobaldefs,
				q->globaldefs, count, sizeof(*pr_globaldefs));
	progs->numglobaldefs += count;
}

/* player: -quakeplayer (pr_qplayer.h). Quake keeps its own T_Damage and
 * DropBackpack there; PR_QuakePlayerCall routes damage at call time. */
static void PR_CrossLink (pr_vmstate_t *q, sv_def_t *layout, qboolean player)
{
	dprograms_t *p = q->progs;
	int i, first = progs->numfunctions;
	int firstfield = progs->entityfields;
	dfunction_t *damage = ED_FindFunction ("T_Damage");
	dfunction_t *drop = ED_FindFunction ("DropBackpack");
	const char *bad;

	if (!is_progs_v6 || (!player && (!damage || damage->numparms != 4 || !drop || drop->numparms)))
		Host_Error ("%s needs Hexen II v6 combat and inventory functions",
			    player ? "-quakeplayer" : "-quakecross");
	PR_CrossFields (q);
	PR_CrossGlobals (q);

	/* Keep offset zero shared: the null function and empty string are
	 * tested as integers by both games. Relocate constants, not locals. */
	for (i = 0; i < p->numglobaldefs; i++)
	{
		const ddef_t *d = &q->globaldefs[i];
		int *word = (int *)&q->globals[d->ofs];
		if (!*word)
			continue;
		switch (d->type & ~DEF_SAVEGLOBAL)
		{
		case ev_string:
			if ((unsigned)*word >= (unsigned)p->numstrings)
				Host_Error ("Invalid crossover string constant");
			*word += progs->numstrings;
			break;
		case ev_function:
			if ((unsigned)*word >= (unsigned)p->numfunctions ||
			    (unsigned)q->functions[*word].s_name >= (unsigned)p->numstrings)
				Host_Error ("Invalid crossover function constant");
			/* Shared signatures. Hits go through H2 armor, artifacts,
			 * pain and XP; drops must not write Quake ammo into players. */
			if (player)
				*word += first;
			else if (!strcmp (q->strings + q->functions[*word].s_name, "T_Damage"))
				*word = damage - pr_functions;
			else if (!strcmp (q->strings + q->functions[*word].s_name, "DropBackpack"))
				*word = drop - pr_functions;
			else
				*word += first;
			break;
		}
	}
	for (i = 0; i < p->numfunctions; i++)
	{
		dfunction_t *fn = &q->functions[i];
		if ((unsigned)fn->s_name >= (unsigned)p->numstrings ||
		    (unsigned)fn->s_file >= (unsigned)p->numstrings)
			Host_Error ("Invalid crossover function name");
		fn->s_name += progs->numstrings;
		fn->s_file += progs->numstrings;
		if (fn->first_statement >= 0)
		{
			fn->first_statement += progs->numstatements;
			fn->parm_start += progs->numglobals;
		}
	}

	pr_strings = PR_CrossJoin (pr_strings, progs->numstrings, q->strings, p->numstrings, 1);
	/* Quake's reserved words are addressed through H2's parameter block.
	 * Their unused copies form the zero tail for old H2 scalar returns. */
	memset (q->globals, 0, PR_GLOBALS_TAIL_SLACK * sizeof(*q->globals));
	pr_globals = PR_CrossJoin (pr_globals, progs->numglobals, q->globals, p->numglobals, sizeof(*pr_globals));
	PR_CrossSaveDefs (q, firstfield);
	pr_functions = PR_CrossJoin (pr_functions, first, q->functions, p->numfunctions, sizeof(*pr_functions));
	pr_statements = PR_CrossJoin (pr_statements, progs->numstatements, q->statements, p->numstatements, sizeof(*pr_statements));
	progs->numstrings += p->numstrings;
	pr_stringssize = progs->numstrings;
	progs->numglobals += p->numglobals;
	progs->numstatements += p->numstatements;
	progs->numfunctions += p->numfunctions;
	for (; layout->field; layout++)
		set_address (layout, &G_FLOAT(layout->offset));
	bad = PR_ValidateBytecode (pr_statements, progs->numstatements,
			pr_functions, progs->numfunctions, progs->numglobals, true, 0, NULL);
	if (bad)
		Host_Error ("Crossover link: %s", bad);
	pr_cross_first = first;
	pr_cross_crc = q->crc;
	if (player)
		return;
	pr_cross_image = progs;
	Con_Printf ("Crossover: Hexen II players, Quake monster callbacks\n");
}
