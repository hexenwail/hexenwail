/* Desktop GL startup diagnostics (#833). Run the real loader and gl_func.h
 * table with a recording SDL resolver. Section GC drops the rest of the video
 * backend, so the test needs the headers but no driver, window or game data. */
#include <setjmp.h>
#include "gl_vidsdl.c"

static jmp_buf fatal;
static char log_text[2048], error_text[2048];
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
	size_t used = strlen (log_text);
	CHECK (!(flags & _PRINT_DEVEL));
	va_start (args, fmt);
	vsnprintf (log_text + used, sizeof(log_text) - used, fmt, args);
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
	log_text[0] = error_text[0] = 0;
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
	current = 0;
	Load ("4.6", "", "not current");
	puts ("PASS: desktop GL context and required entry point diagnostics");
	return 0;
}
