#!/usr/bin/env python3
"""Lookup batches open and close in balance, across errors too (#1225).

A lookup batch (engine/rust/src/lookup_batch.rs) lets a map load trust each
directory listing once it has been checked.  A batch left open would make
the rest of the session trust stale listings, so this test checks that
every opener has a matching closer, and that the error paths close them.
Nothing here needs game data.

  - The Rust batch API is linked with
    the plaque's SCR_LoadBatchBegin/End, lifted from scr_loading.inc, then
    driven through what the engine does:
    - a plaque around model loads;
    - Host_Error, where SCR_EndLoadingPlaque runs and then the reset;
    - Host_EndGame, which resets with the plaque still up;
    - the next demo's plaque;
    - unbalanced ends;
    - Invalidate.
    After every sequence the depth must be back to 0.
  - host.c and host_recovery.rs: Host_Error and Host_EndGame reset the batches before their
    longjmp, and Host_Error ends the plaque before the reset.
  - gl_model.c and model.c: every load goes through Mod_LoadModelBatched,
    which brackets Mod_LoadModel.
  - screen.c (WEBSOFT): SCR_BeginLoadingPlaque opens the batch before
    its early return, and SCR_UpdateScreen closes it once no plaque holds it.
  - img_load.c: one search is bracketed in both of its callers.

Every check is also run against mutants of the sources, and each mutant must
be caught.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "batch": ROOT / "engine/rust/src/lookup_batch.rs",
    "header": ROOT / "engine/h2shared/quakefs.h",
    "plaque": ROOT / "engine/h2shared/scr_loading.inc",
    "host": ROOT / "engine/hexen2/host.c",
    "recovery": ROOT / "engine/rust/src/host_recovery.rs",
    "glmodel": ROOT / "engine/h2shared/gl_model.c",
    "model": ROOT / "engine/h2shared/model.c",
    "registry": ROOT / "engine/h2shared/cl_model_registry.h",
    "loader": ROOT / "engine/h2shared/cl_content.h",
    "reload": ROOT / "engine/h2shared/cl_reload.h",
    "screen": ROOT / "engine/h2shared/screen.c",
    "img": ROOT / "engine/h2shared/img_load.c",
}

DRIVER = r"""
#include <stdio.h>
typedef int qboolean;
#define true 1
#define false 0
@BATCH@
@PLAQUE@
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } } while (0)
static void model (void) { FS_LookupBatchBegin (); FS_LookupBatchEnd (); }
int main (void)
{
	unsigned int g;

	/* a load under the plaque: one generation across its models */
	SCR_LoadBatchBegin ();
	g = FS_LookupBatchGeneration ();
	CHECK (g != 0, "plaque: no batch open");
	FS_LookupBatchBegin ();
	CHECK (FS_LookupBatchGeneration () == g, "model: nested batch restarted");
	FS_LookupBatchEnd ();
	SCR_LoadBatchBegin ();	/* a second plaque begin: no second batch */
	SCR_LoadBatchEnd ();
	CHECK (FS_LookupBatchGeneration () == 0, "plaque: generation outside a batch");

	/* Host_Error mid-model: SCR_EndLoadingPlaque, then the reset */
	SCR_LoadBatchBegin ();
	FS_LookupBatchBegin ();
	SCR_LoadBatchEnd ();
	FS_LookupBatchReset ();
	CHECK (FS_LookupBatchGeneration () == 0, "Host_Error: a batch survived");

	/* Host_EndGame mid-model: the reset, with the plaque still up */
	SCR_LoadBatchBegin ();
	FS_LookupBatchBegin ();
	FS_LookupBatchReset ();
	CHECK (FS_LookupBatchGeneration () == 0, "Host_EndGame: a batch survived");
	/* a model loaded before the next plaque must not be taken for it */
	FS_LookupBatchBegin ();
	SCR_LoadBatchBegin ();
	FS_LookupBatchEnd ();
	CHECK (FS_LookupBatchGeneration () != 0, "next plaque: no batch of its own");
	model ();
	SCR_LoadBatchEnd ();
	CHECK (FS_LookupBatchGeneration () == 0, "next plaque: unbalanced after Host_EndGame");
	SCR_LoadBatchEnd ();	/* a second end does nothing */
	FS_LookupBatchEnd ();
	CHECK (FS_LookupBatchGeneration () == 0, "extra ends: depth went below zero");
	SCR_LoadBatchBegin ();
	CHECK (FS_LookupBatchGeneration () != 0, "after extra ends: plaque did not reopen");
	SCR_LoadBatchEnd ();
	CHECK (FS_LookupBatchGeneration () == 0, "after extra ends: plaque left a batch open");

	/* a plaque end after a reset must not close a batch opened since */
	SCR_LoadBatchBegin ();
	FS_LookupBatchReset ();
	FS_LookupBatchBegin ();
	SCR_LoadBatchEnd ();
	CHECK (FS_LookupBatchGeneration () != 0, "stale plaque end closed a later batch");
	FS_LookupBatchEnd ();
	CHECK (FS_LookupBatchGeneration () == 0, "stale plaque end: unbalanced");

	/* Invalidate: a new generation inside, nothing outside */
	SCR_LoadBatchBegin ();
	g = FS_LookupBatchGeneration ();
	FS_LookupBatchInvalidate ();
	CHECK (FS_LookupBatchGeneration () != g && FS_LookupBatchGeneration () != 0,
	       "Invalidate: same generation");
	SCR_LoadBatchEnd ();
	FS_LookupBatchInvalidate ();
	CHECK (FS_LookupBatchGeneration () == 0,
	       "Invalidate: opened a batch");
	return fails != 0;
}
"""


def body(src, head):
    """The text of the function whose definition starts with head."""
    i = src.find(head + "\n{")
    if i < 0:
        return None
    j = src.find("\n}\n", i)
    return src[i:j + 2] if j > 0 else None


def lift_runtime(t):
    p = t["plaque"]
    c = p.find("static qboolean\t\tscr_loadbatch;")
    d = body(p, "static void SCR_LoadBatchEnd (void)")
    if c < 0 or not d:
        raise ValueError("missing SCR_LoadBatch functions")
    e = p.find(d) + len(d)
    return p[c:e]


def run_runtime(t, work):
    decls = "\n".join(line for line in t["header"].splitlines() if line.startswith("extern ") and "FS_LookupBatch" in line)
    src = DRIVER.replace("@BATCH@", decls).replace("@PLAQUE@", lift_runtime(t))
    rust = Path(work) / "lookup_batch.rs"
    obj = rust.with_suffix(".o")
    rust.write_text(t["batch"])
    subprocess.run(["rustc", "--edition=2021", "-O", "--crate-type=lib", "--emit=obj",
                    str(rust), "-o", str(obj)], check=True)
    c = Path(work) / "batch.c"
    exe = Path(work) / "batch"
    c.write_text(src)
    r = subprocess.run(["cc", "-std=gnu99", "-Werror", "-o", str(exe), str(c), str(obj)],
                       capture_output=True, text=True)
    if r.returncode:
        return ["runtime: compile failed: " + r.stderr.strip()[:400]]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    return [l for l in r.stdout.splitlines() if l.startswith("FAIL")] or \
        ([] if r.returncode == 0 else ["runtime: exited %d" % r.returncode])


def order(text, *needles):
    """Every needle present, in this order."""
    pos = -1
    for n in needles:
        i = text.find(n, pos + 1)
        if i < 0:
            return False
        pos = i
    return True


def run_static(t):
    errs = []
    host = t["host"]
    eg = body(host, "void Host_EndGame (const char *message, ...)")
    he = body(host, "void Host_Error (const char *error, ...)")
    error, end = t["recovery"].split("fn Host_RecoverEndGame(", 1)
    if not eg or not order(eg, "Host_RecoverEndGame (string)", "longjmp (host_abort") or not order(
            end, "disconnect()", "FS_LookupBatchReset();"):
        errs.append("Host_EndGame does not reset the batches before its longjmp")
    if not he or not order(he, "Host_RecoverError (string,", "longjmp (host_abort") or not order(
            error, "invoke(SCR_EndLoadingPlaque)", "FS_LookupBatchReset();", "disconnect()"):
        errs.append("Host_Error does not end the plaque, then reset, then longjmp")
    for k in ("glmodel", "model"):
        m = body(t[k], "static qmodel_t *Mod_LoadModelBatched (qmodel_t *mod, qboolean crash)")
        if not m or not order(m, "FS_LookupBatchBegin ();", "Mod_LoadModel (mod, crash);",
                              "FS_LookupBatchEnd ();"):
            errs.append("%s: Mod_LoadModelBatched does not bracket the loader" % FILES[k].name)
        # every load goes through the batch: the loader's only caller is it
        callers = t[k] + t["registry"] + t["loader"]
        if k == "glmodel":
            callers += t["reload"]
        if len(re.findall(r"(?<![\w*])Mod_LoadModel ?\(", callers)) != 1:
            errs.append("%s: Mod_LoadModel is called outside Mod_LoadModelBatched" % FILES[k].name)
    sc = t["screen"]
    bp = body(sc, "void SCR_BeginLoadingPlaque (void)")
    if not bp or not order(bp, "SCR_LoadBatchBegin ();", "if (cls.state != ca_connected)"):
        errs.append("screen.c: SCR_BeginLoadingPlaque opens no batch before its early return")
    # The software driver's plaque-less close runs in check-rust-render-frame.sh.
    pl = t["plaque"]
    for fn, call in (("static void SCR_LoadingBegin (void)", "SCR_LoadBatchBegin ();"),
                     ("static void SCR_LoadingEnd (void)", "SCR_LoadBatchEnd ();")):
        b = body(pl, fn)
        if not b or call not in b:
            errs.append("scr_loading.inc: %s does not call %s" % (fn, call))
    fb = body(t["img"], "static qboolean IMG_FindReplacementBatched (const char *name, const char *modelname,\n\t\t\t\t\t    qboolean allow_compressed, imgreplace_t *out)")
    if not fb or not order(fb, "FS_LookupBatchBegin ();", "IMG_FindReplacement (",
                           "FS_LookupBatchEnd ();"):
        errs.append("img_load.c: a search is not bracketed")
    if len(re.findall(r"IMG_FindReplacementBatched \(", t["img"])) < 3:
        errs.append("img_load.c: a caller searches outside IMG_FindReplacementBatched")
    return errs


def check(t, work):
    return run_static(t) or run_runtime(t, work)


MUTANTS = [
    ("batch", "self.depth = self.depth.saturating_sub(1);", "self.depth = self.depth.wrapping_sub(1);"),
    ("batch", "    self.depth = 0;\n            self.resets", "    self.resets"),
    ("plaque", "\tif (scr_loadbatch && scr_loadbatch_resets == FS_LookupBatchResets ())\n\t\treturn;",
     "\tif (scr_loadbatch)\n\t\treturn;"),
    ("plaque", "\tif (scr_loadbatch && scr_loadbatch_resets == FS_LookupBatchResets ())\n\t\tFS_LookupBatchEnd ();",
     "\tif (scr_loadbatch)\n\t\tFS_LookupBatchEnd ();"),
    ("plaque", "\tscr_loadbatch = false;\n}", "}"),
    ("recovery", "    unsafe { FS_LookupBatchReset(); }\n    0\n}", "    0\n}"),
    ("glmodel", "\tFS_LookupBatchEnd ();\n\treturn loaded;", "\treturn loaded;"),
    ("model", "\tFS_LookupBatchBegin ();\n\tloaded", "\tloaded"),
    ("glmodel", "\treturn Mod_LoadModelBatched (mod, crash);", "\treturn Mod_LoadModel (mod, crash);"),
    ("registry", "\tMod_LoadModelBatched (mod, true);", "\tMod_LoadModel (mod, true);"),
    ("reload", "\t\tMod_LoadModelBatched (mod, false);\n\t\tspr_reload_only = false;",
     "\t\tMod_LoadModel (mod, false);\n\t\tspr_reload_only = false;"),
    ("loader", "\tloaded = Mod_LoadModelBatched (mod, false);\n\tif (HW_ModelLoad",
     "\tloaded = Mod_LoadModel (mod, false);\n\tif (HW_ModelLoad"),
    ("screen", "\tSCR_LoadBatchBegin ();\n\tif (cls.state != ca_connected)", "\tif (cls.state != ca_connected)"),
    ("img", "\tFS_LookupBatchEnd ();\n\timg_dirskip = false;", "\timg_dirskip = false;"),
]


def main():
    texts = {k: p.read_text(encoding="latin-1") for k, p in FILES.items()}
    with tempfile.TemporaryDirectory() as work:
        errs = check(texts, work)
        if errs:
            for e in errs:
                print("FAIL:", e)
            return 1
        missed = []
        for k, old, new in MUTANTS:
            if texts[k].count(old) != 1:
                print("FAIL: mutant anchor not found once in %s: %r" % (FILES[k].name, old[:60]))
                return 1
            m = dict(texts)
            m[k] = texts[k].replace(old, new)
            if not check(m, work):
                missed.append("%s: %r" % (FILES[k].name, old[:60]))
        if missed:
            for x in missed:
                print("FAIL: mutant not caught:", x)
            return 1
    print("PASS lookup batches stay balanced across plaques, models, Host_Error and "
          "Host_EndGame (#1225): %d mutants caught" % len(MUTANTS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
