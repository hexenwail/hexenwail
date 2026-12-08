/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_h2.c -- the C original of HexenWorld's packet filtering (sv_main.c,
 * #469 slice H2), as one translation unit, for the differential harness.
 * run_h2_harness.sh compiles it with -DSV_FIXTURE naming sv_main_hw_h2.c and
 * -DREF_PREFIX naming a prefix, so it and the Rust link into one binary: c_
 * for the C as the source reads in IEEE arithmetic, f_ for the same C under
 * the engine's -ffast-math.  The six functions and the filter list are
 * static in the original, so each copy keeps its own; the accessors below,
 * named with the prefix, are how the harness calls the functions and seeds
 * and reads the list, its count and the cvar.  Their callees are not
 * renamed: CON_Printf, Cmd_Argv, FS_MakePath, Sys_fopen and NET_SendPacket
 * are the harness's, net_from its storage, and atoi, fprintf and fclose the
 * C library's.
 */

#include "quakedef.h"

#include SV_FIXTURE

#define REF_CAT2(a, b)	a##b
#define REF_CAT(a, b)	REF_CAT2(a, b)
#define REF(name)	REF_CAT(REF_PREFIX, name)

void REF(SV_AddIP_f) (void);
void REF(SV_RemoveIP_f) (void);
void REF(SV_ListIP_f) (void);
void REF(SV_WriteIP_f) (void);
void REF(SV_SendBan) (void);
qboolean REF(SV_FilterPacket) (void);
unsigned int *REF(IpFilters) (void);
int *REF(NumIpFilters) (void);
cvar_t *REF(Filterban) (void);
int REF(MaxIpFilters) (void);
size_t REF(IpFilterSize) (void);

void REF(SV_AddIP_f) (void)		{ SV_AddIP_f (); }
void REF(SV_RemoveIP_f) (void)		{ SV_RemoveIP_f (); }
void REF(SV_ListIP_f) (void)		{ SV_ListIP_f (); }
void REF(SV_WriteIP_f) (void)		{ SV_WriteIP_f (); }
void REF(SV_SendBan) (void)		{ SV_SendBan (); }
qboolean REF(SV_FilterPacket) (void)	{ return SV_FilterPacket (); }

/* the list as mask, compare pairs, all MAX_IPFILTERS of them */
unsigned int *REF(IpFilters) (void)	{ return &ipfilters[0].mask; }
int *REF(NumIpFilters) (void)		{ return &numipfilters; }
cvar_t *REF(Filterban) (void)		{ return &filterban; }
int REF(MaxIpFilters) (void)		{ return MAX_IPFILTERS; }
size_t REF(IpFilterSize) (void)		{ return sizeof (ipfilter_t); }
