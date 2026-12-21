/*
 * sv_checkbottom_test.c -- SV_CheckBottom's corner box comes from the entity
 * itself, not from a world clip hull.  Issue #278.
 *
 * Copyright (C) 2026  Hexenwail contributors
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

/*
 * WHAT THIS PINS
 *
 * SV_CheckBottom samples the four corners under an entity and refuses the move
 * if any of them is off an edge.  Which corners it samples is decided by two
 * lines at the top of the function:
 *
 *	VectorAdd (ent->v.origin, ent->v.mins, mins);
 *	VectorAdd (ent->v.origin, ent->v.maxs, maxs);
 *
 * Raven left a block after those two that overwrites mins/maxs with the WORLD
 * CLIP HULL's fixed box -- +/-16 through +/-48 in x/y -- commented out.  It was
 * uncommented in this tree in "Hexenwail: SDL3/GL4.3 modernization (2025-2026)"
 * and shipped for six months, pushing the corner samples up to 32 units outside
 * the monster's real footprint, so monsters refused steps uHexen2 allows.
 * Reverted in #278; the long comment on the dead block in
 * engine/rust/sv_move/tests/sv_move_h2.c (moved there verbatim from
 * engine/hexen2/sv_move.c, #455) has the full account.
 *
 * WHY SOURCE TEXT AND NOT A UNIT CALL
 *
 * Same reason as brush_render_state_test.c's ordering cases and
 * vid_restart_context_test.c: SV_CheckBottom cannot be linked here.  It reaches
 * sv.models[], sv.edicts, SV_Move, SV_PointContents and Con_Printf, which means
 * quakedef.h and most of the server.  A test that reimplemented the corner
 * arithmetic would only restate it and would have passed the whole time the bug
 * was live -- the bug was not wrong arithmetic, it was an extra assignment.  So
 * the invariant asserted is the one that actually broke: within the function,
 * before the corner loop, mins and maxs are each written exactly once, and from
 * the entity's own bbox.
 *
 * Both server copies are checked.  HexenWorld's (now sv_move_hw.c) has never
 * carried the block; pinning it too stops a future port from copying the wrong
 * one back across.
 *
 * WHERE THE CODE IS NOW
 *
 * SV_CheckBottom is engine/rust/src/sv_move.rs (#455).  The C originals moved
 * verbatim to engine/rust/sv_move/tests/sv_move_{h2,hw}.c, where the
 * differential harness holds the Rust to them, log lines included.  So the
 * two C checks below pin the reference, and CheckRust pins the port the same
 * way: one write each of mins and maxs before the corner loop, from the
 * entity's own bbox, and every exit through SV_DebugMoveStep_Call.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * CMake passes the engine source dir explicitly, which is cwd-independent.
 * CI may compile this file directly with plain cc and no -D, so fall back to
 * __FILE__ with the "tests/" tail stripped rather than failing to build.
 */
static const char *EngineSourceDir (void)
{
#ifdef SV_CHECKBOTTOM_TEST_ENGINE_SOURCE_DIR
	return SV_CHECKBOTTOM_TEST_ENGINE_SOURCE_DIR;
#else
	static char	dir[1024];
	const char	*self = __FILE__;
	const char	*tail = strstr(self, "tests/");
	size_t		len;

	if (!tail || tail == self)
		return ".";

	len = (size_t)(tail - self) - 1;	/* drop the separator too */
	if (len >= sizeof(dir))
		return ".";

	memcpy(dir, self, len);
	dir[len] = '\0';
	return dir;
#endif
}

static char *ReadSourceFile (const char *relative_path)
{
	char	path[1024];
	FILE	*f;
	long	size;
	char	*text;

	if ((size_t)snprintf(path, sizeof(path), "%s/%s", EngineSourceDir(),
			     relative_path) >= sizeof(path))
	{
		fprintf(stderr, "checkbottom: path too long: %s\n", relative_path);
		return NULL;
	}

	f = fopen(path, "rb");
	if (!f)
	{
		fprintf(stderr, "checkbottom: cannot open %s\n", path);
		return NULL;
	}

	if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 ||
	    fseek(f, 0, SEEK_SET) != 0)
	{
		fprintf(stderr, "checkbottom: cannot size %s\n", path);
		fclose(f);
		return NULL;
	}

	text = (char *) malloc((size_t)size + 1);
	if (!text)
	{
		fclose(f);
		return NULL;
	}

	if (fread(text, 1, (size_t)size, f) != (size_t)size)
	{
		fprintf(stderr, "checkbottom: cannot read %s\n", path);
		free(text);
		fclose(f);
		return NULL;
	}

	text[size] = '\0';
	fclose(f);
	return text;
}

/*
 * Blank out comments in place, so a dead block reads as absent while keeping
 * every byte offset and newline intact for the line numbers in failures.
 * String and char literals are tracked because live code may legitimately hold
 * comment punctuation inside one, and a stripper that ignored them could open a
 * comment that never closes and hide the rest of the function.
 */
static void StripComments (char *text)
{
	enum { CODE, LINE_COMMENT, BLOCK_COMMENT, STRING, CHARLIT } state = CODE;
	char	*p;

	for (p = text; *p; p++)
	{
		switch (state)
		{
		case CODE:
			if (p[0] == '/' && p[1] == '/')
			{
				state = LINE_COMMENT;
				p[0] = p[1] = ' ';
				p++;
			}
			else if (p[0] == '/' && p[1] == '*')
			{
				state = BLOCK_COMMENT;
				p[0] = p[1] = ' ';
				p++;
			}
			else if (p[0] == '"')
				state = STRING;
			else if (p[0] == '\'')
				state = CHARLIT;
			break;

		case LINE_COMMENT:
			if (p[0] == '\n')
				state = CODE;
			else
				p[0] = ' ';
			break;

		case BLOCK_COMMENT:
			if (p[0] == '*' && p[1] == '/')
			{
				state = CODE;
				p[0] = p[1] = ' ';
				p++;
			}
			else if (p[0] != '\n')
				p[0] = ' ';
			break;

		case STRING:
			if (p[0] == '\\' && p[1])
				p++;
			else if (p[0] == '"')
				state = CODE;
			break;

		case CHARLIT:
			if (p[0] == '\\' && p[1])
				p++;
			else if (p[0] == '\'')
				state = CODE;
			break;
		}
	}
}

/* Count non-overlapping occurrences of needle in [begin, end). */
static int CountIn (const char *begin, const char *end, const char *needle)
{
	size_t	len = strlen(needle);
	int	n = 0;

	while (begin + len <= end)
	{
		const char *hit = strstr(begin, needle);

		if (!hit || hit + len > end)
			break;
		n++;
		begin = hit + len;
	}

	return n;
}

static int IsIdentChar (char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c >= '0' && c <= '9') || c == '_';
}

/*
 * Every `return' token in [begin, end) -- whatever follows it: a space, a tab,
 * a newline or a parenthesis -- and how many of them are exactly
 *
 *	return SV_DebugMoveStep_Call (ent, mins, maxs, true|false, ...);
 *
 * with nothing between the call's closing parenthesis and the semicolon, so
 * "Call (...) && false" or a flag that is not a literal does not count.  The
 * text has had its comments blanked; string literals are skipped when matching
 * the call's parentheses, because the reason strings hold their own.
 */
static void CountReturns (const char *begin, const char *end, int *returns,
			  int *logged, char *flags, size_t flagsize)
{
	static const char	call[] = "SV_DebugMoveStep_Call (ent, mins, maxs, ";
	const char		*p;

	*returns = *logged = 0;
	flags[0] = '\0';
	for (p = begin; p + 6 <= end; p++)
	{
		const char	*q;
		int		depth;
		char		flag;

		if (strncmp(p, "return", 6) != 0 ||
		    (p > begin && IsIdentChar(p[-1])) ||
		    (p + 6 < end && IsIdentChar(p[6])))
			continue;
		(*returns)++;

		for (q = p + 6; q < end && (*q == ' ' || *q == '\t' || *q == '\n'); q++)
			;
		if (q == p + 6 || strncmp(q, call, sizeof(call) - 1) != 0)
			continue;
		q += sizeof(call) - 1;
		if (strncmp(q, "true,", 5) != 0 && strncmp(q, "false,", 6) != 0)
			continue;
		flag = (*q == 't') ? 'T' : 'F';

		/* the call's own '(' is the one just before "ent" */
		depth = 1;
		while (q < end && depth > 0)
		{
			if (*q == '"')
			{
				for (q++; q < end && *q != '"'; q++)
					if (*q == '\\')
						q++;
			}
			else if (*q == '(')
				depth++;
			else if (*q == ')')
				depth--;
			q++;
		}
		while (q < end && (*q == ' ' || *q == '\t' || *q == '\n'))
			q++;
		if (depth == 0 && q < end && *q == ';')
		{
			size_t n = strlen(flags);

			(*logged)++;
			if (n + 1 < flagsize)
			{
				flags[n] = flag;
				flags[n + 1] = '\0';
			}
		}
	}
}

/*
 * The region under test: from SV_CheckBottom's signature to the comment that
 * opens the corner sampling.  Everything that can redefine the corner box lives
 * in there; the traces below it are not this test's business.
 *
 * The anchor is a code line rather than the comment above it, because the
 * comments are blanked before this runs.
 */
#define	CORNER_LOOP_ANCHOR	"start[2] = mins[2] - 1;"

static int CheckOneCopy (const char *path)
{
	char		*text = ReadSourceFile(path);
	const char	*head, *end;
	int		failed = 0;
	int		n;

	if (!text)
		return 1;

	StripComments(text);

	head = strstr(text, "qboolean SV_CheckBottom (edict_t *ent)");
	if (!head)
	{
		fprintf(stderr, "checkbottom: SV_CheckBottom not found in %s\n", path);
		free(text);
		return 1;
	}

	end = strstr(head, CORNER_LOOP_ANCHOR);
	if (!end)
	{
		fprintf(stderr, "checkbottom: %s: cannot find `%s' after "
			"SV_CheckBottom -- the corner loop was rewritten, so this "
			"test no longer knows what it is checking\n",
			path, CORNER_LOOP_ANCHOR);
		free(text);
		return 1;
	}

	/*
	 * 1. The clip-hull box must not reach the corner samples at all.  Naming
	 *    any of these in live code before the corner loop is the regression.
	 */
	{
		static const char *const banned[] =
		{
			"clip_mins", "clip_maxs", "wclip_hull", "->hulls["
		};
		unsigned int i;

		for (i = 0; i < sizeof(banned) / sizeof(banned[0]); i++)
		{
			if (CountIn(head, end, banned[i]) != 0)
			{
				fprintf(stderr, "checkbottom: %s: SV_CheckBottom "
					"references `%s' in live code before the corner "
					"loop.  The corner box must be the entity's own "
					"bbox, not a world clip hull -- see issue #278.\n",
					path, banned[i]);
				failed = 1;
			}
		}
	}

	/*
	 * 2. mins and maxs are each written exactly once before the corner loop,
	 *    and from the entity's own bbox.  This is the invariant the bug broke:
	 *    the first pair of VectorAdds was correct the whole time and a second
	 *    pair overwrote them.
	 */
	n = CountIn(head, end, "VectorAdd (ent->v.origin, ent->v.mins, mins);");
	if (n != 1)
	{
		fprintf(stderr, "checkbottom: %s: expected exactly 1 "
			"`VectorAdd (ent->v.origin, ent->v.mins, mins);' before the "
			"corner loop, found %d\n", path, n);
		failed = 1;
	}

	n = CountIn(head, end, "VectorAdd (ent->v.origin, ent->v.maxs, maxs);");
	if (n != 1)
	{
		fprintf(stderr, "checkbottom: %s: expected exactly 1 "
			"`VectorAdd (ent->v.origin, ent->v.maxs, maxs);' before the "
			"corner loop, found %d\n", path, n);
		failed = 1;
	}

	/*
	 * 3. Nothing else assigns mins or maxs in between.  Catches a revival
	 *    written with different spelling -- VectorCopy, a bare index write, or
	 *    another VectorAdd from some other source.
	 */
	if (CountIn(head, end, ", mins);") != 1 ||
	    CountIn(head, end, ", maxs);") != 1)
	{
		fprintf(stderr, "checkbottom: %s: SV_CheckBottom writes mins/maxs "
			"more than once before the corner loop (%d/%d writes).  The "
			"corner box must be the entity's own bbox -- see issue #278.\n",
			path, CountIn(head, end, ", mins);"),
			CountIn(head, end, ", maxs);"));
		failed = 1;
	}
	if (CountIn(head, end, "mins[0] =") != 0 ||
	    CountIn(head, end, "mins[1] =") != 0 ||
	    CountIn(head, end, "mins[2] =") != 0 ||
	    CountIn(head, end, "maxs[0] =") != 0 ||
	    CountIn(head, end, "maxs[1] =") != 0 ||
	    CountIn(head, end, "maxs[2] =") != 0)
	{
		fprintf(stderr, "checkbottom: %s: SV_CheckBottom assigns a mins/maxs "
			"component directly before the corner loop -- see issue #278.\n",
			path);
		failed = 1;
	}

	/*
	 * 4. Every exit reports itself to a negative sv_debugmovestep (#282).  A
	 *    return that skips SV_DebugMoveStep_Call makes call-level logs lie by
	 *    omission -- the exact "zero lines, so it was never called" misreading
	 *    the per-call lines exist to prevent.  Whole function body this time,
	 *    up to its closing brace in column 0.
	 */
	{
		const char	*body_end = strstr(head, "\n}\n");
		int		returns, logged;
		char		flags[16];

		if (!body_end)
		{
			fprintf(stderr, "checkbottom: %s: cannot find the end of "
				"SV_CheckBottom\n", path);
			failed = 1;
		}
		else
		{
			CountReturns(head, body_end, &returns, &logged, flags, sizeof(flags));
			/* ...and no call outside a return, which would log a
			 * decision the function did not make. */
			if (CountIn(head, body_end, "SV_DebugMoveStep_Call") != logged)
			{
				fprintf(stderr, "checkbottom: %s: SV_CheckBottom calls "
					"SV_DebugMoveStep_Call %d times, but only %d are "
					"its own returns (#282).\n", path,
					CountIn(head, body_end, "SV_DebugMoveStep_Call"),
					logged);
				failed = 1;
			}
			else if (returns < 4 || returns != logged)
			{
				fprintf(stderr, "checkbottom: %s: SV_CheckBottom has %d "
					"returns, %d of them through SV_DebugMoveStep_Call; "
					"every exit must report the call (#282).\n",
					path, returns, logged);
				failed = 1;
			}
			/* The four exits, in source order: fast path passes,
			 * midpoint fails, corner fails, traced passes.  A flag
			 * that disagrees makes the log say pass for a refusal. */
			else if (strcmp(flags, "TFFT") != 0)
			{
				fprintf(stderr, "checkbottom: %s: SV_CheckBottom's "
					"logged exits report %s, expected TFFT (fast pass, "
					"midpoint fail, corner fail, traced pass) (#282).\n",
					path, flags);
				failed = 1;
			}
		}
	}

	free(text);
	return failed;
}

/*
 * Self-test for the stripper.  A stripper that silently failed open would make
 * every case above pass vacuously, which is the one way this test could lie.
 */
static int CheckStripper (void)
{
	char	buf[] =
		"a /* x */ b // y\n"		/* block then line comment */
		"c \"/* not a comment */\" d '\\''\n"	/* literals are not comments */
		"e /* z\nzz */ f";		/* block comment across a newline */
	static const char expect[] =
		"a" "         " "b" "     " "\n"
		"c \"/* not a comment */\" d '\\''\n"
		"e" "     " "\n" "      " "f";

	StripComments(buf);
	if (strcmp(buf, expect) != 0)
	{
		fprintf(stderr, "checkbottom: comment stripper is wrong.\n"
			"  got:      [%s]\n  expected: [%s]\n", buf, expect);
		return 1;
	}

	return 0;
}

/*
 * The port.  The stripper reads Rust's comments and strings the way it reads
 * C's; sv_move.rs keeps loop labels and lifetimes out of SV_CheckBottom, whose
 * leading quote would read as a char literal here.
 */
#define	RUST_PATH		"rust/src/sv_move.rs"
#define	RUST_HEAD		"pub unsafe extern \"C\" fn SV_CheckBottom(ent: *mut u8) -> c_int {"
#define	RUST_CORNER_ANCHOR	"corners_over_solid(&mins, &maxs)"

/*
 * Writes to the variable `name' in [begin, end): the identifier on its own,
 * optionally indexed (any index), then an assignment operator -- `=' that is
 * not `==', or a compound `+=' `-=' `*=' `/=' `|=' `&=' `^='.  Comparisons
 * and reads do not count.
 */
static int CountWrites (const char *begin, const char *end, const char *name)
{
	size_t		len = strlen(name);
	const char	*p = begin;
	int		n = 0;

	while (p < end)
	{
		const char *hit = strstr(p, name);
		const char *q;

		if (!hit || hit + len > end)
			break;
		p = hit + len;
		if ((hit > begin && IsIdentChar(hit[-1])) || IsIdentChar(hit[len]))
			continue;
		q = hit + len;
		while (q < end && (*q == ' ' || *q == '\t' || *q == '\n'))
			q++;
		if (*q == '[')
		{
			int depth = 0;
			for (; q < end; q++)
			{
				if (*q == '[')
					depth++;
				else if (*q == ']' && --depth == 0)
				{
					q++;
					break;
				}
			}
		}
		while (q < end && (*q == ' ' || *q == '\t' || *q == '\n'))
			q++;
		if (q < end && strchr("+-*/|&^", *q) && q + 1 < end && q[1] == '=')
			n++;
		else if (q < end && *q == '=' && (q + 1 >= end || q[1] != '='))
			n++;
	}
	return n;
}

static int CheckRust (void)
{
	char		*text = ReadSourceFile(RUST_PATH);
	const char	*head, *end, *body_end;
	int		failed = 0;
	unsigned int	i;
	static const char *const banned[] =
	{
		"clip_mins", "clip_maxs", "hulls"
	};
	/* the corner box escapes CountWrites through a pointer or a borrow;
	 * the function never needs either, only as_ptr for the diagnostics */
	static const char *const banned_anywhere[] =
	{
		"mins.as_mut_ptr", "maxs.as_mut_ptr", "&mut mins", "&mut maxs",
		"copy_from", "copy_nonoverlapping", "ptr::write", "write_bytes",
		"mins.iter_mut", "maxs.iter_mut", "mins.fill", "maxs.fill",
		"mins.swap", "maxs.swap", "clip_mins", "clip_maxs", "hulls"
	};

	if (!text)
		return 1;
	StripComments(text);

	head = strstr(text, RUST_HEAD);
	end = head ? strstr(head, RUST_CORNER_ANCHOR) : NULL;
	body_end = head ? strstr(head, "\n}\n") : NULL;
	if (!head || !end || !body_end || end > body_end)
	{
		fprintf(stderr, "checkbottom: %s: cannot find SV_CheckBottom, its "
			"corner loop `%s' or its end\n", RUST_PATH, RUST_CORNER_ANCHOR);
		free(text);
		return 1;
	}

	for (i = 0; i < sizeof(banned) / sizeof(banned[0]); i++)
	{
		if (CountIn(head, end, banned[i]) != 0)
		{
			fprintf(stderr, "checkbottom: %s: SV_CheckBottom has `%s' "
				"before the corner loop.  The corner box must be the "
				"entity's own bbox, written once -- see issue #278.\n",
				RUST_PATH, banned[i]);
			failed = 1;
		}
	}
	for (i = 0; i < sizeof(banned_anywhere) / sizeof(banned_anywhere[0]); i++)
	{
		if (CountIn(head, body_end, banned_anywhere[i]) != 0)
		{
			fprintf(stderr, "checkbottom: %s: SV_CheckBottom has `%s', "
				"which can rewrite the corner box -- see issue #278.\n",
				RUST_PATH, banned_anywhere[i]);
			failed = 1;
		}
	}
	/* In the WHOLE function, not just before the corner loop: mins and maxs
	 * are each written twice -- the zeroed declaration and the one write
	 * from the entity's bbox, which must come before the corner loop. */
	if (CountIn(head, end, "mins[i] = *origin.add(i) + *v(ent, f.v_mins).add(i);") != 1 ||
	    CountIn(head, end, "maxs[i] = *origin.add(i) + *v(ent, f.v_maxs).add(i);") != 1 ||
	    CountIn(head, end, "let mut mins = [0.0f32; 3];") != 1 ||
	    CountIn(head, end, "let mut maxs = [0.0f32; 3];") != 1 ||
	    CountWrites(head, body_end, "mins") != 2 ||
	    CountWrites(head, body_end, "maxs") != 2)
	{
		fprintf(stderr, "checkbottom: %s: SV_CheckBottom must write mins and "
			"maxs exactly once, before the corner loop, from origin + "
			"v.mins / v.maxs (#278); found %d/%d writes in all.\n", RUST_PATH,
			CountWrites(head, body_end, "mins"), CountWrites(head, body_end, "maxs"));
		failed = 1;
	}

	/* every exit through SV_DebugMoveStep_Call (#282): three returns and the
	 * tail expression, and no call that is not an exit */
	if (CountIn(head, body_end, "return ") != 3 ||
	    CountIn(head, body_end, "return SV_DebugMoveStep_Call(") != 3 ||
	    CountIn(head, body_end, "SV_DebugMoveStep_Call(") != 4 ||
	    !strstr(head, "\n    SV_DebugMoveStep_Call(") ||
	    strstr(head, "\n    SV_DebugMoveStep_Call(") > body_end)
	{
		fprintf(stderr, "checkbottom: %s: every SV_CheckBottom exit must go "
			"through SV_DebugMoveStep_Call, and nothing else may call it "
			"(#282).\n", RUST_PATH);
		failed = 1;
	}

	free(text);
	return failed;
}

int main (void)
{
	static const char *const copies[] =
	{
		"rust/sv_move/tests/sv_move_h2.c",
		"rust/sv_move/tests/sv_move_hw.c"
	};
	unsigned int i;
	int failed = CheckStripper();

	for (i = 0; i < sizeof(copies) / sizeof(copies[0]); i++)
	{
		if (CheckOneCopy(copies[i]) != 0)
			failed = 1;
	}
	if (CheckRust() != 0)
		failed = 1;

	return failed;
}
