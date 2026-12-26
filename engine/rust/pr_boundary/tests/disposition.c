/* SPDX-License-Identifier: GPL-2.0-or-later
 * Call only after the outermost Rust driver has returned. Exercise the
 * actual terminal host body; observe shutdown requests, not OS teardown. */
#include <setjmp.h>
#include <sys/wait.h>
#include <unistd.h>
#include "quakedef.h"

static const char *remaining, *reason;
static void event(char c)
{
	if (*remaining != c) abort();
	remaining++;
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	char text[1024];
	va_list ap;
	(void)flags;
	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	if (!strstr(text, reason)) abort();
	event('P');
}

#ifndef SERVERONLY
static jmp_buf host_abort;
server_t sv;
client_static_t cls;
void CL_AbortCSProgs(void) { event('A'); }
void SCR_EndLoadingPlaque(void) { event('L'); }
void FS_LookupBatchReset(void) { event('F'); }
void CL_Disconnect(void) { event('D'); }
#endif
#ifdef H2W
char *va(const char *fmt, ...)
{
	static char text[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	return text;
}
void SV_FinalMessage(const char *text)
{
	if (strncmp(text, "server crashed: ", 16) || !strstr(text, reason)) abort();
	event('M');
}
void SV_Shutdown(void) { event('S'); }
#else
void Host_ShutdownServer(qboolean crash) { if (crash) abort(); event('S'); }
#endif
void Sys_Error(const char *fmt, ...)
{
	char text[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof(text), fmt, ap);
	va_end(ap);
	event('X');
	if (*remaining || !strstr(text, reason)) abort();
	_exit(77);
}
#include "host.inc"

void CheckHostDisposition(const char *failure)
{
	reason = failure;
#ifndef SERVERONLY
	/* Inactive initial load versus a live server, including a second
	 * entry after recovery to catch a stale recursive-error guard. */
	for (int active = 0; active <= 1; ++active) {
		remaining = active ? "ALFPSD" : "ALFPD";
		sv.active = active;
		cls.state = ca_connected;
		cls.demonum = 42;
		if (!setjmp(host_abort)) Host_Error("%s", reason);
		if (*remaining || cls.demonum != -1) abort();
	}
#else
	pid_t child = fork();
	int status;
	if (child == 0) {
#ifdef H2W
		remaining = "PMSX";
		SV_Error("%s", reason);
#else
		remaining = "PSX";
		Host_Error("%s", reason);
#endif
	}
	if (child < 0 || waitpid(child, &status, 0) != child ||
	    !WIFEXITED(status) || WEXITSTATUS(status) != 77) abort();
#endif
}
