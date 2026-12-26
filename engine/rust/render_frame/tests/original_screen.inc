/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen h2shared/screen.c frame drivers (before the Rust port).
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 */
static void SCR_DrawLoadingLive (void)
{
	vrect_t		vrect;

	if (!scr_initialized || !con_initialized || cls.state == ca_dedicated)
		return;

	scr_loadinglive = true;
	scr_drawloading = true;
	D_EnableBackBufferAccess ();
	SCR_DrawLoading ();
	D_DisableBackBufferAccess ();
	scr_drawloading = false;
	scr_loadinglive = false;

	vrect.x = 0;
	vrect.y = 0;
	vrect.width = vid.width;
	vrect.height = vid.height;
	vrect.pnext = NULL;
	VID_Update (&vrect);
	SCR_LoadingFrameDone ();
}

void SCR_UpdateScreen (void)
{
	vrect_t		vrect;

	if (scr_skipupdate || block_drawing)
		return;

	if (VID_IsMinimized())
		return;

	scr_copytop = 0;
	scr_copyeverything = 0;

	if (SCR_LoadingBlocked ())
	{
		if (SCR_LoadingFrameDue ())
			SCR_DrawLoadingLive ();
		return;
	}

	if (!scr_loadactive)
		SCR_LoadBatchEnd ();

	if (cls.state == ca_dedicated)
		return;

	if (!scr_initialized || !con_initialized)
		return;

	SCR_UpdateZoom ();

	if (vid.recalc_refdef)
	{

		SCR_CalcRefdef ();
	}

	D_EnableBackBufferAccess ();

	if (scr_needfull && (!plaquemessage || !*plaquemessage || !SCR_CheckDrawCenterString2()))
		scr_fullupdate = 0;

	if (scr_fullupdate++ < vid.numpages)
	{
		scr_copyeverything = 1;
		Draw_TileClear (0,0,vid.width,vid.height);
		Sbar_Changed();
	}
	else if (scr_topupdate++ < vid.numpages)
	{
		scr_copyeverything = 1;
		Draw_TileClear (0,0,vid.width,100);
		Sbar_Changed();
	}

	SCR_SetUpToDrawConsole ();

	D_DisableBackBufferAccess ();

	r_showfields_edict = 0;
#if FULLSCREEN_INTERMISSIONS

	if (!cl.intermission || SbarQ_Screens ())
#endif
	{
		VID_LockBuffer ();
		V_RenderView ();
		VID_UnlockBuffer ();
	}

	D_EnableBackBufferAccess ();

	if (scr_drawdialog)
	{
		Sbar_Draw ();
		GL_SetCanvas (CANVAS_DEFAULT);
		Draw_FadeScreen ();
		SCR_DrawNotifyString ();
		scr_copyeverything = true;
	}
	else if (cl.intermission)
	{
		SCR_DrawIntermission ();
	}
	else if (scr_drawloading)
	{
		Draw_FadeScreen ();
		SCR_DrawLoading ();
	}
	else
	{
		int occupied = 0;

		if (crosshair.integer && !cls.demoplayback)
			Draw_Crosshair();

		if (!cls.demoplayback)
		{
			SCR_DrawRam();
			SCR_DrawNet();
			SCR_DrawTurtle();
			SCR_DrawPause();
			occupied = Sbar_Draw();
		}
		SCR_DrawDemoBar ();
		GL_SetCanvas (CANVAS_DEFAULT);
		SCR_CheckDrawCenterString();
		if (scr_showfps.integer || scr_showclock.integer || scr_showspeed.integer || r_showfields_edict)
		{
			scr_readouts_t corner = SCR_ReadoutCorner (vid.width, vid.height, vid.width, vid.height,
								  UI_CANVAS_WIDTH, UI_SBAR_CANVAS_HEIGHT, occupied);
			SCR_DrawReadouts (&corner, scr_showfps.integer, scr_showclock.integer, scr_showspeed.integer);
			if (r_showfields_edict)
				SCR_DrawShowFields (&corner, vid.height);
		}
		SCR_DrawDevStats();

		Plaque_Draw(plaquemessage, false);
		SCR_DrawConsole();
		M_Draw();

		SCR_DrawObjectives ();
	}

	D_DisableBackBufferAccess ();

	V_UpdatePalette ();

	if (scr_copyeverything)
	{
		vrect.x = 0;
		vrect.y = 0;
		vrect.width = vid.width;
		vrect.height = vid.height;
		vrect.pnext = NULL;

		VID_Update (&vrect);
	}
	else if (scr_copytop)
	{
		vrect.x = 0;
		vrect.y = 0;
		vrect.width = vid.width;
		vrect.height = vid.height - sb_lines;
		vrect.pnext = NULL;

		VID_Update (&vrect);
	}
	else
	{
		vrect.x = scr_vrect.x;
		vrect.y = scr_vrect.y;
		vrect.width = scr_vrect.width;
		vrect.height = scr_vrect.height;
		vrect.pnext = NULL;

		VID_Update (&vrect);
	}
}
