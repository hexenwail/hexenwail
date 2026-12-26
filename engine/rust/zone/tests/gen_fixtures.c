// SPDX-License-Identifier: GPL-2.0-or-later
// Include the original to identify its static pointers and observe the high
// mark without calling Hunk_HighMark (which releases any live temp block).
#include "zone.c"
#include <inttypes.h>
#include <setjmp.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BYTES (4 * 1024 * 1024)
static _Alignas(16) byte arena[BYTES];
#ifndef SERVERONLY
static cache_user_t users[6];
#endif
static quakeparms_t parms;
quakeparms_t *host_parms = &parms;
qboolean isDedicated;
static char message[512];
static jmp_buf fatal;
static int armed;

int COM_CheckParm(const char *s)
{
	for (int i = 1; i < com_argc; i++)
		if (!strcmp(com_argv[i], s)) return i;
	return 0;
}

void Cmd_AddCommand(const char *name, void (*fn)(void))
{
	(void)fn;
	if (*message) abort();
	snprintf(message, sizeof message, "cmd:%s", name);
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	if (*message) abort();
	int n = snprintf(message, sizeof message, "print:%u:", flags);
	va_start(ap, fmt);
	vsnprintf(message + n, sizeof message - n, fmt, ap);
	va_end(ap);
}

FUNC_NORETURN void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	if (*message || !armed) abort();
	va_start(ap, fmt);
	vsnprintf(message, sizeof message, fmt, ap);
	va_end(ap);
	longjmp(fatal, 1);
}

static int offset(void *ptr)
{
	if (!ptr) return -1;
	if ((uintptr_t)ptr - (uintptr_t)arena >= BYTES) abort();
	return (int)((byte *)ptr - arena);
}

// The native fixtures are LP64. Only actual pointers change: ordinary words
// (including names, tags, stale headers and user payloads) stay observable.
static uint64_t word(size_t pos)
{
	uint64_t v;
	memcpy(&v, arena + pos, sizeof v);
	if (v - (uintptr_t)arena < BYTES) return 0xb0000000 + (v - (uintptr_t)arena);
	if (v == (uintptr_t)mainzone) return 0xc0000001;
#ifndef SERVERONLY
	if (v == (uintptr_t)sec_zone) return 0xc0000002;
	if (v == (uintptr_t)&cache_head) return 0xc0000003;
	if (v - (uintptr_t)users < sizeof users) return 0xd0000000 + (v - (uintptr_t)users);
#endif
	return v;
}

static uint64_t digest(size_t off, size_t len)
{
	uint64_t h = UINT64_C(14695981039346656037);
	for (size_t i = off; i < off + len; i += 8)
		h = (h ^ word(i)) * UINT64_C(1099511628211);
	return h;
}

// Losslessly encode the first/last 256 bytes as runs of identical words.
static void edge(size_t off)
{
	for (size_t i = off; i < off + 256;) {
		uint64_t v = word(i);
		size_t j = i + 8;
		while (j < off + 256 && word(j) == v) j += 8;
		printf(" %" PRIx64, v);
		if (j > i + 8) printf("x%zu", (j - i) / 8);
		i = j;
	}
}

static void state(const char *op, int result)
{
	printf("%s | %d %d %d", op, result, Hunk_LowMark(), hunk_high_used);
#ifndef SERVERONLY
	for (int i = 0; i < 6; i++) printf(" %d", offset(users[i].data));
#endif
	printf(" %016" PRIx64 " %016" PRIx64 " %016" PRIx64,
		digest(0, BYTES), digest(0, 4096), digest(BYTES - 4096, 4096));
	edge(0);
	edge(BYTES - 256);
	if (*message) {
		printf(" : ");
		for (char *p = message; *p; p++) {
			if (*p == '\n') printf("\\n"); else putchar(*p);
		}
		*message = 0;
	}
	putchar('\n');
}

#define CALL(op, expr) do { expr; state(op, -1); } while (0)
#define PTR(op, expr) state(op, offset(expr))
#define ERROR(op, expr) do { \
	armed = 1; \
	if (!setjmp(fatal)) { expr; abort(); } \
	armed = 0; \
	state("fatal " op, -1); \
} while (0)

static void init(const char *size, int dedicated)
{
	static char *args[] = {"hexenwail", "-zone", NULL, NULL};
	char op[64];
	parms.argc = !strcmp(size, "default") ? 1 : !strcmp(size, "missing") ? 2 : 3;
	args[2] = parms.argc == 3 ? (char *)size : NULL;
	parms.argv = args;
	isDedicated = dedicated;
	snprintf(op, sizeof op, "init %s %d", size, dedicated);
	CALL(op, Memory_Init(arena, BYTES));
}

static void scenario(int id)
{
	void *a, *b, *c;
	int mark;
	memset(arena, 0xa5, BYTES);
	switch (id) {
	case 0:
		puts("case init");
		init("default", 0);
		init("default", 0);
		init("64", 0);
		init("8", 0);
		init("64", 1);
		init("default", 1);
		init("64", 0);
		init("missing", 0);
		break;
	case 1:
		puts("case blocks");
		init("64", 0);
		PTR("alloc 0 16 1", a = Z_Malloc(16, Z_MAINZONE));
		PTR("alloc 1 64 1", b = Z_Malloc(64, Z_MAINZONE));
		PTR("alloc 2 8 1", c = Z_Malloc(8, Z_MAINZONE));
		CALL("free 1", Z_Free(b));
		CALL("free 0", Z_Free(a));
		CALL("free 2", Z_Free(c));
		PTR("alloc 0 64 1", Z_Malloc(64, Z_MAINZONE));
		PTR("alloc 1 8 1", Z_Malloc(8, Z_MAINZONE));
		PTR("alloc 2 32768 1", Z_Malloc(32768, Z_MAINZONE));
		ERROR("free 5", Z_Free(NULL));
		PTR("alloc 3 16 1", a = Z_Malloc(16, Z_MAINZONE));
		CALL("free 3", Z_Free(a));
		ERROR("free 3", Z_Free(a));
		ERROR("alloc 4 16 4", Z_Malloc(16, 4));
		ERROR("alloc 4 1048576 1", Z_Malloc(1048576, Z_MAINZONE));
#ifdef SERVERONLY
		ERROR("alloc 4 16 2", Z_Malloc(16, Z_SECZONE));
#else
		PTR("alloc 4 16 2", a = Z_Malloc(16, Z_SECZONE));
		CALL("free 4", Z_Free(a));
#endif
		break;
	case 2:
		puts("case strings");
		init("64", 0);
		PTR("zdup a zone string", Z_Strdup("a zone string"));
		PTR("zdup another string", Z_Strdup("another string"));
		break;
	case 3:
		puts("case low");
		init("8", 0);
		PTR("hunk 32", Hunk_Alloc(32));
		PTR("low 100 named", Hunk_AllocName(100, "named"));
		PTR("low 16 a-name-far-longer-than-twenty-four-characters",
			Hunk_AllocName(16, "a-name-far-longer-than-twenty-four-characters"));
		PTR("hdup hunk string", Hunk_Strdup("hunk string", "dup"));
		state("lowmark", mark = Hunk_LowMark());
		PTR("low 64 above", Hunk_AllocName(64, "above"));
		CALL("freelow saved", Hunk_FreeToLowMark(mark));
		CALL("check", Hunk_Check());
		ERROR("freelow 1048576", Hunk_FreeToLowMark(1048576));
		ERROR("freehigh -1", Hunk_FreeToHighMark(-1));
		ERROR("low 4194304 huge", Hunk_AllocName(BYTES, "huge"));
		ERROR("low -1 bad", Hunk_AllocName(-1, "bad"));
		break;
	case 4:
		puts("case high");
		init("8", 0);
		PTR("high 64 high", Hunk_HighAllocName(64, "high"));
		state("highmark", mark = Hunk_HighMark());
		PTR("high 128 high2", Hunk_HighAllocName(128, "high2"));
		CALL("freehigh saved", Hunk_FreeToHighMark(mark));
		PTR("temp 200", Hunk_TempAlloc(200));
		PTR("temp 64", Hunk_TempAlloc(64));
		state("highmark", Hunk_HighMark());
		PTR("high 4194304 toobig", Hunk_HighAllocName(BYTES, "toobig"));
		ERROR("high -1 bad", Hunk_HighAllocName(-1, "bad"));
		break;
#ifndef SERVERONLY
#define CACHE(i, n, s) PTR("cache " #i " " #n " " s, Cache_Alloc(&users[i], n, s))
#define HIT(i) PTR("hit " #i, Cache_Check(&users[i]))
	case 5:
		puts("case cache");
		init("128", 0);
		CACHE(0, 100, "first");
		CACHE(1, 200, "second");
		CACHE(2, 50, "third");
		HIT(0); HIT(1); HIT(2); HIT(0); HIT(5);
		CALL("drop 1", Cache_Free(&users[1]));
		HIT(1);
		CALL("flush", Cache_Flush());
		HIT(0);
		CACHE(0, 2000, "f0");
		CACHE(1, 2000, "f1");
		CACHE(2, 2000, "f2");
		HIT(0);
		CACHE(3, 2000, "f3");
		CALL("drop 3", Cache_Free(&users[3]));
		CALL("flush", Cache_Flush());
		CALL("report", Cache_Report());
		ERROR("drop 5", Cache_Free(&users[5]));
		CACHE(4, 64, "dup");
		ERROR("cache 4 64 dup", Cache_Alloc(&users[4], 64, "dup"));
		ERROR("cache 5 0 zero", Cache_Alloc(&users[5], 0, "zero"));
		ERROR("cache 5 -1 negative", Cache_Alloc(&users[5], -1, "negative"));
		break;
	case 6:
		puts("case pressure");
		init("64", 0);
		CACHE(0, 300, "victim");
		HIT(0);
		PTR("low 20000 pressure", Hunk_AllocName(20000, "pressure"));
		HIT(0);
		PTR("low 20000 pressure2", Hunk_AllocName(20000, "pressure2"));
		HIT(0);
		PTR("high 20000 highpressure", Hunk_HighAllocName(20000, "highpressure"));
		HIT(0);
		CALL("flush", Cache_Flush());
		CALL("report", Cache_Report());
		break;
#endif
	default: abort();
	}
}

int main(int argc, char **argv)
{
	_Static_assert(sizeof(void *) == 8, "LP64 fixture");
	if (argc == 2) {
		scenario(atoi(argv[1]));
		return 0;
	}
	printf("target %d %d %d %d %zu %zu %zu", ZONE_DEFSIZE, SECZONE_SIZE,
#ifdef SERVERONLY
		0, 1,
#else
		1, 0,
#endif
		sizeof(quakeparms_t), offsetof(quakeparms_t, argc), offsetof(quakeparms_t, argv));
#ifndef SERVERONLY
	printf(" %zu %zu", sizeof(cache_user_t), offsetof(cache_user_t, data));
#endif
	putchar('\n');
	return 0;
}
