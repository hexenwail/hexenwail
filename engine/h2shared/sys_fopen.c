/* sys_fopen.c -- open files by UTF-8 path on every platform
 *
 * The engine's paths are UTF-8 throughout: sys_win.c and sys_exedir.c build
 * basedir and the exe dir from the W APIs, and the UTF-8 file names the
 * Sys_FindFirstFile family returns are spliced into further paths.  Windows'
 * C runtime fopen/open/stat read their path argument in the ANSI codepage,
 * so on Windows these convert to UTF-16 and call the _w variants.  Elsewhere
 * they are the plain calls.  GitHub #647.
 *
 * A path that is not valid UTF-8 is handed to the ANSI call unchanged.  Such
 * a path did not come from the engine's own directories or its arguments
 * (sys_cmdline.c reads those as UTF-8); it came from the environment
 * (TIMIDITY_SOUNDFONT) or from the ANSI argv an entry point keeps when the
 * W calls fail, and the ANSI call is the one that can open it.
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

#include "quakedef.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#if defined(PLATFORM_WINDOWS)
#include <windows.h>	/* MultiByteToWideChar: h2ded gets nothing from glheader.h */
#include <io.h>
#include <wchar.h>
#else
#include <unistd.h>
#endif

#if defined(PLATFORM_WINDOWS)

/* Engine paths fit MAX_OSPATH bytes, and n UTF-8 bytes never make more than
 * n UTF-16 units, so the stack buffer covers them; anything longer is sized
 * exactly on the heap rather than truncated. */
#define WIDE_STACK	MAX_OSPATH

typedef enum { WIDE_OK, WIDE_NOT_UTF8, WIDE_NOMEM } widen_t;

static widen_t Sys_Widen (const char *s, wchar_t *stackbuf, wchar_t **out)
{
	int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
	wchar_t *w;

	*out = NULL;
	if (n <= 0)
		return WIDE_NOT_UTF8;
	w = (n <= WIDE_STACK) ? stackbuf : (wchar_t *) malloc((size_t)n * sizeof(wchar_t));
	if (!w)
		return WIDE_NOMEM;
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) != n)
	{
		if (w != stackbuf)
			free (w);
		return WIDE_NOT_UTF8;
	}
	*out = w;
	return WIDE_OK;
}

static void Sys_FreeWide (wchar_t *w, wchar_t *stackbuf)
{
	if (w && w != stackbuf)
		free (w);
}

FILE *Sys_fopen (const char *path, const char *mode)
{
	wchar_t	pathbuf[WIDE_STACK], modebuf[16];
	wchar_t	*wpath;
	FILE	*f;

	switch (Sys_Widen(path, pathbuf, &wpath))
	{
	case WIDE_NOT_UTF8:
		return fopen (path, mode);
	case WIDE_NOMEM:
		errno = ENOMEM;
		return NULL;
	default:
		break;
	}
	/* a mode is a few ASCII letters; one that needs the heap is a bug */
	if (MultiByteToWideChar(CP_UTF8, 0, mode, -1, modebuf, 16) == 0)
	{
		Sys_FreeWide (wpath, pathbuf);
		errno = EINVAL;
		return NULL;
	}
	f = _wfopen (wpath, modebuf);
	Sys_FreeWide (wpath, pathbuf);
	return f;
}

int Sys_open (const char *path, int flags, int mode)
{
	wchar_t	pathbuf[WIDE_STACK];
	wchar_t	*wpath;
	int	fd;

	switch (Sys_Widen(path, pathbuf, &wpath))
	{
	case WIDE_NOT_UTF8:
		return _open (path, flags, mode);
	case WIDE_NOMEM:
		errno = ENOMEM;
		return -1;
	default:
		break;
	}
	fd = _wopen (wpath, flags, mode);
	Sys_FreeWide (wpath, pathbuf);
	return fd;
}

int Sys_FileMTime (const char *path, time_t *mtime)
{
	wchar_t	pathbuf[WIDE_STACK];
	wchar_t	*wpath;
	struct _stat64	st;
	int	rc;

	switch (Sys_Widen(path, pathbuf, &wpath))
	{
	case WIDE_NOT_UTF8:
		rc = _stat64 (path, &st);
		break;
	case WIDE_NOMEM:
		return -1;
	default:
		rc = _wstat64 (wpath, &st);
		Sys_FreeWide (wpath, pathbuf);
		break;
	}
	if (rc != 0)
		return -1;
	*mtime = (time_t) st.st_mtime;
	return 0;
}

static qboolean Sys_IsASCII (const char *s)
{
	for ( ; *s; s++)
	{
		if ((unsigned char)*s > 127)
			return false;
	}
	return true;
}

/* WC_NO_BEST_FIT_CHARS plus the used-default flag: a best-fit mapping
 * (e.g. a Cyrillic letter to a Latin look-alike) names a different file,
 * so any substitution counts as "cannot spell it". */
static qboolean Sys_WideToACP (const wchar_t *w, char *buf, size_t bufsize)
{
	BOOL	lossy = FALSE;
	int	n;

	if (bufsize > INT_MAX)
		bufsize = INT_MAX;
	n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w, -1,
				buf, (int)bufsize, NULL, &lossy);
	return (n > 0 && !lossy);
}

const char *Sys_NativePath (const char *path, char *buf, size_t bufsize)
{
	wchar_t		pathbuf[WIDE_STACK];
	wchar_t		*wpath, *wshort;
	DWORD		len;
	const char	*ret = NULL;

	if (Sys_IsASCII(path))
		return path;
	switch (Sys_Widen(path, pathbuf, &wpath))
	{
	case WIDE_NOT_UTF8:
		return path;	/* already ANSI, see the header */
	case WIDE_NOMEM:
		return NULL;
	default:
		break;
	}
	if (Sys_WideToACP(wpath, buf, bufsize))
	{
		ret = buf;
		goto done;
	}
	/* 8.3 names are ASCII.  Fails when the file does not exist or the
	 * volume has short names turned off, and then nothing ANSI can open it. */
	len = GetShortPathNameW(wpath, NULL, 0);
	if (len == 0)
		goto done;
	wshort = (wchar_t *) malloc((size_t)len * sizeof(wchar_t));
	if (!wshort)
		goto done;
	if (GetShortPathNameW(wpath, wshort, len) > 0 &&
	    Sys_WideToACP(wshort, buf, bufsize))
		ret = buf;
	free (wshort);
done:
	Sys_FreeWide (wpath, pathbuf);
	return ret;
}

#else	/* not Windows: the C library takes UTF-8 bytes as they are */

FILE *Sys_fopen (const char *path, const char *mode)
{
	return fopen (path, mode);
}

int Sys_open (const char *path, int flags, int mode)
{
	return open (path, flags, mode);
}

int Sys_FileMTime (const char *path, time_t *mtime)
{
	struct stat	st;

	if (stat(path, &st) != 0)
		return -1;
	*mtime = st.st_mtime;
	return 0;
}

const char *Sys_NativePath (const char *path, char *buf, size_t bufsize)
{
	(void) buf;
	(void) bufsize;
	return path;
}

#endif	/* PLATFORM_WINDOWS */
