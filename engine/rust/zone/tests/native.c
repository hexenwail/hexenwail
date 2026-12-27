// SPDX-License-Identifier: GPL-2.0-or-later
// Stable Rust cannot implement these variadic callbacks.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

extern void zone_message(int flags, const char *text);

static void message(int flags, const char *fmt, va_list ap)
{
	char text[512];
	int n = vsnprintf(text, sizeof text, fmt, ap);
	if (n < 0 || n >= (int)sizeof text) abort();
	zone_message(flags, text);
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	message(flags, fmt, ap);
	va_end(ap);
}

_Noreturn void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	message(-1, fmt, ap);
	va_end(ap);
	abort();
}
