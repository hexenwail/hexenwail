/* SPDX-License-Identifier: GPL-2.0-or-later */
struct vm_invocation {
	int pc, steps;
	float value;
	int switching, charged, base;
};
struct vm_image {
	float *words;
	dstatement_t *code;
	dfunction_t *functions;
	prstack_t *stack;
	int *locals;
	dfunction_t *current;
	int statement, argc, depth, used;
	int num_globals, num_statements, num_functions, num_builtins, v6, quake;
	struct vm_edicts *edicts;
};
extern struct outcome VM_Poll(struct vm_image *, struct vm_invocation *, int);

static void run_rust(func_t entry, const char *name)
{
	struct vm_invocation inv = {0};
	for (;;) {
		/* The builtin may have switched images or recursively entered QC.
		 * Never cache image pointers across that boundary. */
		struct vm_image image = {
			pr_globals, pr_statements, pr_functions, pr_stack, localstack,
			pr_xfunction, pr_xstatement, pr_argc, pr_depth, localstack_used,
			progs->numglobals, progs->numstatements, progs->numfunctions,
			pr_numbuiltins, is_progs_v6, PF_QuakeProgs(), NULL
		};
		struct outcome out = VM_Poll(&image, &inv, entry);
		pr_xfunction = image.current;
		pr_xstatement = image.statement;
		pr_argc = image.argc;
		pr_depth = image.depth;
		localstack_used = image.used;
		if (out.status == 7) Host_Error("PR_ExecuteProgram: NULL function %s", name);
		if (out.status == 8) Host_Error("PR_ExecuteProgram: %s is builtin #%d, not a QuakeC function", name, out.detail);
		pr_trace = false;
		if (!out.status) return;
		pr_xstatement = out.pc;
		switch (out.status) {
		case 6: pr_builtins[out.detail](); break;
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
		test_reentry();
#ifndef H2W
		test_image();
#endif
		test_limits();
	}
	executor = PR_ExecuteProgram;
	puts(TARGET ": C/Rust CALL0..8, reentry and isolated limits passed");
}
