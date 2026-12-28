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
#include "pr_image.h"

qboolean	csqc_active;
cvar_t		cl_nocsqc = {"cl_nocsqc", "0", CVAR_ARCHIVE};

/* CSQC progs state — loaded separately from the server VM */
static pr_vmstate_t	csqc_state;
static pr_vmstate_t	sv_saved;
static qboolean		in_csqc;

/* CSQC entry point function indices */
enum csqc_event { CSQC_INIT, CSQC_SHUTDOWN, CSQC_HUD, CSQC_SCORES, CSQC_ABORT };
static func_t csqc_entries[4];
struct csqc_call {
	const char *name;
	func_t function;
	int release, restore;
};

extern int VM_CSQCHeader (const dprograms_t *, int reserved, int edict, int vars, int *size);
extern int VM_CSQCBind (const dprograms_t *, const dfunction_t *, const char *, func_t *);
extern void VM_CSQCEvent (int event, int active, int in_client, const func_t *, struct csqc_call *);
extern int VM_CSQCArgs (int event, float *p, int width, int height, int engine, float version);


/*
==================
CSQC_SwitchToCSQC / CSQC_SwitchToServer
==================
*/
static void CSQC_SwitchToCSQC (void)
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

static void CSQC_SwitchToServer (void)
{
	if (!in_csqc)
		return;

	/* save CSQC state back (string table may have been modified) */
	PR_SaveVMState (&csqc_state);

	/* restore server VM state */
	PR_RestoreVMState (&sv_saved);

	in_csqc = false;
}

/* The host owns the physical image switch, string storage and nonlocal
 * exits. No Rust frame or borrowed image survives PR_ExecuteProgram. */
static qboolean CSQC_Invoke (enum csqc_event event)
{
	struct csqc_call call = {0};
	VM_CSQCEvent (event, csqc_active, in_csqc, csqc_entries, &call);
	if (call.function)
	{
		int engine;
		CSQC_SwitchToCSQC ();
		engine = event == CSQC_INIT ? PR_SetEngineString (ENGINE_NAME) : 0;
		pr_argc = VM_CSQCArgs (event, &G_FLOAT(OFS_PARM0), vid.width, vid.height,
				       engine, ENGINE_VERSION);
		PR_ExecuteProgram (call.function, call.name);
	}
	if (call.restore)
		CSQC_SwitchToServer ();
	if (event == CSQC_ABORT)
		PR_AbortExecution ();
	if (call.release)
	{
		free ((void *)csqc_state.knownstrings);
		memset (&csqc_state, 0, sizeof(csqc_state));
		memset (csqc_entries, 0, sizeof(csqc_entries));
		csqc_active = false;
	}
	return call.function != 0;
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

	/* Before the header byteswap below, which is itself a write through `buf'
	 * and needs the whole header to be present, and before any lump pointer is
	 * computed from an offset nothing has vetted.  csprogs.dat is the one progs
	 * image that arrives with downloaded mod or server content rather than the
	 * game install, so a deliberately malformed one is a real scenario, not just
	 * a truncated download.  Declining it must stay a message and a return: a
	 * Host_Error here would turn a hostile file into a denial of service. */
	bad = PR_CheckProgsExtents ((const dprograms_t *)buf, fs_filesize);
	if (bad)
	{
		Con_Printf ("CSQC: ignoring csprogs.dat: %s\n", bad);
		return;
	}

	p = (dprograms_t *)buf;

	/* byte swap header */
	VM_DecodeHeader (p);

	/* Interop hazard, do not "fix" by relaxing this (uhexen2-xkvg):
	 * uHexen2's v7 progs format and fteqcc's v7 share a version number but
	 * are NOT the same layout.  A csprogs.dat built by fteqcc -- which is
	 * what any FTE-derived HexenWorld gamecode such as ftehw.pk3 would ship
	 * -- passes this version check and is then misparsed, because only the
	 * header number matches and the def/statement layout does not.  Spoike
	 * (FTE) raised exactly this collision.  Loading FTE-built csprogs needs
	 * a real discriminator beyond p->version, which we do not have. */
	switch (VM_CSQCHeader (p, RESERVED_OFS, sizeof(edict_t), sizeof(entvars_t), &edict_size))
	{
	case 1:
		Con_Printf ("CSQC: csprogs.dat has unsupported version %d\n", p->version);
		return;
	case 2:
		Con_Printf ("CSQC: csprogs.dat has bad entityfields (%d)\n", p->entityfields);
		return;
	case 3:
		Con_Printf ("CSQC: csprogs.dat declares %d globals, the reserved block needs %d\n",
			    p->numglobals, RESERVED_OFS);
		return;
	}

	/* set up the CSQC VM state */
	memset (&csqc_state, 0, sizeof(csqc_state));
	csqc_state.progs = p;
	csqc_state.is_v6 = (p->version == PROG_VERSION_V6);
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
	memcpy (csqc_state.globals, (byte *)p + p->ofs_globals, p->numglobals * 4);

	csqc_state.edict_size = edict_size;

	if (csqc_state.is_v6)
	{
		/* V6 progs need conversion — use the existing converter via
		 * a temporary switch to the CSQC state.  For simplicity, we
		 * only support V7 csprogs.dat for now. */
		Con_Printf ("CSQC: csprogs.dat is v6 format (unsupported, use v7)\n");
		memset (&csqc_state, 0, sizeof(csqc_state));
		return;
	}

	csqc_state.globaldefs = (ddef_t *)((byte *)p + p->ofs_globaldefs);
	csqc_state.fielddefs = (ddef_t *)((byte *)p + p->ofs_fielddefs);
	csqc_state.statements = (dstatement_t *)((byte *)p + p->ofs_statements);

	/* byte swap lumps */
	VM_DecodeTables (p, csqc_state.globals);

	/* The bytecode itself, now that its tables are in host byte order.  This is
	 * the path that makes uhexen2-1p3o and uhexen2-im9e reachable rather than
	 * theoretical: csprogs.dat is the one progs image that arrives with
	 * downloaded mod or server content, and once it exports CSQC_DrawHud its
	 * statements run every frame.  A hostile one gets declined with a message,
	 * for the same reason the extents check does -- Host_Error() here would let
	 * a bad file deny the player their client. */
	bad = PR_ValidateDefs (csqc_state.globaldefs, p->numglobaldefs,
			       csqc_state.fielddefs, p->numfielddefs,
			       p->numglobals, p->entityfields);
	if (!bad)
		bad = PR_ValidateBytecode (csqc_state.statements, p->numstatements,
					   csqc_state.functions, p->numfunctions,
					   p->numglobals, false, PR_GLOBALS_TAIL_SLACK, NULL);
	if (bad)
	{
		Con_Printf ("CSQC: ignoring csprogs.dat: %s\n", bad);
		memset (&csqc_state, 0, sizeof(csqc_state));
		return;
	}

	/* install CSQC builtins */
	csqc_state.builtins = csqc_builtins;
	csqc_state.numbuiltins = csqc_numbuiltins;

	/* find CSQC entry points by scanning function names */
	if (!VM_CSQCBind (p, csqc_state.functions, csqc_state.strings, csqc_entries))
	{
		Con_Printf ("CSQC: csprogs.dat has no CSQC_DrawHud, ignoring\n");
		memset (&csqc_state, 0, sizeof(csqc_state));
		return;
	}

	csqc_active = true;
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

