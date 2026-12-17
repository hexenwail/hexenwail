/*
 * sv_main.c -- hexenworld server main program
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"
#include "huffman.h"

/* Not static: SVC_DirectConnect, engine/rust/src/sv_main_hw.rs (#469 slice
 * H4b), reads it through engine/rust/sv_main_hw_target.c; SV_Init sets it. */
int	sv_protocol = 0;

quakeparms_t	*host_parms;

qboolean	host_initialized;		// true if into command execution (compatability)

/* The shared progs code (h2shared/pr_edict.c) allocates edicts against a
 * RUNTIME limit now, not the compile-time MAX_EDICTS it used to -- Hexen II
 * grew a max_edicts cvar and ED_Alloc follows it.  HexenWorld has no such
 * cvar, so give it the same variable pinned to its own ceiling; that keeps
 * the shared file free of #ifdefs and leaves the obvious place to hang a
 * cvar on if HexenWorld ever wants one. */
int		sv_max_edicts = MAX_EDICTS;

double		host_frametime;
double		realtime;			// without any filtering or bounding

int			host_hunklevel;

netadr_t	master_adr[MAX_MASTERS];	// address of group servers

client_t	*host_client;			// current client

cvar_t	sv_mintic = {"sv_mintic", "0.03", CVAR_NONE};	// bound the size of the
cvar_t	sv_maxtic = {"sv_maxtic", "0.1", CVAR_NONE};	// physics time tic

cvar_t	developer = {"developer", "0", CVAR_NONE};	// show extra messages

/* The timeout, zombietime, password and spectator_password cvars are
 * engine/rust/src/sv_main_hw.rs (#469 slice H4a), as are SV_DropClient,
 * SV_CheckTimeouts, SV_GetConsoleCommands and SV_CheckVars, which read them.
 * The cvars and the last three were static here; SV_InitLocal (sv_main_hw.rs's
 * too since slice I2) registers the cvars, SVC_DirectConnect (since slice
 * H4b) reads the two passwords and SV_Frame (since slice H4c) calls the
 * three.  SV_DropClient keeps its server.h prototype. */

cvar_t	sv_highchars = {"sv_highchars", "1", CVAR_NONE};

cvar_t	sv_phs = {"sv_phs", "1", CVAR_NONE};
cvar_t	sv_namedistance = {"sv_namedistance", "600", CVAR_NONE};

cvar_t	allow_download = {"allow_download", "1", CVAR_NONE};
cvar_t	allow_download_skins = {"allow_download_skins", "1", CVAR_NONE};
cvar_t	allow_download_models = {"allow_download_models", "1", CVAR_NONE};
cvar_t	allow_download_sounds = {"allow_download_sounds", "1", CVAR_NONE};
cvar_t	allow_download_maps = {"allow_download_maps", "1", CVAR_NONE};

//
// game rules mirrored in svs.info
//
cvar_t	fraglimit = {"fraglimit", "0", CVAR_NOTIFY|CVAR_SERVERINFO};
cvar_t	timelimit = {"timelimit", "0", CVAR_NOTIFY|CVAR_SERVERINFO};
cvar_t	teamplay = {"teamplay", "0", CVAR_NOTIFY|CVAR_SERVERINFO};
cvar_t	samelevel = {"samelevel", "0", CVAR_NOTIFY|CVAR_SERVERINFO};
cvar_t	maxclients = {"maxclients","8", CVAR_SERVERINFO};
cvar_t	maxspectators = {"maxspectators","8", CVAR_SERVERINFO};
cvar_t	skill = {"skill","1", CVAR_NONE};		// 0 - 3
cvar_t	coop = {"coop", "0", CVAR_SERVERINFO};			// 0 or 1
cvar_t	deathmatch = {"deathmatch", "1", CVAR_SERVERINFO};	// 0, 1, or 2
cvar_t	randomclass = {"randomclass", "0", CVAR_SERVERINFO};	
cvar_t	damageScale = {"damagescale", "1.0", CVAR_SERVERINFO};
cvar_t	shyRespawn = {"shyRespawn", "0", CVAR_SERVERINFO};
cvar_t	spartanPrint = {"spartanPrint", "1.0", CVAR_SERVERINFO};
cvar_t	meleeDamScale = {"meleeDamScale", "0.66666", CVAR_SERVERINFO};
cvar_t	manaScale = {"manascale", "1.0", CVAR_SERVERINFO};
cvar_t	tomeMode = {"tomemode", "0", CVAR_SERVERINFO};
cvar_t	tomeRespawn = {"tomerespawn", "0", CVAR_SERVERINFO};
cvar_t	w2Respawn = {"w2respawn", "0", CVAR_SERVERINFO};
cvar_t	altRespawn = {"altrespawn", "0", CVAR_SERVERINFO};
cvar_t	fixedLevel = {"fixedlevel", "0", CVAR_SERVERINFO};
cvar_t	autoItems = {"autoitems", "0", CVAR_SERVERINFO};
cvar_t	dmMode = {"dmmode", "0", CVAR_SERVERINFO};
cvar_t	easyFourth = {"easyfourth", "0", CVAR_SERVERINFO};
cvar_t	patternRunner= {"patternrunner", "0", CVAR_SERVERINFO};
cvar_t	spawn = {"spawn", "0", CVAR_SERVERINFO};

cvar_t	hostname = {"hostname", "unnamed", CVAR_SERVERINFO};

cvar_t	sv_ce_scale = {"sv_ce_scale", "1", CVAR_ARCHIVE};
cvar_t	sv_ce_max_size = {"sv_ce_max_size", "0", CVAR_ARCHIVE};

cvar_t	noexit = {"noexit", "0", CVAR_NOTIFY|CVAR_SERVERINFO};

FILE	*sv_logfile;
FILE	*sv_fraglogfile;

/* The cvars above stay here, C objects as before: SV_InitLocal, which is
 * engine/rust/src/sv_main_hw.rs's since #469 slice I2, registers them by the
 * addresses engine/rust/sv_main_hw_target.c hands it.  The external cvars
 * declared here for it (sv_phys.c's, h2shared/pr_cmds.c's sv_aim and
 * sv_move.c's sv_debugmovestep) are declared there now, and sv_move.c's
 * SV_DebugMoveStep_Changed in sv_main_hw.rs. */


//============================================================================

/* SV_Shutdown is engine/rust/src/sv_main_hw.rs (#469 slice I1), and so is
 * Master_Shutdown, static here before, which it calls.  It keeps its
 * server.h prototype; SV_Error below calls it. */

/*
================
SV_Error

Sends a datagram to all the clients informing them of the server crash,
then exits
================
*/
void SV_Error (const char *error, ...)
{
	va_list		argptr;
	static	char		string[1024];
	static	qboolean inerror = false;

	if (inerror)
		Sys_Error ("%s: recursive error! (%s)", __thisfunc__, string);

	inerror = true;

	va_start (argptr, error);
	q_vsnprintf (string, sizeof(string), error, argptr);
	va_end (argptr);

	Con_Printf ("%s: %s\n", __thisfunc__, string);

	SV_FinalMessage (va("server crashed: %s\n", string));

	SV_Shutdown ();

	Sys_Error ("%s: %s\n", __thisfunc__, string);
}


/* SV_FinalMessage is engine/rust/src/sv_main_hw.rs (#469 slice I1); it
 * keeps its server.h prototype, and SV_Error above and sv_ccmds.c's quit
 * command call it. */


/* SV_DropClient is engine/rust/src/sv_main_hw.rs (#469 slice H4a); its
 * prototype stays in server.h. */


//====================================================================

/* SV_CalcPing and SV_FullClientUpdate are engine/rust/src/sv_main_hw.rs
 * (#469 slice H1); their prototypes stay in server.h.  These two globals,
 * which sat between them, are declared in server.h and read nowhere: the
 * siege loss counts are the progs' (sv_globals.defLosses, attLosses). */
unsigned int	defLosses;	// Defenders losses in Siege
unsigned int	attLosses;	// Attackers Losses in Siege


/*
==============================================================================

CONNECTIONLESS COMMANDS

==============================================================================
*/

/*
 * SVC_Status, SV_CheckLog, SVC_Log, SVC_Ping, Rcon_Validate,
 * SVC_RemoteCommand and SV_ConnectionlessPacket are
 * engine/rust/src/sv_main_hw.rs (#469 slice H3), and so is the
 * rcon_password cvar.  They were static here; SV_ReadPackets calls
 * SV_ConnectionlessPacket, SV_Frame calls SV_CheckLog (both sv_main_hw.rs's
 * too since slice H4c) and SV_InitLocal (since slice I2) registers the
 * cvar.  SVC_DirectConnect, which SV_ConnectionlessPacket calls with the
 * arguments it tokenized, is sv_main_hw.rs's too (slice H4b); nothing here
 * calls it.
 */


/* SVC_DirectConnect is engine/rust/src/sv_main_hw.rs (#469 slice H4b),
 * called from SV_ConnectionlessPacket there; it reads sv_protocol, which
 * SV_Init sets from -protocol. */


/*
==============================================================================

PACKET FILTERING

The filter list, the filterban cvar, the addip, removeip, listip and writeip
commands, SV_SendBan and SV_FilterPacket are engine/rust/src/sv_main_hw.rs
(#469 slice H2), whose header documents the commands.  They were static
here; SV_InitLocal (sv_main_hw.rs's too since slice I2) registers the
commands and the cvar, and SV_ReadPackets (since slice H4c) calls the other
two.

==============================================================================
*/


//============================================================================

/* SV_ReadPackets and SV_Frame are engine/rust/src/sv_main_hw.rs (#469 slice
 * H4c).  SV_ReadPackets was static here; SV_Frame keeps its server.h
 * prototype, and sys_unix.c and sys_win.c call it.  It calls
 * Master_Heartbeat, sv_main_hw.rs's too since slice I1. */


/* SV_Callback_Serverinfo and SV_InitLocal are engine/rust/src/sv_main_hw.rs
 * (#469 slice I2).  Both were static here: SV_Init, sv_main_hw.rs's too,
 * calls SV_InitLocal, which hands the callback to Cvar_SetCallback for the
 * cvars mirrored in svs.info.  The callback's SV_BroadcastCommand, variadic,
 * stays C (sv_send.c) and the Rust calls it.  The C originals moved verbatim
 * into engine/rust/sv_main_hw/tests/sv_main_hw_i2.c. */

//============================================================================

/* Master_Heartbeat and Master_Shutdown are engine/rust/src/sv_main_hw.rs
 * (#469 slice I1).  Master_Heartbeat keeps its server.h prototype, and
 * SV_Frame (sv_main_hw.rs's too) calls it; Master_Shutdown was static here,
 * and SV_Shutdown calls it. */


/* SV_ExtractFromUserinfo is engine/rust/src/sv_main_hw.rs (#469 slice H1);
 * its prototype stays in server.h. */


//============================================================================

/* SV_InitNet is engine/rust/src/sv_main_hw.rs (#469 slice I1).  It was
 * static here; SV_Init, sv_main_hw.rs's too since slice I2, calls it. */


/* SV_Init is engine/rust/src/sv_main_hw.rs (#469 slice I2), and keeps its
 * host.h prototype: sys_unix.c and sys_win.c call it.  It sets sv_protocol
 * from -protocol, and host_hunklevel and host_initialized, which stay
 * here.  Its "Exe:" line prints sv_main_hw_target.c's __TIME__ and
 * __DATE__, the build stamp of that file rather than of this one.  The C
 * original moved verbatim into engine/rust/sv_main_hw/tests/sv_main_hw_i2.c.
 * SV_Error, above, stays C: it is variadic, and the Rust SV_Init calls it. */

