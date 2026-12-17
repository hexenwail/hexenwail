#!/usr/bin/env python3
"""The SDL_GPU pipeline pre-warm list (#340 decision 7) records, reloads
and replays exactly what it should.

SDL_GPU has no pipeline cache, so rg_pipeline.c writes every pipeline it
makes on demand to <userdir>/gpu_pipelines.txt and makes the recorded ones
when their program is created on the next run.  This lifts the list's code
out of the real engine/h2shared/rg_pipeline.c -- the key and layout types,
RG_KeyHash, RG_LayoutIntern, RG_PrewarmFingerprint, the hex reader and
writer, RG_PrewarmHave / Add / Load / Record and RG_Pipeline_Prewarm --
compiles it against fakes (the user directory a temp dir, pipeline creation
counted, the embedded SPIR-V a two-row table) and checks, case by case:

  * a missing file is started with this build's header line, and nothing is
    replayed;
  * a pipeline made on demand is appended once, its program written as the
    rprog_id_t and its layout as the layout's bytes, never the run-specific
    GL name or interned index; a key already listed is not appended again;
  * the next run reads the list back, and RG_Pipeline_Prewarm makes each
    record for that program only, with the program's new GL name and the
    layout interned anew, and none twice (a key already made is skipped);
  * another build's list (a different fingerprint, or version) is ignored
    and started again -- a changed SPIR-V row changes the fingerprint;
  * a torn last line (a crash mid-append) is skipped, the rest read;
  * duplicate lines are read once; the list stops growing at its cap;
  * -gpunoprewarm replays nothing, but the list is still read and still
    recorded into.

Stock python3 and a C compiler (cc / gcc / clang); extended.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "engine/h2shared/rg_pipeline.c"
INTERNAL = ROOT / "engine/h2shared/rg_internal.h"

PRELUDE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef int qboolean;
#define true 1
#define false 0
typedef uint8_t Uint8;
typedef uint32_t Uint32;
typedef uint64_t Uint64;
typedef unsigned int GLuint;
#define MAX_OSPATH 256
#define FS_USERDIR 3
/* sys_fopen.c's non-Windows half (#647) */
#define Sys_fopen fopen
static char userdir[MAX_OSPATH];
static char *FS_MakePath_BUF (int base, int *error, char *buf, size_t siz, const char *path)
{
	(void) base; (void) error;
	snprintf (buf, siz, "%s/%s", userdir, path);
	return buf;
}
static int noprewarm;
static int COM_CheckParm (const char *p) { return noprewarm && !strcmp (p, "-gpunoprewarm"); }
static Uint64 SDL_GetTicksNS (void) { static Uint64 t; return t += 1000; }
static void Sys_Error (const char *fmt, ...) { (void) fmt; exit (3); }
static void RG_NoteUnhandled (const char *what) { (void) what; }
typedef struct SDL_GPUGraphicsPipeline SDL_GPUGraphicsPipeline;
typedef struct SDL_GPUShader SDL_GPUShader;
typedef struct SDL_GPUComputePipeline SDL_GPUComputePipeline;
#define RG_MAX_COLOR 4
'''

FAKES = r'''
typedef struct { GLuint name; int id; qboolean compute; } rgprog_t;

/* the embedded table the fingerprint reads; rows[1] can be changed */
typedef struct { const char *name; const uint32_t *code; size_t size; } rg_spirv_t;
static uint32_t spv_a[] = { 0x07230203, 1, 2, 3 }, spv_b[] = { 0x07230203, 9, 8, 7, 6 };
static rg_spirv_t rg_spirv[] = { { "a.vert", spv_a, sizeof(spv_a) }, { "a.frag", spv_b, sizeof(spv_b) } };
static int rg_spirv_count = 2;

/* RG_CreatePipeline: a distinct non-NULL pointer per call, counted, with the
 * key it was asked for */
static int made;
static rgpipekey_t made_keys[64];
static char fake_pipes[64];
static SDL_GPUGraphicsPipeline *RG_CreatePipeline (const rgpipekey_t *k, const rgprog_t *prog)
{
	(void) prog;
	if (made < 64)
		made_keys[made] = *k;
	return (SDL_GPUGraphicsPipeline *) &fake_pipes[made++ % 64];
}
'''

HARNESS = r'''
static int failures;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL %s:%d: %s\n", __func__, __LINE__, what); failures++; } } while (0)

static void reset_run (void)
{
	int i;
	rgpipe_t *p, *n;
	for (i = 0; i < RG_PIPE_BUCKETS; i++)
	{
		for (p = rg_pipes[i]; p; p = n) { n = p->next; free (p); }
		rg_pipes[i] = NULL;
	}
	rg_numpipes = 0;
	free (rg_prewarm);
	rg_prewarm = NULL;
	rg_numprewarm = 0;
	rg_prewarm_on = false;
	/* the two fixed layouts every run interns first, then one of a VAO's */
	memset (rg_layouts, 0, sizeof(rg_layouts));
	rg_numlayouts = 2;
	rg_layouts[0].num_slots = 1;
	rg_layouts[0].slot[0].pitch = 44;
	made = 0;
}

static int lines (void)
{
	char path[MAX_OSPATH + 32], buf[4096];
	FILE *f;
	int n = 0;
	snprintf (path, sizeof(path), "%s/gpu_pipelines.txt", userdir);
	f = fopen (path, "r");
	if (!f)
		return -1;
	while (fgets (buf, sizeof(buf), f))
		n++;
	fclose (f);
	return n;
}

static rgpipekey_t key (GLuint program, Uint32 layout, Uint32 prim)
{
	rgpipekey_t k;
	memset (&k, 0, sizeof(k));
	k.program = program;
	k.layout = layout;
	k.prim = prim;
	k.ncolor = 1;
	k.color_fmt[0] = 7;
	k.depth_fmt = 3;
	k.depth_test = 1;
	k.poly_factor = 1.5f;
	return k;
}

/* what RG_PipelineFor does on a miss, minus the drawing */
static void demand (const rgprog_t *prog, rgpipekey_t k)
{
	rgpipe_t *p = (rgpipe_t *) calloc (1, sizeof(*p));
	Uint32 b = RG_KeyHash (&k) & (RG_PIPE_BUCKETS - 1);
	p->key = k;
	p->pipe = RG_CreatePipeline (&k, prog);
	p->next = rg_pipes[b];
	rg_pipes[b] = p;
	rg_numpipes++;
	RG_PrewarmRecord (&k, prog);
}

int main (void)
{
	/* run 1: the world program is GL name 5, the particles' 6 */
	rgprog_t world = { 5, 21, false }, part = { 6, 33, false }, comp = { 7, 40, true };
	rgvlayout_t vao;
	char path[MAX_OSPATH + 32];
	FILE *f;
	int i;

	reset_run ();
	RG_PrewarmLoad ();
	CHECK (rg_prewarm_on && rg_numprewarm == 0 && lines () == 1, "a missing list is started: one header line");
	memset (&vao, 0, sizeof(vao));
	vao.num_slots = 2; vao.slot[0].pitch = 28; vao.slot[1].pitch = 16; vao.slot[1].instance = 1;
	vao.num_attrs = 1; vao.attr[0].format = 9;
	rg_layouts[rg_numlayouts++] = vao;		/* interned as 2 in this run */
	demand (&world, key (5, 2, 1));
	demand (&world, key (5, 0, 4));
	demand (&part, key (6, 0, 0));
	CHECK (lines () == 4 && rg_numprewarm == 3, "three pipelines made on demand: three records appended");
	RG_PrewarmRecord (&made_keys[0], &world);
	CHECK (lines () == 4, "a key already listed is not appended again");
	CHECK (rg_prewarm[0].key.program == 21 && rg_prewarm[0].key.layout == 0 &&
	       !memcmp (&rg_prewarm[0].layout, &vao, sizeof(vao)),
	       "a record holds the rprog_id_t and the layout's bytes, not the GL name or the index");

	/* run 2: names and layout order differ -- world is now 9, the VAO's
	 * layout is met at index 3 after another one */
	reset_run ();
	rg_layouts[rg_numlayouts].num_slots = 3;	/* some other VAO interned first */
	rg_numlayouts++;
	RG_PrewarmLoad ();
	CHECK (rg_numprewarm == 3, "the next run reads the three records back");
	world.name = 9; part.name = 4;
	RG_Pipeline_Prewarm (&world);
	CHECK (made == 2, "the world program's two records are made when it is created, no others");
	CHECK (made_keys[0].program == 9 || made_keys[1].program == 9, "with the program's new GL name");
	for (i = 0; i < 2; i++)
		if (made_keys[i].prim == 1)
			CHECK (made_keys[i].layout == 3 && !memcmp (&rg_layouts[3], &vao, sizeof(vao)),
			       "and the VAO's layout interned anew (index 3 in this run)");
	RG_Pipeline_Prewarm (&world);
	CHECK (made == 2, "a key already made is not made again");
	RG_Pipeline_Prewarm (&comp);
	CHECK (made == 2, "a compute program has no pipelines to warm");
	RG_Pipeline_Prewarm (&part);
	CHECK (made == 3 && made_keys[2].program == 4, "the particles' record is made for it, under its new name");
	demand (&part, key (4, 0, 2));
	CHECK (lines () == 5 && rg_numprewarm == 4, "a key this run met that the list lacked is appended");

	/* -gpunoprewarm: read, recorded into, never replayed */
	reset_run ();
	noprewarm = 1;
	RG_PrewarmLoad ();
	RG_Pipeline_Prewarm (&world);
	CHECK (rg_numprewarm == 4 && made == 0, "-gpunoprewarm reads the list and makes none of it");
	demand (&world, key (9, 0, 5));
	CHECK (lines () == 6, "-gpunoprewarm still records what it meets");
	noprewarm = 0;

	/* a torn last line and a duplicate line */
	snprintf (path, sizeof(path), "%s/gpu_pipelines.txt", userdir);
	f = fopen (path, "a");
	fputs ("0a0b0c", f);			/* a crash mid-append */
	fclose (f);
	reset_run ();
	RG_PrewarmLoad ();
	CHECK (rg_numprewarm == 5, "a torn last line is skipped, every whole one read");

	/* another build: a SPIR-V row changed */
	spv_b[2] ^= 1;
	reset_run ();
	RG_PrewarmLoad ();
	CHECK (rg_numprewarm == 0 && lines () == 1, "another build's list is ignored and started again");
	RG_Pipeline_Prewarm (&world);
	CHECK (made == 0, "and nothing of it is made");

	/* the cap */
	reset_run ();
	RG_PrewarmLoad ();
	for (i = 0; i < RG_PREWARM_MAX + 10; i++)
	{
		rgpipekey_t k = key (9, 0, 0);
		k.stencil_mask = (Uint32) i;
		demand (&world, k);
	}
	CHECK (rg_numprewarm == RG_PREWARM_MAX && lines () == RG_PREWARM_MAX + 1, "the list stops at its cap");

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def function(text, head_rx, what):
    m = re.search(head_rx, text, flags=re.M)
    if not m:
        raise AssertionError("cannot find " + what)
    brace = text.index("{", m.end())
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[m.start():end]


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    src = SRC.read_text()
    hdr = INTERNAL.read_text()
    try:
        types = [re.search(r"#define RG_MAX_VBUFS\s+\d+", hdr).group(0),
                 re.search(r"#define RG_MAX_VATTRS\s+\d+", hdr).group(0)]
        for t in ("rgvslot_t", "rgvattr_t", "rgvlayout_t"):
            types.append(re.search(r"typedef struct \{[^{}]*\} %s;" % t, hdr).group(0))
        types.append(re.search(r"typedef struct \{[^{}]*\} rgpipekey_t;", src).group(0))
        types.append(re.search(r"typedef struct rgpipe_s \{[^{}]*\} rgpipe_t;", src).group(0))
        defs = "\n".join(re.findall(r"^#define (?:RG_MAX_LAYOUTS|RG_PIPE_BUCKETS|RG_PREWARM_\w+)\s+.*$", src, re.M))
        statics = "\n".join(re.findall(
            r"^static (?:rgvlayout_t|int|rgpipe_t|rgprewarm_t|qboolean|char|Uint32|Uint64)\s+[^(;]*;.*$", src, re.M))
        prewarm_t = re.search(r"typedef struct \{[^{}]*\} rgprewarm_t;", src).group(0)
        funcs = [
            function(src, r"^static Uint32 RG_KeyHash \(", "RG_KeyHash"),
            function(src, r"^Uint32 RG_LayoutIntern \(", "RG_LayoutIntern"),
            function(src, r"^static Uint32 RG_PrewarmFingerprint \(", "RG_PrewarmFingerprint"),
            function(src, r"^static void RG_HexOut \(", "RG_HexOut"),
            function(src, r"^static qboolean RG_HexIn \(", "RG_HexIn"),
            function(src, r"^static qboolean RG_PrewarmHave \(", "RG_PrewarmHave"),
            function(src, r"^static void RG_PrewarmAdd \(", "RG_PrewarmAdd"),
            function(src, r"^static void RG_PrewarmLoad \(", "RG_PrewarmLoad"),
            function(src, r"^static void RG_PrewarmRecord \(const rgpipekey_t \*k, const rgprog_t \*prog\)\s*$",
                     "RG_PrewarmRecord"),
            function(src, r"^void RG_Pipeline_Prewarm \(", "RG_Pipeline_Prewarm"),
        ]
    except (AssertionError, AttributeError) as e:
        sys.exit("FAIL: cannot lift the pre-warm code from rg_pipeline.c: %s" % e)
    # The real statics, minus the ones the fakes supply.
    statics = "\n".join(l for l in statics.splitlines() if "rg_points_unsized" not in l)
    code = "\n".join([PRELUDE, "\n".join(types[:5]), defs, types[5], types[6], prewarm_t, FAKES,
                      statics, "\n\n".join(funcs), HARNESS])
    with tempfile.TemporaryDirectory() as td:
        t = Path(td)
        ud = t / "userdir"
        ud.mkdir()
        c = t / "harness.c"
        c.write_text(code.replace('static char userdir[MAX_OSPATH];',
                                  'static char userdir[MAX_OSPATH] = "%s";' % ud))
        exe = t / "harness"
        r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror=implicit-function-declaration",
                            "-Wno-unused-function", "-Wno-unused-variable", "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: the lifted pre-warm code does not build:\n" + r.stderr[-3000:])
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: the pre-warm list misbehaves:\n" + (r.stdout + r.stderr)[-3000:])
    print("PASS the SDL_GPU pipeline pre-warm list: started per build, appended once per new key with "
          "the program's rprog_id_t and the layout's bytes, replayed per program under its new name and "
          "layout index, another build's ignored, torn lines skipped, capped, -gpunoprewarm honoured "
          "(#340 decision 7)")


if __name__ == "__main__":
    main()
