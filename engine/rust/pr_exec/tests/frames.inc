/* SPDX-License-Identifier: GPL-2.0-or-later */
struct vm_invocation {
	int pc, steps;
	float value;
	int switching, base;
};
typedef void (*vm_leaf)(float *);
static const builtin_t *leaf_table;
static const vm_leaf *leaves;
struct vm_storage {
	prstack_t *stack;
	int *locals;
	int tail_slack;
};
struct vm_image {
	float *words;
	dstatement_t *code;
	dfunction_t *functions;
	const struct vm_storage *storage;
	dfunction_t *current;
	int statement, argc, depth, used;
	int num_globals, num_statements, num_functions, num_builtins, v6, quake;
	struct vm_edicts *edicts;
	const vm_leaf *leaves;
};
extern struct outcome VM_Poll(struct vm_image *, struct vm_invocation *, int);
extern int VM_PollBuiltin(int, const dfunction_t *, int, int);
struct vm_host {
	struct vm_storage storage;
	int *depth, *used;
};
struct vm_action { int status, detail; };
extern struct vm_action VM_PollNative(const struct vm_host *, struct vm_invocation *, int,
                                      const dprograms_t *, int, const vm_leaf *);

/* Only the invocation survives reentry. Rebind every image alias, including
 * the leaf table, and publish the mutable context before returning to C. */
static struct vm_action poll_image(struct vm_invocation *inv, func_t entry)
{
	static const struct vm_host host = {
		{ pr_stack, localstack, PR_GLOBALS_TAIL_SLACK }, &pr_depth, &localstack_used
	};
	return VM_PollNative(&host, inv, entry, progs, PF_QuakeProgs(),
	                     pr_builtins == leaf_table ? leaves : NULL);
}

/* Only a consecutive native CALL with arguments already in place needs
 * the small poll. QC calls, faults and argument copies use full dispatch.
 * Retain only scalar cursors across each potentially reentrant builtin. */
static __attribute__((noinline)) void poll_calls(struct vm_invocation *inv)
{
	int pc = inv->pc, steps = inv->steps;
	while (steps < 100000 && !leaves && (unsigned)pc < (unsigned)progs->numstatements) {
		const dstatement_t *st = &pr_statements[pc];
		unsigned argc = st->op - OP_CALL0;
		if (argc > 8 || (argc && !PF_QuakeProgs())) break;
		int id = VM_PollBuiltin(G_INT(st->a), pr_functions, progs->numfunctions, pr_numbuiltins);
		if (!id) break;
#ifdef VM_COVERAGE
		VM_Observed(st->op);
#endif
		pr_xstatement = pc++;
		pr_argc = argc;
		pr_xfunction->profile = (int)((unsigned)pr_xfunction->profile + 1);
		steps++;
		pr_builtins[id]();
	}
	inv->pc = pc;
	inv->steps = steps;
}

static void run_rust(func_t entry, const char *name)
{
	struct vm_invocation inv = {0};
	for (;;) {
		struct vm_action out = poll_image(&inv, entry);
		if (out.status == 6) {
			pr_trace = false;
			pr_builtins[out.detail]();
			if ((unsigned)inv.pc < (unsigned)progs->numstatements &&
			    (unsigned)(pr_statements[inv.pc].op - OP_CALL0) <= 8)
				poll_calls(&inv);
			continue;
		}
		if (out.status == 7) Host_Error("PR_ExecuteProgram: NULL function %s", name);
		if (out.status == 8) Host_Error("PR_ExecuteProgram: %s is builtin #%d, not a QuakeC function", name, out.detail);
		pr_trace = false;
		if (!out.status) return;
		switch (out.status) {
		case 1: PR_RunError("runaway loop error");
		case 2: PR_RunError("Bad opcode %i", out.detail);
		case 3: PR_RunError("%s not done yet!", pr_opnames[out.detail]);
		case 4: PR_RunError("%s", out.detail == OP_CASE ? "fucked case!" : "caserange fucked!");
		case 5: PR_RunError("array index out of bounds: %d", out.detail);
		case 9:
			if (!out.detail) PR_RunError("NULL function");
			PR_RunError("Bad function call number %d", out.detail);
		case 10: PR_RunError("Bad builtin call number %d", out.detail);
		case 11: PR_RunError("stack overflow");
		case 12: PR_RunError("EnterFunction: locals stack overflow");
		default: abort();
		}
	}
}

static int builtin_argc;
static void observe_args(void)
{
	CHECK(pr_argc == builtin_argc && pr_depth == 1 && pr_xstatement == 1);
	CHECK(pr_globals[OFS_PARM0] == (pr_argc ? 13 : 0));
	CHECK(pr_globals[OFS_PARM1] == (pr_argc > 1 ? 17 : 0));
	pr_globals[OFS_RETURN] = 99;
}

static void test_legacy_frames(void)
{
	reset_vm();
	int last = progs->numglobals - 1;
	/* A variadic QC callee must see its original local, not the argument. */
	pr_functions[2].first_statement = 4;
	pr_functions[2].parm_start = 60;
	pr_functions[2].locals = 1;
	pr_functions[2].numparms = -1;
	pr_functions[2].parm_size[0] = 1;
	pr_globals[60] = 23;
	put_int(40, 2);
	pr_globals[last - 1] = 13;
	pr_globals[last] = 17;
	pr_globals[OFS_PARM0 + 2] = 99;
	/* Old HCC images can need one padded word for CALL1 and two for RETURN. */
	ins(1, OP_CALL1, 40, last - 1, 0);
	ins(2, OP_STORE_F, OFS_RETURN, 41, 0);
	ins(3, OP_RETURN, last, 0, 0);
	ins(4, OP_RETURN, 60, 0, 0);
	run_vm(1);
	CHECK(pr_globals[41] == 23 && pr_globals[60] == 23);
	CHECK(pr_globals[OFS_PARM0] == 13 && pr_globals[OFS_PARM0 + 1] == 17);
	CHECK(pr_globals[OFS_PARM0 + 2] == 0 && pr_globals[OFS_RETURN] == 17);
	CHECK(pr_globals[OFS_RETURN + 1] == 0 && pr_globals[OFS_RETURN + 2] == 0);

	/* A writable array maximum can't make padding into another element. */
	reset_vm();
	put_int(last - 1, 1);
	pr_globals[41] = 1;
	ins(1, OP_FETCH_GBL_F, last, 41, 42);
	ins(2, OP_RETURN, last, 0, 0);
	fatal_hook = flow_fatal;
	if (!setjmp(flow_abort)) {
		run_vm(1);
		CHECK(0);
	}
	fatal_hook = NULL;
	CHECK(pr_xstatement == 1 && strstr(diagnostic, "array index out of bounds: 1\n"));
}

static void redirect_call(void)
{
	CHECK(pr_xstatement == 1 || pr_xstatement == 2);
	CHECK(pr_xfunction->profile == pr_xstatement);
	/* The second yield changes the third call from a builtin to QC. */
	if (pr_xstatement == 2) put_int(40, 2);
}

static void test_redirect(void)
{
	reset_vm();
	hook = redirect_call;
	put_int(40, 7);
	pr_functions[2].first_statement = 5;
	pr_globals[41] = 17;
	for (int i = 1; i <= 3; i++) ins(i, OP_CALL0, 40, 0, 0);
	ins(4, OP_RETURN, OFS_RETURN, 0, 0);
	ins(5, OP_RETURN, 41, 0, 0);
	run_vm(1);
	CHECK(pr_globals[OFS_RETURN] == 17 && pr_xstatement == 4 && !pr_depth);
	CHECK(pr_functions[1].profile == 4 && pr_functions[2].profile == 1);
}

static void test_frames(void)
{
	for (int argc = 0; argc <= 8; ++argc) {
		struct snapshot c, rust;
		for (int lane = 0; lane < 2; ++lane) {
			reset_vm();
			executor = lane ? run_rust : PR_ExecuteProgram;
			hook = observe_args;
			builtin_argc = argc;
			put_int(40, 7);
			pr_globals[41] = 13;
			pr_globals[44] = 17;
			ins(1, OP_CALL0 + argc, 40, 41, 44);
			ins(2, OP_RETURN, OFS_RETURN, 0, 0);
			run_vm(1);
			CHECK(pr_globals[OFS_RETURN] == 99 && !pr_depth);
			capture(lane ? &rust : &c);
		}
		CHECK(!memcmp(c.words, rust.words, sizeof(c.words)));
		CHECK(!memcmp(c.profile, rust.profile, sizeof(c.profile)));
		CHECK(c.pc == rust.pc && c.argc == rust.argc && c.function == rust.function);
	}
	for (int lane = 0; lane < 2; ++lane) {
		executor = lane ? run_rust : PR_ExecuteProgram;
		test_legacy_frames();
		test_redirect();
		test_reentry();
#ifndef H2W
		test_image();
#endif
		test_limits();
	}
	executor = PR_ExecuteProgram;
	puts(TARGET ": C/Rust CALL0..8, variadic frames, tail slack, reentry and isolated limits passed");
}
