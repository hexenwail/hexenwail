/* SPDX-License-Identifier: GPL-2.0-or-later
 * Compare the original loader checks to the live ABI on synthetic images. */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quakedef.h"
#include "widths.inc"

#define PR_CheckProgsExtents C_CheckProgsExtents
#define PR_ValidateDefs C_ValidateDefs
#define PR_ValidateBytecode C_ValidateBytecode
#include "validation.inc"
#undef PR_CheckProgsExtents
#undef PR_ValidateDefs
#undef PR_ValidateBytecode
#define PR_EXEC_LIVE
#include "validation.inc"

static int cases;

static void compare(const char *expected, const char *actual)
{
	cases++;
	if ((!expected != !actual) || (expected && strcmp(expected, actual))) {
		fprintf(stderr, "validation case %d: C: %s; Rust: %s\n", cases,
			expected ? expected : "accepted", actual ? actual : "accepted");
		exit(1);
	}
}

static void extents(dprograms_t h, long len, int last_byte)
{
	/* Deliberately unaligned input: a bundle candidate is not decoded yet. */
	byte raw[257] = {0}, copy[sizeof(raw)];
	int *words = (int *)&h;
	for (size_t i = 0; i < sizeof(h) / 4; ++i)
		words[i] = LittleLong(words[i]);
	memcpy(raw + 1, &h, sizeof(h));
	raw[1 + 183] = last_byte;
	memcpy(copy, raw, sizeof(raw));
	compare(C_CheckProgsExtents((const dprograms_t *)(raw + 1), len),
		PR_CheckProgsExtents((const dprograms_t *)(copy + 1), len));
	if (memcmp(raw, copy, sizeof(raw))) {
		fprintf(stderr, "validation case %d mutated candidate image\n", cases);
		exit(1);
	}
}

static void containers(void)
{
	static const int bad[] = { INT_MIN, -1, 0, 1, 4, 59, 60, 61, 64, 76, 88,
		100, 136, 181, 184, 188, 192, 220, 252, 255, 256, 257, INT_MAX };
	for (int version = 6; version <= 7; ++version) {
		dprograms_t h = { .version = version, .ofs_statements = 60, .numstatements = 1,
			.ofs_globaldefs = 76, .numglobaldefs = 1, .ofs_fielddefs = 88, .numfielddefs = 1,
			.ofs_functions = 100, .numfunctions = 2, .ofs_strings = 181, .numstrings = 3,
			.ofs_globals = 184, .numglobals = 18 };
		extents(h, 256, 0);
		extents(h, 256, 'x');
		for (long len = -1; len <= 256; ++len)
			extents(h, len, 0);
		/* Each lump before/after each other one, including empty, unaligned,
		 * header overlap, huge count, and v6-only fit cases. */
		for (int word = 2; word < 14; ++word) {
			for (size_t k = 0; k < sizeof(bad) / sizeof(*bad); ++k) {
				dprograms_t test = h;
				((int *)&test)[word] = bad[k];
				extents(test, 256, 0);
				if (!(word & 1)) {
					((int *)&test)[word + 1] = 0;
					extents(test, 256, 0);
				}
			}
		}
		h.ofs_strings = 253;
		extents(h, 256, 0); /* strict EOF even when the last byte is NUL */
		h.ofs_globals = 255;
		extents(h, 256, 0); /* globals fail before strings */
		h.version = -1;
		extents(h, 256, 0);
	}
}

static void definitions(void)
{
	static const int types[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 0x7fff };
	static const int offsets[] = { INT_MIN, -1, 0, 5, 6, 7, 8, 9, 10, INT_MAX };
	compare(C_ValidateDefs(NULL, 0, NULL, 0, 0, 0), PR_ValidateDefs(NULL, 0, NULL, 0, 0, 0));
	for (int table = 0; table < 2; ++table)
	for (size_t t = 0; t < sizeof(types) / sizeof(*types); ++t)
	for (int save = 0; save <= DEF_SAVEGLOBAL; save += DEF_SAVEGLOBAL)
	for (size_t k = 0; k < sizeof(offsets) / sizeof(*offsets); ++k) {
		ddef_t defs[2][2] = {0};
		defs[table][1].type = types[t] | save;
		defs[table][1].ofs = offsets[k];
		/* A bad field must not mask a bad global. */
		if (!table)
			defs[1][0].ofs = -1;
		compare(C_ValidateDefs(defs[0], 2, defs[1], 2, 8, 10),
			PR_ValidateDefs(defs[0], 2, defs[1], 2, 8, 10));
	}
}

static void code(const dstatement_t *st, int n, const dfunction_t *fn, int nf,
		 qboolean v6, int slack, int allow_copy)
{
	qboolean pad_c = true, pad_rs = true;
	compare(C_ValidateBytecode(st, n, fn, nf, 32, v6, slack, allow_copy ? &pad_c : NULL),
		PR_ValidateBytecode(st, n, fn, nf, 32, v6, slack, allow_copy ? &pad_rs : NULL));
	if (pad_c != pad_rs) {
		fprintf(stderr, "validation case %d: C tail %d, Rust tail %d\n", cases, pad_c, pad_rs);
		exit(1);
	}
}

static void functions(void)
{
	static const int bounds[] = { INT_MIN, -88, -1, 0, 1, 2, 3, 8, 9, 29, 30, 32, 33, INT_MAX };
	dstatement_t st[2] = {0};
	dfunction_t fn[2] = {0};
	code(NULL, 0, fn, 2, false, 0, 1);
	code(st, 2, NULL, 0, false, 0, 1);
	for (size_t i = 0; i < sizeof(bounds) / sizeof(*bounds); ++i) {
		int n = bounds[i];
		fn[1] = (dfunction_t){ .first_statement = n };
		code(st, 2, fn, 2, false, 0, 1);
		fn[1] = (dfunction_t){ .first_statement = -88, .parm_start = INT_MAX,
			.locals = -1, .numparms = n };
		code(st, 2, fn, 2, false, 0, 1);
		fn[1] = (dfunction_t){ .parm_start = n, .numparms = 1, .parm_size = {3} };
		code(st, 2, fn, 2, false, 0, 1);
		fn[1] = (dfunction_t){ .parm_start = 2, .locals = n };
		code(st, 2, fn, 2, false, 0, 1);
	}
	fn[1] = (dfunction_t){ .numparms = MAX_PARMS, .parm_start = 8 };
	memset(fn[1].parm_size, 3, sizeof(fn[1].parm_size));
	for (int j = 0; j < MAX_PARMS; ++j) {
		fn[1].parm_size[j] = 255;
		code(st, 2, fn, 2, false, 0, 1);
		fn[1].parm_size[j] = 3;
	}
	code(st, 2, fn, 2, false, 0, 1);
	fn[1].parm_start++;
	code(st, 2, fn, 2, false, 0, 1);
}

static void operands(void)
{
	static const int bounds[] = { INT_MIN, -2, -1, 0, 1, 2, 29, 30, 31, 32, 65534, 65535, INT_MAX };
	dfunction_t fn = {0};
	dstatement_t st[3] = {0};
	for (int op = OP_DONE; op <= OP_CASERANGE + 1; ++op) {
		st[1] = (dstatement_t){ .op = op, .a = 1, .b = 1, .c = 1 };
		for (int arg = 0; arg < 3; ++arg) {
			int *p = arg == 0 ? &st[1].a : arg == 1 ? &st[1].b : &st[1].c;
			for (size_t i = 0; i < sizeof(bounds) / sizeof(*bounds); ++i) {
				*p = bounds[i];
				for (int slack = 0; slack <= 3; ++slack)
				for (int copy = 0; copy <= 1; ++copy) {
					code(st, 3, &fn, 1, false, slack, copy);
					code(st, 3, &fn, 1, true, slack, copy);
				}
			}
			*p = 1;
		}
		st[1].b = st[1].c = 0;
		code(st, 2, &fn, 1, false, 0, 1); /* last-op fallthrough */
	}
	st[1] = (dstatement_t){ .op = OP_CALL2, .b = 31, .c = 32 };
	code(st, 3, &fn, 1, false, 0, 1); /* tail request followed by invalid read */
	st[1].op = 65535;
	code(st, 3, &fn, 1, true, 0, 1);
}

/* Use the actual relocation loop on both paths. Preserve untouched branch
 * deltas and implicit Quake CALL arguments, and stop on the same bad word. */
#undef PR_EXEC_LIVE
#define PR_CrossOperands C_CrossOperands
#include "cross.inc"
#undef PR_CrossOperands
#define PR_EXEC_LIVE
#include "cross.inc"

static void crossover(void)
{
	static const int offsets[] = { -1, 0, 1, 28, 29, 30, 31, 32, 65535 };
	int remap[32];
	for (int i = 0; i < 32; ++i)
		remap[i] = i < RESERVED_OFS ? i : 64 + i;
	for (int op = OP_DONE; op <= OP_CASERANGE; ++op)
	for (int arg = 0; arg < 3; ++arg)
	for (size_t k = 0; k < sizeof(offsets) / sizeof(*offsets); ++k) {
		dstatement_t c[3] = { { .op = OP_RETURN, .a = 28 },
			{ .op = op, .a = 28, .b = 29, .c = 28 },
			{ .op = OP_DONE, .a = 28 } }, rs[3];
		int *p = arg == 0 ? &c[1].a : arg == 1 ? &c[1].b : &c[1].c;
		int bad_c = 0, bad_rs = 0;
		*p = offsets[k];
		memcpy(rs, c, sizeof(c));
		int i = C_CrossOperands(c, 3, remap, 32, 64, &bad_c);
		int j = PR_CrossOperands(rs, 3, remap, 32, 64, &bad_rs);
		if (i != j || bad_c != bad_rs || memcmp(c, rs, sizeof(c))) {
			fprintf(stderr, "crossover mismatch: op %d argument %d offset %d\n", op, arg, offsets[k]);
			exit(1);
		}
		cases++;
	}
}

int main(void)
{
	containers();
	definitions();
	functions();
	operands();
	crossover();
	printf("VM validation: %d C/Rust comparisons (extents, definitions, functions, all opcodes, crossover)\n", cases);
	return 0;
}
