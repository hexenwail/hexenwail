/* SPDX-License-Identifier: GPL-2.0-or-later */
static int callbacks;
static void count_call(void) { callbacks++; }

/* Median CPU time; no clock-based pass/fail in CI. Each invocation executes
 * 100 payload statements and a return. Exclude setup and result checks. */
static void measure(const char *name, int op)
{
	enum { runs = 20000, width = 100, samples = 5 };
	double times[samples];
	reset_vm();
	put_int(40, 7);
	pr_globals[41] = 1;
	hook = count_call;
	for (int i = 1; i <= width; i++) {
		if (op == OP_CALL0) ins(i, op, 40, 0, 0);
		else if (op == OP_IF) ins(i, op, 41, 1, 0);
		else ins(i, op, 42, 41, 42);
	}
	ins(width + 1, OP_RETURN, 42, 0, 0);
	for (int sample = 0; sample < samples; sample++) {
		callbacks = 0;
		pr_globals[42] = 0;
		pr_functions[1].profile = 0;
		clock_t start = clock();
		for (int i = 0; i < runs; i++) run_vm(1);
		double elapsed = (double)(clock() - start) / CLOCKS_PER_SEC;
		CHECK(elapsed > 0 && pr_functions[1].profile == runs * (width + 1));
		if (op == OP_CALL0) CHECK(callbacks == runs * width);
		if (op == OP_ADD_F) CHECK(pr_globals[42] == runs * width);
		int j = sample;
		while (j && times[j - 1] > elapsed) {
			times[j] = times[j - 1];
			j--;
		}
		times[j] = elapsed;
	}
	printf(TARGET " %s: %.2f M payload ops/s\n", name, runs * width / 1e6 / times[samples / 2]);
}
static void benchmark(void)
{
	measure("arithmetic", OP_ADD_F);
	measure("branch", OP_IF);
	measure("builtin", OP_CALL0);
}
