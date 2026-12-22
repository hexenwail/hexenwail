/* Desktop GL startup diagnostics (#833). Run the real loader and gl_func.h
 * table with a recording SDL resolver. Section GC drops the rest of the video
 * backend, so the test needs the headers but no driver, window or game data. */
#include <setjmp.h>
#include "gl_vidsdl.c"

static jmp_buf fatal;
static char log_text[2048], diagnostic_text[2048], error_text[2048];
static const char *version_text, *missing;
static int context, current, string_loads, compressed_loads;
static int vendor_queries, renderer_queries, version_queries;

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf (stderr, "FAIL line %d: %s\nLog: %s\nError: %s\n", \
			 __LINE__, #expr, log_text, error_text); \
		exit (1); \
	} \
} while (0)

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list args;
	char *text = flags & _PRINT_DEVEL ? diagnostic_text : log_text;
	size_t used = strlen (text);
	va_start (args, fmt);
	vsnprintf (text + used, sizeof(log_text) - used, fmt, args);
	va_end (args);
}

void Sys_Error (const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	vsnprintf (error_text, sizeof(error_text), fmt, args);
	va_end (args);
	longjmp (fatal, 1);
}

SDL_GLContext SDLCALL SDL_GL_GetCurrentContext (void)
{
	return current ? glcontext : NULL;
}

static const GLubyte *APIENTRY GetString (GLenum name)
{
	CHECK (current);
	switch (name)
	{
	case GL_VENDOR:   vendor_queries++;   return (const GLubyte *)"Test Vendor";
	case GL_RENDERER: renderer_queries++; return (const GLubyte *)"Test Renderer";
	case GL_VERSION:  version_queries++;  return (const GLubyte *)version_text;
	default: /* In particular no GL_SHADING_LANGUAGE_VERSION on GL 1.1. */
		fprintf (stderr, "unexpected glGetString query: %x\n", name);
		exit (1);
	}
}

static void UnexpectedCall (void)
{
	fprintf (stderr, "unexpected GL call during symbol lookup\n");
	exit (1);
}

static void CheckIdentity (const char *text)
{
	if (text == log_text)
	{
		CHECK (!strstr (text, "Test Vendor"));
		CHECK (strstr (diagnostic_text, "Test Vendor"));
	}
	else
		CHECK (strstr (text, "Test Vendor"));
	CHECK (strstr (text, "Test Renderer"));
	CHECK (strstr (text, version_text ? version_text : "(unknown)"));
}

SDL_FunctionPointer SDLCALL SDL_GL_GetProcAddress (const char *name)
{
	CHECK (current);
	if (!strcmp (name, "glGetString"))
	{
		string_loads++;
		return !strcmp (name, missing) ? NULL : (SDL_FunctionPointer)GetString;
	}
	if (!strcmp (name, "glCompressedTexImage2D"))
	{
		CheckIdentity (log_text); /* already logged before driver lookup */
		compressed_loads++;
	}
	return !strcmp (name, missing) ? NULL : UnexpectedCall;
}

static void Load (const char *version, const char *omit, const char *failure)
{
	GL_ResetFunctions (); /* as on vid_restart */
	version_text = version;
	missing = omit;
	log_text[0] = diagnostic_text[0] = error_text[0] = 0;
	string_loads = compressed_loads = 0;
	vendor_queries = renderer_queries = version_queries = 0;
	if (!setjmp (fatal))
	{
		GL_Init_Functions ();
		CHECK (!failure);
	}
	else
	{
		CHECK (failure && strstr (error_text, failure));
		CHECK (strstr (error_text, "4.3"));
		CHECK (strstr (error_text, "qconsole.log"));
	}
	CHECK (string_loads == current);
	if (current && strcmp (omit, "glGetString"))
	{
		CHECK (vendor_queries == 1 && renderer_queries == 1 && version_queries == 1);
		CheckIdentity (log_text);
		if (failure)
			CheckIdentity (error_text);
	}
	else
	{
		CHECK (!vendor_queries && !renderer_queries && !version_queries);
		CHECK (!strstr (error_text, "Test Renderer")); /* not the last context */
	}
}

#ifdef USE_SDL_GPU
/* The SDL_GPU stand-in for a context GL cannot run on (#833). */
const char *SDLCALL SDL_GetError (void)
{
	return "Test SDL error";
}

int q_snprintf (char *str, size_t size, const char *format, ...)
{
	va_list	args;
	int	n;

	va_start (args, format);
	n = vsnprintf (str, size, format, args);
	va_end (args);
	return n;
}

static void Unusable (const char *version, const char *omit, const char *expect)
{
	char		why[256];
	const char	*got;

	version_text = version;
	missing = omit;
	vendor_queries = renderer_queries = version_queries = 0;
	why[0] = 0;
	got = VID_GLUnusable (why, sizeof(why));
	if (!expect)
	{
		CHECK (!got);
		CHECK (!renderer_queries);	/* only GL_VERSION for a usable one */
		return;
	}
	CHECK (got == why);
	if (!strstr (why, expect))
	{
		fprintf (stderr, "FAIL: \"%s\" lacks \"%s\"\n", why, expect);
		exit (1);
	}
}

static void FallbackTests (void)
{
	/* What Windows hands back with no OpenGL driver: GDI Generic, GL 1.1. */
	Unusable ("1.1.0", "", "1.1.0 on Test Renderer");
	Unusable ("4.2.0 Test", "", "4.2.0 Test on Test Renderer, and 4.3 is required");
	Unusable ("4.3.0 Test", "", NULL);
	Unusable ("4.6 (Compatibility Profile) Test", "", NULL);
	Unusable ("5.0", "", NULL);
	Unusable (NULL, "", "unknown version");
	Unusable ("4.6", "glGetString", "unknown version on an unknown renderer");
	glcontext = NULL;
	Unusable ("4.6", "", "no OpenGL 4.3 context (Test SDL error)");
	glcontext = (SDL_GLContext)&context;

	/* Once per process, at startup, and never under -gllibrary: these are
	 * what bound VID_SetMode's GL -> SDL_GPU -> GL recursion. */
	vid_initialized = false;
	vid_gpu_tried = false;
	gl_library = NULL;
	CHECK (VID_GLFallbackAllowed ());
	vid_gpu_tried = true;
	CHECK (!VID_GLFallbackAllowed ());
	vid_gpu_tried = false;
	gl_library = "opengl32.dll";
	CHECK (!VID_GLFallbackAllowed ());
	gl_library = NULL;
	vid_initialized = true;
	CHECK (!VID_GLFallbackAllowed ());
	vid_initialized = false;
	puts ("PASS: OpenGL stands aside for SDL_GPU only when it cannot run GL 4.3");
}
#endif

int main (void)
{
	glcontext = (SDL_GLContext)&context;
	current = 1;
	Load ("4.3.0 Test", "", NULL);
	CHECK (compressed_loads == 1);
	Load ("4.6 (Compatibility Profile) Test", "glCompressedTexImage2D", "glCompressedTexImage2D");
	CHECK (compressed_loads == 1);
	Load ("1.1.0", "", "too old");
	CHECK (!compressed_loads);
	Load ("4.2 Test", "", "too old");
	Load (NULL, "", "version");
	Load ("4.6", "glGetString", "glGetString");
#ifdef USE_SDL_GPU
	FallbackTests ();
#endif
	current = 0;
	Load ("4.6", "", "not current");
	puts ("PASS: desktop GL context and required entry point diagnostics");
	return 0;
}
