/* SPDX-License-Identifier: GPL-2.0-or-later
 * Trusted Nix gamecode only. Run C until a builtin or return, then advance
 * the independent Rust VM to that same boundary before either can resume. */
#include "round.inc"
#include "vlen.inc"
#define Hunk_AllocName(bytes, name) calloc(1, bytes)
#include "convert.inc"
#undef Hunk_AllocName

static struct vm_image peer;
static struct vm_invocation invocation;
static func_t entry;
static int yields, steps;

static int function_named(const char *name)
{
	for (int i = 1; i < progs->numfunctions; i++)
		if (!strcmp(PR_GetString(pr_functions[i].s_name), name)) return i;
	fprintf(stderr, "missing function %s\n", name);
	exit(1);
}

static int offset_named(int ofs, int count, const char *name)
{
	const ddef_v6_t *defs = (const void *)((byte *)progs + ofs);
	for (int i = 0; i < count; i++)
		if (!strcmp(PR_GetString(defs[i].s_name), name)) return defs[i].ofs;
	fprintf(stderr, "missing definition %s\n", name);
	exit(1);
}

static int global_slot(const char *name)
{
	return offset_named(progs->ofs_globaldefs, progs->numglobaldefs, name);
}

static int field_slot(const char *name)
{
	return offset_named(progs->ofs_fielddefs, progs->numfielddefs, name);
}

static void checkpoint(int id)
{
	/* The two VMs use the same libc stream. Replay each segment with its
	 * own seed, comparing the next draw as well as the computed words. */
	int next = rand();
	srand(1729);
	struct outcome out = VM_Poll(&peer, &invocation, entry);
	CHECK(out.status == (id ? 6 : 0) && (!id || out.detail == id));
	CHECK(rand() == next);
	srand(1729);
	CHECK(pr_xstatement == peer.statement && pr_argc == peer.argc);
	CHECK(!pr_trace && !diagnostic[0]);
	CHECK(peer.current == (pr_xfunction ? peer.functions + (pr_xfunction - pr_functions) : NULL));
	CHECK(pr_depth == peer.depth && localstack_used == peer.used);
	/* Include the popped frames as well: a QC-only call may never yield. */
	for (int i = 0; i < MAX_STACK_DEPTH; i++) {
		const prstack_t *frame = &peer.storage->stack[i];
		CHECK(frame->s == pr_stack[i].s);
		CHECK(frame->f == (pr_stack[i].f ? peer.functions + (pr_stack[i].f - pr_functions) : NULL));
	}
	CHECK(!memcmp(localstack, peer.storage->locals, sizeof(localstack)));
	CHECK(!memcmp(pr_globals, peer.words, (progs->numglobals + PR_GLOBALS_TAIL_SLACK) * sizeof(float)));
	CHECK(!memcmp(pr_functions, peer.functions, progs->numfunctions * sizeof(dfunction_t)));
	CHECK(!memcmp(sv.edicts, peer.edicts->words, 2 * pr_edict_size));
}

/* Deterministic host inputs: skill 2, teamplay enabled, other modes off.
 * The mover's setorigin has no linked world or triggers in this fixture. */
static void game_cvar(void)
{
	const char *name = PR_GetString(G_INT(OFS_PARM0));
	G_FLOAT(OFS_RETURN) = !strcmp(name, "skill") ? 2 : !strcmp(name, "teamplay");
}

static void game_setorigin(void)
{
	CHECK(G_INT(OFS_PARM0) == pr_edict_size);
	VectorCopy(G_VECTOR(OFS_PARM1), PROG_TO_EDICT(pr_edict_size)->v.origin);
}

static const builtin_t game_actions[] = {
	[2] = game_setorigin, [12] = PF_vlen, [36] = PF_rint, [43] = PF_fabs, [45] = game_cvar
};

static void game_yield(void)
{
	int fn = G_INT(pr_statements[pr_xstatement].a);
	int id = -pr_functions[fn].first_statement;
	CHECK(game_actions[id]);
	checkpoint(id);
	yields++;
	game_actions[id]();
	float *words = pr_globals;
	edict_t *edicts = sv.edicts;
	pr_globals = peer.words;
	sv.edicts = (edict_t *)peer.edicts->words;
	game_actions[id]();
	pr_globals = words;
	sv.edicts = edicts;
}

static void game_run(func_t fn)
{
	entry = fn;
	invocation = (struct vm_invocation){0};
	srand(1729);
	PR_ExecuteProgram(fn, PR_GetString(pr_functions[fn].s_name));
	checkpoint(0);
	CHECK(!pr_depth && !localstack_used && !pr_xfunction);
	steps += invocation.steps;
}

static void test_program(const char *program)
{
	char path[4096];
	CHECK(q_snprintf(path, sizeof(path), "%s/%s", getenv("VM_GAMECODE"), program) < (int)sizeof(path));
	FILE *file = fopen(path, "rb");
	CHECK(file && !fseek(file, 0, SEEK_END));
	long size = ftell(file);
	CHECK(size >= (long)sizeof(dprograms_t) && !fseek(file, 0, SEEK_SET));
	/* These five little-endian v6 images end with the writable globals.
	 * Keep original offsets, string pool, initial values and all functions. */
	byte *data = calloc(1, size + PR_GLOBALS_TAIL_SLACK * sizeof(float));
	CHECK(data && fread(data, 1, size, file) == (size_t)size);
	fclose(file);
	reset_vm();
	progs = (dprograms_t *)data;
	CHECK(progs->version == PROG_VERSION_V6 && progs->ofs_globals + 4 * progs->numglobals == size);
	is_progs_v6 = true;
	pr_strings = (char *)data + progs->ofs_strings;
	pr_stringssize = progs->numstrings;
	pr_functions = (dfunction_t *)(data + progs->ofs_functions);
	pr_globals = (float *)(data + progs->ofs_globals);
	pr_statements = PR_ConvertV6Stmts((dstatement_v6_t *)(data + progs->ofs_statements), progs->numstatements);
	builtin_t bindings[sizeof(game_actions) / sizeof(game_actions[0])];
	pr_numbuiltins = sizeof(bindings) / sizeof(bindings[0]);
	for (int i = 0; i < pr_numbuiltins; i++) bindings[i] = game_yield;
	pr_builtins = bindings;
	pr_edict_size = progs->entityfields * 4 + sizeof(edict_t) - sizeof(entvars_t);
	pr_edict_size = (pr_edict_size + sizeof(void *) - 1) & ~(sizeof(void *) - 1);
	sv.edicts = calloc(2, pr_edict_size);
	CHECK(sv.edicts);
	sv.state = ss_active;
	sv_globals.self = (int *)(pr_globals + global_slot("self"));
	sv_globals.time = pr_globals + global_slot("time");
	*sv_globals.self = pr_edict_size;
	edict_t *button = PROG_TO_EDICT(pr_edict_size);
	float *fields = (float *)&button->v;
	*sv_globals.time = button->v.ltime = 12;
	float *pos = fields + field_slot("pos1");
	pos[0] = 3;
	pos[1] = 4;
	fields[field_slot("speed")] = 5;
	fields[field_slot("wait")] = 1;

	prstack_t stack[MAX_STACK_DEPTH] = {0};
	int locals[LOCALSTACK_SIZE] = {0};
	const struct vm_storage storage = { stack, locals, PR_GLOBALS_TAIL_SLACK };
	struct vm_edicts ed = edict_layout(calloc(2, pr_edict_size), 2 * pr_edict_size);
	size_t bytes = (progs->numglobals + PR_GLOBALS_TAIL_SLACK) * sizeof(float);
	peer = (struct vm_image){
		.words = malloc(bytes), .code = pr_statements, .storage = &storage,
		.functions = malloc(progs->numfunctions * sizeof(dfunction_t)),
		.num_globals = progs->numglobals, .num_statements = progs->numstatements,
		.num_functions = progs->numfunctions, .num_builtins = pr_numbuiltins,
		.v6 = is_progs_v6, .edicts = &ed
	};
	CHECK(peer.words && peer.functions && ed.words);
	memcpy(peer.words, pr_globals, bytes);
	memcpy(peer.functions, pr_functions, progs->numfunctions * sizeof(dfunction_t));
	memcpy(ed.words, sv.edicts, 2 * pr_edict_size);
	yields = steps = 0;
	game_run(function_named("StartFrame"));
	CHECK(pr_globals[global_slot("framecount")] == 1 && pr_globals[global_slot("skill")] == 2);
	pr_globals[OFS_PARM0] = peer.words[OFS_PARM0] = -5;
	game_run(function_named("byte_me"));
	CHECK(pr_globals[OFS_RETURN] == -16);
	game_run(function_named("ChunkVelocity"));
	CHECK(pr_functions[function_named("crandom")].profile && pr_globals[OFS_RETURN + 2] > 0);
	/* button_return -> SUB_CalcMove -> vlen; then run the actual scheduled
	 * think, which calls setorigin and the saved button_done function. */
	game_run(function_named("button_return"));
	CHECK(button->v.think == function_named("SUB_CalcMoveDone") && button->v.nextthink == 13);
	CHECK(button->v.velocity[0] == 3 && button->v.velocity[1] == 4);
	game_run(button->v.think);
	CHECK(button->v.origin[0] == 3 && button->v.origin[1] == 4 && button->v.nextthink == -1);
	CHECK(pr_functions[function_named("button_done")].profile && fields[field_slot("state")] == 1);
	int total = 0;
	for (int i = 0; i < progs->numfunctions; i++) total += pr_functions[i].profile;
	CHECK(steps == total);
	printf(TARGET " %s: C/Rust StartFrame, byte_me, ChunkVelocity, button_return + think: "
	       "%d steps, %d yields, %d globals, %d profiles, %d edict bytes matched\n",
	       program, steps, yields, progs->numglobals, progs->numfunctions, 2 * pr_edict_size);
	free(peer.functions);
	free(peer.words);
	free(ed.words);
	free(sv.edicts);
	free(pr_statements);
	free(data);
}

static void test_bundled(void)
{
#ifdef H2W
	test_program("hw/hwprogs.dat");
	test_program("siege/hwprogs.dat");
#else
	test_program("data1/progs.dat");
	test_program("data1/progs2.dat");
	test_program("portals/progs.dat");
#endif
}
