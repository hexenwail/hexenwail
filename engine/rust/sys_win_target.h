/* SPDX-License-Identifier: GPL-2.0-or-later
 * C side of sys_win.rs. Included once by each target's Windows entry point.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#ifndef HW_SYS_WIN_TARGET_H
#define HW_SYS_WIN_TARGET_H

#include <windows.h>
#include <wchar.h>

COMPILE_TIME_ASSERT(win_paths, MAX_OSPATH == 260 && MAX_PATH == 260 && MAX_NUM_ARGVS == 50);
COMPILE_TIME_ASSERT(win_find, sizeof(WIN32_FIND_DATAW) == 592 &&
	offsetof(WIN32_FIND_DATAW, nFileSizeHigh) == 28 && offsetof(WIN32_FIND_DATAW, cFileName) == 44);
COMPILE_TIME_ASSERT(win_input, sizeof(INPUT_RECORD) == 20 &&
	offsetof(INPUT_RECORD, Event.KeyEvent.bKeyDown) == 4 &&
	offsetof(INPUT_RECORD, Event.KeyEvent.uChar.AsciiChar) == 14);
COMPILE_TIME_ASSERT(win_time, sizeof(SYSTEMTIME) == 16);

enum { WIN_CLIENT, WIN_H2DED, WIN_HWSV };
enum { WIN_RUN, WIN_EXIT, WIN_HELP };
int HW_WinStartup (quakeparms_t *p, int target, HINSTANCE previous, int argc, char **argv);
const char *HW_WinBasedir (quakeparms_t *p, char *line, int *option);
const char *HW_WinAllocate (quakeparms_t *p);
int HW_WinMkdir (const char *path, int crash, const char **error);
const char *HW_WinConsoleInput (const char **error);
void HW_WinPrintTerm (const char *text, int dedicated, int silent);
const char *HW_WinFatal (const char *text, int dedicated, void (*dialog)(const char *));
void HW_WinQuit (int dedicated);
int HW_WinPattern (wchar_t *dst, const wchar_t *path, const char *pattern);

static quakeparms_t parms;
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

#ifdef WIN_SERVER
/* The client gets these from sys_sdl.c. */
double HW_WinTime (void);
char *HW_WinDate (char *buf);
float HW_WinNextFrame (float ticrate, int (*wait)(long, long));

double Sys_DoubleTime (void)
{
	return HW_WinTime ();
}

char *Sys_DateTimeString (char *buf)
{
	return HW_WinDate (buf);
}

static void Win_ServerInit (int argc, char **argv, int *option)
{
	int action = HW_WinStartup (&parms, WIN_SERVER, NULL, argc, argv);
	PrintVersion ();
	if (action == WIN_HELP)
		PrintHelp (parms.argv[0]);
	if (action != WIN_RUN)
		exit (0);

	host_parms = &parms;
	Win_Check (HW_WinBasedir (&parms, NULL, option));
#ifndef WIN_WORLD_SERVER
	LOG_Init (&parms);
#endif
	Sys_Printf ("basedir is: %s\n", parms.basedir);
	Sys_Printf ("userdir is: %s\n", parms.userdir);
	COM_ValidateByteorder ();
	Win_Check (HW_WinAllocate (&parms));
}
#endif
#endif
