/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Both area-tree drivers emit one FNV-1a record per block of worlds. Only
 * records go to stdout. Keep diagnostics and outcome floors on stderr. */
#include <inttypes.h>

#define INITIAL UINT64_C(14695981039346656037)
static uint64_t digest = INITIAL;

static void record (const void *bytes, size_t n)
{
	const unsigned char *p = bytes;
	while (n--)
		digest = (digest ^ *p++) * UINT64_C(1099511628211);
}

static void number (int32_t x)
{
	record (&x, sizeof (x));
}

static void block (int end)
{
	printf ("through %d %016" PRIx64 "\n", end, digest);
	digest = INITIAL;
}
