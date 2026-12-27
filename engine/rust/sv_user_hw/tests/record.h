/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * FNV-1a over observable state, never process addresses or struct padding.
 */
#include <inttypes.h>

static uint64_t digest;

static void begin_record(void)
{
	digest = UINT64_C(14695981039346656037);
}

static void append_bytes(const void *data, size_t size)
{
	const unsigned char *p = data;
	while (size--)
		digest = (digest ^ *p++) * UINT64_C(1099511628211);
}

#define APPEND(value) append_bytes(&(value), sizeof(value))
