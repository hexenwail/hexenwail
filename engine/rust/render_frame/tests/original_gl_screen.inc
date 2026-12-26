/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen h2shared/gl_screen.c frame drivers (before the Rust port).
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 */
void SCR_UpdateScreen (void)
{
	qboolean	live = false;
	qboolean	was_drawloading = scr_drawloading;
	double		begin = 0, present = 0;

	if (block_drawing)
		return;

	scr_copytop = 0;
	scr_copyeverything = 0;

	if (SCR_LoadingBlocked ())
	{
		if (!SCR_LoadingFrameDue ())
			return;
		live = true;
	}

	if (cls.state == ca_dedicated)
		return;

	if (!scr_initialized || !con_initialized)
		return;

	scr_loadinglive = live;
	if (live)
		scr_drawloading = true;
	if (scr_startup_pending)
		begin = Sys_DoubleTime ();

	GL_BeginRendering (&glx, &gly, &glwidth, &glheight);
	GL_PostProcess_BeginFrame ();

	SCR_UpdateZoom ();

	if (vid.recalc_refdef)
	{

		SCR_CalcRefdef ();
	}

	SCR_SetUpToDrawConsole ();
	r_showfields_edict = 0;

	if (!scr_loadinglive)
#if FULLSCREEN_INTERMISSIONS

	if (!cl.intermission || SbarQ_Screens ())
#endif
		V_RenderView ();

	GL_PostProcess_End3D ();
#ifndef USE_GLES

	if (!GL_PostProcess_Active())
		R_BuildHiZForNextFrame ();
#endif
	GL_Set2D ();
	SCR_TileClear ();

	if (scr_drawdialog)
	{
		Sbar_Draw ();
		GL_SetCanvas (CANVAS_DEFAULT);
		Draw_FadeScreen ();
		SCR_DrawNotifyString ();
		scr_copyeverything = true;
	}
	else if (cl.intermission && !scr_loadinglive)
	{
		SCR_DrawIntermission ();
	}
	else if (scr_drawloading)
	{

		if (!cl.worldmodel || cls.signon != SIGNONS || scr_loadinglive)
			Draw_MenuBackdrop ();
		else
			Draw_FadeScreen ();
		SCR_DrawLoading ();
	}
	else
	{

		qboolean have_world = (cl.worldmodel && cls.signon == SIGNONS);
		int occupied = 0;

		if (have_world)
		{

			R_TextEff_DrawBlood ();
			if (crosshair.integer && !cls.demoplayback)
				Draw_Crosshair();

			SCR_DrawRam();
			SCR_DrawNet();
			SCR_DrawTurtle();
			SCR_DrawPause();
			SCR_DrawPointFileLabel();
			SCR_CheckDrawCenterString();
			if (!CSQC_DrawHud ())
				occupied = Sbar_Draw();
			SCR_DrawDemoBar ();
		}

		GL_SetCanvas (CANVAS_INFO);
		if (scr_showfps.integer || scr_showclock.integer || scr_showspeed.integer || r_showfields_edict)
		{
			int w, h, bw = 0, bh = 0;
			scr_readouts_t corner;

			SCR_InfoCanvasSize (&w, &h);
			if (occupied)
				SCR_SbarCanvasSize (&bw, &bh);
			corner = SCR_ReadoutCorner (w, h, glwidth, glheight, bw, bh, occupied);
			SCR_DrawReadouts (&corner, scr_showfps.integer, scr_showclock.integer, scr_showspeed.integer);
			if (r_showfields_edict)
				SCR_DrawShowFields (&corner, h);
		}
		SCR_DrawDevStats();

		GL_SetCanvas (CANVAS_DEFAULT);
		Plaque_Draw(plaquemessage, false);
		SCR_DrawConsole();
		M_Draw();

		SCR_DrawObjectives ();
	}

	V_UpdatePalette ();

	GL_PostProcess_EndFrame ();

#ifdef __EMSCRIPTEN__

	if (scr_shot_pending)
	{
		scr_shot_pending = false;
		SCR_TakeScreenShot (scr_shot_ext, scr_shot_quality);
	}
#endif

	if (scr_startup_pending)
		present = Sys_DoubleTime ();
	GL_EndRendering ();

	if (scr_startup_pending && !scr_skipupdate)
		SCR_StartupPresent (begin, present);
	if (!scr_startup_pending && !scr_skipupdate)
		GL_WarmupShaders (false);
	if (scr_loadinglive)
		SCR_LoadingFrameDone ();
	scr_loadinglive = false;
	scr_drawloading = was_drawloading;
}
