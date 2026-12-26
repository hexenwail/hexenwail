/* sys_cmdline.c -- the Windows command line as UTF-8 argv
 *
 * The engine's paths are UTF-8 on Windows (sys_fopen.c), so its arguments
 * have to be too: `-basedir` and `-game` become paths.  WinMain's lpCmdLine
 * and the C runtime's main() argv are in the ANSI codepage, which cannot
 * spell most of Unicode, so all three Windows entry points read the UTF-16
 * command line instead and convert each argument with CP_UTF8.  GitHub #647.
 *
 * Includes only windows.h and the C library, so tools/test_win_cmdline.py
 * can compile this file on Linux against a stub windows.h.
 *
 * Copyright (C) 2026  uHexen2 contributors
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

#if defined(_WIN32)

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include "sys_cmdline.h"
#include <shellapi.h>	/* CommandLineToArgvW */

static int Sys_ArgCount (int wargc, int maxargs)
{
	if (wargc < 0)
		wargc = 0;
	if (maxargs < 0)
		maxargs = 0;
	return (wargc < maxargs) ? wargc : maxargs;
}

size_t Sys_ArgvUTF8Size (int wargc, const WCHAR *const *wargv, int maxargs)
{
	int	i, n = Sys_ArgCount(wargc, maxargs);
	size_t	total = 0;

	for (i = 0; i < n; i++)
	{
		/* flags 0: an unpaired surrogate becomes U+FFFD instead of
		 * failing the whole command line (WC_ERR_INVALID_CHARS would) */
		int len = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, NULL, 0, NULL, NULL);
		if (len <= 0 || total > SIZE_MAX - (size_t)len)
			return 0;
		total += (size_t)len;
	}
	return total;
}

int Sys_ArgvToUTF8 (int wargc, const WCHAR *const *wargv, int maxargs,
		    char **argv, char *buf, size_t bufsize)
{
	int	i, n = Sys_ArgCount(wargc, maxargs);
	size_t	used = 0;

	for (i = 0; i < n; i++)
	{
		size_t	room = bufsize - used;
		int	len;

		if (room == 0)
			return -1;
		if (room > INT_MAX)
			room = INT_MAX;
		/* 0 when the argument and its NUL do not fit in room */
		len = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, buf + used, (int)room, NULL, NULL);
		if (len <= 0)
			return -1;
		argv[i] = buf + used;
		used += (size_t)len;
	}
	argv[n] = NULL;
	return n;
}

int Sys_GetUTF8Argv (char **argv, int maxargs)
{
	LPWSTR	*wargv;
	int	wargc = 0, argc = 0;
	size_t	size;
	char	*buf;

	wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
	if (!wargv)
		return 0;
	size = Sys_ArgvUTF8Size(wargc, (const WCHAR *const *) wargv, maxargs);
	if (size != 0 && (buf = (char *) malloc(size)) != NULL)
	{
		argc = Sys_ArgvToUTF8(wargc, (const WCHAR *const *) wargv, maxargs, argv, buf, size);
		if (argc <= 0)
		{
			/* no slot may point into the freed buffer: the caller
			 * falls back to its own argv in these same slots */
			int	i, n = Sys_ArgCount(wargc, maxargs);
			for (i = 0; i <= n; i++)
				argv[i] = NULL;
			free (buf);
			argc = 0;
		}
	}
	LocalFree (wargv);
	return argc;
}

#else	/* ISO C wants at least one declaration in a translation unit */
typedef int sys_cmdline_unused_t;
#endif	/* _WIN32 */
