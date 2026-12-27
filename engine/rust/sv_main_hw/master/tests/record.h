/* SPDX-License-Identifier: GPL-2.0-or-later
 * One primary trace per seed. Only the C generator also has a fast-math
 * trace, checked before proceeding but never used for expected values. */
enum { PRIMARY,
#ifdef GENERATE
	FAST,
#endif
	NSIDES, CASES = 200000, BATCH = 500 };
static int side;
static char logs[NSIDES][LOGMAX];
static size_t loglen[NSIDES];
static uint64_t rng;

static uint32_t rnd (void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (uint32_t) (rng >> 16);
}
static int chance (int pct) { return (int) (rnd () % 100) < pct; }
static int irand (int n) { return n > 0 ? (int) (rnd () % (uint32_t) n) : 0; }

static void logv (const char *fmt, va_list ap)
{
	size_t left = LOGMAX - loglen[side];
	int n = vsnprintf (logs[side] + loglen[side], left, fmt, ap);
	if (n < 0 || (size_t) n >= left)
		abort ();
	loglen[side] += (size_t) n;
}

static void logf_ (const char *fmt, ...)
{
	va_list ap;
	va_start (ap, fmt);
	logv (fmt, ap);
	va_end (ap);
}

static unsigned long long bits64 (double d)
{
	uint64_t u;
	memcpy (&u, &d, sizeof (u));
	return (unsigned long long) u;
}

#define BASIS 1469598103934665603ull
#define PRIME 1099511628211ull
static uint64_t fnv (const void *p, size_t n)
{
	const byte *b = p;
	uint64_t h = BASIS;
	for (size_t i = 0; i < n; i++)
		h = (h ^ b[i]) * PRIME;
	return h;
}

static void record (int i, uint64_t state)
{
	static uint64_t batch = BASIS;
	batch = (batch ^ loglen[PRIMARY]) * PRIME;
	batch = (batch ^ fnv (logs[PRIMARY], loglen[PRIMARY])) * PRIME;
	batch = (batch ^ state) * PRIME;
	if ((i + 1) % BATCH == 0)
	{
		printf ("seeds %d-%d %016llx\n", i + 1 - BATCH, i, (unsigned long long) batch);
		fflush (stdout);
		batch = BASIS;
	}
}

#ifdef GENERATE
static int odd_cases;
static int differences;
static void compare_fast (int i, int nonfinite)
{
	odd_cases += nonfinite;
	if (loglen[PRIMARY] != loglen[FAST] || memcmp (logs[PRIMARY], logs[FAST], loglen[PRIMARY]))
	{
		if (!nonfinite)
		{
			fprintf (stderr, "FAIL: -ffast-math changed a finite trace at seed %d\n", i);
			exit (1);
		}
		differences++;
	}
}
#endif

static int finish (const char *const *names, const long *counts, int n)
{
#ifdef GENERATE
	fprintf (stderr, "engine flags: -O2 -ffast-math differs from IEEE in %d of %d cases (%d eligible for non-finite clock exemption)\n",
		differences, CASES, odd_cases);
#endif
	printf ("outcomes:");
	for (int j = 0; j < n; j++)
		printf (" %s=%ld", names[j], counts[j]);
	printf ("\n");
	return ferror (stdout) != 0;
}
