/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * abi_layout.c -- every struct the Rust engine archive shares with C, laid
 * out by the C compiler of the target being built, compared field by field
 * with the layout rustc chose for the same target.
 *
 * The per-subsystem differential harnesses already do this, but only on the
 * build host: they fork, install signal handlers and map guard pages, so they
 * cannot run under node.  Rust is linked into every target now, including the
 * ILP32 WebAssembly client, and on wasm32 a pointer is 4 bytes, so a layout
 * that was only ever checked at 8 would be a silent heap corruption rather
 * than a build failure.  This file is deliberately plain C99 with no OS
 * calls, so the one source runs natively and, built with emcc, under node.
 *
 * The Rust side exports <Struct>_sizeof / _alignof / _offsetof_<field>
 * accessors (see the modules under engine/rust/src); this program calls each and
 * compares it with sizeof / offsetof on the engine's own header.  Built by
 * scripts/check-rust-abi.sh, against the HexenWorld include order that the
 * msg_io and info_str harnesses use.
 */

#include "q_stdinc.h"
#include "q_endian.h"
#include "sizebuf.h"
#include "link_ops.h"
#include "hashindex.h"
struct cvar_s;		/* cvar.h names it in a prototype before defining it */
#include "cvar.h"
#include "protocol.h"		/* hexenworld/shared: the H2W usercmd_t */
#include "wad.h"
#include "compiler.h"	/* FUNC_* macros, which sys.h uses */
/* net.h uses FUNC_PRINTF, so it comes after compiler.h.  No H2W_INTEGRATED is
 * defined for this program, so its renaming macros stay off and netchan_t is
 * the plain struct. */
#include "net.h"
#include "sys.h"	/* fsfind_t, for the Sys_Find* stubs quakefs.rs needs */

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

/* mplane_t lives in three model headers (gl_model.h, model.h, sv_model.h)
 * that each drag in a renderer or the whole server.  The mathlib harness
 * copies the definition for the same reason.  All three headers carry the
 * same four fields and pad, and gl_model.h warns that the layout is shared
 * with assembly, so it does not drift quietly. */
typedef struct abi_mplane_s {
	vec3_t	normal;
	float	dist;
	byte	type;
	byte	signbits;
	byte	pad[2];
} abi_mplane_t;

/* The hull traces' structs (engine/rust/src/world_trace.rs, #455), copied
 * for the same reason: hull_t and mclipnode_t live in the three model
 * headers, trace_t in two world.h files that each need edict_t.  The copies
 * are tied to the real headers by the world_trace harness, which compares
 * the engine's own offsetof against these accessors on the host; this file
 * carries the comparison to wasm32, where every pointer field moves. */
typedef struct {
	int	planenum;
	int	children[2];	/* dclipnode2_t: ENABLE_BSP2 is always defined */
} abi_mclipnode_t;

typedef struct {
	abi_mclipnode_t	*clipnodes;
	abi_mplane_t	*planes;
	int		firstclipnode;
	int		lastclipnode;
	vec3_t		clip_mins;
	vec3_t		clip_maxs;
} abi_hull_t;

typedef struct {
	qboolean	allsolid, startsolid, inopen, inwater;
	float		fraction;
	vec3_t		endpos;
	struct { vec3_t normal; float dist; } plane;
	void		*ent;
} abi_trace_t;

/* world_hull.rs reads its target layouts through this table, which every
 * target's own engine/rust/world_target.c fills.  The header is plain, so it
 * is included rather than copied; the definition below is a stand-in that
 * lets this program link the archive's world_hull objects without a server. */
#include "world_target.h"
#include "phys_target.h"
#include "sv_main_target.h"
#include "sv_ents_hw_target.h"
#include "sv_main_hw_target.h"
const world_target_facts_t World_TargetFacts;
const phys_target_facts_t Phys_TargetFacts;
double Phys_HostFrametime (void) { return 0; }
struct edict_s *Phys_SvPlayer (void) { return NULL; }
float Phys_MaxVelocity (void) { return 0; }
float Phys_Gravity (void) { return 0; }
int Phys_EdictSize (void) { return 0; }
int Phys_NumEdicts (void) { return 0; }
int Phys_MaxClients (void) { return 0; }
int Phys_MapChecks (void) { return 0; }
float Phys_Elevators (void) { return 0; }
int NUM_FOR_EDICT (void *e) { (void) e; return 0; }
int Phys_NoStep (void) { return 0; }
int Phys_ClientActive (int num) { (void) num; return 0; }
int Phys_PlayerPreThink (void) { return 0; }
int Phys_PlayerPostThink (void) { return 0; }
float *Phys_ForceRetouch (void) { return NULL; }
int Phys_StartFrame (void) { return 0; }
int *Phys_PhysicsWalk (void) { return NULL; }
double Phys_Realtime (void) { return 0; }
double *Phys_HostFrametimePtr (void) { return NULL; }
double *Phys_SvTimePtr (void) { return NULL; }
int Phys_FreezeNonClients (void) { return 0; }
float *Phys_FrameTimeGlobal (void) { return NULL; }
int *Phys_Newmis (void) { return NULL; }
float Phys_MinTic (void) { return 0; }
const char *Phys_WaterSound (void) { return NULL; }
float Phys_MaxTic (void) { return 0; }
/* Hexen II's sv_main.c ports (#469); the parenthesised name keeps a
 * Host_Error macro, if a header ever brings one, from rewriting the stub */
const sv_main_target_facts_t SvMain_TargetFacts;
struct sizebuf_s *SvMain_Datagram (void) { return NULL; }
const char **SvMain_SoundPrecache (void) { return NULL; }
int sv_protocol;
void (Host_Error) (const char *error, ...) { (void) error; abort (); }
/* The physics and spawn objects call these sv_main_target.c adapters. */
void SV_StartSound (struct edict_s *entity, int channel, const char *sample, int volume, float attenuation)
{
	(void) entity; (void) channel; (void) sample; (void) volume; (void) attenuation;
	abort ();
}
void SV_CreateBaseline (void) { abort (); }
const sv_main_ents_facts_t SvMainEnts_TargetFacts;
struct edict_s *SvMain_Edicts (void) { return NULL; }
int SvMain_NumEdicts (void) { return 0; }
int SvMain_EdictSize (void) { return 0; }
struct qmodel_s *SvMain_WorldModel (void) { return NULL; }
void *SvMain_States (void) { return NULL; }
struct client_s *SvMain_Clients (void) { return NULL; }
int SvMain_Protocol (void) { return 0; }
int SvMain_JSProtocol19 (int protocol) { (void) protocol; return 0; }
int SvMain_UpdatePlayer (void) { return 0; }
int SvMain_UpdateMonsters (void) { return 0; }
int SvMain_UpdateMissiles (void) { return 0; }
int SvMain_UpdateMisc (void) { return 0; }
int SvMain_NetSort (void) { return 0; }
/* Slice D's connect/signon accessors (#469).  Slice C's SV_SendClientMessages
 * calls SV_SendSignonBuffer, so the archive object holding it is pulled in
 * and every accessor it names must resolve; none is ever called. */
const sv_main_connect_facts_t SvMainConnect_TargetFacts;
int SvMain_MaxClients (void) { return 0; }
int SvMain_Coop (void) { return 0; }
int SvMain_Deathmatch (void) { return 0; }
int SvMain_KingOfHill (void) { return 0; }
int SvMain_LoadGame (void) { return 0; }
unsigned short SvMain_PrecacheCRC (void) { return 0; }
struct sizebuf_s *SvMain_Signon (void) { return NULL; }
unsigned char *SvMain_SignonBufs (void) { return NULL; }
int SvMain_NumSignonBuffers (void) { return 0; }
void SvMain_SetNumSignonBuffers (int v) { (void) v; }
int SvMain_SignonSize (int i) { (void) i; return 0; }
void SvMain_SetSignonSize (int i, int v) { (void) i; (void) v; }
const char **SvMain_ModelPrecache (void) { return NULL; }
int SvMain_NumExItems (void) { return 0; }
void *SvMain_ExItems (void) { return NULL; }
unsigned char SvMain_CdTrack (void) { return 0; }
const char *SvMain_MidiName (void) { return NULL; }
const char *SvMain_ModName (void) { return NULL; }
const char *SvMain_Skybox (void) { return NULL; }
int *SvMain_NetActiveConnections (void) { return NULL; }
struct qmodel_s **SvMain_Models (void) { return NULL; }
int SvMain_IsDedicated (void) { return 0; }
void *NET_CheckNewConnections (void) { return NULL; }
int NET_IsLocalConnection (void *sock) { (void) sock; return 0; }
int NET_MaxUnreliableMessage (void *sock) { (void) sock; return 0; }
const char *NET_QSocketGetAddressString (const void *sock) { (void) sock; return NULL; }
int NET_SendToAll (void *data, double blocktime) { (void) data; (void) blocktime; return 0; }
/* H4c (#469): hwsv's SV_Frame calls SV_SendClientMessages, which in this
 * all-features link resolves to Hexen II's Rust version (slice C), so what
 * that one reaches has to be stood in for here. hwsv itself links
 * sv_send_hw.rs's HexenWorld version and never sees these. */
const sv_main_datagram_facts_t SvMainDatagram_TargetFacts;
struct sizebuf_s *SvMain_ReliableDatagram (void) { return NULL; }
void SvMain_SetDatagramDropped (int v) { (void) v; }
unsigned int SvMain_InfoMask (void) { return 0; }
unsigned int SvMain_InfoMask2 (void) { return 0; }
int SvMain_MaxDatagramCvar (void) { return 0; }
double SvMain_Realtime (void) { return 0.0; }
void SV_SetIdealPitch (void) { }
int NET_CanSendMessage (void *sock) { (void) sock; return 0; }
int NET_SendUnreliableMessage (void *sock, struct sizebuf_s *msg) { (void) sock; (void) msg; return 0; }
int NET_SendMessage (void *sock, struct sizebuf_s *msg) { (void) sock; (void) msg; return 0; }
/* E1 / slice E (#469): SV_ClientInventoryPage and SV_GetLevelname, which
 * slice D's port calls, are the archive's own now (sv_main_inv.rs); its
 * accessors and the engine functions it calls are stood in for here. */
const sv_main_inv_facts_t SvMainInv_TargetFacts;
void *SvMain_InventoryPages (void) { return NULL; }
int *SvMain_NextPageId (void) { return NULL; }
char *SvMain_SkyboxBuf (void) { return NULL; }
int *SvMain_ServerFlags (void) { return NULL; }
float *SvMain_GlobalServerFlags (void) { return NULL; }
int SvMain_HostStringCount (void) { return 0; }
char *SvMain_ComToken (void) { return NULL; }
struct client_s **SvMain_HostClient (void) { return NULL; }
const char *Host_GetString (int idx) { (void) idx; return NULL; }
unsigned char *SvMain_FatPvs (void) { return NULL; }
/* E2 / slice E: sv_main_spawn.rs's accessors and engine calls.  The facts
 * accessors above pull its object in, so each must resolve; none is ever
 * called. */
const sv_main_spawn_facts_t SvMainSpawn_TargetFacts;
unsigned char *SvMainSpawn_Server (void) { return NULL; }
unsigned char *SvMainSpawn_Static (void) { return NULL; }
unsigned char *SvMainSpawn_Globals (void) { return NULL; }
unsigned char *SvMainSpawn_Progs (void) { return NULL; }
unsigned char *SvMainSpawn_Functions (void) { return NULL; }
int *SvMainSpawn_PhysicsWalk (void) { return NULL; }
int *SvMainSpawn_CurrentSkill (void) { return NULL; }
double *SvMainSpawn_HostFrametime (void) { return NULL; }
int *SvMainSpawn_Protocol (void) { return NULL; }
int SvMainSpawn_ProtocolUserset (void) { return 0; }
int *SvMainSpawn_MaxEdicts (void) { return NULL; }
char *SvMainSpawn_LocalModels (void) { return NULL; }
const char *SvMainSpawn_GamedirNoPath (void) { return NULL; }
unsigned char **SvMainSpawn_HostClient (void) { return NULL; }
int SvMainSpawn_EdictSize (void) { return 0; }
char *SvMainSpawn_PrecacheDummy (void) { return NULL; }
const char *SvMainSpawn_HostnameString (void) { return NULL; }
int SvMainSpawn_CoopInteger (void) { return 0; }
float SvMainSpawn_CoopValue (void) { return 0; }
float SvMainSpawn_DeathmatchValue (void) { return 0; }
int SvMainSpawn_SkillInteger (void) { return 0; }
int SvMainSpawn_MapChecksInteger (void) { return 0; }
int SvMainSpawn_DeveloperInteger (void) { return 0; }
float SvMainSpawn_MaxEdictsValue (void) { return 0; }
int SvMainSpawn_MaxTempEdictsInteger (void) { return 0; }
float SvMainSpawn_RandomclassValue (void) { return 0; }
float *SvMainSpawn_CenterTimeOff (void) { return NULL; }
int *SvMainSpawn_TotalLoadingSize (void) { return NULL; }
int *SvMainSpawn_CurrentLoadingSize (void) { return NULL; }
int *SvMainSpawn_LoadingStage (void) { return NULL; }
void SvMainSpawn_ShowLoadingSize (void) { }
void SvMainSpawn_EndLoadingPlaque (void) { }
int *SvMainSpawn_FlushTextures (void) { return NULL; }
/* Slice F: sv_main_init.rs's facts, accessors and engine calls; none is
 * ever called. */
const sv_main_init_facts_t SvMainInit_TargetFacts;
int SvMainInit_Active (void) { return 0; }
int *SvMainInit_ProtocolUserset (void) { return NULL; }
int *SvMainInit_KingOfHill (void) { return NULL; }
int SvMainInit_Argc (void) { return 0; }
char **SvMainInit_Argv (void) { return NULL; }
double SvMain_Time (void) { return 0; }
void Host_Callback_Notify (void *var) { (void) var; abort (); }
void SV_DebugMoveStep_Changed (void *var) { (void) var; abort (); }
void SV_UserInit (void) { abort (); }
FILE *Sys_fopen (const char *path, const char *mode) { (void) path; (void) mode; abort (); }
/* Slice G1: sv_ents_hw.rs's facts, fat PVS storage and the model indices it
 * reads from sv_send_hw_target.c; none is ever used. */
const sv_ents_hw_facts_t SvEntsHw_TargetFacts;
unsigned char *SvEntsHw_FatPvs (void) { return NULL; }
int sv_magicmissmodel, sv_ravenmodel, sv_raven2model;
/* Slice G2: the alpha field offset's storage and the field table the
 * HexenWorld SV_ResolveAlphaField walks; none is ever used. */
int sv_alpha_field_ofs;
int ED_NumFieldDefs (void) { abort (); }
void *ED_FieldDefAt (int i) { (void) i; abort (); }
/* Slice G4: the player models sv_send_hw_target.c holds and the server globals
 * sv_ents_hw_target.c reads; none is ever used. */
int sv_playermodel[6];
unsigned char *SvEntsHw_Clients (void) { return NULL; }
int SvEntsHw_NumEdicts (void) { return 0; }
int SvEntsHw_EdictSize (void) { return 0; }
int SvEntsHw_DmMode (void) { return 0; }
int SvEntsHw_ProgsHaveSiege (void) { return 0; }
/* Slice H1: sv_main_hw.rs's facts and the server globals
 * sv_main_hw_target.c reads; none is ever used. */
const sv_main_hw_facts_t SvMainHw_TargetFacts;
unsigned char *SvMainHw_Clients (void) { return NULL; }
double SvMainHw_Realtime (void) { return 0; }
double SvMainHw_SvTime (void) { return 0; }
int SvMainHw_DmMode (void) { return 0; }
int SvMainHw_ProgsHaveSiege (void) { return 0; }
float SvMainHw_Timelimit (void) { return 0; }
float SvMainHw_Fraglimit (void) { return 0; }
float SvMainHw_DefLosses (void) { return 0; }
float SvMainHw_AttLosses (void) { return 0; }
/* Slice H2: &net_from, and NET_SendPacket, hwsv's net_udp_hw_target.c
 * wrapper that SV_SendBan calls; neither is ever used. */
unsigned char *SvMainHw_NetFrom (void) { return NULL; }
void NET_SendPacket (int length, void *data, const netadr_t *to) { (void) length; (void) data; (void) to; abort (); }
/* Slice H3: &net_message, &svs and sv_fraglogfile, and what the
 * connectionless handlers call outside the crate: hwsv's sv_send.c redirect
 * (its redirect_t passed as the int it is) and net_udp_hw_target.c's
 * NET_AdrToString; none is ever used.  (SVC_DirectConnect, which they call,
 * is the crate's since slice H4b.) */
sizebuf_t *SvMainHw_NetMessage (void) { return NULL; }
unsigned char *SvMainHw_Svs (void) { return NULL; }
FILE *SvMainHw_FragLogFile (void) { return NULL; }
void SV_BeginRedirect (int rd) { (void) rd; abort (); }
void SV_EndRedirect (void) { abort (); }
const char *NET_AdrToString (const netadr_t *a) { (void) a; abort (); }
/* Slice H4a: sv.edicts, &sv.reliable_datagram, sv_globals.self and the two
 * disconnect functions, and what the drop and frame helpers call outside
 * the crate: hwsv's sv_send.c SV_BroadcastPrintf and sys_unix.c
 * Sys_ConsoleInput (PR_ExecuteProgram, PR_GetString and va are stubbed
 * below and above for earlier slices); none is ever used. */
unsigned char *SvMainHw_SvEdicts (void) { return NULL; }
sizebuf_t *SvMainHw_ReliableDatagram (void) { return NULL; }
int *SvMainHw_GlobalSelf (void) { return NULL; }
int SvMainHw_ClientDisconnect (void) { return 0; }
int SvMainHw_SpectatorDisconnect (void) { return 0; }
void SV_BroadcastPrintf (int level, const char *fmt, ...) { (void) level; (void) fmt; abort (); }
const char *Sys_ConsoleInput (void) { abort (); }
/* Slice H4b: sv_protocol, sv_highchars, maxclients, maxspectators and the
 * SetNewParms function and parms, and what SVC_DirectConnect calls outside
 * the crate: hwsv's net_udp_hw_target.c NET_CompareAdr and
 * net_chan_target.c Netchan_Setup and (variadic) Netchan_OutOfBandPrint
 * (EDICT_NUM, ED_ClearEdict and PR_ExecuteProgram are stubbed below, and
 * Cvar_SetValueQuick is the crate's); none is ever used. */
int SvMainHw_Protocol (void) { return 0; }
int SvMainHw_HighChars (void) { return 0; }
cvar_t *SvMainHw_MaxClients (void) { return NULL; }
cvar_t *SvMainHw_MaxSpectators (void) { return NULL; }
int SvMainHw_SetNewParms (void) { return 0; }
float *SvMainHw_Parms (void) { return NULL; }
qboolean NET_CompareAdr (const netadr_t *a, const netadr_t *b) { (void) a; (void) b; abort (); }
void Netchan_Setup (netchan_t *chan, const netadr_t *adr) { (void) chan; (void) adr; abort (); }
void Netchan_OutOfBandPrint (const netadr_t *adr, const char *format, ...) { (void) adr; (void) format; abort (); }
/* Slice H4c: &realtime and &sv.time, and what the packet reader and the
 * frame call outside the crate: hwsv's net_udp_hw_target.c NET_GetPacket,
 * net_chan_target.c Netchan_Process and sv_user.c SV_ExecuteClientMessage
 * (Sys_DoubleTime is stubbed below; SV_Physics, Cbuf_Execute and
 * SV_SendClientMessages are the crate's in this union of features, rand the
 * C library's, and Master_Heartbeat the crate's since slice I1); none is
 * ever used. */
double *SvMainHw_RealtimeAddr (void) { return NULL; }
double *SvMainHw_SvTimeAddr (void) { return NULL; }
int NET_GetPacket (void) { abort (); }
qboolean Netchan_Process (netchan_t *chan) { (void) chan; abort (); }
void SV_ExecuteClientMessage (void *cl) { (void) cl; abort (); }
/* Slice I1: master_adr, &sv_logfile and the command line, and what the
 * heartbeat, the final message, the shutdown and the network init call
 * outside the crate: hwsv's net_udp_hw_target.c NET_Init and NET_Shutdown
 * and net_chan_target.c Netchan_Init and Netchan_Transmit (COM_CheckParm is
 * stubbed below, and SZ_Clear is the crate's); none is ever used. */
unsigned char *SvMainHw_MasterAdr (void) { return NULL; }
FILE **SvMainHw_LogFileAddr (void) { return NULL; }
int SvMainHw_Argc (void) { return 0; }
char **SvMainHw_Argv (void) { return NULL; }
void NET_Init (int port) { (void) port; abort (); }
void NET_Shutdown (void) { abort (); }
void Netchan_Init (void) { abort (); }
qboolean Netchan_Transmit (netchan_t *chan, int length, byte *data) { (void) chan; (void) length; (void) data; abort (); }
/* Slice I2: sv_main_hw.rs's init facts table and the server globals it
 * reads, and what SV_Init, SV_InitLocal and the serverinfo callback call
 * outside the crate (the cvar, command, hunk, Huffman and filesystem calls
 * are the crate's in this union of features); none is ever used. */
const sv_main_hw_init_facts_t SvMainHw_InitFacts;
char *SvMainHw_LocalModels (void) { return NULL; }
int *SvMainHw_ProtocolAddr (void) { return NULL; }
void *SvMainHw_MemBase (void) { return NULL; }
int SvMainHw_MemSize (void) { return 0; }
int *SvMainHw_HostHunkLevel (void) { return NULL; }
int *SvMainHw_HostInitialized (void) { return NULL; }
int SvMainHw_SvState (void) { return 0; }
const char *SvMainHw_ExeStamp (void) { return NULL; }
void SV_BroadcastCommand (const char *fmt, ...) { (void) fmt; abort (); }
void SV_InitOperatorCommands (void) { abort (); }
void COM_Init (void) { abort (); }
void PR_Init (void) { abort (); }
void Mod_Init (void) { abort (); }
void Pmove_Init (void) { abort (); }
void SV_PrintMapCheck (mapcheck_t status, const char *format, ...) { (void) status; (void) format; abort (); }
int SaveGamestate (int clients_only) { (void) clients_only; abort (); }
void Host_ClearMemory (void) { abort (); }
void PR_LoadProgs (void) { abort (); }
int PR_HasField (const char *name) { (void) name; abort (); }
void Host_LoadStrings (void) { abort (); }
void ED_ClearEdict (void *e) { (void) e; abort (); }
void *Mod_ForName (const char *name, int crash) { (void) name; (void) crash; abort (); }
int PR_SetEngineString (const char *s) { (void) s; abort (); }
void ED_LoadFromFile (const char *data) { (void) data; abort (); }
const char *COM_SkipPath (const char *pathname) { (void) pathname; abort (); }
void *EDICT_NUM (int n) { (void) n; abort (); }
unsigned char *Mod_LeafPVS (void *leaf, void *model) { (void) leaf; (void) model; abort (); }
struct qmodel_s **World_SvModels (void) { return NULL; }
int pr_edict_size; /* progs.h: byte stride used by world_move's trigger diagnostic */
struct edict_s *World_SvEdicts (void) { return NULL; }
struct qmodel_s *World_SvWorldModel (void) { return NULL; }
double World_SvTime (void) { return 0; }
int *World_GlobalSelf (void) { return NULL; }
int *World_GlobalOther (void) { return NULL; }
float *World_GlobalTime (void) { return NULL; }
void PR_ExecuteProgram (int fnum, const char *funcname) { (void) fnum; (void) funcname; }
const char *PR_GetString (int num) { (void) num; return ""; }
void *GetEdictFieldValue (void *ed, const char *field) { (void) ed; (void) field; return NULL; }

/* areanode_t from world.h, copied as the hull structs are; world_link.rs
 * links to world.c's sv_areanodes, stood in for here. */
typedef struct abi_areanode_s {
	int			axis;
	float			dist;
	struct abi_areanode_s	*children[2];
	link_t			trigger_edicts;
	link_t			solid_edicts;
} abi_areanode_t;
abi_areanode_t sv_areanodes[32];

/* The zone structures are private to zone.c and never appear in zone.h, and
 * cache_user_t's block in zone.h is behind `#if !defined(SERVERONLY)` -- which
 * this program is compiled with.  So they are copied here, as mplane_t is
 * above, and the zone port's own differential harness is what proves the copy
 * did not drift: it compares the bytes either implementation leaves in the
 * hunk, which follow from these sizes and offsets. */
typedef struct abi_memblock_s {
	int	size;
	int	tag;
	int	magic;
	int	pad;
	struct abi_memblock_s	*next, *prev;
} abi_memblock_t;

typedef struct abi_memzone_s {
	int		size;
	abi_memblock_t	blocklist;
	abi_memblock_t	*rover;
} abi_memzone_t;

typedef struct abi_zonelist_s {
	int		id, magic;
	const char	*name;
	abi_memzone_t	*zone;
	struct abi_zonelist_s	*next;
} abi_zonelist_t;

typedef struct abi_hunk_s {
	int	sentinal;
	int	size;
	char	name[24];
} abi_hunk_t;

typedef struct abi_cache_user_s {
	void	*data;
} abi_cache_user_t;

typedef struct abi_cache_system_s {
	int			size;
	abi_cache_user_t		*user;
	char			name[32];
	struct abi_cache_system_s	*prev, *next;
	struct abi_cache_system_s	*lru_prev, *lru_next;
} abi_cache_system_t;

/* quakeparms_t from engine/hexen2/host.h -- hexen2/server/host.h and
 * hexenworld/server/host.h carry the same definition.  zone.c reaches the
 * command line through the com_argc/com_argv macros, which are
 * `host_parms->argc` and `host_parms->argv` (common.h:92-93). */
typedef struct abi_quakeparms_s {
	const char	*basedir;
	const char	*userdir;
	int		argc;
	char		**argv;
	void		*membase;
	int		memsize;
	int		errstate;
} abi_quakeparms_t;

#define RUST_ACCESSOR(name) extern size_t name(void);
#define STRUCT_ACCESSORS(S) RUST_ACCESSOR(S##_sizeof)

STRUCT_ACCESSORS(SizeBufC)
RUST_ACCESSOR(SizeBufC_alignof)
RUST_ACCESSOR(SizeBufC_offsetof_allowoverflow)
RUST_ACCESSOR(SizeBufC_offsetof_overflowed)
RUST_ACCESSOR(SizeBufC_offsetof_data)
RUST_ACCESSOR(SizeBufC_offsetof_maxsize)
RUST_ACCESSOR(SizeBufC_offsetof_cursize)
RUST_ACCESSOR(SizeBufC_offsetof_name)

STRUCT_ACCESSORS(LinkC)
RUST_ACCESSOR(LinkC_alignof)
RUST_ACCESSOR(LinkC_offsetof_prev)
RUST_ACCESSOR(LinkC_offsetof_next)

STRUCT_ACCESSORS(HashIndexC)
RUST_ACCESSOR(HashIndexC_offsetof_hash_size)
RUST_ACCESSOR(HashIndexC_offsetof_hash)
RUST_ACCESSOR(HashIndexC_offsetof_index_chain)
RUST_ACCESSOR(HashIndexC_offsetof_hash_mask)

STRUCT_ACCESSORS(MathlibMPlane)
RUST_ACCESSOR(MathlibMPlane_offsetof_normal)
RUST_ACCESSOR(MathlibMPlane_offsetof_dist)
RUST_ACCESSOR(MathlibMPlane_offsetof_type)
RUST_ACCESSOR(MathlibMPlane_offsetof_signbits)
STRUCT_ACCESSORS(WorldMClipNode)
RUST_ACCESSOR(WorldMClipNode_offsetof_planenum)
RUST_ACCESSOR(WorldMClipNode_offsetof_children)
STRUCT_ACCESSORS(WorldHull)
RUST_ACCESSOR(WorldHull_alignof)
RUST_ACCESSOR(WorldHull_offsetof_clipnodes)
RUST_ACCESSOR(WorldHull_offsetof_planes)
RUST_ACCESSOR(WorldHull_offsetof_firstclipnode)
RUST_ACCESSOR(WorldHull_offsetof_lastclipnode)
RUST_ACCESSOR(WorldHull_offsetof_clip_mins)
RUST_ACCESSOR(WorldHull_offsetof_clip_maxs)
STRUCT_ACCESSORS(WorldTrace)
RUST_ACCESSOR(WorldTrace_alignof)
RUST_ACCESSOR(WorldTrace_offsetof_allsolid)
RUST_ACCESSOR(WorldTrace_offsetof_startsolid)
RUST_ACCESSOR(WorldTrace_offsetof_inopen)
RUST_ACCESSOR(WorldTrace_offsetof_inwater)
RUST_ACCESSOR(WorldTrace_offsetof_fraction)
RUST_ACCESSOR(WorldTrace_offsetof_endpos)
RUST_ACCESSOR(WorldTrace_offsetof_plane_normal)
RUST_ACCESSOR(WorldTrace_offsetof_plane_dist)
RUST_ACCESSOR(WorldTrace_offsetof_ent)
STRUCT_ACCESSORS(WorldTargetFacts)
RUST_ACCESSOR(WorldTargetFacts_offsetof_hull_size)
RUST_ACCESSOR(WorldTargetFacts_offsetof_solid_bsp)
RUST_ACCESSOR(WorldTargetFacts_offsetof_fl_monster)
RUST_ACCESSOR(WorldTargetFacts_offsetof_model_leafs)
RUST_ACCESSOR(WorldTargetFacts_offsetof_area_nodes)
RUST_ACCESSOR(WorldTargetFacts_offsetof_v_classname)
RUST_ACCESSOR(WorldTargetFacts_offsetof_solid_ghost)
RUST_ACCESSOR(WorldTargetFacts_offsetof_v_goalentity)
RUST_ACCESSOR(WorldTargetFacts_offsetof_fl_set_trace)
RUST_ACCESSOR(PhysTargetFacts_sizeof)
RUST_ACCESSOR(PhysTargetFacts_offsetof_v_hoverz)
RUST_ACCESSOR(PhysTargetFacts_offsetof_movetype_swim)
RUST_ACCESSOR(PhysTargetFacts_offsetof_v_blocked)
RUST_ACCESSOR(PhysTargetFacts_offsetof_max_edicts)
RUST_ACCESSOR(PhysTargetFacts_offsetof_v_v_angle)
RUST_ACCESSOR(PhysTargetFacts_offsetof_movetype_fly)
RUST_ACCESSOR(PhysTargetFacts_offsetof_edict_spawnwalk)
RUST_ACCESSOR(PhysTargetFacts_offsetof_max_clients)
RUST_ACCESSOR(SvMainEntsFacts_sizeof)
RUST_ACCESSOR(SvMainEntsFacts_offsetof_v_cameramode)
RUST_ACCESSOR(SvMainEntsFacts_offsetof_client_frames_count)
RUST_ACCESSOR(SvMainEntsFacts_offsetof_max_client_states)
RUST_ACCESSOR(SvMainEntsFacts_offsetof_max_qpath)
RUST_ACCESSOR(SvMainEntsFacts_offsetof_u_alpha)
RUST_ACCESSOR(SvMainTargetFacts_sizeof)
RUST_ACCESSOR(SvMainTargetFacts_offsetof_msg_sound_update_pos_large)
RUST_ACCESSOR(SvMainTargetFacts_offsetof_default_sound_packet_volume)
RUST_ACCESSOR(SvMainTargetFacts_offsetof_max_sounds_uh2)
RUST_ACCESSOR(SvMainTargetFacts_offsetof_protocol_hexenwail_1)
RUST_ACCESSOR(SvMainTargetFacts_offsetof_default_sound_packet_attenuation)
RUST_ACCESSOR(SvMainInvFacts_sizeof)
RUST_ACCESSOR(SvMainInvFacts_offsetof_max_clients)
RUST_ACCESSOR(SvMainInvFacts_offsetof_ex_size)
RUST_ACCESSOR(SvMainInvFacts_offsetof_ex_next)
RUST_ACCESSOR(SvMainInvFacts_offsetof_client_ex_inventory)
RUST_ACCESSOR(SvMainInvFacts_offsetof_skybox_size)
/* E2 / slice E: sv_main_spawn.rs's facts table, ints then size_ts, so
 * wasm32's 4-byte size_t moves every offset after ss_active */
RUST_ACCESSOR(SvMainSpawnFacts_sizeof)
RUST_ACCESSOR(SvMainSpawnFacts_offsetof_ss_active)
RUST_ACCESSOR(SvMainSpawnFacts_offsetof_sv_active)
RUST_ACCESSOR(SvMainSpawnFacts_offsetof_mc_skill_ents)
RUST_ACCESSOR(SvMainSpawnFacts_offsetof_g_serverflags)
RUST_ACCESSOR(SvMainSpawnFacts_offsetof_localmodel_size)
/* slice F: sv_main_init.rs's facts table, ints, then size_ts, then the
 * cvar pointers */
RUST_ACCESSOR(SvMainInitFacts_sizeof)
RUST_ACCESSOR(SvMainInitFacts_offsetof_fs_userdir)
RUST_ACCESSOR(SvMainInitFacts_offsetof_localmodel_size)
RUST_ACCESSOR(SvMainInitFacts_offsetof_function_s_name)
RUST_ACCESSOR(SvMainInitFacts_offsetof_sv_maxvelocity)
RUST_ACCESSOR(SvMainInitFacts_offsetof_sv_ce_max_size)
/* slice G1: sv_ents_hw.rs's facts table, size_ts then ints */
RUST_ACCESSOR(SvEntsHwFacts_sizeof)
RUST_ACCESSOR(SvEntsHwFacts_offsetof_fatpvs_size)
RUST_ACCESSOR(SvEntsHwFacts_offsetof_contents_solid)
RUST_ACCESSOR(SvEntsHwFacts_offsetof_msg_packmissile)
/* slice G2: the last size_t and the last int it added */
RUST_ACCESSOR(SvEntsHwFacts_offsetof_ddef_s_name)
RUST_ACCESSOR(SvEntsHwFacts_offsetof_u_alpha)
/* slice G3: the last size_t and the last int it added */
RUST_ACCESSOR(SvEntsHwFacts_offsetof_v_max_mana)
RUST_ACCESSOR(SvEntsHwFacts_offsetof_sc2_flags)
/* slice G4: the last size_t and the last int it added */
RUST_ACCESSOR(SvEntsHwFacts_offsetof_v_wpn_sound)
RUST_ACCESSOR(SvEntsHwFacts_offsetof_pf_sound)
/* slice H1: sv_main_hw.rs's facts table, size_ts then ints */
RUST_ACCESSOR(SvMainHwFacts_sizeof)
RUST_ACCESSOR(SvMainHwFacts_offsetof_v_next_playerclass)
RUST_ACCESSOR(SvMainHwFacts_offsetof_cs_spawned)
RUST_ACCESSOR(SvMainHwFacts_offsetof_msg_updateuserinfo)
/* slice H2: the last size_t and the last int it added */
RUST_ACCESSOR(SvMainHwFacts_offsetof_netadr_ip)
RUST_ACCESSOR(SvMainHwFacts_offsetof_a2c_print)
/* slice H3: the last size_t and the last int it added */
RUST_ACCESSOR(SvMainHwFacts_offsetof_log_buf_size)
RUST_ACCESSOR(SvMainHwFacts_offsetof_max_datagram)
/* slice H4a: the last size_t and the last int it added */
RUST_ACCESSOR(SvMainHwFacts_offsetof_v_puzzle_inv1)
RUST_ACCESSOR(SvMainHwFacts_offsetof_max_serverinfo_string)
/* slice H4b: the last size_t and the last int it added */
RUST_ACCESSOR(SvMainHwFacts_offsetof_netadr_size)
RUST_ACCESSOR(SvMainHwFacts_offsetof_whensaid_count)
/* slice H4c: the last size_t and the last int it added */
RUST_ACCESSOR(SvMainHwFacts_offsetof_stats_latched_packets)
RUST_ACCESSOR(SvMainHwFacts_offsetof_statframes)
/* slice I1: the last size_t and the last int it added */
RUST_ACCESSOR(SvMainHwFacts_offsetof_netadr_port)
RUST_ACCESSOR(SvMainHwFacts_offsetof_port_server)
/* slice I2: sv_main_hw.rs's init facts table: a size_t, a double, ints,
 * then pointers */
RUST_ACCESSOR(SvMainHwInitFacts_sizeof)
RUST_ACCESSOR(SvMainHwInitFacts_offsetof_engine_version)
RUST_ACCESSOR(SvMainHwInitFacts_offsetof_print_termonly)
RUST_ACCESSOR(SvMainHwInitFacts_offsetof_developer)
RUST_ACCESSOR(SvMainHwInitFacts_offsetof_sv_ce_max_size)
STRUCT_ACCESSORS(WorldAreaNode)
RUST_ACCESSOR(WorldAreaNode_offsetof_dist)
RUST_ACCESSOR(WorldAreaNode_offsetof_children)
RUST_ACCESSOR(WorldAreaNode_offsetof_trigger_edicts)
RUST_ACCESSOR(WorldAreaNode_offsetof_solid_edicts)

STRUCT_ACCESSORS(CvarC)
RUST_ACCESSOR(CvarC_alignof)
RUST_ACCESSOR(CvarC_offsetof_name)
RUST_ACCESSOR(CvarC_offsetof_string)
RUST_ACCESSOR(CvarC_offsetof_flags)
RUST_ACCESSOR(CvarC_offsetof_value)
RUST_ACCESSOR(CvarC_offsetof_integer)
RUST_ACCESSOR(CvarC_offsetof_callback)
RUST_ACCESSOR(CvarC_offsetof_next)
RUST_ACCESSOR(CvarC_offsetof_default_string)

STRUCT_ACCESSORS(ZonelistC)
RUST_ACCESSOR(ZonelistC_offsetof_id)
RUST_ACCESSOR(ZonelistC_offsetof_magic)
RUST_ACCESSOR(ZonelistC_offsetof_name)
RUST_ACCESSOR(ZonelistC_offsetof_zone)
RUST_ACCESSOR(ZonelistC_offsetof_next)

STRUCT_ACCESSORS(MemBlockC)
RUST_ACCESSOR(MemBlockC_alignof)
RUST_ACCESSOR(MemBlockC_offsetof_size)
RUST_ACCESSOR(MemBlockC_offsetof_tag)
RUST_ACCESSOR(MemBlockC_offsetof_magic)
RUST_ACCESSOR(MemBlockC_offsetof_pad)
RUST_ACCESSOR(MemBlockC_offsetof_next)
RUST_ACCESSOR(MemBlockC_offsetof_prev)

STRUCT_ACCESSORS(MemZoneC)
RUST_ACCESSOR(MemZoneC_offsetof_size)
RUST_ACCESSOR(MemZoneC_offsetof_blocklist)
RUST_ACCESSOR(MemZoneC_offsetof_rover)

STRUCT_ACCESSORS(HunkC)
RUST_ACCESSOR(HunkC_offsetof_sentinal)
RUST_ACCESSOR(HunkC_offsetof_size)
RUST_ACCESSOR(HunkC_offsetof_name)

STRUCT_ACCESSORS(CacheUserC)
RUST_ACCESSOR(CacheUserC_offsetof_data)

STRUCT_ACCESSORS(CacheSystemC)
RUST_ACCESSOR(CacheSystemC_alignof)
RUST_ACCESSOR(CacheSystemC_offsetof_size)
RUST_ACCESSOR(CacheSystemC_offsetof_user)
RUST_ACCESSOR(CacheSystemC_offsetof_name)
RUST_ACCESSOR(CacheSystemC_offsetof_prev)
RUST_ACCESSOR(CacheSystemC_offsetof_next)
RUST_ACCESSOR(CacheSystemC_offsetof_lru_prev)
RUST_ACCESSOR(CacheSystemC_offsetof_lru_next)

STRUCT_ACCESSORS(QuakeParmsC)
RUST_ACCESSOR(QuakeParmsC_offsetof_basedir)
RUST_ACCESSOR(QuakeParmsC_offsetof_userdir)
RUST_ACCESSOR(QuakeParmsC_offsetof_argc)
RUST_ACCESSOR(QuakeParmsC_offsetof_argv)
RUST_ACCESSOR(QuakeParmsC_offsetof_membase)
RUST_ACCESSOR(QuakeParmsC_offsetof_memsize)
RUST_ACCESSOR(QuakeParmsC_offsetof_errstate)

STRUCT_ACCESSORS(UsercmdC)
RUST_ACCESSOR(UsercmdC_alignof)
RUST_ACCESSOR(UsercmdC_offsetof_msec)
RUST_ACCESSOR(UsercmdC_offsetof_angles)
RUST_ACCESSOR(UsercmdC_offsetof_forwardmove)
RUST_ACCESSOR(UsercmdC_offsetof_sidemove)
RUST_ACCESSOR(UsercmdC_offsetof_upmove)
RUST_ACCESSOR(UsercmdC_offsetof_buttons)
RUST_ACCESSOR(UsercmdC_offsetof_impulse)
RUST_ACCESSOR(UsercmdC_offsetof_light_level)

/* cmd_function_t and cmdalias_t are private to cmd.c, so this program spells
 * out copies of them (as it does for mplane_t) and compares Rust's view with
 * the C compiler's. */
typedef struct abi_cmd_function_s {
	struct abi_cmd_function_s *next;
	const char *name;
	void (*function)(void);
} abi_cmd_function_t;

typedef struct abi_cmd_alias_s {
	struct abi_cmd_alias_s *next;
	char name[32];
	char *value;
} abi_cmd_alias_t;

STRUCT_ACCESSORS(CmdFunctionC)
RUST_ACCESSOR(CmdFunctionC_alignof)
RUST_ACCESSOR(CmdFunctionC_offsetof_next)
RUST_ACCESSOR(CmdFunctionC_offsetof_name)
RUST_ACCESSOR(CmdFunctionC_offsetof_function)

STRUCT_ACCESSORS(CmdAliasC)
RUST_ACCESSOR(CmdAliasC_alignof)
RUST_ACCESSOR(CmdAliasC_offsetof_next)
RUST_ACCESSOR(CmdAliasC_offsetof_name)
RUST_ACCESSOR(CmdAliasC_offsetof_value)

RUST_ACCESSOR(Cmd_MAX_ARGS)
RUST_ACCESSOR(Cmd_MAX_ALIAS_NAME)

/* net_chan's channel-layer struct: caller-owned, embedded by cl_hw.c and by
 * the server's client struct, with 7500-byte buffers inline. */
STRUCT_ACCESSORS(NetChanC)
RUST_ACCESSOR(NetChanC_alignof)
RUST_ACCESSOR(NetChanC_offsetof_fatal_error)
RUST_ACCESSOR(NetChanC_offsetof_last_received)
RUST_ACCESSOR(NetChanC_offsetof_frame_latency)
RUST_ACCESSOR(NetChanC_offsetof_frame_rate)
RUST_ACCESSOR(NetChanC_offsetof_drop_count)
RUST_ACCESSOR(NetChanC_offsetof_good_count)
RUST_ACCESSOR(NetChanC_offsetof_remote_address)
RUST_ACCESSOR(NetChanC_offsetof_cleartime)
RUST_ACCESSOR(NetChanC_offsetof_rate)
RUST_ACCESSOR(NetChanC_offsetof_incoming_sequence)
RUST_ACCESSOR(NetChanC_offsetof_incoming_acknowledged)
RUST_ACCESSOR(NetChanC_offsetof_incoming_reliable_acknowledged)
RUST_ACCESSOR(NetChanC_offsetof_incoming_reliable_sequence)
RUST_ACCESSOR(NetChanC_offsetof_outgoing_sequence)
RUST_ACCESSOR(NetChanC_offsetof_reliable_sequence)
RUST_ACCESSOR(NetChanC_offsetof_last_reliable_sequence)
RUST_ACCESSOR(NetChanC_offsetof_message)
RUST_ACCESSOR(NetChanC_offsetof_message_buf)
RUST_ACCESSOR(NetChanC_offsetof_reliable_length)
RUST_ACCESSOR(NetChanC_offsetof_reliable_buf)
RUST_ACCESSOR(NetChanC_offsetof_outgoing_size)
RUST_ACCESSOR(NetChanC_offsetof_outgoing_time)
STRUCT_ACCESSORS(WadInfoC)
RUST_ACCESSOR(WadInfoC_offsetof_identification)
RUST_ACCESSOR(WadInfoC_offsetof_numlumps)
RUST_ACCESSOR(WadInfoC_offsetof_infotableofs)

STRUCT_ACCESSORS(LumpInfoC)
RUST_ACCESSOR(LumpInfoC_alignof)
RUST_ACCESSOR(LumpInfoC_offsetof_filepos)
RUST_ACCESSOR(LumpInfoC_offsetof_disksize)
RUST_ACCESSOR(LumpInfoC_offsetof_size)
RUST_ACCESSOR(LumpInfoC_offsetof_type)
RUST_ACCESSOR(LumpInfoC_offsetof_compression)
RUST_ACCESSOR(LumpInfoC_offsetof_pad1)
RUST_ACCESSOR(LumpInfoC_offsetof_pad2)
RUST_ACCESSOR(LumpInfoC_offsetof_name)

STRUCT_ACCESSORS(QPicC)
RUST_ACCESSOR(QPicC_alignof)
RUST_ACCESSOR(QPicC_offsetof_width)
RUST_ACCESSOR(QPicC_offsetof_height)
RUST_ACCESSOR(QPicC_offsetof_data)

/* The archive's other members reference engine functions and globals.  The
 * linker pulls a member in whole, so the accessors bring those references
 * along; none of them is ever called here.  Defining them keeps this link
 * self-contained on every target instead of relying on a platform-specific
 * "ignore undefined" flag.  The list is exactly what the archive leaves
 * undefined; a new reference fails this link loudly, which is the point. */
void Sys_Error (const char *error, ...) { (void)error; abort(); }
void CON_Printf (unsigned int flags, const char *fmt, ...) { (void)flags; (void)fmt; abort(); }
sizebuf_t net_message;

/* cvar.rs's own calls.  Same rule as the block above: the engine provides all
 * of these, the archive leaves them undefined, and the layout program never
 * reaches them. */
/* quakefs.rs's own calls, same rule again.  The per-target QuakeFS_Target
 * shims are stubbed here as Cmd_Target and Zone_Target already are, so the
 * layout program does not need quakefs_target.c or the client state it resets;
 * the symbols that are not stubs -- FS_ResolveCasePath, QuakeFS_CaseCacheFlush and
 * QuakeFS_TargetHostError -- come from quakefs_variadic.c, which the gate
 * links.  SV_Error is what the H2W arm of that forwarder calls, because
 * hexenworld/server/host.h:62 makes Host_Error a macro for it and the gate
 * compiles with -DH2W. */
void COM_FileBase (const char *in, char *out, size_t outsize)
{
	(void)in; (void)out; (void)outsize; abort();
}
int COM_StrCompare (const void *a1, const void *a2) { (void)a1; (void)a2; abort(); }
size_t qerr_strlcpy (const char *caller, int linenum, char *dst,
		const char *src, size_t siz)
{
	(void)caller; (void)linenum; (void)dst; (void)src; (void)siz; abort();
}
int Sys_FileType (const char *path) { (void)path; abort(); }
void SV_Error (const char *error, ...) { (void)error; abort(); }
cvar_t developer;
int QuakeFS_TargetIsH2W (void) { abort(); }
int QuakeFS_TargetIsH2WIntegrated (void) { abort(); }
int QuakeFS_TargetHasClientCommands (void) { abort(); }
void QuakeFS_TargetClientReset (void) { abort(); }
void QuakeFS_TargetClientClearState (void) { abort(); }
void QuakeFS_TargetClientReinit (void) { abort(); }
const char *QuakeFS_TargetGameUnusable (void) { abort(); }
int QuakeFS_TargetHasConsole (void) { abort(); }
const char *QuakeFS_TargetQuakeDataHint (void) { abort(); }
void QuakeFS_TargetVidLock (void) { abort(); }
void QuakeFS_TargetShowList (int num, const char **list)
{
	(void)num; (void)list; abort();
}
void QuakeFS_TargetSetHwServerinfo (const char *dir) { (void)dir; abort(); }

int q_vsnprintf (char *str, size_t size, const char *format, va_list args)
{
	(void)str; (void)size; (void)format; (void)args; abort();
}
int Sys_CopyFile (const char *frompath, const char *topath)
{
	(void)frompath; (void)topath; abort();
}
double Sys_DoubleTime (void) { abort(); }
int Sys_ListDirectories (const char *path, char dirs[][64], int maxdirs)
{
	(void)path; (void)dirs; (void)maxdirs; abort();
}
void QuakeFS_TargetBeginDisc (const char *name) { (void)name; abort(); }
void QuakeFS_TargetEndDisc (void) { abort(); }
int QuakeFS_TargetOldProtocolRequest (void) { abort(); }
const char *QuakeFS_TargetStartupScript (void) { abort(); }
int QuakeFS_TargetGameArgs (char *choice, size_t size)
{
	(void)choice;
	(void)size;
	abort();
}
/* cmd.rs's Cmd_Exec_f asks quakefs_target.c whether config.cfg is the mission
 * pack's shared one (engine/h2shared/cfgshare.h); never called here. */
int FS_SharedConfigPath (const char *name, int for_write, char *buf, size_t size)
{ (void)name; (void)for_write; (void)buf; (void)size; abort(); }

/* The filesystem surface quakefs.rs reaches, with the signatures sys.h
 * declares (fsfind_t is the caller's enumeration state). */
long Sys_filesize (const char *path) { (void)path; abort(); }
int Sys_mkdir (const char *path, qboolean crash) { (void)path; (void)crash; abort(); }
const char *Sys_FindFirstFile (fsfind_t *ctx, const char *path, const char *pattern)
{
	(void)ctx; (void)path; (void)pattern; abort();
}
const char *Sys_FindNextFile (fsfind_t *ctx) { (void)ctx; abort(); }
void Sys_FindClose (fsfind_t *ctx) { (void)ctx; abort(); }

/* quakefs.rs's FSFindC is sys.h's fsfind_t, whose name is MAX_OSPATH: the C
 * library's PATH_MAX, so a different size per platform.  The Sys_Find* above
 * write into the caller's struct, so a Rust view smaller than this one is a
 * stack overrun, not a short name (#1205). */
STRUCT_ACCESSORS(FSFindC)
RUST_ACCESSOR(FSFindC_alignof)
RUST_ACCESSOR(FSFindC_offsetof_priv)
RUST_ACCESSOR(FSFindC_offsetof_name)
RUST_ACCESSOR(QuakeFS_MAX_OSPATH)
char *va (const char *format, ...) { (void)format; abort(); }

int q_strcasecmp (const char *s1, const char *s2) { (void)s1; (void)s2; abort(); }
int q_strncasecmp (const char *s1, const char *s2, size_t n)
{
	(void)s1; (void)s2; (void)n; abort();
}
const char *COM_Parse (const char *data) { (void)data; abort(); }
char com_token[1024];
int host_initialized;
/* The cmd port's per-target predicates live in engine/rust/cmd_target.c, which
 * this program does not link; it checks layouts, not behaviour. */
int Cmd_TargetHasClientLists (void) { abort(); }
int Cmd_TargetIsH2W (void) { abort(); }
int Cmd_TargetHasBuiltinStartupScript (void) { abort(); }
int Cmd_TargetHasMusicDefaults (void) { abort(); }
int Cmd_TargetHasViewDefaults (void) { abort(); }
int q_snprintf (char *str, size_t size, const char *format, ...)
{
	(void)str; (void)size; (void)format; abort();
}

/* net_udp_hw's four shim accessors.  They are C functions in the engine, not in
 * the archive, so the layout program has to satisfy the link the same way it
 * does for the other ports' externs.  None is called here. */
void *NetUDP_TargetMessageBuf (void) { abort(); }
void *NetUDP_TargetFrom (void) { abort(); }
void *NetUDP_TargetLocalAdr (void) { abort(); }
void *NetUDP_TargetLoopbackAdr (void) { abort(); }


/* net_chan's per-target facts and the engine's clock.  Same rule again: the
 * channel port reaches net_drop and the NOT_DEMOPLAYBACK predicate through
 * engine/rust/net_chan_target.c, which the layout program does not link, and
 * reads realtime, which the engine defines.  None is called here.
 * NetUDP_TargetMessageBuf/From above are the transport's and are shared. */
int *NetChan_TargetDrop (void) { abort(); }
int NetChan_TargetNotDemoPlayback (void) { abort(); }
double realtime;

/* zone.rs's own calls.  Same rule again; Z_Malloc, Z_Strdup, Z_Free and
 * Hunk_AllocName are no longer here because the zone port now defines them --
 * the archive exporting them is what removed those four stubs. */
int COM_CheckParm (const char *parm) { (void)parm; abort(); }
abi_quakeparms_t *host_parms;

/* The zone port's four per-target values come from engine/rust/zone_target.c,
 * which each engine target compiles with its own defines; the layout program
 * links the archive without it and never calls Memory_Init, so it stubs them.
 * The zone gate is the place that proves what each target's shim answers. */
int Zone_TargetDefSize (void) { abort(); }
int Zone_TargetSecSize (void) { abort(); }
int Zone_TargetHasCache (void) { abort(); }
int Zone_TargetDedicated (void) { abort(); }

static int checked, failures;

static void check (const char *what, size_t c, size_t rust)
{
	checked++;
	if (c != rust)
	{
		failures++;
		printf("FAIL %-36s C=%zu Rust=%zu\n", what, c, rust);
	}
}

#define SIZE(ctype, S)          check(#S " size", sizeof(ctype), S##_sizeof())
#define ALIGN(ctype, S)         check(#S " align", _Alignof(ctype), S##_alignof())
#define OFF(ctype, cf, S, rf)   check(#S "." #rf, offsetof(ctype, cf), S##_offsetof_##rf())

int main (void)
{
	/* COM_ValidateByteorder relies on the Rust probe returning the values
	 * from this target's system headers, not just a big/little flag. */
	ByteOrder_Init();
	check("host_byteorder", BYTE_ORDER, host_byteorder);
	check("host_bigendian", BYTE_ORDER == BIG_ENDIAN, host_bigendian);
	check("DetectByteorder", BYTE_ORDER, DetectByteorder());
	check("BigShort", BYTE_ORDER == BIG_ENDIAN ? 0x1234 : 0x3412, BigShort(0x1234));
	check("LittleLong", BYTE_ORDER == LITTLE_ENDIAN ? 0x12345678 : 0x78563412, LittleLong(0x12345678));

	SIZE(sizebuf_t, SizeBufC);
	ALIGN(sizebuf_t, SizeBufC);
	OFF(sizebuf_t, allowoverflow, SizeBufC, allowoverflow);
	OFF(sizebuf_t, overflowed, SizeBufC, overflowed);
	OFF(sizebuf_t, data, SizeBufC, data);
	OFF(sizebuf_t, maxsize, SizeBufC, maxsize);
	OFF(sizebuf_t, cursize, SizeBufC, cursize);
	OFF(sizebuf_t, name, SizeBufC, name);

	SIZE(link_t, LinkC);
	ALIGN(link_t, LinkC);
	OFF(link_t, prev, LinkC, prev);
	OFF(link_t, next, LinkC, next);

	SIZE(hashindex_t, HashIndexC);
	OFF(hashindex_t, hashSize, HashIndexC, hash_size);
	OFF(hashindex_t, hash, HashIndexC, hash);
	OFF(hashindex_t, indexChain, HashIndexC, index_chain);
	OFF(hashindex_t, hashMask, HashIndexC, hash_mask);

	SIZE(abi_mplane_t, MathlibMPlane);
	OFF(abi_mplane_t, normal, MathlibMPlane, normal);
	OFF(abi_mplane_t, dist, MathlibMPlane, dist);
	OFF(abi_mplane_t, type, MathlibMPlane, type);
	OFF(abi_mplane_t, signbits, MathlibMPlane, signbits);

	SIZE(abi_mclipnode_t, WorldMClipNode);
	OFF(abi_mclipnode_t, planenum, WorldMClipNode, planenum);
	OFF(abi_mclipnode_t, children, WorldMClipNode, children);
	SIZE(abi_hull_t, WorldHull);
	ALIGN(abi_hull_t, WorldHull);
	OFF(abi_hull_t, clipnodes, WorldHull, clipnodes);
	OFF(abi_hull_t, planes, WorldHull, planes);
	OFF(abi_hull_t, firstclipnode, WorldHull, firstclipnode);
	OFF(abi_hull_t, lastclipnode, WorldHull, lastclipnode);
	OFF(abi_hull_t, clip_mins, WorldHull, clip_mins);
	OFF(abi_hull_t, clip_maxs, WorldHull, clip_maxs);
	SIZE(abi_trace_t, WorldTrace);
	ALIGN(abi_trace_t, WorldTrace);
	OFF(abi_trace_t, allsolid, WorldTrace, allsolid);
	OFF(abi_trace_t, startsolid, WorldTrace, startsolid);
	OFF(abi_trace_t, inopen, WorldTrace, inopen);
	OFF(abi_trace_t, inwater, WorldTrace, inwater);
	OFF(abi_trace_t, fraction, WorldTrace, fraction);
	OFF(abi_trace_t, endpos, WorldTrace, endpos);
	OFF(abi_trace_t, plane.normal, WorldTrace, plane_normal);
	OFF(abi_trace_t, plane.dist, WorldTrace, plane_dist);
	OFF(abi_trace_t, ent, WorldTrace, ent);

	SIZE(world_target_facts_t, WorldTargetFacts);
	OFF(world_target_facts_t, hull_size, WorldTargetFacts, hull_size);
	OFF(world_target_facts_t, solid_bsp, WorldTargetFacts, solid_bsp);
	OFF(world_target_facts_t, fl_monster, WorldTargetFacts, fl_monster);
	OFF(world_target_facts_t, model_leafs, WorldTargetFacts, model_leafs);
	OFF(world_target_facts_t, area_nodes, WorldTargetFacts, area_nodes);
	OFF(world_target_facts_t, v_classname, WorldTargetFacts, v_classname);
	OFF(world_target_facts_t, solid_ghost, WorldTargetFacts, solid_ghost);
	OFF(world_target_facts_t, v_goalentity, WorldTargetFacts, v_goalentity);
	OFF(world_target_facts_t, fl_set_trace, WorldTargetFacts, fl_set_trace);

	SIZE(phys_target_facts_t, PhysTargetFacts);
	OFF(phys_target_facts_t, v_hoverz, PhysTargetFacts, v_hoverz);
	OFF(phys_target_facts_t, movetype_swim, PhysTargetFacts, movetype_swim);
	OFF(phys_target_facts_t, v_blocked, PhysTargetFacts, v_blocked);
	OFF(phys_target_facts_t, max_edicts, PhysTargetFacts, max_edicts);
	OFF(phys_target_facts_t, v_v_angle, PhysTargetFacts, v_v_angle);
	OFF(phys_target_facts_t, movetype_fly, PhysTargetFacts, movetype_fly);
	OFF(phys_target_facts_t, edict_spawnwalk, PhysTargetFacts, edict_spawnwalk);
	OFF(phys_target_facts_t, max_clients, PhysTargetFacts, max_clients);

	SIZE(sv_main_ents_facts_t, SvMainEntsFacts);
	OFF(sv_main_ents_facts_t, v_cameramode, SvMainEntsFacts, v_cameramode);
	OFF(sv_main_ents_facts_t, client_frames_count, SvMainEntsFacts, client_frames_count);
	OFF(sv_main_ents_facts_t, max_client_states, SvMainEntsFacts, max_client_states);
	OFF(sv_main_ents_facts_t, max_qpath, SvMainEntsFacts, max_qpath);
	OFF(sv_main_ents_facts_t, u_alpha, SvMainEntsFacts, u_alpha);

	SIZE(sv_main_target_facts_t, SvMainTargetFacts);
	OFF(sv_main_target_facts_t, msg_sound_update_pos_large, SvMainTargetFacts, msg_sound_update_pos_large);
	OFF(sv_main_target_facts_t, default_sound_packet_volume, SvMainTargetFacts, default_sound_packet_volume);
	OFF(sv_main_target_facts_t, max_sounds_uh2, SvMainTargetFacts, max_sounds_uh2);
	OFF(sv_main_target_facts_t, protocol_hexenwail_1, SvMainTargetFacts, protocol_hexenwail_1);
	OFF(sv_main_target_facts_t, default_sound_packet_attenuation, SvMainTargetFacts, default_sound_packet_attenuation);

	/* E1 / slice E (#469): sv_main_inv.rs's SvMainInvFacts */
	SIZE(sv_main_inv_facts_t, SvMainInvFacts);
	OFF(sv_main_inv_facts_t, max_clients, SvMainInvFacts, max_clients);
	OFF(sv_main_inv_facts_t, ex_size, SvMainInvFacts, ex_size);
	OFF(sv_main_inv_facts_t, ex_next, SvMainInvFacts, ex_next);
	OFF(sv_main_inv_facts_t, client_ex_inventory, SvMainInvFacts, client_ex_inventory);
	OFF(sv_main_inv_facts_t, skybox_size, SvMainInvFacts, skybox_size);
	/* E2 / slice E */
	SIZE(sv_main_spawn_facts_t, SvMainSpawnFacts);
	OFF(sv_main_spawn_facts_t, ss_active, SvMainSpawnFacts, ss_active);
	OFF(sv_main_spawn_facts_t, sv_active, SvMainSpawnFacts, sv_active);
	OFF(sv_main_spawn_facts_t, mc_skill_ents, SvMainSpawnFacts, mc_skill_ents);
	OFF(sv_main_spawn_facts_t, g_serverflags, SvMainSpawnFacts, g_serverflags);
	OFF(sv_main_spawn_facts_t, localmodel_size, SvMainSpawnFacts, localmodel_size);
	/* slice F */
	SIZE(sv_main_init_facts_t, SvMainInitFacts);
	OFF(sv_main_init_facts_t, fs_userdir, SvMainInitFacts, fs_userdir);
	OFF(sv_main_init_facts_t, localmodel_size, SvMainInitFacts, localmodel_size);
	OFF(sv_main_init_facts_t, function_s_name, SvMainInitFacts, function_s_name);
	OFF(sv_main_init_facts_t, sv_maxvelocity, SvMainInitFacts, sv_maxvelocity);
	OFF(sv_main_init_facts_t, sv_ce_max_size, SvMainInitFacts, sv_ce_max_size);
	/* slice G1 */
	SIZE(sv_ents_hw_facts_t, SvEntsHwFacts);
	OFF(sv_ents_hw_facts_t, fatpvs_size, SvEntsHwFacts, fatpvs_size);
	OFF(sv_ents_hw_facts_t, contents_solid, SvEntsHwFacts, contents_solid);
	OFF(sv_ents_hw_facts_t, msg_packmissile, SvEntsHwFacts, msg_packmissile);
	/* slice G2 */
	OFF(sv_ents_hw_facts_t, ddef_s_name, SvEntsHwFacts, ddef_s_name);
	OFF(sv_ents_hw_facts_t, u_alpha, SvEntsHwFacts, u_alpha);
	/* slice G3 */
	OFF(sv_ents_hw_facts_t, v_max_mana, SvEntsHwFacts, v_max_mana);
	OFF(sv_ents_hw_facts_t, sc2_flags, SvEntsHwFacts, sc2_flags);
	/* slice G4 */
	OFF(sv_ents_hw_facts_t, v_wpn_sound, SvEntsHwFacts, v_wpn_sound);
	OFF(sv_ents_hw_facts_t, pf_sound, SvEntsHwFacts, pf_sound);
	/* slice H1 */
	SIZE(sv_main_hw_facts_t, SvMainHwFacts);
	OFF(sv_main_hw_facts_t, v_next_playerclass, SvMainHwFacts, v_next_playerclass);
	OFF(sv_main_hw_facts_t, cs_spawned, SvMainHwFacts, cs_spawned);
	OFF(sv_main_hw_facts_t, msg_updateuserinfo, SvMainHwFacts, msg_updateuserinfo);
	/* slice H2 */
	OFF(sv_main_hw_facts_t, netadr_ip, SvMainHwFacts, netadr_ip);
	OFF(sv_main_hw_facts_t, a2c_print, SvMainHwFacts, a2c_print);
	/* slice H3 */
	OFF(sv_main_hw_facts_t, log_buf_size, SvMainHwFacts, log_buf_size);
	OFF(sv_main_hw_facts_t, max_datagram, SvMainHwFacts, max_datagram);
	/* slice H4a */
	OFF(sv_main_hw_facts_t, v_puzzle_inv1, SvMainHwFacts, v_puzzle_inv1);
	OFF(sv_main_hw_facts_t, max_serverinfo_string, SvMainHwFacts, max_serverinfo_string);
	/* slice H4b */
	OFF(sv_main_hw_facts_t, netadr_size, SvMainHwFacts, netadr_size);
	OFF(sv_main_hw_facts_t, whensaid_count, SvMainHwFacts, whensaid_count);
	/* slice H4c */
	OFF(sv_main_hw_facts_t, stats_latched_packets, SvMainHwFacts, stats_latched_packets);
	OFF(sv_main_hw_facts_t, statframes, SvMainHwFacts, statframes);
	/* slice I1: the last size_t and the last int */
	OFF(sv_main_hw_facts_t, netadr_port, SvMainHwFacts, netadr_port);
	OFF(sv_main_hw_facts_t, port_server, SvMainHwFacts, port_server);
	/* slice I2: the init table, either side of its double and its
	 * int/pointer seam, and the last pointer */
	SIZE(sv_main_hw_init_facts_t, SvMainHwInitFacts);
	OFF(sv_main_hw_init_facts_t, engine_version, SvMainHwInitFacts, engine_version);
	OFF(sv_main_hw_init_facts_t, print_termonly, SvMainHwInitFacts, print_termonly);
	OFF(sv_main_hw_init_facts_t, developer, SvMainHwInitFacts, developer);
	OFF(sv_main_hw_init_facts_t, sv_ce_max_size, SvMainHwInitFacts, sv_ce_max_size);

	SIZE(abi_areanode_t, WorldAreaNode);
	OFF(abi_areanode_t, dist, WorldAreaNode, dist);
	OFF(abi_areanode_t, children, WorldAreaNode, children);
	OFF(abi_areanode_t, trigger_edicts, WorldAreaNode, trigger_edicts);
	OFF(abi_areanode_t, solid_edicts, WorldAreaNode, solid_edicts);

	SIZE(cvar_t, CvarC);
	ALIGN(cvar_t, CvarC);
	OFF(cvar_t, name, CvarC, name);
	OFF(cvar_t, string, CvarC, string);
	OFF(cvar_t, flags, CvarC, flags);
	OFF(cvar_t, value, CvarC, value);
	OFF(cvar_t, integer, CvarC, integer);
	OFF(cvar_t, callback, CvarC, callback);
	OFF(cvar_t, next, CvarC, next);
	OFF(cvar_t, default_string, CvarC, default_string);

	SIZE(usercmd_t, UsercmdC);
	ALIGN(usercmd_t, UsercmdC);
	OFF(usercmd_t, msec, UsercmdC, msec);
	OFF(usercmd_t, angles, UsercmdC, angles);
	OFF(usercmd_t, forwardmove, UsercmdC, forwardmove);
	OFF(usercmd_t, sidemove, UsercmdC, sidemove);
	OFF(usercmd_t, upmove, UsercmdC, upmove);
	OFF(usercmd_t, buttons, UsercmdC, buttons);
	OFF(usercmd_t, impulse, UsercmdC, impulse);
	OFF(usercmd_t, light_level, UsercmdC, light_level);

	SIZE(abi_cmd_function_t, CmdFunctionC);
	ALIGN(abi_cmd_function_t, CmdFunctionC);
	OFF(abi_cmd_function_t, next, CmdFunctionC, next);
	OFF(abi_cmd_function_t, name, CmdFunctionC, name);
	OFF(abi_cmd_function_t, function, CmdFunctionC, function);

	SIZE(abi_cmd_alias_t, CmdAliasC);
	ALIGN(abi_cmd_alias_t, CmdAliasC);
	OFF(abi_cmd_alias_t, next, CmdAliasC, next);
	OFF(abi_cmd_alias_t, name, CmdAliasC, name);
	OFF(abi_cmd_alias_t, value, CmdAliasC, value);

	check("Cmd_MAX_ARGS", (size_t)80, (size_t)Cmd_MAX_ARGS());
	check("Cmd_MAX_ALIAS_NAME", (size_t)32, (size_t)Cmd_MAX_ALIAS_NAME());

	SIZE(fsfind_t, FSFindC);
	ALIGN(fsfind_t, FSFindC);
	OFF(fsfind_t, priv, FSFindC, priv);
	OFF(fsfind_t, name, FSFindC, name);
	/* Apart from the size: on mingw-w64 a 260-byte name pads to the same
	 * 272-byte struct as a 264-byte one would. */
	check("QuakeFS_MAX_OSPATH", sizeof(((fsfind_t *)0)->name), QuakeFS_MAX_OSPATH());

	SIZE(wadinfo_t, WadInfoC);
	OFF(wadinfo_t, identification, WadInfoC, identification);
	OFF(wadinfo_t, numlumps, WadInfoC, numlumps);
	OFF(wadinfo_t, infotableofs, WadInfoC, infotableofs);

	SIZE(lumpinfo_t, LumpInfoC);
	ALIGN(lumpinfo_t, LumpInfoC);
	OFF(lumpinfo_t, filepos, LumpInfoC, filepos);
	OFF(lumpinfo_t, disksize, LumpInfoC, disksize);
	OFF(lumpinfo_t, size, LumpInfoC, size);
	OFF(lumpinfo_t, type, LumpInfoC, type);
	OFF(lumpinfo_t, compression, LumpInfoC, compression);
	OFF(lumpinfo_t, pad1, LumpInfoC, pad1);
	OFF(lumpinfo_t, pad2, LumpInfoC, pad2);
	OFF(lumpinfo_t, name, LumpInfoC, name);

	SIZE(qpic_t, QPicC);
	ALIGN(qpic_t, QPicC);
	OFF(qpic_t, width, QPicC, width);
	OFF(qpic_t, height, QPicC, height);
	OFF(qpic_t, data, QPicC, data);

	SIZE(abi_zonelist_t, ZonelistC);
	OFF(abi_zonelist_t, id, ZonelistC, id);
	OFF(abi_zonelist_t, magic, ZonelistC, magic);
	OFF(abi_zonelist_t, name, ZonelistC, name);
	OFF(abi_zonelist_t, zone, ZonelistC, zone);
	OFF(abi_zonelist_t, next, ZonelistC, next);

	SIZE(abi_memblock_t, MemBlockC);
	ALIGN(abi_memblock_t, MemBlockC);
	OFF(abi_memblock_t, size, MemBlockC, size);
	OFF(abi_memblock_t, tag, MemBlockC, tag);
	OFF(abi_memblock_t, magic, MemBlockC, magic);
	OFF(abi_memblock_t, pad, MemBlockC, pad);
	OFF(abi_memblock_t, next, MemBlockC, next);
	OFF(abi_memblock_t, prev, MemBlockC, prev);

	SIZE(abi_memzone_t, MemZoneC);
	OFF(abi_memzone_t, size, MemZoneC, size);
	OFF(abi_memzone_t, blocklist, MemZoneC, blocklist);
	OFF(abi_memzone_t, rover, MemZoneC, rover);

	SIZE(abi_hunk_t, HunkC);
	OFF(abi_hunk_t, sentinal, HunkC, sentinal);
	OFF(abi_hunk_t, size, HunkC, size);
	OFF(abi_hunk_t, name, HunkC, name);

	SIZE(abi_cache_user_t, CacheUserC);
	OFF(abi_cache_user_t, data, CacheUserC, data);

	SIZE(abi_cache_system_t, CacheSystemC);
	ALIGN(abi_cache_system_t, CacheSystemC);
	OFF(abi_cache_system_t, size, CacheSystemC, size);
	OFF(abi_cache_system_t, user, CacheSystemC, user);
	OFF(abi_cache_system_t, name, CacheSystemC, name);
	OFF(abi_cache_system_t, prev, CacheSystemC, prev);
	OFF(abi_cache_system_t, next, CacheSystemC, next);
	OFF(abi_cache_system_t, lru_prev, CacheSystemC, lru_prev);
	OFF(abi_cache_system_t, lru_next, CacheSystemC, lru_next);

	SIZE(abi_quakeparms_t, QuakeParmsC);
	OFF(abi_quakeparms_t, basedir, QuakeParmsC, basedir);
	OFF(abi_quakeparms_t, userdir, QuakeParmsC, userdir);
	OFF(abi_quakeparms_t, argc, QuakeParmsC, argc);
	OFF(abi_quakeparms_t, argv, QuakeParmsC, argv);
	OFF(abi_quakeparms_t, membase, QuakeParmsC, membase);
	OFF(abi_quakeparms_t, memsize, QuakeParmsC, memsize);
	OFF(abi_quakeparms_t, errstate, QuakeParmsC, errstate);

	SIZE(netchan_t, NetChanC);
	ALIGN(netchan_t, NetChanC);
	OFF(netchan_t, fatal_error, NetChanC, fatal_error);
	OFF(netchan_t, last_received, NetChanC, last_received);
	OFF(netchan_t, frame_latency, NetChanC, frame_latency);
	OFF(netchan_t, frame_rate, NetChanC, frame_rate);
	OFF(netchan_t, drop_count, NetChanC, drop_count);
	OFF(netchan_t, good_count, NetChanC, good_count);
	OFF(netchan_t, remote_address, NetChanC, remote_address);
	OFF(netchan_t, cleartime, NetChanC, cleartime);
	OFF(netchan_t, rate, NetChanC, rate);
	OFF(netchan_t, incoming_sequence, NetChanC, incoming_sequence);
	OFF(netchan_t, incoming_acknowledged, NetChanC, incoming_acknowledged);
	OFF(netchan_t, incoming_reliable_acknowledged, NetChanC, incoming_reliable_acknowledged);
	OFF(netchan_t, incoming_reliable_sequence, NetChanC, incoming_reliable_sequence);
	OFF(netchan_t, outgoing_sequence, NetChanC, outgoing_sequence);
	OFF(netchan_t, reliable_sequence, NetChanC, reliable_sequence);
	OFF(netchan_t, last_reliable_sequence, NetChanC, last_reliable_sequence);
	OFF(netchan_t, message, NetChanC, message);
	OFF(netchan_t, message_buf, NetChanC, message_buf);
	OFF(netchan_t, reliable_length, NetChanC, reliable_length);
	OFF(netchan_t, reliable_buf, NetChanC, reliable_buf);
	OFF(netchan_t, outgoing_size, NetChanC, outgoing_size);
	OFF(netchan_t, outgoing_time, NetChanC, outgoing_time);
	printf("abi_layout: %d fields checked, %d mismatches (sizeof(void *) = %zu)\n",
		checked, failures, sizeof(void *));
	if (failures)
	{
		printf("RESULT: FAIL\n");
		return 1;
	}
	printf("RESULT: PASS\n");
	return 0;
}
