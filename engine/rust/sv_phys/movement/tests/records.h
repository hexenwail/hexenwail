/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Save observations only. The process keeps its actual world across calls;
 * cases with odd floats / bad movetypes run on a private fork of it. */
typedef struct
{
	edict_t		edicts[NE];
	areanode_t	nodes[AREA_NODES];
	__typeof__ (g)	g;
	char		dbg[16384];
	size_t		dbg_len;
	long		qc;
	int		ret;
#ifdef WALK
	trace_t		trace;
#else
	double		host_frametime, sv_time;
	int		walk, num_edicts;
#endif
} state_t;

static state_t before, after;
static long n_cases, n_fail, n_forked;
static int run_one (const call_t *c, state_t *s);

static void save (state_t *s, int ret)
{
	memcpy (s->edicts, edicts, sizeof (edicts));
	memcpy (s->nodes, sv_areanodes, sizeof (sv_areanodes));
	s->g = g;
	memcpy (s->dbg, dbg, sizeof (dbg));
	s->dbg_len = dbg_len;
	s->qc = n_qc;
	s->ret = ret;
#ifndef WALK
	s->host_frametime = host_frametime;
	s->sv_time = sv.time;
	s->walk = sv_physics_walk;
	s->num_edicts = sv.num_edicts;
#endif
}

#if defined(VM_CALLBACKS) && !defined(GENERATOR) && !defined(WALK)
static void restore (const state_t *s)
{
	memcpy (edicts, s->edicts, sizeof (edicts));
	memcpy (sv_areanodes, s->nodes, sizeof (sv_areanodes));
	g = s->g;
	memcpy (dbg, s->dbg, sizeof (dbg));
	dbg_len = s->dbg_len;
	n_qc = s->qc;
	host_frametime = s->host_frametime;
	sv.time = s->sv_time;
	sv_physics_walk = s->walk;
	sv.num_edicts = s->num_edicts;
}
#endif

static void canon_state (state_t *s)
{
	int	k;
	for (k = 0; k < NE; k++)
	{
		entvars_t	*v = &s->edicts[k].v;
		canon_floats (v->origin, 3);
		canon_floats (v->oldorigin, 3);
		canon_floats (v->angles, 3);
		canon_floats (v->velocity, 3);
		canon_floats (v->avelocity, 3);
		canon_floats (&v->flags, 1);
		canon_floats (v->absmin, 3);
		canon_floats (v->absmax, 3);
		canon_floats (&v->nextthink, 1);
		canon_floats (&v->hoverz, 1);
		canon_floats (&v->waterlevel, 1);
		canon_floats (&v->watertype, 1);
		canon_floats (&v->movetype, 1);
		canon_floats (&v->ltime, 1);
	}
	canon_floats (&s->g.time, 1);
}

/* Replace addresses in the copy only. Each link preserves the identity of
 * both its container and its actual pointer offset (including both heads). */
static link_t *link_id (link_t *p)
{
	uintptr_t addr = (uintptr_t) p;
	if (!p) return NULL;
	if (addr - (uintptr_t) edicts < sizeof (edicts))
		return (link_t *) (1 + addr - (uintptr_t) edicts);
	if (addr - (uintptr_t) sv_areanodes < sizeof (sv_areanodes))
		return (link_t *) (1 + sizeof (edicts) + addr - (uintptr_t) sv_areanodes);
	abort ();
}

static void canon_link (link_t *link)
{
	link->prev = link_id (link->prev);
	link->next = link_id (link->next);
}

#define BASIS UINT64_C(14695981039346656037)
static uint64_t fold (uint64_t h, const void *data, size_t size)
{
	const unsigned char *p = data;
	while (size >= 8)
	{
		uint64_t word;
		memcpy (&word, p, 8);
		h = (h ^ word) * UINT64_C(1099511628211);
		p += 8;
		size -= 8;
	}
	while (size--)
		h = (h ^ *p++) * UINT64_C(1099511628211);
	return h;
}

static uint64_t digest (state_t *s)
{
	for (int i = 0; i < NE; i++)
		canon_link (&s->edicts[i].area);
	for (int i = 0; i < AREA_NODES; i++)
	{
		areanode_t *node = &s->nodes[i];
		canon_link (&node->solid_edicts);
		canon_link (&node->trigger_edicts);
		for (int j = 0; j < 2; j++)
			if (node->children[j])
				node->children[j] = (areanode_t *) (uintptr_t) (node->children[j] - sv_areanodes + 1);
	}
	uint64_t h = fold (BASIS, s, offsetof (state_t, dbg));
	h = fold (h, s->dbg, s->dbg_len);
	return fold (h, &s->dbg_len, sizeof (*s) - offsetof (state_t, dbg_len));
}

static void report (long id, const char *what, const char *detail)
{
	n_fail++;
	if (n_fail <= 12)
		fprintf (stderr, "MISMATCH case #%ld (%s): %s\n", id, what, detail);
}

static int odd (float x)
{
	return !isfinite (x) || fabsf (x) > 1e9f;
}

static void floor_check (const char *name, long have, long want)
{
	if (have < want)
	{
		fprintf (stderr, "COVERAGE: %s reached %ld time(s), floor %ld\n", name, have, want);
		n_fail++;
	}
}

/* One compact, independently comparable row per 200 consecutive cases. */
static void record (const call_t *c, uint64_t answer)
{
	static uint64_t h = BASIS;
	h = fold (h, &c->kind, sizeof (c->kind));
	h = fold (h, &answer, sizeof (answer));
	if (n_cases % 200 == 0)
	{
		printf ("batch %ld %016llx\n", n_cases, (unsigned long long) h);
		fflush (stdout);
		h = BASIS;
	}
}

static void run_child (const call_t *c)
{
	char out[600];
	size_t outsz = sizeof (out);
	n_forked++;
	int	fds[2], status;
	pid_t	pid;
	ssize_t	n;
	size_t	got = 0;

	if (pipe (fds) != 0) { perror ("pipe"); exit (2); }
	fflush (NULL);
	pid = fork ();
	if (pid < 0) { perror ("fork"); exit (2); }
	if (pid == 0)
	{
		static state_t	s;
		char		buf[64];
		struct itimerval it = { { 0, 0 }, { 5, 0 } };
		int		ret;
		close (fds[0]);
		err_fd = fds[1];
		setitimer (ITIMER_PROF, &it, NULL);
		ret = run_one (c, &s);
		save (&s, ret);
		canon_state (&s);
		snprintf (buf, sizeof (buf), "RETURNED|%d|%016llx", ret, (unsigned long long) digest (&s));
		if (write (err_fd, buf, strlen (buf)) < 0)
			_exit (98);
		exit (0);
	}
	close (fds[1]);
	while (got + 1 < outsz && (n = read (fds[0], out + got, outsz - 1 - got)) > 0)
		got += (size_t) n;
	out[got] = 0;
	close (fds[0]);
	if (waitpid (pid, &status, 0) < 0) { perror ("waitpid"); exit (2); }
	if (!WIFEXITED (status) || !got || (WEXITSTATUS (status) != 0 && WEXITSTATUS (status) != 77))
	{
		fprintf (stderr, "FAIL: case %ld child status %d\n", n_cases, status);
		exit (2);
	}
	if (strncmp (out, WANT_ERROR_FN "|", sizeof (WANT_ERROR_FN)) == 0)
		st_fatal++;
	else if (strncmp (out, "RETURNED|", 9) != 0)
		report (n_cases, "unexpected fatal", out);
	record (c, fold (BASIS, out, got));
}

static int finish (void)
{
	printf ("total %ld %ld %ld\n", n_cases, n_forked, st_fatal);
	return n_fail != 0;
}
