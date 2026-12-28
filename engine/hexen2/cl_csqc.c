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

/* CSQC progs state — loaded separately from the server VM */
static pr_vmstate_t	csqc_state;
static pr_vmstate_t	sv_saved;
static qboolean		in_csqc;

/* CSQC entry point function indices */
enum csqc_event { CSQC_INIT, CSQC_SHUTDOWN, CSQC_HUD, CSQC_SCORES, CSQC_ABORT };

extern const char *VM_CSQCHeader (byte *, long, int, int, int, int *, char (*)[192]);
extern const char *VM_CSQCBind (dprograms_t *, float *, int, char (*)[192]);
extern func_t VM_CSQCEnter (int event, const char **name);
extern void VM_CSQCFinish (int event, func_t function, int in_client);
extern int VM_CSQCArgs (int event, float *p, int width, int height, int engine, float version);


/*
==================
CSQC_SwitchToCSQC / CSQC_SwitchToServer
==================
*/
void CSQC_SwitchToCSQC (void)
{
	if (in_csqc)
		return;

	/* save server VM state */
	PR_SaveVMState (&sv_saved);

	/* load CSQC VM state */
	PR_RestoreVMState (&csqc_state);

	/* clear sv_globals — CSQC doesn't use server global mapping */
	memset (&sv_globals, 0, sizeof(sv_globals));

	/* reset execution context */
	pr_xfunction = NULL;
	pr_xstatement = 0;
	pr_argc = 0;
	pr_trace = false;

	in_csqc = true;
}

void CSQC_SwitchToServer (void)
{
	if (!in_csqc)
		return;

	/* save CSQC state back (string table may have been modified) */
	PR_SaveVMState (&csqc_state);

	/* restore server VM state */
	PR_RestoreVMState (&sv_saved);

	in_csqc = false;
}

void CSQC_ReleaseImage (void)
{
	free ((void *)csqc_state.knownstrings);
	memset (&csqc_state, 0, sizeof(csqc_state));
}

/* The host owns the physical image switch, string storage and nonlocal
 * exits. No Rust frame or borrowed image survives PR_ExecuteProgram. */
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
	VM_CSQCFinish (event, function, in_csqc);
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

	/* set up the CSQC VM state */
	memset (&csqc_state, 0, sizeof(csqc_state));
	csqc_state.progs = p;
	csqc_state.crc = CRC_Block (buf, fs_filesize);

	csqc_state.functions = (dfunction_t *)((byte *)p + p->ofs_functions);
	csqc_state.strings = (char *)p + p->ofs_strings;
	csqc_state.stringssize = p->numstrings;
	/* The globals get their own buffer with PR_GLOBALS_TAIL_SLACK zeroed
	 * words after them, rather than living in the file image: a csprogs.dat
	 * from an hcc that left a vector operand on its last global reads (and
	 * may write) two words past the lump, and in the image those words are
	 * whatever lump comes next, or past the end of the file.  With the slack
	 * allocated here, PR_ValidateBytecode can accept those images instead of
	 * refusing them.  Hunk_AllocName zeroes.  GitHub #120. */
	csqc_state.globals = (float *)Hunk_AllocName ((p->numglobals + PR_GLOBALS_TAIL_SLACK) * 4, "csqcglob");
	bad = VM_CSQCBind (p, csqc_state.globals, PR_GLOBALS_TAIL_SLACK, &reason);
	if (bad)
	{
		Con_Printf ("CSQC: %s\n", bad);
		memset (&csqc_state, 0, sizeof(csqc_state));
		return;
	}
	csqc_state.edict_size = edict_size;

	csqc_state.globaldefs = (ddef_t *)((byte *)p + p->ofs_globaldefs);
	csqc_state.fielddefs = (ddef_t *)((byte *)p + p->ofs_fielddefs);
	csqc_state.statements = (dstatement_t *)((byte *)p + p->ofs_statements);

	/* install CSQC builtins */
	csqc_state.builtins = csqc_builtins;
	csqc_state.numbuiltins = csqc_numbuiltins;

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

