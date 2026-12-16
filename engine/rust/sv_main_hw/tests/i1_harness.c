/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * i1_harness.c -- engine/rust/src/sv_main_hw.rs against the C original of
 * HexenWorld's master heartbeat, final message, shutdown and network init
 * (sv_main.c's SV_Shutdown, SV_FinalMessage, Master_Heartbeat,
 * Master_Shutdown and SV_InitNet, #469 slice I1), in one binary.
 *
 * run_i1_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/sv_main_hw_target.c compiled in,
 * and links the C original twice through c_ref_i1.c: the c_ functions,
 * built as plain IEEE C, which the Rust must match byte for byte, and the f_
 * ones, built with the engine's -O2 -ffast-math, whose differences from them
 * are counted and printed.  Master_Shutdown is reached through SV_Shutdown
 * (it is static in the C and private in the Rust), and SV_InitNet, static
 * in the C, through c_ref_i1.c's REF(InitNet).
 *
 * Each case, from one seed: the server's state (every client's state, the
 * four the enum names and values outside it, negative and huge; realtime
 * and svs.last_heartbeat, their difference below, at and above
 * HEARTBEAT_SECONDS, now and then a NaN, an infinity or a huge value;
 * svs.heartbeat_sequence, INT_MAX among its values; the eight master
 * addresses, each with or without a port; sv_logfile and sv_fraglogfile,
 * each NULL or open; net_message, its buffer's stale bytes, cursize,
 * maxsize (now and then too small for the final message) and overflow
 * flags; the command line, with or without -port, its value a number, a
 * word, missing, or a second -port behind it), then one to five calls, each
 * of Master_Heartbeat, SV_FinalMessage (a message of up to 1100 bytes, or
 * NULL), SV_Shutdown and SV_InitNet.  The calls run on the state the earlier
 * ones left, so an SV_InitNet before a Master_Heartbeat sends at once.
 *
 * The callees record their calls: Netchan_Transmit (the client's slot, the
 * length and the bytes, and whether they are net_message's), NET_SendPacket
 * (the address and the bytes), NET_AdrToString, CON_Printf, q_snprintf (the
 * real common/qsnprint.c, wrapped, -Wl,--wrap=q_snprintf), fclose (wrapped,
 * -Wl,--wrap=fclose; the files are fake), NET_Init, NET_Shutdown,
 * Netchan_Init and COM_CheckParm (common.c's search, copied).  Each then,
 * as a script the case carries says, changes something the C reads after
 * the call: a master's port, a client's state, net_message's cursize and
 * bytes, sv_logfile and sv_fraglogfile, the command line's argc,
 * svs.last_heartbeat.  A port that read any of them early would differ.
 * Sys_Error, which SZ_GetSpace calls when the final message overflows a
 * net_message that does not allow it, records its message and longjmps out
 * of the call, on both sides.
 *
 * Compared byte for byte, C against Rust: every call above in order with its
 * arguments; after each call net_message (cursize, overflow flags and all
 * of its buffer), svs.last_heartbeat as a bit pattern,
 * svs.heartbeat_sequence, sv_logfile, sv_fraglogfile, the masters' ports,
 * the clients' states and argc; at the end of the case, in one case in 97,
 * all of svs.
 *
 * The -ffast-math copy: the only float arithmetic is Master_Heartbeat's
 * `realtime - svs.last_heartbeat < HEARTBEAT_SECONDS'; its differences from
 * the IEEE copy are counted, and run_i1_harness.sh fails on any in a case
 * whose times are all finite.
 */

#include "quakedef.h"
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

/* the C original, twice (c_ref_i1.c) */
void c_SV_Shutdown (void);
void f_SV_Shutdown (void);
void c_SV_FinalMessage (const char *message);
void f_SV_FinalMessage (const char *message);
void c_Master_Heartbeat (void);
void f_Master_Heartbeat (void);
void c_InitNet (void);
void f_InitNet (void);

/* the Rust */
void SV_InitNet (void);

/* the engine's storage the calls read, and what sv_main_hw_target.c reads
 * for the earlier slices */
netadr_t	net_from;
sizebuf_t	net_message;
FILE		*sv_logfile;
FILE		*sv_fraglogfile;
netadr_t	master_adr[MAX_MASTERS];
quakeparms_t	*host_parms;
/* and, for slice I2, localmodels, host_hunklevel and host_initialized,
 * which sv_main_hw_target.c also reads; none of these calls does */
char		localmodels[MAX_MODELS][8];
int		host_hunklevel;
qboolean	host_initialized;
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

static quakeparms_t	parms;

#define MAXOPS		5
#define MAXACTS		24
#define MAXARGS		8
#define MSGMAX		1100
#define LOGMAX		(1 << 20)
/* the engine's net_message buffer is MAX_UDP_PACKET (HWNET_MAX_MSGLEN + 9)
 * bytes */
#define MSGBUF		(HWNET_MAX_MSGLEN + 9)
#define HEARTBEAT	300.0	/* sv_main.c's HEARTBEAT_SECONDS */

enum { SIDE_C, SIDE_F, SIDE_RUST, NSIDES };
enum { OP_HEARTBEAT, OP_FINAL, OP_SHUTDOWN, OP_INITNET, NOPS };
static const char *const	op_names[NOPS] = { "Master_Heartbeat", "SV_FinalMessage", "SV_Shutdown", "SV_InitNet" };

static void (*const heartbeat_fn[NSIDES]) (void) = { c_Master_Heartbeat, f_Master_Heartbeat, Master_Heartbeat };
static void (*const final_fn[NSIDES]) (const char *) = { c_SV_FinalMessage, f_SV_FinalMessage, SV_FinalMessage };
static void (*const shutdown_fn[NSIDES]) (void) = { c_SV_Shutdown, f_SV_Shutdown, SV_Shutdown };
static void (*const initnet_fn[NSIDES]) (void) = { c_InitNet, f_InitNet, SV_InitNet };
static int	side;

static byte	msgbuf[MSGBUF];
/* the files sv_logfile and sv_fraglogfile point at; fclose is wrapped and
 * only names them */
static FILE	*fake_files[3];
static char	fake_store[3];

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

/* --- outcomes ------------------------------------------------------------------- */

enum {
	O_CASES, O_OPS,
	O_HB, O_HB_DUE, O_HB_EARLY, O_HB_AT, O_HB_ODD, O_HB_SENT, O_HB_SEQ_WRAP, O_HB_ODD_STATE, O_HB_AFTER_INIT,
	O_FINAL, O_FINAL_NULL, O_FINAL_LONG, O_FINAL_FATAL, O_FINAL_OVERFLOWED, O_TRANSMIT, O_TRANSMIT_ODD,
	O_SHUTDOWN, O_SD_SENT, O_SD_LOG, O_SD_FRAG, O_SD_BOTH,
	O_INITNET, O_PORT_ARG, O_PORT_LAST, O_PORT_WORD, O_PORT_TWICE, O_PORT_NULLS,
	O_STUB_MUTATE,
	O_NUM
};
static const char *const	outcome_names[O_NUM] = {
	"cases", "ops",
	"heartbeat", "hb_due", "hb_early", "hb_at", "hb_odd", "hb_sent", "hb_seq_wrap", "hb_odd_state", "hb_after_init",
	"final", "final_null", "final_long", "final_fatal", "final_overflowed", "transmit", "transmit_odd",
	"shutdown", "sd_sent", "sd_log", "sd_frag", "sd_both",
	"initnet", "port_arg", "port_last", "port_word", "port_twice", "port_nulls",
	"stub_mutate",
};
static long	outcomes[O_NUM];

static void count (int o)
{
	if (side == SIDE_C)
		outcomes[o]++;
}

/* --- the case ----------------------------------------------------------------- */

typedef struct
{
	int		kind;
	int		msglen;		/* -1: NULL */
	char		msg[MSGMAX + 1];
	int		acts[MAXACTS];	/* what each callee does after its call, in call order */
	uint32_t	params[MAXACTS];	/* and with what */
} op_t;

static struct
{
	int		state[MAX_CLIENTS];
	double		realtime, last_heartbeat;
	int		sequence;
	netadr_t	masters[MAX_MASTERS];
	int		logfile, fraglogfile;	/* 0 NULL, else fake_files[n - 1] */
	byte		stale[64];
	int		cursize, maxsize, allowoverflow, overflowed;
	int		argc;
	const char	*argv[MAXARGS + 1];
	int		odd;		/* a NaN or an infinity among the times */
} proto;

static op_t	ops[MAXOPS];
static int	nops;

static const char	printable[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-.%\n\"\\";

static const int	odd_states[] = { 4, 5, -1, INT_MIN, INT_MAX, 255 };

static double odd_double (void)
{
	switch (irand (4))
	{
	case 0: return NAN;
	case 1: return INFINITY;
	case 2: return -INFINITY;
	default: return -NAN;
	}
}

static double huge_double (void)
{
	switch (irand (4))
	{
	case 0: return 1e300;
	case 1: return -1e300;
	case 2: return DBL_MAX;
	default: return -DBL_MAX;
	}
}

static const char *const	port_values[] = { "27500", "0", "-1", "65536", "abc", "12x", "", " 26950", "99999999999", "+31" };
static const char *const	other_args[] = { "-protocol", "26", "+map", "demo1", "-port", "-portx", "-PORT", "-mem", "16" };

static void gen_argv (void)
{
	int	n = 1, k;

	proto.argv[0] = "hwsv";
	switch (irand (6))
	{
	case 0:
		/* no -port */
		break;
	case 1: case 2:
		/* -port and a value, somewhere */
		if (chance (40))
			proto.argv[n++] = other_args[irand (4)];
		proto.argv[n++] = "-port";
		proto.argv[n++] = port_values[irand ((int) (sizeof (port_values) / sizeof (port_values[0])))];
		break;
	case 3:
		/* -port last, no value */
		if (chance (50))
			proto.argv[n++] = other_args[irand (4)];
		proto.argv[n++] = "-port";
		break;
	case 4:
		/* -port twice: the first wins */
		proto.argv[n++] = "-port";
		proto.argv[n++] = port_values[irand (5)];
		proto.argv[n++] = "-port";
		proto.argv[n++] = port_values[irand (5)];
		break;
	default:
		/* NULL entries, which COM_CheckParm skips, before -port */
		proto.argv[n++] = NULL;
		if (chance (50))
			proto.argv[n++] = NULL;
		proto.argv[n++] = "-port";
		if (chance (70))
			proto.argv[n++] = port_values[irand (5)];
		break;
	}
	while (n < MAXARGS && chance (20))
		proto.argv[n++] = other_args[irand ((int) (sizeof (other_args) / sizeof (other_args[0])))];
	/* a second "-port" among the others has a value behind it or is last */
	for (k = n; k <= MAXARGS; k++)
		proto.argv[k] = NULL;
	proto.argc = n;
}

static void gen_state (void)
{
	int	k;

	memset (&proto, 0, sizeof (proto));
	for (k = 0; k < MAX_CLIENTS; k++)
	{
		switch (irand (12))
		{
		case 0: case 1: case 2: proto.state[k] = cs_free; break;
		case 3: proto.state[k] = cs_zombie; break;
		case 4: case 5: proto.state[k] = cs_connected; break;
		case 6: proto.state[k] = odd_states[irand ((int) (sizeof (odd_states) / sizeof (odd_states[0])))]; break;
		default: proto.state[k] = cs_spawned; break;
		}
	}

	proto.realtime = (double) irand (2000000) + (double) rnd () / 4294967296.0;
	if (chance (5))
		proto.realtime = -proto.realtime - 99000.0;	/* below -99999 + 300 */
	switch (irand (8))
	{
	case 0: proto.last_heartbeat = proto.realtime - HEARTBEAT; break;
	case 1: proto.last_heartbeat = proto.realtime - nextafter (HEARTBEAT, 0.0); break;
	case 2: proto.last_heartbeat = proto.realtime - nextafter (HEARTBEAT, 1e9); break;
	case 3: proto.last_heartbeat = proto.realtime + (double) irand (1000); break;
	case 4: proto.last_heartbeat = -99999.0; break;
	default: proto.last_heartbeat = proto.realtime - (double) irand (600000) / 1000.0; break;
	}
	if (chance (3))
	{
		if (chance (50))
			proto.realtime = huge_double ();
		else
			proto.last_heartbeat = huge_double ();
	}
	if (chance (3))
	{
		if (chance (50))
			proto.realtime = odd_double ();
		else
			proto.last_heartbeat = odd_double ();
		proto.odd = 1;
	}
	switch (irand (6))
	{
	case 0: proto.sequence = INT_MAX; break;
	case 1: proto.sequence = -1 - irand (3); break;
	default: proto.sequence = irand (100000); break;
	}

	for (k = 0; k < MAX_MASTERS; k++)
	{
		netadr_t	*a = &proto.masters[k];
		static const byte	ips[4][4] = { { 192, 0, 2, 1 }, { 198, 51, 100, 2 }, { 203, 0, 113, 3 }, { 0, 0, 0, 0 } };

		memcpy (a->ip, ips[irand (4)], 4);
		a->pad = (unsigned short) (chance (90) ? 0 : rnd ());
		if (chance (25))
		{
			static const unsigned short	ports[] = { 1, 0x6b6c, 0x0100, 0xffff, 0x8000 };

			a->port = ports[irand (5)];
		}
	}
	proto.logfile = chance (50) ? 1 + irand (3) : 0;
	proto.fraglogfile = chance (50) ? 1 + irand (3) : 0;

	for (k = 0; k < (int) sizeof (proto.stale); k++)
		proto.stale[k] = (byte) rnd ();
	proto.maxsize = chance (85) ? MSGBUF : 1 + irand (40);
	proto.cursize = irand (proto.maxsize + 1);
	proto.allowoverflow = chance (50);
	proto.overflowed = chance (20);

	gen_argv ();
}

static void gen_ops (void)
{
	int	k, j;

	nops = 1 + irand (MAXOPS);
	for (k = 0; k < nops; k++)
	{
		op_t	*o = &ops[k];

		memset (o, 0, sizeof (*o));
		o->kind = irand (NOPS);
		if (o->kind == OP_FINAL)
		{
			switch (irand (10))
			{
			case 0: o->msglen = -1; break;
			case 1: o->msglen = 0; break;
			case 2: o->msglen = 1023; break;	/* SV_Error's whole buffer */
			case 3: o->msglen = MSGMAX; break;
			default: o->msglen = irand (80); break;
			}
			for (j = 0; j < o->msglen; j++)
				o->msg[j] = printable[irand ((int) sizeof (printable) - 1)];
			o->msg[o->msglen > 0 ? o->msglen : 0] = 0;
		}
		for (j = 0; j < MAXACTS; j++)
		{
			o->acts[j] = chance (75) ? 0 : 1 + irand (8);
			o->params[j] = rnd ();
		}
	}
}

/* --- the engine functions the port and the C call ----------------------------- */

static const op_t	*cur_op;
static int		act_next;

/* the stubs draw nothing from the generator: what they do comes from the
 * op's script, so the three sides do the same */
static int	act_param;

static int next_act (void)
{
	int	a = 0;

	if (cur_op && act_next < MAXACTS)
	{
		a = cur_op->acts[act_next];
		act_param = (int) (cur_op->params[act_next] & 0x7fffffff);
	}
	act_next++;
	if (a)
		count (O_STUB_MUTATE);
	return a;
}

static int master_of (const netadr_t *a)
{
	ptrdiff_t	d = a - master_adr;

	return d >= 0 && d < MAX_MASTERS ? (int) d : -1;
}

static int file_id (const FILE *f)
{
	int	k;

	if (!f)
		return 0;
	for (k = 0; k < 3; k++)
		if (f == fake_files[k])
			return k + 1;
	return -1;
}

static void snap (void)
{
	char	ports[MAX_MASTERS * 5 + 1];
	int	k;

	for (k = 0; k < MAX_MASTERS; k++)
		snprintf (ports + k * 5, 6, "%04x ", master_adr[k].port);
	logf_ ("  state hb %016llx seq %d log %d frag %d argc %d ports %s\n  net_message %d/%d over %d/%d %016llx\n  states",
		bits64 (svs.last_heartbeat), svs.heartbeat_sequence, file_id (sv_logfile), file_id (sv_fraglogfile),
		host_parms->argc, ports, net_message.cursize, net_message.maxsize, net_message.allowoverflow,
		net_message.overflowed, (unsigned long long) fnv (msgbuf, sizeof (msgbuf)));
	for (k = 0; k < MAX_CLIENTS; k++)
		logf_ (" %d", svs.clients[k].state);
	logf_ ("\n");
}

/* a callee's change to what the C reads after it */
static void stub_act (int a, int here)
{
	switch (a)
	{
	case 0: break;
	case 1:	/* a later master gains or loses its port */
		{
			int	k = (here + 1 + act_param % (MAX_MASTERS - 1)) % MAX_MASTERS;

			master_adr[k].port = master_adr[k].port ? 0 : 0x1234;
		}
		break;
	case 2:	/* a client's state */
		svs.clients[act_param % MAX_CLIENTS].state = (act_param >> 8) & 1 ? cs_spawned : cs_free;
		break;
	case 3:	/* net_message's cursize and a byte */
		net_message.cursize = act_param % (net_message.maxsize + 1);
		msgbuf[(act_param >> 12) % 16] ^= 0x5a;
		break;
	case 4:	/* the log files */
		sv_logfile = (act_param >> 4) & 1 ? NULL : fake_files[act_param % 3];
		break;
	case 5:
		sv_fraglogfile = (act_param >> 4) & 1 ? NULL : fake_files[act_param % 3];
		break;
	case 6:	/* the command line's length */
		/* only shorter: past the real arguments argv holds NULLs */
		host_parms->argc = act_param % (host_parms->argc + 1);
		break;
	case 7:
		svs.last_heartbeat = 12345.5;
		break;
	default:
		svs.heartbeat_sequence += 1000;
		break;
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
	if (!strncmp (fmt, "Port: ", 6))
		count (O_PORT_ARG);
	stub_act (next_act (), -1);
}

static char	adr_buf[64];

const char *NET_AdrToString (const netadr_t *a)
{
	int	m = master_of (a);

	logf_ ("ADRTOSTRING master %d\n", m);
	snprintf (adr_buf, sizeof (adr_buf), "%u.%u.%u.%u:%u", a->ip[0], a->ip[1], a->ip[2], a->ip[3], a->port);
	stub_act (next_act (), m);
	return adr_buf;
}

void NET_SendPacket (int length, void *data, const netadr_t *to)
{
	const byte	*b = data;
	int		m = master_of (to), i;

	logf_ ("SEND %d to master %d %u.%u.%u.%u:%u pad %u:", length, m, to->ip[0], to->ip[1], to->ip[2], to->ip[3],
		to->port, to->pad);
	for (i = 0; i < length && i < 40; i++)
		logf_ (" %02x", b[i]);
	logf_ ("\n");
	if (cur_op && cur_op->kind == OP_HEARTBEAT)
		count (O_HB_SENT);
	else if (cur_op && cur_op->kind == OP_SHUTDOWN)
		count (O_SD_SENT);
	stub_act (next_act (), m);
}

qboolean Netchan_Transmit (netchan_t *chan, int length, byte *data)
{
	const byte	*b = (const byte *) chan - offsetof (client_t, netchan);
	ptrdiff_t	d = b - (const byte *) svs.clients;
	int		k = d >= 0 && d % (ptrdiff_t) sizeof (client_t) == 0 ? (int) (d / (ptrdiff_t) sizeof (client_t)) : -1;

	logf_ ("TRANSMIT client %d len %d %s %016llx\n", k, length, data == msgbuf ? "net_message" : "other",
		(unsigned long long) fnv (data, length > 0 ? (size_t) length : 0));
	count (O_TRANSMIT);
	if (k >= 0 && (svs.clients[k].state < 0 || svs.clients[k].state > cs_spawned))
		count (O_TRANSMIT_ODD);
	stub_act (next_act (), -1);
	return true;
}

void NET_Init (int port)
{
	logf_ ("NET_INIT %d\n", port);
	stub_act (next_act (), -1);
}

void NET_Shutdown (void)
{
	logf_ ("NET_SHUTDOWN\n");
	stub_act (next_act (), -1);
}

void Netchan_Init (void)
{
	logf_ ("NETCHAN_INIT\n");
	stub_act (next_act (), -1);
}

/* common.c's, over the harness's command line */
int COM_CheckParm (const char *parm)
{
	int	i, r = 0;

	for (i = 1; i < host_parms->argc; i++)
	{
		if (!host_parms->argv[i])
			continue;
		if (!strcmp (parm, host_parms->argv[i]))
		{
			r = i;
			break;
		}
	}
	logf_ ("CHECKPARM \"%s\" -> %d\n", parm, r);
	stub_act (next_act (), -1);
	return r;
}

/* q_snprintf is the real common/qsnprint.c, wrapped to log each call */
int __wrap_q_snprintf (char *str, size_t size, const char *format, ...)
{
	va_list	ap;
	int	ret;

	va_start (ap, format);
	ret = q_vsnprintf (str, size, format, ap);
	va_end (ap);
	logf_ ("SNPRINTF %zu \"%s\" -> %d \"%s\"\n", size, format, ret, size ? str : "");
	stub_act (next_act (), -1);
	return ret;
}

int __wrap_fclose (FILE *f)
{
	logf_ ("FCLOSE %d\n", file_id (f));
	stub_act (next_act (), -1);
	return 0;
}

static jmp_buf	fatal_jmp;

FUNC_NORETURN void Sys_Error (const char *error, ...)
{
	va_list	ap;

	logf_ ("FATAL Sys_Error: ");
	va_start (ap, error);
	logv (error, ap);
	va_end (ap);
	logf_ ("\n");
	count (O_FINAL_FATAL);
	longjmp (fatal_jmp, 1);
}

FUNC_NORETURN void SV_Error (const char *error, ...)
{
	fprintf (stderr, "harness bug: SV_Error (%s)\n", error);
	abort ();
}

/* never reached by these calls; what sv_main_hw.rs's other slices call in
 * the archive objects the link pulls in */
void *Hunk_AllocName (int size, const char *name) { (void) size; (void) name; fprintf (stderr, "harness bug: Hunk_AllocName\n"); abort (); }

/* --- one side ------------------------------------------------------------------ */

static void seed (void)
{
	int	k;

	for (k = 0; k < MAX_CLIENTS; k++)
		svs.clients[k].state = proto.state[k];
	realtime = proto.realtime;
	svs.last_heartbeat = proto.last_heartbeat;
	svs.heartbeat_sequence = proto.sequence;
	memcpy (master_adr, proto.masters, sizeof (master_adr));
	sv_logfile = proto.logfile ? fake_files[proto.logfile - 1] : NULL;
	sv_fraglogfile = proto.fraglogfile ? fake_files[proto.fraglogfile - 1] : NULL;

	memset (msgbuf, 0xc3, sizeof (msgbuf));
	memcpy (msgbuf, proto.stale, sizeof (proto.stale));
	memset (&net_message, 0, sizeof (net_message));
	net_message.data = msgbuf;
	net_message.maxsize = proto.maxsize;
	net_message.cursize = proto.cursize;
	net_message.allowoverflow = proto.allowoverflow;
	net_message.overflowed = proto.overflowed;

	parms.argc = proto.argc;
	parms.argv = (char **) proto.argv;
	host_parms = &parms;
}

static int	svs_check;
static server_static_t	svs_saved;
static int	whole_svs_differs;

static void run_side (int s)
{
	int	k;

	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	seed ();

	for (k = 0; k < nops; k++)
	{
		const op_t	*o = &ops[k];
		int		was_overflowed = net_message.overflowed;

		cur_op = o;
		act_next = 0;
		count (O_OPS);
		logf_ ("-- %s\n", op_names[o->kind]);
		switch (o->kind)
		{
		case OP_HEARTBEAT:
			count (O_HB);
			{
				double	d = realtime - svs.last_heartbeat;

				if (isnan (realtime) || isnan (svs.last_heartbeat) || isinf (realtime) || isinf (svs.last_heartbeat))
					count (O_HB_ODD);
				else if (d == HEARTBEAT)
					count (O_HB_AT);
				if (d < HEARTBEAT)
					count (O_HB_EARLY);
				else
				{
					count (O_HB_DUE);
					if (svs.heartbeat_sequence == INT_MAX)
						count (O_HB_SEQ_WRAP);
					for (int j = 0; j < MAX_CLIENTS; j++)
						if (svs.clients[j].state < 0 || svs.clients[j].state > cs_spawned)
						{
							count (O_HB_ODD_STATE);
							break;
						}
					if (k > 0 && ops[k - 1].kind == OP_INITNET && svs.last_heartbeat == -99999.0)
						count (O_HB_AFTER_INIT);
				}
			}
			heartbeat_fn[s] ();
			break;
		case OP_FINAL:
			count (O_FINAL);
			if (o->msglen < 0)
				count (O_FINAL_NULL);
			else if (o->msglen + 4 > net_message.maxsize)
				count (O_FINAL_LONG);
			if (!setjmp (fatal_jmp))
				final_fn[s] (o->msglen < 0 ? NULL : o->msg);
			if (net_message.overflowed && !was_overflowed)
				count (O_FINAL_OVERFLOWED);
			break;
		case OP_SHUTDOWN:
			count (O_SHUTDOWN);
			if (sv_logfile && sv_fraglogfile)
				count (O_SD_BOTH);
			else if (sv_logfile)
				count (O_SD_LOG);
			else if (sv_fraglogfile)
				count (O_SD_FRAG);
			shutdown_fn[s] ();
			break;
		default:
			count (O_INITNET);
			{
				int	n = host_parms->argc, j, seen = 0, at = 0, nulls = 0;

				for (j = 1; j < n; j++)
				{
					if (!host_parms->argv[j])
					{
						nulls++;
						continue;
					}
					if (!strcmp (host_parms->argv[j], "-port"))
					{
						if (!seen++)
							at = j;
					}
				}
				if (at && at == n - 1)
					count (O_PORT_LAST);
				else if (at && host_parms->argv[at + 1] && (host_parms->argv[at + 1][0] < '0' || host_parms->argv[at + 1][0] > '9'))
					count (O_PORT_WORD);
				if (seen > 1)
					count (O_PORT_TWICE);
				if (at && nulls)
					count (O_PORT_NULLS);
			}
			initnet_fn[s] ();
			break;
		}
		snap ();
	}
	cur_op = NULL;

	if (s == SIDE_C && svs_check)
		memcpy (&svs_saved, &svs, sizeof (svs));
	else if (s == SIDE_RUST)
		whole_svs_differs = svs_check && memcmp (&svs_saved, &svs, sizeof (svs)) != 0;
}

static int same_log (int a, int b)
{
	return loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a]);
}

/* --- main --------------------------------------------------------------------- */

static void diag (long i)
{
	const char	*p = logs[SIDE_C], *q = logs[SIDE_F];

	while (*p && *q)
	{
		size_t	pn = strcspn (p, "\n"), qn = strcspn (q, "\n");

		if (pn != qn || memcmp (p, q, pn))
		{
			printf ("DIAG case #%ld: the -ffast-math C differs (%s times):\n  C: %.*s\n  F: %.*s\n", i,
				proto.odd ? "non-finite" : "finite", (int) pn, p, (int) qn, q);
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

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm = 0, fm_finite = 0, odd_cases = 0;
	long	listed = 0;
	int	j;
	const sv_main_hw_facts_t	*h = &SvMainHw_TargetFacts;

	for (j = 0; j < 3; j++)
		fake_files[j] = (FILE *) (void *) &fake_store[j];

	if (h->svs_last_heartbeat != offsetof (server_static_t, last_heartbeat)
	 || h->svs_heartbeat_sequence != offsetof (server_static_t, heartbeat_sequence)
	 || h->netadr_port != offsetof (netadr_t, port) || h->netadr_size != sizeof (netadr_t)
	 || h->client_netchan != offsetof (client_t, netchan) || h->client_state != offsetof (client_t, state)
	 || h->client_size != sizeof (client_t) || h->max_clients != MAX_CLIENTS
	 || h->cs_connected != cs_connected || h->cs_spawned != cs_spawned
	 || h->msg_print != svc_print || h->print_high != PRINT_HIGH || h->msg_disconnect != svc_disconnect
	 || h->max_masters != MAX_MASTERS || h->s2m_heartbeat != S2M_HEARTBEAT || h->s2m_shutdown != S2M_SHUTDOWN
	 || h->port_server != PORT_SERVER || h->print_normal != _PRINT_NORMAL
	 || SvMainHw_Svs () != (unsigned char *) &svs || SvMainHw_NetMessage () != &net_message
	 || SvMainHw_Clients () != (unsigned char *) svs.clients
	 || SvMainHw_MasterAdr () != (unsigned char *) master_adr || SvMainHw_LogFileAddr () != &sv_logfile
	 || (host_parms = &parms, parms.argc = 3, parms.argv = argv, SvMainHw_Argc () != 3 || SvMainHw_Argv () != argv))
	{
		printf ("sv_main_hw differential harness (i1): FAIL, the facts table does not match the headers\n");
		return 1;
	}
	printf ("layouts: client_t, server_static_t, netadr_t, the facts table and the constants agree\n");

	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		rng = 0x510e527fade682d1ull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		gen_state ();
		gen_ops ();
		svs_check = i % 97 == 0;
		odd_cases += proto.odd;
		outcomes[O_CASES]++;

		run_side (SIDE_C);
		run_side (SIDE_F);
		if (!same_log (SIDE_C, SIDE_F))
		{
			fm++;
			fm_finite += !proto.odd;
			if (getenv ("HARNESS_DIAG") && listed++ < 8)
				diag (i);
		}
		run_side (SIDE_RUST);

		if (!same_log (SIDE_C, SIDE_RUST))
			mismatch (i, "the call log");
		else if (whole_svs_differs)
			mismatch (i, "svs");

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases (%ld of them with every time finite); %ld cases had a NaN or an infinity\n",
		fm, i, fm_finite, odd_cases);

	if (mismatches)
	{
		printf ("sv_main_hw differential harness (i1): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_main_hw differential harness (i1): PASS (%ld cases, byte for byte: every Netchan_Transmit, NET_SendPacket, NET_AdrToString, console line, q_snprintf, fclose, NET_Init, NET_Shutdown, Netchan_Init and COM_CheckParm call with its arguments and bytes, every fatal overflow, and after each call net_message and its buffer, the heartbeat time and sequence, the log files, the masters' ports, the clients' states and argc, and all of svs in one case in 97)\n", i);
	return 0;
}
