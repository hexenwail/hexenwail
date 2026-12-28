/*
 * host_cmd.c -- console commands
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

#ifdef SERVERONLY
/*
===============
Host_Savegame_f
===============
*/
static void Host_Savegame_f (void)
{
	FILE	*f;
	int		error_state;
	char		savedest[MAX_OSPATH];
	savedata_t	sd;
	const char	*p;

	if (cmd_source != src_command)
		return;

	if (!sv.active)
	{
		Con_Printf ("Server not active\n");
		return;
	}

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("save <savename> : save a game\n");
		return;
	}

	p = Cmd_Argv(1);
	if (!Host_CanSave(p) || !Host_PrepareSave(p, savedest, __thisfunc__))
		return;

	Host_RemoveGIPFiles(savedest);
	Host_UnlinkClientSave ();
	Con_Printf ("Saving game to %s...\n", savedest);

	error_state = Host_CopyFiles(FS_GetUserdir(), "*.gip", savedest);
	if (error_state)
		goto finish;

	FS_MakePath_VABUF (FS_USERDIR, &error_state, savedest, sizeof(savedest), "%s/info.dat", p);
	if (error_state)
	{
		Host_Error ("%s: %d: string buffer overflow!", __thisfunc__, __LINE__);
		return;
	}
	f = Sys_fopen (savedest, "w");
	if (!f)
	{
		error_state = 1;
		Con_Printf ("%s: Unable to open %s for writing!\n", __thisfunc__, savedest);
		goto finish;
	}

	/* h2ded writes the server clock directly and a dummy local class. */
	Host_SnapshotSave (&sd, sv.time, 1.0f);
	Host_WriteInfoDat (f, &sd);

	error_state = ferror(f);
	fclose(f);

finish:
	if (error_state)
		Host_Error ("%s: The game could not be saved properly!", __thisfunc__);
}
#else
static void Host_SubmitSave(const savedata_t *sd);
/*
===============
Host_SaveGameToName

The body of the save command, addressed by name rather than by Cmd_Argv, so
something other than a player at the console can ask for a save.  Split out for
the autosave (uhexen2-a5nn.31), which wants exactly this and no second argument
-- upstream's autosave passes one to its own save command, and growing ours to
match would put an argument at the console that nobody asked for.

Returns false and says why if it declines.  `quiet` suppresses the "Saving game
to ..." line only; refusals are always printed, because a save that did not
happen is worth a line whoever asked for it.
===============
*/
qboolean Host_SaveGameToName (const char *p, qboolean quiet)
{
	char		savedir[MAX_OSPATH];
	savedata_t	sd;

	if (!p || !*p)
	{
		Con_Printf ("Invalid save name.\n");
		return false;
	}

	if (!Host_CanSave(p))
		return false;

	if (Host_IsSaving()) {
		Con_Printf ("Save: waiting for previous save to finish...\n");
		Host_WaitForSaveThread();
	}

	if (!Host_PrepareSave(p, savedir, __thisfunc__))
		return false;
	Host_UnlinkClientSave ();
	if (!quiet)
		Con_Printf ("Saving game to %s...\n", savedir);

	/* Preserve the listen snapshot's float precision and client-only tail. */
	memset (&sd, 0, sizeof(sd));
	Host_SnapshotSave (&sd, (float)sv.time, cl_playerclass.value);
	sd.inv_artifact = SB_GetSelectedArtifact ();
	FS_MakePath_BUF (FS_USERDIR, NULL, sd.savedest, sizeof(sd.savedest), p);
	q_strlcpy (sd.userdir, FS_GetUserdir(), sizeof(sd.userdir));
	Host_SubmitSave (&sd);

	q_strlcpy (sv.lastsave, p, sizeof(sv.lastsave));	/* sv_autoload, #410 */
	return true;
}


/*
===============
Host_Savegame_f
===============
*/
static void Host_Savegame_f (void)
{
	if (cmd_source != src_command)
		return;

	if (!sv.active)
	{
		Con_Printf ("Not playing a local game.\n");
		return;
	}

	if (cl.intermission)
	{
		Con_Printf ("Can't save in intermission.\n");
		return;
	}

	if (Cmd_Argc() != 2)
	{
		Con_Printf ("save <savename> : save a game\n");
		return;
	}

	Host_SaveGameToName (Cmd_Argv(1), false);
}
static void Host_SubmitSave(const savedata_t *sd) {
	/* Synchronous fallback: do what the worker thread would have done */
	char path[MAX_OSPATH];
	FILE *f;
	int err;
	Host_RemoveGIPFiles(sd->savedest);
	err = Host_CopyFiles(sd->userdir, "*.gip", sd->savedest);
	if (err) { Con_Printf("Warning: save copy failed.\n"); return; }
	if (q_snprintf(path, sizeof(path), "%s/info.dat", sd->savedest) >= (int)sizeof(path)) return;
	f = Sys_fopen(path, "w");
	if (!f) { Con_Printf("Warning: could not write info.dat.\n"); return; }
	Host_WriteInfoDat(f, sd);
	if (ferror(f)) Con_Printf("Warning: save write error.\n");
	fclose(f);
}
#endif
