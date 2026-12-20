/* update_version_test.c -- stable release comparisons without network I/O.
 * Copyright (C) 2026 Hexenwail contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include "update_version.h"

int main (void)
{
	static const int installed[] = { 0, 8, 1, 9 };
	static const struct { const char *reply; size_t len; int expected; } cases[] = {
#define CASE(reply, result) { reply, sizeof(reply) - 1, result }
		CASE (UPDATE_REDIRECT "0.8.1.9", 0),
		CASE (UPDATE_REDIRECT "0.8.1", 0),
		CASE (UPDATE_REDIRECT "0.8.0.99", 0),
		CASE (UPDATE_REDIRECT "0.8.1.10", 1),
		CASE (UPDATE_REDIRECT "0.8.2", 1),
		CASE (UPDATE_REDIRECT "0.10.0.0", 1),
		CASE (UPDATE_REDIRECT "1.0.0", 1),
		CASE (UPDATE_REDIRECT "1.0.0-beta.r2", -1),
		CASE (UPDATE_REDIRECT "1.0", -1),
		CASE (UPDATE_REDIRECT "1..1", -1),
		CASE (UPDATE_REDIRECT "1.0.1.", -1),
		CASE (UPDATE_REDIRECT "1.0.1.2.3", -1),
		CASE (UPDATE_REDIRECT "1.00.2", -1),
		CASE (UPDATE_REDIRECT "1.0.2\0junk", -1),
		CASE (UPDATE_REDIRECT "1.0.2\nquit", -1),
		CASE (UPDATE_REDIRECT "1.0.2?redirect=evil", -1),
		CASE (UPDATE_REDIRECT "1.0.99999999999999999", -1),
		CASE ("302 https://example.org/releases/tag/1.0.0", -1),
		CASE ("200 " UPDATE_RELEASES "tag/1.0.0", -1),
		CASE ("", -1)
#undef CASE
	};
	size_t i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		int result = Update_ParseReply (cases[i].reply, cases[i].len, installed);
		if (result != cases[i].expected)
		{
			fprintf (stderr, "case %u: got %d, expected %d\n",
				 (unsigned)i, result, cases[i].expected);
			return 1;
		}
	}
	return 0;
}
