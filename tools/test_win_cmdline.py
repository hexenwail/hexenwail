#!/usr/bin/env python3
"""The Windows entry points read their arguments as UTF-8 (#647 follow-up).

WinMain used to split the ANSI lpCmdLine by hand: it dropped every byte
above 126, so `-basedir C:\\Jeux\\Donn\u00e9es` reached the engine without
its non-ASCII letters, and it knew no quotes, so `-basedir "C:\\My Games"`
became two arguments.  h2ded's and hwsv's main() took the C runtime's ANSI
argv, which cannot spell anything outside the ANSI codepage.  Now all three
call Sys_GetUTF8Argv (engine/h2shared/sys_cmdline.c): GetCommandLineW split
by CommandLineToArgvW, each argument converted with CP_UTF8 into storage
that lives for the whole run.

This compiles the real sys_cmdline.c on Linux against a stub windows.h whose
WideCharToMultiByte follows Windows' documented behaviour (CP_UTF8 turns an
unpaired surrogate into U+FFFD, or fails under WC_ERR_INVALID_CHARS; returns
0 and has written a partial result when the buffer is short; CP_ACP stands
in as codepage 1252 restricted to ASCII, '?' for the rest) and whose
CommandLineToArgvW follows its documented quoting rules, and checks:

  * ASCII identity: an unquoted ASCII command line gives exactly the argv
    the old WinMain splitter (frozen below from b7d850db7) gave, cap included;
  * a quoted path keeps its spaces;
  * a Latin-1 letter, CJK and a 4-byte emoji (a surrogate pair) arrive as
    their exact UTF-8 bytes, in arguments and in argv[0];
  * an unpaired surrogate (high or low) becomes U+FFFD, no crash;
  * at most MAX_NUM_ARGVS arguments, argv[n] is NULL, no slot past it is
    written;
  * an empty command line gives the one argument CommandLineToArgvW does;
  * the core never writes past the buffer it is given, and a short one fails;
  * each failure (CommandLineToArgvW, malloc, a conversion) returns 0, frees
    what it took, and leaves no slot pointing at freed memory;

and pins the wiring: each sys_win.c includes sys_cmdline.h and calls
Sys_GetUTF8Argv(..., MAX_NUM_ARGVS) into an array of MAX_NUM_ARGVS + 1,
before main() first reads argv; WinMain puts GetModuleFileNameW's full path
back in argv[0] and keeps the old split only as the fallback; sys_cmdline.c
is compiled into the client, h2ded and hwsv on Windows, and each links
shell32.

Every run also applies a list of mutations to the sources and requires each
to be caught, so a check that has gone blind fails here.  Stock python3 and
a C compiler; extended.yml.

  python3 tools/test_win_cmdline.py
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HELPER = "engine/h2shared/sys_cmdline.c"
HELPER_H = "engine/h2shared/sys_cmdline.h"
CMAKE = "engine/CMakeLists.txt"
CLIENT = "engine/hexen2/sys_win.c"
H2DED = "engine/hexen2/server/sys_win.c"
HWSV = "engine/hexenworld/server/sys_win.c"
MAX_NUM_ARGVS = 50   # both quakedef.h files; pinned in static_check

STUB_WINDOWS_H = r'''
#ifndef STUB_WINDOWS_H
#define STUB_WINDOWS_H
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned short WCHAR;
typedef WCHAR *LPWSTR;
typedef const WCHAR *LPCWSTR;
typedef char *LPSTR;
typedef const char *LPCSTR;
typedef int BOOL;
typedef BOOL *LPBOOL;
typedef unsigned int UINT;
typedef unsigned long DWORD;
typedef void *HLOCAL;
#define CP_ACP 0
#define CP_UTF8 65001
#define WC_ERR_INVALID_CHARS 0x80
#define WC_NO_BEST_FIT_CHARS 0x400

/* failure injection and bookkeeping, set by the harness */
static const WCHAR *stub_cmdline;
static int stub_cmdline_fail, stub_malloc_fail, stub_wc_fail_at, stub_wc_calls;
static int stub_mallocs, stub_frees, stub_local_allocs, stub_local_frees;
static size_t stub_last_malloc;

static void *stub_malloc (size_t n)
{
	if (stub_malloc_fail)
		return NULL;
	stub_mallocs++;
	stub_last_malloc = n;
	return malloc(n);
}
static void stub_free (void *p)
{
	if (p)
		stub_frees++;
	free(p);
}
#define malloc(n) stub_malloc(n)
#define free(p) stub_free(p)

static int stub_utf8_put (unsigned cp, char *out, int pos, int cap, int *ok)
{
	unsigned char b[4];
	int n, k;
	if (cp < 0x80) { b[0] = cp; n = 1; }
	else if (cp < 0x800) { b[0] = 0xC0 | (cp >> 6); b[1] = 0x80 | (cp & 63); n = 2; }
	else if (cp < 0x10000) { b[0] = 0xE0 | (cp >> 12); b[1] = 0x80 | ((cp >> 6) & 63); b[2] = 0x80 | (cp & 63); n = 3; }
	else { b[0] = 0xF0 | (cp >> 18); b[1] = 0x80 | ((cp >> 12) & 63); b[2] = 0x80 | ((cp >> 6) & 63); b[3] = 0x80 | (cp & 63); n = 4; }
	for (k = 0; k < n; k++)
	{
		if (out && cap)
		{
			if (pos + k >= cap) { *ok = 0; return pos + k; }
			out[pos + k] = (char) b[k];
		}
	}
	return pos + n;
}

/* Windows' documented behaviour: cchWideChar -1 converts through the NUL
 * and counts it; cbMultiByte 0 returns the size needed; a short buffer
 * returns 0 having written what fitted; CP_UTF8 takes no default char. */
static int WideCharToMultiByte (UINT cp, DWORD flags, LPCWSTR w, int wn,
				LPSTR out, int cap, LPCSTR defchar, LPBOOL useddef)
{
	int i = 0, pos = 0, ok = 1;
	stub_wc_calls++;
	if (stub_wc_fail_at && stub_wc_calls == stub_wc_fail_at)
		return 0;
	if (wn != -1 || cap < 0)
		return 0;
	if (cp == CP_UTF8 && (defchar || useddef))
		return 0;
	for (;;)
	{
		unsigned c = w[i++];
		if (cp == CP_UTF8)
		{
			if (c >= 0xD800 && c <= 0xDBFF && w[i] >= 0xDC00 && w[i] <= 0xDFFF)
				c = 0x10000 + ((c - 0xD800) << 10) + (w[i++] - 0xDC00);
			else if (c >= 0xD800 && c <= 0xDFFF)
			{
				if (flags & WC_ERR_INVALID_CHARS)
					return 0;
				c = 0xFFFD;
			}
			pos = stub_utf8_put(c, out, pos, cap, &ok);
		}
		else	/* "ANSI": ASCII, '?' for anything else, one byte each */
		{
			if (c >= 0xD800 && c <= 0xDBFF && w[i] >= 0xDC00 && w[i] <= 0xDFFF)
				i++;
			pos = stub_utf8_put(c < 0x80 ? c : '?', out, pos, cap, &ok);
		}
		if (!ok)
			return 0;
		if (c == 0)
			return pos;
	}
}

static LPCWSTR GetCommandLineW (void)
{
	return stub_cmdline;
}

static const WCHAR stub_exe_path[] = u"C:\\Games\\hexenwail.exe";

static int stub_is_space (WCHAR c)
{
	return c == ' ' || c == '\t';
}

/* CommandLineToArgvW's documented rules.  argv[0]: up to the next quote if
 * it starts with one, else up to whitespace, no backslash processing; an
 * empty command line gives the executable's path.  The rest: whitespace
 * outside quotes separates; 2n backslashes and a quote are n backslashes
 * and toggle quoting; 2n+1 and a quote are n and a literal quote; other
 * backslashes are literal.  One LocalAlloc block, freed by LocalFree. */
static LPWSTR *CommandLineToArgvW (LPCWSTR cmd, int *argc)
{
	size_t len = 0, i, nargs = 0;
	LPWSTR *argv;
	WCHAR *out;
	const WCHAR *p;
	int pass;

	if (stub_cmdline_fail)
		return NULL;
	if (!cmd[0])
		cmd = stub_exe_path;
	while (cmd[len])
		len++;
	argv = NULL;
	out = NULL;
	for (pass = 0; pass < 2; pass++)
	{
		size_t a = 0, o = 0;
		int inq = 0;
		p = cmd;
		if (pass)
		{
			argv[0] = out;
		}
		if (*p == '"')
		{
			p++;
			while (*p && *p != '"') { if (pass) out[o] = *p; o++; p++; }
			if (*p) p++;
		}
		else
			while (*p && !stub_is_space(*p)) { if (pass) out[o] = *p; o++; p++; }
		if (pass) out[o] = 0;
		o++;
		a = 1;
		for (;;)
		{
			while (stub_is_space(*p))
				p++;
			if (!*p)
				break;
			if (pass) argv[a] = out + o;
			a++;
			for (;;)
			{
				if (*p == '\\')
				{
					size_t bs = 0;
					while (*p == '\\') { bs++; p++; }
					if (*p == '"')
					{
						for (i = 0; i < bs / 2; i++) { if (pass) out[o] = '\\'; o++; }
						if (bs & 1) { if (pass) out[o] = '"'; o++; }
						else inq = !inq;
						p++;
					}
					else
						for (i = 0; i < bs; i++) { if (pass) out[o] = '\\'; o++; }
					continue;
				}
				if (!*p || (!inq && stub_is_space(*p)))
					break;
				if (*p == '"') { inq = !inq; p++; continue; }
				if (pass) out[o] = *p;
				o++;
				p++;
			}
			if (pass) out[o] = 0;
			o++;
		}
		if (!pass)
		{
			nargs = a;
			argv = (LPWSTR *) calloc(nargs + 1 + (o + 1) * sizeof(WCHAR) / sizeof(LPWSTR) + 1, sizeof(LPWSTR));
			out = (WCHAR *) (argv + nargs + 1);
		}
		else
			argv[a] = NULL;
	}
	stub_local_allocs++;
	*argc = (int) nargs;
	return argv;
}

static WCHAR naive_buf[4096];
static LPWSTR naive_v[256];

static HLOCAL LocalFree (HLOCAL h)
{
	if (h)
		stub_local_frees++;
	if (h != (HLOCAL) naive_v)
		(free)(h);	/* the real free: not one of the helper's */
	return NULL;
}

/* only the "drop quote handling" mutant calls this: whitespace splits,
 * quotes are ordinary characters */
static LPWSTR *NaiveSplitW (LPCWSTR cmd, int *argc)
{
	WCHAR *buf = naive_buf;
	LPWSTR *v = naive_v;
	int n = 0, i = 0;
	stub_local_allocs++;
	for (; cmd[i] && i < 4095; i++) buf[i] = cmd[i];
	buf[i] = 0;
	for (i = 0; buf[i]; )
	{
		while (stub_is_space(buf[i])) buf[i++] = 0;
		if (!buf[i]) break;
		v[n++] = buf + i;
		while (buf[i] && !stub_is_space(buf[i])) i++;
	}
	v[n] = NULL;
	*argc = n;
	return v;
}
#endif
'''

HARNESS = r'''
#include "sys_cmdline.c"
#include <stdio.h>
#include <uchar.h>

#define MAXA %(maxa)d
#define GUARD 4

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %%s:%%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static char canary;
static char *slots[MAXA + 1 + GUARD];

static void reset (void)
{
	int i;
	for (i = 0; i < MAXA + 1 + GUARD; i++)
		slots[i] = &canary;
	stub_cmdline_fail = stub_malloc_fail = stub_wc_fail_at = stub_wc_calls = 0;
	stub_mallocs = stub_frees = stub_local_allocs = stub_local_frees = 0;
	stub_last_malloc = 0;
}

static int run (const WCHAR *cmd)
{
	reset();
	stub_cmdline = cmd;
	return Sys_GetUTF8Argv(slots, MAXA);
}

static void check_tail (int argc, const char *what)
{
	int i;
	size_t used = 0;
	/* without a sanitizer, a short buffer is only visible this way */
	for (i = 0; i < argc; i++)
		used += slots[i] ? strlen(slots[i]) + 1 : 0;
	CHECK(stub_last_malloc >= used, "%%s: %%u bytes of arguments in a %%u-byte buffer", what,
	      (unsigned) used, (unsigned) stub_last_malloc);
	CHECK(slots[argc] == NULL, "%%s: argv[%%d] is not NULL", what, argc);
	for (i = argc + 1; i < MAXA + 1 + GUARD; i++)
		CHECK(slots[i] == &canary, "%%s: slot %%d past argv[argc] written", what, i);
	CHECK(stub_local_frees == stub_local_allocs, "%%s: CommandLineToArgvW result not LocalFree'd", what);
}

/* WinMain's splitter as of b7d850db7, verbatim but for the names */
static int old_split (char *lpCmdLine, char **argv)
{
	int argc = 1;
	argv[0] = "prog";
	while (*lpCmdLine && (argc < MAXA))
	{
		while (*lpCmdLine && ((*lpCmdLine <= 32) || (*lpCmdLine > 126)))
			lpCmdLine++;
		if (*lpCmdLine)
		{
			argv[argc] = lpCmdLine;
			argc++;
			while (*lpCmdLine && ((*lpCmdLine > 32) && (*lpCmdLine <= 126)))
				lpCmdLine++;
			if (*lpCmdLine)
			{
				*lpCmdLine = 0;
				lpCmdLine++;
			}
		}
	}
	return argc;
}

static void ascii_identity (const char *line)
{
	static const char prefix[] = "\"C:\\Games\\hexenwail.exe\" ";
	WCHAR wide[8192];
	char copy[4096], *oldv[MAXA + 1];
	size_t i, n = 0;
	int oldc, newc, k;

	for (i = 0; prefix[i]; i++) wide[n++] = (unsigned char) prefix[i];
	for (i = 0; line[i]; i++) wide[n++] = (unsigned char) line[i];
	wide[n] = 0;
	strcpy(copy, line);
	oldc = old_split(copy, oldv);
	newc = run(wide);
	CHECK(newc == oldc, "[%%s]: argc %%d, the old split gave %%d", line, newc, oldc);
	for (k = 1; k < oldc && k < newc; k++)
		CHECK(!strcmp(slots[k], oldv[k]), "[%%s]: argv[%%d] [%%s], the old split gave [%%s]", line, k, slots[k], oldv[k]);
	if (newc > 0)
		check_tail(newc, line);
}

static void expect (const WCHAR *cmd, int argc, const char *const *want, const char *what)
{
	int n = run(cmd), k;
	CHECK(n == argc, "%%s: argc %%d, want %%d", what, n, argc);
	for (k = 0; k < n && k < argc; k++)
		CHECK(slots[k] && !strcmp(slots[k], want[k]), "%%s: argv[%%d] [%%s], want [%%s]", what, k, slots[k] ? slots[k] : "(null)", want[k]);
	if (n > 0)
		check_tail(n, what);
}

int main (void)
{
	/* ASCII identity with the old splitter */
	{
		static const char *lines[] = {
			"",
			"-basedir C:\\Games\\H2 +map demo1",
			"  -heapsize   65536\t+exec  autoexec.cfg  ",
			"-game portals -width 1920 -height 1080 +skill 2 -nosound -window",
			"-basedir C:\\path\\with\\trailing\\ -x",
			"+name !@#$%%^&*()_-=[]{};':,./<>?|~`",
			NULL
		};
		char many[4096] = "";
		int i;
		for (i = 0; lines[i]; i++)
			ascii_identity(lines[i]);
		for (i = 0; i < MAXA + 15; i++)
			sprintf(many + strlen(many), "-a%%d ", i);
		ascii_identity(many);
	}

	/* the cap, spelled out: argv[0] and MAXA - 1 arguments */
	{
		WCHAR wide[4096];
		size_t n = 0;
		int i;
		const char *p = "x.exe";
		while (*p) wide[n++] = *p++;
		for (i = 0; i < MAXA * 2; i++) { wide[n++] = ' '; wide[n++] = 'a'; }
		wide[n] = 0;
		CHECK(run(wide) == MAXA, "cap: argc is not %%d", MAXA);
		check_tail(MAXA, "cap");
	}

	{
		static const char *w[] = { "C:\\Games\\hexenwail.exe", "-basedir", "C:\\My Games\\Hexen II", "+map", "demo1" };
		expect(u"\"C:\\Games\\hexenwail.exe\" -basedir \"C:\\My Games\\Hexen II\" +map demo1", 5, w, "quoted path");
	}
	{
		static const char *w[] = { "h2ded.exe", "-basedir", "C:\\Jeux\\Donn\xc3\xa9" "es\\Hexen II", "-game", "\xe6\x97\xa5\xe6\x9c\xac", "+name", "\xf0\x9f\x90\x89" };
		expect(u"h2ded.exe -basedir \"C:\\Jeux\\Donn\u00e9es\\Hexen II\" -game \u65e5\u672c +name \U0001F409", 7, w, "non-ASCII");
	}
	{
		static const char *w[] = { "C:\\Program Files\\Donn\xc3\xa9" "es \xe6\x97\xa5\\hexenwail.exe", "-x" };
		expect(u"\"C:\\Program Files\\Donn\u00e9es \u65e5\\hexenwail.exe\" -x", 2, w, "argv[0]");
	}
	{
		static const WCHAR cmd[] = { 'a', ' ', '-', 'x', 0xD800, 'y', ' ', 0xDC00, 0 };
		static const char *w[] = { "a", "-x\xef\xbf\xbdy", "\xef\xbf\xbd" };
		expect(cmd, 3, w, "unpaired surrogates");
	}
	{
		static const char *w[] = { "C:\\Games\\hexenwail.exe" };
		expect(u"", 1, w, "empty command line");
	}

	/* the core against an exact and a short buffer, guarded */
	{
		static const WCHAR a0[] = u"ab", a1[] = u"\u00e9";
		const WCHAR *const wv[] = { a0, a1 };
		char mem[32], *av[4];
		size_t need = Sys_ArgvUTF8Size(2, wv, MAXA);
		CHECK(need == 6, "size: %%u, want 6", (unsigned) need);
		memset(mem, 'G', sizeof(mem));
		av[2] = av[3] = &canary;
		CHECK(Sys_ArgvToUTF8(2, wv, MAXA, av, mem + 8, 6) == 2, "exact buffer refused");
		CHECK(!memcmp(mem + 8, "ab\0\xc3\xa9\0", 6), "exact buffer: wrong bytes");
		CHECK(mem[7] == 'G' && mem[14] == 'G', "exact buffer: wrote outside it");
		CHECK(av[2] == NULL && av[3] == &canary, "exact buffer: argv tail");
		memset(mem, 'G', sizeof(mem));
		CHECK(Sys_ArgvToUTF8(2, wv, MAXA, av, mem + 8, 5) == -1, "short buffer accepted");
		CHECK(mem[13] == 'G' && mem[7] == 'G', "short buffer: wrote past bufsize");
		CHECK(Sys_ArgvToUTF8(2, wv, MAXA, av, mem + 8, 0) == -1, "empty buffer accepted");
		av[1] = av[2] = &canary;
		CHECK(Sys_ArgvToUTF8(2, wv, 1, av, mem + 8, 6) == 1 && av[1] == NULL && av[2] == &canary, "maxargs 1");
		CHECK(Sys_ArgvUTF8Size(2, wv, 1) == 3, "size under maxargs 1");
	}

	/* failures: 0, everything returned, no slot left on freed memory */
	{
		int n;
		reset(); stub_cmdline = u"x.exe -a -b"; stub_cmdline_fail = 1;
		CHECK(Sys_GetUTF8Argv(slots, MAXA) == 0, "CommandLineToArgvW failure not reported");
		reset(); stub_cmdline = u"x.exe -a -b"; stub_malloc_fail = 1;
		CHECK(Sys_GetUTF8Argv(slots, MAXA) == 0, "malloc failure not reported");
		CHECK(stub_local_frees == stub_local_allocs, "malloc failure leaks the wide argv");
		reset(); stub_cmdline = u"x.exe -a -b"; stub_wc_fail_at = 5;	/* 3 sizing calls, then the second conversion */
		n = Sys_GetUTF8Argv(slots, MAXA);
		CHECK(n == 0, "conversion failure not reported");
		CHECK(slots[0] == NULL && slots[1] == NULL && slots[2] == NULL && slots[3] == NULL, "conversion failure leaves slots on freed memory");
		CHECK(stub_frees == stub_mallocs, "conversion failure leaks the UTF-8 buffer");
		CHECK(stub_local_frees == stub_local_allocs, "conversion failure leaks the wide argv");
		reset(); stub_cmdline = u"x.exe -a -b";
		CHECK(Sys_GetUTF8Argv(slots, MAXA) == 3 && stub_mallocs == 1 && stub_frees == 0,
		      "success: the UTF-8 buffer must stay allocated");
	}

	if (!fails)
		printf("OK\n");
	return fails ? 1 : 0;
}
'''


def strip_c(t):
    """C source without comments or string/char literals, newlines kept."""
    out = []
    i, n = 0, len(t)
    while i < n:
        c = t[i]
        if t.startswith("/*", i):
            j = t.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * t.count("\n", i, j))
            i = j
        elif t.startswith("//", i):
            j = t.find("\n", i)
            i = n if j < 0 else j
        elif c in "\"'":
            j = i + 1
            while j < n and t[j] != c:
                j += 2 if t[j] == "\\" else 1
            out.append(c + c)
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def c_block(text, start):
    """The definition that begins with `start`, to its matching brace."""
    i = text.find(start)
    while i >= 0:
        j = text.find("{", i)
        if j >= 0 and ";" not in text[i:j]:
            break
        i = text.find(start, i + 1)
    if i < 0:
        return None
    depth = 0
    for k in range(j, len(text)):
        depth += {"{": 1, "}": -1}.get(text[k], 0)
        if depth == 0:
            return text[i:k + 1]
    return None


def load():
    src = {}
    for p in (HELPER, HELPER_H, CMAKE, CLIENT, H2DED, HWSV,
              "engine/hexen2/quakedef.h", "engine/hexenworld/shared/quakedef.h"):
        src[p] = (ROOT / p).read_text()
    return src


def static_check(src):
    f = []
    for q in ("engine/hexen2/quakedef.h", "engine/hexenworld/shared/quakedef.h"):
        if not re.search(r"#define\s+MAX_NUM_ARGVS\s+%d\b" % MAX_NUM_ARGVS, src[q]):
            f.append("%s: MAX_NUM_ARGVS is not %d, update this test" % (q, MAX_NUM_ARGVS))

    h = strip_c(src[HELPER])
    body = c_block(h, "int Sys_GetUTF8Argv (") or ""
    if "CommandLineToArgvW(GetCommandLineW()," not in body:
        f.append("%s: Sys_GetUTF8Argv does not split GetCommandLineW with CommandLineToArgvW" % HELPER)
    if "LocalFree (wargv)" not in body:
        f.append("%s: Sys_GetUTF8Argv does not LocalFree the wide argv" % HELPER)

    # the client: UTF-8 argv first, argv[0] the module path, ANSI split as fallback
    t = strip_c(src[CLIENT])
    if '#include "sys_cmdline.h"' not in src[CLIENT]:
        f.append("%s: does not include sys_cmdline.h" % CLIENT)
    if not re.search(r"static char\s+\*argv\[MAX_NUM_ARGVS \+ 1\];", t):
        f.append("%s: argv has no room for the NULL after MAX_NUM_ARGVS" % CLIENT)
    wm = c_block(t, "int WINAPI WinMain (") or ""
    m = re.search(r"i = Sys_GetUTF8Argv \(argv, MAX_NUM_ARGVS\);\s*if \(i > 0\)\s*\{\s*parms\.argc = i;\s*"
                  r"argv\[0\] = prog;\s*\}\s*else\s*\{\s*parms\.argc = 1;\s*argv\[0\] = prog;\s*"
                  r"while \(\*lpCmdLine && \(parms\.argc < MAX_NUM_ARGVS\)\)", wm)
    if not m:
        f.append("%s: WinMain does not take Sys_GetUTF8Argv's argv (argv[0] = prog) "
                 "with the ANSI split as its fallback" % CLIENT)
    elif wm.find("GetModuleFileNameW(NULL, wprog") > m.start():
        f.append("%s: prog is filled after the argv that points at it" % CLIENT)
    if wm.find("parms.argv = argv;") < (m.end() if m else 0):
        f.append("%s: parms.argv is set before the arguments are" % CLIENT)

    # the servers: UTF-8 argv replaces the CRT's before main reads it
    for path in (H2DED, HWSV):
        t = strip_c(src[path])
        if '#include "sys_cmdline.h"' not in src[path]:
            f.append("%s: does not include sys_cmdline.h" % path)
        if not re.search(r"static char\s+\*utf8_argv\[MAX_NUM_ARGVS \+ 1\];", t):
            f.append("%s: utf8_argv has no room for the NULL after MAX_NUM_ARGVS" % path)
        mn = c_block(t, "int main (int argc, char **argv)") or ""
        m = re.search(r"i = Sys_GetUTF8Argv \(utf8_argv, MAX_NUM_ARGVS\);\s*if \(i > 0\)\s*\{\s*"
                      r"argc = i;\s*argv = utf8_argv;\s*\}", mn)
        first = min([k for k in (mn.find("argv["), mn.find("argc >"), mn.find("= argc"),
                                 mn.find("= argv")) if k >= 0] or [len(mn)])
        if not m:
            f.append("%s: main does not replace argc/argv with Sys_GetUTF8Argv's" % path)
        elif m.start() > first:
            f.append("%s: main reads argv before taking the UTF-8 one" % path)

    cm = re.sub(r"#[^\n]*", "", src[CMAKE])
    if not re.search(r"\$\{ENGINE_TOP\}/hexen2/sys_win\.c\s+\$\{COMMONDIR\}/sys_cmdline\.c", cm):
        f.append("%s: the client does not compile sys_cmdline.c beside sys_win.c" % CMAKE)
    if not re.search(r"\$\{ENGINE_TOP\}/hexen2/server/sys_win\.c\s+\$\{COMMONDIR\}/sys_cmdline\.c", cm):
        f.append("%s: h2ded does not compile sys_cmdline.c beside sys_win.c" % CMAKE)
    if not re.search(r"\$\{HW_TOP\}/server/sys_win\.c\s+\$\{COMMONDIR\}/sys_cmdline\.c", cm):
        f.append("%s: hwsv does not compile sys_cmdline.c beside sys_win.c" % CMAKE)
    if not re.search(r"target_link_libraries\(\$\{EXECUTABLE_NAME\} PRIVATE\s+opengl32\s+ws2_32\s+winmm\s+shell32\s*\)", cm):
        f.append("%s: the client does not link shell32" % CMAKE)
    for tgt in ("h2ded", "hwsv"):
        if not re.search(r"target_link_libraries\(%s PRIVATE ws2_32 winmm shell32\)" % tgt, cm):
            f.append("%s: %s does not link shell32" % (CMAKE, tgt))
    return f


class Builder:
    def __init__(self, cc, work):
        self.cc = cc
        self.work = Path(work)
        (self.work / "windows.h").write_text(STUB_WINDOWS_H)
        (self.work / "shellapi.h").write_text("/* stub: windows.h has it */\n")
        (self.work / "harness.c").write_text(HARNESS % {"maxa": MAX_NUM_ARGVS})
        self.san = self._probe(["-fsanitize=address,undefined", "-fno-sanitize-recover=all"])
        self.n = 0

    def _probe(self, flags):
        p = self.work / "probe.c"
        p.write_text("int main(void){return 0;}\n")
        r = subprocess.run([self.cc, *flags, str(p), "-o", str(self.work / "probe")],
                           capture_output=True)
        return flags if r.returncode == 0 else []

    def run(self, src):
        """Build the harness against this sys_cmdline.c and run it.
        Returns (ok, output)."""
        self.n += 1
        d = self.work / ("b%d" % self.n)
        d.mkdir()
        (d / "sys_cmdline.c").write_text(src[HELPER])
        (d / "sys_cmdline.h").write_text(src[HELPER_H])
        exe = d / "harness"
        r = subprocess.run([self.cc, "-std=gnu11", "-O1", "-g", "-D_WIN32", "-Wall",
                            "-Wno-unused-function", *self.san, "-I", str(d), "-I", str(self.work),
                            str(self.work / "harness.c"), "-o", str(exe)],
                           capture_output=True, text=True)
        if r.returncode != 0:
            return False, "compile:\n" + r.stderr
        # the UTF-8 buffer is meant to outlive Sys_GetUTF8Argv; the harness
        # counts allocations itself
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60, env=env)
        return r.returncode == 0 and r.stdout.strip().endswith("OK"), r.stdout + r.stderr


def sub(src, path, old, new, count=1):
    if src[path].count(old) < 1:
        raise SystemExit("FAIL: mutation anchor not found in %s: %r" % (path, old))
    out = dict(src)
    out[path] = src[path].replace(old, new, count)
    return out


# Caught by running the harness.
RUNTIME_MUTANTS = [
    ("quote handling dropped (whitespace split)",
     lambda s: sub(s, HELPER, "CommandLineToArgvW(GetCommandLineW(), &wargc)",
                   "NaiveSplitW(GetCommandLineW(), &wargc)")),
    ("arguments converted to CP_ACP",
     lambda s: sub(s, HELPER, "WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, buf + used",
                   "WideCharToMultiByte(CP_ACP, 0, wargv[i], -1, buf + used")),
    ("sized and converted with CP_ACP",
     lambda s: sub(s, HELPER, "CP_UTF8", "CP_ACP", 2)),
    ("unpaired surrogate fails the whole line",
     lambda s: sub(s, HELPER, "WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, buf + used",
                   "WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wargv[i], -1, buf + used")),
    ("no MAX_NUM_ARGVS cap",
     lambda s: sub(s, HELPER, "return (wargc < maxargs) ? wargc : maxargs;", "return wargc;")),
    ("cap off by one",
     lambda s: sub(s, HELPER, "return (wargc < maxargs) ? wargc : maxargs;",
                   "return (wargc <= maxargs) ? wargc : maxargs + 1;")),
    ("buffer one byte short",
     lambda s: sub(s, HELPER, "buf = (char *) malloc(size)", "buf = (char *) malloc(size - 1)")),
    ("size counts no terminators",
     lambda s: sub(s, HELPER, "total += (size_t)len;", "total += (size_t)len - 1;")),
    ("room off by one (writes past the buffer)",
     lambda s: sub(s, HELPER, "size_t	room = bufsize - used;", "size_t	room = bufsize - used + 1;")),
    ("argv not NULL-terminated",
     lambda s: sub(s, HELPER, "	argv[n] = NULL;\n	return n;", "	return n;")),
    ("NULL written one slot late",
     lambda s: sub(s, HELPER, "	argv[n] = NULL;\n	return n;", "	argv[n + 1] = NULL;\n	return n;")),
    ("wide argv leaked",
     lambda s: sub(s, HELPER, "	LocalFree (wargv);\n", "")),
    ("failed conversion leaves slots on freed memory",
     lambda s: sub(s, HELPER, "				argv[i] = NULL;\n", "				;\n")),
    ("failed conversion leaks the buffer",
     lambda s: sub(s, HELPER, "			free (buf);\n			argc = 0;", "			argc = 0;")),
    ("failed conversion reported as success",
     lambda s: sub(s, HELPER, "			free (buf);\n			argc = 0;", "			free (buf);")),
]

# Caught by static_check.
STATIC_MUTANTS = [
    ("WinMain keeps the ANSI split",
     lambda s: sub(s, CLIENT, "i = Sys_GetUTF8Argv (argv, MAX_NUM_ARGVS);", "i = 0;")),
    ("WinMain keeps the command line's argv[0]",
     lambda s: sub(s, CLIENT, "		parms.argc = i;\n		argv[0] = prog;\n", "		parms.argc = i;\n")),
    ("WinMain fallback loses argv[0]",
     lambda s: sub(s, CLIENT, "		parms.argc = 1;\n		argv[0] = prog;\n		while", "		parms.argc = 1;\n		while")),
    ("client argv has no NULL slot",
     lambda s: sub(s, CLIENT, "static char	*argv[MAX_NUM_ARGVS + 1];", "static char	*argv[MAX_NUM_ARGVS];")),
    ("h2ded keeps the CRT's ANSI argv",
     lambda s: sub(s, H2DED, "		argv = utf8_argv;\n", "")),
    ("hwsv keeps the CRT's ANSI argv",
     lambda s: sub(s, HWSV, "i = Sys_GetUTF8Argv (utf8_argv, MAX_NUM_ARGVS);", "i = 0;")),
    ("hwsv takes the UTF-8 argv after reading argv",
     lambda s: sub(s, HWSV, "	i = Sys_GetUTF8Argv (utf8_argv,",
                   "	if (argc > 1 && argv[1][0]) {}\n	i = Sys_GetUTF8Argv (utf8_argv,")),
    ("h2ded uncapped",
     lambda s: sub(s, H2DED, "Sys_GetUTF8Argv (utf8_argv, MAX_NUM_ARGVS)", "Sys_GetUTF8Argv (utf8_argv, 1000)")),
    ("helper reads GetCommandLineA",
     lambda s: sub(s, HELPER, "CommandLineToArgvW(GetCommandLineW(),", "CommandLineToArgvW(GetCommandLineA(),")),
    ("h2ded does not compile sys_cmdline.c",
     lambda s: sub(s, CMAKE, "            ${COMMONDIR}/sys_cmdline.c\n", "")),
    ("hwsv does not compile sys_cmdline.c",
     lambda s: sub(s, CMAKE, "server/sys_win.c ${COMMONDIR}/sys_cmdline.c)", "server/sys_win.c)")),
    ("client does not link shell32",
     lambda s: sub(s, CMAKE, "        shell32     # CommandLineToArgvW (sys_cmdline.c)\n", "")),
    ("hwsv does not link shell32",
     lambda s: sub(s, CMAKE, "target_link_libraries(hwsv PRIVATE ws2_32 winmm shell32)",
                   "target_link_libraries(hwsv PRIVATE ws2_32 winmm)")),
]


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler (cc, gcc or clang) on PATH")
    src = load()
    errors = static_check(src)
    if errors:
        sys.exit("FAIL:\n  " + "\n  ".join(errors))
    with tempfile.TemporaryDirectory(prefix="win_cmdline_") as work:
        b = Builder(cc, work)
        ok, out = b.run(src)
        if not ok:
            sys.exit("FAIL: the harness fails on the real sys_cmdline.c:\n" + out)
        blind = []
        for name, mut in RUNTIME_MUTANTS:
            m = mut(src)
            if b.run(m)[0] and not static_check(m):
                blind.append(name)
        for name, mut in STATIC_MUTANTS:
            if not static_check(mut(src)):
                blind.append(name)
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        print("PASS Windows argv is UTF-8 from CommandLineToArgvW (%d runtime + %d static mutants caught%s)"
              % (len(RUNTIME_MUTANTS), len(STATIC_MUTANTS), ", ASan+UBSan" if b.san else ""))


if __name__ == "__main__":
    main()
