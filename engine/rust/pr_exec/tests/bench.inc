/* SPDX-License-Identifier: GPL-2.0-or-later */
static int callbacks;
static void count_call(void) { callbacks++; }
#include "fabs.inc"
static void count_leaf(float *words) { (void)words; count_call(); }
static void fabs_leaf(float *words) { words[OFS_RETURN] = fabs(words[OFS_PARM0]); }
static const builtin_t math_table[] = { NULL, PF_fabs, builtin };
static const vm_leaf math_leaves[] = { NULL, fabs_leaf, NULL };

/* Change the table while suspended: the old leaf must not run on resume. */
static void rebind(void)
{
	CHECK(pr_xstatement == 2 && pr_globals[OFS_RETURN] == 3.5f);
	pr_builtins = table;
	pr_numbuiltins = 2;
	hook = count_call;
}

static void test_leaf_resume(void)
{
	leaf_table = math_table;
	leaves = math_leaves;
	for (int lane = 0; lane < 2; lane++) {
		reset_vm();
		pr_builtins = math_table;
		pr_numbuiltins = 3;
		hook = rebind;
		callbacks = 0;
		pr_functions[6].first_statement = -2;
		put_int(40, 7);
		put_int(41, 6);
		pr_globals[43] = -3.5f;
		ins(1, OP_CALL1, 40, 43, 0);
		ins(2, OP_CALL0, 41, 0, 0);
		ins(3, OP_CALL0, 40, 0, 0);
		ins(4, OP_RETURN, OFS_RETURN, 0, 0);
		executor = lane ? run_rust : PR_ExecuteProgram;
		run_vm(1);
		CHECK(callbacks == 1 && pr_functions[1].profile == 4);
		CHECK(pr_globals[OFS_RETURN] == 3.5f && !pr_depth);
	}
	executor = PR_ExecuteProgram;
	leaf_table = NULL;
	leaves = NULL;
}

static void record_time(double *ordered, int j, double elapsed)
{
	while (j && ordered[j - 1] > elapsed) {
		ordered[j] = ordered[j - 1];
		j--;
	}
	ordered[j] = elapsed;
}

#ifdef VM_GAMEBENCH
#include "round.inc"
static void round_leaf(float *words)
{
	float f = words[OFS_PARM0];
	double bias = PR_RoundBias();
	words[OFS_RETURN] = f > 0 ? (int)(f + bias) : (int)(f - bias);
}

static void game_benchmark(void)
{
	enum { runs = 200000, samples = 5 };
	static const builtin_t native[] = { [36] = PF_rint, [43] = PF_fabs };
	static const vm_leaf audited[] = { [36] = round_leaf, [43] = fabs_leaf };
	reset_vm();
#include "game.inc"
	pr_builtins = leaf_table = native;
	pr_numbuiltins = sizeof(native) / sizeof(native[0]);
	int expected = 0;
	for (int mode = 0; mode < 2; mode++) {
		double times[2][samples];
		leaves = mode ? audited : NULL;
		for (int s = 0; s < samples; s++) {
			for (int lane = 0; lane < 2; lane++) {
				int rust = (s + lane) % 2;
				executor = rust ? run_rust : PR_ExecuteProgram;
				functions[entry].profile = 0;
				float sum = 0;
				clock_t begin = clock();
				for (int i = 0; i < runs; i++) {
					words[OFS_PARM0] = 2;
					words[OFS_PARM1] = -(1 + i % 3);
					run_vm(entry);
					sum += words[OFS_RETURN];
				}
				record_time(times[rust], s, (double)(clock() - begin) / CLOCKS_PER_SEC);
				/* fexp squares the running product: 1/2, 1/4, 1/16. */
				CHECK(sum == (runs / 3) * 0.8125f + 0.75f);
				if (!expected) expected = functions[entry].profile;
				CHECK(expected == functions[entry].profile && !pr_depth && !localstack_used);
			}
		}
		double c = times[0][samples / 2], rust = times[1][samples / 2];
		printf(TARGET " fexp-%s: C %.3f ms, Rust %.3f ms (%.1f%%)\n",
		       mode ? "leaf" : "yield", 1000 * c, 1000 * rust, 100 * c / rust);
	}
}
#endif

/* Median CPU time; no clock-based pass/fail in CI. Each invocation executes
 * 100 payload statements and a return. Exclude setup and result checks. */
static void measure(const char *name, int op, const vm_leaf *bindings)
{
	enum { runs = 20000, width = 100, samples = 5 };
	double times[2][samples];
	const int lanes = 2;
	reset_vm();
	put_int(40, 7);
	pr_globals[41] = 1;
	if (op == OP_CALL1) {
		pr_builtins = math_table;
		pr_numbuiltins = 3;
	}
	leaf_table = pr_builtins;
	leaves = bindings;
	hook = count_call;
	pr_globals[43] = -3.5f;
	for (int i = 1; i <= width; i++) {
		if (op == OP_CALL0) ins(i, op, 40, 0, 0);
		else if (op == OP_CALL1) ins(i, op, 40, 43, 0);
		else if (op == OP_IF) ins(i, op, 41, 1, 0);
		else ins(i, op, 42, 41, 42);
	}
	ins(width + 1, OP_RETURN, op == OP_CALL1 ? OFS_RETURN : 42, 0, 0);
	for (int sample = 0; sample < samples; sample++) {
		for (int lane = 0; lane < lanes; lane++) {
			const int rust = (lane + sample) % lanes;
			double *ordered = times[rust];
			callbacks = 0;
			pr_globals[42] = 0;
			pr_globals[OFS_RETURN] = 0;
			pr_functions[1].profile = 0;
			executor = rust ? run_rust : PR_ExecuteProgram;
			clock_t start = clock();
			for (int i = 0; i < runs; i++) run_vm(1);
			double elapsed = (double)(clock() - start) / CLOCKS_PER_SEC;
			CHECK(elapsed > 0 && pr_functions[1].profile == runs * (width + 1));
			if (op == OP_CALL0) CHECK(callbacks == runs * width);
			if (op == OP_CALL1) CHECK(pr_globals[OFS_RETURN] == 3.5f && pr_argc == 1);
			if (op == OP_ADD_F) CHECK(pr_globals[42] == runs * width);
			record_time(ordered, sample, elapsed);
		}
	}
	double c = times[0][samples / 2];
	printf(TARGET " %s: C %.2f M payload ops/s", name, runs * width / 1e6 / c);
	double rust = times[1][samples / 2];
	printf(", Rust %.2f M/s (%.1f%%)", runs * width / 1e6 / rust, 100 * c / rust);
	putchar('\n');
	leaves = NULL;
	leaf_table = NULL;
}
static void benchmark(void)
{
	static const vm_leaf count_leaves[] = { NULL, count_leaf };
	measure("arithmetic", OP_ADD_F, NULL);
	measure("branch", OP_IF, NULL);
	measure("builtin-yield", OP_CALL0, NULL);
	measure("builtin-leaf", OP_CALL0, count_leaves);
	measure("PF_fabs", OP_CALL1, math_leaves);
#ifdef VM_GAMEBENCH
	game_benchmark();
#endif
}
