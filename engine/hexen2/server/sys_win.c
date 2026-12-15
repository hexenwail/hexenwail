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
#include "debuglog.h"
#include "sys_cmdline.h"
#include <sys/types.h>
#include <limits.h>
#include <windows.h>
#include <mmsystem.h>
#include <wchar.h>


#define MIN_MEM_ALLOC	0x2000000	/* 32 mb */
/* 512 MB, as the GL client.  64 MB could not hold a large BSP2 map
 * ("Hunk_AllocName: failed on 1656928 bytes for vertexes" on a 28 MB one,
 * GitHub #79) that the client loads with its 512.  The hunk is malloc'd and
 * never touched as a whole -- each allocation zeroes only itself -- so on a
 * Linux host the unused part costs address space, not memory: h2ded on demo1
 * measured VmRSS 44000 kB at -heapsize 65536 and 44008 kB at 524288.
 * -heapsize (in KB) still overrides it either way. */
#define STD_MEM_ALLOC	0x20000000	/* 512 mb */

#define q_swprintf _snwprintf

cvar_t		sys_nostdout = {"sys_nostdout", "0", CVAR_NONE};

qboolean		isDedicated = true;	/* compatibility */

#define	TIME_WRAP_VALUE	(~(DWORD)0)
static DWORD		starttime;
static HANDLE		hinput, houtput;


/*
===============================================================================

FILE IO

===============================================================================
*/

/* Convert UTF-8 path to UTF-16 for Windows API calls, into a caller-owned
 * buffer. Callers that need two converted paths live at once (copy, rename)
 * MUST use this rather than the static-buffer wrapper below. */
static wchar_t *Sys_UTF8ToWideBuf (const char *utf8path, wchar_t *buf, int buflen)
{
	/* A path that is not UTF-8 came from the ANSI command line or
	 * environment, or from Sys_GetBasedir's ANSI fallback: read it in the
	 * codepage it is in (#647). */
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8path, -1, buf, buflen) != 0)
		return buf;
	if (GetLastError() == ERROR_NO_UNICODE_TRANSLATION &&
	    MultiByteToWideChar(CP_ACP, 0, utf8path, -1, buf, buflen) != 0)
		return buf;
	return NULL;
}

/* Convert UTF-8 path to UTF-16 for Windows API calls.
 * The result points at a shared static buffer and is only valid until the
 * next call: never hold two of these at once. */
static wchar_t *Sys_UTF8ToWide (const char *utf8path)
{
	static wchar_t widepath[MAX_PATH];
	return Sys_UTF8ToWideBuf(utf8path, widepath, MAX_PATH);
}

/* Convert UTF-16 filename to UTF-8 into a caller-owned buffer. */
static const char *Sys_WideToUTF8Buf (const wchar_t *widename, char *buf, int buflen)
{
	if (WideCharToMultiByte(CP_UTF8, 0, widename, -1, buf, buflen, NULL, NULL) == 0)
		return NULL;
	return buf;
}

/* Convert UTF-16 filename to UTF-8 for return to engine.
 * Shared static buffer, same single-use caveat as Sys_UTF8ToWide. */
static const char *Sys_WideToUTF8 (const wchar_t *widename)
{
	static char utf8name[MAX_OSPATH];
	return Sys_WideToUTF8Buf(widename, utf8name, sizeof(utf8name));
}

int Sys_mkdir (const char *path, qboolean crash)
{
	wchar_t *widepath = Sys_UTF8ToWide(path);
	if (!widepath)
	{
		if (crash)
			Sys_Error("Unable to convert path to UTF-16: %s", path);
		return -1;
	}
	if (CreateDirectoryW(widepath, NULL) != 0)
		return 0;
	if (GetLastError() == ERROR_ALREADY_EXISTS)
		return 0;
	if (crash)
		Sys_Error("Unable to create directory %s", path);
	return -1;
}

int Sys_rmdir (const char *path)
{
	wchar_t *widepath = Sys_UTF8ToWide(path);
	if (!widepath)
		return -1;
	if (RemoveDirectoryW(widepath) != 0)
		return 0;
	return -1;
}

int Sys_unlink (const char *path)
{
	wchar_t *widepath = Sys_UTF8ToWide(path);
	if (!widepath)
		return -1;
	if (DeleteFileW(widepath) != 0)
		return 0;
	return -1;
}

/* Kept in step with hexen2/sys_win.c: MOVEFILE_REPLACE_EXISTING so this
 * behaves like POSIX rename().  uhexen2-ghv0 */
int Sys_rename (const char *oldp, const char *newp)
{
	wchar_t wideoldp[MAX_PATH], widenewp[MAX_PATH];

	if (!Sys_UTF8ToWideBuf(oldp, wideoldp, MAX_PATH) ||
	    !Sys_UTF8ToWideBuf(newp, widenewp, MAX_PATH))
		return -1;
	if (MoveFileExW(wideoldp, widenewp, MOVEFILE_REPLACE_EXISTING) != 0)
		return 0;
	return -1;
}

long Sys_filesize (const char *path)
{
	HANDLE fh;
	WIN32_FIND_DATAW data;
	long size;
	wchar_t *widepath = Sys_UTF8ToWide(path);

	if (!widepath)
		return -1;
	fh = FindFirstFileW(widepath, &data);
	if (fh == INVALID_HANDLE_VALUE)
		return -1;
	FindClose(fh);
	if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		return -1;
	/* long is 32-bit on Windows, so a file of 2 GB or more has no
	 * representable size: nFileSizeLow alone reads negative at
	 * 2-4 GB and wraps modulo 4 GB past that, and either way the
	 * caller sizes a buffer from a lie.  Report it missing, the
	 * same answer a directory gets, rather than a wrong size. */
	if (data.nFileSizeHigh != 0 || data.nFileSizeLow > 0x7fffffff)
		return -1;
	size = (long) data.nFileSizeLow;
	return size;
}

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES	((DWORD)-1)
#endif
int Sys_FileType (const char *path)
{
	wchar_t *widepath = Sys_UTF8ToWide(path);
	DWORD result;

	if (!widepath)
		return FS_ENT_NONE;
	result = GetFileAttributesW(widepath);

	if (result == INVALID_FILE_ATTRIBUTES)
		return FS_ENT_NONE;
	if (result & FILE_ATTRIBUTE_DIRECTORY)
		return FS_ENT_DIRECTORY;

	return FS_ENT_FILE;
}

int Sys_CopyFile (const char *frompath, const char *topath)
{
	wchar_t widefrom[MAX_PATH], wideto[MAX_PATH];

	if (!Sys_UTF8ToWideBuf(frompath, widefrom, MAX_PATH) ||
	    !Sys_UTF8ToWideBuf(topath, wideto, MAX_PATH))
		return -1;
/* 3rd param: whether to fail if 'topath' already exists */
	if (CopyFileW(widefrom, wideto, FALSE) != 0)
		return 0;
	return -1;
}

/*
=================================================
simplified findfirst/findnext implementation:
Sys_FindFirstFile and Sys_FindNextFile return
UTF-8 filenames only, not a dirent struct. this
is what we presently need in this engine.
=================================================
*/
typedef struct
{
	HANDLE			handle;
	WIN32_FIND_DATAW	data;
} winfind_t;

const char *Sys_FindFirstFile (fsfind_t *ctx, const char *path, const char *pattern)
{
	winfind_t	*fd;
	wchar_t		widepath[MAX_PATH], findstr[MAX_PATH];

	ctx->priv = NULL;
	ctx->name[0] = '\0';

	if (!Sys_UTF8ToWideBuf(path, widepath, MAX_PATH))
		return NULL;
	fd = (winfind_t *) malloc (sizeof(winfind_t));
	if (!fd)
		return NULL;

	q_swprintf (findstr, sizeof(findstr)/sizeof(wchar_t), L"%s/%hs", widepath, pattern);
	fd->handle = FindFirstFileW(findstr, &fd->data);
	if (fd->handle == INVALID_HANDLE_VALUE)
	{
		free (fd);
		return NULL;
	}
	ctx->priv = fd;

	if (fd->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		return Sys_FindNextFile (ctx);
	return Sys_WideToUTF8Buf (fd->data.cFileName, ctx->name, sizeof(ctx->name));
}

const char *Sys_FindNextFile (fsfind_t *ctx)
{
	winfind_t	*fd = (winfind_t *) ctx->priv;

	if (!fd)
		return NULL;
	while (FindNextFileW(fd->handle, &fd->data) != 0)
	{
		if (fd->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		return Sys_WideToUTF8Buf (fd->data.cFileName, ctx->name, sizeof(ctx->name));
	}
	return NULL;
}

void Sys_FindClose (fsfind_t *ctx)
{
	winfind_t	*fd = (winfind_t *) ctx->priv;

	if (fd)
	{
		if (fd->handle != INVALID_HANDLE_VALUE)
			FindClose (fd->handle);
		free (fd);
		ctx->priv = NULL;
	}
}

int Sys_ListDirectories (const char *path, char dirs[][64], int maxdirs)
{
	WIN32_FIND_DATAW	fdata;
	HANDLE		fh;
	wchar_t		searchstr[MAX_OSPATH];
	wchar_t		*widepath;
	const char	*utf8name;
	int		count = 0;

	widepath = Sys_UTF8ToWide(path);
	if (!widepath)
		return 0;
	q_swprintf(searchstr, sizeof(searchstr)/sizeof(wchar_t), L"%s/*", widepath);
	fh = FindFirstFileW(searchstr, &fdata);
	if (fh == INVALID_HANDLE_VALUE)
		return 0;

	do
	{
		if (!(fdata.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
			continue;
		if (fdata.cFileName[0] == L'.')
			continue;	/* skip ".", ".." and hidden dirs */
		utf8name = Sys_WideToUTF8(fdata.cFileName);
		if (utf8name)
			q_strlcpy(dirs[count], utf8name, 64);
		count++;
	} while (FindNextFileW(fh, &fdata) != 0 && count < maxdirs);

	FindClose(fh);
	return count;
}


/*
===============================================================================

SYSTEM IO

===============================================================================
*/

#define ERROR_PREFIX	"\nFATAL ERROR: "
void Sys_Error (const char *error, ...)
{
	va_list		argptr;
	char		text[MAX_PRINTMSG];
	const char	text2[] = ERROR_PREFIX;
	const char	text3[] = "\n";
	DWORD		dummy;

	host_parms->errstate++;

	va_start (argptr, error);
	q_vsnprintf (text, sizeof(text), error, argptr);
	va_end (argptr);

	if (con_debuglog)
	{
		LOG_Print (ERROR_PREFIX);
		LOG_Print (text);
		LOG_Print ("\n\n");
	}

	Host_Shutdown ();

	WriteFile(houtput, text2, strlen(text2), &dummy, NULL);
	WriteFile(houtput, text,  strlen(text),  &dummy, NULL);
	WriteFile(houtput, text3, strlen(text3), &dummy, NULL);

	exit (1);
}

void Sys_PrintTerm (const char *msgtxt)
{
	DWORD		dummy;

	if (sys_nostdout.integer)
		return;

	WriteFile(houtput, msgtxt, strlen(msgtxt), &dummy, NULL);
}

void Sys_Quit (void)
{
	Host_Shutdown();

	exit (0);
}


/*
================
Sys_DoubleTime
================
*/
double Sys_DoubleTime (void)
{
	DWORD	now, passed;

	now = timeGetTime();
	if (now < starttime)	/* wrapped? */
	{
		passed = TIME_WRAP_VALUE - starttime;
		passed += now;
	}
	else
	{
		passed = now - starttime;
	}

	return (passed == 0) ? 0.0 : (passed / 1000.0);
}

char *Sys_DateTimeString (char *buf)
{
	static char strbuf[24];
	SYSTEMTIME st;
	int val;

	if (!buf) buf = strbuf;

	GetLocalTime(&st);

	val = st.wMonth;
	buf[0] = val / 10 + '0';
	buf[1] = val % 10 + '0';
	buf[2] = '/';
	val = st.wDay;
	buf[3] = val / 10 + '0';
	buf[4] = val % 10 + '0';
	buf[5] = '/';
	val = st.wYear / 100;
	buf[6] = val / 10 + '0';
	buf[7] = val % 10 + '0';
	val = st.wYear % 100;
	buf[8] = val / 10 + '0';
	buf[9] = val % 10 + '0';

	buf[10] = ' ';

	val = st.wHour;
	buf[11] = val / 10 + '0';
	buf[12] = val % 10 + '0';
	buf[13] = ':';
	val = st.wMinute;
	buf[14] = val / 10 + '0';
	buf[15] = val % 10 + '0';
	buf[16] = ':';
	val = st.wSecond;
	buf[17] = val / 10 + '0';
	buf[18] = val % 10 + '0';

	buf[19] = '\0';

	return buf;
}


const char *Sys_ConsoleInput (void)
{
	static char	con_text[256];
	static int	textlen;
	INPUT_RECORD	recs[1024];
	int		ch;
	DWORD		dummy, numread, numevents;

	for ( ;; )
	{
		if (GetNumberOfConsoleInputEvents(hinput, &numevents) == 0)
			Sys_Error ("Error getting # of console events");

		if (! numevents)
			break;

		if (ReadConsoleInput(hinput, recs, 1, &numread) == 0)
			Sys_Error ("Error reading console input");

		if (numread != 1)
			Sys_Error ("Couldn't read console input");

		if (recs[0].EventType == KEY_EVENT)
		{
		    if (recs[0].Event.KeyEvent.bKeyDown == FALSE)
		    {
			ch = recs[0].Event.KeyEvent.uChar.AsciiChar;

			switch (ch)
			{
			case '\r':
				WriteFile(houtput, "\r\n", 2, &dummy, NULL);
				if (textlen != 0)
				{
					con_text[textlen] = 0;
					textlen = 0;
					return con_text;
				}

				break;

			case '\b':
				WriteFile(houtput, "\b \b", 3, &dummy, NULL);
				if (textlen != 0)
					textlen--;

				break;

			default:
				if (ch >= ' ')
				{
					WriteFile(houtput, &ch, 1, &dummy, NULL);
					con_text[textlen] = ch;
					textlen = (textlen + 1) & 0xff;
				}

				break;
			}
		    }
		}
	}

	return NULL;
}

void Sys_Sleep (unsigned long msecs)
{
	Sleep (msecs);
}


/* UTF-8, like every other path the engine builds: Sys_fopen and the W calls
 * above decode it as such (GitHub #647).  The ANSI fallback is for a
 * directory whose UTF-8 form does not fit dstsize but whose ANSI form does;
 * Sys_UTF8ToWideBuf and Sys_fopen read a path that is not valid UTF-8 in
 * the ANSI codepage, so paths built on it still open. */
static int Sys_GetBasedir (char *argv0, char *dst, size_t dstsize)
{
	char *tmp;
	wchar_t *wide;
	DWORD rc, widelen;
	int ok = 0;

	if (dstsize == 0 || dstsize > INT_MAX)
		return -1;
	widelen = GetCurrentDirectoryW(0, NULL);	/* size including the NUL */
	if (widelen != 0 && (wide = (wchar_t *) malloc(widelen * sizeof(wchar_t))) != NULL)
	{
		rc = GetCurrentDirectoryW(widelen, wide);
		/* rc >= widelen: the directory changed and grew in between */
		if (rc != 0 && rc < widelen &&
		    WideCharToMultiByte(CP_UTF8, 0, wide, -1, dst, (int)dstsize, NULL, NULL) != 0)
			ok = 1;
		free (wide);
	}
	if (!ok)
	{
		rc = GetCurrentDirectoryA((DWORD)dstsize, dst);
		if (rc == 0 || rc >= dstsize)
			return -1;
	}

	tmp = dst;
	while (*tmp != 0)
		tmp++;
	while (*tmp == 0 && tmp != dst)
	{
		--tmp;
		if (tmp != dst && (*tmp == '/' || *tmp == '\\'))
			*tmp = 0;
	}

	return 0;
}

static void PrintVersion (void)
{
	Sys_Printf ("Hexenwail %s (%s)\n", HW_VERSION, PLATFORM_STRING);
	Sys_Printf ("Hexen II dedicated server %4.2f\n", ENGINE_VERSION);
}

static const char *help_strings[] = {
	"     [-v | --version]        Display version information",
#ifndef DEMOBUILD
#   if defined(H2MP)
	"     [-noportals]            Disable the mission pack support",
#   else
	"     [-portals | -h2mp ]     Run the Portal of Praevus mission pack",
#   endif
#endif
	"     [-heapsize KB]          Heapsize (memory to allocate, in KB)",
	"     [-vanillaprogs]         Ignore the bundled gamecode, use the game's own",
	NULL
};

static void PrintHelp (const char *name)
{
	int i = 0;

	Sys_Printf ("Usage: %s [options]\n", name);
	while (help_strings[i])
	{
		Sys_PrintTerm (help_strings[i]);
		Sys_PrintTerm ("\n");
		i++;
	}
	Sys_PrintTerm ("\n");
}

/*
===============================================================================

MAIN

===============================================================================
*/
static quakeparms_t	parms;
static char	cwd[MAX_OSPATH];

/* the command line as UTF-8, quotes honoured (sys_cmdline.c); + the NULL
 * Sys_GetUTF8Argv ends it with */
static char	*utf8_argv[MAX_NUM_ARGVS + 1];

int main (int argc, char **argv)
{
	int			i;
	double		time, oldtime;

	/* the CRT's argv is ANSI: only if the W calls fail */
	i = Sys_GetUTF8Argv (utf8_argv, MAX_NUM_ARGVS);
	if (i > 0)
	{
		argc = i;
		argv = utf8_argv;
	}

	hinput = GetStdHandle (STD_INPUT_HANDLE);
	houtput = GetStdHandle (STD_OUTPUT_HANDLE);

	PrintVersion();

	if (argc > 1)
	{
		for (i = 1; i < argc; i++)
		{
			if ( !(strcmp(argv[i], "-v")) || !(strcmp(argv[i], "-version" )) ||
				  !(strcmp(argv[i], "--version")) )
			{
				exit(0);
			}
			else if ( !(strcmp(argv[i], "-h")) || !(strcmp(argv[i], "-help" )) ||
				  !(strcmp(argv[i], "--help")) || !(strcmp(argv[i], "-?")) )
			{
				PrintHelp(argv[0]);
				exit (0);
			}
		}
	}

	/* initialize the host params */
	memset (&parms, 0, sizeof(parms));
	parms.basedir = cwd;
	parms.userdir = cwd;	/* no userdir on win32 */
	parms.argc = argc;
	parms.argv = argv;
	parms.errstate = 0;
	host_parms = &parms;

	memset (cwd, 0, sizeof(cwd));
	if (Sys_GetBasedir(argv[0], cwd, sizeof(cwd)) != 0)
		Sys_Error ("Couldn't determine current directory");

	LOG_Init (&parms);

	Sys_Printf("basedir is: %s\n", parms.basedir);
	Sys_Printf("userdir is: %s\n", parms.userdir);

	COM_ValidateByteorder ();

	parms.memsize = STD_MEM_ALLOC;
	i = COM_CheckParm ("-heapsize");
	if (i && i < com_argc-1)
		parms.memsize = atoi (com_argv[i+1]) * 1024;

	parms.membase = malloc (parms.memsize);
	if (!parms.membase)
		Sys_Error ("Insufficient memory.");

	timeBeginPeriod (1);	/* 1 ms timer precision */
	starttime = timeGetTime ();

	Host_Init();

	oldtime = Sys_DoubleTime ();

	/* main window message loop */
	while (1)
	{
		time = Sys_DoubleTime ();

		if (time - oldtime < sys_ticrate.value )
		{
			Sleep (1);
			continue;
		}

		Host_Frame (time - oldtime);
		oldtime = time;
	}

	return 0;
}

