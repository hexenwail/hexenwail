/* Q_FindFirstFile on a directory whose path is longer than 256 bytes.
 * The Unix walker stat()s "<dir>/<name>" through a fixed buffer; at 256
 * bytes it truncated the path, stat failed and every file was skipped.
 * Port of upstream uHexen2 "utils/util_io.c: use MAX_OSPATH for filename
 * arrays". */
#include "q_stdinc.h"
#include "arch_def.h"
#include "util_io.h"
#include <sys/stat.h>

int main (void)
{
	char	dir[MAX_OSPATH], file[MAX_OSPATH + 16], *slash;
	const char	*name;
	FILE	*f;
	int	found = 0, len;

	strcpy (dir, "/tmp/util_find_test.XXXXXX");
	if (!mkdtemp (dir))
		return 2;
	/* grow it past 256 bytes, one 50-byte component at a time */
	while (strlen(dir) <= 300)
	{
		strcat (dir, "/ddddddddddddddddddddddddddddddddddddddddddddddddd");
		if (mkdir (dir, 0700) != 0)
			return 2;
	}
	snprintf (file, sizeof(file), "%s/sample.lmp", dir);
	if ((f = fopen (file, "wb")) == NULL)
		return 2;
	fclose (f);

	for (name = Q_FindFirstFile (dir, "*.lmp"); name; name = Q_FindNextFile ())
		found += !strcmp (name, "sample.lmp");
	Q_FindClose ();
	len = (int)strlen (dir);

	remove (file);
	while (strlen(dir) > strlen("/tmp/util_find_test.XXXXXX"))
	{
		rmdir (dir);
		slash = strrchr (dir, '/');
		*slash = '\0';
	}
	rmdir (dir);

	printf ("util_find_test: %s (path length %d)\n",
		found == 1 ? "OK" : "FAIL", len);
	return found == 1 ? 0 : 1;
}
