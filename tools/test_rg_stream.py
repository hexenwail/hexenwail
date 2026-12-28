#!/usr/bin/env python3
"""Record immediate geometry and execute rg_frame.c's stream copies in memory.

The SDL stand-in rejects reads from mapped buffers and overwrites of in-flight
storage. Check the uploaded draw ranges, including growth, independent mapping
failures, CPU staging next to other uploads and segment reuse (#1876).
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from test_rg_descriptor_budget import FRAME, block, function


PRELUDE = r'''
#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef uint64_t Uint64;
typedef bool qboolean;
typedef int SDL_GPUPrimitiveType, SDL_GPUBufferUsageFlags, SDL_GPUCopyPass, GLenum;
enum { GL_QUADS, GL_POLYGON, GL_TRIANGLE_FAN, GL_TRIANGLES, GL_TRIANGLE_STRIP,
       GL_LINES, GL_LINE_STRIP, GL_LINE_LOOP, GL_POINTS };
enum { SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP,
       SDL_GPU_PRIMITIVETYPE_LINELIST, SDL_GPU_PRIMITIVETYPE_LINESTRIP,
       SDL_GPU_PRIMITIVETYPE_POINTLIST, SDL_GPU_INDEXELEMENTSIZE_16BIT, RG_VL_IMM };
enum { SDL_GPU_BUFFERUSAGE_VERTEX = 1, SDL_GPU_BUFFERUSAGE_INDEX = 2,
       SDL_GPU_BUFFERUSAGE_INDIRECT = 4, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD = 8 };
#define SDL_zero(x) memset (&(x), 0, sizeof(x))
#define GL_IMM_MAX_VERTS 8192
#define RG_SSBO_STANDIN_BYTES 16
#define RG_MAX_VATTRS 2
#define RGF_RUN_CMD_BYTES 20u
static struct { Uint32 first, count; } rgf_runs[1] = {{7, 12}};
static int rgf_numruns;
static bool rgf_runs_indirect;
static Uint32 rgf_runbuf_size;
static int rg_dev, rgf_cmd, rgf_w, rgf_h;
static Uint32 rgf_segment = 1;
static bool rgf_active = true;
static jmp_buf err;
static void Sys_Error (const char *msg, ...) { longjmp (err, 1); }
#define RGF_Warn(...) ((void)0)

typedef struct { Uint32 usage, size; } SDL_GPUBufferCreateInfo, SDL_GPUTransferBufferCreateInfo;
typedef struct { Uint32 size, mapped, used; Uint8 data[]; } SDL_GPUTransferBuffer;
typedef struct { Uint32 size, usage, copied; Uint8 data[]; } SDL_GPUBuffer;
static SDL_GPUBuffer *rgf_runbuf;
typedef struct { SDL_GPUTransferBuffer *transfer_buffer; Uint32 offset; } SDL_GPUTransferBufferLocation;
typedef struct { SDL_GPUBuffer *buffer; Uint32 offset, size; } SDL_GPUBufferRegion;
static int live_maps, fail_map, uploads;
static SDL_GPUTransferBuffer *SDL_CreateGPUTransferBuffer (int dev, SDL_GPUTransferBufferCreateInfo *ci)
{
    SDL_GPUTransferBuffer *t = calloc (1, sizeof(*t) + ci->size);
    assert (ci->usage == SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD);
    t->size = ci->size;
    return t;
}
static void *SDL_MapGPUTransferBuffer (int dev, SDL_GPUTransferBuffer *t, bool cycle)
{
    assert (!t->mapped && (!t->used || cycle));
    if (fail_map && !--fail_map) return NULL;
    t->mapped = t->used = 1;
    live_maps++;
    memset (t->data, 0xcd, t->size);
    return t->data;
}
static void SDL_UnmapGPUTransferBuffer (int dev, SDL_GPUTransferBuffer *t)
{
    assert (t->mapped);
    t->mapped = 0;
    live_maps--;
}
static void SDL_ReleaseGPUTransferBuffer (int dev, SDL_GPUTransferBuffer *t)
{
    assert (!t->mapped);
    free (t);
}
static SDL_GPUBuffer *SDL_CreateGPUBuffer (int dev, SDL_GPUBufferCreateInfo *ci)
{
    SDL_GPUBuffer *b = calloc (1, sizeof(*b) + ci->size);
    b->usage = ci->usage;
    b->size = ci->size;
    return b;
}
#define RGF_RetireBuffer free
static SDL_GPUCopyPass *SDL_BeginGPUCopyPass (int cmd) { assert (!live_maps); return &rgf_cmd; }
static void RG_Frame_CountCopyPass (void) {}
static void SDL_EndGPUCopyPass (SDL_GPUCopyPass *pass) {}
static void SDL_UploadToGPUBuffer (SDL_GPUCopyPass *pass, SDL_GPUTransferBufferLocation *src,
                                   SDL_GPUBufferRegion *dst, bool cycle)
{
    SDL_GPUTransferBuffer *t = src->transfer_buffer;
    SDL_GPUBuffer *b = dst->buffer;
    assert (!t->mapped && (Uint64)src->offset + dst->size <= t->size);
    assert (!dst->offset && dst->size <= b->size && (!b->copied || cycle));
    assert (!(src->offset % 4) && !(dst->size % 4));
    memcpy (b->data, t->data + src->offset, dst->size);
    b->copied = dst->size;
    uploads++;
}
static Uint32 tex, bufs, tofs, bofs;
static Uint32 RG_Res_PendingBytes (void) { return tex; }
static Uint32 RG_Buf_PendingBytes (void) { return bufs; }
static void RG_Res_StageUploads (Uint8 *p, Uint32 ofs) { tofs = ofs; memset (p, 0xaa, tex); }
static void RG_Buf_StageUploads (Uint8 *p, Uint32 ofs) { bofs = ofs; memset (p, 0xbb, bufs); }
static void RG_Res_IssueUploads (SDL_GPUCopyPass *p, SDL_GPUTransferBuffer *t)
{ assert (t->data[tofs] == 0xaa && t->data[tofs + tex - 1] == 0xaa); }
static void RG_Buf_IssueUploads (SDL_GPUCopyPass *p, SDL_GPUTransferBuffer *t)
{ assert (t->data[bofs] == 0xbb && t->data[bofs + bufs - 1] == 0xbb); }

typedef struct { int program; } rpipestate_t;
typedef struct { int compute; } rgprog_t;
typedef struct { int nconst; float consts[RG_MAX_VATTRS][4]; } rgvinput_t;
typedef struct {
    SDL_GPUBuffer *vb[1];
    Uint32 nvb, vb_ofs[1], indexed, ib_ofs, ib_size, count, first_index;
} rgdraw_t;
static rgdraw_t draws[8];
static int ndraws;
static const rpipestate_t *R_PipelineState (void) { static rpipestate_t p; return &p; }
static const rgprog_t *RG_Program (int id) { static rgprog_t p; return &p; }
static void RG_NoteUnhandled (const char *msg) { abort (); }
static void RG_BeginFrame (int w, int h) { abort (); }
static rgdraw_t *RGF_BeginDraw (const rgprog_t *p, int prim, int layout)
{ SDL_zero (draws[ndraws]); return &draws[ndraws]; }
static void RGF_CommitDraw (rgdraw_t *d, const rpipestate_t *ps) { ndraws++; }
'''

HARNESS = r'''
static const Uint32 verts[] = { 11, 22, 33, 44 };
static const Uint16 fan[] = { 0,1,2, 0,2,3 }, loop[] = { 0,1,2,0 };
static const rgvinput_t input = { 1, {{ 1, 2, 3, 4 }} };

static void reset (void)
{
    RGF_ResetStreams ();
    rgf_segment++;
    ndraws = uploads = rgf_numruns = 0;
    tex = bufs = 0;
    assert (!live_maps);
}

static void mixed (bool cpu, int fail)
{
    Uint32 c;
    const Uint32 batch[] = { 11,22,33, 44,55,66,77,88 };
    const Uint16 ix[] = { 0,1,2, 3,4,5, 3,5,6, 3,6,7 };
    reset ();
    rgf_stream_force_cpu = cpu;
    fail_map = fail;
    tex = 16; bufs = 32; rgf_numruns = 1;
    RG_DrawImm (GL_POLYGON, verts, 4, 4, NULL, 0);
    c = RGF_ConstRecord (&input, 2);
    RG_DrawImm (GL_LINE_LOOP, verts, 3, 4, NULL, 0);
    RG_DrawImm (GL_TRIANGLE_FAN, verts, 3, 4, NULL, 0);
    RG_DrawImm (GL_QUADS, verts, 4, 4, NULL, 0);
    RG_DrawImm (GL_TRIANGLES, batch, 8, 4, ix, 12);
    assert (live_maps == (cpu ? 0 : fail ? 1 : 2));
    assert (RGF_CopyPass () && !live_maps);
    assert (rgf_vbuf->usage == SDL_GPU_BUFFERUSAGE_VERTEX && rgf_vbuf->copied == 128);
    assert (rgf_ibuf->usage == SDL_GPU_BUFFERUSAGE_INDEX && rgf_ibuf->copied == 48);
    assert (draws[4].indexed == RGD_STREAM && draws[4].count == 12);
    assert (!memcmp (rgf_vbuf->data + draws[4].vb_ofs[0], batch, sizeof(batch)));
    assert (!memcmp (rgf_ibuf->data + draws[4].ib_ofs, ix, sizeof(ix)));
    assert (draws[0].indexed == RGD_STATIC && draws[0].count == 6 && draws[0].first_index == RG_QUAD_INDICES);
    assert (draws[1].indexed == RGD_STREAM && draws[1].count == 4 && draws[1].ib_ofs == 0);
    assert (!memcmp (rgf_quadbuf->data + 2 * draws[0].first_index, fan, sizeof(fan)));
    assert (!memcmp (rgf_ibuf->data + draws[1].ib_ofs, loop, sizeof(loop)));
    assert (draws[2].indexed == RGD_STATIC && draws[2].first_index == RG_QUAD_INDICES && draws[2].count == 3);
    assert (c == 16 && !memcmp (rgf_vbuf->data + c + 16, input.consts, 16));
    assert (draws[1].vb_ofs[0] == 48 && draws[2].vb_ofs[0] == 64);
    assert (!memcmp (rgf_vbuf->data + draws[3].vb_ofs[0], verts, sizeof(verts)));
    assert (draws[3].indexed == RGD_STATIC && !draws[3].first_index && !memcmp (rgf_quadbuf->data, fan, sizeof(fan)));
    assert (rgf_runs_indirect && !memcmp (rgf_runbuf->data, (Uint32[]){12,1,7,0,0}, 20));
    assert (!memcmp (rgf_ssbo->data, (Uint8[16]){0}, 16));
    if (!setjmp (err)) { RGF_StreamAlloc (&rgf_indices, 2); abort (); }
}

static void growth (bool fail)
{
    static Uint8 big[8192 * 64];
    int i;
    reset ();
    RG_DrawImm (GL_LINE_LOOP, verts, 4, 4, NULL, 0);
    /* First large draw grows only the index mapping. Fail that map once;
     * the next draw must grow the fallback arena without losing its prefix. */
    fail_map = fail;
    for (i = 1; i <= 3; ++i)
    {
        memset (big, i, sizeof(big));
        RG_DrawImm (GL_LINE_LOOP, big, 8192, 64, NULL, 0);
        assert (live_maps == (fail ? 1 : 2));
    }
    assert (RGF_CopyPass () && uploads == 2);
    assert (!memcmp (rgf_ibuf->data, (Uint16[]){0,1,2,3,0}, 10) && !memcmp (rgf_vbuf->data, verts, 16));
    for (i = 1; i <= 3; ++i)
    {
        const Uint16 *ix = (const Uint16 *)(rgf_ibuf->data + draws[i].ib_ofs);
        assert (ix[draws[i].count - 1] == 0 && ix[draws[i].count - 2] == 8191);
        assert (rgf_vbuf->data[draws[i].vb_ofs[0] + sizeof(big) - 1] == i);
    }
}

static void largest_fan (void)
{
    static Uint32 v[GL_IMM_MAX_VERTS];
    reset ();
    RG_DrawImm (GL_TRIANGLE_FAN, v, GL_IMM_MAX_VERTS, sizeof(*v), NULL, 0);
    assert (RGF_CopyPass () && uploads == 1);
    assert (draws[0].indexed == RGD_STATIC && draws[0].count == RG_FAN_INDICES);
    const Uint16 *ix = (const Uint16 *)rgf_quadbuf->data + draws[0].first_index;
    for (int i = 0; i < RG_FAN_INDICES / 3; ++i)
        assert (!ix[i*3] && ix[i*3+1] == i+1 && ix[i*3+2] == i+2);
}

int main (void)
{
    Uint32 size = 0;
    assert (RGF_EnsureBuffer (&rgf_ssbo, &size, 16, 0));
    mixed (true, 0);
    mixed (false, 0);
    mixed (false, 1);
    mixed (false, 2);
    growth (true);
    growth (false);
    largest_fan ();
    reset ();
    RG_DrawImm (GL_POLYGON, verts, 2, 4, NULL, 0);
    RG_DrawImm (GL_LINE_LOOP, verts, 1, 4, NULL, 0);
    assert (!ndraws && RGF_CopyPass () && !uploads);
    RG_DrawImm (GL_TRIANGLES, verts, 3, 4, NULL, 0);
    assert (live_maps == 1 && RGF_CopyPass () && uploads == 1 && rgf_vbuf->copied == 16);
    reset ();
    if (!setjmp (err)) { RGF_ConstRecord (&input, 1u << 28); abort (); }
    RG_DrawImm (GL_POLYGON, verts, 4, 4, NULL, 0);
    tex = 0xfffffff0u; bufs = 32;
    assert (!RGF_CopyPass () && !live_maps && !uploads);
    reset ();
    RG_DrawImm (GL_LINE_LOOP, verts, 3, 4, NULL, 0);
    reset (); /* abandon a live mapping */
    RG_DrawImm (GL_LINE_LOOP, verts, 3, 4, NULL, 0);
    RGF_FreeStream (&rgf_vertices);
    RGF_FreeStream (&rgf_indices);
    assert (!live_maps);
    for (size_t i = 0; i < sizeof(rgf_uploads) / sizeof(*rgf_uploads); i++)
        if (rgf_uploads[i]) SDL_ReleaseGPUTransferBuffer (rg_dev, rgf_uploads[i]);
    free (rgf_vbuf); free (rgf_ibuf); free (rgf_runbuf); free (rgf_quadbuf); free (rgf_ssbo);
    return 0;
}
'''


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        raise SystemExit("FAIL: no C compiler")
    frame = FRAME.read_text()
    parts = [
        PRELUDE,
        re.search(r"^#define RG_STREAM_ALIGN\s+\d+", frame, re.M).group(),
        block(frame, r"^#define RG_QUAD_INDICES", r"^#define RG_FAN_INDICES.*$", "static indices"),
        block(frame, r"^enum \{\n\tRGD_ARRAYS,", r"^\};", "draw kinds"),
        block(frame, r"^enum \{ RGS_NONE,", r"^static qboolean\s+rgf_stream_force_cpu;", "streams"),
        block(frame, r"^static SDL_GPUBuffer\s+\*rgf_vbuf;", r"^static SDL_GPUTransferBuffer\s+\*rgf_uploads.*;", "buffers"),
        block(frame, r"^static Uint32\s+rgf_const_ofs,", r"^static float\s+rgf_const_vals.*;", "constant slot"),
    ]
    for name in ("RGF_Grow", "RGF_StreamUnmap", "RGF_ResetStreams", "RGF_FreeStream", "RGF_StreamToCpu",
                 "RGF_StreamMap", "RGF_StreamAligned", "RGF_StreamAlloc", "RG_DrawImm", "RGF_ConstRecord",
                 "RGF_EnsureBuffer", "RGF_Transfer", "RGF_CopyPass"):
        parts.append(function(frame, rf"^(?:static )?\w+\s+\*?{name} \(", name))
    with tempfile.TemporaryDirectory() as td:
        source = Path(td) / "stream.c"
        exe = Path(td) / "stream"
        source.write_text("\n".join(parts) + HARNESS)
        subprocess.run([cc, "-std=c99", "-Wall", "-Werror", str(source), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=5)
    print("PASS SDL_GPU stream ranges, topology, cycling, growth, staging, overflow and release")


if __name__ == "__main__":
    main()
