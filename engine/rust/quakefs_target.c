/*
 * quakefs_target.c -- remaining client lifecycle and serverinfo callbacks
 * used by the filesystem and its standalone replay.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2026 Hexenwail contributors.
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
#include "pakfile.h"
#include "bgmusic.h"
#include "filenames.h"

/* The hwsv-only serverinfo write: `Info_SetValueForStarKey (svs.info,
 * "*gamedir", dir, ...)`, which names the `svs` global that exists in no other
 * binary.  Info_SetValueForStarKey itself is the info_str port and so is in
 * the archive everywhere; only the global needs this. */
#if defined(H2W) && defined(SERVERONLY)

void QuakeFS_TargetSetHwServerinfo (const char *dir)
{
	Info_SetValueForStarKey (svs.info, "*gamedir", dir, MAX_SERVERINFO_STRING);
}

#else

void QuakeFS_TargetSetHwServerinfo (const char *dir) { (void)dir; }

#endif	/* H2W && SERVERONLY */

/*============================================================================
 * behaviour hooks.  Each wraps one contiguous client-only statement group;
 * the dedicated builds, where the C has no such code at all, get a no-op.
 *==========================================================================*/

#if defined(SERVERONLY)

void QuakeFS_TargetClientReset (void) { }
void QuakeFS_TargetClientClearState (void) { }
void QuakeFS_TargetClientReinit (void) { }
void QuakeFS_TargetVidLock (void) { }
const char *QuakeFS_TargetStartupScript (void) { return ""; }
int QuakeFS_TargetGameArgs (char *choice, size_t size)
{
	(void)choice; (void)size;
	return 0;	/* no game command on servers */
}
void QuakeFS_TargetShowList (int num, const char **list) { (void)num; (void)list; }
void QuakeFS_TargetBeginDisc (void) { }
void QuakeFS_TargetEndDisc (void) { }
#else	/* !SERVERONLY */

/* quakefs.c:3146-3154 -- save the config into the outgoing mod's directory,
 * then stop the client and the server and drop every allocated buffer. */
void QuakeFS_TargetClientReset (void)
{
	Host_WriteConfiguration ("config.cfg");
	CL_Disconnect ();
	Host_ShutdownServer (true);
	Host_ClearMemory ();
}

/* quakefs.c:3156-3168 -- clear the stale client static state, closing a demo
 * file if one was open.  Kept as one hook because the whole block is client
 * state that no dedicated target has. */
void QuakeFS_TargetClientClearState (void)
{
	if (cls.demofile)
	{
		fclose (cls.demofile);
		cls.demofile = NULL;
	}
	memset (cls.demos, 0, sizeof(cls.demos));
	cls.demonum = 0;
	cls.demorecording = false;
	cls.demoplayback = false;
	cls.timedemo = false;
	cls.signon = 0;
}

/* quakefs.c:3239-3255 -- reload the client's view of the new mod.  Skipped
 * entirely when running dedicated, which initialised none of it; Draw_ReInit
 * is the one that used to be fatal, because it pulled the loading disc and
 * backtile through FS_LoadZoneFile (..., Z_SECZONE) (malloc since #126) and Memory_Init only
 * creates the secondary zone for a non-dedicated process.  uhexen2-jjmb. */
void QuakeFS_TargetClientReinit (void)
{
	extern qboolean isDedicated;

	if (!isDedicated)
	{
#ifdef GLQUAKE
		{ extern void TexMgr_NewGame (void); TexMgr_NewGame (); }
#endif
		Draw_ReInit ();
		BGM_Stop ();	/* stop music from previous game */

		/* re-read bindlist.lst so the previous mod's Key Setup rows
		 * don't linger */
		M_BuildBindList ();

		/* the new config.cfg may predate gyro_mode's renumbering */
		IN_GyroNewGame ();
	}
}

/* quakefs.c:3263 -- hold the video mode across the config exec that follows,
 * the arrangement QuakeSpasm and Ironwail use.  uhexen2-a5nn.26 */
void QuakeFS_TargetVidLock (void)
{
	VID_Lock ();
}

/* quakefs.c:3265 -- the startup script Cbuf_AddText() is fed next. */
const char *QuakeFS_TargetStartupScript (void)
{
	return Cmd_StartupScript ();
}

/* Only the two campaign rows carry a choice. Copy it out of Cmd_Argv
 * before teardown, never as arbitrary command text: Cbuf_Clear discards
 * the old game's commands, and the new config must run before this one. */
int QuakeFS_TargetGameArgs (char *choice, size_t size)
{
	const char *id;
	choice[0] = '\0';
	if (Cmd_Argc () != 4 || strcmp (Cmd_Argv (2), "-gamecode") ||
	    (q_strcasecmp (Cmd_Argv (1), "data1") && q_strcasecmp (Cmd_Argv (1), "portals")))
		return Cmd_Argc ();
	id = Cmd_Argv (3);
	if (id[0] < '0' || id[0] > '0' + GAMECODE_JSHEXEN2 || id[1])
	{
		Con_Printf ("Invalid campaign gamecode\n");
		return 0;
	}
	q_snprintf (choice, size, "sv_gamecode %c\n", id[0]);
	return 2;
}

/* quakefs.c:2696, :2973, :3018 -- the listers print through the console's
 * paged list, which only the client has. */
void QuakeFS_TargetShowList (int num, const char **list)
{
	Con_ShowList (num, list);
}

/* quakefs.c:1982,:1985,:2028,:2038 -- the loading-disc busy indicator around
 * the read and the inflate.  The C compiles them to nothing under SERVERONLY
 * (:1919-1920), so a dedicated target does the same here. */
void QuakeFS_TargetBeginDisc (void)
{
	Draw_BeginDisc ();
}

void QuakeFS_TargetEndDisc (void)
{
	Draw_EndDisc ();
}

#endif	/* !SERVERONLY */
