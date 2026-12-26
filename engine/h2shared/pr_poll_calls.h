/* SPDX-License-Identifier: GPL-2.0-or-later
 * A consecutive native call with arguments already in place needs only
 * target resolution. A zero from Rust asks for the complete poll, including
 * diagnostics. Do not keep an image pointer across a builtin. */
extern int VM_PollBuiltin (int, const dfunction_t *, int, int);

static FUNC_NOINLINE void poll_calls (struct vm_invocation *inv)
{
	int pc = inv->pc, steps = inv->steps;
	while (steps < 100000 && (unsigned)pc < (unsigned)progs->numstatements)
	{
		const dstatement_t *st = &pr_statements[pc];
		unsigned argc = st->op - OP_CALL0;
		int id;
		if (argc > 8 || (argc && !PF_QuakeProgs()) || pr_trace)
			break;
#ifdef PR_EXEC_LIVE
		/* Only VM_BUILTIN enters this loop, never a pending hook/trace.
		 * A callback may enable a hook for the very next call. */
		if (PR_HasCallHooks ())
			break;
#else
		if (leaves)
			break;
#endif
		id = VM_PollBuiltin (G_INT(st->a), pr_functions, progs->numfunctions, pr_numbuiltins);
		if (!id)
			break;
#ifdef VM_COVERAGE
		VM_Observed (st->op);
#endif
		pr_xstatement = pc++;
		pr_argc = argc;
		pr_xfunction->profile = (int)((unsigned)pr_xfunction->profile + 1);
		steps++;
		pr_builtins[id] ();
	}
	inv->pc = pc;
	inv->steps = steps;
}
