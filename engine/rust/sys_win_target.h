/* SPDX-License-Identifier: GPL-2.0-or-later
 * C side of sys_win.rs. Included once by each target's Windows adapter.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#ifndef HW_SYS_WIN_TARGET_H
#define HW_SYS_WIN_TARGET_H

#include <windows.h>
#include <wchar.h>
#include <sys/stat.h>

COMPILE_TIME_ASSERT(win_paths, MAX_OSPATH == 260 && MAX_PATH == 260 && MAX_NUM_ARGVS == 50);
COMPILE_TIME_ASSERT(win_find, sizeof(WIN32_FIND_DATAW) == 592 &&
	offsetof(WIN32_FIND_DATAW, nFileSizeHigh) == 28 && offsetof(WIN32_FIND_DATAW, cFileName) == 44);
COMPILE_TIME_ASSERT(win_input, sizeof(INPUT_RECORD) == 20 &&
	offsetof(INPUT_RECORD, Event.KeyEvent.bKeyDown) == 4 &&
	offsetof(INPUT_RECORD, Event.KeyEvent.uChar.AsciiChar) == 14);
COMPILE_TIME_ASSERT(win_time, sizeof(SYSTEMTIME) == 16);
COMPILE_TIME_ASSERT(win_stat64, sizeof(struct _stat64) == 56 &&
	offsetof(struct _stat64, st_mtime) == 40 && sizeof(((struct _stat64 *)0)->st_mtime) == 8);

int HW_WinMkdir (const char *path, int crash, const char **error);
const char *HW_WinConsoleInput (const char **error);
void HW_WinPrintTerm (const char *text, int dedicated, int silent);
const char *HW_WinFatal (const char *text, int dedicated, void (*dialog)(const char *));
void HW_WinQuit (int dedicated);
int HW_WinPattern (wchar_t *dst, const wchar_t *path, const char *pattern);

cvar_t sys_nostdout = {"sys_nostdout", "0", CVAR_NONE};

/* Do not jump or shut the host down across a Rust frame. */
static void Win_Check (const char *error)
{
	if (error)
		Sys_Error ("%s", error);
}

int HW_WinPattern (wchar_t *dst, const wchar_t *path, const char *pattern)
{
	return _snwprintf (dst, MAX_PATH, L"%s/%hs", path, pattern);
}

int Sys_mkdir (const char *path, qboolean crash)
{
	const char *error = NULL;
	int status = HW_WinMkdir (path, crash, &error);
	if (error)
		Sys_Error ("%s%s", error, path);
	return status;
}

const char *Sys_ConsoleInput (void)
{
	const char *error = NULL;
	const char *line = HW_WinConsoleInput (&error);
	Win_Check (error);
	return line;
}

void Sys_PrintTerm (const char *text)
{
	HW_WinPrintTerm (text, WIN_DEDICATED, sys_nostdout.integer);
}

void Sys_Error (const char *error, ...)
{
	va_list ap;
	char text[MAX_PRINTMSG];

	host_parms->errstate++;
	va_start (ap, error);
	q_vsnprintf (text, sizeof(text), error, ap);
	va_end (ap);

#ifdef WIN_WORLD_SERVER
	if (sv_logfile)
	{
		fprintf (sv_logfile, "\nFATAL ERROR: %s\n\n", text);
		fflush (sv_logfile);
	}
#else
	if (con_debuglog)
	{
		LOG_Print ("\nFATAL ERROR: ");
		LOG_Print (text);
		LOG_Print ("\n\n");
	}
	Host_Shutdown ();
#endif
	Win_Check (HW_WinFatal (text, WIN_DEDICATED, WIN_DIALOG));
	exit (1);
}

void Sys_Quit (void)
{
#ifndef WIN_WORLD_SERVER
	Host_Shutdown ();
#endif
	HW_WinQuit (WIN_DEDICATED);
	exit (0);
}
#endif
