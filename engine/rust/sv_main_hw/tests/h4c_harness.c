/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * h4c_harness.c -- engine/rust/src/sv_main_hw.rs against the C original of
 * HexenWorld's packet reader and server frame (sv_main.c's SV_ReadPackets
 * and SV_Frame, #469 slice H4c), in one binary.
 *
 * run_h4c_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/sv_main_hw_target.c compiled in,
 * and links the C original twice through c_ref_h4c.c: c_SV_Frame, built as
 * plain IEEE C, which the Rust must match byte for byte, and f_SV_Frame,
 * built with the engine's -O2 -ffast-math, whose differences from it are
 * counted and printed.  Each copy has its own static SV_ReadPackets and its
 * own `static double start, end'; the Rust's are its private statics.  The
 * three run the same frames in the same order, case after case, so the
 * three `end's stay equal, and each frame's idle sum reads the `end' the
 * side's previous frame left (the first case's first frame reads 0).
 *
 * Each case, from one seed: the server's state (all MAX_CLIENTS clients as
 * the frame reads and writes them: state, spectator, name, userinfo,
 * edict, the channel's remote address from seven documentation addresses
 * (two clients may share one, a free slot may hold the sender's), its
 * message buffer, last_received, connection_started and send_message;
 * realtime and sv.time; all of svs.stats, count near STATFRAMES, past it
 * and at INT_MAX, packets at INT_MAX; the fraglog's sequence, time and
 * buffers; svs.info; the timeout, zombietime, password and
 * spectator_password cvars; the filter list and filterban; the stale bytes
 * net_message's buffer starts with), then one to four frames.  Each frame
 * has a time (now and then a NaN, an infinity, huge or negative), the two
 * times Sys_DoubleTime returns, up to eight packets (banned senders,
 * connectionless ones of every kind SV_ConnectionlessPacket answers short
 * of status, log, connect and rcon, which slice H3's harness covers;
 * packets from clients, from free slots and from strangers; packets of 1
 * to 3 bytes over stale bytes that do or do not read as -1; a 0-byte
 * packet, for which NET_GetPacket returns 0 and the reading stops), what
 * Netchan_Process answers, the terminal's lines, and what each stub does
 * to the state after it records its call.
 *
 * The callees the sides share are the Rust archive's: SV_FilterPacket,
 * SV_SendBan, SV_ConnectionlessPacket (and the MSG readers it uses),
 * SV_CheckTimeouts and SV_DropClient, SV_CheckLog, SV_GetConsoleCommands
 * and SV_CheckVars, which slices H2 to H4a hold to their C originals, and
 * Master_Heartbeat, which slice I1 holds to its own (the masters and the
 * heartbeat time are seeded so that it sends now and then).  The rest
 * record their calls: NET_GetPacket (scripted), NET_CompareAdr (the
 * engine's comparison), Netchan_Process (scripted), SV_ExecuteClientMessage,
 * Sys_DoubleTime (scripted), rand (wrapped, -Wl,--wrap=rand), SV_Physics,
 * Cbuf_Execute, SV_SendClientMessages, NET_SendPacket, NET_AdrToString,
 * CON_Printf, SV_BroadcastPrintf, the tokenizer (a copy of the engine's),
 * Sys_ConsoleInput, Cbuf_AddText, va, PR_ExecuteProgram, PR_GetString and
 * fclose (wrapped).  Each of the three frame stubs and the Netchan_Process,
 * SV_ExecuteClientMessage, Sys_DoubleTime and rand stubs logs a snapshot of
 * the state (realtime, sv.time, all of svs.stats, every client's state and
 * send_message, the fraglog sequence, the password flags, the heartbeat's
 * time and sequence); the first five, and Sys_DoubleTime's second call
 * (the first after Master_Heartbeat, whose stub's change it took over when
 * slice I1 made Master_Heartbeat the archive's), then, in some cases,
 * change what the C reads after the call: realtime, a stats field, a
 * client's state, all send_message flags.  A port that read any of them
 * early, or ran the calls in another order, would differ.
 *
 * Compared byte for byte, C against Rust: every call above in order with its
 * arguments and snapshots; after each frame, realtime and sv.time and every
 * field of svs.stats as bit patterns, every client that differs from its
 * seeded state, the edicts' frags, sv.reliable_datagram, the cvars' flags,
 * svs.info and the fraglog fields; at the end of the case all edicts and,
 * in one case in 97, all of svs.
 *
 * The -ffast-math copy: its differences from the IEEE copy are counted in
 * two kinds.  The doubles svs.stats sums (idle, active and their latched
 * copies) are logged on lines of their own; a case whose logs differ only
 * there is a timing-sum difference, any other is not, and
 * run_h4c_harness.sh fails on any of the second kind with every input
 * finite.
 */

#include "quakedef.h"
#include "q_ctype.h"
#include "sv_main_hw_target.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the C original, twice (c_ref_h4c.c) */
void c_SV_Frame (float time);
void f_SV_Frame (float time);

/* the Rust */
void SV_Frame (float time);
extern cvar_t	timeout, zombietime, password, spectator_password, filterban, rcon_password;
typedef struct { unsigned int mask, compare; } ipfilter_t;
ipfilter_t *SvMainHw_TestIpFilters (void);
int *SvMainHw_TestNumIpFilters (void);

/* the engine's storage the calls read, and what sv_main_hw_target.c reads
 * for the earlier slices */
netadr_t	net_from;
sizebuf_t	net_message;
FILE		*sv_fraglogfile;
server_t	sv;
server_static_t	svs;
sv_globals_t	sv_globals;
double		realtime;
func_t		SpectatorDisconnect;
cvar_t		dmMode = {"dmmode", "0", CVAR_SERVERINFO};
cvar_t		timelimit = {"timelimit", "0", CVAR_SERVERINFO};
cvar_t		fraglimit = {"fraglimit", "0", CVAR_SERVERINFO};
cvar_t		sv_highchars = {"sv_highchars", "1", CVAR_NONE};
int		sv_protocol;
cvar_t		maxclients = {"maxclients", "8", CVAR_SERVERINFO};
cvar_t		maxspectators = {"maxspectators", "8", CVAR_SERVERINFO};
/* slice I1's: master_adr, which Master_Heartbeat reads; sv_logfile and
 * host_parms, which sv_main_hw_target.c also reads and nothing here does */
netadr_t	master_adr[MAX_MASTERS];
FILE		*sv_logfile;
quakeparms_t	*host_parms;
/* and, for slice I2, localmodels, host_hunklevel and host_initialized,
 * which sv_main_hw_target.c also reads; none of these calls does */
char		localmodels[MAX_MODELS][8];
int		host_hunklevel;
qboolean	host_initialized;

static edict_t	edicts[MAX_CLIENTS + 1];
static int	g_self, g_clientdisconnect;
static float	def_losses, att_losses;

#define MAXFRAMES	4
#define MAXPKTS		8
#define PKTMAX		96
#define MAXLINES	3
#define NADR		7	/* six the clients use and a stranger's */
#define NFILTERS	4
#define LOGMAX		(1 << 20)
/* the engine's net_message buffer is MAX_UDP_PACKET (HWNET_MAX_MSGLEN + 9)
 * bytes; one more holds a NUL no packet reaches */
#define MSGBUF		(HWNET_MAX_MSGLEN + 9 + 1)

enum { SIDE_C, SIDE_F, SIDE_RUST, NSIDES };

static void (*const side_fn[NSIDES]) (float) = { c_SV_Frame, f_SV_Frame, SV_Frame };
static int	side;

static byte	msgbuf[MSGBUF];

/* --- random --------------------------------------------------------------- */

static uint64_t	rng;
static uint32_t rnd (void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (uint32_t) (rng >> 16);
}
static int chance (int pct)	{ return (int) (rnd () % 100) < pct; }
static int irand (int n)	{ return n > 0 ? (int) (rnd () % (uint32_t) n) : 0; }

/* --- the log, per side ------------------------------------------------------ */

static char	logs[NSIDES][LOGMAX];
static size_t	loglen[NSIDES];

static void logv (const char *fmt, va_list ap)
{
	static char	buf[16384];
	int		n = vsnprintf (buf, sizeof (buf), fmt, ap);

	if (n < 0 || (size_t) n >= sizeof (buf) || loglen[side] + (size_t) n + 1 >= LOGMAX)
	{
		fprintf (stderr, "harness bug: a log line of %d bytes, or the log is full\n", n);
		abort ();
	}
	memcpy (logs[side] + loglen[side], buf, (size_t) n);
	loglen[side] += (size_t) n;
	logs[side][loglen[side]] = 0;
}

static void logf_ (const char *fmt, ...)
{
	va_list	ap;

	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
}

static uint64_t fnv (const void *p, size_t n)
{
	const byte	*b = p;
	uint64_t	h = 1469598103934665603ull;
	size_t		i;

	for (i = 0; i < n; i++)
		h = (h ^ b[i]) * 1099511628211ull;
	return h;
}

static unsigned long long bits64 (double d)	{ uint64_t u; memcpy (&u, &d, sizeof (u)); return (unsigned long long) u; }
static uint32_t bits32 (float f)	{ uint32_t u; memcpy (&u, &f, sizeof (u)); return u; }

/* --- outcomes ------------------------------------------------------------------- */

enum {
	O_CASES, O_FRAMES,
	O_PACKETS, O_BANNED, O_CONNLESS, O_SHORT, O_SHORT_CONNLESS, O_SHORT_CHANNEL, O_EARLY_END,
	O_FROM_CLIENT, O_STRANGER, O_FREE_SAME_ADR, O_SHARED_ADR, O_NC_OK, O_NC_REJECT, O_EXEC,
	O_ZOMBIE_SKIP, O_NC_MUTATE, O_EX_MUTATE, O_PACKETS_WRAP,
	O_LATCH, O_COUNT_PAST, O_COUNT_WRAP, O_STUB_MUTATE, O_ODD_FRAME,
	O_TIMEOUT_DROP, O_LOG_SWAP, O_NEEDPASS, O_CONSOLE_LINES, O_PING, O_ECHO, O_ACK, O_BAD,
	O_HEARTBEAT, O_HB_SENT,
	O_NUM
};
static const char *const	outcome_names[O_NUM] = {
	"cases", "frames",
	"packets", "banned", "connless", "short", "short_connless", "short_channel", "early_end",
	"from_client", "stranger", "free_same_adr", "shared_adr", "nc_ok", "nc_reject", "exec",
	"zombie_skip", "nc_mutate", "ex_mutate", "packets_wrap",
	"latch", "count_past", "count_wrap", "stub_mutate", "odd_frame",
	"timeout_drop", "log_swap", "needpass", "console_lines", "ping", "echo", "ack", "bad",
	"heartbeat", "hb_sent",
};
static long	outcomes[O_NUM];

static void count (int o)
{
	if (side == SIDE_C)
		outcomes[o]++;
}

/* --- the case ----------------------------------------------------------------- */

static const netadr_t	adr_pool[NADR] = {
	{ { 192, 0, 2, 10 }, 27500, 0 },
	{ { 192, 0, 2, 10 }, 27501, 0 },	/* the same ip, another port */
	{ { 198, 51, 100, 7 }, 26900, 0 },
	{ { 203, 0, 113, 99 }, 1024, 0 },
	{ { 198, 51, 100, 200 }, 65535, 0 },
	{ { 203, 0, 113, 1 }, 27500, 0 },
	{ { 192, 0, 2, 254 }, 40000, 0 },	/* a stranger: no client has it */
};

typedef struct
{
	int	from, len;
	byte	data[PKTMAX];
	int	nc_ok, nc_act, ex_act;
} pkt_t;

typedef struct
{
	float		time;
	double		t0, t1;
	int		npkts;
	pkt_t		pkts[MAXPKTS];
	int		nlines;
	const char	*lines[MAXLINES];
	int		act[4];		/* SV_Physics, Cbuf_Execute, SV_SendClientMessages, the second Sys_DoubleTime */
} frame_t;

typedef struct
{
	int		state, spectator, adr, send_message;
	float		last_received;
	double		started;
	char		name[32];
	int		msg_cursize;
} pclient_t;

static struct
{
	pclient_t	cl[MAX_CLIENTS];
	double		realtime, svtime;
	double		active, idle, latched_active, latched_idle;
	int		count, packets, latched_packets;
	byte		stale[8];
	int		nfilters;
	ipfilter_t	filters[NFILTERS];
	int		filterban;
	float		timeout, zombietime;
	const char	*pw, *spw;
	unsigned int	pw_flags, spw_flags;
	int		logsequence, log_cursize[2];
	double		logtime;
	char		info[MAX_SERVERINFO_STRING];
	int		dm;
	int		odd;		/* a NaN, an infinity or a huge time somewhere */
	double		last_heartbeat;
	int		heartbeat_sequence;
	netadr_t	masters[MAX_MASTERS];
} proto;

static frame_t	frames[MAXFRAMES];
static int	nframes;

static const char	printable[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-.";

static double odd_double (void)
{
	switch (irand (5))
	{
	case 0: return NAN;
	case 1: return INFINITY;
	case 2: return -INFINITY;
	case 3: return 1e300;
	default: return -1e300;
	}
}

static float odd_float (void)
{
	switch (irand (5))
	{
	case 0: return NAN;
	case 1: return INFINITY;
	case 2: return -INFINITY;
	case 3: return 3e38f;
	default: return -0.25f;
	}
}

/* a double of any magnitude the timing sums meet, so their rounding varies */
static double any_time (void)
{
	switch (irand (5))
	{
	case 0: return (double) irand (1000) / 1024.0;
	case 1: return (double) rnd () * 1e-6;
	case 2: return (double) rnd () * (double) rnd () * 1e-7;
	case 3: return ldexp ((double) rnd (), -irand (60));
	default: return (double) irand (100000) + (double) rnd () / 4294967296.0;
	}
}

static void gen_client (pclient_t *c)
{
	memset (c, 0, sizeof (*c));
	switch (irand (10))
	{
	case 0: case 1: c->state = cs_free; break;
	case 2: c->state = cs_zombie; break;
	case 3: case 4: c->state = cs_connected; break;
	default: c->state = cs_spawned; break;
	}
	c->spectator = chance (80) ? 0 : 1;
	/* most clients on an address of their own, some sharing one; the
	 * stranger's never */
	c->adr = irand (NADR - 1);
	c->send_message = chance (30);
	/* around the timeout, mostly kept */
	c->last_received = (float) (proto.realtime - (chance (10) ? 70.0 : (double) irand (60000) / 1000.0));
	c->started = proto.realtime - (double) irand (5000) / 1000.0;
	{
		int	n = irand (12), k;

		for (k = 0; k < n; k++)
			c->name[k] = printable[irand ((int) sizeof (printable) - 1)];
		c->name[n] = 0;
	}
	c->msg_cursize = irand (64);
}

static void gen_state (void)
{
	int	k;

	memset (&proto, 0, sizeof (proto));
	proto.realtime = 100.0 + (double) irand (100000) + (double) irand (1000) / 1000.0;
	proto.svtime = (double) irand (10000) + (double) irand (1000) / 1000.0;
	if (chance (2))
	{
		proto.realtime = odd_double ();
		proto.odd = 1;
	}
	for (k = 0; k < MAX_CLIENTS; k++)
		gen_client (&proto.cl[k]);
	proto.active = any_time ();
	proto.idle = any_time ();
	proto.latched_active = any_time ();
	proto.latched_idle = any_time ();
	switch (irand (10))
	{
	case 0: proto.count = STATFRAMES - 1; break;
	case 1: proto.count = STATFRAMES - 2; break;
	case 2: proto.count = INT_MAX; break;
	case 3: proto.count = STATFRAMES + irand (50); break;
	case 4: proto.count = -irand (5); break;
	default: proto.count = irand (STATFRAMES); break;
	}
	proto.packets = chance (10) ? INT_MAX - irand (3) : irand (5000);
	proto.latched_packets = irand (5000);
	/* the bytes past a short packet: -1 or not */
	for (k = 0; k < (int) sizeof (proto.stale); k++)
		proto.stale[k] = chance (50) ? 0xff : (byte) rnd ();
	if (chance (40))
		memset (proto.stale, 0xff, 4);
	proto.nfilters = irand (NFILTERS + 1);
	for (k = 0; k < proto.nfilters; k++)
	{
		const netadr_t	*a = &adr_pool[irand (NADR)];
		unsigned int	ip;

		memcpy (&ip, a->ip, 4);
		proto.filters[k].mask = chance (70) ? 0xffffffffu : 0x00ffffffu;
		proto.filters[k].compare = ip & proto.filters[k].mask;
	}
	proto.filterban = chance (70) ? 1 : chance (50) ? 0 : 2;
	proto.timeout = chance (95) ? 65.0f : 0.5f;
	proto.zombietime = 2.0f;
	proto.pw = chance (50) ? "" : "fake-pw";
	proto.spw = chance (70) ? "" : "none";
	proto.pw_flags = chance (20) ? CVAR_CHANGED : 0;
	proto.spw_flags = chance (10) ? CVAR_CHANGED : 0;
	proto.logsequence = irand (5);
	proto.logtime = proto.realtime - (chance (20) ? 700.0 : (double) irand (500));
	proto.log_cursize[0] = chance (70) ? irand (40) : 0;
	proto.log_cursize[1] = chance (70) ? irand (40) : 0;
	snprintf (proto.info, sizeof (proto.info), "\\hostname\\fake");
	proto.dm = chance (20) ? DM_SIEGE : irand (3);

	/* slice I1's heartbeat, which the frame now runs for real: due in some
	 * frames, sent to a master or two in some cases.  From a generator of
	 * its own, so the rest of the case is what it was before. */
	{
		uint64_t	saved = rng;
		static const byte	ips[2][4] = { { 192, 0, 2, 50 }, { 198, 51, 100, 60 } };

		rng ^= 0x3c6ef372fe94f82bull;
		rnd ();
		proto.last_heartbeat = proto.realtime - (chance (50) ? 300.0 + (double) irand (5) : (double) irand (299));
		proto.heartbeat_sequence = chance (5) ? INT_MAX : irand (1000);
		memset (proto.masters, 0, sizeof (proto.masters));
		for (k = 0; k < MAX_MASTERS; k++)
			if (chance (15))
			{
				memcpy (proto.masters[k].ip, ips[irand (2)], 4);
				proto.masters[k].port = (unsigned short) (1 + irand (65535));
			}
		rng = saved;
	}
}

static void put_long (byte *p, int v)
{
	p[0] = (byte) v;
	p[1] = (byte) (v >> 8);
	p[2] = (byte) (v >> 16);
	p[3] = (byte) (v >> 24);
}

static void gen_packet (pkt_t *p)
{
	static const char *const	texts[] = {
		"ping", "k", "k\n", "l", "l\n", "getinfo", "g", "ping extra", "hello there", "", "\x01\x02junk",
		"pingx", "l2", "\"quoted words\" after"
	};
	int	k, n;

	memset (p, 0, sizeof (*p));
	/* the sender: a client's address mostly, the stranger now and then */
	p->from = chance (85) ? proto.cl[irand (MAX_CLIENTS)].adr : NADR - 1;
	if (chance (10))
		p->from = irand (NADR);
	switch (irand (12))
	{
	case 0: case 1: case 2:
		/* connectionless */
		{
			const char	*t = texts[irand ((int) (sizeof (texts) / sizeof (texts[0])))];

			put_long (p->data, -1);
			n = (int) strlen (t);
			memcpy (p->data + 4, t, (size_t) n);
			p->len = 4 + n;
			if (chance (50) && p->len < PKTMAX)
				p->data[p->len++] = chance (50) ? '\n' : 0;
		}
		break;
	case 3:
		/* short: what lies past it decides */
		p->len = 1 + irand (3);
		for (k = 0; k < p->len; k++)
			p->data[k] = chance (70) ? 0xff : (byte) rnd ();
		break;
	case 4:
		if (chance (30))
		{
			/* a 0-byte packet: NET_GetPacket returns 0 and the reading stops */
			p->len = 0;
			break;
		}
		/* fall through */
	default:
		/* a channel packet: two sequence words and a payload; its first
		 * word now and then the -1 a connectionless packet starts with */
		n = 8 + irand (40);
		for (k = 0; k < n; k++)
			p->data[k] = (byte) rnd ();
		if (p->data[0] == 0xff && p->data[1] == 0xff && p->data[2] == 0xff && p->data[3] == 0xff)
			p->data[0] = 0;
		p->len = n;
		break;
	}
	p->nc_ok = chance (75);
	p->nc_act = chance (85) ? 0 : 1 + irand (2);
	p->ex_act = chance (80) ? 0 : 1 + irand (4);
}

static const char *const	console_lines[] = { "status\n", "", "say hi\n", "kick 2\n" };

static void gen_frames (void)
{
	int	k, j;

	nframes = 1 + irand (MAXFRAMES);
	for (k = 0; k < nframes; k++)
	{
		frame_t	*fr = &frames[k];
		double	base = chance (50) ? (double) irand (100000) + (double) rnd () / 4294967296.0
				: ldexp ((double) rnd (), irand (12));

		memset (fr, 0, sizeof (*fr));
		switch (irand (8))
		{
		case 0: fr->time = (float) any_time (); break;
		case 1: fr->time = 0.0f; break;
		default: fr->time = (float) (irand (200) + 1) / 1000.0f; break;
		}
		fr->t0 = base;
		fr->t1 = base + (chance (90) ? any_time () * 1e-3 : -any_time ());
		if (chance (3))
		{
			fr->time = odd_float ();
			if (!isfinite (fr->time) || fabsf (fr->time) > 1e30f)
				proto.odd = 1;
		}
		if (chance (2))
		{
			if (chance (50))
				fr->t0 = odd_double ();
			else
				fr->t1 = odd_double ();
			proto.odd = 1;
		}
		fr->npkts = irand (MAXPKTS + 1);
		for (j = 0; j < fr->npkts; j++)
			gen_packet (&fr->pkts[j]);
		fr->nlines = chance (70) ? 0 : 1 + irand (MAXLINES);
		for (j = 0; j < fr->nlines; j++)
			fr->lines[j] = console_lines[irand ((int) (sizeof (console_lines) / sizeof (console_lines[0])))];
		for (j = 0; j < 4; j++)
			fr->act[j] = chance (70) ? 0 : 1 + irand (6);
	}
}

/* --- the engine functions the port and the C call ----------------------------- */

static const frame_t	*cur_frame;
static int		pkt_next, ticks, line_next;

static const char *adr_name (const netadr_t *a)
{
	static char	buf[4][32];
	static int	n;
	char		*b = buf[n++ & 3];
	int		k;

	for (k = 0; k < NADR; k++)
		if (!memcmp (a, &adr_pool[k], sizeof (*a)))
			break;
	snprintf (b, sizeof (buf[0]), "%s adr%d", a == &net_from ? "net_from" : "other", k < NADR ? k : -1);
	return b;
}

/* the slot a pointer into svs.clients lies in, or -1 */
static int slot_of (const void *p, size_t member)
{
	const byte	*b = (const byte *) p - member;
	ptrdiff_t	d = b - (const byte *) svs.clients;

	if (d < 0 || d % (ptrdiff_t) sizeof (client_t) || d / (ptrdiff_t) sizeof (client_t) >= MAX_CLIENTS)
		return -1;
	return (int) (d / (ptrdiff_t) sizeof (client_t));
}

/* what the frame stubs see when called */
static void snap (void)
{
	char	states[MAX_CLIENTS + 1], send[MAX_CLIENTS + 1];
	int	k;

	for (k = 0; k < MAX_CLIENTS; k++)
	{
		int	st = svs.clients[k].state;

		states[k] = (char) (st >= 0 && st <= 9 ? '0' + st : '?');
		send[k] = (char) (svs.clients[k].send_message ? '1' : '0');
	}
	states[MAX_CLIENTS] = send[MAX_CLIENTS] = 0;
	logf_ ("  snap realtime %016llx svtime %016llx count %d packets %d latched_packets %d states %s send %s logseq %d pwflags %08x %08x heartbeat %016llx %d\n",
		bits64 (realtime), bits64 (sv.time), svs.stats.count, svs.stats.packets, svs.stats.latched_packets,
		states, send, svs.logsequence, password.flags, spectator_password.flags,
		bits64 (svs.last_heartbeat), svs.heartbeat_sequence);
	/* the timing sums, on a line of their own (see the header) */
	logf_ ("  fstats active %016llx idle %016llx latched_active %016llx latched_idle %016llx\n",
		bits64 (svs.stats.active), bits64 (svs.stats.idle),
		bits64 (svs.stats.latched_active), bits64 (svs.stats.latched_idle));
}

/* a frame stub's change to what SV_Frame reads after it */
static void stub_act (int act)
{
	if (!act)
		return;
	count (O_STUB_MUTATE);
	switch (act)
	{
	case 1: realtime += 0.25; break;
	case 2: svs.stats.idle = 0.5; break;
	case 3: svs.stats.active += 1.0; break;
	case 4: svs.stats.count = STATFRAMES - 1; break;
	case 5: svs.stats.packets = INT_MAX; break;
	default: sv.time = -sv.time; break;
	}
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;

	logf_ ("CON %u: ", flags);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("|\n");
	if (!strcmp (fmt, "beginning fraglog sequence %i\n"))
		count (O_LOG_SWAP);
	else if (!strcmp (fmt, "Updated needpass.\n"))
		count (O_NEEDPASS);
	else if (!strcmp (fmt, "A2A_ACK from %s\n"))
		count (O_ACK);
	else if (!strncmp (fmt, "bad connectionless packet", 25))
		count (O_BAD);
	else if (!strcmp (fmt, "Sending heartbeat to %s\n"))
		count (O_HB_SENT);
}

void SV_BroadcastPrintf (int level, const char *fmt, ...)
{
	va_list	ap;

	logf_ ("BROADCAST %d: ", level);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("|\n");
	if (!strcmp (fmt, "%s timed out\n"))
		count (O_TIMEOUT_DROP);
}

FUNC_NORETURN void Sys_Error (const char *error, ...)
{
	fprintf (stderr, "harness bug: Sys_Error (%s)\n", error);
	abort ();
}

FUNC_NORETURN void SV_Error (const char *error, ...)
{
	fprintf (stderr, "harness bug: SV_Error (%s)\n", error);
	abort ();
}

/* info_str.rs reads sv_highchars through the cvar table */
cvar_t *Cvar_FindVar (const char *var_name)
{
	if (!strcmp (var_name, "sv_highchars"))
		return &sv_highchars;
	fprintf (stderr, "harness bug: Cvar_FindVar (%s)\n", var_name);
	abort ();
}

/* common.c's, as the engine compiles it */
int q_strcasecmp (const char * s1, const char * s2)
{
	const char * p1 = s1;
	const char * p2 = s2;
	char c1, c2;

	if (p1 == p2)
		return 0;

	do
	{
		c1 = q_tolower (*p1++);
		c2 = q_tolower (*p2++);
		if (c1 == '\0')
			break;
	} while (c1 == c2);

	return (int)(c1 - c2);
}

const char *PR_GetString (int num)
{
	logf_ ("GETSTRING %d\n", num);
	return (num % 3 == 0) ? "" : "puzzle piece";
}

void PR_ExecuteProgram (func_t fnum, const char *funcname)
{
	logf_ ("PROG %d \"%s\" self %d\n", fnum, funcname, *sv_globals.self);
}

int __wrap_fclose (FILE *f)
{
	(void) f;
	logf_ ("FCLOSE\n");
	return 0;
}

const char *Sys_ConsoleInput (void)
{
	const char	*s = NULL;

	if (cur_frame && line_next < cur_frame->nlines)
	{
		s = cur_frame->lines[line_next++];
		count (O_CONSOLE_LINES);
	}
	logf_ ("CONSOLEINPUT %s%s%s\n", s ? "\"" : "", s ? s : "NULL", s ? "\"" : "");
	return s;
}

void Cbuf_AddText (const char *text)
{
	logf_ ("CBUF \"%s\"\n", text);
}

char *va (const char *format, ...)
{
	static char	buf[4][1024];
	static int	n;
	char		*b = buf[n++ & 3];
	va_list		ap;

	va_start (ap, format);
	vsnprintf (b, sizeof (buf[0]), format, ap);
	va_end (ap);
	logf_ ("VA \"%s\" -> \"%s\"\n", format, b);
	return b;
}

/* The tokenizer: cmd.rs's Cmd_TokenizeString over common.c's COM_Parse,
 * copied, with the tokens in a static store rather than the zone. */
#define MAXARGS		16
#define TOKMAX		1024
static char	tok_store[MAXARGS][TOKMAX];
static int	tok_argc;
static char	com_tok[TOKMAX];

static const char *harness_COM_Parse (const char *data)
{
	int	c;
	int	len = 0;

	com_tok[0] = 0;
skipwhite:
	while ((c = *data) <= ' ')
	{
		if (c == 0)
			return NULL;
		data++;
	}
	if (c == '/' && data[1] == '/')
	{
		while (*data && *data != '\n')
			data++;
		goto skipwhite;
	}
	if (c == '/' && data[1] == '*')
	{
		data += 2;
		while (*data && !(*data == '*' && data[1] == '/'))
			data++;
		if (*data)
			data += 2;
		goto skipwhite;
	}
	if (c == '\"')
	{
		data++;
		while (1)
		{
			if ((c = *data) != 0)
				++data;
			if (c == '\"' || !c)
			{
				com_tok[len] = 0;
				return data;
			}
			if (len < (int) sizeof (com_tok) - 1)
				com_tok[len++] = c;
		}
	}
	do
	{
		if (len < (int) sizeof (com_tok) - 1)
			com_tok[len++] = c;
		data++;
		c = *data;
	} while (c > 32);
	com_tok[len] = 0;
	return data;
}

void Cmd_TokenizeString (const char *text)
{
	const char	*t = text;

	logf_ ("TOKENIZE \"%s\"\n", text);
	tok_argc = 0;
	while (1)
	{
		while (*t && *t <= ' ' && *t != '\n')
			t++;
		if (*t == '\n' || !*t)
			return;
		t = harness_COM_Parse (t);
		if (!t)
			return;
		if (tok_argc < MAXARGS)
			strcpy (tok_store[tok_argc++], com_tok);
	}
}

int Cmd_Argc (void)
{
	logf_ ("ARGC\n");
	return tok_argc;
}

const char *Cmd_Argv (int arg)
{
	logf_ ("ARGV %d\n", arg);
	if (arg < 0 || arg >= tok_argc)
		return "";
	return tok_store[arg];
}

static char	adr_buf[64];

const char *NET_AdrToString (const netadr_t *a)
{
	logf_ ("ADRTOSTRING %s\n", adr_name (a));
	snprintf (adr_buf, sizeof (adr_buf), "%u.%u.%u.%u:%u", a->ip[0], a->ip[1], a->ip[2], a->ip[3], a->port);
	return adr_buf;
}

void NET_SendPacket (int length, void *data, const netadr_t *to)
{
	const byte	*b = data;
	int		i;

	logf_ ("SEND %d to %s, %s, hash %016llx:", length, adr_name (to),
		data == net_message.data ? "net_message" : "own buffer",
		(unsigned long long) fnv (b, length > 0 ? (size_t) length : 0));
	for (i = 0; i < length && i < 32; i++)
		logf_ (" %02x", b[i]);
	logf_ ("\n");
	if (length == 15 && b[4] == A2C_PRINT)
		count (O_BANNED);
	else if (data == net_message.data)
		count (O_ECHO);
	else if (length == 1 && b[0] == A2A_ACK)
		count (O_PING);
}

/* The random packets never request status, log, rcon or connect. Only
 * the directed checked frame below enters a packet redirect for rcon. */
static FUNC_NORETURN void unreached (const char *what)
{
	fprintf (stderr, "harness bug: %s reached\n", what);
	abort ();
}
void Cmd_ExecuteString (const char *text, cmd_source_t src) { (void) text; (void) src; unreached ("Cmd_ExecuteString"); }
void SV_BeginRedirect (redirect_t rd)
{
#ifdef VM_CALLBACKS
	if (rd == RD_PACKET && side == SIDE_RUST) {
		logf_ ("REDIRECT packet\n");
		return;
	}
#endif
	unreached ("SV_BeginRedirect");
}
void SV_EndRedirect (void) { unreached ("SV_EndRedirect"); }
void Netchan_OutOfBandPrint (const netadr_t *adr, const char *format, ...) { (void) adr; (void) format; unreached ("Netchan_OutOfBandPrint"); }
void Netchan_Setup (netchan_t *chan, const netadr_t *adr) { (void) chan; (void) adr; unreached ("Netchan_Setup"); }
void Cvar_SetValueQuick (cvar_t *var, const float value) { (void) var; (void) value; unreached ("Cvar_SetValueQuick"); }
edict_t *EDICT_NUM (int n) { (void) n; unreached ("EDICT_NUM"); }
void ED_ClearEdict (edict_t *e) { (void) e; unreached ("ED_ClearEdict"); }
void *Hunk_AllocName (int size, const char *name) { (void) size; (void) name; unreached ("Hunk_AllocName"); }

/* --- the slice's callees -------------------------------------------------------- */

static const pkt_t *cur_pkt (void)
{
	return pkt_next > 0 ? &cur_frame->pkts[pkt_next - 1] : NULL;
}

/* what the C will do with the packet, from the state it reads */
static void classify_packet (const pkt_t *p)
{
	const netadr_t	*a = &adr_pool[p->from];
	int		k, first = -1, matches = 0, free_before = 0;
	ipfilter_t	*fl = SvMainHw_TestIpFilters ();
	int		nf = *SvMainHw_TestNumIpFilters (), banned;
	unsigned int	ip;

	count (O_PACKETS);
	memcpy (&ip, a->ip, 4);
	banned = !filterban.integer;
	for (k = 0; k < nf; k++)
		if ((ip & fl[k].mask) == fl[k].compare)
		{
			banned = filterban.integer;
			break;
		}
	if (p->len < 4)
		count (O_SHORT);
	if (banned)
		return;
	if (*(int *) msgbuf == -1)
	{
		count (O_CONNLESS);
		if (p->len < 4)
			count (O_SHORT_CONNLESS);
		return;
	}
	if (p->len < 4)
		count (O_SHORT_CHANNEL);
	for (k = 0; k < MAX_CLIENTS; k++)
	{
		const netadr_t	*b = &svs.clients[k].netchan.remote_address;

		if (memcmp (a->ip, b->ip, 4) || a->port != b->port)
			continue;
		if (svs.clients[k].state == cs_free)
		{
			if (first < 0)
				free_before = 1;
			continue;
		}
		if (first < 0)
			first = k;
		matches++;
	}
	if (first < 0)
		count (O_STRANGER);
	else
	{
		count (O_FROM_CLIENT);
		if (free_before)
			count (O_FREE_SAME_ADR);
		if (matches > 1)
			count (O_SHARED_ADR);
	}
}

int NET_GetPacket (void)
{
	const pkt_t	*p;

	if (!cur_frame || pkt_next >= cur_frame->npkts)
	{
		logf_ ("GETPACKET none\n");
		return 0;
	}
	p = &cur_frame->pkts[pkt_next++];
	net_from = adr_pool[p->from];
	/* the bytes past cursize stay what earlier packets left */
	memcpy (msgbuf, p->data, (size_t) p->len);
	net_message.cursize = p->len;
	logf_ ("GETPACKET %d from %s len %d\n", pkt_next - 1, adr_name (&net_from), p->len);
	if (p->len == 0)
	{
		if (pkt_next < cur_frame->npkts)
			count (O_EARLY_END);
		return 0;
	}
	classify_packet (p);
	return p->len;
}

qboolean NET_CompareAdr (const netadr_t *a, const netadr_t *b)
{
	qboolean	same = a->ip[0] == b->ip[0] && a->ip[1] == b->ip[1] && a->ip[2] == b->ip[2]
				&& a->ip[3] == b->ip[3] && a->port == b->port;

	logf_ ("CMPADR %s with client %d's -> %d\n", adr_name (a),
		slot_of (b, offsetof (client_t, netchan.remote_address)), same);
	return same;
}

qboolean Netchan_Process (netchan_t *chan)
{
	const pkt_t	*p = cur_pkt ();
	int		k = slot_of (chan, offsetof (client_t, netchan));

	logf_ ("NETCHAN_PROCESS client %d -> %d\n", k, p->nc_ok);
	snap ();
	count (p->nc_ok ? O_NC_OK : O_NC_REJECT);
	if (p->nc_act && k >= 0)
	{
		/* the client's state after the call is what the zombie test reads */
		count (O_NC_MUTATE);
		svs.clients[k].state = p->nc_act == 1 ? cs_zombie : cs_spawned;
	}
	if (p->nc_ok && k >= 0 && svs.clients[k].state == cs_zombie)
		count (O_ZOMBIE_SKIP);
	if (p->nc_ok && svs.stats.packets == INT_MAX)
		count (O_PACKETS_WRAP);
	return p->nc_ok;
}

void SV_ExecuteClientMessage (client_t *cl)
{
	const pkt_t	*p = cur_pkt ();
	int		k = (int) (cl - svs.clients);

	logf_ ("EXECUTE client %d\n", k);
	snap ();
	count (O_EXEC);
	if (!p->ex_act)
		return;
	count (O_EX_MUTATE);
	switch (p->ex_act)
	{
	case 1: svs.stats.packets += 1000; break;
	case 2: svs.clients[(k + 1) % MAX_CLIENTS].state = cs_free; break;
	case 3: cl->send_message = 7; break;
	default: svs.clients[(k + 3) % MAX_CLIENTS].netchan.remote_address = adr_pool[NADR - 1]; break;
	}
}

double Sys_DoubleTime (void)
{
	double	t;

	if (ticks > 1)
	{
		fprintf (stderr, "harness bug: Sys_DoubleTime called %d times in a frame\n", ticks + 1);
		abort ();
	}
	t = ticks++ ? cur_frame->t1 : cur_frame->t0;
	logf_ ("DOUBLETIME %d -> %016llx\n", ticks, bits64 (t));
	snap ();
	if (ticks == 2)
	{
		/* the first call after Master_Heartbeat, the last before the
		 * statistics: what its stub did before slice I1 */
		if (bits64 (svs.last_heartbeat) == bits64 (realtime))
			count (O_HEARTBEAT);
		stub_act (cur_frame->act[3]);
		if (svs.stats.count == INT_MAX)
			count (O_COUNT_WRAP);
		else if (svs.stats.count + 1 == STATFRAMES)
			count (O_LATCH);
		else if (svs.stats.count + 1 > STATFRAMES)
			count (O_COUNT_PAST);
	}
	return t;
}

int __wrap_rand (void)
{
	logf_ ("RAND\n");
	snap ();
	return 12345;
}

void SV_Physics (void)
{
	logf_ ("PHYSICS\n");
	snap ();
	stub_act (cur_frame->act[0]);
}

void Cbuf_Execute (void)
{
	logf_ ("CBUF_EXECUTE\n");
	snap ();
	stub_act (cur_frame->act[1]);
}

void SV_SendClientMessages (void)
{
	int	k;

	logf_ ("SENDCLIENTMESSAGES\n");
	snap ();
	stub_act (cur_frame->act[2]);
	/* the engine's clears the flags of the clients it answered */
	if (cur_frame->act[2] & 1)
		for (k = 0; k < MAX_CLIENTS; k++)
			svs.clients[k].send_message = false;
}

/* --- one side ------------------------------------------------------------------ */

static void seed (void)
{
	int		k;
	ipfilter_t	*fl = SvMainHw_TestIpFilters ();

	for (k = 0; k < MAX_CLIENTS; k++)
	{
		client_t	*cl = &svs.clients[k];
		pclient_t	*p = &proto.cl[k];
		edict_t		*e = &edicts[k + 1];

		cl->state = p->state;
		cl->spectator = p->spectator;
		cl->send_message = p->send_message;
		cl->old_frags = 0;
		cl->download = NULL;
		cl->connection_started = p->started;
		cl->netchan.last_received = p->last_received;
		cl->netchan.remote_address = adr_pool[p->adr];
		memset (cl->name, 0, sizeof (cl->name));
		memcpy (cl->name, p->name, sizeof (p->name));
		memset (cl->userinfo, 0, sizeof (cl->userinfo));
		snprintf (cl->userinfo, sizeof (cl->userinfo), "\\name\\%s", p->name);
		memset (&cl->netchan.message, 0, sizeof (cl->netchan.message));
		cl->netchan.message.allowoverflow = true;
		cl->netchan.message.data = cl->netchan.message_buf;
		cl->netchan.message.maxsize = sizeof (cl->netchan.message_buf);
		cl->netchan.message.cursize = p->msg_cursize;
		memset (cl->netchan.message_buf, 0xa5, 128);
		cl->edict = e;
		memset (e, 0, sizeof (*e));
		e->v.frags = (float) k;
		e->v.health = 1.0f;
	}
	memset (&edicts[0], 0, sizeof (edicts[0]));
	sv.edicts = edicts;
	sv.time = proto.svtime;
	memset (&sv.reliable_datagram, 0, sizeof (sv.reliable_datagram));
	sv.reliable_datagram.data = sv.reliable_datagram_buf;
	sv.reliable_datagram.maxsize = sizeof (sv.reliable_datagram_buf);
	sv.reliable_datagram.allowoverflow = true;
	memset (sv.reliable_datagram_buf, 0x5a, sizeof (sv.reliable_datagram_buf));
	g_self = 0;
	g_clientdisconnect = 17;
	sv_globals.self = &g_self;
	sv_globals.ClientDisconnect = &g_clientdisconnect;
	sv_globals.defLosses = &def_losses;
	sv_globals.attLosses = &att_losses;
	SpectatorDisconnect = 0;
	dmMode.integer = proto.dm;
	svs.last_heartbeat = proto.last_heartbeat;
	svs.heartbeat_sequence = proto.heartbeat_sequence;
	memcpy (master_adr, proto.masters, sizeof (master_adr));
	realtime = proto.realtime;

	svs.stats.active = proto.active;
	svs.stats.idle = proto.idle;
	svs.stats.count = proto.count;
	svs.stats.packets = proto.packets;
	svs.stats.latched_active = proto.latched_active;
	svs.stats.latched_idle = proto.latched_idle;
	svs.stats.latched_packets = proto.latched_packets;
	svs.logsequence = proto.logsequence;
	svs.logtime = proto.logtime;
	for (k = 0; k < 2; k++)
	{
		memset (&svs.log[k], 0, sizeof (svs.log[k]));
		svs.log[k].data = svs.log_buf[k];
		svs.log[k].maxsize = sizeof (svs.log_buf[k]);
		svs.log[k].cursize = proto.log_cursize[k];
		memset (svs.log_buf[k], 'x', 64);
		svs.log_buf[k][63] = 0;
	}
	memcpy (svs.info, proto.info, sizeof (svs.info));

	memset (msgbuf, 0, sizeof (msgbuf));
	memcpy (msgbuf, proto.stale, sizeof (proto.stale));
	memset (&net_message, 0, sizeof (net_message));
	net_message.data = msgbuf;
	net_message.maxsize = MSGBUF - 1;
	net_from = (netadr_t) { { 0 }, 0, 0 };

	for (k = 0; k < NFILTERS; k++)
		fl[k] = proto.filters[k];
	*SvMainHw_TestNumIpFilters () = proto.nfilters;
	filterban.integer = proto.filterban;
	filterban.value = (float) proto.filterban;
	timeout.value = proto.timeout;
	zombietime.value = proto.zombietime;
	password.string = (char *) proto.pw;
	password.flags = proto.pw_flags;
	spectator_password.string = (char *) proto.spw;
	spectator_password.flags = proto.spw_flags;
}

static int client_seeded (int k)
{
	client_t	*cl = &svs.clients[k];
	pclient_t	*p = &proto.cl[k];

	return cl->state == p->state && cl->send_message == p->send_message
		&& bits64 (cl->connection_started) == bits64 (p->started)
		&& !memcmp (cl->name, p->name, sizeof (p->name))
		&& cl->netchan.message.cursize == p->msg_cursize
		&& !memcmp (&cl->netchan.remote_address, &adr_pool[p->adr], sizeof (netadr_t));
}

static void report (void)
{
	int	k;

	snap ();
	for (k = 0; k < MAX_CLIENTS; k++)
		if (!client_seeded (k))
		{
			client_t	*cl = &svs.clients[k];

			logf_ ("  client %d: state %d send %d name \"%s\" info %016llx msg %d/%d %016llx started %016llx adr %s\n",
				k, cl->state, cl->send_message, cl->name,
				(unsigned long long) fnv (cl->userinfo, sizeof (cl->userinfo)),
				cl->netchan.message.cursize, cl->netchan.message.overflowed,
				(unsigned long long) fnv (cl->netchan.message_buf, (size_t) cl->netchan.message.cursize),
				bits64 (cl->connection_started), adr_name (&cl->netchan.remote_address));
		}
	for (k = 0; k <= MAX_CLIENTS; k++)
		if (bits32 (edicts[k].v.frags) != bits32 (k ? (float) (k - 1) : 0.0f))
			logf_ ("  edict %d: frags %08x\n", k, bits32 (edicts[k].v.frags));
	logf_ ("  reliable %d/%d %016llx self %d\n", sv.reliable_datagram.cursize, sv.reliable_datagram.overflowed,
		(unsigned long long) fnv (sv.reliable_datagram_buf, (size_t) sv.reliable_datagram.cursize), *sv_globals.self);
	logf_ ("  log %d %016llx %d %d info \"%s\" net_message %d %016llx filters %d\n", svs.logsequence,
		bits64 (svs.logtime), svs.log[0].cursize, svs.log[1].cursize, svs.info, net_message.cursize,
		(unsigned long long) fnv (msgbuf, sizeof (msgbuf)), *SvMainHw_TestNumIpFilters ());
}

static int	svs_check;
static server_static_t	svs_saved;
static edict_t	edicts_saved[MAX_CLIENTS + 1];
static int	whole_svs_differs, edicts_differ;

static void run_side (int s)
{
	int	k;

	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	seed ();

	for (k = 0; k < nframes; k++)
	{
		frame_t	*fr = &frames[k];

		cur_frame = fr;
		pkt_next = 0;
		ticks = 0;
		line_next = 0;
		count (O_FRAMES);
		if (!isfinite (fr->time) || !isfinite (fr->t0) || !isfinite (fr->t1))
			count (O_ODD_FRAME);
		logf_ ("-- SV_Frame %08x\n", bits32 (fr->time));
		side_fn[s] (fr->time);
		if (ticks != 2)
		{
			fprintf (stderr, "harness bug: Sys_DoubleTime called %d times in a frame\n", ticks);
			abort ();
		}
		report ();
	}
	cur_frame = NULL;

	if (s == SIDE_C)
	{
		memcpy (edicts_saved, edicts, sizeof (edicts));
		if (svs_check)
			memcpy (&svs_saved, &svs, sizeof (svs));
	}
	else if (s == SIDE_RUST)
	{
		edicts_differ = memcmp (edicts_saved, edicts, sizeof (edicts)) != 0;
		whole_svs_differs = svs_check && memcmp (&svs_saved, &svs, sizeof (svs)) != 0;
	}
}

static int same_log (int a, int b)
{
	return loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a]);
}

/* the two logs alike but for their "  fstats " lines, the timing sums */
static int same_log_but_sums (int a, int b)
{
	const char	*p = logs[a], *q = logs[b];

	while (*p && *q)
	{
		const char	*pe = strchr (p, '\n'), *qe = strchr (q, '\n');
		size_t		pn = pe ? (size_t) (pe - p) + 1 : strlen (p);
		size_t		qn = qe ? (size_t) (qe - q) + 1 : strlen (q);
		int		ps = !strncmp (p, "  fstats ", 9), qs = !strncmp (q, "  fstats ", 9);

		if (ps != qs || (!ps && (pn != qn || memcmp (p, q, pn))))
			return 0;
		p += pn;
		q += qn;
	}
	return !*p && !*q;
}

/* --- main --------------------------------------------------------------------- */

/* the first line the -ffast-math C's log differs in */
static void diag (long i)
{
	const char	*p = logs[SIDE_C], *q = logs[SIDE_F];

	while (*p && *q)
	{
		size_t	pn = strcspn (p, "\n"), qn = strcspn (q, "\n");

		if (pn != qn || memcmp (p, q, pn))
		{
			printf ("DIAG case #%ld: the -ffast-math C differs (%s, %s inputs):\n  C: %.*s\n  F: %.*s\n", i,
				same_log_but_sums (SIDE_C, SIDE_F) ? "timing sums only" : "elsewhere",
				proto.odd ? "non-finite or huge" : "finite", (int) pn, p, (int) qn, q);
			return;
		}
		p += pn + (p[pn] != 0);
		q += qn + (q[qn] != 0);
	}
	printf ("DIAG case #%ld: the -ffast-math C's log is longer or shorter\n", i);
}

static long	mismatches;

static void mismatch (long i, const char *what)
{
	size_t	at = 0;

	mismatches++;
	if (mismatches > 10)
		return;
	while (at < loglen[SIDE_C] && at < loglen[SIDE_RUST] && logs[SIDE_C][at] == logs[SIDE_RUST][at])
		at++;
	at = at > 300 ? at - 300 : 0;
	printf ("MISMATCH case #%ld: %s\n", i, what);
	printf ("    C    \"%.900s\"\n    Rust \"%.900s\"\n", logs[SIDE_C] + at, logs[SIDE_RUST] + at);
}

#ifdef VM_CALLBACKS
#include "sv_main_hw/tests/vm_fault.h"
extern int SV_TryFrame (float time);

int PR_TryExecuteProgram (func_t fnum, const char *name)
{
	PR_ExecuteProgram (fnum, name);
	return fault_at (name, loglen[side]);
}

int Cmd_TryExecuteString (const char *text, cmd_source_t src)
{
	if (src != src_command || strcmp (text, "map demo1 "))
		abort ();
	logf_ ("RCON %s\n", text);
	return fault_at ("rcon map", loglen[side]);
}

int Phys_TryPhysicsHw (void)
{
	SV_Physics ();
	return fault_at ("SV_Physics", loglen[side]);
}

int SV_TryExecuteClientMessage (client_t *cl)
{
	SV_ExecuteClientMessage (cl);
	return fault_at ("SV_ExecuteClientMessage", loglen[side]);
}

int Cbuf_TryExecute (void)
{
	Cbuf_Execute ();
	return fault_at ("frame command", loglen[side]);
}

int SV_TrySendClientMessages (void)
{
	SV_SendClientMessages ();
	return fault_at ("SV_SendClientMessages", loglen[side]);
}

static void check_failures (void)
{
	static const char *const faults[] = { "ClientDisconnect", "SpectatorDisconnect", "SV_Physics",
		"SV_ExecuteClientMessage", "frame command", "SV_SendClientMessages", "ClientDisconnect" };
	frame_t fr = { .npkts = 2, .pkts = { { .len = 8, .nc_ok = 1 }, { .len = 8, .nc_ok = 1 } } };
	memset (&proto, 0, sizeof proto);
	proto.pw = proto.spw = "";
	proto.filterban = 1;
	proto.timeout = 10;
	side = SIDE_RUST;
	cur_frame = &fr;
	for (size_t i = 0; i < sizeof faults / sizeof faults[0]; i++) {
		loglen[side] = ticks = pkt_next = line_next = 0;
		proto.cl[0].spectator = i == 1;
		proto.realtime = i < 2 || i == 6 ? 100 : 0;
		/* Even an unspawned siege client can leave a puzzle piece. */
		proto.cl[0].state = i == 6 ? cs_connected : cs_spawned;
		proto.dm = i == 6 ? DM_SIEGE : 0;
		seed ();
		SpectatorDisconnect = 18;
		edicts[1].v.puzzle_inv1 = i == 6;
		fault_target = faults[i];
		int status = SV_TryFrame (0.1f);
		if (ticks != 1 || svs.stats.count || svs.clients[0].state != proto.cl[0].state
		    || (i == 3 && pkt_next != 1))
			abort ();
		check_cancelled (status, loglen[side]);
	}
	/* Fail inside the connectionless branch with a second packet queued.
	 * Even SV_EndRedirect would be a continuation (and aborts above). */
	static const char rcon[] = "\xff\xff\xff\xffrcon fake-rcon-pw map demo1\n";
	loglen[side] = ticks = pkt_next = line_next = 0;
	proto.realtime = 0;
	proto.dm = 0;
	proto.cl[0].state = cs_spawned;
	seed ();
	rcon_password.string = (char *) "fake-rcon-pw";
	memcpy (fr.pkts[0].data, rcon, sizeof rcon);
	fr.pkts[0].len = sizeof rcon;
	fault_target = "rcon map";
	int status = SV_TryFrame (0.1f);
	if (ticks != 1 || pkt_next != 1 || svs.stats.count || !strstr (logs[side], "REDIRECT packet\n"))
		abort ();
	check_cancelled (status, loglen[side]);
	cur_frame = NULL;
}
#endif

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm = 0, fm_sums = 0, fm_sums_finite = 0, fm_other = 0, fm_other_finite = 0, odd_cases = 0;
	long	listed = 0;
	int	j;
	const sv_main_hw_facts_t	*h = &SvMainHw_TargetFacts;

	if (h->client_send_message != offsetof (client_t, send_message)
	 || h->svs_stats != offsetof (server_static_t, stats)
	 || h->stats_active != offsetof (svstats_t, active) || h->stats_idle != offsetof (svstats_t, idle)
	 || h->stats_count != offsetof (svstats_t, count) || h->stats_packets != offsetof (svstats_t, packets)
	 || h->stats_latched_active != offsetof (svstats_t, latched_active)
	 || h->stats_latched_idle != offsetof (svstats_t, latched_idle)
	 || h->stats_latched_packets != offsetof (svstats_t, latched_packets)
	 || h->statframes != STATFRAMES || STATFRAMES != 100
	 || h->client_netchan != offsetof (client_t, netchan)
	 || h->client_netchan_remote_address != offsetof (client_t, netchan.remote_address)
	 || h->client_size != sizeof (client_t) || h->max_clients != MAX_CLIENTS
	 || h->cs_free != cs_free || h->cs_zombie != cs_zombie
	 || SvMainHw_RealtimeAddr () != &realtime || SvMainHw_SvTimeAddr () != &sv.time
	 || SvMainHw_Svs () != (unsigned char *) &svs || SvMainHw_NetMessage () != &net_message
	 || SvMainHw_NetFrom () != (unsigned char *) &net_from)
	{
		printf ("sv_main_hw differential harness (h4c): FAIL, the facts table does not match the headers\n");
		return 1;
	}
	printf ("layouts: client_t, server_static_t, svstats_t, the facts table and the constants agree\n");

	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		rng = 0x6a09e667f3bcc908ull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		gen_state ();
		gen_frames ();
		svs_check = i % 97 == 0;
		odd_cases += proto.odd;
		outcomes[O_CASES]++;

		run_side (SIDE_C);
		run_side (SIDE_F);
		if (!same_log (SIDE_C, SIDE_F))
		{
			fm++;
			if (same_log_but_sums (SIDE_C, SIDE_F))
			{
				fm_sums++;
				fm_sums_finite += !proto.odd;
			}
			else
			{
				fm_other++;
				fm_other_finite += !proto.odd;
			}
			if (getenv ("HARNESS_DIAG") && listed++ < 8)
				diag (i);
		}
		run_side (SIDE_RUST);

		if (!same_log (SIDE_C, SIDE_RUST))
			mismatch (i, "the call log");
		else if (edicts_differ)
			mismatch (i, "the edicts");
		else if (whole_svs_differs)
			mismatch (i, "svs");

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases: %ld only in the svs.stats timing sums (%ld of them with every input finite), %ld elsewhere (%ld of them with every input finite); %ld cases had a NaN, an infinity or a huge time\n",
		fm, i, fm_sums, fm_sums_finite, fm_other, fm_other_finite, odd_cases);

	if (mismatches)
	{
		printf ("sv_main_hw differential harness (h4c): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
#ifdef VM_CALLBACKS
	check_failures ();
#endif
	printf ("sv_main_hw differential harness (h4c): PASS (%ld cases, byte for byte: every packet read, filter, ban, connectionless reply, address comparison, Netchan_Process and SV_ExecuteClientMessage call, every Sys_DoubleTime, rand, SV_Physics, Cbuf_Execute, SV_SendClientMessages call with the state each saw, every heartbeat Master_Heartbeat sent, the calls the shared helpers make, realtime, sv.time and all of svs.stats as bit patterns, each client the frame changed, the edicts, sv.reliable_datagram, the fraglog and svs.info after each frame, and all of svs in one case in 97)\n", i);
	return 0;
}
