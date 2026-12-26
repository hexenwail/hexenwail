/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>

struct vm_edicts {
	float *words;
	size_t len, vars, frame, weaponframe, think, nextthink;
	int self_idx, time_idx, cycle_idx, active;
	double frame_time;
};

enum {
	VM_WORLD_WRITE = 20, VM_CLIENT_STATE, VM_CLIENT_CSTATE, VM_CLIENT_CWSTATE, VM_CLIENT_THINKTIME
};
enum { ENT_FUNCTION = 4, ENT_SELF = 28, ENT_TIME = 31, ENT_CYCLE = 32, ENT_FIELD = 33 };

static void reset_entities(void)
{
	reset_flow(0);
	pr_functions[ENT_FUNCTION] = pr_functions[1];
	sv.state = ss_active;
	sv_globals.self = (int *)(pr_globals + ENT_SELF);
	sv_globals.time = pr_globals + ENT_TIME;
	sv_globals.cycle_wrapped = pr_globals + ENT_CYCLE;
	put_int(ENT_SELF, pr_edict_size);
	put_int(ENT_FIELD, offsetof(entvars_t, velocity) / sizeof(float));
	*sv_globals.time = 12.25f;
	*sv_globals.cycle_wrapped = -1;
	entities[0].v.velocity[0] = 17;
	entities[1].v.velocity[0] = 10.875f;
	entities[1].v.velocity[1] = -7;
	entities[1].v.velocity[2] = 0.5f;
	entities[1].v.frame = 19;
	entities[1].v.weaponframe = 23;
	entities[1].v.nextthink = -1;
	entities[1].v.think = 6;
}

static struct vm_edicts edict_layout(float *image, size_t bytes)
{
	return (struct vm_edicts){
		.words = image, .len = bytes / sizeof(float),
		.vars = offsetof(edict_t, v) / sizeof(float),
		.frame = offsetof(edict_t, v.frame) / sizeof(float),
		.weaponframe = offsetof(edict_t, v.weaponframe) / sizeof(float),
		.think = offsetof(edict_t, v.think) / sizeof(float),
		.nextthink = offsetof(edict_t, v.nextthink) / sizeof(float),
		.self_idx = sv_globals.self ? (float *)sv_globals.self - pr_globals : -1,
		.time_idx = sv_globals.time ? sv_globals.time - pr_globals : -1,
		.cycle_idx = sv_globals.cycle_wrapped ? sv_globals.cycle_wrapped - pr_globals : -1,
		.active = sv.state == ss_active, .frame_time = HX_FRAME_TIME
	};
}

static void compare_entities(int pc, int status, const char *error)
{
	float words[FLOW_WORDS], image[2 * sizeof(edict_t) / sizeof(float)];
	_Static_assert(sizeof(image) == sizeof(entities), "whole edict words");
	struct vm_edicts ed = edict_layout(image, sizeof(image));
	ins(pc + (error != NULL), OP_RETURN, OFS_RETURN, 0, 0);
	memcpy(words, pr_globals, sizeof(words));
	memcpy(image, entities, sizeof(image));
	/* Run the full frame path; keep its stack, profiles and globals separate
	 * from the C invocation below. */
	dfunction_t functions[8];
	memcpy(functions, pr_functions, sizeof(functions));
	prstack_t stack[MAX_STACK_DEPTH];
	int locals[LOCALSTACK_SIZE];
	struct vm_invocation inv = {0};
	const struct vm_storage storage = { stack, locals, 0 };
	struct vm_image rust = {
		.words = words, .code = pr_statements, .functions = functions,
		.storage = &storage, .num_globals = FLOW_WORDS,
		.num_statements = progs->numstatements, .num_functions = progs->numfunctions,
		.quake = PF_QuakeProgs(), .edicts = &ed
	};
	struct outcome result = VM_Poll(&rust, &inv, ENT_FUNCTION);
	fatal_hook = flow_fatal;
	if (!setjmp(flow_abort)) {
		run_vm(ENT_FUNCTION);
		CHECK(!error && !diagnostic[0] && !pr_xfunction);
		CHECK(pr_functions[ENT_FUNCTION].profile == result.steps);
		CHECK(functions[ENT_FUNCTION].profile == result.steps && !rust.depth && !rust.used);
	} else {
		CHECK(error && strstr(diagnostic, error) && strstr(diagnostic, "Program error"));
		CHECK(pr_xfunction == &pr_functions[ENT_FUNCTION] && !pr_xfunction->profile);
	}
	fatal_hook = NULL;
	CHECK(!pr_depth && !localstack_used && pr_xstatement == pc);
	CHECK(result.pc == pc && result.steps == pc && result.status == status);
	CHECK(!memcmp(words, pr_globals, sizeof(words)));
	CHECK(!memcmp(image, entities, sizeof(image)));
}

static void test_entities(void)
{
	static const struct { int load, store; } transfers[] = {
		{ OP_LOAD_F, OP_STOREP_F }, { OP_LOAD_V, OP_STOREP_V },
		{ OP_LOAD_S, OP_STOREP_S }, { OP_LOAD_ENT, OP_STOREP_ENT },
		{ OP_LOAD_FLD, OP_STOREP_FLD }, { OP_LOAD_FNC, OP_STOREP_FNC }
	};
	static const int updates[] = {
		OP_MULSTOREP_F, OP_MULSTOREP_V, OP_DIVSTOREP_F, OP_ADDSTOREP_F, OP_ADDSTOREP_V,
		OP_SUBSTOREP_F, OP_SUBSTOREP_V, OP_BITSETP, OP_BITCLRP
	};
	static const int dest[] = { 48, 40, 41, 44 };
	static const int cycles[] = { OP_CSTATE, OP_CWSTATE };
	static const struct { float start, end, frame; } ranges[] = {
		{ 2.75f, 5.5f, 1 }, { 2, 5, 6 }, { 2, 5, 2 }, { 2, 5, 3.5f }, { 2, 5, 5 },
		{ 5, 2, 6 }, { 5, 2, 1 }, { 5, 2, 5 }, { 5, 2, 3.5f }, { 5, 2, 2 },
		{ 3, 3, 3 }, { -1.75f, -4.5f, -4 }, { -4.5f, -1.75f, -1 }
	};
	static const struct { int op, status; const char *error; } failures[] = {
		{ OP_ADDRESS, VM_WORLD_WRITE, "assignment to world entity" },
		{ OP_THINKTIME, VM_WORLD_WRITE, "assignment to world entity" },
		{ OP_STATE, VM_CLIENT_STATE, "OP_STATE in client progs" },
		{ OP_CSTATE, VM_CLIENT_CSTATE, "OP_CSTATE in client progs" },
		{ OP_CWSTATE, VM_CLIENT_CWSTATE, "OP_CWSTATE in client progs" },
		{ OP_THINKTIME, VM_CLIENT_THINKTIME, "OP_THINKTIME in client progs" }
	};
	int state = sv.state;
	for (size_t i = 0; i < sizeof(transfers) / sizeof(transfers[0]); i++) {
		reset_entities();
		put_int(40, 0x7fc12345);
		pr_globals[41] = -0.0f;
		put_int(42, 0x12345678);
		ins(1, transfers[i].load, ENT_SELF, ENT_FIELD, 48);
		ins(2, OP_ADDRESS, ENT_SELF, ENT_FIELD, 44);
		ins(3, transfers[i].store, 40, 44, 50);
		ins(4, transfers[i].load, ENT_SELF, ENT_FIELD, ENT_FIELD);
		compare_entities(5, 0, NULL);
	}
	/* Exercise result writes over the multiplier, the next input lane and
	 * the saved pointer. Bit updates must not write a result at all. */
	for (size_t i = 0; i < sizeof(updates) / sizeof(updates[0]); i++) {
		for (size_t j = 0; j < sizeof(dest) / sizeof(dest[0]); j++) {
			reset_entities();
			pr_globals[40] = -3.5f;
			pr_globals[41] = 7.25f;
			pr_globals[42] = 2;
			ins(1, OP_ADDRESS, ENT_SELF, ENT_FIELD, 44);
			ins(2, updates[i], 40, 44, dest[j]);
			compare_entities(3, 0, NULL);
		}
	}
	for (int q = 0; q <= 1; q++) {
		reset_entities();
		quake = q;
		/* Pre-rounding the delay to float would cancel the time exactly. */
		*sv_globals.time = PF_QuakeProgs() ? -0.1f : -0.05f;
		sv_globals.cycle_wrapped = NULL;
		pr_globals[40] = 5.75f;
		put_int(41, 3);
		ins(1, OP_STATE, 40, 41, 0);
		compare_entities(2, 0, NULL);
	}
	for (size_t i = 0; i < sizeof(cycles) / sizeof(cycles[0]); i++) {
		for (size_t j = 0; j < sizeof(ranges) / sizeof(ranges[0]); j++) {
			reset_entities();
			quake = true; /* only STATE gets Quake timing */
			*sv_globals.time = -0.05f;
			if (cycles[i] == OP_CSTATE) entities[1].v.frame = ranges[j].frame;
			else entities[1].v.weaponframe = ranges[j].frame;
			pr_globals[40] = ranges[j].start;
			pr_globals[41] = ranges[j].end;
			ins(1, cycles[i], 40, 41, 0);
			compare_entities(2, 0, NULL);
		}
		reset_entities();
		pr_globals[41] = 4;
		ins(1, cycles[i], ENT_CYCLE, 41, 0); /* clear before reading A */
		compare_entities(2, 0, NULL);
	}

	/* THINKTIME uses A, not self. Only ADDRESS and THINKTIME guard writes
	 * to the active world, not state scheduling or already formed pointers. */
	reset_entities();
	sv_globals.self = NULL;
	pr_globals[41] = -0.75f;
	ins(1, OP_THINKTIME, ENT_SELF, 41, 0);
	compare_entities(2, 0, NULL);
	reset_entities();
	sv.state = ss_loading;
	pr_globals[41] = 1.5f;
	ins(1, OP_ADDRESS, 0, ENT_FIELD, 44);
	ins(2, OP_STOREP_F, 41, 44, 0);
	ins(3, OP_THINKTIME, 0, 41, 0);
	compare_entities(4, 0, NULL);
	reset_entities();
	put_int(ENT_SELF, 0);
	put_int(44, offsetof(edict_t, v.velocity));
	pr_globals[40] = 2;
	put_int(41, 5);
	ins(1, OP_STOREP_F, 40, 44, 0);
	ins(2, OP_STATE, 40, 41, 0);
	compare_entities(3, 0, NULL);

	for (size_t i = 0; i < sizeof(failures) / sizeof(failures[0]); i++) {
		reset_entities();
		if (failures[i].status == VM_CLIENT_THINKTIME) sv_globals.time = NULL;
		else if (failures[i].status != VM_WORLD_WRITE) sv_globals.self = NULL;
		/* A world read must succeed before the error. With no time the
		 * client diagnostic takes precedence over the world-write guard. */
		ins(1, OP_LOAD_F, 0, ENT_FIELD, 48);
		ins(2, failures[i].op, 0, ENT_FIELD, 48);
		compare_entities(2, failures[i].status, failures[i].error);
	}
	sv.state = state;
	reset_vm();
	printf(TARGET ": edict transfers, pointer updates, scheduling, cycles and write errors passed\n");
}
