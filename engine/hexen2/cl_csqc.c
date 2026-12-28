/* cl_csqc.c -- Client-Side QuakeC: loading, entry points, VM switching
 *
 * Ironwail-style HUD-only CSQC. The CSQC VM runs csprogs.dat and
 * provides draw builtins so mods can replace the status bar with
 * QuakeC-drawn overlays.
 *
 * The server VM and CSQC VM never execute concurrently. We use a
 * save/restore mechanism: before calling CSQC, save the server progs
 * state, load the CSQC state, run, then restore.
 *
 * Copyright (C) 2025  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#include "quakedef.h"
#include "cl_csqc.h"

cvar_t		cl_nocsqc = {"cl_nocsqc", "0", CVAR_ARCHIVE};

extern pr_vmstate_t csqc_state, sv_saved;
extern qboolean in_csqc;
extern void CSQC_SwitchToCSQC (void);
extern void CSQC_SwitchToServer (void);
_Static_assert (sizeof(sv_globals_t) == 53 * sizeof(void *), "client VM global map");
_Static_assert (sizeof(pr_vmstate_t) == (sizeof(void *) == 8 ? 560 : 292) &&
                offsetof(pr_vmstate_t, knownstrings) == (sizeof(void *) == 8 ? 488 : 248) &&
                offsetof(pr_vmstate_t, xfunction) == (sizeof(void *) == 8 ? 536 : 276), "client VM snapshot");

/* CSQC entry point function indices */
enum csqc_event { CSQC_INIT, CSQC_SHUTDOWN, CSQC_HUD, CSQC_SCORES, CSQC_ABORT };

extern const char *VM_CSQCHeader (byte *, long, int, int, int, int *, char (*)[192]);
extern const char *VM_CSQCBind (dprograms_t *, float *, int, int, unsigned short, char (*)[192]);
extern func_t VM_CSQCEnter (int event, const char **name);
extern void VM_CSQCFinish (int event, func_t function);
extern int VM_CSQCArgs (int event, float *p, int width, int height, int engine, float version);


void CSQC_ReleaseImage (void)
{
	free ((void *)csqc_state.knownstrings);
}

/* No Rust frame or borrowed image survives PR_ExecuteProgram. */
static qboolean CSQC_Invoke (enum csqc_event event)
{
	const char *name = NULL;
	func_t function = VM_CSQCEnter (event, &name);
	if (function)
	{
		int engine;
		engine = event == CSQC_INIT ? PR_SetEngineString (ENGINE_NAME) : 0;
		pr_argc = VM_CSQCArgs (event, &G_FLOAT(OFS_PARM0), vid.width, vid.height,
				       engine, ENGINE_VERSION);
		PR_ExecuteProgram (function, name);
	}
	VM_CSQCFinish (event, function);
	return function != 0;
}


/*
==================
CL_LoadCSProgs

Load csprogs.dat after signon is complete.
==================
*/
void CL_LoadCSProgs (void)
{
	byte		*buf;
	dprograms_t	*p;
	int		edict_size = 0;
	unsigned short crc;
	float		*globals;
	const char	*bad;
	char		reason[192];

	CL_ShutdownCSProgs ();

	if (cl_nocsqc.value)
	{
		Con_DPrintf ("CSQC disabled by cl_nocsqc\n");
		return;
	}

	/* Check silently first to avoid printing "can't find" message for optional file */
	if (!FS_FileExists("csprogs.dat", NULL))
	{
		/* csprogs.dat is optional — fail silently */
		return;
	}

	buf = (byte *)FS_LoadHunkFile ("csprogs.dat", NULL);
	if (!buf)
	{
		Con_DPrintf ("CSQC: failed to load csprogs.dat\n");
		return;
	}

	bad = VM_CSQCHeader (buf, fs_filesize, RESERVED_OFS, sizeof(edict_t), sizeof(entvars_t),
			     &edict_size, &reason);
	if (bad)
	{
		Con_Printf ("CSQC: %s\n", bad);
		return;
	}
	p = (dprograms_t *)buf;

	crc = CRC_Block (buf, fs_filesize);
	/* The globals get their own buffer with PR_GLOBALS_TAIL_SLACK zeroed
	 * words after them, rather than living in the file image: a csprogs.dat
	 * from an hcc that left a vector operand on its last global reads (and
	 * may write) two words past the lump, and in the image those words are
	 * whatever lump comes next, or past the end of the file.  With the slack
	 * allocated here, PR_ValidateBytecode can accept those images instead of
	 * refusing them.  Hunk_AllocName zeroes.  GitHub #120. */
	globals = (float *)Hunk_AllocName ((p->numglobals + PR_GLOBALS_TAIL_SLACK) * 4, "csqcglob");
	bad = VM_CSQCBind (p, globals, PR_GLOBALS_TAIL_SLACK, edict_size, crc, &reason);
	if (bad)
	{
		Con_Printf ("CSQC: %s\n", bad);
		return;
	}
	Con_Printf ("CSQC: loaded csprogs.dat (%d functions)\n", p->numfunctions);

	/* call CSQC_Init if present */
	CSQC_Invoke (CSQC_INIT);
}


/*
==================
CL_ShutdownCSProgs
==================
*/
void CL_ShutdownCSProgs (void)
{
	CSQC_Invoke (CSQC_SHUTDOWN);
}

/* Host_Error will not return through the normal switch. Recover the current
 * (possibly reallocated) string table before freeing it, and never invoke
 * QC shutdown on the failed image -- it may itself have been the caller. */
void CL_AbortCSProgs (void)
{
	CSQC_Invoke (CSQC_ABORT);
}


/*
==================
CSQC_RegisterCvars
==================
*/
void CSQC_RegisterCvars (void)
{
	Cvar_RegisterVariable (&cl_nocsqc);
}


/*
==================
CSQC_DrawHud

Called instead of Sbar_Draw when CSQC is active.
Returns true if CSQC handled the HUD.
==================
*/
qboolean CSQC_DrawHud (void)
{
	return CSQC_Invoke (CSQC_HUD);
}


/*
==================
CSQC_DrawScores

Called when showscores is active or during intermission.
Returns true if CSQC handled the scores overlay.
==================
*/
qboolean CSQC_DrawScores (void)
{
	return CSQC_Invoke (CSQC_SCORES);
}

