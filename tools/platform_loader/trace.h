/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fold the entire ordered callback stream per case, not just its final answer.
 * The generator and the engine archive print lines; Cargo receives them directly. */
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef LOADER_REPLAY
void loader_record (const char *line);
#else
#define loader_record puts
#endif

#define FNV_OFFSET UINT64_C(14695981039346656037)
static uint64_t digest = FNV_OFFSET;

static void Trace (const char *fmt, ...)
{
	char text[4096];
	va_list args;
	va_start (args, fmt);
	int n = vsnprintf (text, sizeof(text), fmt, args);
	va_end (args);
	if (n < 0 || (size_t)n >= sizeof(text)) abort ();
	for (int i = 0; i < n; ++i)
		digest = (digest ^ (unsigned char)text[i]) * UINT64_C(1099511628211);
}

static void Record (const char *fmt, ...)
{
	char line[1024];
	va_list args;
	va_start (args, fmt);
	int n = vsnprintf (line, sizeof(line), fmt, args);
	va_end (args);
	if (n < 0 || (size_t)n + 18 > sizeof(line)) abort ();
	snprintf (line + n, sizeof(line) - n, " %016llx", (unsigned long long)digest);
	loader_record (line);
	digest = FNV_OFFSET;
}
