/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_h4b.c -- the C original of HexenWorld's connection request
 * (sv_main.c's SVC_DirectConnect, #469 slice H4b), as one translation unit,
 * for the differential harness.  run_h4b_harness.sh compiles it with
 * -DSV_FIXTURE naming sv_main_hw_h4b.c and SVC_DirectConnect renamed with a
 * prefix, so it and the Rust link into one binary: c_ for the C as the
 * source reads in IEEE arithmetic, f_ for the same C under the engine's
 * -O2 -ffast-math.  Each copy keeps its own function-local `static int
 * userid'.  Its callees are not renamed: SV_DropClient,
 * SV_ExtractFromUserinfo, SZ_Init, q_strlcpy and the Info_* functions are
 * the Rust archive's (the engine's, which both sides call); Cmd_Argv,
 * CON_Printf, NET_AdrToString, NET_CompareAdr, Netchan_OutOfBandPrint,
 * Netchan_Setup, Cvar_SetValueQuick, EDICT_NUM, ED_ClearEdict,
 * PR_ExecuteProgram and q_strcasecmp the harness's; svs, sv_globals,
 * net_from, sv_protocol and the sv_highchars, maxclients and maxspectators
 * cvars the harness's storage; password and spectator_password the Rust
 * archive's cvars, which the harness seeds.
 */

#include "quakedef.h"
extern void Netchan_OutOfBandPrint (const netadr_t *, const char *, ...);

/* sv_main.c declares these itself: the two passwords are sv_main_hw.rs's
 * (slice H4a), maxspectators and sv_protocol sv_main.c's own */
extern	cvar_t	password;
extern	cvar_t	spectator_password;
extern	cvar_t	maxspectators;
extern	int	sv_protocol;

#include SV_FIXTURE
