/* SPDX-License-Identifier: GPL-2.0-or-later */

static void test_v6_call (qboolean quake_code)
{
	enum { callee = 32, source = 40, frame = 50, packed = 60 };
	static const float h2_slots[] = { 41, 42, 30, 40, 41, 42, 30, 31, 32 };
	static const float quake_slots[] = { 10, 11, 12, 20, 21, 22, 30, 31, 32 };
	static const float h2_args[] = { 41, 40, 41, 30, 31, 32 };
	static const float quake_args[] = { 10, 20, 21, 30, 31, 32 };
	int i;

	reset_vm ();
	is_progs_v6 = true;
	progs->version = PROG_VERSION_V6;
#ifndef H2W
	quake = quake_code;
#endif
	put_int (callee, 2);
	pr_functions[2] = (dfunction_t) {
		.first_statement = 10, .parm_start = frame, .locals = 6,
		.numparms = 3, .parm_size = { 1, 2, 3 }
	};
	memcpy (pr_globals + OFS_PARM0, quake_slots, sizeof(quake_slots));
	for (i = 0; i < 3; ++i)
		pr_globals[source + i] = 40 + i;

	/* H2 copies c to PARM1 before reading b, which straddles PARM1 and
	 * PARM2. Quake ignores both operands. Both pack only the declared
	 * widths into the callee, not the three-word parameter strides. */
	ins (1, OP_CALL3, callee, OFS_PARM1 + 1, source);
	ins (2, OP_STORE_V, OFS_RETURN, packed + 3, 0);
	ins (3, OP_DONE, packed, 0, 0);
	ins (10, OP_STORE_V, frame, packed, 0);
	ins (11, OP_RETURN, frame + 3, 0, 0);
	run_vm (1);

	CHECK (pr_argc == 3);
	CHECK (!memcmp (pr_globals + OFS_PARM0, quake_code ? quake_slots : h2_slots, sizeof(h2_slots)));
	CHECK (!memcmp (pr_globals + packed, quake_code ? quake_args : h2_args, sizeof(h2_args)));
	static struct snapshot expected[2];
	compare_fixture(&expected[quake_code]);
}

/* Ordered snapshots at builtin entry, nested builtin entry and resumption.
 * Use function indices, never addresses, so another executor can replay them. */
typedef int reentry_event_t[6];
static reentry_event_t reentry_events[3];
static size_t reentry_count;

static void record_reentry (void)
{
	CHECK (reentry_count < 3);
	CHECK (pr_xfunction && pr_depth > 0);
	reentry_event_t *event = &reentry_events[reentry_count++];
	(*event)[0] = pr_xfunction - pr_functions;
	(*event)[1] = pr_xstatement;
	(*event)[2] = pr_argc;
	(*event)[3] = pr_depth;
	(*event)[4] = localstack_used;
	(*event)[5] = pr_stack[pr_depth - 1].s;
}

static void reentry_hook (void)
{
	record_reentry ();
	if (pr_xfunction == &pr_functions[2])
	{
		run_vm (3);
		record_reentry ();
	}
}

static qboolean reentry_matches (void)
{
	/* A nested host invocation restores the function and frame, but its
	 * last statement and argc remain visible to the suspended builtin. */
	static const reentry_event_t expected[] = {
		/* fn, pc, argc, depth, saved words, caller pc */
		{ 2, 11, 2, 2, 6,  3 },
		{ 3, 21, 0, 3, 9, 11 },
		{ 2, 22, 0, 2, 6,  3 }
	};
	return reentry_count == 3 && !memcmp (reentry_events, expected, sizeof(expected));
}

static void test_reentry (void)
{
	enum { callee = 32, builtin = 33, outer = 40, middle = 43, inner = 46, frame = 50 };
	static const float inputs[] = { 1, 2, 3, 10, 20, 30, 100, 200, 300 };
	static const float result[] = { 111, 222, 333 };
	static const float original[] = { -1, -2, -3 };
	reentry_event_t tmp;

	test_v6_call (false);
#ifndef H2W
	/* HexenWorld's PF_QuakeProgs is unconditionally false. */
	test_v6_call (true);
#endif
	reset_vm ();
	reentry_count = 0;
	hook = reentry_hook;
	put_int (callee, 2);
	put_int (builtin, 7);
	memcpy (pr_globals + outer, inputs, sizeof(inputs));
	memcpy (pr_globals + frame, original, sizeof(original));

	/* All three frames reuse the same words. Each return must read them
	 * before restoring the previous occupant. */
	pr_functions[1].parm_start = frame;
	pr_functions[1].locals = 3;
	pr_functions[2] = (dfunction_t) {
		.first_statement = 10, .parm_start = frame, .locals = 3,
		.numparms = 1, .parm_size = { 3 }
	};
	pr_functions[3] = pr_functions[2];
	pr_functions[3].first_statement = 20;

	/* A QC call shares its invocation's switch: function 2 replaces 1
	 * with 10. A builtin's nested invocation has its own switch (100). */
	ins (1, OP_STORE_V, outer, frame, 0);
	ins (2, OP_SWITCH_F, frame, 1, 0);
	ins (3, OP_CALL1, callee, middle, 0);
	ins (4, OP_CASE, middle, 2, 0);
	ins (5, OP_RETURN, frame, 0, 0);
	ins (6, OP_ADD_V, frame, OFS_RETURN, frame);
	ins (7, OP_DONE, frame, 0, 0);

	ins (10, OP_SWITCH_F, frame, 1, 0);
	ins (11, OP_CALL2, builtin, inner, outer);
	ins (12, OP_CASE, frame, 2, 0);
	ins (13, OP_RETURN, frame, 0, 0);
	ins (14, OP_ADD_V, frame, OFS_RETURN, frame);
	ins (15, OP_RETURN, frame, 0, 0);

	ins (20, OP_SWITCH_F, frame, 1, 0);
	ins (21, OP_CALL0, builtin, 0, 0);
	ins (22, OP_RETURN, frame, 0, 0);
	run_vm (1);

	CHECK (pr_depth == 0 && localstack_used == 0 && !pr_xfunction);
	CHECK (pr_xstatement == 7 && pr_argc == 0);
	CHECK (pr_functions[1].profile == 6);
	CHECK (pr_functions[2].profile == 5);
	CHECK (pr_functions[3].profile == 3);
	CHECK (!memcmp (pr_globals + frame, original, sizeof(original)));
	CHECK (!memcmp (pr_globals + OFS_RETURN, result, sizeof(result)));
	CHECK (reentry_matches ());

	/* Same events and final state, wrong order. */
	memcpy (tmp, reentry_events[1], sizeof(tmp));
	memcpy (reentry_events[1], reentry_events[2], sizeof(tmp));
	memcpy (reentry_events[2], tmp, sizeof(tmp));
	CHECK (!reentry_matches ());
}
