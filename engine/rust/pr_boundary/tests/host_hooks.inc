/* SPDX-License-Identifier: GPL-2.0-or-later
 * Observe cleanup requests made by the real Host_Error/SV_Error bodies.
 * These sinks do not model reentry from shutdown, recursive fatal errors,
 * or the platform Sys_Error teardown. None is safe to infer from this test. */
#ifndef SERVERONLY
static jmp_buf host_abort;
client_static_t cls;
void SCR_EndLoadingPlaque(void)
{
	if (test == IMAGE_ERROR) {
		CHECK(!in_csqc && !csqc_active && pr_crc == 101);
		CHECK(pr_globals == server_image.words && sv_globals.self == &self);
		CHECK(!pr_depth && !localstack_used && !pr_xfunction);
		CHECK(!pr_xstatement && !pr_argc && !pr_trace);
	}
	event('P', 0);
}
void FS_LookupBatchReset(void) { event('F', 0); }
void CL_Disconnect(void) { event('C', 0); }
#define DISPOSITION "HPFSCJ"
#elif defined(H2W)
char *va(const char *format, ...)
{
	static char text[1024];
	va_list ap;
	va_start(ap, format);
	vsnprintf(text, sizeof(text), format, ap);
	va_end(ap);
	return text;
}
static char crash_text[1024];
static byte packet[2048];
sizebuf_t net_message;
netadr_t master_adr[MAX_MASTERS];
FILE *sv_logfile, *sv_fraglogfile;
func_t SpectatorDisconnect;

/* Use the real Rust final message and shutdown. Only intercept at I/O. */
qboolean Netchan_Transmit(netchan_t *channel, int length, byte *data)
{
	CHECK(length == (int)strlen(crash_text) + 4);
	CHECK(data[0] == svc_print && data[1] == PRINT_HIGH && data[length - 1] == svc_disconnect);
	CHECK(!memcmp(data + 2, crash_text, length - 3));
	CHECK(channel == &svs.clients[0].netchan || channel == &svs.clients[2].netchan);
	event(channel == &svs.clients[0].netchan ? 'M' : 'V', 0);
	return true;
}
const char *NET_AdrToString(const netadr_t *to) { CHECK(to == master_adr); return "master"; }
void NET_SendPacket(int length, void *data, const netadr_t *to)
{
	CHECK(to == master_adr && length == 3 && !memcmp(data, (byte[]){ S2M_SHUTDOWN, '\n', 0 }, 3));
	event('N', 0);
}
void NET_Shutdown(void) { event('S', 0); }
#define DISPOSITION "HMVNSX"
#else
#define DISPOSITION "HSX"
#endif
#ifndef H2W
void Host_ShutdownServer(qboolean crash) { CHECK(!crash); event('S', 0); }
#endif
#include "host.inc"

static void check_host(void)
{
	const char *expected = test == CALLBACK || test >= EFFECT_BAD ? "WB" DISPOSITION :
	                       test == IMAGE_ERROR ? "WI" DISPOSITION : "W" DISPOSITION;
	CHECK(!strcmp(events, expected));
	puts(diagnostic);
}

void Sys_Error(const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	record(format, ap);
	va_end(ap);
	event('X', 0);
	check_host();
	exit(77);
}

static void at_host(void)
{
	/* This is the ONLY route to the extracted nonreturning host body.
	 * Refuse even to enter it if a regression strands a Rust caller. */
	CHECK(!live && !WorldLink_WalkPending() && (!protocol || handed_off));
	event('H', 0);
	CHECK(pr_functions[1].profile == (test == IMAGE_ERROR ? 0 : 1));
	if (test == IMAGE_ERROR) {
#ifndef SERVERONLY
		/* Keep #1680's dirty image and two saved words as a pre-cleanup
		 * witness. Only the C host may cancel them, after Rust returns. */
		CHECK(in_csqc && pr_crc == 202 && pr_globals == client_image.words);
		CHECK(!sv_globals.self && server_image.words[slot] == 11);
		CHECK(sv_saved.xstatement == 1 && sv_saved.xfunction == &server_image.functions[1]);
		CHECK(pr_globals[slot] == 33 && strstr(diagnostic, "client.hc"));
#endif
	} else {
		CHECK(pr_crc == 101 && self == TRIGGER * pr_edict_size && other == MOVER * pr_edict_size);
		CHECK(pr_globals[slot] == (test == ENTRY ? 11 : 22));
	}
	if (test == ENTRY) {
		CHECK(pr_depth == 1 && localstack_used == 1 && pr_xstatement == 1 && pr_argc == 2);
		CHECK(pr_xfunction == &pr_functions[1] && strstr(diagnostic, "oracle is builtin #1"));
	} else {
		CHECK(localstack_used == 2 && pr_xstatement == 10 && !pr_argc);
		CHECK(pr_xfunction == &pr_functions[2] && pr_functions[2].profile == 1);
		if (test >= EFFECT_BAD) {
			check_helper_error();
		} else if (test == CALLBACK) {
			CHECK(pr_depth == 2 && !strcmp(diagnostic, "callback 22"));
		} else {
			CHECK(test == INNER || test == IMAGE_ERROR);
			CHECK(!pr_depth && strstr(diagnostic, "NULL function\nProgram error"));
		}
	}
	const char *last = strrchr(diagnostic, '\n');
	const char *reason = last ? last + 1 : diagnostic;
#ifdef H2W
	net_message.data = packet;
	net_message.maxsize = sizeof(packet);
	svs.clients[0].state = svs.clients[2].state = cs_spawned;
	svs.clients[1].state = cs_connected;
	svs.clients[2].spectator = true;
	master_adr[0].port = 1;
	CHECK(snprintf(crash_text, sizeof(crash_text), "server crashed: %s\n", reason) < (int)sizeof(crash_text));
#endif
	Host_Error("%s", reason);
}
