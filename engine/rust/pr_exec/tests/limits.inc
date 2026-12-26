/* Included after the renamed executor. Check failures at Host_Error, before
 * any host cleanup can hide the VM state left by the failing instruction. */
#include <sys/wait.h>
#include <unistd.h>

struct limit_case {
	enum { LIMIT_ENTRY, LIMIT_CALL, LIMIT_DEPTH, LIMIT_LOCALS, LIMIT_STEPS,
	       LIMIT_CHAIN, LIMIT_STORE, LIMIT_BRANCH } kind;
	int value;
	const char *error;
};

static const struct limit_case *limit;

static void check_run_error(const char *op, int pc, int frames, int words, int profile)
{
	const char *line;
	int i;

	/* PR_RunError prints the stack before clearing only its depth. */
	CHECK(pr_depth == 0 && localstack_used == words);
	CHECK(pr_xfunction == &pr_functions[1] && pr_xstatement == pc);
	CHECK(pr_functions[1].profile == profile);
	CHECK(strncmp(diagnostic, op, strlen(op)) == 0);
	line = strchr(diagnostic, '\n');
	for (i = 0; i < frames; ++i) {
		CHECK(line != NULL);
		line = strchr(line + 1, '\n');
	}
	CHECK(line != NULL && !strncmp(line + 1, "<NO FUNCTION>\n", 14));
	line = strstr(line + 1, limit->error);
	CHECK(line != NULL && strstr(line + strlen(limit->error), "Program error"));
}

static void limit_fatal(void)
{
	CHECK(limit->error != NULL);
	switch (limit->kind) {
	case LIMIT_ENTRY:
		/* Host validation precedes even the trace reset, unlike OP_CALL. */
		CHECK(pr_trace && pr_xstatement == 11 && pr_argc == 3);
		CHECK(pr_depth == 0 && localstack_used == 0 && !pr_xfunction);
		CHECK(strstr(diagnostic, limit->error) && !strstr(diagnostic, "Program error"));
		break;
	case LIMIT_CALL:
		check_run_error("CALL1 ", 1, 1, 1, 1);
		CHECK(pr_argc == 1 && pr_globals[OFS_PARM0] == 17);
		break;
	case LIMIT_DEPTH:
		check_run_error("CALL0 ", 3, 64, 63, 63 * 3);
		CHECK(pr_globals[40] == 1 && pr_stack[63].s == 3);
		break;
	case LIMIT_LOCALS:
		check_run_error("CALL0 ", 1, 2, 1, 1);
		CHECK(pr_functions[2].profile == 0 && pr_globals[2107] == 23);
		break;
	case LIMIT_CHAIN:
		check_run_error("CALL0 ", 5, 1, 1, 100000);
		CHECK(pr_globals[44] == 2);
		break;
	case LIMIT_STORE:
		check_run_error("STORE_F ", 5, 1, 1, 0);
		CHECK(pr_globals[42] == 2 && !pr_globals[44]);
		break;
	case LIMIT_BRANCH:
		check_run_error("IFNOT ", 5, 1, 1, 0);
		CHECK(pr_globals[42] == 1);
		break;
	case LIMIT_STEPS:
		/* The rejected RETURN neither transfers the result nor charges
		 * the pending instruction count to the function profile. */
		check_run_error("RETURN ", 5, 1, 1, 0);
		CHECK(pr_globals[42] == 2 && pr_globals[OFS_RETURN] == 0);
		break;
	}
	_exit(77);
}

static void chain_call(void)
{
	CHECK(pr_xstatement == 3 + (int)pr_globals[44] && !pr_argc);
	CHECK(pr_xfunction->profile == 99999 + (int)pr_globals[44]);
	pr_globals[44]++;
}

static void run_limit_case(void)
{
	reset_vm();
	fatal_hook = limit_fatal;
	pr_functions[1].parm_start = 60;
	pr_functions[1].locals = 1;
	switch (limit->kind) {
	case LIMIT_ENTRY:
		pr_trace = true;
		pr_xstatement = 11;
		pr_argc = 3;
		run_vm(limit->value);
		break;
	case LIMIT_CALL:
		put_int(40, limit->value);
		pr_globals[41] = 17;
		ins(1, OP_CALL1, 40, 41, 0);
		run_vm(1);
		break;
	case LIMIT_DEPTH:
		pr_globals[40] = limit->value;
		pr_globals[41] = 1;
		put_int(42, 1);
		ins(1, OP_SUB_F, 40, 41, 40);
		ins(2, OP_IFNOT, 40, 2, 0);
		ins(3, OP_CALL0, 42, 0, 0);
		ins(4, OP_RETURN, 40, 0, 0);
		run_vm(1);
		CHECK(pr_globals[40] == 0 && pr_xstatement == 4);
		CHECK(pr_functions[1].profile == 62 * 4 + 3);
		break;
	case LIMIT_LOCALS:
		/* Count the caller's live word against the callee's request. */
		pr_functions[2].first_statement = 3;
		pr_functions[2].parm_start = 61;
		pr_functions[2].locals = limit->value - 1;
		put_int(40, 2);
		pr_globals[41] = 17;
		pr_globals[2107] = 23; /* last word of the exactly-full frame */
		ins(1, OP_CALL0, 40, 0, 0);
		ins(2, OP_RETURN, OFS_RETURN, 0, 0);
		ins(3, OP_STORE_F, 41, 2107, 0);
		ins(4, OP_RETURN, 2107, 0, 0);
		run_vm(1);
		CHECK(pr_globals[OFS_RETURN] == 17 && pr_globals[2107] == 23);
		CHECK(pr_functions[1].profile == 2 && pr_functions[2].profile == 2);
		break;
	case LIMIT_CHAIN:
	case LIMIT_STORE:
	case LIMIT_BRANCH:
	case LIMIT_STEPS:
		/* Dispatch forms all three operand pointers even for a relative
		 * branch. Leave a valid word at globals[-1] in this child. */
		++pr_globals;
		--progs->numglobals;
		pr_globals[40] = 49999;
		pr_globals[41] = 1;
		ins(1, OP_SUB_F, 40, 41, 40);
		ins(2, OP_IF, 40, -1, 0);
		ins(3, OP_STORE_F, 41, 42, 0); /* instruction 99999 */
		if (limit->kind == LIMIT_CHAIN) {
			hook = chain_call;
			put_int(43, 7);
			for (int i = 3; i <= 5; i++) ins(i, OP_CALL0, 43, 0, 0);
		} else if (limit->kind == LIMIT_STORE) {
			ins(4, OP_ADD_F, 42, 41, 42);
			ins(5, OP_STORE_F, 42, 44, 0);
		} else if (limit->kind == LIMIT_BRANCH) {
			ins(4, OP_EQ_F, 42, 41, 42);
			ins(5, OP_IFNOT, 42, 1, 0);
		} else if (limit->value == 100001) {
			ins(4, OP_ADD_F, 42, 41, 42);
			ins(5, OP_RETURN, 42, 0, 0);
		} else {
			ins(4, OP_RETURN, 42, 0, 0);
		}
		run_vm(1);
		CHECK(pr_globals[OFS_RETURN] == 1 && pr_xstatement == 4);
		CHECK(pr_functions[1].profile == 100000);
		break;
	}
	CHECK(!limit->error && !diagnostic[0]);
	CHECK(!pr_xfunction && pr_depth == 0 && localstack_used == 0);
	_exit(0);
}

static void test_limits(void)
{
	static const struct limit_case cases[] = {
		{ LIMIT_ENTRY, -1, "NULL function oracle" },
		{ LIMIT_ENTRY, 0, "NULL function oracle" },
		{ LIMIT_ENTRY, 8, "NULL function oracle" },
		{ LIMIT_ENTRY, 7, "oracle is builtin #1, not a QuakeC function" },
		{ LIMIT_CALL, -1, "Bad function call number -1\n" },
		{ LIMIT_CALL, 0, "NULL function\n" },
		{ LIMIT_CALL, 8, "Bad function call number 8\n" },
		{ LIMIT_DEPTH, 63, NULL },
		{ LIMIT_DEPTH, 64, "stack overflow\n" },
		{ LIMIT_LOCALS, 2048, NULL },
		{ LIMIT_LOCALS, 2049, "locals stack overflow\n" },
		{ LIMIT_STEPS, 100000, NULL },
		{ LIMIT_CHAIN, 100001, "runaway loop error\n" },
		{ LIMIT_STORE, 100001, "runaway loop error\n" },
		{ LIMIT_BRANCH, 100001, "runaway loop error\n" },
		{ LIMIT_STEPS, 100001, "runaway loop error\n" }
	};
	size_t i;
	int status;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
		pid_t pid = fork();
		CHECK(pid >= 0);
		if (pid == 0) {
			limit = &cases[i];
			run_limit_case();
		}
		CHECK(waitpid(pid, &status, 0) == pid);
		CHECK(WIFEXITED(status) && WEXITSTATUS(status) == (cases[i].error ? 77 : 0));
	}
}
