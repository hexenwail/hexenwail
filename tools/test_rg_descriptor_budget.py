#!/usr/bin/env python3
"""A command buffer never overruns SDL's D3D12 descriptor heaps (GitHub #617).

SDL 3.4.12's D3D12 driver gives each command buffer one shader-visible
sampler heap of 2048 descriptors and one view heap of 65536, and
D3D12_INTERNAL_WriteGPUDescriptors copies a draw's descriptors into them with
one check, made before the copy: an index already at the end takes fresh
heaps.  A 3-sampler bind at index 2047 writes two descriptors past the heap.
Storm over Thyrion's courtyard (about 6,000 draws a frame) crashed there in
vkd3d (d3d12_desc_copy reading garbage past the heap).  Even a clean swap is
wrong: SetDescriptorHeaps strands the tables the draw does not rebind.

rg_frame.c keeps a count of what each command buffer binds and splits it
(submit, take a new one, reopen the pass loading what was drawn) before a
draw, dispatch or blit would pass a cap.  This lifts the replay and the
budget (RGF_SamplerSpan, RGF_DrawDescriptors, RGF_Replay, RGF_EnsureCmd,
RGF_DescFits, RGF_DescSplit, RGF_DescRoom; rg_device.c's RG_DescriptorCaps),
compiles them against a fake SDL_GPU that models the D3D12 driver's heaps and
dirty flags as 3.4.12 has them, and checks:

  * the model reproduces #617: with the budget off (gpu_descbudget -1) a
    courtyard-sized frame of mixed sampler counts writes past the sampler
    heap, so this test fails on the code before the fix;
  * with the driver's caps (direct3d12) the same frame never writes past a
    heap and never makes SDL swap heaps, in as few command buffers as the
    caps allow, every draw issued once and in order;
  * after a split every draw still sees its own pipeline, samplers, storage
    textures and buffers, uniforms, viewport, scissor and stencil reference
    in the new command buffer, and the reopened pass loads (never clears)
    what the pass before it drew;
  * adjacent indexed draws share a run only with identical state. A split
    before that run rebinds everything; both indirect and direct fallback
    emit all its commands exactly once, in order;
  * Vulkan has no cap (no split), and gpu_descbudget N > 0 caps every driver
    at N, splitting often;
  * a reservation outside a pass (a dispatch, a blit) splits when it does not
    fit, an empty command buffer takes any reservation, and a pass that
    cannot reopen drops the rest of the segment, counted;
  * RG_Frame_Break, RG_Frame_ComputeBegin and the present's blit reserve
    their descriptors (source check).

Stock python3 and a C compiler; compatibility.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FRAME = ROOT / "engine/h2shared/rg_frame.c"
DEVICE = ROOT / "engine/h2shared/rg_device.c"
COMPUTE = ROOT / "engine/h2shared/rg_compute.c"

PRELUDE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
typedef uint8_t Uint8; typedef uint32_t Uint32; typedef uint64_t Uint64; typedef int qboolean;
#define true 1
#define false 0
#define q_max(a, b) ((a) > (b) ? (a) : (b))
#define q_min(a, b) ((a) < (b) ? (a) : (b))
#define RG_MAX_STAGE_SAMPLERS 16
#define RG_MAX_STAGE_SSBOS 8
#define RG_MAX_STAGE_UBOS 4
#define RG_MAX_VBUFS 4
#define RPROG_STAGE_VERTEX 0
#define RPROG_STAGE_FRAGMENT 1
#define Sys_Error(...) abort()

/* ---- a fake SDL_GPU with SDL 3.4.12's D3D12 descriptor heaps ---- */
#define SAMPLER_HEAP 2048
#define VIEW_HEAP 65536
typedef struct SDL_GPUTexture { int id; } SDL_GPUTexture;
typedef struct SDL_GPUSampler { int id; } SDL_GPUSampler;
typedef struct SDL_GPUBuffer { int id; } SDL_GPUBuffer;
typedef struct SDL_GPUGraphicsPipeline { int nvs, nfs, nvrot, nfrot, nvssbo, nfssbo; } SDL_GPUGraphicsPipeline;
typedef struct { SDL_GPUTexture *texture; SDL_GPUSampler *sampler; } SDL_GPUTextureSamplerBinding;
typedef struct { SDL_GPUBuffer *buffer; Uint32 offset; } SDL_GPUBufferBinding;
typedef struct { float x, y, w, h, min_depth, max_depth; } SDL_GPUViewport;
typedef struct { int x, y, w, h; } SDL_Rect;
typedef enum { SDL_GPU_INDEXELEMENTSIZE_16BIT, SDL_GPU_INDEXELEMENTSIZE_32BIT } SDL_GPUIndexElementSize;
typedef enum { SDL_GPU_LOADOP_LOAD, SDL_GPU_LOADOP_CLEAR, SDL_GPU_LOADOP_DONT_CARE } SDL_GPULoadOp;
typedef struct { SDL_GPUTexture *texture; SDL_GPULoadOp load_op; } SDL_GPUColorTargetInfo;
typedef struct { SDL_GPUTexture *texture; SDL_GPULoadOp load_op, stencil_load_op; } SDL_GPUDepthStencilTargetInfo;
typedef struct SDL_GPUDevice SDL_GPUDevice;

typedef struct SDL_GPUCommandBuffer {
	int		id, submitted, passes;
	Uint32		samp_idx, view_idx;	/* the heaps' currentDescriptorIndex */
	/* what SDL keeps per command buffer: the bound handles and dirty flags */
	SDL_GPUTextureSamplerBinding	smp[2][RG_MAX_STAGE_SAMPLERS];
	SDL_GPUTexture	*rot[2][RG_MAX_STAGE_SAMPLERS];
	SDL_GPUBuffer	*ssbo[2][RG_MAX_STAGE_SSBOS];
	int		dirty_smp[2], dirty_rot[2], dirty_ssbo[2];
	const void	*pushed[2][RG_MAX_STAGE_UBOS];
} SDL_GPUCommandBuffer;
typedef struct SDL_GPURenderPass {
	SDL_GPUCommandBuffer	*cmd;
	SDL_GPUGraphicsPipeline	*pipe;
	int			vp, sc, ref, open;
} SDL_GPURenderPass;

static SDL_GPUCommandBuffer	cmds[4096];
static int			ncmds, fail_acquire, fail_begin, nbegin_clears, straddles, swaps;
static SDL_GPURenderPass	passes[4096];
static int			npasses;
static int			issued[65536], nissued;
static int			failures;
static const char		*driver = "direct3d12";
static struct { int integer; } gpu_descbudget;
static SDL_GPUDevice		*rg_dev;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL line %d: %s\n", __LINE__, what); failures++; } } while (0)

static const char *RG_DriverName (void) { return driver; }
static const char *SDL_GetError (void) { return "fake"; }
static void RGF_Warn (const char *fmt, ...) { (void) fmt; }
/* the device-failure path (test_rg_device_loss.py has it) */
static void RGF_Fail (const char *what) { (void) what; }
static int rgf_fault_frames;
static qboolean SDL_SetError (const char *e) { (void) e; return false; }
static int readbacks_failed;
static void RGF_ReadbacksSubmitted (void *fence, qboolean waited) { (void) waited; if (!fence) readbacks_failed++; }

static SDL_GPUCommandBuffer *SDL_AcquireGPUCommandBuffer (SDL_GPUDevice *dev)
{
	SDL_GPUCommandBuffer *c;
	(void) dev;
	if (fail_acquire)
		return NULL;
	c = &cmds[ncmds++];
	memset (c, 0, sizeof(*c));
	c->id = ncmds;
	return c;
}
static int open_passes (SDL_GPUCommandBuffer *c)
{
	int i, n = 0;
	for (i = 0; i < npasses; i++)
		n += passes[i].open && passes[i].cmd == c;
	return n;
}
static qboolean SDL_SubmitGPUCommandBuffer (SDL_GPUCommandBuffer *c)
{
	CHECK (!c->submitted, "a command buffer is submitted once");
	CHECK (!open_passes (c), "a command buffer is submitted with no pass open");
	c->submitted = 1;
	return true;
}
static SDL_GPURenderPass *SDL_BeginGPURenderPass (SDL_GPUCommandBuffer *c, const SDL_GPUColorTargetInfo *ct,
						  Uint32 n, const SDL_GPUDepthStencilTargetInfo *ds)
{
	SDL_GPURenderPass *p;
	Uint32 i;
	CHECK (!c->submitted, "a pass begins in an open command buffer");
	if (fail_begin)
		return NULL;
	for (i = 0; i < n; i++)
		nbegin_clears += ct[i].load_op == SDL_GPU_LOADOP_CLEAR;
	if (ds)
		nbegin_clears += (ds->load_op == SDL_GPU_LOADOP_CLEAR) + (ds->stencil_load_op == SDL_GPU_LOADOP_CLEAR);
	p = &passes[npasses++];
	memset (p, 0, sizeof(*p));
	p->cmd = c;
	p->open = 1;
	c->passes++;
	return p;
}
static void SDL_EndGPURenderPass (SDL_GPURenderPass *p) { CHECK (p->open, "a pass ends once"); p->open = 0; }
static void SDL_BindGPUGraphicsPipeline (SDL_GPURenderPass *p, SDL_GPUGraphicsPipeline *pipe)
{
	int s;
	p->pipe = pipe;
	for (s = 0; s < 2; s++)
		p->cmd->dirty_smp[s] = p->cmd->dirty_rot[s] = p->cmd->dirty_ssbo[s] = 1;
}
static void SDL_SetGPUViewport (SDL_GPURenderPass *p, const SDL_GPUViewport *v) { (void) v; p->vp = 1; }
static void SDL_SetGPUScissor (SDL_GPURenderPass *p, const SDL_Rect *r) { (void) r; p->sc = 1; }
static void SDL_SetGPUStencilReference (SDL_GPURenderPass *p, Uint8 r) { p->ref = 1 + r; }
static void push (SDL_GPUCommandBuffer *c, int stage, Uint32 slot, const void *data) { c->pushed[stage][slot] = data; }
static void SDL_PushGPUVertexUniformData (SDL_GPUCommandBuffer *c, Uint32 slot, const void *d, Uint32 len)
{ (void) len; push (c, 0, slot, d); }
static void SDL_PushGPUFragmentUniformData (SDL_GPUCommandBuffer *c, Uint32 slot, const void *d, Uint32 len)
{ (void) len; push (c, 1, slot, d); }
/* D3D12_BindVertexSamplers / _BindFragmentSamplers: dirty when a handle changes */
static void bind_samplers (SDL_GPURenderPass *p, int s, Uint32 first, const SDL_GPUTextureSamplerBinding *b, Uint32 n)
{
	Uint32 i;
	for (i = 0; i < n; i++)
	{
		if (p->cmd->smp[s][first + i].texture != b[i].texture || p->cmd->smp[s][first + i].sampler != b[i].sampler)
		{
			p->cmd->smp[s][first + i] = b[i];
			p->cmd->dirty_smp[s] = 1;
		}
	}
}
static void SDL_BindGPUVertexSamplers (SDL_GPURenderPass *p, Uint32 f, const SDL_GPUTextureSamplerBinding *b, Uint32 n)
{ bind_samplers (p, 0, f, b, n); }
static void SDL_BindGPUFragmentSamplers (SDL_GPURenderPass *p, Uint32 f, const SDL_GPUTextureSamplerBinding *b, Uint32 n)
{ bind_samplers (p, 1, f, b, n); }
static void bind_rot (SDL_GPURenderPass *p, int s, Uint32 f, SDL_GPUTexture *const *t, Uint32 n)
{
	Uint32 i;
	for (i = 0; i < n; i++)
		if (p->cmd->rot[s][f + i] != t[i]) { p->cmd->rot[s][f + i] = t[i]; p->cmd->dirty_rot[s] = 1; }
}
static void SDL_BindGPUVertexStorageTextures (SDL_GPURenderPass *p, Uint32 f, SDL_GPUTexture *const *t, Uint32 n)
{ bind_rot (p, 0, f, t, n); }
static void SDL_BindGPUFragmentStorageTextures (SDL_GPURenderPass *p, Uint32 f, SDL_GPUTexture *const *t, Uint32 n)
{ bind_rot (p, 1, f, t, n); }
static void bind_ssbo (SDL_GPURenderPass *p, int s, Uint32 f, SDL_GPUBuffer *const *b, Uint32 n)
{
	Uint32 i;
	for (i = 0; i < n; i++)
		if (p->cmd->ssbo[s][f + i] != b[i]) { p->cmd->ssbo[s][f + i] = b[i]; p->cmd->dirty_ssbo[s] = 1; }
}
static void SDL_BindGPUVertexStorageBuffers (SDL_GPURenderPass *p, Uint32 f, SDL_GPUBuffer *const *b, Uint32 n)
{ bind_ssbo (p, 0, f, b, n); }
static void SDL_BindGPUFragmentStorageBuffers (SDL_GPURenderPass *p, Uint32 f, SDL_GPUBuffer *const *b, Uint32 n)
{ bind_ssbo (p, 1, f, b, n); }
static void SDL_BindGPUVertexBuffers (SDL_GPURenderPass *p, Uint32 f, const SDL_GPUBufferBinding *b, Uint32 n)
{ (void) p; (void) f; (void) b; (void) n; }
static void SDL_BindGPUIndexBuffer (SDL_GPURenderPass *p, const SDL_GPUBufferBinding *b, SDL_GPUIndexElementSize s)
{ (void) p; (void) b; (void) s; }

/* D3D12_INTERNAL_WriteGPUDescriptors: the one check is before the copy */
static void write_desc (Uint32 *idx, Uint32 max, Uint32 n)
{
	if (!n)
		return;
	if (*idx >= max)
	{
		swaps++;	/* SetDescriptorHeaps: every table not rebound is stranded */
		*idx = 0;
	}
	if (*idx + n > max)
		straddles++;	/* written past the heap: #617 */
	*idx += n;
}

/* the draw being issued is named by its count (the harness's draws carry
 * their index there): everything it reads must be what it recorded */
typedef struct rgdraw_s rgdraw_t_fwd;
static void draw_check (SDL_GPURenderPass *p, Uint32 count);
static void bind_resources (SDL_GPURenderPass *p)
{
	SDL_GPUCommandBuffer *c = p->cmd;
	SDL_GPUGraphicsPipeline *g = p->pipe;
	int nsmp[2], nrot[2], nssbo[2], s;

	CHECK (g != NULL, "every draw has a pipeline bound in its pass");
	if (!g)
		return;
	nsmp[0] = g->nvs; nsmp[1] = g->nfs; nrot[0] = g->nvrot; nrot[1] = g->nfrot;
	nssbo[0] = g->nvssbo; nssbo[1] = g->nfssbo;
	for (s = 0; s < 2; s++)
	{
		if (c->dirty_smp[s])
		{
			write_desc (&c->samp_idx, SAMPLER_HEAP, (Uint32) nsmp[s]);
			write_desc (&c->view_idx, VIEW_HEAP, (Uint32) nsmp[s]);
		}
		if (c->dirty_rot[s])
			write_desc (&c->view_idx, VIEW_HEAP, (Uint32) nrot[s]);
		if (c->dirty_ssbo[s])
			write_desc (&c->view_idx, VIEW_HEAP, (Uint32) nssbo[s]);
		c->dirty_smp[s] = c->dirty_rot[s] = c->dirty_ssbo[s] = 0;
	}
}
static int group_test;
static SDL_GPUBuffer indirect;
static void SDL_DrawGPUIndexedPrimitivesIndirect (SDL_GPURenderPass *p, SDL_GPUBuffer *b, Uint32 o, Uint32 n)
{
	bind_resources (p);
	CHECK (group_test && b == &indirect && o == 20 && n == 2, "one indirect draw includes both runs");
	draw_check (p, 1);
}
static void SDL_DrawGPUIndexedPrimitives (SDL_GPURenderPass *p, Uint32 count, Uint32 inst, Uint32 fi, int vo, Uint32 fst)
{
	bind_resources (p);
	if (group_test)
	{
		CHECK (inst == 1 && !vo && !fst, "unchanged instance and vertex ranges");
		CHECK ((nissued == 0 && fi == 0 && count == 3) || (nissued == 1 && fi == 6 && count == 9) ||
		       (nissued == 2 && fi == 24 && count == 12), "ordered direct fallback includes the first run once");
		draw_check (p, !!nissued);
	}
	else
		draw_check (p, count);
}
static void SDL_DrawGPUPrimitives (SDL_GPURenderPass *p, Uint32 count, Uint32 inst, Uint32 fv, Uint32 fst)
{ (void) inst; (void) fv; (void) fst; bind_resources (p); draw_check (p, count); }

/* ---- rg_frame.c's state the lifted code reads ---- */
static SDL_GPUCommandBuffer	*rgf_cmd;
static SDL_GPUBuffer		*rgf_vbuf, *rgf_ibuf, *rgf_quadbuf, *rgf_runbuf;
static qboolean			rgf_runs_indirect;
static unsigned long		rgf_run_calls, rgf_run_draws, rgf_dropped;
static Uint8			rgf_uarena[1 << 16];
'''

HARNESS = r'''

static void draw_check (SDL_GPURenderPass *p, Uint32 count)
{
	const rgdraw_t *d;
	SDL_GPUCommandBuffer *c = p->cmd;
	int k;

	if ((int) count >= rgf_numdraws)
		return;
	d = &rgf_draws[count];
	issued[nissued++] = (int) count;
	CHECK (p->pipe == d->pipe, "a draw runs with its own pipeline");
	CHECK (p->vp && p->sc && p->ref == 1 + d->stencil_ref, "a draw has its viewport, scissor and stencil "
	       "reference set in its pass");
	for (k = 0; k < d->nvs; k++)
		CHECK (!memcmp (&c->smp[0][k], &d->vs[k], sizeof(d->vs[k])), "a draw reads its vertex samplers");
	for (k = 0; k < d->nfs; k++)
		CHECK (!memcmp (&c->smp[1][k], &d->fs[k], sizeof(d->fs[k])), "a draw reads its fragment samplers");
	for (k = 0; k < d->nvssbo; k++)
		CHECK (c->ssbo[0][k] == d->vssbo[k], "a draw reads its vertex storage buffers");
	for (k = 0; k < d->nfrot; k++)
		CHECK (c->rot[1][k] == d->frot[k], "a draw reads its storage textures");
	for (k = 0; k < d->nfssbo; k++)
		CHECK (c->ssbo[1][k] == d->fssbo[k], "a draw reads its storage buffers");
	for (k = 0; k < d->npush; k++)
		CHECK (c->pushed[d->push[k].stage][d->push[k].slot] == rgf_uarena + d->push[k].ofs,
		       "a draw's uniforms are pushed in its own command buffer");
}

#define NPIPES 5
static SDL_GPUGraphicsPipeline	pipes[NPIPES] = {
	/* nvs nfs nvrot nfrot nvssbo nfssbo: the world (lightmap, diffuse,
	 * fullbright, light grid), alias, sky, water, sprite */
	{ 0, 3, 0, 1, 0, 1 }, { 1, 2, 0, 0, 1, 0 }, { 0, 4, 0, 0, 0, 0 }, { 0, 1, 0, 0, 0, 0 }, { 0, 2, 0, 1, 0, 0 }
};
static SDL_GPUTexture	tex[512];
static SDL_GPUSampler	smp[4];
static SDL_GPUBuffer	bufs[8];
static SDL_GPUTexture	grid;

static unsigned int	seed;
static unsigned int rnd (void) { seed = seed * 1103515245u + 12345u; return (seed >> 16) & 0x7fff; }

/* a courtyard-sized segment: n draws over five pipelines, sampler counts 1-4,
 * nearly every draw a texture change */
static void build (int n)
{
	int i, k;

	rgf_draws = calloc ((size_t) n, sizeof(rgdraw_t));
	rgf_numdraws = n;
	seed = 617;
	for (i = 0; i < n; i++)
	{
		rgdraw_t *d = &rgf_draws[i];
		SDL_GPUGraphicsPipeline *g = &pipes[(rnd () % 7) % NPIPES];
		SDL_GPUTextureSamplerBinding *vs = g->nvs ? RGF_Bindings (g->nvs * sizeof(*vs)) : NULL;
		SDL_GPUTextureSamplerBinding *fs = RGF_Bindings (g->nfs * sizeof(*fs));

		d->pipe = g;
		d->nvs = g->nvs;
		d->nfs = g->nfs;
		d->nfrot = (Uint8) g->nfrot;
		d->nvssbo = (Uint8) g->nvssbo;
		d->nfssbo = (Uint8) g->nfssbo;
		for (k = 0; k < d->nvs; k++)
		{
			vs[k].texture = &tex[rnd () % 512];
			vs[k].sampler = &smp[rnd () % 4];
		}
		for (k = 0; k < d->nfs; k++)
		{
			fs[k].texture = &tex[(rnd () % 4) ? rnd () % 512 : 0];
			fs[k].sampler = &smp[rnd () % 4];
		}
		d->vs = vs;
		d->fs = fs;
		if (i && rgf_draws[i - 1].pipe == g && i % 2)
			d->fs = rgf_draws[i - 1].fs;
		if (d->nfrot)
			d->frot = RGF_Bindings (d->nfrot * sizeof(*d->frot));
		if (d->nvssbo)
			d->vssbo = RGF_Bindings (d->nvssbo * sizeof(*d->vssbo));
		if (d->nfssbo)
			d->fssbo = RGF_Bindings (d->nfssbo * sizeof(*d->fssbo));
		for (k = 0; k < d->nfrot; k++)
			d->frot[k] = &grid;
		for (k = 0; k < d->nvssbo; k++)
			d->vssbo[k] = &bufs[rnd () % 8];
		for (k = 0; k < d->nfssbo; k++)
			d->fssbo[k] = &bufs[rnd () % 8];
		d->npush = 2;
		d->push[0].stage = RPROG_STAGE_VERTEX;
		d->push[0].slot = 0;
		d->push[0].ofs = (Uint32) (rnd () % 64) * 16;
		d->push[1].stage = RPROG_STAGE_FRAGMENT;
		d->push[1].slot = 1;
		d->push[1].ofs = (Uint32) (rnd () % 64) * 16;
		d->vp.w = (float) (1 + rnd () % 2);
		d->scissor.w = 1 + (int) (rnd () % 2);
		d->stencil_ref = (Uint8) (rnd () % 2);
		d->indexed = (i % 3) ? RGD_ARRAYS : RGD_STATIC;
		d->count = (Uint32) i;
		d->instances = 1;
	}
}

static void reset (const char *drv, int budget)
{
	driver = drv;
	gpu_descbudget.integer = budget;
	ncmds = npasses = nissued = nbegin_clears = straddles = swaps = 0;
	fail_acquire = fail_begin = readbacks_failed = 0;
	rgf_cmd = NULL;
	rgf_dropped = 0;
	rgf_frame_splits = 0;
}

/* one segment into a fresh pass, as RGF_EndSegment begins it */
static void replay (void)
{
	SDL_GPUColorTargetInfo ct[2];
	SDL_GPUDepthStencilTargetInfo ds;
	SDL_GPURenderPass *pass;

	memset (ct, 0, sizeof(ct));
	ct[0].load_op = ct[1].load_op = SDL_GPU_LOADOP_CLEAR;
	ds.load_op = ds.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
	RGF_EnsureCmd ();
	pass = SDL_BeginGPURenderPass (rgf_cmd, ct, 2, &ds);
	RGF_Replay (&pass, ct, 2, &ds);
	if (pass)
		SDL_EndGPURenderPass (pass);
	if (rgf_cmd)
		SDL_SubmitGPUCommandBuffer (rgf_cmd);
}

static int in_order (void)
{
	int i;
	if (nissued != rgf_numdraws)
		return 0;
	for (i = 0; i < nissued; i++)
		if (issued[i] != i)
			return 0;
	return 1;
}

static void indexed_group (void)
{
	rgdraw_t draws[2] = {{0}}, *a = &draws[1], b;
	SDL_GPUTextureSamplerBinding fs[3] = {{tex, smp}, {tex + 1, smp}, {tex + 2, smp}};
	SDL_GPUTextureSamplerBinding changed = {tex, smp + 1};
	SDL_GPUTexture *storage[] = {&grid}, *other[] = {tex + 3};
	SDL_GPUBuffer *buffers[] = {bufs}, *different[] = {bufs + 1};

	a->pipe = pipes;
	a->indexed = RGD_BUFFER;
	a->ib = bufs + 2;
	a->nvb = a->nfrot = a->nfssbo = a->npush = a->instances = 1;
	a->vb[0] = bufs + 3;
	a->nfs = 3;
	a->fs = fs;
	a->frot = storage;
	a->fssbo = buffers;
	a->push[0].len = 32;
	a->count = 9;
	a->first_index = 6;
	b = *a;
	b.first_index = 24;
	b.count = 12;
	CHECK (RGF_SameIndexedState (a, &b), "different ranges with the same state can join");
#define SEPARATE(field, value) do { b = *a; b.field = value; \
	CHECK (!RGF_SameIndexedState (a, &b), "run must stop on " #field); } while (0)
	SEPARATE (pipe, pipes + 1);
	SEPARATE (instances, 2);
	SEPARATE (ib, bufs + 4);
	SEPARATE (ib_size, SDL_GPU_INDEXELEMENTSIZE_32BIT);
	SEPARATE (vb[0], bufs + 5);
	SEPARATE (vb_ofs[0], 48);
	SEPARATE (vp.min_depth, 0.25f);
	SEPARATE (scissor.x, 4);
	SEPARATE (stencil_ref, 1);
	SEPARATE (push[0].ofs, 64);
	SEPARATE (frot, other);
	SEPARATE (fssbo, different);
	SDL_GPUTextureSamplerBinding rebound[3] = {fs[0], fs[1], changed};
	SEPARATE (fs, rebound);
#undef SEPARATE
	rgf_draws = draws;
	rgf_numdraws = 2;
	draws[0] = *a;
	draws[0].count = 3;
	draws[0].first_index = 0;
	draws[0].fs = rebound;
	rgf_numruns = 1;
	CHECK (RGF_AppendRun (a, 24, 12), "two commands fit");
	group_test = 1;
	rgf_runbuf = &indirect;
	for (int use_indirect = 0; use_indirect <= 1; use_indirect++)
	{
		reset ("vulkan", 3);
		rgf_runs_indirect = use_indirect;
		replay ();
		CHECK (rgf_frame_splits == 1 && nissued == 3 - use_indirect,
		       "exact draw count across the split before the run");
	}
	group_test = rgf_runs_indirect = 0;
	rgf_draws = NULL;
	rgf_numdraws = rgf_numruns = 0;
}

int main (void)
{
	int		n = 6150;

	indexed_group ();
	build (n);

	/* the bug: no budget, D3D12's heaps */
	reset ("direct3d12", -1);
	replay ();
	CHECK (straddles > 0, "the model reproduces #617: with no budget a courtyard frame writes past the "
	       "sampler heap");
	CHECK (ncmds == 1 && rgf_frame_splits == 0, "-1 never splits");
	printf ("no budget: %d write(s) past a heap, %d heap swap(s), 1 command buffer\n", straddles, swaps);

	/* the fix: the driver's caps */
	reset ("direct3d12", 0);
	replay ();
	CHECK (straddles == 0, "with the D3D12 caps nothing is written past a heap");
	CHECK (swaps == 0, "with the D3D12 caps SDL never swaps heaps (no stranded tables)");
	CHECK (rgf_frame_splits > 0 && ncmds == rgf_frame_splits + 1, "the frame is split, one command buffer "
	       "per split more");
	CHECK (in_order (), "every draw is issued once, in order, across the splits");
	CHECK (nbegin_clears == 4, "only the first pass clears; a reopened pass loads what was drawn");
	CHECK (rgf_dropped == 0, "nothing dropped");
	{
		int i, full = 0;
		for (i = 0; i < ncmds - 1; i++)
			full += cmds[i].samp_idx > SAMPLER_HEAP - 2 * RG_MAX_STAGE_SAMPLERS;
		CHECK (full == ncmds - 1, "a split command buffer is filled close to the cap, not split early");
	}
	printf ("direct3d12 caps: %d command buffers, %d splits\n", ncmds, rgf_frame_splits);

	/* gpu_descbudget lowers D3D12's caps, never lifts them past the heaps */
	{
		Uint32 s, v;
		driver = "direct3d12";
		gpu_descbudget.integer = 4096;
		RG_DescriptorCaps (&s, &v);
		CHECK (s == SAMPLER_HEAP && v == 4096, "gpu_descbudget 4096 on D3D12 keeps the 2048 sampler heap's cap");
		gpu_descbudget.integer = 100000;
		RG_DescriptorCaps (&s, &v);
		CHECK (s == SAMPLER_HEAP && v == VIEW_HEAP, "gpu_descbudget past both heaps keeps both caps");
		gpu_descbudget.integer = 64;
		RG_DescriptorCaps (&s, &v);
		CHECK (s == 64 && v == 64, "gpu_descbudget below the heaps lowers both caps");
		driver = "vulkan";
		gpu_descbudget.integer = 4096;
		RG_DescriptorCaps (&s, &v);
		CHECK (s == 4096 && v == 4096, "on Vulkan gpu_descbudget N is the cap");
	}
	reset ("direct3d12", 4096);
	replay ();
	CHECK (straddles == 0 && swaps == 0, "gpu_descbudget 4096 on D3D12 never writes past a heap");

	/* Vulkan: no cap */
	reset ("vulkan", 0);
	replay ();
	CHECK (ncmds == 1 && rgf_frame_splits == 0 && in_order (), "Vulkan has no cap and never splits");

	/* gpu_descbudget N caps every driver: the split path under Vulkan */
	reset ("vulkan", 64);
	replay ();
	CHECK (rgf_frame_splits > 100 && in_order () && straddles == 0 && swaps == 0,
	       "gpu_descbudget 64 splits often, every draw still issued in order with its state");
	CHECK (nbegin_clears == 4, "still only the first pass clears");
	{
		int i, over = 0;
		for (i = 0; i < ncmds; i++)
			over += cmds[i].samp_idx > 64 || cmds[i].view_idx > 64;
		CHECK (!over, "no command buffer binds past gpu_descbudget");
	}

	/* a reservation outside a pass */
	reset ("direct3d12", 0);
	RGF_EnsureCmd ();
	CHECK (RGF_DescRoom (2000, 2000) && ncmds == 1, "an empty command buffer takes a reservation");
	CHECK (RGF_DescRoom (48, 48) && ncmds == 1, "one that fits exactly takes it");
	CHECK (RGF_DescRoom (1, 1) && ncmds == 2 && cmds[0].submitted && rgf_desc_used[0] == 1,
	       "one that does not fit splits first, and is taken from the new command buffer");
	CHECK (RGF_DescRoom (5000, 70000) && ncmds == 3, "one past both caps still goes, alone in a command buffer");
	CHECK (RGF_DescRoom (1, 1) && ncmds == 4, "and the next one is split from it");
	SDL_SubmitGPUCommandBuffer (rgf_cmd);

	/* a pass that cannot reopen: the rest dropped and counted */
	reset ("direct3d12", 0);
	{
		SDL_GPUColorTargetInfo ct[1];
		SDL_GPURenderPass *pass;
		memset (ct, 0, sizeof(ct));
		RGF_EnsureCmd ();
		pass = SDL_BeginGPURenderPass (rgf_cmd, ct, 1, NULL);
		fail_begin = 1;
		RGF_Replay (&pass, ct, 1, NULL);
		CHECK (pass == NULL, "no pass handed back when one could not reopen");
		CHECK (rgf_dropped > 0 && (int) rgf_dropped + nissued == rgf_numdraws, "the draws left are dropped, "
		       "counted, and none issued twice");
		if (rgf_cmd)
			SDL_SubmitGPUCommandBuffer (rgf_cmd);
	}

	/* a submit that fails fails the readbacks it carried */
	reset ("direct3d12", 0);
	RGF_EnsureCmd ();
	fail_acquire = 1;
	CHECK (!RGF_DescSplit () && rgf_cmd == NULL, "a split with no command buffer to take says so");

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


def block(text, start_rx, end_rx, what):
    m = re.search(start_rx, text, flags=re.M)
    e = re.search(end_rx, text[m.end():], flags=re.M) if m else None
    if not m or not e:
        raise AssertionError("cannot find " + what)
    return text[m.start():m.end() + e.end()]


def squash(s):
    return re.sub(r"\s+", "", s)


def source_checks(frame, compute):
    errs = []
    brk = squash(function(frame, r"^SDL_GPUCommandBuffer \*RG_Frame_Break \(", "RG_Frame_Break"))
    if "RGF_DescRoom(1,1)" not in brk:
        errs.append("RG_Frame_Break must keep room for a blit's descriptors (RGF_DescRoom (1, 1))")
    cb = squash(function(frame, r"^SDL_GPUCommandBuffer \*RG_Frame_ComputeBegin \(", "RG_Frame_ComputeBegin"))
    if "RGF_DescRoom(samplers,views)" not in cb:
        errs.append("RG_Frame_ComputeBegin must reserve the dispatch's descriptors (RGF_DescRoom)")
    end = squash(function(frame, r"^void RG_Frame_End \(", "RG_Frame_End"))
    room, acq = end.find("RGF_DescRoom(1,1)"), end.find("SDL_WaitAndAcquireGPUSwapchainTexture")
    if room < 0 or acq < 0 or room > acq:
        errs.append("RG_Frame_End must reserve the present's blit before the swapchain texture is acquired: "
                    "it belongs to the command buffer that acquires it")
    rgc = squash(compute)
    if "(Uint32)(st->num_images+st->num_rwssbos+st->num_samplers+st->num_rotex+st->num_ssbos)" not in rgc:
        errs.append("RG_DispatchCompute must count every view its dispatch binds")
    seg = squash(function(frame, r"^static void RGF_EndSegment \(", "RGF_EndSegment"))
    if "RGF_Replay(&pass," not in seg:
        errs.append("RGF_EndSegment must let RGF_Replay reopen its pass (RGF_Replay (&pass, ...))")
    return errs


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    frame = FRAME.read_text()
    device = DEVICE.read_text()
    try:
        parts = [
            block(frame, r"^typedef struct \{\n\tUint8\tstage;", r"^\} rgpush_t;", "rgpush_t"),
            block(frame, r"^enum \{\n\tRGD_ARRAYS,", r"^\};", "the RGD_ enum"),
            block(frame, r"^typedef struct \{\n\tSDL_GPUGraphicsPipeline\t\t\*pipe;", r"^\} rgdraw_t;", "rgdraw_t"),
            block(frame, r"^#define RGF_BINDING_BYTES", r"^static size_t\s+rgf_page_used;", "binding pages"),
            function(frame, r"^static void \*RGF_Bindings \(", "RGF_Bindings"),
            "#define RGF_RUN_CMD_BYTES 20u\ntypedef struct { Uint32 first, count; } rgrun_t;\n"
            "#define RGF_MAX_RUNS 4\nstatic rgrun_t rgf_runs[RGF_MAX_RUNS];\nstatic rgdraw_t *rgf_draws;\n"
            "static int rgf_numdraws, rgf_numruns, rgf_frame_runs;\n",
            function(frame, r"^static qboolean RGF_AppendRun \(", "RGF_AppendRun"),
            function(frame, r"^static qboolean RGF_SameIndexedState \(", "RGF_SameIndexedState"),
            block(frame, r"^static Uint32\t+rgf_desc_used\[2\]", r"^static unsigned long\t+rgf_splits;",
                  "the descriptor budget's state"),
            block(device, r"^#define RG_D3D12_SAMPLER_HEAP", r"^#define RG_D3D12_VIEW_HEAP.*$", "the D3D12 heap sizes"),
            function(device, r"^void RG_DescriptorCaps \(", "RG_DescriptorCaps"),
            function(frame, r"^static qboolean RGF_EnsureCmd \(", "RGF_EnsureCmd"),
            function(frame, r"^static qboolean RGF_DescFits \(", "RGF_DescFits"),
            function(frame, r"^static qboolean RGF_DescSplit \(", "RGF_DescSplit"),
            function(frame, r"^static qboolean RGF_DescRoom \(", "RGF_DescRoom"),
            function(frame, r"^static int RGF_SamplerSpan \(", "RGF_SamplerSpan"),
            block(frame, r"^#if defined\(__GNUC__\) \|\| defined\(__clang__\)\n#define RGF_PREFETCH",
                  r"^#define RGF_PF_AHEAD.*$", "the replay's prefetch macros"),
            function(frame, r"^static void RGF_PrefetchDraw \(", "RGF_PrefetchDraw"),
            function(frame, r"^static void RGF_PrefetchTextures \(", "RGF_PrefetchTextures"),
            function(frame, r"^static void RGF_DrawDescriptors \(", "RGF_DrawDescriptors"),
            function(frame, r"^static void RGF_Replay \(", "RGF_Replay"),
        ]
        errs = source_checks(frame, COMPUTE.read_text())
    except (AssertionError, ValueError) as e:
        sys.exit("FAIL: cannot lift the descriptor budget: %s" % e)
    for e in errs:
        print("FAIL: " + e)
    if errs:
        sys.exit(1)
    # the D3D12 sizes the lifted code uses must be the ones the fake's heaps have
    for name, want in (("RG_D3D12_SAMPLER_HEAP", 2048), ("RG_D3D12_VIEW_HEAP", 65536)):
        m = re.search(r"#define %s\s+(\d+)" % name, device)
        if not m or int(m.group(1)) != want:
            sys.exit("FAIL: %s must be SDL 3.4.12's and 3.4.20's %d" % (name, want))
    src = PRELUDE + "\n".join(parts) + HARNESS
    with tempfile.TemporaryDirectory() as td:
        c = Path(td) / "h.c"
        c.write_text(src)
        exe = Path(td) / "h"
        r = subprocess.run([cc, "-std=c99", "-Wall", "-Werror", "-Wno-unused-function", "-Wno-unused-variable", "-o", str(exe), str(c)],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: the descriptor budget does not build against the harness:\n" + r.stderr[-4000:])
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode or "ok" not in r.stdout:
            sys.exit("FAIL: the descriptor budget lets a command buffer overrun SDL's D3D12 heaps:\n" +
                     r.stdout[-4000:])
    info = " ".join(line for line in r.stdout.splitlines() if line != "ok")
    print("PASS no command buffer overruns SDL 3.4.12's D3D12 descriptor heaps (#617): %s; every draw issued "
          "in order with its own state after a split, the reopened pass loads, Vulkan never splits, "
          "gpu_descbudget caps every driver, dispatches and blits reserve theirs" % info)


if __name__ == "__main__":
    main()
