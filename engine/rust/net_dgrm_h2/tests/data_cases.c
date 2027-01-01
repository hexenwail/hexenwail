/* SPDX-License-Identifier: GPL-2.0-or-later
 * Single-driver data scenarios. Record all observable state after each
 * operation, including untouched buffer tails and the exact ACK destination. */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"
#include "quakedef.h"
#include "net_defs.h"
#include "net_dgrm.h"
#include "net_dgrm_h2_target.h"
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef ORIGINAL
#define STAT(field) field
#define SCRATCH (&packetBuffer)
#else
#define STAT(field) h2_dgram.field
#define SCRATCH (&h2_dgram)
#endif

server_static_t svs;
int sv_protocol;
#ifndef SERVERONLY
#ifdef ORIGINAL
client_static_t cls;
#endif
int cl_protocol;
#endif
double net_time;
sizebuf_t net_message;
net_landriver_t net_landrivers[2];

#ifndef ORIGINAL
extern size_t H2QSocket_sizeof(void), H2QSockAddr_sizeof(void);
extern size_t H2QSocket_driverdata_offset(void), H2QSocket_receiveMessage_offset(void);
extern size_t SizeBufC_sizeof(void), SizeBufC_offsetof_data(void), SizeBufC_offsetof_cursize(void);
#endif

static int step;
#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "datagram step %d, line %d: %s\n", step, __LINE__, #expr); exit(1); \
} } while (0)

static const net_driver_t driver = {
	.QSendMessage = Datagram_SendMessage, .SendUnreliableMessage = Datagram_SendUnreliableMessage,
	.CanSendMessage = Datagram_CanSendMessage, .CanSendUnreliableMessage = Datagram_CanSendUnreliableMessage,
	.QGetMessage = Datagram_GetMessage
};

enum operation { SEND, UNREL, CAN, CAN_UNREL, GET };
typedef struct {
	int len;
	struct qsockaddr addr;
	byte bytes[NET_DATAGRAMSIZE];
} frame_t;

typedef struct {
	qsocket_t sock;
	int client;
} pair_t;

/* A read queue may survive a call (stale or delivered packet). Writes and
 * the callback trace are per-call. Scratch and net_message span both peers. */
typedef struct {
	frame_t input[12], output[12];
	int head, tail, writes, loglen;
	char log[1024];
	sizebuf_t msg;
	byte data[NET_MAXMESSAGE];
} lane_t;
static lane_t lane, *const io = &lane;
static pair_t sender, receiver;
static qsocket_t *active;
static int write_result;
static byte payload[NET_MAXMESSAGE + 1];
static const char *fatal_expected;

void Sys_Error(const char *fmt, ...)
{
	char message[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(message, sizeof(message), fmt, ap);
	va_end(ap);
	if (fatal_expected && !strcmp(message, fatal_expected))
		_exit(77);
	fprintf(stderr, "unexpected Sys_Error: %s\n", message);
	_exit(1);
}

static void event(char c)
{
	CHECK(io->loglen < sizeof(io->log) - 1);
	io->log[io->loglen++] = c;
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	event('0' + flags);
	va_start(ap, fmt);
	int n = vsnprintf(io->log + io->loglen, sizeof(io->log) - io->loglen, fmt, ap);
	va_end(ap);
	CHECK(n >= 0 && n < sizeof(io->log) - io->loglen);
	io->loglen += n;
}

static void check_driver(sys_socket_t id, byte *buf)
{
	CHECK(id == active->socket);
	CHECK(buf == (byte *)SCRATCH);
}

static int read_packet(sys_socket_t id, byte *buf, int len, struct qsockaddr *from)
{
	check_driver(id, buf);
	event('R');
	CHECK(len == NET_DATAGRAMSIZE);
	if (io->head == io->tail)
		return 0;
	frame_t *f = &io->input[io->head++];
	if (f->len > 0) {
		CHECK(f->len <= len);
		memcpy(buf, f->bytes, f->len);
		*from = f->addr;
	}
	return f->len;
}

static int compare_addr(struct qsockaddr *from, struct qsockaddr *to)
{
	event('C');
	CHECK(to == &active->addr);
	/* Ignore one padding byte, so ACKs sent to &sock->addr rather than
	 * the address supplied by Read are distinguishable. */
	return memcmp(from, to, sizeof(*to) - 1);
}

static int write_packet(sys_socket_t id, byte *buf, int len, struct qsockaddr *to)
{
	check_driver(id, buf);
	event('W');
	CHECK(io->writes < 12 && len >= NET_HEADERSIZE && len <= NET_DATAGRAMSIZE);
	frame_t *f = &io->output[io->writes++];
	f->addr = *to;
	f->len = len;
	memcpy(f->bytes, buf, len);
	return write_result == 1 ? len : write_result;
}

static void reset(int js, int server_protocol, int client_protocol, int client)
{
	memset(SCRATCH, 0, sizeof(*SCRATCH));
#ifdef ORIGINAL
	packetsSent = packetsReSent = packetsReceived = receivedDuplicateCount = shortPacketCount = droppedDatagrams = 0;
#endif
	memset(&sender, 0, sizeof(sender));
	memset(&receiver, 0, sizeof(receiver));
	memset(io, 0, sizeof(*io));
	svs.js_protocol19 = js;
	sv_protocol = server_protocol;
#ifndef SERVERONLY
	cl_protocol = client_protocol;
	sender.client = client;
	receiver.client = !client;
#endif
	io->msg.data = io->data;
	io->msg.maxsize = NET_MAXMESSAGE;
	io->msg.overflowed = true;
	io->msg.cursize = 3;
	memset(io->data, 0x75, NET_MAXMESSAGE);
	sender.sock.socket = 137;
	receiver.sock.socket = 593;
	sender.sock.landriver = receiver.sock.landriver = 1;
	sender.sock.canSend = receiver.sock.canSend = true;
	sender.sock.addr.qsa_data[0] = 31;
	receiver.sock.addr.qsa_data[0] = 72;
	net_time = 10.0;
	write_result = 1;
}

static int run(pair_t *pair, enum operation op, int length)
{
	const net_driver_t *d = &driver;
	io->writes = io->loglen = 0;
	net_message = io->msg;
	active = &pair->sock;
#ifndef SERVERONLY
	cls.netcon = pair->client ? active : (pair == &sender ? &receiver.sock : &sender.sock);
#endif
	sizebuf_t data = { .data = payload, .maxsize = sizeof(payload), .cursize = length };
	int result;
	switch (op) {
	case SEND: result = d->QSendMessage(active, &data); break;
	case UNREL: result = d->SendUnreliableMessage(active, &data); break;
	case CAN: result = d->CanSendMessage(active); break;
	case CAN_UNREL: result = d->CanSendUnreliableMessage(active); break;
	case GET: result = d->QGetMessage(active); break;
	default: abort();
	}
	io->msg = net_message;
	return result;
}

static uint64_t digest(uint64_t h, const void *data, size_t size)
{
	const byte *p = data;
	while (size--) h = (h ^ *p++) * UINT64_C(1099511628211);
	return h;
}

static void call(pair_t *pair, enum operation op, int length, int expected)
{
	++step;
	int result = run(pair, op, length);
	CHECK(result == expected && io->msg.data == io->data);
	/* Canonical fields, not a hash of native pointers or structure padding.
	 * All socket members outside the protocol's mutable region stay fixed. */
	qsocket_t *s = active;
	CHECK(!s->next && !s->driverdata && !s->driver && s->landriver == 1);
	CHECK(!s->connecttime && !s->lastMessageTime && !s->disconnected);
	CHECK(s->socket == (pair == &sender ? 137 : 593));
	uint64_t h = digest(UINT64_C(14695981039346656037), s->sendMessage, NET_MAXMESSAGE);
	h = digest(h, s->receiveMessage, NET_MAXMESSAGE);
	h = digest(h, &s->addr, sizeof(s->addr));
	h = digest(h, s->address, sizeof(s->address));
	h = digest(h, io->data, NET_MAXMESSAGE);
	h = digest(h, SCRATCH, NET_DATAGRAMSIZE);
	h = digest(h, io->log, io->loglen);
	for (int i = 0; i < io->writes; ++i) {
		frame_t *f = &io->output[i];
		h = digest(h, &f->addr, sizeof(f->addr));
		h = digest(h, f->bytes, f->len);
	}
	static const char *const names[] = {"send", "unrel", "can", "can_unrel", "get"};
	printf("%s %c %d %d %d %d %d %d %d %d %d %.17g %u %u %u %d %u %u %d "
	       "%d %d %d %d %d %d %016llx\n",
	       names[op], pair == &sender ? 's' : 'r', length, result, io->head, io->writes,
	       io->loglen, io->msg.cursize, io->msg.overflowed, s->canSend, s->sendNext,
	       s->lastSendTime, s->ackSequence, s->sendSequence, s->unreliableSendSequence,
	       s->sendMessageLength, s->receiveSequence, s->unreliableReceiveSequence,
	       s->receiveMessageLength, STAT(packetsSent), STAT(packetsReSent),
	       STAT(packetsReceived), STAT(receivedDuplicateCount), STAT(shortPacketCount),
	       STAT(droppedDatagrams), (unsigned long long)h);
}

static frame_t *enqueue(lane_t *lane)
{
	if (lane->head == lane->tail)
		lane->head = lane->tail = 0;
	CHECK(lane->tail < 12);
	return &lane->input[lane->tail++];
}

static void put32(byte *b, unsigned x)
{
	b[0] = x >> 24; b[1] = x >> 16; b[2] = x >> 8; b[3] = x;
}

static void inject(unsigned flags, unsigned seq, int len)
{
	frame_t *f = enqueue(io);
	f->addr = sender.sock.addr;
	f->addr.qsa_data[13] = 0x86;
	f->len = NET_HEADERSIZE + len;
	put32(f->bytes, flags | f->len);
	put32(f->bytes + 4, seq);
	memcpy(f->bytes + NET_HEADERSIZE, payload, len);
}

static void read_result(int result)
{
	inject(0, 0, 0);
	io->input[io->tail - 1].len = result;
}

/* Feed actual DATA and ACK bytes back at the opposite endpoint. */
static void relay(pair_t *to, int index)
{
	CHECK(index < io->writes);
	frame_t *src = &io->output[index], *dst = enqueue(io);
	dst->addr = to->sock.addr;
	dst->addr.qsa_data[13] = 0x86;
	dst->len = src->len;
	memcpy(dst->bytes, src->bytes, src->len);
}

static void golden(int index, unsigned flags, unsigned seq, const byte *data, int len)
{
	byte expected[8];
	put32(expected, flags | (8 + len));
	put32(expected + 4, seq);
	CHECK(index < io->writes);
	frame_t *f = &io->output[index];
	CHECK(f->len == 8 + len && !memcmp(expected, f->bytes, 8));
	CHECK(!len || !memcmp(f->bytes + 8, data, len));
	CHECK(f->addr.qsa_data[13] == (flags == NETFLAG_ACK ? 0x86 : 0));
}

static void exchange(int js, int server, int client, int local, int width, int size)
{
	reset(js, server, client, local);
	call(&sender, CAN, 0, 1);
	call(&sender, SEND, size, 1);
	for (int offset = 0, seq = 0; offset < size; offset += width, ++seq) {
		int last = size - offset <= width;
		CHECK(io->writes == 1);
		golden(0, NETFLAG_DATA | (last ? NETFLAG_EOM : 0), seq, payload + offset, last ? size - offset : width);
		CHECK(!sender.sock.canSend && sender.sock.sendSequence == seq + 1);
		relay(&receiver, 0);
		call(&receiver, GET, 0, last);
		CHECK(io->writes == 1);
		golden(0, NETFLAG_ACK, seq, NULL, 0);
		if (last)
			CHECK(io->msg.cursize == size && !io->msg.overflowed && !memcmp(io->data, payload, size));
		else
			CHECK(receiver.sock.receiveMessageLength == offset + width);
		relay(&sender, 0);
		call(&sender, GET, 0, 0);
		CHECK(sender.sock.ackSequence == seq + 1);
		CHECK(sender.sock.sendMessageLength == (last ? 0 : size - offset - width));
	}
	CHECK(!io->writes && !receiver.sock.receiveMessageLength);
	call(&sender, CAN, 0, 1);
}

static void boundaries(void)
{
	for (int delta = -1; delta <= 1; ++delta) {
		exchange(0, 19, 19, 0, 4096, 4096 + delta);
		exchange(1, 19, 20, 0, 1024, 1024 + delta);
		exchange(1, 20, 19, 0, 4096, 4096 + delta);
#ifndef SERVERONLY
		exchange(1, 19, 20, 1, 4096, 4096 + delta);
		exchange(1, 20, 19, 1, 1024, 1024 + delta);
#endif
	}
	exchange(1, 19, 20, 0, 1024, NET_MAXMESSAGE);
	exchange(1, 20, 19, 0, 4096, NET_MAXMESSAGE);
}

static void retransmits(void)
{
	reset(1, 19, 20, 0);
	call(&sender, SEND, 2049, 1);
	call(&sender, CAN, 0, 0);
	call(&sender, CAN_UNREL, 0, 1);
	net_time = 11.0;
	call(&sender, GET, 0, 0);
	CHECK(!io->writes);
	net_time = nextafter(net_time, 12.0);
	write_result = -1;
	call(&sender, GET, 0, 0);
	golden(0, NETFLAG_DATA, 0, payload, 1024);
	CHECK(!STAT(packetsReSent) && active->lastSendTime == 10.0);
	write_result = 1;
	call(&sender, GET, 0, 0);
	golden(0, NETFLAG_DATA, 0, payload, 1024);
	CHECK(STAT(packetsReSent) == 1 && active->lastSendTime == net_time);
	inject(NETFLAG_ACK, 2, 0); /* future */
	inject(NETFLAG_ACK, 0, 0);
	inject(NETFLAG_ACK, 0, 0); /* duplicate before the next send */
	read_result(-1); /* error returns before pending continuation */
	call(&sender, GET, 0, -1);
	CHECK(!io->writes && active->sendNext && active->sendMessageLength == 1025);
	call(&sender, CAN, 0, 0);
	golden(0, NETFLAG_DATA, 1, payload + 1024, 1024);
	inject(NETFLAG_ACK, 0, 0); /* stale */
	inject(NETFLAG_ACK, 1, 0);
	write_result = -1;
	call(&sender, GET, 0, 0);
	golden(0, NETFLAG_DATA | NETFLAG_EOM, 2, payload + 2048, 1);
	CHECK(!active->sendNext && !active->canSend && STAT(packetsSent) == 2);
	write_result = 1;
	net_time += 2;
	call(&sender, GET, 0, 0);
	golden(0, NETFLAG_DATA | NETFLAG_EOM, 2, payload + 2048, 1);
	inject(NETFLAG_ACK, 2, 0);
	inject(NETFLAG_ACK, 2, 0);
	call(&sender, GET, 0, 0);
	CHECK(active->canSend && STAT(packetsReSent) == 2);
}

static void delivery(void)
{
	reset(0, 20, 19, 0);
	inject(NETFLAG_DATA, 0, 5);
	io->input[0].addr.qsa_data[0]++; /* forged */
	for (int i = 1; i < 8; ++i) read_result(i);
	inject(NETFLAG_CTL | NETFLAG_DATA, 0, 0);
	inject(NETFLAG_NAK, 0, 0);
	call(&sender, GET, 0, 0);
	CHECK(!io->writes && STAT(shortPacketCount) == 7 && STAT(packetsReceived) == 1);
	inject(NETFLAG_DATA | NETFLAG_EOM, 1, 3);
	inject(NETFLAG_DATA, 0, 11);
	inject(NETFLAG_DATA, 0, 11);
	call(&sender, GET, 0, 0);
	CHECK(STAT(receivedDuplicateCount) == 2 && io->writes == 3 && active->receiveMessageLength == 11);
	golden(0, NETFLAG_ACK, 1, NULL, 0);
	golden(1, NETFLAG_ACK, 0, NULL, 0);
	golden(2, NETFLAG_ACK, 0, NULL, 0);
	inject(NETFLAG_DATA | NETFLAG_EOM, 1, 7);
	write_result = -1; /* an ACK write failure must not lose the message */
	call(&sender, GET, 0, 1);
	CHECK(io->msg.cursize == 18 && !memcmp(io->data, payload, 11) && !memcmp(io->data + 11, payload, 7));
	CHECK(!STAT(packetsSent) && !active->receiveMessageLength);
	call(&sender, SEND, 4, -1);
	CHECK(active->sendSequence == 1 && !active->canSend && !active->lastSendTime);
	call(&sender, UNREL, 8, -1);
	CHECK(active->unreliableSendSequence == 1 && !STAT(packetsSent));
	reset(1, 19, 20, 0);
	write_result = 0; /* a would-block write is not -1 */
	call(&sender, UNREL, MAX_DATAGRAM, 1);
	golden(0, NETFLAG_UNRELIABLE, 0, payload, MAX_DATAGRAM);
	relay(&receiver, 0);
	call(&receiver, GET, 0, 2);
	CHECK(io->msg.cursize == MAX_DATAGRAM && !memcmp(io->data, payload, MAX_DATAGRAM));
	inject(NETFLAG_UNRELIABLE, 3, 12);
	inject(NETFLAG_UNRELIABLE, 2, 9);
	inject(NETFLAG_UNRELIABLE, 4, 5);
	call(&sender, GET, 0, 2);
	CHECK(STAT(droppedDatagrams) == 3 && io->msg.cursize == 12);
	call(&sender, GET, 0, 0);
	CHECK(io->msg.cursize == 12 && io->head < io->tail);
	call(&sender, GET, 0, 2);
	CHECK(active->unreliableReceiveSequence == 5 && io->msg.cursize == 5);

	reset(0, 20, 20, 0);
	sender.sock.ackSequence = sender.sock.sendSequence = UINT_MAX;
	sender.sock.unreliableSendSequence = sender.sock.unreliableReceiveSequence = UINT_MAX;
	sender.sock.receiveSequence = UINT_MAX;
	call(&sender, SEND, 1, 1);
	golden(0, NETFLAG_DATA | NETFLAG_EOM, UINT_MAX, payload, 1);
	inject(NETFLAG_ACK, UINT_MAX, 0);
	inject(NETFLAG_DATA | NETFLAG_EOM, UINT_MAX, 1);
	call(&sender, GET, 0, 1);
	CHECK(!active->ackSequence && !active->receiveSequence && active->canSend);
	call(&sender, UNREL, 7, 1);
	golden(0, NETFLAG_UNRELIABLE, UINT_MAX, payload, 7);
	inject(NETFLAG_UNRELIABLE, UINT_MAX, 7);
	call(&sender, GET, 0, 2);
	CHECK(!active->unreliableSendSequence && !active->unreliableReceiveSequence);

	/* A padded datagram delivers only the declared bytes and still echoes
	 * the original network-order sequence in the ACK. */
	reset(0, 20, 20, 0);
	sender.sock.receiveSequence = 0x01234567;
	inject(NETFLAG_DATA | NETFLAG_EOM, 0x01234567, 4);
	io->input[0].bytes[io->input[0].len++] = 0xff;
	CHECK(run(&sender, GET, 0) == 1);
	CHECK(io->msg.cursize == 4 && !memcmp(io->data, payload, 4));
	CHECK(active->receiveSequence == 0x01234568 && !STAT(shortPacketCount));
	golden(0, NETFLAG_ACK, 0x01234567, NULL, 0);
}

#ifndef ORIGINAL
/* Only Rust sees lengths that would read or write outside the C buffers. */
static void malformed(void)
{
	reset(0, 20, 19, 0);
	unsigned lengths[] = {0, 7, 9, NET_DATAGRAMSIZE + 1, 65535};
	for (int i = 0; i < 5; ++i) {
		inject(i % 2 ? NETFLAG_DATA : NETFLAG_UNRELIABLE, 0, 0);
		put32(io->input[i].bytes, (i % 2 ? NETFLAG_DATA : NETFLAG_UNRELIABLE) | lengths[i]);
	}
	CHECK(run(&sender, GET, 0) == 0);
	CHECK(h2_dgram.shortPacketCount == 5 && !io->writes && io->msg.cursize == 3);
	CHECK(!active->receiveSequence && !active->unreliableReceiveSequence);
	for (int eom = 0; eom < 2; ++eom) {
		reset(0, 20, 19, 0);
		for (int i = 0; i < 8; ++i)
			inject(NETFLAG_DATA, i, MAX_DATAGRAM);
		inject(NETFLAG_DATA | (eom ? NETFLAG_EOM : 0), 8, 1);
		CHECK(run(&sender, GET, 0) == -1);
		CHECK(active->receiveMessageLength == NET_MAXMESSAGE && active->receiveSequence == 8);
		CHECK(io->writes == 8 && io->msg.cursize == 3);
	}
#ifndef DEBUG_BUILD
	reset(0, 20, 19, 0);
	CHECK(run(&sender, SEND, NET_MAXMESSAGE + 1) == -1 && !io->writes);
	CHECK(run(&sender, UNREL, MAX_DATAGRAM + 1) == -1 && !io->writes);
#endif
}

/* Return the actual header and payload digest for every legal non-empty
 * datagram length. Exercise an unaligned input and guard both ends. */
static void lengths(void)
{
	reset(0, 20, 19, 0);
	active = &sender.sock;
	active->unreliableSendSequence = UINT_MAX - 7;
	sizebuf_t data = {.data = payload + 1, .maxsize = MAX_DATAGRAM};
	for (int n = 1; n <= MAX_DATAGRAM; ++n) {
		io->writes = io->loglen = 0;
		data.cursize = n;
		CHECK(driver.SendUnreliableMessage(active, &data) == 1 && io->writes == 1);
		frame_t *f = &io->output[0];
		CHECK(f->len == NET_HEADERSIZE + n);
		for (int i = 0; i < NET_HEADERSIZE; ++i) printf("%02x", f->bytes[i]);
		printf(" %016llx\n", (unsigned long long)digest(UINT64_C(14695981039346656037),
		       f->bytes + NET_HEADERSIZE, n));
	}
}
#endif

static void fatal(enum operation op, int length, const char *expected)
{
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (pid == 0) {
		reset(0, 20, 19, 0);
		fatal_expected = expected;
		sender.sock.canSend = false;
		if (op == GET) {
			sender.sock.canSend = true;
			io->msg.maxsize = 1;
			inject(NETFLAG_DATA | NETFLAG_EOM, 0, 2);
		}
		run(&sender, op, length);
		_exit(2);
	}
	int status;
	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 77);
	printf("fatal %d %d %s\n", op, length, expected);
}

#ifndef DEBUG_BUILD
/* A one-packet wire feeds fragments, ACKs and unreliable messages back to
 * the sender. Measure identical work without recording snapshots. */
static frame_t wire;
static int bench_read(sys_socket_t id, byte *buf, int len, struct qsockaddr *from)
{
	int n = wire.len;
	if (n) {
		memcpy(buf, wire.bytes, n);
		*from = wire.addr;
		wire.len = 0;
	}
	return n;
}
static int bench_write(sys_socket_t id, byte *buf, int len, struct qsockaddr *to)
{
	wire.len = len;
	wire.addr = *to;
	memcpy(wire.bytes, buf, len);
	return len;
}
static int bench_compare(struct qsockaddr *a, struct qsockaddr *b)
{
	return memcmp(a, b, sizeof(*a));
}
static clock_t measure(void)
{
	reset(1, 19, 20, 0);
	net_message = io->msg;
	const net_driver_t *d = &driver;
	qsocket_t *s = &sender.sock;
#ifndef SERVERONLY
	cls.netcon = &receiver.sock;
#endif
	sizebuf_t data = { .data = payload, .maxsize = sizeof(payload), .cursize = 1440 };
	clock_t start = clock();
	for (int i = 0; i < 30000; ++i) {
		CHECK(d->CanSendMessage(s) && d->QSendMessage(s, &data) == 1);
		CHECK(d->QGetMessage(s) == 0 && d->QGetMessage(s) == 1 && d->QGetMessage(s) == 0);
		CHECK(d->CanSendUnreliableMessage(s) && d->SendUnreliableMessage(s, &data) == 1);
		CHECK(d->QGetMessage(s) == 2);
	}
	clock_t ticks = clock() - start;
	CHECK(s->ackSequence == 60000 && s->canSend && !wire.len);
	CHECK(net_message.cursize == data.cursize && !memcmp(net_message.data, payload, data.cursize));
	return ticks;
}
static void budget(void)
{
	net_landrivers[1] = (net_landriver_t){ .Read = bench_read, .Write = bench_write, .AddrCompare = bench_compare };
	clock_t ticks = measure();
	CHECK(ticks > 0);
	printf("%ld\n", (long)ticks);
}
#endif

int main(int count, char **options)
{
	alarm(30);
	CHECK(count == 2);
#ifndef ORIGINAL
	CHECK(H2QSockAddr_sizeof() == sizeof(struct qsockaddr) && H2QSocket_sizeof() == sizeof(qsocket_t));
	CHECK(H2QSocket_driverdata_offset() == offsetof(qsocket_t, driverdata));
	CHECK(H2QSocket_receiveMessage_offset() == offsetof(qsocket_t, receiveMessage));
	CHECK(SizeBufC_sizeof() == sizeof(sizebuf_t) && SizeBufC_offsetof_data() == offsetof(sizebuf_t, data));
	CHECK(SizeBufC_offsetof_cursize() == offsetof(sizebuf_t, cursize));
#endif
	net_landrivers[1] = (net_landriver_t){ .Read = read_packet, .Write = write_packet, .AddrCompare = compare_addr };
	for (int i = 0; i < sizeof(payload); ++i) payload[i] = (byte)(i * 37 + i / 239);
#ifndef DEBUG_BUILD
	if (!strcmp(options[1], "budget")) {
		budget();
		return 0;
	}
#endif
#ifndef ORIGINAL
	if (!strcmp(options[1], "lengths")) {
		lengths();
		goto check_input;
	}
#endif
	CHECK(!strcmp(options[1], "trace"));
	boundaries();
	retransmits();
	delivery();
#ifndef ORIGINAL
	malformed();
#endif
#ifndef DEBUG_BUILD
	reset(0, 20, 19, 0);
	call(&sender, SEND, 0, 1);
	call(&sender, UNREL, 0, 1);
#endif
	fatal(GET, 0, "SZ_GetSpace: overflow without allowoverflow set\nunnamed buffer: currently 0 of 1, requested 2");
#ifdef DEBUG_BUILD
	fatal(SEND, 0, "Datagram_SendMessage: zero length message");
	fatal(SEND, NET_MAXMESSAGE + 1, "Datagram_SendMessage: message too big: 32769");
	fatal(SEND, 1, "Datagram_SendMessage: called with canSend == false");
	fatal(UNREL, 0, "Datagram_SendUnreliableMessage: zero length message");
	fatal(UNREL, MAX_DATAGRAM + 1, "Datagram_SendUnreliableMessage: message too big: 4097");
#endif
#ifndef ORIGINAL
check_input:
#endif
	for (int i = 0; i < sizeof(payload); ++i) CHECK(payload[i] == (byte)(i * 37 + i / 239));
	return 0;
}
