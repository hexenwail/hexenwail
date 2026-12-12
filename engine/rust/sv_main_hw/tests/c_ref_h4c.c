/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_h4c.c -- the C original of HexenWorld's packet reader and server
 * frame (sv_main.c's SV_ReadPackets and SV_Frame, #469 slice H4c), as one
 * translation unit, for the differential harness.  run_h4c_harness.sh
 * compiles it with -DSV_FIXTURE naming sv_main_hw_h4c.c and SV_Frame renamed
 * with a prefix, so it and the Rust link into one binary: c_ for the C as
 * the source reads in IEEE arithmetic, f_ for the same C under the engine's
 * -O2 -ffast-math.  Each copy keeps its own static SV_ReadPackets and its
 * own function-local `static double start, end'.  Their callees are not
 * renamed: SV_FilterPacket, SV_SendBan, SV_ConnectionlessPacket,
 * SV_CheckTimeouts, SV_CheckLog, SV_GetConsoleCommands and SV_CheckVars are
 * the Rust archive's (the engine's, which both sides call), and so is
 * Master_Heartbeat since slice I1; NET_GetPacket, NET_CompareAdr,
 * Netchan_Process, SV_ExecuteClientMessage, Sys_DoubleTime, rand (wrapped),
 * SV_Physics, Cbuf_Execute and SV_SendClientMessages the harness's; svs,
 * sv, realtime, net_message, net_from and master_adr the harness's
 * storage.
 */

#include "quakedef.h"

/* sv_main.c declares these itself: slices H2, H3 and H4a moved them to
 * sv_main_hw.rs, and they were static there before */
void SV_SendBan (void);
qboolean SV_FilterPacket (void);
void SV_ConnectionlessPacket (void);
void SV_CheckLog (void);
void SV_CheckTimeouts (void);
void SV_GetConsoleCommands (void);
void SV_CheckVars (void);

#include SV_FIXTURE
