/* SPDX-License-Identifier: GPL-2.0-or-later
 * Windows SDK layout checks and CRT boundaries for sys_win.rs.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "quakedef.h"
#ifndef SERVERONLY
#include "winquake.h"
const char *const HW_WinErrorTitle = ENGINE_NAME " Error";
#endif
#include "sys_target.h"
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

int HW_WinPattern (wchar_t *dst, const wchar_t *path, const char *pattern)
{
	return _snwprintf (dst, MAX_PATH, L"%s/%hs", path, pattern);
}

#if !defined(SERVERONLY) && id386 && !defined(GLQUAKE)
void Sys_MakeCodeWriteable (unsigned long startaddr, unsigned long length)
{
	DWORD	flOldProtect;
	if (!VirtualProtect((LPVOID)startaddr, length, PAGE_EXECUTE_READWRITE, &flOldProtect))
		Sys_Error("Protection change failed\n");
}
#endif	/* id386, !GLQUAKE */
