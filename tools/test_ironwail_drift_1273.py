#!/usr/bin/env python3
"""The #1273 drift rows that do NOT follow Ironwail, and why they hold.

The four that do follow upstream (con_notifyfade, con_notifyfadetime,
scr_conspeed, r_novis) are pinned with the other Ironwail-equal defaults in
tools/test_ironwail_inventory.py.  This file pins the two kept differences:

r_simd (engine/h2shared/gl_draw.c)
  * "1", CVAR_NONE.  Upstream archives it; here it is a bisection tool for the
    SSE2 mipmap path, and a saved 0 would silently persist a debugging state.

cl_sidespeed / cl_backspeed (cl_init.rs, cl_motion.rs)
  * "225" CVAR_NONE / "200" CVAR_ARCHIVE, Raven's values;
  * CL_BaseMove still never reads either (Hexen II movement is Raven's
    hardcoded 225 / 200; making them live would change how the game plays);
  * CL_FixedSpeedChanged, lifted with Cvar_HasValue from cvar.c and run: off
    its default (numerically, so "225.0" is the default) it prints exactly
    "<name> has no effect in Hexen II; movement speeds are fixed", and at the
    default it prints nothing;
  * CL_Init installs it on both, after registering them.

Docs: USAGE.md says the two do nothing and why r_simd is not saved; the
scorecard's drift section has no open #1273 row and records both reasons.

Each check runs on mutants that must fail (`--no-mutants` skips them).  Stock
python3, rustc and a C compiler.  GitHub #1273.
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ironwail_inventory as ii  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
DRAW = "engine/h2shared/gl_draw.c"
MOTION = "engine/rust/src/cl_motion.rs"
MAIN = "engine/rust/src/cl_init.rs"
CVAR = "engine/h2shared/cvar.c"
USAGE = "USAGE.md"
SCORECARD = "history/ARE_WE_IRONWAIL_YET.md"
FILES = (DRAW, MOTION, MAIN, CVAR, USAGE, SCORECARD)

NOTICE = "has no effect in Hexen II; movement speeds are fixed"


def compiler():
    for cc in (os.environ.get("CC"), "cc", "gcc", "clang"):
        if cc and shutil.which(cc):
            return cc
    print("FAIL: no C compiler (set CC)")
    sys.exit(1)


def function(src, sig):
    """A top-level definition whose first line matches `sig`, through its
    closing brace at column 0."""
    m = re.search(r"^%s\n\{\n.*?^\}\n" % sig, src, re.S | re.M)
    return m.group(0) if m else None


def decl(src, name):
    """Return the default and archive flag of a C or Rust cvar."""
    for _, key, default, archive, _ in ii.parse_rust_cvars(src, MOTION):
        if key == name:
            return default, "CVAR_ARCHIVE" if archive else "CVAR_NONE"
    m = re.search(r"\bcvar_t\s+\w+\s*=\s*\{\s*\"%s\"\s*,\s*\"([^\"]*)\"\s*,\s*(\w+)\s*\}"
                  % re.escape(name), ii.strip_c_comments(src))
    return (m.group(1), m.group(2)) if m else None


# ------------------------------------------------------------------ defaults

PINNED = (
    (DRAW, "r_simd", "1", "CVAR_NONE"),
    (MOTION, "cl_sidespeed", "225", "CVAR_NONE"),
    (MOTION, "cl_backspeed", "200", "CVAR_ARCHIVE"),
)


def check_defaults(t, cc, work):
    errs = []
    for path, name, default, flags in PINNED:
        got = decl(t[path], name)
        if got != (default, flags):
            errs.append("%s in %s is %r, want (%r, %r)" % (name, path, got, default, flags))
    return errs


DEFAULT_MUTANTS = [
    (DRAW, '{"r_simd", "1", CVAR_NONE}', '{"r_simd", "1", CVAR_ARCHIVE}', "r_simd archived like upstream"),
    (MOTION, 'c"cl_sidespeed", c"225", 0', 'c"cl_sidespeed", c"350", 0', "cl_sidespeed takes upstream's 350"),
    (MOTION, 'c"cl_backspeed", c"200", CVAR_ARCHIVE', 'c"cl_backspeed", c"200", 0', "cl_backspeed unarchived"),
]


# ------------------------------------------------------------- base movement

def check_basemove(t, cc, work):
    body = re.search(r'^pub unsafe extern "C" fn CL_BaseMove\(.*?^\}', t[MOTION], re.S | re.M)
    if not body:
        return ["CL_BaseMove not found"]
    code = ii.strip_c_comments(body.group(0))
    errs = []
    for name in ("cl_sidespeed", "cl_backspeed"):
        if name in code:
            errs.append("CL_BaseMove reads %s; Hexen II movement would change" % name)
    if not all(f"cmd.side {op}= 225.0 * {key};" in code for op, key in (
            ("+", "right"), ("-", "left"), ("+", "move_right"), ("-", "move_left"))):
        errs.append("CL_BaseMove no longer strafes at Raven's hardcoded 225")
    if "cmd.forward -= 200.0 * back;" not in code:
        errs.append("CL_BaseMove no longer backpedals at Raven's hardcoded 200")
    return errs


BASEMOVE_MUTANTS = [
    (MOTION, "cmd.forward -= 200.0 * back;",
     "cmd.forward -= cl_backspeed.value * back;", "cl_backspeed made live"),
    (MOTION, "cmd.side += 225.0 * move_right;",
     "cmd.side += cl_sidespeed.value * move_right;", "cl_sidespeed made live"),
]


# -------------------------------------------------------------------- notice

NOTICE_HARNESS = r'''
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
typedef struct cvar_s { const char *name; const char *string; unsigned int flags;
	float value; int integer; void *callback; void *next; const char *default_string; } cvar_t;
static char printed[1024];
void CON_Printf (unsigned flags, const char *fmt, ...)
{
	va_list ap;
	size_t n = strlen (printed);
	va_start (ap, fmt);
	vsnprintf (printed + n, sizeof printed - n, fmt, ap);
	va_end (ap);
}
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
@@HASVALUE@@
void CL_FixedSpeedChanged (cvar_t *var);
static void set (cvar_t *v, const char *s, const char *want)
{
	printed[0] = 0;
	v->string = s;
	CL_FixedSpeedChanged (v);
	CHECK (!strcmp (printed, want), "%s %s printed \"%s\", want \"%s\"", v->name, s, printed, want);
}
int main (void)
{
	cvar_t side = { "cl_sidespeed", "225", 0, 225, 225, 0, 0, "225" };
	cvar_t back = { "cl_backspeed", "200", 1, 200, 200, 0, 0, "200" };
	set (&side, "350", "cl_sidespeed @@NOTICE@@\n");
	set (&side, "225", "");
	set (&side, "225.0", "");
	set (&side, "0", "cl_sidespeed @@NOTICE@@\n");
	set (&back, "300", "cl_backspeed @@NOTICE@@\n");
	set (&back, "200", "");
	return fails != 0;
}
'''


def run_c(cc, work, name, code, obj):
    c = Path(work) / (name + ".c")
    exe = Path(work) / name
    c.write_text(code)
    r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-function",
                        "-o", str(exe), str(c), obj, "-lm"], capture_output=True, text=True)
    if r.returncode:
        return ["%s harness does not compile: %s" % (name, (r.stderr.strip().splitlines() or ["?"])[0])]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    errs = ["%s: %s" % (name, l[6:]) for l in r.stdout.splitlines() if l.startswith("FAIL: ")]
    if not errs and r.returncode:
        errs = ["%s harness exited %d" % (name, r.returncode)]
    return errs


def check_notice(t, cc, work):
    cb = re.search(r'^pub unsafe extern "C" fn CL_FixedSpeedChanged\(.*?^\}', t[MOTION], re.S | re.M)
    if not cb:
        return ["CL_FixedSpeedChanged not found in %s" % MOTION]
    hv = function(t[CVAR], r"qboolean Cvar_HasValue \(const cvar_t \*var, const char \*value\)")
    if not hv:
        return ["Cvar_HasValue not found in %s" % CVAR]
    rust = r'''
#[allow(dead_code)]
#[path = "@CVAR@"] mod cvar;
use cvar::CvarC;
use core::ffi::c_char;
extern "C" {
    fn CON_Printf(flags: u32, format: *const c_char, ...);
    fn Cvar_HasValue(var: *const CvarC, value: *const c_char) -> i32;
    #[allow(dead_code)]
    fn strcmp(a: *const c_char, b: *const c_char) -> i32;
}
#[no_mangle]
'''.replace("@CVAR@", str(ROOT / "engine/rust/src/cvar.rs")) + cb.group(0)
    obj = Path(work) / "notice.o"
    subprocess.run(["rustc", "--edition=2021", "--crate-type=lib", "--emit=obj",
                    "-O", "-Cpanic=abort", "-o", obj, "-"], input=rust, text=True, check=True)
    errs = run_c(cc, work, "notice", NOTICE_HARNESS.replace("@@HASVALUE@@", hv)
                 .replace("@@NOTICE@@", NOTICE), obj)
    init = re.search(r"^pub\(crate\) unsafe fn init\(\) \{.*?^\}", t[MAIN], re.S | re.M)
    if not init:
        return errs + ["CL_Init not found in %s" % MAIN]
    code = ii.strip_c_comments(init.group(0))
    for name in ("cl_sidespeed", "cl_backspeed"):
        reg = code.find("Cvar_RegisterVariable(&raw mut %s);" % name)
        cbk = code.find("Cvar_SetCallback(&raw mut %s, Some(CL_FixedSpeedChanged));" % name)
        if reg < 0 or cbk < 0:
            errs.append("CL_Init does not register %s with CL_FixedSpeedChanged" % name)
        elif cbk < reg:
            errs.append("CL_Init sets %s's callback before registering it" % name)
    return errs


NOTICE_MUTANTS = [
    (MOTION, "Cvar_HasValue(var, (*var).default_string) == 0", "Cvar_HasValue(var, (*var).default_string) != 0",
     "notice at the default instead of off it"),
    (MOTION, "Cvar_HasValue(var, (*var).default_string) == 0", "strcmp((*var).string, (*var).default_string) != 0",
     "textual compare: 225.0 counts as changed"),
    (MOTION, NOTICE, "is ignored", "notice text changed"),
    (MAIN, "    Cvar_SetCallback(&raw mut cl_sidespeed, Some(CL_FixedSpeedChanged));\n", "", "cl_sidespeed callback not installed"),
    (MAIN, "    Cvar_SetCallback(&raw mut cl_backspeed, Some(CL_FixedSpeedChanged));\n", "", "cl_backspeed callback not installed"),
]


# ---------------------------------------------------------------------- docs

def drift_rows(scorecard):
    sec = re.search(r"^## Default and archive drift\n(.*?)^## ", scorecard, re.S | re.M)
    return sec.group(1) if sec else ""


def check_docs(t, cc, work):
    errs = []
    usage = t[USAGE]
    if not re.search(r"`cl_sidespeed` and `cl_backspeed` do nothing here", usage):
        errs.append("USAGE.md does not say cl_sidespeed / cl_backspeed do nothing")
    if not re.search(r"`r_simd`[^\n]*\n?[^\n]*does not", usage):
        errs.append("USAGE.md does not say why r_simd is not saved")
    sec = drift_rows(t[SCORECARD])
    if not sec:
        return errs + ["scorecard drift section not found"]
    if re.search(r"open \(#1273\)", sec):
        errs.append("scorecard drift section still has an open #1273 row")
    simd = [l for l in sec.splitlines() if l.startswith("| `r_simd`")]
    if not simd or "bisection" not in simd[0] or "deliberate" not in simd[0]:
        errs.append("scorecard has no deliberate r_simd row naming it a bisection tool")
    speed = [l for l in sec.splitlines() if l.startswith("| `cl_sidespeed`, `cl_backspeed`")]
    if not speed or "movement" not in speed[0] or NOTICE not in speed[0]:
        errs.append("scorecard cl_sidespeed row does not record the movement reason and the notice")
    for name in ("con_notifyfade", "scr_conspeed", "r_novis"):
        if re.search(r"^\| [^|]*`%s`" % name, sec, re.M):
            errs.append("scorecard still lists %s as drift; it follows upstream now" % name)
    return errs


DOC_MUTANTS = [
    (USAGE, "- `cl_sidespeed` and `cl_backspeed` do nothing here.", "- `cl_sidespeed` and `cl_backspeed` are Raven's.",
     "USAGE note dropped"),
    (SCORECARD, "| `r_simd` | not archived | archived | deliberate (#1273): a bisection tool",
     "| `r_simd` | not archived | archived | **open (#1273)**: a bisection tool", "r_simd row back to open"),
    (SCORECARD, "| `r_simd` | not archived | archived |",
     "| `r_simd` | not archived | archived |\n| `r_novis` | not archived | archived | open |", "r_novis listed as drift again"),
]


ITEMS = [
    ("defaults", check_defaults, DEFAULT_MUTANTS),
    ("base movement", check_basemove, BASEMOVE_MUTANTS),
    ("notice", check_notice, NOTICE_MUTANTS),
    ("docs", check_docs, DOC_MUTANTS),
]


def main():
    cc = compiler()
    texts = {p: (ROOT / p).read_text(encoding="utf-8") for p in FILES}
    mutants = "--no-mutants" not in sys.argv[1:]
    bad = False
    with tempfile.TemporaryDirectory() as work:
        for name, check, muts in ITEMS:
            errs = check(texts, cc, work)
            if errs:
                for e in errs:
                    print("FAIL: %s: %s" % (name, e))
                bad = True
                continue
            caught = 0
            if mutants:
                for path, old, new, what in muts:
                    if texts[path].count(old) != 1:
                        print("FAIL: %s: mutant '%s' does not apply (%d matches)" % (name, what, texts[path].count(old)))
                        bad = True
                        continue
                    m = dict(texts)
                    m[path] = texts[path].replace(old, new, 1)
                    if not check(m, cc, work):
                        print("FAIL: %s: mutant survived: %s" % (name, what))
                        bad = True
                        continue
                    caught += 1
            print("PASS %s (#1273)%s" % (name, ": %d mutants caught" % caught if mutants else ", mutants skipped"))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
