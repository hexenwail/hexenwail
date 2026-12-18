/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * quakefs_variadic.c -- the parts of engine/h2shared/quakefs.c that cannot be
 * written in stable Rust, and nothing else.
 *
 * Two reasons, both of them about the boundary rather than the logic, which
 * stays in engine/rust/src/quakefs.rs:
 *
 * 1. FS_MakePath_VA and FS_MakePath_VABUF are C-variadic (quakefs.h:239,242,
 *    thirteen call sites in host.c, host_cmd.c, menu.c, server/host_cmd.c and
 *    sv_ccmds.c).  Rust cannot *define* a C-variadic function on stable --
 *    `c_variadic` is unstable -- so the variadic signature has to be C.  It
 *    formats with q_vsnprintf into the buffer the Rust module hands it and
 *    then applies the same overflow rule the non-variadic do_MakePath does,
 *    so the only thing this file owns is the va_list plumbing.
 *
 * 2. FS_ResolveCasePath reads a directory entry's name out of `struct dirent`.
 *    That struct's layout is glibc's, not the C standard's, and it differs
 *    between the targets this archive is built for; modelling it by hand in
 *    Rust would be an ABI guess where the C is exact.  The function stays here
 *    and the Rust call site reaches it through the same shim.  It is
 *    POSIX-only in the C (#ifndef PLATFORM_WINDOWS below, matching the guard on
 *    the call site), so on Windows neither side has it.
 *
 * This file is per *build*, not per target -- it is not quakefs_target.c --
 * because neither reason above depends on which target is being compiled.
 *
 * It is deliberately NOT added to engine_rs_attach yet: engine/h2shared/quakefs.c
 * still defines both variadic entry points, so compiling this into the engine
 * now would be a duplicate definition.  The commit that removes quakefs.c from
 * the source lists is the one that adds this file to engine_rs_attach, and the
 * differential harness compiles it directly until then.
 */

#include "quakedef.h"

/* 3. A fatal diagnostic whose NAME differs per build.  In an H2W build the
 *    C's Host_Error is a macro for SV_Error (engine/hexenworld/server/host.h:62)
 *    and only SV_Error is ever defined; in every other target it is
 *    Host_Error.  The archive is one object linked into all of them, so a Rust
 *    extern of either name alone would be an undefined reference somewhere --
 *    "Host_Error" in hwsv, "SV_Error" everywhere else.  The name is therefore
 *    chosen here, where the target's own headers are in scope, and the Rust
 *    call site reaches it through this shim.  Forwarded as "%s" so the format
 *    is consumed once, here, rather than re-interpreted by the callee.
 *
 *    Found by building the harness's h2w arm: the port's first link in that
 *    target failed on `undefined reference to Host_Error'. */
FUNC_NORETURN void QuakeFS_TargetHostError (const char *fmt, ...)
{
	va_list	ap;
	char	buf[1024];

	va_start (ap, fmt);
	q_vsnprintf (buf, sizeof (buf), fmt, ap);
	va_end (ap);

#if defined(H2W)
	SV_Error ("%s", buf);
#else
	Host_Error ("%s", buf);
#endif
}

#ifndef PLATFORM_WINDOWS
/* quakefs.c includes this itself for FS_ResolveCasePath; quakedef.h does not,
 * and struct dirent is what that function reads.  The rest are its listing
 * cache's: stat for revalidation, time for the racy check, malloc/errno, and
 * q_tolower, the fold q_strcasecmp uses. */
#include "q_ctype.h"
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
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

/* LOOKUP BATCHES (#1225).  A map load asks for every texture under several
 * names, extensions and sidecar suffixes in every searchpath, and nearly all of
 * those lookups miss.  Each miss used to cost a stat per searchpath plus one per
 * directory on the way down, because the listing cache below re-validates a
 * directory on every use.  Inside a batch a directory is validated once and
 * then trusted, its absence included, so a miss in a kept or absent directory
 * costs no syscall at all.
 *
 * A batch is a synchronous stretch of loading: Mod_ForName, one replacement
 * texture search, or a whole loading plaque.  Batches nest; the outermost
 * begin starts a new generation, so every batch re-validates what it uses
 * once, and anything changed on disk between two loads is seen by the next.
 * Outside a batch nothing changes: every lookup re-validates as it always did,
 * which keeps a file created mid-session (a cfg written in an editor, then
 * exec'd) visible at once.  Host_Error resets the depth, since its longjmp can
 * leave a batch without its end.
 *
 * Inside a batch the disk is assumed not to change.  A file or directory
 * created mid-batch is invisible for the rest of it unless the writer calls
 * FS_LookupBatchInvalidate, which starts a new generation in place: FS_WriteFile
 * and a finished HexenWorld download do; a bare fopen does not.  A searchpath
 * change (gamedir, HexenWorld gamedir, a Quake mount) does too, since
 * img_load.c's directory answers depend on the searchpaths as well as the
 * disk.  So a generation means one disk and one set of searchpaths. */
static int		fs_batch_depth;
static unsigned int	fs_batch_gen;
static unsigned int	fs_batch_resets;

void FS_LookupBatchBegin (void)
{
	if (fs_batch_depth++ == 0 && ++fs_batch_gen == 0)
		fs_batch_gen = 1;
}

void FS_LookupBatchEnd (void)
{
	if (fs_batch_depth > 0)
		fs_batch_depth--;
}

void FS_LookupBatchReset (void)
{
	fs_batch_depth = 0;
	fs_batch_resets++;
}

unsigned int FS_LookupBatchResets (void)
{
	return fs_batch_resets;
}

unsigned int FS_LookupBatchGeneration (void)
{
	return fs_batch_depth ? fs_batch_gen : 0;
}

/* The engine wrote a file: a batch still open sees the disk afresh from here,
 * so what it now holds is found in the same batch (a HexenWorld download is
 * written and then loaded under one loading plaque). */
void FS_LookupBatchInvalidate (void)
{
	if (fs_batch_depth && ++fs_batch_gen == 0)
		fs_batch_gen = 1;
}

#ifndef PLATFORM_WINDOWS
/* The C original's case-insensitive fallback for loose files: walk the path
 * one component at a time, matching each against the directory's entries with
 * q_strcasecmp.  Only macOS and Windows have case-insensitive filesystems by
 * default, and Windows does not compile this, so in practice this is the
 * "user typed the wrong case on Linux" path -- and the path every MISS takes,
 * since the caller tries it whenever the exact-case name is absent.
 *
 * THE LISTING CACHE.  The C original opened and read the whole directory for
 * every component of every lookup, and most lookups are misses: a texture is
 * tried under several names and extensions in every searchpath.  Storm over
 * Thyrion keeps 3,575 loose files in sot/textures, so each miss re-read that
 * directory, and loading its courtyard spent ~31 s of 35 s in getdents64.
 * Each directory is now read once and kept as a case-folded hash of its names.
 *
 * The answers are the walk's:
 *  - Folding is q_strcasecmp itself (ASCII A-Z only), so two names share a
 *    slot exactly when the walk would have called them equal.
 *  - Names that differ only in case: the first one readdir yields wins, the
 *    one the walk's early `break` stopped at.  Like the walk, this assumes
 *    readdir lists an unchanged directory in the same order every time.
 *  - A miss ("no entry in any case") comes from the same table.
 *  - What the walk failed on still fails: a component that is a file
 *    (ENOTDIR), an unreadable or vanished directory, an empty component; and a
 *    component past MAX_QPATH-1 bytes is truncated the same way.
 *  - No exact-case shortcut: "textures" existing does not mean readdir yields
 *    it before "Textures", so every component goes through the table.
 *
 * INVALIDATION.  Every use stats the directory and keeps the listing only if
 * st_dev, st_ino, st_mtim and st_ctim all still match.  Adding, removing or
 * renaming an entry moves mtime and ctime; replacing the directory (renamed
 * away, deleted and recreated, a symlink retargeted) moves dev/ino; ctime also
 * catches chmod and a tool that puts mtime back afterwards (tar, rsync -t,
 * cp -a), since ctime cannot be set.  A listing is kept only if both stamps
 * were more than CASEDIR_RACY_SECS old when it was read (git's "racy" rule): a
 * change landing in the same timestamp tick as the read would leave the stat
 * unchanged, so a recently changed directory -- the userdir right after a
 * screenshot or save -- is re-read on every use until it settles.  That covers
 * timestamps as coarse as FAT's 2 s.
 *
 * The racy rule carries correctness, not just caution: on tmpfs about a third
 * of the unlinks right after a rename left mtime and ctime unchanged, and ZFS
 * left both unchanged on 19,410 of 20,000 back-to-back changes.  Shortening
 * CASEDIR_RACY_SECS, or comparing stamps at less than second resolution, would
 * keep stale listings.
 *
 * The rule assumes the clock only moves forward: a kept stamp is older than
 * any stamp a later change can get.  An NTP step, a manual date change or a VM
 * snapshot restore breaks that, so the newest time() seen is remembered, and
 * a reading earlier than that flushes the whole cache.  Listings read after
 * the flush are judged against the stepped-back clock, so a stamp from the
 * "future" stays unsettled until the clock passes it.
 *
 * st_mtim/st_ctim are POSIX.1-2008 (st_*timespec on Apple).  The dormant
 * OS/2, HP-UX, IRIX and SunOS arms of common/arch_def.h predate that and would
 * not compile this; none is a build target.
 *
 * Where it can still be wrong, and the walk could not: a filesystem that does
 * not move a directory's stamps when its entries change, one that serves stale
 * attributes (NFS attribute caching, FUSE attr timeouts), and a file server
 * whose clock runs far enough behind ours that a fresh change looks settled.
 *
 * MEMORY.  At most CASEDIR_MAXDIRS directories and CASEDIR_MAXBYTES bytes.  A
 * listing that would cross either bound flushes the whole cache first: a game
 * touches a few hundred directories, so a flush is a one-off re-read rather
 * than thrash, and it needs no LRU bookkeeping.  A single directory over the
 * byte bound answers its one lookup and is dropped.  QuakeFS_CaseCacheFlush
 * frees everything; FS_Gamedir calls it, as the old game's directories are no
 * longer searched.  The stat check alone keeps the answers right either way.
 *
 * When anything here fails (stat, an allocation) the component falls back to
 * the walk itself, casedir_scan, so the cache can make a lookup slower but
 * never different.
 *
 * Single-threaded, like the rest of the file layer: the engine's one other
 * thread, host_async.c's save worker, copies with fopen and Sys_FindFirst and
 * never resolves a path. */
#define CASEDIR_BUCKETS		256
/* Absent directories are kept too inside a batch, one entry each. */
#define CASEDIR_MAXDIRS		4096
#define CASEDIR_MAXBYTES	(16 * 1024 * 1024)
#define CASEDIR_RACY_SECS	2

#if defined(__APPLE__)
#define CASEDIR_MTIM(st)	((st)->st_mtimespec)
#define CASEDIR_CTIM(st)	((st)->st_ctimespec)
#else
#define CASEDIR_MTIM(st)	((st)->st_mtim)
#define CASEDIR_CTIM(st)	((st)->st_ctim)
#endif

typedef struct casedir_s
{
	struct casedir_s	*next;
	unsigned int	pathhash;
	dev_t		dev;
	ino_t		ino;
	struct timespec	mtim, ctim;
	unsigned int	mask;		/* slot count - 1; a power of two */
	unsigned int	*slots;		/* 1 + offset into names; 0 is empty */
	char		*names;		/* every d_name, NUL-separated, in readdir order */
	size_t		bytes;		/* what this listing charges CASEDIR_MAXBYTES */
	unsigned int	batch_gen;	/* validated in this lookup batch; 0 never */
	qboolean	absent;		/* no directory here: no listing, only batch_gen */
	qboolean	unkept;		/* a listing this batch could not keep (a readdir
					 * error, or over the byte bound): no listing, and
					 * FS_CaseKnownAbsent has no proof under it */
	qboolean	racy;		/* too fresh to keep past its batch */
	qboolean	twins;		/* two names differ only in case */
	char		path[1];	/* the directory, spelled as the walk built it */
} casedir_t;

static casedir_t	*casedir_table[CASEDIR_BUCKETS];
static int		casedir_count;
static size_t		casedir_bytes;
static time_t		casedir_clock_high;	/* newest time() seen */

/* FNV-1a, folded with q_tolower for names, exact for directory paths. */
static unsigned int casedir_hash (const char *s, qboolean fold)
{
	unsigned int	h = 2166136261u;

	for ( ; *s; s++)
		h = (h ^ (unsigned char)(fold ? q_tolower(*s) : *s)) * 16777619u;
	return h;
}

static void casedir_free (casedir_t *d)
{
	free (d->slots);
	free (d->names);
	free (d);
}

static void casedir_remove (casedir_t *d)
{
	casedir_t	**pp = &casedir_table[d->pathhash % CASEDIR_BUCKETS];

	while (*pp != d)
		pp = &(*pp)->next;
	*pp = d->next;
	casedir_count--;
	casedir_bytes -= d->bytes;
	casedir_free (d);
}

void QuakeFS_CaseCacheFlush (void)
{
	casedir_t	*d, *next;
	int		i;

	for (i = 0; i < CASEDIR_BUCKETS; i++)
	{
		for (d = casedir_table[i]; d; d = next)
		{
			next = d->next;
			casedir_free (d);
		}
		casedir_table[i] = NULL;
	}
	casedir_count = 0;
	casedir_bytes = 0;
}

static void casedir_append (char *buf, const char *name)
{
	q_strlcat (buf, "/", MAX_OSPATH);
	q_strlcat (buf, name, MAX_OSPATH);
}

/* The C original's walk, for one component: what the cache must answer like,
 * and its fallback. */
static qboolean casedir_scan (char *buf, const char *component)
{
	DIR		*dir;
	struct dirent	*ent;

	dir = opendir (buf);
	if (!dir)
		return false;
	while ((ent = readdir(dir)) != NULL)
	{
		if (!q_strcasecmp(ent->d_name, component))
		{
			casedir_append (buf, ent->d_name);
			closedir (dir);
			return true;
		}
	}
	closedir (dir);
	return false;
}

/* One opendir/readdir pass into a new listing.  NULL if the directory will not
 * open or memory runs out; the caller then walks.  *partial is set when readdir
 * stopped on an error rather than at the end: the walk would have matched
 * against that same prefix, so it answers this lookup, but it is not kept. */
static casedir_t *casedir_read (const char *path, unsigned int pathhash,
				const struct stat *st, qboolean *partial)
{
	DIR		*dir;
	struct dirent	*ent;
	casedir_t	*d = NULL;
	char		*names = NULL, *p;
	unsigned int	*ofs = NULL, *u;
	size_t		used = 0, cap = 0, n = 0, ncap = 0, len, i;
	size_t		pathlen = strlen (path);
	unsigned int	nslots, h, k;

	*partial = false;
	dir = opendir (path);
	if (!dir)
		return NULL;
	for (;;)
	{
		errno = 0;
		ent = readdir (dir);
		if (!ent)
		{
			if (errno)
				*partial = true;
			break;
		}
		len = strlen (ent->d_name) + 1;
		if (used + len > cap)
		{
			size_t	newcap = cap ? cap : 4096;

			while (newcap < used + len)
				newcap *= 2;
			/* offsets are 32-bit; no real directory comes near this */
			if (newcap > 0x7fffffff)
				goto fail;
			p = (char *) realloc (names, newcap);
			if (!p)
				goto fail;
			names = p;
			cap = newcap;
		}
		if (n == ncap)
		{
			ncap = ncap ? ncap * 2 : 256;
			if (ncap > 0x3fffffff)
				goto fail;
			u = (unsigned int *) realloc (ofs, ncap * sizeof(*ofs));
			if (!u)
				goto fail;
			ofs = u;
		}
		memcpy (names + used, ent->d_name, len);
		ofs[n++] = (unsigned int) used;
		used += len;
	}
	closedir (dir);
	dir = NULL;

	nslots = 16;
	while (nslots < n * 2)
		nslots <<= 1;
	d = (casedir_t *) calloc (1, sizeof(casedir_t) + pathlen);
	if (!d)
		goto fail;
	d->slots = (unsigned int *) calloc (nslots, sizeof(unsigned int));
	if (!d->slots)
		goto fail;
	if (used && used < cap && (p = (char *) realloc (names, used)) != NULL)
		names = p;
	d->names = names;
	names = NULL;
	d->mask = nslots - 1;

	for (i = 0; i < n; i++)
	{
		const char	*name = d->names + ofs[i];

		h = casedir_hash (name, true) & d->mask;
		while ((k = d->slots[h]) != 0)
		{
			if (!q_strcasecmp(d->names + k - 1, name))
			{
				d->twins = true;
				break;	/* a case twin: the one readdir gave first stays */
			}
			h = (h + 1) & d->mask;
		}
		if (!k)
			d->slots[h] = ofs[i] + 1;
	}
	free (ofs);

	d->pathhash = pathhash;
	d->dev = st->st_dev;
	d->ino = st->st_ino;
	d->mtim = CASEDIR_MTIM(st);
	d->ctim = CASEDIR_CTIM(st);
	d->bytes = sizeof(casedir_t) + pathlen + used + (size_t)nslots * sizeof(unsigned int);
	memcpy (d->path, path, pathlen + 1);
	return d;

fail:
	if (dir)
		closedir (dir);
	if (d)
		casedir_free (d);
	free (names);
	free (ofs);
	return NULL;
}

static const char *casedir_find (const casedir_t *d, const char *name)
{
	unsigned int	h = casedir_hash (name, true) & d->mask, k;

	/* the table is at most half full, so an empty slot ends every probe */
	while ((k = d->slots[h]) != 0)
	{
		if (!q_strcasecmp(d->names + k - 1, name))
			return d->names + k - 1;
		h = (h + 1) & d->mask;
	}
	return NULL;
}

static qboolean casedir_unchanged (const casedir_t *d, const struct stat *st)
{
	return d->dev == st->st_dev && d->ino == st->st_ino
		&& d->mtim.tv_sec == CASEDIR_MTIM(st).tv_sec
		&& d->mtim.tv_nsec == CASEDIR_MTIM(st).tv_nsec
		&& d->ctim.tv_sec == CASEDIR_CTIM(st).tv_sec
		&& d->ctim.tv_nsec == CASEDIR_CTIM(st).tv_nsec;
}

static void casedir_insert (casedir_t *d, unsigned int bucket)
{
	if (casedir_count + 1 > CASEDIR_MAXDIRS
	 || casedir_bytes + d->bytes > CASEDIR_MAXBYTES)
		QuakeFS_CaseCacheFlush ();
	d->next = casedir_table[bucket];
	casedir_table[bucket] = d;
	casedir_count++;
	casedir_bytes += d->bytes;
}

/* Inside a batch, remember that path is no directory (absent), or that its
 * listing could not be kept (!absent: an unkept stub), so the batch's next
 * FS_CaseKnownAbsent under it costs nothing.  Outside one there is nothing to
 * keep: the next use stats again anyway. */
static void casedir_keep_stub (const char *path, unsigned int pathhash, unsigned int gen,
			       qboolean absent)
{
	size_t		pathlen = strlen (path);
	casedir_t	*d;

	if (!gen)
		return;
	d = (casedir_t *) calloc (1, sizeof(casedir_t) + pathlen);
	if (!d)
		return;
	d->pathhash = pathhash;
	d->absent = absent;
	d->unkept = !absent;
	d->batch_gen = gen;
	d->bytes = sizeof(casedir_t) + pathlen;
	memcpy (d->path, path, pathlen + 1);
	casedir_insert (d, pathhash % CASEDIR_BUCKETS);
}

/* What casedir_get returns for a path that is no directory at all: stat said
 * ENOENT or ENOTDIR, or found a non-directory, so opendir would fail there too
 * and the walk's answer -- a miss -- is already known. */
static casedir_t	casedir_absent;

/* The listing of `path`, current as of this call.  *kept says whether it is in
 * the table; if not, the caller frees it after its one lookup.  &casedir_absent
 * is a miss; NULL means "walk this component instead". */
static casedir_t *casedir_get (const char *path, qboolean *kept)
{
	struct stat	st;
	casedir_t	*d;
	unsigned int	ph = casedir_hash (path, false);
	unsigned int	bucket = ph % CASEDIR_BUCKETS;
	time_t		now;
	qboolean	partial;
	unsigned int	gen = FS_LookupBatchGeneration ();

	/* The clock is read before the stat and the readdir, the earliest moment
	 * the listing can reflect; reading it later would only loosen the racy
	 * test below.  A clock that went backwards voids every kept listing (see
	 * the design comment), and is checked before the table is searched. */
	now = time (NULL);
	if (now < casedir_clock_high)
		QuakeFS_CaseCacheFlush ();
	casedir_clock_high = now;

	for (d = casedir_table[bucket]; d; d = d->next)
	{
		if (d->pathhash == ph && !strcmp(d->path, path))
			break;
	}

	/* Already validated in this batch (#1225): no stat. */
	if (gen && d && d->batch_gen == gen && !d->unkept)
	{
		*kept = true;
		return d->absent ? &casedir_absent : d;
	}

	if (stat(path, &st) != 0)
	{
		int	err = errno;

		if (d)
			casedir_remove (d);
		if (err != ENOENT && err != ENOTDIR)
			return NULL;
		casedir_keep_stub (path, ph, gen, true);
		return &casedir_absent;
	}
	if (!S_ISDIR(st.st_mode))
	{
		if (d)
			casedir_remove (d);
		casedir_keep_stub (path, ph, gen, true);
		return &casedir_absent;
	}
	if (d && !d->absent && !d->unkept && !d->racy && casedir_unchanged(d, &st))
	{
		d->batch_gen = gen;
		*kept = true;
		return d;
	}
	if (d)
		casedir_remove (d);

	d = casedir_read (path, ph, &st, &partial);
	if (!d)
		return NULL;
	d->racy = !(CASEDIR_MTIM(&st).tv_sec + CASEDIR_RACY_SECS < now
		&& CASEDIR_CTIM(&st).tv_sec + CASEDIR_RACY_SECS < now);
	/* A racy listing is right as of this read, so it can answer the rest of
	 * the batch; it is never trusted past it. */
	*kept = !partial && (!d->racy || gen) && d->bytes <= CASEDIR_MAXBYTES;
	if (*kept)
	{
		d->batch_gen = gen;
		casedir_insert (d, bucket);
	}
	else
		casedir_keep_stub (path, ph, gen, false);
	return d;
}

/* An unkept stub from this batch: the listing is not proof, and reading it
 * again would cost a hit the whole directory (#1225). */
static qboolean casedir_unkept (const char *path)
{
	unsigned int	ph = casedir_hash (path, false);
	unsigned int	gen = FS_LookupBatchGeneration ();
	casedir_t	*d;

	for (d = casedir_table[ph % CASEDIR_BUCKETS]; d; d = d->next)
	{
		if (d->pathhash == ph && !strcmp(d->path, path))
			return d->unkept && d->batch_gen == gen;
	}
	return false;
}

/* FS_CaseKnownAbsent -- inside a batch, whether the listings prove that no
 * file of any case, and so not the exact-case one either, is at relpath under
 * basedir.  No syscall once the listings are validated.  It answers false
 * (look the usual way) whenever the proof does not hold: no batch, a path the
 * walk would not spell as the filesystem does (an empty, "." or ".."
 * component, a backslash, a non-ASCII byte, whose case q_strcasecmp does not
 * fold), a directory it could not read or keep (a readdir error part way,
 * a listing over the byte bound), a component found under another
 * spelling in a directory holding case twins (the exact path could go through
 * the twin the walk did not take; a component of no case at all is still
 * proof), and macOS,
 * whose readdir can return a normalisation that stat would still match. */
qboolean FS_CaseKnownAbsent (const char *basedir, const char *relpath)
{
	char		buf[MAX_OSPATH], component[MAX_QPATH];
	const char	*p, *end;
	size_t		len;

#if defined(__APPLE__)
	return false;
#endif
	if (!FS_LookupBatchGeneration () || !*relpath)
		return false;
	for (p = relpath; *p; p++)
	{
		if ((unsigned char)*p >= 0x80 || *p == '\\')
			return false;
	}
	q_strlcpy (buf, basedir, sizeof(buf));
	for (p = relpath; ; p = end + 1)
	{
		casedir_t	*d;
		const char	*real;
		qboolean	kept, twins;

		end = strchr (p, '/');
		if (!end)
			end = p + strlen (p);
		len = end - p;
		if (!len || len >= sizeof(component) ||
		    (len == 1 && p[0] == '.') || (len == 2 && p[0] == '.' && p[1] == '.'))
			return false;
		memcpy (component, p, len);
		component[len] = '\0';

		if (casedir_unkept (buf))
			return false;
		d = casedir_get (buf, &kept);
		if (d == &casedir_absent)
			return true;
		if (!d)
			return false;
		/* A listing too big to keep, or cut short by a readdir error, is
		 * no proof that a name is missing: look the usual way. */
		if (!kept)
		{
			casedir_free (d);
			return false;
		}
		real = casedir_find (d, component);
		/* The exact spelling could be a twin the table did not keep. */
		twins = real && d->twins && strcmp (real, component);
		if (real)
			casedir_append (buf, real);
		if (!real)
			return true;	/* no entry of any case, twins or not */
		if (twins)
			return false;
		if (!*end)
			return false;
	}
}

qboolean FS_ResolveCasePath (const char *basedir, const char *relpath, char *resolved)
{
	char		buf[MAX_OSPATH];
	const char	*p, *end;

	q_strlcpy (buf, basedir, sizeof(buf));

	p = relpath;
	while (*p)
	{
		char		component[MAX_QPATH];
		size_t		len;
		qboolean	found, kept;
		casedir_t	*d;

		/* extract next path component */
		end = p;
		while (*end && *end != '/')
			end++;
		len = end - p;
		if (len >= sizeof(component))
			len = sizeof(component) - 1;
		memcpy (component, p, len);
		component[len] = '\0';

		d = casedir_get (buf, &kept);
		if (d == &casedir_absent)
			found = false;
		else if (d)
		{
			const char	*real = casedir_find (d, component);

			found = (real != NULL);
			if (found)
				casedir_append (buf, real);
			if (!kept)
				casedir_free (d);
		}
		else
			found = casedir_scan (buf, component);
		if (!found)
			return false;

		p = end;
		if (*p == '/')
			p++;
	}

	q_strlcpy (resolved, buf, MAX_OSPATH);
	return true;
}
#endif	/* !PLATFORM_WINDOWS */
