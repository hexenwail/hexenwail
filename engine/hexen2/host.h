/*
 * host.h -- public host structures and functions
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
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

#ifndef HX2_HOST_H
#define HX2_HOST_H

// quakeparms structure specifies the base of the directory tree, the
// command line parms passed to the program, and the amount of memory
// available for the program to use

typedef struct quakeparms_s
{
	const char *basedir;
	const char *userdir;	// user's directory on UNIX platforms.
				// if user directories are enabled, basedir
				// and userdir will point to different
				// memory locations, otherwise to the same.
	int	argc;
	char	**argv;
	void	*membase;
	int	memsize;
	int	errstate;
} quakeparms_t;


extern	quakeparms_t	*host_parms;

extern	qboolean	isDedicated;

extern	cvar_t		sys_ticrate;
extern	cvar_t		sv_physfps;
extern	cvar_t		cl_fixangle_hold;
extern	cvar_t		sys_throttle;
extern	cvar_t		host_maxfps;
extern	cvar_t		sys_nostdout;
extern	cvar_t		developer;
extern	cvar_t		map_checks;	/* mapper mode; see host.c.  uhexen2-a5nn.34 */
extern	cvar_t		cl_confirmquit;		/* read by the menu's Quit entry; see Host_Quit_f */
extern	cvar_t		sv_autosave;		/* see Host_CheckAutosave.  uhexen2-a5nn.31 */
extern	cvar_t		sv_autosave_interval;

qboolean Host_SaveGameToName (const char *name, qboolean quiet);
	/* The save command's body, addressed by name.  Blocks on a save already in
	 * flight, so a caller that must not stall checks Host_IsSaving() first. */

extern	cvar_t		pausable;

extern	qboolean	host_initialized;	// true if into command execution
extern	qboolean	host_startup_script;	// running hexen.rc (cl_startmenu, #273)
extern	double		host_frametime;
extern	double		host_tick_remainder;	/* seconds into the next physics tick */
extern	byte		*host_basepal;
extern	byte		*host_colormap;
extern	long		host_colormapsize;	/* bytes actually loaded, so VID_Init
						 * can tell whether the trailing
						 * fullbright-count byte is there */
extern	int		host_framecount;	// incremented every frame, never reset
extern	double		realtime;		// not bounded in any way, changed at
						// start of every frame, never reset

void Host_Init (void);
void Host_InitCommands (void);
void Host_Shutdown(void);
void Host_WriteConfiguration (const char *fname);
void Host_Callback_Notify (cvar_t *var);	/* callback function for CVAR_NOTIFY */
/* Host_Error and Host_EndGame doesn't return either due to Sys_Error() or longjmp() */
FUNC_NORETURN void Host_Error (const char *error, ...) FUNC_PRINTF(1,2);
#ifndef SERVERONLY
void Host_RecordError (const char *message);
#endif
FUNC_NORETURN void Host_EndGame (const char *message, ...) FUNC_PRINTF(1,2);
#ifdef __WATCOMC__
#pragma aux Host_Error aborts;
#pragma aux Host_EndGame aborts;
#endif
void Host_Frame (float time);
void Host_Quit_f (void);
void Host_ClientCommands (const char *fmt, ...) FUNC_PRINTF(1,2);
void Host_ShutdownServer (qboolean crash);
void Host_ShutdownClients (qboolean crash);

void Host_ClearMemory (void);

void Host_RemoveGIPFiles (const char *path);
void Host_DeleteSave (const char *savepath);
int Host_CopyFiles(const char *source, const char *pat, const char *dest);
int SaveGamestate (qboolean ClientsOnly);


extern	int		current_skill;	// skill level for currently loaded level (in case
					//  the user changes the cvar while the level is
					//  running, this reflects the level actually in use)

extern	int		sv_kingofhill;		// mission pack king of the hill.

extern	unsigned int	info_mask, info_mask2;	// mission pack objectives

/* Snapshot for info.dat and the background save worker.
 * All fields are POD — no pointers into engine memory.
 * This must use hard-coded array sizes to avoid circular includes. */
typedef struct {
	int          version;
	char         comment[40];  /* SAVEGAME_COMMENT_LENGTH + 1 */
	float        spawn_parms[16];  /* NUM_SPAWN_PARMS */
	int          current_skill;
	char         mapname[64];  /* MAX_QPATH */
	double       sv_time;  /* h2ded writes a double; listen snapshots a float */
	int          maxclients;
	float        deathmatch_val;
	float        coop_val;
	float        teamplay_val;
	float        randomclass_val;
	float        playerclass_val;
	unsigned int info_mask;
	unsigned int info_mask2;
	int          inv_artifact;   /* selected artifact id, -1 if none; uhexen2-1knr */
	char         savedest[256];  /* MAX_OSPATH, destination save slot dir */
	char         userdir[256];   /* MAX_OSPATH, FS_GetUserdir() snapshot */
} savedata_t;

void Host_WriteInfoDat (FILE *f, const savedata_t *sd);
int Host_ReadSaveTitle (FILE *file, char *title, char *scratch);

/* APC queue */
void AsyncQueue_Init(void);
void AsyncQueue_Destroy(void);
void AsyncQueue_Drain(void);
void Host_InvokeOnMainThread(void (*func)(void *param), void *param);
qboolean Host_TryInvokeOnMainThread(void (*func)(void *param), void *param);
qboolean Host_OnMainThread(void);

/* Con_Printf substitute that is safe to call from any thread: prints
 * directly on the main thread, otherwise defers to the next AsyncQueue_Drain. */
void Host_PrintAsync (const char *fmt, ...) FUNC_PRINTF(1,2);

/* Background save */
void Host_InitSave(void);
void Host_ShutdownSave(void);
void Host_WaitForSaveThread(void);
qboolean Host_IsSaving(void);
void Host_SubmitSave(const savedata_t *data);
/* Shared with rust/src/host_save.rs. Native workers report any failure on
 * the main thread. The web command historically ignores long paths. */
enum { SAVE_COMMITTED, SAVE_COPY_ERROR, SAVE_PATH_ERROR, SAVE_OPEN_ERROR, SAVE_WRITE_ERROR };
int Host_CommitSave (const savedata_t *data);

#endif	/* HX2_HOST_H */
