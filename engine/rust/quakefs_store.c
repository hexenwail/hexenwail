/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * quakefs_store.c -- the folders the OS knows Quake's stores by (#1186): the
 * half of engine/rust/src/quakestore.rs that has to be C.
 *
 * Copyright (C) 1996-2001 Id Software, Inc.
 * Copyright (C) 2002-2005 John Fitzgibbons and others
 * Copyright (C) 2007-2008 Kristian Duske
 * Copyright (C) 2010-2014 QuakeSpasm developers
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Adapted from Ironwail, https://github.com/andrei-drexler/ironwail, at
 * d5979e289c788f24df5ede727a41386c864ca731: Quake/sys_sdl_unix.c's
 * Sys_GetSteamDir (the home folder it starts from), and Quake/sys_sdl_win.c's
 * Sys_GetRegistryString, Sys_GetSteamDir, Sys_StripTrailingSlashes,
 * Sys_GetGOGQuakeDir, Sys_GetGOGQuakeEnhancedDir and the ProgramData folder
 * Sys_GetEGSManifestDir and Sys_GetEGSLauncherData start from.
 *
 * C for the reason quakefs_variadic.c is: what is read here is the
 * platform's layout, not the C standard's -- struct passwd, HKEY and the
 * wide-character registry and shell calls -- and guessing it in Rust would be
 * an ABI guess where the C headers are exact.  Everything else -- which
 * folders, in what order, and the Steam, GOG and Epic files -- is the Rust.
 *
 * Two deviations from Ironwail:
 * - The home folder is $HOME first and the password entry second; Ironwail
 *   asks the password entry first.  $HOME is the folder Steam's own launcher
 *   resolves ~/.steam against, and it lets a test point the lookup at a fake
 *   Steam library without touching the real one.
 * - ProgramData comes from SHGetFolderPathW (CSIDL_COMMON_APPDATA), not
 *   SHGetKnownFolderPath (FOLDERID_ProgramData).  The same folder, but in
 *   shell32 alone, which every Windows target already links; the newer call
 *   also needs ole32 for CoTaskMemFree.
 *
 * The browser build has no stores to look in, and Ironwail looks for GOG and
 * Epic only on Windows, so those roots are 0 everywhere else.
 */

#include "quakedef.h"

#if defined(PLATFORM_WINDOWS)
#include <windows.h>
#include <shlobj.h>
#elif !defined(__EMSCRIPTEN__)
#include <pwd.h>
#include <stdlib.h>
#include <unistd.h>
#endif

/* Which root: the ROOT_* constants in quakestore.rs. */
#define	QUAKE_STORE_HOME		0	/* Unix: Steam's four folders are under it */
#define	QUAKE_STORE_STEAM		1	/* Windows: HKCU Valve\Steam SteamPath */
#define	QUAKE_STORE_GOG			2	/* Windows: GOG's Quake */
#define	QUAKE_STORE_GOG_ENHANCED	3	/* Windows: GOG's Quake Enhanced */
#define	QUAKE_STORE_PROGRAMDATA		4	/* Windows: the Epic launcher's records */

int QuakeFS_StoreRoot (int which, char *out, size_t outsize);

#if defined(PLATFORM_WINDOWS)
/* Sys_GetRegistryString: a REG_SZ value as UTF-8. */
static qboolean store_registry (HKEY root, const wchar_t *dir, const wchar_t *keyname,
				char *out, size_t maxchars)
{
	LSTATUS		err;
	HKEY		key;
	WCHAR		wpath[MAX_PATH + 1];
	DWORD		size, type;

	if (!maxchars)
		return false;
	*out = 0;

	err = RegOpenKeyExW (root, dir, 0, KEY_READ, &key);
	if (err != ERROR_SUCCESS)
		return false;

	/* the value need not end in a NUL:
	 * https://docs.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regqueryvalueexw#remarks */
	err = RegQueryValueExW (key, keyname, NULL, &type, NULL, &size);
	if (err != ERROR_SUCCESS || type != REG_SZ || size > sizeof (wpath) - sizeof (wpath[0]))
	{
		RegCloseKey (key);
		return false;
	}

	err = RegQueryValueExW (key, keyname, NULL, &type, (BYTE *)wpath, &size);
	RegCloseKey (key);
	if (err != ERROR_SUCCESS || type != REG_SZ)
		return false;

	wpath[size / sizeof (wpath[0])] = 0;

	if (WideCharToMultiByte (CP_UTF8, 0, wpath, -1, out, (int) maxchars, NULL, NULL) != 0)
		return true;
	*out = 0;
	return false;
}

/* Sys_StripTrailingSlashes: GOG's paths end in a backslash. */
static qboolean store_strip_slashes (char *path)
{
	size_t i = strlen (path);
	while (i > 0 && (path[i-1] == '\\' || path[i-1] == '/'))
		path[--i] = 0;
	return i > 0;
}
#endif

int QuakeFS_StoreRoot (int which, char *out, size_t outsize)
{
	if (!outsize)
		return 0;
	out[0] = 0;

#if defined(__EMSCRIPTEN__)
	(void) which;
	return 0;
#elif defined(PLATFORM_WINDOWS)
	switch (which)
	{
	case QUAKE_STORE_STEAM:
		return store_registry (HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", out, outsize);
	case QUAKE_STORE_GOG:
		return store_registry (HKEY_LOCAL_MACHINE,
				L"SOFTWARE\\Wow6432Node\\GOG.com\\Games\\1435828198", L"path",
				out, outsize) && store_strip_slashes (out);
	case QUAKE_STORE_GOG_ENHANCED:
		return store_registry (HKEY_LOCAL_MACHINE,
				L"SOFTWARE\\Wow6432Node\\GOG.com\\Games\\1739637082", L"path",
				out, outsize) && store_strip_slashes (out);
	case QUAKE_STORE_PROGRAMDATA:
	{
		WCHAR	wpath[MAX_PATH];
		if (SHGetFolderPathW (NULL, CSIDL_COMMON_APPDATA, NULL, SHGFP_TYPE_CURRENT, wpath) != S_OK)
			return 0;
		if (WideCharToMultiByte (CP_UTF8, 0, wpath, -1, out, (int) outsize, NULL, NULL) == 0)
		{
			out[0] = 0;
			return 0;
		}
		return 1;
	}
	}
	return 0;
#else
	if (which == QUAKE_STORE_HOME)
	{
		const char	*home = getenv ("HOME");
		if (!home || !*home)
		{
			struct passwd	*pwent = getpwuid (getuid ());
			home = pwent ? pwent->pw_dir : NULL;
		}
		if (!home || !*home)
			return 0;
		if ((size_t) q_snprintf (out, outsize, "%s", home) >= outsize)
		{
			out[0] = 0;
			return 0;
		}
		return 1;
	}
	return 0;
#endif
}
