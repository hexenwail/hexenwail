/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * quakefs_variadic.c -- the parts of engine/h2shared/quakefs.c that cannot be
 * written in stable Rust, and nothing else.
 *
 * Two reasons, both of them about the boundary rather than the logic, which
 * stays in engine/rust/src/quakefs.rs:
 *
 * 1. FS_MakePath_VA and FS_MakePath_VABUF are C-variadic. Rust cannot
 *    define a C-variadic function on stable --
 *    `c_variadic` is unstable -- so the variadic signature has to be C.  It
 *    formats with q_vsnprintf into the buffer the Rust module hands it and
 *    then applies the same overflow rule the non-variadic do_MakePath does,
 *    so the only thing this file owns is the va_list plumbing.
 *
 * 2. Directory iteration and timestamps use native struct dirent, struct
 *    stat and time_t. The listing cache itself lives in case_cache.rs.
 */

#include "quakedef.h"

#ifndef PLATFORM_WINDOWS
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <sys/stat.h>
#include <time.h>
#endif

/* The Rust side's non-variadic helpers.  Declared rather than included: the
 * Rust module owns them, and these are the only three names this file needs. */
extern char *QuakeFS_GetBuffer (void);
extern size_t QuakeFS_BufferLen (void);
extern int QuakeFS_MakePathPrefix (int base, char *buf, size_t siz);

/* The shared body of the two exported wrappers: the base directory, then the
 * formatted path, then the same `*error` rule do_MakePath applies -- 0 when it
 * fit, 1 when it was truncated, with Con_DPrintf saying so. */
static char *make_path_va (int base, int *error, char *buf, size_t siz,
				const char *format, va_list args)
{
	int	len, ret;

	len = QuakeFS_MakePathPrefix (base, buf, siz);
	if (len < 0)
		goto _bad;

	ret = q_vsnprintf (&buf[len], siz - len, format, args);
	if (ret < (int)siz - len)
	{
		if (error) *error = 0;
	}
	else
	{
	_bad:
		if (error) *error = 1;
		Con_DPrintf ("%s: overflow (string truncated)\n", "do_MakePath");
	}

	return buf;
}

char *FS_MakePath_VA (int base, int *error, const char *format, ...)
{
	va_list	argptr;
	char	*p;

	p = QuakeFS_GetBuffer ();
	va_start (argptr, format);
	p = make_path_va (base, error, p, QuakeFS_BufferLen (), format, argptr);
	va_end (argptr);

	return p;
}

char *FS_MakePath_VABUF (int base, int *error, char *buf, size_t siz, const char *format, ...)
{
	va_list	argptr;
	char	*p;

	va_start (argptr, format);
	p = make_path_va (base, error, buf, siz, format, argptr);
	va_end (argptr);

	return p;
}

#ifndef PLATFORM_WINDOWS
/* Keep platform layouts and errno on this side of the boundary. */
int64_t QuakeFS_Clock (void) { return (int64_t)time(NULL); }
DIR *QuakeFS_OpenDir (const char *path) { return opendir(path); }
void QuakeFS_CloseDir (DIR *dir) { closedir(dir); }
const char *QuakeFS_ReadName (DIR *dir, int *error)
{
	struct dirent *ent;
	errno = 0;
	ent = readdir(dir);
	if (!ent) *error = errno;
	return ent ? ent->d_name : NULL;
}

/* 1: directory, 0: definitely not a directory, -1: indeterminate. */
int QuakeFS_DirStat (const char *path, int64_t stamp[6])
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
#endif	/* !PLATFORM_WINDOWS */
