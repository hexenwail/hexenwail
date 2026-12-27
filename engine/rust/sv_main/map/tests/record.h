/* SPDX-License-Identifier: GPL-2.0-or-later
 * Order, lengths, terminal codes and every serialized byte are significant.
 * Each family starts its own stream so a short mutation prefix cannot shift
 * the checklist or title records that follow it. */
#include <stdint.h>
#ifdef ORIGINAL
enum { harness_side = 0 };
#else
enum { harness_side = 1 };
#endif
static uint64_t fingerprint = UINT64_C(14695981039346656037);
static void feed (const void *data, size_t length)
{
	const unsigned char *bytes = data;
	while (length--) fingerprint = (fingerprint ^ *bytes++) * UINT64_C(1099511628211);
}
static void record (const char *name, long index, int status, const void *data, size_t length, int checkpoint)
{
	feed (&status, sizeof status);
	feed (&length, sizeof length);
	feed (data, length);
	if (checkpoint) {
		printf ("record %s %ld %016llx\n", name, index, (unsigned long long)fingerprint);
		fingerprint = UINT64_C(14695981039346656037);
		fflush (stdout);
	}
}
