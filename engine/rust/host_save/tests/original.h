/*
 * host_save.h -- savegame commands and hub state for both H2 hosts
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

/* Included once by each host_cmd.c, after the map commands.  SERVERONLY
 * distinguishes h2ded, not the listen binary running with -dedicated. */
#ifndef HX2_HOST_SAVE_H
#define HX2_HOST_SAVE_H

void Host_RemoveGIPFiles (const char *path)
{
	const char	*name;
	char	tempdir[MAX_OSPATH], *p;
	size_t	len;
	fsfind_t	find;

	if (path)
		q_strlcpy(tempdir, path, MAX_OSPATH);
	else	q_strlcpy(tempdir, FS_GetUserdir(), MAX_OSPATH);

	len = strlen(tempdir);
	p = tempdir + len;
	len = sizeof(tempdir) - len;

	name = Sys_FindFirstFile (&find, tempdir, "*.gip");
	while (name)
	{
		q_snprintf (p, len, "/%s", name);
		Sys_unlink (tempdir);
		*p = '\0';
		name = Sys_FindNextFile(&find);
	}

	Sys_FindClose(&find);
}

void Host_DeleteSave (const char *savepath)
{
	char	tmppath[MAX_OSPATH];

	if (strstr(savepath, FS_GetUserdir()) != savepath)
		return;

	Host_RemoveGIPFiles (savepath);
	q_snprintf (tmppath, sizeof(tmppath), "%s/info.dat", savepath);
	Sys_unlink (tmppath);
	Sys_rmdir (savepath);
}

/*
===============
Host_SavegameComment

Writes a SAVEGAME_COMMENT_LENGTH character comment describing the game saved
===============
*/
static void Host_SavegameComment (char *text)
{
	size_t		i;
	char		temp[20];
	const char	*levelname;

	for (i = 0; i < SAVEGAME_COMMENT_LENGTH; i++)
	{
		text[i] = ' ';
	}

/* see SAVEGAME_COMMENT_LENGTH definition in quakedef.h */
	levelname = SV_GetLevelname ();
	i = strlen(levelname);
	if (i > 20)
		i = 20;
	memcpy (text, levelname, i);

	Sys_DateTimeString (temp);
	temp[16] = '\0'; // eliminate seconds
	i = strlen(temp);
	memcpy (text+21, temp, i);

// convert space to _ to make stdio happy
	for (i = 0; i < SAVEGAME_COMMENT_LENGTH; i++)
	{
		if (text[i] == ' ')
			text[i] = '_';
	}

	text[SAVEGAME_COMMENT_LENGTH] = '\0';
}

static qboolean Host_CheckSaveName (const char *name)
{
	if (*name == '.' || strstr(name, ".."))
	{
		Con_Printf ("Invalid save name.\n");
		return false;
	}
	return true;
}

static qboolean Host_CanSave (const char *name)
{
	int i;

	if (!Host_CheckSaveName(name))
		return false;

	for (i = 0; i < svs.maxclients; i++)
	{
		if (svs.clients[i].active && (svs.clients[i].edict->v.health <= 0) )
		{
			Con_Printf ("Can't savegame with a dead player\n");
			return false;
		}
	}
	return true;
}

static qboolean Host_PrepareSave (const char *name, char *savedir, const char *caller)
{
	int err;

	if (SaveGamestate(false) != 0)
		return false;

	FS_MakePath_BUF (FS_USERDIR, &err, savedir, MAX_OSPATH, name);
	if (err)
	{
		Con_Printf ("%s: save directory name too long\n", caller);
		return false;
	}
	if (Sys_mkdir(savedir, false) != 0)
	{
		Con_Printf ("Unable to create save directory\n");
		return false;
	}
	return true;
}

/* A slot stores level GIPs, never the transient hub client snapshot. */
static void Host_UnlinkClientSave (void)
{
	char path[MAX_OSPATH];

	FS_MakePath_BUF (FS_USERDIR, NULL, path, sizeof(path), "clients.gip");
	Sys_unlink (path);
}

static void Host_SnapshotSave (savedata_t *sd, double playtime, float playerclass)
{
	sd->version = SAVEGAME_VERSION;
	Host_SavegameComment (sd->comment);
	memcpy (sd->spawn_parms, svs.clients->spawn_parms, sizeof(sd->spawn_parms));
	sd->current_skill = current_skill;
	q_strlcpy (sd->mapname, sv.name, sizeof(sd->mapname));
	sd->sv_time = playtime;
	sd->maxclients = svs.maxclients;
	sd->deathmatch_val = deathmatch.value;
	sd->coop_val = coop.value;
	sd->teamplay_val = teamplay.value;
	sd->randomclass_val = randomclass.value;
	sd->playerclass_val = playerclass;
	sd->info_mask = info_mask;
	sd->info_mask2 = info_mask2;
}

/* The same prefix for h2ded, the native worker and synchronous web saves.
 * The worker may only read the snapshot. Older engines stop at info_mask2. */
void Host_WriteInfoDat (FILE *f, const savedata_t *sd)
{
	int	i;

	fprintf(f, "%i\n", sd->version);
	fprintf(f, "%s\n", sd->comment);
	for (i = 0; i < NUM_SPAWN_PARMS; i++)
		fprintf(f, "%f\n", sd->spawn_parms[i]);
	fprintf(f, "%d\n", sd->current_skill);
	fprintf(f, "%s\n", sd->mapname);
	fprintf(f, "%f\n", sd->sv_time);
	fprintf(f, "%d\n", sd->maxclients);
	fprintf(f, "%f\n", sd->deathmatch_val);
	fprintf(f, "%f\n", sd->coop_val);
	fprintf(f, "%f\n", sd->teamplay_val);
	fprintf(f, "%f\n", sd->randomclass_val);
	fprintf(f, "%f\n", sd->playerclass_val);
	fprintf(f, "%u\n", sd->info_mask);
	fprintf(f, "%u\n", sd->info_mask2);
#ifndef SERVERONLY
	fprintf(f, "%d\n", sd->inv_artifact);
#endif
}

/*
===============
Host_DeleteSave_f
===============
*/
static void Host_DeleteSave_f (void)
{
	char savename[MAX_OSPATH];
	const char	*p;
	int	err;

	if (cmd_source != src_command)
		return;

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("deletesave <savename> : delete a saved game\n");
		return;
	}

	p = Cmd_Argv(1);
	if (!Host_CheckSaveName(p))
		return;

	FS_MakePath_BUF (FS_USERDIR, &err, savename, sizeof(savename), p);
	if (!err)
		Host_DeleteSave (savename);
}


/*
===============
Host_Loadgame_f
===============
*/
static void Host_Loadgame_f (void)
{
	FILE	*f;
	char		savename[MAX_OSPATH], savedest[MAX_OSPATH];
	char		mapname[MAX_QPATH];
	float		playtime;
	char		str[32768];
	int		version = -1;
	int		i, error_state;
	int		tempi;
	float		tempf;
	edict_t		*ent;
	float		spawn_parms[NUM_SPAWN_PARMS];

	if (cmd_source != src_command)
		return;

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("load <savename> : load a game\n");
		return;
	}

#ifndef SERVERONLY
	cls.demonum = -1;		// stop demo loop in case this fails
	CL_Disconnect();
	Host_WaitForSaveThread();
#endif
	Host_RemoveGIPFiles(NULL);
#ifndef SERVERONLY
	Key_SetDest (key_game);		// remove console or menu
#endif

	FS_MakePath_BUF (FS_USERDIR, &error_state, savename, sizeof(savename), Cmd_Argv(1));
	if (error_state)
	{
		Con_Printf ("%s: save directory name too long\n", __thisfunc__);
		return;
	}
	Con_Printf ("Loading game from %s...\n", savename);

	if (q_snprintf(savedest, sizeof(savedest), "%s/info.dat", savename) >= (int)sizeof(savedest))
	{
		Host_Error ("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
		return;
	}

	f = Sys_fopen (savedest, "r");
	if (!f)
	{
		Host_Error ("%s: ERROR: couldn't open savefile", __thisfunc__);
		return;
	}

	if (fscanf (f, "%i\n", &version) != 1 || version != SAVEGAME_VERSION)
	{
		fclose (f);
		Host_Error ("Savegame is version %i, not %i", version, SAVEGAME_VERSION);
		return;
	}
	/* Width-limited: a save is untrusted input, and an unbounded
	 * %s into a stack buffer is a smash, not a parse error.  The
	 * comment itself is discarded; a missing one is caught by the
	 * checked reads below. */
	fscanf (f, "%32767s\n", str);
	for (i = 0; i < NUM_SPAWN_PARMS; i++)
		fscanf (f, "%f\n", &spawn_parms[i]);
// this silliness is so we can load 1.06 save files, which have float skill values
	if (fscanf (f, "%f\n", &tempf) != 1)
	{
		fclose (f);
		Host_Error ("%s: ERROR: truncated savefile", __thisfunc__);
		return;
	}
	current_skill = (int)(tempf + 0.1);
	Cvar_SetValue ("skill", current_skill);

	Cvar_Set ("deathmatch", "0");
	Cvar_Set ("coop", "0");
	Cvar_Set ("teamplay", "0");
	Cvar_Set ("randomclass", "0");

	/* mapname is MAX_QPATH; without the width limit a long token
	 * in info.dat overflowed it, and without the return check a
	 * truncated one left it uninitialised for LoadGamestate(). */
	if (fscanf (f, "%63s\n", mapname) != 1)
	{
		fclose (f);
		Host_Error ("%s: ERROR: truncated savefile", __thisfunc__);
		return;
	}
	fscanf (f, "%f\n", &playtime);

	tempi = -1;
	fscanf (f, "%d\n", &tempi);
	/* svs.clients was allocated for maxclientslimit at startup
	 * (Host_FindMaxClients), and that is the hard limit: a save
	 * asking for more -- a coop save loaded into a single-player
	 * start, or a corrupt count -- walked every client loop past
	 * the allocation.  Clamp to what exists, as MaxPlayers_f
	 * does for the console command. */
	if (tempi >= 1)
		svs.maxclients = tempi > svs.maxclientslimit ? svs.maxclientslimit : tempi;

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
	if (tempf >= 0)
		Cvar_SetValue ("deathmatch", tempf);

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
	if (tempf >= 0)
		Cvar_SetValue ("coop", tempf);

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
	if (tempf >= 0)
		Cvar_SetValue ("teamplay", tempf);

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
	if (tempf >= 0)
		Cvar_SetValue ("randomclass", tempf);

	tempf = -1;
	fscanf (f, "%f\n", &tempf);
#ifndef SERVERONLY
	if (tempf >= 0)
		Cvar_SetValue ("_cl_playerclass", tempf);
#endif

	// mission pack, objectives strings
	fscanf (f, "%u\n", &info_mask);
	fscanf (f, "%u\n", &info_mask2);

#ifndef SERVERONLY
	/* Optional trailing field: the artifact the player had selected when the
	 * save was written.  Appended after info_mask2 rather than given a new
	 * SAVEGAME_VERSION so saves stay interchangeable in both directions -- an
	 * older engine stops reading here and ignores the extra line, and a save
	 * written before this field existed simply hits EOF, so the fscanf fails
	 * and the selection the running session was already carrying stands.  A
	 * value that is present but out of range (a corrupt info.dat) is a no-op
	 * inside SB_SetSelectedArtifact.  uhexen2-1knr. */
	if (fscanf (f, "%d\n", &tempi) == 1)
		SB_SetSelectedArtifact (tempi);
#endif

	fclose (f);

	Host_RemoveGIPFiles(FS_GetUserdir());

	error_state = Host_CopyFiles(savename, "*.gip", FS_GetUserdir());
	if (error_state)
	{
		Host_Error ("%s: The game could not be loaded properly!", __thisfunc__);
		return;
	}

	if (LoadGamestate(mapname, NULL, 2) != 0)
	{
#ifndef SERVERONLY
		/* Only a failed load leaves the console up. Hub transitions and
		 * restart restore can recover by spawning the map instead. */
		Key_SetDest (key_console);
#endif
		return;
	}

	SV_SaveSpawnparms ();

	ent = EDICT_NUM(1);

#ifndef SERVERONLY
	Cvar_SetValue ("_cl_playerclass", ent->v.playerclass);
#endif
	if (sv_globals.cl_playerclass)
		*sv_globals.cl_playerclass = ent->v.playerclass;

	svs.clients->playerclass = ent->v.playerclass;

	sv.paused = true;		// pause until all clients connect
	sv.loadgame = true;
#ifndef SERVERONLY
	q_strlcpy (sv.lastsave, Cmd_Argv(1), sizeof(sv.lastsave));	/* sv_autoload, #410 */

	if (cls.state != ca_dedicated)
	{
		CL_EstablishConnection ("local");
		Host_Reconnect_f ();
	}
#endif
}

static void Host_GIPPath (char *path, const char *level, qboolean clients_only)
{
	int err;

	if (clients_only)
		FS_MakePath_BUF (FS_USERDIR, &err, path, MAX_OSPATH, "clients.gip");
	else
		FS_MakePath_VABUF (FS_USERDIR, &err, path, MAX_OSPATH, "%s.gip", level);
	if (err)
		Host_Error ("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
}

int SaveGamestate (qboolean ClientsOnly)
{
	FILE	*f;
	edict_t		*ent;
	int		i, error_state;
	int		end = ClientsOnly ? svs.maxclients + 1 : sv.num_edicts;
	char		savename[MAX_OSPATH];
	char		comment[SAVEGAME_COMMENT_LENGTH+1];

	Host_GIPPath (savename, sv.name, ClientsOnly);
	f = Sys_fopen (savename, "w");
	if (!f)
	{
		error_state = -1;
		Con_Printf ("%s: Unable to open %s for writing!\n", __thisfunc__, savename);
		goto finish;
	}

	fprintf (f, "%i\n", SAVEGAME_VERSION);

	if (!ClientsOnly)
	{
		Host_SavegameComment (comment);
		fprintf (f, "%s\n", comment);
		fprintf (f, "%f\n", skill.value);
		fprintf (f, "%s\n", sv.name);
		fprintf (f, "%f\n", sv.time);

	// write the light styles
		for (i = 0; i < MAX_LIGHTSTYLES; i++)
		{
			if (sv.lightstyles[i])
				fprintf (f, "%s\n", sv.lightstyles[i]);
			else
				fprintf (f, "m\n");
		}
		SV_SaveEffects (f);
	}
	INV_SavePages (f);
	if (!ClientsOnly)
	{
		fprintf (f, "-1\n");
		ED_WriteGlobals (f);
	}

	host_client = svs.clients;
	// save the client states
	for (i = 1; i < end; i++)
	{
		ent = EDICT_NUM(i);
		if ((int)ent->v.flags & FL_ARCHIVE_OVERRIDE)
			continue;
		if (ClientsOnly)
		{
			if (host_client->active)
			{
				fprintf (f, "%i\n", i);
				ED_Write (f, ent);
				fflush (f);
			}
			host_client++;
		}
		else
		{
			fprintf (f, "%i\n", i);
			ED_Write (f, ent);
			fflush (f);
		}
	}

	error_state = ferror(f);
	fclose (f);

finish:
	if (error_state)
		Host_Error ("%s: The level could not be saved properly!", __thisfunc__);

	return error_state;
}

#ifdef SERVERONLY
/* Unlike SV_ClientInventoryPage, h2ded only searches the first maxclients
 * pages and leaves the old pointer alone if none is free or matches. */
static void Host_RestoreInventoryPage (client_t *client, int clientnum)
{
	int j;

	for (j = 0; j < svs.maxclients; j++)
	{
		ex_inventory_page_t *page = &sv.ex_inventory_pages[j];
		if (page->id && page->client_id != clientnum)
			continue;
		client->ex_inventory = page;
		if (!page->id)
			page->id = ++sv.next_page_id;
		break;
	}
}
#endif

static void RestoreClients (int ClientsMode)
{
	int		i, j;
	edict_t		*ent;
	double		time_diff;

	if (LoadGamestate(NULL, NULL, 1) != 0)
		return;

/* O.S. -- mode 3 is only in response to the single player game "restart restore"
 * command issued by progs.dat::client.hc::respawn() function.  No level change,
 * just respawning in the same map with the same playtime from when clients.gip
 * was saved, therefore there _CANNOT_ be a time_diff.  See uhexen2 bug #2176023:
 * http://sourceforge.net/tracker/?group_id=124987&atid=701006&aid=2176023&func=detail
 */
	time_diff = (ClientsMode == 3) ? 0 : sv.time - old_svtime;

	for (i = 0, host_client = svs.clients; i < svs.maxclients; i++, host_client++)
	{
		if (host_client->active)
		{
			ent = host_client->edict;

			//ent->v.colormap = NUM_FOR_EDICT(ent);
			ent->v.team = (host_client->colors & 15) + 1;
			ent->v.netname = PR_SetEngineString(host_client->name);
			ent->v.playerclass = host_client->playerclass;

			// copy spawn parms out of the client_t
			for (j = 0; j < NUM_SPAWN_PARMS; j++)
				sv_globals.parm[j] = host_client->spawn_parms[j];
			// call the spawn function
			*sv_globals.time = sv.time;
			*sv_globals.self = EDICT_TO_PROG(ent);
			G_FLOAT(OFS_PARM0) = time_diff;
			PR_ExecuteProgram (*sv_globals.ClientReEnter, "ClientReEnter");

#ifdef SERVERONLY
			Host_RestoreInventoryPage (host_client, i);
#else
			host_client->ex_inventory = SV_ClientInventoryPage (i);
#endif
		}
	}
	SaveGamestate (true);
}

static int LoadGamestate (const char *level, const char *startspot, int ClientsMode)
{
	FILE	*f;
	char		savename[MAX_OSPATH];
	char		mapname[MAX_QPATH];
	float		playtime, sk;
	char		str[32768];
	const char	*start;
	int		i, r;
	edict_t		*ent;
	int		entnum;
	int		version = -1;
	qboolean	auto_correct = false;

	if (ClientsMode == 1 && !sv.active)
	{
		Con_Printf ("%s: server not active\n", __thisfunc__);
		return -1;
	}
	Host_GIPPath (savename, level, ClientsMode == 1);
	if (ClientsMode == 0)
		Con_Printf ("Loading game from %s...\n", savename);

	f = Sys_fopen (savename, "r");
	if (!f)
	{
		if (ClientsMode == 2) /* caller: Host_Loadgame_f() */
			Host_Error ("%s: ERROR: couldn't open savefile", __thisfunc__);

		return -1;
	}

	if (fscanf (f, "%i\n", &version) != 1 || version != SAVEGAME_VERSION)
	{
		fclose (f);
		Host_Error ("Savegame is version %i, not %i", version, SAVEGAME_VERSION);
		return -1;
	}

	if (ClientsMode != 1)
	{
		/* Width-limited and checked, as in Host_Loadgame_f():
		 * mapname is MAX_QPATH, str is the 32K edict buffer, and
		 * sk/playtime feed Cvar_SetValue and sv.time, so a
		 * truncated .gip must fail here rather than spawn a map
		 * named by stack garbage. */
		fscanf (f, "%32767s\n", str);
		if (fscanf (f, "%f\n", &sk) != 1 ||
		    fscanf (f, "%63s\n", mapname) != 1 ||
		    fscanf (f, "%f\n", &playtime) != 1)
		{
			fclose (f);
			Host_Error ("%s: ERROR: truncated savefile", __thisfunc__);
			return -1;
		}
		Cvar_SetValue ("skill", sk);

		SV_SpawnServer (mapname, startspot);
		if (!sv.active)
		{
			fclose (f);
			Con_Printf ("Couldn't load map\n");
#ifndef SERVERONLY
			SCR_EndLoadingPlaque ();
#endif
			return -1;
		}

		SV_LoadLightstyles (f, str);
		SV_LoadEffects(f);
	}
	/* Both level saves and clients.gip have this header before the first
	 * edict, even when there are no pages (#850). */
	SV_LoadInventory (f);

#ifndef SERVERONLY
	ED_ResetDroppedFields ();
#endif

	while (!feof(f))
	{
		fscanf (f, "%i\n", &entnum);
		for (i = 0; i < (int) sizeof(str) - 1; i++)
		{
			r = fgetc (f);
			if (r == EOF || !r)
				break;
			str[i] = r;
			if (r == '}')
			{
				i++;
				break;
			}
		}
		if (i == (int) sizeof(str) - 1)
		{
			fclose (f);
			Host_Error ("%s: Loadgame buffer overflow", __thisfunc__);
		}
		str[i] = 0;
		start = COM_Parse(str);
		if (!com_token[0])
			break;		// end of file
		if (strcmp(com_token,"{"))
		{
			fclose (f);
			Host_Error ("%s: First token isn't a brace", __thisfunc__);
		}

		// parse an edict
		if (entnum == -1)
		{
			ED_ParseGlobals (start);
			// Need to restore this
			*sv_globals.startspot = PR_SetEngineString(sv.startspot);
		}
		else
		{
			ent = EDICT_NUM(entnum);
			/* default to active edict: ED_ParseEdict() set it
			 * to free if it really is free.  cf. ED_Write()  */
			ent->free = false;
			/* ED_ParseEdict() will always memset ent->v to 0,
			 * because SaveGamestate() doesn't write entnum 0 */
			ED_ParseEdict (start, ent);

			if (ClientsMode == 1 || ClientsMode == 2 || ClientsMode == 3)
				ent->v.stats_restored = true;

			// link it into the bsp tree
			if (!ent->free)
			{
				if (entnum >= sv.num_edicts)
				{
				/* This is necessary to restore "generated" edicts which were
				 * not available during the map parsing by ED_LoadFromFile().
				 * This includes items dropped by monsters, items "dropped" by
				 * an item_spawner such as the "prizes" in the Temple of Mars
				 * (romeric5), a health sphere generated by the Crusader's
				 * Holy Strength ability, or a respawning-candidate killed
				 * monster in the expansion pack's nightmare mode. -- THOMAS */
				/* Moved this into the if (!ent->free) construct: less debug
				 * chatter.  Even if this skips a free edict in between, the
				 * skipped free edict wasn't parsed by ED_LoadFromFile() and
				 * it will remain as a freed edict. (There is no harm because
				 * we are dealing with extra edicts not originally present in
				 * the map.)  -- O.S. */
					Con_DPrintf("%s: entnum %d >= sv.num_edicts (%d)\n",
							__thisfunc__, entnum, sv.num_edicts);
					sv.num_edicts = entnum + 1;
				}

				SV_LinkEdict (ent, false);
				if (ent->v.modelindex && ent->v.model)
				{
					i = SV_ModelIndex(PR_GetString(ent->v.model));
					if (i != ent->v.modelindex)
					{
						ent->v.modelindex = i;
						auto_correct = true;
					}
				}
			}
		}
	}

	fclose (f);

#ifndef SERVERONLY
	/* A savegame carries no fingerprint of the gamecode that wrote it:
	 * Host_Loadgame_f validates SAVEGAME_VERSION and nothing else, and
	 * progs->crc is never consulted on load (it gates CLASS_DEMON and
	 * PR_LoadProgs's globals layout, nothing here).  Entity state is
	 * field-name/value text, so a save crossed onto a progs.dat with a
	 * different field set LOADS -- ED_ParseEdict just skips every key it
	 * cannot place, one Con_Printf at a time, and the player gets their
	 * game back with state missing and no idea why.
	 *
	 * Say it once, plainly, at the end, where it is not buried in the
	 * per-key noise.  Deliberately NOT a refusal: rejecting on a mismatch
	 * would break saves from other engines and from every mod, which is a
	 * far bigger blast radius than the problem.  uhexen2-acew. */
	{
		int dropped = ED_DroppedFields ();
		if (dropped > 0)
			Con_Printf ("WARNING: %d saved field%s could not be restored.\n"
				    "This save was written by different gamecode; some entity state is lost.\n",
				    dropped, (dropped == 1) ? "" : "s");
	}
#endif

	if (ClientsMode == 0)
	{
		sv.time = playtime;
		sv.paused = true;
		*sv_globals.serverflags = svs.serverflags;
		RestoreClients (0);
	}
	else if (ClientsMode == 2)
	{
		sv.time = playtime;
	}
	else if (ClientsMode == 3)
	{
		sv.time = playtime;
		*sv_globals.serverflags = svs.serverflags;
		RestoreClients (3);
	}

	if (ClientsMode != 1 && auto_correct)
	{
		Con_DPrintf("*** Auto-corrected model indexes!\n");
	}

	return 0;
}

#endif /* HX2_HOST_SAVE_H */
