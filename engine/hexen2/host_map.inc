/* Server transitions shared by the two H2 host_cmd.c files. Keep the
 * command entry points' diagnostics, including the caller in Host_Error. */

static void Host_BeginMap (void)
{
	info_mask = 0;
	info_mask2 = (!coop.integer && deathmatch.integer) ? 0x80000000 : 0;
	svs.serverflags = 0;		// haven't completed an episode yet

	/* Only map starts a new campaign. Level changes, restarts and save
	 * loads must stay on the gamecode the campaign began with (#737). */
	PR_LatchGamecode ();
}

static void Host_Changelevel (const char *caller, qboolean hub)
{
	char	level[MAX_QPATH];
	char	spot[MAX_QPATH];
	const char *startspot = NULL;

	if (Cmd_Argc() < 2)
	{
		if (hub)
			Con_Printf ("changelevel2 <levelname> : continue game on a new level in the unit\n");
		else
			Con_Printf ("changelevel <levelname> : continue game on a new level\n");
		return;
	}
	if (!Host_CanChangelevel ())
		return;

	q_snprintf (level, sizeof(level), "maps/%s.bsp", Cmd_Argv(1));
	if (!FS_FileExists(level, NULL))
		Host_Error ("%s: cannot find map %s", caller, level);

	q_strlcpy (level, Cmd_Argv(1), sizeof(level));
#ifndef SERVERONLY
	/* Back to the same map is how a parm7 death restarts (client.hc). */
	if (!q_strcasecmp (sv.name, level) && Host_AutoLoad ())
		return;
#endif
	if (Cmd_Argc() > 2)
	{
		q_strlcpy (spot, Cmd_Argv(2), sizeof(spot));
		startspot = spot;
	}

	SV_SaveSpawnparms ();
#if !defined(SERVERONLY) && !defined(__EMSCRIPTEN__)
	Host_WaitForSaveThread ();
#endif
	if (hub)
	{
		old_svtime = sv.time;
		if (SaveGamestate(false) != 0)
			return;
		if (LoadGamestate(level, startspot, 0) == 0)
			return;
	}

	SV_SpawnServer (level, startspot);
	if (!sv.active)
		Host_Error ("%s: cannot run map %s", caller, level);
	if (hub)
		RestoreClients (0);
}

static void Host_Changelevel_f (void)
{
	Host_Changelevel (__thisfunc__, false);
}

static void Host_Changelevel2_f (void)
{
	Host_Changelevel (__thisfunc__, true);
}

static void Host_Restart (const char *caller)
{
	char	mapname[MAX_QPATH];
	char	startspot[MAX_QPATH];
	qboolean restore;

	/* Spawning clears sv, including both strings. */
	q_strlcpy (mapname, sv.name, sizeof(mapname));
	q_strlcpy (startspot, sv.startspot, sizeof(startspot));
	restore = Cmd_Argc() == 2 && !q_strcasecmp (Cmd_Argv(1), "restore");
	if (restore && LoadGamestate(mapname, startspot, 3) == 0)
		return;

#ifdef VM_CALLBACKS
	/* A failed settling frame can leave sv.active set. */
	if (SV_TrySpawnServer (mapname, startspot))
		return;
#else
	SV_SpawnServer (mapname, startspot);
#endif
	if (!sv.active)
		Host_Error ("%s: cannot restart map %s", caller, mapname);
	if (restore)
		RestoreClients (0);
}
