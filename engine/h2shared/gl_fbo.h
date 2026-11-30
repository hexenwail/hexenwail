/* gl_fbo.h -- framebuffer and renderbuffer objects, as a seam
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/* The post-process chain (gl_postprocess.c) renders into framebuffer objects
 * and blits between them.  These are those calls with GL's signatures, so
 * the chain names no GL entry point: the GL arm of each is the bare call it
 * replaced, so a GL build draws what it drew before, call for call.
 *
 * Under -gpu (#340 P4a-2) every arm is rg_target.c's: framebuffers and
 * renderbuffers keyed by the same GL names, on SDL_GPU textures, with GL's
 * binding rules and an honest glCheckFramebufferStatus -- what a render pass
 * cannot be begun on is incomplete, and the chain turns post-process off on
 * that.  R_BlitFramebuffer declines (false, counted in gpu_unrouted) a blit
 * SDL_GPU cannot make: a depth copy other than whole, 1:1 and between one
 * format, or with a multisampled side; a colour blit from a single-sample
 * renderbuffer; a multisampled colour blit other than a whole 1:1 resolve
 * into one format (#340 P6d: a resolve render pass).
 *
 * The layered attachment, the per-draw-buffer clear and multisampled
 * storage (#340 P6a) are seams with GL's signatures too, each GL arm the
 * bare call.  Since P6b the layer is rg_target.c's (one layer of a layered
 * texture as a depth attachment: the cube shadow maps' faces) and the clear's
 * GL_DEPTH rg_frame.c's; since P6c a colour draw buffer's clear is too (OIT's
 * MRT), and since P6d multisampled storage (a hidden texture with the
 * sample count, target usage only).  A colour layer counts itself in
 * gpu_unrouted and does nothing. */

#ifndef GL_FBO_H
#define GL_FBO_H

void	R_GenFramebuffers (GLsizei n, GLuint *fbos);
void	R_DeleteFramebuffers (GLsizei n, const GLuint *fbos);
/* GL_FRAMEBUFFER binds both the read and the draw target. */
void	R_BindFramebuffer (GLenum target, GLuint fbo);
void	R_FramebufferTexture2D (GLenum target, GLenum attachment, GLenum textarget,
				GLuint texture, GLint level);
void	R_FramebufferRenderbuffer (GLenum target, GLenum attachment, GLenum rbtarget,
				   GLuint renderbuffer);
GLenum	R_CheckFramebufferStatus (GLenum target);
/* The draw buffers of the framebuffer bound to GL_DRAW_FRAMEBUFFER. */
void	R_DrawBuffers (GLsizei n, const GLenum *bufs);
/* One layer of an array, cube or cube-array texture as the attachment. */
void	R_FramebufferTextureLayer (GLenum target, GLenum attachment, GLuint texture,
				   GLint level, GLint layer);
/* glClearBufferfv: GL_COLOR and a draw-buffer index, or GL_DEPTH and 0, of
 * the framebuffer bound to GL_DRAW_FRAMEBUFFER. */
void	R_ClearBufferfv (GLenum buffer, GLint drawbuffer, const GLfloat *value);

void	R_GenRenderbuffers (GLsizei n, GLuint *rbs);
void	R_DeleteRenderbuffers (GLsizei n, const GLuint *rbs);
void	R_BindRenderbuffer (GLenum target, GLuint rb);
void	R_RenderbufferStorage (GLenum target, GLenum internalformat,
			       GLsizei width, GLsizei height);
void	R_RenderbufferStorageMultisample (GLenum target, GLsizei samples, GLenum internalformat,
					  GLsizei width, GLsizei height);

/* glBlitFramebuffer from the bound read framebuffer to the bound draw
 * framebuffer.  False when the copy was not made: the GL arm always makes
 * it (GL reports a bad blit as an error, never here), the -gpu arm may
 * decline one it cannot do -- a caller that marks the result valid, as the
 * soft-particle depth snapshot does, tests this. */
qboolean R_BlitFramebuffer (GLint sx0, GLint sy0, GLint sx1, GLint sy1,
			    GLint dx0, GLint dy0, GLint dx1, GLint dy1,
			    GLbitfield mask, GLenum filter);

/* glGetIntegerv of GL_FRAMEBUFFER_BINDING / GL_DRAW_FRAMEBUFFER_BINDING /
 * GL_READ_FRAMEBUFFER_BINDING. */
GLuint	R_FramebufferBinding (GLenum pname);

/* glReadPixels from the bound read framebuffer, rows tightly packed
 * (GL_PACK_ALIGNMENT 1 for the call, the caller's restored after) and in
 * GL's order, bottom row first.  False when nothing was read: the GL arm
 * always reads.  The -gpu arm (#340 P7a, rg_target.c) reads colour
 * attachment 0 of an RGBA8 target as GL_RGBA / GL_UNSIGNED_BYTE, the pair
 * the screenshot and screenhash read on every tier, and declines (counted
 * in gpu_unrouted) any other pair, a renderbuffer, a framebuffer that is
 * not complete, or a rectangle not inside it.  The frame recorded so far
 * lands first, and the read waits for it. */
qboolean R_ReadPixels (GLint x, GLint y, GLsizei width, GLsizei height,
		       GLenum format, GLenum type, void *pixels);

#endif	/* GL_FBO_H */
