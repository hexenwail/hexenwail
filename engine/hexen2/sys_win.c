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
#include "sys_cmdline.h"
#include <wchar.h>

#define STD_MEM_ALLOC	0x20000000	/* 512 mb */

#define q_swprintf _snwprintf

#define CONSOLE_ERROR_TIMEOUT	60.0

cvar_t		sys_nostdout = {"sys_nostdout", "0", CVAR_NONE};
cvar_t		sys_throttle = {"sys_throttle", "0.02", CVAR_ARCHIVE};

qboolean		isDedicated;

static qboolean		sc_return_on_enter = false;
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

/* Convert UTF-16 filename to UTF-8 into a caller-owned buffer. */
static const char *Sys_WideToUTF8Buf (const wchar_t *widename, char *buf, int buflen)
{
	if (WideCharToMultiByte(CP_UTF8, 0, widename, -1, buf, buflen, NULL, NULL) == 0)
		return NULL;
	return buf;
}

/* Convert UTF-8 path to UTF-16 for Windows API calls.
 * The result points at a shared static buffer and is only valid until the
 * next call: never hold two of these at once. */
static wchar_t *Sys_UTF8ToWide (const char *utf8path)
{
	static wchar_t widepath[MAX_PATH];
	return Sys_UTF8ToWideBuf(utf8path, widepath, MAX_PATH);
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

/* MOVEFILE_REPLACE_EXISTING to match POSIX rename(), which overwrites.
 * Plain MoveFileW fails outright when the target exists, which would force
 * every caller to unlink first and so give up the one property that makes a
 * write-temp-then-rename worth doing -- the target is never absent.  Callers
 * relying on the old refuse-if-exists behaviour: none.  uhexen2-ghv0 */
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
simplified findfirst/findnext implementation.
state lives in the caller's fsfind_t so that the
background save worker and the main thread can
enumerate directories concurrently. the platform
half is malloc'd, not Z_Malloc'd, because the
zone allocator is not thread-safe.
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

#if id386 && !defined(GLQUAKE)
void Sys_MakeCodeWriteable (unsigned long startaddr, unsigned long length)
{
	DWORD	flOldProtect;
	if (!VirtualProtect((LPVOID)startaddr, length, PAGE_EXECUTE_READWRITE, &flOldProtect))
		Sys_Error("Protection change failed\n");
}
#endif	/* id386, !GLQUAKE */


#define ERROR_PREFIX	"\nFATAL ERROR: "
void Sys_Error (const char *error, ...)
{
	va_list		argptr;
	char		text[MAX_PRINTMSG];
	const char	text2[] = ERROR_PREFIX;
	const char	text3[] = "\n";
	const char	text4[] = "\nPress Enter to exit\n";
	DWORD		dummy;
	double		err_begin;

	host_parms->errstate++;

	va_start (argptr, error);
	q_vsnprintf (text, sizeof (text), error, argptr);
	va_end (argptr);

	if (con_debuglog)
	{
		LOG_Print (ERROR_PREFIX);
		LOG_Print (text);
		LOG_Print ("\n\n");
	}

	Host_Shutdown ();

	if (isDedicated)
	{
		WriteFile (houtput, text2, strlen(text2), &dummy, NULL);
		WriteFile (houtput, text,  strlen(text),  &dummy, NULL);
		WriteFile (houtput, text3, strlen(text3), &dummy, NULL);
		WriteFile (houtput, text4, strlen(text4), &dummy, NULL);

		err_begin = Sys_DoubleTime ();
		sc_return_on_enter = true;
		while (!Sys_ConsoleInput () &&
			((Sys_DoubleTime () - err_begin) < CONSOLE_ERROR_TIMEOUT))
		{
		}
	}
	else
	{
		MessageBox(NULL, text, ENGINE_NAME " Error", MB_OK | MB_SETFOREGROUND | MB_ICONSTOP);
	}

	exit (1);
}

void Sys_PrintTerm (const char *msgtxt)
{
	DWORD		dummy;

	if (isDedicated)
	{
		if (sys_nostdout.integer)
			return;

		WriteFile(houtput, msgtxt, strlen(msgtxt), &dummy, NULL);
	}
}

void Sys_FlushTerm (void)
{
	/* WriteFile is unbuffered. */
}

void Sys_Quit (void)
{
	Host_Shutdown();

	if (isDedicated)
		FreeConsole ();

	exit (0);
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
				else if (sc_return_on_enter)
				{
					con_text[0] = '\r';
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

/*
==============================================================================

 WINDOWS CRAP

==============================================================================
*/

static void PrintVersion (void)
{
	Sys_Printf ("Hexenwail %s (%s)\n", HW_VERSION, PLATFORM_STRING);
	Sys_Printf ("based on Hexen II engine %4.2f / Hammer of Thyrion 1.5.10\n", ENGINE_VERSION);
}

/*
==================
WinMain
==================
*/
static char	*argv[MAX_NUM_ARGVS + 1];	/* + the NULL Sys_GetUTF8Argv ends it with */
static char	cwd[1024];
static char	prog[MAX_PATH];
static quakeparms_t	parms;

/* Dr. MinGW writes its report beside the executable by default, so an
   install the player cannot write to (Program Files, a read-only store
   path, a zip opened in place) loses the report of the very crash it was
   loaded for: #617's run faulted, the handler walked the stack, and
   nothing reached disk.  The working directory is where this build
   already writes its config, saves and qconsole.log (no userdir on
   win32), so the report goes there, still named after the executable:
   <cwd>\hexenwail.RPT.  An exchndl.dll without the setter keeps its
   default. */
static void Sys_SetCrashReportPath (HMODULE exchndl, const char *dir, const char *exe)
{
	typedef BOOL (APIENTRY *setlog_t) (const char *);
	setlog_t	setlog;
	char		path[MAX_PATH], nativebuf[MAX_PATH];
	const char	*base, *p, *native;
	size_t		n;

	if (!exchndl || !dir[0])
		return;
	setlog = (setlog_t) (void (*) (void)) GetProcAddress (exchndl, "ExcHndlSetLogFileNameA");
	if (!setlog)
		return;
	base = exe;
	for (p = exe; *p; p++)
	{
		if (*p == '\\' || *p == '/')
			base = p + 1;
	}
	n = strlen (base);
	if (n > 4 && !q_strcasecmp (base + n - 4, ".exe"))
		n -= 4;
	if (n == 0)
	{
		base = "hexenwail";
		n = strlen (base);
	}
	if (q_snprintf (path, sizeof(path), "%s\\%.*s.RPT", dir, (int) n, base) >= (int) sizeof(path))
		return;	/* a truncated path would name some other file */
	/* dir and exe are UTF-8 and the setter is the A form.  A path the ANSI
	 * codepage cannot spell (the report does not exist yet, so there is no
	 * 8.3 name either) keeps Dr. MinGW's default beside the executable. */
	native = Sys_NativePath (path, nativebuf, sizeof(nativebuf));
	if (native)
		setlog (native);
}

int WINAPI WinMain (HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
	HMODULE		exchndl;
	int		i;

	/* previous instances do not exist in Win32 */
	if (hPrevInstance)
		return 0;

	/* Dr. MinGW's exception handler, loaded first so it covers everything
	   below.  It installs an unhandled-exception filter from its own
	   DllMain, so merely loading it is the whole setup: a hard crash then
	   writes a symbolized backtrace named after the executable (hexenwail.RPT)
	   beside the binary,
	   with nothing for the player to install or run.  That matters because
	   we cross-compile with mingw and therefore emit DWARF -- WinDbg,
	   procdump and Windows Error Reporting all want PDB and cannot
	   symbolize our binaries at all.
	   Missing DLL just yields NULL and we carry on unchanged, so this is
	   free for anyone who does not have it beside the .exe.  uhexen2-hger.
	   Where the report goes is set below, once the working directory and
	   the executable's name are known (Sys_SetCrashReportPath). */
	exchndl = LoadLibraryA ("exchndl.dll");

	memset (&parms, 0, sizeof(parms));
	parms.basedir = cwd;
	parms.userdir = cwd;	/* no userdir on win32 */
	parms.errstate = 0;
	host_parms = &parms;

	memset (cwd, 0, sizeof(cwd));
	if (Sys_GetBasedir(NULL, cwd, sizeof(cwd)) != 0)
		Sys_Error ("Couldn't determine current directory");

	parms.argc = 1;
	argv[0] = prog;
	{
		/* UTF-8 like cwd above; ANSI only if that will not fit */
		wchar_t	wprog[MAX_PATH];
		DWORD	n = GetModuleFileNameW(NULL, wprog, MAX_PATH);
		if (n == 0 || n >= MAX_PATH ||
		    WideCharToMultiByte(CP_UTF8, 0, wprog, -1, prog, sizeof(prog), NULL, NULL) == 0)
		{
			if (GetModuleFileNameA(NULL, prog, sizeof(prog)) == 0)
				prog[0] = '\0';
			else	prog[MAX_PATH - 1] = '\0';
		}
	}

	Sys_SetCrashReportPath (exchndl, cwd, prog);

	/* UTF-8 and quote-aware (sys_cmdline.c).  argv[0] stays the full path
	 * from GetModuleFileNameW: the command line's may be relative. */
	i = Sys_GetUTF8Argv (argv, MAX_NUM_ARGVS);
	if (i > 0)
	{
		parms.argc = i;
		argv[0] = prog;
	}
	else	/* the W calls failed: the ANSI split, ASCII only, no quotes */
	{
		parms.argc = 1;
		argv[0] = prog;
		while (*lpCmdLine && (parms.argc < MAX_NUM_ARGVS))
		{
			while (*lpCmdLine && ((*lpCmdLine <= 32) || (*lpCmdLine > 126)))
				lpCmdLine++;

			if (*lpCmdLine)
			{
				argv[parms.argc] = lpCmdLine;
				parms.argc++;

				while (*lpCmdLine && ((*lpCmdLine > 32) && (*lpCmdLine <= 126)))
					lpCmdLine++;

				if (*lpCmdLine)
				{
					*lpCmdLine = 0;
					lpCmdLine++;
				}
			}
		}
	}

	parms.argv = argv;

	isDedicated = (COM_CheckParm ("-dedicated") != 0);
	if (isDedicated)
	{
		if (!AllocConsole ())
		{
			isDedicated = false;
			Sys_Error ("Couldn't create dedicated server console");
		}
		hinput = GetStdHandle (STD_INPUT_HANDLE);
		houtput = GetStdHandle (STD_OUTPUT_HANDLE);
		if (hinput  == INVALID_HANDLE_VALUE ||
		    houtput == INVALID_HANDLE_VALUE ||
		    hinput  == NULL || houtput == NULL)
		{
			isDedicated = false;
			Sys_Error ("Couldn't retrieve server console handles");
		}

		PrintVersion();
	}

	LOG_Init (&parms);

	Sys_Printf("basedir is: %s\n", parms.basedir);
	Sys_Printf("userdir is: %s\n", parms.userdir);

	COM_ValidateByteorder ();

	Sys_CheckSDL ();

	/* -dedicated takes the client's size: the same maps, the same hunk
	 * (GitHub #79; see STD_MEM_ALLOC in server/sys_unix.c). */
	parms.memsize = STD_MEM_ALLOC;
	i = COM_CheckParm ("-heapsize");
	if (i && i < com_argc-1)
		parms.memsize = atoi (com_argv[i+1]) * 1024;

	parms.membase = malloc (parms.memsize);
	if (!parms.membase)
		Sys_Error ("Insufficient memory.");

	Sys_SDLInit ();
	atexit (Sys_SDLShutdown);

	Host_Init();

	Sys_MainLoop ();

	return 0;
}
