/* SPDX-License-Identifier: GPL-2.0-or-later
 * Common record format for the two native case drivers. Only snapshot copies
 * receive address tokens: never touch the live lists between successive calls.
 */
static void *token (const void *p)
{
	uintptr_t e = (uintptr_t) p - (uintptr_t) edicts;
	uintptr_t a = (uintptr_t) p - (uintptr_t) sv_areanodes;
	if (!p)
		return NULL;
	if (e < sizeof (edicts))
		return (void *) (1 + e);
	if (a < sizeof (sv_areanodes))
		return (void *) (1 + sizeof (edicts) + a);
	fprintf (stderr, "invalid pointer in physics state\n");
	exit (2);
}

static void canon_link (link_t *l)
{
	l->prev = token (l->prev);
	l->next = token (l->next);
}

/* FNV-style multiply per word (memcpy permits unaligned byte strings). */
#define BASIS UINT64_C(14695981039346656037)
static uint64_t fold (uint64_t h, const void *data, size_t n)
{
	const unsigned char *p = data;
	uint64_t word;
	while (n >= sizeof (word))
	{
		memcpy (&word, p, sizeof (word));
		h = (h ^ word) * UINT64_C(1099511628211);
		/* Mix the high bits back down: otherwise two changes to bit 63
		 * (e.g. two float sign flips) would always cancel. */
		h ^= h >> 32;
		p += sizeof (word);
		n -= sizeof (word);
	}
	while (n--)
		h = (h ^ *p++) * UINT64_C(1099511628211);
	return h;
}

static uint64_t digest (state_t *s)
{
	int i;
	uint64_t h;
	canon_state (s);
	for (i = 0; i < NE; i++)
		canon_link (&s->edicts[i].area);
	for (i = 0; i < AREA_NODES; i++)
	{
		areanode_t *a = &s->nodes[i];
		a->children[0] = token (a->children[0]);
		a->children[1] = token (a->children[1]);
		canon_link (&a->trigger_edicts);
		canon_link (&a->solid_edicts);
	}
#ifdef BASE_CASES
	s->trace.ent = token (s->trace.ent);
#endif
	h = fold (BASIS, s, sizeof (*s));
	return fold (h, dbg, dbg_len);
}

static uint64_t group = BASIS;
static long n_cases, calls;

static void record (int kind, uint64_t result)
{
	group = fold (group, &kind, sizeof (kind));
	group = fold (group, &result, sizeof (result));
	n_cases++;
	if (kind >= 0)
		calls++;
}

static void finish_group (int worlds)
{
	if (worlds % 25 == 0)
	{
		printf ("group %d %ld %ld %016llx\n", worlds, n_cases, calls, (unsigned long long) group);
		group = BASIS;
	}
}
