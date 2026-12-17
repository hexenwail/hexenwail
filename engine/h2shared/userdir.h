/* userdir.h -- Unix user directory selection for Hexen II and HexenWorld
 *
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

#ifndef __USERDIR_H
#define __USERDIR_H

#if defined(DEMOBUILD)
/* use a different user directory for the demo version,
 * so that the demo and retail versions can co-exist on
 * the same machine peacefully */
#define	SYS_USERDIR_OSX		"Library/Application Support/Hexen2 Demo"
#define	SYS_USERDIR_UNIX	".hexen2demo"
#define	SYS_USERDIR_XDG		"hexen2demo"
#define	SYS_USERDIR_HAIKU	"config/settings/hexen2demo"

#else	/* for retail version: */

#define	SYS_USERDIR_OSX		"Library/Application Support/Hexen2"
#define	SYS_USERDIR_UNIX	".hexen2"
#define	SYS_USERDIR_XDG		"hexen2"
#define	SYS_USERDIR_HAIKU	"config/settings/hexen2"

#endif


#if defined(PLATFORM_OSX)
#define	AOT_USERDIR		SYS_USERDIR_OSX
#elif defined(PLATFORM_HAIKU)
#define	AOT_USERDIR		SYS_USERDIR_HAIKU
#else	/* unix: */
#define	AOT_USERDIR		SYS_USERDIR_UNIX
/* Plain unix follows the XDG Base Directory spec: a fresh install lands in
 * $XDG_DATA_HOME/AOT_USERDIR_XDG instead of cluttering $HOME.  OS X and Haiku
 * have their own conventions and are deliberately left out -- this header is
 * the only place the platform split happens, sys_unix.c carries no platform
 * ifdefs of its own.  An already existing $HOME/AOT_USERDIR still wins at
 * runtime; see Sys_GetUserdir(). */
#define	USE_XDG_USERDIR		1
#define	AOT_USERDIR_XDG		SYS_USERDIR_XDG
#endif

#if DO_USERDIRS
#include <pwd.h>
#include <unistd.h>

/* XDG and explicit paths may have missing parents.  Sys_mkdir is single-level;
 * leave the final error report to the caller's mkdir of the leaf. */
static void Sys_MakeParentDirs (char *path)
{
	char	*p;

	for (p = path + 1; *p; p++)
	{
		if (*p != '/')
			continue;
		*p = '\0';
		Sys_mkdir (path, false);
		*p = '/';
	}
}

static void Sys_GetDefaultUserdir (char *dst, size_t dstsize)
{
	size_t		n;
	const char	*home_dir = NULL;
	const char	*base_dir, *sub_dir;
	struct passwd	*pwent;
#if defined(USE_XDG_USERDIR)
	qboolean	using_xdg;
#endif

	pwent = getpwuid(getuid());
	if (pwent == NULL)
		perror("getpwuid");
	else	home_dir = pwent->pw_dir;
	if (home_dir == NULL)
		home_dir = getenv("HOME");
	if (home_dir == NULL)
		Sys_Error ("Couldn't determine userspace directory");

	base_dir = home_dir;
	sub_dir = AOT_USERDIR;

#if defined(USE_XDG_USERDIR)
	/* All three programs must agree: creating the legacy directory on a
	 * fresh account would hide the XDG install on the next launch. */
	using_xdg = true;
	if (strlen(home_dir) + strlen(AOT_USERDIR) + 2 <= dstsize)
	{
		q_snprintf (dst, dstsize, "%s/%s", home_dir, AOT_USERDIR);
		using_xdg = Sys_FileType(dst) != FS_ENT_DIRECTORY;
	}
	if (using_xdg)
	{
		const char	*xdg = getenv("XDG_DATA_HOME");

		/* The XDG spec ignores relative paths, including the empty string. */
		if (xdg != NULL && xdg[0] == '/')
		{
			base_dir = xdg;
			sub_dir = AOT_USERDIR_XDG;
		}
		else	sub_dir = ".local/share/" AOT_USERDIR_XDG;
	}
#endif

	/* Reserve room for game_dir/dirname1/dirname2/dirname3/filename.ext. */
	n = strlen(base_dir) + strlen(sub_dir) + 50;
	if (n >= dstsize)
		Sys_Error ("%s: Insufficient bufsize %d. Need at least %d.",
					__thisfunc__, (int)dstsize, (int)n);

	q_snprintf (dst, dstsize, "%s/%s", base_dir, sub_dir);
#if defined(USE_XDG_USERDIR)
	if (using_xdg)
		Sys_MakeParentDirs (dst);
#endif
}

/* Called after main sets host_parms, so COM_CheckParm already sees argv.
 * -userdir overrides both the passwd home and XDG, with no suffix added. */
static const char *Sys_GetUserdir (void)
{
	static char	dst[MAX_OSPATH];
	int		parm = COM_CheckParm ("-userdir");

	if (parm != 0)
	{
		const char	*path = (parm < com_argc - 1) ? com_argv[parm + 1] : NULL;

		if (path == NULL || path[0] == '\0' || path[0] == '-')
			Sys_Error ("-userdir requires a directory path");
		if (strlen(path) + 50 >= sizeof(dst))
			Sys_Error ("-userdir path is too long (max %d)", (int)(sizeof(dst) - 50));

		q_snprintf (dst, sizeof(dst), "%s", path);
		Sys_MakeParentDirs (dst);
	}
	else	Sys_GetDefaultUserdir (dst, sizeof(dst));

	Sys_mkdir (dst, true);
	return dst;
}
#endif	/* DO_USERDIRS */

#endif	/* __USERDIR_H */

