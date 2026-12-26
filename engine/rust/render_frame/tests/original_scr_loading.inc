/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen h2shared/scr_loading.inc frame drivers (before the Rust port).
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 */
#define SCR_LOADING_GRACE	0.5

#define SCR_LOADING_INTERVAL	0.1

#define SCR_LOADING_MAXSHARE	0.05

#define SCR_LOADING_MAXGAP	2.0

static qboolean SCR_LoadingBlocked (void)
{
	if (scr_disabled_for_loading && !scr_loadingintick && realtime - scr_disabled_time > 25)
	{
		scr_disabled_for_loading = false;
		total_loading_size = 0;
		loading_stage = 0;
		SCR_LoadingEnd ();
		Con_Printf ("load timeout.\n");
	}
	return scr_disabled_for_loading;
}

static qboolean SCR_LoadingFrameDue (void)
{
	double	now = Sys_DoubleTime ();

	if (!scr_loadactive || now - scr_loadstart < SCR_LOADING_GRACE ||
	    now < scr_loadnextdraw)
		return false;
	scr_loaddrawstart = now;
	return true;
}

static void SCR_LoadingFrameDone (void)
{
	double	cost = Sys_DoubleTime () - scr_loaddrawstart;
	double	gap;

	scr_loaddrawn += cost;
	scr_loadcost = scr_loadframes ? 0.5 * (scr_loadcost + cost) : cost;
	scr_loadframes++;

	gap = scr_loadcost / SCR_LOADING_MAXSHARE;
	if (gap < SCR_LOADING_INTERVAL)
		gap = SCR_LOADING_INTERVAL;
	if (gap > SCR_LOADING_MAXGAP)
		gap = SCR_LOADING_MAXGAP;
	scr_loadnextdraw = scr_loaddrawstart + gap;
}
