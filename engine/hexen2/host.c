/*
 * host.c -- coordinates spawning and killing of local servers
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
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

#ifdef SERVERONLY
#include "host_lifecycle.inc"
#else
#include "localization.h"
#include "cfgfile.h"
#include "debuglog.h"
#include "bgmusic.h"
#include "cl_hw.h"
#include "cl_csqc.h"

#include "cdaudio.h"
#ifdef GLQUAKE
#include "gl_texteff.h"	/* R_TextEff_Apply (#808) */
#endif
#include <setjmp.h>

/*
 * A server can always be started, even if the system started out as a
 * client to a remote system.
 *
 * A client can NOT be started if the system is started as a dedicated
 * server.
 *
 * Memory is cleared / released when a server or client begins, not when
 * they end.
 */


qboolean	host_startup_script;	/* see host.h */

static jmp_buf	host_abort;
#ifdef PR_EXEC_LIVE
#include "host_vm.inc"
#endif

byte		*host_basepal;
byte		*host_colormap;
long		host_colormapsize;


const char *Host_ClientMapName (void)
{
	return cls.state == ca_connected ? cl.mapname : NULL;
}

const char *Host_ClientLevelName (void)
{
	return cl.levelname;
}

int Host_ClientIntermission (void)
{
	return cl.intermission;
}

/*
================
Host_EndGame

Does not return either due to Sys_Error() or longjmp()
================
*/
void Host_EndGame (const char *message, ...)
{
	va_list		argptr;
	char		string[1024];

	va_start (argptr,message);
	q_vsnprintf (string, sizeof(string), message, argptr);
	va_end (argptr);
#ifdef PR_EXEC_LIVE
	Host_DeferAbort (HOST_END_GAME, string);
#endif
	Con_DPrintf ("%s: %s\n", __thisfunc__, string);

	if (sv.active)
		Host_ShutdownServer (false);

	if (cls.state == ca_dedicated)
		Sys_Error ("%s: %s", __thisfunc__, string);	// dedicated servers exit

	if (cls.demonum != -1 && !cls.timedemo)
		CL_NextDemo ();
	else
		CL_Disconnect ();

	FS_LookupBatchReset ();		/* the longjmp skips any batch's end */
	longjmp (host_abort, 1);
}

/*
================
Host_Error

This shuts down both the client and server
Does not return either due to Sys_Error() or longjmp()
================
*/
void Host_Error (const char *error, ...)
{
	va_list		argptr;
	char		string[1024];
	static	qboolean inerror = false;

	if (inerror)
		Sys_Error ("%s: recursive error!", __thisfunc__);

	va_start (argptr,error);
	q_vsnprintf (string, sizeof(string), error, argptr);
	va_end (argptr);
#ifdef PR_EXEC_LIVE
	Host_DeferAbort (HOST_ERROR, string);
#endif
	inerror = true;

	/* Host_ShutdownServer can reenter QC through ClientDisconnect. */
	CL_AbortCSProgs ();
	SCR_EndLoadingPlaque ();		// reenable screen updates
	FS_LookupBatchReset ();		/* the longjmp skips any batch's end */

	Con_Printf ("%s: %s\n", __thisfunc__, string);

	if (sv.active)
		Host_ShutdownServer (false);

	if (cls.state == ca_dedicated)
		Sys_Error ("%s: %s", __thisfunc__, string);	// dedicated servers exit

	CL_Disconnect ();
	cls.demonum = -1;

	inerror = false;

	longjmp (host_abort, 1);
}

#include "host_lifecycle.inc"

//============================================================================

COMPILE_TIME_ASSERT(title_names, sizeof(cl.levelname) == 40 && sizeof(cl.mapname) == 40);
void Host_UpdateStats (const char *map, const char *level, int kills, int total, int *edicts);
void Host_ClientStats (void)
{
	Host_UpdateStats (cl.mapname, cl.levelname, cl.stats[STAT_MONSTERS],
			  cl.stats[STAT_TOTALMONSTERS], &dev_stats.edicts);
}

int Host_TryRenderFrame (float time, int split);
void Host_RunFrame (float time)
{
#ifdef FPS_20
	const int split = 1;
#else
	const int split = 0;
#endif
	if (!setjmp(host_abort))
		Host_Propagate (Host_TryRenderFrame (time, split));
}

//============================================================================
/* Wall-clock bounds for gl_screen.c.  host_initialized is set *before*
 * the startup script, which can itself trigger several screen updates. */
double	host_init_start, host_init_end = -1.0;


/*
====================
Host_Init
====================
*/
void Host_Init (void)
{
	double	core, files, setup, assets = 0, video = 0, draw = 0, renderer = 0, audio = 0;
	double	client, scripts;
#ifdef GLQUAKE
	int config_status;
#endif

	host_init_start = Sys_DoubleTime ();

	Memory_Init (host_parms->membase, host_parms->memsize);
	Cbuf_Init ();
	Cmd_Init ();
	COM_Init ();
	SV_Init ();
	core = Sys_DoubleTime ();
	FS_Init ();
	files = Sys_DoubleTime ();
	CL_Cmd_Init ();
	Host_RemoveGIPFiles(NULL);
#ifdef GLQUAKE
	config_status = CFG_OpenConfig ("config.cfg");
#else
	CFG_OpenConfig ("config.cfg");
#endif
	Host_InitLocal ();
	PR_Init ();
	Mod_Init ();
	NET_Init ();
#ifndef __EMSCRIPTEN__
	Host_InitSave();
#endif

	Con_Diagf (SYS, "Heap: %.0f MiB\n", host_parms->memsize / (1024 * 1024.0));

	R_InitTextures ();		// needed even for dedicated servers

	setup = Sys_DoubleTime ();
	if (cls.state != ca_dedicated)	// decided in Host_InitLocal() by calling Host_FindMaxClients()
	{
		V_Init ();
		Chase_Init ();
		W_LoadWadFile ("gfx.wad");
		Key_Init ();
		Con_Init ();
		M_Init ();

		host_basepal = (byte *)FS_LoadHunkFile ("gfx/palette.lmp", NULL);
		if (!host_basepal)
			Sys_Error ("Couldn't load gfx/palette.lmp");

		host_colormap = (byte *)FS_LoadHunkFile ("gfx/colormap.lmp", NULL);
		if (!host_colormap)
			Sys_Error ("Couldn't load gfx/colormap.lmp");
		/* Nothing downstream bounds-checks this table -- the software
		 * lighting ramps, and PP_BuildColormapLUT for r_softemu 3, both
		 * index all VID_GRADES rows on faith.  A mod shipping a short
		 * colormap would over-read every one of them, so refuse it here
		 * while we still have the length.  fs_filesize describes the call
		 * immediately above and nothing else, so it must be read now.
		 * uhexen2-me41. */
		if (fs_filesize < 256 * VID_GRADES)
			Sys_Error ("gfx/colormap.lmp is %ld bytes, need at least %d",
					fs_filesize, 256 * VID_GRADES);
		host_colormapsize = fs_filesize;

		assets = Sys_DoubleTime ();
		VID_Init (host_basepal);
		video = Sys_DoubleTime ();
		Draw_Init ();
		SCR_Init ();
		draw = Sys_DoubleTime ();
		R_Init ();
#ifdef GLQUAKE
		/* First run only, after renderer registration but before hexen.rc,
		 * so autoexec and command-line overrides still take precedence. */
		if (config_status < 0)
			M_Display_DefaultPreset ();
#endif
		Sbar_Init();
		renderer = Sys_DoubleTime ();

		S_Init ();
		CDAudio_Init();
#ifndef _NO_MIDIDRV
		MIDI_Init();
#endif
		BGM_Init();
		audio = Sys_DoubleTime ();

		CL_Init();
		IN_Init();
	}
	FS_PrintStartupNotice ();	/* after Con_Init, so it reaches the console */

	CFG_CloseConfig();

#ifdef GLQUAKE
/* Like the level hunk mark, this marks the OpenGL texture
 * beyond which everything will need to be purged on new map */
	gl_texlevel = numgltextures;
	/* Above the watermark, like every late texture (gl_texteff.h).  #808 */
	R_TextEff_Apply ();
#endif

	Host_MarkLevelMemory ();

	host_initialized = true;
	CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "\n");
	client = Sys_DoubleTime ();

/* execute the hexen.rc file: a valid file runs default.cfg, config.cfg
 * and autoexec.cfg in this order, then processes the cmdline arguments
 * by sending "stuffcmds". */
	if (cls.state != ca_dedicated)
	{
		Cbuf_InsertText (Cmd_StartupScript ());
		host_startup_script = true;
		if (!setjmp(host_abort))		/* in case exec fails with a longjmp(), e.g. Host_Error() */
			Cbuf_Execute ();
		host_startup_script = false;
	}

	Cvar_UnlockAll ();				/* unlock the early-set cvars after init */
	scripts = Sys_DoubleTime ();

	if (cls.state == ca_dedicated)
	{
		Cmd_StuffCmds_f ();				/* process command line arguments */
		Cbuf_Execute ();
		if (!sv.active)
			Cbuf_AddText ("map demo1\n");
	}
	else
	{
	/* -map <name>: bypass menus and load directly into the given map.
	 * Useful for TrenchBroom / mapping workflow. */
		int i = COM_CheckParm ("-map");
		if (i && i + 1 < com_argc)
		{
			char cmd[256];
			q_snprintf (cmd, sizeof(cmd), "map %s\n", com_argv[i + 1]);
			Cbuf_AddText (cmd);
		}
#ifndef _NO_SOUND
		else if (cls.state == ca_disconnected && !sv.active && !cls.demoplayback)
			BGM_PlayStartupMusic ();
#endif

		host_init_end = Sys_DoubleTime ();
		CON_Printf (_PRINT_SAFE | _PRINT_NONOTIFY, "\nHexenwail initialized in %.2f s\n",
			    host_init_end - host_init_start);
		Con_Profilef ("Startup timings:\n"
			      "  Core            %8.1f ms\n"
			      "  Filesystem      %8.1f ms\n"
			      "  Setup           %8.1f ms\n"
			      "  Assets          %8.1f ms\n"
			      "  Video           %8.1f ms\n"
			      "  Drawing         %8.1f ms\n"
			      "  Renderer        %8.1f ms\n"
			      "  Audio           %8.1f ms\n"
			      "  Client          %8.1f ms\n"
			      "  Scripts         %8.1f ms\n"
			      "  Map and music   %8.1f ms\n"
			      "  Total           %8.1f ms\n",
			      (core - host_init_start) * 1000, (files - core) * 1000,
			      (setup - files) * 1000, (assets - setup) * 1000,
			      (video - assets) * 1000, (draw - video) * 1000, (renderer - draw) * 1000,
			      (audio - renderer) * 1000, (client - audio) * 1000,
			      (scripts - client) * 1000, (host_init_end - scripts) * 1000,
			      (host_init_end - host_init_start) * 1000);
	}
}

/*
===============
Host_Shutdown

FIXME: this is a callback from Sys_Quit and Sys_Error.  It would be better
to run quit through here before the final handoff to the sys code.
===============
*/
void Host_Shutdown(void)
{
	static qboolean isdown = false;
	int category;

	if (isdown)
	{
		printf ("recursive shutdown\n");
		return;
	}
	isdown = true;

#ifndef __EMSCRIPTEN__
	Host_ShutdownSave();
#endif

// keep Con_Printf from trying to update the screen
	scr_disabled_for_loading = true;

	Host_WriteConfiguration ("config.cfg");

#if defined(H2W_INTEGRATED)
	HWCL_Shutdown ();
#endif
	NET_Shutdown ();

	if (cls.state != ca_dedicated)
	{
		BGM_Shutdown();
		CDAudio_Shutdown ();
#ifndef _NO_MIDIDRV
		MIDI_Cleanup();
#endif
		S_Shutdown();
		IN_Shutdown ();
		VID_Shutdown();
	}

	for (category = CON_REPORT_SYS; category < CON_REPORT_COUNT; ++category)
		Con_ResetReport ((con_report_t)category);

	LOG_Close ();
}
#endif /* !SERVERONLY */
