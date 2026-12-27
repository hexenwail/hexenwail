/* SPDX-License-Identifier: GPL-2.0-or-later
 * Dictionary scenarios shared by the C-only audit and the target adapters.
 * The two run separately, each against the immutable fixture. */
#include <assert.h>
#include <limits.h>
#include "quakedef.h"
#include "pr_server.h"
#include "q_ctype.h"
#ifdef PR_EXEC_LIVE
#include "pr_exec_live.h"
#endif
#include "dictionary.inc"

static char names[8][80] = {"", "alpha", "gravity", "Alpha", "maxspeed", "\x80name"};
static dprograms_t image;
static char external[300][16];
static char arena[64];
static int used;

void Host_Error (const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	vprintf (fmt, args);
	va_end (args);
	exit (77);
}

void Sys_Error (const char *fmt, ...)
{
	(void)fmt;
	abort ();
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list args;
	(void)flags;
	va_start (args, fmt);
	vprintf (fmt, args);
	va_end (args);
}

void *Hunk_AllocName (int size, const char *name)
{
	char *ptr = arena + used;
	assert (size > 0 && size <= (int)sizeof(arena) - used);
	used += size;
	printf ("hunk %s %d count %d\n", name, size, pr_numknownstrings);
	return ptr;
}

static void storage (void)
{
	char *out = names[1];
	int i, id;

	assert (!PR_SetEngineString (NULL));
	assert (!PR_AllocString (0, &out) && out == names[1]);
	assert (!VM_TryString (INT_MIN) && !VM_TryString (pr_stringssize));
	for (i = 0; i < pr_stringssize; i++)
	{
		id = PR_SetEngineString (pr_strings + i);
		assert (PR_GetString (id) == pr_strings + i);
		assert (id == (i == pr_stringssize - 1 ? -1 : i));
	}
	/* Pointer identity, not string equality; live contents may change. */
	for (i = 0; i < 300; i++)
	{
		strcpy (external[i], "alpha");
		id = PR_SetEngineString (external[i]);
		assert (id == -2 - i && PR_SetEngineString (external[i]) == id);
	}
	for (i = 0; i < 300; i++)
		assert (PR_GetString (-2 - i) == external[i]);
	for (i = pr_numknownstrings; i < pr_maxknownstrings; i++)
		assert (!pr_knownstrings[i]);
	id = PR_AllocString (8, &out);
	strcpy (out, "owned");
	assert (out == PR_GetString (id) && PR_SetEngineString (out) == id);
	pr_knownstrings[3] = NULL;
	assert (!VM_TryString (-4));
	assert (PR_AllocString (3, NULL) == -4 && PR_GetString (-4) == arena + 8);
	printf ("storage %d %d %d %s\n", id, pr_numknownstrings, pr_maxknownstrings, out);
}

static void fields (void)
{
	ddef_t defs[] = {{0}, {.s_name = 80, .ofs = 2}, {.s_name = 160, .ofs = 4},
		{.s_name = 320, .ofs = 5}, {.s_name = 80, .ofs = 7}, {.s_name = 400, .ofs = 4},
		{.s_name = 480, .ofs = 9}, {.s_name = 560, .ofs = 10}};
	ddef_t other[] = {{.s_name = 80, .ofs = 11}, {.s_name = 240, .ofs = 8}};
	char query[80];
	edict_t ed = {0};
	int i;

	pr_fielddefs = defs;
	progs->numfielddefs = 8;
	pr_globaldefs = other;
	progs->numglobaldefs = 2;
	assert (ED_FindGlobal ("Alpha") == other + 1 && !ED_FindGlobal ("ALPHA"));
	assert (ED_GlobalAtOfs (11) == other && !ED_GlobalAtOfs (2));
	assert (ED_FieldAtOfs (4) == defs + 2 && !ED_FieldAtOfs (-1));
	assert (!ED_FieldDefAt (-1) && !ED_FieldDefAt (8));
	assert (ED_FindField ("") == defs && !GetEdictFieldValue (&ed, ""));
	assert (!PR_HasField ("Alpha"));
	for (i = 1; i < ED_NumFieldDefs (); i++)
	{
		eval_t *v;
		strcpy (query, names[i]);
		v = GetEdictFieldValue (&ed, query);
		printf ("field %d %d %td\n", i, ED_FieldDefAt (i)->ofs,
			v ? (char *)v - (char *)&ed.v : -1);
	}
	assert (GetEdictFieldValue (&ed, "alpha") == (eval_t *)((char *)&ed.v + 8));
	pr_fielddefs = other;
	progs->numfielddefs = 2;
	assert (PR_HasField ("Alpha") && ED_FindField ("alpha") == other);
	pr_fielddefs = defs;
	progs->numfielddefs = 8;
	assert (!PR_HasField ("Alpha") && ED_FindField ("alpha") == defs + 1);
	assert (ED_FindField (names[7]) == defs + 7 && ED_FindField (names[6]) == defs + 6);
}

static void functions (void)
{
	dfunction_t funcs[] = {{0}, {.s_name = 80}, {.s_name = 240}, {.s_name = 80},
		{.s_name = 480}, {.s_name = 560}, {.s_name = 400}};
	dfunction_t other[] = {{.s_name = 240}, {.s_name = 80}};
	int links[9] = {INT_MIN}, *next = links + 1, i;
	links[8] = INT_MAX;

	pr_functions = funcs;
	progs->numfunctions = 7;
	ED_IndexFunctions (next);
	assert (links[0] == INT_MIN && links[8] == INT_MAX);
	for (i = 0; i < 8; i++)
	{
		dfunction_t *exact = ED_FindFunction (names[i]);
		dfunction_t *folded = ED_FindFunctioni (names[i]);
		printf ("function %d %td %td\n", i, exact ? exact - funcs : -1,
			folded ? folded - funcs : -1);
	}
	assert (ED_FindFunction ("alpha") == funcs + 1 && ED_FindFunctioni ("ALPHA") == funcs + 1);
	assert (ED_FindFunction (names[6]) == funcs + 4 && ED_FindFunction (names[7]) == funcs + 5);
	pr_functions = other;
	progs->numfunctions = 2;
	assert (ED_FindFunction ("Alpha") == other && ED_FindFunction ("alpha") == other + 1);
	pr_functions = funcs;
	progs->numfunctions = 7;
	assert (ED_FindFunction ("Alpha") == funcs + 2);
	funcs[1].s_name = -2;
	ED_IndexFunctions (next);
	assert (links[0] == INT_MIN && links[8] == INT_MAX);
	strcpy (external[0], "Alpha");
	assert (ED_FindFunction ("Alpha") == funcs + 1 && ED_FindFunction ("alpha") == funcs + 3);
}

static void failure (const char *test)
{
	dfunction_t funcs[] = {{.s_name = 80}, {.s_name = INT_MIN}};
	ddef_t defs[] = {{.s_name = 80}, {.s_name = -1}};
	int next[2];

	PR_SetEngineString (pr_null_string);
	pr_knownstrings[0] = NULL;
	pr_functions = funcs;
	pr_fielddefs = pr_globaldefs = defs;
	progs->numfunctions = progs->numfielddefs = progs->numglobaldefs = 2;
	ED_IndexFunctions (next);
	/* Neither indexing nor an earlier match should resolve a later bad name. */
	assert (ED_FindFunction ("alpha") == funcs && ED_FindField ("alpha") == defs);
	if (!strcmp (test, "function")) ED_FindFunction ("missing");
	if (!strcmp (test, "folded")) ED_FindFunctioni ("missing");
	if (!strcmp (test, "field")) ED_FindField ("missing");
	if (!strcmp (test, "global")) ED_FindGlobal ("missing");
	if (!strcmp (test, "offset")) PR_GetString (pr_stringssize);
	if (!strcmp (test, "slot")) PR_GetString (-2);
	abort ();
}

#ifdef PR_EXEC_LIVE
/* Give every name the same 64-byte prefix, including absent names. */
static void collisions (void)
{
	char keys[127][80], lower[80];
	dfunction_t funcs[257] = {{0}};
	ddef_t defs[257] = {{0}};
	int next[257];

	for (int i = 0; i < 127; ++i)
		snprintf (keys[i], sizeof(keys[i]), "%064dK%03d", 0, i);
	for (int i = 0; i < 257; ++i)
		funcs[i].s_name = defs[i].s_name = ((i * 73 + 17) % 113) * sizeof(keys[0]);
	pr_strings = (char *)keys;
	pr_stringssize = sizeof(keys);
	pr_fielddefs = defs;
	pr_functions = funcs;
	progs->numfielddefs = progs->numfunctions = 257;
	ED_IndexFunctions (next);
	for (int i = 0; i < 127; ++i)
	{
		strcpy (lower, keys[i]);
		lower[64] = 'k';
		dfunction_t *exact = ED_FindFunction (keys[i]);
		dfunction_t *folded = ED_FindFunctioni (lower);
		ddef_t *field = ED_FindField (keys[i]);
		ddef_t *miss = ED_FindField (lower);
		printf ("%d %td %td %td %td\n", i, exact ? exact - funcs : -1,
			folded ? folded - funcs : -1, field ? field - defs : -1,
			miss ? miss - defs : -1);
	}
}
#endif

int main (int argc, char **argv)
{
	edict_t ed = {0};
	assert (!GetEdictFieldValue (&ed, ""));
	assert (!ED_NumFieldDefs () && !ED_FieldDefAt (0));
	progs = &image;
#ifdef PR_EXEC_LIVE
	if (argc == 2 && !strcmp (argv[1], "--collisions"))
	{
		collisions ();
		return 0;
	}
#endif
	pr_strings = (char *)names;
	pr_stringssize = sizeof(names);
	memset (names[6], 'a', 70);
	memset (names[7], 'a', 70);
	names[7][69] = 'b';
	if (argc > 1)
		failure (argv[1]);
	storage ();
	fields ();
	functions ();
	free (pr_knownstrings);
	return 0;
}
