/* SPDX-License-Identifier: GPL-2.0-or-later
 * Redirect scenarios from the HexenWorld sv_send.c harness.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * One sender per executable. The same calls exercise the real variadic C
 * adapter separately against the archive, never against a second sender.
 */
#include "quakedef.h"
#include <assert.h>
#include <setjmp.h>
#include <sys/wait.h>
#include <unistd.h>

extern redirect_t sv_redirected;
server_static_t svs;
server_t sv;
client_t *host_client;
netadr_t net_from;
sizebuf_t net_message;
FILE *sv_logfile;
cvar_t developer;
int devlog;

static byte reliable[16384];
static char full[8000];
static int frames, packets, checkpoints, reenter, switch_client, cancel;
static const char *packet_text;
static jmp_buf escape;

/* Hex, with *N; following a byte for a run of N copies. */
static void bytes (const void *data, size_t size)
{
	const byte *p = data;
	for (size_t i = 0; i < size; )
	{
		size_t j = i + 1;
		while (j < size && p[i] == p[j]) ++j;
		printf("%02x", p[i]);
		if (j - i >= 4) printf("*%zu;", j - i);
		else for (size_t k = i + 1; k < j; ++k) printf("%02x", p[i]);
		i = j;
	}
}

static sizebuf_t *buffer (int i)
{
	return i == MAX_CLIENTS ? &sv.reliable_datagram : &svs.clients[i].netchan.message;
}

static int target (sizebuf_t *b)
{
	for (int i = 0; i <= MAX_CLIENTS; ++i)
		if (b == buffer(i)) return i;
	abort();
}

/* Omit only zero-state, entirely poisoned storage, never a stale tail. */
static void checkpoint (redirect_t expected)
{
	assert(sv_redirected == expected);
	printf("state %d %td", sv_redirected, host_client - svs.clients);
	for (int i = 0; i <= MAX_CLIENTS; ++i)
	{
		sizebuf_t *b = buffer(i);
		size_t len = i ? MAX_MSGLEN : sizeof(reliable);
		assert(b->data == (i == 0 ? reliable : i == MAX_CLIENTS ? sv.reliable_datagram_buf : svs.clients[i].netchan.message_buf));
		size_t j = 0;
		while (j < len && b->data[j] == 0xa5) ++j;
		if (j == len && !b->cursize && !b->overflowed) continue;
		printf(" %d %d %d ", i, b->cursize, b->overflowed);
		bytes(b->data, len);
	}
	putchar('\n');
	checkpoints++;
}

/* Linker observation points: keep the actual formatter and wire primitives.
 * In particular, never synthesize a Format for a suppressed %n call. */
extern int __real_q_vsnprintf (char *, size_t, const char *, va_list);
int __wrap_q_vsnprintf (char *msg, size_t len, const char *fmt, va_list args)
{
	int n = __real_q_vsnprintf(msg, len, fmt, args);
	printf("format %zu ", len);
	bytes(msg, (size_t)n >= len ? len : (size_t)n + 1);
	putchar('\n');
	return n;
}

extern void __real_MSG_WriteByte (sizebuf_t *, int);
void __wrap_MSG_WriteByte (sizebuf_t *b, int value)
{
	printf("byte %d %d\n", target(b), value);
	__real_MSG_WriteByte(b, value);
}

extern void __real_MSG_WriteString (sizebuf_t *, const char *);
void __wrap_MSG_WriteString (sizebuf_t *b, const char *text)
{
	printf("text %d ", target(b));
	bytes(text, strlen(text) + 1);
	putchar('\n');
	__real_MSG_WriteString(b, text);
}

extern int __real_fflush (FILE *);
int __wrap_fflush (FILE *file)
{
	int status = __real_fflush(file);
	if (file && file == sv_logfile)
	{
		byte log[256];
		long n = ftell(file);
		assert(n > 0 && (size_t)n <= sizeof(log) && pread(fileno(file), log, n, 0) == n);
		printf("log ");
		bytes(log, n);
		putchar('\n');
	}
	return status;
}

/* Read through the NUL, not MSG_ReadString's shorter scratch buffer. */
static void frame (byte *data, int len, int opcode, int level, const char *text)
{
	sizebuf_t msg = { .data = data, .cursize = len, .maxsize = len };
	byte received[sizeof(reliable)];
	assert(len > 0 && (size_t)len <= sizeof(received));
	printf("frame ");
	bytes(data, len);
	MSG_BeginReadingFrom(&msg);
	for (int i = 0; i < len; i++)
	{
		int value = MSG_ReadByte();
		assert(value == data[i]);
		received[i] = value;
	}
	assert(!msg_badread && msg_readcount == len);
	printf(" %d %d ", msg_readcount, msg_badread);
	bytes(received, len);
	putchar('\n');
	int pos = 0;
	if (opcode == A2C_PRINT)
		for (int i = 0; i < 4; ++i) assert(received[pos++] == 255);
	assert(received[pos++] == opcode);
	if (opcode == svc_print) assert(received[pos++] == level);
	assert(len == pos + strlen(text) + 1 && !memcmp(received + pos, text, strlen(text) + 1));
	frames++;
}

void NET_SendPacket (int length, void *data, const netadr_t *to)
{
	assert(sv_redirected == RD_PACKET && to == &net_from && to->port == 27001);
	assert(packet_text && length > 0 && length <= 8005);
	printf("send %d %d ", sv_redirected, to->port);
	bytes(data, length);
	putchar('\n');
	if (cancel) longjmp(escape, 1);
	if (reenter)
	{
		reenter = 0;
		CON_Printf(_PRINT_NORMAL, "during send");
	}
	frame(data, length, A2C_PRINT, 0, packet_text);
	packet_text = NULL;
	packets++;
}

void Sys_PrintTerm (const char *msg)
{
	printf("term %d ", sv_redirected);
	bytes(msg, strlen(msg) + 1);
	putchar('\n');
	if (switch_client)
	{
		switch_client = 0;
		host_client = &svs.clients[1];
	}
}

static void reset (void)
{
	puts("reset");
	for (int i = 0; i < MAX_CLIENTS; i++)
	{
		client_t *cl = &svs.clients[i];
		cl->state = cs_free;
		cl->messagelevel = 0;
		*buffer(i) = (sizebuf_t) { .data = cl->netchan.message_buf, .maxsize = MAX_MSGLEN };
		memset(cl->netchan.message_buf, 0xa5, MAX_MSGLEN);
	}
	host_client = &svs.clients[0];
	memset(reliable, 0xa5, sizeof(reliable));
	*buffer(0) = (sizebuf_t) { .data = reliable, .maxsize = sizeof(reliable), .name = "redirect" };
	sv.reliable_datagram = (sizebuf_t) { .data = sv.reliable_datagram_buf, .maxsize = MAX_MSGLEN };
	memset(sv.reliable_datagram_buf, 0xa5, MAX_MSGLEN);
	sv.state = ss_dead;
	net_from.port = 27001;
	devlog = developer.integer = 0;
}

static void configure (int max, int used, int allow)
{
	printf("buffer %d %d %d\n", max, used, allow);
	buffer(0)->maxsize = max;
	buffer(0)->cursize = used;
	buffer(0)->allowoverflow = allow;
}

static void begin (redirect_t mode)
{
	printf("begin %d\n", mode);
	SV_BeginRedirect(mode);
	checkpoint(mode);
}

#define console(flags, ...) do { \
	printf("console %d %d %d\n", flags, developer.integer, devlog); \
	CON_Printf(flags, __VA_ARGS__); \
} while (0)

static void end (void)
{
	puts("end");
	SV_EndRedirect();
	checkpoint(RD_NONE);
}

static void finish (redirect_t mode, const char *text)
{
	sizebuf_t *b = buffer(0);
	int start = b->cursize;
	if (mode == RD_PACKET) packet_text = text;
	end();
	assert(!packet_text);
	if (mode == RD_CLIENT)
		frame(b->data + start, b->cursize - start, svc_print, PRINT_HIGH, text);
}

static void boundaries (redirect_t mode)
{
	int sent = packets;
	char truncated[MAX_PRINTMSG];
	reset();
	sizebuf_t *b = buffer(0);
	host_client->messagelevel = 99; /* RD_CLIENT bypasses messagelevel. */
	begin(mode);
	finish(mode, "");
	end();
	assert(packets == sent + (mode == RD_PACKET));
	net_from.port = 7;
	begin(mode);
	console(0, "%d:%c", 17, 0x80); checkpoint(mode);
	console(_PRINT_SAFE, "%%\n%cignored", 0); checkpoint(mode);
	net_from.port = 27001;
	if (mode == RD_PACKET) { puts("reenter"); reenter = 1; }
	finish(mode, "17:\200%\n");
	begin(mode);
	console(0, "%s", full); checkpoint(mode);
	memset(truncated, 'x', sizeof(truncated)-1);
	truncated[sizeof(truncated)-1] = 0;
	finish(mode, truncated);

	configure(sizeof(reliable), 3, 0);
	sent = packets;
	begin(mode);
	console(0, "%.4095s", full); checkpoint(mode);
	console(0, "%.3904s", full); checkpoint(mode);
	console(0, "%s", ""); checkpoint(mode);
	assert(packets == sent && b->cursize == 3);
	if (mode == RD_PACKET) packet_text = full;
	console(0, "!"); checkpoint(mode);
	assert(!packet_text);
	if (mode == RD_CLIENT)
		frame(b->data + 3, b->cursize - 3, svc_print, PRINT_HIGH, full);
	finish(mode, "!");

	/* Never split one print across packets to use the available space. */
	configure(sizeof(reliable), 0, 0);
	begin(mode);
	console(0, "%s", truncated); checkpoint(mode);
	if (mode == RD_PACKET) packet_text = truncated;
	console(0, "%s", truncated); checkpoint(mode);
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
	puts("logging");
	sv_logfile = tmpfile();
	assert(sv_logfile);
	console(0, "here"); checkpoint(RD_NONE);
	begin(RD_CLIENT);
	console(0, "abandoned"); checkpoint(RD_CLIENT);
	begin(RD_PACKET);
	console(_PRINT_DEVEL, "discard%n", &ignored); checkpoint(RD_PACKET);
	devlog = 1;
	console(_PRINT_DEVEL, "log"); checkpoint(RD_PACKET);
	console(_PRINT_TERMONLY, "term"); checkpoint(RD_PACKET);
	developer.integer = 1;
	console(_PRINT_DEVEL, "remote"); checkpoint(RD_PACKET);
	host_client->messagelevel = 3;
	printf("client 2 %d\n", host_client->messagelevel);
	SV_ClientPrintf(host_client, 2, "discard%n", &ignored); checkpoint(RD_PACKET);
	printf("client 3 %d\n", host_client->messagelevel);
	SV_ClientPrintf(host_client, 3, "%s", full); checkpoint(RD_PACKET);
	memset(text, 'x', sizeof(text)-1);
	text[sizeof(text)-1] = 0;
	frame(reliable, buffer(0)->cursize, svc_print, 3, text);
	svs.clients[1].state = cs_connected;
	svs.clients[1].messagelevel = 258;
	svs.clients[2].state = cs_zombie;
	svs.clients[2].messagelevel = 257;
	svs.clients[MAX_CLIENTS-1].state = cs_spawned;
	printf("broadcast 257");
	for (int i = 0; i < MAX_CLIENTS; i++)
		printf(" %d %d", svs.clients[i].state, svs.clients[i].messagelevel);
	putchar('\n');
	SV_BroadcastPrintf(257, "all %d", 7); checkpoint(RD_PACKET);
	for (int i = 1; i < MAX_CLIENTS; i++)
	{
		sizebuf_t *b = buffer(i);
		if (i == 2 || i == MAX_CLIENTS-1) frame(b->data, b->cursize, svc_print, 1, "all 7");
		else assert(!b->cursize);
	}
	printf("command %d\n", sv.state);
	SV_BroadcastCommand("ignore%n", &ignored); checkpoint(RD_PACKET);
	assert(ignored == -1);
	sv.state = ss_active;
	printf("command %d\n", sv.state);
	SV_BroadcastCommand("cmd %d\n", 3); checkpoint(RD_PACKET);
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
		sizebuf_t *b = buffer(0);
		configure(MAX_MSGLEN, MAX_MSGLEN - spare, 1);
		begin(RD_CLIENT);
		console(0, "abc"); checkpoint(RD_CLIENT);
		end();
		assert(!!b->overflowed == (spare < 6));
		if (spare == 0 || spare == 6)
			frame(b->data + b->cursize - 6, 6, svc_print, PRINT_HIGH, "abc");
		else if (spare == 1)
			assert(b->cursize == 5 && !memcmp(b->data, "\002abc", 5));
		else assert(b->cursize == 4 && !memcmp(b->data, "abc", 4));
	}
	reset();
	configure(4, 4, 1);
	puts("switch");
	switch_client = 1;
	begin(RD_CLIENT);
	console(0, "xyz"); checkpoint(RD_CLIENT);
	end();
	assert(reliable[0] == svc_print && host_client == &svs.clients[1]);
	assert(!memcmp(host_client->netchan.message.data, "\002xyz", 5));
}

void Sys_Error (const char *fmt, ...)
{
	char error[256];
	va_list args;
	va_start(args, fmt);
	int n = vsnprintf(error, sizeof(error), fmt, args);
	va_end(args);
	assert(n > 0 && (size_t)n < sizeof(error));
	printf("fatal ");
	bytes(error, n + 1);
	putchar('\n');
	assert(!buffer(0)->overflowed);
	assert(buffer(0)->cursize == (buffer(0)->allowoverflow ? 2 : MAX_MSGLEN));
	checkpoint(RD_CLIENT);
	assert(!fflush(stdout));
	_exit(73);
}

static void failures (void)
{
	for (int i = 0; i < 5; i++)
	{
		int status;
		assert(!fflush(stdout));
		pid_t pid = fork();
		assert(pid >= 0);
		if (!pid)
		{
			reset();
			if (i == 4)
			{
				begin(RD_PACKET);
				console(0, "pending");
				packet_text = "pending";
				puts("cancel");
				cancel = 1;
				if (!setjmp(escape)) { end(); _exit(1); }
				checkpoint(RD_PACKET);
				cancel = 0;
				end();
				assert(!packet_text && !fflush(stdout));
				_exit(0);
			}
			configure(MAX_MSGLEN, i == 3 ? 0 : MAX_MSGLEN - i, i == 3);
			begin(RD_CLIENT);
			if (i == 3)
			{
				console(0, "%.4095s", full);
				console(0, "%.3904s", full);
				console(0, "overflow");
			}
			else console(0, "err");
			end();
			_exit(1);
		}
		assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == (i == 4 ? 0 : 73));
	}
}

int main (void)
{
	memset(full, 'x', sizeof(full)-1);
	assert(sv_redirected == RD_NONE);
	boundaries(RD_PACKET);
	boundaries(RD_CLIENT);
	routing();
	recoverable();
	assert(frames == 21 && checkpoints == 78);
	failures();
	return 0;
}
