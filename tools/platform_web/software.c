/* SPDX-License-Identifier: GPL-2.0-or-later
 * Stand in for SDL and GLES at the driver ABI. Record the same effects from
 * the old C backend and the production Rust backend + its actual C bridges. */
#include <assert.h>
#include <stdarg.h>
#include <GLES3/gl3.h>
#include "sdl_inc.h"
#include "quakedef.h"
#include "d_local.h"
#define __EMSCRIPTEN__
#ifdef ORIGINAL
#include "original_web_canvas_gl2.inc"
#include "original_vid_soft_web.inc"
#else
#include "web_canvas_gl2.c"
#include "vid_soft_web.c"
#endif

byte *r_warpbuffer, *d_viewbuffer, *host_colormap = globalcolormap;
long host_colormapsize = sizeof(globalcolormap);
cvar_t gl_fullbrights = {"gl_fullbrights", "1", CVAR_ARCHIVE};
short *d_pzbuffer;
int screenwidth, glwidth, glheight;
qboolean r_dowarp;
static int error, pw, ph, points_w, points_h;
static unsigned next_id = 1;
static SDL_WindowFlags flags;
static const char *argument;
static xcommand_t command;
static short hunk[1280 * 960 + 512];

static unsigned digest(const void *bytes, size_t size)
{
	const byte *p = bytes;
	unsigned hash = 0;
	if (p) for (size_t i = 0; i < size; ++i) hash = hash * 31 + p[i];
	return hash;
}
void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
	puts("!"); exit(7);
}
void CON_Printf(unsigned mask, const char *fmt, ...)
{
	va_list ap;
	printf("log %u ", mask);
	va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
}
int q_snprintf(char *buf, size_t n, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt); int result = vsnprintf(buf, n, fmt, ap); va_end(ap);
	return result;
}
void Cvar_RegisterVariable(cvar_t *v) { printf("cvar %s %s\n", v->name, v->string); v->integer = atoi(v->string); }
void Cvar_SetValueQuick(cvar_t *v, float value) { printf("set %s %g\n", v->name, value); v->integer = (int)value; }
void Cmd_AddCommand(const char *name, xcommand_t fn) { printf("command %s\n", name); command = fn; }
int Cmd_Argc(void) { return argument ? 2 : 1; }
const char *Cmd_Argv(int index) { assert(index == 1); return argument; }
void R_SoftWebInitCvars(void) { puts("renderer cvars"); }
void IN_DeactivateMouse(void) { puts("deactivate"); }
void IN_ReactivateMouse(void) { puts("reactivate"); }
int D_SurfaceCacheForRes(int w, int h) { printf("cache %d %d %d\n", w, h, in_mode_set); return 512; }
void D_FlushCaches(void) { puts("flush"); }
void Hunk_FreeToHighMark(int m) { printf("release %d\n", m); }
int Hunk_HighMark(void) { return 1234; }
void *Hunk_HighAllocName(int n, const char *name)
{
	assert((size_t)n <= sizeof(hunk)); printf("alloc %d %s\n", n, name); return hunk;
}
void D_InitCaches(void *p, int size) { printf("cache start %td size %d\n", (byte *)p - (byte *)hunk, size); }
void *__real_realloc(void *, size_t);
void *__wrap_realloc(void *p, size_t n)
{
	printf("framebuffer %d %zu\n", !!p, n);
	return error == 7 ? NULL : __real_realloc(p, n);
}

const char *SDL_GetError(void) { return "driver failure"; }
bool SDL_GL_SetAttribute(SDL_GLAttr attr, int value) { printf("attr %d %d\n", attr, value); return true; }
SDL_InitFlags SDL_WasInit(SDL_InitFlags f) { return error == 1 ? 0 : f; }
bool SDL_InitSubSystem(SDL_InitFlags f) { printf("init %u\n", f); return error != 1; }
SDL_Window *SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags f)
{
	printf("window %s %d %d %llu\n", title, w, h, (unsigned long long)f);
	return error == 2 ? NULL : (SDL_Window *)&vid;
}
void SDL_DestroyWindow(SDL_Window *win) { assert(win == (SDL_Window *)&vid); puts("destroy window"); }
SDL_GLContext SDL_GL_CreateContext(SDL_Window *win) { puts("context"); return error == 3 ? NULL : (SDL_GLContext)win; }
bool SDL_GL_DestroyContext(SDL_GLContext ctx) { assert(ctx == (SDL_GLContext)&vid); puts("destroy context"); return true; }
bool SDL_GL_SwapWindow(SDL_Window *win) { assert(win == VID_GetWindow()); puts("swap"); return true; }
bool SDL_GetWindowSizeInPixels(SDL_Window *win, int *w, int *h) { *w = pw; *h = ph; return true; }
bool SDL_GetWindowSize(SDL_Window *win, int *w, int *h) { *w = points_w; *h = points_h; return true; }
bool SDL_SetWindowSize(SDL_Window *win, int w, int h)
{
	printf("resize %d %d\n", w, h); points_w = w; points_h = h; pw = 2*w; ph = 2*h; return true;
}
bool SDL_SyncWindow(SDL_Window *win) { puts("sync"); return true; }
SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *win) { return flags; }
bool SDL_SetWindowTitle(SDL_Window *win, const char *title) { printf("title %s\n", title); return true; }

void glDisable(GLenum cap) { printf("disable %x\n", cap); }
void glPixelStorei(GLenum p, GLint v) { printf("store %x %d\n", p, v); }
GLuint glCreateShader(GLenum type) { printf("shader %x\n", type); return next_id++; }
void glShaderSource(GLuint s, GLsizei count, const GLchar *const *src, const GLint *length)
{
	assert(count == 1 && !length); printf("source %u %s\n", s, *src);
}
void glCompileShader(GLuint s) { printf("compile %u\n", s); }
void glGetShaderiv(GLuint s, GLenum p, GLint *v) { assert(p == GL_COMPILE_STATUS); *v = s + 3 != (unsigned)error; }
void glGetShaderInfoLog(GLuint s, GLsizei n, GLsizei *len, GLchar *log) { snprintf(log, n, "bad shader %u", s); }
GLuint glCreateProgram(void) { puts("program"); return next_id++; }
void glAttachShader(GLuint p, GLuint s) { printf("attach %u %u\n", p, s); }
void glLinkProgram(GLuint p) { printf("link %u\n", p); }
void glDeleteShader(GLuint s) { printf("delete shader %u\n", s); }
void glGetProgramiv(GLuint id, GLenum p, GLint *v) { assert(p == GL_LINK_STATUS); *v = error != 6; }
void glGetProgramInfoLog(GLuint p, GLsizei n, GLsizei *len, GLchar *log) { snprintf(log, n, "bad program %u", p); }
GLint glGetUniformLocation(GLuint p, const GLchar *name) { printf("uniform %u %s\n", p, name); return next_id++; }
void glGenVertexArrays(GLsizei count, GLuint *ids) { assert(count == 1); *ids = next_id++; }
void glGenTextures(GLsizei count, GLuint *ids) { assert(count == 1); *ids = next_id++; }
void glBindTexture(GLenum target, GLuint id) { printf("texture %x %u\n", target, id); }
void glTexParameteri(GLenum target, GLenum p, GLint v) { printf("param %x %x %x\n", target, p, v); }
void glTexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border,
                  GLenum fmt, GLenum ty, const void *pixels)
{
	printf("image %x %d %x %d %d %d %x %x %x\n", target, level, internal, w, h, border, fmt, ty,
	       digest(pixels, w*h*(fmt == GL_RGBA ? 4 : 1)));
}
void glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h,
                     GLenum fmt, GLenum ty, const void *pixels)
{
	printf("upload %x %d %d %d %d %d %x %x %x\n", target, level, x, y, w, h, fmt, ty,
	       digest(pixels, w*h*(fmt == GL_RGBA ? 4 : 1)));
}
void glDeleteTextures(GLsizei n, const GLuint *ids) { assert(n == 1); printf("delete texture %u\n", *ids); }
void glDeleteProgram(GLuint id) { printf("delete program %u\n", id); }
void glDeleteVertexArrays(GLsizei n, const GLuint *ids) { assert(n == 1); printf("delete vao %u\n", *ids); }
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { printf("viewport %d %d %d %d\n", x,y,w,h); }
void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { printf("clearcolor %g %g %g %g\n",r,g,b,a); }
void glClear(GLbitfield bits) { printf("clear %x\n", bits); }
void glUseProgram(GLuint p) { printf("use %u\n", p); }
void glUniform1i(GLint location, GLint value) { printf("int %d %d\n", location, value); }
void glUniform2f(GLint location, GLfloat x, GLfloat y) { printf("size %d %g %g\n", location,x,y); }
void glActiveTexture(GLenum unit) { printf("unit %x\n", unit); }
void glBindVertexArray(GLuint id) { printf("vao %u\n", id); }
void glDrawArrays(GLenum mode, GLint first, GLsizei count) { printf("draw %x %d %d\n", mode, first, count); }

static void present(void)
{
	float x, y;
	qboolean current = 0;
	VID_Update(NULL);
	assert(vid.buffer && vid.buffer == vid.conbuffer && vid.direct == vid.buffer);
	const char *name = VID_MenuGetResolution(&current);
	printf("mode %s %d %s %d %d %d %d %d %.9g %.9g %d %d %d\n", name, current, VID_MenuGetAspect(),
	       glwidth, glheight, vid.conwidth, vid.conheight, vid.rowbytes, vid.aspect, vid.guipixelaspect,
	       vid.recalc_refdef, in_mode_set, VID_MenuGetTexFilter());
	for (int i = -1; i < 3; ++i) {
		VID_PointerToFramebuffer((float)i * points_w/2, (float)i * points_h/2, &x, &y);
		printf("pointer %g %g\n", x, y);
	}
	vid.buffer[vid.width * vid.height - 1] = 99;
}

int main(int argc, char **argv)
{
	error = argc > 1 ? atoi(argv[1]) : 0;
	byte palette[768];
	for (int i = 0; i < 768; ++i) palette[i] = (byte)(73 * i);
	VID_SetWindowTitle("before"); Hexenwail_ResizeCanvas(320, 240); VID_Update(NULL);
	WebCanvas_SetPalette(palette);
	VID_Init(palette);
	if (error == 8) VID_UnlockBuffer();
	VID_SetWindowTitle(NULL); VID_SetWindowTitle(""); VID_SetWindowTitle("playing - ");
	VID_SetPalette(palette);
	palette[0] ^= 51; VID_ShiftPalette(palette);
	printf("tables %x %x\n", digest(d_8to16table,sizeof(d_8to16table)), digest(d_8to24table,sizeof(d_8to24table)));
	for (int i = 0; i < 4; i++) {
		flags = (SDL_WindowFlags[]){0, SDL_WINDOW_MINIMIZED, SDL_WINDOW_INPUT_FOCUS, SDL_WINDOW_MOUSE_FOCUS}[i];
		printf("window state %d %d\n", VID_HasMouseOrInputFocus(), VID_IsMinimized());
	}
	VID_HandlePause(true); VID_HandlePause(false);
	for (r_dowarp = 0; r_dowarp <= 1; ++r_dowarp) {
		VID_LockBuffer(); VID_LockBuffer();
		printf("lock %d %d\n", screenwidth, d_viewbuffer == vid.buffer);
		VID_UnlockBuffer(); VID_UnlockBuffer();
	}
	present(); command();
	Hexenwail_ResizeCanvas(-1, 480);
	int sizes[][2] = {{1366,1024}, {1024,768}, {900,550}, {512,768}, {320,240}, {1,1}, {320,240}};
	for (int i = 0; i < (int)SDL_arraysize(sizes); ++i) {
		Hexenwail_ResizeCanvas(sizes[i][0], sizes[i][1]); present();
	}
	pw = 2331; ph = 1427; present();
	VID_MenuAdjustAspect(1); VID_MenuAdjustTexFilter(); present();
	argument = "-123"; command(); present();
	VID_MenuAdjustResolution(-1); present();
	for (int i = 0; i < 12; ++i) { VID_MenuAdjustResolution(1); present(); }
	argument = "99"; command(); VID_MenuAdjustResolution(1); present();
	byte padded[] = {1,2,3,99,4,5,6,99};
	WebCanvas_SetSource(3, 2); WebCanvas_SetSource(3, 2);
	WebCanvas_Present(padded, 4, 10, 10, 1, 2, 8, 6);
	VID_Shutdown(); VID_Shutdown(); VID_Update(NULL);
	printf("down %d %d %d\n", !!VID_GetWindow(), !!vid.buffer, VID_HasMouseOrInputFocus());
	VID_Init(palette); present(); VID_Shutdown();
	return 0;
}
