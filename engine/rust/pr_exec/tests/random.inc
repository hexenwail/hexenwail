/* SPDX-License-Identifier: GPL-2.0-or-later */
int VM_RandMax(void) { return RAND_MAX; }

static void test_random(void)
{
	enum { left = OFS_PARM0, right = OFS_PARM1 };
	static const struct { int op, a, b; } cases[] = {
		{ OP_RAND0, 0, 0 }, { OP_RANDV0, 0, 0 },
		{ OP_RAND1, left, 0 }, { OP_RAND1, OFS_RETURN, 0 },
		{ OP_RAND2, left, right }, { OP_RAND2, right, left },
		{ OP_RAND2, left, left },
		{ OP_RANDV1, left, 0 }, { OP_RANDV2, left, right },
		/* The second and third lanes must read the preceding result. */
		{ OP_RANDV1, OFS_RETURN - 1, 0 },
		{ OP_RANDV2, OFS_RETURN - 1, right },
		{ OP_RANDV2, left, OFS_RETURN - 1 }
	};
	static const unsigned seeds[] = { 7, 1729, 0x12345678 };
	/* Nonzero alias source, three return words, mixed-order bounds with
	 * inexact differences and an equal lane, then a decoy destination. */
	static const float initial[] = {
		6.25f, -0.0f, 31, -42, -3.125f, 17.25f, 5, 0.1f, -0.3f, 5, 11, 12, 13
	};
	float rust[sizeof(initial) / sizeof(float)];

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		for (size_t j = 0; j < sizeof(seeds) / sizeof(seeds[0]); j++) {
			reset_vm();
			memcpy(pr_globals, initial, sizeof(initial));
			memcpy(rust, initial, sizeof(initial));
			ins(1, cases[i].op, cases[i].a, cases[i].b, OFS_PARM2);
			ins(2, OP_RETURN, OFS_RETURN, 0, 0);
			srand(seeds[j]);
			run_vm(1);
			int next = rand();
			srand(seeds[j]);
			struct outcome result = VM_RunFlow(rust, sizeof(rust) / sizeof(float),
			                                   pr_statements, 3, is_progs_v6);
			CHECK(result.status == 0 && result.pc == pr_xstatement);
			CHECK(result.steps == pr_functions[1].profile);
			if (rand() != next || memcmp(pr_globals, rust, sizeof(rust))) {
				fprintf(stderr, TARGET " %s %d %d seed %u: RNG stream or words differ\n",
				        pr_opnames[cases[i].op], cases[i].a, cases[i].b, seeds[j]);
				exit(1);
			}
		}
	}
}
