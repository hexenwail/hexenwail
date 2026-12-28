/* pr_exec.c -- PROGS execution
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */


// HEADER FILES ------------------------------------------------------------

#include "quakedef.h"
#include "pr_server.h"
#include "q_ctype.h"
#ifdef PR_EXEC_LIVE
#include "pr_exec_live.h"
#endif

// MACROS ------------------------------------------------------------------

#define MAX_STACK_DEPTH	64	/* was 32 */
#define LOCALSTACK_SIZE	2048

// TYPES -------------------------------------------------------------------

typedef struct prstack_s
{
	int		s;
	dfunction_t	*f;
} prstack_t;

#ifndef PR_EXEC_LIVE
/* switch types */
enum {
	SWITCH_F,
	SWITCH_V,
	SWITCH_S,
	SWITCH_E,
	SWITCH_FNC
};
#endif

// EXTERNAL FUNCTION PROTOTYPES --------------------------------------------

const char *PR_GlobalString(int ofs);
const char *PR_GlobalStringNoContents(int ofs);

// PUBLIC FUNCTION PROTOTYPES ----------------------------------------------

// PRIVATE FUNCTION PROTOTYPES ---------------------------------------------

#ifndef PR_EXEC_LIVE
static int EnterFunction(dfunction_t *f);
static int LeaveFunction(void);
#endif
static void PrintStatement(dstatement_t *s);
static void PrintCallHistory(void);

// EXTERNAL DATA DECLARATIONS ----------------------------------------------

// PUBLIC DATA DEFINITIONS -------------------------------------------------

qboolean	pr_trace;
dfunction_t	*pr_xfunction;
int		pr_xstatement;
int		pr_argc;

// PRIVATE DATA DEFINITIONS ------------------------------------------------

static prstack_t pr_stack[MAX_STACK_DEPTH];
static int pr_depth;
static int localstack[LOCALSTACK_SIZE];
static int localstack_used;

static const char *pr_opnames[] =
{
	"DONE",
	"MUL_F", "MUL_V",  "MUL_FV", "MUL_VF",
	"DIV",
	"ADD_F", "ADD_V",
	"SUB_F", "SUB_V",
	"EQ_F", "EQ_V", "EQ_S", "EQ_E", "EQ_FNC",
	"NE_F", "NE_V", "NE_S", "NE_E", "NE_FNC",
	"LE", "GE", "LT", "GT",
	"INDIRECT", "INDIRECT", "INDIRECT",
	"INDIRECT", "INDIRECT", "INDIRECT",
	"ADDRESS",
	"STORE_F", "STORE_V", "STORE_S",
	"STORE_ENT", "STORE_FLD", "STORE_FNC",
	"STOREP_F", "STOREP_V", "STOREP_S",
	"STOREP_ENT", "STOREP_FLD", "STOREP_FNC",
	"RETURN",
	"NOT_F", "NOT_V", "NOT_S", "NOT_ENT", "NOT_FNC",
	"IF", "IFNOT",
	"CALL0", "CALL1", "CALL2", "CALL3", "CALL4",
	"CALL5", "CALL6", "CALL7", "CALL8",
	"STATE",
	"GOTO",
	"AND", "OR",
	"BITAND", "BITOR",
	"OP_MULSTORE_F", "OP_MULSTORE_V", "OP_MULSTOREP_F", "OP_MULSTOREP_V",
	"OP_DIVSTORE_F", "OP_DIVSTOREP_F",
	"OP_ADDSTORE_F", "OP_ADDSTORE_V", "OP_ADDSTOREP_F", "OP_ADDSTOREP_V",
	"OP_SUBSTORE_F", "OP_SUBSTORE_V", "OP_SUBSTOREP_F", "OP_SUBSTOREP_V",
	"OP_FETCH_GBL_F",
	"OP_FETCH_GBL_V",
	"OP_FETCH_GBL_S",
	"OP_FETCH_GBL_E",
	"OP_FETCH_GBL_FNC",
	"OP_CSTATE", "OP_CWSTATE",

	"OP_THINKTIME",

	"OP_BITSET", "OP_BITSETP", "OP_BITCLR",	"OP_BITCLRP",

	"OP_RAND0", "OP_RAND1",	"OP_RAND2",	"OP_RANDV0", "OP_RANDV1", "OP_RANDV2",

	"OP_SWITCH_F", "OP_SWITCH_V", "OP_SWITCH_S", "OP_SWITCH_E", "OP_SWITCH_FNC",

	"OP_CASE",
	"OP_CASERANGE"

};

// CODE --------------------------------------------------------------------

#ifndef SERVERONLY
/* A failed client image can interrupt server QC. Both invocations are
 * abandoned by host_abort, not returned from. Never walk their mixed stack:
 * PR_RunError may already have dropped the depth, but not the saved words. */
void PR_AbortExecution (void)
{
	pr_depth = localstack_used = 0;
	pr_xfunction = NULL;
	pr_xstatement = pr_argc = 0;
	pr_trace = false;
}
#endif

//==========================================================================
//
// PR_ExecuteProgram
//
//==========================================================================

#ifdef PR_EXEC_LIVE
COMPILE_TIME_ASSERT(vm_qboolean, sizeof(qboolean) == sizeof(int));
COMPILE_TIME_ASSERT(vm_program, sizeof(dprograms_t) == 60);
COMPILE_TIME_ASSERT(vm_function, sizeof(dfunction_t) == 36);

int VM_RandMax (void)
{
	return RAND_MAX;
}

#ifndef H2W
/* The interpreter has charged the call, copied its arguments and checked
 * the target. A fixture can run QC itself; retain no image pointers. */
static func_t PR_CallHook (func_t target)
{
	int operand = pr_statements[pr_xstatement].a;

	if (sv_enttrace_on)
		SV_EntTraceCall (target);
	if (qm_fixture_calls && ED_QuakeFixtureCall (target) &&
	    pr_functions[target].first_statement < 0)
		return 0;
	if (progs == pr_qplayer_image)
		return PR_QuakePlayerCall (G_FUNCTION(operand));
	if (progs == pr_cross_image && pr_functions[target].first_statement >= 0)
		PR_CrossCall (G_FUNCTION(operand));
	return target;
}
#endif

static int PR_HasCallHooks (void)
{
#ifdef H2W
	return 0;
#else
	return sv_enttrace_on || qm_fixture_calls ||
			progs == pr_qplayer_image || progs == pr_cross_image;
#endif
}

#include "pr_poll_calls.h"

/* The invocation is private to this entry. Only the stacks are shared
 * across reentry; reacquire image bindings after every host action. */
static struct vm_action PR_Poll (struct vm_invocation *inv, func_t entry)
{
#ifdef H2W
	const int quake_first = progs->numfunctions;
#else
	const int quake_first = VM_QuakeFirst ();
#endif
	const int hooks = PR_HasCallHooks ();
	/* Only CSQC and the loader's padded copies have a writable tail.
	 * CrossLink joins two lumps with no slack after the second one. */
	const int padded = (quake_first == 0 || quake_first == progs->numfunctions) &&
			pr_globals != (float *)((byte *)progs + progs->ofs_globals);
	const struct vm_host host = {
		{ pr_stack, localstack, padded ? PR_GLOBALS_TAIL_SLACK : 0 },
		&pr_depth, &localstack_used
	};
	/* CSQC has no entity arena, even on a listen server. Quake's
	 * cycle_wrapped is a separate engine cell, not a VM word. */
	const qboolean server = sv_globals.self != NULL;
	struct vm_edicts ed = {
		.words = server ? (float *)sv.edicts : NULL,
		.len = server && sv.edicts ? (size_t)sv_max_edicts * pr_edict_size / sizeof(float) : 0,
		.vars = offsetof(edict_t, v) / sizeof(float),
		.frame = offsetof(edict_t, v.frame) / sizeof(float),
		.weaponframe = offsetof(edict_t, v.weaponframe) / sizeof(float),
		.think = offsetof(edict_t, v.think) / sizeof(float),
		.nextthink = offsetof(edict_t, v.nextthink) / sizeof(float),
		.self_idx = server ? (float *)sv_globals.self - pr_globals : -1,
		.time_idx = sv_globals.time ? sv_globals.time - pr_globals : -1,
		.cycle_idx = quake_first && sv_globals.cycle_wrapped ?
				sv_globals.cycle_wrapped - pr_globals : -1,
		.active = sv.state == ss_active,
		.frame_time = HX_FRAME_TIME,
		.cycle_external = quake_first ? NULL : sv_globals.cycle_wrapped
	};

	return VM_PollNative (&host, inv, entry, progs, quake_first,
			hooks ? NULL : VM_MathLeaves (), &ed, hooks);
}
#else
/* C oracle for the differential and host-boundary harnesses only. */
#define OPA ((eval_t *)&pr_globals[st->a])
#define OPB ((eval_t *)&pr_globals[st->b])
#define OPC ((eval_t *)&pr_globals[st->c])
#endif

void PR_ExecuteProgram (func_t fnum, const char *funcname)
{
#ifdef PR_EXEC_LIVE
	struct vm_invocation inv = {0};
#else
	eval_t		*ptr, *a, *b, *c;
	dstatement_t	*st;
	dfunction_t	*newf;
	edict_t		*ed;
	int		jump_ofs;
	int exitdepth;
	int profile, startprofile;
	/* switch/case support:  */
	int	case_type = -1;
	float	switch_float = 0;
#endif
	dfunction_t	*f;
	char	error_msg[256];

	/* fnum reaches here from QC-writable fields (ent->v.think and
	 * friends), so a negative value is as reachable as an oversized one
	 * and indexes pr_functions from below. */
	if (fnum <= 0 || fnum >= progs->numfunctions)
	{
		if (sv_globals.self && *sv_globals.self)
		{
			ED_Print(PROG_TO_EDICT(*sv_globals.self));
		}
		q_snprintf(error_msg, sizeof(error_msg), "%s: NULL function %s", __thisfunc__, funcname ? funcname : "(unknown)");
		Host_Error("%s", error_msg);
	}

#ifndef H2W
	/* a touch or use the engine plays for Quake's bosses (#1275) */
	if (qm_fixture_calls && ED_QuakeFixtureEntry (fnum))
		return;
	if (pr_qplayer_image && progs == pr_qplayer_image)
		fnum = PR_QuakePlayerEntry (fnum);
#endif
	f = &pr_functions[fnum];

	/* A builtin is not entered: OP_CALL dispatches builtins before it gets
	 * here, so this is a host entry point (a think, CSQC_DrawHud, ...) that
	 * names one.  EnterFunction would copy parameters to its parm_start and
	 * run from statement first_statement - 1, which for a builtin is a
	 * negative index before the statements lump.  Refuse it instead.  The
	 * CSQC loader never offers one (pr_client.rs), and PR_ValidateBytecode can
	 * leave a builtin's parm_start unchecked because nothing reaches it.
	 * GitHub #120. */
	if (f->first_statement < 0)
	{
		q_snprintf(error_msg, sizeof(error_msg), "%s: %s is builtin #%d, not a QuakeC function",
			   __thisfunc__, funcname ? funcname : "(unknown)", -f->first_statement);
		Host_Error("%s", error_msg);
	}

	pr_trace = false;

#ifdef PR_EXEC_LIVE
	for (;;)
	{
		struct vm_action action = PR_Poll (&inv, fnum);
		int detail = action.detail;

		/* No Rust interpreter frame is live during diagnostics, tracing,
		 * reentrant builtins or the compatibility hooks. */
		switch (action.status)
		{
		case VM_DONE:
			return;
		case VM_BUILTIN:
			pr_builtins[detail] ();
			if ((unsigned)inv.pc < (unsigned)progs->numstatements &&
			    (unsigned)(pr_statements[inv.pc].op - OP_CALL0) <= 8)
				poll_calls (&inv);
			break;
		case VM_TRACE:
			PrintStatement (&pr_statements[detail]);
			break;
#ifndef H2W
		case VM_CALL_HOOK:
			inv.target = PR_CallHook (detail);
			break;
#endif
		case VM_BAD_STRING:
			/* Repeat the failed lookup for PR_GetString's Host_Error. */
			PR_GetString (detail);
			return;
		case VM_RUNAWAY:
			PR_RunError ("runaway loop error");
		case VM_BAD_OPCODE:
			PR_RunError ("Bad opcode %i", detail);
		case VM_BAD_SWITCH:
			PR_RunError ("%s not done yet!", pr_opnames[detail]);
		case VM_BAD_CASE:
			PR_RunError ("%s", detail == OP_CASE ? "fucked case!" : "caserange fucked!");
		case VM_BAD_INDEX:
			PR_RunError ("array index out of bounds: %d", detail);
		case VM_BAD_CALL:
			if (!detail)
				PR_RunError ("NULL function");
			PR_RunError ("Bad function call number %d", detail);
		case VM_BAD_BUILTIN:
			PR_RunError ("Bad builtin call number %d", detail);
		case VM_STACK_FULL:
			PR_RunError ("stack overflow");
		case VM_LOCALS_FULL:
			PR_RunError ("EnterFunction: locals stack overflow");
		case VM_WORLD_WRITE:
			PR_RunError ("assignment to world entity");
		case VM_CLIENT_STATE:
			PR_RunError ("OP_STATE in client progs");
		case VM_CLIENT_CSTATE:
			PR_RunError ("OP_CSTATE in client progs");
		case VM_CLIENT_CWSTATE:
			PR_RunError ("OP_CWSTATE in client progs");
		case VM_CLIENT_THINKTIME:
			PR_RunError ("OP_THINKTIME in client progs");
		case VM_BAD_EDICT:
			PR_RunError ("Bad edict access in %s", pr_opnames[detail]);
		default:
			Host_Error ("%s: unknown VM action %d", __thisfunc__, action.status);
		}
	}
#else
	exitdepth = pr_depth;

	st = &pr_statements[EnterFunction(f)];
	startprofile = profile = 0;

    while (1)
    {
	st++;	/* next statement */
	a = OPA;
	b = OPB;
	c = OPC;

	if (++profile > 100000)
	{
		pr_xstatement = st - pr_statements;
		PR_RunError("runaway loop error");
	}

	if (pr_trace)
	{
		PrintStatement(st);
	}

	switch (st->op)
	{
	case OP_ADD_F:
		c->_float = a->_float + b->_float;
		break;
	case OP_ADD_V:
		c->vector[0] = a->vector[0] + b->vector[0];
		c->vector[1] = a->vector[1] + b->vector[1];
		c->vector[2] = a->vector[2] + b->vector[2];
		break;

	case OP_SUB_F:
		c->_float = a->_float - b->_float;
		break;
	case OP_SUB_V:
		c->vector[0] = a->vector[0] - b->vector[0];
		c->vector[1] = a->vector[1] - b->vector[1];
		c->vector[2] = a->vector[2] - b->vector[2];
		break;

	case OP_MUL_F:
		c->_float = a->_float * b->_float;
		break;
	case OP_MUL_V:
		c->_float = a->vector[0] * b->vector[0] +
			    a->vector[1] * b->vector[1] +
			    a->vector[2] * b->vector[2];
		break;
	case OP_MUL_FV:
		c->vector[0] = a->_float * b->vector[0];
		c->vector[1] = a->_float * b->vector[1];
		c->vector[2] = a->_float * b->vector[2];
		break;
	case OP_MUL_VF:
		c->vector[0] = b->_float * a->vector[0];
		c->vector[1] = b->_float * a->vector[1];
		c->vector[2] = b->_float * a->vector[2];
		break;

	case OP_DIV_F:
		c->_float = a->_float / b->_float;
		break;

	case OP_BITAND:
		c->_float = (int)a->_float & (int)b->_float;
		break;

	case OP_BITOR:
		c->_float = (int)a->_float | (int)b->_float;
		break;

	case OP_GE:
		c->_float = a->_float >= b->_float;
		break;
	case OP_LE:
		c->_float = a->_float <= b->_float;
		break;
	case OP_GT:
		c->_float = a->_float > b->_float;
		break;
	case OP_LT:
		c->_float = a->_float < b->_float;
		break;
	case OP_AND:
		c->_float = a->_float && b->_float;
		break;
	case OP_OR:
		c->_float = a->_float || b->_float;
		break;

	case OP_NOT_F:
		c->_float = !a->_float;
		break;
	case OP_NOT_V:
		c->_float = !a->vector[0] && !a->vector[1] && !a->vector[2];
		break;
	case OP_NOT_S:
		c->_float = !a->string || !*PR_GetString(a->string);
		break;
	case OP_NOT_FNC:
		c->_float = !a->function;
		break;
	case OP_NOT_ENT:
		c->_float = (PROG_TO_EDICT(a->edict) == sv.edicts);
		break;

	case OP_EQ_F:
		c->_float = a->_float == b->_float;
		break;
	case OP_EQ_V:
		c->_float = (a->vector[0] == b->vector[0]) &&
			    (a->vector[1] == b->vector[1]) &&
			    (a->vector[2] == b->vector[2]);
		break;
	case OP_EQ_S:
		c->_float = !strcmp(PR_GetString(a->string), PR_GetString(b->string));
		break;
	case OP_EQ_E:
		c->_float = a->_int == b->_int;
		break;
	case OP_EQ_FNC:
		c->_float = a->function == b->function;
		break;

	case OP_NE_F:
		c->_float = a->_float != b->_float;
		break;
	case OP_NE_V:
		c->_float = (a->vector[0] != b->vector[0]) ||
			    (a->vector[1] != b->vector[1]) ||
			    (a->vector[2] != b->vector[2]);
		break;
	case OP_NE_S:
		c->_float = strcmp(PR_GetString(a->string), PR_GetString(b->string));
		break;
	case OP_NE_E:
		c->_float = a->_int != b->_int;
		break;
	case OP_NE_FNC:
		c->_float = a->function != b->function;
		break;

	case OP_STORE_F:
	case OP_STORE_ENT:
	case OP_STORE_FLD:	// integers
	case OP_STORE_S:
	case OP_STORE_FNC:	// pointers
		b->_int = a->_int;
		break;
	case OP_STORE_V:
		b->vector[0] = a->vector[0];
		b->vector[1] = a->vector[1];
		b->vector[2] = a->vector[2];
		break;

	case OP_STOREP_F:
	case OP_STOREP_ENT:
	case OP_STOREP_FLD:	// integers
	case OP_STOREP_S:
	case OP_STOREP_FNC:	// pointers
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		ptr->_int = a->_int;
		break;
	case OP_STOREP_V:
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		ptr->vector[0] = a->vector[0];
		ptr->vector[1] = a->vector[1];
		ptr->vector[2] = a->vector[2];
		break;

	case OP_MULSTORE_F:	// f *= f
		b->_float *= a->_float;
		break;
	case OP_MULSTORE_V:	// v *= f
		b->vector[0] *= a->_float;
		b->vector[1] *= a->_float;
		b->vector[2] *= a->_float;
		break;
	case OP_MULSTOREP_F:	// e.f *= f
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		c->_float = (ptr->_float *= a->_float);
		break;
	case OP_MULSTOREP_V:	// e.v *= f
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		c->vector[0] = (ptr->vector[0] *= a->_float);
		c->vector[1] = (ptr->vector[1] *= a->_float);
		c->vector[2] = (ptr->vector[2] *= a->_float);
		break;

	case OP_DIVSTORE_F:	// f /= f
		b->_float /= a->_float;
		break;
	case OP_DIVSTOREP_F:	// e.f /= f
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		c->_float = (ptr->_float /= a->_float);
		break;

	case OP_ADDSTORE_F:	// f += f
		b->_float += a->_float;
		break;
	case OP_ADDSTORE_V:	// v += v
		b->vector[0] += a->vector[0];
		b->vector[1] += a->vector[1];
		b->vector[2] += a->vector[2];
		break;
	case OP_ADDSTOREP_F:	// e.f += f
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		c->_float = (ptr->_float += a->_float);
		break;
	case OP_ADDSTOREP_V:	// e.v += v
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		c->vector[0] = (ptr->vector[0] += a->vector[0]);
		c->vector[1] = (ptr->vector[1] += a->vector[1]);
		c->vector[2] = (ptr->vector[2] += a->vector[2]);
		break;

	case OP_SUBSTORE_F:	// f -= f
		b->_float -= a->_float;
		break;
	case OP_SUBSTORE_V:	// v -= v
		b->vector[0] -= a->vector[0];
		b->vector[1] -= a->vector[1];
		b->vector[2] -= a->vector[2];
		break;
	case OP_SUBSTOREP_F:	// e.f -= f
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		c->_float = (ptr->_float -= a->_float);
		break;
	case OP_SUBSTOREP_V:	// e.v -= v
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		c->vector[0] = (ptr->vector[0] -= a->vector[0]);
		c->vector[1] = (ptr->vector[1] -= a->vector[1]);
		c->vector[2] = (ptr->vector[2] -= a->vector[2]);
		break;

	case OP_ADDRESS:
		ed = PROG_TO_EDICT(a->edict);
#ifdef PARANOID
		NUM_FOR_EDICT(ed);	// Make sure it's in range
#endif
		if (ed == (edict_t *)sv.edicts && sv.state == ss_active)
		{
			pr_xstatement = st - pr_statements;
			PR_RunError("assignment to world entity");
		}
		c->_int = (byte *)((int *)&ed->v + b->_int) - (byte *)sv.edicts;
		break;

	case OP_LOAD_F:
	case OP_LOAD_FLD:
	case OP_LOAD_ENT:
	case OP_LOAD_S:
	case OP_LOAD_FNC:
		ed = PROG_TO_EDICT(a->edict);
#ifdef PARANOID
		NUM_FOR_EDICT(ed);	// Make sure it's in range
#endif
		ptr = (eval_t *)((int *)&ed->v + b->_int);
		c->_int = ptr->_int;
		break;

	case OP_LOAD_V:
		ed = PROG_TO_EDICT(a->edict);
#ifdef PARANOID
		NUM_FOR_EDICT(ed);	// Make sure it's in range
#endif
		ptr = (eval_t *)((int *)&ed->v + b->_int);
		c->vector[0] = ptr->vector[0];
		c->vector[1] = ptr->vector[1];
		c->vector[2] = ptr->vector[2];
		break;

	/* The element count these bound the index against is G_INT(st->a - 1) --
	 * a global, which the program is free to write at runtime, so a load-time
	 * check cannot speak for where the indexing ends up.  PR_ValidateBytecode()
	 * vets the base; the reach past it has to be vetted here.  uhexen2-1p3o. */
	case OP_FETCH_GBL_F:
	case OP_FETCH_GBL_S:
	case OP_FETCH_GBL_E:
	case OP_FETCH_GBL_FNC:
	  {	int i = (int)b->_float;
		if (i < 0 || i > G_INT(st->a - 1) || i >= progs->numglobals - st->a)
		{
			pr_xstatement = st - pr_statements;
			PR_RunError("array index out of bounds: %d", i);
		}
		ptr = (eval_t *)&pr_globals[st->a + i];
		c->_int = ptr->_int;
	  }	break;
	case OP_FETCH_GBL_V:
	  {	int i = (int)b->_float;
		/* room is at least 1: the base is inside the lump.  Taking the
		 * subtraction in this order keeps a large index from overflowing
		 * the multiply it would need on the other side. */
		int room = progs->numglobals - st->a;
		if (i < 0 || i > G_INT(st->a - 1) || room < 3 || i > (room - 3) / 3)
		{
			pr_xstatement = st - pr_statements;
			PR_RunError("array index out of bounds: %d", i);
		}
		ptr = (eval_t *)&pr_globals[st->a + (i * 3)];
		c->vector[0] = ptr->vector[0];
		c->vector[1] = ptr->vector[1];
		c->vector[2] = ptr->vector[2];
	  }	break;

	case OP_IFNOT:
		if (!a->_int)
		{
		/* Pa3PyX: a, b, and c used to be signed shorts for progs v6,
		 * now they are signed ints.  The problem is, they were used
		 * as signed sometimes and as unsigned other times - most of
		 * the time they were used as unsigned with an explicit cast
		 * in PR_ExecuteProgram().  When we convert the old progs to
		 * to the new format in PR_ConvertOldStmts(), we zero-extend
		 * them instead of sign-extending them for that reason: if we
		 * sign-extend them, most of the code will not work - we will
		 * have negative array offsets in PR_ExecuteProgram(), among
		 * other things.  Note that they are cast to unsigned short
		 * in PR_ConvertOldStmts() prior to assigning them to what is
		 * now int.  There are a few instances where these shorts are
		 * used as signed as in the case below where negative offsets
		 * are needed.  Since we now have a zero-extended number in a,
		 * b, and c, we must change it back to signed short, so that
		 * when it is added with and assigned to an int, the result
		 * ends up sign-extended and we get a proper negative offset,
		 * if there is one.
		 */
			jump_ofs = st->b;
			if (is_progs_v6) jump_ofs = (signed short)jump_ofs;
			st += jump_ofs - 1;	/* -1 to offset the st++ */
		}
		break;

	case OP_IF:
		if (a->_int)
		{
			jump_ofs = st->b;
			if (is_progs_v6) jump_ofs = (signed short)jump_ofs;
			st += jump_ofs - 1;	/* -1 to offset the st++ */
		}
		break;

	case OP_GOTO:
		jump_ofs = st->a;
		if (is_progs_v6) jump_ofs = (signed short)jump_ofs;
		st += jump_ofs - 1;	/* -1 to offset the st++ */
		break;

	case OP_CALL8:
	case OP_CALL7:
	case OP_CALL6:
	case OP_CALL5:
	case OP_CALL4:
	case OP_CALL3:
	case OP_CALL2:
	case OP_CALL1:
	case OP_CALL0:
		pr_xfunction->profile += profile - startprofile;
		startprofile = profile;
		pr_xstatement = st - pr_statements;
		pr_argc = st->op - OP_CALL0;
		/* Quake's compiler has already stored every argument in OFS_PARMn.
		 * Hexen II passes the first two in b and c, even in v6 programs. */
		if (pr_argc && !PF_QuakeProgs ())
		{
			if (pr_argc >= 2)
				VectorCopy(c->vector, G_VECTOR(OFS_PARM1));
			VectorCopy(b->vector, G_VECTOR(OFS_PARM0));
		}
		if (!a->function)
		{
			PR_RunError("NULL function");
		}
		/* PR_ExecuteProgram() bounds fnum for calls that come in from the
		 * engine, but a call made *by* the bytecode reached the function
		 * table with nothing but the NULL test above -- and the entry it
		 * lands on decides where execution goes next, so an index past the
		 * table is an arbitrary instruction pointer.  uhexen2-im9e. */
		if ((unsigned int)a->function >= (unsigned int)progs->numfunctions)
		{
			PR_RunError("Bad function call number %d", a->function);
		}
		newf = &pr_functions[a->function];
#ifndef H2W
		if (sv_enttrace_on)
			SV_EntTraceCall (a->function);
		/* a builtin call Quake's code does not make (#1255) */
		if (qm_fixture_calls && ED_QuakeFixtureCall (a->function) &&
		    newf->first_statement < 0)
			break;
		if (progs == pr_qplayer_image)
			newf = &pr_functions[PR_QuakePlayerCall (a->function)];
#endif
		if (newf->first_statement < 0)
		{ // Built-in function
			int i = -newf->first_statement;
			if (i >= pr_numbuiltins)
			{
				PR_RunError("Bad builtin call number %d", i);
			}
			pr_builtins[i]();
			break;
		}
		// Normal function
#ifndef H2W
		if (progs == pr_cross_image)
			PR_CrossCall (a->function);
#endif
		st = &pr_statements[EnterFunction(newf)];
		break;

	case OP_DONE:
	case OP_RETURN:
	  {
		float *retptr = &pr_globals[OFS_RETURN];
		float *valptr = &pr_globals[st->a];
		pr_xfunction->profile += profile - startprofile;
		startprofile = profile;
		pr_xstatement = st - pr_statements;
		*retptr++ = *valptr++;
		*retptr++ = *valptr++;
		*retptr   = *valptr;
		st = &pr_statements[LeaveFunction()];
		if (pr_depth == exitdepth)
		{ // Done
			return;
		}
	  }	break;

	case OP_STATE:
		if (!sv_globals.self)
		{	pr_xstatement = st - pr_statements;
			PR_RunError("OP_STATE in client progs");
		}
		ed = PROG_TO_EDICT(*sv_globals.self);
		ed->v.nextthink = *sv_globals.time + (PF_QuakeProgs () ? 0.1 : HX_FRAME_TIME);
		ed->v.frame = a->_float;
		ed->v.think = b->function;
		break;

	case OP_CSTATE:	// Cycle state
	  {	int startFrame, endFrame;
		if (!sv_globals.self)
		{	pr_xstatement = st - pr_statements;
			PR_RunError("OP_CSTATE in client progs");
		}
		ed = PROG_TO_EDICT(*sv_globals.self);
		ed->v.nextthink = *sv_globals.time + HX_FRAME_TIME;
		ed->v.think = pr_xfunction - pr_functions;
		*sv_globals.cycle_wrapped = false;
		startFrame = (int)a->_float;
		endFrame = (int)b->_float;
		if (startFrame <= endFrame)
		{ // Increment
			if (ed->v.frame < startFrame || ed->v.frame > endFrame)
			{
				ed->v.frame = startFrame;
			}
			else
			{
				ed->v.frame++;
				if (ed->v.frame > endFrame)
				{
					*sv_globals.cycle_wrapped = true;
					ed->v.frame = startFrame;
				}
			}
		}
		else
		{ // Decrement
			if (ed->v.frame > startFrame || ed->v.frame < endFrame)
			{
				ed->v.frame = startFrame;
			}
			else
			{
				ed->v.frame--;
				if (ed->v.frame < endFrame)
				{
					*sv_globals.cycle_wrapped = true;
					ed->v.frame = startFrame;
				}
			}
		}
	  }	break;

	case OP_CWSTATE:	// Cycle weapon state
	  {	int startFrame, endFrame;
		if (!sv_globals.self)
		{	pr_xstatement = st - pr_statements;
			PR_RunError("OP_CWSTATE in client progs");
		}
		ed = PROG_TO_EDICT(*sv_globals.self);
		ed->v.nextthink = *sv_globals.time + HX_FRAME_TIME;
		ed->v.think = pr_xfunction - pr_functions;
		*sv_globals.cycle_wrapped = false;
		startFrame = (int)a->_float;
		endFrame = (int)b->_float;
		if (startFrame <= endFrame)
		{ // Increment
			if (ed->v.weaponframe < startFrame
				|| ed->v.weaponframe > endFrame)
			{
				ed->v.weaponframe = startFrame;
			}
			else
			{
				ed->v.weaponframe++;
				if (ed->v.weaponframe > endFrame)
				{
					*sv_globals.cycle_wrapped = true;
					ed->v.weaponframe = startFrame;
				}
			}
		}
		else
		{ // Decrement
			if (ed->v.weaponframe > startFrame
				|| ed->v.weaponframe < endFrame)
			{
				ed->v.weaponframe = startFrame;
			}
			else
			{
				ed->v.weaponframe--;
				if (ed->v.weaponframe < endFrame)
				{
					*sv_globals.cycle_wrapped = true;
					ed->v.weaponframe = startFrame;
				}
			}
		}
	  }	break;

	case OP_THINKTIME:
		if (!sv_globals.time)
		{	pr_xstatement = st - pr_statements;
			PR_RunError("OP_THINKTIME in client progs");
		}
		ed = PROG_TO_EDICT(a->edict);
#ifdef PARANOID
		NUM_FOR_EDICT(ed);	// Make sure it's in range
#endif
		if (ed == (edict_t *)sv.edicts && sv.state == ss_active)
		{
			pr_xstatement = st - pr_statements;
			PR_RunError("assignment to world entity");
		}
		ed->v.nextthink = *sv_globals.time + b->_float;
		break;

	case OP_BITSET:		// f (+) f
		b->_float = (int)b->_float | (int)a->_float;
		break;
	case OP_BITSETP:	// e.f (+) f
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		ptr->_float = (int)ptr->_float | (int)a->_float;
		break;
	case OP_BITCLR:		// f (-) f
		b->_float = (int)b->_float & ~((int)a->_float);
		break;
	case OP_BITCLRP:	// e.f (-) f
		ptr = (eval_t *)((byte *)sv.edicts + b->_int);
		ptr->_float = (int)ptr->_float & ~((int)a->_float);
		break;

	case OP_RAND0:
	  {	float val;
		val = rand() * (1.0 / RAND_MAX);
		G_FLOAT(OFS_RETURN) = val;
	  }	break;
	case OP_RAND1:
	  {	float val;
		val = rand() * (1.0 / RAND_MAX) * a->_float;
		G_FLOAT(OFS_RETURN) = val;
	  }	break;
	case OP_RAND2:
	  {	float val;
		if (a->_float < b->_float)
		{
			val = a->_float + (rand() * (1.0 / RAND_MAX) * (b->_float - a->_float));
		}
		else
		{
			val = b->_float + (rand() * (1.0 / RAND_MAX) * (a->_float - b->_float));
		}
		G_FLOAT(OFS_RETURN) = val;
	  }	break;
	case OP_RANDV0:
	  {	float val;
		float *retptr = &G_FLOAT(OFS_RETURN);
		val = rand() * (1.0 / RAND_MAX);
		*retptr++ = val;
		val = rand() * (1.0 / RAND_MAX);
		*retptr++ = val;
		val = rand() * (1.0 / RAND_MAX);
		*retptr   = val;
	  }	break;
	case OP_RANDV1:
	  {	float val;
		float *retptr = &G_FLOAT(OFS_RETURN);
		val = rand() * (1.0 / RAND_MAX) * a->vector[0];
		*retptr++ = val;
		val = rand() * (1.0 / RAND_MAX) * a->vector[1];
		*retptr++ = val;
		val = rand() * (1.0 / RAND_MAX) * a->vector[2];
		*retptr   = val;
	  }	break;
	case OP_RANDV2:
	  {	float val;
		int	i;
		float *retptr = &G_FLOAT(OFS_RETURN);
		for (i = 0; i < 3; i++)
		{
			if (a->vector[i] < b->vector[i])
			{
				val = a->vector[i] + (rand() * (1.0 / RAND_MAX) * (b->vector[i] - a->vector[i]));
			}
			else
			{
				val = b->vector[i] + (rand() * (1.0 / RAND_MAX) * (a->vector[i] - b->vector[i]));
			}
			*retptr++ = val;
		}
	  }	break;
	case OP_SWITCH_F:
		case_type = SWITCH_F;
		switch_float = a->_float;
		jump_ofs = st->b;
		if (is_progs_v6) jump_ofs = (signed short)jump_ofs;
		st += jump_ofs - 1;	/* -1 to offset the st++ */
		break;
	case OP_SWITCH_V:
	case OP_SWITCH_S:
	case OP_SWITCH_E:
	case OP_SWITCH_FNC:
		pr_xstatement = st - pr_statements;
		PR_RunError("%s not done yet!", pr_opnames[st->op]);
		break;

	case OP_CASERANGE:
		if (case_type != SWITCH_F)
		{
			pr_xstatement = st - pr_statements;
			PR_RunError("caserange fucked!");
		}
		if ((switch_float >= a->_float) && (switch_float <= b->_float))
		{
			jump_ofs = st->c;
			if (is_progs_v6) jump_ofs = (signed short)jump_ofs;
			st += jump_ofs - 1;	/* -1 to offset the st++ */
		}
		break;
	case OP_CASE:
		switch (case_type)
		{
		case SWITCH_F:
			if (switch_float == a->_float)
			{
				jump_ofs = st->b;
				if (is_progs_v6) jump_ofs = (signed short)jump_ofs;
				st += jump_ofs - 1;	/* -1 to offset the st++ */
			}
			break;
		case SWITCH_V:
		case SWITCH_S:
		case SWITCH_E:
		case SWITCH_FNC:
			pr_xstatement = st - pr_statements;
			PR_RunError("OP_CASE for %s not done yet!",
					pr_opnames[case_type + OP_SWITCH_F - SWITCH_F]);
			break;
		default:
			pr_xstatement = st - pr_statements;
			PR_RunError("fucked case!");
		}
		break;

	default:
		pr_xstatement = st - pr_statements;
		PR_RunError("Bad opcode %i", st->op);
	}
    }	/* end of while(1) loop */
#endif
}

#ifndef PR_EXEC_LIVE
#undef OPA
#undef OPB
#undef OPC


//==========================================================================
//
// EnterFunction
//
//==========================================================================

/* Locals can hold any VM word, not just floats. Keep single-word
 * frames inline and let memcpy handle larger non-overlapping ranges. */
static inline void CopyLocals (void *dst, const void *src, int words)
{
	if (words == 1)
		memcpy (dst, src, sizeof(*localstack));
	else if (words)
		memcpy (dst, src, words * sizeof(*localstack));
}

static int EnterFunction (dfunction_t *f)
{
	int	i, c, o;

	pr_stack[pr_depth].s = pr_xstatement;
	pr_stack[pr_depth].f = pr_xfunction;
	pr_depth++;
	if (pr_depth >= MAX_STACK_DEPTH)
	{
		PR_RunError("stack overflow");
	}

	// save off any locals that the new function steps on
	c = f->locals;
	if (localstack_used + c > LOCALSTACK_SIZE)
	{
		PR_RunError ("%s: locals stack overflow", __thisfunc__);
	}

	CopyLocals (localstack + localstack_used, pr_globals + f->parm_start, c);
	localstack_used += c;

	// copy parameters
	o = f->parm_start;
	for (i = 0; i < f->numparms; i++)
	{
		/* PR_ValidateBytecode limits each argument to three words.
		 * Keep forward word order even if the two ranges overlap. */
		const int *src = (int *)pr_globals + OFS_PARM0 + i*3;
		int *dst = (int *)pr_globals + o;
		int width = f->parm_size[i];

		if (width >= 1) dst[0] = src[0];
		if (width >= 2) dst[1] = src[1];
		if (width >= 3) dst[2] = src[2];
		o += width;
	}

	pr_xfunction = f;
	return f->first_statement - 1;	// offset the s++
}


//==========================================================================
//
// LeaveFunction
//
//==========================================================================

static int LeaveFunction (void)
{
	int	c;

	if (pr_depth <= 0)
	{
		Host_Error("prog stack underflow");
	}

	// Restore locals from the stack
	c = pr_xfunction->locals;
	localstack_used -= c;
	if (localstack_used < 0)
	{
		PR_RunError("%s: locals stack underflow", __thisfunc__);
	}

	CopyLocals (pr_globals + pr_xfunction->parm_start, localstack + localstack_used, c);

	// up stack
	pr_depth--;
	pr_xfunction = pr_stack[pr_depth].f;
	return pr_stack[pr_depth].s;
}
#endif


//==========================================================================
//
// PR_RunError
//
//==========================================================================

void PR_RunError (const char *error, ...)
{
	va_list	argptr;
	char	string[1024];

	va_start (argptr, error);
	q_vsnprintf (string, sizeof(string), error, argptr);
	va_end (argptr);

	PrintStatement(pr_statements + pr_xstatement);
	PrintCallHistory();

#ifdef H2W
	fprintf(stderr, "%s\n", string);
#endif
	Con_Printf("%s\n", string);

	pr_depth = 0;	// dump the stack so host_error can shutdown functions

	Host_Error("Program error");
}


//==========================================================================
//
// PrintCallHistory
//
//==========================================================================

static void PrintCallHistory (void)
{
	int		i;
	dfunction_t	*f;

	if (pr_depth == 0)
	{
		Con_Printf("<NO STACK>\n");
		return;
	}

	/* At stack overflow every slot already holds a caller. */
	for (i = pr_depth; i >= 0; i--)
	{
		f = (i == pr_depth) ? pr_xfunction : pr_stack[i].f;
		if (!f)
		{
			Con_Printf("<NO FUNCTION>\n");
		}
		else
		{
			Con_Printf("%12s : %s\n", PR_GetString(f->s_file), PR_GetString(f->s_name));
		}
	}
}


//==========================================================================
//
// PrintStatement
//
//==========================================================================

static void PrintStatement (dstatement_t *s)
{
	int	i;

	if ((unsigned int)s->op < sizeof(pr_opnames)/sizeof(pr_opnames[0]))
	{
		Con_Printf("%s ", pr_opnames[s->op]);
		i = strlen(pr_opnames[s->op]);
		for ( ; i < 10; i++)
		{
			Con_Printf(" ");
		}
	}

	if (s->op == OP_IF || s->op == OP_IFNOT)
	{
		Con_Printf("%sbranch %i", PR_GlobalString(s->a), s->b);
	}
	else if (s->op == OP_GOTO)
	{
		Con_Printf("branch %i", s->a);
	}
	else if ((unsigned int)(s->op-OP_STORE_F) < 6)
	{
		Con_Printf("%s", PR_GlobalString(s->a));
		Con_Printf("%s", PR_GlobalStringNoContents(s->b));
	}
	else
	{
		if (s->a)
		{
			Con_Printf("%s", PR_GlobalString(s->a));
		}
		if (s->b)
		{
			Con_Printf("%s", PR_GlobalString(s->b));
		}
		if (s->c)
		{
			Con_Printf("%s", PR_GlobalStringNoContents(s->c));
		}
	}
	Con_Printf("\n");
}


//==========================================================================
//
// PR_Profile_f
//
//==========================================================================

void PR_Profile_f (void)
{
	int		i, j;
	int		pmax;
	dfunction_t	*f, *bestFunc;
	int		total;
	int		funcCount;
	qboolean	byHC;
	const char	*saveName = NULL;
	FILE	*saveFile = NULL;
	int		currentFile;
	int		bestFile;
	int		tally;
	const char	*s;

	if (!PR_ServerActive ())
		return;

	byHC = false;
	funcCount = 10;
	for (i = 1; i < Cmd_Argc(); i++)
	{
		s = Cmd_Argv(i);
		if (*s == 'h' || *s == 'H')
		{ // Sort by HC source file
			byHC = true;
		}
		else if (*s == 's' || *s == 'S')
		{ // Save to file
			if (i + 1 < Cmd_Argc() && !q_isdigit(*Cmd_Argv(i + 1)))
			{
				i++;
				saveName = FS_MakePath(FS_USERDIR, NULL, Cmd_Argv(i));
			}
			else
			{
				saveName = FS_MakePath(FS_USERDIR, NULL, "profile.txt");
			}
		}
		else if (q_isdigit(*s))
		{ // Specify function count
			funcCount = atoi(Cmd_Argv(i));
			if (funcCount < 1)
			{
				funcCount = 1;
			}
		}
	}

	total = 0;
	for (i = 0; i < progs->numfunctions; i++)
	{
		total += pr_functions[i].profile;
	}

	if (saveName)
	{ // Create the output file
		saveFile = Sys_fopen(saveName, "w");
		if (saveFile == NULL)
			Con_Printf("Could not open %s\n", saveName);
	}

	if (byHC == false)
	{
		j = 0;
		do
		{
			pmax = 0;
			bestFunc = NULL;
			for (i = 0; i < progs->numfunctions; i++)
			{
				f = &pr_functions[i];
				if (f->profile > pmax)
				{
					pmax = f->profile;
					bestFunc = f;
				}
			}
			if (bestFunc)
			{
				if (j < funcCount)
				{
					if (saveFile)
					{
						fprintf(saveFile, "%05.2f %s\n",
								((float)bestFunc->profile / (float)total) * 100.0,
								PR_GetString(bestFunc->s_name));
					}
					else
					{
						Con_Printf("%05.2f %s\n",
								((float)bestFunc->profile / (float)total) * 100.0,
								PR_GetString(bestFunc->s_name));
					}
				}
				j++;
				bestFunc->profile = 0;
			}
		} while (bestFunc);

		if (saveFile)
		{
			fclose(saveFile);
		}
		return;
	}

	currentFile = -1;
	do
	{
		tally = 0;
		bestFile = Q_MAXINT;
		for (i = 0; i < progs->numfunctions; i++)
		{
			if (pr_functions[i].s_file > currentFile
				&& pr_functions[i].s_file < bestFile)
			{
				bestFile = pr_functions[i].s_file;
				tally = pr_functions[i].profile;
				continue;
			}
			if (pr_functions[i].s_file == bestFile)
			{
				tally += pr_functions[i].profile;
			}
		}
		currentFile = bestFile;
		if (tally && currentFile != Q_MAXINT)
		{
			if (saveFile)
			{
				fprintf(saveFile, "\"%s\"\n", PR_GetString(currentFile));
			}
			else
			{
				Con_Printf("\"%s\"\n", PR_GetString(currentFile));
			}

			j = 0;
			do
			{
				pmax = 0;
				bestFunc = NULL;
				for (i = 0; i < progs->numfunctions; i++)
				{
					f = &pr_functions[i];
					if (f->s_file == currentFile && f->profile > pmax)
					{
						pmax = f->profile;
						bestFunc = f;
					}
				}
				if (bestFunc)
				{
					if (j < funcCount)
					{
						if (saveFile)
						{
							fprintf(saveFile, "   %05.2f %s\n",
									((float)bestFunc->profile / (float)total) * 100.0,
									PR_GetString(bestFunc->s_name));
						}
						else
						{
							Con_Printf("   %05.2f %s\n",
									((float)bestFunc->profile / (float)total) * 100.0,
									PR_GetString(bestFunc->s_name));
						}
					}
					j++;
					bestFunc->profile = 0;
				}
			} while (bestFunc);
		}
	} while (currentFile != Q_MAXINT);

	if (saveFile)
	{
		fclose(saveFile);
	}
}


/*
===============================================================================

QUAKEC EXTENSION REGISTRY

Ironwail's pr_extnames / PR_FindExtensionByName, plus the bookkeeping that
makes a negotiation nobody answers "yes" to worth having.  uhexen2-a5nn.35

===============================================================================
*/

static const char *const pr_extnames[QCEXT_COUNT] =
{
	"STD_QC",

	#define QCEXTENSION(name)	#name,
	QCEXTENSIONS_ALL
	#undef QCEXTENSION
};

/* One bit per registry entry: did this mod ask about it?  A file static rather
 * than a field on a qcvm, because this engine has no qcvm_t -- the progs state
 * is still globals, so the reset hangs off PR_LoadProgs instead. */
static unsigned int	pr_asked_ext[(QCEXT_COUNT + 31) / 32];
static qboolean		pr_asked_unknown;

/*
=================
PR_FindExtensionByName
=================
*/
int PR_FindExtensionByName (const char *name)
{
	int	i;

	if (!name)
		return STD_QC;
	for (i = 1; i < QCEXT_COUNT; i++)
		if (!strcmp (name, pr_extnames[i]))
			return i;
	return STD_QC;
}

/*
=================
PR_ResetExtensionQueries
=================
*/
void PR_ResetExtensionQueries (void)
{
	memset (pr_asked_ext, 0, sizeof(pr_asked_ext));
	pr_asked_unknown = false;
}

/*
=================
PR_ExtensionAsked

Log what a mod wanted, once each.

This is the entire practical return while we advertise nothing, and it is not
a small one: it turns "the mod does not work" into a list of the extensions it
looked for, which is the input to deciding what to implement next.  A name we
do not recognise is worth more than one we do -- it is either a typo or an
extension nobody has told this engine about.
=================
*/
void PR_ExtensionAsked (int extnum, const char *rawname)
{
	if (extnum > STD_QC && extnum < QCEXT_COUNT)
	{
		if (pr_asked_ext[extnum >> 5] & (1u << (extnum & 31)))
			return;
		pr_asked_ext[extnum >> 5] |= 1u << (extnum & 31);
		Con_DPrintf ("checkextension: progs asked for %s (not provided)\n",
				pr_extnames[extnum]);
		return;
	}

	/* Unrecognised names are not deduplicated by name -- one line the first
	 * time is enough to say "go look", and keeping a set of arbitrary
	 * strings to suppress the rest would cost more than it saves. */
	if (!pr_asked_unknown)
	{
		pr_asked_unknown = true;
		Con_DPrintf ("checkextension: progs asked for \"%s\", which is not in the registry\n",
				rawname ? rawname : "");
	}
}
