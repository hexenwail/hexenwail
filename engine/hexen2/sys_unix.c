/* sys_unix.c -- Unix system interface code
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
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
#include "sys_sdl.h"
#include "userdir.h"
#include "debuglog.h"

#include <errno.h>
#include <unistd.h>
#if DO_USERDIRS
#include <pwd.h>
#endif
#include <sys/stat.h>
#include <sys/time.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <signal.h>
#include <dirent.h>
#include <fnmatch.h>
#include <time.h>
#include <utime.h>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif


#define STD_MEM_ALLOC	0x20000000	/* 512 mb */

cvar_t		sys_nostdout = {"sys_nostdout", "0", CVAR_NONE};
cvar_t		sys_throttle = {"sys_throttle", "0.02", CVAR_ARCHIVE};

qboolean		isDedicated;


/*
===============================================================================

FILE IO

===============================================================================
*/

int Sys_mkdir (const char *path, qboolean crash)
{
	int rc = mkdir (path, 0777);
	if (rc != 0 && errno == EEXIST)
	{
		struct stat st;
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
			rc = 0;
	}
	if (rc != 0 && crash)
	{
		rc = errno;
		Sys_Error("Unable to create directory %s: %s", path, strerror(rc));
	}
	return rc;
}

int Sys_rmdir (const char *path)
{
	return rmdir(path);
}

int Sys_unlink (const char *path)
{
	return unlink(path);
}

int Sys_rename (const char *oldp, const char *newp)
{
	return rename(oldp, newp);
}

long Sys_filesize (const char *path)
{
	struct stat	st;

	if (stat(path, &st) != 0)
		return -1;
	if (! S_ISREG(st.st_mode))
		return -1;

	return (long) st.st_size;
}

int Sys_FileType (const char *path)
{
	struct stat	st;

	if (stat(path, &st) != 0)
		return FS_ENT_NONE;
	if (S_ISDIR(st.st_mode))
		return FS_ENT_DIRECTORY;
	if (S_ISREG(st.st_mode))
		return FS_ENT_FILE;

	return FS_ENT_NONE;
}

#define	COPY_READ_BUFSIZE		8192	/* BUFSIZ */
int Sys_CopyFile (const char *frompath, const char *topath)
{
	char	buf[COPY_READ_BUFSIZE];
	FILE	*in, *out;
	struct stat	st;
	struct utimbuf	tm;
	size_t	remaining, count;

	if (stat(frompath, &st) != 0)
	{
		Con_Printf ("%s: unable to stat %s\n", __thisfunc__, frompath);
		return 1;
	}
	in = Sys_fopen (frompath, "rb");
	if (!in)
	{
		Con_Printf ("%s: unable to open %s\n", __thisfunc__, frompath);
		return 1;
	}
	out = Sys_fopen (topath, "wb");
	if (!out)
	{
		Con_Printf ("%s: unable to create %s\n", __thisfunc__, topath);
		fclose (in);
		return 1;
	}

	remaining = st.st_size;
	while (remaining)
	{
		if (remaining < sizeof(buf))
			count = remaining;
		else	count = sizeof(buf);

		if (fread(buf, 1, count, in) != count)
			break;
		if (fwrite(buf, 1, count, out) != count)
			break;

		remaining -= count;
	}

	fclose (in);
	fclose (out);

	if (remaining == 0) {
	/* restore the file's timestamp */
		tm.actime = time (NULL);
		tm.modtime = st.st_mtime;
		utime (topath, &tm);
		return 0;
	}

	return 1;
}

/*
=================================================
simplified findfirst/findnext implementation:
Sys_FindFirstFile and Sys_FindNextFile return
filenames only, not a dirent struct. this is
what we presently need in this engine.

state lives in the caller's fsfind_t so that the
background save worker and the main thread can
enumerate directories concurrently. the platform
half is malloc'd, not Z_Malloc'd, because the
zone allocator is not thread-safe, and the stat
path is built into a local buffer rather than
va(), whose static ring is shared engine-wide.
=================================================
*/
typedef struct
{
	DIR	*dir;
	char	path[MAX_OSPATH];
	char	pattern[MAX_OSPATH];
} unixfind_t;

const char *Sys_FindFirstFile (fsfind_t *ctx, const char *path, const char *pattern)
{
	unixfind_t	*fd;

	ctx->priv = NULL;
	ctx->name[0] = '\0';

	fd = (unixfind_t *) malloc (sizeof(unixfind_t));
	if (!fd)
		return NULL;

	fd->dir = opendir (path);
	if (!fd->dir)
	{
		free (fd);
		return NULL;
	}
	q_strlcpy (fd->path, path, sizeof(fd->path));
	q_strlcpy (fd->pattern, pattern, sizeof(fd->pattern));
	ctx->priv = fd;

	return Sys_FindNextFile (ctx);
}

const char *Sys_FindNextFile (fsfind_t *ctx)
{
	unixfind_t	*fd = (unixfind_t *) ctx->priv;
	struct dirent	*ent;
	struct stat	test;
	char		fullpath[MAX_OSPATH];

	if (!fd)
		return NULL;

	while ((ent = readdir(fd->dir)) != NULL)
	{
		if (fnmatch (fd->pattern, ent->d_name, FNM_PATHNAME))
			continue;
		if (q_snprintf(fullpath, sizeof(fullpath), "%s/%s", fd->path, ent->d_name) >= (int)sizeof(fullpath))
			continue;
		if (stat(fullpath, &test) == 0 && S_ISREG(test.st_mode))
		{
			q_strlcpy (ctx->name, ent->d_name, sizeof(ctx->name));
			return ctx->name;
		}
	}

	return NULL;
}

void Sys_FindClose (fsfind_t *ctx)
{
	unixfind_t	*fd = (unixfind_t *) ctx->priv;

	if (fd)
	{
		if (fd->dir)
			closedir (fd->dir);
		free (fd);
		ctx->priv = NULL;
	}
}

int Sys_ListDirectories (const char *path, char dirs[][64], int maxdirs)
{
	DIR		*d;
	struct dirent	*ent;
	struct stat	st;
	int		count = 0;

	d = opendir(path);
	if (!d)
		return 0;

	while ((ent = readdir(d)) != NULL && count < maxdirs)
	{
		if (ent->d_name[0] == '.')
			continue;	/* skip ".", ".." and hidden dirs */
		if (stat(va("%s/%s", path, ent->d_name), &st) != 0)
			continue;
		if (!S_ISDIR(st.st_mode))
			continue;
		q_strlcpy(dirs[count], ent->d_name, 64);
		count++;
	}

	closedir(d);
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
	int		r;
	unsigned long	endaddr = startaddr + length;
#if !(defined(__QNX__) || defined(__QNXNTO__))
	long		psize = sysconf (_SC_PAGESIZE);
	startaddr &= ~(psize - 1);
	endaddr = (endaddr + psize - 1) & ~(psize - 1);
#endif
	r = mprotect ((char *) startaddr, endaddr - startaddr, PROT_WRITE | PROT_READ | PROT_EXEC);

	if (r == -1)
		Sys_Error("Protection change failed\n");
}
#endif	/* id386, !GLQUAKE */


#if !defined(Sys_ErrorMessage)
#define Sys_ErrorMessage(T)	do {} while (0)
#endif

#define ERROR_PREFIX	"\nFATAL ERROR: "
void Sys_Error (const char *error, ...)
{
	va_list		argptr;
	char		text[MAX_PRINTMSG];
	const char	text2[] = ERROR_PREFIX;
	const unsigned char	*p;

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

#ifdef __EMSCRIPTEN__
	emscripten_cancel_main_loop();
	EM_ASM({
		const message = UTF8ToString($0);
		dispatchEvent(new CustomEvent('hexenwailquit', { detail: { kind: 'fatal', message } }));
		if (globalThis.HexenwailBoot && typeof globalThis.HexenwailBoot.onQuit === 'function') {
			globalThis.HexenwailBoot.onQuit({ kind: 'fatal', message });
		}
	}, text);
#endif

	for (p = (const unsigned char *) text2; *p; p++)
		putc (*p, stderr);
	for (p = (const unsigned char *) text ; *p; p++)
		putc (*p, stderr);
	putc ('\n', stderr);
	putc ('\n', stderr);
	if (!isDedicated)
		Sys_ErrorMessage (text);

	exit (1);
}

void Sys_PrintTerm (const char *msgtxt)
{
	const unsigned char	*p;

	if (sys_nostdout.integer)
		return;

	for (p = (const unsigned char *) msgtxt; *p; p++)
		putc (*p, stdout);
}

void Sys_FlushTerm (void)
{
	if (!sys_nostdout.integer)
		fflush (stdout);
}

void Sys_Quit (void)
{
	Host_Shutdown();

#ifdef __EMSCRIPTEN__
	emscripten_cancel_main_loop();
	/* The gamedir the session ended in: the in-game MODS menu (and the
	 * `game` command) can switch it after launch, and the launcher adopts
	 * it so its dropdown and the next start match where the saves went
	 * (GitHub #171).  fs_gamedir_nopath is a static array, still valid
	 * after Host_Shutdown. */
	EM_ASM({
		const gamedir = UTF8ToString($0);
		dispatchEvent(new CustomEvent('hexenwailquit', { detail: { kind: 'quit', gamedir } }));
		if (globalThis.HexenwailBoot && typeof globalThis.HexenwailBoot.onQuit === 'function') {
			globalThis.HexenwailBoot.onQuit({ kind: 'quit', gamedir });
		}
	}, fs_gamedir_nopath);
#endif

	exit (0);
}


/*
================
Sys_ConsoleInput
================
*/
const char *Sys_ConsoleInput (void)
{
	static char	con_text[256];
	static int	textlen;
	static qboolean	stdin_dead = false;
	char		c;
	ssize_t		readlen;
	fd_set		set;
	struct timeval	timeout;

	if (stdin_dead)
		return NULL;

	FD_ZERO (&set);
	FD_SET (0, &set);	// stdin
	timeout.tv_sec = 0;
	timeout.tv_usec = 0;

	while (select (1, &set, NULL, NULL, &timeout) > 0)
	{
		readlen = read (0, &c, 1);
		if (readlen < 0 && (errno == EINTR || errno == EAGAIN))
			break;		// nothing to read after all, try again next frame
		if (readlen <= 0)
		{
		// stdin is at end of file (closed, /dev/null, a consumed
		// file or pipe).  A descriptor at EOF stays readable, so
		// coming back here would spin forever: stop polling stdin
		// for the rest of the run.
			stdin_dead = true;
			textlen = 0;
			con_text[0] = '\0';
			Sys_PrintTerm ("\nstdin at EOF, console input disabled\n");
			break;
		}
		if (c == '\n' || c == '\r')
		{
			con_text[textlen] = '\0';
			textlen = 0;
			return con_text;
		}
		else if (c == 8)
		{
			if (textlen)
			{
				textlen--;
				con_text[textlen] = '\0';
			}
			continue;
		}
		con_text[textlen] = c;
		textlen++;
		if (textlen < (int) sizeof(con_text))
			con_text[textlen] = '\0';
		else
		{
		// buffer is full
			textlen = 0;
			con_text[0] = '\0';
			Sys_PrintTerm("\nConsole input too long!\n");
			break;
		}
	}

	return NULL;
}


static int Sys_GetBasedir (char *argv0, char *dst, size_t dstsize)
{
	char	*tmp;

	if (getcwd(dst, dstsize - 1) == NULL)
		return -1;

	tmp = dst;
	while (*tmp != 0)
		tmp++;
	while (*tmp == 0 && tmp != dst)
	{
		--tmp;
		if (tmp != dst && *tmp == '/')
			*tmp = 0;
	}

	return 0;
}

#if DO_USERDIRS
/*
=================
Sys_MakeParentDirs

Creates every component of path except the last one, ignoring failures.

Sys_mkdir() is a single mkdir() and must stay that way for its other callers,
but the XDG userdir's parents (~/.local, ~/.local/share) need not exist on a
fresh account or in a bare container -- and neither need the parents of a
-userdir a caller just made up.  Errors are swallowed on purpose: the caller
still creates the leaf itself with crash=true, so a genuinely unusable path is
reported through the existing Sys_Error() rather than twice.
=================
*/
static void Sys_MakeParentDirs (const char *path)
{
	char	tmp[MAX_OSPATH];
	char	*p;
	size_t	len;

	len = strlen(path);
	if (len >= sizeof(tmp))
		return;
	memcpy (tmp, path, len + 1);

	/* begin past any leading '/', so that we never mkdir("") */
	for (p = tmp + 1; *p != '\0'; p++)
	{
		if (*p != '/')
			continue;
		*p = '\0';
		Sys_mkdir (tmp, false);
		*p = '/';
	}
}

#if defined(USE_XDG_USERDIR)
/* $XDG_DATA_HOME's default, per the XDG Base Directory spec. */
#define	XDG_DATA_HOME_FALLBACK	".local/share"

/*
=================
Sys_GetXDGDataHome

$XDG_DATA_HOME, or $HOME/.local/share when it is unset, empty, or -- as the
spec demands -- not an absolute path.  Returns NULL when the fallback wouldn't
fit in buf, which leaves the caller on the legacy $HOME location.
=================
*/
static const char *Sys_GetXDGDataHome (const char *home_dir, char *buf, size_t bufsize)
{
	const char	*xdg_data_home = getenv("XDG_DATA_HOME");

	if (xdg_data_home != NULL && xdg_data_home[0] == '/')
		return xdg_data_home;

	if (strlen(home_dir) + strlen(XDG_DATA_HOME_FALLBACK) + 2 > bufsize)
		return NULL;
	q_snprintf (buf, bufsize, "%s/%s", home_dir, XDG_DATA_HOME_FALLBACK);
	return buf;
}
#endif	/* USE_XDG_USERDIR */

static int Sys_GetUserdir (char *dst, size_t dstsize)
{
	size_t		n;
	int		parm;
	const char	*home_dir = NULL;
	const char	*base_dir, *sub_dir;
	struct passwd	*pwent;
#if defined(USE_XDG_USERDIR)
	const char	*xdg_data_home;
	char		legacy_dir[MAX_OSPATH];
	char		xdg_base[MAX_OSPATH];
	qboolean	using_xdg = false;
#endif

/* -userdir <path> wins over everything below, and is used verbatim: no
 * AOT_USERDIR is appended, so what you name is what you get.
 *
 * It exists because nothing else can redirect the userdir here.  The home
 * directory comes from getpwuid(), not from $HOME, so exporting HOME does
 * nothing; and an already existing $HOME/AOT_USERDIR deliberately beats the
 * XDG location, so on a box that has one -- any box upgraded from an older
 * release -- XDG_DATA_HOME does nothing either.  A sandboxed or throwaway run
 * therefore had no way to keep its config.cfg, savegames and qconsole.log out
 * of the developer's real userdir short of bind-mounting over $HOME, which is
 * why tools/serve.sh and tools/headless-drive.sh both need bubblewrap.  This
 * makes that a flag instead (uhexen2-stbe).
 *
 * host_parms->argv is already set by the time main() calls us, which is what
 * makes COM_CheckParm usable this early.
 */
	parm = COM_CheckParm ("-userdir");
	if (parm != 0)
	{
		const char	*path = (parm < com_argc - 1) ? com_argv[parm + 1] : NULL;

	/* Reject a leading '-' rather than swallowing the next switch: "-userdir
	 * -dedicated" would otherwise put the userdir in a directory called
	 * "-dedicated" and silently drop the option that was meant to follow. */
		if (path == NULL || path[0] == '\0' || path[0] == '-')
			Sys_Error ("-userdir requires a directory path");

	/* Same headroom the computed path reserves below, for
	 * userdir/game_dir/dirname1/dirname2/dirname3/filename.ext. */
		if (strlen(path) + 50 >= dstsize)
			Sys_Error ("-userdir path is too long (max %d)", (int)(dstsize - 50));

		q_snprintf (dst, dstsize, "%s", path);
		Sys_MakeParentDirs (dst);	/* the leaf is created by our caller */
		return 0;
	}

	pwent = getpwuid(getuid());
	if (pwent == NULL)
		perror("getpwuid");
	else	home_dir = pwent->pw_dir;
	if (home_dir == NULL)
		home_dir = getenv("HOME");
	if (home_dir == NULL)
		return 1;

	base_dir = home_dir;
	sub_dir = AOT_USERDIR;

#if defined(USE_XDG_USERDIR)
/* An already existing $HOME/AOT_USERDIR always wins, so that an upgrading user
 * keeps their savegames, configs and dropped-in mods exactly where they are:
 * nothing is ever migrated.  Only a fresh install lands in the XDG data dir.
 */
	if (strlen(home_dir) + strlen(AOT_USERDIR) + 2 > sizeof(legacy_dir))
		legacy_dir[0] = '\0';	/* cannot exist if it cannot be named */
	else	q_snprintf (legacy_dir, sizeof(legacy_dir), "%s/%s", home_dir, AOT_USERDIR);

	if (Sys_FileType(legacy_dir) != FS_ENT_DIRECTORY)
	{
		xdg_data_home = Sys_GetXDGDataHome (home_dir, xdg_base, sizeof(xdg_base));
		if (xdg_data_home != NULL)
		{
			base_dir = xdg_data_home;
			sub_dir = AOT_USERDIR_XDG;
			using_xdg = true;
		}
	}
#endif	/* USE_XDG_USERDIR */

/* what would be a maximum path for a file in the user's directory...
 * base_dir/sub_dir/game_dir/dirname1/dirname2/dirname3/filename.ext
 * still fits in the MAX_OSPATH == 256 definition, but just in case.
 */
	n = strlen(base_dir) + strlen(sub_dir) + 50;
	if (n >= dstsize)
	{
		Sys_Error ("%s: Insufficient bufsize %d. Need at least %d.",
					__thisfunc__, (int)dstsize, (int)n);
	}

	q_snprintf (dst, dstsize, "%s/%s", base_dir, sub_dir);

#if defined(USE_XDG_USERDIR)
	if (using_xdg)
		Sys_MakeParentDirs (dst);
#endif

	return 0;
}
#endif	/* DO_USERDIRS */

static void PrintVersion (void)
{
	Sys_Printf ("Hexenwail %s (%s)\n", HW_VERSION, PLATFORM_STRING);
	Sys_Printf ("based on Hexen II engine %4.2f / Hammer of Thyrion 1.5.10\n", ENGINE_VERSION);
}

#include "snd_sys.h"
static const char *help_strings[] = {
	"     [-v | --version]        Display version information",
#ifndef DEMOBUILD
#   if defined(H2MP)
	"     [-noportals]            Disable the mission pack support",
#   else
	"     [-portals | -h2mp ]     Run the Portal of Praevus mission pack",
#   endif
#endif
	"     [-w | -window ]         Run the game windowed",
	"     [-f | -fullscreen]      Run the game fullscreen",
	"     [-width X [-height Y]]  Select screen size",
#ifdef GLQUAKE
	"     [-bpp]                  Depth for GL fullscreen mode",
	"     [-vsync]                Enable sync with monitor refresh",
	"     [-g | -gllibrary]       Select 3D rendering library",
	"     [-fsaa N]               Enable N sample antialiasing",
#endif
#if !defined(_NO_SOUND)
#if SOUND_NUMDRIVERS
	"     [-s | -nosound]         Run the game without sound",
	"     [-sndchannels N]        Speakers: 2 (default), 4, 6 (5.1), 8 (7.1)",
#endif
#if HAVE_SDL_SOUND
	"     [-sndsdl]               Use SDL sound",
#endif
#endif	/* _NO_SOUND */
	"     [-nomouse]              Disable mouse usage",
	"     [-listen N]             Enable multiplayer with max N players",
	"     [-heapsize KB]          Heapsize (memory to allocate, in KB)",
	"     [-vanillaprogs]         Ignore the bundled gamecode, use the game's own",
#if DO_USERDIRS
	"     [-userdir DIR]          Write configs and savegames to DIR",
#endif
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
#if DO_USERDIRS
static char	userdir[MAX_OSPATH];
#endif

int main (int argc, char **argv)
{
	int			i;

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
				  !(strcmp(argv[i], "-?")) || !(strcmp(argv[i], "--help")) )
			{
				PrintHelp(argv[0]);
				exit (0);
			}
		}
	}

	/* initialize the host params */
	memset (&parms, 0, sizeof(parms));
	parms.basedir = cwd;
	parms.userdir = cwd;
	parms.argc = argc;
	parms.argv = argv;
	parms.errstate = 0;
	host_parms = &parms;

	memset (cwd, 0, sizeof(cwd));
	if (Sys_GetBasedir(argv[0], cwd, sizeof(cwd)) != 0)
		Sys_Error ("Couldn't determine current directory");

#if DO_USERDIRS
	memset (userdir, 0, sizeof(userdir));
	if (Sys_GetUserdir(userdir, sizeof(userdir)) != 0)
		Sys_Error ("Couldn't determine userspace directory");
	Sys_mkdir(userdir, true);
	parms.userdir = userdir;
#endif

	LOG_Init (&parms);

	Sys_Printf("basedir is: %s\n", parms.basedir);
	Sys_Printf("userdir is: %s\n", parms.userdir);

	COM_ValidateByteorder ();

	isDedicated = (COM_CheckParm ("-dedicated") != 0);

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
