/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_i1.c -- the C original of HexenWorld's master heartbeat, final
 * message, shutdown and network init (sv_main.c's SV_Shutdown,
 * SV_FinalMessage, Master_Heartbeat, Master_Shutdown and SV_InitNet, #469
 * slice I1), as one translation unit, for the differential harness.
 * run_i1_harness.sh compiles it with -DSV_FIXTURE naming sv_main_hw_i1.c and
 * -DREF_PREFIX naming a prefix, so it and the Rust link into one binary: c_
 * for the C as the source reads in IEEE arithmetic, f_ for the same C under
 * the engine's -O2 -ffast-math.  The three global functions are renamed
 * with the prefix; Master_Shutdown and SV_InitNet are static in the
 * original, so each copy keeps its own, and REF(InitNet) below is how the
 * harness calls SV_InitNet, as sv_main.c's SV_Init does.  Their callees are
 * not renamed: SZ_Clear and the MSG_* writers are the Rust archive's (the
 * engine's, which both sides call); Netchan_Transmit, NET_SendPacket,
 * NET_AdrToString, NET_Init, NET_Shutdown, Netchan_Init, COM_CheckParm,
 * CON_Printf, q_snprintf (wrapped) and fclose (wrapped) the harness's; svs,
 * realtime, net_message, master_adr, sv_logfile, sv_fraglogfile and
 * host_parms the harness's storage; atoi and strlen the C library's.
 */

#include "quakedef.h"
extern netadr_t master_adr[MAX_MASTERS];

#define REF_CAT2(a, b)	a##b
#define REF_CAT(a, b)	REF_CAT2(a, b)
#define REF(name)	REF_CAT(REF_PREFIX, name)

#define SV_Shutdown		REF(SV_Shutdown)
#define SV_FinalMessage		REF(SV_FinalMessage)
#define Master_Heartbeat	REF(Master_Heartbeat)

void SV_Shutdown (void);
void SV_FinalMessage (const char *message);
void Master_Heartbeat (void);

#include SV_FIXTURE

void REF(InitNet) (void);

void REF(InitNet) (void)	{ SV_InitNet (); }
