/*
 * gl_vidsdl.c -- SDL GL vid component
 * Select window size and mode and init SDL in GL mode.
 *
 * Changed 7/11/04 by S.A.
 * - Fixed fullscreen opengl mode, window sizes
 * - Options are now: -fullscreen, -height, -width, -bpp
 * - The "-mode" option has been removed
 *
 * Changed 7/01/06 by O.S
 * - Added video modes enumeration via SDL
 * - Added video mode changing on the fly.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
 * Copyright (C) 2005-2016  O.Sezer <sezero@users.sourceforge.net>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */
/* gl_shader.c -- GLSL shader manager
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/* Frozen desktop loader. The live video adapter is included before this;
 * redirect just the calls made by the diagnostic and differential harness. */
#define GL_OpenLibrary Reference_OpenLibrary
#define GL_Init_Functions Reference_Init_Functions
#define GL_LoadFunctionPointers Reference_LoadFunctionPointers
#define VID_GLUnusable Reference_GLUnusable

#if defined(GL_DLSYM) && !defined(USE_GLES)
/* GL 4.3 or newer, by the "major.minor" GL_VERSION starts with. */
static qboolean GL_VersionIs43 (int major, int minor)
{
	return major > 4 || (major == 4 && minor >= 3);
}
#endif

#ifdef USE_SDL_GPU
/* Why the context VID_SetMode just made cannot run the GL renderer, or NULL.
 *
 * #833: on Windows with no OpenGL driver for the adapter (Microsoft Basic
 * Display Adapter, a driver installed without its OpenGL ICD, a remote
 * session), WGL has no accelerated pixel format.  SDL then takes a generic
 * one, finds no wglCreateContextAttribsARB, and hands back the GL 1.1 GDI
 * context as a success.  glGetString resolves from opengl32.dll's exports;
 * the first GL 1.2+ entry point, glCompressedTexImage2D, cannot.  Nothing on
 * the engine's side makes that context run GL 4.3, so it is caught here,
 * while SDL_GPU can still take the window. */
static const char *VID_GLUnusable (char *why, size_t size)
{
	glGetString_f	getstring;
	const char	*version, *renderer;
	int		major, minor;

	if (!glcontext)
	{
		q_snprintf (why, size, "no OpenGL 4.3 context (%s)", SDL_GetError ());
		return why;
	}
	getstring = (glGetString_f) SDL_GL_GetProcAddress ("glGetString");
	version = getstring ? (const char *) getstring (GL_VERSION) : NULL;
	if (version && sscanf (version, "%d.%d", &major, &minor) == 2 && GL_VersionIs43 (major, minor))
		return NULL;
	renderer = getstring ? (const char *) getstring (GL_RENDERER) : NULL;
	q_snprintf (why, size, "the OpenGL context is %s on %s, and 4.3 is required",
		    version ? version : "of unknown version", renderer ? renderer : "an unknown renderer");
	return why;
}

#endif
#ifdef GL_DLSYM
static qboolean GL_OpenLibrary (const char *name)
{
	/* SDL3 returns bool -- true on success.  SDL2 returned int, -1 on
	 * failure, and a bool is never -1: the old test read every failed
	 * load as a success and made the basedir retry below unreachable. */
	bool	ret;
	char	gl_liblocal[MAX_OSPATH];

	ret = SDL_GL_LoadLibrary(name);

	if (!ret)
	{
		// In case of user-specified gl library, look for it under the
		// installation directory, too: the user may forget providing
		// a valid path information. In that case, make sure it doesnt
		// contain any path information and exists in our own basedir,
		// then try loading it
		if (name != NULL &&
		    FIND_FIRST_DIRSEP(name) == NULL && !HAS_DRIVE_SPEC(name))
		{
			FS_MakePath_BUF (FS_BASEDIR, NULL, gl_liblocal, MAX_OSPATH, name);
			if (! (Sys_FileType(gl_liblocal) & FS_ENT_FILE))
				return false;

			Con_SafePrintf ("WARNING: Could not load OpenGL library %s. Trying %s.\n",
					name, gl_liblocal);

			ret = SDL_GL_LoadLibrary(gl_liblocal);
			if (!ret)
				return false;

			Con_Diagf (GL, "OpenGL loader: %s\n", gl_liblocal);
			return true;
		}

		return false;
	}

	Con_Diagf (GL, "OpenGL loader: %s\n", name ? name : "SDL default");

	return true;
}
#endif	/* GL_DLSYM */


#if defined(GL_DLSYM) && !defined(USE_GLES)
static void GL_Init_Functions (void)
{
	int major, minor;

	/* Windows exports only GL 1.1 from opengl32.dll. Identify the actual
	 * context before looking up anything that needs driver dispatch (#833).
	 * GL_MAJOR_VERSION and the GLSL string aren't legal on a 1.1 context. */
	gl_version = gl_vendor = gl_renderer = "(unknown)";
	if (!glcontext || SDL_GL_GetCurrentContext() != glcontext)
		GL_ContextError ("The OpenGL context is not current.");
	glGetString_fp = (glGetString_f) SDL_GL_GetProcAddress("glGetString");
	if (!glGetString_fp)
		GL_ContextError ("glGetString not found in GL library");
	GL_LogContext ();
	if (sscanf (gl_version, "%d.%d", &major, &minor) != 2)
		GL_ContextError ("Could not determine the desktop OpenGL version.");
	if (!GL_VersionIs43 (major, minor))
		GL_ContextError ("The OpenGL context is too old.");

	/* GL_ResetFunctions clears the table on vid_restart. Only glGetString
	 * has already been resolved for this context. */
#define GL_FUNCTION(ret, func, params)					\
    do {								\
	if (!func##_fp)							\
		func##_fp = (func##_f) SDL_GL_GetProcAddress(#func);	\
	if (!func##_fp)							\
		GL_ContextError (#func " not found in GL library");	\
    } while (0);
#define GL_FUNCTION_OPT(ret, func, params)
#include "gl_func.h"
}
#endif	/* GL_DLSYM && !USE_GLES */
/* Program creation (R_Program_Create) is in gl_shader.c */
static void GL_LoadFunctionPointers (void)
{
	/* On desktop GL, dynamically load function pointers */
	/* load shader function pointers */
	glCreateShader_fp = (glCreateShader_f) SDL_GL_GetProcAddress("glCreateShader");
	glDeleteShader_fp = (glDeleteShader_f) SDL_GL_GetProcAddress("glDeleteShader");
	glShaderSource_fp = (glShaderSource_f) SDL_GL_GetProcAddress("glShaderSource");
	glCompileShader_fp = (glCompileShader_f) SDL_GL_GetProcAddress("glCompileShader");
	glGetShaderiv_fp = (glGetShaderiv_f) SDL_GL_GetProcAddress("glGetShaderiv");
	glGetShaderInfoLog_fp = (glGetShaderInfoLog_f) SDL_GL_GetProcAddress("glGetShaderInfoLog");
	glCreateProgram_fp = (glCreateProgram_f) SDL_GL_GetProcAddress("glCreateProgram");
	glDeleteProgram_fp = (glDeleteProgram_f) SDL_GL_GetProcAddress("glDeleteProgram");
	glAttachShader_fp = (glAttachShader_f) SDL_GL_GetProcAddress("glAttachShader");
	glLinkProgram_fp = (glLinkProgram_f) SDL_GL_GetProcAddress("glLinkProgram");
	glUseProgram_fp = (glUseProgram_f) SDL_GL_GetProcAddress("glUseProgram");
	glGetProgramiv_fp = (glGetProgramiv_f) SDL_GL_GetProcAddress("glGetProgramiv");
	glGetProgramInfoLog_fp = (glGetProgramInfoLog_f) SDL_GL_GetProcAddress("glGetProgramInfoLog");
	glGetUniformLocation_fp = (glGetUniformLocation_f) SDL_GL_GetProcAddress("glGetUniformLocation");
	glUniform1i_fp = (glUniform1i_f) SDL_GL_GetProcAddress("glUniform1i");
	glBindAttribLocation_fp = (glBindAttribLocation_f) SDL_GL_GetProcAddress("glBindAttribLocation");

	/* VBO/VAO functions */
	glGenBuffers_fp = (glGenBuffers_f) SDL_GL_GetProcAddress("glGenBuffers");
	glDeleteBuffers_fp = (glDeleteBuffers_f) SDL_GL_GetProcAddress("glDeleteBuffers");
	glBindBuffer_fp = (glBindBuffer_f) SDL_GL_GetProcAddress("glBindBuffer");
	glBufferData_fp = (glBufferData_f) SDL_GL_GetProcAddress("glBufferData");
	glBufferSubData_fp = (glBufferSubData_f) SDL_GL_GetProcAddress("glBufferSubData");
	glGetBufferSubData_fp = (glGetBufferSubData_f) SDL_GL_GetProcAddress("glGetBufferSubData");
	glGenVertexArrays_fp = (glGenVertexArrays_f) SDL_GL_GetProcAddress("glGenVertexArrays");
	glDeleteVertexArrays_fp = (glDeleteVertexArrays_f) SDL_GL_GetProcAddress("glDeleteVertexArrays");
	glBindVertexArray_fp = (glBindVertexArray_f) SDL_GL_GetProcAddress("glBindVertexArray");
	glVertexAttribPointer_fp = (glVertexAttribPointer_f) SDL_GL_GetProcAddress("glVertexAttribPointer");
	glEnableVertexAttribArray_fp = (glEnableVertexAttribArray_f) SDL_GL_GetProcAddress("glEnableVertexAttribArray");
	glDisableVertexAttribArray_fp = (glDisableVertexAttribArray_f) SDL_GL_GetProcAddress("glDisableVertexAttribArray");
	glVertexAttrib4f_fp = (glVertexAttrib4f_f) SDL_GL_GetProcAddress("glVertexAttrib4f");
	glDrawArrays_fp = (glDrawArrays_f) SDL_GL_GetProcAddress("glDrawArrays");
	glDrawElements_fp = (glDrawElements_f) SDL_GL_GetProcAddress("glDrawElements");

	/* Instancing functions (GL 3.1 / ES 3.0) */
	glDrawElementsInstanced_fp = (glDrawElementsInstanced_f) SDL_GL_GetProcAddress("glDrawElementsInstanced");
	glVertexAttribDivisor_fp = (glVertexAttribDivisor_f) SDL_GL_GetProcAddress("glVertexAttribDivisor");
	glVertexAttribIPointer_fp = (glVertexAttribIPointer_f) SDL_GL_GetProcAddress("glVertexAttribIPointer");

	/* Separate vertex attribute bindings (GL 4.3 / ARB_vertex_attrib_binding)
	 * — used by the streaming immediate-mode emulator (uhexen2-y1v5). */
	glVertexAttribFormat_fp = (glVertexAttribFormat_f) SDL_GL_GetProcAddress("glVertexAttribFormat");
	glVertexAttribBinding_fp = (glVertexAttribBinding_f) SDL_GL_GetProcAddress("glVertexAttribBinding");
	glBindVertexBuffer_fp = (glBindVertexBuffer_f) SDL_GL_GetProcAddress("glBindVertexBuffer");

	/* UBO functions (GL 3.1 / ES 3.0) */
	glGetUniformBlockIndex_fp = (glGetUniformBlockIndex_f) SDL_GL_GetProcAddress("glGetUniformBlockIndex");
	glUniformBlockBinding_fp = (glUniformBlockBinding_f) SDL_GL_GetProcAddress("glUniformBlockBinding");
	glGetActiveUniformBlockiv_fp = (glGetActiveUniformBlockiv_f) SDL_GL_GetProcAddress("glGetActiveUniformBlockiv");
	glBindBufferRange_fp = (glBindBufferRange_f) SDL_GL_GetProcAddress("glBindBufferRange");


	/* Compute shader + indirect draw (GL 4.3) */
	glDispatchCompute_fp = (glDispatchCompute_f) SDL_GL_GetProcAddress("glDispatchCompute");
	glMemoryBarrier_fp = (glMemoryBarrier_f) SDL_GL_GetProcAddress("glMemoryBarrier");
	glMultiDrawElementsIndirect_fp = (glMultiDrawElementsIndirect_f) SDL_GL_GetProcAddress("glMultiDrawElementsIndirect");
	glDrawElementsIndirect_fp = (glDrawElementsIndirect_f) SDL_GL_GetProcAddress("glDrawElementsIndirect");

	/* Dynamic-light cube shadow maps (gl_shadow.c, #97).  Optional: the
	 * maps turn themselves off without them. */
	glFramebufferTextureLayer_fp = (glFramebufferTextureLayer_f) SDL_GL_GetProcAddress("glFramebufferTextureLayer");
	glMultiDrawElements_fp = (glMultiDrawElements_f) SDL_GL_GetProcAddress("glMultiDrawElements");

	/* Image load/store + immutable storage (GL 4.2) — Hi-Z (uhexen2-xd87) */
	glBindImageTexture_fp = (glBindImageTexture_f) SDL_GL_GetProcAddress("glBindImageTexture");
	glTexStorage2D_fp = (glTexStorage2D_f) SDL_GL_GetProcAddress("glTexStorage2D");

	/* SSBO functions (GL 4.3 core) */
	glBindBufferBase_fp = (glBindBufferBase_f) SDL_GL_GetProcAddress("glBindBufferBase");

	/* Per-sample fragment shading (GL 4.0) — vid_fsaamode */
	glMinSampleShading_fp = (glMinSampleShading_f) SDL_GL_GetProcAddress("glMinSampleShading");

	/* Per-buffer blending + MRT (GL 4.0) */
	glBlendFunci_fp = (glBlendFunci_f) SDL_GL_GetProcAddress("glBlendFunci");
	glDrawBuffers_fp = (glDrawBuffers_f) SDL_GL_GetProcAddress("glDrawBuffers");
	glClearBufferfv_fp = (glClearBufferfv_f) SDL_GL_GetProcAddress("glClearBufferfv");

	/* GL_ARB_clip_control (core 4.5) — reversed-Z. Optional; null on
	 * older drivers, in which case GL_Init keeps the standard depth
	 * pipeline. */
	glClipControl_fp = (glClipControl_f) SDL_GL_GetProcAddress("glClipControl");

	/* Timer queries (GL 3.3 / GL_ARB_timer_query) */
	glGenQueries_fp = (glGenQueries_f) SDL_GL_GetProcAddress("glGenQueries");
	glDeleteQueries_fp = (glDeleteQueries_f) SDL_GL_GetProcAddress("glDeleteQueries");
	glQueryCounter_fp = (glQueryCounter_f) SDL_GL_GetProcAddress("glQueryCounter");
	glGetQueryObjectui64v_fp = (glGetQueryObjectui64v_f) SDL_GL_GetProcAddress("glGetQueryObjectui64v");
	glGetQueryObjectiv_fp = (glGetQueryObjectiv_f) SDL_GL_GetProcAddress("glGetQueryObjectiv");

	/* Streaming buffer ring (gl_buffer.c) — uhexen2-8pc2.
	 * GL_ARB_buffer_storage (4.4) for persistent-mapped host buffers,
	 * GL_ARB_sync (3.2) for fence-based ring sync, GL_ARB_multi_bind
	 * (4.4) for atomic multi-SSBO bind.  Each is optional; the ring
	 * adapts based on which entry points resolved (probed in GL_Init). */
	glBufferStorage_fp = (glBufferStorage_f) SDL_GL_GetProcAddress("glBufferStorage");
	glMapBufferRange_fp = (glMapBufferRange_f) SDL_GL_GetProcAddress("glMapBufferRange");
	glUnmapBuffer_fp = (glUnmapBuffer_f) SDL_GL_GetProcAddress("glUnmapBuffer");
	glFenceSync_fp = (glFenceSync_f) SDL_GL_GetProcAddress("glFenceSync");
	glDeleteSync_fp = (glDeleteSync_f) SDL_GL_GetProcAddress("glDeleteSync");
	glClientWaitSync_fp = (glClientWaitSync_f) SDL_GL_GetProcAddress("glClientWaitSync");
	glWaitSync_fp = (glWaitSync_f) SDL_GL_GetProcAddress("glWaitSync");
	glBindBuffersRange_fp = (glBindBuffersRange_f) SDL_GL_GetProcAddress("glBindBuffersRange");

	if (!glCreateShader_fp || !glShaderSource_fp || !glCompileShader_fp ||
	    !glCreateProgram_fp || !glAttachShader_fp || !glLinkProgram_fp ||
	    !glUseProgram_fp || !glGetUniformLocation_fp || !glUniform1i_fp)
	{
		GL_ContextError ("Required GL 4.3 shader functions not found");
	}
	/* GL 4.3 debug output — logs errors to console/qconsole.log before GPU hang */
	glDebugMessageCallback_fp = (glDebugMessageCallback_f)
		SDL_GL_GetProcAddress("glDebugMessageCallback");
}

static void Reference_ActiveTexture (void)
{
	glActiveTexture_fp = (glActiveTexture_f) SDL_GL_GetProcAddress("glActiveTexture");
	if (!glActiveTexture_fp)
		GL_ContextError ("glActiveTexture not found in GL library");
}

static bool Reference_Framebuffers (void)
{
		/* On desktop GL, dynamically load function pointers */
		glGenFramebuffers_fp = (glGenFramebuffers_f) SDL_GL_GetProcAddress("glGenFramebuffers");
		glDeleteFramebuffers_fp = (glDeleteFramebuffers_f) SDL_GL_GetProcAddress("glDeleteFramebuffers");
		glBindFramebuffer_fp = (glBindFramebuffer_f) SDL_GL_GetProcAddress("glBindFramebuffer");
		glFramebufferTexture2D_fp = (glFramebufferTexture2D_f) SDL_GL_GetProcAddress("glFramebufferTexture2D");
		glFramebufferRenderbuffer_fp = (glFramebufferRenderbuffer_f) SDL_GL_GetProcAddress("glFramebufferRenderbuffer");
		glCheckFramebufferStatus_fp = (glCheckFramebufferStatus_f) SDL_GL_GetProcAddress("glCheckFramebufferStatus");
		glGenRenderbuffers_fp = (glGenRenderbuffers_f) SDL_GL_GetProcAddress("glGenRenderbuffers");
		glDeleteRenderbuffers_fp = (glDeleteRenderbuffers_f) SDL_GL_GetProcAddress("glDeleteRenderbuffers");
		glBindRenderbuffer_fp = (glBindRenderbuffer_f) SDL_GL_GetProcAddress("glBindRenderbuffer");
		glRenderbufferStorage_fp = (glRenderbufferStorage_f) SDL_GL_GetProcAddress("glRenderbufferStorage");
		glRenderbufferStorageMultisample_fp = (glRenderbufferStorageMultisample_f) SDL_GL_GetProcAddress("glRenderbufferStorageMultisample");
		glTexImage2DMultisample_fp = (glTexImage2DMultisample_f) SDL_GL_GetProcAddress("glTexImage2DMultisample");
		glBlitFramebuffer_fp = (glBlitFramebuffer_f) SDL_GL_GetProcAddress("glBlitFramebuffer");

		if (!glGenFramebuffers_fp || !glDeleteFramebuffers_fp ||
		    !glBindFramebuffer_fp || !glFramebufferTexture2D_fp ||
		    !glFramebufferRenderbuffer_fp || !glCheckFramebufferStatus_fp ||
		    !glGenRenderbuffers_fp || !glDeleteRenderbuffers_fp ||
		    !glBindRenderbuffer_fp || !glRenderbufferStorage_fp)
		{
			return false;
		}

		/* GL functions loaded at runtime */
		glTexImage3D_fp = (glTexImage3D_f) SDL_GL_GetProcAddress("glTexImage3D");
	return true;
}

static void Reference_Cache (SDL_FunctionPointer *out)
{
	struct { rp_binary_fn binary; rp_get_binary_fn get_binary; rp_parameter_fn parameter; } rp_cache;
	rp_cache.binary = (rp_binary_fn) SDL_GL_GetProcAddress ("glProgramBinary");
	rp_cache.get_binary = (rp_get_binary_fn) SDL_GL_GetProcAddress ("glGetProgramBinary");
	rp_cache.parameter = (rp_parameter_fn) SDL_GL_GetProcAddress ("glProgramParameteri");
	out[0] = (SDL_FunctionPointer) rp_cache.binary;
	out[1] = (SDL_FunctionPointer) rp_cache.get_binary;
	out[2] = (SDL_FunctionPointer) rp_cache.parameter;
}

static SDL_FunctionPointer Reference_Threads (void)
{
	typedef void (APIENTRY *threads_fn)(GLuint);
	threads_fn set_threads = NULL;

	{
		if (SDL_GL_ExtensionSupported ("GL_KHR_parallel_shader_compile"))
			set_threads = (threads_fn) SDL_GL_GetProcAddress ("glMaxShaderCompilerThreadsKHR");
		if (!set_threads && SDL_GL_ExtensionSupported ("GL_ARB_parallel_shader_compile"))
			set_threads = (threads_fn) SDL_GL_GetProcAddress ("glMaxShaderCompilerThreadsARB");
	}
	return (SDL_FunctionPointer)set_threads;
}
