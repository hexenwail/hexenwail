/* SPDX-License-Identifier: GPL-2.0-or-later
 * The audit runs IEEE C and the engine-flag C copy. Replay runs Rust alone.
 * Only PRIMARY contributes records, with field lengths and case boundaries.
 */
#ifdef ORACLE
enum { PRIMARY, FAST, NSIDES };
#else
enum { PRIMARY, NSIDES };
#endif

static uint64_t digest = 14695981039346656037ull;

static void mix (uint64_t word)
{
	digest = (digest ^ word) * 1099511628211ull;
}

static void record (const void *data, size_t len)
{
	const unsigned char *p = data;
	uint64_t word;

	mix (len);
	while (len >= sizeof (word))
	{
		memcpy (&word, p, sizeof (word));
		mix (word);
		p += sizeof (word);
		len -= sizeof (word);
	}
	while (len--)
		mix (*p++);
}
#define RECORD(field) record (&(field), sizeof (field))

static void end_case (long index)
{
	long count = index + 1;
	mix (index);
	if (count == 1 || count == 10 || count == 100 || count % 1000 == 0)
	{
		printf ("batch %ld %016llx\n", count, (unsigned long long) digest);
		fflush (stdout);
		digest = 14695981039346656037ull;
	}
}
