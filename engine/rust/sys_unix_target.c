/* SPDX-License-Identifier: GPL-2.0-or-later
 * Unix ABI for sys_unix.rs: platform structs/macros, C varargs, web events.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "quakedef.h"
#ifndef SERVERONLY
#include "sys_sdl.h"
#include "snd_sys.h"
#endif
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

cvar_t sys_nostdout = {"sys_nostdout", "0", CVAR_NONE};
#if defined(H2W)
int devlog;
#elif defined(SERVERONLY)
qboolean isDedicated = true;
float HW_UnixTicrate (void) { return sys_ticrate.value; }
#else
qboolean isDedicated;
cvar_t sys_throttle = {"sys_throttle", "0.02", CVAR_ARCHIVE};
#endif

/* Build-time facts that cannot be inferred from the Rust target. */
const char *const HW_UnixPlatform = PLATFORM_STRING;
const double HW_UnixEngine = ENGINE_VERSION;
const int HW_UnixDemo =
#ifdef DEMOBUILD
	1;
#else
	0;
#endif
#ifdef H2W
const char *const HW_UnixVersion = HOT_VERSION_STR;
const char *const HW_UnixRelease = HOT_VERSION_REL_DATE;
#else
const char *const HW_UnixVersion = HW_VERSION;
const int HW_UnixOptions = 0
#ifndef DEMOBUILD
#ifdef H2MP
	| 1
#else
	| 2
#endif
#endif
#ifndef SERVERONLY
#ifdef GLQUAKE
	| 4
#endif
#ifndef _NO_SOUND
#if SOUND_NUMDRIVERS
	| 8
#endif
#if HAVE_SDL_SOUND
	| 16
#endif
#endif
#endif
	;
#endif

#if DO_USERDIRS
#include <pwd.h>
static const char *Unix_Home (void)
{
	struct passwd *pw = getpwuid(getuid());
	if (!pw) perror("getpwuid");
	return pw ? pw->pw_dir : NULL;
}
#endif
const char *(*const HW_UnixHome)(void) =
#if DO_USERDIRS
	Unix_Home;
#else
	NULL;
#endif

/* mode_t, struct stat and time_t differ even between Unix targets. */
int HW_UnixMkdir (const char *path) { return mkdir(path, 0777); }
int HW_UnixErrno (void) { return errno; }
const int HW_UnixExist = EEXIST, HW_UnixIntr = EINTR, HW_UnixAgain = EAGAIN;

int HW_UnixStat (const char *path, int64_t *size, int64_t *modified)
{
	struct stat st;
	if (stat(path, &st) != 0)
		return -1;
	if (size) *size = st.st_size;
	if (modified) *modified = st.st_mtime;
	return S_ISREG(st.st_mode) ? FS_ENT_FILE : S_ISDIR(st.st_mode) ? FS_ENT_DIRECTORY : FS_ENT_NONE;
}

void HW_UnixUtime (const char *path, int64_t modified)
{
	struct utimbuf stamp = {time(NULL), (time_t)modified};
	utime(path, &stamp);
}

DIR *HW_UnixOpenDir (const char *path) { return opendir(path); }
const char *HW_UnixReadDir (DIR *dir)
{
	struct dirent *entry = readdir(dir);
	return entry ? entry->d_name : NULL;
}
void HW_UnixCloseDir (DIR *dir) { closedir(dir); }
int HW_UnixMatch (const char *pattern, const char *name) { return fnmatch(pattern, name, FNM_PATHNAME); }

int HW_UnixReady (void)
{
	fd_set set;
	struct timeval timeout = {0, 0};
	FD_ZERO(&set);
	FD_SET(0, &set);
	return select(1, &set, NULL, NULL, &timeout);
}

FILE *HW_UnixStdout (void) { return stdout; }
FILE *HW_UnixStderr (void) { return stderr; }
int HW_UnixSilent (void) { return sys_nostdout.integer; }

#ifdef SERVERONLY
void HW_UnixTime (int64_t *sec, int *usec)
{
	struct timeval tp;
	gettimeofday(&tp, NULL);
	*sec = tp.tv_sec;
	*usec = tp.tv_usec;
}

void HW_UnixLocalTime (int fields[6])
{
	time_t now = time(NULL);
	struct tm *t = localtime(&now);
	fields[0] = t->tm_mon;
	fields[1] = t->tm_mday;
	fields[2] = t->tm_year;
	fields[3] = t->tm_hour;
	fields[4] = t->tm_min;
	fields[5] = t->tm_sec;
}
#elif id386 && !defined(GLQUAKE)
#include <sys/mman.h>
static int Unix_Protect (unsigned long addr, unsigned long len)
{
	return mprotect((void *) addr, len, PROT_WRITE | PROT_READ | PROT_EXEC);
}
void HW_UnixWriteable (unsigned long, unsigned long, unsigned long, int (*)(unsigned long, unsigned long));
void Sys_MakeCodeWriteable (unsigned long addr, unsigned long len)
{
#if defined(__QNX__) || defined(__QNXNTO__)
	unsigned long page = 1;
#else
	unsigned long page = sysconf(_SC_PAGESIZE);
#endif
	HW_UnixWriteable(addr, len, page, Unix_Protect);
}
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
static void Unix_WebFatal (const char *text)
{
	emscripten_cancel_main_loop();
	EM_ASM({
		const message = UTF8ToString($0);
		dispatchEvent(new CustomEvent('hexenwailquit', { detail: { kind: 'fatal', message } }));
		if (globalThis.HexenwailBoot && typeof globalThis.HexenwailBoot.onQuit === 'function') {
			globalThis.HexenwailBoot.onQuit({ kind: 'fatal', message });
		}
	}, text);
}

static void Unix_WebQuit (void)
{
	emscripten_cancel_main_loop();
	/* The in-game MODS menu may have switched directories since launch. */
	EM_ASM({
		const gamedir = UTF8ToString($0);
		dispatchEvent(new CustomEvent('hexenwailquit', { detail: { kind: 'quit', gamedir } }));
		if (globalThis.HexenwailBoot && typeof globalThis.HexenwailBoot.onQuit === 'function') {
			globalThis.HexenwailBoot.onQuit({ kind: 'quit', gamedir });
		}
	}, fs_gamedir_nopath);
}
void (*const HW_UnixWebQuit)(void) = Unix_WebQuit;
void (*const HW_UnixWebFatal)(const char *) = Unix_WebFatal;
#elif !defined(SERVERONLY)
void (*const HW_UnixWebQuit)(void) = NULL;
void (*const HW_UnixWebFatal)(const char *) = NULL;
#endif

FUNC_NORETURN void HW_UnixFatal (const char *text);
void Sys_Error (const char *error, ...)
{
	va_list ap;
	char text[MAX_PRINTMSG];
	va_start(ap, error);
	q_vsnprintf(text, sizeof(text), error, ap);
	va_end(ap);
	HW_UnixFatal(text);
}

#ifdef __wasm__
int HW_UnixMain (int argc, char **argv);
int main (int argc, char **argv)
{
	int status = HW_UnixMain(argc, argv);
	/* emscripten_set_main_loop simulates an infinite loop by throwing. */
	Sys_MainLoop();
	return status;
}
#endif
