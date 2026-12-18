/* va() is used to build path names, so a full MAX_OSPATH path must come
 * back whole: upstream uHexen2 "common.c, va(): make VA_BUFFERLEN the
 * maximum of 1024 or MAX_OSPATH".  Also pins the four-buffer rotation the
 * callers rely on when they hold more than one result at a time. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "quakedef.h"

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	(void)flags;
	(void)fmt;
}

int main (void)
{
	static char path[MAX_OSPATH];
	const char *a, *b, *c, *d, *e;
	size_t n = sizeof(path) - 1;

	memset (path, 'x', n);
	path[0] = '/';
	path[n] = '\0';

	/* the longest path the OS accepts survives a round trip */
	a = va ("%s", path);
	assert (strlen(a) == n);
	assert (!strcmp(a, path));

	/* four live results, the fifth reuses the first buffer */
	a = va ("%d", 1);
	b = va ("%d", 2);
	c = va ("%d", 3);
	d = va ("%d", 4);
	assert (!strcmp(a, "1") && !strcmp(b, "2") && !strcmp(c, "3") && !strcmp(d, "4"));
	e = va ("%d", 5);
	assert (e == a);

	printf ("va_test: OK (MAX_OSPATH %d)\n", MAX_OSPATH);
	return 0;
}
