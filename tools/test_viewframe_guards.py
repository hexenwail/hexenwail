#!/usr/bin/env python3
"""The viewthing console commands (viewmodel, viewframe, viewnext, viewprev)
only touch a live server's viewthing, only through a model slot inside
cl.model_precache, only act on an alias model, and keep its frame inside
[0, numframes-1] (GitHub #805).

Bugs this pins:

  - cl.model_precache[0] is never filled, so a viewthing with modelindex 0
    handed NULL to m->numframes (viewframe, viewnext) or to PrintFrameName
    (viewprev): a client crash;
  - a modelindex below 1 or at/after MAX_MODELS was read (frame commands)
    or written (viewmodel) outside the slot range;
  - viewframe clamped only from above, so `viewframe -5` stored -5 and the
    next viewnext printed hdr->frames[-4], out of bounds; a NaN frame
    passed every clamp;
  - PrintFrameName reads an alias header, so a viewthing holding a .bsp or
    a .spr reached Mod_Extradata's "caching failed" or misread sprite data;
  - FindViewthing walked sv's edicts after a disconnect, when they are
    stale.

This lifts the source from FindViewthing through Host_Viewprev_f out of
engine/hexen2/host_cmd.c verbatim (so Host_Viewmodel_f, PrintFrameName and
any helper between them come along), compiles it against stubs, and runs
every case in a forked child so a bad dereference shows up as a crash
instead of killing the test.

The stubs are built to make mistakes visible rather than lucky:

  - cl.model_precache sits between two arrays of pointers to a bogus but
    valid alias model, and slot 0 holds one too, so reading a slot outside
    1..MAX_MODELS-1 acts on it and writing one changes the arrays;
  - Mod_Extradata stops on a non-alias model the way the real one does;
  - the alias header sits after frame names reading "OOB", so a negative
    index prints "OOB".

It requires:

  - no live server, or no usable slot or alias model: no crash, no
    Mod_Extradata, one console line, frame and every slot untouched;
  - viewframe clamps to [0, numframes-1] from both sides, NaN to 0;
  - viewnext and viewprev step by one, stop at both ends, and print the
    name of the frame they land on;
  - viewmodel into a valid slot loads the model there and resets the frame.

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

FIRST = "static edict_t *FindViewthing (void)\n{"
LAST = "static void Host_Viewprev_f (void)\n{"

PRELUDE = r'''
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef enum { false, true } qboolean;
typedef enum { mod_brush, mod_sprite, mod_alias } modtype_t;
typedef struct qmodel_s { modtype_t type; int numframes; } qmodel_t;
typedef struct { char name[16]; } maliasframedesc_t;
typedef struct { int numframes; maliasframedesc_t frames[1]; } aliashdr_t;
typedef struct {
	struct {
		int classname;
		float frame, modelindex;
	} v;
} edict_t;

#define MAX_MODELS 8
static struct { int active; int num_edicts; } sv;
static edict_t edicts[2];
#define EDICT_NUM(n) (&edicts[(n)])
/* before[] and after[] catch any slot read or write outside
 * model_precache; pointer arrays pack with no padding. */
static struct {
	qmodel_t *before[MAX_MODELS];
	qmodel_t *model_precache[MAX_MODELS];
	qmodel_t *after[MAX_MODELS];
} cl, cl_want;

/* offset 0 is "", 1 is "worldspawn", 12 is "viewthing" */
static const char pr_strings[] = "\0worldspawn\0viewthing";
static const char *PR_GetString (int s) { return pr_strings + s; }

static const char *argv1 = "";
static int Cmd_Argc (void) { return 2; }
static const char *Cmd_Argv (int i) { return i == 1 ? argv1 : ""; }

/* Frame names "f0".."f7" preceded by frames named "OOB", so a negative
 * index lands on "OOB" instead of off the end of a real allocation. */
static struct {
	maliasframedesc_t below[8];
	aliashdr_t hdr;
	maliasframedesc_t more[7];
} alias_data;

static int extradata_calls, forname_calls, prints;
static char last_print[256];
static void Con_Printf (const char *f, ...)
{
	va_list ap;
	va_start (ap, f);
	vsnprintf (last_print, sizeof(last_print), f, ap);
	va_end (ap);
	last_print[strcspn (last_print, "\n")] = 0;
	prints++;
}
static void *Mod_Extradata (qmodel_t *m)
{
	extradata_calls++;
	if (m->type != mod_alias)
	{
		/* gl_model.c: a .bsp never caches, Sys_Error ("caching failed");
		 * a .spr's data is not an aliashdr_t either way. */
		printf ("SYS_ERROR\n");
		fflush (stdout);
		_exit (0);
	}
	return &alias_data.hdr;
}
static qmodel_t loaded = { mod_alias, 4 };
static qmodel_t *Mod_ForName (const char *n, qboolean crash)
{
	(void)n; (void)crash;
	forname_calls++;
	return &loaded;
}
'''

MAIN = r'''
enum { CMD_MODEL, CMD_FRAME, CMD_NEXT, CMD_PREV };
static const char *const cmd_names[] = { "viewmodel", "viewframe", "viewnext", "viewprev" };

static qmodel_t brush = { mod_brush, 1 };
static qmodel_t sprite = { mod_sprite, 3 };
static qmodel_t alias4 = { mod_alias, 4 };
static qmodel_t alias0 = { mod_alias, 0 };
static qmodel_t bogus = { mod_alias, 4 };	/* in every slot that must not be used */

static const struct {
	const char *what;
	int cmd;
	const char *arg;
	int modelindex;
	qmodel_t *model;	/* put in cl.model_precache[modelindex] if in range */
	float start;
	int dead;		/* sv.active false: disconnected */
} cases[] = {
	{ "slot 0",         CMD_FRAME, "2",  0, NULL,    1 },
	{ "slot 0",         CMD_NEXT,  "",   0, NULL,    1 },
	{ "slot 0",         CMD_PREV,  "",   0, NULL,    1 },
	{ "slot -1",        CMD_FRAME, "2", -1, NULL,    1 },
	{ "slot -1",        CMD_NEXT,  "",  -1, NULL,    1 },
	{ "slot empty",     CMD_NEXT,  "",   3, NULL,    1 },
	{ "slot past end",  CMD_PREV,  "",   9, NULL,    1 },
	{ "slot MAX_MODELS", CMD_NEXT, "",   8, NULL,    1 },
	{ "brush",          CMD_FRAME, "2",  1, &brush,  1 },
	{ "brush",          CMD_NEXT,  "",   1, &brush,  1 },
	{ "brush",          CMD_PREV,  "",   1, &brush,  1 },
	{ "sprite",         CMD_NEXT,  "",   1, &sprite, 1 },
	{ "sprite",         CMD_PREV,  "",   1, &sprite, 1 },
	{ "alias 0 frames", CMD_FRAME, "2",  1, &alias0, 1 },
	{ "alias 0 frames", CMD_NEXT,  "",   1, &alias0, 1 },
	{ "alias 0 frames", CMD_PREV,  "",   1, &alias0, 1 },
	{ "server off",     CMD_FRAME, "2",  1, &alias4, 1, 1 },
	{ "server off",     CMD_NEXT,  "",   1, &alias4, 1, 1 },
	{ "server off",     CMD_MODEL, "m",  1, &alias4, 1, 1 },
	{ "slot 0",         CMD_MODEL, "m",  0, NULL,    1 },
	{ "slot -1",        CMD_MODEL, "m", -1, NULL,    1 },
	{ "slot MAX_MODELS", CMD_MODEL, "m", 8, NULL,    1 },
	{ "alias",          CMD_MODEL, "m",  2, &alias4, 1 },
	{ "alias",          CMD_FRAME, "-5", 1, &alias4, 1 },
	{ "alias",          CMD_FRAME, "99", 1, &alias4, 1 },
	{ "alias",          CMD_FRAME, "2",  1, &alias4, 0 },
	{ "alias",          CMD_NEXT,  "",   1, &alias4, 1 },
	{ "alias",          CMD_NEXT,  "",   1, &alias4, 3 },
	{ "alias",          CMD_NEXT,  "",   1, &alias4, -5 },
	{ "alias",          CMD_NEXT,  "",   1, &alias4, NAN },
	{ "alias",          CMD_PREV,  "",   1, &alias4, 2 },
	{ "alias",          CMD_PREV,  "",   1, &alias4, 0 },
	{ "alias",          CMD_PREV,  "",   1, &alias4, 9 },
	{ "alias",          CMD_PREV,  "",   1, &alias4, NAN },
};

static void run (int i)
{
	int k, mi = cases[i].modelindex;

	memset (&alias_data, 0, sizeof(alias_data));
	for (k = 0; k < 8; k++)
		strcpy (alias_data.below[k].name, "OOB");
	for (k = 0; k < 8; k++)
		snprintf (alias_data.hdr.frames[k].name, 16, "f%d", k);
	alias_data.hdr.numframes = 4;

	memset (edicts, 0, sizeof(edicts));
	edicts[0].v.classname = 1;
	edicts[1].v.classname = 12;
	edicts[1].v.frame = cases[i].start;
	edicts[1].v.modelindex = mi;
	sv.active = !cases[i].dead;
	sv.num_edicts = 2;
	for (k = 0; k < MAX_MODELS; k++)
		cl.before[k] = cl.after[k] = &bogus;
	memset (cl.model_precache, 0, sizeof(cl.model_precache));
	cl.model_precache[0] = &bogus;
	if (mi > 0 && mi < MAX_MODELS)
		cl.model_precache[mi] = cases[i].model;
	cl_want = cl;
	if (cases[i].cmd == CMD_MODEL && !cases[i].dead && mi > 0 && mi < MAX_MODELS)
		cl_want.model_precache[mi] = &loaded;
	argv1 = cases[i].arg;
	extradata_calls = forname_calls = prints = 0;
	last_print[0] = 0;

	switch (cases[i].cmd)
	{
	case CMD_MODEL: Host_Viewmodel_f (); break;
	case CMD_FRAME: Host_Viewframe_f (); break;
	case CMD_NEXT:  Host_Viewnext_f (); break;
	case CMD_PREV:  Host_Viewprev_f (); break;
	}
	printf ("ok|%g|%d|%d|%s|%s\n", edicts[1].v.frame,
		extradata_calls + forname_calls, prints,
		memcmp (&cl, &cl_want, sizeof(cl)) ? "changed" : "as-wanted",
		last_print);
}

int main (void)
{
	int i, status;

	for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++)
	{
		printf ("%s|%s|%s|%g|", cases[i].what, cmd_names[cases[i].cmd],
			cases[i].arg, cases[i].start);
		fflush (stdout);
		if (fork () == 0)
		{
			run (i);
			fflush (stdout);
			_exit (0);
		}
		wait (&status);
		if (WIFSIGNALED(status))
			printf ("CRASH\n");
		fflush (stdout);
	}
	return 0;
}
'''

# What a case that must do nothing prints, by model.
REFUSAL = {
    "server off": "No viewthing on map",
}
NO_MODEL = "viewthing has no alias model"
NO_SLOT = "viewthing has no model slot"

# Valid alias model: (command, argument, start) -> (frame after, line printed)
ALIAS = {
    ("viewmodel", "m", "1"): ("0", None),
    ("viewframe", "-5", "1"): ("0", None),
    ("viewframe", "99", "1"): ("3", None),
    ("viewframe", "2", "0"): ("2", None),
    ("viewnext", "", "1"): ("2", "frame 2: f2"),
    ("viewnext", "", "3"): ("3", "frame 3: f3"),
    ("viewnext", "", "-5"): ("0", "frame 0: f0"),
    ("viewnext", "", "nan"): ("0", "frame 0: f0"),
    ("viewprev", "", "2"): ("1", "frame 1: f1"),
    ("viewprev", "", "0"): ("0", "frame 0: f0"),
    ("viewprev", "", "9"): ("3", "frame 3: f3"),
    ("viewprev", "", "nan"): ("0", "frame 0: f0"),
}


def fail(msg):
    sys.exit("FAIL: " + msg)


def lift(src):
    text = src.read_text()
    a = text.find(FIRST)
    b = text.find(LAST)
    if a < 0 or b < a or text.find(FIRST, a + 1) >= 0 or text.find(LAST, b + 1) >= 0:
        fail("expected one FindViewthing followed by one Host_Viewprev_f in %s"
             % src)
    return text[a:text.find("\n}\n", b) + 3]


def main():
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else HOST_CMD
    program = "\n".join([PRELUDE, lift(src), MAIN])

    with tempfile.TemporaryDirectory() as work:
        c = Path(work) / "viewframe.c"
        exe = Path(work) / "viewframe"
        c.write_text(program)
        r = subprocess.run([os.environ.get("CC", "cc"), "-std=gnu99", "-w",
                            "-o", str(exe), str(c), "-lm"],
                           capture_output=True, text=True)
        if r.returncode:
            fail("the lifted view commands no longer compile against the "
                 "stubs:\n" + r.stderr[-3000:])
        out = subprocess.run([str(exe)], check=True, capture_output=True,
                             text=True).stdout.splitlines()

    errors = []
    fmt = "%-16s %-10s %-4s %-6s %-10s %-6s %-6s %-6s %-10s %s"
    print(fmt % ("model", "command", "arg", "start", "result", "frame",
                 "loads", "prints", "slots", "last line"))
    for line in out:
        what, cmd, arg, start, result, *rest = line.split("|")
        frame, loads, prints, slots, last = (rest + ["-"] * 4 + [""])[:5]
        print(fmt % (what, cmd, arg, start, result, frame, loads, prints,
                     slots, last))
        tag = "%s %s%s on %s from frame %s" % (cmd, arg, " " if arg else "",
                                                 what, start)
        if result != "ok":
            errors.append("%s: %s" % (tag, result))
            continue
        if slots != "as-wanted":
            errors.append("%s: model slots %s" % (tag, slots))
        if what == "alias":
            want_frame, want_line = ALIAS[(cmd, arg, start)]
            if frame != want_frame:
                errors.append("%s: frame %s, want %s" % (tag, frame, want_frame))
            if want_line and last != want_line:
                errors.append("%s: printed %r, want %r" % (tag, last, want_line))
            if not want_line and prints != "0":
                errors.append("%s: printed %r, want nothing" % (tag, last))
            continue
        want = REFUSAL.get(what, NO_SLOT if cmd == "viewmodel" else NO_MODEL)
        if loads != "0":
            errors.append("%s: loaded a model (Mod_Extradata/Mod_ForName)" % tag)
        if frame != start:
            errors.append("%s: frame changed to %s" % (tag, frame))
        if prints != "1" or last != want:
            errors.append("%s: want one %r line, got %s lines, last %r"
                          % (tag, want, prints, last))

    for e in errors:
        print("FAIL: " + e)
    if errors:
        sys.exit(1)
    print("PASS (%d cases)" % len(out))


if __name__ == "__main__":
    main()
