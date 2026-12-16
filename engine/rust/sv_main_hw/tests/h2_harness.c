/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * h2_harness.c -- engine/rust/src/sv_main_hw.rs against the C original of
 * HexenWorld's packet filtering (sv_main.c's StringToFilter, SV_AddIP_f,
 * SV_RemoveIP_f, SV_ListIP_f, SV_WriteIP_f, SV_SendBan, SV_FilterPacket, the
 * filter list and the filterban cvar, #469 slice H2), in one binary.
 *
 * run_h2_harness.sh builds this with hwsv's headers and defines (-DH2W
 * -DSERVERONLY), with the real engine/rust/sv_main_hw_target.c compiled in,
 * and links the C original twice through c_ref_h2.c: c_*, built as plain
 * IEEE C, which the Rust must match byte for byte, and f_*, built with the
 * engine's -O2 -ffast-math, whose differences from c_* are counted and
 * printed; there is no float arithmetic here, so run_h2_harness.sh requires
 * the count to be 0.  Each copy has its own filter list and cvar, as the C's
 * are static; the Rust's are reached through its three test hooks and the
 * exported filterban.
 *
 * Each case, from one seed: a filter list (empty, short, or within a few of
 * the 1024 limit or at it, with free 0xffffffff slots and stale entries
 * past the count, as addip and removeip leave them), a filterban integer
 * (1, 0, or another int), and up to ten operations in a row: addip and
 * removeip with an address built to hit every way StringToFilter reads one
 * (one to four groups and more, every separator, leading zeros, groups of
 * 256 and up, past the int range, of 100 to 127 digits, the bad starts, an
 * address read back from a filter in the list so removeip finds it, and
 * 255.255.255.255), listip, writeip (Sys_fopen failing in some), and
 * SV_FilterPacket and SV_SendBan for a sender built to match a filter, a
 * free slot, or nothing.  The same list, cvar and operations go to each
 * side.
 *
 * Compared byte for byte, C against Rust: every console line with its flags,
 * every Cmd_Argv, FS_MakePath, Sys_fopen, fclose and NET_SendPacket call in
 * order with their arguments (the packet's bytes, whether it went to
 * net_from, the address), the file writeip wrote, SV_FilterPacket's int,
 * after each operation the count and a hash of every slot it could have
 * touched, and at the end of the case all 1024 slots, the count, the cvar's
 * integer, and net_from untouched.
 *
 * Groups of 128 digits or more overflow the C's num[128] (undefined; see
 * sv_main_hw.rs, DEPARTURE (H2)), so only the Rust is given those, in a
 * twentieth of the cases: the C sides get the same address with that group
 * written as the decimal of atoi's low byte, which every in-bounds reading
 * of the group gives, and the Rust's console text is compared with the long
 * group written the same way.
 */

#include "quakedef.h"
#include "sv_main_hw_target.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
	unsigned int	mask, compare;
} filt_t;

/* the C original, twice (c_ref_h2.c) */
#define REF_DECLS(p) \
	void p##SV_AddIP_f (void); \
	void p##SV_RemoveIP_f (void); \
	void p##SV_ListIP_f (void); \
	void p##SV_WriteIP_f (void); \
	void p##SV_SendBan (void); \
	qboolean p##SV_FilterPacket (void); \
	unsigned int *p##IpFilters (void); \
	int *p##NumIpFilters (void); \
	cvar_t *p##Filterban (void); \
	int p##MaxIpFilters (void); \
	size_t p##IpFilterSize (void);
REF_DECLS(c_)
REF_DECLS(f_)

/* the Rust */
void SV_AddIP_f (void);
void SV_RemoveIP_f (void);
void SV_ListIP_f (void);
void SV_WriteIP_f (void);
void SV_SendBan (void);
qboolean SV_FilterPacket (void);
extern cvar_t	filterban;
filt_t *SvMainHw_TestIpFilters (void);
int *SvMainHw_TestNumIpFilters (void);
int SvMainHw_TestMaxIpFilters (void);

/* the engine's storage: net_from, and what sv_main_hw_target.c reads for
 * slice H1, which none of these calls touches */
netadr_t	net_from;
/* and what it hands slice H3, which none of these calls touches either */
sizebuf_t	net_message;
FILE		*sv_fraglogfile;
/* and SpectatorDisconnect, which it reads for slice H4a */
func_t		SpectatorDisconnect;
/* and sv_protocol, sv_highchars, maxclients and maxspectators, which it
 * reads for slice H4b */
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
server_t	sv;
server_static_t	svs;
sv_globals_t	sv_globals;
double		realtime;
cvar_t		dmMode = {"dmmode", "0", CVAR_SERVERINFO};
cvar_t		timelimit = {"timelimit", "0", CVAR_SERVERINFO};
cvar_t		fraglimit = {"fraglimit", "0", CVAR_SERVERINFO};

#define NFILT		1024
#define MAXOPS		10
#define ARGMAX		1024
#define LOGMAX		(1 << 20)
#define USERDIR_NAME	"userdir/hw/listip.cfg"

enum { SIDE_C, SIDE_F, SIDE_RUST, NSIDES };

typedef struct
{
	void		(*add) (void), (*remove) (void), (*list) (void), (*write) (void), (*sendban) (void);
	qboolean	(*filter) (void);
	filt_t		*filters;
	int		*count;
	cvar_t		*ban;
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
	char	buf[4096];
	int	n = vsnprintf (buf, sizeof (buf), fmt, ap);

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

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list	ap;

	logf_ ("CON %u: ", flags);
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
	logf_ ("|\n");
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

static char	cur_arg[ARGMAX];

const char *Cmd_Argv (int arg)
{
	logf_ ("ARGV %d\n", arg);
	return arg == 1 ? cur_arg : "";
}

static char	userdir_name[] = USERDIR_NAME;

char *FS_MakePath (int base, int *error, const char *path)
{
	logf_ ("MAKEPATH %d %s %s\n", base, error ? "error" : "NULL", path);
	return userdir_name;
}

static int	fopen_fails;
static FILE	*open_file;
static char	*mem_buf;
static size_t	mem_size;

FILE *Sys_fopen (const char *path, const char *mode)
{
	logf_ ("FOPEN %s %s %s\n", path == userdir_name ? "name" : "other", path, mode);
	if (fopen_fails)
		return NULL;
	if (open_file)
	{
		fprintf (stderr, "harness bug: a second file open\n");
		abort ();
	}
	open_file = open_memstream (&mem_buf, &mem_size);
	if (!open_file)
	{
		perror ("open_memstream");
		abort ();
	}
	return open_file;
}

int __real_fclose (FILE *f);
int __wrap_fclose (FILE *f)
{
	int	r;

	if (!f || f != open_file)
	{
		logf_ ("FCLOSE other\n");
		return __real_fclose (f);
	}
	r = __real_fclose (f);
	open_file = NULL;
	logf_ ("FCLOSE %d, %zu bytes:\n", r, mem_size);
	log_raw (mem_buf, mem_size);
	logf_ ("<EOF>\n");
	free (mem_buf);
	mem_buf = NULL;
	mem_size = 0;
	return r;
}

static int	sends[NSIDES];

void NET_SendPacket (int length, void *data, const netadr_t *to)
{
	const byte	*b = data;
	int		i;

	sends[side]++;
	logf_ ("SEND %d to %s %u.%u.%u.%u:%u/%u:", length, to == &net_from ? "net_from" : "other",
		to->ip[0], to->ip[1], to->ip[2], to->ip[3], to->port, to->pad);
	for (i = 0; i < length && i < 64; i++)
		logf_ (" %02x", b[i]);
	logf_ ("\n");
}

/* --- the case ----------------------------------------------------------------- */

enum { OP_ADD, OP_REMOVE, OP_LIST, OP_WRITE, OP_FILTER, OP_SENDBAN };
static const char *const	op_names[] = { "addip", "removeip", "listip", "writeip", "filter", "sendban" };

typedef struct
{
	int		type;
	char		arg_c[ARGMAX];	/* the address the C sides get */
	char		arg_r[ARGMAX];	/* the Rust's: the same, or with a long group */
	char		long_run[ARGMAX], short_run[8];
	netadr_t	from;
	int		fopen_fails;
	/* what the generator put in the address, for the outcome counts */
	int		g_sep_other, g_trailing, g_wrap, g_huge, g_group127, g_group100, g_lead0, g_zero, g_long;
	int		g_bad_empty, g_bad_start, g_bad_after, g_from_entry, g_all255;
} op_t;

static filt_t	proto[NFILT];
static int	proto_count, proto_ban;
static op_t	ops[MAXOPS];
static int	nops;
static int	big_state;

static filt_t	final_list[NSIDES][NFILT];
static int	final_count[NSIDES], final_ban[NSIDES];
static int	from_changed[NSIDES];

/* a filter as StringToFilter makes one: each byte 0 with a 0 mask byte, or
 * not 0 with a 255 one */
static filt_t gen_filter (void)
{
	filt_t	f;
	byte	b[4], m[4];
	int	j;

	for (j = 0; j < 4; j++)
	{
		b[j] = chance (30) ? 0 : (byte) (1 + irand (255));
		if (chance (5))
			b[j] = 255;
		m[j] = b[j] ? 255 : 0;
	}
	memcpy (&f.mask, m, 4);
	memcpy (&f.compare, b, 4);
	return f;
}

static void gen_state (void)
{
	int	k, n;

	memset (proto, 0, sizeof (proto));
	big_state = chance (8);
	if (big_state)
		n = chance (40) ? NFILT : NFILT - irand (6);
	else if (chance (75))
		n = irand (13);
	else
		n = 13 + irand (52);
	proto_count = n;
	for (k = 0; k < n; k++)
	{
		proto[k] = gen_filter ();
		/* a free slot: a refused addip's, keeping whatever mask it had */
		if (!(big_state && n == NFILT && chance (50)) && chance (big_state ? 1 : 12))
			proto[k].compare = 0xffffffff;
	}
	/* past the count: zeros, or what removeip copied down and left */
	if (chance (40))
		for (k = n; k < NFILT && k < n + 1 + irand (4); k++)
			proto[k] = gen_filter ();

	switch (irand (10))
	{
	case 0: case 1: case 2: case 3: case 4: proto_ban = 1; break;
	case 5: case 6: case 7: proto_ban = 0; break;
	case 8: proto_ban = chance (50) ? -1 : 2; break;
	default: proto_ban = (int) rnd (); break;
	}
}

static void scat (char *dst, const char *src)
{
	size_t	n = strlen (dst), m = strlen (src);

	if (n + m >= ARGMAX)
		return;
	memcpy (dst + n, src, m + 1);
}

static void cat_char (char *dst, char c)
{
	char	s[2] = { c, 0 };
	scat (dst, s);
}

/* a separator: `.', or any other byte that is not a digit or NUL */
static char gen_sep (op_t *op)
{
	static const char	others[] = " -/,:ax+_";

	if (chance (85))
		return '.';
	op->g_sep_other = 1;
	if (chance (30))
		return (char) (128 + irand (128));
	return others[irand ((int) sizeof (others) - 1)];
}

static void digits (char *out, int n, int first_nonzero)
{
	int	i;

	for (i = 0; i < n; i++)
		out[i] = (char) ('0' + irand (10));
	if (first_nonzero && n)
		out[0] = (char) ('1' + irand (9));
	out[n] = 0;
}

/* one group of digits, into both addresses */
static void gen_group (op_t *op, int allow_long)
{
	char	g[ARGMAX];
	int	n, v;

	switch (irand (40))
	{
	case 0: case 1: case 2: case 3:	/* 0 */
		strcpy (g, chance (80) ? "0" : "000");
		op->g_zero = 1;
		break;
	case 4: case 5: case 6:		/* 256 and up: the low byte */
		v = 256 + irand (chance (50) ? 512 : 100000);
		snprintf (g, sizeof (g), "%d", v);
		op->g_wrap = 1;
		break;
	case 7: case 8:			/* past the int range */
		digits (g, 10 + irand (14), 1);
		if (g[0] < '3' && strlen (g) == 10)
			g[0] = '9';
		op->g_huge = 1;
		break;
	case 9:				/* 100 to 127 digits, often exactly 127 */
		n = chance (50) ? 127 : 100 + irand (28);
		digits (g, n, chance (60));
		if (chance (30))
		{
			memset (g, '0', (size_t) n - 3);	/* leading zeros and a small value */
			op->g_lead0 = 1;
		}
		op->g_group100 = 1;
		if (n == 127)
			op->g_group127 = 1;
		break;
	case 10:			/* the Rust alone: 128 digits or more */
		if (allow_long && !op->long_run[0])
		{
			n = chance (40) ? 128 : 128 + irand (300);
			digits (g, n, chance (60));
			if (chance (30))
				memset (g, '0', (size_t) n - 2);
			op->g_long = 1;
			q_strlcpy (op->long_run, g, sizeof (op->long_run));
			snprintf (op->short_run, sizeof (op->short_run), "%d", (byte) atoi (g));
			/* the C gets the short form */
			scat (op->arg_c, op->short_run);
			scat (op->arg_r, g);
			return;
		}
		/* fall through */
	default:			/* 1 to 255, sometimes with leading zeros */
		v = 1 + irand (255);
		if (chance (10))
		{
			snprintf (g, sizeof (g), "%0*d", 2 + irand (6), v);
			op->g_lead0 = 1;
		}
		else
			snprintf (g, sizeof (g), "%d", v);
		break;
	}
	scat (op->arg_c, g);
	scat (op->arg_r, g);
}

static void both (op_t *op, const char *s)
{
	scat (op->arg_c, s);
	scat (op->arg_r, s);
}

static void both_char (op_t *op, char c)
{
	cat_char (op->arg_c, c);
	cat_char (op->arg_r, c);
}

/* an address read back from a filter: its non-zero bytes, 0 for the rest,
 * sometimes without the trailing zero groups */
static void from_filter (op_t *op, const filt_t *f)
{
	byte	b[4];
	int	j, last = 3;
	char	g[8];

	memcpy (b, &f->compare, 4);
	if (chance (40))
		while (last > 0 && !b[last])
			last--;
	for (j = 0; j <= last; j++)
	{
		if (j)
			both_char (op, '.');
		snprintf (g, sizeof (g), "%d", b[j]);
		both (op, g);
	}
	op->g_from_entry = 1;
}

static void gen_address (op_t *op, int allow_long)
{
	static const char *const	bad_starts[] = { "", ".", ".192.0.2.4", "-1", "+5", " 192.0.2.4", "x", "\x80" "1", "a.b.c.d", "\t10" };
	int	k, n;

	op->arg_c[0] = op->arg_r[0] = 0;
	op->long_run[0] = op->short_run[0] = 0;

	if (op->type == OP_REMOVE && proto_count && chance (45))
	{
		from_filter (op, &proto[irand (proto_count)]);
		return;
	}
	if (op->type == OP_ADD && proto_count && chance (8))
	{
		from_filter (op, &proto[irand (proto_count)]);
		return;
	}

	switch (irand (20))
	{
	case 0:	/* the bad starts */
		k = irand ((int) (sizeof (bad_starts) / sizeof (bad_starts[0])));
		both (op, bad_starts[k]);
		if (!bad_starts[k][0])
			op->g_bad_empty = 1;
		else
			op->g_bad_start = 1;
		return;
	case 1:
		both (op, "255.255.255.255");
		op->g_all255 = 1;
		return;
	default:
		break;
	}

	/* one to four groups, sometimes more, sometimes a bad one after a
	 * separator, sometimes junk after the fourth */
	n = chance (70) ? 4 : 1 + irand (chance (80) ? 4 : 7);
	for (k = 0; k < n; k++)
	{
		if (k)
		{
			both_char (op, gen_sep (op));
			if (chance (3))
			{
				/* not a digit after the separator: refused there */
				both (op, chance (50) ? (chance (50) ? "" : ".") : "z9");
				op->g_bad_after = 1;
				return;
			}
		}
		gen_group (op, allow_long);
	}
	if (n > 4)
		op->g_trailing = 1;
	if (chance (6))
	{
		both_char (op, gen_sep (op));
		both (op, chance (50) ? "junk" : "");
		op->g_trailing |= n >= 4;
		op->g_bad_after |= n < 4;
	}
}

static void gen_from (op_t *op)
{
	filt_t	f;
	uint32_t	in;

	memset (&op->from, 0, sizeof (op->from));
	switch (irand (10))
	{
	case 0: case 1: case 2: case 3: case 4: case 5:
		if (proto_count)
		{
			f = proto[irand (proto_count)];
			in = (f.compare & f.mask) | (rnd () & ~f.mask);
			memcpy (op->from.ip, &in, 4);
			break;
		}
		/* fall through */
	case 6: case 7:
		in = rnd ();
		memcpy (op->from.ip, &in, 4);
		break;
	case 8:
		memset (op->from.ip, 255, 4);
		break;
	default:
		break;
	}
	op->from.port = (unsigned short) rnd ();
	op->from.pad = (unsigned short) rnd ();
}

static void gen_ops (int allow_long)
{
	int	k;

	nops = 1 + irand (MAXOPS);
	for (k = 0; k < nops; k++)
	{
		op_t	*op = &ops[k];
		int	r = irand (100);

		memset (op, 0, sizeof (*op));
		if (big_state)
			op->type = r < 40 ? OP_ADD : r < 70 ? OP_REMOVE : r < 74 ? OP_LIST : r < 78 ? OP_WRITE : r < 92 ? OP_FILTER : OP_SENDBAN;
		else
			op->type = r < 30 ? OP_ADD : r < 50 ? OP_REMOVE : r < 60 ? OP_LIST : r < 70 ? OP_WRITE : r < 90 ? OP_FILTER : OP_SENDBAN;
		if (op->type == OP_ADD || op->type == OP_REMOVE)
			gen_address (op, allow_long);
		gen_from (op);
		op->fopen_fails = chance (15);
	}
}

/* --- one side ------------------------------------------------------------------ */

static uint64_t hash_slots (const filt_t *list, int n)
{
	uint64_t	h = 1469598103934665603ull;
	int		k;

	for (k = 0; k < n; k++)
	{
		h = (h ^ list[k].mask) * 1099511628211ull;
		h = (h ^ list[k].compare) * 1099511628211ull;
	}
	return h;
}

/* replace each `from' in the log from `start' with `to' */
static void substitute (size_t start, const char *from, const char *to)
{
	static char	tmp[LOGMAX];
	size_t		fl = strlen (from), tl = strlen (to), o = 0;
	const char	*p = logs[side] + start, *q;

	while ((q = strstr (p, from)))
	{
		memcpy (tmp + o, p, (size_t) (q - p));
		o += (size_t) (q - p);
		memcpy (tmp + o, to, tl);
		o += tl;
		p = q + fl;
	}
	memcpy (tmp + o, p, strlen (p) + 1);
	o += strlen (p);
	memcpy (logs[side] + start, tmp, o + 1);
	loglen[side] = start + o;
}

/* outcome flags the C side records per operation */
static int	op_filter_ret[NSIDES][MAXOPS];
static int	pre_free[MAXOPS], pre_count[MAXOPS], pre_mask_nonzero[MAXOPS], pre_hit_free[MAXOPS];
static int	pre_match[MAXOPS], removed_at[MAXOPS];
static filt_t	pre_list[NFILT];
static size_t	op_log_start[MAXOPS], op_log_end[MAXOPS];

static void run_side (int s)
{
	side_t	*sd = &sides[s];
	int	k;

	side = s;
	loglen[s] = 0;
	logs[s][0] = 0;
	sends[s] = 0;
	from_changed[s] = 0;
	memcpy (sd->filters, proto, sizeof (proto));
	*sd->count = proto_count;
	sd->ban->integer = proto_ban;

	for (k = 0; k < nops; k++)
	{
		op_t	*op = &ops[k];
		int	before = *sd->count, after, hi;
		size_t	start = loglen[s];

		if (s == SIDE_C)
		{
			int	i;

			op_log_start[k] = start;
			pre_count[k] = before;
			pre_free[k] = -1;
			for (i = 0; i < before; i++)
				if (sd->filters[i].compare == 0xffffffff)
				{
					pre_free[k] = i;
					break;
				}
			i = pre_free[k] >= 0 ? pre_free[k] : before;
			pre_mask_nonzero[k] = i < NFILT && sd->filters[i].mask != 0;
			pre_hit_free[k] = pre_match[k] = 0;
			removed_at[k] = -1;
			if (op->type == OP_FILTER)
			{
				uint32_t	in;

				memcpy (&in, op->from.ip, 4);
				for (i = 0; i < before; i++)
					if ((in & sd->filters[i].mask) == sd->filters[i].compare)
					{
						pre_match[k] = 1;
						pre_hit_free[k] = sd->filters[i].compare == 0xffffffff;
						break;
					}
			}
			if (op->type == OP_REMOVE)
				memcpy (pre_list, sd->filters, sizeof (pre_list));
		}

		q_strlcpy (cur_arg, s == SIDE_RUST ? op->arg_r : op->arg_c, sizeof (cur_arg));
		net_from = op->from;
		fopen_fails = op->fopen_fails;
		logf_ ("-- %s \"%s\"\n", op_names[op->type], op->arg_c);
		switch (op->type)
		{
		case OP_ADD: sd->add (); break;
		case OP_REMOVE: sd->remove (); break;
		case OP_LIST: sd->list (); break;
		case OP_WRITE: sd->write (); break;
		case OP_FILTER:
			op_filter_ret[s][k] = sd->filter ();
			logf_ ("-> %d\n", op_filter_ret[s][k]);
			break;
		default: sd->sendban (); break;
		}
		if (open_file)
		{
			logf_ ("UNCLOSED\n");
			__real_fclose (open_file);
			open_file = NULL;
			free (mem_buf);
			mem_buf = NULL;
		}
		if (memcmp (&net_from, &op->from, sizeof (net_from)))
			from_changed[s] = 1;
		if (s == SIDE_RUST && op->long_run[0])
			substitute (start, op->long_run, op->short_run);

		after = *sd->count;
		hi = (before > after ? before : after) + 1;
		if (hi > NFILT)
			hi = NFILT;
		logf_ ("count %d, slots %016llx\n", after, (unsigned long long) hash_slots (sd->filters, hi));
		if (s == SIDE_C)
		{
			op_log_end[k] = loglen[s];
			if (op->type == OP_REMOVE && after == before - 1)
			{
				int	i = 0;

				while (i < after && !memcmp (&pre_list[i], &sd->filters[i], sizeof (filt_t)))
					i++;
				removed_at[k] = i;
			}
		}
	}

	memcpy (final_list[s], sd->filters, sizeof (final_list[s]));
	final_count[s] = *sd->count;
	final_ban[s] = sd->ban->integer;
}

static int same_side (int a, int b)
{
	return loglen[a] == loglen[b]
		&& !memcmp (logs[a], logs[b], loglen[a])
		&& !memcmp (final_list[a], final_list[b], sizeof (final_list[a]))
		&& final_count[a] == final_count[b]
		&& final_ban[a] == final_ban[b]
		&& !from_changed[a] && !from_changed[b];
}

/* --- outcomes ------------------------------------------------------------------- */

enum {
	O_CASES, O_OPS,
	O_ADD, O_ADD_BAD, O_ADD_REUSE, O_ADD_APPEND, O_ADD_FULL, O_ADD_STALE_MASK, O_ADD_ALL255,
	O_REMOVE, O_REMOVE_FOUND, O_REMOVE_SHIFT, O_REMOVE_MISSING, O_REMOVE_BAD,
	O_LIST, O_LIST_BIG, O_WRITE, O_WRITE_FAIL, O_WRITE_BIG,
	O_FILTER, O_FILTER_MATCH, O_FILTER_NOMATCH, O_FILTER_BAN0, O_FILTER_BAN_ODD, O_FILTER_FREE_HIT,
	O_SENDBAN,
	O_SEP_OTHER, O_TRAILING, O_WRAP, O_HUGE, O_GROUP127, O_GROUP100, O_LEAD0, O_ZERO,
	O_BAD_EMPTY, O_BAD_START, O_BAD_AFTER, O_FROM_ENTRY, O_LONG_RUST,
	O_NUM
};
static const char *const	outcome_names[O_NUM] = {
	"cases", "ops",
	"add", "add_bad", "add_reuse", "add_append", "add_full", "add_stale_mask", "add_all255",
	"remove", "remove_found", "remove_shift", "remove_missing", "remove_bad",
	"list", "list_big", "write", "write_fail", "write_big",
	"filter", "filter_match", "filter_nomatch", "filter_ban0", "filter_ban_odd", "filter_free_hit",
	"sendban",
	"sep_other", "trailing", "wrap", "huge", "group127", "group100", "lead0", "zero",
	"bad_empty", "bad_start", "bad_after", "from_entry", "long_rust",
};
static long	outcomes[O_NUM];

static int seg_has (int k, const char *needle)
{
	const char	*p = logs[SIDE_C] + op_log_start[k];
	char		save = logs[SIDE_C][op_log_end[k]];
	int		r;

	logs[SIDE_C][op_log_end[k]] = 0;
	r = strstr (p, needle) != NULL;
	logs[SIDE_C][op_log_end[k]] = save;
	return r;
}

static void tally (void)
{
	int	k;

	outcomes[O_CASES]++;
	for (k = 0; k < nops; k++)
	{
		op_t	*op = &ops[k];
		int	bad = seg_has (k, "Bad filter address");

		outcomes[O_OPS]++;
		switch (op->type)
		{
		case OP_ADD:
			outcomes[O_ADD]++;
			if (pre_free[k] < 0 && pre_count[k] == NFILT)
			{
				outcomes[O_ADD_FULL]++;
				continue;
			}
			outcomes[pre_free[k] >= 0 ? O_ADD_REUSE : O_ADD_APPEND]++;
			if (bad)
			{
				outcomes[O_ADD_BAD]++;
				outcomes[O_ADD_STALE_MASK] += pre_mask_nonzero[k];
			}
			outcomes[O_ADD_ALL255] += op->g_all255;
			break;
		case OP_REMOVE:
			outcomes[O_REMOVE]++;
			if (bad)
				outcomes[O_REMOVE_BAD]++;
			else if (seg_has (k, "Removed."))
			{
				outcomes[O_REMOVE_FOUND]++;
				/* a filter after it moved down */
				outcomes[O_REMOVE_SHIFT] += removed_at[k] >= 0 && removed_at[k] < pre_count[k] - 1;
			}
			else
				outcomes[O_REMOVE_MISSING]++;
			break;
		case OP_LIST:
			outcomes[O_LIST]++;
			outcomes[O_LIST_BIG] += pre_count[k] >= 1000;
			continue;
		case OP_WRITE:
			outcomes[O_WRITE]++;
			outcomes[O_WRITE_FAIL] += op->fopen_fails;
			outcomes[O_WRITE_BIG] += !op->fopen_fails && pre_count[k] >= 1000;
			continue;
		case OP_FILTER:
			outcomes[O_FILTER]++;
			outcomes[pre_match[k] ? O_FILTER_MATCH : O_FILTER_NOMATCH]++;
			outcomes[O_FILTER_BAN0] += proto_ban == 0;
			outcomes[O_FILTER_BAN_ODD] += proto_ban != 0 && proto_ban != 1;
			outcomes[O_FILTER_FREE_HIT] += pre_hit_free[k];
			continue;
		default:
			outcomes[O_SENDBAN]++;
			continue;
		}
		/* addip and removeip: what the address held, when it was read */
		outcomes[O_BAD_EMPTY] += op->g_bad_empty;
		outcomes[O_BAD_START] += op->g_bad_start;
		outcomes[O_BAD_AFTER] += op->g_bad_after && bad;
		if (bad)
			continue;
		outcomes[O_SEP_OTHER] += op->g_sep_other;
		outcomes[O_TRAILING] += op->g_trailing;
		outcomes[O_WRAP] += op->g_wrap;
		outcomes[O_HUGE] += op->g_huge;
		outcomes[O_GROUP127] += op->g_group127;
		outcomes[O_GROUP100] += op->g_group100;
		outcomes[O_LEAD0] += op->g_lead0;
		outcomes[O_ZERO] += op->g_zero;
		outcomes[O_FROM_ENTRY] += op->g_from_entry;
		outcomes[O_LONG_RUST] += op->g_long;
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
	at = at > 200 ? at - 200 : 0;
	printf ("MISMATCH case #%ld: %s\n", i, what);
	printf ("    C    \"%.600s\"\n    Rust \"%.600s\"\n", logs[SIDE_C] + at, logs[SIDE_RUST] + at);
}

int main (int argc, char **argv)
{
	long	ncases = argc > 1 ? atol (argv[1]) : 200000;
	long	i, fm = 0, long_cases = 0;
	int	j;

	sides[SIDE_C] = (side_t) { c_SV_AddIP_f, c_SV_RemoveIP_f, c_SV_ListIP_f, c_SV_WriteIP_f, c_SV_SendBan,
		c_SV_FilterPacket, (filt_t *) c_IpFilters (), c_NumIpFilters (), c_Filterban () };
	sides[SIDE_F] = (side_t) { f_SV_AddIP_f, f_SV_RemoveIP_f, f_SV_ListIP_f, f_SV_WriteIP_f, f_SV_SendBan,
		f_SV_FilterPacket, (filt_t *) f_IpFilters (), f_NumIpFilters (), f_Filterban () };
	sides[SIDE_RUST] = (side_t) { SV_AddIP_f, SV_RemoveIP_f, SV_ListIP_f, SV_WriteIP_f, SV_SendBan,
		SV_FilterPacket, SvMainHw_TestIpFilters (), SvMainHw_TestNumIpFilters (), &filterban };

	if (SvMainHw_TargetFacts.netadr_ip != offsetof (netadr_t, ip)
	 || SvMainHw_TargetFacts.print_normal != _PRINT_NORMAL
	 || SvMainHw_TargetFacts.fs_userdir != FS_USERDIR
	 || SvMainHw_TargetFacts.a2c_print != A2C_PRINT
	 || c_MaxIpFilters () != NFILT || f_MaxIpFilters () != NFILT || SvMainHw_TestMaxIpFilters () != NFILT
	 || c_IpFilterSize () != sizeof (filt_t) || f_IpFilterSize () != sizeof (filt_t))
	{
		printf ("sv_main_hw differential harness (h2): FAIL, the facts table or the list does not match the headers and the C\n");
		return 1;
	}
	/* the cvar as the C declares it, before registration */
	if (strcmp (filterban.name, c_Filterban ()->name) || strcmp (filterban.string, c_Filterban ()->string)
	 || filterban.flags != c_Filterban ()->flags || filterban.value != c_Filterban ()->value
	 || filterban.integer != c_Filterban ()->integer || filterban.callback || filterban.next
	 || filterban.default_string)
	{
		printf ("sv_main_hw differential harness (h2): FAIL, filterban is not the C's {\"filterban\", \"1\", CVAR_NONE}\n");
		return 1;
	}
	printf ("layouts: netadr_t, the facts table, MAX_IPFILTERS, ipfilter_t and the filterban cvar agree\n");

	for (i = getenv ("HARNESS_FROM") ? atol (getenv ("HARNESS_FROM")) : 0; i < ncases; i++)
	{
		int	allow_long;

		rng = 0x6a09e667f3bcc908ull ^ ((uint64_t) i * 0x9e3779b97f4a7c15ull);
		rnd ();
		allow_long = chance (5);
		gen_state ();
		gen_ops (allow_long);
		for (j = 0; j < nops; j++)
			long_cases += ops[j].long_run[0] != 0;

		run_side (SIDE_C);
		run_side (SIDE_F);
		run_side (SIDE_RUST);

		if (!same_side (SIDE_C, SIDE_RUST))
		{
			char	what[200];

			if (from_changed[SIDE_C] || from_changed[SIDE_RUST])
				snprintf (what, sizeof (what), "net_from written: C %d, Rust %d", from_changed[SIDE_C], from_changed[SIDE_RUST]);
			else if (loglen[SIDE_C] != loglen[SIDE_RUST] || memcmp (logs[SIDE_C], logs[SIDE_RUST], loglen[SIDE_C]))
				snprintf (what, sizeof (what), "the call log");
			else if (final_count[SIDE_C] != final_count[SIDE_RUST])
				snprintf (what, sizeof (what), "the count: C %d, Rust %d", final_count[SIDE_C], final_count[SIDE_RUST]);
			else if (final_ban[SIDE_C] != final_ban[SIDE_RUST])
				snprintf (what, sizeof (what), "filterban.integer written");
			else
			{
				int	at = 0;

				while (!memcmp (&final_list[SIDE_C][at], &final_list[SIDE_RUST][at], sizeof (filt_t)))
					at++;
				snprintf (what, sizeof (what), "slot %d: C %08x/%08x, Rust %08x/%08x", at,
					final_list[SIDE_C][at].mask, final_list[SIDE_C][at].compare,
					final_list[SIDE_RUST][at].mask, final_list[SIDE_RUST][at].compare);
			}
			mismatch (i, what);
		}
		else
			tally ();

		if (!same_side (SIDE_C, SIDE_F))
		{
			fm++;
			if (getenv ("HARNESS_DIAG") && fm <= 4)
				printf ("DIAG case #%ld: the -ffast-math C differs\n", i);
		}

		if (mismatches && (mismatches >= 10 || getenv ("HARNESS_FAIL_FAST")))
			break;
	}

	printf ("outcomes:");
	for (j = 0; j < O_NUM; j++)
		printf (" %s=%ld", outcome_names[j], outcomes[j]);
	printf ("\n");
	printf ("long groups: %ld operations gave the Rust a group of 128 digits or more (the C its low byte written short)\n", long_cases);
	printf ("engine flags: the C under -O2 -ffast-math differs from its IEEE reading in %ld of %ld cases; no float arithmetic, so run_h2_harness.sh requires 0\n",
		fm, i);

	if (mismatches)
	{
		printf ("sv_main_hw differential harness (h2): FAIL (%ld mismatch(es))\n", mismatches);
		return 1;
	}
	printf ("sv_main_hw differential harness (h2): PASS (%ld cases, byte for byte: every console line, Cmd_Argv, FS_MakePath, Sys_fopen, fclose and NET_SendPacket call, the file writeip wrote, SV_FilterPacket's int, the count and slots after each operation, all 1024 slots, the count and filterban at the end, and net_from untouched)\n", i);
	return 0;
}
