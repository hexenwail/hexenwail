/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native varargs and startup state for the loopback fixture. */
#include "quakedef.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static quakeparms_t parms;
quakeparms_t *host_parms = &parms;
int COM_CheckParm(const char *parm) { (void)parm; return 0; }
void *Hunk_AllocName(int n, const char *name) { (void)n; (void)name; abort(); }
void Sys_Error(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);
    abort();
}
extern void Observe(unsigned int flags, const char *line);
void CON_Printf(unsigned int flags, const char *format, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(buf, sizeof buf, format, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof buf) abort();
    Observe(flags, buf);
}

/* Pin only hostname lookup, not socket binding or port assignment. */
int gethostname(char *name, size_t n)
{
    static const char loopback[] = "127.0.0.1";
    if (n < sizeof loopback) abort();
    memcpy(name, loopback, sizeof loopback);
    return 0;
}
