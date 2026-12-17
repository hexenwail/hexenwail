/* comp.c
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

#include "q_stdinc.h"
#include "compiler.h"
#include "arch_def.h"
#include "cmdlib.h"
#include "crchash.h"
#include "hcc.h"

// MACROS ------------------------------------------------------------------

#define STRCMP(s1,s2) (((*s1)!=(*s2)) || strcmp(s1,s2))
#define STRNCMP(s1,s2,n) (((*s1)!=(*s2)) || strncmp(s1,s2,n))
#define MAX_ARRAY_ELEMENTS 1024
#define SPECIAL_ASSIGN_OP 500

// A pooled temporary's operand until CO_PlacePool knows where the pool is:
// past every global, so no range test mistakes it for one.
#define POOL_OFS MAX_REGS

// TYPES -------------------------------------------------------------------

struct hash_element
{
	struct hash_element *next;
	def_t *def;
};

// EXTERNAL FUNCTION PROTOTYPES --------------------------------------------

// PUBLIC FUNCTION PROTOTYPES ----------------------------------------------

// PRIVATE FUNCTION PROTOTYPES ---------------------------------------------

static void InitHashTable(void);
static void ParseUnion(void);
static type_t *ParseUnionType(void);
static void ParseFunctionDef(def_t *def, type_t *type);
static void ParseCStyleFunctionDef(const char *funcName, type_t *type);
static def_t *GetArrayDef(const char *name, type_t *type, int *elementCount);
static def_t *GetFieldArrayDef(const char *name, type_t *type, int *elementCount);
static int ParseArray(const char *name, type_t *type);
static def_t *NewVarDef(const char *name, type_t *type);
static function_t *ParseImmediateStatements(type_t *type);
static void ParseState(void);
static void WarnGlobalNamed(const def_t *def, const char *what);
static void RecordTemp(int ofs, int size);
static int SaveAcrossCalls(int first, int start, int numParms,
			   const int *parmSizes);
static void ShareTemps(int first, int start);

// EXTERNAL DATA DECLARATIONS ----------------------------------------------

// PRIVATE DATA DEFINITIONS ------------------------------------------------

static int FrameIndex;
static struct hash_element *HashTable[HASH_TABLE_SIZE];

// Temporaries allocated since the current function body began, in order.
static int TempOfs[MAX_REGS];
static int TempSize[MAX_REGS];
static int NumTemps;

// The pool ShareTemps puts temporaries in: cells used by the function that
// needs the most, and the last statement reading each cell in the function
// being shared.
static int PoolSize;
static int *PoolBusy;
static int PoolBusyMax;
static int PooledTemps;
static int OwnTemps;

// Literals that -oi resolved to a named global, for -dumpaliases.
typedef struct alias_site_s
{
	struct alias_site_s	*next;
	def_t		*def;
	string_t	file;
	int		line;
} alias_site_t;
static alias_site_t *AliasSites;
static alias_site_t **AliasTail = &AliasSites;

// PUBLIC DATA DEFINITIONS -------------------------------------------------

pr_info_t pr;
def_t *pr_global_defs[MAX_REGS];	// to find def for a global variable

def_t *pr_scope;	// the function being parsed, or NULL

string_t s_file;	// filename for function definition

int locals_end;		// for tracking local variables vs temps

qboolean hcc_ShareTemps = true;	// -noot clears it
qboolean hcc_LogAliases;		// -dumpaliases sets it

jmp_buf pr_parse_abort;	// longjump with this on parse error

opcode_t pr_opcodes[] =
{
	{"<DONE>", "DONE", -1, false, &def_entity, &def_field, &def_void, 0},

	{"*", "MUL_F", 2, false, &def_float, &def_float, &def_float, 1},
	{"*", "MUL_V", 2, false, &def_vector, &def_vector, &def_float, 1},
	{"*", "MUL_FV", 2, false, &def_float, &def_vector, &def_vector, 1},
	{"*", "MUL_VF", 2, false, &def_vector, &def_float, &def_vector, 1},

	{"/", "DIV", 2, false, &def_float, &def_float, &def_float, 2},

	{"+", "ADD_F", 3, false, &def_float, &def_float, &def_float, 3},
	{"+", "ADD_V", 3, false, &def_vector, &def_vector, &def_vector, 3},

	{"-", "SUB_F", 3, false, &def_float, &def_float, &def_float, 4},
	{"-", "SUB_V", 3, false, &def_vector, &def_vector, &def_vector, 4},

	{"==", "EQ_F", 4, false, &def_float, &def_float, &def_float, 5},
	{"==", "EQ_V", 4, false, &def_vector, &def_vector, &def_float, 5},
	{"==", "EQ_S", 4, false, &def_string, &def_string, &def_float, 5},
	{"==", "EQ_E", 4, false, &def_entity, &def_entity, &def_float, 5},
	{"==", "EQ_FNC", 4, false, &def_function, &def_function, &def_float, 5},

	{"!=", "NE_F", 4, false, &def_float, &def_float, &def_float, 6},
	{"!=", "NE_V", 4, false, &def_vector, &def_vector, &def_float, 6},
	{"!=", "NE_S", 4, false, &def_string, &def_string, &def_float, 6},
	{"!=", "NE_E", 4, false, &def_entity, &def_entity, &def_float, 6},
	{"!=", "NE_FNC", 4, false, &def_function, &def_function, &def_float, 6},

	{"<=", "LE", 4, false, &def_float, &def_float, &def_float, 7},
	{">=", "GE", 4, false, &def_float, &def_float, &def_float, 8},
	{"<", "LT", 4, false, &def_float, &def_float, &def_float, 9},
	{">", "GT", 4, false, &def_float, &def_float, &def_float, 10},

	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_float, 11},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_vector, 11},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_string, 11},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_entity, 11},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_field, 11},
	{".", "INDIRECT", 1, false, &def_entity, &def_field, &def_function, 11},

	{".", "ADDRESS", 1, false, &def_entity, &def_field, &def_pointer, 11},

	{"=", "STORE_F", 5, true, &def_float, &def_float, &def_float, 12},
	{"=", "STORE_V", 5, true, &def_vector, &def_vector, &def_vector, 12},
	{"=", "STORE_S", 5, true, &def_string, &def_string, &def_string, 12},
	{"=", "STORE_ENT", 5, true, &def_entity, &def_entity, &def_entity, 12},
	{"=", "STORE_FLD", 5, true, &def_field, &def_field, &def_field, 12},
	{"=", "STORE_FNC", 5, true, &def_function, &def_function, &def_function, 12},

	{"=", "STOREP_F", 5, true, &def_pointer, &def_float, &def_float, 12},
	{"=", "STOREP_V", 5, true, &def_pointer, &def_vector, &def_vector, 12},
	{"=", "STOREP_S", 5, true, &def_pointer, &def_string, &def_string, 12},
	{"=", "STOREP_ENT", 5, true, &def_pointer, &def_entity, &def_entity, 12},
	{"=", "STOREP_FLD", 5, true, &def_pointer, &def_field, &def_field, 12},
	{"=", "STOREP_FNC", 5, true, &def_pointer, &def_function, &def_function, 12},

	{"<RETURN>", "RETURN", -1, false, &def_void, &def_void, &def_void, 13},

	{"!", "NOT_F", -1, false, &def_float, &def_void, &def_float, 14},
	{"!", "NOT_V", -1, false, &def_vector, &def_void, &def_float, 14},
	{"!", "NOT_S", -1, false, &def_vector, &def_void, &def_float, 14},
	{"!", "NOT_ENT", -1, false, &def_entity, &def_void, &def_float, 14},
	{"!", "NOT_FNC", -1, false, &def_function, &def_void, &def_float, 14},

	{"<IF>", "IF", -1, false, &def_float, &def_float, &def_void, 15},

	{"<IFNOT>", "IFNOT", -1, false, &def_float, &def_float, &def_void, 16},

	{"<CALL0>", "CALL0", -1, false, &def_function, &def_void, &def_void, 17},
	{"<CALL1>", "CALL1", -1, false, &def_function, &def_void, &def_void, 18},
	{"<CALL2>", "CALL2", -1, false, &def_function, &def_void, &def_void, 19},
	{"<CALL3>", "CALL3", -1, false, &def_function, &def_void, &def_void, 20},
	{"<CALL4>", "CALL4", -1, false, &def_function, &def_void, &def_void, 21},
	{"<CALL5>", "CALL5", -1, false, &def_function, &def_void, &def_void, 22},
	{"<CALL6>", "CALL6", -1, false, &def_function, &def_void, &def_void, 23},
	{"<CALL7>", "CALL7", -1, false, &def_function, &def_void, &def_void, 24},
	{"<CALL8>", "CALL8", -1, false, &def_function, &def_void, &def_void, 25},

	{"<STATE>", "STATE", -1, false, &def_float, &def_float, &def_void, 26},

	{"<GOTO>", "GOTO", -1, false, &def_float, &def_void, &def_void, 27},

	{"&&", "AND", 6, false, &def_float, &def_float, &def_float, 28},

	{"||", "OR", 6, false, &def_float, &def_float, &def_float, 29},

	{"&", "BITAND", 2, false, &def_float, &def_float, &def_float, 30},

	{"|", "BITOR", 2, false, &def_float, &def_float, &def_float, 31},

	{"*=", "MULSTORE_F", 5, true, &def_float, &def_float, &def_float, 32+SPECIAL_ASSIGN_OP},
	{"*=", "MULSTORE_V", 5, true, &def_vector, &def_float, &def_vector, 32+SPECIAL_ASSIGN_OP},
	{"*=", "MULSTOREP_F", 5, true, &def_pointer, &def_float, &def_float, 32+SPECIAL_ASSIGN_OP},
	{"*=", "MULSTOREP_V", 5, true, &def_pointer, &def_float, &def_vector, 32+SPECIAL_ASSIGN_OP},

	{"/=", "DIVSTORE_F", 5, true, &def_float, &def_float, &def_float, 33+SPECIAL_ASSIGN_OP},
	{"/=", "DIVSTOREP_F", 5, true, &def_pointer, &def_float, &def_float, 33+SPECIAL_ASSIGN_OP},

	{"+=", "ADDSTORE_F", 5, true, &def_float, &def_float, &def_float, 34+SPECIAL_ASSIGN_OP},
	{"+=", "ADDSTORE_V", 5, true, &def_vector, &def_vector, &def_vector, 34+SPECIAL_ASSIGN_OP},
	{"+=", "ADDSTOREP_F", 5, true, &def_pointer, &def_float, &def_float, 34+SPECIAL_ASSIGN_OP},
	{"+=", "ADDSTOREP_V", 5, true, &def_pointer, &def_vector, &def_vector, 34+SPECIAL_ASSIGN_OP},

	{"-=", "SUBSTORE_F", 5, true, &def_float, &def_float, &def_float, 35+SPECIAL_ASSIGN_OP},
	{"-=", "SUBSTORE_V", 5, true, &def_vector, &def_vector, &def_vector, 35+SPECIAL_ASSIGN_OP},
	{"-=", "SUBSTOREP_F", 5, true, &def_pointer, &def_float, &def_float, 35+SPECIAL_ASSIGN_OP},
	{"-=", "SUBSTOREP_V", 5, true, &def_pointer, &def_vector, &def_vector, 35+SPECIAL_ASSIGN_OP},

	{"<FETCH_GBL_F>", "FETCH_GBL_F", -1, false, &def_float, &def_float, &def_float, 36},
	{"<FETCH_GBL_V>", "FETCH_GBL_V", -1, false, &def_vector, &def_float, &def_vector, 36},
	{"<FETCH_GBL_S>", "FETCH_GBL_S", -1, false, &def_string, &def_float, &def_string, 36},
	{"<FETCH_GBL_E>", "FETCH_GBL_E", -1, false, &def_entity, &def_float, &def_entity, 36},
	{"<FETCH_GBL_FNC>", "FETCH_GBL_FNC", -1, false, &def_function, &def_float, &def_function, 36},

	{"<CSTATE>", "CSTATE", -1, false, &def_float, &def_float, &def_void, 37},

	{"<CWSTATE>", "CWSTATE", -1, false, &def_float, &def_float, &def_void, 38},

	{"<THINKTIME>", "THINKTIME", -1, false, &def_entity, &def_float, &def_void, 39},

	{"(+)", "BITSET", 5, true, &def_float, &def_float, &def_float, 40},
	{"(+)", "BITSETP", 5, true, &def_pointer, &def_float, &def_float, 40},
	{"(-)", "BITCLR", 5, true, &def_float, &def_float, &def_float, 41},
	{"(-)", "BITCLRP", 5, true, &def_pointer, &def_float, &def_float, 41},

	{"<RAND0>", "RAND0", -1, false, &def_void, &def_void, &def_void, 42},
	{"<RAND1>", "RAND1", -1, false, &def_float, &def_void, &def_void, 43},
	{"<RAND2>", "RAND2", -1, false, &def_float, &def_float, &def_void, 44},
	{"<RANDV0>", "RANDV0", -1, false, &def_void, &def_void, &def_void, 42},
	{"<RANDV1>", "RANDV1", -1, false, &def_vector, &def_void, &def_void, 43},
	{"<RANDV2>", "RANDV2", -1, false, &def_vector, &def_vector, &def_void, 44},

	{"<SWITCH_F>", "SWITCH_F", -1, false, &def_void, &def_void, &def_void, 45},
	{"<SWITCH_V>", "SWITCH_V", -1, false, &def_void, &def_void, &def_void, 46},
	{"<SWITCH_S>", "SWITCH_S", -1, false, &def_void, &def_void, &def_void, 47},
	{"<SWITCH_E>", "SWITCH_E", -1, false, &def_void, &def_void, &def_void, 48},
	{"<SWITCH_FNC>", "SWITCH_FNC", -1, false, &def_void, &def_void, &def_void, 49},

	{"<CASE>", "CASE", -1, false, &def_void, &def_void, &def_void, 50},
	{"<CASERANGE>", "CASERANGE", -1, false, &def_void, &def_void, &def_void, 51},

/*
	{"<FETCH_FLD_F>", "FETCH_FLD_F", -1, false, &def_float, &def_float, &def_float, 36},
	{"<FETCH_FLD_V>", "FETCH_FLD_V", -1, false, &def_vector, &def_float, &def_vector, 36},
	{"<FETCH_FLD_S>", "FETCH_FLD_S", -1, false, &def_string, &def_float, &def_string, 36},
	{"<FETCH_FLD_E>", "FETCH_FLD_E", -1, false, &def_entity, &def_float, &def_entity, 36},
	{"<FETCH_FLD_FNC>", "FETCH_FLD_FNC", -1, false, &def_function, &def_float, &def_function, 36},
*/

	{NULL}
};

// CODE --------------------------------------------------------------------

//==========================================================================
//
// CO_Init
//
//==========================================================================

void CO_Init(void)
{
	InitHashTable();
}

//==========================================================================
//
// InitHashTable
//
//==========================================================================

static void InitHashTable (void)
{
	memset(HashTable, 0, sizeof(HashTable));
}

//==========================================================================
//
// CO_CompileFile
//
//==========================================================================

qboolean CO_CompileFile (const char *fileText, const char *fileName)
{
	volatile qboolean	inProgress;

	FrameIndex = -1;
	inProgress = false;
	s_file = CopyString(fileName);

	// Ugly hack to prevent longjmp failure from within
	// LX_NewSourceFile().
	if (setjmp(pr_parse_abort))
	{
		LX_ErrorRecovery();
		if (pr_token_type == tt_eof)
		{
			return false;
		}
		pr_error_count++;
		inProgress = true;
	}

	if (inProgress == false)
	{
		LX_NewSourceFile(fileText);
	}

	while (pr_token_type != tt_eof)
	{
		if (setjmp(pr_parse_abort))
		{
			if (++pr_error_count >= MAX_ERRORS)
			{
				printf("stopped at %d errors\n", pr_error_count);
				return false;
			}
			LX_ErrorRecovery();
			if (pr_token_type == tt_eof)
			{
				return false;
			}
		}
		pr_scope = NULL;
		CO_ParseDefs();
	}
	return (pr_error_count == 0);
}

static void CheckRegisters (int words)
{
	if (words > MAX_REGS - numpr_globals)
		COM_Error("too many global registers (maximum %d)", MAX_REGS);
}

//==========================================================================
//
// CO_GenCode
//
// Emits a primitive statement, returning the def it places its value in.
//
//==========================================================================

def_t *CO_GenCode (opcode_t *op, def_t *var_a, def_t *var_b)
{
	dstatement_t	*statement;
	def_t	*var_c;

	if (numstatements >= MAX_STATEMENTS)
		COM_Error("%s: MAX_STATEMENTS", __thisfunc__);
	statement = &statements[numstatements];
	numstatements++;

	statement_linenums[statement-statements] = lx_SourceLine;
	statement->op = op - pr_opcodes;
	statement->a = var_a ? var_a->ofs : 0;
	statement->b = var_b ? var_b->ofs : 0;

	if (op->type_c == &def_void)
	{
		statement->c = 0;
		return NULL;
	}

	if (op->right_associative)
	{
		if (op->tag < SPECIAL_ASSIGN_OP)
		{ // Return right side operand for normal assigments.
			statement->c = 0;
			return var_a;
		}
		if (op->type_a != &def_pointer)
		{
			// Return left side operand for non-pointer special
			// assignments.  Special assignments to pointers need
			// to allocate a register because the result is not
			// accessible if only stored in an entity.
			statement->c = 0;
			return var_b;
		}
	}

	// Allocate the result register.
	var_c = (def_t *) SafeMalloc(sizeof(def_t));
	var_c->ofs = numpr_globals;
	var_c->type = op->type_c->type;

	statement->c = numpr_globals;
	RecordTemp(numpr_globals, type_size[op->type_c->type->type]);
	numpr_globals += type_size[op->type_c->type->type];

	return var_c;
}

//==========================================================================
//
// CO_GenCodeDirect
//
//==========================================================================

void CO_GenCodeDirect (opcode_t *op, def_t *var_a, def_t *var_b, def_t *var_c)
{
	dstatement_t	*statement;

	if (numstatements >= MAX_STATEMENTS)
		COM_Error("%s: MAX_STATEMENTS", __thisfunc__);
	statement = &statements[numstatements];
	numstatements++;

	statement_linenums[statement-statements] = lx_SourceLine;
	statement->op = op - pr_opcodes;
	statement->a = var_a ? var_a->ofs : 0;
	statement->b = var_b ? var_b->ofs : 0;
	statement->c = var_c ? var_c->ofs : 0;
}

//==========================================================================
//
// CO_NewTemp
//
// Allocates a temporary the way CO_GenCode allocates a result register.
//
//==========================================================================

def_t *CO_NewTemp (type_t *type)
{
	def_t	*t;

	t = (def_t *) SafeMalloc(sizeof(def_t));
	t->ofs = numpr_globals;
	t->type = type;
	RecordTemp(numpr_globals, type_size[type->type]);
	numpr_globals += type_size[type->type];
	return t;
}

//==========================================================================
//
// RecordTemp
//
//==========================================================================

static void RecordTemp (int ofs, int size)
{
	CheckRegisters(size);
	if (NumTemps >= MAX_REGS)
	{
		COM_Error("%s: too many temporaries", __thisfunc__);
	}
	TempOfs[NumTemps] = ofs;
	TempSize[NumTemps] = size;
	NumTemps++;
}

//==========================================================================
//
// JumpOperand
//
// Which operand of statement `st` (0 = a, 1 = b, 2 = c) is a relative
// statement offset rather than a global, or -1 if none is.
//
//==========================================================================

static int JumpOperand (const dstatement_t *st)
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

//==========================================================================
//
// SaveAcrossCalls
//
// The engine saves a function's globals [parm_start, parm_start + locals)
// when the function is entered and restores them when it returns, so a
// recursive call (directly, or through a builtin that runs a touch or think
// function) leaves the caller's copy of that range alone and overwrites
// any other global the function uses.  hcc gives each operator a fresh
// temporary at the end of the globals, so a value held across a call, such
// as f's result in "f(n - 1) + f(n - 2)", sits past the range ending at the
// last "local" declaration (GitHub #735).
//
// Counting the whole body into the range would multiply the engine's
// local stack use by about ten, since temporaries are never reused, so
// only what must be saved is: the parameters and temporaries whose value
// may be live across a call.  A global is treated as live across a call
// when a call lies strictly between its first and last reference, or when
// it is referenced inside a backward jump's span that also holds a call;
// every path that carries a value over a call is one or the other.  A
// temporary whose references lie in one stretch that no jump enters or
// leaves needs only the first test.  The temporaries found are swapped into
// the earliest temporary slots of their size, which renames them and
// changes nothing else, and the returned end of the range covers them.
// Immediates and other globals that fall inside the range are saved and
// restored too, harmlessly.
//
// `first` is the function's first statement, `start` its parm_start, and
// `parmSizes` the sizes of its `numParms` parameters, which lie from there.
// A vector parameter is held whole when any word of it is: an operand
// names only a vector's first word.
//
//==========================================================================

static int SaveAcrossCalls (int first, int start, int numParms,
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
		jumps[i + 1] = jumps[i] + (JumpOperand(st) >= 0);
	}
	for (i = 0; i < count; i++)
	{
		st = &statements[first + i];
		jumpOp = JumpOperand(st);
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
		jumpOp = JumpOperand(st);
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
		jumpOp = JumpOperand(st);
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

//==========================================================================
//
// WritesTemp
//
// True if statement `st` sets every word of the `size`-word global at
// `ofs` without reading it: an operator whose result operand it is, or a
// STORE into it.  Only opcodes the engine (pr_exec.c) carries out that way
// are listed.  OP_BITSETP and OP_BITCLRP write none, so they are not.
// OP_MULSTOREP_V is not listed either: until the r37 audit the engine wrote
// the first word of its result three times, and engines that still do are
// in the wild, so its result temp keeps words of its own rather than being
// pooled on the strength of a write some engines do not make.
//
//==========================================================================

static qboolean WritesTemp (const dstatement_t *st, int ofs, int size)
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

//==========================================================================
//
// ShareTemps
//
// hcc gives every operator a new global of its own and never reuses one,
// so a big progs runs past the 65536 globals a version 6 file can address
// (GitHub #741).  This moves each temporary it can prove safe into one
// pool of globals that every function shares, placed after everything
// else by CO_PlacePool, and closes the gaps they leave in the function's
// globals.  The code is unchanged; only operands are renumbered.
//
// A temporary T goes into the pool when, with lo and hi its first and last
// reference among the function's statements:
//   1. the statement at lo writes all of T and does not read it
//      (WritesTemp);
//   2. no statement strictly between lo and hi is a call, a jump, a RETURN
//      or a DONE;
//   3. no jump in the function lands in (lo, hi].
// Every run through T's statements then enters at lo and falls through to
// hi, and nothing but those statements runs in between: there is no call,
// and the engine writes the globals only from a builtin, which only a call
// runs.  So for all of [lo, hi] T's words hold what T's own statements put
// there, whatever uses the same words at other times, in this function or
// any other, and T is not read outside [lo, hi].  Within a function two
// pooled temporaries share a word only when one's last reference comes
// strictly before the other's first: an operator that writes its result
// word by word while reading its operands (MUL_FV) would otherwise read
// what it had just written.
//
// Of test 2 only the call is needed: a jump or return that leaves the span
// can come back into it only through lo, by test 3.  The jumps and returns
// of test 2, and test 3, change nothing in any tree we build.  They are
// kept for a temporary that does span a jump, such as a case label that
// is an expression: the case table reads it after the switch body.
//
// A pooled temporary is live across no call, so it never needs the range
// the engine saves on entry (SaveAcrossCalls), and the pool lies outside
// every function's range.  A temporary that fails a test keeps a global of
// its own as before, and SaveAcrossCalls then moves the held ones into the
// saved range.  A temporary nothing references is dropped.
//
// Closing the gaps moves the function's other globals down: its locals,
// the immediates and the globals first named inside it.  Their defs, the
// function's statements, the initial values and locals_end follow.  No
// earlier function can name them, and later ones find them through their
// defs.
//
//==========================================================================

static int *SortLo;

static int CompareLo (const void *a, const void *b)
{
	int	x = SortLo[*(const int *)a], y = SortLo[*(const int *)b];

	if (x != y)
	{
		return x < y ? -1 : 1;
	}
	return *(const int *)a - *(const int *)b;
}

static void ShareTemps (int first, int start)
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
		jumpOp = JumpOperand(st);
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
		jumpOp = JumpOperand(st);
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
	qsort(order, NumTemps, sizeof(int), CompareLo);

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
		if (!WritesTemp(&statements[first + lo], TempOfs[i], TempSize[i])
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
		jumpOp = JumpOperand(st);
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

	// SaveAcrossCalls sees only the temporaries left.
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

//==========================================================================
//
// CO_PlacePool
//
// Called once every function is compiled: gives the temporary pool its
// globals after everything else and points the pooled operands at them.
// ReserveGlobalTail pads past it later, for a RETURN of its top word.
//
//==========================================================================

void CO_PlacePool (qboolean quiet)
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
		jumpOp = JumpOperand(st);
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

//==========================================================================
//
// CO_WritesReturn
//
// True if a statement from `first` on overwrites OFS_RETURN: a call, or
// one of the random opcodes, which leave their value there too.  With
// `callsOnly`, true only for a call, which can also overwrite every
// OFS_PARM global (the callee's own calls write them).
//
//==========================================================================

qboolean CO_WritesReturn (int first, qboolean callsOnly)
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

//==========================================================================
//
// CO_WritesVar
//
// True if a statement from `first` on may write any of the `size` words
// at `ofs`, a named variable: a call, which can write any global, or a
// store or non-pointer compound assignment to one of those words.  No
// other statement writes a named variable; their results go to new
// temporaries.
//
//==========================================================================

qboolean CO_WritesVar (int first, int ofs, int size)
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

//==========================================================================
//
// InsertCopy
//
// Inserts a copy of the global at `src` into a new temporary as statement
// `at`, and returns the temporary.  `at` must be inside the expression
// being parsed: no jump targets or patch pointers have been taken past it
// yet, so the statements after it can move up by one.
//
//==========================================================================

static def_t *InsertCopy (int at, int src, type_t *type)
{
	def_t	*t;
	int	op;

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
	{
		COM_Error("%s: MAX_STATEMENTS", __thisfunc__);
	}
	t = CO_NewTemp(type);
	memmove(&statements[at+1], &statements[at],
		(numstatements-at) * sizeof(statements[0]));
	memmove(&statement_linenums[at+1], &statement_linenums[at],
		(numstatements-at) * sizeof(statement_linenums[0]));
	numstatements++;
	statements[at].op = op;
	statements[at].a = src;
	statements[at].b = t->ofs;
	statements[at].c = 0;
	statement_linenums[at] = statement_linenums[at-1];
	return t;
}

//==========================================================================
//
// CO_SaveReturn
//
// Copies OFS_RETURN into a new temporary at statement `at` (InsertCopy).
//
//==========================================================================

def_t *CO_SaveReturn (int at, type_t *type)
{
	return InsertCopy(at, OFS_RETURN, type);
}

//==========================================================================
//
// CO_SaveValue
//
// Copies variable `src` into a new temporary at statement `at`
// (InsertCopy).
//
//==========================================================================

def_t *CO_SaveValue (int at, def_t *src)
{
	return InsertCopy(at, src->ofs, src->type);
}

//==========================================================================
//
// ReusableConstant
//
// A string literal may share only an immediate's global, never a named
// variable initialised with the same text: "S = \"zz\";" would change
// every later "ab".  (An initialised string held garbage until #742, so
// none ever matched.)  Floats and vectors still share named constants
// under -oi, as Raven's hcc did; the -oi images depend on it.
//
//==========================================================================

static qboolean ReusableConstant (const def_t *cn)
{
	return cn->initialized && cn->type == pr_immediate_type
		&& (pr_immediate_type != &type_string
			|| !STRCMP(cn->name, IMMEDIATE_NAME));
}

//==========================================================================
//
// FindImmediate
//
// Looks for a preexisting constant.
//
//==========================================================================

static def_t *FindImmediate (void)
{
	def_t	*cn = NULL;
	int	idx = 0;
	struct hash_element *cell = NULL;

	if (pr_immediate_type == &type_string)
	{
		idx = COM_Hash(pr_immediate_string);
	}
	else if (pr_immediate_type == &type_float)
	{
		char	tmpchar[40];
		sprintf(tmpchar, "%.4f", pr_immediate._float);
		idx = COM_Hash(tmpchar);
	}
	else if (pr_immediate_type == &type_vector)
	{
		char	tmpchar[80];
		sprintf(tmpchar, "%.4f,%.4f,%.4f",
				pr_immediate.vector[0], pr_immediate.vector[1],
				pr_immediate.vector[2]);
		idx = COM_Hash(tmpchar);
	}
	else
	{
		PR_ParseError("weird immediate type");
	}

	for (cell = HashTable[idx]; cell != NULL; cell = cell->next)
	{
		cn = cell->def;
		if (!ReusableConstant(cn))
		{
			continue;
		}
		if (pr_immediate_type == &type_string)
		{
			if (!STRCMP(G_STRING(cn->ofs), pr_immediate_string))
			{
				return cn;
			}
		}
		else if (pr_immediate_type == &type_float)
		{
			if (G_FLOAT(cn->ofs) == pr_immediate._float)
			{
				return cn;
			}
		}
		else if (pr_immediate_type == &type_vector)
		{
			if ((G_FLOAT(cn->ofs) == pr_immediate.vector[0])
				&& (G_FLOAT(cn->ofs+1) == pr_immediate.vector[1])
				&& (G_FLOAT(cn->ofs+2) == pr_immediate.vector[2]))
			{
				return cn;
			}
		}
		else
		{
			PR_ParseError("weird immediate type");
		}
	}

	if (hcc_OptimizeImmediates)
	{	// Check for a constant with the same value
		for (cn = pr.def_head.next; cn; cn = cn->next)
		{
			if (!ReusableConstant(cn))
			{
				continue;
			}
			if (pr_immediate_type == &type_string)
			{
				if (!STRCMP(G_STRING(cn->ofs), pr_immediate_string))
				{
					cell = (struct hash_element *) SafeMalloc(sizeof(struct hash_element));
					cell->next = HashTable[idx];
					cell->def = cn;
					HashTable[idx] = cell;
					return cn;
				}
			}
			else if (pr_immediate_type == &type_float)
			{
				if (G_FLOAT(cn->ofs) == pr_immediate._float)
				{
					cell = (struct hash_element *) SafeMalloc(sizeof(struct hash_element));
					cell->next = HashTable[idx];
					cell->def = cn;
					HashTable[idx] = cell;
					return cn;
				}
			}
			else if (pr_immediate_type == &type_vector)
			{
				if ((G_FLOAT(cn->ofs) == pr_immediate.vector[0])
					&& ( G_FLOAT(cn->ofs+1) == pr_immediate.vector[1])
					&& ( G_FLOAT(cn->ofs+2) == pr_immediate.vector[2]))
				{
					cell = (struct hash_element *) SafeMalloc(sizeof(struct hash_element));
					cell->next = HashTable[idx];
					cell->def = cn;
					HashTable[idx] = cell;
					return cn;
				}
			}
			else
			{
				PR_ParseError("weird immediate type");
			}
		}
	}

	// Allocate a new one
	cn = (def_t *) SafeMalloc(sizeof(def_t));
	cn->next = NULL;
	pr.def_tail->next = cn;
	pr.def_tail = cn;

	cell = (struct hash_element *) SafeMalloc(sizeof(struct hash_element));
	cell->next = HashTable[idx];
	cell->def = cn;
	HashTable[idx] = cell;

	cn->type = pr_immediate_type;
	cn->name = IMMEDIATE_NAME;
	cn->initialized = 1;
	cn->scope = NULL; // Always share immediates

	// Copy the immediate to the global area
	CheckRegisters(type_size[pr_immediate_type->type]);
	cn->ofs = numpr_globals;
	pr_global_defs[cn->ofs] = cn;
	numpr_globals += type_size[pr_immediate_type->type];
	if (pr_immediate_type == &type_string)
	{
		pr_immediate.string = CopyString(pr_immediate_string);
	}
	memcpy(pr_globals+cn->ofs, &pr_immediate, 4*type_size[pr_immediate_type->type]);

	return cn;
}

//==========================================================================
//
// CO_ParseImmediate
//
// The global for the literal just lexed.  Under -dumpaliases, a literal
// that -oi gave a named global's offset is remembered for CO_WriteAliases.
//
//==========================================================================

def_t *CO_ParseImmediate (void)
{
	def_t		*cn;
	alias_site_t	*site;

	cn = FindImmediate();
	if (hcc_LogAliases && STRCMP(cn->name, IMMEDIATE_NAME))
	{
		site = (alias_site_t *) SafeMalloc(sizeof(alias_site_t));
		site->next = NULL;
		site->def = cn;
		site->file = s_file;
		site->line = lx_SourceLine;
		*AliasTail = site;
		AliasTail = &site->next;
	}
	return cn;
}

//==========================================================================
//
// CO_WriteAliases
//
// Writes every literal site that -oi resolved to a named global, one per
// line: file, line, the global's offset, type, name and value.  Run after
// CO_PlacePool, which renumbers globals, so the offsets are the image's.
// tools/hcc_oi_alias_check.py fails if any statement writes one (#746).
//
//==========================================================================

void CO_WriteAliases (const char *path)
{
	FILE		*f;
	alias_site_t	*site;
	const def_t	*d;

	f = fopen(path, "w");
	if (f == NULL)
	{
		COM_Error("%s: couldn't open %s", __thisfunc__, path);
	}
	fprintf(f, "# file\tline\tofs\ttype\tname\tvalue\n");
	for (site = AliasSites; site != NULL; site = site->next)
	{
		d = site->def;
		fprintf(f, "%s\t%d\t%d\t", strings + site->file, site->line, d->ofs);
		if (d->type->type == ev_vector)
		{
			fprintf(f, "vector\t%s\t%.9g %.9g %.9g\n", d->name,
				G_FLOAT(d->ofs), G_FLOAT(d->ofs+1), G_FLOAT(d->ofs+2));
		}
		else if (d->type->type == ev_float)
		{
			fprintf(f, "float\t%s\t%.9g\n", d->name, G_FLOAT(d->ofs));
		}
		else
		{
			fprintf(f, "%s\t%s\t-\n",
				d->type->type == ev_string ? "string" : "other", d->name);
		}
	}
	if (fclose(f) != 0)
	{
		COM_Error("%s: couldn't write %s", __thisfunc__, path);
	}
}

//==========================================================================
//
// ParseState
//
// [function]
// [$frame function]
// [++ $frame1..$frame2]
// [-- $frame2..$frame1]
// [++(w) $frame1..$frame2]
// [--(w) $frame2..$frame1]
//
//==========================================================================

static void ParseState (void)
{
	const char	*name;
	def_t	*def;
	def_t	*s1, *s2;
	int	frame1, frame2;
	int	direction;
	qboolean	weapon;

	if (pr_token_type == tt_name)
	{
		FrameIndex++;

		// Stuff a float for CO_ParseImmediate()
		pr_token_type = tt_immediate;
		pr_immediate_type = &type_float;
		pr_immediate._float = (float)FrameIndex;
		s1 = CO_ParseImmediate();

		pr_token_type = tt_name;
		name = PR_ParseName();
		def = PR_GetDef(&type_function, name, NULL, true);
		LX_Require("]");
		CO_GenCode(&pr_opcodes[OP_STATE], s1, def);
		return;
	}
	else if (pr_tokenclass == TK_INC || pr_tokenclass == TK_DEC)
	{
		direction = pr_tokenclass;
		weapon = false;
		LX_Fetch();
		if (TK_CHECK(TK_LPAREN))
		{
			if (LX_Check("w"))
			{
				LX_Fetch();
			}
			else
			{
				LX_Require("W");
			}
			LX_Require(")");
			weapon = true;
		}
		if (pr_token_type != tt_immediate
			|| pr_immediate_type != &type_float)
		{
			PR_ParseError("state frame must be a number");
		}
		frame1 = (int)pr_immediate._float;
		s1 = CO_ParseImmediate();
		LX_Fetch();
		LX_Require("..");
		if (pr_token_type != tt_immediate
			|| pr_immediate_type != &type_float)
		{
			PR_ParseError("state frame must be a number");
		}
		frame2 = (int)pr_immediate._float;
		s2 = CO_ParseImmediate();
		LX_Fetch();
		if (direction == TK_INC)
		{
			if (frame1 > frame2)
			{
				PR_ParseError("bad frame order in state cycle");
			}
		}
		else if (frame1 < frame2)
		{
			PR_ParseError("bad frame order in state cycle");
		}
		LX_Require("]");
		if (weapon == true)
		{
			CO_GenCode(&pr_opcodes[OP_CWSTATE], s1, s2);
		}
		else
		{
			CO_GenCode(&pr_opcodes[OP_CSTATE], s1, s2);
		}
		return;
	}

	if (pr_token_type != tt_immediate
		|| pr_immediate_type != &type_float)
	{
		PR_ParseError("state frame must be a number");
	}
	FrameIndex = (int)pr_immediate._float;
	s1 = CO_ParseImmediate();
	LX_Fetch();
	if (pr_tokenclass == TK_COMMA)
	{
		LX_Fetch();
	}
	name = PR_ParseName();
	def = PR_GetDef(&type_function, name, NULL, true);

	LX_Require("]");
	CO_GenCode(&pr_opcodes[OP_STATE], s1, def);
}

//==========================================================================
//
// ParseImmediateStatements
//
//==========================================================================

static function_t *ParseImmediateStatements (type_t *type)
{
	int		i;
	function_t	*f;
	def_t	*defs[MAX_PARMS];
	def_t	*scopeDef;
	def_t	*searchDef;
	int		start, numParms, end;
	int		parmSizes[MAX_PARMS];

	start = numpr_globals;
	NumTemps = 0;
	f = (function_t *) SafeMalloc(sizeof(function_t));

	// Check for builtin function definition: hcc's ": 1" or the
	// "#1" every other QuakeC compiler takes
	if (TK_CHECK(TK_COLON) || TK_CHECK(TK_NUMBERSIGN))
	{
		if (pr_token_type != tt_immediate
			|| pr_immediate_type != &type_float
			|| pr_immediate._float != (int)pr_immediate._float
			|| pr_immediate._float < 1)	// 0 is statement 0, not a builtin
		{
			PR_ParseError("bad builtin immediate");
		}
		f->builtin = (int)pr_immediate._float;
		LX_Fetch();
		return f;
	}

	f->builtin = 0;

	// Define the parms
	numParms = 0;
	for (i = 0; i < type->num_parms; i++)
	{
		parmSizes[numParms++] = type_size[type->parm_types[i]->type];
		defs[i] = PR_GetDef(type->parm_types[i], pr_parm_names[i], pr_scope, true);
		if (defs[i]->scope == NULL)
		{
			WarnGlobalNamed(defs[i], "parameter");
			// EnterFunction copies argument i to the i'th slot from
			// parm_start whatever the name is.  Without a slot here every
			// later parameter read the argument before its own, and the
			// last copy landed on whatever global came next, such as the
			// next function's.
			CheckRegisters(parmSizes[numParms - 1]);
			f->parm_ofs[i] = numpr_globals;
			numpr_globals += parmSizes[numParms - 1];
		}
		else
		{
			f->parm_ofs[i] = defs[i]->ofs;
		}
		if (i > 0 && f->parm_ofs[i] < f->parm_ofs[i-1])
		{
			PR_ParseError("bad parm order");
		}
	}

	f->code = numstatements;

	// Check for a state opcode
	if (TK_CHECK(TK_LBRACKET))
	{
		ParseState();
	}

	// Check for regular statements
	st_ReturnType = type->aux_type;
	st_ReturnParsed = false;
	if (TK_CHECK(TK_LBRACE))
	{
		scopeDef = pr_scope;
		searchDef = pr.def_tail;

		while (pr_tokenclass != TK_RBRACE)
		{
			ST_ParseStatement();
		}

		while ((searchDef = searchDef->next) != NULL)
		{
			if (searchDef->scope == scopeDef
				&& searchDef->referenceCount == 0
				&& searchDef->parentVector == NULL)
			{
				PR_ParseWarning("unreferenced local variable '%s'", searchDef->name);
			}
		}
		if (type->aux_type->type != ev_void && st_ReturnParsed == false)
		{
			PR_ParseError("missing return");
		}

		LX_Fetch();
	}
	else if (type->aux_type->type != ev_void && st_ReturnParsed == false)
	{
		PR_ParseError("missing return");
	}

	// Emit an end of statements opcode
	CO_GenCode(pr_opcodes, NULL, NULL);

	ShareTemps(f->code, start);
	end = SaveAcrossCalls(f->code, start, numParms, parmSizes);
	if (end > locals_end)
	{
		locals_end = end;
	}

	return f;
}

//==========================================================================
//
// WarnGlobalNamed
//
// A parameter or local named like a global of the same type is that
// global (Raven's rule, kept so existing source compiles as before), so
// its function reads and writes the global.  A parameter is worse: the
// engine copies the argument to the function's own parameter slots, so
// the body never sees it.
//
//==========================================================================

static void WarnGlobalNamed (const def_t *def, const char *what)
{
	PR_ParseWarning("%s '%s' of %s is the global %s, not a %s of its own",
			what, def->name, pr_scope->name, def->name, what);
}

//==========================================================================
//
// PR_GetDef
//
// If type is NULL, it will match any type.  If allocate is true, a new
// def will be allocated if it can't be found.
//
//==========================================================================

def_t *PR_GetDef (type_t *type, const char *name, def_t *scope, qboolean allocate)
{
	def_t	*def;
	def_t	*elementDef;
	char	element[MAX_NAME];
	char	key[100];
	int			idx = 0;
	int			i;
	struct hash_element *cell = NULL;
	qboolean	hidesGlobal;

	// A parameter or local of a field type (".float fld") is a new
	// variable holding a field offset, even when a field of that name
	// exists: taking the field for it wrote the argument into the field's
	// own global and read the field instead of the parameter.
	hidesGlobal = (scope != NULL && allocate && type != NULL
			&& type->type == ev_field);

	if (scope != NULL)
	{
		sprintf(key, "%s:%s", name, scope->name);
		idx = COM_Hash(key);
	}
	else
	{
		idx = COM_Hash(name);
	}

	for (cell = HashTable[idx]; cell != NULL; cell = cell->next)
	{
		def = cell->def;
		if (!STRCMP(def->name, name))
		{ // Found a match
			if (def->scope && def->scope != scope)
			{ // In a different function
				continue;
			}
			if (def->scope == NULL && hidesGlobal)
			{
				continue;
			}
			if (type && def->type != type)
			{ // Type mismatch
				PR_ParseError("type mismatch on redeclaration of %s", name);
			}
			return def;
		}
	}

	if (scope != NULL)
	{
		idx = COM_Hash(name);
		for (cell = HashTable[idx]; cell != NULL; cell = cell->next)
		{
			def = cell->def;
			if (!STRCMP(def->name, name))
			{ // Found a match
				if (def->scope && def->scope != scope)
				{ // In a different function
					continue;
				}
				if (def->scope == NULL && hidesGlobal)
				{
					continue;
				}
				if (type && def->type != type)
				{ // Type mismatch
					PR_ParseError("type mismatch on redeclaration of %s", name);
				}
				return def;
			}
		}
	}

	if (allocate == false)
	{
		return NULL;
	}

	// A .vector field parameter or local has no _x/_y/_z of its own, so
	// "e.name_x" would silently read a global name_x instead.
	if (hidesGlobal && type->aux_type->type == ev_vector)
	{
		sprintf(element, "%s_x", name);
		if (PR_GetDef(NULL, element, NULL, false) != NULL)
		{
			PR_ParseError("'%s' : a .vector parameter or local cannot "
				"share its name with %s, whose components would still "
				"name the global", name, element);
		}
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
			sprintf(element, "%s_%c", name, "xyz"[i]);
			if (PR_GetDef(NULL, element, scope, false) != NULL)
			{
				PR_ParseError("'%s' : %s is already declared, so the "
					"vector's components would not be its own", name,
					element);
			}
		}
	}

	// Allocate a new def
	def = (def_t *) SafeMalloc(sizeof(def_t));
	def->next = NULL;
	pr.def_tail->next = def;
	pr.def_tail = def;

	// Add to hash table
	cell = (struct hash_element *) SafeMalloc(sizeof(struct hash_element));
	cell->next = HashTable[idx];
	cell->def = def;
	HashTable[idx] = cell;

	def->name = SafeStrdup(name);
	def->type = type;

	def->scope = scope;

	CheckRegisters(type_size[type->type]);
	def->ofs = numpr_globals;
	pr_global_defs[numpr_globals] = def;

	if (type->type == ev_vector)
	{ // Create vector element defs
		sprintf(element, "%s_x", name);
		elementDef = PR_GetDef(&type_float, element, scope, true);
		elementDef->parentVector = def;
		sprintf(element, "%s_y", name);
		elementDef = PR_GetDef(&type_float, element, scope, true);
		elementDef->parentVector = def;
		sprintf(element, "%s_z", name);
		elementDef = PR_GetDef(&type_float, element, scope, true);
		elementDef->parentVector = def;
	}
	else
	{
		numpr_globals += type_size[type->type];
	}

	// Only a global declaration makes an entity field.  A field-typed
	// parameter or local got one too, unused, and its name in the progs.
	if (type->type == ev_field && scope == NULL)
	{
		*(int *)&pr_globals[def->ofs] = pr.size_fields;
		if (type->aux_type->type == ev_vector)
		{ // Create vector element defs
			sprintf(element, "%s_x", name);
			PR_GetDef(&type_floatfield, element, scope, true);
			sprintf(element, "%s_y", name);
			PR_GetDef(&type_floatfield, element, scope, true);
			sprintf(element, "%s_z", name);
			PR_GetDef(&type_floatfield, element, scope, true);
		}
		else
		{
			pr.size_fields += type_size[type->aux_type->type];
		}
	}

	return def;
}

//==========================================================================
//
// CO_ParseDefs
//
//==========================================================================

void CO_ParseDefs (void)
{
	int		i;
	const char	*name;
	def_t	*def;
	type_t	*type;
	int	elementCount;
	gofs_t	offset;

	type = PR_ParseType();

	if (type == &type_union)
	{
		if (pr_scope)
		{
			PR_ParseError("unions must be global");
		}
		ParseUnion();
		return;
	}

	if (pr_scope && type->type == ev_function)
	{
		PR_ParseError("functions must be global");
	}

	do
	{
		name = PR_ParseName();
		if (TK_CHECK(TK_LPAREN))
		{
			ParseCStyleFunctionDef(name, type);
			return;
		}

		elementCount = 0;
		if (TK_CHECK(TK_LBRACKET))
		{
			if (pr_scope && type->type == ev_field)
			{
				PR_ParseError("field arrays must be global");
			}
			def = GetArrayDef(name, type, &elementCount);
		}
		else
		{
			def = PR_GetDef(type, name, pr_scope, true);
			if (pr_scope != NULL && def->scope == NULL)
			{
				WarnGlobalNamed(def, "local");
			}
		}

		// Check for initialization
		if (TK_CHECK(TK_ASSIGN))
		{
			if (def->initialized)
			{
				PR_ParseError("'%s' : redefinition", name);
			}
			if (type->type == ev_field)
			{
				PR_ParseError("fields cannot be initialized");
			}

			if (elementCount != 0)
			{
				LX_Require("{");
				i = 0;
				offset = def->ofs;
				do
				{
					if (i >= elementCount)
						PR_ParseError("element count mismatch in array initialization");
					if (pr_token_type != tt_immediate)
					{
						PR_ParseError("immediate type required for %s", name);
					}
					if (pr_immediate_type->type != type->type)
					{
						PR_ParseError("wrong immediate type for %s", name);
					}
					if (type->type == ev_string)
					{
						pr_immediate.string = CopyString(pr_immediate_string);
					}
					memcpy(pr_globals+offset, &pr_immediate, 4*type_size[pr_immediate_type->type]);
					offset += type_size[pr_immediate_type->type];
					i++;
					LX_Fetch();
				} while (TK_CHECK(TK_COMMA));

				LX_Require("}");
				if (i != elementCount)
				{
					PR_ParseError("element count mismatch in array initialization");
				}
				def->initialized = 1;
				continue;
			}
			else if (type->type == ev_function)
			{
				ParseFunctionDef(def, type);
				continue;
			}
			else if (pr_immediate_type != type)
			{
				PR_ParseError("wrong immediate type for %s", name);
			}
			// The lexer leaves a string's text in pr_immediate_string;
			// pr_immediate.string, which shares its bits with _float, still
			// held the last number parsed.
			if (type->type == ev_string)
			{
				pr_immediate.string = CopyString(pr_immediate_string);
			}
			def->initialized = 1;
			memcpy(pr_globals+def->ofs, &pr_immediate, 4*type_size[pr_immediate_type->type]);
			LX_Fetch();
		}
		else if (elementCount != 0 && type->type != ev_field)
		{
			memset(pr_globals+def->ofs, 0, elementCount*4*type_size[type->type]);
			def->initialized = 1;
		}
	} while (TK_CHECK(TK_COMMA));

	LX_Require(";");
}

//==========================================================================
//
// GetArrayDef
//
//==========================================================================

static def_t *GetArrayDef (const char *name, type_t *type, int *elementCount)
{
	def_t	*def;
	int		count;
	int		regCount;

	if (type->type == ev_field)
	{
		return GetFieldArrayDef(name, type, elementCount);
	}

	count = ParseArray(name, type);

	def = NewVarDef(name, type);

	// Precede the array register storage with the element count
	// for run-time boundary checking.
	regCount = count*type_size[type->type];
	CheckRegisters(1 + regCount);
	G_INT(numpr_globals) = count-1;
	numpr_globals++;

	def->ofs = numpr_globals;

	do
	{
		pr_global_defs[numpr_globals] = def;
		numpr_globals++;
	} while (--regCount);

	*elementCount = count;
	return def;
}

//==========================================================================
//
// GetFieldArrayDef
//
//==========================================================================

static def_t *GetFieldArrayDef (const char *name, type_t *type, int *elementCount)
{
	def_t	*def;
	int		count;

	count = ParseArray(name, type);

	def = NewVarDef(name, type);

	CheckRegisters(1);
	def->ofs = numpr_globals;
	pr_global_defs[numpr_globals] = def;
	G_INT(numpr_globals) = pr.size_fields;
	numpr_globals++;
	pr.size_fields += type_size[type->aux_type->type]*count;

	*elementCount = count;
	return def;
}

//==========================================================================
//
// NewVarDef
//
//==========================================================================

static def_t *NewVarDef (const char *name, type_t *type)
{
	def_t	*def;
	int		idx;
	struct hash_element *cell;
	char	key[100];

	// Allocate the array def
	def = (def_t *) SafeMalloc(sizeof(def_t));
	def->next = NULL;
	pr.def_tail->next = def;
	pr.def_tail = def;

	// Add it to the hash table
	if (pr_scope != NULL)
	{
		sprintf(key, "%s:%s", name, pr_scope->name);
		idx = COM_Hash(key);
	}
	else
	{
		idx = COM_Hash(name);
	}
	cell = (struct hash_element *) SafeMalloc(sizeof(struct hash_element));
	cell->next = HashTable[idx];
	cell->def = def;
	HashTable[idx] = cell;

	def->name = SafeStrdup(name);
	def->type = type;
	def->scope = pr_scope;

	return def;
}

//==========================================================================
//
// ParseArray
//
//==========================================================================

static int ParseArray (const char *name, type_t *type)
{
	int		count;
	etype_t	t;

	t = type->type;
	if (t == ev_field)
	{
		t = type->aux_type->type;
	}
	if (t != ev_float && t != ev_vector && t != ev_string
		&& t != ev_entity && t != ev_function)
	{
		PR_ParseError("bad array type");
	}
	if (PR_GetDef(type, name, pr_scope, false) != NULL)
	{
		PR_ParseError("array redefinition");
	}
	if (pr_token_type != tt_immediate
		|| pr_immediate_type != &type_float
		|| pr_immediate._float != (int)pr_immediate._float)
	{
		PR_ParseError("subscript is not integral");
	}
	count = (int)pr_immediate._float;
	if (count < 1 || count > MAX_ARRAY_ELEMENTS)
	{
		PR_ParseError("bad subscript: %d", count);
	}
	LX_Fetch();
	LX_Require("]");
	return count;
}

//==========================================================================
//
// ParseUnion
//
//==========================================================================

static void ParseUnion (void)
{
	const char	*name;
	type_t	*type;
	int	startFieldOffset;
	int	highestFieldOffset;

	LX_Require("{");
	startFieldOffset = pr.size_fields;
	highestFieldOffset = startFieldOffset;
	do
	{
		if (LX_CheckFetch("struct"))
		{
			pr.size_fields = startFieldOffset;
			LX_Require("{");
			do
			{
				type = ParseUnionType();
				do
				{
					name = PR_ParseName();
					PR_GetDef(type, name, pr_scope, true);
				} while (TK_CHECK(TK_COMMA));

				LX_Require(";");
			} while (pr_tokenclass != TK_RBRACE);

			LX_Require("}");
			LX_Require(";");
			if (pr.size_fields > highestFieldOffset)
			{
				highestFieldOffset = pr.size_fields;
			}
		}
		else
		{
			type = ParseUnionType();
			do
			{
				name = PR_ParseName();
				pr.size_fields = startFieldOffset;
				PR_GetDef(type, name, pr_scope, true);
				if (pr.size_fields > highestFieldOffset)
				{
					highestFieldOffset = pr.size_fields;
				}
			} while (TK_CHECK(TK_COMMA));

			LX_Require(";");
		}
	} while (pr_tokenclass != TK_RBRACE);

	LX_Require("}");
	LX_Require(";");
	pr.size_fields = highestFieldOffset;
}

//==========================================================================
//
// ParseUnionType
//
//==========================================================================

static type_t *ParseUnionType (void)
{
	type_t	*type;
	type_t	newType;

	type = PR_ParseType();
	if (type->type == ev_field)
	{
		PR_ParseError("union field types are implicit");
	}
	memset(&newType, 0, sizeof(newType));
	newType.type = ev_field;
	newType.aux_type = type;
	return PR_FindType(&newType);
}

//==========================================================================
//
// ParseFunctionDef
//
//==========================================================================

static void ParseFunctionDef (def_t *def, type_t *type)
{
	int		i;
	function_t	*f;
	dfunction_t	*df;
	int	locals_start;

	locals_start = locals_end = numpr_globals;
	pr_scope = def;
	f = ParseImmediateStatements(type);
	pr_scope = NULL;
	if (numfunctions >= MAX_FUNCTIONS)
		COM_Error("too many functions (maximum %d)", MAX_FUNCTIONS - 1);
	def->initialized = 1;
	G_FUNCTION(def->ofs) = numfunctions;
	f->def = def;

	// Fill in the dfunction
	df = &functions[numfunctions];
	numfunctions++;
	if (f->builtin)
	{
		df->first_statement = -f->builtin;
		def->referenceCount++;
	}
	else
	{
		df->first_statement = f->code;
	}
	df->s_name = CopyString(f->def->name);
	df->s_file = s_file;
	df->numparms =  f->def->type->num_parms;
	df->locals = locals_end-locals_start;
	df->parm_start = locals_start;
	for (i = 0; i < df->numparms; i++)
	{
		df->parm_size[i] = type_size[f->def->type->parm_types[i]->type];
	}
}

//==========================================================================
//
// ParseCStyleFunctionDef
//
//==========================================================================

static void ParseCStyleFunctionDef (const char *funcName, type_t *type)
{
	const char	*name = "???";	// FIXME: init to "???", silence compiler
	type_t	newType;
	type_t	*funcType;
	def_t	*def;
	char	funcIdent[MAX_NAME];
	int	initClass;

	strcpy(funcIdent, funcName);
	memset(&newType, 0, sizeof(newType));
	newType.type = ev_function;
	newType.aux_type = type; // Return type
	newType.num_parms = 0;
	if (!TK_CHECK(TK_RPAREN))
	{
		if (TK_CHECK(TK_ELLIPSIS))
		{ // Variable args
			newType.num_parms = -1;
		}
		else if (!LX_CheckFetch("void"))
		{
			do
			{
				if (newType.num_parms >= MAX_PARMS)
					PR_ParseError("more than %d parameters", MAX_PARMS);
				type = PR_ParseType();
				name = PR_ParseName();
				strcpy(pr_parm_names[newType.num_parms], name);
				newType.parm_types[newType.num_parms] = type;
				newType.num_parms++;
			} while (TK_CHECK(TK_COMMA));
		}
		LX_Require(")");
	}

	funcType = PR_FindType(&newType);
	def = PR_GetDef(funcType, funcIdent, pr_scope, true);

	if (def->initialized)
	{
		PR_ParseError("%s redeclared", funcName);
	}

	if (TK_TEST(TK_LBRACE)
		|| TK_TEST(TK_LBRACKET)
		|| TK_TEST(TK_COLON))
	{
		initClass = pr_tokenclass;
		ParseFunctionDef(def, funcType);
		if (initClass == TK_COLON)
		{
			LX_Require(";");
		}
	}
	else
	{
		LX_Require(";");
	}
}
