/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included by scripts/gl_loader_test.c. Section GC keeps only the live video
 * adapter under test. The C reference above replaces it in the other run. */
static int succeeds, loads, local_type, extensions;

bool SDLCALL SDL_GL_LoadLibrary (const char *name)
{
	printf ("open:%s\n", name ? name : "<default>");
	return ++loads == succeeds;
}

char *FS_MakePath_BUF (int base, int *error, char *buf, size_t size, const char *path)
{
	CHECK (base == FS_BASEDIR && !error && size == MAX_OSPATH);
	snprintf (buf, size, "basedir/%s", path);
	return buf;
}

int Sys_FileType (const char *path)
{
	printf ("stat:%s\n", path);
	return local_type;
}

bool SDLCALL SDL_GL_ExtensionSupported (const char *name)
{
	printf ("extension:%s\n", name);
	if (!strcmp (name, "GL_KHR_parallel_shader_compile"))
		return extensions & 1;
	CHECK (!strcmp (name, "GL_ARB_parallel_shader_compile"));
	return extensions & 2;
}

static void TryOpen (const char *name, int attempt, int type)
{
	succeeds = attempt;
	loads = 0;
	local_type = type;
	log_text[0] = diagnostic_text[0] = 0;
	printf ("opened:%d\n", GL_OpenLibrary (name));
}

static void Optional (const char *omit)
{
	SDL_FunctionPointer cache[3];
	GL_ResetFunctions ();
	glDebugMessageCallback_fp = NULL;
	missing = omit;
	printf ("omit:%s\n", omit);
	if (!setjmp (fatal))
	{
#ifdef REFERENCE
		Reference_ActiveTexture ();
#else
		if (!hw_gl_active_texture ())
			GL_ContextError ("glActiveTexture not found in GL library");
#endif
		GL_LoadFunctionPointers ();
#ifdef REFERENCE
		printf ("fbo:%d\n", Reference_Framebuffers ());
		Reference_Cache (cache);
#else
		printf ("fbo:%d\n", hw_gl_framebuffers ());
		hw_gl_cache (cache);
#endif
		printf ("cache:%d%d%d\n", !!cache[0], !!cache[1], !!cache[2]);
		for (extensions = 0; extensions < 4; extensions++)
#ifdef REFERENCE
			printf ("threads:%d\n", !!Reference_Threads ());
#else
			printf ("threads:%d\n", !!hw_gl_threads ());
#endif
	}
	/* Include partial state after failures, not just the resolver trace. */
	printf ("slots:%d", !!glDebugMessageCallback_fp);
#define GL_FUNCTION(ret, func, params)
#define GL_FUNCTION_OPT(ret, func, params) putchar (func##_fp ? '1' : '0');
#include "gl_func.h"
	putchar ('\n');
}

static void LoaderTests (void)
{
	TryOpen (NULL, 1, 0);
	TryOpen (NULL, 0, FS_ENT_FILE);
	TryOpen ("driver.so", 1, 0);
	TryOpen ("driver.so", 0, FS_ENT_DIRECTORY);
	TryOpen ("driver.so", 0, FS_ENT_FILE);
	TryOpen ("driver.so", 2, FS_ENT_FILE);
	TryOpen ("dir/driver.so", 2, FS_ENT_FILE);
	TryOpen ("C:driver.dll", 2, FS_ENT_FILE);
	TryOpen ("dir\\driver.dll", 2, FS_ENT_FILE);
	Load (" +4.03 (test)", "", NULL);
	Load ("4", "", "version");
	Load ("OpenGL ES 3.0", "", "version");
#define GL_FUNCTION(ret, func, params) Load ("4.3", #func, #func);
#define GL_FUNCTION_OPT(ret, func, params)
#include "gl_func.h"
	Load ("4.3", "", NULL);
	GL_Init_Functions (); /* only glGetString is re-resolved */
	Optional ("");
#define GL_FUNCTION(ret, func, params)
#define GL_FUNCTION_OPT(ret, func, params) Optional (#func);
#include "gl_func.h"
	Optional ("glDebugMessageCallback");
	Optional ("glProgramBinary");
	Optional ("glGetProgramBinary");
	Optional ("glProgramParameteri");
	Optional ("glMaxShaderCompilerThreadsKHR");
	Optional ("glMaxShaderCompilerThreadsARB");
}
