/* SPDX-License-Identifier: GPL-2.0-or-later */

static void reset_ops(void)
{
	reset_vm();
	for (int i = 0; i < progs->numglobals; i++) pr_globals[i] = i + 1;
}

static int same_words(const float *rust)
{
	return !memcmp(pr_globals, rust, sizeof(server_image.words));
}

static void compare_ops(float *rust, int len)
{
	memcpy(rust, pr_globals, sizeof(server_image.words));
	/* No parameters or locals. Returning the return slots to themselves
	 * leaves every payload word observable, including the result slots. */
	ins(len + 1, OP_RETURN, OFS_RETURN, 0, 0);
	run_vm(1);
	CHECK(pr_functions[1].profile == len + 1);
	const dstatement_t *code = pr_statements + 1;
	struct outcome result = VM_RunFlow(rust, progs->numglobals, pr_statements, len + 2, 0);
	CHECK(!result.status && result.pc == len + 1 && result.steps == len + 1);
	if (!same_words(rust)) {
		for (int i = 0; i < len; i++)
			fprintf(stderr, TARGET " %s %d %d %d\n", pr_opnames[code[i].op],
			        code[i].a, code[i].b, code[i].c);
		for (int i = 0; i < progs->numglobals; i++) {
			uint32_t c_word, rust_word;
			memcpy(&c_word, pr_globals + i, sizeof(c_word));
			memcpy(&rust_word, rust + i, sizeof(rust_word));
			if (c_word != rust_word) {
				fprintf(stderr, TARGET " global %d: C %08x, Rust %08x\n", i, c_word, rust_word);
				break;
			}
		}
		exit(1);
	}
}

static void test_ops(void)
{
	enum { left = 40, right = 50 };
	/* Word widths determine which destinations overlap each input. */
	static const struct { int op, a, b, c; } arithmetic[] = {
		{ OP_ADD_F, 1, 1, 1 }, { OP_SUB_F, 1, 1, 1 },
		{ OP_MUL_F, 1, 1, 1 }, { OP_DIV_F, 1, 1, 1 },
		{ OP_ADD_V, 3, 3, 3 }, { OP_SUB_V, 3, 3, 3 },
		{ OP_MUL_V, 3, 3, 1 }, { OP_MUL_FV, 1, 3, 3 }, { OP_MUL_VF, 3, 1, 3 }
	};
	static const int stores[] = {
		OP_STORE_F, OP_STORE_S, OP_STORE_ENT, OP_STORE_FLD, OP_STORE_FNC, OP_STORE_V
	};
	static const uint32_t payload[] = { 0x7fc12345, 0x80000000, 0xffc54321 };
	float rust[sizeof(server_image.words) / sizeof(float)];
	int math_cases = 0, store_cases = 0;

	for (size_t i = 0; i < sizeof(arithmetic) / sizeof(arithmetic[0]); i++) {
		int dest[11] = { OFS_RETURN }; /* disjoint, then up to five offsets per input */
		int n = 1;
		for (int d = 1 - arithmetic[i].c; d < arithmetic[i].a; d++) dest[n++] = left + d;
		for (int d = 1 - arithmetic[i].c; d < arithmetic[i].b; d++) dest[n++] = right + d;
		for (int j = 0; j < n; j++) {
			reset_ops();
			pr_globals[left] = -3.5f;
			pr_globals[left + 1] = 7;
			pr_globals[left + 2] = 0.25f;
			pr_globals[right] = 3;
			pr_globals[right + 1] = -2;
			pr_globals[right + 2] = 5;
			ins(1, arithmetic[i].op, left, right, dest[j]);
			compare_ops(rust, 1);
			math_cases++;
		}
	}

	/* Left-associated dot is 1, not 0. Consume it before leaving the payload. */
	reset_ops();
	pr_globals[left] = 0x1p25f;
	pr_globals[left + 1] = -0x1p25f;
	pr_globals[left + 2] = 1;
	pr_globals[right] = pr_globals[right + 1] = pr_globals[right + 2] = 1;
	pr_globals[right + 3] = -0.0f;
	ins(1, OP_MUL_V, left, right, OFS_RETURN);
	ins(2, OP_ADD_F, OFS_RETURN, right, OFS_RETURN + 1);
	ins(3, OP_MUL_F, OFS_RETURN + 1, right + 3, OFS_RETURN + 2);
	compare_ops(rust, 3);
	math_cases++;
	rust[OFS_RETURN + 2] = 0.0f; /* Wrong sign only: numeric equality would miss this. */
	CHECK(!same_words(rust));

	for (size_t i = 0; i < sizeof(stores) / sizeof(stores[0]); i++) {
		const int dest[] = { OFS_RETURN, left, left - 1, left + 1, left - 2, left + 2 };
		int n = stores[i] == OP_STORE_V ? 6 : 2;
		for (int j = 0; j < n; j++) {
			reset_ops();
			memcpy(pr_globals + left, payload, sizeof(payload));
			ins(1, stores[i], left, dest[j], 0);
			compare_ops(rust, 1);
			store_cases++;
			if (dest[j] == left + 1) {
				/* A snapshot copy would not reread the preceding lane's write. */
				memcpy(rust + dest[j], payload, sizeof(payload));
				CHECK(!same_words(rust));
			}
		}
	}

	static const int string_ops[] = { OP_EQ_S, OP_NE_S, OP_NOT_S };
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 4; j++) {
			reset_ops();
			put_int(left, j == 0 ? 0 : j == 1 ? 15 : 1);
			put_int(right, j == 3 ? 1 : 11);
			ins(1, string_ops[i], left, right, OFS_RETURN);
			compare_ops(rust, 1);
		}
	}
	static const int handles[] = {
		OP_EQ_E, OP_NE_E, OP_NOT_ENT, OP_EQ_FNC, OP_NE_FNC, OP_NOT_FNC
	};
	for (int i = 0; i < 6; i++) {
		for (int j = 0; j < 4; j++) {
			reset_ops();
			int value = i < 3 ? pr_edict_size : 2;
			put_int(left, j & 1 ? value : 0);
			put_int(right, j & 2 ? value : 0);
			ins(1, handles[i], left, right, OFS_RETURN);
			compare_ops(rust, 1);
		}
	}
	ins(1, 65535, 0, 0, 0);
	CHECK(VM_RunFlow(rust, progs->numglobals, pr_statements, 2, 0).status == 2);
	printf(TARGET ": %d arithmetic, %d store, 12 string and 24 handle cases passed; rejected wrong zero sign, "
	       "snapshot copy and unsupported opcode\n", math_cases, store_cases);
}
