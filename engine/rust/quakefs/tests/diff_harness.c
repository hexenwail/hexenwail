/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * diff_harness.c -- differential harness for the Rust port of
 * engine/h2shared/quakefs.c.
 *
 * HOW THIS ONE DIFFERS FROM THE OTHER PORTS' HARNESSES.  zone, cmd and the
 * rest link the renamed C original and the Rust module into ONE binary and
 * switch between them through a table of function pointers.  That needs a
 * vtable entry per function, and quakefs.c exports seventy-odd, so this
 * harness instead compiles the same source twice: once with -DIMPL=c_ against
 * the renamed C original, once bare against the Rust module.  Each binary
 * writes its trace to the file named on the command line, and the run script
 * compares the two files byte for byte.
 *
 * Both binaries link the SAME substrate -- the landed Rust ports for zone,
 * hashindex, cvar, cmd, info_str, sizebuf, strlcpy/strlcat and crc -- so the
 * comparison isolates quakefs and nothing else.  Only the true engine surface
 * is stubbed, and it is stubbed once, in this file, for both sides.
 *
 * Each case runs in a forked child.  Several cases exist to reach the C's
 * fatal paths, and a child that dies must not take the run with it; the
 * signal is recorded in the trace, so a port that faults where the C does not
 * is a difference rather than a crash.
 *
 * WHAT IS COMPARED.  Everything the public API exposes and nothing private:
 * quakefs.c keeps fs_searchpaths and its pack structures static, so the
 * harness drives the API -- the getters, the open/read layer, every FS_Load*
 * variant, the listers, the write path -- and records the six exported
 * globals, the bytes each call returns, the diagnostics, and every
 * registration and allocation the implementation performs through the
 * substrate.
 *
 * The C original is compiled per arm (client, SERVERONLY, H2W+SERVERONLY) with
 * the per-target shim compiled the same way, so the predicates and the
 * behaviour hooks are exercised rather than assumed.
 *
 * HOW THE SEARCHPATH ORDER IS PINNED WITHOUT READING IT.  fs_searchpaths and
 * the pack structures are static in quakefs.c, so neither implementation can be
 * asked for its list directly, and inventing an accessor for one side would
 * compare the accessor rather than the port.  Instead the order is tested
 * through what it MEANS: the same file name is placed in the base directory,
 * the gamedir, a pak and a second pak with different contents each time, and
 * the harness records which one each implementation resolves and what bytes it
 * returns.  Resolution order, plus the public getters (FS_GetBasedir,
 * GetUserbase, GetGamedir, GetUserdir, GetPortalsPathID, GetGamedirPathID), the
 * package lookups and the listers, pins the order behaviourally -- which is
 * what parity means here.
 *
 * What is NOT covered, recorded rather than implied: an internal list shape
 * that produced the same answers would pass, and miniz is the same C in both
 * binaries, so its behaviour is not under test.
 */

#include "quakedef.h"
#include "quakefs.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <strings.h>
#include <time.h>
#include <setjmp.h>
#include "sys.h"
#include "miniz.h"
#include <unistd.h>

#ifndef IMPL
#define IMPL
#endif

/* Token-pasting needs two levels: `#define FS_Init CAT(IMPL, FS_Init)` pastes the
 * NAME IMPL rather than its expansion, which leaves the bare (Rust) arm with
 * IMPLfs_filesize and friends undeclared.  CAT(a,b) is the standard fix --
 * the arguments are expanded before CAT_ pastes them. */
#define CAT_(a, b) a##b
#define CAT(a, b) CAT_(a, b)

/* Every entry point the cases drive, through whichever implementation this
 * translation unit was compiled for. */
#define FS_Init			CAT(IMPL, FS_Init)
#define FS_Gamedir		CAT(IMPL, FS_Gamedir)
#define FS_GetGamedir		CAT(IMPL, FS_GetGamedir)
#define FS_GetUserdir		CAT(IMPL, FS_GetUserdir)
#define FS_GetBasedir		CAT(IMPL, FS_GetBasedir)
#define FS_GetUserbase		CAT(IMPL, FS_GetUserbase)
#define FS_GetPortalsPathID	CAT(IMPL, FS_GetPortalsPathID)
#define FS_GetGamedirPathID	CAT(IMPL, FS_GetGamedirPathID)
#define FS_GameNames		CAT(IMPL, FS_GameNames)
#define FS_OpenFile		CAT(IMPL, FS_OpenFile)
#define FS_OpenFile_Silent	CAT(IMPL, FS_OpenFile_Silent)
#define FS_FileExists		CAT(IMPL, FS_FileExists)
#define FS_DirectoryExists	CAT(IMPL, FS_DirectoryExists)
#define FS_FileExistsInPak	CAT(IMPL, FS_FileExistsInPak)
#define FS_FileInGamedir	CAT(IMPL, FS_FileInGamedir)
#define FS_LastFileSource	CAT(IMPL, FS_LastFileSource)
#define FS_LoadMallocFile	CAT(IMPL, FS_LoadMallocFile)
#define FS_LoadStackFile	CAT(IMPL, FS_LoadStackFile)
#define FS_LoadHunkFile		CAT(IMPL, FS_LoadHunkFile)
#define FS_LoadTempFile		CAT(IMPL, FS_LoadTempFile)
#define FS_LoadZoneFile		CAT(IMPL, FS_LoadZoneFile)
#define FS_LoadHunkFileFromOSPath CAT(IMPL, FS_LoadHunkFileFromOSPath)
#define FS_fread		CAT(IMPL, FS_fread)
#define FS_fseek		CAT(IMPL, FS_fseek)
#define FS_ftell		CAT(IMPL, FS_ftell)
#define FS_feof			CAT(IMPL, FS_feof)
#define FS_ferror		CAT(IMPL, FS_ferror)
#define FS_fclose		CAT(IMPL, FS_fclose)
#define FS_OpenFileHandle	CAT(IMPL, FS_OpenFileHandle)
#define FS_WriteFile		CAT(IMPL, FS_WriteFile)
#define FS_CopyFile		CAT(IMPL, FS_CopyFile)
#define FS_CreatePath		CAT(IMPL, FS_CreatePath)
#define FS_IsGamedir		CAT(IMPL, FS_IsGamedir)
#define FS_ListSearchSubdirs	CAT(IMPL, FS_ListSearchSubdirs)
#define FS_BuildMapList		CAT(IMPL, FS_BuildMapList)
#define FS_MapListName		CAT(IMPL, FS_MapListName)
#define FS_GetMapTitle		CAT(IMPL, FS_GetMapTitle)
#define FS_MakePath		CAT(IMPL, FS_MakePath)
#define FS_MakePath_BUF		CAT(IMPL, FS_MakePath_BUF)

/* The exported globals, spelled the same way. */
#define fs_gamedir_nopath	CAT(IMPL, fs_gamedir_nopath)
#define gameflags		CAT(IMPL, gameflags)
#define fs_filesize		CAT(IMPL, fs_filesize)
#define file_from_pak		CAT(IMPL, file_from_pak)

extern qboolean Cmd_Exists(const char *name);

/* The per-target predicates: from the shim for the C arm, from the shim for
 * the Rust arm too -- both link engine/rust/quakefs_target.c, which is the
 * point.  No IMPL prefix. */
extern int QuakeFS_TargetIsH2W(void);
extern int QuakeFS_TargetIsH2WIntegrated(void);
extern int QuakeFS_TargetHasClientCommands(void);
extern void QuakeFS_TargetClientReset(void);
extern void QuakeFS_TargetClientClearState(void);
extern void QuakeFS_TargetClientReinit(void);
extern void QuakeFS_TargetVidLock(void);
extern void QuakeFS_TargetShowList(int num, const char **list);
extern void QuakeFS_TargetSetHwServerinfo(const char *dir);

/*----------------------------------------------------------------------------
 * the trace
 *--------------------------------------------------------------------------*/

#define TRACE_MAX (4 * 1024 * 1024)

static unsigned char trace[TRACE_MAX];
static size_t trace_len;
static int failures;
static int checks;

/* Progress markers, off unless QF_TRACE is set: there is no debugger in the
 * dev shell, so a SIGSEGV is located by the last step that printed. */
static void step(const char *what)
{
	if (getenv("QF_TRACE"))
		fprintf(stderr, "step: %s\n", what);
}

static void rec(const void *p, size_t n)
{
	if (trace_len + n > sizeof trace) {
		failures++;
		fprintf(stderr, "FAIL: trace overflow\n");
		return;
	}
	memcpy(trace + trace_len, p, n);
	trace_len += n;
}

static void rec_int(int v) { rec(&v, sizeof v); }
static void rec_str(const char *s) { rec(s, s ? strlen(s) + 1 : 1); }

static void rec_long(long v) { rec(&v, sizeof v); }

static void check(int ok, const char *fmt, ...)
{
	va_list ap;

	checks++;
	if (ok)
		return;
	failures++;
	fprintf(stderr, "FAIL: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fprintf(stderr, "\n");
}

static void call(const char *what)
{
	rec_int(0x0CA11);
	rec_str(what);
}

/*----------------------------------------------------------------------------
 * the substrate both implementations run on
 *--------------------------------------------------------------------------*/

/* Diagnostics are recorded, so a refusal or a fatal message is part of the
 * comparison rather than noise. */
static jmp_buf err_env;
/* The C original is linked under renamed symbols, so its diagnostics name
 * themselves "c_FS_Init" where the shipping build says "FS_Init".  That is a
 * harness artifact, not a port difference, so it is removed before the message
 * is recorded -- the same normalisation the cmd and wad harnesses do. */
static void normalize_diag(char *buf)
{
	if (strncmp(buf, "c_", 2) == 0)
		memmove(buf, buf + 2, strlen(buf + 2) + 1);
}

static int err_armed;
static int err_calls;
static char err_buf[1024];
/* Everything CON_Printf printed in this case, for check()s on the wording. */
static char con_log[16384];

void CON_Printf(unsigned int flags, const char *fmt, ...)
{
	va_list ap;

	(void)flags;
	va_start(ap, fmt);
	vsnprintf(err_buf, sizeof err_buf, fmt, ap);
	va_end(ap);
	normalize_diag(err_buf);
	rec_int(0x9911);
	rec_str(err_buf);
	if (strlen(con_log) + strlen(err_buf) < sizeof con_log)
		strcat(con_log, err_buf);
}

FUNC_NORETURN void Sys_Error(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(err_buf, sizeof err_buf, fmt, ap);
	va_end(ap);
	normalize_diag(err_buf);

	err_calls++;
	rec_int(0xE44);
	rec_str(err_buf);

	fprintf(stderr, "Sys_Error: %s\n", err_buf);
	if (!err_armed) {
		/* A fatal path reached outside a case that expects one: die loudly
		 * so the run script sees a signal in the trace, as the C does. */
		abort();
	}
	longjmp(err_env, 1);
}

/* The find/stat surface quakefs.c reaches.  Both implementations get this
 * same code, so a difference in the trace is a difference in the port. */
long Sys_filesize(const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0)
		return -1;
	return (long)st.st_size;
}

int Sys_FileType(const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0)
		return -1;
	if (S_ISDIR(st.st_mode))
		return 2;
	return 0;
}

/* sys_fopen.c's non-Windows half: quakefs.c's FS_FOpen calls it. */
FILE *Sys_fopen(const char *path, const char *mode)
{
	return fopen(path, mode);
}

int Sys_mkdir(const char *path, qboolean crash)
{
	(void)crash;
	return mkdir(path, 0755);
}

/* Directory walk: a tiny, deterministic implementation -- collect, sort, hand
 * back one at a time.  Both implementations get this same code, so what the
 * filesystem layer sees is identical and a difference in the trace is a
 * difference in the port. Use the Unix engine's filename matching rules. */
static char find_names[64][256];
static int find_count;
static int find_pos;

static int name_cmp(const void *a, const void *b)
{
	return strcmp((const char *)a, (const char *)b);
}

const char *Sys_FindFirstFile(fsfind_t *ctx, const char *path,
		const char *pattern)
{
	DIR *d;
	struct dirent *de;

	(void)ctx;
	find_count = 0;
	find_pos = 0;
	d = opendir(path);
	if (d) {
		while ((de = readdir(d)) != NULL && find_count < 64) {
			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
				continue;
			if (fnmatch(pattern, de->d_name, FNM_PATHNAME))
				continue;
			snprintf(find_names[find_count],
				sizeof find_names[0], "%s", de->d_name);
			find_count++;
		}
		closedir(d);
	}
	qsort(find_names, (size_t)find_count, sizeof find_names[0], name_cmp);
	if (find_pos >= find_count)
		return NULL;
	return find_names[find_pos++];
}

const char *Sys_FindNextFile(fsfind_t *ctx)
{
	(void)ctx;
	if (find_pos >= find_count)
		return NULL;
	return find_names[find_pos++];
}

void Sys_FindClose(fsfind_t *ctx)
{
	(void)ctx;
}

/* host_parms: com_argc/com_argv are macros over these (common.h:92-93), and
 * the substrate's cmd/cmd.rs reads the symbol by name, so the harness defines
 * it rather than a differently-named copy. */
static char *h_argv[16];
static quakeparms_t h_parms;
quakeparms_t *host_parms;
/* Cmd_AddCommand refuses once the host is initialized; the harness registers
 * commands the way startup does, so this stays false. */
qboolean host_initialized;
/* Globals the substrate reads: the developer cvar, the protocol the engine
 * negotiated, the dedicated flag the shims ask about, and the client state--
 * all of them the same for both arms, so none of them can make the traces
 * differ.  developer and cls are only ever read. */
cvar_t developer;
int sv_protocol;
/* hwsv does not have this symbol at all: hexenworld/server/host.h defines
 * isDedicated as the macro 1, which is exactly why the zone and cmd shims
 * answer that question in C instead of letting Rust read a global. */
#ifndef isDedicated
qboolean isDedicated;
#endif
/* The client state the client-arm hooks reset (cls.demofile, cls.demos).
 * client_static_t does not exist in a SERVERONLY build, and neither does the
 * client-only half of the API -- quakefs.h guards it, so the harness does too. */
#ifndef SERVERONLY
client_static_t cls;
#endif
/* The rest of the system surface quakefs.c reaches. */
int Sys_CopyFile(const char *from, const char *to)
{
	FILE *in = fopen(from, "rb"), *out;
	char buf[4096];
	size_t n;

	if (!in) return -1;
	out = fopen(to, "wb");
	if (!out) { fclose(in); return -1; }
	while ((n = fread(buf, 1, sizeof buf, in)) > 0)
		fwrite(buf, 1, n, out);
	fclose(in); fclose(out);
	return 0;
}
double Sys_DoubleTime(void)
{
	/* Fixed: a clock in the trace would make the two arms differ for reasons
	 * that have nothing to do with the port. */
	return 1.0;
}
int Sys_ListDirectories(const char *path, char dirs[][64], int maxdirs)
{
	DIR *d;
	struct dirent *de;
	struct stat st;
	int n = 0;
	char full[512];

	d = opendir(path);
	if (!d) return 0;
	while ((de = readdir(d)) != NULL && n < maxdirs) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		snprintf(full, sizeof full, "%s/%s", path, de->d_name);
		if (stat(full, &st) != 0 || !S_ISDIR(st.st_mode))
			continue;
		snprintf(dirs[n], 64, "%s", de->d_name);
		n++;
	}
	closedir(d);
	return n;
}

/* The client-arm hook targets.  Only the client arm's shim bodies call these,
 * which is exactly what the arms exist to check. */
void Draw_ReInit(void) { rec_int(0xD201); }
void TexMgr_NewGame(void) { rec_int(0x7C01); }
void VID_Lock(void) { rec_int(0x7A01); }
void Host_ClearMemory(void) { rec_int(0xAC01); }
void Host_ShutdownServer(qboolean crash) { (void)crash; rec_int(0x4501); }
static int saved_gamecode;
void Host_WriteConfiguration(const char *name)
{
	(void)name;
	rec_int(0x4A01);
	saved_gamecode = (int)Cvar_VariableValue("sv_gamecode");
}
void BGM_Stop(void) { rec_int(0xBA01); }
void CL_Disconnect(void) { rec_int(0xC201); }
void M_BuildBindList(void) { rec_int(0x4D01); }
void IN_GyroNewGame(void) { rec_int(0x6701); }
void Con_ShowList(int num, const char **list)
{
	int i;

	rec_int(0xC501);
	rec_int(num);
	for (i = 0; i < num; i++)
		rec_str(list[i]);
}
/* In an H2W build the C's Host_Error is a MACRO for SV_Error
 * (hexenworld/server/host.h:62), so C callers reach SV_Error while the Rust
 * archive calls the name Host_Error directly.  Both have to exist here, and
 * the undef is what lets this file define the name rather than the macro
 * rewriting it into a duplicate of SV_Error. */
#ifdef Host_Error
#undef Host_Error
#endif

static void harness_fatal(const char *fmt, va_list ap)
{
	vsnprintf(err_buf, sizeof err_buf, fmt, ap);
	normalize_diag(err_buf);
	rec_int(0x4E01);
	rec_str(err_buf);
	abort();
}

void Host_Error(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	harness_fatal(fmt, ap);
	va_end(ap);
}

#ifdef H2W
void SV_Error(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	harness_fatal(fmt, ap);
	va_end(ap);
}

/* hwsv's server state, which the port's hwsv arm writes through the shim
 * (svs.info).  The C original and the shim both reach it in this arm. */
#include "server.h"
server_static_t svs;
#endif

/*----------------------------------------------------------------------------
 * the on-disk fixture
 *--------------------------------------------------------------------------*/

static char root[256];
static char base[256];
static char user[256];

static void path_join(char *out, size_t n, const char *a, const char *b)
{
	snprintf(out, n, "%s/%s", a, b);
}

static void write_bytes(const char *path, const void *data, size_t len)
{
	FILE *f = fopen(path, "wb");

	if (!f) {
		fprintf(stderr, "harness: cannot write %s\n", path);
		exit(2);
	}
	fwrite(data, 1, len, f);
	fclose(f);
}

/* A minimal but valid WAD2 PAK: header, one lump table entry, one lump. */
static const char lump_text[] = "HARNESS LUMP PAYLOAD";

static void write_pak(const char *path)
{
	unsigned char buf[12 + 32 + 64];
	int n = 1;
	size_t i;

	memset(buf, 0, sizeof buf);
	memcpy(buf, "PACK", 4);
	buf[4] = n; buf[5] = 0; buf[6] = 0; buf[7] = 0;	/* numlumps */
	buf[8] = 12; buf[9] = 0; buf[10] = 0; buf[11] = 0;	/* infotableofs */
	/* lumpinfo_t at 12: filepos, disksize, size, type, compression, pad, name */
	buf[12] = 44; buf[13] = 0; buf[14] = 0; buf[15] = 0;	/* filepos */
	buf[16] = sizeof lump_text; buf[20] = sizeof lump_text;	/* disksize, size */
	buf[24] = 0;	/* type */
	memcpy(buf + 12 + 16, "HARNESS.LUM", 11);
	for (i = 0; i < sizeof lump_text; i++)
		buf[44 + i] = (unsigned char)lump_text[i];
	write_bytes(path, buf, 44 + sizeof lump_text);
}

/* A zip, built byte by byte here rather than with a writer API: the vendored
 * miniz is compiled with MINIZ_NO_DEFLATE_APIS, so it can read a deflated
 * member but cannot write one.  Building the bytes directly is also what lets
 * the malformed and truncated variants come from the same buffer.  The
 * deflated member's stream is real deflate output, embedded below, so the
 * reader's inflate path is exercised rather than assumed. */

/* raw deflate of "deflated member payload, long enough to compress" */
static const unsigned char deflated_stream[] = {
	0x4b, 0x49, 0x4d, 0xcb, 0x49, 0x2c, 0x49, 0x4d, 0x51, 0xc8, 0x4d, 0xcd,
	0x4d, 0x4a, 0x2d, 0x52, 0x28, 0x48, 0xac, 0xcc, 0xc9, 0x4f, 0x4c, 0xd1,
	0x51, 0xc8, 0xc9, 0xcf, 0x4b, 0x57, 0x48, 0xcd, 0xcb, 0x2f, 0x4d, 0xcf,
	0x50, 0x28, 0xc9, 0x57, 0x48, 0xce, 0xcf, 0x2d, 0x28, 0x4a, 0x2d, 0x2e,
	0x06, 0x00,
};
#define DEFLATED_RAW_LEN 48
#define DEFLATED_CRC 0xd6318ff9u
#define STORED_CRC 0xccba1d93u

static void put16(unsigned char *p, unsigned int v)
{
	p[0] = (unsigned char)(v & 0xff);
	p[1] = (unsigned char)((v >> 8) & 0xff);
}

static void put32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v & 0xff);
	p[1] = (unsigned char)((v >> 8) & 0xff);
	p[2] = (unsigned char)((v >> 16) & 0xff);
	p[3] = (unsigned char)((v >> 24) & 0xff);
}

/* One local file header + name + data.  method 0 = stored, 8 = deflated. */
static size_t zip_local(unsigned char *out, const char *name,
		const unsigned char *data, size_t len, size_t uncomp,
		unsigned long crc, int method)
{
	size_t n = strlen(name), o = 0;

	put32(out + o, 0x04034b50UL); o += 4;
	put16(out + o, 20); o += 2;		/* version needed */
	put16(out + o, 0); o += 2;		/* flags */
	put16(out + o, (unsigned int)method); o += 2;
	put16(out + o, 0); o += 2;		/* time */
	put16(out + o, 0); o += 2;		/* date */
	put32(out + o, crc); o += 4;
	put32(out + o, (unsigned long)len); o += 4;
	put32(out + o, (unsigned long)uncomp); o += 4;
	put16(out + o, (unsigned int)n); o += 2;
	put16(out + o, 0); o += 2;		/* extra len */
	memcpy(out + o, name, n); o += n;
	memcpy(out + o, data, len); o += len;
	return o;
}

static size_t zip_central(unsigned char *out, const char *name,
		size_t local_off, size_t len, size_t uncomp,
		unsigned long crc, int method)
{
	size_t n = strlen(name), o = 0;

	put32(out + o, 0x02014b50UL); o += 4;
	put16(out + o, 20); o += 2;		/* version made by */
	put16(out + o, 20); o += 2;		/* version needed */
	put16(out + o, 0); o += 2;
	put16(out + o, (unsigned int)method); o += 2;
	put16(out + o, 0); o += 2;
	put16(out + o, 0); o += 2;
	put32(out + o, crc); o += 4;
	put32(out + o, (unsigned long)len); o += 4;
	put32(out + o, (unsigned long)uncomp); o += 4;
	put16(out + o, (unsigned int)n); o += 2;
	put16(out + o, 0); o += 2;		/* extra */
	put16(out + o, 0); o += 2;		/* comment */
	put16(out + o, 0); o += 2;		/* disk */
	put16(out + o, 0); o += 2;		/* internal attrs */
	put32(out + o, 0UL); o += 4;		/* external attrs */
	put32(out + o, (unsigned long)local_off); o += 4;
	memcpy(out + o, name, n); o += n;
	return o;
}

#define ZIP_MAX 4096

/* variant: 0 good, 1 central directory signature corrupted, 2 truncated */
static size_t build_zip(unsigned char *out, int variant)
{
	const unsigned char *stored = (const unsigned char *)"stored member payload";
	size_t o = 0, cd = 0, nstored = 21;
	unsigned char central[ZIP_MAX];

	o += zip_local(out + o, "stored.txt", stored, nstored, nstored,
			STORED_CRC, 0);
	{
		size_t off = o;
		o += zip_local(out + o, "deflated.txt", deflated_stream,
				sizeof deflated_stream, DEFLATED_RAW_LEN,
				DEFLATED_CRC, 8);
		cd += zip_central(central + cd, "stored.txt", 0, nstored,
				nstored, STORED_CRC, 0);
		cd += zip_central(central + cd, "deflated.txt", off,
				sizeof deflated_stream, DEFLATED_RAW_LEN,
				DEFLATED_CRC, 8);
	}
	if (variant == 1)
		put32(central, 0xdeadbeefUL);	/* bad central signature */
	{
		size_t cd_off = o;
		memcpy(out + o, central, cd);
		o += cd;
		put32(out + o, 0x06054b50UL); o += 4;
		put16(out + o, 0); o += 2;	/* disk */
		put16(out + o, 0); o += 2;	/* cd disk */
		put16(out + o, 2); o += 2;	/* entries here */
		put16(out + o, 2); o += 2;	/* entries total */
		put32(out + o, (unsigned long)cd); o += 4;
		put32(out + o, (unsigned long)cd_off); o += 4;
		put16(out + o, 0); o += 2;	/* comment len */
	}
	if (variant == 2)
		o = o > 40 ? 40 : o;		/* cut mid central directory */
	return o;
}

static void write_zip_variant(const char *path, int variant)
{
	unsigned char buf[ZIP_MAX];
	size_t n = build_zip(buf, variant);

	write_bytes(path, buf, n);
}

/* Synthetic Raven pk3s (#130): the marked members at their sizes, padded
 * with one-byte fillers.  Identification reads only the central directory,
 * so the payloads are zeros; the CRCs are still right. */
static unsigned long crc32_zeros(size_t n)
{
	unsigned long c = 0xFFFFFFFFUL;
	int k;

	while (n--) {
		for (k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xEDB88320UL & (0UL - (c & 1)));
	}
	return c ^ 0xFFFFFFFFUL;
}

struct pk3_mark { const char *name; size_t size; };

static void write_marked_pk3(const char *path, int members,
			     const struct pk3_mark *marks, int nmarks, int mutant);

static void write_demo_pk3(const char *path, int members)
{
	static const struct pk3_mark marks[] = {
		{ "maplist.txt", 193 }, { "puzzles.txt", 1131 },
		{ "default.cfg", 2793 }, { "gfx.wad", 10732 },
		{ "gfx/palette.lmp", 768 }, { "maps/demo1.bsp", 1896452 },
		{ "strings.txt", 16539 }, { "models/h_cru.mdl", 16896 },
		{ "models/h_nec.mdl", 8052 }, { "models/castrch.mdl", 16996 },
		{ "gfx/menu/netp2.lmp", 7760 }, { "progs.dat", 32 }
	};
	write_marked_pk3(path, members, marks, sizeof marks / sizeof marks[0], 0);
}

/* A pk3 shaped like the Aug. 1997 (0.42) demo's pak0 repacked (#130): the
 * members mark_data1_old_demo[] looks for, at their sizes, padded with
 * one-byte fillers to `members` entries.  `mutant` adds one byte to the
 * first marker, which must drop the identification entirely. */
static void write_old_demo_pk3(const char *path, int members, int mutant)
{
	static const struct pk3_mark marks[] = {
		{ "default.cfg", 2646 }, { "strings.txt", 12300 },
		{ "gfx.wad", 112732 }, { "maps/demo1.bsp", 2440396 },
		{ "models/h_ogre.mdl", 14900 }
	};
	write_marked_pk3(path, members, marks, sizeof marks / sizeof marks[0], mutant);
}

static void write_marked_pk3(const char *path, int members,
			     const struct pk3_mark *marks, int nmarks, int mutant)
{
	unsigned char hdr[512], *central;
	static unsigned char zeros[65536];
	size_t cd = 0, off = 0, left;
	unsigned long crc;
	char name[64];
	int i;
	FILE *f = fopen(path, "wb");

	if (!f) {
		fprintf(stderr, "harness: cannot write %s\n", path);
		exit(2);
	}
	central = malloc((size_t)members * 128);
	for (i = 0; i < members; i++) {
		size_t size, n;

		if (i < nmarks) {
			snprintf(name, sizeof name, "%s", marks[i].name);
			size = marks[i].size + (size_t)(mutant && i == 0 ? 1 : 0);
		} else {
			snprintf(name, sizeof name, "filler/%04d.txt", i);
			size = 1;
		}
		crc = crc32_zeros(size);
		/* zip_local copies the payload too; write the header alone and
		 * stream the zeros after it. */
		n = zip_local(hdr, name, zeros, 0, size, crc, 0);
		put32(hdr + 18, (unsigned long)size);	/* compressed size */
		fwrite(hdr, 1, n, f);
		for (left = size; left; left -= (left < sizeof zeros ? left : sizeof zeros))
			fwrite(zeros, 1, left < sizeof zeros ? left : sizeof zeros, f);
		cd += zip_central(central + cd, name, off, size, size, crc, 0);
		off += n + size;
	}
	fwrite(central, 1, cd, f);
	put32(hdr, 0x06054b50UL);
	put16(hdr + 4, 0); put16(hdr + 6, 0);
	put16(hdr + 8, (unsigned int)members); put16(hdr + 10, (unsigned int)members);
	put32(hdr + 12, (unsigned long)cd); put32(hdr + 16, (unsigned long)off);
	put16(hdr + 20, 0);
	fwrite(hdr, 1, 22, f);
	fclose(f);
	free(central);
}

static void fixture_setup(void)
{
	const char *demo = getenv("QF_BASEDIR");
	char p[512];

	step("fixture: mkdir root/user");
	/* The root must be the SAME path in both arms or every path in the trace
	 * differs by the pid -- and the run script wipes it between the two runs,
	 * so the second arm does not inherit the first's userdir. */
	if (demo && *demo && getenv("QF_ROOT"))
		snprintf(root, sizeof root, "%s", getenv("QF_ROOT"));
	else if (demo && *demo)
		snprintf(root, sizeof root, "/tmp/quakefs-harness-%d", (int)getpid());
	else
		snprintf(root, sizeof root, "/tmp/quakefs-harness-%d", (int)getpid());
	snprintf(user, sizeof user, "%s/user", root);
	mkdir(root, 0755);
	mkdir(user, 0755);

	if (demo && *demo) {
		/* FS_Init identifies the installation from known paks by size and
		 * CRC (check_known_paks), so a hand-built pak0.pak cannot pass it --
		 * "Unable to find a proper Hexen II installation" is what the first
		 * attempt got.  The demo data the engine smoke tests use is a real
		 * install, so the base comes from there and this harness only owns
		 * the userdir, which is where its own archives go. */
		step("fixture: using QF_BASEDIR");
		snprintf(base, sizeof base, "%s", demo);
	} else {
		step("fixture: synthetic base (no QF_BASEDIR)");
		snprintf(base, sizeof base, "%s/base", root);
		mkdir(base, 0755);
		path_join(p, sizeof p, base, "data1");
		mkdir(p, 0755);
		step("fixture: write pak0.pak");
		path_join(p, sizeof p, base, "data1/pak0.pak");
		write_pak(p);
	}

	/* The archives this harness compares live in the userdir's gamedir, so
	 * they are in the search path without writing into a read-only store. */
	step("fixture: write the three zips");
	path_join(p, sizeof p, user, "data1");
	mkdir(p, 0755);
	path_join(p, sizeof p, user, "data1/gfx.zip");
	write_zip_variant(p, 0);
	path_join(p, sizeof p, user, "data1/bad.zip");
	write_zip_variant(p, 1);
	path_join(p, sizeof p, user, "data1/trunc.zip");
	write_zip_variant(p, 2);
}

/*----------------------------------------------------------------------------
 * cases
 *--------------------------------------------------------------------------*/

#define HARNESS_MEMSIZE (16 * 1024 * 1024)

static void *membase_keep;
static int parms_testdata;	/* parms_init adds -testdata */

static void parms_init(void)
{
	int n = 0;

	/* host_parms must be live BEFORE Memory_Init: com_argc/com_argv are macros
	 * over host_parms->argc/argv (common.h:92-93), Memory_Init parses -zone
	 * through them, and calling it first dereferences a NULL host_parms --
	 * which is what the first marker run caught. */
	memset(&h_parms, 0, sizeof h_parms);
	h_argv[n++] = (char *)"hexenwail";
	h_argv[n++] = (char *)"-basedir";
	h_argv[n++] = base;
	h_argv[n++] = (char *)"-userdir";
	h_argv[n++] = user;
	if (parms_testdata)
		h_argv[n++] = (char *)"-testdata";
	h_parms.basedir = base;
	h_parms.userdir = user;
	h_parms.argc = n;
	h_parms.argv = h_argv;
	host_parms = &h_parms;

	/* The engine calls Memory_Init (zone.c, now the Rust zone port) before
	 * anything touches FS_Init, and every Z_Malloc in quakefs.c needs it --
	 * without this the port dies on "Bad zone id 1" before a case starts. */
	step("parms: allocate membase");
	membase_keep = malloc(HARNESS_MEMSIZE);
	if (!membase_keep) {
		fprintf(stderr, "harness: out of memory\n");
		exit(2);
	}
	h_parms.membase = membase_keep;
	h_parms.memsize = HARNESS_MEMSIZE;
	step("parms: Memory_Init");
	Memory_Init(membase_keep, HARNESS_MEMSIZE);
	step("parms: Memory_Init returned");
}

static void rec_getters(void)
{
	const char *s;

	s = FS_GetBasedir(); rec_str(s);
	s = FS_GetUserbase(); rec_str(s);
	s = FS_GetGamedir(); rec_str(s);
	s = FS_GetUserdir(); rec_str(s);
	rec_int((int)FS_GetPortalsPathID());
	rec_int((int)FS_GetGamedirPathID());
	s = FS_LastFileSource(); rec_str(s);
	rec_str(fs_gamedir_nopath);
	rec_int((int)gameflags);
	rec_long(fs_filesize);
	rec_int(file_from_pak);
}

static void scenario_init(void)
{
	step("init: parms_init");
	parms_init();
	step("init: FS_Init");
	call("FS_Init");
	FS_Init();
	step("init: FS_Init returned");
	rec_getters();
	step("init: getters done");
	/* The client arm registers maplist/randmap through Cmd_AddCommand; the
	 * dedicated ones must not.  The registrations are recorded by the
	 * substrate, so this is compared rather than assumed. */
	rec_int(Cmd_Exists("maplist"));
	rec_int(Cmd_Exists("randmap"));
	rec_int(Cmd_Exists("gamedir"));
	rec_int(Cmd_Exists("skies"));
}

static void scenario_pak(void)
{
	long len;
	FILE *f = NULL;
	unsigned int path_id = 0;
	char buf[64];

	parms_init();
	FS_Init();

	call("open a pak member");
	len = FS_OpenFile("harness.lum", &f, &path_id);
	rec_long(len);
	rec_int((int)path_id);
	rec_int(file_from_pak);
	rec_str(FS_LastFileSource());
	if (f) {
		memset(buf, 0, sizeof buf);
		rec_int((int)fread(buf, 1, sizeof buf - 1, f));
		rec_str(buf);
		rec_long(ftell(f));
		rec_int(fseek(f, 0, SEEK_SET));
		rec_long(ftell(f));
		rec_int(feof(f));
		rec_int(ferror(f));
		fclose(f);
	} else {
		rec_int(-1);
	}
	rec_long(fs_filesize);

	/* The same member through the port's own handle API: FS_OpenFileHandle
	 * plus FS_fread/FS_fseek/FS_ftell/FS_feof/FS_ferror/FS_fclose. */
	call("open a pak member through a fshandle");
	{
		fshandle_t fh;
		long hlen = FS_OpenFileHandle("harness.lum", &fh, &path_id);
		rec_long(hlen);
		if (hlen >= 0) {
			memset(buf, 0, sizeof buf);
			rec_int((int)FS_fread(buf, 1, sizeof buf - 1, &fh));
			rec_str(buf);
			rec_long(FS_ftell(&fh));
			rec_int(FS_fseek(&fh, 0, SEEK_SET));
			rec_long(FS_ftell(&fh));
			rec_int(FS_feof(&fh));
			rec_int(FS_ferror(&fh));
			FS_fclose(&fh);
		} else {
			rec_int(-1);
		}
	}

	call("file existence");
	rec_int(FS_FileExists("harness.lum", &path_id));
	rec_int(FS_FileExistsInPak("harness.lum", &path_id));
	rec_int(FS_FileInGamedir("harness.lum"));
	rec_int(FS_FileExists("no-such-file.xyz", &path_id));
	check(FS_DirectoryExists("MaPs"), "implicit directory in demo pak");
	check(!FS_DirectoryExists("map"), "partial archive directory name");

	call("load variants");
	{
		byte *p = FS_LoadMallocFile("harness.lum", &path_id);
		if (p) { rec_str((char *)p); free(p); } else rec_int(-1);
	}
	{
		char stackbuf[128];
		byte *p = FS_LoadStackFile("harness.lum", stackbuf,
				sizeof stackbuf, &path_id);
		rec_int(p ? 1 : 0);
		if (p) rec_str((char *)p);
	}
	{
		byte *p = FS_LoadTempFile("harness.lum", &path_id);
		if (p) { rec_str((char *)p); } else rec_int(-1);
	}
	{
		byte *p = FS_LoadZoneFile("harness.lum", Z_SECZONE, &path_id);
		if (p) { rec_str((char *)p); } else rec_int(-1);
	}
	{
		byte *p = FS_LoadHunkFile("harness.lum", &path_id);
		if (p) { rec_str((char *)p); } else rec_int(-1);
	}
	rec_getters();
}

static void scenario_zip(void)
{
	long len;
	FILE *f = NULL;
	unsigned int path_id = 0;
	char buf[128];

	parms_init();
	FS_Init();

	call("open a stored zip member");
	len = FS_OpenFile_Silent("stored.txt", &f, &path_id);
	rec_long(len);
	if (f) {
		memset(buf, 0, sizeof buf);
		rec_int((int)fread(buf, 1, sizeof buf - 1, f));
		rec_str(buf);
		fclose(f);
	} else {
		rec_int(-1);
	}

	call("open a deflated zip member");
	len = FS_OpenFile_Silent("deflated.txt", &f, &path_id);
	rec_long(len);
	if (f) {
		memset(buf, 0, sizeof buf);
		rec_int((int)fread(buf, 1, sizeof buf - 1, f));
		rec_str(buf);
		fclose(f);
	} else {
		rec_int(-1);
	}
	rec_getters();
}

static void scenario_lists(void)
{
	char dirs[8][64];
	int n, i;

	parms_init();
	FS_Init();

	call("list search subdirs");
	n = FS_ListSearchSubdirs("", dirs, 8);
	rec_int(n);
	for (i = 0; i < n && i < 8; i++)
		rec_str(dirs[i]);

#ifndef SERVERONLY
	/* quakefs.h declares the map list only for non-SERVERONLY targets. */
	call("build the map list");
	rec_int(FS_BuildMapList("maps"));
	rec_int(FS_BuildMapList(""));

	/* Loose maps must survive the directory glob as well as the list's
	 * suffix check. A sidecar alone must not identify a map pack. */
	{
		char path[512];
		path_join(path, sizeof path, user, "data1/maps");
		mkdir(path, 0755);
		path_join(path, sizeof path, user, "data1/maps/qftest.BSP.bak");
		write_bytes(path, "", 0);
		check(!FS_IsGamedir(user, "data1"), "backup alone is not a map pack");
		path_join(path, sizeof path, user, "data1/maps/QFTEST.BsP");
		write_bytes(path, "", 0);
		check(FS_IsGamedir(user, "data1"), "mixed-case map-only pack");
		check(FS_BuildMapList("qftest") == 1 && !strcmp(FS_MapListName(0), "QFTEST"),
			"list a mixed-case BSP by prefix without its suffix");
		path_join(path, sizeof path, user, "data1/maps/qftest.bsp");
		write_bytes(path, "", 0);
		check(FS_BuildMapList("QFTEST") == 1, "case variants list only once");
	}
#endif
	rec_getters();
}

static void scenario_write(void)
{
	char path[512];
	char created[512];
	unsigned int path_id = 0;
	int err = 0;
	char *made;

	parms_init();
	FS_Init();

	call("FS_WriteFile into the userdir");
	path_join(path, sizeof path, user, "written.txt");
	rec_int(FS_WriteFile("written.txt", "written payload", 15));

	call("read it back");
	{
		FILE *f = fopen(path, "rb");
		char buf[64];
		if (f) {
			size_t k = fread(buf, 1, sizeof buf - 1, f);
			buf[k] = 0;
			fclose(f);
			rec_str(buf);
		} else {
			rec_int(-1);
		}
	}

	call("FS_CreatePath");
	snprintf(created, sizeof created, "%s/newdir", user);
	rec_int(FS_CreatePath(created));

	call("FS_MakePath");
	made = FS_MakePath(FS_USERDIR, &err, "made.txt");
	rec_str(made ? made : "(null)");
	rec_int(err);

	call("FS_MakePath_BUF");
	{
		char buf[512];
		made = FS_MakePath_BUF(FS_USERDIR, &err, buf, sizeof buf,
				"buf.txt");
		rec_str(made ? made : "(null)");
		rec_int(err);
	}

#ifndef SERVERONLY
	call("FS_IsGamedir");
	rec_int(FS_IsGamedir(base, "data1"));
	rec_int(FS_IsGamedir(base, "nosuchdir"));
#endif

	(void)path_id;
	rec_getters();
}

/* Fatal paths, each in its own forked child (the case runner does the fork),
 * so a difference in whether the C aborts is a difference in the trace. */
static void scenario_fatal_missing(void)
{
	parms_init();
	FS_Init();
	call("open a missing file (fatal form)");
	FS_OpenFile("no-such-file.xyz", NULL, NULL);
}

static void scenario_fatal_gamedir(void)
{
	step("fatal-gamedir: parms_init");
	parms_init();
	step("fatal-gamedir: FS_Init");
	FS_Init();
	step("fatal-gamedir: FS_Gamedir(nosuchdir)");
	call("FS_Gamedir to a directory that is not there");
	FS_Gamedir("nosuchdir");
	step("fatal-gamedir: returned");
}

/*----------------------------------------------------------------------------
 * case-path: the loose-file case fallback, FS_ResolveCasePath
 *
 * The C arm runs quakefs.c's own walk, which opens and reads every directory
 * on every lookup; the Rust arm runs quakefs_variadic.c's, which keeps each
 * directory's listing and re-stats it on use.  So this case is the cache held
 * to the uncached original byte for byte, through the API the engine uses
 * (FS_OpenFile_Silent across the searchpaths, FS_FileInGamedir), and its
 * check()s pin the absolute answers on top: exact hit, a case mismatch at
 * every depth, misses, case twins, and a file created, a file deleted, a
 * directory renamed and two directories swapped after their listings were
 * kept.  The checks hold each answer to the path it must resolve to, and the
 * trace also records the bytes (each file holds the path it was created at).
 *
 * opendir is wrapped (-Wl,--wrap=opendir in run_diff_harness.sh) so the Rust
 * arm can also check that a settled listing is reused -- zero opendirs on a
 * repeat -- and that a just-changed one is not.
 * The counts themselves differ between the arms, so they stay out of the trace.
 *--------------------------------------------------------------------------*/

/* The checks on those counts run in both arms -- the check count is in the
 * trace -- and are vacuous in the C arm, which re-reads by design. */
#ifdef IMPL_C_ARM
#define CASE_CACHED 0
#else
#define CASE_CACHED 1
#endif

static int opendir_calls;
/* readdir is wrapped too (-Wl,--wrap=readdir): a directory opened under a
 * name ending in readdir_fail_name fails its first readdir with EIO, the way
 * an NFS or FUSE listing can break part way (lookup-batch, #1225). */
static const char *readdir_fail_name;
static DIR *readdir_fail_dir;
DIR *__real_opendir(const char *name);
DIR *__wrap_opendir(const char *name)
{
	DIR *d;
	size_t n = strlen(name), f;

	opendir_calls++;
	d = __real_opendir(name);
	if (d == readdir_fail_dir)
		readdir_fail_dir = NULL;
	if (d && readdir_fail_name && n >= (f = strlen(readdir_fail_name))
	    && !strcmp(name + n - f, readdir_fail_name))
		readdir_fail_dir = d;
	return d;
}

struct dirent *__real_readdir(DIR *d);
struct dirent *__wrap_readdir(DIR *d)
{
	if (d && d == readdir_fail_dir) {
		errno = EIO;
		return NULL;
	}
	return __real_readdir(d);
}

/* time() is wrapped too (-Wl,--wrap=time), so the case can step the clock
 * back the way an NTP step or a snapshot restore would, with nothing
 * test-only in the shipping code.  Zero except in that phase. */
static time_t clock_offset;
time_t __real_time(time_t *t);
time_t __wrap_time(time_t *t)
{
	time_t now = __real_time(NULL) + clock_offset;

	if (t)
		*t = now;
	return now;
}

static char case_top[512];

static void case_mkdir(const char *rel)
{
	char p[700];

	snprintf(p, sizeof p, "%s/%s", case_top, rel);
	if (mkdir(p, 0755) != 0) {
		fprintf(stderr, "harness: cannot mkdir %s\n", p);
		exit(2);
	}
}

static void case_file(const char *rel)
{
	char p[700];
	char body[256];

	snprintf(p, sizeof p, "%s/%s", case_top, rel);
	snprintf(body, sizeof body, "CaseTree/%s", rel);
	write_bytes(p, body, strlen(body));
}

static void case_rename(const char *from, const char *to)
{
	char a[700], b[700];

	snprintf(a, sizeof a, "%s/%s", case_top, from);
	snprintf(b, sizeof b, "%s/%s", case_top, to);
	if (rename(a, b) != 0) {
		fprintf(stderr, "harness: cannot rename %s to %s\n", a, b);
		exit(2);
	}
}

/* One lookup across the searchpaths.  want is the path the file must come from,
 * relative to the gamedir, or NULL for a miss. */
static void case_lookup_impl(const char *name, const char *want, int twin)
{
	FILE *f = NULL;
	unsigned int path_id = 0;
	char buf[256];
	long len;
	size_t k = 0;

	call(name);
	len = FS_OpenFile_Silent(name, &f, &path_id);
	rec_long(len);
	buf[0] = 0;
	if (f) {
		k = fread(buf, 1, sizeof buf - 1, f);
		buf[k] = 0;
		fclose(f);
		if (twin) {
			/* Each arm gets a fresh directory. Its first match (and the
			 * survivor after unlink) may have a different spelling. Check
			 * both the payload and source against this arm's expectation,
			 * then trace the result relative to it, not the spelling. */
			char body[256], source[1024];
			const char *rel = strchr(want, '/');
			snprintf(body, sizeof body, "CaseTree%s", rel ? rel : "");
			snprintf(source, sizeof source, "%s/data1/%s", user, want);
			int match = k == strlen(body) && !memcmp(buf, body, k)
				&& !strcmp(FS_LastFileSource(), source);
			check(match, "case twin: %s gave %s (%s), want %s (%s)",
				name, FS_LastFileSource(), buf, source, body);
			rec_int(match);
		} else {
			rec_str(buf);
			rec_str(FS_LastFileSource());
		}
		rec_int((int)path_id);
	} else {
		rec_int(-1);
	}
	if (want) {
		/* by path, since a renamed file still holds its old name */
		const char *src = f ? FS_LastFileSource() : "(miss)";
		size_t sl = strlen(src), wl = strlen(want);
		check(f && sl > wl && src[sl - wl - 1] == '/'
				&& !strcmp(src + sl - wl, want),
			"case-path: %s gave %s, want .../%s", name, src, want);
	} else
		check(!f && len < 0, "case-path: %s should miss, gave %s",
			name, buf);
}

static void case_lookup(const char *name, const char *want)
{
	case_lookup_impl(name, want, 0);
}

static void case_lookup_twin(const char *name, const char *want)
{
	case_lookup_impl(name, want, 1);
}

/* What the walk calls the answer for a case twin: the first entry readdir
 * yields that strcasecmp-matches.  Read here with the harness's own readdir,
 * so the expectation does not come from either implementation. */
static void case_first_twin(const char *dirrel, const char *name, char *out,
	size_t n)
{
	char p[700];
	DIR *d;
	struct dirent *e;

	snprintf(p, sizeof p, "%s/%s", case_top, dirrel);
	out[0] = 0;
	d = __real_opendir(p);
	if (!d)
		return;
	while ((e = readdir(d)) != NULL) {
		if (!strcasecmp(e->d_name, name)) {
			snprintf(out, n, "%s/%s%s", strrchr(case_top, '/') + 1, dirrel, e->d_name);
			break;
		}
	}
	closedir(d);
}

/* Every settled lookup of phase 1, as a list so it can be repeated. */
static const char *const case_settled[][2] = {
	{ "CaseTree/SubDir/File.TXT", "CaseTree/SubDir/File.TXT" },	/* exact */
	{ "casetree/SubDir/File.TXT", "CaseTree/SubDir/File.TXT" },	/* depth 1 */
	{ "CaseTree/subdir/File.TXT", "CaseTree/SubDir/File.TXT" },	/* depth 2 */
	{ "CaseTree/SubDir/file.txt", "CaseTree/SubDir/File.TXT" },	/* depth 3 */
	{ "CASETREE/SUBDIR/FILE.TXT", "CaseTree/SubDir/File.TXT" },	/* all */
	{ "casetree/subdir/nope.txt", NULL },				/* missing file */
	{ "nosuchtree/file.txt", NULL },				/* missing dir */
	{ "casetree/plain.dat/x", NULL },	/* a file used as a directory */
	{ "casetree//subdir/file.txt", NULL },	/* empty component */
	{ "casetree/later.txt", NULL },		/* created in phase 2 */
	{ "casetree/subdir/gone.txt", "CaseTree/SubDir/Gone.Txt" },
	{ "casetree/movedir/moved.txt", "CaseTree/MoveDir/Moved.txt" },
	{ "casetree/alpha/a.txt", "CaseTree/Alpha/a.txt" },
	{ "casetree/alpha/b.txt", NULL },
	{ "casetree/beta/b.txt", "CaseTree/Beta/b.txt" },
};
#define CASE_SETTLED (int)(sizeof case_settled / sizeof case_settled[0])

static void scenario_case_path(void)
{
	char twin[300];
	time_t made;
	int i, before;

	parms_init();
	FS_Init();

	snprintf(case_top, sizeof case_top, "%s/data1/CaseTree", user);
	mkdir(case_top, 0755);
	case_mkdir("SubDir");
	case_mkdir("MoveDir");
	case_mkdir("Alpha");
	case_mkdir("Beta");
	case_file("SubDir/File.TXT");
	case_file("SubDir/Gone.Txt");
	case_file("Twin.txt");
	case_file("TWIN.TXT");
	case_file("Plain.dat");
	case_file("MoveDir/Moved.txt");
	case_file("Alpha/a.txt");
	case_file("Beta/b.txt");
	check(FS_DirectoryExists("casetree/subdir"), "case-folded loose directory");
	check(!FS_DirectoryExists("casetree/plain.dat"), "loose file is not a directory");

	/* A listing is kept only once its directory's stamps are more than two
	 * whole seconds behind the clock (the racy rule), so wait that out:
	 * without it every lookup below would re-read, and the cache would be
	 * untested.  Up to 3 s, the price of testing the kept path for real
	 * rather than through a test-only clock. */
	made = time(NULL);
	while (time(NULL) < made + 3)
		usleep(50 * 1000);

	call("phase 1: settled tree");
	for (i = 0; i < CASE_SETTLED; i++)
		case_lookup(case_settled[i][0], case_settled[i][1]);
	case_first_twin("", "twin.txt", twin, sizeof twin);
	check(twin[0] != 0, "case-path: the harness found no twin");
	case_lookup_twin("casetree/twin.txt", twin);
	case_lookup_twin("CASETREE/TWIN.txt", twin);
	call("FS_FileInGamedir");
	rec_int(FS_FileInGamedir("casetree/subdir/file.txt"));
	rec_int(FS_FileInGamedir("casetree/subdir/nope.txt"));
	check(FS_FileInGamedir("casetree/subdir/file.txt") == 1,
		"case-path: FS_FileInGamedir missed a case-mismatched file");

	call("phase 1 again");
	before = opendir_calls;
	for (i = 0; i < CASE_SETTLED; i++)
		case_lookup(case_settled[i][0], case_settled[i][1]);
	case_lookup_twin("casetree/twin.txt", twin);
	check(!CASE_CACHED || opendir_calls == before,
		"case-path: %d opendir calls repeating settled lookups, want 0",
		opendir_calls - before);

	/* The clock steps back an hour: every kept listing is void, since a
	 * later change could now land on a kept stamp.  The first pass must
	 * re-read; so must the second, because every stamp is in the stepped
	 * clock's future and nothing can settle.  Once the clock is back, one
	 * pass re-reads and the next is free again.  The answers are in the
	 * trace throughout, so they still match the walk's. */
	call("clock stepped back");
	clock_offset = -3600;
	before = opendir_calls;
	for (i = 0; i < CASE_SETTLED; i++)
		case_lookup(case_settled[i][0], case_settled[i][1]);
	check(!CASE_CACHED || opendir_calls > before,
		"case-path: kept listings survived the clock stepping back");
	before = opendir_calls;
	for (i = 0; i < CASE_SETTLED; i++)
		case_lookup(case_settled[i][0], case_settled[i][1]);
	check(!CASE_CACHED || opendir_calls > before,
		"case-path: a listing settled against a stepped-back clock");
	call("clock restored");
	clock_offset = 0;
	for (i = 0; i < CASE_SETTLED; i++)
		case_lookup(case_settled[i][0], case_settled[i][1]);
	before = opendir_calls;
	for (i = 0; i < CASE_SETTLED; i++)
		case_lookup(case_settled[i][0], case_settled[i][1]);
	check(!CASE_CACHED || opendir_calls == before,
		"case-path: %d opendir calls after the clock came back, want 0",
		opendir_calls - before);

	/* Phase 2: change what was kept.  The stamps were settled, so each change
	 * moves them past the kept ones and the next use must re-read. */
	call("phase 2: a file created after the listing was kept");
	case_file("Later.TXT");
	case_lookup("casetree/later.txt", "CaseTree/Later.TXT");
	call("a file deleted after the listing was kept");
	{
		char p[700];
		snprintf(p, sizeof p, "%s/SubDir/Gone.Txt", case_top);
		unlink(p);
	}
	case_lookup("casetree/subdir/gone.txt", NULL);
	call("a renamed directory");
	case_rename("MoveDir", "OtherDir");
	case_lookup("casetree/movedir/moved.txt", NULL);
	case_lookup("casetree/otherdir/moved.txt", "CaseTree/OtherDir/Moved.txt");
	/* Alpha's kept listing is keyed by its path; after the swap that path
	 * names Beta's inode, which only st_ino can tell apart. */
	call("two directories swapped");
	case_rename("Alpha", "Swap");
	case_rename("Beta", "Alpha");
	case_rename("Swap", "Beta");
	case_lookup("casetree/alpha/b.txt", "CaseTree/Alpha/b.txt");
	case_lookup("casetree/alpha/a.txt", NULL);
	case_lookup("casetree/beta/a.txt", "CaseTree/Beta/a.txt");
	call("a case twin removed: the other one answers");
	{
		char p[700];
		snprintf(p, sizeof p, "%s/%s", user, "data1/");
		strncat(p, twin, sizeof p - strlen(p) - 1);
		unlink(p);
	}
	case_lookup_twin("casetree/twin.txt",
		strcmp(twin, "CaseTree/Twin.txt") ? "CaseTree/Twin.txt"
						  : "CaseTree/TWIN.TXT");

	/* Phase 3: inside the racy window.  SubDir changed a moment ago, so its
	 * listing is not kept, and a file created right after a lookup is found
	 * at once -- even where the filesystem's stamp would not have moved. */
	call("phase 3: created within the racy window");
	case_lookup("casetree/subdir/quick1.txt", NULL);
	case_file("SubDir/Quick1.TXT");
	case_lookup("casetree/subdir/quick1.txt", "CaseTree/SubDir/Quick1.TXT");
	case_file("SubDir/Quick2.txt");
	case_lookup("casetree/subdir/QUICK2.TXT", "CaseTree/SubDir/Quick2.txt");
	before = opendir_calls;
	case_lookup("casetree/subdir/quick1.txt", "CaseTree/SubDir/Quick1.TXT");
	check(!CASE_CACHED || opendir_calls > before,
		"case-path: a just-changed directory was answered from a kept listing");
	rec_getters();
}

/*----------------------------------------------------------------------------
 * lookup-batch: FS_LookupBatchBegin/End (#1225)
 *
 * Inside a batch the Rust arm validates each loose directory once and then
 * answers from its listing, its absence included, so a repeated miss costs no
 * stat and no opendir.  The C arm's uncached walk ignores the batch (the
 * functions live in quakefs_variadic.c, which both arms link), so the trace
 * holds the batched answers to the original byte for byte: hits, misses in a
 * kept directory, under an absent one, under a file, an empty component, a
 * case twin, and a directory too fresh to keep (the racy rule), all inside a
 * batch.  Between two batches the disk is seen afresh: a file created after
 * one batch is found by the next.
 *
 * stat is wrapped (-Wl,--wrap=stat) to count what the repeat pass costs.
 *--------------------------------------------------------------------------*/
static int stat_calls;
int __real_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st)
{
	stat_calls++;
	return __real_stat(path, st);
}

/* Misses only: in a batch each must cost nothing once its directories are
 * known. */
static const char *const batch_misses[] = {
	"batchtree/subdir/nope.txt",		/* kept directory */
	"nosuchtree/file.txt",			/* absent directory */
	"nosuchtree/deeper/file.txt",
	"batchtree/plain.dat/x",			/* a file used as a directory */
	"batchtree/fresh/nope.txt",		/* racy directory */
	"textures/models/foo_0.tga",		/* the #917 shape */
	"textures/models/foo_0_orm.dds",	/* and #1026's */
};
#define BATCH_MISSES (int)(sizeof batch_misses / sizeof batch_misses[0])

static void scenario_lookup_batch(void)
{
	char twin[300];
	time_t made;
	int i, before_stat, before_dir;

	parms_init();
	FS_Init();

	/* Its own tree: case-path's CaseTree is still on disk when both run. */
	snprintf(case_top, sizeof case_top, "%s/data1/BatchTree", user);
	mkdir(case_top, 0755);
	case_mkdir("SubDir");
	case_file("SubDir/File.TXT");
	/* Twins in their own directory: a misspelt component in a twinned
	 * directory is never proved absent, so BatchTree itself has none. */
	case_mkdir("Twins");
	case_file("Twins/Twin.txt");
	case_file("Twins/TWIN.TXT");
	case_file("Plain.dat");
	made = time(NULL);
	while (time(NULL) < made + 3)
		usleep(50 * 1000);
	/* Made after the wait: its listing is racy, kept for the batch only. */
	case_mkdir("Fresh");
	case_file("Fresh/Here.txt");

	call("batch 1");
	FS_LookupBatchBegin();
	check(FS_LookupBatchGeneration() != 0, "lookup-batch: no generation inside a batch");
	case_lookup("BatchTree/SubDir/File.TXT", "BatchTree/SubDir/File.TXT");
	case_lookup("batchtree/subdir/file.txt", "BatchTree/SubDir/File.TXT");
	case_lookup("batchtree/fresh/here.txt", "BatchTree/Fresh/Here.txt");
	case_lookup("batchtree//subdir/file.txt", NULL);
	case_lookup("BatchTree//SubDir/File.TXT", "BatchTree//SubDir/File.TXT");
	case_first_twin("Twins/", "twin.txt", twin, sizeof twin);
	check(twin[0] != 0, "lookup-batch: the harness found no twin");
	case_lookup_twin("batchtree/twins/twin.txt", twin);
	case_lookup("BatchTree/Twins/TWIN.TXT", "BatchTree/Twins/TWIN.TXT");
	case_lookup("BatchTree/Twins/Twin.txt", "BatchTree/Twins/Twin.txt");
	case_lookup("batchtree/twins/nope.txt", NULL);
	for (i = 0; i < BATCH_MISSES; i++)
		case_lookup(batch_misses[i], NULL);
	call("FS_DirectoryExists in a batch");
	rec_int(FS_DirectoryExists("batchtree/subdir"));
	rec_int(FS_DirectoryExists("nosuchtree"));
	rec_int(FS_DirectoryExists("batchtree/plain.dat"));

	call("batch 1, misses again");
	before_stat = stat_calls;
	before_dir = opendir_calls;
	for (i = 0; i < BATCH_MISSES; i++)
		case_lookup(batch_misses[i], NULL);
	check(!CASE_CACHED || stat_calls == before_stat,
		"lookup-batch: %d stat calls repeating misses in a batch, want 0",
		stat_calls - before_stat);
	check(!CASE_CACHED || opendir_calls == before_dir,
		"lookup-batch: %d opendir calls repeating misses in a batch, want 0",
		opendir_calls - before_dir);

	/* A file the engine writes mid-batch is found in the same batch once it
	 * says so (a HexenWorld download, then its precache). */
	call("written mid-batch");
	case_file("SubDir/Written.txt");
	{
		unsigned int was = FS_LookupBatchGeneration();
		FS_LookupBatchInvalidate();
		check(FS_LookupBatchGeneration() != was, "lookup-batch: Invalidate kept the generation");
	}
	case_lookup("batchtree/subdir/written.txt", "BatchTree/SubDir/Written.txt");
	FS_LookupBatchEnd();
	check(FS_LookupBatchGeneration() == 0, "lookup-batch: a generation outside any batch");
	FS_LookupBatchInvalidate();
	check(FS_LookupBatchGeneration() == 0, "lookup-batch: Invalidate opened a batch");

	/* A listing cut short by a readdir error is no proof of absence: the
	 * exact-case file past the error is still found, as by the plain stat
	 * master ran.  And the batch does not read that directory again for
	 * the next hit in it. */
	call("readdir error part way");
	case_mkdir("Partial");
	case_file("Partial/Zed.txt");
	case_file("Partial/Amy.txt");
	readdir_fail_name = "/BatchTree/Partial";
	FS_LookupBatchBegin();
	case_lookup("BatchTree/Partial/Zed.txt", "BatchTree/Partial/Zed.txt");
	before_dir = opendir_calls;
	case_lookup("BatchTree/Partial/Amy.txt", "BatchTree/Partial/Amy.txt");
	case_lookup("BatchTree/Partial/Zed.txt", "BatchTree/Partial/Zed.txt");
	check(!CASE_CACHED || opendir_calls == before_dir,
		"lookup-batch: %d opendir calls for hits under an unkept listing, want 0",
		opendir_calls - before_dir);
	call("FS_DirectoryExists under an unkept listing");
	rec_int(FS_DirectoryExists("BatchTree/Partial"));
	FS_LookupBatchEnd();
	readdir_fail_name = NULL;

	/* A searchpath change mid-batch starts the batch over, so what the new
	 * gamedir holds is visible to it (HWCL_ParseServerData switches the
	 * gamedir under the connect plaque).  The C original has no batches. */
	call("searchpath change mid-batch");
	{
		char p[700];
		unsigned int was;

		snprintf(p, sizeof p, "%s/batchmod", user);
		mkdir(p, 0755);
		snprintf(p, sizeof p, "%s/batchmod/BatchNew", user);
		mkdir(p, 0755);
		snprintf(p, sizeof p, "%s/batchmod/BatchNew/x.txt", user);
		write_bytes(p, "BatchNew/x.txt", 14);
		FS_LookupBatchBegin();
		rec_int(FS_DirectoryExists("BatchNew"));
		case_lookup("BatchNew/x.txt", NULL);
		was = FS_LookupBatchGeneration();
		FS_Gamedir("batchmod");
		check(!CASE_CACHED || FS_LookupBatchGeneration() != was,
			"lookup-batch: FS_Gamedir kept the batch generation");
		rec_int(FS_DirectoryExists("BatchNew"));
		case_lookup("BatchNew/x.txt", "BatchNew/x.txt");
		FS_LookupBatchEnd();
	}

	/* Nesting: an inner batch keeps the outer one's generation. */
	FS_LookupBatchBegin();
	{
		unsigned int outer = FS_LookupBatchGeneration();
		FS_LookupBatchBegin();
		check(FS_LookupBatchGeneration() == outer, "lookup-batch: a nested begin restarted the batch");
		FS_LookupBatchEnd();
		check(FS_LookupBatchGeneration() == outer, "lookup-batch: a nested end closed the batch");
	}
	FS_LookupBatchEnd();
	FS_LookupBatchEnd();	/* unbalanced: harmless */
	check(FS_LookupBatchGeneration() == 0, "lookup-batch: an extra end left a batch open");

	/* Between batches the disk is seen afresh, absences included. */
	call("created between batches");
	case_mkdir("Later");
	case_file("Later/Made.txt");
	case_file("SubDir/Nope.txt");
	case_file("Fresh/Nope.txt");
	FS_LookupBatchBegin();
	case_lookup("batchtree/later/made.txt", "BatchTree/Later/Made.txt");
	case_lookup("batchtree/subdir/nope.txt", "BatchTree/SubDir/Nope.txt");
	case_lookup("batchtree/fresh/nope.txt", "BatchTree/Fresh/Nope.txt");
	FS_LookupBatchEnd();
	/* And outside a batch, at once, as before #1225. */
	call("outside a batch");
	case_file("SubDir/Now.txt");
	case_lookup("batchtree/subdir/now.txt", "BatchTree/SubDir/Now.txt");
	FS_LookupBatchBegin();
	FS_LookupBatchReset();
	check(FS_LookupBatchGeneration() == 0, "lookup-batch: Reset left a batch open");
	rec_getters();
}

/* Malformed paks (r37 audit, bugs 13, 21 and 22).  FS_LoadPackFile used to
 * trust the header: dirlen = 131135 claims 2048 entries and read 63 bytes past
 * the stack directory, a truncated pak parsed uninitialised stack, a 56-byte
 * name with no NUL was string-copied into the entries after it, and entries
 * with a negative length or an offset past the end were kept.  Now a bad
 * directory or a short read costs the pak and a warning, never a Sys_Error,
 * and a bad entry is skipped on its own.  Five paks in a userdir of the
 * case's own, so no other case sees them.  The demo base refuses a modified
 * data1, which the one pak with good entries is, but only once every pak is
 * mounted, so the lookups below still see exactly what was mounted. */
static void le32(unsigned char *p, int v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)((unsigned)v >> 24);
}

static void pak_entry(unsigned char *e, const char *name, size_t namelen,
		      int filepos, int filelen)
{
	memset(e, 0, 64);
	memcpy(e, name, namelen);	/* namelen 56 leaves no NUL, on purpose */
	le32(e + 56, filepos);
	le32(e + 60, filelen);
}

static const char badpak_payload[] = "GOOD PAYLOAD";	/* 12 bytes + NUL */
static const char badpak_longname[] =
	"a_name_that_uses_all_fifty_six_bytes_of_the_field_x.lum";

static void write_bad_paks(const char *dir)
{
	unsigned char b[12 + 16 + 5 * 64];
	char p[512];

	/* pak5: dirlen 131135, the stack overflow; whole file is the header. */
	memset(b, 0, sizeof b);
	memcpy(b, "PACK", 4);
	le32(b + 4, 12);
	le32(b + 8, 131135);
	snprintf(p, sizeof p, "%s/pak5.pak", dir);
	write_bytes(p, b, 12);

	/* pak6: one entry's worth of dirlen, but the directory is past EOF. */
	le32(b + 8, 64);
	le32(b + 4, 4096);
	snprintf(p, sizeof p, "%s/pak6.pak", dir);
	write_bytes(p, b, 12 + 64);

	/* pak7: payload at 12, directory at 28: two good entries (one with a
	 * 56-byte unterminated name) and three bad ones. */
	memset(b, 0, sizeof b);
	memcpy(b, "PACK", 4);
	le32(b + 4, 28);
	le32(b + 8, 5 * 64);
	memcpy(b + 12, badpak_payload, 12);
	pak_entry(b + 28 + 0 * 64, "good.lum", 8, 12, 12);
	pak_entry(b + 28 + 1 * 64, badpak_longname, 56, 12, 12);
	pak_entry(b + 28 + 2 * 64, "neglen.lum", 10, 12, -1);
	pak_entry(b + 28 + 3 * 64, "pastend.lum", 11, 1 << 20, 12);
	pak_entry(b + 28 + 4 * 64, "", 0, 12, 12);
	snprintf(p, sizeof p, "%s/pak7.pak", dir);
	write_bytes(p, b, 28 + 5 * 64);

	/* pak8: eight bytes, a truncated header. */
	snprintf(p, sizeof p, "%s/pak8.pak", dir);
	write_bytes(p, b, 8);

	/* pak9: a valid directory whose only entry is unusable. */
	memset(b, 0, sizeof b);
	memcpy(b, "PACK", 4);
	le32(b + 4, 12);
	le32(b + 8, 64);
	pak_entry(b + 12, "allbad.lum", 10, -5, 12);
	snprintf(p, sizeof p, "%s/pak9.pak", dir);
	write_bytes(p, b, 12 + 64);
}

static void scenario_bad_paks(void)
{
	char dir[512];
	long len;
	unsigned int path_id = 0;
	int refused;

	snprintf(user, sizeof user, "%s/user-badpak", root);
	mkdir(user, 0755);
	path_join(dir, sizeof dir, user, "data1");
	mkdir(dir, 0755);
	write_bad_paks(dir);

	con_log[0] = '\0';
	err_armed = 1;
	refused = setjmp(err_env) != 0;
	if (!refused) {
		parms_init();
		FS_Init();
	}
	call(refused ? "FS_Init refused (modified demo)" : "FS_Init returned");
	check(err_calls == 0 || strstr(err_buf, "modified games") != NULL,
	      "bad-paks: Sys_Error for something other than the modified check: %s",
	      err_buf);
	err_armed = 0;

	check(strstr(con_log, "pak5.pak has a bad directory (dirlen: 131135, dirofs: 12), ignored") != NULL,
	      "bad-paks: the dirlen overflow was not refused");
	check(strstr(con_log, "pak6.pak has a bad directory (dirlen: 64, dirofs: 4096), ignored") != NULL,
	      "bad-paks: a directory past EOF was not refused");
	check(strstr(con_log, "pak8.pak is not a packfile, ignored") != NULL,
	      "bad-paks: a truncated header was not refused");
	check(strstr(con_log, "pak9.pak: entry allbad.lum lies outside the packfile, skipped") != NULL
	      && strstr(con_log, "pak9.pak has no usable files, ignored") != NULL,
	      "bad-paks: a pak with no usable entries was kept");
	check(strstr(con_log, "pak7.pak: entry neglen.lum lies outside the packfile, skipped") != NULL,
	      "bad-paks: a negative filelen was kept");
	check(strstr(con_log, "pak7.pak: entry pastend.lum lies outside the packfile, skipped") != NULL,
	      "bad-paks: an entry past EOF was kept");
	check(strstr(con_log, "pak7.pak: entry 4 has no name, skipped") != NULL,
	      "bad-paks: a nameless entry was kept");
	check(strstr(con_log, "pak7.pak (2 files)") != NULL,
	      "bad-paks: pak7 should mount with exactly its two good entries");

	call("look up what pak7 kept and what it skipped");
	len = FS_OpenFile("good.lum", NULL, &path_id);
	rec_long(len);
	check(len == 12, "bad-paks: good.lum length %ld, want 12", len);
	len = FS_OpenFile(badpak_longname, NULL, &path_id);
	rec_long(len);
	check(len == 12, "bad-paks: the 56-byte name was not found (%ld)", len);
	{
		byte *p = FS_LoadMallocFile("good.lum", &path_id);
		check(p && !strcmp((char *)p, badpak_payload), "bad-paks: good.lum content");
		if (p) { rec_str((char *)p); free(p); } else rec_int(-1);
	}
	rec_long(FS_OpenFile("neglen.lum", NULL, &path_id));
	rec_long(FS_OpenFile("pastend.lum", NULL, &path_id));
	rec_long(FS_OpenFile("allbad.lum", NULL, &path_id));
	check(FS_OpenFile("neglen.lum", NULL, &path_id) < 0
	      && FS_OpenFile("pastend.lum", NULL, &path_id) < 0
	      && FS_OpenFile("allbad.lum", NULL, &path_id) < 0,
	      "bad-paks: a skipped entry is still reachable");
}

/* The demo as a pk3 (#130), on a base of its own.  797 members is the demo
 * pak's count, so the archive is a whole Raven pak and FS_Init must say demo
 * and not modified; 796 is not, and anything beside it is a mod: the demo
 * refuses both ("You must have the full version of Hexen II to play modified
 * games").  That refusal is C's everywhere but hwsv, which is what the Rust
 * port once had backwards, so this case is the one that would see it. */
static void demo_pk3_case(const char *tag, int members, int with_mod)
{
	char p[512];

	snprintf(base, sizeof base, "%s/base-%s", root, tag);
	mkdir(base, 0755);
	path_join(p, sizeof p, base, "data1");
	mkdir(p, 0755);
	path_join(p, sizeof p, base, "data1/000-pak0.pk3");
	write_demo_pk3(p, members);
	if (with_mod) {
		path_join(p, sizeof p, base, "data1/mod.pk3");
		write_zip_variant(p, 0);
	}

	err_armed = 1;
	if (setjmp(err_env)) {
		call("FS_Init refused");
		check(members != 797 || with_mod,
		      "%s: the whole demo pk3 was refused: %s", tag, err_buf);
		check(strstr(err_buf, "modified games") != NULL,
		      "%s: refused for the wrong reason: %s", tag, err_buf);
		return;
	}
	parms_init();
	FS_Init();
	call("FS_Init returned");
	rec_getters();
	check(FS_DirectoryExists("MAPS"), "%s: implicit directory in demo pk3", tag);
	check(members == 797 && !with_mod,
	      "%s: FS_Init accepted a modified demo", tag);
	check((gameflags & GAME_DEMO) && !(gameflags & (GAME_MODIFIED | GAME_REGISTERED0)),
	      "%s: gameflags 0x%x, wanted GAME_DEMO alone", tag, (unsigned)gameflags);
}

static void scenario_demo_pk3(void) { demo_pk3_case("demo", 797, 0); }
static void scenario_demo_pk3_mod(void) { demo_pk3_case("demo-mod", 797, 1); }
static void scenario_demo_pk3_short(void) { demo_pk3_case("demo-short", 796, 0); }

/* The Aug. 1997 (0.42) demo as a pk3 (#130), on a base of its own.  701
 * members is the 0.42 pak's count, so the archive is a whole Raven pak --
 * but the engine does not support that demo (ENABLE_OLD_DEMO is 0), so
 * FS_Init must refuse it with "Old version of Hexen II demo isn't
 * supported", on both arms.  A one-byte change to a marker drops the
 * identification entirely, and the refusal becomes "Unable to find a
 * proper Hexen II installation" instead -- that is what proves the marks
 * are load-bearing, not the member count. */
static void old_demo_pk3_case(const char *tag, int members, int mutant)
{
	char p[512];

	snprintf(base, sizeof base, "%s/base-%s", root, tag);
	mkdir(base, 0755);
	path_join(p, sizeof p, base, "data1");
	mkdir(p, 0755);
	path_join(p, sizeof p, base, "data1/000-pak0.pk3");
	write_old_demo_pk3(p, members, mutant);

	err_armed = 1;
	if (setjmp(err_env)) {
		call("FS_Init refused");
		if (mutant)
			check(strstr(err_buf, "Unable to find a proper Hexen II installation") != NULL,
			      "%s: mutant refused for the wrong reason: %s", tag, err_buf);
		else
			check(strstr(err_buf, "Old version of Hexen II demo isn't supported") != NULL,
			      "%s: refused for the wrong reason: %s", tag, err_buf);
		return;
	}
	parms_init();
	FS_Init();
	call("FS_Init returned");
	check(0, "%s: FS_Init accepted the old demo pk3", tag);
}

static void scenario_old_demo_pk3(void) { old_demo_pk3_case("old-demo", 701, 0); }
static void scenario_old_demo_pk3_mutant(void) { old_demo_pk3_case("old-demo-mutant", 701, 1); }

/* Both hw/pak4 releases carry the same marks.  A different member count
 * still identifies the content, but must set GAME_MODIFIED.  A wrong marker
 * size must instead make hwsv reject the install, even at the right count. */
static void hw_pk3_case(int members, int mutant, int modified)
{
	static const struct pk3_mark marks[] = {
		{ "maps/hwdm1.bsp", 1066196 }, { "maps/hwdm3.bsp", 620284 },
		{ "maps/hwdm5.bsp", 1521668 }, { "sound/taunt/taunt001.wav", 9996 },
		{ "models/h_suc.mdl", 6268 }
	};
	char p[512];

	path_join(p, sizeof p, user, "hw");
	mkdir(p, 0755);
	path_join(p, sizeof p, user, "hw/000-pak4.pk3");
	write_marked_pk3(p, members, marks, sizeof marks / sizeof marks[0], mutant);

	err_armed = 1;
	if (setjmp(err_env)) {
		check(mutant && strstr(err_buf, "You must have the HexenWorld data installed"),
		      "hw/%d: unexpected refusal: %s", members, err_buf);
		return;
	}
	parms_init();
	FS_Init();
	rec_getters();
	check(!mutant && (gameflags & GAME_HEXENWORLD) &&
	      !!(gameflags & GAME_MODIFIED) == modified,
	      "hw/%d: unexpected gameflags 0x%x", members, (unsigned)gameflags);
}

static void scenario_hw_beta(void) { hw_pk3_case(98, 0, 0); }
static void scenario_hw_latest(void) { hw_pk3_case(102, 0, 0); }
static void scenario_hw_modified(void) { hw_pk3_case(99, 0, 1); }
static void scenario_hw_mutant(void) { hw_pk3_case(98, 1, 0); }

/* -testdata (tools/mk-synth-testgame.py): FS_Init accepts a data1 with no
 * Raven pak only with the flag AND data1/hexenwail-testdata.txt starting with
 * the magic line AND no pak recognised in data1, and then grants nothing: gameflags
 * stay 0.  Each half missing is the ordinary refusal, and with Raven data
 * present the flag changes nothing.  marker: 0 none, 1 the magic, 2 a near
 * miss of the same length, 3 the magic short of its newline, 4 a directory
 * by that name, 5 the magic in userdir/data1 only.  pak: 0 none, 1 the whole
 * demo pk3, 2 a mod pk3. */
#define TESTDATA_MAGIC_LINE "HEXENWAIL SYNTHETIC TEST DATA 1\n"
static void testdata_case(const char *tag, int flag, int marker, int pak)
{
	char p[512];
	int want_ok = (flag && marker == 1 && pak == 0) || pak == 1;

	snprintf(base, sizeof base, "%s/base-%s", root, tag);
	mkdir(base, 0755);
	path_join(p, sizeof p, base, "data1");
	mkdir(p, 0755);
	if (marker == 4) {
		path_join(p, sizeof p, base, "data1/hexenwail-testdata.txt");
		mkdir(p, 0755);
	} else if (marker) {
		FILE *f;
		if (marker == 5) {
			path_join(p, sizeof p, user, "data1");
			mkdir(p, 0755);
			path_join(p, sizeof p, user, "data1/hexenwail-testdata.txt");
		} else {
			path_join(p, sizeof p, base, "data1/hexenwail-testdata.txt");
		}
		f = fopen(p, "wb");
		fputs(marker == 2 ? "HEXENWAIL SYNTHETIC TEST DATA 2\n"
		      : marker == 3 ? "HEXENWAIL SYNTHETIC TEST DATA 1"
				    : TESTDATA_MAGIC_LINE "generated\n", f);
		fclose(f);
	}
	if (pak == 1) {
		path_join(p, sizeof p, base, "data1/000-pak0.pk3");
		write_demo_pk3(p, 797);
	} else if (pak == 2) {
		path_join(p, sizeof p, base, "data1/mod.pk3");
		write_zip_variant(p, 0);
	}

	parms_testdata = flag;
	err_armed = 1;
	if (setjmp(err_env)) {
		call("FS_Init refused");
		check(!want_ok, "%s: FS_Init refused: %s", tag, err_buf);
		check(strstr(err_buf, "Unable to find a proper Hexen II installation") != NULL,
		      "%s: refused for the wrong reason: %s", tag, err_buf);
		return;
	}
	parms_init();
	FS_Init();
	call("FS_Init returned");
	rec_getters();
	check(want_ok, "%s: FS_Init accepted it", tag);
	if (pak == 1)
		check((gameflags & GAME_DEMO) && !(gameflags & (GAME_MODIFIED | GAME_REGISTERED0)),
		      "%s: gameflags 0x%x, wanted GAME_DEMO alone", tag, (unsigned)gameflags);
	else
		check(gameflags == 0, "%s: test data granted gameflags 0x%x", tag,
		      (unsigned)gameflags);
}

static void scenario_testdata(void) { testdata_case("testdata", 1, 1, 0); }
static void scenario_testdata_noflag(void) { testdata_case("testdata-noflag", 0, 1, 0); }
static void scenario_testdata_nomarker(void) { testdata_case("testdata-nomarker", 1, 0, 0); }
static void scenario_testdata_badmagic(void) { testdata_case("testdata-badmagic", 1, 2, 0); }
static void scenario_testdata_mod(void) { testdata_case("testdata-mod", 1, 1, 2); }
static void scenario_testdata_demo(void) { testdata_case("testdata-demo", 1, 1, 1); }
static void scenario_testdata_short(void) { testdata_case("testdata-short", 1, 3, 0); }
static void scenario_testdata_dir(void) { testdata_case("testdata-dir", 1, 4, 0); }
static void scenario_testdata_userdir(void) { testdata_case("testdata-userdir", 1, 5, 0); }

/* The `game` command (#1272): Ironwail's COM_Game_f syntax over the C
 * original's Host_Game_f and the port's.  Client arm only -- the dedicated
 * builds register no `game`.  Every mod lives in the userdir (the demo base
 * is a read-only store), each with a game1272.txt naming itself, so which
 * one a lookup resolves pins the mount order.  The demo is not registered,
 * and `game` refuses mods to it (#171), so the case grants the flag the way
 * a registered pak0 would; both arms get the same poke. */
#ifndef SERVERONLY
static cvar_t game_max_edicts = {"max_edicts", "16384", CVAR_NONE};
static cvar_t game_code = {"sv_gamecode", "0", CVAR_ARCHIVE};

static void game_mod(const char *dir)
{
	char p[512], f[512];

	path_join(p, sizeof p, user, dir);
	mkdir(p, 0755);
	path_join(f, sizeof f, p, "game1272.txt");
	write_bytes(f, dir, strlen(dir) + 1);
}

/* The startup script Host_Game_f queues.  The real one (the cmd substrate's)
 * looks hexen.rc up through FS_FileExists by its unrenamed name, which in the
 * C arm is the Rust module's, never initialised there -- so the two arms would
 * differ on a lookup that is not the one under test.  Linked with
 * --wrap=Cmd_StartupScript, so the C original's direct call and the shim's
 * both land here. */
const char *__wrap_Cmd_StartupScript(void);
const char *__wrap_Cmd_StartupScript(void)
{
	rec_int(0x5C01);
	if (Cvar_FindVar("sv_gamecode"))
		return "sv_gamecode 1\n";
	return "exec hexen.rc\n";
}

static void game_setup(void)
{
	parms_init();
	Cbuf_Init();
	FS_Init();
	gameflags |= GAME_REGISTERED;
	Cvar_RegisterVariable(&game_max_edicts);
	game_mod("moda");
	game_mod("modb");
	game_mod("portals");	/* userdir only: there is no basedir/portals */
}

/* One command, then everything a switch changes. */
static void game_cmd(const char *text)
{
	unsigned int path_id = 0;
	byte *top;

	con_log[0] = '\0';
	call(text);
	Cmd_ExecuteString(text, src_command);
	rec_str(fs_gamedir_nopath);
	rec_str(FS_GetGamedir());
	rec_str(FS_GetUserdir());
	rec_int((int)FS_GetPortalsPathID());
	rec_int((int)FS_GetGamedirPathID());
	rec_int((int)(gameflags & GAME_PORTALS));
	rec_str(game_max_edicts.string);
	top = FS_LoadMallocFile("game1272.txt", &path_id);
	rec_str(top ? (const char *)top : "(none)");
	rec_int((int)path_id);
	free(top);
}

static int game_said(const char *want)
{
	return strstr(con_log, want) != NULL;
}

/* "game" reports Ironwail's way; several directories mount bottom to top,
 * the last one the gamedir; the same list again is no switch. */
static void scenario_game_dirs(void)
{
	game_setup();
	game_cmd("game");
	check(game_said("\"game\" is \"data1\"\n"), "game: base report: %s", con_log);
	game_cmd("game moda modb");
	check(game_said("\"game\" changed to \"data1;moda;modb\""), "game: two dirs: %s", con_log);
	check(!strcmp(fs_gamedir_nopath, "modb"), "game: the gamedir is the last dir, not %s",
	      fs_gamedir_nopath);
	game_cmd("game");
	check(game_said("\"game\" is \"data1;moda;modb\"\n"), "game: two-dir report: %s", con_log);
	game_cmd("game MODA modb data1 moda");
	check(game_said("\"game\" is already \"data1;moda;modb\""),
	      "game: data1 and a repeat are no new dirs: %s", con_log);
	game_cmd("game modb moda");
	check(game_said("\"game\" changed to \"data1;modb;moda\""), "game: order is the order given: %s",
	      con_log);
	game_cmd("game -modb moda");
	check(game_said("\"game\" is already \"data1;modb;moda\""), "game: a -name dir goes first: %s",
	      con_log);
	game_cmd("game moda nosuch");
	check(game_said("Game directory \"nosuch\" not found"), "game: a missing dir: %s", con_log);
	check(!strcmp(fs_gamedir_nopath, "moda"), "game: a refused switch moved the gamedir to %s",
	      fs_gamedir_nopath);
	game_cmd("game data1");
	check(game_said("\"game\" changed to \"data1\""), "game: back to data1: %s", con_log);
	gameflags &= ~GAME_REGISTERED;
	game_cmd("game moda");
	check(game_said("full version of Hexen II"), "game: the demo gate: %s", con_log);
}

static void write_portals_pk3(const char *path, int mutant)
{
	static const struct pk3_mark marks[] = {
		{"default.cfg", 3164}, {"maps/keep1.bsp", 2500124},
		{"maps/tibet1.bsp", 2463304}, {"maps/tibet7.bsp", 2749412},
		{"progs.dat", 32}
	};
	write_marked_pk3(path, 245, marks, sizeof marks / sizeof marks[0], mutant);
}

/* The real demo has only loose gamecode. Provide an archive copy so a
 * base override and the mission pack's higher-priority PK3 can compete. */
static void scenario_game_sources(void)
{
	char path[512];
	qboolean loose[2];
	snprintf(base, sizeof base, "%s/base-campaign", root);
	mkdir(base, 0755);
	path_join(path, sizeof path, base, "data1");
	mkdir(path, 0755);
	path_join(path, sizeof path, base, "data1/demo.pk3");
	write_demo_pk3(path, 797);
	path_join(path, sizeof path, base, "portals");
	mkdir(path, 0755);
	path_join(path, sizeof path, base, "portals/expansion.pk3");
	write_portals_pk3(path, 0);
	game_setup();
	path_join(path, sizeof path, user, "data1/progs.dat");
	write_bytes(path, "base", 4);
	check(FS_ProbeCampaigns(loose) && loose[0] && !loose[1],
	      "game: base loose gamecode must not hide the expansion PK3");
	unlink(path);
}

/* -portals is the mission pack flag; portals goes first wherever it is
 * named; the old trailing number still parses as the flag, never a dir. */
static void scenario_game_portals(void)
{
	char mounted[FS_GAMENAMES_LEN];
	char archive[512], pak[512], progs[512];
	const char *matches[MAX_MATCHES];
	qboolean loose[2];
	unsigned int before;
	game_setup();
	path_join(archive, sizeof archive, user, "portals/mission.pk3");
	path_join(pak, sizeof pak, user, "portals/pak3.pak");
	path_join(progs, sizeof progs, user, "portals/PROGS.DAT");
	check(!FS_ProbeCampaigns(NULL), "game: saves alone counted as the expansion");
	write_pak(pak);
	write_portals_pk3(archive, 1);
	check(!FS_ProbeCampaigns(NULL) && !ListGames("portals", matches, 0),
	      "game: unrelated pak3 or wrong-size PK3 marker accepted");
	FS_FreeNameList();
	game_cmd("game moda -portals");
	check(!strcmp(fs_gamedir_nopath, "data1") && !FS_GetPortalsPathID(),
	      "game: invalid expansion changed the active mount");
	game_cmd("game moda 1");
	check(!strcmp(fs_gamedir_nopath, "moda") && !FS_GetPortalsPathID(),
	      "game: invalid expansion should be optional for legacy 1");
	unlink(pak);
	write_portals_pk3(archive, 0);
	before = gameflags;
	check(FS_ProbeCampaigns(loose) && !loose[1], "game: PK3-only expansion not found");
	check(ListGames("portals", matches, 0) == 1 && !strcmp(matches[0], "portals"),
	      "game: userdir-only PK3 not offered");
	FS_FreeNameList();
	write_bytes(progs, "override", 8);
	check(FS_ProbeCampaigns(loose) && !loose[0] && loose[1],
	      "game: expansion-only loose override not found");
	check(gameflags == before && !FS_GetPortalsPathID() && !strcmp(fs_gamedir_nopath, "moda"),
	      "game: campaign preview altered the running mod");
	game_cmd("game moda -portals");
	check(game_said("\"game\" changed to \"data1;portals;moda\""), "game: -portals: %s", con_log);
	check(FS_GetPortalsPathID() != 0, "game: -portals mounted no portals path id");
	check((gameflags & GAME_PORTALS) && FS_FileExists("progs.dat", NULL) && !file_from_pak,
	      "game: PK3-only expansion or its loose override not mounted");
	FS_GameNames(mounted);
	check(!strcmp(mounted, "data1;portals;moda"), "package order: %s", mounted);
	game_cmd("game moda portals");
	check(game_said("\"game\" is already \"data1;portals;moda\""),
	      "game: portals is hoisted below the mod: %s", con_log);
	game_cmd("game portals");
	check(game_said("\"game\" changed to \"data1;portals\""), "game: portals alone: %s", con_log);
	/* The base mark: under a mod, portals is the base FS_Gamedir keeps;
	 * alone it is the gamedir, and FS_Gamedir unwinds it, as before. */
	call("FS_Gamedir over portals alone");
	FS_Gamedir("modb");
	rec_int((int)FS_GetPortalsPathID());
	game_cmd("game moda -portals");
	call("FS_Gamedir over a mod on portals");
	FS_Gamedir("modb");
	rec_int((int)FS_GetPortalsPathID());
	check(FS_GetPortalsPathID() != 0, "game: FS_Gamedir dropped the portals under a mod");
	/* A userdir-only expansion also satisfies the legacy optional flag. */
	game_cmd("game moda 1");
	check(game_said("\"game\" changed to \"data1;portals;moda\""), "game: legacy flag: %s", con_log);
	game_cmd("game moda 0");
	check(game_said("\"game\" changed to \"data1;moda\""), "game: legacy 0: %s", con_log);
	game_cmd("game 1");
	check(game_said("Game directory \"1\" not found"), "game: a first-argument number is a dir: %s",
	      con_log);
	unlink(archive);
	unlink(progs);
}

static void scenario_game_campaign(void)
{
	game_setup();
	Cvar_RegisterVariable(&game_code);
	game_cmd("game moda");
	Cbuf_Execute();
	Cvar_Set("sv_gamecode", "2");
	game_cmd("game portals -gamecode 3");
	Cbuf_Execute();
	check(game_code.integer == 2 && !strcmp(fs_gamedir_nopath, "moda"),
	      "game: refused campaign applied a choice");
	game_cmd("game data1 -gamecode 3");
	check(saved_gamecode == 2, "game: outgoing mod saved campaign choice");
	Cbuf_Execute();
	check(game_code.integer == 3 && !strcmp(fs_gamedir_nopath, "data1"),
	      "game: destination config overrode explicit campaign choice");
	game_cmd("game data1 -gamecode 0");
	Cbuf_Execute();
	check(game_code.integer == 0, "game: same campaign ignored explicit install choice");
	game_cmd("game moda");
	Cbuf_Execute();
	check(game_code.integer == 1, "game: stale choice survived into another switch");
}

/* ':' is refused at runtime as -game refuses it at launch, with every other
 * path form, before anything is torn down. */
static void scenario_game_paths(void)
{
	static const char *const bad[] = {
		"game x:y", "game C:moda", "game moda x:y", "game -x:y", "game moda/x",
		"game ..", "game moda\\x", "game .", "game -",
	};
	size_t i;

	game_setup();
	game_cmd("game moda");
	for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		game_cmd(bad[i]);
		check(game_said("gamedir should be a single directory name, not a path"),
		      "game: %s was not refused: %s", bad[i], con_log);
		check(!strcmp(fs_gamedir_nopath, "moda"), "game: %s moved the gamedir to %s",
		      bad[i], fs_gamedir_nopath);
	}
}

/* max_edicts goes back to its default on every switch, and only on one. */
static void scenario_game_edicts(void)
{
	game_setup();
	Cvar_Set("max_edicts", "2048");
	game_cmd("game moda");
	check(!strcmp(game_max_edicts.string, "16384"), "game: max_edicts kept %s across a switch",
	      game_max_edicts.string);
	Cvar_Set("max_edicts", "4096");
	game_cmd("game moda");
	check(!strcmp(game_max_edicts.string, "4096"), "game: the same game again reset max_edicts");
	game_cmd("game x:y");
	check(!strcmp(game_max_edicts.string, "4096"), "game: a bad path reset max_edicts");
	game_cmd("game data1");
	check(!strcmp(game_max_edicts.string, "16384"), "game: back to data1 kept max_edicts %s",
	      game_max_edicts.string);
}
#endif	/* !SERVERONLY */

/*----------------------------------------------------------------------------
 * case runner
 *--------------------------------------------------------------------------*/

struct child_result {
	size_t len;
	int checks;
	int failures;
};

static int run_case(const char *name, void (*fn)(void))
{
	char path[256];
	struct child_result hdr;
	int fd, status = 0;
	pid_t pid;
	size_t got;

	(void)name;
	snprintf(path, sizeof path, "%s/case-%d", root, (int)getpid());
	fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		fprintf(stderr, "harness: cannot open %s\n", path);
		return -1;
	}

	pid = fork();
	if (pid == 0) {
		trace_len = 0;
		checks = 0;
		failures = 0;
		/* Each case starts from the state the engine starts in: the globals
		 * are the harness's, so reset them the way the C initialisers do. */
		fn();
		hdr.len = trace_len;
		hdr.checks = checks;
		hdr.failures = failures;
		if (write(fd, &hdr, sizeof hdr) != (ssize_t)sizeof hdr)
			_exit(2);
		if (write(fd, trace, trace_len) != (ssize_t)trace_len)
			_exit(2);
		_exit(0);
	}

	waitpid(pid, &status, 0);
	if (lseek(fd, 0, SEEK_SET) < 0 ||
	    read(fd, &hdr, sizeof hdr) != (ssize_t)sizeof hdr) {
		close(fd);
		unlink(path);
		/* A case that died must never read as agreement: two arms that
		 * both segfault would otherwise produce identical traces and a
		 * passing comparison, which is a gate that proves nothing. */
		printf("case %-24s CHILD DIED (signal %d) -- FAILURE\n", name,
			WIFSIGNALED(status) ? WTERMSIG(status) : -1);
		rec_int(0xDEAD);
		rec_str(name);
		failures++;
		return -1;
	}
	got = (size_t)read(fd, trace + trace_len, hdr.len);
	rec_int(0xCA5E);
	rec_str(name);
	rec_int((int)got);
	rec(trace + trace_len, got);
	trace_len += got;
	checks += hdr.checks;
	failures += hdr.failures;
	close(fd);
	unlink(path);
	printf("case %-24s %6zu bytes, %d checks, %d failures, exit %d\n",
		name, hdr.len, hdr.checks, hdr.failures,
		WIFEXITED(status) ? WEXITSTATUS(status) : -1);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		printf("case %-24s child exited %d -- FAILURE\n", name,
			WIFEXITED(status) ? WEXITSTATUS(status) : -1);
		failures++;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *out = argc > 1 ? argv[1] : "/tmp/quakefs-harness.trace";
	const char *only = argc > 2 ? argv[2] : NULL;
	FILE *f;

	fixture_setup();

	printf("quakefs differential harness, implementation: %s\n",
#ifdef IMPL_C_ARM
		"C original (renamed)"
#else
		"Rust"
#endif
	);

	/* hwsv requires hw/ and has different modified-game rules. */
	if (!only && QuakeFS_TargetIsH2W())
		only = "hw-pk3";
	if (only && !strcmp(only, "hw-pk3")) {
		run_case("hw-beta", scenario_hw_beta);
		run_case("hw-latest", scenario_hw_latest);
		run_case("hw-modified", scenario_hw_modified);
		run_case("hw-mutant", scenario_hw_mutant);
	}
	if (!only || !strcmp(only, "init"))
		run_case("init", scenario_init);
	if (!only || !strcmp(only, "pak")) {
		run_case("pak", scenario_pak);
		run_case("bad-paks", scenario_bad_paks);
	}
	if (!only || !strcmp(only, "zip"))
		run_case("zip", scenario_zip);
	if (!only || !strcmp(only, "lists"))
		run_case("lists", scenario_lists);
	if (!only || !strcmp(only, "write"))
		run_case("write", scenario_write);
	if (!only || !strcmp(only, "fatal-missing"))
		run_case("fatal-missing", scenario_fatal_missing);
	if (!only || !strcmp(only, "fatal-gamedir"))
		run_case("fatal-gamedir", scenario_fatal_gamedir);
	if (!only || !strcmp(only, "case-path"))
		run_case("case-path", scenario_case_path);
	if (!only || !strcmp(only, "lookup-batch"))
		run_case("lookup-batch", scenario_lookup_batch);
	if (!only || !strcmp(only, "demo-pk3"))
		run_case("demo-pk3", scenario_demo_pk3);
	if (!only || !strcmp(only, "demo-pk3-mod"))
		run_case("demo-pk3-mod", scenario_demo_pk3_mod);
	if (!only || !strcmp(only, "demo-pk3-short"))
		run_case("demo-pk3-short", scenario_demo_pk3_short);
	if (!only || !strcmp(only, "old-demo-pk3"))
		run_case("old-demo-pk3", scenario_old_demo_pk3);
	if (!only || !strcmp(only, "old-demo-pk3-mutant"))
		run_case("old-demo-pk3-mutant", scenario_old_demo_pk3_mutant);
	if (!only || !strcmp(only, "testdata"))
		run_case("testdata", scenario_testdata);
	if (!only || !strcmp(only, "testdata-noflag"))
		run_case("testdata-noflag", scenario_testdata_noflag);
	if (!only || !strcmp(only, "testdata-nomarker"))
		run_case("testdata-nomarker", scenario_testdata_nomarker);
	if (!only || !strcmp(only, "testdata-badmagic"))
		run_case("testdata-badmagic", scenario_testdata_badmagic);
	if (!only || !strcmp(only, "testdata-mod"))
		run_case("testdata-mod", scenario_testdata_mod);
	if (!only || !strcmp(only, "testdata-demo"))
		run_case("testdata-demo", scenario_testdata_demo);
	if (!only || !strcmp(only, "testdata-short"))
		run_case("testdata-short", scenario_testdata_short);
	if (!only || !strcmp(only, "testdata-dir"))
		run_case("testdata-dir", scenario_testdata_dir);
	if (!only || !strcmp(only, "testdata-userdir"))
		run_case("testdata-userdir", scenario_testdata_userdir);
#ifndef SERVERONLY
	if (!only || !strcmp(only, "game")) {
		run_case("game-dirs", scenario_game_dirs);
		run_case("game-portals", scenario_game_portals);
		run_case("game-sources", scenario_game_sources);
		run_case("game-campaign", scenario_game_campaign);
		run_case("game-paths", scenario_game_paths);
		run_case("game-edicts", scenario_game_edicts);
	}
#endif

	rec_int(0xF1A1);
	rec_int(checks);
	rec_int(failures);

	f = fopen(out, "wb");
	if (!f) {
		fprintf(stderr, "harness: cannot write %s\n", out);
		return 2;
	}
	fwrite(trace, 1, trace_len, f);
	fclose(f);

	printf("trace %zu bytes, %d checks, %d failures -> %s\n",
		trace_len, checks, failures, out);
	printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}

/* The file ends at run_case(): every case runs in a child per implementation and
 * the traces are compared with memcmp, so a difference is reported as a byte
 * offset rather than as a failing assertion. */
