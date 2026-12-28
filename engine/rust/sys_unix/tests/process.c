/* SPDX-License-Identifier: GPL-2.0-or-later
 * Foreground host for both fixture generation and release replay. Each
 * executable owns main, descriptors, filesystem, allocation and exit.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "quakedef.h"
#include <assert.h>
#include <errno.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

/* Keep the banner formatting and argument order independent of the build
 * machine and release number. The target still supplies its engine version. */
#undef PLATFORM_STRING
#define PLATFORM_STRING "<platform>"
#ifndef H2W
#undef HW_VERSION
#define HW_VERSION "<version>"
#endif

static const char *scenario;
static int frames, ticks;
static int is (const char *s) { return !strcmp(scenario, s); }
static struct passwd *fixture_pw (uid_t uid)
{
	static struct passwd result;
	(void)uid;
	result.pw_dir = is("no-home") || is("fallback-home") ? NULL : getenv("HOME");
	return &result;
}

static time_t fixture_time (time_t *p)
{
	if (p) *p = 951827696;
	return 951827696; /* leap day */
}

#ifdef SERVERONLY
static int fixture_clock (struct timeval *tp, void *tz)
{
	(void)tz;
	static const long usecs[] = {900000, 901000, 921000, 945000, 989000, 999001};
	assert(ticks < (int)(sizeof(usecs)/sizeof(*usecs)));
	tp->tv_sec = 1700000000;
	tp->tv_usec = usecs[ticks++];
	printf("clock %ld\n", (long)tp->tv_usec);
	return 0;
}
#endif

#ifdef WEB_FIXTURE
/* Include the engine headers as native above. The web sys.h switch disables
 * a separate userdir, and the actual JS payload arguments are observable. */
#undef DO_USERDIRS
#define DO_USERDIRS 0
#define __EMSCRIPTEN__ 1
static void emscripten_cancel_main_loop (void) { puts("cancel web frames"); }
#define EM_ASM(js,arg) printf("browser %s: %s\n", #arg, arg)
#endif

#define getpwuid fixture_pw
#define gettimeofday fixture_clock
#define time fixture_time
#include DRIVER
#ifdef H2W
extern int devlog;
#endif
#undef time
#undef gettimeofday
#undef getpwuid

quakeparms_t *host_parms;

int COM_CheckParm (const char *name)
{
	printf("check %s\n", name);
	for (int i = 1; i < com_argc; ++i)
		if (!strcmp(com_argv[i], name)) return i;
	return 0;
}

void COM_ValidateByteorder (void) { puts("validate"); }
void CON_Printf (unsigned flags, const char *fmt, ...)
{
	va_list ap;
	printf("con(%u): ", flags);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}

char *va (const char *fmt, ...)
{
	static char text[MAX_OSPATH];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	return text;
}

size_t q_strlcpy (char *out, const char *s, size_t cap)
{
	size_t len = strlen(s);
	if (cap) {
		size_t n = len < cap ? len : cap - 1;
		memcpy(out, s, n);
		out[n] = 0;
	}
	return len;
}

FILE *Sys_fopen (const char *path, const char *mode)
{
	printf("open %s %s\n", path, mode);
	if (!strcmp(path, "denied")) return NULL;
	if (!strcmp(path, "short")) return fopen("empty", mode);
	return fopen(path, mode);
}

static int compare_names (const void *a, const void *b)
{
	return strcmp(a, b);
}

static void files (void)
{
	char dirs[4][64];
	struct stat st;
	struct utimbuf saved = {700000000, 700000123};
	fsfind_t a, b;
	assert(Sys_mkdir("saves", true) == 0);
	assert(Sys_mkdir("saves", false) == 0);
	assert(Sys_mkdir(".hidden", true) == 0);
	assert(Sys_mkdir("other", true) == 0);
	assert(Sys_mkdir("saves/folder.sav", true) == 0);
	printf("missing %d %ld %d\n", Sys_FileType("none"), Sys_filesize("none"), Sys_mkdir("none/sub", false));
	printf("dirs %d %ld\n", Sys_FileType("saves"), Sys_filesize("saves"));
	FILE *f = fopen("saves/héx.sav", "wb");
	assert(f);
	for (int i = 0; i < 16389; ++i) fputc(i & 255, f);
	assert(!fclose(f));
	assert(!utime("saves/héx.sav", &saved));
	assert(!Sys_CopyFile("saves/héx.sav", "other/copy.sav"));
	assert(!stat("other/copy.sav", &st) && st.st_mtime == saved.modtime);
	f = fopen("other/copy.sav", "rb");
	assert(f);
	for (int i = 0; i < 16389; ++i) assert(fgetc(f) == (i & 255));
	assert(fgetc(f) == EOF);
	fclose(f);
	printf("copy %d %ld\n", Sys_FileType("other/copy.sav"), Sys_filesize("other/copy.sav"));
	assert(Sys_mkdir("other/copy.sav", false) != 0);
	assert(Sys_CopyFile("absent", "x") == 1);
	assert(Sys_CopyFile("other/copy.sav", "none/sub") == 1);
	assert(!fclose(fopen("empty", "wb")));
	assert(!Sys_CopyFile("empty", "empty-copy"));
	assert(!Sys_CopyFile("other/copy.sav", "short"));
	assert(Sys_CopyFile("short", "short-copy") == 1);
	assert(!Sys_CopyFile("empty", "denied-copy"));
	assert(!Sys_rename("denied-copy", "denied"));
	assert(Sys_CopyFile("denied", "output") == 1);
	assert(!symlink("../other/copy.sav", "saves/ref.txt"));
	assert(!mkfifo("saves/pipe.sav", 0600));
	printf("fifo %d %ld\n", Sys_FileType("saves/pipe.sav"), Sys_filesize("saves/pipe.sav"));
	const char *first = Sys_FindFirstFile(&a, "saves", "*.sav");
	const char *second = Sys_FindFirstFile(&b, "other", "c[oa]*.sav");
	assert(first == a.name && second == b.name);
	/* HFS+ returns the decomposed spelling of the same filename. */
	if (!strcmp(first, "he\xcc\x81x.sav")) first = "héx.sav";
	printf("first %s second %s\n", first, second);
	assert(!Sys_FindNextFile(&a) && !Sys_FindNextFile(&b));
	Sys_FindClose(&b);
	Sys_FindClose(&a);
	Sys_FindClose(&a);
	assert(!Sys_FindNextFile(&a));
	assert(!Sys_FindFirstFile(&a, "missing", "*") && !a.priv && !*a.name);
	assert(!Sys_FindFirstFile(&a, "other", "*.txt"));
	Sys_FindClose(&a);
	assert(Sys_FindFirstFile(&a, "saves", "*.txt"));
	printf("link %s\n", a.name);
	Sys_FindClose(&a);
	printf("listing %d %d %d\n", Sys_ListDirectories("saves", dirs, 0),
		Sys_ListDirectories("none", dirs, 4), Sys_ListDirectories(".", dirs, 1));
	int n = Sys_ListDirectories(".", dirs, 4);
	qsort(dirs, n, sizeof(dirs[0]), compare_names);
	for (int i = 0; i < n; ++i) printf("dir %s\n", dirs[i]);
	assert(!Sys_unlink("other/copy.sav"));
	assert(!Sys_rmdir("other"));
}

static void console (void)
{
	int fds[2];
	assert(!pipe(fds));
	assert(dup2(fds[0], 0) == 0);
	close(fds[0]);
	assert(!Sys_ConsoleInput());
	assert(write(fds[1], "\babc\b", 5) == 5);
	assert(!Sys_ConsoleInput());
	char buf[256];
	memset(buf, 'x', sizeof(buf));
	assert(write(fds[1], "def\r\n", 5) == 5);
	assert(write(fds[1], buf, 255) == 255);
	assert(write(fds[1], "\n", 1) == 1);
	assert(write(fds[1], buf, 256) == 256);
	assert(write(fds[1], "end\npartial", 11) == 11);
	close(fds[1]);
	for (int i = 0; i < 8; ++i) {
		const char *line = Sys_ConsoleInput();
		if (line) printf("line[%zu] %s|\n", strlen(line), line);
		else puts("no line");
	}
}

static void initialized (void)
{
#ifdef __wasm__
	scenario = com_argv[1];
#endif
	assert(host_parms->membase);
	printf("init %s %s %d %d %d\n", host_parms->basedir, host_parms->userdir,
		host_parms->argc, host_parms->memsize, isDedicated);
	if (is("console") || is("dumb") || is("raw") || is("pipe")) console();
	if (is("files")) files();
	if (is("properties")) {
		printf("short read %d\n", Sys_CopyFile("short", "short-copy"));
		for (int i = 0; i < 256; ++i) {
			const char *line = Sys_ConsoleInput();
			assert(line);
			printf("input[%zu] %s|\n", strlen(line), line);
		}
	}
	if (is("mkdir-error")) Sys_mkdir("missing/sub", true);
	if (is("fatal") || is("nolog")) Sys_Error("bad %d %% %s", 23, "text");
	if (is("quit")) Sys_Quit();
	if (is("terminal")) {
		Sys_PrintTerm("visible\x89\n");
#ifndef SERVERONLY
		Sys_FlushTerm();
#endif
		sys_nostdout.integer = 1;
		Sys_PrintTerm("silent\n");
#ifndef SERVERONLY
		Sys_FlushTerm();
#endif
	}
#ifdef SERVERONLY
	char buf[20];
	assert(Sys_DateTimeString(buf) == buf);
	printf("date %s %s\n", buf, Sys_DateTimeString(NULL));
#endif
}

#ifdef SERVERONLY
static unsigned bits (float dt)
{
	uint32_t word;
	memcpy(&word, &dt, sizeof(word));
	return word;
}
#endif

#ifdef H2W
FILE *sv_logfile;
int isatty (int fd) { return fd == 0 && !is("pipe"); }
void SV_Init (void)
{
	printf("SV_Init devlog=%d\n", devlog);
	if (!is("nolog")) sv_logfile = stdout;
	initialized();
}
const char *FS_GetGamedir (void) { return "game-dir"; }
const char *FS_GetUserdir (void) { return "user-dir"; }
int NET_CheckReadTimeout (long sec, long usec)
{
	static int waits;
	printf("wait %ld %ld\n", sec, usec);
	return waits++ == 0 ? -1 : waits % 2;
}
void SV_Frame (float dt)
{
	printf("SV_Frame %08x\n", bits(dt));
	if (++frames == 4) exit(0);
}
#else
unsigned int con_debuglog;
void LOG_Init (quakeparms_t *p)
{
	assert(p == host_parms);
	printf("LOG_Init %s %s\n", p->basedir, p->userdir);
	con_debuglog = !is("nolog");
}
void LOG_Print (const char *text) { printf("log[%s]\n", text); }
void Host_Init (void) { initialized(); }
void Host_Shutdown (void) { printf("shutdown err=%d\n", host_parms->errstate); }
#ifdef SERVERONLY
cvar_t sys_ticrate = {"sys_ticrate", "0.02", CVAR_NONE, .value = 0.02f};
int usleep (useconds_t usec) { printf("sleep %u\n", (unsigned)usec); return 0; }
void Host_Frame (float dt)
{
	printf("Host_Frame %08x\n", bits(dt));
	sys_ticrate.value = 0.04f;
	if (++frames == 2) exit(0);
}
#else
char fs_gamedir_nopath[MAX_QPATH] = "switched-mod";
void Sys_CheckSDL (void) { printf("check SDL %d\n", isDedicated); }
void Sys_SDLInit (void) { puts("init SDL"); }
void Sys_SDLShutdown (void) { puts("shutdown SDL"); }
void Sys_MainLoop (void) { puts("SDL loop"); exit(0); }
#endif
#endif

static void status (void)
{
	printf("exit err=%d\n", host_parms ? host_parms->errstate : -1);
}

__attribute__((constructor)) static void setup (void)
{
#ifdef __wasm__
	scenario = "";
	EM_ASM({
		globalThis.dispatchEvent = event => console.log(event.type, JSON.stringify(event.detail));
		globalThis.HexenwailBoot = { onQuit: detail => console.log('onQuit', JSON.stringify(detail)) };
	});
#else
	scenario = getenv("UNIX_SCENARIO");
	assert(scenario);
	setvbuf(stdout, NULL, _IONBF, 0);
	atexit(status);
	alarm(3);
	setenv("TERM", is("dumb") || is("raw") ? scenario : "xterm", 1);
	if (is("no-home")) unsetenv("HOME");
	if (is("relative")) setenv("XDG_DATA_HOME", "relative", 1);
#if DO_USERDIRS
	assert(!mkdir("profile", 0700));
#ifdef PLATFORM_OSX
	assert(!mkdir("profile/Library", 0700));
	assert(!mkdir("profile/Library/Application Support", 0700));
#endif
	if (is("legacy")) assert(!mkdir("profile/.hexen2", 0700));
#endif
	if (is("cwd-error")) {
		assert(!mkdir("lost", 0700) && !chdir("lost") && !rmdir("../lost"));
	}
#endif
}
