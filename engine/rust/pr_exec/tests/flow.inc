/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <setjmp.h>

/* C forms all three operand pointers before decoding even a branch. Give it
 * backing storage on both sides, but expose only the image words to Rust. */
enum { FLOW_PAD = 65536, FLOW_WORDS = 64 };
static float flow_storage[FLOW_PAD + FLOW_WORDS + FLOW_PAD];
static jmp_buf flow_abort;

static void reset_flow(int v6)
{
	reset_vm();
	is_progs_v6 = v6;
	pr_globals = flow_storage + FLOW_PAD;
	progs->numglobals = FLOW_WORDS;
	memset(pr_globals, 0, FLOW_WORDS * sizeof(float));
}

static void flow_fatal(void)
{
	longjmp(flow_abort, 1);
}

static void compare_flow(int pc, int steps, int status, const char *error)
{
	int detail = 0;
	if (generating) {
		fatal_hook = flow_fatal;
		if (!setjmp(flow_abort)) {
			run_vm(1);
			CHECK(!error && !diagnostic[0] && !pr_xfunction);
			CHECK(pr_functions[1].profile == steps);
		} else {
			CHECK(error && strstr(diagnostic, error) && strstr(diagnostic, "Program error"));
			CHECK(pr_xfunction == &pr_functions[1] && !pr_functions[1].profile);
			if (status == 5) {
				const char *number = strstr(diagnostic, error) + strlen(error);
				CHECK(sscanf(number, "%d", &detail) == 1);
				CHECK(strchr(number, '\n'));
			}
		}
		fatal_hook = NULL;
		CHECK(!pr_depth && !localstack_used && pr_xstatement == pc);
	} else {
		struct outcome result = VM_RunFlow(pr_globals, progs->numglobals, pr_statements,
		                                   progs->numstatements, is_progs_v6);
		CHECK(result.pc == pc && result.steps == steps && result.status == status);
		if (status == 5) detail = result.detail;
	}
	printf("flow %d %d %d %d %016llx\n", pc, steps, status, detail,
	       digest(pr_globals, progs->numglobals * sizeof(float)));
}

static void flow_jump(int pc, int op, int offset)
{
	if (op == OP_GOTO) ins(pc, op, offset, 0, 0);
	else if (op == OP_CASERANGE) ins(pc, op, 40, 40, offset);
	else ins(pc, op, op == OP_IFNOT ? 41 : 40, offset, 0);
}

static void test_flow(void)
{
	static const int numeric[] = {
		OP_EQ_F, OP_NE_F, OP_LE, OP_GE, OP_LT, OP_GT, OP_NOT_F,
		OP_AND, OP_OR, OP_EQ_V, OP_NE_V, OP_NOT_V
	};
	static const float pairs[][2] = {
		{ -2, 3 }, { 3, -2 }, { 2, 2 }, { -0.0f, 0 }, { 0, -2 }, { 3, -0.0f }
	};
	static const int jumps[] = { OP_IF, OP_IFNOT, OP_GOTO, OP_SWITCH_F, OP_CASE, OP_CASERANGE };
	static const struct { float value; int pc; } cases[] = {
		{ -1, 9 }, { 0, 11 }, { 1, 11 }, { 2, 11 }, { 3, 9 }, { 4, 10 }
	};
	static const struct { int op, status; const char *error; } errors[] = {
		{ OP_SWITCH_V, 3, "OP_SWITCH_V not done yet!" },
		{ OP_SWITCH_S, 3, "OP_SWITCH_S not done yet!" },
		{ OP_SWITCH_E, 3, "OP_SWITCH_E not done yet!" },
		{ OP_SWITCH_FNC, 3, "OP_SWITCH_FNC not done yet!" },
		{ OP_CASE, 4, "fucked case!" },
		{ OP_CASERANGE, 4, "caserange fucked!" },
		{ 65535, 2, "Bad opcode 65535" }
	};
	int comparisons = 0, branches = 0, switches = 0, failures = 0;
	float wrong[FLOW_WORDS];

	/* Differ one vector lane at a time, then compare identical NaN bits. */
	for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]) + 3; i++) {
		reset_flow(0);
		if (i < sizeof(pairs) / sizeof(pairs[0])) {
			pr_globals[40] = pairs[i][0];
			pr_globals[43] = pairs[i][1];
		} else if (i == sizeof(pairs) / sizeof(pairs[0])) {
			put_int(40, 0x7fc12345);
			put_int(43, 0x7fc12345);
		} else {
			pr_globals[40 + i - sizeof(pairs) / sizeof(pairs[0])] = 1;
		}
		int pc = 1;
		for (size_t j = 0; j < sizeof(numeric) / sizeof(numeric[0]); j++) {
			pr_globals[50 + j] = -1;
			ins(pc++, numeric[j], 40, 43, 50 + j);
			comparisons++;
		}
		ins(pc, OP_RETURN, OFS_RETURN, 0, 0);
		compare_flow(pc, pc, 0, NULL);
	}

	for (int v6 = 0; v6 <= 1; v6++) {
		for (int op = OP_IF; op <= OP_IFNOT; op++) {
			for (int negative = 0; negative <= 1; negative++) {
				reset_flow(v6);
				pr_globals[40] = negative ? -0.0f : 0.0f;
				ins(1, op, 40, 2, 0);
				ins(2, OP_RETURN, OFS_RETURN, 0, 0);
				ins(3, OP_RETURN, OFS_RETURN, 0, 0);
				compare_flow((op == OP_IF) == negative ? 3 : 2, 2, 0, NULL);
				branches++;
				if (negative && !generating) {
					/* Reading +0 instead models float truth without changing any words. */
					memcpy(wrong, pr_globals, sizeof(wrong));
					ins(1, op, 41, 2, 0);
					struct outcome result = VM_RunFlow(wrong, FLOW_WORDS, pr_statements, 4, v6);
					CHECK(!result.status && result.pc == (op == OP_IF ? 2 : 3));
				}
			}
		}

		static dstatement_t wide[65539];
		/* Both interpretations land on real statements: 0xfffe is -2 in
		 * converted v6 and +65534 in v7. The v7 return trip must not truncate. */
		for (size_t i = 0; i < sizeof(jumps) / sizeof(jumps[0]); i++) {
			reset_flow(v6);
			pr_statements = wide;
			progs->numstatements = sizeof(wide) / sizeof(wide[0]);
			pr_globals[40] = 1;
			ins(1, OP_SWITCH_F, 40, 3, 0);
			ins(2, OP_RETURN, OFS_RETURN, 0, 0);
			ins(3, OP_RETURN, OFS_RETURN, 0, 0);
			flow_jump(4, jumps[i], 0xfffe);
			flow_jump(65538, jumps[i], -65535);
			compare_flow(v6 ? 2 : 3, v6 ? 3 : 4, 0, NULL);
			branches++;
			if (!generating) {
				memcpy(wrong, pr_globals, sizeof(wrong));
				struct outcome result = VM_RunFlow(wrong, FLOW_WORDS, wide, progs->numstatements, !v6);
				CHECK(!result.status && result.pc == (v6 ? 3 : 2));
			}
		}

		/* The same 0x8000 is a high global and, in the fused comparison
		 * branch, either the most negative v6 delta or a forward v7 jump. */
		reset_flow(v6);
		pr_statements = wide;
		progs->numstatements = sizeof(wide) / sizeof(wide[0]);
		progs->numglobals = 0x8001;
		pr_globals[40] = 1;
		ins(1, OP_GOTO, 0x7fff, 0, 0);
		ins(2, OP_RETURN, OFS_RETURN, 0, 0);
		ins(32768, OP_STORE_F, 40, 0x8000, 0);
		ins(32769, OP_EQ_F, 0x8000, 40, 41);
		ins(32770, OP_IF, 41, 0x8000, 0);
		ins(65538, OP_RETURN, OFS_RETURN, 0, 0);
		compare_flow(v6 ? 2 : 65538, 5, 0, NULL);
		branches++;
	}

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		reset_flow(0);
		pr_globals[40] = cases[i].value;
		pr_globals[41] = 12;
		pr_globals[42] = 4;
		pr_globals[43] = 2;
		ins(1, OP_SWITCH_F, 41, 2, 0);
		ins(2, OP_RETURN, OFS_RETURN, 0, 0);
		ins(3, OP_SWITCH_F, 40, 2, 0); /* replaces the first value */
		ins(4, OP_RETURN, OFS_RETURN, 0, 0);
		ins(5, OP_ADD_F, 40, 41, 40); /* does not change the captured value */
		ins(6, OP_CASE, 41, -4, 0);
		ins(7, OP_CASE, 42, 3, 0);
		ins(8, OP_CASERANGE, 44, 43, 3);
		for (int pc = 9; pc <= 11; pc++) ins(pc, OP_RETURN, OFS_RETURN, 0, 0);
		compare_flow(cases[i].pc, cases[i].pc == 10 ? 6 : 7, 0, NULL);
		switches++;
	}

	for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
		reset_flow(0);
		pr_globals[40] = 2;
		ins(1, OP_ADD_F, 40, 40, 41);
		ins(2, errors[i].op, 40, 41, 1);
		ins(3, OP_RETURN, OFS_RETURN, 0, 0);
		compare_flow(2, 2, errors[i].status, errors[i].error);
		failures++;
	}

	for (int extra = 0; extra <= 1; extra++) {
		reset_flow(0);
		pr_globals[40] = 49999;
		pr_globals[41] = 1;
		ins(1, OP_SUB_F, 40, 41, 40);
		ins(2, OP_IF, 40, -1, 0);
		ins(3, OP_ADD_F, 41, 42, 42);
		if (extra) ins(4, OP_ADD_F, 41, 42, 42);
		ins(4 + extra, OP_RETURN, OFS_RETURN, 0, 0);
		compare_flow(4 + extra, 100000 + extra, extra, extra ? "runaway loop error" : NULL);
		CHECK(pr_globals[42] == 1 + extra);
	}
	reset_vm();
	printf(TARGET ": %d comparisons/logicals, %d branch paths, %d switch paths, "
	       "%d dispatch errors and 100000/100001 steps passed; rejected wrong zero truth "
	       "and jump width\n", comparisons, branches, switches, failures);
}
