#!/usr/bin/env python3
"""The viewmodel console command with no model name prints usage instead of
killing the engine (GitHub #800).

Host_Viewmodel_f passed Cmd_Argv(1) straight to Mod_ForName.  `viewmodel`
with no argument, or `viewmodel ""`, hands it "", and Mod_FindName("") is
Sys_Error("NULL name") whatever Mod_ForName's crash flag says.  It only
bites when FindViewthing() finds a viewthing entity, since otherwise the
command returns first.

This lifts FindViewthing and Host_Viewmodel_f out of
engine/hexen2/host_cmd.c verbatim, compiles them against stubs whose
Mod_FindName("") does what the real one does -- never returns -- and runs
the command with no argument, with "", and with a real model name, each with
and without a viewthing on the map.  It requires:

  - an empty or missing name never reaches Mod_FindName, prints one line
    (the usage) and leaves the viewthing's frame and model untouched;
  - a real name with a viewthing still loads the model, swaps it into
    cl.model_precache and resets the frame;
  - a real name without a viewthing prints "No viewthing on map" and loads
    nothing.

An optional argument names another host_cmd.c, for showing the test fails
without the fix.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
HOST_CMD = ROOT / "engine" / "hexen2" / "host_cmd.c"

SIGS = [
    "static edict_t *FindViewthing (void)\n{",
    "static void Host_Viewmodel_f (void)\n{",
]

PRELUDE = r'''
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

typedef enum { false, true } qboolean;
typedef struct qmodel_s { int numframes; } qmodel_t;
typedef struct {
	struct {
		int classname;
		float frame, modelindex;
	} v;
} edict_t;

#define MAX_MODELS 4
static struct { int active; int num_edicts; } sv;
static edict_t edicts[2];
#define EDICT_NUM(n) (&edicts[(n)])

static struct { qmodel_t *model_precache[MAX_MODELS]; } cl;
static qmodel_t old_model, new_model;

/* offset 0 is "", 1 is "worldspawn", 12 is "viewthing" */
static const char pr_strings[] = "\0worldspawn\0viewthing";
static const char *PR_GetString (int s) { return pr_strings + s; }

static int argc;
static const char *argv1;
static int Cmd_Argc (void) { return argc; }
static const char *Cmd_Argv (int i) { return i == 1 && argc > 1 ? argv1 : ""; }

static jmp_buf sys_error;
static int findname_calls, prints;
static char last_print[256];
static void Con_Printf (const char *f, ...)
{
	prints++;
	snprintf (last_print, sizeof(last_print), "%s", f);
}
static qmodel_t *Mod_FindName (const char *n)
{
	findname_calls++;
	if (!n[0])
		longjmp (sys_error, 1);	/* gl_model.c / model.c: Sys_Error ("NULL name") */
	return &new_model;
}
/* The real Mod_ForName reaches Mod_FindName before it looks at crash. */
static qmodel_t *Mod_ForName (const char *n, qboolean crash)
{
	(void)crash;
	return Mod_FindName (n);
}
'''

MAIN = r'''
static const struct { int argc; const char *arg; const char *what; } cases[] = {
	{ 1, NULL,              "no argument" },
	{ 2, "",                "empty argument" },
	{ 2, "models/test.mdl", "models/test.mdl" },
};

static void run (int i, int viewthing)
{
	memset (edicts, 0, sizeof(edicts));
	edicts[0].v.classname = 1;
	edicts[1].v.classname = viewthing ? 12 : 1;
	edicts[1].v.frame = 5;
	edicts[1].v.modelindex = 2;
	sv.active = 1;
	sv.num_edicts = 2;
	memset (&cl, 0, sizeof(cl));
	cl.model_precache[2] = &old_model;
	argc = cases[i].argc;
	argv1 = cases[i].arg;
	findname_calls = prints = 0;
	last_print[0] = 0;
	if (setjmp (sys_error))
	{
		printf ("%s|%d|SYS_ERROR|%d|%d|-|-\n", cases[i].what, viewthing,
			findname_calls, prints);
		return;
	}
	Host_Viewmodel_f ();
	last_print[strcspn (last_print, "\n")] = 0;
	printf ("%s|%d|ok|%d|%d|%d|%s|%s\n", cases[i].what, viewthing,
		findname_calls, prints, (int)edicts[1].v.frame,
		cl.model_precache[2] == &new_model ? "new" : "old", last_print);
}

int main (void)
{
	int i;
	for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++)
	{
		run (i, 1);
		run (i, 0);
	}
	return 0;
}
'''

REAL = "models/test.mdl"


def fail(msg):
    sys.exit("FAIL: " + msg)


def lift(src):
    text = src.read_text()
    bodies = []
    for sig in SIGS:
        a = text.find(sig)
        if a < 0 or text.find(sig, a + 1) >= 0:
            fail("expected exactly one %r in %s" % (sig.split("\n")[0], src))
        b = text.find("\n}\n", a)
        bodies.append(text[a:b + 3])
    return bodies


def main():
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else HOST_CMD
    program = "\n".join([PRELUDE] + lift(src) + [MAIN])

    with tempfile.TemporaryDirectory() as work:
        c = Path(work) / "viewmodel.c"
        exe = Path(work) / "viewmodel"
        c.write_text(program)
        r = subprocess.run([os.environ.get("CC", "cc"), "-std=gnu99", "-w",
                            "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            fail("the lifted Host_Viewmodel_f no longer compiles against the "
                 "stubs:\n" + r.stderr[-3000:])
        out = subprocess.run([str(exe)], check=True, capture_output=True,
                             text=True).stdout.splitlines()

    errors = []
    print("%-17s %-9s %-9s %-9s %-6s %-5s %-6s %s" % (
        "argument", "viewthing", "result", "findname", "prints", "frame",
        "model", "last line"))
    for line in out:
        what, viewthing, result, calls, prints, frame, model, *last = line.split("|")
        last = last[0] if last else ""
        print("%-17s %-9s %-9s %-9s %-6s %-5s %-6s %s" % (
            what, viewthing, result, calls, prints, frame, model, last))
        tag = "%s, %s viewthing" % (what, "with" if viewthing == "1" else "no")
        if result == "SYS_ERROR":
            errors.append("%s: Mod_FindName(\"\") reached, Sys_Error kills "
                          "the engine" % tag)
            continue
        if what != REAL:
            if calls != "0":
                errors.append("%s: Mod_FindName called %s times" % (tag, calls))
            if prints != "1" or not last.startswith("usage: viewmodel"):
                errors.append("%s: want one usage line, got %s lines, last %r"
                              % (tag, prints, last))
            if frame != "5" or model != "old":
                errors.append("%s: viewthing changed (frame %s, model %s)"
                              % (tag, frame, model))
        elif viewthing == "1":
            if calls != "1" or prints != "0" or frame != "0" or model != "new":
                errors.append("%s: want model loaded and swapped in, got "
                              "findname %s prints %s frame %s model %s"
                              % (tag, calls, prints, frame, model))
        else:
            if calls != "0" or last != "No viewthing on map" or model != "old":
                errors.append("%s: want only \"No viewthing on map\", got "
                              "findname %s last %r model %s"
                              % (tag, calls, last, model))

    for e in errors:
        print("FAIL: " + e)
    if errors:
        sys.exit(1)
    print("PASS (%d cases)" % len(out))


if __name__ == "__main__":
    main()
