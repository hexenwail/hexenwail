/* SPDX-License-Identifier: GPL-2.0-or-later
 * POSIX directory ABI shared by sys_unix.rs and case_cache.rs.
 * Copyright (C) 1996-1997 Id Software, Inc.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2004-2005 Steven Atkinson <stevenaaus@yahoo.com>
 * Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <sys/stat.h>
#include <time.h>

/* Keep platform layouts and errno on this side of the boundary. */
int64_t HW_UnixClockSeconds (void) { return (int64_t)time(NULL); }
DIR *HW_UnixOpenDir (const char *path) { return opendir(path); }
void HW_UnixCloseDir (DIR *dir) { closedir(dir); }
const char *HW_UnixReadDir (DIR *dir, int *error)
{
	struct dirent *ent;
	if (error) errno = 0;
	ent = readdir(dir);
	if (!ent && error) *error = errno;
	return ent ? ent->d_name : NULL;
}

/* 1: directory, 0: definitely not a directory, -1: indeterminate. */
int HW_UnixDirStat (const char *path, int64_t stamp[6])
{
	struct stat st;
	if (stat(path, &st) != 0)
		return (errno == ENOENT || errno == ENOTDIR) ? 0 : -1;
	if (!S_ISDIR(st.st_mode)) return 0;
	stamp[0] = st.st_dev;
	stamp[1] = st.st_ino;
#ifdef __APPLE__
	stamp[2] = st.st_mtimespec.tv_sec;
	stamp[3] = st.st_mtimespec.tv_nsec;
	stamp[4] = st.st_ctimespec.tv_sec;
	stamp[5] = st.st_ctimespec.tv_nsec;
#else
	stamp[2] = st.st_mtim.tv_sec;
	stamp[3] = st.st_mtim.tv_nsec;
	stamp[4] = st.st_ctim.tv_sec;
	stamp[5] = st.st_ctim.tv_nsec;
#endif
	return 1;
}
