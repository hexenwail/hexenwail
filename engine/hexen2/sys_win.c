/* sys_win.c -- Windows system interface code
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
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

#include "quakedef.h"
#include "winquake.h"
#include "sys_sdl.h"
#include "debuglog.h"
/* Win32 entry point and engine callbacks for rust/src/sys_win.rs. */
cvar_t		sys_throttle = {"sys_throttle", "0.02", CVAR_ARCHIVE};

qboolean		isDedicated;

static void Win_ErrorDialog (const char *text)
{
	MessageBox(NULL, text, ENGINE_NAME " Error", MB_OK | MB_SETFOREGROUND | MB_ICONSTOP);
}

#define WIN_DEDICATED isDedicated
#define WIN_DIALOG Win_ErrorDialog
#include "../rust/sys_win_target.h"

#if id386 && !defined(GLQUAKE)
void Sys_MakeCodeWriteable (unsigned long startaddr, unsigned long length)
{
	DWORD	flOldProtect;
	if (!VirtualProtect((LPVOID)startaddr, length, PAGE_EXECUTE_READWRITE, &flOldProtect))
		Sys_Error("Protection change failed\n");
}
#endif	/* id386, !GLQUAKE */


void Sys_FlushTerm (void)
{
	/* WriteFile is unbuffered. */
}

static void PrintVersion (void)
{
	Con_Infof (SYS, "Hexenwail %s (%s)\n", HW_VERSION, PLATFORM_STRING);
	Con_Infof (SYS, "Based on Hexen II %4.2f and Hammer of Thyrion 1.5.10\n", ENGINE_VERSION);
}

int WINAPI WinMain (HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
	int dedicated = 0;

	if (HW_WinStartup (&parms, WIN_CLIENT, hPrevInstance, 0, NULL) != WIN_RUN)
		return 0;
	host_parms = &parms;
	Win_Check (HW_WinBasedir (&parms, lpCmdLine, &dedicated));
	isDedicated = dedicated;

	PrintVersion ();
	LOG_Init (&parms);

	COM_ValidateByteorder ();

	Sys_CheckSDL ();

	Win_Check (HW_WinAllocate (&parms));

	Sys_SDLInit ();
	atexit (Sys_SDLShutdown);

	Host_Init();

	Sys_MainLoop ();

	return 0;
}
