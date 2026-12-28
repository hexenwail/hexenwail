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

#endif	/* !SERVERONLY */
