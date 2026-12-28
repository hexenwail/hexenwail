/* SPDX-License-Identifier: GPL-2.0-or-later
 * Win32, host and SDL events for one fresh process. The generator includes
 * an original entry point; Cargo supplies only the production C adapter.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include <assert.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <wchar.h>

#define COMPILE_TIME_ASSERT(name, cond) _Static_assert(cond, #name)
#define WINAPI
#define APIENTRY
#define MAX_PATH 260
#define MAX_OSPATH MAX_PATH
#define MAX_NUM_ARGVS 50
#define MAX_PRINTMSG 1024
#define ERROR_NO_UNICODE_TRANSLATION 1113
#define ERROR_ALREADY_EXISTS 183
#define CP_UTF8 65001
#define CP_ACP 0
#define MB_ERR_INVALID_CHARS 8
#define INVALID_HANDLE_VALUE ((void *)-1)
#define FILE_ATTRIBUTE_DIRECTORY 16
#define MOVEFILE_REPLACE_EXISTING 1
#define STD_INPUT_HANDLE ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define MB_OK 0
#define MB_ICONSTOP 16
#define MB_SETFOREGROUND 65536
#define FALSE 0
#define KEY_EVENT 1
#define FS_ENT_NONE 0
#define FS_ENT_FILE 1
#define FS_ENT_DIRECTORY 2
#define CVAR_NONE 0
#define CVAR_ARCHIVE 1
#define HW_VERSION "dev"
#define ENGINE_NAME "Hexenwail"
#define ENGINE_VERSION 1.12
#define HOT_VERSION_STR "1.5.10"
#define HOT_VERSION_REL_DATE "date"
#define PLATFORM_STRING "windows"
#define HX_FRAME_TIME 0.05
#define Con_Infof(cat, ...) printf(__VA_ARGS__)
#define Sys_Printf printf
#define q_vsnprintf vsnprintf
#define q_snprintf snprintf
#define q_strcasecmp strcasecmp
#define ReadConsoleInput ReadConsoleInputA

typedef uint32_t DWORD;
typedef void *HANDLE, *HINSTANCE, *HMODULE;
typedef char *LPSTR;
typedef wchar_t WCHAR, *LPWSTR;
typedef int BOOL, qboolean;
typedef struct { DWORD dwFileAttributes, times[6], nFileSizeHigh, nFileSizeLow, reserved[2];
	WCHAR cFileName[260], alternate[14]; } WIN32_FIND_DATAW;
typedef struct { uint16_t EventType; union { struct { BOOL bKeyDown;
	uint16_t repeat, key, scan; union { char AsciiChar; WCHAR UnicodeChar; } uChar;
	DWORD control; } KeyEvent; } Event; } INPUT_RECORD;
typedef struct { uint16_t wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME;
/* Match the Win64 CRT rather than the replay host's struct stat. */
#include <sys/stat.h>
#undef st_mtime
struct _stat64 {
	uint32_t dev;
	uint16_t ino, mode;
	int16_t nlink, uid, gid;
	uint32_t rdev;
	int64_t size, access_time, st_mtime, change_time;
};
typedef struct { void *priv; char name[MAX_OSPATH]; } fsfind_t;
typedef struct { const char *name, *string; unsigned flags; float value; int integer;
	void (*callback)(void); void *next; const char *default_string; } cvar_t;
typedef struct { const char *basedir, *userdir; int argc; char **argv; void *membase; int memsize, errstate; } quakeparms_t;
quakeparms_t *host_parms;
cvar_t sys_ticrate = {.value = 0.0035f};
extern cvar_t sys_nostdout;
extern int devlog;
extern qboolean isDedicated;
unsigned con_debuglog = 1;
FILE *sv_logfile;
#define com_argc host_parms->argc
#define com_argv host_parms->argv

static const char *scenario = "";
#define CASE(name) (!strcmp(scenario, name))
static DWORD error;
static int frame_count;
static INPUT_RECORD keys[600];
static int pos, num;
static char terminal[8192];
static size_t written;
static int open_searches;
static int shell_blocks;
static DWORD ticks;

static void dump_output(void)
{
	printf("terminal[%zu]:", written);
	fwrite(terminal, 1, written, stdout);
	puts("|");
	written = 0;
}

_Noreturn void finish(int code)
{
	assert(!open_searches && !shell_blocks);
	dump_output();
	printf("exit=%d errstate=%d\n", code, host_parms ? host_parms->errstate : 0);
	exit(code);
}

static void q_strlcpy(char *dst, const char *src, size_t n)
{
	size_t len = strlen(src);
	if (len >= n) len = n - 1;
	memcpy(dst, src, len);
	dst[len] = 0;
}

/* The fixture uses ASCII, Latin-1 and two-byte UTF-8. ACP maps a high
 * byte directly to U+00xx; report buffer overflow separately from invalid
 * UTF-8 to expose an unconditional retry or a lenient first conversion. */
DWORD GetLastError(void) { return error; }
int MultiByteToWideChar(DWORD cp, DWORD flags, const char *src, int n, WCHAR *dst, int cap)
{
	int i = 0;
	assert(n == -1 && ((cp == CP_UTF8 && flags == MB_ERR_INVALID_CHARS) || (cp == CP_ACP && !flags)));
	if (cp == CP_ACP) puts("ACP decode");
	while (*src) {
		unsigned ch = (unsigned char)*src++;
		if (ch >= 128 && cp == CP_UTF8) {
			if ((ch & 224) != 192 || (*src & 192) != 128) {
				error = ERROR_NO_UNICODE_TRANSLATION;
				return 0;
			}
			ch = ((ch & 31) << 6) | (*src++ & 63);
		}
		if (i >= cap - 1) { error = 122; return 0; }
		dst[i++] = ch;
	}
	dst[i] = 0;
	return i + 1;
}

int WideCharToMultiByte(DWORD cp, DWORD flags, const WCHAR *src, int n, char *dst, int cap,
	const char *def, int *used)
{
	int i = 0;
	assert(cp == CP_UTF8 && !flags && n == -1 && !def && !used);
	if (CASE("argv-size-error") && !dst && *src == 'r') return 0;
	if (CASE("argv-write-error") && dst && src[0] == 'D' && src[1] == ':' && src[3] == 'J') return 0;
	while (*src) {
		unsigned ch = *src++;
		if (dst && i + 1 + (ch > 127) >= cap) return 0;
		if (ch > 127) {
			if (dst) dst[i] = 192 | (ch >> 6);
			i++;
			ch = 128 | (ch & 63);
		}
		if (dst) dst[i] = ch;
		i++;
	}
	if (dst) dst[i] = 0;
	return i + 1;
}

static DWORD wide_copy(WCHAR *dst, DWORD cap, const WCHAR *src)
{
	DWORD i = 0;
	while (src[i]) i++;
	if (cap <= i) return i + 1;
	memcpy(dst, src, (i + 1) * sizeof(*src));
	return i;
}

DWORD GetCurrentDirectoryW(DWORD cap, WCHAR *dst)
{
	static WCHAR big[302];
	const WCHAR *path = L"D:\\caf\u00e9\\//";
	puts(cap ? "cwd read" : "cwd size");
	if (CASE("cwd-error")) return 0;
	if (CASE("cwd-race") && cap) return cap;
	if (CASE("cwd-root")) path = L"/";
	if (CASE("cwd-long")) {
		for (int i = 0; i < 300; ++i) big[i] = 233;
		path = big;
	}
	return wide_copy(dst, cap, path);
}
DWORD GetCurrentDirectoryA(DWORD cap, char *dst)
{
	puts("cwd ANSI");
	if (CASE("cwd-error")) return cap;
	q_strlcpy(dst, "C:\\caf\xe9\\", cap);
	return strlen(dst);
}
DWORD GetModuleFileNameW(HMODULE h, WCHAR *dst, DWORD cap)
{
	assert(!h);
	if (CASE("module-error") || CASE("ansi")) return cap;
	return wide_copy(dst, cap, L"D:/bin/Hex\u00e9n.ExE");
}
DWORD GetModuleFileNameA(HMODULE h, char *dst, DWORD cap)
{
	puts("module ANSI");
	if (CASE("module-error")) return 0;
	q_strlcpy(dst, "D:\\bin\\ansi.exe", cap);
	return strlen(dst);
}
static int report(const char *name) { printf("report %s\n", name); return 1; }
HMODULE LoadLibraryA(const char *name) { puts(name); return CASE("no-dll") ? NULL : (void *)42; }
void (*GetProcAddress(HMODULE h, const char *name))(void)
{
	assert(h == (void *)42 && !strcmp(name, "ExcHndlSetLogFileNameA"));
	return CASE("no-setter") ? NULL : (void (*)(void))report;
}
const char *Sys_NativePath(const char *src, char *dst, size_t cap)
{
	printf("native %s\n", src);
	if (CASE("no-native")) return NULL;
	q_strlcpy(dst, "native-report", cap);
	return dst;
}

/* Supply the shell's split wide argv. */
static WCHAR command[] = L"fixture";
WCHAR *GetCommandLineW(void) { return command; }
LPWSTR *CommandLineToArgvW(WCHAR *line, int *count)
{
	static LPWSTR args[60];
	int n = 0;
	assert(line == command);
	if (CASE("ansi")) return NULL;
	++shell_blocks;
	args[n++] = L"relative.exe";
	args[n++] = L"D:\\Jeux \u00e9";
	if (CASE("version")) { args[n++] = L"--version"; args[n++] = L"-?"; }
	if (CASE("help")) { args[n++] = L"-?"; args[n++] = L"-v"; }
	if (CASE("many")) while (n < 56) args[n++] = L"a";
	else {
		args[n++] = L"-devlog";
		if (!CASE("gui")) args[n++] = L"-dedicated";
		if (!CASE("default")) args[n++] = L"-heapsize";
		if (!CASE("default") && !CASE("missing-size")) args[n++] = CASE("alloc-error") ? L"-1" : L"64";
	}
	*count = n;
	return args;
}
void *LocalFree(void *args) { assert(args && shell_blocks == 1); --shell_blocks; return NULL; }
int Sys_GetUTF8Argv(char **, int);

int COM_CheckParm(const char *name)
{
	for (int i = 1; i < com_argc; ++i)
		if (com_argv[i] && !strcmp(name, com_argv[i])) return i;
	return 0;
}

static int _snwprintf(WCHAR *dst, size_t cap, const WCHAR *fmt, const WCHAR *path, ...)
{
	int n = 0;
	const char *suffix = "*";
	if (fmt[3] == '%') {
		va_list ap;
		va_start(ap, path);
		suffix = va_arg(ap, const char *);
		va_end(ap);
	}
	while (*path && n < (int)cap) dst[n++] = *path++;
	if (n < (int)cap) dst[n++] = '/';
	while (*suffix && n < (int)cap) dst[n++] = *suffix++;
	if (n >= (int)cap) return -1;
	dst[n] = 0;
	return n;
}
static void trace_path(const char *op, const WCHAR *path)
{
	char name[1024];
	assert(WideCharToMultiByte(CP_UTF8, 0, path, -1, name, sizeof(name), NULL, NULL));
	printf("%s %s\n", op, name);
}
int CreateDirectoryW(const WCHAR *path, void *attrs)
{
	trace_path("mkdir", path);
	error = *path == 'e' ? ERROR_ALREADY_EXISTS : 5;
	return *path == 'y';
}
int RemoveDirectoryW(const WCHAR *path) { trace_path("rmdir", path); return *path != '!'; }
int DeleteFileW(const WCHAR *path) { trace_path("unlink", path); return *path != '!'; }
int MoveFileExW(const WCHAR *a, const WCHAR *b, DWORD flags)
{
	assert(flags == MOVEFILE_REPLACE_EXISTING);
	trace_path("move", a); trace_path("to", b);
	return *a != '!';
}
int CopyFileW(const WCHAR *a, const WCHAR *b, int exclusive)
{
	assert(!exclusive);
	trace_path("copy", a); trace_path("to", b);
	return *a != '!';
}
DWORD GetFileAttributesW(const WCHAR *name)
{
	trace_path("type", name);
	return *name == '!' ? UINT32_MAX : (*name == 'd' ? 18 : 32);
}

typedef struct { int open, index; } search_t;
static search_t searches[4];
static int entry(search_t *s, WIN32_FIND_DATAW *d)
{
	static const WCHAR *names[] = {L".", L".hidden", L"dir\u00e9", L"a\u00e9.sav", L"b.sav", L"wide", L"long", L"last", NULL};
	int i = s->index++;
	assert(s->open);
	if (!names[i]) return 0;
	d->dwFileAttributes = (i == 3 || i == 4) ? 32 : 18;
	if (i == 5 || i == 6) {
		for (int j = 0; j < 180; ++j) d->cFileName[j] = i == 5 ? 233 : 'z';
		d->cFileName[180] = 0;
	} else wide_copy(d->cFileName, MAX_PATH, names[i]);
	return 1;
}
HANDLE FindFirstFileW(const WCHAR *query, WIN32_FIND_DATAW *d)
{
	trace_path("find", query);
	if (*query == '!') return INVALID_HANDLE_VALUE;
	search_t *s = searches;
	while (s->open) ++s;
	assert(s < searches + 4);
	s->open = 1;
	s->index = 0;
	open_searches++;
	if (*query == 'q') entry(s, d);
	else {
		d->dwFileAttributes = *query == 'd' ? 18 : 32;
		d->nFileSizeHigh = *query == 'h';
		d->nFileSizeLow = *query == 'l' ? 0x80000000u : (*query == 'm' ? 0x7fffffffu : 9);
	}
	return s;
}
int FindNextFileW(HANDLE h, WIN32_FIND_DATAW *d) { return entry(h, d); }
int FindClose(HANDLE h)
{
	search_t *s = h;
	assert(s->open);
	s->open = 0;
	open_searches--;
	return 1;
}

int AllocConsole(void) { puts("allocate console"); return !CASE("console-error"); }
int FreeConsole(void) { puts("free console"); return 1; }
HANDLE GetStdHandle(DWORD which)
{
	assert(which == STD_INPUT_HANDLE || which == STD_OUTPUT_HANDLE);
	if (CASE("handles-error")) return which == STD_INPUT_HANDLE ? INVALID_HANDLE_VALUE : NULL;
	return (HANDLE)(uintptr_t)which;
}
int WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *done, void *async)
{
	assert(written + n <= sizeof(terminal) && !async);
	memcpy(terminal + written, buf, n);
	written += n;
	*done = n;
	return 1;
}
static void key(char c, int type, int down)
{
	assert(num < 600);
	keys[num].EventType = type;
	keys[num].Event.KeyEvent.bKeyDown = down;
	keys[num++].Event.KeyEvent.uChar.AsciiChar = c;
}
int GetNumberOfConsoleInputEvents(HANDLE h, DWORD *n)
{
	*n = num - pos;
	return !CASE("events-error") || host_parms->errstate;
}
int ReadConsoleInputA(HANDLE h, INPUT_RECORD *rec, DWORD count, DWORD *n)
{
	assert(count == 1 && pos < num);
	*rec = keys[pos++];
	*n = CASE("read-short") && !host_parms->errstate ? 0 : 1;
	return !CASE("read-error") || host_parms->errstate;
}
int MessageBoxA(void *owner, const char *text, const char *title, DWORD flags)
{
	printf("dialog %s %s %u\n", title, text, flags);
	return 1;
}
void GetLocalTime(SYSTEMTIME *t) { *t = (SYSTEMTIME){2004, 2, 0, 29, 1, 9, 53, 987}; }
DWORD timeBeginPeriod(DWORD period) { printf("period %u\n", period); return 0; }
DWORD timeGetTime(void) { return ticks++; }
void Sleep(DWORD ms) { printf("sleep %u\n", ms); }
int NET_CheckReadTimeout(long sec, long us)
{
	static int n;
	printf("wait %ld %ld\n", sec, us);
	return n++ == 0 ? -1 : 0;
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
#ifdef CLIENT
	assert(flags == (4 | 8 | (1 << 8)));
#else
	assert(flags == 1);
#endif
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}
void Sys_PrintTerm(const char *);
const char *Sys_FindNextFile(fsfind_t *);
const char *Sys_ConsoleInput(void);
_Noreturn void Sys_Error(const char *, ...);
void Sys_Quit(void);
int Sys_mkdir(const char *, qboolean);
int Sys_rmdir(const char *);
int Sys_unlink(const char *);
int Sys_rename(const char *, const char *);
long Sys_filesize(const char *);
int Sys_FileType(const char *);
int Sys_CopyFile(const char *, const char *);
const char *Sys_FindFirstFile(fsfind_t *, const char *, const char *);
void Sys_FindClose(fsfind_t *);
int Sys_ListDirectories(const char *, char (*)[64], int);
void Host_Init(void);
#ifdef HWSV
#define Host_Frame SV_Frame
#endif
void SV_Init(void) { Host_Init(); }
void Host_Shutdown(void) { puts("shutdown"); }
void Host_Frame(float dt)
{
	uint32_t bits;
	memcpy(&bits, &dt, sizeof(bits));
	printf("frame %08" PRIx32 "\n", bits);
	if (CASE("ticrate-change")) sys_ticrate.value = frame_count ? 0.0065f : 0.0015f;
	if (++frame_count == 3) finish(0);
}
void Sys_MainLoop(void) { puts("mainloop"); if (!CASE("loop-return")) finish(0); }
void Sys_CheckSDL(void) { puts("check SDL"); }
void Sys_SDLInit(void) { puts("init SDL"); if (CASE("sdl-error")) Sys_Error("SDL failed"); }
void Sys_SDLShutdown(void) { puts("shutdown SDL"); }
void COM_ValidateByteorder(void) { puts("byteorder"); }
void LOG_Init(quakeparms_t *p) { assert(p == host_parms); puts("log init"); }
void LOG_Print(const char *s) { printf("log:%s", s); }
const char *FS_GetGamedir(void) { return "game"; }
const char *FS_GetUserdir(void) { return "user"; }
double Sys_DoubleTime(void);
char *Sys_DateTimeString(char *);
#ifdef CLIENT
double Sys_DoubleTime(void) { printf("poll %u\n", ticks); return ticks++ * 15.0; }
#endif
int WinMain(HINSTANCE, HINSTANCE, LPSTR, int);
int engine_main(int, char **);

#define MessageBox MessageBoxA
#define FUNC_NORETURN _Noreturn
#define main engine_main
#define exit finish
#include "system_under_test.c"
#undef exit
#undef main

static void files(void)
{
	char huge[300], dirs[4][64];
	fsfind_t a, b;
	const char *name;
	memset(huge, 'x', sizeof(huge) - 1); huge[sizeof(huge)-1] = 0;
	if (CASE("mkdir-error")) Sys_mkdir("bad", true);
	if (CASE("convert-error")) Sys_mkdir(huge, true);
	const char *list[] = {"yes", "exists", "!", "dir", "high", "low", "max", "caf\xc3\xa9", "caf\xe9", huge};
	for (size_t i = 0; i < sizeof(list)/sizeof(*list); i++) {
		const char *s = list[i];
		printf("mkdir=%d\n", Sys_mkdir(s, false));
		printf("rm=%d\n", Sys_rmdir(s));
		printf("unlink=%d\n", Sys_unlink(s));
		printf("rename=%d\n", Sys_rename(s, "other"));
		printf("copy=%d\n", Sys_CopyFile(s, "dest"));
		printf("type=%d\n", Sys_FileType(s));
		printf("size=%ld\n", Sys_filesize(s));
	}
	printf("long target=%d\n", Sys_rename("from", huge));
	printf("long target=%d\n", Sys_CopyFile("from", huge));
	name = Sys_FindFirstFile(&a, "query1", "*.sav"); assert(name == a.name);
	printf("first=%s\n", name);
	name = Sys_FindFirstFile(&b, "query2", "*.sav"); assert(name == b.name);
	printf("second=%s\n", name);
	name = Sys_FindNextFile(&a); assert(name == a.name);
	printf("a=%s b=%s\n", name, b.name);
	assert(!Sys_FindNextFile(&a));
	Sys_FindClose(&a); Sys_FindClose(&a);
	assert(!a.priv && !Sys_FindNextFile(&a));
	Sys_FindClose(&b);
	assert(!Sys_FindFirstFile(&b, "!", "*") && !b.priv && !b.name[0]);
	assert(!Sys_FindFirstFile(&a, huge, "*") && !a.priv && !a.name[0]);
	for (int cap = 1; cap <= 4; cap++) {
		for (int i = 0; i < 4; i++) strcpy(dirs[i], "untouched");
		int n = Sys_ListDirectories("query", dirs, cap);
		printf("directories %d %s|%s|%s|%s\n", n, dirs[0], dirs[1], dirs[2], dirs[3]);
	}
	assert(!Sys_ListDirectories("!", dirs, 4));
#ifdef HWSV
	assert(!Sys_ListDirectories("query", dirs, 0));
	assert(!Sys_FindFirstFile(&a, "query", huge) && !a.priv);
#endif
}

static void input(void)
{
	key('x', 2, 0); key('x', KEY_EVENT, 1); key('\r', KEY_EVENT, 0);
	key('\b', 1, 0); key('a', 1, 0); key(1, 1, 0); key((char)0xe0, 1, 0);
	assert(!Sys_ConsoleInput());
	key('b', 1, 0); key('\b', 1, 0); key('c', 1, 0); key('\r', 1, 0);
	for (int i = 0; i < 255; i++) key('z', 1, 0);
	key('\r', 1, 0);
	for (int i = 0; i < 256; i++) key('y', 1, 0);
	key('q', 1, 0); key('\r', 1, 0);
	const char *line;
	while ((line = Sys_ConsoleInput())) printf("input[%zu]=%s|\n", strlen(line), line);
	dump_output();
}

void Host_Init(void)
{
	assert(host_parms->basedir == host_parms->userdir && host_parms->membase);
	assert(com_argv[com_argc] == NULL);
	printf("host %s heap=%d argc=%d\n", host_parms->basedir, host_parms->memsize, com_argc);
	for (int i = 0; i < com_argc; ++i) printf("argv[%d]=%s\n", i, com_argv[i]);
#ifdef HWSV
	printf("devlog=%d\n", devlog);
#else
	printf("dedicated=%d\n", isDedicated);
#endif
	Sys_PrintTerm("visible");
	sys_nostdout.integer = 1;
	Sys_PrintTerm("silent");
	dump_output();
	if (CASE("quit")) Sys_Quit();
	if (CASE("fatal") || CASE("gui") || CASE("timeout")) {
		if (CASE("fatal")) key('\r', 1, 0);
		Sys_Error("broken %s: %d%%", "thing", 17);
	}
	if (CASE("files") || CASE("mkdir-error") || CASE("convert-error")) files();
	if (CASE("input") || CASE("events-error") || CASE("read-error") || CASE("read-short")) input();
#ifndef CLIENT
	char date[21] = {0}; date[20] = '!';
	assert(Sys_DateTimeString(date) == date && date[20] == '!');
	printf("date %s %s\n", date, Sys_DateTimeString(NULL));
	if (CASE("wrap")) {
		for (int i = 0; i < 6; i++) {
			double time = Sys_DoubleTime();
			uint64_t bits;
			memcpy(&bits, &time, sizeof(bits));
			printf("clock %016" PRIx64 "\n", bits);
		}
	}
#endif
}

static _Noreturn void run(const char *name)
{
	scenario = name;
	if (CASE("wrap")) ticks = UINT32_MAX - 2;
	if (!CASE("timeout")) sv_logfile = stdout;
#ifdef CLIENT
	char line[] = "  -dedicated \t\xf1 arg  \"two words\" -heapsize 32";
	int status = WinMain(NULL, CASE("previous") ? (void *)1 : NULL, line, 0);
#else
	char *crt[] = {"crt.exe", "-devlog", "-heapsize", "32", NULL};
	int status = engine_main(4, crt);
#endif
	finish(status);
}
