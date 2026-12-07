/* sys_cmdline.h -- the Windows command line as UTF-8 argv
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

#ifndef HX2_SYS_CMDLINE_H
#define HX2_SYS_CMDLINE_H

#if defined(_WIN32)
#include <stddef.h>
#include <windows.h>

/* Bytes Sys_ArgvToUTF8 needs for the first min(wargc, maxargs) arguments,
 * terminators included; 0 if a conversion fails or the sum overflows. */
size_t Sys_ArgvUTF8Size (int wargc, const WCHAR *const *wargv, int maxargs);

/* Converts the first min(wargc, maxargs) arguments to UTF-8, packed into
 * buf, and points argv[0..n-1] at them; argv[n] is set to NULL, so argv
 * needs maxargs + 1 slots.  Returns n, or -1 (argv untouched past what was
 * written, nothing written past bufsize) if buf is too small or a
 * conversion fails.  Unpaired surrogates become U+FFFD. */
int Sys_ArgvToUTF8 (int wargc, const WCHAR *const *wargv, int maxargs,
		    char **argv, char *buf, size_t bufsize);

/* GetCommandLineW split by CommandLineToArgvW, so quoting follows the
 * Microsoft C runtime's rules, then Sys_ArgvToUTF8 into heap storage that
 * is never freed: the engine keeps com_argv pointers for the whole run.
 * Returns argc (at least 1), or 0 if a W call or the allocation failed,
 * in which case the caller keeps its ANSI arguments. */
int Sys_GetUTF8Argv (char **argv, int maxargs);

#endif	/* _WIN32 */

#endif	/* HX2_SYS_CMDLINE_H */
