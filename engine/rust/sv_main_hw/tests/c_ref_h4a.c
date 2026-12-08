/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_h4a.c -- the C original of HexenWorld's client drop and the frame
 * helpers around it (sv_main.c, #469 slice H4a), as one translation unit,
 * for the differential harness.  run_h4a_harness.sh compiles it with
 * -DSV_FIXTURE naming sv_main_hw_h4a.c, -DREF_PREFIX naming a prefix and
 * SV_DropClient renamed with it, so it and the Rust link into one binary:
 * c_ for the C as the source reads in IEEE arithmetic, f_ for the same C
 * under the engine's -ffast-math.  SV_CheckTimeouts, SV_GetConsoleCommands,
 * SV_CheckVars and the four cvars are static in the original, so each copy
 * keeps its own; the accessors below, named with the prefix, are how the
 * harness calls the three and seeds the cvars.  Each copy's SV_CheckTimeouts
 * calls its own SV_DropClient.  Their callees are not renamed:
 * MSG_WriteByte, SV_FullClientUpdate and Info_SetValueForKey are the Rust
 * archive's (the engine's, which both sides call); PR_ExecuteProgram,
 * PR_GetString, CON_Printf, SV_BroadcastPrintf, Sys_ConsoleInput,
 * Cbuf_AddText, va and fclose (wrapped) the harness's; svs, sv, sv_globals,
 * realtime, dmMode and SpectatorDisconnect the harness's storage.
 */

#include "quakedef.h"

#include SV_FIXTURE

#define REF_CAT2(a, b)	a##b
#define REF_CAT(a, b)	REF_CAT2(a, b)
#define REF(name)	REF_CAT(REF_PREFIX, name)

void REF(SV_CheckTimeouts) (void);
void REF(SV_GetConsoleCommands) (void);
void REF(SV_CheckVars) (void);
cvar_t *REF(Timeout) (void);
cvar_t *REF(Zombietime) (void);
cvar_t *REF(Password) (void);
cvar_t *REF(SpectatorPassword) (void);

void REF(SV_CheckTimeouts) (void)	{ SV_CheckTimeouts (); }
void REF(SV_GetConsoleCommands) (void)	{ SV_GetConsoleCommands (); }
void REF(SV_CheckVars) (void)		{ SV_CheckVars (); }
cvar_t *REF(Timeout) (void)		{ return &timeout; }
cvar_t *REF(Zombietime) (void)		{ return &zombietime; }
cvar_t *REF(Password) (void)		{ return &password; }
cvar_t *REF(SpectatorPassword) (void)	{ return &spectator_password; }
