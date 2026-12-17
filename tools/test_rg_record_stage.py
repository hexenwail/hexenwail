#!/usr/bin/env python3
"""RGF_RecordStage records exactly the bindings a draw's stage declares (#340).

The per-draw recording is pinned by source in tools/test_rg_sources.py and
exercised end to end by the -gpu sweeps; this runs it.  The real
rgsampler_t / rgubo_t / rgssbo_t / rgimage_t / rgstage_t (rg_internal.h),
rgpush_t / rgdraw_t (rg_frame.c) and RGF_RecordStage are compiled against
fakes for what it calls -- RG_Res_ForDraw, RG_Res_StorageRead (#340 P7c),
RG_Buf_Storage, the uniform-block registry -- each of which answers with
something that names its arguments, so a binding in the wrong slot, from
the wrong unit or stage, or with the wrong count shows.  Checked:

  * samplers: each binding's slot holds its own unit's texture, and the
    count is the highest binding plus one, in the stage's own array;
  * read-only storage textures (the light grid): each slot holds its own
    unit's texture, asked for as a graphics read (graphics = true), the
    count is the stage's, and the vertex stage's land in vrot, the
    fragment stage's in frot;
  * a storage texture with nothing to bind drops the draw (false), as an
    unbindable sampler does;
  * storage buffers: each slot holds the buffer at its block's GL point,
    the stand-in when there is none, and the pending-read counts follow;
  * uniform blocks: one push per registered block, with its stage, slot,
    offset and size; an unregistered one is left out.

Stock python3 and a C compiler; extended.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
INTERNAL = ROOT / "engine/h2shared/rg_internal.h"
FRAME = ROOT / "engine/h2shared/rg_frame.c"

PRELUDE = r'''
#include <stdio.h>
#include <stdint.h>
#include <string.h>
typedef int qboolean;
#define true 1
#define false 0
typedef uint8_t Uint8;
typedef int8_t Sint8;
typedef uint32_t Uint32;
typedef unsigned int GLuint;
#define q_max(a, b) ((a) > (b) ? (a) : (b))
#define RG_UNIT_NONE 0xFF
#define RG_MAX_VBUFS 8
#define RPROG_STAGE_VERTEX 0
#define RPROG_STAGE_FRAGMENT 1
#define RPROG_MAX_STAGES 3
typedef enum { RG_TT_2D, RG_TT_3D, RG_TT_CUBE, RG_TT_2D_ARRAY, RG_TT_CUBE_ARRAY, RG_TT_COUNT } rg_textype_t;
typedef enum { RG_SC_FLOAT, RG_SC_SINT, RG_SC_UINT, RG_SC_COUNT } rg_sampclass_t;
typedef struct SDL_GPUTexture { int id; } SDL_GPUTexture;
typedef struct SDL_GPUSampler { int id; } SDL_GPUSampler;
typedef struct SDL_GPUBuffer { int id; } SDL_GPUBuffer;
typedef struct SDL_GPUGraphicsPipeline SDL_GPUGraphicsPipeline;
typedef struct { SDL_GPUTexture *texture; SDL_GPUSampler *sampler; } SDL_GPUTextureSamplerBinding;
typedef int SDL_GPUIndexElementSize;
typedef struct { float x, y, w, h, min_depth, max_depth; } SDL_GPUViewport;
typedef struct { int x, y, w, h; } SDL_Rect;
'''

FAKES = r'''
typedef struct { GLuint name; int id; qboolean compute; rgstage_t stage[RPROG_MAX_STAGES]; } rgprog_t;

static int notes;
/* the memo's inputs (#340 P6h): every note counted, as rg_device.c does */
static unsigned long rg_unhandled_calls;
static unsigned int rg_bind_gen = 1, rgf_segment = 1, rgf_tgt_serial = 1;
static void RG_NoteUnhandled (const char *what) { (void) what; notes++; rg_unhandled_calls++; }
static int fordraw_calls;

/* textures named by their unit: sampled 100 + unit, storage 500 + unit */
static SDL_GPUTexture tex[1024];
static SDL_GPUSampler smp[256];
static int sr_graphics = -1, sr_fail_unit = -1;
static qboolean RG_Res_ForDraw (unsigned unit, rg_textype_t type, rg_sampclass_t sclass, qboolean shadow,
				SDL_GPUTextureSamplerBinding *out)
{
	(void) type; (void) sclass; (void) shadow;
	fordraw_calls++;
	out->texture = &tex[100 + unit];
	out->sampler = &smp[unit];
	return true;
}
static qboolean RG_Res_StorageRead (unsigned unit, rg_textype_t type, rg_sampclass_t sclass, qboolean graphics,
				    SDL_GPUTexture **out)
{
	(void) type; (void) sclass;
	sr_graphics = graphics;
	if ((int) unit == sr_fail_unit)
		return false;
	*out = &tex[500 + unit];
	return true;
}

/* buffers named by their GL point: 600 + point; point 99 has none */
static SDL_GPUBuffer bufs[1024], standin;
static SDL_GPUBuffer *rgf_ssbo = &standin;
static void *rgf_pending_reads[64];
static int rgf_npending_reads, rgf_pending_ssbo, rgf_pending_standin;
static SDL_GPUBuffer *RG_Buf_Storage (int point, qboolean standin_ok, void **read)
{
	(void) standin_ok;
	if (point == 99)
		return NULL;
	*read = &bufs[600 + point];
	return &bufs[600 + point];
}
static qboolean RGF_StandinExpected (const rgstage_t *st, const rgssbo_t *sb) { (void) st; (void) sb; return false; }

/* the uniform-block registry: "FragParams" is block 1, 48 bytes at 256 */
typedef struct { const char *name; int size; } rgblock_t;
static rgblock_t rgb_blocks[4] = { { "x", 16 }, { "FragParams", 48 } };
static int RG_Frame_BlockIndex (const char *name) { return !strcmp (name, "FragParams") ? 1 : -1; }
static Uint32 RGF_BlockOffset (rgblock_t *b) { return b == &rgb_blocks[1] ? 256 : 0; }
'''

HARNESS = r'''
static int failures;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL line %d: %s\n", __LINE__, what); failures++; } } while (0)

static void sampler (rgstage_t *st, const char *name, int binding, int unit)
{
	rgsampler_t *s = &st->samplers[st->num_samplers++];
	memset (s, 0, sizeof(*s));
	snprintf (s->name, sizeof(s->name), "%s", name);
	s->binding = (Uint8) binding;
	s->unit = (Uint8) unit;
}

static void storage_tex (rgstage_t *st, const char *name, int slot, int unit)
{
	rgsampler_t *s = &st->rotex[st->num_rotex++];
	memset (s, 0, sizeof(*s));
	snprintf (s->name, sizeof(s->name), "%s", name);
	s->binding = (Uint8) slot;
	s->type = RG_TT_3D;
	s->sclass = RG_SC_UINT;
	s->unit = (Uint8) unit;
}

int main (void)
{
	static rgprog_t prog;
	static rgdraw_t d;
	rgstage_t *fs = &prog.stage[RPROG_STAGE_FRAGMENT], *vs = &prog.stage[RPROG_STAGE_VERTEX];

	/* the world's fragment stage, shaped like sworld_frag: samplers on
	 * units 0, 1, 7; the light grid on unit 5 as a storage texture; the
	 * light buffer at point 8; a missing buffer at point 99; FragParams
	 * and an unregistered block */
	sampler (fs, "u_texture0", 0, 0);
	sampler (fs, "u_texture1", 1, 1);
	sampler (fs, "u_dlshadowmap", 2, 7);
	storage_tex (fs, "u_lightgrid", 0, 5);
	fs->num_ssbos = 2;
	fs->ssbos[0].slot = 0; fs->ssbos[0].point = 8;
	fs->ssbos[1].slot = 1; fs->ssbos[1].point = 99;
	fs->num_ubos = 2;
	snprintf (fs->ubos[0].name, 32, "FragParams"); fs->ubos[0].binding = 1; fs->ubos[0].block = -2;
	snprintf (fs->ubos[1].name, 32, "Nope"); fs->ubos[1].binding = 0; fs->ubos[1].block = -2;

	memset (&d, 0, sizeof(d));
	CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT), "the world's fragment stage records");
	CHECK (d.nfs == 3 && d.fs[0].texture == &tex[100] && d.fs[1].texture == &tex[101] &&
	       d.fs[2].texture == &tex[107] && d.fs[2].sampler == &smp[7], "each sampler slot holds its own unit's texture");
	CHECK (d.nvs == 0, "a fragment stage leaves the vertex samplers alone");
	CHECK (d.nfrot == 1 && d.frot[0] == &tex[505], "the light grid's slot holds unit 5's storage texture");
	CHECK (sr_graphics == 1, "asked for as a graphics read");
	CHECK (d.nvrot == 0, "a fragment stage leaves the vertex storage textures alone");
	CHECK (d.nfssbo == 2 && d.fssbo[0] == &bufs[608] && d.fssbo[1] == &standin,
	       "storage slots: the buffer at the block's point, the stand-in where there is none");
	CHECK (rgf_pending_ssbo == 1 && rgf_pending_standin == 1 && rgf_npending_reads == 1,
	       "the pending-read counts follow");
	CHECK (d.npush == 1 && d.push[0].stage == RPROG_STAGE_FRAGMENT && d.push[0].slot == 1 &&
	       d.push[0].ofs == 256 && d.push[0].len == 48, "one push per registered block, with its slot, offset, size");
	CHECK (notes == 1, "the unregistered block is noted, once");

	/* two storage textures out of order: each lands at its own slot */
	fs->num_rotex = 0;
	storage_tex (fs, "u_b", 1, 9);
	storage_tex (fs, "u_a", 0, 3);
	memset (&d, 0, sizeof(d));
	CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT) && d.nfrot == 2 &&
	       d.frot[0] == &tex[503] && d.frot[1] == &tex[509], "storage textures land at their slots, not in order");

	/* a vertex stage's storage texture goes to vrot */
	storage_tex (vs, "u_vgrid", 0, 4);
	sampler (vs, "u_vt", 0, 2);
	memset (&d, 0, sizeof(d));
	CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_VERTEX) && d.nvrot == 1 && d.vrot[0] == &tex[504] &&
	       d.nfrot == 0 && d.nvs == 1 && d.vs[0].texture == &tex[102], "a vertex stage records into vrot and vs");

	/* nothing to bind for a storage texture: the draw is dropped */
	sr_fail_unit = 9;
	memset (&d, 0, sizeof(d));
	CHECK (!RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT), "a storage texture with nothing to bind drops the draw");

	/* The memo (#340 P6h): a stage resolved again with nothing changed
	 * reuses the last resolution; a new generation, segment or target, or a
	 * resolution that noted something, resolves from scratch. */
	{
		int	c;

		sr_fail_unit = -1;
		fs->num_rotex = 0;
		rg_bind_gen++;
		memset (&d, 0, sizeof(d));
		c = fordraw_calls;
		CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT) && fordraw_calls == c + 3,
		       "a new generation resolves every sampler");
		memset (&d, 0, sizeof(d));
		c = fordraw_calls;
		CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT) && fordraw_calls == c, "nothing changed: reused");
		CHECK (d.nfs == 3 && d.fs[0].texture == &tex[100] && d.fs[1].texture == &tex[101] &&
		       d.fs[2].texture == &tex[107] && d.fs[2].sampler == &smp[7], "the reused bindings are the resolved ones");
		memset (&d, 0, sizeof(d));
		c = fordraw_calls;
		CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_VERTEX) && fordraw_calls == c + 1 && d.nvs == 1,
		       "the vertex stage resolves its own");
		memset (&d, 0, sizeof(d));
		c = fordraw_calls;
		CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT) && fordraw_calls == c && d.nfs == 3,
		       "and leaves the fragment stage's memo standing");
		rgf_segment++;
		c = fordraw_calls;
		CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT) && fordraw_calls == c + 3,
		       "a new segment resolves again (each texture is marked read in it)");
		rgf_tgt_serial++;
		c = fordraw_calls;
		CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT) && fordraw_calls == c + 3,
		       "a new target resolves again (a texture it holds binds a placeholder)");
		rg_bind_gen++;
		c = fordraw_calls;
		CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT) && fordraw_calls == c + 3,
		       "a binding change resolves again");
		/* a sampler with no unit is noted per draw: never memoized */
		fs->samplers[1].unit = RG_UNIT_NONE;
		rg_bind_gen++;
		c = fordraw_calls;
		notes = 0;
		CHECK (RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT) && RGF_RecordStage (&d, &prog, RPROG_STAGE_FRAGMENT) &&
		       fordraw_calls == c + 6 && notes >= 2, "a resolution that noted something is not reused, and each draw notes it");
	}

	if (failures)
		return 1;
	puts ("ok");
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
    hdr = INTERNAL.read_text()
    frame = FRAME.read_text()
    try:
        defs = [re.search(r"#define %s\s+\d+" % d, hdr).group(0)
                for d in ("RG_MAX_STAGE_SAMPLERS", "RG_MAX_STAGE_UBOS", "RG_MAX_STAGE_SSBOS", "RG_MAX_STAGE_IMAGES")]
        types = [re.search(r"typedef struct \{[^{}]*\} %s;" % t, hdr).group(0)
                 for t in ("rgsampler_t", "rgubo_t", "rgssbo_t", "rgimage_t", "rgstage_t")]
        types.append(re.search(r"typedef struct \{[^{}]*\} rgpush_t;", frame).group(0))
        types.append(re.search(r"typedef struct \{[^{}]*\} rgdraw_t;", frame).group(0))
        record = function(frame, r"^static qboolean RGF_RecordStage \(", "RGF_RecordStage")
        # the memo it consults (#340 P6h): its type, its two statics, its reader
        memo = "\n".join([
            re.search(r"typedef struct \{[^{}]*\} rgf_smemo_t;", frame).group(0),
            re.search(r"^static rgf_smemo_t\s+rgf_smemo\[RPROG_MAX_STAGES\];", frame, re.M).group(0),
            re.search(r"^static unsigned long\s+rgf_smemo_hits, rgf_smemo_misses;", frame, re.M).group(0),
            function(frame, r"^static qboolean RGF_SamplersFromMemo \(", "RGF_SamplersFromMemo")])
        record = memo + "\n" + record
    except (AttributeError, AssertionError) as e:
        sys.exit("FAIL: cannot lift RGF_RecordStage and its types: %s" % e)
    code = "\n".join([PRELUDE, "\n".join(defs), "\n".join(types), FAKES, record, HARNESS])
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "h.c"
        c.write_text(code)
        exe = Path(td) / "h"
        r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Wno-unused-function", "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: RGF_RecordStage does not build against the harness:\n" + r.stderr[-3000:])
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: RGF_RecordStage records the wrong bindings:\n" + r.stdout[-3000:])
    print("PASS RGF_RecordStage records each stage's samplers, read-only storage textures (graphics reads, "
          "own slots, own stage), storage buffers and uniform pushes exactly, and drops a draw with a storage "
          "texture it cannot bind (#340)")


if __name__ == "__main__":
    main()
