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
#include <stddef.h>

#ifdef SERVERONLY
#include "host_lifecycle.inc"
#else
#include "bgmusic.h"
#include "cl_hw.h"
#include "cl_csqc.h"
#include "cl_entities.h"
#include "cl_demo_boundary.inc"

#include "cdaudio.h"
#include <setjmp.h>

static jmp_buf	host_abort;
#ifdef PR_EXEC_LIVE
#include "host_vm.inc"
#endif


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
	extern int Host_RecoverEndGame (const char *text);
	Host_Propagate (Host_RecoverEndGame (string));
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

	extern int Host_RecoverError (const char *, const qboolean *, const cactive_t *, int *);
	if (Host_RecoverError (string, &sv.active, &cls.state, &cls.demonum))
		Sys_Error ("%s: recursive error!", __thisfunc__);
	inerror = false;

	longjmp (host_abort, 1);
}

#include "host_lifecycle.inc"

//============================================================================

COMPILE_TIME_ASSERT(title_names, sizeof(cl.levelname) == 40 && sizeof(cl.mapname) == 40);
_Static_assert(sizeof(devstats_t) == 7 * sizeof(int) && MAX_EFFECTS == 256 &&
	       offsetof(devstats_t, packetsize) == 0 && offsetof(devstats_t, edicts) == sizeof(int) &&
	       offsetof(devstats_t, visedicts) == 2 * sizeof(int) && offsetof(devstats_t, efrags) == 3 * sizeof(int) &&
	       offsetof(devstats_t, effects) == 4 * sizeof(int) && offsetof(devstats_t, streams) == 5 * sizeof(int) &&
	       offsetof(devstats_t, dlights) == 6 * sizeof(int), "client statistics ABI");
const struct {
	const char *map, *level;
	const int *kills, *total, *efrags;
	const unsigned int *active_effects;
	const double *time;
} CL_Stats = {
	cl.mapname, cl.levelname, &cl.stats[STAT_MONSTERS], &cl.stats[STAT_TOTALMONSTERS],
	&cl.num_efrags, cl.active_effects, &cl.time
};

demo_outcome_t Host_TryRenderFrame (float time, int split);
void Host_RunFrame (float time)
{
#ifdef FPS_20
	const int split = 1;
#else
	const int split = 0;
#endif
	if (!setjmp(host_abort))
		Demo_Finish (Host_TryRenderFrame (time, split));
}

COMPILE_TIME_ASSERT(host_colormap_grades, VID_GRADES == 64);
COMPILE_TIME_ASSERT(host_reports, CON_REPORT_SYS == 1 && CON_REPORT_STARTUP == 7 && CON_REPORT_COUNT == 8);

/* Script commands can abort. Land here before returning to Rust to clear
 * host_startup_script and unlock the early cvars. */
void Host_RunStartupScript (void)
{
	if (!setjmp(host_abort))
		Cbuf_Execute ();
}
#endif /* !SERVERONLY */
