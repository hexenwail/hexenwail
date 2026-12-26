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

int		devlog;	/* log the Con_DPrintf and Sys_DPrintf content when !developer.integer */

static void PrintVersion (void)
{
	Sys_Printf ("HexenWorld server %4.2f (%s)\n", ENGINE_VERSION, PLATFORM_STRING);
	Sys_Printf ("Hammer of Thyrion, release %s (%s)\n", HOT_VERSION_STR, HOT_VERSION_REL_DATE);
}

static void PrintHelp (const char *name)
{
	Sys_PrintTerm ("See the documentation for details\n");
}

#define WIN_WORLD_SERVER
#define WIN_SERVER WIN_HWSV
#define WIN_DEDICATED true
#define WIN_DIALOG NULL
#include "../../rust/sys_win_target.h"

int main (int argc, char **argv)
{
	Win_ServerInit (argc, argv, &devlog);
	SV_Init ();
	Sys_Printf ("gamedir is: %s\n", FS_GetGamedir());
	Sys_Printf ("userdir is: %s\n", FS_GetUserdir());
	for (;;)
		SV_Frame (HW_WinNextFrame (0, NET_CheckReadTimeout));
}

