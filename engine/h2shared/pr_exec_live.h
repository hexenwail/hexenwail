/* SPDX-License-Identifier: GPL-2.0-or-later
 * Private C side of rust/src/pr_exec/{frames,entities}.rs. */
#ifndef PR_EXEC_LIVE_H
#define PR_EXEC_LIVE_H

struct vm_host {
	struct {
		struct prstack_s *stack;
		int *locals;
		int tail_slack;
	} storage;
	int *depth, *used;
};

struct vm_invocation {
	int pc, steps;
	float value;
	int switching, base;
	int phase, target, charge;
};

struct vm_edicts {
	float *words;
	size_t len, vars, frame, weaponframe, think, nextthink;
	int self_idx, time_idx, cycle_idx, active;
	double frame_time;
	float *cycle_external;
};

struct vm_action { int status, detail; };
enum {
	VM_DONE, VM_RUNAWAY, VM_BAD_OPCODE, VM_BAD_SWITCH, VM_BAD_CASE, VM_BAD_INDEX,
	VM_BUILTIN = 6,
	/* The C entry point rejects invalid and builtin entries before polling. */
	VM_BAD_CALL = 9, VM_BAD_BUILTIN, VM_STACK_FULL, VM_LOCALS_FULL,
	VM_TRACE = 13, VM_CALL_HOOK,
	VM_WORLD_WRITE = 20, VM_CLIENT_STATE, VM_CLIENT_CSTATE, VM_CLIENT_CWSTATE,
	VM_CLIENT_THINKTIME, VM_BAD_EDICT, VM_BAD_STRING
};

typedef void (*vm_leaf)(float *);
const vm_leaf *VM_MathLeaves (void);
struct vm_action VM_PollNative (const struct vm_host *, struct vm_invocation *,
		func_t entry, const dprograms_t *, int quake_first, const vm_leaf *,
		struct vm_edicts *, int hooks);

/* These lookups must not reenter the interpreter or raise a host error. */
int VM_RandMax (void);
const char *VM_TryString (int num);
#ifndef H2W
int VM_QuakeFirst (void);
#endif

#endif
