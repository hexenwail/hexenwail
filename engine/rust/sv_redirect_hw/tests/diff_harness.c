/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * The C sender talks to MSG_ReadByte from the Rust archive and vice versa.
 * Read through the NUL explicitly: MSG_ReadString has a 2048-byte scratch
 * buffer, shorter than either the redirect buffer or the reliable channel.
 */
#include "quakedef.h"
#include <assert.h>
#include <setjmp.h>
#include <sys/wait.h>
#include <unistd.h>

extern redirect_t sv_redirected, c_sv_redirected;
extern void c_SV_BeginRedirect (redirect_t);
extern void c_SV_EndRedirect (void);
extern void c_CON_Printf (unsigned int, const char *, ...);
extern void c_SV_ClientPrintf (client_t *, int, const char *, ...);
extern void c_SV_BroadcastPrintf (int, const char *, ...);
extern void c_SV_BroadcastCommand (const char *, ...);
extern void c_MSG_BeginReadingFrom (sizebuf_t *);
extern int c_MSG_ReadByte (void);
extern int c_msg_readcount;
extern qboolean c_msg_badread;

server_static_t svs;
server_t sv;
client_t *host_client;
netadr_t net_from;
sizebuf_t net_message;
FILE *sv_logfile;
cvar_t developer;
int devlog;

typedef struct {
	redirect_t *mode;
	void (*begin)(redirect_t);
	void (*end)(void);
	void (*print)(unsigned int, const char *, ...);
	void (*client)(client_t *, int, const char *, ...);
	void (*broadcast)(int, const char *, ...);
	void (*command)(const char *, ...);
	void (*receive)(sizebuf_t *);
	int (*read_byte)(void);
	int *cursor;
	qboolean *bad;
} api_t;

static const api_t sides[] = {
	{ &c_sv_redirected, c_SV_BeginRedirect, c_SV_EndRedirect, c_CON_Printf,
	  c_SV_ClientPrintf, c_SV_BroadcastPrintf, c_SV_BroadcastCommand,
	  MSG_BeginReadingFrom, MSG_ReadByte, &msg_readcount, &msg_badread },
	{ &sv_redirected, SV_BeginRedirect, SV_EndRedirect, CON_Printf,
	  SV_ClientPrintf, SV_BroadcastPrintf, SV_BroadcastCommand,
	  c_MSG_BeginReadingFrom, c_MSG_ReadByte, &c_msg_readcount, &c_msg_badread }
};
static const api_t *api;
static byte reliable[16384];
static char full[8000];
static int frames, packets, checkpoints, reenter, switch_client, cancel;
static const char *packet_text;
static jmp_buf escape;
static FILE *trace;

/* Ordered callback trace and state at each public call, including writes
 * discarded by a recoverable overflow and buffers for skipped clients. */
static void record (const void *bytes, size_t size)
{
	byte buf[sizeof(reliable)];
	assert(size <= sizeof(buf));
	if (api == sides)
		assert(fwrite(bytes, 1, size, trace) == size);
	else
	{
		assert(fread(buf, 1, size, trace) == size);
		assert(!memcmp(bytes, buf, size));
	}
}

static void checkpoint (redirect_t expected)
{
	int i;
	assert(*api->mode == expected);
	record(api->mode, sizeof(*api->mode));
	for (i = 0; i <= MAX_CLIENTS; ++i)
	{
		sizebuf_t *b = i == MAX_CLIENTS ? &sv.reliable_datagram : &svs.clients[i].netchan.message;
		record(&b->cursize, sizeof(b->cursize));
		record(&b->overflowed, sizeof(b->overflowed));
		if (b->data == reliable)
			record(reliable, sizeof(reliable));
		else
			record(b->data, b->maxsize);
	}
	checkpoints++;
}

/* Independently constructed golden frames, checked by the opposite peer. */
static void frame (byte *bytes, int len, int opcode, int level, const char *text)
{
	sizebuf_t msg = { .data = bytes, .cursize = len, .maxsize = len };
	const unsigned char *p = (const unsigned char *) text;
	api->receive(&msg);
	if (opcode == A2C_PRINT)
		for (int i = 0; i < 4; i++) assert(api->read_byte() == 255);
	assert(api->read_byte() == opcode);
	if (opcode == svc_print) assert(api->read_byte() == level);
	do { assert(api->read_byte() == *p); } while (*p++);
	assert(!*api->bad && *api->cursor == len);
	frames++;
}

void NET_SendPacket (int length, void *data, const netadr_t *to)
{
	assert(*api->mode == RD_PACKET && to == &net_from && to->port == 27001);
	assert(packet_text);
	if (cancel) longjmp(escape, 1);
	if (reenter)
	{
		reenter = 0;
		api->print(_PRINT_NORMAL, "during send");
	}
	frame(data, length, A2C_PRINT, 0, packet_text);
	packet_text = NULL;
	packets++;
}

void Sys_PrintTerm (const char *msg)
{
	record(api->mode, sizeof(*api->mode));
	record(msg, strlen(msg) + 1);
	if (switch_client)
	{
		switch_client = 0;
		host_client = &svs.clients[1];
	}
}

static void reset (void)
{
	for (int i = 0; i < MAX_CLIENTS; i++)
	{
		client_t *cl = &svs.clients[i];
		cl->state = cs_free;
		cl->messagelevel = 0;
		cl->netchan.message = (sizebuf_t) { .data = cl->netchan.message_buf, .maxsize = MAX_MSGLEN };
		memset(cl->netchan.message_buf, 0xa5, MAX_MSGLEN);
	}
	host_client = &svs.clients[0];
	memset(reliable, 0xa5, sizeof(reliable));
	host_client->netchan.message = (sizebuf_t) { .data = reliable, .maxsize = sizeof(reliable), .name = "redirect" };
	sv.reliable_datagram = (sizebuf_t) { .data = sv.reliable_datagram_buf, .maxsize = MAX_MSGLEN };
	memset(sv.reliable_datagram_buf, 0xa5, MAX_MSGLEN);
	sv.state = ss_dead;
	net_from.port = 27001;
	devlog = developer.integer = 0;
}

static void finish (redirect_t mode, const char *text)
{
	sizebuf_t *b = &host_client->netchan.message;
	int start = b->cursize;
	if (mode == RD_PACKET) packet_text = text;
	api->end();
	assert(!packet_text);
	if (mode == RD_CLIENT)
		frame(b->data + start, b->cursize - start, svc_print, PRINT_HIGH, text);
	checkpoint(RD_NONE);
}

static void boundaries (redirect_t mode)
{
	int sent = packets;
	char truncated[MAX_PRINTMSG];
	sizebuf_t *b;
	reset();
	b = &host_client->netchan.message;
	host_client->messagelevel = 99; /* RD_CLIENT bypasses messagelevel. */
	api->begin(mode); checkpoint(mode);
	finish(mode, "");
	api->end(); checkpoint(RD_NONE);
	assert(packets == sent + (mode == RD_PACKET));
	net_from.port = 7;
	api->begin(mode); checkpoint(mode);
	api->print(0, "%d:%c", 17, 0x80); checkpoint(mode);
	api->print(_PRINT_SAFE, "%%\n%cignored", 0); checkpoint(mode);
	net_from.port = 27001;
	reenter = mode == RD_PACKET;
	finish(mode, "17:\200%\n");
	api->begin(mode); checkpoint(mode);
	api->print(0, "%s", full); checkpoint(mode);
	memset(truncated, 'x', sizeof(truncated)-1);
	truncated[sizeof(truncated)-1] = 0;
	finish(mode, truncated);

	b->cursize = 3;
	sent = packets;
	api->begin(mode); checkpoint(mode);
	api->print(0, "%.4095s", full); checkpoint(mode);
	api->print(0, "%.3904s", full); checkpoint(mode);
	api->print(0, "%s", ""); checkpoint(mode);
	assert(packets == sent && b->cursize == 3);
	if (mode == RD_PACKET) packet_text = full;
	api->print(0, "!"); checkpoint(mode);
	assert(!packet_text);
	if (mode == RD_CLIENT)
		frame(b->data + 3, b->cursize - 3, svc_print, PRINT_HIGH, full);
	finish(mode, "!");

	/* Both halves would fit on their own. Never split a print across
	 * packets to fill the free space at the end of the first one. */
	b->cursize = 0;
	api->begin(mode); checkpoint(mode);
	api->print(0, "%s", truncated); checkpoint(mode);
	if (mode == RD_PACKET) packet_text = truncated;
	api->print(0, "%s", truncated); checkpoint(mode);
	assert(!packet_text);
	if (mode == RD_CLIENT)
		frame(b->data, b->cursize, svc_print, PRINT_HIGH, truncated);
	finish(mode, truncated);
}

static void routing (void)
{
	char text[1024];
	int ignored = -1;
	reset();
	sv_logfile = tmpfile();
	assert(sv_logfile);
	api->print(0, "here"); checkpoint(RD_NONE);
	api->begin(RD_CLIENT); checkpoint(RD_CLIENT);
	api->print(0, "abandoned"); checkpoint(RD_CLIENT);
	api->begin(RD_PACKET); checkpoint(RD_PACKET);
	api->print(_PRINT_DEVEL, "discard%n", &ignored); checkpoint(RD_PACKET);
	devlog = 1;
	api->print(_PRINT_DEVEL, "log"); checkpoint(RD_PACKET);
	api->print(_PRINT_TERMONLY, "term"); checkpoint(RD_PACKET);
	developer.integer = 1;
	api->print(_PRINT_DEVEL, "remote"); checkpoint(RD_PACKET);
	host_client->messagelevel = 3;
	api->client(host_client, 2, "discard%n", &ignored); checkpoint(RD_PACKET);
	api->client(host_client, 3, "%s", full); checkpoint(RD_PACKET);
	memset(text, 'x', sizeof(text)-1);
	text[sizeof(text)-1] = 0;
	frame(reliable, host_client->netchan.message.cursize, svc_print, 3, text);
	svs.clients[1].state = cs_connected;
	svs.clients[1].messagelevel = 258;
	svs.clients[2].state = cs_zombie;
	svs.clients[2].messagelevel = 257;
	svs.clients[MAX_CLIENTS-1].state = cs_spawned;
	api->broadcast(257, "all %d", 7); checkpoint(RD_PACKET);
	for (int i = 1; i < MAX_CLIENTS; i++)
	{
		sizebuf_t *b = &svs.clients[i].netchan.message;
		if (i == 2 || i == MAX_CLIENTS-1) frame(b->data, b->cursize, svc_print, 1, "all 7");
		else assert(!b->cursize);
	}
	api->command("ignore%n", &ignored); checkpoint(RD_PACKET);
	assert(ignored == -1);
	sv.state = ss_active;
	api->command("cmd %d\n", 3); checkpoint(RD_PACKET);
	frame(sv.reliable_datagram.data, sv.reliable_datagram.cursize, svc_stufftext, 0, "cmd 3\n");
	finish(RD_PACKET, "remote");
	rewind(sv_logfile);
	assert(fread(text, 1, sizeof(text), sv_logfile) == strlen("herelogtermall 7"));
	assert(!memcmp(text, "herelogtermall 7", strlen("herelogtermall 7")));
	fclose(sv_logfile);
	sv_logfile = NULL;
}

static void recoverable (void)
{
	for (int spare = 0; spare <= 6; spare++)
	{
		reset();
		sizebuf_t *b = &host_client->netchan.message;
		b->maxsize = MAX_MSGLEN;
		b->allowoverflow = true;
		b->cursize = MAX_MSGLEN - spare;
		api->begin(RD_CLIENT); checkpoint(RD_CLIENT);
		api->print(0, "abc"); checkpoint(RD_CLIENT);
		api->end(); checkpoint(RD_NONE);
		assert(!!b->overflowed == (spare < 6));
		if (spare == 0 || spare == 6)
			frame(b->data + b->cursize - 6, 6, svc_print, PRINT_HIGH, "abc");
		else if (spare == 1)
			assert(b->cursize == 5 && !memcmp(b->data, "\002abc", 5));
		else assert(b->cursize == 4 && !memcmp(b->data, "abc", 4));
	}
	/* SZ_GetSpace logs before clearing. The next operation must see the
	 * client selected during that callback, not a cached destination. */
	reset();
	host_client->netchan.message.maxsize = 4;
	host_client->netchan.message.cursize = 4;
	host_client->netchan.message.allowoverflow = true;
	switch_client = 1;
	api->begin(RD_CLIENT); checkpoint(RD_CLIENT);
	api->print(0, "xyz"); checkpoint(RD_CLIENT);
	api->end(); checkpoint(RD_NONE);
	assert(reliable[0] == svc_print && host_client == &svs.clients[1]);
	assert(!memcmp(host_client->netchan.message.data, "\002xyz", 5));
}

/* Abort before resuming: there must be neither an early clear nor a second
 * send after a cancelled packet, nor a write past a fatal reservation. */
typedef struct {
	char error[256];
	int used, overflowed, mode;
	byte prefix[8];
} failure_t;
static int error_fd = -1;

void Sys_Error (const char *fmt, ...)
{
	failure_t result = {0};
	va_list args;
	va_start(args, fmt);
	vsnprintf(result.error, sizeof(result.error), fmt, args);
	va_end(args);
	result.used = host_client->netchan.message.cursize;
	result.overflowed = host_client->netchan.message.overflowed;
	result.mode = *api->mode;
	memcpy(result.prefix, reliable + (result.used == MAX_MSGLEN ? MAX_MSGLEN - sizeof(result.prefix) : 0),
	       sizeof(result.prefix));
	assert(write(error_fd, &result, sizeof(result)) == sizeof(result));
	_exit(73);
}

static void failures (void)
{
	int status;
	pid_t pid;
	for (int i = 0; i < 4; i++)
	{
		int fd[2];
		failure_t observed;
		assert(!pipe(fd));
		pid = fork();
		assert(pid >= 0);
		if (!pid)
		{
			reset();
			close(fd[0]);
			error_fd = fd[1];
			sizebuf_t *b = &host_client->netchan.message;
			b->maxsize = MAX_MSGLEN;
			b->allowoverflow = i == 3;
			b->cursize = i == 3 ? 0 : MAX_MSGLEN - i;
			api->begin(RD_CLIENT);
			if (i == 3)
			{
				api->print(0, "%.4095s", full);
				api->print(0, "%.3904s", full);
				api->print(0, "overflow");
			}
			else api->print(0, "err");
			api->end();
			_exit(1);
		}
		close(fd[1]);
		assert(read(fd[0], &observed, sizeof(observed)) == sizeof(observed));
		close(fd[0]);
		assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 73);
		assert(observed.mode == RD_CLIENT && !observed.overflowed);
		assert(observed.used == (i == 3 ? 2 : MAX_MSGLEN));
		record(&observed, sizeof(observed));
	}
	pid = fork();
	assert(pid >= 0);
	if (!pid)
	{
		reset();
		api->begin(RD_PACKET);
		api->print(0, "pending");
		packet_text = "pending";
		cancel = 1;
		if (!setjmp(escape)) { api->end(); _exit(1); }
		assert(*api->mode == RD_PACKET);
		cancel = 0;
		api->end();
		assert(*api->mode == RD_NONE && !packet_text);
		_exit(0);
	}
	assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
}

int main (void)
{
	memset(full, 'x', sizeof(full)-1);
	trace = tmpfile();
	assert(trace);
	for (int i = 0; i < 2; i++)
	{
		api = &sides[i];
		frames = packets = checkpoints = 0;
		assert(*api->mode == RD_NONE);
		boundaries(RD_PACKET);
		boundaries(RD_CLIENT);
		routing();
		recoverable();
		failures();
		printf("%s: %d golden frames, %d state checkpoints, 5 failure children\n",
		       i ? "Rust -> C" : "C -> Rust", frames, checkpoints);
		if (!i) rewind(trace);
	}
	assert(fgetc(trace) == EOF && feof(trace));
	fclose(trace);
	return 0;
}
