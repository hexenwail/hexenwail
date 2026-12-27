/* SPDX-License-Identifier: GPL-2.0-or-later
 * Replay clocks, clipboard ownership, child environment, the animation callback
 * boundary and native throttling against the pre-port client. */
#include <assert.h>
#include <stdarg.h>
#include <time.h>
#include "sdl_inc.h"
#include "quakedef.h"
#include "sys_sdl.h"

static time_t fixed_time(time_t *out) { if (out) *out = 946684799; return 946684799; }
#define time fixed_time
#ifdef WEBQUAKE
#define __EMSCRIPTEN__
static void (*frame)(void);
void emscripten_set_main_loop(void (*callback)(void), int fps, int simulate)
{
	printf("animation %d %d\n", fps, simulate);
	frame = callback;
}
#endif
#ifdef ORIGINAL
#include "original_sys_sdl.inc"
#else
#include "sys_sdl.c"
#endif
#undef time

qboolean isDedicated, block_drawing, scr_skipupdate;
cvar_t sys_ticrate, host_maxfps;
static int focused, minimized, vsync, fail_init;
static Uint64 ticks, increment = 250000;
static const char *clipboard;
static char zone[MAXCMDLINE];
static int allocation;

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	printf("log %u ", flags);
	va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
}
void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
	puts("!"); exit(7);
}
Uint64 SDL_GetTicksNS(void) { ticks += increment; return ticks; }
void SDL_Delay(Uint32 ms) { printf("delay %u\n", ms); ticks += (Uint64)ms * 1000000; }
int SDL_GetVersion(void) { return SDL_VERSIONNUM(3, 123, 45); }
bool SDL_SetAppMetadata(const char *name, const char *version, const char *id)
{
	assert(!strcmp(version, HW_BASE_VERSION));
	printf("metadata %s HW_BASE_VERSION %s\n", name, id);
	return true;
}
bool SDL_Init(SDL_InitFlags flags) { printf("init %u\n", flags); return !fail_init; }
void SDL_Quit(void) { puts("quit"); }
const char *SDL_GetError(void) { return "driver error"; }
char *SDL_GetClipboardText(void) { return clipboard ? strdup(clipboard) : NULL; }
void SDL_free(void *ptr) { printf("free %d\n", ptr != NULL); free(ptr); }
void *Z_Malloc(int size, int id)
{
	assert(size > 0 && size <= MAXCMDLINE && id == Z_MAINZONE);
	allocation = size;
	memset(zone, '*', sizeof(zone));
	return zone;
}
size_t q_strlcpy(char *dst, const char *src, size_t size)
{
	size_t n = strlen(src);
	memcpy(dst, src, size - 1); dst[size - 1] = 0;
	return n;
}
static const char *environment(const char *name)
{
	const char *value = getenv(name);
	return value ? value : "-";
}
bool SDL_OpenURL(const char *url)
{
	printf("opening %s %s %s\n", url, environment("TEST_PLAYER"), environment("TEST_SYSTEM"));
	return !strcmp(url, "ok");
}
void IN_SendKeyEvents(void) { puts("pump"); }
qboolean VID_HasMouseOrInputFocus(void) { puts("focus"); return focused; }
qboolean VID_IsMinimized(void) { puts("minimized"); return minimized; }
int VID_MenuGetVSync(void) { puts("vsync"); return vsync; }
void Host_Frame(float dt) { printf("frame %.9g %llu %d\n", dt, (unsigned long long)ticks, scr_skipupdate); }

static void paste(const char *s)
{
	allocation = 0;
	clipboard = s;
	char *data = Sys_GetClipboardData();
	assert(data == (allocation ? zone : NULL));
	printf("paste %d %s\n", allocation, data ? data : "-");
}

int main(int argc, char **argv)
{
	fail_init = argc > 1;
	Sys_CheckSDL(); isDedicated = 1; Sys_CheckSDL(); isDedicated = 0;
	Sys_SDLInit();
	char buf[20], text[301];
	printf("date %s\n", Sys_DateTimeString(NULL));
	assert(Sys_DateTimeString(buf) == buf);
	printf("caller %s\n", buf);
	paste(NULL); paste(""); paste("paste me");
	memset(text, 'x', sizeof(text));
	for (int n = 300; n >= 254; n -= n > 256 ? 44 : 1) { text[n] = 0; paste(text); }
	setenv("HEXENWAIL_LAUNCHER_ENV", " TEST_PLAYER  TEST_SYSTEM TEST_PLAYER", 1);
	setenv("HEXENWAIL_ORIG_TEST_PLAYER", "old", 1);
	unsetenv("HEXENWAIL_ORIG_TEST_SYSTEM");
	setenv("TEST_PLAYER", "launcher", 1); setenv("TEST_SYSTEM", "system", 1);
	Sys_OpenURL("ok"); Sys_OpenURL("fail");
	printf("after %s %s\n", environment("TEST_PLAYER"), environment("TEST_SYSTEM"));
	Sys_Sleep(0x100000002UL);
#ifdef WEBQUAKE
	Sys_MainLoop();
#else
	void (*frame)(void) = Sys_MainFrame;
	mainloop_oldtime = Sys_DoubleTime();
#endif
	focused = 1; frame();
	focused = 0; frame();
	minimized = 1; frame();
	minimized = 0; focused = 1; block_drawing = 1; scr_skipupdate = 0; frame();
	block_drawing = 0; frame(); /* caller, not the frame scheduler, clears skip */
	scr_skipupdate = 0;
	ticks += 800000000; frame();
	host_maxfps.value = 125; frame();
	vsync = 1;
	for (int n = 0; n < 35; n++) frame();
	increment = 3000000; frame();
	isDedicated = 1; sys_ticrate.value = 0.008f; frame();
	ticks += 800000000; frame();
	Sys_SDLShutdown();
	return 0;
}
