#!/usr/bin/env python3
"""rg_target.c keeps GL's framebuffer rules, and an upload into the bound
target lands after its pending clear (GitHub #548, #340 P4a-2).

tools/test_rg_sources.py pins the lines the -gpu post-process sweep rests
on.  This drives the seams the sweep does not reach.  It compiles the real
engine/h2shared/rg_target.c against a fake SDL_GPU and a fake frame
recorder and resource table, then calls the RG_* entry points gl_fbo.c
calls and checks, case by case:

  * glDrawBuffers (GL_NONE) is the draw side's: a framebuffer with no
    colour drawn still has its colour to read, so a blit from it is made,
    and drawing into it still has no colour target;
  * nothing about an unsupported attachment is sticky.  A mip level or a
    cube face attached, a renderbuffer never generated, MRT draw buffers:
    each makes the framebuffer incomplete, and what replaces it at that
    point (another attachment, a detach, a later glDrawBuffers) or deleting
    the texture makes it complete again, as GL's does.  A second colour
    attachment deleted is detached too.  An attachment point GL does not
    have is GL_INVALID_ENUM and changes nothing;
  * every attach, detach and glDrawBuffers on the bound draw framebuffer,
    a bad one included, and every delete of a texture it holds, re-resolves
    the frame's target (RG_Frame_BindTarget), so the frame never keeps
    drawing into a target GL says is incomplete, or drops draws into one
    GL says is complete;
  * a blit ends the segment (RG_Frame_Break) before it writes anything, and
    nothing after it marks the scene written.  This one is a pin, not a bug
    proof: on the scene the segment's end is the frame's first pass, which
    clears every aspect, so the RG_Frame_SceneWritten call that used to
    follow a blit into framebuffer 0 only set a flag already set, and was
    removed as dead.  The first-pass condition is pinned in
    test_rg_sources.py (RGF_EndSegment), and RG_Clear resolving a dirty
    target before it records a clear there too;
  * a layer of a layered texture is a depth attachment (#340 P6b, the
    shadow maps' cube-map array): complete with no colour, the target
    carries the layer, and a level past 0, a colour layer, a layer the
    texture lacks, or a layered texture attached as 2D (or a 2D one as a
    layer) is incomplete until replaced; a depth copy reads and writes the
    attached layers;
  * MSAA (#340 P6d), as PP_CreateFBO builds it: multisampled colour and
    depth renderbuffers are complete together and the target carries the
    count; a sample count that differs between attachments is
    GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE; the colour blit out of it into a
    1x texture of its size is a resolve render pass (LOAD, RESOLVE_AND_STORE
    into the texture, nothing cycled) after the segment's end, counted per
    frame; a partial or resized resolve, a colour blit into a multisampled
    framebuffer and a depth blit with a multisampled side are declined
    before the segment ends.

And, lifted from rg_resource.c and rg_frame.c, compiled against stubs:

  * RGT_FlushIfRead ends the segment for an upload into the bound target
    when the segment holds a clear for it and no draws: the copy pass runs
    ahead of the render pass whose load op is that clear, so without the
    flush the clear wipes the upload GL put after it;
  * RG_Frame_SegmentWritesTarget says so for draws, a clear, or both, and
    not for neither.

Stock python3 and a C compiler (cc / gcc / clang); extended.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "engine/h2shared/rg_target.c"
HALF_FLOAT = ROOT / "engine/h2shared/rg_half_float.h"
INTERNAL = ROOT / "engine/h2shared/rg_internal.h"
RESOURCE = ROOT / "engine/h2shared/rg_resource.c"
FRAME = ROOT / "engine/h2shared/rg_frame.c"

QUAKEDEF = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef int qboolean;
#define true 1
#define false 0
typedef uint8_t Uint8;
typedef uint32_t Uint32;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned int GLenum;
typedef unsigned int GLbitfield;
#define q_min(a, b) ((a) < (b) ? (a) : (b))
#define q_max(a, b) ((a) > (b) ? (a) : (b))
#define GL_NONE 0
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X 0x8515
#define GL_TEXTURE_CUBE_MAP_NEGATIVE_Z 0x851A
#define GL_TEXTURE_CUBE_MAP_ARRAY 0x9009
#define GL_DEPTH_COMPONENT16 0x81A5
#define GL_DEPTH_COMPONENT 0x1902
#define GL_UNSIGNED_SHORT 0x1403
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_RGBA16F 0x881A
#define GL_RGBA32F 0x8814
#define GL_UNSIGNED_BYTE 0x1401
#define GL_FLOAT 0x1406
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_DEPTH_BUFFER_BIT 0x0100
#define GL_STENCIL_BUFFER_BIT 0x0400
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_RENDERBUFFER 0x8D41
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_COLOR_ATTACHMENT1 0x8CE1
#define GL_COLOR_ATTACHMENT15 0x8CEF
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
void Sys_Error (const char *fmt, ...);
void Con_Printf (const char *fmt, ...);
'''

RG_INTERNAL = r'''
#include "quakedef.h"
#define SDL_zero(x) memset (&(x), 0, sizeof(x))
typedef struct SDL_GPUTexture { int id; } SDL_GPUTexture;
typedef struct SDL_GPUCommandBuffer SDL_GPUCommandBuffer;
typedef struct SDL_GPUCopyPass SDL_GPUCopyPass;
typedef enum { SDL_GPU_TEXTUREFORMAT_INVALID, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
	       SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT, SDL_GPU_TEXTUREFORMAT_D24_UNORM,
	       SDL_GPU_TEXTUREFORMAT_D16_UNORM, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
	       SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT } SDL_GPUTextureFormat;
typedef Uint32 SDL_GPUTextureUsageFlags;
#define SDL_GPU_TEXTUREUSAGE_SAMPLER 1u
#define SDL_GPU_TEXTUREUSAGE_COLOR_TARGET 2u
#define SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET 4u
typedef enum { SDL_FLIP_NONE, SDL_FLIP_HORIZONTAL, SDL_FLIP_VERTICAL } SDL_FlipMode;
typedef enum { SDL_GPU_LOADOP_LOAD, SDL_GPU_LOADOP_CLEAR } SDL_GPULoadOp;
typedef enum { SDL_GPU_FILTER_NEAREST, SDL_GPU_FILTER_LINEAR } SDL_GPUFilter;
typedef struct { SDL_GPUTexture *texture; Uint32 mip_level, layer_or_depth_plane, x, y, w, h; } SDL_GPUBlitRegion;
typedef struct { SDL_GPUBlitRegion source, destination; SDL_GPULoadOp load_op; SDL_FlipMode flip_mode;
		 SDL_GPUFilter filter; } SDL_GPUBlitInfo;
typedef struct { SDL_GPUTexture *texture; Uint32 mip_level, layer, x, y, z; } SDL_GPUTextureLocation;
typedef struct SDL_GPURenderPass SDL_GPURenderPass;
typedef struct SDL_GPUDepthStencilTargetInfo SDL_GPUDepthStencilTargetInfo;
typedef enum { SDL_GPU_STOREOP_STORE, SDL_GPU_STOREOP_DONT_CARE, SDL_GPU_STOREOP_RESOLVE,
	       SDL_GPU_STOREOP_RESOLVE_AND_STORE } SDL_GPUStoreOp;
typedef struct { float r, g, b, a; } SDL_FColor;
typedef struct { SDL_GPUTexture *texture; Uint32 mip_level, layer_or_depth_plane; SDL_FColor clear_color;
		 SDL_GPULoadOp load_op; SDL_GPUStoreOp store_op; SDL_GPUTexture *resolve_texture;
		 Uint32 resolve_mip_level, resolve_layer; qboolean cycle, cycle_resolve_texture; } SDL_GPUColorTargetInfo;
SDL_GPURenderPass *SDL_BeginGPURenderPass (SDL_GPUCommandBuffer *cmd, const SDL_GPUColorTargetInfo *ct,
					   Uint32 n, const SDL_GPUDepthStencilTargetInfo *ds);
void SDL_EndGPURenderPass (SDL_GPURenderPass *pass);
void SDL_BlitGPUTexture (SDL_GPUCommandBuffer *cmd, const SDL_GPUBlitInfo *info);
SDL_GPUCopyPass *SDL_BeginGPUCopyPass (SDL_GPUCommandBuffer *cmd);
void SDL_CopyGPUTextureToTexture (SDL_GPUCopyPass *p, const SDL_GPUTextureLocation *s,
				  const SDL_GPUTextureLocation *d, Uint32 w, Uint32 h, Uint32 depth, qboolean cycle);
void SDL_EndGPUCopyPass (SDL_GPUCopyPass *p);
void RG_NoteUnhandled (const char *what);
/* rg_resource.c */
void RG_GenTextures (GLsizei n, GLuint *textures);
void RG_DeleteTextures (GLsizei n, const GLuint *textures);
void RG_TexImage (GLenum target, GLuint tex, GLint level, GLint internalformat,
		  GLsizei width, GLsizei height, GLsizei depth, GLenum format,
		  GLenum type, const void *pixels);
qboolean RG_Res_RenderTarget (GLuint name, SDL_GPUTextureUsageFlags usage, int layer, SDL_GPUTexture **tex,
			      SDL_GPUTextureFormat *fmt, SDL_GPUTextureUsageFlags *have, int *w, int *h,
			      int *samples);
void RG_Res_TargetOnly (GLuint name, int samples);
/* the real header's target type */
%(rgtarget)s
void RG_Target_TextureDeleted (GLuint tex);
qboolean RG_Target_Resolve (GLuint fbo, rgtarget_t *out);
/* rg_frame.c */
void RG_Frame_BindTarget (GLuint fbo);
void RG_Frame_SceneTarget (rgtarget_t *out);
SDL_GPUCommandBuffer *RG_Frame_Break (void);
void RG_Frame_CountResolve (void);
/* rg_target.c's entry points, from rg_device.h */
void RG_GenFramebuffers (GLsizei n, GLuint *fbos);
void RG_DeleteFramebuffers (GLsizei n, const GLuint *fbos);
void RG_BindFramebuffer (GLenum target, GLuint fbo);
void RG_FramebufferTexture2D (GLenum target, GLenum attachment, GLenum textarget,
			      GLuint texture, GLint level);
void RG_FramebufferRenderbuffer (GLenum target, GLenum attachment, GLenum rbtarget,
				 GLuint renderbuffer);
GLenum RG_CheckFramebufferStatus (GLenum target);
void RG_DrawBuffers (GLsizei n, const GLenum *bufs);
void RG_FramebufferTextureLayer (GLenum target, GLenum attachment, GLuint texture,
				 GLint level, GLint layer);
void RG_GenRenderbuffers (GLsizei n, GLuint *rbs);
void RG_DeleteRenderbuffers (GLsizei n, const GLuint *rbs);
void RG_BindRenderbuffer (GLenum target, GLuint rb);
void RG_RenderbufferStorage (GLenum target, GLenum internalformat, GLsizei width, GLsizei height);
void RG_RenderbufferStorageMultisample (GLenum target, GLsizei samples, GLenum internalformat,
					GLsizei width, GLsizei height);
qboolean RG_BlitFramebuffer (GLint sx0, GLint sy0, GLint sx1, GLint sy1,
			     GLint dx0, GLint dy0, GLint dx1, GLint dy1,
			     GLbitfield mask, GLenum filter);
void RG_Target_Init (void);
void RG_Target_Shutdown (void);
qboolean RG_ReadPixels (GLint x, GLint y, GLsizei width, GLsizei height,
			GLenum format, GLenum type, void *pixels);
/* rg_frame.c's synchronous download (#340 P7a) */
typedef struct { SDL_GPUTexture *texture; Uint32 mip_level, layer, x, y, z, w, h, d; } SDL_GPUTextureRegion;
typedef struct SDL_GPUBufferRegion SDL_GPUBufferRegion;
qboolean RG_Frame_Readback (const SDL_GPUTextureRegion *tex, const SDL_GPUBufferRegion *buf,
			    void *dst, Uint32 bytes);
'''

# The fakes alone, which tools/test_soft_depth_gpu.py builds on too.
FAKES = r'''
#include <stdarg.h>
#include <stddef.h>
#include "rg_internal.h"

static int failures, unhandled, binds, breaks;
static char events[256];
static int nevents;
static void Event (char c) { if (nevents < (int) sizeof(events) - 1) events[nevents++] = c; }

void Sys_Error (const char *fmt, ...) { va_list a; va_start (a, fmt); vprintf (fmt, a); va_end (a); exit (2); }
void Con_Printf (const char *fmt, ...) { (void) fmt; }
void RG_NoteUnhandled (const char *what) { (void) what; unhandled++; }

/* rg_frame.c's current target, as the last RG_Frame_BindTarget resolved it */
static SDL_GPUTexture scene_color = { 1001 }, scene_depth = { 1002 };
static GLuint frame_fbo;
static rgtarget_t frame_tgt;
static qboolean frame_ok = true;

/* rg_resource.c: a texture is defined, a colour or depth target, sampled
 * unless it is a renderbuffer's; `layers` 0 for a 2D one, else a cube-map
 * array's layer-faces. */
typedef struct { int alive, defined; SDL_GPUTexture tex; SDL_GPUTextureFormat fmt;
		 SDL_GPUTextureUsageFlags usage; int w, h, layers, samples; } ftex_t;
static ftex_t tex[256];
static int ntex;
void RG_GenTextures (GLsizei n, GLuint *t)
{
	GLsizei i;
	for (i = 0; i < n; i++)
	{
		t[i] = (GLuint) ++ntex;
		memset (&tex[t[i]], 0, sizeof(ftex_t));
		tex[t[i]].alive = 1;
		tex[t[i]].tex.id = (int) t[i];
	}
}
void RG_DeleteTextures (GLsizei n, const GLuint *t)
{
	GLsizei i;
	for (i = 0; i < n; i++)
	{
		/* In the real one's order: RG_Frame_ReleaseTarget marks the
		 * frame's target dirty if it holds the texture, then every
		 * framebuffer drops the name; a dirty target is resolved
		 * again before the next draw or pass, after both. */
		qboolean dirty = frame_ok && frame_tgt.depth == &tex[t[i]].tex;
		int k;
		for (k = 0; k < frame_tgt.ncolor; k++)
			dirty = dirty || (frame_ok && frame_tgt.color[k] == &tex[t[i]].tex);
		RG_Target_TextureDeleted (t[i]);
		tex[t[i]].alive = 0;
		if (dirty)
			RG_Frame_BindTarget (frame_fbo);
	}
}
void RG_TexImage (GLenum target, GLuint t, GLint level, GLint ifmt, GLsizei w, GLsizei h,
		  GLsizei d, GLenum format, GLenum type, const void *pixels)
{
	(void) level; (void) format; (void) type; (void) pixels;
	tex[t].defined = 1;
	tex[t].samples = 1;
	tex[t].w = w;
	tex[t].h = h;
	tex[t].layers = (target == GL_TEXTURE_CUBE_MAP_ARRAY) ? d : 0;
	if (ifmt == GL_DEPTH_COMPONENT16)
	{
		tex[t].fmt = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
		tex[t].usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
	}
	else if (ifmt == GL_DEPTH24_STENCIL8 || ifmt == GL_DEPTH_COMPONENT24)
	{
		/* GL_DEPTH24_STENCIL8 is the scene's own format, as RGT_Format
		 * maps it; GL_DEPTH_COMPONENT24 is not. */
		tex[t].fmt = (ifmt == GL_DEPTH24_STENCIL8) ? SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT
							   : SDL_GPU_TEXTUREFORMAT_D24_UNORM;
		tex[t].usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
	}
	else if (ifmt == GL_RGBA16F)
	{
		tex[t].fmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		tex[t].usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
	}
	else if (ifmt == GL_RGBA32F)
	{
		tex[t].fmt = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
		tex[t].usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
	}
	else
	{
		tex[t].fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		tex[t].usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
	}
}
qboolean RG_Res_RenderTarget (GLuint name, SDL_GPUTextureUsageFlags usage, int layer, SDL_GPUTexture **t,
			      SDL_GPUTextureFormat *fmt, SDL_GPUTextureUsageFlags *have, int *w, int *h,
			      int *samples)
{
	if (!name || name > (GLuint) ntex || !tex[name].alive || !tex[name].defined || !(tex[name].usage & usage))
		return false;
	/* the real one's rule: -1 a 2D texture, else a layer it has */
	if (layer < 0 ? tex[name].layers != 0 : (tex[name].layers == 0 || layer >= tex[name].layers))
		return false;
	*t = &tex[name].tex;
	*fmt = tex[name].fmt;
	*have = tex[name].usage;
	*w = tex[name].w;
	*h = tex[name].h;
	*samples = tex[name].samples;
	return true;
}
/* the real one rounds up to a count the device has; here every count is */
static int last_targetonly_samples;
void RG_Res_TargetOnly (GLuint name, int samples)
{
	tex[name].usage &= ~SDL_GPU_TEXTUREUSAGE_SAMPLER;
	tex[name].samples = samples > 1 ? samples : 1;
	last_targetonly_samples = samples;
}

/* rg_frame.c: the frame's target is what the bound draw framebuffer
 * resolved to at the last RG_Frame_BindTarget. */
static SDL_GPUCommandBuffer *const cmdbuf = (SDL_GPUCommandBuffer *) 16;
void RG_Frame_SceneTarget (rgtarget_t *out)
{
	memset (out, 0, sizeof(*out));
	out->color[0] = &scene_color;
	out->ncolor = 1;
	out->depth = &scene_depth;
	out->cfmt[0] = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
	out->dfmt = SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
	out->cusage[0] = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
	out->dusage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
	out->w = 64;
	out->h = 32;
	out->samples = 1;
}
void RG_Frame_BindTarget (GLuint fbo)
{
	binds++;
	frame_fbo = fbo;
	memset (&frame_tgt, 0, sizeof(frame_tgt));
	frame_ok = RG_Target_Resolve (fbo, &frame_tgt);
}
SDL_GPUCommandBuffer *RG_Frame_Break (void) { breaks++; Event ('B'); return cmdbuf; }
static int nresolves_counted;
void RG_Frame_CountResolve (void) { nresolves_counted++; }

/* SDL_GPU */
static SDL_GPUBlitInfo last_blit;
static int nblits, ncopies;
static SDL_GPUTexture *last_copy_src, *last_copy_dst;
static Uint32 last_copy_src_layer, last_copy_dst_layer;
void SDL_BlitGPUTexture (SDL_GPUCommandBuffer *cmd, const SDL_GPUBlitInfo *info)
{
	(void) cmd;
	last_blit = *info;
	nblits++;
	Event ('C');
}
SDL_GPUCopyPass *SDL_BeginGPUCopyPass (SDL_GPUCommandBuffer *cmd) { (void) cmd; return (SDL_GPUCopyPass *) 32; }
void SDL_CopyGPUTextureToTexture (SDL_GPUCopyPass *p, const SDL_GPUTextureLocation *s,
				  const SDL_GPUTextureLocation *d, Uint32 w, Uint32 h, Uint32 depth, qboolean cycle)
{
	(void) p; (void) w; (void) h; (void) depth; (void) cycle;
	last_copy_src = s->texture;
	last_copy_dst = d->texture;
	last_copy_src_layer = s->layer;
	last_copy_dst_layer = d->layer;
	ncopies++;
	Event ('D');
}
void SDL_EndGPUCopyPass (SDL_GPUCopyPass *p) { (void) p; }

/* RG_Frame_Readback: the region asked for, and texels that say where they
 * came from (the texture's id, then x and y of each texel) so a read of the
 * wrong texture, the wrong corner, or a row order the backend reversed
 * shows in the bytes. */
static uint16_t f16_small (Uint32 v)
{
	Uint32 k = 0, t = v;

	if (v == 0)
		return 0;
	while (t > 1)
	{
		t >>= 1;
		k++;
	}
	return (uint16_t)(((15u + k) << 10) | ((v << (10u - k)) & 0x03FFu));
}

static SDL_GPUTextureRegion last_read;
static Uint32 last_read_bytes;
static int nreads;
static qboolean read_ok = true;
qboolean RG_Frame_Readback (const SDL_GPUTextureRegion *t, const SDL_GPUBufferRegion *b, void *dst, Uint32 bytes)
{
	Uint32 x, y, npix, bpp;
	Uint8 *p = (Uint8 *) dst;

	(void) b;
	nreads++;
	last_read = *t;
	last_read_bytes = bytes;
	if (!read_ok)
		return false;
	npix = t->w * t->h;
	bpp = npix ? bytes / npix : 0;
	if (bpp == 16)
	{
		float *fp = (float *) dst;
		for (y = 0; y < t->h; y++)
			for (x = 0; x < t->w; x++, fp += 4)
			{
				fp[0] = (float) t->texture->id;
				fp[1] = (float) (t->x + x);
				fp[2] = (float) (t->y + y);
				fp[3] = -1.5f;
			}
	}
	else if (bpp == 8)
	{
		uint16_t *hp = (uint16_t *) dst;
		for (y = 0; y < t->h; y++)
			for (x = 0; x < t->w; x++, hp += 4)
			{
				hp[0] = f16_small ((Uint32) t->texture->id);
				hp[1] = f16_small (t->x + x);
				hp[2] = f16_small (t->y + y);
				hp[3] = 0xBE00u;	/* -1.5f */
			}
	}
	else
	{
		for (y = 0; y < t->h; y++)
			for (x = 0; x < t->w; x++, p += 4)
			{
				p[0] = (Uint8) t->texture->id;
				p[1] = (Uint8) (t->x + x);
				p[2] = (Uint8) (t->y + y);
				p[3] = 255;
			}
	}
	return true;
}
static SDL_GPUColorTargetInfo last_pass_ct;
static Uint32 last_pass_n;
static int npasses, nopen;
SDL_GPURenderPass *SDL_BeginGPURenderPass (SDL_GPUCommandBuffer *cmd, const SDL_GPUColorTargetInfo *ct,
					   Uint32 n, const SDL_GPUDepthStencilTargetInfo *ds)
{
	(void) cmd; (void) ds;
	last_pass_n = n;
	if (n)
		last_pass_ct = ct[0];
	npasses++;
	nopen++;
	Event ('R');
	return (SDL_GPURenderPass *) 48;
}
void SDL_EndGPURenderPass (SDL_GPURenderPass *pass) { (void) pass; nopen--; }
'''

HARNESS = FAKES + r'''
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL %s:%d: %s\n", __func__, __LINE__, what); failures++; } } while (0)

static GLuint ColorTex (int w, int h)
{
	GLuint t;
	RG_GenTextures (1, &t);
	RG_TexImage (GL_TEXTURE_2D, t, 0, GL_RGBA8, w, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	return t;
}

static GLuint DepthTex (int w, int h)
{
	GLuint t;
	RG_GenTextures (1, &t);
	RG_TexImage (GL_TEXTURE_2D, t, 0, GL_DEPTH24_STENCIL8, w, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	return t;
}

static GLenum Status (void) { return RG_CheckFramebufferStatus (GL_FRAMEBUFFER); }

static GLuint CubeArray (int res, int maps)
{
	GLuint t;
	RG_GenTextures (1, &t);
	RG_TexImage (GL_TEXTURE_CUBE_MAP_ARRAY, t, 0, GL_DEPTH_COMPONENT16, res, res, maps * 6,
		     GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, NULL);
	return t;
}

/* #548 2: glDrawBuffers is the draw side's alone. */
static void read_side_drawbuffers (void)
{
	GLuint fbo[2], a = ColorTex (64, 32), b = ColorTex (64, 32);
	const GLenum none = GL_NONE;

	RG_GenFramebuffers (2, fbo);
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo[0]);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a, 0);
	RG_DrawBuffers (1, &none);
	CHECK (frame_ok && frame_fbo == fbo[0] && !frame_tgt.color[0] && frame_tgt.w == 64,
	       "drawn into, a GL_NONE framebuffer is complete with no colour target");
	CHECK (RG_CheckFramebufferStatus (GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
	       "a GL_NONE framebuffer is complete to read");
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo[1]);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, b, 0);
	RG_BindFramebuffer (GL_READ_FRAMEBUFFER, fbo[0]);
	nblits = 0;
	CHECK (RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 64, 32, GL_COLOR_BUFFER_BIT, GL_NEAREST),
	       "a colour blit from a framebuffer whose draw buffer is GL_NONE is made");
	CHECK (nblits == 1 && last_blit.source.texture == &tex[a].tex && last_blit.destination.texture == &tex[b].tex,
	       "it reads the read framebuffer's colour attachment");
	/* The other way round: drawing into it has no colour to blit to. */
	RG_BindFramebuffer (GL_READ_FRAMEBUFFER, fbo[1]);
	RG_BindFramebuffer (GL_DRAW_FRAMEBUFFER, fbo[0]);
	nblits = 0;
	CHECK (!RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 64, 32, GL_COLOR_BUFFER_BIT, GL_NEAREST) && nblits == 0,
	       "a colour blit into a GL_NONE framebuffer has nothing to write (declined)");
	RG_BindFramebuffer (GL_FRAMEBUFFER, 0);
	RG_DeleteFramebuffers (2, fbo);
}

/* #548 3: a bad attachment is replaced like any other. */
static void bad_attachment_replaced (void)
{
	GLuint fbo, c = ColorTex (64, 32), d = DepthTex (64, 32), rb = 0;
	const GLenum one = GL_COLOR_ATTACHMENT0, rev[2] = { GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT0 };
	int b0, u0;

	RG_GenFramebuffers (1, &fbo);
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 0);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, d, 0);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.color[0] == &tex[c].tex,
	       "colour + depth-stencil is complete and is the frame's target");

	/* A mip level: incomplete, and the frame knows at once. */
	b0 = binds;
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 1);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE, "a mip level attached is incomplete");
	CHECK (binds > b0 && !frame_ok, "a bad attachment to the bound framebuffer re-resolves the frame's target");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 0);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.color[0] == &tex[c].tex,
	       "level 0 attached in its place: complete again");

	/* A cube face, then a detach. */
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X, c, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "a cube face attached is incomplete");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && !frame_tgt.color[0] && frame_tgt.depth == &tex[d].tex,
	       "detached: complete, depth only");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 0);

	/* A bad depth point does not stay when the colour point is reattached. */
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, d, 2);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE, "a bad depth point is not cleared by another point's attach");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, d, 0);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE, "the depth point replaced: complete again");

	/* A renderbuffer never generated, then a real one. */
	RG_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 77);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "a renderbuffer never generated is incomplete");
	RG_GenRenderbuffers (1, &rb);
	RG_BindRenderbuffer (GL_RENDERBUFFER, rb);
	RG_RenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 64, 32);
	RG_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.depth != NULL,
	       "a real renderbuffer in its place: complete again");

	/* Draw buffers out of order, then one. */
	RG_DrawBuffers (2, rev);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok,
	       "draw buffers other than ATT0 .. n-1 in order are incomplete");
	RG_DrawBuffers (1, &one);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.color[0] == &tex[c].tex,
	       "a later glDrawBuffers (GL_COLOR_ATTACHMENT0) replaces it: complete again");

	/* GL_INVALID_ENUM changes nothing. */
	u0 = unhandled;
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, 0x1234, GL_TEXTURE_2D, c, 0);
	CHECK (unhandled > u0, "an attachment point GL does not have is noted");
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok, "and changes nothing");

	RG_BindFramebuffer (GL_FRAMEBUFFER, 0);
	RG_DeleteFramebuffers (1, &fbo);
	RG_DeleteRenderbuffers (1, &rb);
}

/* #548 3: a delete detaches whatever held the name, badly or as a second colour. */
static void delete_detaches (void)
{
	GLuint fbo, c = ColorTex (64, 32), m = ColorTex (64, 32), x = ColorTex (64, 32);
	const GLenum none = GL_NONE;
	int b0;

	RG_GenFramebuffers (1, &fbo);
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 0);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, x, 3);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "a second colour attachment's mip level is incomplete");
	RG_DeleteTextures (1, &x);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok, "deleting the second colour detaches it");

	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m, 3);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE, "a mip level attached is incomplete");
	RG_DeleteTextures (1, &m);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE,
	       "deleting the badly attached texture leaves nothing attached (missing, not complete)");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 0);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok, "and a good one attached after is complete");

	/* With no colour drawn the frame's target holds no colour texture, so
	 * only the detach can tell it the framebuffer is now empty. */
	RG_DrawBuffers (1, &none);
	CHECK (frame_ok && !frame_tgt.color[0], "GL_NONE: complete, no colour target");
	b0 = binds;
	RG_DeleteTextures (1, &c);
	CHECK (binds > b0 && !frame_ok, "deleting the bound framebuffer's only attachment re-resolves the frame's target");
	RG_BindFramebuffer (GL_FRAMEBUFFER, 0);
	RG_DeleteFramebuffers (1, &fbo);
}

/* #548 1 (not a bug; a pin): a blit into the scene comes after the
 * segment's end, which is the scene's first (clearing) pass, and nothing
 * after it marks the scene written. */
static void blit_after_break (void)
{
	GLuint fbo, c = ColorTex (64, 32);

	RG_GenFramebuffers (1, &fbo);
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c, 0);
	RG_BindFramebuffer (GL_DRAW_FRAMEBUFFER, 0);
	nevents = 0;
	memset (events, 0, sizeof(events));
	CHECK (RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 32, 16, GL_COLOR_BUFFER_BIT, GL_LINEAR),
	       "a colour blit into part of the scene is made");
	CHECK (!strcmp (events, "BC"), "the segment ends, then the blit writes");
	RG_BindFramebuffer (GL_FRAMEBUFFER, 0);
	RG_DeleteFramebuffers (1, &fbo);
}

/* #340 P6b: the shadow maps' layer-faces, as gl_shadow.c attaches them. */
static void layered_depth (void)
{
	GLuint fbo[2], a = CubeArray (32, 2), b = CubeArray (32, 2), d2 = DepthTex (32, 32);
	GLuint c = ColorTex (32, 32);
	const GLenum none = GL_NONE;
	int u0;

	RG_GenFramebuffers (2, fbo);
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo[0]);
	RG_DrawBuffers (1, &none);
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a, 0, 7);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok, "a layer-face of a depth cube array is complete");
	CHECK (!frame_tgt.color[0] && frame_tgt.depth == &tex[a].tex && frame_tgt.dlayer == 7 && frame_tgt.dlayered
	       && frame_tgt.w == 32 && frame_tgt.h == 32,
	       "the target is depth-only, on that layer, the texture's size");
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a, 0, 11);
	CHECK (frame_ok && frame_tgt.dlayer == 11, "another layer re-resolves the bound target to it");

	/* Each refusal is incomplete until something good replaces it. */
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a, 1, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "a level past 0 is incomplete");
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a, 0, 12);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "a layer the texture lacks (2 x 6) is incomplete");
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a, 0, 0);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.dlayer == 0 && frame_tgt.dlayered,
	       "layer 0 in its place: complete, and still layered");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, a, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE, "a cube array attached as a 2D texture is incomplete");
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, d2, 0, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE, "a 2D texture attached as a layer is incomplete");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, d2, 0);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && !frame_tgt.dlayered && frame_tgt.dlayer == 0,
	       "a 2D depth texture whole: complete, not layered");
	u0 = unhandled;
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, a, 0, 3);
	CHECK (unhandled > u0 && Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok,
	       "a colour layer is noted and incomplete");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a, 0, 5);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.dlayer == 5,
	       "the colour point detached: complete again");

	/* A detach, and a delete, forget the layer. */
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, 0, 0, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE, "detached: nothing attached");
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, b, 0, 9);
	RG_DeleteTextures (1, &b);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "deleting the layered texture detaches it");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, d2, 0);
	CHECK (frame_ok && !frame_tgt.dlayered && frame_tgt.dlayer == 0,
	       "a 2D texture attached after a deleted layered one carries no layer");

	/* A depth copy between two layer-faces of different arrays copies those. */
	b = CubeArray (32, 2);
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a, 0, 4);
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo[1]);
	RG_DrawBuffers (1, &none);
	RG_FramebufferTextureLayer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, b, 0, 10);
	RG_BindFramebuffer (GL_READ_FRAMEBUFFER, fbo[0]);
	ncopies = 0;
	CHECK (RG_BlitFramebuffer (0, 0, 32, 32, 0, 0, 32, 32, GL_DEPTH_BUFFER_BIT, GL_NEAREST) && ncopies == 1 &&
	       last_copy_src == &tex[a].tex && last_copy_dst == &tex[b].tex &&
	       last_copy_src_layer == 4 && last_copy_dst_layer == 10,
	       "a depth copy reads layer 4 and writes layer 10");
	RG_BindFramebuffer (GL_FRAMEBUFFER, 0);
	RG_DeleteFramebuffers (2, fbo);
	(void) c;
}

/* #340 P6c: OIT's framebuffers, as gl_postprocess.c builds them. */
static void mrt (void)
{
	GLuint fbo, a = ColorTex (64, 32), r = ColorTex (64, 32), d = DepthTex (64, 32), big = ColorTex (32, 32);
	GLuint x[4];
	const GLenum one = GL_COLOR_ATTACHMENT0, none = GL_NONE;
	const GLenum two[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
	const GLenum four[4] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT0 + 2,
				 GL_COLOR_ATTACHMENT0 + 3 };
	const GLenum gap[2] = { GL_COLOR_ATTACHMENT0, GL_NONE };
	int i;

	RG_GenFramebuffers (1, &fbo);
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a, 0);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, r, 0);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, d, 0);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.ncolor == 1 &&
	       frame_tgt.color[0] == &tex[a].tex && !frame_tgt.color[1],
	       "two attached, ATT0 drawn (GL's default): one colour target, the second left out");
	RG_DrawBuffers (2, two);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.ncolor == 2 &&
	       frame_tgt.color[0] == &tex[a].tex && frame_tgt.color[1] == &tex[r].tex &&
	       frame_tgt.depth == &tex[d].tex,
	       "ATT0 and ATT1 drawn: two colour targets in order, and the depth (WBOIT)");
	RG_DrawBuffers (1, &one);
	CHECK (frame_ok && frame_tgt.ncolor == 1 && frame_tgt.color[0] == &tex[a].tex && !frame_tgt.color[1] &&
	       !frame_tgt.cfmt[1] && !frame_tgt.cusage[1],
	       "back to ATT0 alone (MBOIT's composite): revealage attached and left out, its slot zeroed");
	RG_DrawBuffers (1, &none);
	CHECK (frame_ok && frame_tgt.ncolor == 0 && !frame_tgt.color[0] && frame_tgt.depth == &tex[d].tex,
	       "GL_NONE: depth only");
	RG_DrawBuffers (2, gap);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "GL_NONE inside a list is unsupported");

	/* ATT1 drawn but its texture deleted: GL discards what is written there. */
	RG_DrawBuffers (2, two);
	RG_DeleteTextures (1, &r);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.ncolor == 1,
	       "a trailing drawn attachment with nothing attached is left out");
	/* ...but ATT0 empty with ATT1 attached is a gap no pass has. */
	r = ColorTex (64, 32);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, r, 0);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "ATT0 empty, ATT1 drawn and attached: unsupported");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a, 0);
	CHECK (frame_ok && frame_tgt.ncolor == 2, "ATT0 back: complete with two");

	/* Every attachment's size counts, drawn or not. */
	RG_DrawBuffers (1, &one);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, big, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "an undrawn attachment of another size is unsupported");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, r, 0);

	/* Colour alone: an undrawn attachment's size counts with no depth to
	 * catch it either. */
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, big, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok,
	       "no depth, an undrawn colour attachment of another size: unsupported");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, r, 0);
	CHECK (frame_ok && frame_tgt.ncolor == 1 && !frame_tgt.depth, "colour alone, one drawn: complete");

	/* Four targets (RG_MAX_COLOR is at least that), and one past them. */
	for (i = 0; i < 4; i++)
		x[i] = ColorTex (64, 32);
	for (i = 0; i < RG_MAX_COLOR && i < 4; i++)
		RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, x[i], 0);
	RG_DrawBuffers (4, four);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.ncolor == 4 &&
	       frame_tgt.color[3] == &tex[x[3]].tex, "four colour targets (RG_MAX_COLOR)");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + RG_MAX_COLOR, GL_TEXTURE_2D, r, 0);
	CHECK (Status () != GL_FRAMEBUFFER_COMPLETE && !frame_ok, "a colour attachment past RG_MAX_COLOR is unsupported");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + RG_MAX_COLOR, GL_TEXTURE_2D, 0, 0);
	CHECK (frame_ok, "detached: complete again");

	/* The read side reads ATT0, whatever is drawn. */
	RG_BindFramebuffer (GL_READ_FRAMEBUFFER, fbo);
	RG_BindFramebuffer (GL_DRAW_FRAMEBUFFER, 0);
	nblits = 0;
	CHECK (RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 64, 32, GL_COLOR_BUFFER_BIT, GL_NEAREST) && nblits == 1 &&
	       last_blit.source.texture == &tex[x[0]].tex, "a blit from an MRT framebuffer reads ATT0");
	RG_BindFramebuffer (GL_FRAMEBUFFER, 0);
	RG_DeleteFramebuffers (1, &fbo);
}

/* #340 P7a: glReadPixels reads the read framebuffer's ATT0, the scene for
 * framebuffer 0, as it is; what it cannot read it declines, counted, and
 * leaves the caller's buffer as it was. */
static Uint8 px[64 * 32 * 4];

static int Untouched (void)
{
	size_t i;
	for (i = 0; i < sizeof(px); i++)
		if (px[i] != 0xAB)
			return 0;
	return 1;
}

static int Declined (GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type)
{
	int n = nreads, u = unhandled;
	memset (px, 0xAB, sizeof(px));
	return !RG_ReadPixels (x, y, w, h, format, type, px) && nreads == n && unhandled == u + 1 && Untouched ();
}

static void read_pixels (void)
{
	GLuint fbo, a = ColorTex (64, 32), d = DepthTex (64, 32), rb;
	const GLenum none = GL_NONE;

	/* framebuffer 0: the scene, whole, bottom row first as GL's */
	RG_BindFramebuffer (GL_FRAMEBUFFER, 0);
	nreads = 0;
	CHECK (RG_ReadPixels (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE, px) && nreads == 1,
	       "framebuffer 0 is read");
	CHECK (last_read.texture == &scene_color && last_read.x == 0 && last_read.y == 0 &&
	       last_read.w == 64 && last_read.h == 32 && last_read.d == 1 && last_read.mip_level == 0 &&
	       last_read.layer == 0, "the scene's colour, the whole rectangle, level 0, layer 0");
	CHECK (last_read_bytes == 64 * 32 * 4, "rows tightly packed: an RGBA8 row is whole words");
	CHECK (px[0] == (Uint8) scene_color.id && px[1] == 0 && px[2] == 0 &&
	       px[(31 * 64 + 63) * 4 + 1] == 63 && px[(31 * 64 + 63) * 4 + 2] == 31,
	       "texels in the order downloaded: memory row 0 first, which is GL's bottom row");

	/* a rectangle inside it */
	CHECK (RG_ReadPixels (3, 5, 10, 4, GL_RGBA, GL_UNSIGNED_BYTE, px) && last_read.x == 3 &&
	       last_read.y == 5 && last_read.w == 10 && last_read.h == 4 && last_read_bytes == 10 * 4 * 4 &&
	       px[1] == 3 && px[2] == 5, "a rectangle inside: that region, from its corner");
	CHECK (RG_ReadPixels (0, 0, 0, 7, GL_RGBA, GL_UNSIGNED_BYTE, px) && nreads == 2,
	       "an empty rectangle reads nothing and is no error");

	/* the read binding, apart from the draw binding */
	RG_GenFramebuffers (1, &fbo);
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a, 0);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, d, 0);
	RG_BindFramebuffer (GL_DRAW_FRAMEBUFFER, 0);
	CHECK (RG_ReadPixels (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE, px) && last_read.texture == &tex[a].tex,
	       "the read framebuffer's ATT0, not the draw framebuffer's");
	RG_BindFramebuffer (GL_READ_FRAMEBUFFER, 0);
	RG_BindFramebuffer (GL_DRAW_FRAMEBUFFER, fbo);
	CHECK (RG_ReadPixels (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE, px) && last_read.texture == &scene_color,
	       "read 0 with another drawn: the scene");
	RG_BindFramebuffer (GL_READ_FRAMEBUFFER, fbo);
	RG_DrawBuffers (1, &none);
	CHECK (RG_ReadPixels (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE, px) && last_read.texture == &tex[a].tex,
	       "glDrawBuffers (GL_NONE) is the draw side's: ATT0 is still read");

	/* declined, counted, nothing written */
	CHECK (Declined (0, 0, 64, 32, 0x1907 /* GL_RGB */, GL_UNSIGNED_BYTE), "GL_RGB is declined");
	CHECK (Declined (0, 0, 64, 32, GL_RGBA, GL_FLOAT),
	       "RGBA8 target with GL_FLOAT is declined (mismatched format/type)");
	CHECK (Declined (60, 0, 10, 32, GL_RGBA, GL_UNSIGNED_BYTE), "past the right edge is declined");
	CHECK (Declined (0, 30, 64, 4, GL_RGBA, GL_UNSIGNED_BYTE), "past the top is declined");
	CHECK (Declined (-1, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE), "left of the origin is declined");
	CHECK (Declined (0, 0, -4, 4, GL_RGBA, GL_UNSIGNED_BYTE), "a negative size is declined");
	CHECK (Declined (0x7FFFFFFF, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE),
	       "signed-overflowing x + width is declined cleanly");
	{
		int n = nreads, u = unhandled;
		CHECK (!RG_ReadPixels (0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, NULL) &&
		       nreads == n && unhandled == u + 1, "NULL pixels buffer is declined");
	}
	tex[a].fmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
	CHECK (Declined (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE),
	       "RGBA16F target with GL_UNSIGNED_BYTE is declined (mismatched format/type)");
	tex[a].fmt = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
	CHECK (Declined (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE),
	       "RGBA32F target with GL_UNSIGNED_BYTE is declined (mismatched format/type)");

	/* #77: GL_RGBA / GL_FLOAT readback on RGBA32F (16 B/px direct) and
	 * RGBA16F (8 B/px download + binary16 unpack to float32). */
	{
		static float fpx[64 * 32 * 4];
		int n0, u0;

		/* RGBA32F: 1x1 (auto-exposure status case) and sub-rectangle */
		tex[a].fmt = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
		n0 = nreads;
		u0 = unhandled;
		CHECK (RG_ReadPixels (0, 0, 1, 1, GL_RGBA, GL_FLOAT, fpx) &&
		       nreads == n0 + 1 && unhandled == u0 && last_read_bytes == 16 &&
		       fpx[0] == (float) a && fpx[1] == 0.0f && fpx[2] == 0.0f && fpx[3] == -1.5f,
		       "RGBA32F 1x1 GL_FLOAT reads 16 bytes directly");
		CHECK (RG_ReadPixels (3, 5, 10, 4, GL_RGBA, GL_FLOAT, fpx) &&
		       last_read.texture == &tex[a].tex && last_read.x == 3 && last_read.y == 5 &&
		       last_read.w == 10 && last_read.h == 4 && last_read_bytes == 10 * 4 * 16 &&
		       fpx[0] == (float) a && fpx[1] == 3.0f && fpx[2] == 5.0f && fpx[3] == -1.5f &&
		       fpx[(3 * 10 + 9) * 4 + 1] == 12.0f && fpx[(3 * 10 + 9) * 4 + 2] == 8.0f,
		       "RGBA32F sub-rectangle keeps bottom-up order and exact float32 lanes");
		read_ok = false;
		CHECK (!RG_ReadPixels (0, 0, 1, 1, GL_RGBA, GL_FLOAT, fpx),
		       "RGBA32F failed download returns false");
		read_ok = true;

		/* RGBA16F: sub-rectangle download (8 B/px) + binary16 unpack */
		tex[a].fmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		n0 = nreads;
		u0 = unhandled;
		CHECK (RG_ReadPixels (3, 5, 10, 4, GL_RGBA, GL_FLOAT, fpx) &&
		       nreads == n0 + 1 && unhandled == u0 &&
		       last_read.texture == &tex[a].tex && last_read.x == 3 && last_read.y == 5 &&
		       last_read.w == 10 && last_read.h == 4 && last_read_bytes == 10 * 4 * 8 &&
		       fpx[0] == (float) a && fpx[1] == 3.0f && fpx[2] == 5.0f && fpx[3] == -1.5f &&
		       fpx[(3 * 10 + 9) * 4 + 1] == 12.0f && fpx[(3 * 10 + 9) * 4 + 2] == 8.0f &&
		       fpx[(3 * 10 + 9) * 4 + 3] == -1.5f,
		       "RGBA16F sub-rectangle downloads 8 B/px and unpacks to float32 RGBA");
		/* Failed RGBA16F download must leave caller buffer untouched */
		fpx[0] = 42.25f;
		read_ok = false;
		CHECK (!RG_ReadPixels (0, 0, 1, 1, GL_RGBA, GL_FLOAT, fpx) && fpx[0] == 42.25f,
		       "RGBA16F failed download returns false and leaves caller buffer untouched");
		read_ok = true;

		/* Byte-count 32-bit overflow check on both RGBA32F and RGBA16F */
		tex[a].w = 65536;
		tex[a].h = 65536;
		tex[d].w = 65536;
		tex[d].h = 65536;
		tex[a].fmt = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
		CHECK (Declined (0, 0, 65536, 65536, GL_RGBA, GL_FLOAT),
		       "RGBA32F 32-bit byte-count overflow is declined");
		tex[a].fmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		CHECK (Declined (0, 0, 16384, 16384, GL_RGBA, GL_FLOAT),
		       "RGBA16F 32-bit output byte-count overflow is declined");
		tex[a].w = 64;
		tex[a].h = 32;
		tex[d].w = 64;
		tex[d].h = 32;
	}
	tex[a].fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
	CHECK (Declined (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE), "depth alone: no colour to read, declined");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a, 1);
	CHECK (Declined (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE), "an incomplete framebuffer is declined");
	RG_GenRenderbuffers (1, &rb);
	RG_BindRenderbuffer (GL_RENDERBUFFER, rb);
	RG_RenderbufferStorage (GL_RENDERBUFFER, GL_RGBA8, 64, 32);
	RG_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
	CHECK (RG_CheckFramebufferStatus (GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE &&
	       Declined (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE), "a colour renderbuffer is declined");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a, 0);

	/* the download failing is a no, not a success */
	read_ok = false;
	CHECK (!RG_ReadPixels (0, 0, 64, 32, GL_RGBA, GL_UNSIGNED_BYTE, px), "a failed download is a no");
	read_ok = true;

	RG_BindFramebuffer (GL_FRAMEBUFFER, 0);
	RG_DeleteFramebuffers (1, &fbo);
	RG_DeleteRenderbuffers (1, &rb);
}

#define GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE_ 0x8D56

/* A renderbuffer's hidden texture is the one RG_GenRenderbuffers makes. */
static GLuint rbtex[64];
static GLuint MsRb (GLenum ifmt, int samples)
{
	GLuint rb;
	RG_GenRenderbuffers (1, &rb);
	rbtex[rb] = (GLuint) ntex;
	RG_BindRenderbuffer (GL_RENDERBUFFER, rb);
	RG_RenderbufferStorageMultisample (GL_RENDERBUFFER, samples, ifmt, 64, 32);
	RG_BindRenderbuffer (GL_RENDERBUFFER, 0);
	return rb;
}

/* #340 P6d: PP_CreateFBO's MSAA scene and its resolve. */
static void msaa (void)
{
	GLuint fbo[3], crb = MsRb (GL_RGBA8, 4), drb = MsRb (GL_DEPTH24_STENCIL8, 4);
	GLuint res = ColorTex (64, 32), half = ColorTex (32, 16), c1 = ColorTex (64, 32);
	GLuint d1 = DepthTex (64, 32), rb0;

	CHECK (last_targetonly_samples == 4, "glRenderbufferStorageMultisample passes its count through");
	RG_GenFramebuffers (3, fbo);
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo[0]);
	RG_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, crb);
	RG_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, drb);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.samples == 4 && frame_tgt.ncolor == 1,
	       "4x colour and depth renderbuffers: complete, the target 4x");

	/* Sample counts that differ: GL's INCOMPLETE_MULTISAMPLE, either way. */
	RG_BindRenderbuffer (GL_RENDERBUFFER, drb);
	RG_RenderbufferStorage (GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 64, 32);
	RG_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, drb);
	CHECK (Status () == GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE_ && !frame_ok,
	       "4x colour, 1x depth: GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE");
	RG_RenderbufferStorageMultisample (GL_RENDERBUFFER, 4, GL_DEPTH24_STENCIL8, 64, 32);
	RG_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, drb);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok && frame_tgt.samples == 4, "4x again: complete");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c1, 0);
	CHECK (Status () == GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE_ && !frame_ok,
	       "a 1x colour texture beside a 4x depth: GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE");
	RG_FramebufferRenderbuffer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, crb);
	CHECK (Status () == GL_FRAMEBUFFER_COMPLETE && frame_ok, "the 4x colour back: complete");

	/* samples 0 is single-sample storage, as glRenderbufferStorage's */
	rb0 = MsRb (GL_RGBA8, 0);
	CHECK (tex[rbtex[rb0]].samples == 1, "glRenderbufferStorageMultisample (0) is single-sample");

	/* The resolve: End3D's and EndFrame's blit, 4x into pp_color_tex. */
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo[1]);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, res, 0);
	RG_BindFramebuffer (GL_READ_FRAMEBUFFER, fbo[0]);
	RG_BindFramebuffer (GL_DRAW_FRAMEBUFFER, fbo[1]);
	nevents = 0; memset (events, 0, sizeof(events));
	nblits = npasses = nresolves_counted = 0;
	CHECK (RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 64, 32, GL_COLOR_BUFFER_BIT, GL_NEAREST),
	       "a whole 1:1 colour blit out of the 4x framebuffer is made");
	CHECK (!strcmp (events, "BR") && nblits == 0 && npasses == 1 && nopen == 0 && last_pass_n == 1,
	       "as one render pass after the segment's end, not SDL_BlitGPUTexture");
	CHECK (last_pass_ct.texture == &tex[rbtex[crb]].tex && last_pass_ct.resolve_texture == &tex[res].tex,
	       "the pass is on the 4x texture and resolves into the 1x one");
	CHECK (last_pass_ct.load_op == SDL_GPU_LOADOP_LOAD && last_pass_ct.store_op == SDL_GPU_STOREOP_RESOLVE_AND_STORE,
	       "it loads what was drawn, and keeps it: RESOLVE_AND_STORE, as GL keeps the MS contents");
	CHECK (!last_pass_ct.cycle && !last_pass_ct.cycle_resolve_texture, "nothing cycled");
	CHECK (nresolves_counted == 1, "the resolve is counted for renderer_status");
	CHECK (RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 64, 32, GL_COLOR_BUFFER_BIT, GL_NEAREST) &&
	       nresolves_counted == 2, "and again (EndFrame's), the MS contents kept");

	/* What a resolve cannot be is declined before the segment ends. */
	nevents = 0; memset (events, 0, sizeof(events));
	npasses = 0;
	CHECK (!RG_BlitFramebuffer (0, 0, 32, 32, 0, 0, 32, 32, GL_COLOR_BUFFER_BIT, GL_NEAREST),
	       "a partial resolve is declined");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, half, 0);
	CHECK (!RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 32, 16, GL_COLOR_BUFFER_BIT, GL_LINEAR),
	       "a resolve into another size is declined");
	CHECK (!RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 64, 32, GL_COLOR_BUFFER_BIT, GL_NEAREST),
	       "a whole-source resolve into a smaller texture is declined");
	CHECK (!events[0] && npasses == 0, "each before the segment ends, with no pass");
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, res, 0);

	/* No depth resolve in SDL_GPU, and no blit into a multisampled target. */
	RG_BindFramebuffer (GL_FRAMEBUFFER, fbo[2]);
	RG_FramebufferTexture2D (GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, d1, 0);
	RG_BindFramebuffer (GL_READ_FRAMEBUFFER, fbo[0]);
	ncopies = 0;
	CHECK (!RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 64, 32, GL_DEPTH_BUFFER_BIT, GL_NEAREST) && ncopies == 0 &&
	       !events[0], "a depth blit out of the 4x framebuffer is declined, before the segment ends");
	RG_BindFramebuffer (GL_READ_FRAMEBUFFER, fbo[1]);
	RG_BindFramebuffer (GL_DRAW_FRAMEBUFFER, fbo[0]);
	nblits = 0;
	CHECK (!RG_BlitFramebuffer (0, 0, 64, 32, 0, 0, 64, 32, GL_COLOR_BUFFER_BIT, GL_NEAREST) && nblits == 0 &&
	       npasses == 0 && !events[0], "a colour blit into the 4x framebuffer is declined");

	RG_BindFramebuffer (GL_FRAMEBUFFER, 0);
	RG_DeleteFramebuffers (3, fbo);
	RG_DeleteRenderbuffers (1, &crb);
	RG_DeleteRenderbuffers (1, &drb);
	RG_DeleteRenderbuffers (1, &rb0);
}

int main (void)
{
	/* #340 P6d: RG_Frame_BindTarget memcmps two targets, and a struct copy
	 * leaves padding undefined: rgtarget_t must have none at its tail. */
	CHECK (sizeof(rgtarget_t) == offsetof (rgtarget_t, samples) + sizeof(int),
	       "rgtarget_t ends in `int samples` with no tail padding");
	RG_Target_Init ();
	read_side_drawbuffers ();
	bad_attachment_replaced ();
	delete_detaches ();
	blit_after_break ();
	layered_depth ();
	mrt ();
	read_pixels ();
	msaa ();
	RG_Target_Shutdown ();
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''

LIFTED = r'''
#include <stdio.h>
typedef int qboolean;
typedef unsigned int GLbitfield;
#define true 1
#define false 0
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_DEPTH_BUFFER_BIT 0x0100
typedef struct SDL_GPUTexture SDL_GPUTexture;
typedef struct { qboolean read_ever; unsigned int read_segment; SDL_GPUTexture *tex; } rgtex_t;

static int rgf_numdraws;
static GLbitfield rgf_clear_mask;
static int holds, flushes;
static SDL_GPUTexture *const target = (SDL_GPUTexture *) 64;
unsigned int RG_Frame_Segment (void) { return 9; }
qboolean RG_Frame_SegmentHasDraws (void) { return rgf_numdraws > 0; }
qboolean RG_Frame_TargetHolds (const SDL_GPUTexture *t) { return holds && t == target; }
void RG_Frame_Flush (void) { flushes++; rgf_numdraws = 0; rgf_clear_mask = 0; }
%(writes)s
%(flush)s

static int failures;
#define CHECK(c, what) do { if (!(c)) { printf ("FAIL %%s\n", what); failures++; } } while (0)

static int Case (int draws, GLbitfield clear, int h, qboolean read)
{
	rgtex_t t = { read, 9, target };
	rgf_numdraws = draws;
	rgf_clear_mask = clear;
	holds = h;
	flushes = 0;
	RGT_FlushIfRead (&t);
	return flushes;
}

int main (void)
{
	rgf_numdraws = 0; rgf_clear_mask = 0;
	CHECK (!RG_Frame_SegmentWritesTarget (), "an empty segment writes no target");
	rgf_clear_mask = GL_COLOR_BUFFER_BIT;
	CHECK (RG_Frame_SegmentWritesTarget (), "a pending clear writes the target");
	rgf_clear_mask = 0; rgf_numdraws = 2;
	CHECK (RG_Frame_SegmentWritesTarget (), "draws write the target");
	rgf_clear_mask = GL_DEPTH_BUFFER_BIT;
	CHECK (RG_Frame_SegmentWritesTarget (), "draws and a clear write the target");

	CHECK (Case (0, GL_COLOR_BUFFER_BIT, 1, false) == 1,
	       "an upload into the bound target behind a pending clear ends the segment first");
	CHECK (Case (0, GL_DEPTH_BUFFER_BIT, 1, false) == 1,
	       "behind a pending depth clear too (one pass loads both)");
	CHECK (Case (3, 0, 1, false) == 1, "an upload into the bound target behind its draws ends the segment");
	CHECK (Case (0, 0, 1, false) == 0, "nothing pending for the bound target: no flush");
	CHECK (Case (0, GL_COLOR_BUFFER_BIT, 0, false) == 0,
	       "a clear pending for another target does not flush an upload into this one");
	CHECK (Case (3, 0, 0, true) == 1, "a texture a draw of the segment reads still flushes");
	CHECK (Case (0, GL_COLOR_BUFFER_BIT, 0, true) == 0, "read with no draws recorded: no flush");
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def strip_comments(text):
    def blank(match):
        return re.sub(r"[^\n]", " ", match.group(0))
    return re.sub(r"/\*.*?\*/|//[^\n]*", blank, text, flags=re.S)


def function(text, head_rx, what):
    m = re.search(head_rx, text, flags=re.M)
    if not m:
        raise AssertionError("cannot find " + what)
    brace = text.index("{", m.start())
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[m.start():end]


def rgtarget_block():
    h = INTERNAL.read_text()
    m = re.search(r"typedef struct \{[^{}]*\} rgtarget_t;", h)
    mc = re.search(r"#define\s+RG_MAX_COLOR\s+\d+", h)
    if not m or not mc:
        sys.exit("FAIL: rg_internal.h has no rgtarget_t, or no RG_MAX_COLOR")
    return mc.group(0) + "\n" + m.group(0)


def compile_and_run(cc, td, sources, what):
    hf_dst = Path(td) / "rg_half_float.h"
    if not hf_dst.exists():
        shutil.copy2(HALF_FLOAT, hf_dst)
    exe = Path(td) / ("x" + str(abs(hash(what))))
    r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror=implicit-function-declaration",
                        "-DUSE_SDL_GPU", "-I", td, "-o", str(exe)] + [str(s) for s in sources],
                       capture_output=True, text=True)
    if r.returncode:
        return "%s does not build against the harness:\n%s" % (what, r.stderr[-3000:])
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    if r.returncode:
        return "%s disagrees with GL:\n%s" % (what, (r.stdout + r.stderr)[-3000:])
    return None


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    errors = []
    with tempfile.TemporaryDirectory() as td:
        t = Path(td)
        (t / "quakedef.h").write_text(QUAKEDEF)
        (t / "rg_internal.h").write_text(RG_INTERNAL % {"rgtarget": rgtarget_block()})
        (t / "harness.c").write_text(HARNESS)
        # Its own quoted includes would find the real headers beside it.
        shutil.copy2(SRC, t / "rg_target.c")
        err = compile_and_run(cc, td, [t / "harness.c", t / "rg_target.c"], "rg_target.c")
        if err:
            errors.append(err)

        res = strip_comments(RESOURCE.read_text())
        frame = strip_comments(FRAME.read_text())
        try:
            flush = function(res, r"^static void RGT_FlushIfRead \(const rgtex_t \*t\)\s*$",
                             "RGT_FlushIfRead in rg_resource.c")
            writes = function(frame, r"^qboolean RG_Frame_SegmentWritesTarget \(void\)\s*$",
                              "qboolean RG_Frame_SegmentWritesTarget (void) in rg_frame.c")
        except AssertionError as e:
            errors.append(str(e))
        else:
            (t / "lifted.c").write_text(LIFTED % {"flush": flush, "writes": writes})
            err = compile_and_run(cc, td, [t / "lifted.c"], "RGT_FlushIfRead / RG_Frame_SegmentWritesTarget")
            if err:
                errors.append(err)
    if errors:
        sys.exit("FAIL: " + "\nFAIL: ".join(errors))
    print("PASS rg_target.c keeps GL's framebuffer rules (glDrawBuffers on the draw side alone, no "
          "sticky bad attachment, every change to the bound target re-resolved, a blit after the "
          "segment's end, MSAA's completeness and its resolve pass) and an upload into the bound target lands after its "
          "pending clear (#548, #340 P6d)")


if __name__ == "__main__":
    main()
