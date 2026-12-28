/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hexen II save callbacks for both hosts. The slot and GIP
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
#define SAVE_CLIENT 0
#else
#define SAVE_CLIENT 1
#endif

enum gip_phase {
	G_SAVE, G_LOAD, G_PATH, G_SHOW_PATH, G_OPEN_READ, G_OPEN_WRITE, G_CANNOT_WRITE,
	G_SAVE_FAILED, G_MISSING, G_BAD_VERSION, G_TRUNCATED, G_OVERFLOW, G_INACTIVE, G_HEADER,
	G_SAVE_EFFECTS, G_SAVE_PAGES, G_WRITE_GLOBALS, G_BEGIN_EDICTS, G_INSPECT, G_WRITE_EDICT,
	G_ADVANCE, G_FINISH, G_SPAWN, G_SPAWN_FAILED, G_LOAD_EFFECTS, G_LOAD_PAGES, G_RESET_DROPPED,
	G_TOKEN, G_BLOCK_OVERFLOW, G_BAD_BRACE, G_GLOBALS, G_PARSE_EDICT, G_RESTORED, G_EXTEND,
	G_LINK, G_MODEL, G_CORRECT, G_CLOSE, G_DROPPED, G_WARN, G_CLOCK, G_SERVER_FLAGS, G_REENTER,
	G_CORRECTED, G_DONE, G_FAILED
};
typedef struct {
	int phase, mode, client, writing, answer, version, index, limit, number, free, model, corrected;
	float value, skill;
	double time;
	char map[MAX_QPATH];
} gip_t;
int Host_GIPStep (gip_t *g, FILE *file, char *block, const char *name, const char *const *styles);

COMPILE_TIME_ASSERT(save_format, SAVEGAME_VERSION == 5 && SAVEGAME_COMMENT_LENGTH == 39 &&
		   NUM_SPAWN_PARMS == 16 && MAX_QPATH == 64 && MAX_LIGHTSTYLES == 256);

void Host_SavegameComment (char *out);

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

int LoadGamestate (const char *level, const char *startspot, int mode)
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
		case G_REENTER: Host_ReenterClients (mode, old_svtime, SAVE_CLIENT); break;
		case G_CORRECTED: Con_DPrintf("*** Auto-corrected model indexes!\n"); break;
		case G_DONE: return 0;
		default: return -1;
		}
	}
}

#endif /* HX2_HOST_SAVE_H */
