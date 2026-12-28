#!/usr/bin/env python3
"""rg_buffer.c's shadow of GL's buffer and vertex-array state is GL's
(GitHub #340, P2d).

tools/test_buffer_routing.py proves nothing reaches buffers or vertex state
behind the seams' back; tools/test_rg_sources.py pins the lines the -gpu
sweeps rest on.  This proves the shadow itself: it compiles the real
engine/h2shared/rg_buffer.c against a fake SDL_GPU whose buffers hold real
bytes and a fake frame recorder (segments, draws, flushes), then drives
the RG_* entry points the gl_buffer.c seams call and checks, case by case:

  * GL's binding rules: glVertexAttribPointer captures GL_ARRAY_BUFFER, a
    later rebind does not move it; GL_ELEMENT_ARRAY_BUFFER belongs to the
    bound VAO; the current attribute values are context state; deleting the
    bound VAO binds 0;
  * the layout an indexed draw gets: the world VAO's three attributes in one
    slot, the disabled standard inputs (ATTR_POSITION .. ATTR_COLOR) as an
    instance-rate FLOAT4 slot holding glVertexAttrib4f's values, GL's
    default (0,0,0,1) where none was set; the element buffer's index count;
  * uploads: glBufferData and glBufferSubData land in the SDL_GPU buffer
    once the copy pass runs, a respecify with cycling on, a sub-update
    without; a size change makes a new buffer and retires the old one
    until the frame ends; pending snapshots survive cancellation of a
    different upload, a missed copy pass and a mix of small and large writes;
  * the hazard: an upload into a buffer a draw recorded in the open segment
    reads ends the segment first (and one into a buffer nothing read, or a
    draw that was dropped, does not);
  * names past the first table growth (300 buffers): a sub-update into an
    early buffer still lands (an empty upload list's tail must not point
    into the moved table);
  * a deleted buffer's name, handed out again, is not drawn from by a VAO
    that still named the old one;
  * names are tagged: a name the null GL table made is not one of ours;
  * the skeletal mesh's VAO (#340 P2e): iqmvert_t's five attributes in one
    slot, the normal GL_BYTE normalized (BYTE4_NORM), the weights
    GL_UNSIGNED_BYTE normalized (UBYTE4_NORM), the bone indices integer
    (UBYTE4, glVertexAttribIPointer), and no constant slot;
  * the inputs a stage reads that the VAO leaves off (#340 P6b,
    RG_Buf_FeedInputs): sshadow_alias_vert drawn from a Quake mesh's VAO
    reads a_weights (3) and a_indices (4) in an arm it never takes, and a
    pipeline that does not supply them is a Vulkan error.  The integer one
    gets a UINT4 constant (0, 0, 0, 1), a float one FLOAT4 at
    glVertexAttrib4f's value, each once; an input the VAO enables or the
    standard constants already cover gets nothing, nor does an empty mask;
  * storage (#340 P2e): every buffer is made with graphics storage-read
    usage; glBufferData fills one through GL_SHADER_STORAGE_BUFFER; a
    binding point's buffer is what a draw's storage slot gets, a range
    only at offset 0 and inside the buffer (SDL_GPU binds whole buffers),
    nothing for a uniform-target bind, nothing once the buffer is deleted;
    GL_Upload's arm hands each upload of a frame its own buffer at offset
    0, reuses them in order the next frame with cycling on, refuses a
    uniform target; an upload into a storage buffer a recorded draw of the
    open segment reads ends the segment.  Nothing bound is counted unless
    the caller excuses it (unbound_ok, #520), and the excuse covers that
    case alone: a refused range is counted either way.
  * compute (#340 P5a-2): every buffer is made with compute read and write
    and indirect usage, and an element buffer without VERTEX (SDL's Vulkan
    backend returns a buffer to its first usage after a copy, vertex before
    index, so an element buffer with both was read as indices unsynced --
    sync validation's read-after-write); a respecify through a target that
    wants other usage makes the buffer again; GL_DRAW_INDIRECT_BUFFER is
    shadowed, a fill through it lands, a delete leaves it; glGetBufferSubData
    reads back what was queued, and refuses a range past the buffer.
  * the indirect draw (#340 P5c): a buffer made through
    GL_DRAW_INDIRECT_BUFFER has neither VERTEX nor INDEX usage (SDL returns a
    buffer to its first usage after a compute pass writes it, and a draw's
    indirect read adds no barrier); RG_Buf_Indirect hands over the bound
    indirect buffer for a command inside it and 4-byte aligned, refuses one
    past the end, unaligned or with nothing bound (counted), notes one made
    through another target, and its read stamp ends the segment before an
    upload into it; an indexed draw reports its element buffer's usage;
    RG_ReadBufferAsync hands rg_frame.c the region asked for and refuses one
    past the buffer.

Stock python3 and a C compiler (cc / gcc / clang); extended.yml.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "engine/h2shared/rg_buffer.c"
INTERNAL = ROOT / "engine/h2shared/rg_internal.h"
SHADER_H = ROOT / "engine/h2shared/gl_shader.h"

FORMATS = ("INVALID INT INT2 INT3 INT4 UINT UINT2 UINT3 UINT4 FLOAT FLOAT2 FLOAT3 FLOAT4 "
           "BYTE2 BYTE4 UBYTE2 UBYTE4 BYTE2_NORM BYTE4_NORM UBYTE2_NORM UBYTE4_NORM SHORT2 SHORT4 "
           "USHORT2 USHORT4 SHORT2_NORM SHORT4_NORM USHORT2_NORM USHORT4_NORM HALF2 HALF4").split()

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
typedef uint64_t Uint64;
typedef int32_t Sint32;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef float GLfloat;
typedef intptr_t GLintptr;
typedef intptr_t GLsizeiptr;
#define GL_FALSE 0
#define GL_TRUE 1
#define GL_BYTE 0x1400
#define GL_UNSIGNED_BYTE 0x1401
#define GL_SHORT 0x1402
#define GL_UNSIGNED_SHORT 0x1403
#define GL_INT 0x1404
#define GL_UNSIGNED_INT 0x1405
#define GL_FLOAT 0x1406
#define GL_HALF_FLOAT 0x140B
#define GL_UNIFORM_BUFFER 0x8A11
#define GL_SHADER_STORAGE_BUFFER 0x90D2
void Sys_Error (const char *fmt, ...);
void Con_Printf (const char *fmt, ...);
'''

RG_INTERNAL = r'''
#include "quakedef.h"
#define SDL_zero(x) memset (&(x), 0, sizeof(x))
typedef enum { %(formats)s } SDL_GPUVertexElementFormat;
typedef Uint32 SDL_GPUBufferUsageFlags;
#define SDL_GPU_BUFFERUSAGE_VERTEX 1u
#define SDL_GPU_BUFFERUSAGE_INDEX 2u
#define SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ 4u
#define SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ 8u
#define SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE 16u
#define SDL_GPU_BUFFERUSAGE_INDIRECT 32u
typedef struct SDL_GPUDevice SDL_GPUDevice;
typedef struct SDL_GPUBuffer { Uint32 size, usage; Uint8 *data; int released, cycles; } SDL_GPUBuffer;
typedef struct SDL_GPUTransferBuffer { Uint8 *data; } SDL_GPUTransferBuffer;
typedef struct SDL_GPUCopyPass SDL_GPUCopyPass;
typedef struct { SDL_GPUBufferUsageFlags usage; Uint32 size; Uint32 props; } SDL_GPUBufferCreateInfo;
typedef struct { SDL_GPUTransferBuffer *transfer_buffer; Uint32 offset; } SDL_GPUTransferBufferLocation;
typedef struct { SDL_GPUBuffer *buffer; Uint32 offset, size; } SDL_GPUBufferRegion;
SDL_GPUBuffer *SDL_CreateGPUBuffer (SDL_GPUDevice *dev, const SDL_GPUBufferCreateInfo *ci);
void SDL_ReleaseGPUBuffer (SDL_GPUDevice *dev, SDL_GPUBuffer *b);
void SDL_UploadToGPUBuffer (SDL_GPUCopyPass *c, const SDL_GPUTransferBufferLocation *s,
			    const SDL_GPUBufferRegion *d, qboolean cycle);
const char *SDL_GetError (void);
extern SDL_GPUDevice *rg_dev;
void RG_NoteUnhandled (const char *what);
unsigned int RG_Frame_Segment (void);
qboolean RG_Frame_SegmentHasDraws (void);
void RG_Frame_Flush (void);
typedef struct SDL_GPUTextureRegion SDL_GPUTextureRegion;
qboolean RG_Frame_Readback (const SDL_GPUTextureRegion *tex, const SDL_GPUBufferRegion *buf,
			    void *dst, Uint32 bytes);
/* the backend's own entry points, from rg_device.h */
void RG_GenBuffers (GLsizei n, GLuint *buffers);
void RG_DeleteBuffers (GLsizei n, const GLuint *buffers);
void RG_BindBuffer (GLenum target, GLuint buffer);
void RG_BufferData (GLenum target, GLsizeiptr size, const void *data, GLenum usage);
void RG_BufferSubData (GLenum target, GLintptr offset, GLsizeiptr size, const void *data);
void RG_GenVertexArrays (GLsizei n, GLuint *arrays);
void RG_DeleteVertexArrays (GLsizei n, const GLuint *arrays);
void RG_BindVertexArray (GLuint array);
void RG_EnableVertexAttribArray (GLuint index, qboolean enable);
void RG_VertexAttribPointer (GLuint index, GLint size, GLenum type, GLboolean normalized,
			     qboolean integer, GLsizei stride, const void *pointer);
void RG_VertexAttrib4f (GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w);
void RG_BindBufferBase (GLenum target, GLuint index, GLuint buffer);
void RG_BindBufferRange (GLenum target, GLuint index, GLuint buffer, GLintptr offset,
			 GLsizeiptr size);
void RG_Upload (GLenum target, const void *data, size_t numbytes, GLuint *outbuf,
		GLintptr *outofs);
qboolean RG_ReadBuffer (GLenum target, GLintptr offset, GLsizeiptr size, void *data);
unsigned int RG_Frame_ReadbackRequest (const SDL_GPUBufferRegion *buf);
unsigned int RG_ReadBufferAsync (GLenum target, GLintptr offset, GLsizeiptr size);
/* the real header's layout and draw-input types, copied verbatim */
%(types)s
'''

HARNESS = r'''
#include <assert.h>
#include <stdarg.h>
#include "rg_internal.h"
#include "gl_shader.h"
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893

SDL_GPUDevice *rg_dev = (SDL_GPUDevice *) 1;
static unsigned int seg = 1;
static int draws, flushes, unhandled, failures;
static SDL_GPUBuffer *made[4096];
static int nmade;

void Sys_Error (const char *fmt, ...) { va_list a; va_start (a, fmt); vprintf (fmt, a); va_end (a); exit (2); }
void Con_Printf (const char *fmt, ...) { (void) fmt; }
const char *SDL_GetError (void) { return "fake"; }
void RG_NoteUnhandled (const char *what) { (void) what; unhandled++; }
unsigned int RG_Frame_Segment (void) { return seg; }
qboolean RG_Frame_SegmentHasDraws (void) { return draws > 0; }
SDL_GPUBuffer *SDL_CreateGPUBuffer (SDL_GPUDevice *dev, const SDL_GPUBufferCreateInfo *ci)
{
	SDL_GPUBuffer *b = calloc (1, sizeof(*b));
	(void) dev;
	b->size = ci->size;
	b->usage = ci->usage;
	b->data = calloc (1, ci->size);
	made[nmade++] = b;
	return b;
}
void SDL_ReleaseGPUBuffer (SDL_GPUDevice *dev, SDL_GPUBuffer *b) { (void) dev; b->released++; }
static int cycled, plain;
void SDL_UploadToGPUBuffer (SDL_GPUCopyPass *c, const SDL_GPUTransferBufferLocation *s,
			    const SDL_GPUBufferRegion *d, qboolean cycle)
{
	(void) c;
	assert (d->offset + d->size <= d->buffer->size);
	memcpy (d->buffer->data + d->offset, s->transfer_buffer->data + s->offset, d->size);
	if (cycle) { cycled++; d->buffer->cycles++; } else plain++;
}
/* rg_frame.c's copy pass, then the segment's render pass and submit. */
static void CopyPass (void)
{
	Uint32 n = RG_Buf_PendingBytes ();
	SDL_GPUTransferBuffer tb;
	tb.data = calloc (1, n + 16);
	RG_Buf_StageUploads (tb.data, 0);
	RG_Buf_IssueUploads ((SDL_GPUCopyPass *) 1, &tb);
	free (tb.data);
}
void RG_Frame_Flush (void) { flushes++; CopyPass (); draws = 0; seg++; }
/* rg_frame.c's readback ends the segment first, so the queued uploads land */
static int readbacks;
qboolean RG_Frame_Readback (const SDL_GPUTextureRegion *tex, const SDL_GPUBufferRegion *buf,
			    void *dst, Uint32 bytes)
{
	if (tex || !buf || buf->offset + bytes > buf->buffer->size || bytes != buf->size)
		return false;
	RG_Frame_Flush ();
	memcpy (dst, buf->buffer->data + buf->offset, bytes);
	readbacks++;
	return true;
}
static void EndFrame (void) { RG_Frame_Flush (); RG_Buf_EndFrame (); }
/* rg_frame.c's asynchronous readback: what it was asked for */
static SDL_GPUBufferRegion asked;
static unsigned int tickets;
unsigned int RG_Frame_ReadbackRequest (const SDL_GPUBufferRegion *buf) { asked = *buf; return ++tickets; }

#define CHECK(c, what) do { if (!(c)) { printf ("FAIL %s:%d: %s\n", __func__, __LINE__, what); failures++; } } while (0)

/* A draw recorded from the bound VAO, as RG_DrawIndexed does. */
static qboolean Draw (int isize, rgvinput_t *in)
{
	if (!RG_Buf_ForDraw (isize, in))
		return false;
	RG_Buf_MarkRead (in);
	draws++;
	return true;
}

typedef struct { float pos[3], st[2], lm[2]; } wv_t;

static void binding_rules (void)
{
	GLuint vao[2], buf[3];
	rgvinput_t in;
	wv_t v[4] = {{{0}}};
	unsigned int ix[6] = { 0, 1, 2, 0, 2, 3 };

	RG_GenVertexArrays (2, vao);
	RG_GenBuffers (3, buf);
	CHECK (vao[0] & 0x40000000u && buf[0] & 0x40000000u, "names are tagged");
	RG_BindVertexArray (vao[0]);
	RG_BindBuffer (GL_ARRAY_BUFFER, buf[0]);
	RG_BufferData (GL_ARRAY_BUFFER, sizeof(v), v, 0);
	RG_EnableVertexAttribArray (ATTR_POSITION, true);
	RG_VertexAttribPointer (ATTR_POSITION, 3, GL_FLOAT, GL_FALSE, false, sizeof(wv_t), (void *) 0);
	RG_EnableVertexAttribArray (ATTR_TEXCOORD, true);
	RG_VertexAttribPointer (ATTR_TEXCOORD, 2, GL_FLOAT, GL_FALSE, false, sizeof(wv_t), (void *) 12);
	/* A rebind after the pointer does not move it: lmcoord reads buf[1]. */
	RG_BindBuffer (GL_ARRAY_BUFFER, buf[1]);
	RG_BufferData (GL_ARRAY_BUFFER, 64, NULL, 0);
	RG_EnableVertexAttribArray (ATTR_LMCOORD, true);
	RG_VertexAttribPointer (ATTR_LMCOORD, 2, GL_FLOAT, GL_FALSE, false, 8, (void *) 0);
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, buf[2]);
	RG_BufferData (GL_ELEMENT_ARRAY_BUFFER, sizeof(ix), ix, 0);
	RG_VertexAttrib4f (ATTR_COLOR, 0.25f, 0.5f, 0.75f, 1.0f);

	CHECK (Draw (4, &in), "the VAO draws");
	CHECK (in.ib_count == 6, "element count is size / index width");
	CHECK (in.layout.num_slots == 3, "pos+tc share a slot, lm its own, the constants one");
	CHECK (in.layout.slot[0].pitch == sizeof(wv_t) && !in.layout.slot[0].instance, "slot 0: the world stride");
	CHECK (in.layout.attr[1].slot == 0 && in.layout.attr[1].offset == 12, "texcoord at 12 in slot 0");
	CHECK (in.layout.attr[2].slot == 1 && in.layout.slot[1].pitch == 8, "lmcoord from the buffer bound at its pointer");
	CHECK (in.const_slot == 2 && in.layout.slot[2].instance == 1 && in.nconst == 1, "color is the instance-rate constant");
	CHECK (in.layout.attr[3].location == ATTR_COLOR &&
	       in.layout.attr[3].format == SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, "color FLOAT4");
	CHECK (in.consts[0][0] == 0.25f && in.consts[0][2] == 0.75f, "the constant is glVertexAttrib4f's");
	CHECK (in.layout.slot[2].pitch == 16, "one FLOAT4 per constant");

	/* The element buffer is the VAO's: a second VAO has none. */
	RG_BindVertexArray (vao[1]);
	CHECK (!Draw (4, &in), "a VAO with no element buffer does not draw");
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, buf[2]);
	RG_EnableVertexAttribArray (ATTR_POSITION, true);
	RG_BindBuffer (GL_ARRAY_BUFFER, buf[0]);
	RG_VertexAttribPointer (ATTR_POSITION, 3, GL_FLOAT, GL_FALSE, false, 12, (void *) 0);
	CHECK (Draw (4, &in) && in.nconst == 3, "position only: tc, lm, color constant");
	CHECK (in.consts[0][3] == 1.0f && in.consts[0][0] == 0.0f, "GL's default current value (0,0,0,1)");
	RG_BindVertexArray (vao[0]);
	CHECK (Draw (4, &in) && in.layout.num_slots == 3, "the first VAO is as it was");
	/* Deleting the bound VAO binds 0. */
	RG_DeleteVertexArrays (1, &vao[0]);
	CHECK (!Draw (4, &in), "no VAO bound after deleting the bound one");
	RG_DeleteVertexArrays (1, &vao[1]);
	RG_DeleteBuffers (3, buf);
	EndFrame ();
}

static void uploads_and_hazard (void)
{
	GLuint vao, vb, ib;
	rgvinput_t in;
	Uint8 a[64], b[128] = { 0 };
	unsigned short ix[3] = { 0, 1, 2 };
	int f0, i;

	for (i = 0; i < 64; i++) { a[i] = (Uint8) i; b[i] = (Uint8)(200 + i / 4); }
	RG_GenVertexArrays (1, &vao);
	RG_GenBuffers (1, &vb);
	RG_GenBuffers (1, &ib);
	RG_BindVertexArray (vao);
	RG_BindBuffer (GL_ARRAY_BUFFER, vb);
	RG_BufferData (GL_ARRAY_BUFFER, 64, a, 0);
	RG_EnableVertexAttribArray (ATTR_POSITION, true);
	RG_VertexAttribPointer (ATTR_POSITION, 4, GL_FLOAT, GL_FALSE, false, 16, (void *) 0);
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, ib);
	RG_BufferData (GL_ELEMENT_ARRAY_BUFFER, sizeof(ix), ix, 0);
	f0 = flushes;
	cycled = plain = 0;
	CHECK (Draw (2, &in), "draws");
	CHECK (flushes == f0, "recording a draw flushes nothing");
	CopyPass ();	/* what the draw's segment would upload first */
	CHECK (!memcmp (in.vb[0]->data, a, 64), "glBufferData's bytes are in the buffer");
	CHECK (cycled == 2 && plain == 0, "a respecify uploads with cycling on");

	/* An upload into a buffer the open segment's draw reads ends the segment. */
	RG_BufferSubData (GL_ARRAY_BUFFER, 16, 16, b);
	CHECK (flushes == f0 + 1, "a sub-update into a buffer read by the open segment flushes first");
	CopyPass ();
	CHECK (plain == 1 && !memcmp (in.vb[0]->data + 16, b, 16) && !memcmp (in.vb[0]->data, a, 16),
	       "a sub-update lands without cycling and keeps the rest");
	RG_BufferData (GL_ARRAY_BUFFER, 64, b, 0);
	CHECK (flushes == f0 + 1, "nothing read it in this segment: no flush");
	CHECK (Draw (2, &in), "draws again");
	RG_BufferData (GL_ARRAY_BUFFER, 128, NULL, 0);
	CHECK (flushes == f0 + 2, "a respecify of a buffer the open segment reads flushes first");
	CHECK (!in.vb[0]->released, "the old buffer lives until the frame ends");
	EndFrame ();
	CHECK (in.vb[0]->released == 1, "the frame's end releases the retired buffer");

	/* A dropped draw stamps nothing. */
	f0 = flushes;
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	CHECK (!Draw (2, &in), "no element buffer: dropped");
	RG_BufferData (GL_ARRAY_BUFFER, 128, b, 0);
	CHECK (flushes == f0, "a dropped draw does not make the next upload flush");
	RG_DeleteVertexArrays (1, &vao);
	RG_DeleteBuffers (1, &vb);
	RG_DeleteBuffers (1, &ib);
	EndFrame ();
}

static void pending_snapshots (void)
{
	static Uint8 large[1024 * 1024];
	Uint8 bytes[17], patch[3] = { 4, 5, 6 };
	GLuint names[3];
	SDL_GPUBuffer *first, *second;

	RG_GenBuffers (3, names);
	memset (bytes, 7, sizeof(bytes));
	RG_BindBuffer (GL_ARRAY_BUFFER, names[0]);
	RG_BufferData (GL_ARRAY_BUFFER, sizeof(bytes), bytes, 0);
	first = made[nmade - 1];
	RG_BindBuffer (GL_ARRAY_BUFFER, names[1]);
	RG_BufferData (GL_ARRAY_BUFFER, sizeof(patch), patch, 0);
	RG_DeleteBuffers (1, &names[1]);
	/* A failed acquire ends the frame without issuing the queued copies. */
	RG_Buf_EndFrame ();
	memset (bytes, 9, sizeof(bytes));
	RG_BindBuffer (GL_ARRAY_BUFFER, names[2]);
	memset (large, 1, sizeof(large));
	RG_BufferData (GL_ARRAY_BUFFER, sizeof(large), large, 0);
	second = made[nmade - 1];
	RG_BufferSubData (GL_ARRAY_BUFFER, 1, sizeof(bytes), bytes);
	RG_BufferSubData (GL_ARRAY_BUFFER, 2, sizeof(patch), patch);
	memset (large, 0, sizeof(large));
	memset (bytes, 0, sizeof(bytes));
	CHECK (RG_Buf_PendingBytes () == sizeof(large) + 32 + 32 + 16,
	       "each pending snapshot needs aligned staging; the deleted one needs none");
	RG_Frame_Flush ();
	memset (bytes, 7, sizeof(bytes));
	CHECK (!memcmp (first->data, bytes, sizeof(bytes)), "unissued bytes survive a dropped frame and a delete");
	memset (large, 1, sizeof(large));
	memset (large + 1, 9, sizeof(bytes));
	memcpy (large + 2, patch, sizeof(patch));
	CHECK (!memcmp (second->data, large, sizeof(large)), "a large upload and overlapping patches land in order");

	/* Tear down with unissued uploads, then start a fresh device. */
	RG_BufferData (GL_ARRAY_BUFFER, sizeof(large), large, 0);
	RG_BufferSubData (GL_ARRAY_BUFFER, 1, sizeof(bytes), bytes);
	RG_Buf_Shutdown ();
	RG_Buf_Init ();
	CHECK (!RG_Buf_PendingBytes () && first->released && second->released,
	       "shutdown discards unissued uploads and releases the old buffers");
	RG_GenBuffers (1, names);
	RG_BindBuffer (GL_ARRAY_BUFFER, names[0]);
	RG_BufferData (GL_ARRAY_BUFFER, sizeof(bytes), bytes, 0);
	EndFrame ();
	CHECK (!memcmp (made[nmade - 1]->data, bytes, sizeof(bytes)), "only fresh data lands after a device restart");
	RG_DeleteBuffers (1, names);
	EndFrame ();
}

static void table_growth (void)
{
	GLuint names[300], vao;
	Uint8 bytes[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
	Uint8 zero[16] = { 0 };
	rgvinput_t in;
	unsigned short ix[3] = { 0, 1, 2 };

	RG_GenBuffers (1, &names[0]);
	RG_BindBuffer (GL_ARRAY_BUFFER, names[0]);
	RG_BufferData (GL_ARRAY_BUFFER, 16, zero, 0);
	EndFrame ();
	RG_GenBuffers (299, &names[1]);	/* the table grows under names[0] */
	RG_BindBuffer (GL_ARRAY_BUFFER, names[0]);
	RG_BufferSubData (GL_ARRAY_BUFFER, 0, 16, bytes);
	RG_GenVertexArrays (1, &vao);
	RG_BindVertexArray (vao);
	RG_EnableVertexAttribArray (ATTR_POSITION, true);
	RG_VertexAttribPointer (ATTR_POSITION, 4, GL_FLOAT, GL_FALSE, false, 16, (void *) 0);
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, names[299]);
	RG_BufferData (GL_ELEMENT_ARRAY_BUFFER, sizeof(ix), ix, 0);
	EndFrame ();
	CHECK (Draw (2, &in) && !memcmp (in.vb[0]->data, bytes, 16),
	       "a sub-update into a buffer named before the table grew lands");
	RG_DeleteVertexArrays (1, &vao);
	RG_DeleteBuffers (300, names);
	EndFrame ();
}

static void stale_name (void)
{
	GLuint vao[2], vb, ib, other;
	rgvinput_t in;
	unsigned short ix[3] = { 0, 1, 2 };
	Uint8 v[48] = { 0 };

	RG_GenVertexArrays (2, vao);
	RG_GenBuffers (1, &vb);
	RG_GenBuffers (1, &ib);
	RG_BindVertexArray (vao[0]);
	RG_BindBuffer (GL_ARRAY_BUFFER, vb);
	RG_BufferData (GL_ARRAY_BUFFER, sizeof(v), v, 0);
	RG_EnableVertexAttribArray (ATTR_POSITION, true);
	RG_VertexAttribPointer (ATTR_POSITION, 3, GL_FLOAT, GL_FALSE, false, 12, (void *) 0);
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, ib);
	RG_BufferData (GL_ELEMENT_ARRAY_BUFFER, sizeof(ix), ix, 0);
	/* Deleted while another VAO is bound; the name comes straight back. */
	RG_BindVertexArray (vao[1]);
	RG_DeleteBuffers (1, &vb);
	RG_GenBuffers (1, &other);
	CHECK (other == vb, "the free list hands the name back");
	RG_BindBuffer (GL_ARRAY_BUFFER, other);
	RG_BufferData (GL_ARRAY_BUFFER, 48, v, 0);
	RG_BindVertexArray (vao[0]);
	CHECK (!Draw (2, &in), "a VAO that named the deleted buffer does not draw from its successor");
	RG_DeleteVertexArrays (2, vao);
	RG_DeleteBuffers (1, &other);
	RG_DeleteBuffers (1, &ib);
	/* A name the null GL table made is not ours. */
	unhandled = 0;
	RG_BindVertexArray (7);
	CHECK (unhandled == 1 && !Draw (2, &in), "an untagged VAO name is unknown, its draws dropped");
	RG_BindVertexArray (0);
	EndFrame ();
}

typedef struct { float pos[3]; signed char n[4]; float st[2]; Uint8 w[4], ix[4]; } iqmv_t;

static void skeletal_layout (void)
{
	GLuint vao, vb, ib;
	rgvinput_t in;
	iqmv_t v[3];
	unsigned short ix[3] = { 0, 1, 2 };
	int i, seen = 0;

	memset (v, 0, sizeof(v));
	RG_GenVertexArrays (1, &vao);
	RG_GenBuffers (1, &vb);
	RG_GenBuffers (1, &ib);
	RG_BindVertexArray (vao);
	RG_BindBuffer (GL_ARRAY_BUFFER, vb);
	RG_BufferData (GL_ARRAY_BUFFER, sizeof(v), v, 0);
	/* gl_mesh.c's skeletal VAO, call for call */
	RG_EnableVertexAttribArray (0, true);
	RG_VertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, false, sizeof(iqmv_t), (void *) 0);
	RG_EnableVertexAttribArray (1, true);
	RG_VertexAttribPointer (1, 4, GL_BYTE, GL_TRUE, false, sizeof(iqmv_t), (void *) 12);
	RG_EnableVertexAttribArray (2, true);
	RG_VertexAttribPointer (2, 2, GL_FLOAT, GL_FALSE, false, sizeof(iqmv_t), (void *) 16);
	RG_EnableVertexAttribArray (3, true);
	RG_VertexAttribPointer (3, 4, GL_UNSIGNED_BYTE, GL_TRUE, false, sizeof(iqmv_t), (void *) 24);
	RG_EnableVertexAttribArray (4, true);
	RG_VertexAttribPointer (4, 4, GL_UNSIGNED_BYTE, GL_FALSE, true, sizeof(iqmv_t), (void *) 28);
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, ib);
	RG_BufferData (GL_ELEMENT_ARRAY_BUFFER, sizeof(ix), ix, 0);
	CHECK (Draw (2, &in), "the skeletal VAO draws");
	CHECK (in.layout.num_slots == 1 && in.const_slot < 0, "one slot, every standard input enabled: no constants");
	CHECK (in.layout.slot[0].pitch == 32, "iqmvert_t's 32-byte stride");
	for (i = 0; i < (int) in.layout.num_attrs; i++)
	{
		const rgvattr_t *a = &in.layout.attr[i];
		static const Uint32 fmt[5] = { SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, SDL_GPU_VERTEXELEMENTFORMAT_BYTE4_NORM,
			SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
			SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4 };
		static const Uint32 ofs[5] = { 0, 12, 16, 24, 28 };

		if (a->location > 4)
			continue;
		seen |= 1 << a->location;
		CHECK (a->format == fmt[a->location], "each skeletal input's SDL_GPU format");
		CHECK (a->offset == ofs[a->location] && a->slot == 0, "each skeletal input's offset in the one slot");
	}
	CHECK (seen == 0x1F, "all five skeletal inputs");
	RG_DeleteVertexArrays (1, &vao);
	RG_DeleteBuffers (1, &vb);
	RG_DeleteBuffers (1, &ib);
	EndFrame ();
}

/* #340 P6b: a stage's inputs past what the VAO and the standard constants
 * supply. */
static void feed_inputs (void)
{
	GLuint vao, vb, ib;
	rgvinput_t in;
	float v[9];
	unsigned short ix[3] = { 0, 1, 2 };
	Uint32 i, n0, seen = 0;

	memset (v, 0, sizeof(v));
	RG_GenVertexArrays (1, &vao);
	RG_GenBuffers (1, &vb);
	RG_GenBuffers (1, &ib);
	RG_BindVertexArray (vao);
	RG_BindBuffer (GL_ARRAY_BUFFER, vb);
	RG_BufferData (GL_ARRAY_BUFFER, sizeof(v), v, 0);
	RG_EnableVertexAttribArray (0, true);
	RG_VertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, false, 12, (void *) 0);
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, ib);
	RG_BufferData (GL_ELEMENT_ARRAY_BUFFER, sizeof(ix), ix, 0);
	CHECK (Draw (2, &in), "a position-only VAO draws");
	n0 = in.layout.num_attrs;
	CHECK (in.nconst == 3 && in.const_slot == 1, "texcoord, lmcoord and color are the standard constants");
	RG_Buf_FeedInputs (&in, 0, 0, 0);
	CHECK (in.layout.num_attrs == n0 && in.nconst == 3, "an empty mask feeds nothing");
	/* sshadow_alias_vert: 0 a_position, 3 a_weights, 4 a_indices (uvec4) */
	RG_Buf_FeedInputs (&in, 0x19, 0x10, 0);
	CHECK (in.layout.num_attrs == n0 + 1 && in.nconst == 4, "only location 4 was missing: one constant more");
	for (i = 0; i < in.layout.num_attrs; i++)
	{
		const rgvattr_t *a = &in.layout.attr[i];

		CHECK (!(seen & (1u << a->location)), "each location once");
		seen |= 1u << a->location;
		if (a->location == 4)
		{
			Uint32 u[4];

			memcpy (u, in.consts[3], sizeof(u));
			CHECK (a->format == SDL_GPU_VERTEXELEMENTFORMAT_UINT4 && a->slot == (Uint32) in.const_slot &&
			       a->offset == 48, "a_indices: a UINT4 constant, after the three standard ones");
			CHECK (u[0] == 0 && u[1] == 0 && u[2] == 0 && u[3] == 1, "GL's initial (0, 0, 0, 1)");
		}
	}
	CHECK (seen == 0x1F, "locations 0..4 all supplied");
	CHECK (in.layout.slot[in.const_slot].pitch == 64 && in.layout.slot[in.const_slot].instance,
	       "the constant slot holds four 16-byte constants, instance rate");
	/* A float input past the standard ones takes glVertexAttrib4f's value. */
	RG_VertexAttrib4f (6, 0.5f, 0.25f, 0.125f, 1.0f);
	RG_Buf_FeedInputs (&in, 0x40, 0, 0);
	CHECK (in.nconst == 5 && in.layout.attr[in.layout.num_attrs - 1].location == 6 &&
	       in.layout.attr[in.layout.num_attrs - 1].format == SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4 &&
	       in.consts[4][0] == 0.5f && in.consts[4][2] == 0.125f, "a float input: FLOAT4, its current value");
	/* A signed integer input: INT4. */
	RG_Buf_FeedInputs (&in, 0x80, 0, 0x80);
	CHECK (in.nconst == 6 && in.layout.attr[in.layout.num_attrs - 1].location == 7 &&
	       in.layout.attr[in.layout.num_attrs - 1].format == SDL_GPU_VERTEXELEMENTFORMAT_INT4, "an ivec input: INT4");
	RG_DeleteVertexArrays (1, &vao);
	RG_DeleteBuffers (1, &vb);
	RG_DeleteBuffers (1, &ib);
	EndFrame ();
}

static void storage (void)
{
	GLuint sb, other, n1, n2, n3;
	GLintptr o1 = 99, o2 = 99;
	Uint8 bytes[64], more[80];
	SDL_GPUBuffer *g, *g1;
	void *read;
	int i, f0, c0;

	for (i = 0; i < 64; i++) bytes[i] = (Uint8)(i * 3);
	for (i = 0; i < 80; i++) more[i] = (Uint8)(250 - i);
	RG_GenBuffers (1, &sb);
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, sb);
	RG_BufferData (GL_SHADER_STORAGE_BUFFER, 64, bytes, 0);
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, 0);
	CopyPass ();
	unhandled = 0;
	CHECK (!RG_Buf_Storage (4, false, &read) && !read && unhandled == 1,
	       "nothing bound at the point: no buffer, and counted");
	unhandled = 0;
	CHECK (!RG_Buf_Storage (4, true, &read) && !read && unhandled == 0,
	       "nothing bound at a point the draw provably does not read: no buffer, not counted (#520)");
	RG_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 4, sb);
	g = RG_Buf_Storage (4, false, &read);
	CHECK (g && read, "a base bind is what the draw's slot gets");
	CHECK (RG_Buf_Storage (4, true, &read) == g && read, "an excused slot still gets a bound buffer");
	CHECK (g && (g->usage & SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ), "made with storage-read usage");
	CHECK (g && !memcmp (g->data, bytes, 64), "glBufferData through the storage target filled it");
	CHECK (!RG_Buf_Storage (3, false, &read), "the other points are untouched");
	unhandled = 0;
	RG_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 4, sb, 16, 32);
	CHECK (!RG_Buf_Storage (4, false, &read) && unhandled == 1,
	       "a range at a non-zero offset is refused, not bound whole from 0");
	CHECK (!RG_Buf_Storage (4, true, &read) && unhandled == 2,
	       "unbound_ok excuses nothing bound only: a refused range is still counted (#520)");
	RG_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 4, sb, 0, 32);
	CHECK (RG_Buf_Storage (4, false, &read) == g, "a range at offset 0 binds the buffer");
	RG_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 4, sb, 0, 128);
	CHECK (!RG_Buf_Storage (4, false, &read), "a range past the buffer is refused");
	RG_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 4, sb);
	RG_BindBufferBase (GL_UNIFORM_BUFFER, 4, 0);
	CHECK (RG_Buf_Storage (4, false, &read) == g, "a uniform-target bind leaves the storage point alone");

	/* the hazard: a recorded draw read it in the open segment */
	f0 = flushes;
	RG_Buf_StampRead (read);
	draws++;
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, sb);
	RG_BufferSubData (GL_SHADER_STORAGE_BUFFER, 0, 16, more);
	CHECK (flushes == f0 + 1, "a storage upload a recorded draw reads ends the segment first");

	/* GL deletes a buffer out of every binding point */
	RG_DeleteBuffers (1, &sb);
	CHECK (!RG_Buf_Storage (4, false, &read), "a deleted buffer leaves its binding point");
	/* and the name, handed straight back out, is not read through the point */
	RG_GenBuffers (1, &other);
	CHECK (other == sb, "the free list hands the name back");
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, other);
	RG_BufferData (GL_SHADER_STORAGE_BUFFER, 64, bytes, 0);
	CHECK (!RG_Buf_Storage (4, false, &read), "the point does not read the buffer that inherited the name");
	RG_DeleteBuffers (1, &other);
	EndFrame ();

	/* GL_Upload: a buffer per upload, at offset 0 */
	RG_Upload (GL_SHADER_STORAGE_BUFFER, bytes, 64, &n1, &o1);
	RG_Upload (GL_SHADER_STORAGE_BUFFER, more, 80, &n2, &o2);
	CHECK (n1 && n2 && n1 != n2, "two uploads in a frame, two buffers");
	CHECK (o1 == 0 && o2 == 0, "every upload at offset 0");
	RG_BindBufferRange (GL_SHADER_STORAGE_BUFFER, 0, n1, o1, 64);
	g1 = RG_Buf_Storage (0, false, &read);
	CopyPass ();
	CHECK (g1 && !memcmp (g1->data, bytes, 64), "the upload is in its buffer");
	CHECK (g1 && (g1->usage & SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ), "a stream buffer is storage too");
	EndFrame ();
	c0 = g1 ? g1->cycles : 0;
	RG_Upload (GL_SHADER_STORAGE_BUFFER, more, 80, &n3, &o1);
	CHECK (n3 == n1, "the next frame's first upload reuses the first buffer");
	CopyPass ();
	CHECK (g1 && g1->cycles == c0 + 1 && !memcmp (g1->data, more, 80),
	       "reused with cycling on: the last frame's draws keep their bytes");
	unhandled = 0;
	RG_Upload (GL_UNIFORM_BUFFER, bytes, 64, &n3, &o1);
	CHECK (n3 == 0 && unhandled == 1, "uniform data is not streamed under -gpu");
	RG_BindBufferBase (GL_SHADER_STORAGE_BUFFER, 0, 0);
	EndFrame ();
}

/* RG_Buf_Bufferless (#340 P4e): RG_DrawArrays draws only from a VAO this
 * backend made with no attribute enabled -- bloom's empty VAO. */
static void bufferless (void)
{
	GLuint	vao[2];

	unhandled = 0;
	RG_BindVertexArray (0);
	CHECK (!RG_Buf_Bufferless () && unhandled == 1, "VAO 0: GL core draws nothing, counted");
	RG_BindVertexArray (7);
	CHECK (!RG_Buf_Bufferless (), "a name SDL_GPU never made: refused");
	RG_GenVertexArrays (2, vao);
	RG_BindVertexArray (vao[0]);
	CHECK (RG_Buf_Bufferless (), "an empty VAO: drawn");
	RG_EnableVertexAttribArray (ATTR_TEXCOORD, true);
	unhandled = 0;
	CHECK (!RG_Buf_Bufferless () && unhandled == 1, "a VAO with an array enabled: refused, counted");
	RG_EnableVertexAttribArray (ATTR_TEXCOORD, false);
	CHECK (RG_Buf_Bufferless (), "enabled then disabled again: drawn");
	RG_BindVertexArray (vao[1]);
	RG_EnableVertexAttribArray (15, true);
	CHECK (!RG_Buf_Bufferless (), "the last attribute location counts too");
	RG_BindVertexArray (0);
	RG_DeleteVertexArrays (2, vao);
	RG_BindVertexArray (vao[0]);
	CHECK (!RG_Buf_Bufferless (), "a deleted VAO: refused");
	RG_BindVertexArray (0);
}

/* #340 P5a-2: every buffer a compute pass can read and write and an indirect
 * draw read; an element buffer without VERTEX (SDL syncs a copy for the first
 * usage alone); GL_DRAW_INDIRECT_BUFFER shadowed; glGetBufferSubData. */
#define GL_DRAW_INDIRECT_BUFFER 0x8F3F
static void compute_usage (void)
{
	const Uint32	compute = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
				  SDL_GPU_BUFFERUSAGE_INDIRECT | SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
				  SDL_GPU_BUFFERUSAGE_INDEX;
	static const unsigned char sub[4] = { 0xAA, 0xBB, 0xCC, 0xDD };
	GLuint		vao, b[4];
	unsigned char	bytes[64], got[64];
	int		i, k0;
	SDL_GPUBuffer	*arr, *ele, *ind, *sto;

	for (i = 0; i < 64; i++)
		bytes[i] = (unsigned char)(i * 7 + 1);
	RG_GenVertexArrays (1, &vao);
	RG_BindVertexArray (vao);
	RG_GenBuffers (4, b);
	RG_BindBuffer (GL_ARRAY_BUFFER, b[0]);
	k0 = nmade;
	RG_BufferData (GL_ARRAY_BUFFER, 64, bytes, 0);
	arr = made[k0];
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, b[1]);
	RG_BufferData (GL_ELEMENT_ARRAY_BUFFER, 64, bytes, 0);
	ele = made[k0 + 1];
	RG_BindBuffer (GL_DRAW_INDIRECT_BUFFER, b[2]);
	RG_BufferData (GL_DRAW_INDIRECT_BUFFER, 64, bytes, 0);
	ind = made[k0 + 2];
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, b[3]);
	RG_BufferData (GL_SHADER_STORAGE_BUFFER, 64, bytes, 0);
	sto = made[k0 + 3];
	CHECK (nmade == k0 + 4, "each glBufferData made its buffer, the indirect one through its own target");
	CHECK ((arr->usage & compute) == compute && (arr->usage & SDL_GPU_BUFFERUSAGE_VERTEX),
	       "an array buffer: vertex, index, storage, compute read and write, indirect");
	CHECK ((ele->usage & compute) == compute && !(ele->usage & SDL_GPU_BUFFERUSAGE_VERTEX),
	       "an element buffer: everything but vertex, so SDL returns it to INDEX after a copy");
	CHECK ((sto->usage & compute) == compute, "a storage buffer: compute read and write, indirect");
	CHECK ((ind->usage & (compute & ~SDL_GPU_BUFFERUSAGE_INDEX)) == (compute & ~SDL_GPU_BUFFERUSAGE_INDEX) &&
	       !(ind->usage & (SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_INDEX)),
	       "an indirect buffer: compute read and write and indirect, neither vertex nor index, so SDL "
	       "returns it to INDIRECT after the compute pass that counts into it (#340 P5c)");
	CopyPass ();
	CHECK (!memcmp (ind->data, bytes, 64), "glBufferData through GL_DRAW_INDIRECT_BUFFER filled it");

	/* a respecify through a target that wants other usage makes it again */
	k0 = nmade;
	RG_BindBuffer (GL_ARRAY_BUFFER, b[1]);
	RG_BufferData (GL_ARRAY_BUFFER, 64, bytes, 0);
	CHECK (nmade == k0 + 1 && (made[k0]->usage & SDL_GPU_BUFFERUSAGE_VERTEX),
	       "an element buffer respecified as an array buffer is made again, with VERTEX");
	RG_BindBuffer (GL_ARRAY_BUFFER, b[0]);
	RG_BufferData (GL_ARRAY_BUFFER, 64, bytes, 0);
	CHECK (nmade == k0 + 1, "the same size through the same target reuses the buffer");

	/* readback: what was queued lands first */
	readbacks = 0;
	memset (got, 0, sizeof(got));
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, b[3]);
	RG_BufferSubData (GL_SHADER_STORAGE_BUFFER, 8, 4, sub);
	CHECK (RG_ReadBuffer (GL_SHADER_STORAGE_BUFFER, 8, 8, got) && readbacks == 1,
	       "glGetBufferSubData reads back through rg_frame.c");
	CHECK (got[0] == 0xAA && got[3] == 0xDD && got[4] == bytes[12], "the queued sub-update is in what is read");
	unhandled = 0;
	CHECK (!RG_ReadBuffer (GL_SHADER_STORAGE_BUFFER, 60, 8, got) && unhandled == 1 && readbacks == 1,
	       "a read past the buffer reads nothing, counted");
	CHECK (RG_ReadBuffer (GL_DRAW_INDIRECT_BUFFER, 0, 4, got) && got[0] == bytes[0],
	       "the indirect binding is shadowed for a read");
	RG_DeleteBuffers (1, &b[2]);
	unhandled = 0;
	CHECK (!RG_ReadBuffer (GL_DRAW_INDIRECT_BUFFER, 0, 4, got) && unhandled == 1,
	       "a deleted buffer leaves GL_DRAW_INDIRECT_BUFFER");
	{
		GLuint	again;

		RG_GenBuffers (1, &again);
		CHECK (again == b[2], "the free list hands the name back");
		RG_BindBuffer (GL_ARRAY_BUFFER, again);
		RG_BufferData (GL_ARRAY_BUFFER, 64, bytes, 0);
		unhandled = 0;
		CHECK (!RG_ReadBuffer (GL_DRAW_INDIRECT_BUFFER, 0, 4, got) && unhandled == 1,
		       "GL_DRAW_INDIRECT_BUFFER does not read the buffer that inherited the name");
		RG_DeleteBuffers (1, &again);
	}
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, 0);
	RG_BindBuffer (GL_ARRAY_BUFFER, 0);
	RG_BindVertexArray (0);
	RG_DeleteBuffers (2, b);
	RG_DeleteBuffers (1, &b[3]);
	RG_DeleteVertexArrays (1, &vao);
	EndFrame ();
}

/* #340 P5c: the indirect draw's buffer, an element buffer's usage, and the
 * asynchronous readback's region. */
static void indirect_draw (void)
{
	GLuint		vao, b[4];
	unsigned char	bytes[64];
	rgvinput_t	in;
	void		*read;
	SDL_GPUBuffer	*got, *ind, *ele;
	int		k0, f0;

	memset (bytes, 7, sizeof(bytes));
	RG_GenVertexArrays (1, &vao);
	RG_BindVertexArray (vao);
	RG_GenBuffers (4, b);
	unhandled = 0;
	CHECK (!RG_Buf_Indirect (0, 20, &read) && unhandled == 1 && !read,
	       "nothing bound to GL_DRAW_INDIRECT_BUFFER: no buffer, counted");
	k0 = nmade;
	RG_BindBuffer (GL_DRAW_INDIRECT_BUFFER, b[0]);
	RG_BufferData (GL_DRAW_INDIRECT_BUFFER, 64, bytes, 0);
	ind = made[k0];
	unhandled = 0;
	got = RG_Buf_Indirect (40, 20, &read);
	CHECK (got == ind && read && unhandled == 0, "a command inside the bound indirect buffer");
	CHECK (!RG_Buf_Indirect (48, 20, &read) && unhandled == 1, "a command past the end: refused, counted");
	CHECK (!RG_Buf_Indirect (2, 20, &read) && unhandled == 2, "an unaligned command: refused, counted");
	CHECK (!RG_Buf_Indirect (-4, 20, &read) && unhandled == 3, "a negative offset: refused, counted");
	/* the read stamp: an upload into it after a draw read it ends the segment */
	CopyPass ();
	got = RG_Buf_Indirect (0, 20, &read);
	RG_Buf_StampRead (read);
	draws++;
	f0 = flushes;
	RG_BufferSubData (GL_DRAW_INDIRECT_BUFFER, 0, 4, bytes);
	CHECK (flushes == f0 + 1, "an upload into an indirect buffer a recorded draw reads ends the segment");
	/* one made through the storage target and drawn from: noted */
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, b[1]);
	RG_BufferData (GL_SHADER_STORAGE_BUFFER, 64, bytes, 0);
	RG_BindBuffer (GL_DRAW_INDIRECT_BUFFER, b[1]);
	unhandled = 0;
	CHECK (RG_Buf_Indirect (0, 20, &read) && unhandled == 1,
	       "an indirect draw from a buffer made through another target is noted (read unsynchronised)");
	/* an indexed draw reports its element buffer's usage */
	k0 = nmade;
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, b[2]);
	RG_BufferData (GL_ELEMENT_ARRAY_BUFFER, 64, bytes, 0);
	ele = made[k0];
	CopyPass ();
	CHECK (RG_Buf_ForDraw (4, &in) && in.ib == ele && in.ib_usage == ele->usage &&
	       !(in.ib_usage & SDL_GPU_BUFFERUSAGE_VERTEX), "the draw reports the element buffer's usage");
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, b[3]);
	RG_BufferData (GL_SHADER_STORAGE_BUFFER, 64, bytes, 0);
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, b[3]);
	CopyPass ();
	CHECK (RG_Buf_ForDraw (4, &in) && (in.ib_usage & SDL_GPU_BUFFERUSAGE_VERTEX),
	       "an element buffer made through the storage target reports its vertex usage");
	/* the asynchronous read */
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, b[1]);
	tickets = 0;
	CHECK (RG_ReadBufferAsync (GL_SHADER_STORAGE_BUFFER, 8, 32) == 1 && asked.offset == 8 && asked.size == 32 &&
	       asked.buffer == made[k0 - 1], "RG_ReadBufferAsync asks rg_frame.c for the bound buffer's region");
	unhandled = 0;
	CHECK (RG_ReadBufferAsync (GL_SHADER_STORAGE_BUFFER, 40, 32) == 0 && unhandled == 1 && tickets == 1,
	       "a read past the buffer: no ticket, counted, nothing asked");
	CHECK (RG_ReadBufferAsync (GL_SHADER_STORAGE_BUFFER, 0, 0) == 0 && tickets == 1, "an empty read asks nothing");
	RG_BindBuffer (GL_SHADER_STORAGE_BUFFER, 0);
	RG_BindBuffer (GL_DRAW_INDIRECT_BUFFER, 0);
	RG_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	RG_BindVertexArray (0);
	RG_DeleteBuffers (4, b);
	RG_DeleteVertexArrays (1, &vao);
	EndFrame ();
}

int main (void)
{
	RG_Buf_Init ();
	binding_rules ();
	uploads_and_hazard ();
	table_growth ();
	stale_name ();
	skeletal_layout ();
	feed_inputs ();
	storage ();
	bufferless ();
	compute_usage ();
	indirect_draw ();
	pending_snapshots ();
	RG_Buf_Shutdown ();
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def types_block():
    h = INTERNAL.read_text()
    a = h.index("#define RG_MAX_VBUFS")
    b = h.index("} rgvlayout_t;") + len("} rgvlayout_t;")
    c = h.index("typedef struct {\n\trgvlayout_t\tlayout;")
    d = h.index("} rgvinput_t;") + len("} rgvinput_t;")
    decl = re.findall(r"^(?:qboolean|void|Uint32|SDL_GPUBuffer\s*\*)\s*RG_Buf_\w+\s*\([^;]*\);", h, re.M)
    return h[a:b] + "\n" + h[c:d] + "\n" + "\n".join(decl) + "\n"


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    with tempfile.TemporaryDirectory() as td:
        t = Path(td)
        (t / "quakedef.h").write_text(QUAKEDEF)
        (t / "rg_internal.h").write_text(RG_INTERNAL % {
            "formats": ", ".join("SDL_GPU_VERTEXELEMENTFORMAT_" + f for f in FORMATS),
            "types": types_block()})
        attrs = re.findall(r"#define\s+(ATTR_\w+)\s+(\d+)", SHADER_H.read_text())
        (t / "gl_shader.h").write_text("".join("#define %s %s\n" % a for a in attrs))
        (t / "harness.c").write_text(HARNESS)
        # Its own quoted includes would find the real headers beside it.
        shutil.copy2(SRC, t / "rg_buffer.c")
        exe = t / "h"
        r = subprocess.run([cc, "-std=gnu99", "-Wall", "-Werror=implicit-function-declaration",
                            "-DUSE_SDL_GPU", "-I", td, "-o", str(exe), str(t / "harness.c"), str(t / "rg_buffer.c")],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: rg_buffer.c does not build against the harness:\n" + r.stderr[-3000:])
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: rg_buffer.c's shadow disagrees with GL:\n" + (r.stdout + r.stderr)[-3000:])
    print("PASS rg_buffer.c's buffer and vertex-array shadow keeps GL's binding rules, uploads, the "
          "segment hazard, table growth and name reuse (#340 P2d), the skeletal layout, storage "
          "binding points and the upload stream (#340 P2e), compute and indirect usage, element "
          "buffers without VERTEX, the indirect binding and glGetBufferSubData (#340 P5a-2), indirect buffers "
          "without VERTEX or INDEX, the indirect draw's command and the asynchronous read (#340 P5c)")


if __name__ == "__main__":
    main()
