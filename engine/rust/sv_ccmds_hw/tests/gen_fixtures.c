/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Audit the IEEE and engine builds of the same unmodified original.c.
 */
#define GENERATE
#include "command_host.h"
static void first_difference (const char *a, const char *b)
{
	size_t i = 0, line = 0;
	while (a[i] && a[i] == b[i]) {
		if (a[i] == '\n')
			line = i + 1;
		i++;
	}
	fprintf (stderr, "first log difference:\n  fast: %.300s\n  IEEE: %.300s\n", a + line, b + line);
}

/* everything but the call log; NULL when the two agree byte for byte */
static const char *differs_state (const struct observation *c, const struct observation *r)
{
	int i;
	if (c->fatal != r->fatal) return "fatal";
	if (c->sv_hash != r->sv_hash) return "sv";
	if (memcmp (c->info, r->info, sizeof c->info)) return "svs.info";
	if (c->localinfo_hash != r->localinfo_hash) return "localinfo";
	if (memcmp (&c->last_heartbeat, &r->last_heartbeat, sizeof c->last_heartbeat)) return "heartbeat";
	if (c->host != r->host) return "host_client";
	if (c->player != r->player) return "sv_player";
	if (c->logfile != r->logfile || c->fraglogfile != r->fraglogfile) return "log files";
	if (c->cheats != r->cheats) return "sv_allow_cheats";
	if (memcmp (&c->masters, &r->masters, sizeof c->masters)) return "master_adr";
	for (i = 0; i < MAX_CLIENTS; i++) {
		if (memcmp (c->head[i], r->head[i], CL_HEAD)) return "client head";
		if (memcmp (c->tail[i], r->tail[i], sizeof c->tail[i])) return "client tail";
	}
	if (memcmp (c->ents, r->ents, sizeof c->ents)) return "edicts";
	if (memcmp (c->globals, r->globals, sizeof c->globals)) return "progs globals";
	if (memcmp (c->cvar_string, r->cvar_string, sizeof c->cvar_string) ||
	    memcmp (c->cvar_value, r->cvar_value, sizeof c->cvar_value) ||
	    memcmp (c->cvar_integer, r->cvar_integer, sizeof c->cvar_integer) ||
	    memcmp (c->cvar_flags, r->cvar_flags, sizeof c->cvar_flags)) return "cvars";
	if (memcmp (c->fp, r->fp, sizeof c->fp) || memcmp (c->fp_msg, r->fp_msg, sizeof c->fp_msg))
		return "flood protection";
	return NULL;
}

/* everything a side leaves behind; NULL when the two agree byte for byte */
static const char *differs (const struct observation *c, const struct observation *r)
{
	if ((c->truncated & 1) || (r->truncated & 1)) return "a truncated log";
	if (c->loglen != r->loglen || memcmp (c->log, r->log, c->loglen)) return "call log";
	return differs_state (c, r);
}

/* The call log with the siege clock and losses entries blanked (floors),
 * and the packets and response time (recip): the log a side would leave if
 * those printed the same.  A CON entry ends at
 * "|\n" (its text may hold newlines), and `timeleft' is followed by its
 * seconds entry. */
static size_t mask_floors (const struct observation *o, char *out, int floors, int recip)
{
	const char *p = o->log, *end = o->log + o->loglen;
	size_t n = 0;
	int blank_next = 0;
	while (p < end) {
		const char *stop;
		int blank = blank_next;
		if (!strncmp (p, "CON ", 4)) {
			stop = memmem (p, (size_t) (end - p), "|\n", 2);
			stop = stop ? stop + 2 : end;
		} else {
			stop = memchr (p, '\n', (size_t) (end - p));
			stop = stop ? stop + 1 : end;
		}
		blank_next = 0;
		if (floors && !strncmp (p, "CON 0 timeleft ", 15))
			blank = blank_next = 1;
		else if (floors && (!strncmp (p, "CON 0 deflosses ", 16) || !strncmp (p, "CON 0 attlosses ", 16)))
			blank = 1;
		else if (recip && (!strncmp (p, "CON 0 packets/frame ", 20) ||
				   !strncmp (p, "CON 0 avg response time:", 24)))
			blank = 1;
		if (blank) {
			memcpy (out + n, "floor\n", 6);
			n += 6;
		} else {
			memcpy (out + n, p, (size_t) (stop - p));
			n += (size_t) (stop - p);
		}
		p = stop;
	}
	return n;
}

/* Outside NaN cases these entries are the only permitted differences. */
static int only_floors (const struct observation *f, const struct observation *r, int floors, int recip)
{
	static char mf[LOGMAX], mr[LOGMAX];
	size_t nf, nr;
	if (differs_state (f, r))
		return 0;
	nf = mask_floors (f, mf, floors, recip);
	nr = mask_floors (r, mr, floors, recip);
	return nf == nr && !memcmp (mf, mr, nf);
}

static int fastmath = 1;
static unsigned long long fast_cases[3], fast_differ[3];	/* by float_mode */
static unsigned long long fast_nan_cases, fast_nan_differ;	/* drew a NaN */
static unsigned long long fast_floor_cases, fast_floor_differ;	/* no NaN, floor range or reciprocal */

static void audit (unsigned seed)
{
	struct observation *c = shared, *f = shared + 1;
	int cs;
	make_fixture (seed);
	phase = "operator commands";
	cs = run_child (primary, c);
	if (fastmath) {
		int fs, nan = (c->truncated >> 1) & (1u << P_NAN);
		int floors = (c->truncated >> 1) & (1u << P_FLOOR_RANGE);
		int recip = (c->truncated >> 1) & (1u << P_RECIP);
		int range = !nan && (floors || recip);
		make_fixture (seed);
		fs = run_child (f_SV_InitOperatorCommands, f);
		phase = "#1179 setmaster past MAX_MASTERS, -ffast-math C";
		CHECK (fs >= BY_SIGNAL || !f->violation);
		phase = "operator commands";
		fast_cases[fx.float_mode]++;
		fast_nan_cases += !!nan;
		fast_floor_cases += !!range;
		if (fs != cs || (fs < BY_SIGNAL && differs (f, c))) {
			fast_differ[fx.float_mode]++;
			fast_nan_differ += !!nan;
			fast_floor_differ += !!range;
			if (getenv ("HARNESS_SHOW_FAST")) {
				const char *w = fs != cs ? "exit status" : differs (f, c);
				fprintf (stderr, "fast %u: %s\n", seed, w);
				if (!strcmp (w, "call log"))
					first_difference (f->log, c->log);
				dump ("fast", seed, f);
				dump ("c", seed, c);
			}
			phase = "-ffast-math C on a fixture without NaN, or past the siege floors";
			CHECK (nan || (range && fs == cs && fs < BY_SIGNAL && only_floors (f, c, floors, recip)));
		}
	}
	seeded (seed, cs, c);
}

int main (int argc, char **argv)
{
	unsigned seed, comparisons = 6000;
	if (argc == 2 && !strcmp (argv[1], "--bench")) {
		double c, fm;
		memset (long_name, 'L', sizeof long_name - 1);
		phase = "CPU budget";
		c = bench (primary);
		fm = bench (f_SV_InitOperatorCommands);
		c += bench (primary);
		fm += bench (f_SV_InitOperatorCommands);
		CHECK (c > 0 && fm > 0);
		printf ("%.9f %.9f\n", c, fm);
		return 0;
	}
	if (argc == 3 && !strcmp (argv[1], "--dump")) {
		dump_seed ("c", (unsigned) atoi (argv[2]));
		return 0;
	}
	CHECK (argc == 1);
	fastmath = !getenv ("HARNESS_FASTMATH") || strcmp (getenv ("HARNESS_FASTMATH"), "0");
	start (2);
	directed ();
	for (seed = 1; seed <= comparisons; seed++)
		audit (seed);
	if (fastmath)
		fprintf (stderr, "  -ffast-math C differs from IEEE C in %llu of %llu cases that drew a NaN, "
			"%llu of %llu without a NaN where status floors past the int range or divides by "
			"the reciprocal (in those lines only), and none of "
			"the other %llu; %llu of %llu NaN-mode, %llu of %llu finite, %llu of %llu "
			"infinity-without-NaN\n",
			fast_nan_differ, fast_nan_cases, fast_floor_differ, fast_floor_cases,
			comparisons - fast_nan_cases - fast_floor_cases, fast_differ[0], fast_cases[0],
			fast_differ[1], fast_cases[1], fast_differ[2], fast_cases[2]);
	finish (2, comparisons);
	return 0;
}
