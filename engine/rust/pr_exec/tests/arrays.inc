/* SPDX-License-Identifier: GPL-2.0-or-later */
static void test_arrays(void)
{
	/* A is at 40. Try disjoint B, exact alias, then each partial overlap. */
	static const int dest[] = { 48, 40, 39, 38, 41, 42 };
	static const struct { int op, count; } stores[] = {
		{ OP_MULSTORE_F, 2 }, { OP_DIVSTORE_F, 2 },
		{ OP_ADDSTORE_F, 2 }, { OP_SUBSTORE_F, 2 },
		{ OP_MULSTORE_V, 4 }, { OP_ADDSTORE_V, 6 }, { OP_SUBSTORE_V, 6 }
	};
	static const float bits[][2] = {
		{ -3.75f, 10.5f }, { 3, 0x1p24f }, { 0x1p31f, 15 }, { 7, -0x1p32f }
	};
	static const struct { int op, base, last; float index; int dst, status; } fetch[] = {
		/* Last complete element, including when C overwrites the index. */
		{ OP_FETCH_GBL_F,   FLOW_WORDS - 2, 1, 1.75f, 41, 0 },
		{ OP_FETCH_GBL_S,   FLOW_WORDS - 2, 1, 1, 42, 0 },
		{ OP_FETCH_GBL_E,   FLOW_WORDS - 2, 1, 1, 42, 0 },
		{ OP_FETCH_GBL_FNC, FLOW_WORDS - 2, 1, 1, 42, 0 },
		{ OP_FETCH_GBL_V,   FLOW_WORDS - 6, 1, 1.75f, 41, 0 },
		/* Truncate to zero, then forward-copy across the source. */
		{ OP_FETCH_GBL_V, 50, 0, -0.75f, 51, 0 },
		/* Signed index and runtime maximum are independent of physical room. */
		{ OP_FETCH_GBL_F,   50, 1, -1.75f, 42, 5 },
		{ OP_FETCH_GBL_S,   50, -1, 0, 42, 5 },
		{ OP_FETCH_GBL_E,   50, 1, 2, 42, 5 },
		{ OP_FETCH_GBL_V,   50, 1, 2, 42, 5 },
		{ OP_FETCH_GBL_FNC, FLOW_WORDS - 2, INT32_MAX, 2, 42, 5 },
		{ OP_FETCH_GBL_V,   FLOW_WORDS - 2, INT32_MAX, 0, 42, 5 },
		{ OP_FETCH_GBL_V,   FLOW_WORDS - 5, INT32_MAX, 1, 42, 5 },
		/* Overflow in stride multiplication and host float-to-int conversion. */
		{ OP_FETCH_GBL_V, 50, INT32_MAX, 0x1p30f, 42, 5 },
		{ OP_FETCH_GBL_F, 50, INT32_MAX, 0x1p31f, 42, 5 }
	};
	int compounds = 0, bit_ops = 0, loads = 0, failures = 0;

	for (size_t i = 0; i < sizeof(stores) / sizeof(stores[0]); i++) {
		for (int j = 0; j < stores[i].count; j++) {
			reset_flow(0);
			for (int k = 38; k <= 50; k++) pr_globals[k] = k - 43.5f;
			ins(1, stores[i].op, 40, dest[j], OFS_RETURN);
			ins(2, OP_RETURN, OFS_RETURN, 0, 0);
			compare_flow(2, 2, 0, NULL);
			compounds++;
		}
	}
	for (size_t i = 0; i < sizeof(bits) / sizeof(bits[0]); i++) {
		reset_flow(0);
		pr_globals[40] = bits[i][0];
		pr_globals[41] = pr_globals[42] = pr_globals[43] = bits[i][1];
		ins(1, OP_BITSET, 40, 42, 0);
		ins(2, OP_BITCLR, 40, 43, 0);
		ins(3, OP_BITAND, 40, 41, 44);
		ins(4, OP_BITOR, 40, 41, 40);
		ins(5, OP_RETURN, OFS_RETURN, 0, 0);
		compare_flow(5, 5, 0, NULL);
		bit_ops += 4;
	}
	for (size_t i = 0; i < sizeof(fetch) / sizeof(fetch[0]); i++) {
		int base = fetch[i].base;
		reset_flow(0);
		put_int(40, fetch[i].last);
		pr_globals[41] = fetch[i].index;
		put_int(base - 1, INT32_MAX);
		for (int j = base; j < FLOW_WORDS; j++) put_int(j, 0x7fc00000 | j);
		pr_globals[FLOW_WORDS - 2] = -0.0f;
		ins(1, OP_STORE_F, 40, base - 1, 0); /* rewrite the maximum at runtime */
		ins(2, fetch[i].op, base, 41, fetch[i].dst);
		ins(3, OP_RETURN, OFS_RETURN, 0, 0);
		if (fetch[i].status) {
			char message[64];
			struct outcome result = compare_flow(2, 2, fetch[i].status, "array index out of bounds:");
			snprintf(message, sizeof(message), "array index out of bounds: %d\n", result.detail);
			CHECK(strstr(diagnostic, message));
			failures++;
		} else {
			compare_flow(3, 3, 0, NULL);
			loads++;
		}
	}
	printf(TARGET ": %d compound stores, %d bit operations, %d fetches, %d fetch errors passed\n",
	       compounds, bit_ops, loads, failures);
}
