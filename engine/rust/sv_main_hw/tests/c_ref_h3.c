/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_h3.c -- the C original of HexenWorld's connectionless packet
 * handlers (sv_main.c, #469 slice H3), as one translation unit, for the
 * differential harness.  run_h3_harness.sh compiles it with -DSV_FIXTURE
 * naming sv_main_hw_h3.c and -DREF_PREFIX naming a prefix, so it and the
 * Rust link into one binary: c_ for the C as the source reads in IEEE
 * arithmetic, f_ for the same C under the engine's -ffast-math.  The seven
 * functions and the rcon_password cvar are static in the original, so each
 * copy keeps its own; the accessors below, named with the prefix, are how
 * the harness calls the two entry points sv_main.c keeps calling
 * (SV_ConnectionlessPacket from SV_ReadPackets, SV_CheckLog from SV_Frame)
 * and seeds the cvar.  Their callees are not renamed: the Cmd_* tokenizer
 * functions, SV_BeginRedirect, SV_EndRedirect, CON_Printf, NET_SendPacket
 * and NET_AdrToString are the harness's; SV_CalcPing, Info_ValueForKey,
 * q_strlcat, the MSG_* readers and (since slice H4b) SVC_DirectConnect the
 * Rust archive's (the engine's, which both sides call); svs, realtime, net_from, net_message
 * and sv_fraglogfile the harness's storage; atoi, strcmp and q_snprintf the
 * C library's and the engine's.
 */

#include "quakedef.h"

/* sv_main.c defined it, between SVC_Ping and Rcon_Validate; sv_main_hw.rs
 * does since slice H4b */
void SVC_DirectConnect (void);

#include SV_FIXTURE

#define REF_CAT2(a, b)	a##b
#define REF_CAT(a, b)	REF_CAT2(a, b)
#define REF(name)	REF_CAT(REF_PREFIX, name)

void REF(SV_ConnectionlessPacket) (void);
void REF(SV_CheckLog) (void);
cvar_t *REF(RconPassword) (void);
int REF(LogHighwater) (void);
int REF(LogFlush) (void);

void REF(SV_ConnectionlessPacket) (void)	{ SV_ConnectionlessPacket (); }
void REF(SV_CheckLog) (void)			{ SV_CheckLog (); }
cvar_t *REF(RconPassword) (void)		{ return &rcon_password; }
int REF(LogHighwater) (void)			{ return LOG_HIGHWATER; }
int REF(LogFlush) (void)			{ return LOG_FLUSH; }
