#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sys_launcherenv.h"

/*
 * sys_launcherenv.h hands a spawned host program (the browser behind a console
 * link) the player's environment instead of the nix launcher's GL overrides.
 *
 * No arguments: unit mode, the protocol driven by hand -- a value the player
 * had comes back, one the player never had is unset, nothing listed is
 * touched, a child process (popen) sees the restored values, and Reapply puts
 * the launcher's back exactly.
 *
 * --expect NAME=VALUE ... : run under the real scripts/nix-gl-env.sh
 * (checks.portable-gl does).  After Restore each NAME must be VALUE, or unset
 * for "NAME=".  After Reapply every listed variable must be back to what the
 * launcher set.  That ties the shell side of the protocol to the C side.
 */

static int failures;

static void Check (int ok, const char *what)
{
	printf ("%s - %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		failures++;
}

static int Is (const char *name, const char *want)	/* want NULL: unset */
{
	const char *v = getenv (name);
	if (!want)
		return v == NULL;
	return v && !strcmp (v, want);
}

/* what a child process sees, through the real environ */
static int ChildSees (const char *name, const char *want)
{
	char	cmd[256], out[256] = "";
	FILE	*p;

	snprintf (cmd, sizeof(cmd), "printf '%%s' \"${%s-<unset>}\"", name);
	p = popen (cmd, "r");
	if (!p)
		return 0;
	if (!fgets (out, sizeof(out), p))
		out[0] = 0;
	pclose (p);
	return !strcmp (out, want ? want : "<unset>");
}

static void Unit (void)
{
	launcherenv_t	e;

	/* no launcher: nothing happens */
	unsetenv ("HEXENWAIL_LAUNCHER_ENV");
	setenv ("LT_A", "launcher-a", 1);
	LauncherEnv_Restore (&e);
	Check (e.n == 0 && Is ("LT_A", "launcher-a"), "no HEXENWAIL_LAUNCHER_ENV: environment untouched");
	LauncherEnv_Reapply (&e);

	/* LT_A: player had a value.  LT_B: player had none.  LT_C: not listed.
	 * LT_A listed twice, as a nested launch would. */
	setenv ("HEXENWAIL_LAUNCHER_ENV", "LT_A LT_B LT_A", 1);
	setenv ("HEXENWAIL_ORIG_LT_A", "player-a", 1);
	unsetenv ("HEXENWAIL_ORIG_LT_B");
	setenv ("LT_A", "launcher-a", 1);
	setenv ("LT_B", "launcher-b", 1);
	setenv ("LT_C", "untouched", 1);

	LauncherEnv_Restore (&e);
	Check (Is ("LT_A", "player-a"), "restore: a value the player had comes back");
	Check (Is ("LT_B", NULL), "restore: a variable the player never had is unset");
	Check (Is ("LT_C", "untouched"), "restore: an unlisted variable is not touched");
	Check (e.n == 2, "restore: a name listed twice is handled once");
	Check (ChildSees ("LT_A", "player-a") && ChildSees ("LT_B", NULL),
		"restore: a child process sees the player's environment");

	LauncherEnv_Reapply (&e);
	Check (Is ("LT_A", "launcher-a") && Is ("LT_B", "launcher-b"),
		"reapply: the launcher's values are back");
	Check (ChildSees ("LT_A", "launcher-a"), "reapply: a later child sees the launcher's values");
	Check (e.n == 0, "reapply: state cleared");
}

static void Expect (int argc, char **argv)
{
	launcherenv_t	e;
	char	*listed[LAUNCHERENV_MAX], *before[LAUNCHERENV_MAX];
	char	list[512], *tok, msg[600];
	int	n = 0, i, back = 1;
	const char	*v;

	v = getenv ("HEXENWAIL_LAUNCHER_ENV");
	Check (v && *v, "the launcher recorded what it changed (HEXENWAIL_LAUNCHER_ENV)");
	if (!v)
		return;
	snprintf (list, sizeof(list), "%s", v);
	for (tok = strtok (list, " "); tok && n < LAUNCHERENV_MAX; tok = strtok (NULL, " "))
	{
		v = getenv (tok);
		listed[n] = tok;
		before[n++] = v ? strdup (v) : NULL;
	}

	LauncherEnv_Restore (&e);
	for (i = 2; i < argc; i++)
	{
		char	name[128], *eq = strchr (argv[i], '=');
		if (!eq || (size_t)(eq - argv[i]) >= sizeof(name))
			continue;
		memcpy (name, argv[i], eq - argv[i]);
		name[eq - argv[i]] = 0;
		snprintf (msg, sizeof(msg), "restored for a child: %s=%s", name, eq[1] ? eq + 1 : "(unset)");
		Check (ChildSees (name, eq[1] ? eq + 1 : NULL), msg);
	}
	LauncherEnv_Reapply (&e);

	for (i = 0; i < n; i++)
		if (!Is (listed[i], before[i]))
		{
			snprintf (msg, sizeof(msg), "reapply lost the launcher's %s", listed[i]);
			Check (0, msg);
			back = 0;
		}
	if (back)
		Check (1, "reapply: every variable the launcher set is back");
}

int main (int argc, char **argv)
{
	if (argc > 1 && !strcmp (argv[1], "--expect"))
		Expect (argc, argv);
	else
		Unit ();
	if (failures)
	{
		printf ("launcherenv: %d failed\n", failures);
		return 1;
	}
	printf ("launcherenv: all passed\n");
	return 0;
}
