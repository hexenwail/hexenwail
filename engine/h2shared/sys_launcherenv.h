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
 * launcher both do nothing. Rust owns the protocol; caller storage on the
 * C stack outlives the SDL call and any console error reporting.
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

#define LAUNCHERENV_MAX		16

typedef struct
{
	int	n;
	char	*name[LAUNCHERENV_MAX];	/* into buf */
	char	*ours[LAUNCHERENV_MAX];	/* launcher's value, malloc'd, or NULL */
	char	buf[512];
} launcherenv_t;

void LauncherEnv_Restore (launcherenv_t *e);
void LauncherEnv_Reapply (launcherenv_t *e);

#endif	/* SYS_LAUNCHERENV_H */
