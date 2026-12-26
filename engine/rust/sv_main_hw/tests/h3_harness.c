/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * h3_harness.c -- engine/rust/src/sv_main_hw.rs against the C original of
 * HexenWorld's connectionless packet handlers (sv_main.c's
 * SV_ConnectionlessPacket and the SVC_Ping, SVC_Status, SVC_Log,
 * Rcon_Validate and SVC_RemoteCommand it dispatches to, SV_CheckLog and
 * the rcon_password cvar, #469 slice H3), in one binary.
 *
 * run_h3_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/sv_main_hw_target.c compiled in,
 * and links the C original twice through c_ref_h3.c: c_*, built as plain
 * IEEE C, which the Rust must match byte for byte, and f_*, built with the
 * engine's -O2 -ffast-math, whose differences from c_* are counted and
 * printed.  Each copy has its own rcon_password, as the C's is static; the
 * Rust's is the exported one.
 *
 * Each case, from one seed: the server's state (svs.info, all MAX_CLIENTS
 * clients as SVC_Status reads them, with their frames' ping times for
 * SV_CalcPing; the fraglog's sequence, time, two sizebufs and two buffers;
 * realtime; whether sv_fraglogfile is open; rcon_password, empty or set) and
 * one to four calls, each SV_CheckLog or SV_ConnectionlessPacket on a packet
 * built for every way the dispatch can go: ping and A2A_PING, A2A_ACK,
 * A2S_ECHO (any first token starting `g'), status, log with and without a
 * sequence, connect, rcon with the right password, a wrong one, none set,
 * and arguments enough to fill the 1024-byte command, and everything else;
 * with a header that is not -1, short packets, lines past MSG_ReadStringLine's
 * 2047 bytes, a second line, NULs, and stale bytes past the packet's end.
 * The same state and calls go to each side.
 *
 * The callees are the engine's where both sides can share them -- the Rust
 * archive's MSG_BeginReading, MSG_ReadLong, MSG_ReadStringLine,
 * Info_ValueForKey, SV_CalcPing and q_strlcat -- and the harness's where they
 * reach the rest of the server, each recording its call: Cmd_TokenizeString
 * (a copy of the engine's, cmd.rs's Cmd_TokenizeString over common.c's
 * COM_Parse, so the tokens are the ones hwsv makes), Cmd_Argc, Cmd_Argv,
 * Cmd_ExecuteString, SV_BeginRedirect, SV_EndRedirect, CON_Printf,
 * NET_SendPacket, NET_AdrToString and Netchan_OutOfBandPrint.
 *
 * "connect" goes to SVC_DirectConnect, which is the Rust archive's since
 * slice H4b, so both sides call the same one, as they share the other
 * archive callees.  Its own harness is h4b_harness.c.  Here the two
 * password cvars are set to a value no userinfo value can equal (it holds a
 * backslash), so every connect stops at the password test, having read
 * Cmd_Argv(2) and printed its refusal and touched nothing else, and that is
 * what the log shows of it.  A connect packet's words are kept under 512
 * bytes: SVC_DirectConnect hands its userinfo to Info_ValueForKey, whose key
 * and value buffers are 512 bytes and unbounded (see sv_main_hw.rs's slice
 * H4b notes), so a longer word would overflow them, in the C and in the
 * port.  In a twentieth of the cases the first tokenizing
 * yields a scripted argv instead -- a first token of one character followed
 * by a newline, bytes from 0x80 up, the empty string -- which no packet can
 * produce through the engine's tokenizer, so that the checks the C makes on
 * such tokens are compared too.
 *
 * Compared byte for byte, C against Rust: every call above in order with its
 * arguments (the text tokenized and executed, every argument index, every
 * console line with its flags and whether a redirect was open, every packet
 * with its length, its bytes, whether it went to net_from and whether it was
 * net_message's own buffer), and after each call the fraglog's sequence,
 * time and both sizebufs, msg_readcount and msg_badread; at the end of the
 * case net_from, net_message and its buffer, rcon_password, realtime and the
 * clients' fields untouched; in one case in 997 all of svs but the fraglog
 * fields.
 */

#include "quakedef.h"
#include "q_ctype.h"
#include "sv_main_hw_target.h"

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the C original, twice (c_ref_h3.c) */
#define REF_DECLS(p) \
	void p##SV_ConnectionlessPacket (void); \
	void p##SV_CheckLog (void); \
	cvar_t *p##RconPassword (void); \
	int p##LogHighwater (void); \
	int p##LogFlush (void);
REF_DECLS(c_)
REF_DECLS(f_)

/* the Rust */
void SV_ConnectionlessPacket (void);
void SV_CheckLog (void);
extern cvar_t	rcon_password;
extern cvar_t	password, spectator_password;	/* slice H4a's, which SVC_DirectConnect reads */

/* msg_io.rs's read cursor */
extern int	msg_readcount;
extern qboolean	msg_badread;

/* the engine's storage the calls read, and what sv_main_hw_target.c reads
 * for slices H1 and H2 */
#define MSGBUF		7509		/* net_udp_hw.rs's MAX_UDP_PACKET */
static byte	msgbuf[MSGBUF + 1];	/* + a NUL no packet reaches: see gen_packet */
netadr_t	net_from;
sizebuf_t	net_message;
FILE		*sv_fraglogfile;
/* SpectatorDisconnect, which sv_main_hw_target.c reads for slice H4a */
func_t		SpectatorDisconnect;
server_t	sv;
server_static_t	svs;
sv_globals_t	sv_globals;
double		realtime;
cvar_t		dmMode = {"dmmode", "0", CVAR_SERVERINFO};
cvar_t		timelimit = {"timelimit", "0", CVAR_SERVERINFO};
cvar_t		fraglimit = {"fraglimit", "0", CVAR_SERVERINFO};
/* sv_protocol, sv_highchars, maxclients and maxspectators, which
 * sv_main_hw_target.c reads for slice H4b */
int		sv_protocol;
cvar_t		sv_highchars = {"sv_highchars", "1", CVAR_NONE};
cvar_t		maxclients = {"maxclients", "8", CVAR_SERVERINFO};
cvar_t		maxspectators = {"maxspectators", "8", CVAR_SERVERINFO};
/* and, for slice I1, master_adr, sv_logfile and host_parms (com_argc and
 * com_argv), which sv_main_hw_target.c also reads; none of these calls
 * does */
netadr_t	master_adr[MAX_MASTERS];
FILE		*sv_logfile;
quakeparms_t	*host_parms;
/* and, for slice I2, localmodels, host_hunklevel and host_initialized,
 * which sv_main_hw_target.c also reads; none of these calls does */
char		localmodels[MAX_MODELS][8];
int		host_hunklevel;
qboolean	host_initialized;

#define MAXOPS		4
#define LOGMAX		(1 << 21)
#define MAX_ARGS	80		/* cmd.rs's, checked by abi_layout.c */
#define TOKEN_MAX	1024		/* common.c's com_token */

enum { SIDE_C, SIDE_F, SIDE_RUST, NSIDES };

typedef struct
{
	void		(*packet) (void), (*checklog) (void);
	cvar_t		*rcon;
} side_t;

static side_t	sides[NSIDES];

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
static int	side;

static void log_raw (const char *p, size_t n)
{
	if (loglen[side] + n + 1 >= LOGMAX)
	{
		fprintf (stderr, "harness bug: the log is full\n");
		abort ();
	}
	memcpy (logs[side] + loglen[side], p, n);
	loglen[side] += n;
	logs[side][loglen[side]] = 0;
}

static void logv (const char *fmt, va_list ap)
{
	static char	buf[32768];
	int		n = vsnprintf (buf, sizeof (buf), fmt, ap);

	if (n < 0 || (size_t) n >= sizeof (buf))
	{
		fprintf (stderr, "harness bug: a log line of %d bytes\n", n);
		abort ();
	}
	log_raw (buf, (size_t) n);
}

static void logf_ (const char *fmt, ...)
{
	va_list	ap;

	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
}

/* --- the engine functions the port and the C call ----------------------------- */

static int	redirected;

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;

	logf_ ("CON %u%s: ", flags, redirected ? " (redirected)" : "");
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("|\n");
}

void SV_BeginRedirect (redirect_t rd)
{
	logf_ ("BEGINREDIRECT %d\n", (int) rd);
	redirected = 1;
}

void SV_EndRedirect (void)
{
	logf_ ("ENDREDIRECT\n");
	redirected = 0;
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

cvar_t *Cvar_FindVar (const char *var_name)
{
	fprintf (stderr, "harness bug: Cvar_FindVar (%s)\n", var_name);
	abort ();
}

/* The tokenizer: cmd.rs's Cmd_TokenizeString over common.c's COM_Parse,
 * copied, with the tokens in a static store rather than the zone. */
static char	tok_store[MAX_ARGS][TOKEN_MAX];
static int	tok_argc;
static char	com_tok[TOKEN_MAX];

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

static void tokenize (const char *t)
{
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
		if (tok_argc < MAX_ARGS)
			strcpy (tok_store[tok_argc++], com_tok);
	}
}

/* a scripted argv for the first tokenizing of the side, when set */
static int	script_argc, script_pending;
static char	script_argv[4][64];
static size_t	script_len[4];

void Cmd_TokenizeString (const char *text)
{
	int	k;

	logf_ ("TOKENIZE \"%s\"\n", text);
	if (script_pending)
	{
		script_pending = 0;
		tok_argc = script_argc;
		for (k = 0; k < script_argc; k++)
		{
			memcpy (tok_store[k], script_argv[k], script_len[k]);
			tok_store[k][script_len[k]] = 0;
		}
		return;
	}
	tokenize (text);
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

void Cmd_ExecuteString (const char *text, cmd_source_t src)
{
	logf_ ("EXEC %d \"%s\" (%zu)\n", (int) src, text, strlen (text));
}

/* SVC_DirectConnect, the archive's, prints its password refusal through
 * this; nothing it calls past the refusal is reached here */
void Netchan_OutOfBandPrint (const netadr_t *adr, const char *format, ...)
{
	char	text[256];
	va_list	ap;

	va_start (ap, format);
	vsnprintf (text, sizeof (text), format, ap);
	va_end (ap);
	logf_ ("OOBPRINT %s \"%s\"\n", adr == &net_from ? "net_from" : "other", text);
}

/* common.c's, as the engine compiles it: the password tests call it */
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

/* the rest of what SVC_DirectConnect and SV_DropClient call, past the
 * password test: never reached */
static FUNC_NORETURN void unreached (const char *what)
{
	fprintf (stderr, "harness bug: %s reached\n", what);
	abort ();
}
qboolean NET_CompareAdr (const netadr_t *a, const netadr_t *b) { (void) a; (void) b; unreached ("NET_CompareAdr"); }
void Netchan_Setup (netchan_t *chan, const netadr_t *adr) { (void) chan; (void) adr; unreached ("Netchan_Setup"); }
void Cvar_SetValueQuick (cvar_t *var, const float value) { (void) var; (void) value; unreached ("Cvar_SetValueQuick"); }
edict_t *EDICT_NUM (int n) { (void) n; unreached ("EDICT_NUM"); }
void ED_ClearEdict (edict_t *e) { (void) e; unreached ("ED_ClearEdict"); }
void PR_ExecuteProgram (func_t fnum, const char *funcname) { (void) fnum; (void) funcname; unreached ("PR_ExecuteProgram"); }
const char *PR_GetString (int num) { (void) num; unreached ("PR_GetString"); }
void *Hunk_AllocName (int size, const char *name) { (void) size; (void) name; unreached ("Hunk_AllocName"); }

static char	adr_buf[64];

const char *NET_AdrToString (const netadr_t *a)
{
	logf_ ("ADRTOSTRING %s\n", a == &net_from ? "net_from" : "other");
	snprintf (adr_buf, sizeof (adr_buf), "%u.%u.%u.%u:%u", a->ip[0], a->ip[1], a->ip[2], a->ip[3], a->port);
	return adr_buf;
}

/* q_snprintf is the real common/qsnprint.c, wrapped (-Wl,--wrap=q_snprintf)
 * to log each call */
int __wrap_q_snprintf (char *str, size_t size, const char *format, ...)
{
	va_list	ap;
	int	ret;

	va_start (ap, format);
	ret = q_vsnprintf (str, size, format, ap);
	va_end (ap);
	logf_ ("SNPRINTF %zu \"%s\" -> %d \"%s\"\n", size, format, ret, size ? str : "");
	return ret;
}

static uint64_t fnv (const byte *p, size_t n)
{
	uint64_t	h = 1469598103934665603ull;
	size_t		i;

	for (i = 0; i < n; i++)
		h = (h ^ p[i]) * 1099511628211ull;
	return h;
}

static int	sends_echo[NSIDES];

void NET_SendPacket (int length, void *data, const netadr_t *to)
{
	const byte	*b = data;
	int		i;

	if (data == net_message.data)
		sends_echo[side]++;
	logf_ ("SEND %d to %s, %s, hash %016llx:", length, to == &net_from ? "net_from" : "other",
		data == net_message.data ? "net_message" : "own buffer",
		(unsigned long long) fnv (b, length > 0 ? (size_t) length : 0));
	for (i = 0; i < length && i < 80; i++)
		logf_ (" %02x", b[i]);
	logf_ ("\n");
}

/* --- the case ----------------------------------------------------------------- */

#define FAKE_PW1	"fake-rcon-pw"
#define FAKE_PW2	"not.a.real.password"

typedef struct
{
	int	is_checklog;
	byte	pkt[MSGBUF + 1];
	int	len;
	int	scripted;
	int	s_argc;
	char	s_argv[4][64];
	size_t	s_len[4];
	/* what the generator built, for the outcome counts */
	int	kind, g_badheader, g_short, g_longline, g_secondline, g_nul, g_stale, g_stale_full, g_full;
	int	g_quoted, g_comment, g_manyargs, g_fill, g_near_pw;
} op_t;

enum {
	K_PING, K_PINGCHAR, K_ACK, K_ECHO, K_STATUS, K_LOG, K_CONNECT, K_RCON, K_OTHER, K_EMPTY, K_NUM
};

typedef struct
{
	int		state, spectator, userid, old_frags;
	double		started;
	char		name[32];
	char		userinfo[MAX_INFO_STRING];
	float		ping[UPDATE_BACKUP];
} pclient_t;

static struct
{
	char		info[MAX_SERVERINFO_STRING];
	pclient_t	cl[MAX_CLIENTS];
	int		logsequence;
	double		logtime, realtime;
	sizebuf_t	log[2];
	byte		log_buf[2][MAX_DATAGRAM];
	int		fraglog;
	const char	*password;
	netadr_t	from;
	int		odd_times, nonfinite;
} proto;

static op_t	ops[MAXOPS];
static int	nops;
static byte	stale[MSGBUF + 1];
static FILE	*dummy_file = (FILE *) &proto;	/* compared with NULL only */

static void rand_str (char *out, int n, const char *alphabet)
{
	int	i, m = (int) strlen (alphabet);

	for (i = 0; i < n; i++)
		out[i] = alphabet[irand (m)];
	out[n] = 0;
}

static const char	printable[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-.\"\\/%";

static double gen_time (void)
{
	switch (irand (30))
	{
	case 0: return NAN;
	case 1: return INFINITY;
	case 2: return -INFINITY;
	case 3: return 1e300;
	default: return (double) irand (100000) + (double) irand (1000) / 1000.0;
	}
}

static void gen_value (char *out, size_t size)
{
	switch (irand (8))
	{
	case 0: snprintf (out, size, "%d", irand (14)); break;
	case 1: snprintf (out, size, "-%d", irand (300)); break;
	case 2: snprintf (out, size, "%u%u", rnd (), rnd ()); break;
	case 3: rand_str (out, irand (10), "abc12 "); break;
	case 4: out[0] = 0; break;
	default: snprintf (out, size, "%d", irand (256)); break;
	}
}

static void gen_client (pclient_t *c)
{
	char	v[3][32];
	int	k;
	static const char *const	skins[] = { "base", "", "a\"quote", "%s%n", "x" };

	memset (c, 0, sizeof (*c));
	switch (irand (12))
	{
	case 0: case 1: case 2: c->state = cs_free; break;
	case 3: c->state = cs_zombie; break;
	case 4: case 5: case 6: c->state = cs_connected; break;
	case 7: c->state = chance (50) ? 7 : -1; break;
	default: c->state = cs_spawned; break;
	}
	c->spectator = chance (75) ? 0 : chance (70) ? 1 : 2 + irand (5);
	c->userid = (int) rnd () % 3000;
	c->old_frags = chance (90) ? irand (200) - 20 : (int) rnd ();
	c->started = !proto.odd_times || chance (80) ? proto.realtime - (double) irand (40000) : gen_time ();
	if (!isfinite (c->started) || fabs (proto.realtime - c->started) > 2e9)
		proto.nonfinite = 1;
	rand_str (c->name, irand (31), printable);
	gen_value (v[0], sizeof (v[0]));
	gen_value (v[1], sizeof (v[1]));
	q_strlcpy (v[2], skins[irand (5)], sizeof (v[2]));
	c->userinfo[0] = 0;
	for (k = 0; k < 3; k++)
	{
		static const char *const	keys[] = { "topcolor", "bottomcolor", "skin" };
		char	pair[80];

		if (chance (12))
			continue;
		snprintf (pair, sizeof (pair), "\\%s\\%s", keys[k], v[k]);
		if (strlen (c->userinfo) + strlen (pair) < 150)
			q_strlcat (c->userinfo, pair, sizeof (c->userinfo));
	}
	if (chance (50))
		q_strlcat (c->userinfo, "\\name\\player", sizeof (c->userinfo));
	for (k = 0; k < UPDATE_BACKUP; k++)
		c->ping[k] = chance (70) ? (float) irand (400) / 1000.0f : chance (50) ? 0.0f : -1.0f;
}

static void gen_state (void)
{
	int	k, n;

	memset (&proto, 0, sizeof (proto));
	proto.odd_times = chance (15);
	proto.realtime = chance (95) ? 600.0 + (double) irand (200000) : gen_time ();
	if (!isfinite (proto.realtime))
		proto.nonfinite = 1;
	rand_str (proto.info, irand (200), printable);
	for (k = 0; k < MAX_CLIENTS; k++)
		gen_client (&proto.cl[k]);
	switch (irand (12))
	{
	case 0: proto.logsequence = INT_MAX; break;
	case 1: proto.logsequence = INT_MIN; break;
	case 2: proto.logsequence = chance (50) ? 0 : -1; break;
	case 3: proto.logsequence = (int) rnd (); break;
	default: proto.logsequence = 1 + irand (20); break;
	}
	switch (irand (6))
	{
	case 0: proto.logtime = gen_time (); break;
	case 1: proto.logtime = proto.realtime - 600.0; break;
	case 2: proto.logtime = proto.realtime - 600.0 - (chance (50) ? 1e-9 : 0.5); break;
	default: proto.logtime = proto.realtime - (double) irand (1200); break;
	}
	if (!isfinite (proto.logtime))
		proto.nonfinite = 1;
	for (k = 0; k < 2; k++)
	{
		proto.log[k].allowoverflow = true;
		proto.log[k].maxsize = MAX_DATAGRAM;
		switch (irand (8))
		{
		case 0: proto.log[k].cursize = 0; break;
		case 1: proto.log[k].cursize = 4096; break;
		case 2: proto.log[k].cursize = 4097 + irand (10); break;
		case 3: proto.log[k].cursize = -irand (5); break;
		default: proto.log[k].cursize = irand (MAX_DATAGRAM); break;
		}
		proto.log[k].overflowed = chance (10);
		/* the buffer: a string of some length; log_buf[0] is sometimes
		 * full with no NUL, and q_strlcat's strlen reads on into log_buf[1],
		 * which always has one (log_buf[1] is svs's last member) */
		n = chance (20) ? MAX_DATAGRAM - 1 : irand (chance (50) ? 40 : MAX_DATAGRAM);
		memset (proto.log_buf[k], 0, MAX_DATAGRAM);
		rand_str ((char *) proto.log_buf[k], n, printable);
		if (k == 0 && chance (8))
			memset (proto.log_buf[k], 'F', MAX_DATAGRAM);
	}
	proto.fraglog = chance (75);
	proto.from.ip[0] = 192;
	proto.from.ip[1] = 0;
	proto.from.ip[2] = 2;
	proto.from.ip[3] = (byte) (1 + irand (250));
	proto.from.port = (unsigned short) rnd ();
	switch (irand (5))
	{
	case 0: proto.password = ""; break;
	case 1: proto.password = FAKE_PW2; break;
	default: proto.password = FAKE_PW1; break;
	}
}

/* --- packets ------------------------------------------------------------------ */

static void put (op_t *op, const char *s)
{
	size_t	n = strlen (s);

	if (op->len + (int) n > MSGBUF)
		n = (size_t) (MSGBUF - op->len);
	memcpy (op->pkt + op->len, s, n);
	op->len += (int) n;
}

static void put_byte (op_t *op, byte b)
{
	if (op->len < MSGBUF)
		op->pkt[op->len++] = b;
}

/* a connect packet's words stay under 512 bytes: see the header */
static int	connect_words;

/* one argument: a word, a quoted string, a comment, a long word */
static void put_arg (op_t *op)
{
	char	w[1200];
	int	n;

	put (op, chance (90) ? " " : chance (50) ? "\t" : "  ");
	switch (irand (14))
	{
	case 0:
		rand_str (w, irand (20), "ab \t;x/");
		put (op, "\"");
		put (op, w);
		if (chance (80))
			put (op, "\"");
		op->g_quoted = 1;
		return;
	case 1:
		put (op, chance (50) ? "// a comment" : "/* c */ word");
		op->g_comment = 1;
		return;
	case 2:
		n = 200 + irand (1000);
		rand_str (w, connect_words && n > 511 ? 511 : n, "abcdefgh0123");
		put (op, w);
		op->g_fill = 1;
		return;
	default:
		rand_str (w, 1 + irand (12), "abcdefghijklmnop0123456789.;");
		put (op, w);
		return;
	}
}

static void put_args (op_t *op, int n)
{
	int	k;

	for (k = 0; k < n; k++)
		put_arg (op);
}

static void gen_packet (op_t *op)
{
	char	w[64];
	int	k;

	op->len = 0;
	if (chance (93))
		put (op, "\xff\xff\xff\xff");
	else
	{
		for (k = 0; k < 4; k++)
			put_byte (op, (byte) rnd ());
		op->g_badheader = 1;
	}
	if (chance (3))
	{
		/* a packet of 0 to 4 bytes */
		op->len = irand (5);
		op->g_short = 1;
		op->kind = K_EMPTY;
		goto tail;
	}
	if (chance (3))
		put (op, chance (50) ? " " : "\t ");

	op->kind = irand (K_NUM);
	switch (op->kind)
	{
	case K_PING:
		put (op, chance (85) ? "ping" : chance (50) ? "\"ping\"" : chance (50) ? "pingx" : "PING");
		if (chance (30))
			put_args (op, 1 + irand (3));
		break;
	case K_PINGCHAR:
		put (op, chance (60) ? "k" : chance (50) ? "kk" : "k\"\"");
		if (chance (40))
			put_args (op, 1 + irand (2));
		break;
	case K_ACK:
		put (op, chance (60) ? "l" : chance (50) ? "lx" : "l\"x\"");
		if (chance (40))
			put_args (op, 1 + irand (2));
		break;
	case K_ECHO:
		put (op, chance (40) ? "g" : chance (50) ? "getinfo" : "g\"x y\"");
		if (chance (40))
			put_args (op, 1 + irand (4));
		break;
	case K_STATUS:
		put (op, chance (85) ? "status" : chance (50) ? "statusx" : "Status");
		if (chance (30))
			put_args (op, 1 + irand (3));
		break;
	case K_LOG:
		put (op, chance (90) ? "log" : "logs");
		switch (irand (5))
		{
		case 0:
			break;
		case 1: case 2:
			/* the sequence the server would NACK, or near it */
			snprintf (w, sizeof (w), " %d", proto.logsequence - 1 + (chance (60) ? 0 : irand (3) - 1));
			put (op, w);
			break;
		case 3:
			snprintf (w, sizeof (w), " %s", chance (50) ? "junk" : "-1");
			put (op, w);
			break;
		default:
			snprintf (w, sizeof (w), " %d", proto.logsequence - 1);
			put (op, w);
			put_args (op, 1 + irand (2));
			break;
		}
		break;
	case K_CONNECT:
		put (op, chance (90) ? "connect" : "connectx");
		connect_words = 1;
		put_args (op, irand (5));
		connect_words = 0;
		break;
	case K_RCON:
		put (op, chance (95) ? "rcon" : "rconx");
		switch (irand (8))
		{
		case 0:
			break;
		case 1:
			put (op, " wrong-fake-pw");
			break;
		case 2:
			put (op, " \"");
			put (op, proto.password);
			put (op, "\"");
			break;
		case 3:
			/* the password less its last character, or with one more */
			snprintf (w, sizeof (w), " %s", proto.password[0] ? proto.password : FAKE_PW1);
			if (chance (50))
				w[strlen (w) - 1] = 0;
			else
				q_strlcat (w, "x", sizeof (w));
			put (op, w);
			op->g_near_pw = 1;
			break;
		default:
			put (op, " ");
			put (op, proto.password[0] ? proto.password : FAKE_PW1);
			break;
		}
		k = chance (10) ? 60 + irand (40) : irand (6);
		if (k >= 60)
			op->g_manyargs = 1;
		put_args (op, k);
		break;
	case K_OTHER:
		rand_str (w, 1 + irand (10), "abcdefghijmnopqrstuvwxyz0123456789");
		put (op, w);
		if (chance (40))
			put_args (op, 1 + irand (3));
		break;
	default:
		/* nothing, blanks, a comment, a lone quote pair */
		put (op, chance (25) ? "" : chance (33) ? "   " : chance (50) ? "// only a comment" : "\"\"");
		break;
	}

	if (chance (2))
	{
		/* a line past MSG_ReadStringLine's 2047 bytes */
		char	big[2600];

		rand_str (big, 2048 + irand (500), "abcd ");
		put (op, " ");
		put (op, big);
		op->g_longline = 1;
	}
	if (chance (10))
	{
		put_byte (op, '\n');
		put (op, chance (50) ? "status" : "rcon " FAKE_PW1 " quit");
		op->g_secondline = 1;
	}
	if (chance (5))
	{
		put_byte (op, 0);
		put (op, "after a nul");
		op->g_nul = 1;
	}
	if (chance (2) && op->kind != K_CONNECT)
	{
		/* the whole buffer, MAX_UDP_PACKET bytes */
		while (op->len < MSGBUF)
			put_byte (op, (byte) ('a' + irand (20)));
		op->g_full = 1;
	}
tail:
	/* past the end: zeros, stale bytes and then a NUL, or stale bytes to the
	 * end of the buffer, where msgbuf's extra byte stops a reader */
	memset (stale, 0, sizeof (stale));
	switch (irand (4))
	{
	case 0:
		for (k = op->len; k < MSGBUF; k++)
			stale[k] = (byte) (1 + irand (255));
		op->g_stale = op->g_stale_full = op->len < MSGBUF;
		break;
	case 1:
		for (k = op->len; k < op->len + 1 + irand (300) && k < MSGBUF; k++)
			stale[k] = (byte) ('A' + irand (26));
		op->g_stale = op->len < MSGBUF;
		break;
	default:
		break;
	}
	memcpy (op->pkt + op->len, stale + op->len, (size_t) (MSGBUF - op->len));
	op->pkt[MSGBUF] = 0;
}

/* an argv the engine's tokenizer cannot make, for the checks on the first
 * token's bytes */
static void gen_script (op_t *op)
{
	static const char *const	firsts[] = {
		"k\n", "l\n", "k\nx", "l\nx", "k", "l", "g\n", "", "\x80", "\xe7", "\xeb", "\xec",
		"ping\n", "status\n", "rcon\n", "log\n", "connect\n", "\n"
	};
	int	k, n;

	op->scripted = 1;
	n = irand ((int) (sizeof (firsts) / sizeof (firsts[0])));
	op->s_argc = chance (10) ? 0 : 1 + irand (4);
	for (k = 0; k < op->s_argc && k < 4; k++)
	{
		if (k == 0)
			q_strlcpy (op->s_argv[0], firsts[n], sizeof (op->s_argv[0]));
		else
			q_strlcpy (op->s_argv[k], k == 1 ? proto.password : "arg", sizeof (op->s_argv[k]));
		op->s_len[k] = strlen (op->s_argv[k]);
	}
}

static void gen_ops (void)
{
	int	k;

	nops = 1 + irand (MAXOPS);
	for (k = 0; k < nops; k++)
	{
		op_t	*op = &ops[k];

		memset (op, 0, offsetof (op_t, pkt));
		memset (&op->scripted, 0, sizeof (*op) - offsetof (op_t, scripted));
		op->is_checklog = chance (25);
		if (op->is_checklog)
			continue;
		gen_packet (op);
		if (chance (5))
			gen_script (op);
	}
}

/* --- one side ------------------------------------------------------------------ */

static void seed_svs (void)
{
	int	k, j;

	memcpy (svs.info, proto.info, sizeof (svs.info));
	for (k = 0; k < MAX_CLIENTS; k++)
	{
		client_t	*cl = &svs.clients[k];
		pclient_t	*p = &proto.cl[k];

		cl->state = p->state;
		cl->spectator = p->spectator;
		cl->userid = p->userid;
		cl->old_frags = p->old_frags;
		cl->connection_started = p->started;
		memcpy (cl->name, p->name, sizeof (cl->name));
		memcpy (cl->userinfo, p->userinfo, sizeof (cl->userinfo));
		for (j = 0; j < UPDATE_BACKUP; j++)
			cl->frames[j].ping_time = p->ping[j];
	}
	svs.logsequence = proto.logsequence;
	svs.logtime = proto.logtime;
	for (k = 0; k < 2; k++)
	{
		svs.log[k] = proto.log[k];
		svs.log[k].data = svs.log_buf[k];
		memcpy (svs.log_buf[k], proto.log_buf[k], MAX_DATAGRAM);
	}
	realtime = proto.realtime;
	sv_fraglogfile = proto.fraglog ? dummy_file : NULL;
}

static int	untouched[NSIDES];
static int	svs_checked;
static server_static_t	svs_before;

/* the fraglog fields SV_CheckLog writes, zeroed for the whole-svs check */
static void clear_log_fields (server_static_t *s)
{
	s->logsequence = 0;
	s->logtime = 0;
	memset (s->log, 0, sizeof (s->log));
}

static void run_side (int s, int check_svs)
{
	side_t		*sd = &sides[s];
	netadr_t	from;
	int		k, ok = 1;

	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	sends_echo[s] = 0;
	redirected = 0;
	seed_svs ();
	sd->rcon->string = (char *) proto.password;
	from = proto.from;
	net_from = from;
	if (check_svs)
	{
		memcpy (&svs_before, &svs, sizeof (svs));
		clear_log_fields (&svs_before);
	}

	for (k = 0; k < nops; k++)
	{
		op_t		*op = &ops[k];
		uint64_t	bits;

		if (op->is_checklog)
		{
			logf_ ("-- SV_CheckLog\n");
			sd->checklog ();
		}
		else
		{
			memcpy (msgbuf, op->pkt, sizeof (msgbuf));
			memset (&net_message, 0, sizeof (net_message));
			net_message.data = msgbuf;
			net_message.maxsize = MSGBUF;
			net_message.cursize = op->len;
			msg_readcount = 12345;
			msg_badread = 77;
			script_pending = op->scripted;
			if (op->scripted)
			{
				int	j;

				script_argc = op->s_argc;
				for (j = 0; j < op->s_argc; j++)
				{
					memcpy (script_argv[j], op->s_argv[j], sizeof (script_argv[j]));
					script_len[j] = op->s_len[j];
				}
			}
			logf_ ("-- packet %d bytes\n", op->len);
			sd->packet ();
			logf_ ("msg_readcount %d, msg_badread %d\n", msg_readcount, msg_badread);
			if (memcmp (msgbuf, op->pkt, sizeof (msgbuf)) || net_message.data != msgbuf
			 || net_message.maxsize != MSGBUF || net_message.cursize != op->len
			 || net_message.allowoverflow || net_message.overflowed || net_message.name)
				ok = 0;
		}
		if (redirected)
			logf_ ("REDIRECT LEFT OPEN\n");
		redirected = 0;
		memcpy (&bits, &svs.logtime, sizeof (bits));
		logf_ ("log seq %d time %016llx, %d/%d/%d/%d %d/%d/%d/%d\n", svs.logsequence,
			(unsigned long long) bits,
			svs.log[0].cursize, svs.log[0].maxsize, svs.log[0].allowoverflow, svs.log[0].overflowed,
			svs.log[1].cursize, svs.log[1].maxsize, svs.log[1].allowoverflow, svs.log[1].overflowed);
		if (svs.log[0].data != svs.log_buf[0] || svs.log[1].data != svs.log_buf[1])
			ok = 0;
	}

	/* nothing else written */
	if (memcmp (&net_from, &from, sizeof (from)) || sd->rcon->string != proto.password
	 || memcmp (&realtime, &proto.realtime, sizeof (realtime))
	 || memcmp (svs.info, proto.info, sizeof (svs.info))
	 || memcmp (svs.log_buf, proto.log_buf, sizeof (svs.log_buf))
	 || (sv_fraglogfile != NULL) != proto.fraglog)
		ok = 0;
	for (k = 0; k < MAX_CLIENTS && ok; k++)
	{
		client_t	*cl = &svs.clients[k];
		pclient_t	*p = &proto.cl[k];

		if (cl->state != p->state || cl->spectator != p->spectator || cl->userid != p->userid
		 || cl->old_frags != p->old_frags || memcmp (&cl->connection_started, &p->started, sizeof (double))
		 || memcmp (cl->name, p->name, sizeof (cl->name)) || memcmp (cl->userinfo, p->userinfo, sizeof (cl->userinfo)))
			ok = 0;
	}
	if (check_svs)
	{
		static server_static_t	after;

		memcpy (&after, &svs, sizeof (svs));
		clear_log_fields (&after);
		if (memcmp (&after, &svs_before, sizeof (svs)))
			ok = 0;
	}
	untouched[s] = ok;
}

static int same_side (int a, int b)
{
	return loglen[a] == loglen[b] && !memcmp (logs[a], logs[b], loglen[a]) && untouched[a] && untouched[b];
}

/* --- outcomes ------------------------------------------------------------------- */

enum {
	O_CASES, O_PACKETS, O_CHECKLOG,
	O_CL_SWAP_HIGH, O_CL_SWAP_TIME, O_CL_NOSWAP_EMPTY, O_CL_NOSWAP_RECENT, O_CL_WRAP,
	O_PING, O_PING_WORD, O_PING_CHAR, O_ACK, O_ECHO, O_ECHO_FULL,
	O_STATUS, O_STATUS_ROWS,
	O_LOG_NACK_SEQ, O_LOG_NACK_NOFILE, O_LOG_SENT, O_LOG_TRUNC, O_LOG_SPILL, O_LOG_NOARG,
	O_CONNECT,
	O_RCON_GOOD, O_RCON_BAD, O_RCON_NEAR, O_RCON_NOPW, O_RCON_FILL, O_RCON_MANY, O_RCON_STALE, O_RCON_STALE_FULL,
	O_BAD, O_BAD_EMPTY, O_SECONDLINE, O_LONGLINE, O_BADHEADER, O_SHORT, O_NUL, O_QUOTED, O_COMMENT,
	O_SCRIPTED, O_SCRIPT_NL,
	O_NUM
};
static const char *const	outcome_names[O_NUM] = {
	"cases", "packets", "checklog",
	"cl_swap_high", "cl_swap_time", "cl_noswap_empty", "cl_noswap_recent", "cl_wrap",
	"ping", "ping_word", "ping_char", "ack", "echo", "echo_full",
	"status", "status_rows",
	"log_nack_seq", "log_nack_nofile", "log_sent", "log_trunc", "log_spill", "log_noarg",
	"connect",
	"rcon_good", "rcon_bad", "rcon_near", "rcon_nopw", "rcon_fill", "rcon_many", "rcon_stale", "rcon_stale_full",
	"bad", "bad_empty", "secondline", "longline", "badheader", "short", "nul", "quoted", "comment",
	"scripted", "script_nl",
};
static long	outcomes[O_NUM];

/* the C side's log, one operation at a time: what it held */
static void tally (void)
{
	const char	*p = logs[SIDE_C];
	int		k;

	outcomes[O_CASES]++;
	for (k = 0; k < nops; k++)
	{
		op_t		*op = &ops[k];
		const char	*end;
		char		save;
		char		head[32];

		snprintf (head, sizeof (head), "-- %s", op->is_checklog ? "SV_CheckLog" : "packet");
		p = strstr (p, head);
		if (!p)
			return;
		end = strstr (p + 3, "\n-- ");
		end = end ? end + 1 : p + strlen (p);
		save = *end;
		*(char *) end = 0;

		if (op->is_checklog)
		{
			outcomes[O_CHECKLOG]++;
			outcomes[O_CL_WRAP] += strstr (p, "sequence -2147483648") != NULL;
		}
		else
		{
			outcomes[O_PACKETS]++;
			outcomes[O_SECONDLINE] += op->g_secondline;
			outcomes[O_LONGLINE] += op->g_longline;
			outcomes[O_BADHEADER] += op->g_badheader;
			outcomes[O_SHORT] += op->g_short;
			outcomes[O_NUL] += op->g_nul;
			outcomes[O_QUOTED] += op->g_quoted;
			outcomes[O_COMMENT] += op->g_comment;
			outcomes[O_SCRIPTED] += op->scripted;
			outcomes[O_SCRIPT_NL] += op->scripted && op->s_argc && op->s_len[0] >= 2 && op->s_argv[0][1] == '\n';
			if (strstr (p, "SEND 1 to") && (strstr (p, ": 6c\n")))
			{
				outcomes[O_PING]++;
				outcomes[op->kind == K_PING ? O_PING_WORD : O_PING_CHAR]++;
			}
			else if (strstr (p, "A2A_ACK from"))
				outcomes[O_ACK]++;
			else if (strstr (p, "net_message, hash"))
			{
				outcomes[O_ECHO]++;
				outcomes[O_ECHO_FULL] += op->g_full;
			}
			else if (strstr (p, "TOKENIZE \"status\""))
			{
				const char	*q = p;
				int		lines = 0;

				outcomes[O_STATUS]++;
				while ((q = strstr (q, "(redirected): ")))
				{
					lines++;
					q++;
				}
				/* the first is svs.info */
				outcomes[O_STATUS_ROWS] += lines - 1;
			}
			else if (strstr (p, "SEND 1 to") && strstr (p, ": 6d\n"))
				outcomes[proto.fraglog ? O_LOG_NACK_SEQ : O_LOG_NACK_NOFILE]++;
			else if (strstr (p, "sending log"))
			{
				const char	*n = strstr (p, "sending log ");

				outcomes[O_LOG_SENT]++;
				/* log_buf[0] with no NUL, read on into log_buf[1] */
				outcomes[O_LOG_SPILL] += proto.log_buf[0][MAX_DATAGRAM - 1] != 0
					&& !(atoi (n + strlen ("sending log ")) & 1);
				outcomes[O_LOG_TRUNC] += strstr (p, "SEND 1464 ") != NULL;
				outcomes[O_LOG_NOARG] += strstr (p, "ARGV 1") == NULL;
			}
			else if (strstr (p, "OOBPRINT net_from"))
				outcomes[O_CONNECT]++;
			else if (strstr (p, "Bad rcon_password"))
			{
				outcomes[proto.password[0] ? O_RCON_BAD : O_RCON_NOPW]++;
				outcomes[O_RCON_NEAR] += proto.password[0] && op->g_near_pw && !op->scripted;
				outcomes[O_RCON_STALE] += op->g_stale;
				outcomes[O_RCON_STALE_FULL] += op->g_stale_full;
			}
			else if (strstr (p, "Rcon from"))
			{
				const char	*e = strstr (p, "EXEC 1");

				outcomes[O_RCON_GOOD]++;
				outcomes[O_RCON_FILL] += e && strstr (e, "(1023)\n") != NULL;
				outcomes[O_RCON_MANY] += op->g_manyargs;
				outcomes[O_RCON_STALE] += op->g_stale;
				outcomes[O_RCON_STALE_FULL] += op->g_stale_full;
			}
			else if (strstr (p, "bad connectionless packet"))
			{
				outcomes[O_BAD]++;
				outcomes[O_BAD_EMPTY] += strstr (p, ":\n\n|\n") != NULL;
			}
		}
		*(char *) end = save;
		p = end;
	}
}

/* which way each SV_CheckLog call went, replayed from proto over the
 * operations (packets do not touch the fraglog) */
static void tally_checklog (void)
{
	int	k, seq = proto.logsequence, cs[2] = { proto.log[0].cursize, proto.log[1].cursize };
	double	lt = proto.logtime;

	for (k = 0; k < nops; k++)
	{
		int	cur;

		if (!ops[k].is_checklog)
			continue;
		cur = cs[seq & 1];
		if (cur > 4096 || (proto.realtime - lt > 600 && cur))
		{
			outcomes[cur > 4096 ? O_CL_SWAP_HIGH : O_CL_SWAP_TIME]++;
			lt = proto.realtime;
			seq = (int) ((unsigned) seq + 1);
			cs[seq & 1] = 0;
		}
		else
			outcomes[cur ? O_CL_NOSWAP_RECENT : O_CL_NOSWAP_EMPTY]++;
	}
}

/* --- main --------------------------------------------------------------------- */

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
	printf ("    C    \"%.700s\"\n    Rust \"%.700s\"\n", logs[SIDE_C] + at, logs[SIDE_RUST] + at);
}

#ifdef VM_CALLBACKS
#include "sv_main_hw/tests/vm_fault.h"
extern int SV_TryConnectionlessPacket (void);

int Cmd_TryExecuteString (const char *text, cmd_source_t src)
{
	Cmd_ExecuteString (text, src);
	if (fault_target && (strcmp (text, "map demo1 ") || src != src_command))
		abort ();
	return fault_at ("rcon map", loglen[side]);
}

int PR_TryExecuteProgram (func_t fnum, const char *name)
{
	unreached ("PR_TryExecuteProgram");
}

static void check_failures (void)
{
	static const char packet[] = "\xff\xff\xff\xffrcon fake-rcon-pw map demo1\n";
	side = SIDE_RUST;
	loglen[side] = redirected = script_pending = 0;
	rcon_password.string = (char *) FAKE_PW1;
	memcpy (msgbuf, packet, sizeof packet);
	net_message = (sizebuf_t) { .data = msgbuf, .maxsize = MSGBUF, .cursize = sizeof packet };
	fault_target = "rcon map";
	int status = SV_TryConnectionlessPacket ();
	check_cancelled (status, loglen[side]);
}
#endif

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm = 0, fm_finite = 0, nonfinite_cases = 0;
	int	j;
	const sv_main_hw_facts_t	*h = &SvMainHw_TargetFacts;

	sides[SIDE_C] = (side_t) { c_SV_ConnectionlessPacket, c_SV_CheckLog, c_RconPassword () };
	sides[SIDE_F] = (side_t) { f_SV_ConnectionlessPacket, f_SV_CheckLog, f_RconPassword () };
	sides[SIDE_RUST] = (side_t) { SV_ConnectionlessPacket, SV_CheckLog, &rcon_password };

	if (h->client_spectator != offsetof (client_t, spectator)
	 || h->svs_info != offsetof (server_static_t, info)
	 || h->svs_logsequence != offsetof (server_static_t, logsequence)
	 || h->svs_logtime != offsetof (server_static_t, logtime)
	 || h->svs_log != offsetof (server_static_t, log)
	 || h->svs_log_buf != offsetof (server_static_t, log_buf)
	 || h->sizebuf_size != sizeof (sizebuf_t) || h->log_buf_size != sizeof (svs.log_buf[0])
	 || h->cs_connected != cs_connected || h->print_devel != _PRINT_DEVEL
	 || h->rd_packet != RD_PACKET || h->src_command != src_command
	 || h->a2a_ping != A2A_PING || h->a2a_ack != A2A_ACK || h->a2a_nack != A2A_NACK
	 || h->a2s_echo != A2S_ECHO || h->max_datagram != MAX_DATAGRAM
	 || MAX_DATAGRAM + 64 > 4096	/* sv_main_hw.rs's LOG_DATA */
	 || c_LogHighwater () != 4096 || c_LogFlush () != 600 || f_LogHighwater () != 4096 || f_LogFlush () != 600
	 || SvMainHw_Svs () != (unsigned char *) &svs || SvMainHw_NetMessage () != &net_message)
	{
		printf ("sv_main_hw differential harness (h3): FAIL, the facts table does not match the headers and the C\n");
		return 1;
	}
	/* the cvar as the C declares it, before registration */
	if (strcmp (rcon_password.name, c_RconPassword ()->name) || strcmp (rcon_password.string, c_RconPassword ()->string)
	 || rcon_password.flags != c_RconPassword ()->flags || rcon_password.value != c_RconPassword ()->value
	 || rcon_password.integer != c_RconPassword ()->integer || rcon_password.callback || rcon_password.next
	 || rcon_password.default_string)
	{
		printf ("sv_main_hw differential harness (h3): FAIL, rcon_password is not the C's {\"rcon_password\", \"\", CVAR_NONE}\n");
		return 1;
	}
	printf ("layouts: client_t, server_static_t, sizebuf_t, the facts table, the log constants and the rcon_password cvar agree\n");
	/* every connect stops at the password test: see the header */
	password.string = (char *) "\\h3-fake";
	spectator_password.string = (char *) "\\h3-fake";

#ifdef VM_CALLBACKS
	check_failures ();
#endif
	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		int	check_svs = i % 997 == 0;

		rng = 0x3c6ef372fe94f82bull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		gen_state ();
		gen_ops ();
		nonfinite_cases += proto.nonfinite;

		run_side (SIDE_C, check_svs);
		run_side (SIDE_F, check_svs);
		run_side (SIDE_RUST, check_svs);
		svs_checked += check_svs;

		if (!same_side (SIDE_C, SIDE_RUST))
		{
			char	what[200];

			if (!untouched[SIDE_C] || !untouched[SIDE_RUST])
				snprintf (what, sizeof (what), "state the calls must not write: C %s, Rust %s",
					untouched[SIDE_C] ? "untouched" : "written", untouched[SIDE_RUST] ? "untouched" : "written");
			else
				snprintf (what, sizeof (what), "the call log");
			mismatch (i, what);
		}
		else
		{
			tally ();
			tally_checklog ();
		}

		if (!same_side (SIDE_C, SIDE_F))
		{
			fm++;
			fm_finite += !proto.nonfinite;
			if (getenv ("HARNESS_DIAG") && fm <= 4)
				printf ("DIAG case #%ld: the -ffast-math C differs (%s inputs)\n", i,
					proto.nonfinite ? "non-finite or out-of-range" : "finite");
		}

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("whole svs compared in %d cases\n", svs_checked);
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases, %ld of them with every time finite and in range (%ld cases had a NaN, an infinity or a difference past the int range)\n",
		fm, i, fm_finite, nonfinite_cases);

	if (mismatches)
	{
		printf ("sv_main_hw differential harness (h3): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_main_hw differential harness (h3): PASS (%ld cases, byte for byte: every tokenizing, Cmd_Argc, Cmd_Argv and Cmd_ExecuteString call, every redirect, console line and packet sent, SVC_DirectConnect's password refusal (the token it reads, its console line and its out-of-band print), the fraglog fields and the read cursor after each call, and the server state the calls must not write)\n", i);
	return 0;
}
