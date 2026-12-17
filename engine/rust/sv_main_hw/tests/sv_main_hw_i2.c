/*
 * sv_main_hw_i2.c -- the C original of HexenWorld's server init, moved
 * verbatim out of engine/hexenworld/server/sv_main.c: SV_Callback_Serverinfo,
 * SV_InitLocal and SV_Init.  The differential harness beside this file
 * includes it; no engine target compiles it.  The engine's implementation is
 * engine/rust/src/sv_main_hw.rs (#469 slice I2).
 *
 * (from sv_main.c -- hexenworld server main program)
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

/* sv_main.c's own includes, quakedef.h and huffman.h, come from the harness
 * through c_ref_i2.c, and so do the globals and cvars these read and
 * register (sv_main.c's, which stay there), the declarations sv_main.c makes
 * of the rest (timeout, zombietime, password, spectator_password,
 * rcon_password, filterban, the four packet-filter commands, SV_InitNet,
 * the sv_phys.c, pr_cmds.c and sv_move.c cvars and SV_DebugMoveStep_Changed)
 * and the
 * engine functions these call.  What sat between SV_InitLocal and SV_Init
 * (the notes on Master_Heartbeat, Master_Shutdown, SV_ExtractFromUserinfo
 * and SV_InitNet, and SV_InitNet's declaration) stays in sv_main.c. */

/* cvar callback functions : */
static void SV_Callback_Serverinfo (cvar_t *var)
{
	Info_SetValueForKey (svs.info, var->name, var->string, MAX_SERVERINFO_STRING);
	SV_BroadcastCommand ("fullserverinfo \"%s\"\n", svs.info);
}

/*
===============
SV_InitLocal
===============
*/
static void SV_InitLocal (void)
{
	int		i;

	SV_InitOperatorCommands	();
	SV_UserInit ();

	Cvar_RegisterVariable (&developer);
	if (COM_CheckParm("-developer"))
	{
		Cvar_Set ("developer", "1");
		Cvar_LockVar ("developer");
	}

	Cvar_RegisterVariable (&sys_nostdout);

	Cvar_RegisterVariable (&rcon_password);
	Cvar_RegisterVariable (&password);
	Cvar_RegisterVariable (&spectator_password);

	Cvar_RegisterVariable (&sv_mintic);
	Cvar_RegisterVariable (&sv_maxtic);

	Cvar_SetCallback (&deathmatch, SV_Callback_Serverinfo);
	Cvar_SetCallback (&coop, SV_Callback_Serverinfo);
	Cvar_SetCallback (&fraglimit, SV_Callback_Serverinfo);
	Cvar_SetCallback (&timelimit, SV_Callback_Serverinfo);
	Cvar_SetCallback (&teamplay, SV_Callback_Serverinfo);
	Cvar_SetCallback (&samelevel, SV_Callback_Serverinfo);
	Cvar_SetCallback (&maxclients, SV_Callback_Serverinfo);
	Cvar_SetCallback (&maxspectators, SV_Callback_Serverinfo);
	Cvar_SetCallback (&randomclass, SV_Callback_Serverinfo);
	Cvar_SetCallback (&damageScale, SV_Callback_Serverinfo);
	Cvar_SetCallback (&shyRespawn, SV_Callback_Serverinfo);
	Cvar_SetCallback (&spartanPrint, SV_Callback_Serverinfo);
	Cvar_SetCallback (&meleeDamScale, SV_Callback_Serverinfo);
	Cvar_SetCallback (&manaScale, SV_Callback_Serverinfo);
	Cvar_SetCallback (&tomeMode, SV_Callback_Serverinfo);
	Cvar_SetCallback (&tomeRespawn, SV_Callback_Serverinfo);
	Cvar_SetCallback (&w2Respawn, SV_Callback_Serverinfo);
	Cvar_SetCallback (&altRespawn, SV_Callback_Serverinfo);
	Cvar_SetCallback (&fixedLevel, SV_Callback_Serverinfo);
	Cvar_SetCallback (&autoItems, SV_Callback_Serverinfo);
	Cvar_SetCallback (&dmMode, SV_Callback_Serverinfo);
	Cvar_SetCallback (&easyFourth, SV_Callback_Serverinfo);
	Cvar_SetCallback (&patternRunner, SV_Callback_Serverinfo);
	Cvar_SetCallback (&spawn, SV_Callback_Serverinfo);
	Cvar_SetCallback (&hostname, SV_Callback_Serverinfo);
	Cvar_SetCallback (&noexit, SV_Callback_Serverinfo);
	Cvar_SetCallback (&sv_maxspeed, SV_Callback_Serverinfo);

	Cvar_RegisterVariable (&fraglimit);
	Cvar_RegisterVariable (&timelimit);
	Cvar_RegisterVariable (&teamplay);
	Cvar_RegisterVariable (&samelevel);
	Cvar_RegisterVariable (&maxclients);
	Cvar_RegisterVariable (&maxspectators);
	Cvar_RegisterVariable (&hostname);
	Cvar_RegisterVariable (&skill);
	Cvar_RegisterVariable (&coop);
	Cvar_RegisterVariable (&deathmatch);
	Cvar_RegisterVariable (&randomclass);
	Cvar_RegisterVariable (&damageScale);
	Cvar_RegisterVariable (&meleeDamScale);
	Cvar_RegisterVariable (&shyRespawn);
	Cvar_RegisterVariable (&spartanPrint);
	Cvar_RegisterVariable (&manaScale);
	Cvar_RegisterVariable (&tomeMode);
	Cvar_RegisterVariable (&tomeRespawn);
	Cvar_RegisterVariable (&w2Respawn);
	Cvar_RegisterVariable (&altRespawn);
	Cvar_RegisterVariable (&fixedLevel);
	Cvar_RegisterVariable (&autoItems);
	Cvar_RegisterVariable (&dmMode);
	Cvar_RegisterVariable (&easyFourth);
	Cvar_RegisterVariable (&patternRunner);
	Cvar_RegisterVariable (&spawn);
	Cvar_RegisterVariable (&noexit);

	Cvar_RegisterVariable (&timeout);
	Cvar_RegisterVariable (&zombietime);

	Cvar_RegisterVariable (&sv_maxvelocity);
	Cvar_RegisterVariable (&sv_gravity);
	Cvar_RegisterVariable (&sv_stopspeed);
	Cvar_RegisterVariable (&sv_maxspeed);
	Cvar_RegisterVariable (&sv_spectatormaxspeed);
	Cvar_RegisterVariable (&sv_accelerate);
	Cvar_RegisterVariable (&sv_airaccelerate);
	Cvar_RegisterVariable (&sv_wateraccelerate);
	Cvar_RegisterVariable (&sv_friction);
	Cvar_RegisterVariable (&sv_waterfriction);

	Cvar_RegisterVariable (&sv_aim);
	Cvar_RegisterVariable (&sv_debugmovestep);
	Cvar_SetCallback (&sv_debugmovestep, SV_DebugMoveStep_Changed);

	Cvar_RegisterVariable (&filterban);

	Cvar_RegisterVariable (&allow_download);
	Cvar_RegisterVariable (&allow_download_skins);
	Cvar_RegisterVariable (&allow_download_models);
	Cvar_RegisterVariable (&allow_download_sounds);
	Cvar_RegisterVariable (&allow_download_maps);

	Cvar_RegisterVariable (&sv_highchars);

	Cvar_RegisterVariable (&sv_phs);
	Cvar_RegisterVariable (&sv_namedistance);

	Cvar_RegisterVariable (&sv_ce_scale);
	Cvar_RegisterVariable (&sv_ce_max_size);

	Cmd_AddCommand ("addip", SV_AddIP_f);
	Cmd_AddCommand ("removeip", SV_RemoveIP_f);
	Cmd_AddCommand ("listip", SV_ListIP_f);
	Cmd_AddCommand ("writeip", SV_WriteIP_f);

	for (i = 0; i < MAX_MODELS; i++)
		sprintf (localmodels[i], "*%i", i);

	Info_SetValueForStarKey (svs.info, "*version", va("%4.2f", ENGINE_VERSION), MAX_SERVERINFO_STRING);

	// init fraglog stuff
	svs.logsequence = 1;
	svs.logtime = realtime;
	SZ_Init (&svs.log[0], svs.log_buf[0], sizeof(svs.log_buf[0]));
	SZ_Init (&svs.log[1], svs.log_buf[1], sizeof(svs.log_buf[1]));
	svs.log[0].allowoverflow = true;
	svs.log[1].allowoverflow = true;
}


//============================================================================

/*
====================
SV_Init
====================
*/
void SV_Init (void)
{
	int i;

	Sys_Printf ("Host_Init\n");

	i = COM_CheckParm ("-protocol");
	if (i && i < com_argc - 1) {
		/* -protocol forces the value on every client regardless of what it
		 * advertised, so -protocol 100 will break a stock 25/26 client the same
		 * way -protocol 26 already breaks a 25-only one.  It stays an explicit
		 * operator action; the default (sv_protocol 0) negotiates from "*cap". */
		switch ((sv_protocol = atoi (com_argv[i + 1]))) {
		case PROTOCOL_VERSION_HEXENWAIL_1:
		case PROTOCOL_VERSION_EXT:
		case PROTOCOL_VERSION:
			Sys_Printf ("Server using protocol %i\n", sv_protocol);
			break;
		default:
			Sys_Error ("Bad protocol version request %i. Accepted values: %i, %i, %i.",
					sv_protocol, PROTOCOL_VERSION, PROTOCOL_VERSION_EXT,
					PROTOCOL_VERSION_HEXENWAIL_1);
		}
	}

	Memory_Init (host_parms->membase, host_parms->memsize);
	HuffInit ();
	Cbuf_Init ();
	Cmd_Init ();

	COM_Init ();
	FS_Init ();

	PR_Init ();
	Mod_Init ();

	SV_InitNet ();

	SV_InitLocal ();
	Pmove_Init ();

	Hunk_AllocName (0, "-HOST_HUNKLEVEL-");
	host_hunklevel = Hunk_LowMark ();

	host_initialized = true;
	Con_Printf ("Exe: " __TIME__ " " __DATE__ "\n");
	Con_Printf ("%4.1f megabyte heap\n", host_parms->memsize/(1024*1024.0));
	Con_Printf ("======== HexenWorld Initialized ========\n");

	Cvar_UnlockAll ();			/* unlock the early-set cvars after init */

	Cbuf_InsertText ("exec server.cfg\n");
	Cbuf_Execute ();

	Cmd_StuffCmds_f ();				/* process command line arguments */
	Cbuf_Execute ();

	if (sv.state == ss_dead)	/* no map specified on the command line: spawn demo1.map */
		Cmd_ExecuteString ("map demo1", src_command);
	if (sv.state == ss_dead)
		SV_Error ("Couldn't spawn a server");
}
