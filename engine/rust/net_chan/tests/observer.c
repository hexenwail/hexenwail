/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native callback surface and message state for the channel replay. */
#include "quakedef.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
sizebuf_t net_message;
netadr_t net_from;
double realtime;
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

extern void ObservePacket(int length, void *data, const netadr_t *to);
void HWNET_SendPacket(int length, void *data, const netadr_t *to)
{
    ObservePacket(length, data, to);
}
void NET_SendPacket(int length, void *data, const netadr_t *to)
{
    ObservePacket(length, data, to);
}

int HWNET_CompareAdr (const netadr_t *a, const netadr_t *b)
{
	int same = a->ip[0] == b->ip[0] && a->ip[1] == b->ip[1]
		&& a->ip[2] == b->ip[2] && a->ip[3] == b->ip[3]
		&& a->port == b->port;

	return same;
}

qboolean NET_CompareAdr (const netadr_t *a, const netadr_t *b)
{
	return HWNET_CompareAdr (a, b);
}

const char *HWNET_AdrToString (const netadr_t *a)
{
	static char s[64];

	snprintf(s, sizeof s, "%i.%i.%i.%i:%i",
		a->ip[0], a->ip[1], a->ip[2], a->ip[3], a->port);
	return s;
}

const char *NET_AdrToString (const netadr_t *a)
{
	return HWNET_AdrToString (a);
}

// The transport's storage accessors, which the Rust module reads net_message
// and net_from through rather than naming either target's spelling.
sizebuf_t *NetUDP_TargetMessageBuf (void)
{
	return &net_message;
}

netadr_t *NetUDP_TargetFrom (void)
{
	return &net_from;
}
