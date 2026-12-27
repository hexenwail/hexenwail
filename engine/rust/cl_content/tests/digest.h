/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <inttypes.h>

/* Compact, stable representation of large renderer images. */
#define FNV_OFFSET UINT64_C(14695981039346656037)
static uint64_t digest (uint64_t h, const void *data, size_t len)
{
	const unsigned char *p = data;
	for (size_t i = 0; i < len; i++)
		h = (h ^ p[i]) * UINT64_C(1099511628211);
	return h;
}
