/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2025 Hexenwail contributors
 * Client VM calls that can leave the host nonlocally run outside Rust.
 * The loader's file, arena and console operations use checked callbacks. */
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
qboolean CSQC_DrawHud (void) { return CSQC_Invoke (CSQC_HUD); }
qboolean CSQC_DrawScores (void) { return CSQC_Invoke (CSQC_SCORES); }

#ifdef HOST_CALLBACK
int Host_TryCSQCFile (const char *name, byte **data, int *found)
{
	HOST_CALLBACK (*found = FS_FileExists (name, NULL);
	               if (*found) *data = FS_LoadHunkFile (name, NULL));
}

void CL_LoadCSProgs (void)
{
	extern int VM_TryLoadCSQC (float disabled, int reserved, int edict, int vars, int slack);
	CL_ShutdownCSProgs ();
	Host_Propagate (VM_TryLoadCSQC (cl_nocsqc.value, RESERVED_OFS, sizeof(edict_t),
	                               sizeof(entvars_t), PR_GLOBALS_TAIL_SLACK));
	if (csqc_active) CSQC_Invoke (CSQC_INIT);
}
#endif
