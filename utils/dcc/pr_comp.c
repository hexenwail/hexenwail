/* comp.c
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
 * Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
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

#include "q_stdinc.h"
#include "compiler.h"
#include "arch_def.h"
#include "cmdlib.h"
#include "qcc.h"

pr_info_t	pr;
def_t		*pr_global_defs[MAX_REGS];	// to find def for a global variable
int		pr_edict_size;

//========================================

def_t		*pr_scope;		// the function being parsed, or NULL
string_t	s_file;			// filename for function definition

int		locals_end;		// for tracking local variables vs temps

jmp_buf		pr_parse_abort;		// longjump with this on parse error

static void	PR_ParseDefs (void);
static void	PR_WarnGlobalNamed (const def_t *def, const char *what);
static void	PR_ParseAlias (type_t *type, const char *name);
static void	PR_RecordTemp (int ofs, int size);
static void	PR_ShareTemps (int first, int start);

// temporaries allocated since the current function body began, in order
static int	TempOfs[MAX_REGS];
static int	TempSize[MAX_REGS];
static int	NumTemps;

// the pool PR_ShareTemps puts temporaries in: cells used by the function
// that needs the most, and the last statement reading each cell in the
// function being shared
static int	PoolSize;
static int	*PoolBusy;
static int	PoolBusyMax;
static int	PooledTemps;
static int	OwnTemps;

qboolean	hcc_ShareTemps = true;	// -noot clears it

// a pooled temporary's operand until PR_PlacePool knows where the pool is:
// past every global, so no range test mistakes it for one
#define POOL_OFS	MAX_REGS

//========================================


opcode_t pr_opcodes[] =
{
	{"<DONE>", "DONE", -1, false, &def_entity, &def_field, &def_void},

	{"*", "MUL_F", 2, false, &def_float, &def_float, &def_float},
	{"*", "MUL_V", 2, false, &def_vector, &def_vector, &def_float},
	{"*", "MUL_FV", 2, false, &def_float, &def_vector, &def_vector},
	{"*", "MUL_VF", 2, false, &def_vector, &def_float, &def_vector},

	{"/", "DIV", 2, false, &def_float, &def_float, &def_float},

	{"+", "ADD_F", 3, false, &def_float, &def_float, &def_float},
	{"+", "ADD_V", 3, false, &def_vector, &def_vector, &def_vector},

	{"-", "SUB_F", 3, false, &def_float, &def_float, &def_float},
	{"-", "SUB_V", 3, false, &def_vector, &def_vector, &def_vector},

	{"==", "EQ_F", 4, false, &def_float, &def_float, &def_float},
	{"==", "EQ_V", 4, false, &def_vector, &def_vector, &def_float},
	{"==", "EQ_S", 4, false, &def_string, &def_string, &def_float},
	{"==", "EQ_E", 4, false, &def_entity, &def_entity, &def_float},
	{"==", "EQ_FNC", 4, false, &def_function, &def_function, &def_float},

	{"!=", "NE_F", 4, false, &def_float, &def_float, &def_float},
	{"!=", "NE_V", 4, false, &def_vector, &def_vector, &def_float},
	{"!=", "NE_S", 4, false, &def_string, &def_string, &def_float},
	{"!=", "NE_E", 4, false, &def_entity, &def_entity, &def_float},
	{"!=", "NE_FNC", 4, false, &def_function, &def_function, &def_float},

	{"<=", "LE", 4, false, &def_float, &def_float, &def_float},
	{">=", "GE", 4, false, &def_float, &def_float, &def_float},
	{"<", "LT", 4, false, &def_float, &def_float, &def_float},
	{">", "GT", 4, false, &def_float, &def_float, &def_float},

	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_float},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_vector},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_string},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_entity},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_field},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_function},

	{".", "ADDRESS", 1, false, &def_entity, &def_field, &def_pointer},

	{"=", "STORE_F", 5, true, &def_float, &def_float, &def_float},
	{"=", "STORE_V", 5, true, &def_vector, &def_vector, &def_vector},
	{"=", "STORE_S", 5, true, &def_string, &def_string, &def_string},
	{"=", "STORE_ENT", 5, true, &def_entity, &def_entity, &def_entity},
	{"=", "STORE_FLD", 5, true, &def_field, &def_field, &def_field},
	{"=", "STORE_FNC", 5, true, &def_function, &def_function, &def_function},

	{"=", "STOREP_F", 5, true, &def_pointer, &def_float, &def_float},
	{"=", "STOREP_V", 5, true, &def_pointer, &def_vector, &def_vector},
	{"=", "STOREP_S", 5, true, &def_pointer, &def_string, &def_string},
	{"=", "STOREP_ENT", 5, true, &def_pointer, &def_entity, &def_entity},
	{"=", "STOREP_FLD", 5, true, &def_pointer, &def_field, &def_field},
	{"=", "STOREP_FNC", 5, true, &def_pointer, &def_function, &def_function},

	{"<RETURN>", "RETURN", -1, false, &def_void, &def_void, &def_void},

	{"!", "NOT_F", -1, false, &def_float, &def_void, &def_float},
	{"!", "NOT_V", -1, false, &def_vector, &def_void, &def_float},
	{"!", "NOT_S", -1, false, &def_vector, &def_void, &def_float},
	{"!", "NOT_ENT", -1, false, &def_entity, &def_void, &def_float},
	{"!", "NOT_FNC", -1, false, &def_function, &def_void, &def_float},

	{"<IF>", "IF", -1, false, &def_float, &def_float, &def_void},
	{"<IFNOT>", "IFNOT", -1, false, &def_float, &def_float, &def_void},

// calls returns REG_RETURN
	{"<CALL0>", "CALL0", -1, false, &def_function, &def_void, &def_void},
	{"<CALL1>", "CALL1", -1, false, &def_function, &def_void, &def_void},
	{"<CALL2>", "CALL2", -1, false, &def_function, &def_void, &def_void},
	{"<CALL3>", "CALL3", -1, false, &def_function, &def_void, &def_void},
	{"<CALL4>", "CALL4", -1, false, &def_function, &def_void, &def_void},
	{"<CALL5>", "CALL5", -1, false, &def_function, &def_void, &def_void},
	{"<CALL6>", "CALL6", -1, false, &def_function, &def_void, &def_void},
	{"<CALL7>", "CALL7", -1, false, &def_function, &def_void, &def_void},
	{"<CALL8>", "CALL8", -1, false, &def_function, &def_void, &def_void},

	{"<STATE>", "STATE", -1, false, &def_float, &def_float, &def_void},

	{"<GOTO>", "GOTO", -1, false, &def_float, &def_void, &def_void},

	{"&&", "AND", 6, false, &def_float, &def_float, &def_float},
	{"||", "OR", 6, false, &def_float, &def_float, &def_float},

	{"&", "BITAND", 2, false, &def_float, &def_float, &def_float},
	{"|", "BITOR", 2, false, &def_float, &def_float, &def_float},

// added by hexen2
	{"*=", "MUL_E_FF", 5, true, &def_float, &def_float, &def_float},
	{"*=", "MUL_E_FV", 5, true, &def_vector, &def_float, &def_vector},
	{"*=", "MULP_E_FV", 5, true, &def_pointer, &def_float, &def_float},
	{"<UNKNOWN>", "<UNKNOWN>", 3, false, &def_void, &def_void, &def_float},
	{"/=", "DIV_E_FF", 5, true, &def_float, &def_float, &def_float},
	{"/=", "DIVP_E_FF", 5, true, &def_pointer, &def_float, &def_float},
	{"+=", "ADD_E_FF", 5, true, &def_float, &def_float, &def_float},
	{"+=", "ADD_E_VV", 5, true, &def_vector, &def_vector, &def_vector},
	{"+=", "ADDP_E_FF", 5, true, &def_pointer, &def_float, &def_float},
	{"+=", "SUBP_E_VV", 5, true, &def_pointer, &def_vector, &def_vector},
	{"-=", "SUB_E_FF", 5, true, &def_float, &def_float, &def_float},
	{"-=", "SUB_E_VV", 5, true, &def_vector, &def_vector, &def_vector},
	{"-=", "SUBP_E_FF", 5, true, &def_pointer, &def_float, &def_float},
	{"-=", "SUBP_E_VV", 5, true, &def_pointer, &def_vector, &def_vector},
	{"->", "ADDRESS", 3, false, &def_float, &def_float, &def_float},
	{"->", "ADDRESS", 3, false, &def_vector, &def_float, &def_vector},
	{"<UNKNOWN>", "<UNKNOWN>", 5, true, &def_void, &def_void, &def_void},
	{"<UNKNOWN>", "<UNKNOWN>", 5, true, &def_void, &def_void, &def_void},
	{"<UNKNOWN>", "<UNKNOWN>", 3, true, &def_void, &def_void, &def_void},
	{"<SETFRAME>", "SET_FRAME", -1, false, &def_float, &def_float, &def_float},
	{"<UNKNOWN>", "<UNKNOWN>", 3, true, &def_pointer, &def_float, &def_float},
	{"<SETTHINK>", "SET_THINKTIME", -1, false, &def_entity, &def_float, &def_void},
	{"|=", "BITOR_E_FF", 5, true, &def_float, &def_float, &def_float},
	{"|=", "BITORP_E_FF", 5, true, &def_pointer, &def_float, &def_float},
	{"^=", "XOR_E_FF", 5, true, &def_float, &def_float, &def_float},	// 90 I think this is right???
	{"^=", "XORP_E_FF", 5, true, &def_pointer, &def_float, &def_float},
	{":>", "RANDOMf", 3, false, &def_float, &def_float, &def_float},
	{":>", "RANDOMf", 3, false, &def_float, &def_float, &def_float},
	{":", "RANDOMf", 3, false, &def_float, &def_float, &def_float},
	{":>", "RANDOMv", 3, false, &def_float, &def_float, &def_float},
	{":>", "RANDOMv", 3, false, &def_vector, &def_vector, &def_vector},
	{":", "RANDOMv", 3, false, &def_vector, &def_vector, &def_vector},	// 97

	{NULL}
};

#define	TOP_PRIORITY	6
#define	NOT_PRIORITY	4

static def_t	*PR_Expression (int priority);

static def_t	junkdef;

//===========================================================================


/*
============
PR_PointerOpStore

True for "e.f op= x", whose new value pr_exec.c also writes to its c
operand.  That is the expression's value, as in hcc, so c gets a
temporary.  dhcc left c at 0, so the engine wrote the value over global
0 (and, for a vector, OFS_RETURN's first two words), and the
expression's value was x instead (#782).
============
*/
static qboolean PR_PointerOpStore (int op)
{
	switch (op)
	{
	case OP_MULSTOREP_F: case OP_MULSTOREP_V: case OP_DIVSTOREP_F:
	case OP_ADDSTOREP_F: case OP_ADDSTOREP_V:
	case OP_SUBSTOREP_F: case OP_SUBSTOREP_V:
		return true;
	}
	return false;
}

static void PR_CheckRegisters (int words)
{
	if (words > MAX_REGS - numpr_globals)
		COM_Error ("too many global registers (maximum %d)", MAX_REGS);
}

/*
============
PR_Statement

Emits a primitive statement, returning the var it places it's value in
============
*/
static def_t *PR_Statement ( opcode_t *op, def_t *var_a, def_t *var_b)
{
	dstatement_t	*statement;
	def_t			*var_c;

	if (numstatements >= MAX_STATEMENTS)
		COM_Error ("%s: MAX_STATEMENTS", __thisfunc__);
	statement = &statements[numstatements];
	numstatements++;

	statement_linenums[statement-statements] = pr_source_line;
	statement->op = op - pr_opcodes;
	statement->a = var_a ? var_a->ofs : 0;
	statement->b = var_b ? var_b->ofs : 0;
	if (!PR_PointerOpStore(statement->op)
		&& (((op->type_c == &def_void) ^ op->right_associative) || statement->op == OP_BITSETP))
	{
		var_c = NULL;
		statement->c = 0;	// ifs, gotos, and assignments
					// don't need vars allocated
	}
	else
	{	// allocate result space
		var_c = (def_t *) SafeMalloc (sizeof(def_t));
		var_c->ofs = numpr_globals;
		var_c->type = op->type_c->type;

		statement->c = numpr_globals;
		PR_RecordTemp (numpr_globals, type_size[op->type_c->type->type]);
		numpr_globals += type_size[op->type_c->type->type];
	}

	if (PR_PointerOpStore(statement->op))
		return var_c;
	if (statement->op >= OP_MULSTORE_F && statement->op <= OP_SUBSTOREP_V)
		return var_b;	// v op= x: the value is v's new value, as in hcc
	if (op->right_associative)
		return var_a;
	return var_c;
}

/*
============
PR_NewTemp

Allocates a temporary the way PR_Statement allocates a result.
============
*/
static def_t *PR_NewTemp (type_t *type)
{
	def_t	*t;

	t = (def_t *) SafeMalloc (sizeof(def_t));
	t->ofs = numpr_globals;
	t->type = type;
	PR_RecordTemp (numpr_globals, type_size[type->type]);
	numpr_globals += type_size[type->type];
	return t;
}

static void PR_RecordTemp (int ofs, int size)
{
	PR_CheckRegisters (size);
	if (NumTemps >= MAX_REGS)
		COM_Error ("%s: too many temporaries", __thisfunc__);
	TempOfs[NumTemps] = ofs;
	TempSize[NumTemps] = size;
	NumTemps++;
}

/*
============
PR_JumpOperand

Which operand of st (0 = a, 1 = b, 2 = c) is a relative statement offset
rather than a global, or -1 if none is.
============
*/
static int PR_JumpOperand (const dstatement_t *st)
{
	switch (st->op)
	{
	case OP_GOTO:
		return 0;
	case OP_IF:
	case OP_IFNOT:
	case OP_CASE:
	case OP_SWITCH_F:
	case OP_SWITCH_V:
	case OP_SWITCH_S:
	case OP_SWITCH_E:
	case OP_SWITCH_FNC:
		return 1;
	case OP_CASERANGE:
		return 2;
	}
	return -1;
}

/*
============
PR_SaveAcrossCalls

The engine saves a function's globals [parm_start, parm_start + locals)
when the function is entered and restores them when it returns, so a
recursive call (directly, or through a builtin that runs a touch or think
function) leaves the caller's copy of that range alone and overwrites any
other global the function uses.  Each operator gets a fresh temporary at
the end of the globals, so a value held across a call, such as f's result
in "f(n - 1) + f(n - 2)", sits past the range ending at the last "local"
declaration (GitHub #735).

Counting the whole body into the range would multiply the engine's local
stack use by about ten, since temporaries are never reused, so only what
must be saved is: the parameters and temporaries whose value may be live
across a call.  A global is treated as live across a call when a call lies
strictly between its first and last reference, or when it is referenced
inside a backward jump's span that also holds a call; every path that
carries a value over a call is one or the other.  A temporary whose
references lie in one stretch that no jump enters or leaves needs only the
first test.  The temporaries found are swapped into the earliest temporary
slots of their size, which renames them and changes nothing else, and the
returned end of the range covers them.  Immediates and other globals that
fall inside the range are saved and restored too, harmlessly.

first is the function's first statement, start its parm_start, and
parmSizes the sizes of its numParms parameters, which lie from there.  A
vector parameter is held whole when any word of it is: an operand names
only a vector's first word.
============
*/
static int PR_SaveAcrossCalls (int first, int start, int numParms,
			   const int *parmSizes)
{
	int	words, count, end, need, parmWords;
	int	i, j, n, t, s, w, o, lo, hi, loop, jumpOp;
	int	*calls, *jumps, *targets, *firstRef, *lastRef, *map, *slot;
	char	*inCallLoop, *loopRef, *held;
	int	nslot, nheld, out, in;
	dstatement_t	*st;
	int	*operand[3];

	parmWords = 0;
	for (i = 0; i < numParms; i++)
	{
		parmWords += parmSizes[i];
	}
	end = numpr_globals;
	words = end - start;
	count = numstatements - first;
	if (words <= 0 || count <= 0)
	{
		return start;
	}

	calls = (int *) SafeMalloc((count + 1) * sizeof(int));
	jumps = (int *) SafeMalloc((count + 1) * sizeof(int));
	targets = (int *) SafeMalloc((count + 2) * sizeof(int));
	inCallLoop = (char *) SafeMalloc(count);
	firstRef = (int *) SafeMalloc(words * sizeof(int));
	lastRef = (int *) SafeMalloc(words * sizeof(int));
	loopRef = (char *) SafeMalloc(words);
	map = (int *) SafeMalloc(words * sizeof(int));
	held = (char *) SafeMalloc(NumTemps + 1);
	slot = (int *) SafeMalloc((NumTemps + 1) * sizeof(int));

	// calls[i] and jumps[i] count the calls and jumps among the first i
	// statements; targets[i] the jump targets among them.
	memset(targets, 0, (count + 2) * sizeof(int));
	memset(inCallLoop, 0, count);
	calls[0] = 0;
	jumps[0] = 0;
	for (i = 0; i < count; i++)
	{
		st = &statements[first + i];
		calls[i + 1] = calls[i] + (st->op >= OP_CALL0 && st->op <= OP_CALL8);
		jumps[i + 1] = jumps[i] + (PR_JumpOperand(st) >= 0);
	}
	for (i = 0; i < count; i++)
	{
		st = &statements[first + i];
		jumpOp = PR_JumpOperand(st);
		if (jumpOp < 0)
		{
			continue;
		}
		t = i + (jumpOp == 0 ? st->a : jumpOp == 1 ? st->b : st->c);
		if (t < 0)
		{
			t = 0;
		}
		if (t > count)
		{
			t = count;
		}
		targets[t + 1]++;
		// a backward jump whose span holds a call
		if (t <= i && calls[i + 1] - calls[t] > 0)
		{
			memset(inCallLoop + t, 1, i - t + 1);
		}
	}
	for (i = 0; i <= count; i++)
	{
		targets[i + 1] += targets[i];
	}

	// Parameters hold a value from entry, before the first statement.
	for (w = 0; w < words; w++)
	{
		firstRef[w] = w < parmWords ? -1 : count;
		lastRef[w] = -1;
		loopRef[w] = 0;
		map[w] = start + w;
	}
	for (i = 0; i < count; i++)
	{
		st = &statements[first + i];
		jumpOp = PR_JumpOperand(st);
		operand[0] = &st->a;
		operand[1] = &st->b;
		operand[2] = &st->c;
		for (n = 0; n < 3; n++)
		{
			o = *operand[n];
			if (n == jumpOp || o < start || o >= end)
			{
				continue;
			}
			w = o - start;
			if (i < firstRef[w])
			{
				firstRef[w] = i;
			}
			if (i > lastRef[w])
			{
				lastRef[w] = i;
			}
			if (inCallLoop[i])
			{
				loopRef[w] = 1;
			}
		}
	}

	// A call among statements lo+1 .. hi-1.
#define CALL_BETWEEN(lo, hi) ((hi) > (lo) + 1 && calls[hi] - calls[(lo) + 1] > 0)

	need = start;
	w = 0;
	for (i = 0; i < numParms; i++)
	{
		for (j = 0; j < parmSizes[i] && w + j < words; j++)
		{
			o = w + j;
			if (lastRef[o] >= 0
				&& (loopRef[o] || CALL_BETWEEN(firstRef[o], lastRef[o])))
			{
				need = start + w + parmSizes[i];
				break;
			}
		}
		w += parmSizes[i];
	}

	// A temporary is first referenced where it is written.  When no jump
	// leaves or enters between that and its last reference, each read
	// sees the value written in the same pass, and only a call in between
	// can disturb it; otherwise a loop with a call may carry it over too.
	for (i = 0; i < NumTemps; i++)
	{
		held[i] = 0;
		if (TempOfs[i] < start || TempOfs[i] + TempSize[i] > end)
		{
			continue;
		}
		lo = count;
		hi = -1;
		loop = 0;
		for (j = 0; j < TempSize[i]; j++)
		{
			w = TempOfs[i] - start + j;
			if (firstRef[w] < lo)
			{
				lo = firstRef[w];
			}
			if (lastRef[w] > hi)
			{
				hi = lastRef[w];
			}
			loop |= loopRef[w];
		}
		if (hi < 0)
		{
			continue;
		}
		held[i] = CALL_BETWEEN(lo, hi)
			|| (loop && (jumps[hi] - jumps[lo] > 0
				|| targets[hi + 1] - targets[lo + 1] > 0));
	}
#undef CALL_BETWEEN

	for (s = 1; s <= 3; s++)
	{
		nslot = 0;
		nheld = 0;
		for (i = 0; i < NumTemps; i++)
		{
			if (TempSize[i] == s && TempOfs[i] >= start
				&& TempOfs[i] + s <= end)
			{
				slot[nslot++] = i;
				nheld += held[i];
			}
		}
		if (nheld == 0)
		{
			continue;
		}

		// Swap each held temporary past the first nheld slots with a
		// free one inside them, in order.
		out = nheld;
		for (in = 0; in < nheld; in++)
		{
			i = slot[in];
			if (held[i])
			{
				continue;
			}
			while (out < nslot && !held[slot[out]])
			{
				out++;
			}
			if (out >= nslot)
			{
				COM_Error("%s: lost a held temporary", __thisfunc__);
			}
			t = slot[out++];
			for (j = 0; j < s; j++)
			{
				map[TempOfs[i] - start + j] = TempOfs[t] + j;
				map[TempOfs[t] - start + j] = TempOfs[i] + j;
			}
		}
		o = TempOfs[slot[nheld - 1]] + s;
		if (o > need)
		{
			need = o;
		}
	}

	for (i = 0; i < count; i++)
	{
		st = &statements[first + i];
		jumpOp = PR_JumpOperand(st);
		operand[0] = &st->a;
		operand[1] = &st->b;
		operand[2] = &st->c;
		for (n = 0; n < 3; n++)
		{
			o = *operand[n];
			if (n != jumpOp && o >= start && o < end)
			{
				*operand[n] = map[o - start];
			}
		}
	}

	free(calls);
	free(jumps);
	free(targets);
	free(inCallLoop);
	free(firstRef);
	free(lastRef);
	free(loopRef);
	free(map);
	free(held);
	free(slot);
	return need;
}

/*
============
PR_WritesTemp

True if statement `st` sets every word of the `size`-word global at
`ofs` without reading it: an operator whose result operand it is, or a
STORE into it.  Only opcodes the engine (pr_exec.c) carries out that way
are listed.  OP_MULSTOREP_V writes the first word of its result three
times and OP_BITSETP and OP_BITCLRP none, so they are not.
============
*/
static qboolean PR_WritesTemp (const dstatement_t *st, int ofs, int size)
{
	int	words;

	switch (st->op)
	{
	case OP_STORE_F:
	case OP_STORE_S:
	case OP_STORE_ENT:
	case OP_STORE_FLD:
	case OP_STORE_FNC:
		return size == 1 && st->b == ofs && st->a != ofs;
	case OP_STORE_V:
		return size == 3 && st->b == ofs && st->a != ofs;
	case OP_MUL_F: case OP_MUL_V: case OP_DIV_F:
	case OP_ADD_F: case OP_SUB_F:
	case OP_EQ_F: case OP_EQ_V: case OP_EQ_S: case OP_EQ_E: case OP_EQ_FNC:
	case OP_NE_F: case OP_NE_V: case OP_NE_S: case OP_NE_E: case OP_NE_FNC:
	case OP_LE: case OP_GE: case OP_LT: case OP_GT:
	case OP_LOAD_F: case OP_LOAD_S: case OP_LOAD_ENT: case OP_LOAD_FLD:
	case OP_LOAD_FNC: case OP_ADDRESS:
	case OP_NOT_F: case OP_NOT_V: case OP_NOT_S: case OP_NOT_ENT:
	case OP_NOT_FNC:
	case OP_AND: case OP_OR: case OP_BITAND: case OP_BITOR:
	case OP_FETCH_GBL_F: case OP_FETCH_GBL_S: case OP_FETCH_GBL_E:
	case OP_FETCH_GBL_FNC:
	case OP_MULSTOREP_F: case OP_DIVSTOREP_F: case OP_ADDSTOREP_F:
	case OP_SUBSTOREP_F:
		words = 1;
		break;
	case OP_MUL_FV: case OP_MUL_VF: case OP_ADD_V: case OP_SUB_V:
	case OP_LOAD_V: case OP_FETCH_GBL_V:
	case OP_ADDSTOREP_V: case OP_SUBSTOREP_V:
		words = 3;
		break;
	default:
		return false;
	}
	return size == words && st->c == ofs && st->a != ofs && st->b != ofs;
}

/*
============
PR_ShareTemps

dhcc gives every operator a new global of its own and never reuses one,
so a big progs runs past the 65536 globals a version 6 file can address
(GitHub #741).  This moves each temporary it can prove safe into one
pool of globals that every function shares, placed after everything
else by PR_PlacePool, and closes the gaps they leave in the function's
globals.  The code is unchanged; only operands are renumbered.

A temporary T goes into the pool when, with lo and hi its first and last
reference among the function's statements:
  1. the statement at lo writes all of T and does not read it
     (PR_WritesTemp);
  2. no statement strictly between lo and hi is a call, a jump, a RETURN
     or a DONE;
  3. no jump in the function lands in (lo, hi].
Every run through T's statements then enters at lo and falls through to
hi, and nothing but those statements runs in between: there is no call,
and the engine writes the globals only from a builtin, which only a call
runs.  So for all of [lo, hi] T's words hold what T's own statements put
there, whatever uses the same words at other times, in this function or
any other, and T is not read outside [lo, hi].  Within a function two
pooled temporaries share a word only when one's last reference comes
strictly before the other's first: an operator that writes its result
word by word while reading its operands (MUL_FV) would otherwise read
what it had just written.

Of test 2 only the call is needed: a jump or return that leaves the span
can come back into it only through lo, by test 3.  The jumps and returns
of test 2, and test 3, change nothing in any tree we build.  They are
kept for a temporary that does span a jump, such as a case label that
is an expression: the case table reads it after the switch body.

A pooled temporary is live across no call, so it never needs the range
the engine saves on entry (PR_SaveAcrossCalls), and the pool lies outside
every function's range.  A temporary that fails a test keeps a global of
its own as before, and PR_SaveAcrossCalls then moves the held ones into the
saved range.  A temporary nothing references is dropped.

Closing the gaps moves the function's other globals down: its locals,
the immediates and the globals first named inside it.  Their defs, the
function's statements, the initial values and locals_end follow.  No
earlier function can name them, and later ones find them through their
defs.
============
*/
static int *SortLo;

static int PR_CompareLo (const void *a, const void *b)
{
	int	x = SortLo[*(const int *)a], y = SortLo[*(const int *)b];

	if (x != y)
	{
		return x < y ? -1 : 1;
	}
	return *(const int *)a - *(const int *)b;
}

static void PR_ShareTemps (int first, int start)
{
	int	words, count, end, kept;
	int	i, j, n, k, t, w, o, lo, hi, jumpOp, cell;
	int	*barriers, *targets, *firstRef, *lastRef, *tLo, *tHi, *order;
	int	*newOfs, *cellOf;
	char	*isTarget;
	dstatement_t	*st;
	def_t	*d;
	int	*operand[3];

	end = numpr_globals;
	words = end - start;
	count = numstatements - first;
	if (!hcc_ShareTemps || NumTemps == 0 || words <= 0 || count <= 0)
	{
		OwnTemps += NumTemps;
		return;
	}

	barriers = (int *) SafeMalloc((count + 1) * sizeof(int));
	targets = (int *) SafeMalloc((count + 2) * sizeof(int));
	isTarget = (char *) SafeMalloc(count + 1);
	firstRef = (int *) SafeMalloc(words * sizeof(int));
	lastRef = (int *) SafeMalloc(words * sizeof(int));
	newOfs = (int *) SafeMalloc(words * sizeof(int));
	cellOf = (int *) SafeMalloc(words * sizeof(int));
	tLo = (int *) SafeMalloc(NumTemps * sizeof(int));
	tHi = (int *) SafeMalloc(NumTemps * sizeof(int));
	order = (int *) SafeMalloc(NumTemps * sizeof(int));

	// barriers[i] counts the calls, jumps, returns and DONEs among the
	// first i statements; targets[i] the jump targets among them.
	memset(isTarget, 0, count + 1);
	barriers[0] = 0;
	for (i = 0; i < count; i++)
	{
		st = &statements[first + i];
		jumpOp = PR_JumpOperand(st);
		barriers[i + 1] = barriers[i] + (jumpOp >= 0
			|| (st->op >= OP_CALL0 && st->op <= OP_CALL8)
			|| st->op == OP_RETURN || st->op == OP_DONE);
		if (jumpOp < 0)
		{
			continue;
		}
		t = i + (jumpOp == 0 ? st->a : jumpOp == 1 ? st->b : st->c);
		if (t < 0)
		{
			t = 0;
		}
		if (t > count)
		{
			t = count;
		}
		isTarget[t] = 1;
	}
	targets[0] = 0;
	for (i = 0; i <= count; i++)
	{
		targets[i + 1] = targets[i] + isTarget[i];
	}

	for (w = 0; w < words; w++)
	{
		firstRef[w] = count;
		lastRef[w] = -1;
		cellOf[w] = -1;
		newOfs[w] = 0;
	}
	for (i = 0; i < count; i++)
	{
		st = &statements[first + i];
		jumpOp = PR_JumpOperand(st);
		operand[0] = &st->a;
		operand[1] = &st->b;
		operand[2] = &st->c;
		for (n = 0; n < 3; n++)
		{
			o = *operand[n];
			if (n == jumpOp || o < start || o >= end)
			{
				continue;
			}
			w = o - start;
			if (i < firstRef[w])
			{
				firstRef[w] = i;
			}
			if (i > lastRef[w])
			{
				lastRef[w] = i;
			}
		}
	}

	for (i = 0; i < NumTemps; i++)
	{
		lo = count;
		hi = -1;
		for (j = 0; j < TempSize[i]; j++)
		{
			w = TempOfs[i] - start + j;
			if (firstRef[w] < lo)
			{
				lo = firstRef[w];
			}
			if (lastRef[w] > hi)
			{
				hi = lastRef[w];
			}
		}
		tLo[i] = lo;
		tHi[i] = hi;
		order[i] = i;
	}
	SortLo = tLo;
	qsort(order, NumTemps, sizeof(int), PR_CompareLo);

	// First fit, in order of first reference.  Until the layout below,
	// newOfs[w] is 1 for each word leaving the function.
	for (k = 0; k < NumTemps; k++)
	{
		i = order[k];
		lo = tLo[i];
		hi = tHi[i];
		w = TempOfs[i] - start;
		if (hi < 0)
		{
			for (j = 0; j < TempSize[i]; j++)
			{
				newOfs[w + j] = 1;
			}
			continue;
		}
		if (!PR_WritesTemp(&statements[first + lo], TempOfs[i], TempSize[i])
			|| (hi > lo + 1 && barriers[hi] - barriers[lo + 1] > 0)
			|| targets[hi + 1] - targets[lo + 1] > 0)
		{
			OwnTemps++;
			continue;
		}
		for (cell = 0; ; cell++)
		{
			for (j = 0; j < TempSize[i]; j++)
			{
				if (cell + j < PoolBusyMax && PoolBusy[cell + j] >= lo)
				{
					break;
				}
			}
			if (j == TempSize[i])
			{
				break;
			}
		}
		while (cell + TempSize[i] > PoolBusyMax)
		{
			n = PoolBusyMax ? PoolBusyMax * 2 : 256;
			PoolBusy = (int *) realloc(PoolBusy, n * sizeof(int));
			if (PoolBusy == NULL)
			{
				COM_Error("%s: out of memory", __thisfunc__);
			}
			for (j = PoolBusyMax; j < n; j++)
			{
				PoolBusy[j] = -1;
			}
			PoolBusyMax = n;
		}
		for (j = 0; j < TempSize[i]; j++)
		{
			PoolBusy[cell + j] = hi;
			cellOf[w + j] = cell + j;
			newOfs[w + j] = 1;
		}
		if (cell + TempSize[i] > PoolSize)
		{
			PoolSize = cell + TempSize[i];
		}
		PooledTemps++;
	}
	for (j = 0; j < PoolBusyMax; j++)
	{
		PoolBusy[j] = -1;
	}

	// The new layout: the words that stay, in their old order.
	kept = 0;
	for (w = 0; w < words; w++)
	{
		newOfs[w] = newOfs[w] ? -1 : start + kept++;
	}

	for (i = 0; i < count; i++)
	{
		st = &statements[first + i];
		jumpOp = PR_JumpOperand(st);
		operand[0] = &st->a;
		operand[1] = &st->b;
		operand[2] = &st->c;
		for (n = 0; n < 3; n++)
		{
			o = *operand[n];
			if (n == jumpOp || o < start || o >= end)
			{
				continue;
			}
			w = o - start;
			if (newOfs[w] >= 0)
			{
				*operand[n] = newOfs[w];
			}
			else if (cellOf[w] >= 0)
			{
				*operand[n] = POOL_OFS + cellOf[w];
			}
			else
			{
				COM_Error("%s: lost a temporary", __thisfunc__);
			}
		}
	}

	for (d = pr.def_head.next; d != NULL; d = d->next)
	{
		if (d->ofs >= start && d->ofs < end)
		{
			if (newOfs[d->ofs - start] < 0)
			{
				COM_Error("%s: %s is in a temporary", __thisfunc__,
					d->name);
			}
			d->ofs = newOfs[d->ofs - start];
		}
	}

	// newOfs[w] <= start + w, so moving from the bottom up overwrites only
	// words already moved.
	for (w = 0; w < words; w++)
	{
		if (newOfs[w] >= 0)
		{
			pr_globals[newOfs[w]] = pr_globals[start + w];
			pr_global_defs[newOfs[w]] = pr_global_defs[start + w];
		}
	}
	for (o = start + kept; o < end; o++)
	{
		pr_globals[o] = 0;
		pr_global_defs[o] = NULL;
	}

	// locals_end is one past the last local's last word.
	if (locals_end > start && locals_end <= end)
	{
		n = 0;
		for (w = 0; w < locals_end - start; w++)
		{
			n += newOfs[w] >= 0;
		}
		locals_end = start + n;
	}

	// PR_SaveAcrossCalls sees only the temporaries left.
	n = 0;
	for (i = 0; i < NumTemps; i++)
	{
		w = TempOfs[i] - start;
		if (newOfs[w] >= 0)
		{
			TempOfs[n] = newOfs[w];
			TempSize[n] = TempSize[i];
			n++;
		}
	}
	NumTemps = n;
	numpr_globals = start + kept;

	free(barriers);
	free(targets);
	free(isTarget);
	free(firstRef);
	free(lastRef);
	free(newOfs);
	free(cellOf);
	free(tLo);
	free(tHi);
	free(order);
}

/*
============
PR_PlacePool

Called once every function is compiled: gives the temporary pool its
globals after everything else and points the pooled operands at them.
ReserveGlobalTail pads past it later, for a RETURN of its top word.
============
*/
void PR_PlacePool (qboolean quiet)
{
	int	i, n, o, base, jumpOp;
	dstatement_t	*st;
	int	*operand[3];

	base = numpr_globals;
	if (base + PoolSize > MAX_REGS)
	{
		COM_Error("%s: no room for %d pooled temporaries", __thisfunc__,
			PoolSize);
	}
	for (i = 0; i < numstatements; i++)
	{
		st = &statements[i];
		jumpOp = PR_JumpOperand(st);
		operand[0] = &st->a;
		operand[1] = &st->b;
		operand[2] = &st->c;
		for (n = 0; n < 3; n++)
		{
			o = *operand[n];
			if (n == jumpOp || o < POOL_OFS)
			{
				continue;
			}
			if (o - POOL_OFS >= PoolSize)
			{
				COM_Error("%s: bad pool operand", __thisfunc__);
			}
			*operand[n] = base + o - POOL_OFS;
		}
	}
	numpr_globals += PoolSize;
	if (!quiet)
	{
		printf("    temporaries: %d in %d shared globals, %d with their own\n",
			PooledTemps, PoolSize, OwnTemps);
	}
}

/*
============
PR_WritesReturn

True if a statement from `first` on overwrites OFS_RETURN: a call, or one
of the random opcodes, which leave their value there too.  With
`callsOnly`, true only for a call, which can also overwrite every OFS_PARM
global (the callee's own calls write them).
============
*/
static qboolean PR_WritesReturn (int first, qboolean callsOnly)
{
	int		i, op;

	for (i = first; i < numstatements; i++)
	{
		op = statements[i].op;
		if (op >= OP_CALL0 && op <= OP_CALL8)
			return true;
		if (!callsOnly && op >= OP_RAND0 && op <= OP_RANDV2)
			return true;
	}
	return false;
}

/*
============
PR_WritesVar

True if a statement from `first` on may write any of the `size` words at
`ofs`, a named variable: a call, which can write any global, or a store or
non-pointer compound assignment to one of those words.  No other
statement writes a named variable; their results go to new temporaries.
============
*/
static qboolean PR_WritesVar (int first, int ofs, int size)
{
	int		i, n;
	const opcode_t	*op;

	for (i = first; i < numstatements; i++)
	{
		if (statements[i].op >= OP_CALL0 && statements[i].op <= OP_CALL8)
			return true;
		op = &pr_opcodes[statements[i].op];
		if (!op->right_associative || op->type_a == &def_pointer)
			continue;
		n = type_size[op->type_c->type->type];
		if (statements[i].b < ofs + size && ofs < statements[i].b + n)
			return true;
	}
	return false;
}

/*
============
PR_KeepReturn

`e` is an operand whose code ended at statement `end` and which has to
survive the code emitted since then for a later operand (GitHub #731).  If
`e` is a call's result, still in OFS_RETURN, and that code overwrote
OFS_RETURN, copy it into a new temporary at `end`, ahead of the code that
overwrote it.  `end` lies inside the expression being parsed, so no jump
or patch pointer has been taken past it yet and the statements after it
can move up by one.  `type` is e's type as it was at `end`: def_ret's type
belongs to the latest call.  Only a copy that is needed is emitted, so code
without two calls in one expression compiles exactly as before.

The value of an assignment such as "x = g" or "g += 2" is the variable it
wrote (PR_AssignedValue).  If the code since `end` may write that variable
again, as in "f(x = g, change())" or "f(g += 2, g = 9)", the value is
copied out at `end` the same way (#782).  A plain variable operand is not:
it is read where it is used (#777).
============
*/
static def_t *PR_KeepReturn (def_t *e, type_t *type, int end)
{
	def_t	*t;
	int	op, src;

	if (e->assignedValue)
	{
		if (!PR_WritesVar(end, e->ofs, type_size[e->type->type]))
			return e;
		type = e->type;
		src = e->ofs;
	}
	else
	{
		if (e != &def_ret || type->type == ev_void || !PR_WritesReturn(end, false))
			return e;
		src = OFS_RETURN;
	}

	switch (type->type)
	{
	case ev_string:		op = OP_STORE_S;	break;
	case ev_vector:		op = OP_STORE_V;	break;
	case ev_entity:		op = OP_STORE_ENT;	break;
	case ev_field:		op = OP_STORE_FLD;	break;
	case ev_function:	op = OP_STORE_FNC;	break;
	case ev_pointer:	op = OP_STORE_ENT;	break;
	default:		op = OP_STORE_F;	break;
	}
	if (numstatements >= MAX_STATEMENTS)
		COM_Error ("%s: MAX_STATEMENTS", __thisfunc__);
	t = PR_NewTemp (type);
	memmove (&statements[end+1], &statements[end],
		 (numstatements-end) * sizeof(statements[0]));
	memmove (&statement_linenums[end+1], &statement_linenums[end],
		 (numstatements-end) * sizeof(statement_linenums[0]));
	numstatements++;
	statements[end].op = op;
	statements[end].a = src;
	statements[end].b = t->ofs;
	statements[end].c = 0;
	statement_linenums[end] = statement_linenums[end-1];
	return t;
}

/*
============
PR_ParseImmediate

Looks for a preexisting constant
============
*/
static def_t *PR_ParseImmediate (void)
{
	def_t	*cn;

	// check for a constant with the same value
	for (cn = pr.def_head.next; cn; cn = cn->next)
	{
		if (!cn->initialized)
			continue;
		if (cn->type != pr_immediate_type)
			continue;
		// A string literal may share only an immediate, never a named
		// variable initialised with the same text: "S = \"zz\";" would
		// change every later "ab".  Floats and vectors still share named
		// constants, as before.
		if (pr_immediate_type == &type_string
				&& strcmp(cn->name, IMMEDIATE_NAME))
			continue;
		if (pr_immediate_type == &type_string)
		{
			if (!strcmp(G_STRING(cn->ofs), pr_immediate_string))
			{
				PR_Lex ();
				return cn;
			}
		}
		else if (pr_immediate_type == &type_float)
		{
			if ( G_FLOAT(cn->ofs) == pr_immediate._float )
			{
				PR_Lex ();
				return cn;
			}
		}
		else if	(pr_immediate_type == &type_vector)
		{
			if ((G_FLOAT(cn->ofs) == pr_immediate.vector[0]) &&
			    (G_FLOAT(cn->ofs+1) == pr_immediate.vector[1]) &&
			    (G_FLOAT(cn->ofs+2) == pr_immediate.vector[2]))
			{
				PR_Lex ();
				return cn;
			}
		}
		else
			PR_ParseError ("weird immediate type");
	}

	// allocate a new one
	cn = (def_t *) SafeMalloc (sizeof(def_t));
	cn->next = NULL;

	pr.def_tail->next = cn;
	pr.def_tail = cn;

	cn->search_next = pr.search;
	pr.search = cn;

	cn->type = pr_immediate_type;
	cn->name = IMMEDIATE_NAME;
	cn->initialized = 1;
	cn->scope = NULL;		// always share immediates

	// copy the immediate to the global area
	PR_CheckRegisters (type_size[pr_immediate_type->type]);
	cn->ofs = numpr_globals;
	pr_global_defs[cn->ofs] = cn;
	numpr_globals += type_size[pr_immediate_type->type];
	if (pr_immediate_type == &type_string)
		pr_immediate.string = CopyString (pr_immediate_string);

	memcpy (pr_globals + cn->ofs, &pr_immediate, 4*type_size[pr_immediate_type->type]);

	PR_Lex ();

	return cn;
}

static void PrecacheSound (def_t *e, int ch)
{
	char	*n;
	int		i;

	if (!e->ofs)
		return;
	n = G_STRING(e->ofs);
	for (i = 0; i < numsounds; i++)
	{
		if (!strcmp(n, precache_sounds[i]))
			return;
	}
	if (numsounds == MAX_SOUNDS)
		COM_Error ("%s: numsounds == MAX_SOUNDS", __thisfunc__);
	strcpy (precache_sounds[i], n);
	if (ch >= '1'  && ch <= '9')
		precache_sounds_block[i] = ch - '0';
	else
		precache_sounds_block[i] = 1;
	numsounds++;
}

static void PrecacheModel (def_t *e, int ch)
{
	char	*n;
	int		i;

	if (!e->ofs)
		return;
	n = G_STRING(e->ofs);
	for (i = 0; i < nummodels; i++)
		if (!strcmp(n, precache_models[i]))
			return;
	if (nummodels == MAX_MODELS)
		COM_Error ("%s: nummodels == MAX_MODELS", __thisfunc__);
	strcpy (precache_models[i], n);
	if (ch >= '1' && ch <= '9')
		precache_models_block[i] = ch - '0';
	else
		precache_models_block[i] = 1;
	nummodels++;
}

static void PrecacheFile (def_t *e, int ch)
{
	char	*n;
	int		i;

	if (!e->ofs)
		return;
	n = G_STRING(e->ofs);
	for (i = 0; i < numfiles; i++)
	{
		if (!strcmp(n, precache_files[i]))
			return;
	}
	if (numfiles == MAX_FILES)
		COM_Error ("%s: numfiles == MAX_FILES", __thisfunc__);
	strcpy (precache_files[i], n);
	if (ch >= '1' && ch <= '9')
		precache_files_block[i] = ch - '0';
	else
		precache_files_block[i] = 1;
	numfiles++;
}

/*
============
PR_ParseFunctionCall
============
*/
static def_t *PR_ParseFunctionCall (def_t *func)
{
	def_t		*e, *a1 = NULL, *a2 = NULL, *kept;
	int			arg, i, j;
	int			argStart;
	type_t		*t;
	dstatement_t	*statement = NULL;
	type_t		*argTypes[2];
	int			argEnds[2];
	/* Arguments from the third on are stored into OFS_PARMn as soon as
	 * they are parsed.  A call in a later argument overwrites those
	 * globals, so then the store goes to parmTemps[n] instead, and is
	 * copied into OFS_PARMn just before this call. */
	int			parmStores[MAX_PARMS];
	int			parmOps[MAX_PARMS];
	def_t		*parmTemps[MAX_PARMS];
	int			funcEnd;

	funcEnd = numstatements;
	t = func->type;

	if (t->type != ev_function)
		PR_ParseError ("not a function");

	// copy the arguments to the global parameter variables
	arg = 0;
	if (!PR_Check(")"))
	{
		do
		{
			if (t->num_parms != -1 && arg >= t->num_parms)
				PR_ParseError ("too many parameters");
			if (arg >= MAX_PARMS)
				PR_ParseError ("More than eight parameters");
			argStart = numstatements;
			e = PR_Expression (TOP_PRIORITY);

		// move earlier arguments out of the way of this one's calls; the
		// stores are redirected first: they lie past argEnds[], and
		// PR_KeepReturn inserts statements there
			if (PR_WritesReturn (argStart, true))
			{
				for (i = 2; i < arg; i++)
				{
					if (parmTemps[i] == NULL)
					{
						parmTemps[i] = PR_NewTemp (parmOps[i] == OP_STORE_V ?
								&type_vector : &type_float);
						statements[parmStores[i]].b = parmTemps[i]->ofs;
					}
				}
			}
			for (i = (arg < 2 ? arg : 2) - 1; i >= 0; i--)
			{
				kept = PR_KeepReturn (i ? a2 : a1, argTypes[i], argEnds[i]);
				if (kept == (i ? a2 : a1))
					continue;
			// a copy went in at argEnds[i]: what follows it moved
				if (i)
					a2 = kept;
				else
					a1 = kept;
				for (j = i + 1; j < arg; j++)
				{
					if (j < 2)
						argEnds[j]++;
					else
						parmStores[j]++;
				}
			}
			if (arg == 0 && func->name)
			{
			// save information for model and sound caching
				if (!strncmp(func->name,"precache_sound", 14))
					PrecacheSound (e, func->name[14]);
				else if (!strncmp(func->name,"precache_model", 14))
					PrecacheModel (e, func->name[14]);
				else if (!strncmp(func->name,"precache_file", 13))
					PrecacheFile (e, func->name[13]);
			}

			if (t->num_parms != -1 && (e->type != t->parm_types[arg]))
				PR_ParseError ("type mismatch on parm %i", arg);
		// a vector copy will copy everything
			def_parms[arg].type = t->parm_types[arg];
			if (arg < 2)
			{
				if (arg == 0)
					a1 = e;
				else
					a2 = e;
				argTypes[arg] = e->type;
				argEnds[arg] = numstatements;
			}
			else
			{
				parmOps[arg] = (e->type->type == ev_vector) ? OP_STORE_V : OP_STORE_F;
				parmStores[arg] = numstatements;
				parmTemps[arg] = NULL;
				PR_Statement (&pr_opcodes[parmOps[arg]], e, &def_parms[arg]);
			}
			arg++;
		} while (PR_Check (","));

		if (t->num_parms != -1 && arg != t->num_parms)
			PR_ParseError ("too few parameters");
		PR_Expect (")");
	}

	if (arg > 8)
		PR_ParseError ("More than eight parameters");

	for (i = 2; i < arg; i++)
	{
		if (parmTemps[i] != NULL)
			PR_Statement (&pr_opcodes[parmOps[i]], parmTemps[i], &def_parms[i]);
	}

// the call statement reads the function when it runs, after the arguments:
// "(f = g)(change())" must call what was assigned (#782); only an
// assignment's value, the rest is as before
	if (func->assignedValue)
		func = PR_KeepReturn (func, func->type, funcEnd);

	if (numstatements >= MAX_STATEMENTS)
		COM_Error ("%s: MAX_STATEMENTS", __thisfunc__);
	statement = &statements[numstatements];
	numstatements++;

	statement_linenums[statement-statements] = pr_source_line;
	statement->op = OP_CALL0 + arg;
	statement->a = func ? func->ofs : 0;
	statement->b = a1 ? a1->ofs : 0;
	statement->c = a2 ? a2->ofs : 0;

//	PR_Statement (&pr_opcodes[OP_CALL0+arg], func, NULL);

	def_ret.type = t->aux_type;
	return &def_ret;
}

/*
=============
PR_ParseRandom
=============
*/
static def_t *PR_ParseRandom (void)
{
	def_t		*e = NULL, *e2 = NULL;
	type_t		*type1;
	int			end1;

	PR_Expect("(");

	if (PR_Check(")"))
	{
		PR_Statement (&pr_opcodes[OP_RAND0], NULL, NULL);
		def_ret.type = def_float.type;
		return &def_ret;
	}
	else
	{
		e = PR_Expression (TOP_PRIORITY);
		if (PR_Check(","))
		{
			end1 = numstatements;
			type1 = e->type;
			e2 = PR_Expression (TOP_PRIORITY);
			e = PR_KeepReturn (e, type1, end1);
			PR_Expect(")");
			if (e->type == e2->type)
			{
				if (e->type == def_float.type)
					PR_Statement (&pr_opcodes[OP_RAND2], e, e2);
				else if (e->type == def_vector.type)
					PR_Statement (&pr_opcodes[OP_RANDV2], e, e2);
				def_ret.type = e2->type;
				return &def_ret;
			}
		}
		else
		{
			PR_Expect(")");
			if (e->type == def_float.type)
				PR_Statement (&pr_opcodes[OP_RAND1], e, NULL);
			else if (e->type == def_vector.type)
				PR_Statement (&pr_opcodes[OP_RANDV1], e, NULL);
			def_ret.type = e->type;
			return &def_ret;
		}
	}

	PR_ParseError ("type mismatch on random");
	return NULL; /* silence compiler */
}

/*
============
PR_ParseValue

Returns the global ofs for the current token
============
*/
static def_t *PR_ParseValue (void)
{
	def_t		*d;
	const char	*name;

	// if the token is an immediate, allocate a constant for it
	if (pr_token_type == tt_immediate)
		return PR_ParseImmediate ();

	name = PR_ParseName ();

	// look through the defs
	d = PR_GetDef (NULL, name, pr_scope, false);
	if (!d)
		PR_ParseError ("Unknown value \"%s\"", name);
	return d;
}

/*
============
PR_Term
============
*/
static def_t *PR_Term (void)
{
	def_t	*e, *e2;
	etype_t	t;

	if (PR_Check ("!"))
	{
		e = PR_Expression (NOT_PRIORITY);
		t = e->type->type;
		if (t == ev_float)
			e2 = PR_Statement (&pr_opcodes[OP_NOT_F], e, NULL);
		else if (t == ev_string)
			e2 = PR_Statement (&pr_opcodes[OP_NOT_S], e, NULL);
		else if (t == ev_entity)
			e2 = PR_Statement (&pr_opcodes[OP_NOT_ENT], e, NULL);
		else if (t == ev_vector)
			e2 = PR_Statement (&pr_opcodes[OP_NOT_V], e, NULL);
		else if (t == ev_function)
			e2 = PR_Statement (&pr_opcodes[OP_NOT_FNC], e, NULL);
		else
		{
			e2 = NULL;	// shut up compiler warning;
			PR_ParseError ("type mismatch for !");
		}
		return e2;
	}

	if (PR_Check ("("))
	{
		e = PR_Expression (TOP_PRIORITY);
		PR_Expect (")");
		return e;
	}

	return PR_ParseValue ();
}

/*
============
PR_AddressOf

Makes `e` an assignment's target.  A field read such as "e.health" is an
OP_LOAD_* into a new temporary; as a target, that statement becomes
OP_ADDRESS and the temporary a pointer to the field.  Only when `e` is
that statement's result: in "two(ent.health, x = inc(0))" the first
argument's load was still the last statement when "x" was parsed, so the
store went through it into ent.health, and x became a pointer (#782, from
jsHexen2-hcc aa31e2f).  The pointer type is one per field type rather than
def_pointer's, whose field type a field assignment nested in the right
side, as in "e.v = (e.f = 2) * '1 2 3'", replaced before the outer store's
type check.
============
*/
static def_t *PR_AddressOf (def_t *e)
{
	dstatement_t	*s;
	type_t		pointer;

	s = &statements[numstatements-1];
	if ((unsigned int)(s->op - OP_LOAD_F) < 6 && e->name == NULL
		&& s->c == e->ofs)
	{
		memset (&pointer, 0, sizeof(pointer));
		pointer.type = ev_pointer;
		pointer.aux_type = e->type;
		s->op = OP_ADDRESS;
		e->type = PR_FindType (&pointer);
	}
	return e;
}

/*
============
PR_AssignedValue

`e` is what PR_Statement returned for an assignment, and the value of the
assignment expression: the source of a plain one ("x = g" gives g), the
target of a non-pointer compound one ("g += 2" gives g), or a new
temporary.  A named variable holds that value only until something writes
it again, so it is returned as a copy of its def marked assignedValue,
which PR_KeepReturn saves to a temporary if the code before the value is
used may write the variable (#782).  The copy's ofs, type and name are
the variable's, so the code is the same until a save is needed.
============
*/
static def_t *PR_AssignedValue (def_t *e)
{
	def_t	*v;

	if (e == NULL || e == &def_ret || e->name == NULL
		|| !strcmp(e->name, IMMEDIATE_NAME))
		return e;
	v = (def_t *) SafeMalloc (sizeof(def_t));
	*v = *e;
	v->next = NULL;
	v->search_next = NULL;
	v->assignedValue = true;
	return v;
}

/*
==============
PR_Expression
==============
*/
static def_t *PR_Expression (int priority)
{
	opcode_t	*op, *oldop;
	def_t		*e, *e2;
	etype_t		type_a, type_b, type_c;
	type_t		*leftType;
	int			leftEnd;

	if (priority == 0)
		return PR_Term ();
	if (priority == 1 && PR_Check ("random"))
		return PR_ParseRandom();

	e = PR_Expression (priority-1);

	while (1)
	{
		if (priority == 1 && PR_Check ("("))
			return PR_ParseFunctionCall (e);

		for (op = pr_opcodes; op->name; op++)
		{
			if (op->priority != priority)
				continue;
			if (!PR_Check (op->name))
				continue;
			if ( op->right_associative )
			{
				e = PR_AddressOf (e);
				e2 = PR_Expression (priority);
			}
			else
			{
				if (((op - pr_opcodes) >= OP_RAND0) && ((op - pr_opcodes) <= OP_RAND2))
				{
					leftEnd = numstatements;
					leftType = e->type;
					e2 = PR_Expression (priority);
					e = PR_KeepReturn (e, leftType, leftEnd);
				//	printf("finding e2 %s %dright assoc %d\n", e2 ? e2->name : "???", e2 ? e2->type->type : -1, priority);
					PR_Statement (op, e, e2);
				//	printf("tryying to write %d rand to ofs 1 e:%s e2: %s\n", priority, e ? e->name : "??", e2 ? e2->name : "??");
					def_ret.type = e->type;
					return &def_ret;
				}
				else if (((op - pr_opcodes) >= OP_RANDV0) && ((op - pr_opcodes) <= OP_RANDV2))
				{
					leftEnd = numstatements;
					leftType = e->type;
					e2 = PR_Expression (priority);
					e = PR_KeepReturn (e, leftType, leftEnd);
				//	printf("finding e2 %s %dright assoc %d\n", e2 ? e2->name: "???", e2 ? e2->type->type : -1, priority);
					PR_Statement (op, e, e2);
				//	printf("tryying to write %d rand to ofs 1 e:%s e2: %s\n", priority, e ? e->name : "??", e2 ? e2->name: "??");
					def_ret.type = e->type;
					return &def_ret;
				}
				leftEnd = numstatements;
				leftType = e->type;
				e2 = PR_Expression (priority-1);
				e = PR_KeepReturn (e, leftType, leftEnd);
			}

		// type check
			type_a = e->type->type;
			type_b = e2->type->type;

			if (op->name[0] == '.')// field access gets type from field
			{
				if (e2->type->aux_type)
					type_c = e2->type->aux_type->type;
				else
					type_c = ev_bad;	// not a field
			}
			else
				type_c = ev_void;

			oldop = op;
			while ( type_a != op->type_a->type->type ||
				type_b != op->type_b->type->type ||
				(type_c != ev_void && type_c != op->type_c->type->type))
			{
				op++;
				if (!op->name || strcmp (op->name , oldop->name))
				{
					op--;
					printf("op : %s(%ld) a: %s b: %s\n",
						op->name, (long)(op - pr_opcodes), e->name, e2->name);
					printf("a: %d %d b: %d %d c: %d %d\n",
						type_a, op->type_a->type->type,
						type_b, op->type_b->type->type,
						type_c, op->type_c->type->type);
					PR_ParseError ("type mismatch for %s here", oldop->name);
				}
			}

			if (type_a == ev_pointer && type_b != e->type->aux_type->type)
				PR_ParseError ("type mismatch for %s", op->name);

			if (op->right_associative)
				e = PR_AssignedValue (PR_Statement (op, e2, e));
			else
				e = PR_Statement (op, e, e2);

			if (type_c != ev_void)	// field access gets type from field
				e->type = e2->type->aux_type;

			break;
		}
		if (!op->name)
			break;	// next token isn't at this priority level
	}

	return e;
}

/*
============
PR_ParseStatement

============
*/
static void PR_ParseStatement (void)
{
	def_t			*e = NULL, *e2 = NULL;
	dstatement_t	*patch1, *patch2;

	if (PR_Check ("{"))
	{
		do
		{
			PR_ParseStatement ();
		} while (!PR_Check ("}"));

		return;
	}

	if (PR_Check("return"))
	{
		if (PR_Check (";"))
		{
			PR_Statement (&pr_opcodes[OP_RETURN], NULL, NULL);
			return;
		}
		e = PR_Expression (TOP_PRIORITY);
	//	printf("%s return type %d wants %d\n", pr_scope->name, e->type->type, pr_scope->type->aux_type->type);
		if (e->type->type != pr_scope->type->aux_type->type)
			PR_ParseError ("type mismatch on return for %s, expected %d found %d",
						pr_scope->name, pr_scope->type->aux_type->type, e->type->type);
		PR_Expect (";");
		PR_Statement (&pr_opcodes[OP_RETURN], e, NULL);
		return;
	}

	if (PR_Check("while"))
	{
		PR_Expect ("(");
		patch2 = &statements[numstatements];
		e = PR_Expression (TOP_PRIORITY);
		PR_Expect (")");
		patch1 = &statements[numstatements];
		PR_Statement (&pr_opcodes[OP_IFNOT], e, NULL);
		PR_ParseStatement ();
		junkdef.ofs = patch2 - &statements[numstatements];
		PR_Statement (&pr_opcodes[OP_GOTO], &junkdef, NULL);
		patch1->b = &statements[numstatements] - patch1;
		return;
	}

	if (PR_Check("do"))
	{
		patch1 = &statements[numstatements];
		PR_ParseStatement ();
		PR_Expect ("while");
		PR_Expect ("(");
		e = PR_Expression (TOP_PRIORITY);
		PR_Expect (")");
		PR_Expect (";");
		junkdef.ofs = patch1 - &statements[numstatements];
		PR_Statement (&pr_opcodes[OP_IF], e, &junkdef);
		return;
	}

	if (PR_Check("local"))
	{
		PR_ParseDefs ();
		locals_end = numpr_globals;
		return;
	}

	/*
	if (PR_Check("random"))
	{
		PR_Expect ("(");
		if (PR_Check(")"))
		{
			PR_Expect(";");
			PR_Statement (&pr_opcodes[OP_RAND0], NULL, NULL);
			return;
		}
		else
		{
			e = PR_Expression (TOP_PRIORITY);
			if (PR_Check(")"))
			{
				PR_Expect(";");
				PR_Statement (&pr_opcodes[OP_RAND1], e, NULL);
				return;
			}
			else
			{
				PR_Expect(",");
				e2 = PR_Expression (TOP_PRIORITY);
				PR_Expect(")");
				PR_Expect(";");
				PR_Statement (&pr_opcodes[OP_RAND2], e, e2);
				return;
			}
		}

		return;
	}
	*/

	if (PR_Check("AdvanceThinkTime"))
	{
		PR_Expect ("(");
		e = PR_Expression (TOP_PRIORITY);
		if (e->type->type != ev_entity)
			PR_ParseError ("type mismatch for %s", e->name);
		PR_Expect (",");
		e2 = PR_Expression (TOP_PRIORITY);
		if (e2->type->type != ev_float)
			PR_ParseError ("type mismatch for %s", e2->name);
		PR_Expect (")");
		PR_Expect (";");
		PR_Statement (&pr_opcodes[OP_THINKTIME], e, e2);
		return;
	}

	if (PR_Check("AdvanceFrame"))
	{
		PR_Expect ("(");
		e = PR_Expression (TOP_PRIORITY);
		if (e->type->type != ev_float)
			PR_ParseError ("type mismatch for %s", e->name);
		PR_Expect (",");
		e2 = PR_Expression (TOP_PRIORITY);
		if (e2->type->type != ev_float)
			PR_ParseError ("type mismatch for %s", e2->name);
		PR_Expect (")");
		PR_Expect (";");
		PR_Statement (&pr_opcodes[OP_CSTATE], e, e2);
		return;
	}

	if (PR_Check("if"))
	{
		PR_Expect ("(");
		e = PR_Expression (TOP_PRIORITY);
		PR_Expect (")");

		patch1 = &statements[numstatements];
		PR_Statement (&pr_opcodes[OP_IFNOT], e, NULL);

		PR_ParseStatement ();

		if (PR_Check ("else"))
		{
			patch2 = &statements[numstatements];
			PR_Statement (&pr_opcodes[OP_GOTO], NULL, NULL);
			patch1->b = &statements[numstatements] - patch1;
			PR_ParseStatement ();
			patch2->a = &statements[numstatements] - patch2;
		}
		else
			patch1->b = &statements[numstatements] - patch1;

		return;
	}

	PR_Expression (TOP_PRIORITY);
	PR_Expect (";");
}


/*
==============
PR_ParseState

States are special functions made for convenience.  They automatically
set frame, nextthink (implicitly), and think (allowing forward definitions).

// void() name = [framenum, nextthink] {code}
// expands to:
// function void name ()
// {
//		self.frame=framenum;
//		self.nextthink = time + 0.1;
//		self.think = nextthink
//		<code>
// };
==============
*/
static void PR_ParseState (void)
{
	const char	*name;
	def_t	*s1, *def;

	if (pr_token_type != tt_immediate || pr_immediate_type != &type_float)
		PR_ParseError ("state frame must be a number");
	s1 = PR_ParseImmediate ();

	PR_Expect (",");

	name = PR_ParseName ();
	def = PR_GetDef (&type_function, name, NULL, true);

	PR_Expect ("]");

	PR_Statement (&pr_opcodes[OP_STATE], s1, def);
}

/*
============
PR_ParseImmediateStatements

Parse a function body
============
*/
static function_t *PR_ParseImmediateStatements (type_t *type)
{
	int			i;
	function_t	*f;
	def_t		*defs[MAX_PARMS];
	int			start, numParms, end;
	int			parmSizes[MAX_PARMS];

	start = numpr_globals;
	NumTemps = 0;
	f = (function_t *) SafeMalloc (sizeof(function_t));

//
// check for builtin function definition #1, #2, etc
//
	if (PR_Check ("#"))
	{
		if (pr_token_type != tt_immediate
				|| pr_immediate_type != &type_float
				|| pr_immediate._float != (int)pr_immediate._float
				|| pr_immediate._float < 1)	// 0 is statement 0, not a builtin
			PR_ParseError ("Bad builtin immediate");
		f->builtin = (int)pr_immediate._float;
		PR_Lex ();
		return f;
	}

	f->builtin = 0;
//
// define the parms
//
	numParms = 0;
	for (i = 0; i < type->num_parms; i++)
	{
		parmSizes[numParms++] = type_size[type->parm_types[i]->type];
		defs[i] = PR_GetDef (type->parm_types[i], pr_parm_names[i], pr_scope, true);
		if (defs[i]->scope == NULL)
		{
			PR_WarnGlobalNamed (defs[i], "parameter");
			// EnterFunction copies argument i to the i'th slot from
			// parm_start whatever the name is.  Without a slot here every
			// later parameter read the argument before its own, and the
			// last copy landed on whatever global came next, such as the
			// next function's.
			PR_CheckRegisters (parmSizes[numParms - 1]);
			f->parm_ofs[i] = numpr_globals;
			numpr_globals += parmSizes[numParms - 1];
		}
		else
			f->parm_ofs[i] = defs[i]->ofs;
		if (i > 0 && f->parm_ofs[i] < f->parm_ofs[i-1])
			COM_Error ("bad parm order");
	}

	f->code = numstatements;

//
// check for a state opcode
//
	if (PR_Check ("["))
		PR_ParseState ();

//
// parse regular statements
//
	PR_Expect ("{");

	while (!PR_Check("}"))
		PR_ParseStatement ();

// emit an end of statements opcode
	PR_Statement (pr_opcodes, NULL, NULL);

	PR_ShareTemps (f->code, start);
	end = PR_SaveAcrossCalls (f->code, start, numParms, parmSizes);
	if (end > locals_end)
		locals_end = end;

	return f;
}

/*
============
PR_GetDef

If type is NULL, it will match any type
If allocate is true, a new def will be allocated if it can't be found
============
*/
def_t *PR_GetDef (type_t *type, const char *name, def_t *scope, qboolean allocate)
{
	def_t		*def, **old;
	char	element[MAX_NAME];
	qboolean	hidesGlobal;
	int		i;

	// A parameter or local of a field type (".float fld") is a new
	// variable holding a field offset, even when a field of that name
	// exists: taking the field for it wrote the argument into the field's
	// own global and read the field instead of the parameter.
	hidesGlobal = (scope != NULL && allocate && type != NULL
			&& type->type == ev_field);

	// see if the name is already in use
	old = &pr.search;
	for (def = *old; def; old = &def->search_next, def = *old)
	{
		if (!strcmp(def->name,name))
		{
			if (def->scope && def->scope != scope)
				continue;	// in a different function
			if (def->scope == NULL && hidesGlobal)
				continue;

			if (type && def->type != type)
				PR_ParseError ("Type mismatch on redeclaration of %s", name);

			// move to head of list to find fast next time
			*old = def->search_next;
			def->search_next = pr.search;
			pr.search = def;
			return def;
		}
	}

	if (!allocate)
		return NULL;

	// A .vector field parameter or local has no _x/_y/_z of its own, so
	// "e.name_x" would silently read a global name_x instead.
	if (hidesGlobal && type->aux_type->type == ev_vector)
	{
		sprintf (element, "%s_x", name);
		if (PR_GetDef (NULL, element, NULL, false) != NULL)
			PR_ParseError ("'%s' : a .vector parameter or local cannot "
				"share its name with %s, whose components would still "
				"name the global", name, element);
	}

	// A vector's three words are allocated one component at a time, and a
	// component name already in use allocated nothing: the vector then ran
	// one word into the next definition, and for a parameter every later
	// parameter moved a word.
	if (type->type == ev_vector || (type->type == ev_field && scope == NULL
			&& type->aux_type->type == ev_vector))
	{
		for (i = 0; i < 3; i++)
		{
			sprintf (element, "%s_%c", name, "xyz"[i]);
			if (PR_GetDef (NULL, element, scope, false) != NULL)
				PR_ParseError ("'%s' : %s is already declared, so the "
					"vector's components would not be its own", name,
					element);
		}
	}

	// allocate a new def
	def = (def_t *) SafeMalloc (sizeof(def_t));
	def->next = NULL;
	pr.def_tail->next = def;
	pr.def_tail = def;

	def->search_next = pr.search;
	pr.search = def;

	def->name = SafeStrdup(name);
	def->type = type;
	def->scope = scope;

	PR_CheckRegisters (type_size[type->type]);
	def->ofs = numpr_globals;
	pr_global_defs[numpr_globals] = def;

//
// make automatic defs for the vectors elements
// .origin can be accessed as .origin_x, .origin_y, and .origin_z
//
	if (type->type == ev_vector)
	{
		sprintf (element, "%s_x", name);
		PR_GetDef (&type_float, element, scope, true);

		sprintf (element, "%s_y", name);
		PR_GetDef (&type_float, element, scope, true);

		sprintf (element, "%s_z", name);
		PR_GetDef (&type_float, element, scope, true);
	}
	else
		numpr_globals += type_size[type->type];

	// Only a global declaration makes an entity field.  A field-typed
	// parameter or local got one too, unused, and its name in the progs.
	if (type->type == ev_field && scope == NULL)
	{
		*(int *)&pr_globals[def->ofs] = pr.size_fields;

		if (type->aux_type->type == ev_vector)
		{
			sprintf (element, "%s_x", name);
			PR_GetDef (&type_floatfield, element, scope, true);

			sprintf (element, "%s_y", name);
			PR_GetDef (&type_floatfield, element, scope, true);

			sprintf (element, "%s_z", name);
			PR_GetDef (&type_floatfield, element, scope, true);
		}
		else
			pr.size_fields += type_size[type->aux_type->type];
	}

	return def;
}

static void PR_InitArray (def_t *scope,int size)
{
	int		i;

	/* A repeated declaration may have reused an earlier allocation. */
	if (size > (numpr_globals - scope->ofs) / type_size[scope->type->type])
		PR_ParseError ("array initializer exceeds allocated globals");
	PR_Expect("{");
	for (i = 0; i < size; i++)
	{
		PR_Lex();
		if (pr_immediate_type->type != scope->type->type)
			PR_ParseError ("Type mismatch on redeclaration of %s", scope->name);
		if (pr_immediate_type == &type_string)
			pr_immediate.string = CopyString (pr_immediate_string);
		memcpy (pr_globals + scope->ofs + (i*type_size[pr_immediate_type->type]), &pr_immediate, 4*type_size[pr_immediate_type->type]);
		/*
		if (pr_immediate_type->type == ev_float)
			printf("%s[%d] = %f\n", scope->name, i, pr_immediate._float);
		if (pr_immediate_type->type == ev_vector)
			printf("%s[%d] = '%f %f %f'\n", scope->name, i, pr_immediate.vector[0], pr_immediate.vector[1], pr_immediate.vector[2]);
		*/
		if (!PR_Check(","))
			break;
		if (PR_Check("}"))
			return;
	}
	PR_Expect("}");
	printf("successfully read in %d array values\n", i+1);
}

static def_t *PR_AllocateArray (type_t *type, const char *name, def_t *scope, qboolean allocate, int size)
{
	def_t		*def, **old;
	char	element[MAX_NAME];

	// see if the name is already in use
	old = &pr.search;
	for (def = *old; def; old = &def->search_next, def = *old)
	{
		if (!strcmp(def->name, name))
		{
			if (def->scope && def->scope != scope)
				continue;	// in a different function

			if (type && def->type != type)
				PR_ParseError ("Type mismatch on redeclaration of %s", name);

			// move to head of list to find fast next time
			*old = def->search_next;
			def->search_next = pr.search;
			pr.search = def;
			return def;
		}
	}

	if (!allocate)
		return NULL;

	// allocate a new def
	def = (def_t *) SafeMalloc (sizeof(def_t));
	def->next = NULL;
	pr.def_tail->next = def;
	pr.def_tail = def;

	def->search_next = pr.search;
	pr.search = def;

	def->name = SafeStrdup(name);
	def->type = type;
	def->scope = scope;
	PR_CheckRegisters (size*type_size[type->type] + (size > 1));
	if (size > 1)
	{
		*(int *)&pr_globals[numpr_globals++] = size - 1;
	}
	def->ofs = numpr_globals;
	pr_global_defs[numpr_globals] = def;

//
// make automatic defs for the vectors elements
// .origin can be accessed as .origin_x, .origin_y, and .origin_z
//
	if (type->type == ev_vector && size < 2)
	{
		sprintf (element, "%s_x", name);
		PR_GetDef (&type_float, element, scope, true);

		sprintf (element, "%s_y", name);
		PR_GetDef (&type_float, element, scope, true);

		sprintf (element, "%s_z", name);
		PR_GetDef (&type_float, element, scope, true);
	}
	else
		numpr_globals += size*type_size[type->type];

	if (type->type == ev_field)
	{
		*(int *)&pr_globals[def->ofs] = pr.size_fields;

		if (type->aux_type->type == ev_vector && size < 2)
		{
			sprintf (element, "%s_x", name);
			PR_GetDef (&type_floatfield, element, scope, true);

			sprintf (element, "%s_y", name);
			PR_GetDef (&type_floatfield, element, scope, true);

			sprintf (element, "%s_z", name);
			PR_GetDef (&type_floatfield, element, scope, true);
		}
		else
			pr.size_fields += size*type_size[type->aux_type->type];
	}

	return def;
}

/*
================
PR_WarnGlobalNamed

A parameter or local named like a global of the same type is that global
(Raven's rule, kept so existing source compiles as before), so its
function reads and writes the global.  A parameter is worse: the engine
copies the argument to the function's own parameter slots, so the body
never sees it.
================
*/
static void PR_WarnGlobalNamed (const def_t *def, const char *what)
{
	PR_ParseWarning ("%s '%s' of %s is the global %s, not a %s of its own",
			what, def->name, pr_scope->name, def->name, what);
}

static def_t *PR_NewAliasDef (type_t *type, const char *name, gofs_t ofs)
{
	def_t	*def;

	def = (def_t *) SafeMalloc (sizeof(def_t));
	pr.def_tail->next = def;
	pr.def_tail = def;
	def->search_next = pr.search;
	pr.search = def;
	def->name = SafeStrdup (name);
	def->type = type;
	def->scope = pr_scope;
	def->ofs = ofs;
	def->alias = 1;
	return def;
}

/*
================
PR_ParseAlias

"type name alias other;" names other's storage, and a vector's or a
.vector's components name other's components.  It allocates nothing.
Making the alias with PR_GetDef and taking one global back left a .float
alias an entity field of its own, and a vector alias three component
globals of its own.
================
*/
static void PR_ParseAlias (type_t *type, const char *name)
{
	static const char	comp[3] = { 'x', 'y', 'z' };
	char	alias[MAX_NAME], element[MAX_NAME + 2];
	const char	*name2;
	type_t	*elemType;
	def_t	*def2, *elem, *old;
	int		i;

	strcpy (alias, name);	// PR_ParseName reuses its buffer
	if (type->type == ev_vector)
		elemType = &type_float;
	else if (type->type == ev_field && type->aux_type->type == ev_vector)
		elemType = &type_floatfield;
	else
		elemType = NULL;

	// Neither the alias nor, for a vector, its alias_x/_y/_z may name
	// something already declared here: the alias would take it over.
	for (i = -1; i < (elemType ? 3 : 0); i++)
	{
		if (i < 0)
			strcpy (element, alias);
		else
			sprintf (element, "%s_%c", alias, comp[i]);
		old = PR_GetDef (NULL, element, pr_scope, false);
		if (old && old->scope == pr_scope)
			PR_ParseError ("%s redeclared", element);
	}

	name2 = PR_ParseName ();
	def2 = PR_GetDef (type, name2, pr_scope, false);
	if (!def2)
		PR_ParseError ("can not alias %s to %s: %s is undeclared", alias, name2, name2);
	PR_NewAliasDef (type, alias, def2->ofs);

	if (!elemType)
		return;
	for (i = 0; i < 3; i++)
	{
		sprintf (element, "%s_%c", def2->name, comp[i]);
		elem = PR_GetDef (elemType, element, pr_scope, false);
		if (!elem)
			PR_ParseError ("can not alias %s to %s: %s is undeclared", alias, def2->name, element);
		sprintf (element, "%s_%c", alias, comp[i]);
		PR_NewAliasDef (elemType, element, elem->ofs);
	}
}

/*
================
PR_ParseDefs

Called at the outer layer and when a local statement is hit
================
*/
static void PR_ParseDefs (void)
{
	const char	*name;
	type_t		*type;
	def_t		*def;
	function_t	*f;
	dfunction_t	*df;
	int			i;
	int			locals_start;

	type = PR_ParseType ();

	if (pr_scope && type->type == ev_function)
		PR_ParseError ("Functions must be global");

	do
	{
		name = PR_ParseName ();
		if (PR_Check ("alias"))
		{
			PR_ParseAlias (type, name);
			break;
		}

		if (PR_Check("["))
		{
				int size;
				if (pr_scope && type->type == ev_field)
					PR_ParseError ("Field arrays must be global");
				if (pr_token_type != tt_immediate || pr_immediate_type != &type_float ||
				    !(pr_immediate._float >= 1 && pr_immediate._float <= MAX_REGS))
					PR_ParseError ("bad array size for %s", name);
				size = (int)pr_immediate._float;
				PR_Lex();
				def = PR_AllocateArray (type, name, pr_scope, true, size);
				def->initialized = 1;
			//	printf("\nfound brace for array init of %s as type %d making %d spaces\n",
			//		def->name, pr_immediate_type->type, (int)pr_immediate._float);
			//	getche();
				PR_Expect("]");
				if (PR_Check("="))
				{
					printf("initializing array\n");
					PR_InitArray (def, size);
				}
				break;
		}
		else
		{
			def = PR_GetDef (type, name, pr_scope, true);
			// A body or a value for an alias would land in the storage
			// of what it aliases.
			if (def->alias && def->scope == pr_scope)
				PR_ParseError ("%s redeclared: it is an alias", name);
			if (pr_scope && def->scope == NULL)
				PR_WarnGlobalNamed (def, "local");
		}

		// check for an initialization
		if (PR_Check ("="))
		{
			if (def->initialized)
				PR_ParseError ("%s redeclared", name);

			if (type->type == ev_function)
			{
				locals_start = locals_end = numpr_globals;
				pr_scope = def;
				f = PR_ParseImmediateStatements (type);
				pr_scope = NULL;
				if (numfunctions >= MAX_FUNCTIONS)
					COM_Error ("too many functions (maximum %d)", MAX_FUNCTIONS - 1);
				def->initialized = 1;
				G_FUNCTION(def->ofs) = numfunctions;
				f->def = def;

			// fill in the dfunction
				df = &functions[numfunctions];
				numfunctions++;
				if (f->builtin)
					df->first_statement = -f->builtin;
				else
					df->first_statement = f->code;
				df->s_name = CopyString (f->def->name);
				df->s_file = s_file;
				df->numparms =  f->def->type->num_parms;
				df->locals = locals_end - locals_start;
				df->parm_start = locals_start;
				for (i = 0; i < df->numparms; i++)
					df->parm_size[i] = type_size[f->def->type->parm_types[i]->type];

				continue;
			}
			else if (pr_immediate_type != type)
				PR_ParseError ("wrong immediate type for %s", name);

			def->initialized = 1;
		//	if (pr_immediate_type->type == ev_float)
		//		printf("init %s to %f

			// The lexer leaves a string's text in pr_immediate_string;
			// pr_immediate.string, which shares its bits with _float,
			// still held the last number parsed.
			if (type->type == ev_string)
				pr_immediate.string = CopyString (pr_immediate_string);
			PR_Lex ();
			memcpy (pr_globals + def->ofs, &pr_immediate, 4*type_size[pr_immediate_type->type]);
		//	printf("writing %s to %d type %d %d\n", def->name, def->ofs, pr_immediate_type->type, def->type->type);
		//	if (pr_immediate_type->type == ev_float)
		//		printf("%s = %f\n", def->name, pr_immediate._float);
		}

	} while (PR_Check (","));

	PR_Expect (";");
}

/*
============
PR_CompileFile

compiles the 0 terminated text, adding defintions to the pr structure
============
*/
qboolean PR_CompileFile (const char *string, const char *filename)
{
	PR_ClearGrabMacros ();	// clear the frame macros

	pr_file_p = string;
	s_file = CopyString (filename);

	pr_source_line = 0;

	PR_NewLine ();

	PR_Lex ();	// read first token

	while (pr_token_type != tt_eof)
	{
		if (setjmp(pr_parse_abort))
		{
			if (++pr_error_count > MAX_ERRORS)
				return false;
			PR_SkipToSemicolon ();
			if (pr_token_type == tt_eof)
				return false;
		}

		pr_scope = NULL;	// outside all functions

		PR_ParseDefs ();
	}

	return (pr_error_count == 0);
}
