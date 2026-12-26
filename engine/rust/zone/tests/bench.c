// SPDX-License-Identifier: GPL-2.0-or-later
// One driver, two executables. Only elapsed time crosses this boundary.
#include "quakedef.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static _Alignas(16) byte arena[4 * 1024 * 1024];
static char *args[] = {"hexenwail", "-zone", "64", NULL};
static quakeparms_t parms = {.argc = 3, .argv = args};
quakeparms_t *host_parms = &parms;
qboolean isDedicated;

int COM_CheckParm(const char *s) { return !strcmp(s, args[1]); }
void Cmd_AddCommand(const char *name, void (*fn)(void)) { (void)name; (void)fn; }
void CON_Printf(unsigned flags, const char *fmt, ...) { (void)flags; (void)fmt; }
FUNC_NORETURN void Sys_Error(const char *fmt, ...) { (void)fmt; abort(); }

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(void)
{
	double start = now();
	memset(arena, 0xa5, sizeof arena);
	Memory_Init(arena, sizeof arena);
	Hunk_LowMark();
	for (int i = 0; i < 2000000; i++) {
		char *p = Z_Malloc(64, Z_MAINZONE);
		*p = (char)i;
		Z_Free(p);
		int mark = Hunk_LowMark();
		Hunk_AllocName(64, "bench");
		Hunk_FreeToLowMark(mark);
		Hunk_TempAlloc(128);
	}
	printf("%.9f\n", now() - start);
	return 0;
}
