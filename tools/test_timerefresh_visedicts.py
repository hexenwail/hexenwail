#!/usr/bin/env python3
"""A frame rendered again without a client frame draws what the first did (#1315).

The renderer's world walk appends the static entities it reaches to
cl_visedicts (R_StoreEfrags), and only the next client frame
(CL_RelinkEntities) empties the list.  timerefresh renders 128 views inside
one host frame, so each view stored every static entity again and drew them
all: on sot's mill the first run averaged 5.6 ms a frame, the next 12.3, the
next 19.0.  CL_VisEdictsForRender, called at the top of each R_RenderView,
puts the list back to what the client frame built.

  render   CL_VisEdictsForRender lifted from cl_main.c and run against a
           stand-in client (relink: empty the list, count the relink, add
           the dynamic entities) and a stand-in world walk (R_StoreEfrags'
           visframe rule, r_framecount advancing each render).  Every render
           of one client frame holds the client's entities and one copy of
           each static, however many renders; a new client frame starts
           again from its own list; a list something emptied is never grown
           back over stale entries.
  pins     CL_RelinkEntities counts the relink where it empties the list;
           both R_RenderViews (GL, software) call CL_VisEdictsForRender
           before they draw; both timerefreshes time in double, as
           Ironwail's does; the test is in extended.yml.

Then every mutant in MUTANTS must fail one of them.
"""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
CL = "engine/rust/cl_entities/tests/cl_main.c"  # check-rust-cl-entities.sh oracle
CLH = "engine/hexen2/client.h"
GLR = "engine/hexen2/gl_rmain.c"
SWR = "engine/hexen2/r_main.c"
GLM = "engine/hexen2/gl_rmisc.c"
SWM = "engine/hexen2/r_misc.c"
EXT = ".github/workflows/extended.yml"
FILES = [CL, CLH, GLR, SWR, GLM, SWM, EXT]


class Fail(Exception):
    pass


TEXTS = {}


def c_function(text, header):
    i = text.find(header + "\n{")
    if i < 0:
        raise Fail("no `%s`" % header)
    j = text.find("\n}\n", i)
    return text[i:j + 3]


HARNESS = r"""
#include <stdio.h>
#define MAX_VISEDICTS 64
typedef struct { int visframe; } entity_t;
int		cl_numvisedicts;
entity_t	*cl_visedicts[MAX_VISEDICTS];
static entity_t	dyn[8], statics[5];
static int	r_framecount;
%(relinks)s
%(fn)s
/* CL_RelinkEntities, as far as the list goes. */
static void relink (int ndyn)
{
	int i;
	cl_numvisedicts = 0;
	%(count)s
	for (i = 0; i < ndyn; i++)
		cl_visedicts[cl_numvisedicts++] = &dyn[i];
}
/* R_RenderView: the call, then R_SetupFrame's r_framecount++ and the world
 * walk's R_StoreEfrags over every static (each reached once a walk). */
static void render (void)
{
	int i;
	CL_VisEdictsForRender ();
	r_framecount++;
	for (i = 0; i < 5; i++)
		if (statics[i].visframe != r_framecount && cl_numvisedicts < MAX_VISEDICTS)
		{
			cl_visedicts[cl_numvisedicts++] = &statics[i];
			statics[i].visframe = r_framecount;
		}
}
int main (void)
{
	int i;
	relink (3); render (); printf ("%%d ", cl_numvisedicts);
	for (i = 0; i < 128; i++) render ();
	printf ("%%d ", cl_numvisedicts);
	relink (2); render (); printf ("%%d ", cl_numvisedicts);
	render (); render (); printf ("%%d ", cl_numvisedicts);
	/* The list emptied without a relink counted: nothing comes back. */
	cl_numvisedicts = 1; CL_VisEdictsForRender (); printf ("%%d ", cl_numvisedicts);
	relink (4); printf ("%%d ", cl_numvisedicts); CL_VisEdictsForRender (); printf ("%%d\n", cl_numvisedicts);
	return 0;
}
"""
WANT = "8 8 7 7 1 4 4"


def check_render(cc, td):
    cl = TEXTS[CL]
    fn = c_function(cl, "void CL_VisEdictsForRender (void)")
    decl = "static int\tcl_relinks;"
    if decl not in cl:
        raise Fail("cl_main.c: no `%s`" % decl)
    reset = "\tcl_numvisedicts = 0;\n\tcl_relinks++;\n"
    count = "cl_relinks++;" if reset in cl else ""
    src = os.path.join(td, "t.c")
    exe = os.path.join(td, "t")
    with open(src, "w") as f:
        f.write(HARNESS % {"relinks": decl, "fn": fn, "count": count})
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-o", exe, src], capture_output=True, text=True)
    if r.returncode:
        raise Fail("does not build:\n" + r.stderr)
    out = subprocess.run([exe], capture_output=True, text=True).stdout.strip()
    if out != WANT:
        raise Fail("renders of one client frame: got `%s`, want `%s` (client entities + one copy of each "
                   "static per render; a new client frame from its own list; an emptied list stays empty)"
                   % (out, WANT))


def check_pins():
    if "void CL_VisEdictsForRender (void);" not in TEXTS[CLH]:
        raise Fail("client.h does not declare CL_VisEdictsForRender")
    gl = c_function(TEXTS[GLR], "void R_RenderView (void)")
    want = ("\tif (r_norefresh.integer)\n\t\treturn;\n"
            "\tGL_WarmupShaders (true);\n\tCL_VisEdictsForRender ();\n")
    if want not in gl:
        raise Fail("gl_rmain.c: R_RenderView must call CL_VisEdictsForRender first, after r_norefresh")
    sw = c_function(TEXTS[SWR], "void R_RenderView (void)")
    if "\tCL_VisEdictsForRender ();\n\tR_RenderView_ ();" not in sw:
        raise Fail("r_main.c: R_RenderView must call CL_VisEdictsForRender before R_RenderView_")
    for rel in (GLM, SWM):
        tr = c_function(TEXTS[rel], ("static " if rel == GLM else "") + "void R_TimeRefresh_f (void)")
        if "\tdouble\t\tstart, stop, time;" not in tr:
            raise Fail("%s: R_TimeRefresh_f must time in double (Ironwail's)" % rel)
    if "python3 tools/test_timerefresh_visedicts.py" not in TEXTS[EXT]:
        raise Fail("extended.yml does not run tools/test_timerefresh_visedicts.py")


MUTANTS = [
    (CL, "relink not counted", "\tcl_numvisedicts = 0;\n\tcl_relinks++;\n", "\tcl_numvisedicts = 0;\n"),
    (CL, "never puts the list back", "\telse if (cl_numvisedicts > count)\n\t\tcl_numvisedicts = count;",
     "\telse if (0)\n\t\tcl_numvisedicts = count;"),
    (CL, "grows an emptied list back", "\telse if (cl_numvisedicts > count)", "\telse if (cl_numvisedicts != count)"),
    (CL, "keeps the first client frame's count", "\t\trelinks = cl_relinks;\n", ""),
    (CL, "count taken every render", "\tif (relinks != cl_relinks)\n\t{",
     "\tif (relinks != cl_relinks || cl_numvisedicts >= 0)\n\t{"),
    (CLH, "not declared", "void CL_VisEdictsForRender (void);\n", ""),
    (GLR, "GL view not reset", "\tGL_WarmupShaders (true);\n\tCL_VisEdictsForRender ();\n",
     "\tGL_WarmupShaders (true);\n"),
    (SWR, "software view not reset", "\tCL_VisEdictsForRender ();\n\tR_RenderView_ ();", "\tR_RenderView_ ();"),
    (GLM, "GL timerefresh in float", "\tdouble\t\tstart, stop, time;", "\tfloat\t\tstart, stop, time;"),
    (SWM, "software timerefresh in float", "\tdouble\t\tstart, stop, time;", "\tfloat\t\tstart, stop, time;"),
    (EXT, "not in CI", "python3 tools/test_timerefresh_visedicts.py", "true"),
]


def run_all(cc, td):
    check_render(cc, td)
    check_pins()


def main():
    global TEXTS
    cc = shutil.which("gcc") or shutil.which("cc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler")
    base = {f: (ROOT / f).read_text() for f in FILES}
    with tempfile.TemporaryDirectory() as td:
        TEXTS = dict(base)
        try:
            run_all(cc, td)
        except Fail as f:
            sys.exit("FAIL: timerefresh entity list (#1315):\n" + str(f))
        blind = []
        for rel, name, old, new in MUTANTS:
            if base[rel].count(old) != 1:
                sys.exit("FAIL: mutant %r: anchor found %d times in %s, want 1" % (name, base[rel].count(old), rel))
            TEXTS = dict(base)
            TEXTS[rel] = base[rel].replace(old, new)
            try:
                run_all(cc, td)
                blind.append(name)
            except Fail as f:
                if str(f).startswith("does not build"):
                    blind.append(name + " (does not build)")
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
    print("PASS timerefresh entity list (#1315): every render of a client frame holds one copy of each "
          "static entity, both renderers reset it, both timerefreshes time in double; %d mutants caught"
          % len(MUTANTS))


if __name__ == "__main__":
    main()
