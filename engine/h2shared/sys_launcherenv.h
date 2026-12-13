/* sys_launcherenv.h -- undo the nix launcher's environment for a child process
 *
 * The nix package starts the engine through scripts/nix-gl-env.sh, which
 * points the GL and Vulkan loaders at the Mesa built with the engine.  Right
 * for this process, wrong for any host program it starts: our Mesa needs our
 * glibc, so a browser on an older distro handed our LD_LIBRARY_PATH and vendor
 * lists loses its GPU.  The launcher names every variable it changed in
 * HEXENWAIL_LAUNCHER_ENV (space-separated) and keeps each prior value, if
 * there was one, as HEXENWAIL_ORIG_<name>.
 *
 * LauncherEnv_Restore puts the player's values back (unsetting what the player
 * never had) and remembers the launcher's; LauncherEnv_Reapply undoes that.
 * Bracket anything that spawns a host program with the two; without the
 * launcher both do nothing.  Header-only so engine/tests/launcherenv_test.c
 * and checks.portable-gl can run it against the real launcher script.
 *
 * POSIX only (setenv/unsetenv): the launcher exists only in the nix package.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef SYS_LAUNCHERENV_H
#define SYS_LAUNCHERENV_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LAUNCHERENV_MAX		16

typedef struct
{
	int	n;
	char	*name[LAUNCHERENV_MAX];	/* into buf */
	char	*ours[LAUNCHERENV_MAX];	/* launcher's value, malloc'd, or NULL */
	char	buf[512];
} launcherenv_t;

static void LauncherEnv_Restore (launcherenv_t *e)
{
	const char	*list = getenv ("HEXENWAIL_LAUNCHER_ENV");
	const char	*v;
	char	origname[160];
	char	*tok;

	e->n = 0;
	if (!list || !*list || strlen (list) >= sizeof(e->buf))
		return;
	strcpy (e->buf, list);
	for (tok = strtok (e->buf, " "); tok && e->n < LAUNCHERENV_MAX; tok = strtok (NULL, " "))
	{
		int	i, dup = 0;

		/* a name listed twice (nested launch) must not save the
		 * already-restored value as "ours" */
		for (i = 0; i < e->n; i++)
			if (!strcmp (e->name[i], tok))
				dup = 1;
		if (dup)
			continue;
		if ((size_t) snprintf (origname, sizeof(origname), "HEXENWAIL_ORIG_%s", tok) >= sizeof(origname))
			continue;
		v = getenv (tok);
		e->name[e->n] = tok;
		e->ours[e->n] = v ? strdup (v) : NULL;
		v = getenv (origname);
		if (v)
			setenv (tok, v, 1);
		else
			unsetenv (tok);
		e->n++;
	}
}

static void LauncherEnv_Reapply (launcherenv_t *e)
{
	int	i;

	for (i = 0; i < e->n; i++)
	{
		if (e->ours[i])
		{
			setenv (e->name[i], e->ours[i], 1);
			free (e->ours[i]);
			e->ours[i] = NULL;
		}
		else
			unsetenv (e->name[i]);
	}
	e->n = 0;
}

#endif	/* SYS_LAUNCHERENV_H */
