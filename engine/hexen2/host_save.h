/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hexen II save callbacks for both host_cmd.c files. The slot and GIP
 * continuations in rust/src/host_save.rs never span an engine call.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#ifndef HX2_HOST_SAVE_H
#define HX2_HOST_SAVE_H

#ifdef SERVERONLY
static void Host_RestoreInventoryPage (client_t *client, int n)
{
	client->ex_inventory = &sv.ex_inventory_pages[n];
	if (!client->ex_inventory->id)
		client->ex_inventory->id = ++sv.next_page_id;
}
#endif
#include "host_restore.inc"

COMPILE_TIME_ASSERT(save_format, SAVEGAME_VERSION == 5 && SAVEGAME_COMMENT_LENGTH == 39 &&
		   NUM_SPAWN_PARMS == 16 && MAX_QPATH == 64 && MAX_LIGHTSTYLES == 256);

void Host_SaveComment (char *out, const char *level, const char *date);
void Host_SaveInfo (FILE *file, const savedata_t *data, int client);

static void Host_SavegameComment (char *text)
{
	char date[20];
	const char *level = SV_GetLevelname ();
	Sys_DateTimeString (date);
	Host_SaveComment (text, level, date);
}

void Host_WriteInfoDat (FILE *file, const savedata_t *data)
{
	Host_SaveInfo (file, data, SAVE_CLIENT);
}

static void Host_GIPPath (gip_t *g, char *path, const char *level)
{
	if (g->mode == 1)
		FS_MakePath_BUF (FS_USERDIR, &g->answer, path, MAX_OSPATH, "clients.gip");
	else
		FS_MakePath_VABUF (FS_USERDIR, &g->answer, path, MAX_OSPATH, "%s.gip", level);
}

static FUNC_NORETURN void Host_BadSaveVersion (FILE *file, int version)
{
	fclose (file);
	Host_Error ("Savegame is version %i, not %i", version, SAVEGAME_VERSION);
}

int SaveGamestate (qboolean clients_only)
{
	gip_t g = { .phase = G_SAVE, .mode = clients_only, .writing = 1, .client = SAVE_CLIENT,
		    .limit = clients_only ? svs.maxclients + 1 : sv.num_edicts };
	char path[MAX_OSPATH], comment[SAVEGAME_COMMENT_LENGTH+1];
	FILE *file = NULL;
	edict_t *ent = NULL;

	for (;;)
	{
		switch (Host_GIPStep (&g, file, comment, sv.name, sv.lightstyles))
		{
		case G_PATH:
			Host_GIPPath (&g, path, sv.name);
			break;
		case G_OVERFLOW:
			Host_Error ("Host_GIPPath: %d: string buffer overflow!", __LINE__);
		case G_OPEN_WRITE:
			file = Sys_fopen (path, "w");
			g.answer = file != NULL;
			break;
		case G_CANNOT_WRITE:
			Con_Printf ("%s: Unable to open %s for writing!\n", __thisfunc__, path);
			break;
		case G_SAVE_FAILED:
			Host_Error ("%s: The level could not be saved properly!", __thisfunc__);
		case G_HEADER:
			Host_SavegameComment (comment);
			g.skill = skill.value;
			g.time = sv.time;
			break;
		case G_SAVE_EFFECTS: SV_SaveEffects (file); break;
		case G_SAVE_PAGES: INV_SavePages (file); break;
		case G_WRITE_GLOBALS: ED_WriteGlobals (file); break;
		case G_BEGIN_EDICTS: host_client = svs.clients; break;
		case G_INSPECT:
			ent = EDICT_NUM(g.index);
			g.answer = (int)ent->v.flags & FL_ARCHIVE_OVERRIDE;
			g.free = clients_only && !host_client->active;
			break;
		case G_WRITE_EDICT:
			ED_Write (file, ent);
			fflush (file);
			break;
		case G_ADVANCE: host_client++; break;
		case G_FINISH:
			g.answer = ferror(file);
			fclose (file);
			file = NULL;
			break;
		case G_DONE: return 0;
		default: return -1;
		}
	}
}

static int LoadGamestate (const char *level, const char *startspot, int mode)
{
	gip_t g = { .phase = G_LOAD, .mode = mode, .client = SAVE_CLIENT, .answer = sv.active };
	char path[MAX_OSPATH], block[32768];
	const char *start = NULL;
	FILE *file = NULL;
	edict_t *ent = NULL;

	for (;;)
	{
		switch (Host_GIPStep (&g, file, block, NULL, NULL))
		{
		case G_INACTIVE:
			Con_Printf ("%s: server not active\n", __thisfunc__);
			break;
		case G_PATH: Host_GIPPath (&g, path, level); break;
		case G_OVERFLOW:
			Host_Error ("Host_GIPPath: %d: string buffer overflow!", __LINE__);
		case G_SHOW_PATH: Con_Printf ("Loading game from %s...\n", path); break;
		case G_OPEN_READ:
			file = Sys_fopen (path, "r");
			g.answer = file != NULL;
			break;
		case G_MISSING: Host_Error ("%s: ERROR: couldn't open savefile", __thisfunc__);
		case G_BAD_VERSION: Host_BadSaveVersion (file, g.version);
		case G_TRUNCATED:
			fclose (file);
			Host_Error ("%s: ERROR: truncated savefile", __thisfunc__);
		case G_SPAWN:
			Cvar_SetValue ("skill", g.skill);
			SV_SpawnServer (g.map, startspot);
			g.answer = sv.active;
			break;
		case G_SPAWN_FAILED:
			fclose (file);
			file = NULL;
			Con_Printf ("Couldn't load map\n");
#ifndef SERVERONLY
			SCR_EndLoadingPlaque ();
#endif
			break;
		case G_LOAD_EFFECTS:
			SV_LoadLightstyles (file, block);
			SV_LoadEffects (file);
			break;
		case G_LOAD_PAGES: {
			const char *error = SV_TryLoadInventory (file);
			if (error) {
				fclose (file);
				Host_Error ("%s", error);
			}
			break;
		}
		case G_TOKEN:
			start = COM_Parse(block);
			g.answer = !com_token[0] ? 0 : !strcmp(com_token, "{") ? 1 : -1;
			break;
		case G_BLOCK_OVERFLOW:
			fclose (file);
			Host_Error ("%s: Loadgame buffer overflow", __thisfunc__);
		case G_BAD_BRACE:
			fclose (file);
			Host_Error ("%s: First token isn't a brace", __thisfunc__);
		case G_GLOBALS:
			ED_ParseGlobals (start);
			*sv_globals.startspot = PR_SetEngineString(sv.startspot);
			break;
		case G_PARSE_EDICT:
			ent = EDICT_NUM(g.number);
			ent->free = false;
			ED_ParseEdict (start, ent);
			g.free = ent->free;
			g.limit = sv.num_edicts;
			break;
		case G_RESTORED: ent->v.stats_restored = true; break;
		case G_EXTEND:
			Con_DPrintf("%s: entnum %d >= sv.num_edicts (%d)\n", __thisfunc__, g.number, sv.num_edicts);
			sv.num_edicts = g.number + 1;
			break;
		case G_LINK:
			SV_LinkEdict (ent, false);
			g.model = ent->v.model;
			g.value = ent->v.modelindex;
			break;
		case G_MODEL: g.answer = SV_ModelIndex(PR_GetString(ent->v.model)); break;
		case G_CORRECT: ent->v.modelindex = g.answer; break;
		case G_CLOSE:
			fclose (file);
			file = NULL;
			break;
#ifndef SERVERONLY
		case G_RESET_DROPPED: ED_ResetDroppedFields (); break;
		case G_DROPPED: g.answer = ED_DroppedFields (); break;
		case G_WARN:
			Con_Printf ("WARNING: %d saved field%s could not be restored.\n"
				    "This save was written by different gamecode; some entity state is lost.\n",
				    g.answer, g.answer == 1 ? "" : "s");
			break;
#endif
		case G_CLOCK:
			sv.time = g.time;
			if (mode == 0) sv.paused = true;
			break;
		case G_SERVER_FLAGS: *sv_globals.serverflags = svs.serverflags; break;
		case G_REENTER: RestoreClients (mode); break;
		case G_CORRECTED: Con_DPrintf("*** Auto-corrected model indexes!\n"); break;
		case G_DONE: return 0;
		default: return -1;
		}
	}
}

enum save_kind { SLOT_SAVE, SLOT_NAMED, SLOT_LOAD, SLOT_DELETE, SLOT_ERASE, SLOT_COMMIT, SLOT_PURGE };
enum save_action {
	S_BEGIN, S_COMMAND, S_USAGE, S_INACTIVE, S_INTERMISSION, S_GET_NAME, S_INVALID, S_HEALTH, S_DEAD,
	S_SAVING, S_WAIT, S_SAVE_LEVEL, S_DIRECTORY, S_LONG_PATH, S_MKDIR, S_MKDIR_FAILED, S_CLEAN_SLOT,
	S_UNLINK_CLIENTS, S_ANNOUNCE, S_SNAPSHOT, S_SUBMIT, S_REMEMBER, S_COPY_OUT, S_INFO_PATH,
	S_OPEN_WRITE, S_CANNOT_WRITE, S_WRITE, S_SAVE_FAILED, S_DISCONNECT, S_CLEAR_HUB, S_GAME_KEYS,
	S_LOADING, S_OPEN_READ, S_BAD_VERSION, S_TRUNCATED, S_SET_SKILL, S_RESET, S_SET_CLIENTS, S_SET_MODE,
	S_MASKS, S_ARTIFACT, S_CLOSE, S_CLEAR_AGAIN, S_COPY_IN, S_COPY_FAILED, S_LOAD_LEVEL, S_CONSOLE,
	S_SPAWN_PARMS, S_RESTORE_CLASS, S_PAUSE, S_CONNECT, S_REMOVE_SLOT, S_REMOVE_INFO, S_REMOVE_DIR,
	S_FIRST, S_UNLINK, S_END_SEARCH, S_OVERFLOW, S_MISSING, S_DONE, S_FAILED
};
typedef struct {
	int action, kind, client, quiet, answer, index, limit, version, number;
	float value;
	unsigned int masks[2];
	char map[MAX_QPATH];
	const char *name, *cvar;
} slot_t;
int Host_SaveStep (slot_t *s, FILE *file, const char *userdir);

void Host_RemoveGIPFiles (const char *path)
{
	slot_t s = { .kind = SLOT_PURGE };
	char dir[MAX_OSPATH];
	fsfind_t find;
	const char *name = NULL;
	size_t len;

	q_strlcpy (dir, path ? path : FS_GetUserdir(), sizeof(dir));
	len = strlen(dir);
	for (;;)
	{
		switch (Host_SaveStep (&s, NULL, NULL))
		{
		case S_FIRST: name = Sys_FindFirstFile (&find, dir, "*.gip"); break;
		case S_UNLINK:
			q_snprintf (dir + len, sizeof(dir) - len, "/%s", name);
			Sys_unlink (dir);
			dir[len] = '\0';
			name = Sys_FindNextFile (&find);
			break;
		case S_END_SEARCH: Sys_FindClose (&find); return;
		default: return;
		}
		s.answer = name != NULL;
	}
}

void Host_DeleteSave (const char *dir)
{
	slot_t s = { .kind = SLOT_ERASE, .name = dir };
	const char *userdir = FS_GetUserdir();
	char path[MAX_OSPATH];
	for (;;)
	{
		switch (Host_SaveStep (&s, NULL, userdir))
		{
		case S_REMOVE_SLOT: Host_RemoveGIPFiles (dir); break;
		case S_REMOVE_INFO:
			q_snprintf (path, sizeof(path), "%s/info.dat", dir);
			Sys_unlink (path);
			break;
		case S_REMOVE_DIR: Sys_rmdir (dir); return;
		default: return;
		}
	}
}

#ifndef SERVERONLY
/* Worker-safe. No console or mutable game state, even on failure. */
int Host_CommitSave (const savedata_t *sd)
{
	slot_t s = { .kind = SLOT_COMMIT, .client = 1 };
	char path[MAX_OSPATH];
	FILE *file = NULL;
	for (;;)
	{
		switch (Host_SaveStep (&s, file, NULL))
		{
		case S_CLEAN_SLOT: Host_RemoveGIPFiles (sd->savedest); break;
		case S_COPY_OUT: s.answer = Host_CopyFiles (sd->userdir, "*.gip", sd->savedest); break;
		case S_INFO_PATH:
			s.answer = q_snprintf (path, sizeof(path), "%s/info.dat", sd->savedest) >= (int)sizeof(path);
			break;
		case S_OPEN_WRITE:
			file = Sys_fopen (path, "w");
			s.answer = file != NULL;
			break;
		case S_WRITE:
			Host_WriteInfoDat (file, sd);
			s.answer = ferror(file);
			fclose (file);
			file = NULL;
			break;
		default: return s.number;
		}
	}
}
#endif

static void Host_SnapshotSave (savedata_t *sd)
{
	sd->version = SAVEGAME_VERSION;
	Host_SavegameComment (sd->comment);
	memcpy (sd->spawn_parms, svs.clients->spawn_parms, sizeof(sd->spawn_parms));
	sd->current_skill = current_skill;
	q_strlcpy (sd->mapname, sv.name, sizeof(sd->mapname));
	sd->maxclients = svs.maxclients;
	sd->deathmatch_val = deathmatch.value;
	sd->coop_val = coop.value;
	sd->teamplay_val = teamplay.value;
	sd->randomclass_val = randomclass.value;
	sd->info_mask = info_mask;
	sd->info_mask2 = info_mask2;
#ifdef SERVERONLY
	sd->sv_time = sv.time;
	sd->playerclass_val = 1.0f;
#else
	sd->sv_time = (float)sv.time;
	sd->playerclass_val = cl_playerclass.value;
	sd->inv_artifact = SB_GetSelectedArtifact ();
#endif
}

static qboolean Host_RunSlot (int kind, const char *name, qboolean quiet)
{
	slot_t s = { .kind = kind, .client = SAVE_CLIENT, .quiet = quiet, .name = name,
		     .answer = cmd_source == src_command, .limit = svs.maxclients };
	const char *caller = kind == SLOT_LOAD ? "Host_Loadgame_f" : SAVE_CLIENT ? "Host_SaveGameToName" : "Host_Savegame_f";
	char dir[MAX_OSPATH], path[MAX_OSPATH];
	savedata_t sd = {0};
	FILE *file = NULL;
	edict_t *ent;

	for (;;)
	{
		switch (Host_SaveStep (&s, file, NULL))
		{
		case S_COMMAND:
			s.answer = Cmd_Argc();
			s.limit = sv.active;
#ifndef SERVERONLY
			s.number = cl.intermission;
#endif
			break;
		case S_USAGE:
			if (kind == SLOT_LOAD) Con_Printf ("load <savename> : load a game\n");
			else if (kind == SLOT_DELETE) Con_Printf ("deletesave <savename> : delete a saved game\n");
			else Con_Printf ("save <savename> : save a game\n");
			break;
		case S_INACTIVE:
			Con_Printf (SAVE_CLIENT ? "Not playing a local game.\n" : "Server not active\n");
			break;
		case S_INTERMISSION: Con_Printf ("Can't save in intermission.\n"); break;
		case S_GET_NAME:
			s.name = Cmd_Argv(1);
			s.limit = svs.maxclients;
			break;
		case S_INVALID: Con_Printf ("Invalid save name.\n"); break;
		case S_HEALTH:
			s.answer = svs.clients[s.index].active;
			if (s.answer) s.value = svs.clients[s.index].edict->v.health;
			break;
		case S_DEAD: Con_Printf ("Can't savegame with a dead player\n"); break;
#ifndef SERVERONLY
		case S_SAVING: s.answer = Host_IsSaving(); break;
		case S_WAIT:
			Con_Printf ("Save: waiting for previous save to finish...\n");
			Host_WaitForSaveThread ();
			break;
#endif
		case S_SAVE_LEVEL: s.answer = SaveGamestate(false); break;
		case S_DIRECTORY: FS_MakePath_BUF (FS_USERDIR, &s.answer, dir, sizeof(dir), s.name); break;
		case S_REMOVE_SLOT: Host_DeleteSave (dir); return true;
		case S_LONG_PATH: Con_Printf ("%s: save directory name too long\n", caller); break;
		case S_MKDIR: s.answer = Sys_mkdir(dir, false); break;
		case S_MKDIR_FAILED: Con_Printf ("Unable to create save directory\n"); break;
		case S_CLEAN_SLOT: Host_RemoveGIPFiles (dir); break;
		case S_UNLINK_CLIENTS:
			FS_MakePath_BUF (FS_USERDIR, NULL, path, sizeof(path), "clients.gip");
			Sys_unlink (path);
			break;
		case S_ANNOUNCE: Con_Printf ("Saving game to %s...\n", dir); break;
		case S_SNAPSHOT: Host_SnapshotSave (&sd); break;
#ifndef SERVERONLY
		case S_SUBMIT:
			FS_MakePath_BUF (FS_USERDIR, NULL, sd.savedest, sizeof(sd.savedest), s.name);
			q_strlcpy (sd.userdir, FS_GetUserdir(), sizeof(sd.userdir));
			Host_SubmitSave (&sd);
			break;
		case S_REMEMBER:
			q_strlcpy (sv.lastsave, kind == SLOT_LOAD ? Cmd_Argv(1) : s.name, sizeof(sv.lastsave));
			s.answer = cls.state != ca_dedicated;
			break;
		case S_DISCONNECT:
			cls.demonum = -1;
			CL_Disconnect ();
			Host_WaitForSaveThread ();
			break;
		case S_GAME_KEYS: Key_SetDest (key_game); break;
		case S_ARTIFACT: SB_SetSelectedArtifact (s.number); break;
		case S_CONSOLE: Key_SetDest (key_console); break;
		case S_CONNECT:
			CL_EstablishConnection ("local");
			Host_Reconnect_f ();
			break;
#else
		case S_COPY_OUT: s.answer = Host_CopyFiles (FS_GetUserdir(), "*.gip", dir); break;
		case S_OPEN_WRITE:
			file = Sys_fopen (path, "w");
			s.answer = file != NULL;
			break;
		case S_CANNOT_WRITE: Con_Printf ("%s: Unable to open %s for writing!\n", caller, path); break;
		case S_WRITE:
			Host_WriteInfoDat (file, &sd);
			s.answer = ferror(file);
			fclose (file);
			file = NULL;
			break;
		case S_SAVE_FAILED: Host_Error ("%s: The game could not be saved properly!", caller);
#endif
		case S_CLEAR_HUB: Host_RemoveGIPFiles(NULL); break;
		case S_LOADING: Con_Printf ("Loading game from %s...\n", dir); break;
		case S_INFO_PATH:
			if (kind == SLOT_LOAD)
				s.answer = q_snprintf (path, sizeof(path), "%s/info.dat", dir) >= (int)sizeof(path);
			else
				FS_MakePath_VABUF (FS_USERDIR, &s.answer, path, sizeof(path), "%s/info.dat", s.name);
			break;
		case S_OVERFLOW: Host_Error ("%s: %d: string buffer overflow!", caller, __LINE__);
		case S_OPEN_READ:
			file = Sys_fopen (path, "r");
			s.answer = file != NULL;
			break;
		case S_MISSING: Host_Error ("%s: ERROR: couldn't open savefile", caller);
		case S_BAD_VERSION: Host_BadSaveVersion (file, s.version);
		case S_TRUNCATED:
			fclose (file);
			Host_Error ("%s: ERROR: truncated savefile", caller);
		case S_SET_SKILL:
			current_skill = s.number;
			Cvar_SetValue ("skill", current_skill);
			break;
		case S_RESET:
			Cvar_Set (s.cvar, "0");
			s.limit = svs.maxclientslimit;
			s.masks[0] = info_mask;
			s.masks[1] = info_mask2;
			break;
		case S_SET_CLIENTS: svs.maxclients = s.number; break;
		case S_SET_MODE:
			Cvar_SetValue (s.cvar, s.value);
			s.masks[0] = info_mask;
			s.masks[1] = info_mask2;
			break;
		case S_MASKS: info_mask = s.masks[0]; info_mask2 = s.masks[1]; break;
		case S_CLOSE: fclose (file); file = NULL; break;
		case S_CLEAR_AGAIN: Host_RemoveGIPFiles(FS_GetUserdir()); break;
		case S_COPY_IN: s.answer = Host_CopyFiles (dir, "*.gip", FS_GetUserdir()); break;
		case S_COPY_FAILED: Host_Error ("%s: The game could not be loaded properly!", caller);
		case S_LOAD_LEVEL: s.answer = LoadGamestate (s.map, NULL, 2); break;
		case S_SPAWN_PARMS: SV_SaveSpawnparms (); break;
		case S_RESTORE_CLASS:
			ent = EDICT_NUM(1);
#ifndef SERVERONLY
			Cvar_SetValue ("_cl_playerclass", ent->v.playerclass);
#endif
			if (sv_globals.cl_playerclass) *sv_globals.cl_playerclass = ent->v.playerclass;
			svs.clients->playerclass = ent->v.playerclass;
			break;
		case S_PAUSE: sv.paused = sv.loadgame = true; break;
		case S_DONE: return true;
		default: return false;
		}
	}
}

#ifndef SERVERONLY
qboolean Host_SaveGameToName (const char *name, qboolean quiet)
{
	return Host_RunSlot (SLOT_NAMED, name, quiet);
}
#endif
static void Host_Savegame_f (void) { Host_RunSlot (SLOT_SAVE, NULL, false); }
static void Host_Loadgame_f (void) { Host_RunSlot (SLOT_LOAD, NULL, false); }
static void Host_DeleteSave_f (void) { Host_RunSlot (SLOT_DELETE, NULL, false); }

#endif /* HX2_HOST_SAVE_H */
