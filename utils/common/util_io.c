/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native ABI for engine/rust/src/tool_io.rs.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "q_stdinc.h"
#include "arch_def.h"
#include "util_io.h"
#include <errno.h>

int HW_ToolErrno (void) { return errno; }

#ifndef PLATFORM_WINDOWS
#include <dirent.h>
#include <fnmatch.h>
#include <sys/stat.h>

/* mode_t, stat and the dirent layout (including symbol redirects) vary
 * by libc and large-file settings. Keep paired directory calls together. */
const int HW_ToolExist = EEXIST;
const int HW_ToolPathname = FNM_PATHNAME;
int HW_ToolMkdir (const char *path) { return mkdir(path, 0777); }

int HW_ToolStat (const char *path, long *size)
{
	struct stat st;
	if (stat(path, &st) != 0)
		return FS_ENT_NONE;
	if (size) *size = (long)st.st_size;
	return S_ISREG(st.st_mode) ? FS_ENT_FILE : S_ISDIR(st.st_mode) ? FS_ENT_DIRECTORY : FS_ENT_NONE;
}

DIR *HW_ToolOpenDir (const char *path) { return opendir(path); }
const char *HW_ToolReadDir (DIR *dir)
{
	struct dirent *entry = readdir(dir);
	return entry ? entry->d_name : NULL;
}
void HW_ToolCloseDir (DIR *dir) { closedir(dir); }
#endif
