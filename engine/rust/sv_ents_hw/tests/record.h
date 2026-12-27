/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * One encoder per driver. Only the C audit also measures fast-math drift.
 */
#include <inttypes.h>

enum { PRIMARY,
#ifdef GENERATE
	FAST,
#endif
	NSIDES };

#ifdef PACKED_ENTITIES
#ifdef GENERATE
/* The list reset was inline before the G1 extraction. */
extern byte fatpvs[MAX_MAP_LEAFS/8];
void SV_ClearPackedEntities (void)
{
	extern int nummissiles, numravens, numraven2s;
	nummissiles = numravens = numraven2s = 0;
}
static byte *primary_pvs (void) { return fatpvs; }
#else
extern byte hw_replay_pvs[MAX_MAP_LEAFS/8];
static byte *primary_pvs (void) { return hw_replay_pvs; }
#endif
#endif

static long mismatches;
static void mismatch (long i, const char *what)
{
	printf ("MISMATCH case #%ld: %s\n", i, what);
	mismatches++;
}

/* Word-wise FNV, length before every byte span. No alignment or overreads. */
#define BATCH 500
#define BASIS UINT64_C(14695981039346656037)
static uint64_t digest = BASIS;

static void record_int (uint64_t x)
{
	digest = (digest ^ x) * UINT64_C(1099511628211);
}

static void record_blob (const void *ptr, size_t len)
{
	const byte *p = ptr;
	uint64_t word;

	record_int (len);
	while (len >= sizeof (word))
	{
		memcpy (&word, p, sizeof (word));
		record_int (word);
		p += sizeof (word);
		len -= sizeof (word);
	}
	if (len)
	{
		word = 0;
		memcpy (&word, p, len);
		record_int (word);
	}
}

#define RECORD_CALLS() do { \
	record_int (fatal_hit[PRIMARY]); \
	record_blob (logs[PRIMARY], loglen[PRIMARY]); \
} while (0)
#define RECORD_MESSAGE() do { \
	RECORD_CALLS (); \
	record_int (msgs[PRIMARY].cursize); \
	record_int (msgs[PRIMARY].overflowed); \
	record_blob (msgdata[PRIMARY], (size_t) msgproto.maxsize); \
} while (0)

static void flush_record (const char *kind, long count)
{
	printf ("%s %ld %016" PRIx64 "\n", kind, count, digest);
	fflush (stdout);
	digest = BASIS;
}
