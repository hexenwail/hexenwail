#!/usr/bin/env python3
"""The client's centerprint and logprint commands and service messages (#731, #942).

jsHexen2's progs (gamecode/hc/{h2,portals}, and the sv_gamecode 3 variant
from gamecode/vendor/jsHexen2-progs) show the bag list (jsp_baglist) and the
level-up message (jsp_levelup) by stuffing console lines into the client:

  * BagListShow / BagListOne (items.hc) send "centerprint Backpack" and then
    one "@<0x0F> Name xN (full)" piece per item, padded with runs of spaces
    so the items line up while the client centers every line, and a final
    "\\n".  Upstream starts a full item's line with the lettering code \\1.
    "centerprint @" takes the list down.
  * LevelUpText (stats.hc) sends "centerprint \\3Class is now level N" then
    "@\\1+H health, +M mana"..., and the same facts as one
    "logprint Class is now level N: ..." line for the console.

Without the commands the client printed Unknown command "centerprint".
cl_cmd.c now has both.  This compiles the real CL_PrintCmdText,
CL_CenterPrint_f and CL_LogPrint_f out of cl_cmd.c, the real
Cmd_TokenizeString / Cmd_Argc / Cmd_Argv / Cmd_Args out of cmd.c with the
real COM_Parse out of common.c, and both gl_screen.c and screen.c's
FindTextBreaks, shared centerprint implementation and cvar registrations
against a recording CON_Printf, and checks:

  * centerprint's text is the raw rest of the line, byte for byte: the bag
    list's runs of spaces, trailing padding, 0x0F bullets, '@' breaks and
    \\1/\\3 codes all reach scr_centerstring, past MAX_ARGS tokens too;
  * "centerprint @" is the two empty lines the progs take the list down with;
  * centerprint is not echoed to the console (the bag list is resent every
    second; the level-up sends its own logprint), while an svc_centerprint
    (SCR_CenterPrint) still is with con_logcenterprint on, except for bottom
    plaques; only the console copy translates '@' and strips lettering codes;
  * cl_showcrouchmsg can suppress the stand-up warning through either path
    without replacing the previous message or restarting its timer;
  * logprint drops the \\1..\\4 codes, keeps every other byte ('@', a lone
    backslash, \\5), and prints with _PRINT_NONOTIFY;
  * '%s', '%d' and '%n' in the text come out literally (never a format);
  * a line that is one quoted token is unquoted; other quotes are kept;
  * the text is bounded: 5000 bytes in give 1023 out, as scr_centerstring;
  * bare "centerprint" / "logprint" print usage and show nothing;

and pins the wiring (source checks): CL_Init registers both through
CL_InitPrintCommands (not CL_Cmd_Init, which runs on a dedicated server
too); cl_cmd.c is a client-only source in engine/CMakeLists.txt; screen.h
declares SCR_CenterPrintNoLog; and sv_user.c's clc_stringcmd list lets no
remote client run them on the host.

Every run also applies a list of mutations in memory and requires each to
be caught (a mutant that no longer compiles counts as missed), plus a
control that must still pass, so a check that has gone blind fails here.

Stock python3 and a C compiler; compatibility.yml.

  python3 tools/test_client_print_cmds.py
"""
from pathlib import Path
import re
import shutil
import subprocess
import argparse
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "clcmd": ROOT / "engine/hexen2/cl_cmd.c",
    "clmain": ROOT / "engine/hexen2/cl_main.c",
    "cmd": ROOT / "engine/h2shared/cmd.c",
    "common": ROOT / "engine/h2shared/common.c",
    "glscreen": ROOT / "engine/h2shared/gl_screen.c",
    "screen": ROOT / "engine/h2shared/screen.c",
    "center": ROOT / "engine/h2shared/scr_centerprint.inc",
    "screenh": ROOT / "engine/h2shared/screen.h",
    "svuser": ROOT / "engine/hexen2/sv_user.c",
    "cmake": ROOT / "engine/CMakeLists.txt",
}

PRELUDE = r'''
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
#define FUNC_PRINTF(x,y) __attribute__((__format__(__printf__,x,y)))
#define _PRINT_NORMAL	0
#define _PRINT_NONOTIFY	8

static size_t q_strlcpy (char *dst, const char *src, size_t size)
{
	size_t n = strlen (src);
	if (size)
	{
		size_t c = n < size - 1 ? n : size - 1;
		memcpy (dst, src, c);
		dst[c] = 0;
	}
	return n;
}
static void Z_Free (void *p) { free (p); }
static char *Z_Strdup (const char *s) { return strdup (s); }

/* every CON_Printf: its flags and the text it would print */
static char conlog[8192];
static int conflags[64], ncon;
static void CON_Printf (unsigned int flags, const char *fmt, ...) FUNC_PRINTF(2,3);
static void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list ap;
	size_t n = strlen (conlog);
	va_start (ap, fmt);
	vsnprintf (conlog + n, sizeof(conlog) - n, fmt, ap);
	va_end (ap);
	if (ncon < 64)
		conflags[ncon++] = (int)flags;
}
#define Con_Printf(...) CON_Printf (_PRINT_NORMAL, __VA_ARGS__)

static char com_token[1024];
#define MAX_ARGS 80
static int cmd_argc;
static char *cmd_argv[MAX_ARGS];
static const char *cmd_args = NULL;
static char cmd_null_string[] = "";

#define CVAR_ARCHIVE 1
typedef struct { const char *name, *string; int flags, integer; } cvar_t;
static void Cvar_RegisterVariable (cvar_t *var)
{
	var->integer = atoi (var->string);
}
static struct { float value; } scr_centertime = {4};
static char scr_centerstring[1024];
static float scr_centertime_off;
static int scr_center_lines;
#define MAXLINES 27
static int lines;
static int StartC[MAXLINES], EndC[MAXLINES], CorrectionC[MAXLINES];

typedef void (*xcommand_t) (void);
static char registered[4][32];
static xcommand_t regfn[4];
static int nreg;
static void Cmd_AddCommand (const char *name, xcommand_t fn)
{
	if (nreg < 4)
	{
		q_strlcpy (registered[nreg], name, sizeof(registered[nreg]));
		regfn[nreg++] = fn;
	}
}
'''

HARNESS = r'''
static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf ("FAIL: "); printf (__VA_ARGS__); printf ("\n"); } } while (0)

/* As Cmd_ExecuteString: tokenise and run the command it names. */
static void run (const char *line)
{
	int i;

	memset (scr_centerstring, 0, sizeof(scr_centerstring));
	scr_centertime_off = 0;
	conlog[0] = 0;
	ncon = 0;
	Cmd_TokenizeString (line);
	for (i = 0; i < nreg; i++)
		if (!strcmp (Cmd_Argv (0), registered[i]))
		{
			regfn[i] ();
			return;
		}
	printf ("FAIL: %s is not registered\n", Cmd_Argv (0));
	failures++;
}

static int shown (void) { return scr_centertime_off > 0; }

int main (void)
{
	static char big[6000], line[6100], want[1100];
	int i;

	register_centerprint ();
	CHECK (!strcmp (con_logcenterprint.name, "con_logcenterprint") && (con_logcenterprint.flags & CVAR_ARCHIVE),
		"con_logcenterprint is saved in config.cfg");
	CHECK (!strcmp (cl_showcrouchmsg.name, "cl_showcrouchmsg") && (cl_showcrouchmsg.flags & CVAR_ARCHIVE),
		"cl_showcrouchmsg is saved in config.cfg");
	CL_InitPrintCommands ();
	CHECK (nreg == 2 && !strcmp (registered[0], "centerprint") && !strcmp (registered[1], "logprint"),
		"CL_InitPrintCommands registers centerprint and logprint (%d)", nreg);

	/* A: the bag list, as BagListShow and BagListOne send it (upstream's
	 * \1 on the full item), with its alignment padding and the final piece
	 * a newline that Cbuf_Execute has already cut off. */
	{
		const char *text = "Backpack@\x0f Torch x2           @\x0f Blue Mana 40       @\\1\x0f Helmet (full)      ";
		snprintf (line, sizeof(line), "centerprint %s", text);
		run (line);
		CHECK (shown () && !strcmp (scr_centerstring, text), "bag list reaches the plaque byte for byte: [%s]", scr_centerstring);
		CHECK (scr_center_lines == 4, "bag list is 4 lines (%d)", scr_center_lines);
		CHECK (conlog[0] == 0, "centerprint is not echoed to the console: [%s]", conlog);
	}

	/* B: the level-up message, upstream's lettering. */
	run ("centerprint \\3Paladin is now level 3@\\1+13 health, +9 mana@\\1You can no longer drown");
	CHECK (!strcmp (scr_centerstring, "\\3Paladin is now level 3@\\1+13 health, +9 mana@\\1You can no longer drown"),
		"level-up keeps its codes: [%s]", scr_centerstring);
	CHECK (scr_center_lines == 3 && conlog[0] == 0, "level-up is 3 lines, not echoed (%d, [%s])", scr_center_lines, conlog);

	/* C: the take-down. */
	run ("centerprint @");
	CHECK (shown () && !strcmp (scr_centerstring, "@") && scr_center_lines == 2, "centerprint @ is two empty lines (%d)", scr_center_lines);

	/* D: svc_centerprint echoes only a formatted copy. */
	{
		const char *text = "\\1Ring of \\2Flight@@\\3is \\4low: 10%s\\5@@\n";
		SCR_CenterPrint (text);
		CHECK (shown () && !strcmp (scr_centerstring, text) && scr_center_lines == 5,
			"service message keeps the plaque bytes and breaks: [%s]", scr_centerstring);
		CHECK (!strcmp (conlog, "Ring of Flight\n\nis low: 10%s\\5\n") && ncon == 1 && conflags[0] == _PRINT_NONOTIFY,
			"service echo formats breaks and lettering, not %%s: [%s]", conlog);
	}
	conlog[0] = 0;
	ncon = 0;
	SCR_CenterPrint ("\\1@@\\4");
	CHECK (ncon == 0, "empty console copy is silent");
	SCR_CenterPrint ("_01234567890123456789012345678901234567");
	CHECK (!strcmp (scr_centerstring, "_01234567890123456789012345678901234567") && scr_center_lines == 1 && ncon == 0,
		"bottom plaque keeps its prefix but does not count or echo it");
	con_logcenterprint.integer = 0;
	SCR_CenterPrint ("Ring@low");
	CHECK (!strcmp (scr_centerstring, "Ring@low") && scr_center_lines == 2 && ncon == 0,
		"con_logcenterprint 0 silences only the echo");
	con_logcenterprint.integer = 1;

	SCR_CenterPrint ("No room to stand up here!\n");
	CHECK (!strcmp (scr_centerstring, "No room to stand up here!\n") && !strcmp (conlog, "No room to stand up here!\n"),
		"stand-up warning normally shows and logs once");
	cl_showcrouchmsg.integer = 0;
	run ("centerprint Keep@this");
	scr_centertime_off = 1;
	SCR_CenterPrint ("\\1No room to stand up here!\n");
	CHECK (!strcmp (scr_centerstring, "Keep@this") && scr_center_lines == 2 && scr_centertime_off == 1 && ncon == 0,
		"suppressed service warning leaves the previous message and timer alone");
	run ("centerprint No room to stand up here!");
	CHECK (!shown () && ncon == 0, "stand-up warning suppressed through the command too");
	cl_showcrouchmsg.integer = 1;

	/* E: past MAX_ARGS tokens, all of it. */
	big[0] = 0;
	for (i = 0; i < 100; i++)
		strcat (big, "w ");
	snprintf (line, sizeof(line), "centerprint %s", big);
	run (line);
	CHECK (!strcmp (scr_centerstring, big), "100 words reach the plaque (%d bytes)", (int)strlen (scr_centerstring));

	/* F: quotes. */
	run ("centerprint \"Hello   world\"");
	CHECK (!strcmp (scr_centerstring, "Hello   world"), "one quoted token is unquoted: [%s]", scr_centerstring);
	run ("centerprint \"a\" b \"c\"");
	CHECK (!strcmp (scr_centerstring, "\"a\" b \"c\""), "several tokens keep their quotes: [%s]", scr_centerstring);

	/* G: format text is text. */
	run ("centerprint 100%s %d %n %x");
	CHECK (!strcmp (scr_centerstring, "100%s %d %n %x"), "centerprint %%s literal: [%s]", scr_centerstring);
	run ("logprint 100%s %d %n %x");
	CHECK (!strcmp (conlog, "100%s %d %n %x\n"), "logprint %%s literal: [%s]", conlog);

	/* H: logprint, as LevelUpText sends it, and the code stripping. */
	run ("logprint Paladin is now level 2: +13 health, +9 mana");
	CHECK (!strcmp (conlog, "Paladin is now level 2: +13 health, +9 mana\n"), "level-up console line: [%s]", conlog);
	CHECK (ncon == 1 && conflags[0] == _PRINT_NONOTIFY, "logprint is _PRINT_NONOTIFY (%d, %d)", ncon, ncon ? conflags[0] : -1);
	CHECK (!shown (), "logprint shows nothing in the middle of the screen");
	run ("logprint \\1one\\2two\\3three\\4four@five\\5six\\0seven \\");
	CHECK (!strcmp (conlog, "onetwothreefour@five\\5six\\0seven \\\n"), "logprint drops \\1..\\4 only: [%s]", conlog);
	run ("logprint \\1\\3");
	CHECK (conlog[0] == 0 && ncon == 0, "codes alone print nothing: [%s]", conlog);

	/* I: bounded. */
	memset (big, 'x', 5000);
	big[5000] = 0;
	snprintf (line, sizeof(line), "centerprint %s", big);
	run (line);
	CHECK (strlen (scr_centerstring) == 1023, "5000 bytes in, 1023 shown (%d)", (int)strlen (scr_centerstring));
	SCR_CenterPrint (big);
	CHECK (strlen (scr_centerstring) == 1023, "service message bounded to 1023 bytes");
	memset (want, 'x', 1023);
	want[1023] = '\n';
	want[1024] = 0;
	CHECK (!strcmp (conlog, want), "5000 service bytes in, 1023 logged (%d)", (int)strlen (conlog));
	snprintf (line, sizeof(line), "logprint %s", big);
	run (line);
	CHECK (!strcmp (conlog, want), "5000 bytes in, 1023 logged (%d)", (int)strlen (conlog));

	/* J: no text. */
	run ("centerprint");
	CHECK (!shown () && !strcmp (conlog, "usage: centerprint <text>\n") && conflags[0] == _PRINT_NORMAL,
		"bare centerprint prints usage: [%s]", conlog);
	run ("logprint   ");
	CHECK (!strcmp (conlog, "usage: logprint <text>\n"), "bare logprint prints usage: [%s]", conlog);

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def define_line(src, name):
    m = re.search(r"^#define\s+%s\b.*$" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("#define %s not found" % name)
    return m.group(0) + "\n"


def source_checks(s):
    errs = []
    try:
        init = function_body(s["clmain"], "CL_Init")
        if "\tCL_InitPrintCommands ();\n" not in init:
            errs.append("CL_Init must call CL_InitPrintCommands")
        if "CL_InitPrintCommands" in function_body(s["clcmd"], "CL_Cmd_Init") or \
                re.search(r'"(?:centerprint|logprint)"', function_body(s["clcmd"], "CL_Cmd_Init")):
            errs.append("CL_Cmd_Init runs on a dedicated server too: the print commands belong in CL_Init")
        if s["clcmd"].count('Cmd_AddCommand ("centerprint"') != 1 or s["clcmd"].count('Cmd_AddCommand ("logprint"') != 1:
            errs.append("cl_cmd.c must register centerprint and logprint once each")
        log = function_body(s["clcmd"], "CL_LogPrint_f")
        cp = function_body(s["clcmd"], "CL_CenterPrint_f") + function_body(s["clcmd"], "CL_PrintCmdText")
        for body in (log, cp):
            for m in re.finditer(r"\b(?:CON_Printf|Con_Printf|Con_DPrintf|Con_SafePrintf)\s*\(([^;]*)\);", body):
                args = m.group(1)
                if m.group(0).startswith("CON_Printf"):
                    args = args.split(",", 1)[1] if "," in args else ""
                if not args.strip().startswith('"'):
                    errs.append("a print in the commands takes a non-literal format: %s" % m.group(0))
        if "SCR_CenterPrintNoLog (buf)" not in cp:
            errs.append("CL_CenterPrint_f must show through SCR_CenterPrintNoLog")
    except ValueError as e:
        errs.append(str(e))
    if "void SCR_CenterPrintNoLog (const char *str);" not in s["screenh"]:
        errs.append("screen.h must declare SCR_CenterPrintNoLog")
    # client-only source: in CLIENT_SOURCES and nowhere else
    cm = s["cmake"]
    m = re.search(r"^set\(CLIENT_SOURCES\n(.*?)^\)", cm, re.S | re.M)
    if not m or "${ENGINE_TOP}/hexen2/cl_cmd.c" not in m.group(1):
        errs.append("cl_cmd.c must be in CLIENT_SOURCES")
    elif cm.count("hexen2/cl_cmd.c") != 1:
        errs.append("cl_cmd.c must be listed only in CLIENT_SOURCES (h2ded and hwsv must not get it)")
    # A remote client's clc_stringcmd runs on the host only if it starts with
    # one of these names (q_strncasecmp prefixes).
    names = re.findall(r'q_strncasecmp\(s, "(\w+)", (\d+)\) == 0', s["svuser"])
    if len(names) < 10:
        errs.append("sv_user.c's clc_stringcmd list not found (%d names)" % len(names))
    for n, k in names:
        for cmd in ("centerprint", "logprint"):
            if cmd[:int(k)].lower() == n[:int(k)].lower():
                errs.append("sv_user.c lets a remote client run %s (matches %r)" % (cmd, n))
    return errs


def run_fixture(cc, s, td, renderer, define):
    screen = s[renderer]
    if '#include "scr_centerprint.inc"' not in screen:
        return "missing shared centerprint implementation"
    try:
        init = function_body(screen, "SCR_Init")
        registrations = re.findall(
            r"^\s*Cvar_RegisterVariable\s*\(&(?:con_logcenterprint|cl_showcrouchmsg)\);", init, re.M)
        src = (PRELUDE
               + function_body(s["common"], "COM_Parse")
               + function_body(s["cmd"], "Cmd_Argc") + function_body(s["cmd"], "Cmd_Argv")
               + function_body(s["cmd"], "Cmd_Args") + function_body(s["cmd"], "Cmd_TokenizeString")
               + function_body(screen, "FindTextBreaks")
               + s["center"]
               + "static void register_centerprint (void) {\n" + "\n".join(registrations) + "\n}\n"
               + define_line(s["clcmd"], "CL_PRINTCMD_MAX")
               + function_body(s["clcmd"], "CL_PrintCmdText")
               + function_body(s["clcmd"], "CL_CenterPrint_f")
               + function_body(s["clcmd"], "CL_LogPrint_f")
               + function_body(s["clcmd"], "CL_InitPrintCommands")
               + HARNESS)
    except ValueError as e:
        return str(e)
    c = Path(td) / "t.c"
    exe = Path(td) / "t"
    c.write_text(src)
    r = subprocess.run([cc, "-std=c99", "-D_POSIX_C_SOURCE=200809L", define, "-Wall", "-Wextra", "-Werror",
                        "-Wno-missing-field-initializers",
                        "-Wno-unused-function", "-Wno-unused-variable", "-Wno-format-truncation",
                        "-o", str(exe), str(c)],
                       capture_output=True, text=True)
    if r.returncode:
        return "does not build against the harness:\n" + r.stderr[-3000:]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode or "ok" not in r.stdout.splitlines():
        return (r.stdout + r.stderr)[-3000:] or "harness exited %d" % r.returncode
    return None


def check(cc, s, td):
    errs = source_checks(s)
    if errs:
        return "\n".join(errs)
    for renderer, define in (("glscreen", "-DGLQUAKE"), ("screen", "-DWEBSOFT")):
        err = run_fixture(cc, s, td, renderer, define)
        if err:
            return err + "\nrenderer: " + FILES[renderer].name
    return None


# (name, file, old, new, count): each must make check() fail.
MUTANTS = [
    ("tokenised: the text is Cmd_Argv (1)", "clcmd",
     "\targs = Cmd_Args ();\n", "\targs = Cmd_Argv (1);\n", 1),
    ("no unquoting", "clcmd",
     "\tif (Cmd_Argc () == 2 && args[0] == '\"')\n\t\targs = Cmd_Argv (1);\n", "", 1),
    ("unquoted whatever the token count", "clcmd",
     "\tif (Cmd_Argc () == 2 && args[0] == '\"')", "\tif (args[0] == '\"')", 1),
    ("the bound is not scr_centerstring's", "clcmd",
     "#define CL_PRINTCMD_MAX\t\t1024", "#define CL_PRINTCMD_MAX\t\t4096", 1),
    ("centerprint echoes to the console", "clcmd",
     "\t\tSCR_CenterPrintNoLog (buf);\n", "\t\tSCR_CenterPrint (buf);\n", 1),
    ("SCR_CenterPrintNoLog logs", "center",
     "\tSCR_CenterPrintLogged (str, false);\n", "\tSCR_CenterPrintLogged (str, true);\n", 1),
    ("SCR_CenterPrint stops logging", "center",
     "\tSCR_CenterPrintLogged (str, true);\n", "\tSCR_CenterPrintLogged (str, false);\n", 1),
    ("bottom plaques log", "center",
     " && str[0] != '_'", "", 1),
    ("crouch filter applies only to service messages", "center",
     "if (!cl_showcrouchmsg.integer", "if (log && !cl_showcrouchmsg.integer", 1),
    ("service echo keeps trailing blank lines", "center",
     "while (n > 0 && buf[n - 1] == '\\n')", "if (n > 0 && buf[n - 1] == '\\n')", 1),
    ("logprint keeps the codes", "clcmd",
     "\t\tif (s[0] == '\\\\' && s[1] >= '1' && s[1] <= '4')\n", "\t\tif (0)\n", 1),
    ("logprint drops \\5 too", "clcmd",
     "s[1] >= '1' && s[1] <= '4')", "s[1] >= '1' && s[1] <= '5')", 1),
    ("logprint lights the notify lines", "clcmd",
     "\t\tCON_Printf (_PRINT_NONOTIFY, \"%s\\n\", buf);\n", "\t\tCON_Printf (_PRINT_NORMAL, \"%s\\n\", buf);\n", 1),
    ("logprint uses the text as the format", "clcmd",
     "\t\tCON_Printf (_PRINT_NONOTIFY, \"%s\\n\", buf);\n", "\t\tCON_Printf (_PRINT_NONOTIFY, buf);\n", 1),
    ("logprint prints an empty line", "clcmd",
     "\tif (buf[0])\n\t\tCON_Printf", "\tCON_Printf", 1),
    ("a bare command shows an empty message", "clcmd",
     "\tif (Cmd_Argc () < 2)\n", "\tif (Cmd_Argc () < 1)\n", 1),
    ("CL_Init does not register them", "clmain",
     "\tCL_InitPrintCommands ();\n", "", 1),
    ("registered from CL_Cmd_Init (dedicated too)", "clcmd",
     "\tCmd_AddCommand (\"cmd\", Cmd_ForwardToServer_f);\n",
     "\tCmd_AddCommand (\"cmd\", Cmd_ForwardToServer_f);\n\tCL_InitPrintCommands ();\n", 1),
    ("logprint not registered", "clcmd",
     "\tCmd_AddCommand (\"logprint\", CL_LogPrint_f);\n", "", 1),
    ("software omits the shared centerprint path", "screen",
     '#include "scr_centerprint.inc"\n', "", 1),
    ("software leaves service logging unregistered", "screen",
     "\tCvar_RegisterVariable (&con_logcenterprint);\n", "", 1),
    ("software leaves crouch warnings unregistered", "screen",
     "\tCvar_RegisterVariable (&cl_showcrouchmsg);\n", "", 1),
    ("a remote client may run centerprint on the host", "svuser",
     "\t\t\t\telse if (q_strncasecmp(s, \"ping\", 4) == 0)\n",
     "\t\t\t\telse if (q_strncasecmp(s, \"centerprint\", 11) == 0)\n\t\t\t\t\tret = 1;\n"
     "\t\t\t\telse if (q_strncasecmp(s, \"ping\", 4) == 0)\n", 1),
]

CONTROLS = [
    ("a comment in CL_LogPrint_f", "clcmd",
     "\tif (!CL_PrintCmdText (buf, sizeof(buf)))\n\t\treturn;\n",
     "\t/* control */\n\tif (!CL_PrintCmdText (buf, sizeof(buf)))\n\t\treturn;\n", 1),
]


def apply(srcs, which, old, new, count):
    s = srcs[which]
    if s.count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d" % (old[:60], s.count(old), count))
    out = dict(srcs)
    out[which] = s.replace(old, new)
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--no-mutants", action="store_true", help="run only the regression cases")
    args = parser.parse_args()
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    srcs = {k: p.read_text(encoding="latin-1") for k, p in FILES.items()}
    with tempfile.TemporaryDirectory() as td:
        err = check(cc, srcs, td)
        if err:
            sys.exit("FAIL: client centerprint/logprint (#731, #942):\n" + err)
        if args.no_mutants:
            return
        blind = []
        for name, which, old, new, count in MUTANTS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: %s: %s" % (name, e))
            err = check(cc, m, td)
            # A mutant that no longer compiles proves nothing about the checks.
            if err is None or err.startswith("does not build"):
                blind.append(name + ("" if err is None else " (does not build)"))
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, which, old, new, count in CONTROLS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: control %s: %s" % (name, e))
            err = check(cc, m, td)
            if err:
                sys.exit("FAIL: control %s fails:\n%s" % (name, err))
    print("PASS GL and software centerprint/logprint (#731, #942): %d mutants caught, %d controls pass"
          % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
