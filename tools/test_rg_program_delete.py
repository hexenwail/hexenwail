#!/usr/bin/env python3
"""Gate test for SDL_GPU graphics program deletion & R_DeleteProgram routing (#77):
- bans raw glDeleteProgram_fp across engine/ outside R_DeleteProgram (gl_shader.c),
  gl_programcache.h (GL-only binary cache), gl_func.h, rg_null.c, and web_canvas_gl2.c
- verifies R_DeleteProgram lives unconditionally in gl_shader.h / gl_shader.c (outside
  #ifndef USE_GLES) and is not duplicated in gl_compute.h / gl_compute.c
- verifies RG_Pipeline_ForgetProgram (rg_internal.h / rg_pipeline.c) and RG_ProgramDelete /
  RG_Program (rg_shader.c) wiring
- compiles and runs the real RG_Pipeline_ForgetProgram, RG_Program, and RG_ProgramDelete
  under -DUSE_SDL_GPU against fake SDL_GPU hooks (flush -> evict -> release ordering,
  bucket chaining & NULL cached pipeline, rg_last_pipe eviction vs preservation,
  use-after-delete NULL guard, double-delete & invalid ID no-ops, rg_dev == NULL guard,
  compute program deletion, and 0 RG_NoteUnhandled calls)
- verifies wiring mutations fail the gate
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RG_INTERNAL = ROOT / "engine/h2shared/rg_internal.h"
RG_PIPELINE = ROOT / "engine/h2shared/rg_pipeline.c"
RG_SHADER = ROOT / "engine/h2shared/rg_shader.c"
GL_SHADER_H = ROOT / "engine/h2shared/gl_shader.h"
GL_SHADER_C = ROOT / "engine/h2shared/gl_shader.c"
GL_COMPUTE_H = ROOT / "engine/h2shared/gl_compute.h"
GL_COMPUTE_C = ROOT / "engine/h2shared/gl_compute.c"
GL_POSTPROCESS = ROOT / "engine/h2shared/gl_postprocess.c"
GL_SHADOW = ROOT / "engine/h2shared/gl_shadow.c"

RAW_DELETE_EXEMPT = {
    "engine/h2shared/gl_func.h",
    "engine/h2shared/rg_null.c",
    "engine/h2shared/web_canvas_gl2.c",
    "engine/h2shared/gl_programcache.h",
}

COMMENT_RE = re.compile(r"//.*?$|/\*.*?\*/", re.MULTILINE | re.DOTALL)


def strip_comments(text: str) -> str:
    return COMMENT_RE.sub(lambda m: "".join("\n" if ch == "\n" else " " for ch in m.group(0)), text)


def extract_fn(text: str, sig: str) -> str:
    m = re.search(rf"^{re.escape(sig)}\s*\n?\{{", text, re.M)
    if not m:
        raise AssertionError(f"missing function {sig}")
    pos = m.end()
    depth = 1
    while depth and pos < len(text):
        ch = text[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
        pos += 1
    return text[m.start():pos]


def inside_ifndef_use_gles(code: str, offset: int) -> bool:
    stack: list[bool] = []
    for m in re.finditer(r"^\s*#\s*(if|ifdef|ifndef|else|elif|endif)\b([^\n]*)", code[:offset], re.M):
        kw, rest = m.group(1), m.group(2).strip()
        if kw in ("if", "ifdef", "ifndef"):
            stack.append(kw == "ifndef" and rest == "USE_GLES")
        elif kw in ("else", "elif") and stack:
            stack[-1] = False
        elif kw == "endif" and stack:
            stack.pop()
    return any(stack)


def check_wiring(files: dict[str, str]) -> list[str]:
    errs: list[str] = []

    def req(cond: bool, msg: str) -> None:
        if not cond:
            errs.append(msg)

    # 1. No raw glDeleteProgram_fp outside exempt files and R_DeleteProgram in gl_shader.c
    for rel, raw in sorted(files.items()):
        if rel in RAW_DELETE_EXEMPT:
            continue
        code = strip_comments(raw)
        if rel == "engine/h2shared/gl_shader.c":
            try:
                rdel = extract_fn(code, "void R_DeleteProgram (GLuint program)")
            except AssertionError:
                errs.append("gl_shader.c: missing R_DeleteProgram")
                continue
            code = code.replace(rdel, "", 1)
        for m in re.finditer(r"\bglDeleteProgram_fp\b", code):
            ln = code.count("\n", 0, m.start()) + 1
            errs.append(f"{rel}:{ln}: raw glDeleteProgram_fp must go through R_DeleteProgram (#77)")

    # 2. R_DeleteProgram unconditional in gl_shader.h / gl_shader.c, removed from gl_compute.*
    sh_h = strip_comments(files["engine/h2shared/gl_shader.h"])
    m_decl = re.search(r"\bvoid\s+R_DeleteProgram\s*\(\s*GLuint\s+program\s*\)\s*;", sh_h)
    req(m_decl is not None, "gl_shader.h must declare `void R_DeleteProgram (GLuint program);`")
    if m_decl:
        req(not inside_ifndef_use_gles(sh_h, m_decl.start()),
            "gl_shader.h: R_DeleteProgram must not sit inside #ifndef USE_GLES")

    sh_c = strip_comments(files["engine/h2shared/gl_shader.c"])
    m_def = re.search(r"^void R_DeleteProgram \(GLuint program\)\s*\{", sh_c, re.M)
    req(m_def is not None, "gl_shader.c must define R_DeleteProgram")
    if m_def:
        req(not inside_ifndef_use_gles(sh_c, m_def.start()),
            "gl_shader.c: R_DeleteProgram must not sit inside #ifndef USE_GLES")
        rdel = extract_fn(sh_c, "void R_DeleteProgram (GLuint program)")
        req(
            re.search(
                r"#\s*ifdef\s+USE_SDL_GPU\s+if\s*\(\s*R_GPU\s*\(\s*\)\s*\)\s*\{\s*"
                r"RG_ProgramDelete\s*\(\s*program\s*\)\s*;\s*return\s*;\s*\}\s*#\s*endif\s*"
                r"glDeleteProgram_fp\s*\(\s*program\s*\)\s*;",
                rdel,
                re.S,
            ) is not None,
            "gl_shader.c: R_DeleteProgram must dispatch to RG_ProgramDelete under R_GPU () and glDeleteProgram_fp otherwise",
        )

    req("R_DeleteProgram" not in strip_comments(files["engine/h2shared/gl_compute.h"]),
        "gl_compute.h must not duplicate R_DeleteProgram")
    req("R_DeleteProgram" not in strip_comments(files["engine/h2shared/gl_compute.c"]),
        "gl_compute.c must not duplicate R_DeleteProgram")

    # 3. RG_Pipeline_ForgetProgram declaration and implementation
    rg_int = strip_comments(files["engine/h2shared/rg_internal.h"])
    req(
        re.search(r"\bvoid\s+RG_Pipeline_ForgetProgram\s*\(\s*GLuint\s+program\s*\)\s*;", rg_int)
        is not None,
        "rg_internal.h must declare RG_Pipeline_ForgetProgram",
    )
    rg_pipe = strip_comments(files["engine/h2shared/rg_pipeline.c"])
    try:
        fp = extract_fn(rg_pipe, "void RG_Pipeline_ForgetProgram (GLuint program)")
    except AssertionError:
        errs.append("rg_pipeline.c: missing RG_Pipeline_ForgetProgram")
        fp = ""
    if fp:
        req("p->key.program == program" in fp, "RG_Pipeline_ForgetProgram must match p->key.program == program")
        req("if (rg_last_pipe == p)" in fp and "rg_last_pipe = NULL;" in fp,
            "RG_Pipeline_ForgetProgram must clear rg_last_pipe when evicted")
        req("SDL_ReleaseGPUGraphicsPipeline (rg_dev, p->pipe);" in fp and "p->pipe && rg_dev" in fp,
            "RG_Pipeline_ForgetProgram must guard SDL_ReleaseGPUGraphicsPipeline with p->pipe && rg_dev")
        req("rg_numpipes--;" in fp, "RG_Pipeline_ForgetProgram must decrement rg_numpipes")

    # 4. RG_Program and RG_ProgramDelete in rg_shader.c
    rg_sh = strip_comments(files["engine/h2shared/rg_shader.c"])
    try:
        prog_fn = extract_fn(rg_sh, "const rgprog_t *RG_Program (GLuint name)")
    except AssertionError:
        errs.append("rg_shader.c: missing RG_Program")
        prog_fn = ""
    if prog_fn:
        req(
            re.search(r"if\s*\(\s*!\s*p->compute\s*&&\s*!\s*p->vs\s*&&\s*!\s*p->fs\s*\)\s*return\s+NULL\s*;", prog_fn)
            is not None,
            "RG_Program must return NULL for a deleted graphics program (!p->compute && !p->vs && !p->fs)",
        )

    try:
        del_fn = extract_fn(rg_sh, "void RG_ProgramDelete (GLuint program)")
    except AssertionError:
        errs.append("rg_shader.c: missing RG_ProgramDelete")
        del_fn = ""
    if del_fn:
        req("RG_NoteUnhandled" not in del_fn,
            "RG_ProgramDelete must not call RG_NoteUnhandled for graphics programs")
        i_flush = del_fn.find("RG_Frame_Flush ();")
        i_forget = del_fn.find("RG_Pipeline_ForgetProgram (program);")
        i_vs = del_fn.find("SDL_ReleaseGPUShader (rg_dev, p->vs);")
        i_fs = del_fn.find("SDL_ReleaseGPUShader (rg_dev, p->fs);")
        req(0 <= i_flush < i_forget < i_vs and i_forget < i_fs,
            "RG_ProgramDelete must flush the frame, evict cached pipelines, then release vs/fs shaders")
        req("if (p->vs && rg_dev)" in del_fn and "if (p->fs && rg_dev)" in del_fn,
            "RG_ProgramDelete must guard SDL_ReleaseGPUShader with rg_dev")
        req("p->vs = NULL;" in del_fn and "p->fs = NULL;" in del_fn,
            "RG_ProgramDelete must clear p->vs and p->fs to NULL")
        req("if (!p->vs && !p->fs)" in del_fn,
            "RG_ProgramDelete must treat double-delete of a graphics program as a no-op")

    return errs


HARNESS_HEAD = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int GLuint;
typedef uint32_t Uint32;
typedef int qboolean;
#define true 1
#define false 0

typedef struct SDL_GPUDevice { int dummy; } SDL_GPUDevice;
typedef struct SDL_GPUShader { int id; } SDL_GPUShader;
typedef struct SDL_GPUGraphicsPipeline { int id; } SDL_GPUGraphicsPipeline;
typedef struct SDL_GPUComputePipeline { int id; } SDL_GPUComputePipeline;

typedef struct {
	GLuint	program;
	Uint32	tag;
} rgpipekey_t;

typedef struct rgpipe_s {
	struct rgpipe_s		*next;
	rgpipekey_t		key;
	SDL_GPUGraphicsPipeline	*pipe;
} rgpipe_t;

typedef struct {
	GLuint			name;
	qboolean		compute;
	SDL_GPUShader		*vs, *fs;
	SDL_GPUComputePipeline	*cs;
} rgprog_t;

#define RG_PIPE_BUCKETS 8
static rgpipe_t		*rg_pipes[RG_PIPE_BUCKETS];
static int		rg_numpipes;
static rgpipe_t		*rg_last_pipe;

static rgprog_t		**rg_progs;
static int		rg_numprogs;

static SDL_GPUDevice	fake_dev = { 1 };
static SDL_GPUDevice	*rg_dev = &fake_dev;

/* Event log to verify exact ordering and counts. */
enum {
	EV_FLUSH = 1,
	EV_REL_PIPE = 2,
	EV_REL_SHADER = 3,
	EV_REL_COMPUTE = 4,
	EV_UNHANDLED = 5
};

typedef struct {
	int	kind;
	int	id;
} event_t;

static event_t	events[64];
static int	nevents;

static void record_ev (int kind, int id)
{
	assert (nevents < 64);
	events[nevents].kind = kind;
	events[nevents].id = id;
	nevents++;
}

static void RG_Frame_Flush (void)
{
	record_ev (EV_FLUSH, 0);
}

static void RG_NoteUnhandled (const char *msg)
{
	(void) msg;
	record_ev (EV_UNHANDLED, 0);
}

static void SDL_ReleaseGPUGraphicsPipeline (SDL_GPUDevice *dev, SDL_GPUGraphicsPipeline *pipe)
{
	assert (dev != NULL);
	assert (pipe != NULL);
	record_ev (EV_REL_PIPE, pipe->id);
}

static void SDL_ReleaseGPUShader (SDL_GPUDevice *dev, SDL_GPUShader *sh)
{
	assert (dev != NULL);
	assert (sh != NULL);
	record_ev (EV_REL_SHADER, sh->id);
}

static void SDL_ReleaseGPUComputePipeline (SDL_GPUDevice *dev, SDL_GPUComputePipeline *cp)
{
	assert (dev != NULL);
	assert (cp != NULL);
	record_ev (EV_REL_COMPUTE, cp->id);
}
'''

HARNESS_MAIN = r'''
static rgpipe_t *add_pipe (int bucket, GLuint prog, Uint32 tag, SDL_GPUGraphicsPipeline *pipe)
{
	rgpipe_t *p = (rgpipe_t *) calloc (1, sizeof(*p));
	assert (p != NULL);
	p->key.program = prog;
	p->key.tag = tag;
	p->pipe = pipe;
	p->next = rg_pipes[bucket];
	rg_pipes[bucket] = p;
	rg_numpipes++;
	return p;
}

static rgprog_t *add_gfx_prog (SDL_GPUShader *vs, SDL_GPUShader *fs)
{
	rgprog_t *p = (rgprog_t *) calloc (1, sizeof(*p));
	assert (p != NULL);
	rg_progs = (rgprog_t **) realloc (rg_progs, (size_t)(rg_numprogs + 1) * sizeof(*rg_progs));
	assert (rg_progs != NULL);
	p->name = (GLuint)(rg_numprogs + 1);
	p->compute = false;
	p->vs = vs;
	p->fs = fs;
	rg_progs[rg_numprogs++] = p;
	return p;
}

static rgprog_t *add_comp_prog (SDL_GPUComputePipeline *cs)
{
	rgprog_t *p = (rgprog_t *) calloc (1, sizeof(*p));
	assert (p != NULL);
	rg_progs = (rgprog_t **) realloc (rg_progs, (size_t)(rg_numprogs + 1) * sizeof(*rg_progs));
	assert (rg_progs != NULL);
	p->name = (GLuint)(rg_numprogs + 1);
	p->compute = true;
	p->cs = cs;
	rg_progs[rg_numprogs++] = p;
	return p;
}

int main (void)
{
	SDL_GPUShader vs1 = { 101 }, fs1 = { 102 };
	SDL_GPUShader vs2 = { 201 }, fs2 = { 202 };
	SDL_GPUShader vs3 = { 301 }, fs3 = { 302 };
	SDL_GPUComputePipeline cs1 = { 401 };
	SDL_GPUGraphicsPipeline gp1 = { 11 }, gp2 = { 12 }, gp3 = { 13 }, gp4 = { 21 }, gp5 = { 22 }, gp6 = { 31 };
	rgprog_t *p1, *p2, *p3, *pc;
	rgpipe_t *e1_tail, *e1_mid, *e1_null, *e2_same, *e2_other, *e3_node;
	int i, flush_idx = -1, last_pipe_idx = -1, first_sh_idx = -1;
	int rel_pipes = 0, rel_shaders = 0, unhandled = 0;

	p1 = add_gfx_prog (&vs1, &fs1);	/* id 1 */
	p2 = add_gfx_prog (&vs2, &fs2);	/* id 2 */
	p3 = add_gfx_prog (&vs3, &fs3);	/* id 3 */
	pc = add_comp_prog (&cs1);	/* id 4 */

	assert (RG_Program (1) == p1);
	assert (RG_Program (2) == p2);
	assert (RG_Program (3) == p3);
	assert (RG_Program (4) == pc);
	assert (RG_Program (0) == NULL);
	assert (RG_Program (5) == NULL);

	/* Bucket 2 chain (head -> tail):
	 *   e1_null (prog 1, pipe NULL) -> e2_same (prog 2, gp4) -> e1_mid (prog 1, gp2) -> e1_tail (prog 1, gp1)
	 * Bucket 5 chain:
	 *   prog 1 (gp3), prog 2 (gp5)
	 * Bucket 7 chain:
	 *   prog 3 (gp6)
	 */
	e1_tail = add_pipe (2, 1, 1, &gp1);
	e1_mid = add_pipe (2, 1, 2, &gp2);
	e2_same = add_pipe (2, 2, 3, &gp4);
	e1_null = add_pipe (2, 1, 4, NULL);
	(void) add_pipe (5, 1, 5, &gp3);
	e2_other = add_pipe (5, 2, 6, &gp5);
	e3_node = add_pipe (7, 3, 7, &gp6);
	(void) e1_tail;
	(void) e1_mid;
	(void) e1_null;
	assert (rg_numpipes == 7);

	/* 1. Delete program 1 while rg_last_pipe points to one of its entries. */
	rg_last_pipe = e1_mid;
	nevents = 0;
	RG_ProgramDelete (1);

	assert (rg_last_pipe == NULL);
	assert (rg_numpipes == 3);
	assert (rg_pipes[2] == e2_same && e2_same->next == NULL);
	assert (rg_pipes[5] == e2_other && e2_other->next == NULL);
	assert (rg_pipes[7] == e3_node && e3_node->next == NULL);
	assert (p1->vs == NULL && p1->fs == NULL);
	assert (RG_Program (1) == NULL);
	assert (RG_Program (2) == p2);
	assert (rg_numprogs == 4);	/* monotonic IDs never reused */

	for (i = 0; i < nevents; i++) {
		if (events[i].kind == EV_FLUSH) {
			assert (flush_idx < 0);
			flush_idx = i;
		} else if (events[i].kind == EV_REL_PIPE) {
			rel_pipes++;
			last_pipe_idx = i;
		} else if (events[i].kind == EV_REL_SHADER) {
			rel_shaders++;
			if (first_sh_idx < 0)
				first_sh_idx = i;
		} else if (events[i].kind == EV_UNHANDLED) {
			unhandled++;
		}
	}
	assert (unhandled == 0);
	assert (flush_idx == 0);
	assert (rel_pipes == 3);	/* gp1, gp2, gp3; NULL pipe skipped */
	assert (rel_shaders == 2);	/* vs1, fs1 */
	assert (flush_idx < last_pipe_idx && last_pipe_idx < first_sh_idx);

	/* 2. Double-delete and invalid IDs are silent no-ops. */
	nevents = 0;
	RG_ProgramDelete (1);
	RG_ProgramDelete (0);
	RG_ProgramDelete (999);
	RG_Pipeline_ForgetProgram (0);
	assert (nevents == 0);
	assert (rg_numpipes == 3);

	/* 3. Deleting program 2 preserves rg_last_pipe pointing at program 3. */
	rg_last_pipe = e3_node;
	nevents = 0;
	RG_ProgramDelete (2);
	assert (rg_last_pipe == e3_node);
	assert (rg_numpipes == 1);
	assert (rg_pipes[2] == NULL && rg_pipes[5] == NULL);
	assert (RG_Program (2) == NULL);
	assert (nevents == 5);		/* 1 flush + 2 pipes (gp4, gp5) + 2 shaders (vs2, fs2) */

	/* 4. rg_dev == NULL guard: cleans up cache & clears pointers without calling SDL_Release*. */
	rg_dev = NULL;
	nevents = 0;
	RG_ProgramDelete (3);
	assert (rg_last_pipe == NULL);
	assert (rg_numpipes == 0);
	assert (p3->vs == NULL && p3->fs == NULL);
	assert (RG_Program (3) == NULL);
	assert (nevents == 1 && events[0].kind == EV_FLUSH);

	/* 5. Compute program deletion still releases cs once and ignores double-delete. */
	rg_dev = &fake_dev;
	nevents = 0;
	RG_ProgramDelete (4);
	assert (pc->cs == NULL);
	assert (nevents == 1 && events[0].kind == EV_REL_COMPUTE && events[0].id == 401);
	nevents = 0;
	RG_ProgramDelete (4);
	assert (nevents == 0);

	for (i = 0; i < rg_numprogs; i++)
		free (rg_progs[i]);
	free (rg_progs);
	printf ("PASS: SDL_GPU graphics program deletion behavioral harness (0 unhandled)\n");
	return 0;
}
'''


def run_c_harness(rg_pipe_text: str, rg_sh_text: str) -> None:
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("cc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: needs a C compiler to run RG_ProgramDelete harness")
    forget_fn = extract_fn(rg_pipe_text, "void RG_Pipeline_ForgetProgram (GLuint program)")
    prog_fn = extract_fn(rg_sh_text, "const rgprog_t *RG_Program (GLuint name)")
    del_fn = extract_fn(rg_sh_text, "void RG_ProgramDelete (GLuint program)")
    with tempfile.TemporaryDirectory() as td:
        src = Path(td) / "rg_progdel_test.c"
        exe = Path(td) / "rg_progdel_test"
        src.write_text(
            HARNESS_HEAD + "\n" + forget_fn + "\n" + prog_fn + "\n" + del_fn + "\n" + HARNESS_MAIN
        )
        subprocess.run(
            [cc, "-std=gnu99", "-DUSE_SDL_GPU", "-Wall", "-Werror", "-Wno-unused-function",
             str(src), "-o", str(exe)],
            check=True,
        )
        out = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
        print(out.stdout.strip())


def collect_engine_files() -> dict[str, str]:
    out: dict[str, str] = {}
    for p in sorted((ROOT / "engine").rglob("*")):
        if p.suffix not in (".c", ".h", ".inc") or "rust" in p.parts:
            continue
        out[p.relative_to(ROOT).as_posix()] = p.read_text(errors="replace")
    return out


def run_mutants(files: dict[str, str]) -> int:
    mutants: list[tuple[str, str, str, str]] = [
        ("engine/h2shared/gl_postprocess.c", "raw glDeleteProgram_fp re-introduced in gl_postprocess.c",
         "R_DeleteProgram(pp_program);",
         "glDeleteProgram_fp(pp_program);"),
        ("engine/h2shared/gl_shader.c", "raw glDeleteProgram_fp re-introduced in gl_shader.c",
         "R_DeleteProgram (progs[i]->program);",
         "glDeleteProgram_fp (progs[i]->program);"),
        ("engine/h2shared/gl_shadow.c", "raw glDeleteProgram_fp re-introduced in gl_shadow.c",
         "R_DeleteProgram (sh_prog);",
         "glDeleteProgram_fp (sh_prog);"),
        ("engine/h2shared/gl_shader.c", "R_DeleteProgram drops SDL_GPU arm",
         "RG_ProgramDelete (program);\n\t\treturn;",
         "(void) program;"),
        ("engine/h2shared/gl_shader.h", "R_DeleteProgram fenced inside #ifndef USE_GLES",
         "void\tR_DeleteProgram (GLuint program);",
         "#ifndef USE_GLES\nvoid\tR_DeleteProgram (GLuint program);\n#endif"),
        ("engine/h2shared/gl_compute.h", "R_DeleteProgram duplicated back in gl_compute.h",
         "void\tR_MemoryBarrier (GLbitfield barriers);",
         "void\tR_MemoryBarrier (GLbitfield barriers);\nvoid\tR_DeleteProgram (GLuint program);"),
        ("engine/h2shared/rg_internal.h", "rg_internal.h drops RG_Pipeline_ForgetProgram declaration",
         "void\tRG_Pipeline_ForgetProgram (GLuint program);",
         "/* omitted */"),
        ("engine/h2shared/rg_pipeline.c", "RG_Pipeline_ForgetProgram drops rg_last_pipe clear",
         "if (rg_last_pipe == p)\n\t\t\t\t\trg_last_pipe = NULL;",
         ""),
        ("engine/h2shared/rg_pipeline.c", "RG_Pipeline_ForgetProgram drops rg_numpipes decrement",
         "rg_numpipes--;",
         ""),
        ("engine/h2shared/rg_pipeline.c", "RG_Pipeline_ForgetProgram drops rg_dev guard",
         "if (p->pipe && rg_dev)",
         "if (p->pipe)"),
        ("engine/h2shared/rg_shader.c", "RG_Program drops deleted graphics program NULL guard",
         "if (!p->compute && !p->vs && !p->fs)\n\t\treturn NULL;",
         ""),
        ("engine/h2shared/rg_shader.c", "RG_ProgramDelete drops RG_Frame_Flush",
         "RG_Frame_Flush ();",
         ""),
        ("engine/h2shared/rg_shader.c", "RG_ProgramDelete flushes after pipeline eviction",
         "RG_Frame_Flush ();\n\t\tRG_Pipeline_ForgetProgram (program);",
         "RG_Pipeline_ForgetProgram (program);\n\t\tRG_Frame_Flush ();"),
        ("engine/h2shared/rg_shader.c", "RG_ProgramDelete drops double-delete no-op guard",
         "if (!p->vs && !p->fs)\n\t\t\treturn;",
         ""),
        ("engine/h2shared/rg_shader.c", "RG_ProgramDelete drops shader NULLing",
         "p->vs = NULL;\n\t\tp->fs = NULL;",
         ""),
        ("engine/h2shared/rg_shader.c", "RG_ProgramDelete re-introduces RG_NoteUnhandled",
         "RG_Frame_Flush ();",
         'RG_NoteUnhandled ("kept"); RG_Frame_Flush ();'),
    ]

    for rel, desc, old, new in mutants:
        if old not in files[rel]:
            raise AssertionError(f"mutant target missing for {desc}")
        mutated = dict(files)
        mutated[rel] = files[rel].replace(old, new, 1)
        errs = check_wiring(mutated)
        if not errs:
            raise AssertionError(f"mutant escaped gate: {desc}")
    return len(mutants)


def main() -> None:
    files = collect_engine_files()
    errs = check_wiring(files)
    if errs:
        for e in errs:
            print(f"FAIL: {e}", file=sys.stderr)
        sys.exit(1)

    run_c_harness(files["engine/h2shared/rg_pipeline.c"], files["engine/h2shared/rg_shader.c"])
    nmut = run_mutants(files)
    print(f"PASS: test_rg_program_delete ({nmut}/{nmut} wiring mutants caught)")


if __name__ == "__main__":
    main()
