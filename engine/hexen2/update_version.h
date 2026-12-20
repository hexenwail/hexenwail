/* update_version.h -- validate GitHub's latest-release redirect.
 * Copyright (C) 2026 Hexenwail contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef UPDATE_VERSION_H
#define UPDATE_VERSION_H

#include <string.h>

#define UPDATE_RELEASES "https://github.com/hexenwail/hexenwail/releases/"
#define UPDATE_REDIRECT "302 " UPDATE_RELEASES "tag/"

/* Only bare X.Y.Z or X.Y.Z.R, with an omitted revision worth zero. The
 * three-digit limit keeps both arithmetic and the menu label bounded. Never
 * display a partial tag, even when its first component alone beats ours. */
static int Update_ParseReply (const char *reply, size_t len, const int installed[4])
{
	const size_t prefix = sizeof(UPDATE_REDIRECT) - 1;
	size_t pos = prefix;
	int i, cmp = 0;

	if (len < prefix || memcmp (reply, UPDATE_REDIRECT, prefix))
		return -1;
	for (i = 0; i < 4; i++)
	{
		size_t start = pos;
		int n = 0;

		while (pos < len && reply[pos] >= '0' && reply[pos] <= '9')
		{
			if (pos - start == 3 || (pos != start && reply[start] == '0'))
				return -1;
			n = n * 10 + (reply[pos++] - '0');
		}
		if (pos == start)
			return -1;
		if (!cmp)
			cmp = n - installed[i];
		if (pos == len)
			return i < 2 ? -1 : (cmp > 0);
		if (reply[pos++] != '.')
			return -1;
	}
	return -1;
}

#endif
