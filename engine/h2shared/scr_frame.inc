/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "../rust/render_frame.h"

/* Also called recursively by console prints. Keep results and the cursor
 * local, and resample state after callbacks that can change it. */
void SCR_UpdateScreen (void)
{
	rf_screen_t s = {0};
	scrf_op_t op = SCRF_START;
	scr_readouts_t corner = {0};
	int occupied = 0;
#ifdef GLQUAKE
	qboolean was_drawloading = scr_drawloading;
	double begin = 0, present = 0;
	int w, h = 0, bw = 0, bh = 0;
	s.gl = 1;
#ifdef USE_GLES
	s.gles = 1;
#endif
#else
	vrect_t vrect = {0};
#endif
	s.fullscreen = FULLSCREEN_INTERMISSIONS;
	s.blocked = block_drawing;
	s.skip = scr_skipupdate;
	while ((op = SCR_FrameNext (op, &s)) != SCRF_DONE)
	{
		switch (op)
		{
		case SCRF_RESET:
			scr_copytop = scr_copyeverything = 0;
			s.result = SCR_LoadingBlocked ();
			s.active = scr_loadactive;
			break;
		case SCRF_DUE: s.result = SCR_LoadingFrameDue (); break;
		case SCRF_READY:
			s.dedicated = cls.state == ca_dedicated;
			s.initialized = scr_initialized;
			s.console = con_initialized;
			break;
#ifdef GLQUAKE
		case SCRF_LIVE:
			scr_loadinglive = s.live;
			scr_drawloading = s.live || scr_drawloading;
			s.startup = scr_startup_pending;
			break;
		case SCRF_BEGIN_TIME: begin = Sys_DoubleTime (); break;
		case SCRF_BEGIN: GL_BeginRendering (&glx, &gly, &glwidth, &glheight); break;
		case SCRF_BEGIN_POST: GL_PostProcess_BeginFrame (); break;
		case SCRF_END3D:
			GL_PostProcess_End3D ();
#ifndef USE_GLES
			s.result = GL_PostProcess_Active ();
#endif
			break;
#ifndef USE_GLES
		case SCRF_HI_Z: R_BuildHiZForNextFrame (); break;
#endif
		case SCRF_SET2D: GL_Set2D (); break;
		case SCRF_TILE_CLEAR: SCR_TileClear (); break;
		case SCRF_BACKDROP: Draw_MenuBackdrop (); break;
		case SCRF_BLOOD: R_TextEff_DrawBlood (); break;
		case SCRF_POINT_LABEL: SCR_DrawPointFileLabel (); break;
		case SCRF_HUD: s.result = CSQC_DrawHud (); break;
		case SCRF_CANVAS: GL_SetCanvas (CANVAS_INFO); break;
		case SCRF_READOUTS:
			SCR_InfoCanvasSize (&w, &h);
			if (occupied)
				SCR_SbarCanvasSize (&bw, &bh);
			corner = SCR_ReadoutCorner (w, h, glwidth, glheight, bw, bh, occupied);
			SCR_DrawReadouts (&corner, s.fps, s.clock, s.speed);
			break;
		case SCRF_FIELDS: SCR_DrawShowFields (&corner, h); break;
		case SCRF_END_POST:
			GL_PostProcess_EndFrame ();
#ifdef __EMSCRIPTEN__
			s.shot = scr_shot_pending;
#endif
			s.startup = scr_startup_pending;
			break;
#ifdef __EMSCRIPTEN__
		case SCRF_SCREENSHOT:
			scr_shot_pending = false;
			SCR_TakeScreenShot (scr_shot_ext, scr_shot_quality);
			s.startup = scr_startup_pending;
			break;
#endif
		case SCRF_PRESENT_TIME: present = Sys_DoubleTime (); break;
		case SCRF_PRESENT:
			GL_EndRendering ();
			s.startup = scr_startup_pending;
			s.skip = scr_skipupdate;
			s.live = scr_loadinglive;
			break;
		case SCRF_STARTUP:
			SCR_StartupPresent (begin, present);
			s.startup = scr_startup_pending;
			s.skip = scr_skipupdate;
			s.live = scr_loadinglive;
			break;
		case SCRF_WARMUP:
			GL_WarmupShaders (false);
			s.live = scr_loadinglive;
			break;
		case SCRF_RESTORE:
			scr_loadinglive = false;
			scr_drawloading = was_drawloading;
			break;
#else
		case SCRF_MINIMIZED: s.result = VID_IsMinimized (); break;
		case SCRF_END_BATCH: SCR_LoadBatchEnd (); break;
		case SCRF_LIVE_MAP:
			scr_loadinglive = scr_drawloading = true;
			D_EnableBackBufferAccess ();
			break;
		case SCRF_LIVE_LOADING: SCR_DrawLoading (); break;
		case SCRF_LIVE_UNMAP:
			D_DisableBackBufferAccess ();
			scr_drawloading = scr_loadinglive = false;
			break;
		case SCRF_BACK_BUFFER:
			D_EnableBackBufferAccess ();
			s.need_full = scr_needfull;
			s.plaque = plaquemessage && *plaquemessage;
			s.full = scr_fullupdate;
			s.top = scr_topupdate;
			s.pages = vid.numpages;
			break;
		case SCRF_CHECK_CENTER:
			s.result = SCR_CheckDrawCenterString2 ();
			s.full = scr_fullupdate;
			s.top = scr_topupdate;
			s.pages = vid.numpages;
			break;
		case SCRF_PAGES:
			scr_fullupdate = s.full;
			scr_topupdate = s.top;
			break;
		case SCRF_CLEAR_ALL:
		case SCRF_CLEAR_TOP:
			scr_copyeverything = 1;
			Draw_TileClear (0, 0, vid.width, op == SCRF_CLEAR_ALL ? vid.height : 100);
			Sbar_Changed ();
			break;
		case SCRF_UNMAP:
		case SCRF_UNMAP_OVERLAY: D_DisableBackBufferAccess (); break;
		case SCRF_LOCK: VID_LockBuffer (); break;
		case SCRF_UNLOCK: VID_UnlockBuffer (); break;
		case SCRF_MAP_OVERLAY: D_EnableBackBufferAccess (); break;
		case SCRF_CANVAS: GL_SetCanvas (CANVAS_DEFAULT); break;
		case SCRF_READOUTS:
			corner = SCR_ReadoutCorner (vid.width, vid.height, vid.width, vid.height,
						    UI_CANVAS_WIDTH, UI_SBAR_CANVAS_HEIGHT, occupied);
			SCR_DrawReadouts (&corner, s.fps, s.clock, s.speed);
			break;
		case SCRF_FIELDS: SCR_DrawShowFields (&corner, vid.height); break;
		case SCRF_LIVE_UPDATE:
		case SCRF_UPDATE_ALL:
		case SCRF_UPDATE_TOP:
			vrect.width = vid.width;
			vrect.height = vid.height - (op == SCRF_UPDATE_TOP ? sb_lines : 0);
			VID_Update (&vrect);
			break;
		case SCRF_UPDATE_VIEW:
			vrect = scr_vrect;
			vrect.pnext = NULL;
			VID_Update (&vrect);
			break;
#endif
		case SCRF_ZOOM:
			SCR_UpdateZoom ();
			s.recalc = vid.recalc_refdef;
			break;
		case SCRF_REFDEF: SCR_CalcRefdef (); break;
		case SCRF_SETUP_CONSOLE: SCR_SetUpToDrawConsole (); break;
		case SCRF_RESET_PICK:
			r_showfields_edict = 0;
			s.intermission = cl.intermission;
			s.live = scr_loadinglive;
			break;
		case SCRF_QUAKE: s.result = SbarQ_Screens (); break;
		case SCRF_VIEW: V_RenderView (); break;
		case SCRF_OVERLAY:
			s.dialog = scr_drawdialog;
			s.intermission = cl.intermission;
			s.loading = scr_drawloading;
			s.live = scr_loadinglive;
			s.world = cl.worldmodel != NULL;
			s.signed_on = cls.signon == SIGNONS;
			s.demo = cls.demoplayback;
			s.crosshair = crosshair.integer;
			break;
		case SCRF_DIALOG_BAR: Sbar_Draw (); break;
		case SCRF_DIALOG_CANVAS:
		case SCRF_DEFAULT: GL_SetCanvas (CANVAS_DEFAULT); break;
		case SCRF_DIALOG_FADE:
		case SCRF_FADE: Draw_FadeScreen (); break;
		case SCRF_NOTIFY:
			SCR_DrawNotifyString ();
			scr_copyeverything = true;
			break;
		case SCRF_INTERMISSION: SCR_DrawIntermission (); break;
		case SCRF_LOADING: SCR_DrawLoading (); break;
		case SCRF_CROSSHAIR: Draw_Crosshair (); break;
		case SCRF_RAM: SCR_DrawRam (); break;
		case SCRF_NET: SCR_DrawNet (); break;
		case SCRF_TURTLE: SCR_DrawTurtle (); break;
		case SCRF_PAUSE: SCR_DrawPause (); break;
		case SCRF_CENTER:
		case SCRF_SOFT_CENTER: SCR_CheckDrawCenterString (); break;
		case SCRF_STATUS: occupied = Sbar_Draw (); break;
		case SCRF_DEMO: SCR_DrawDemoBar (); break;
		case SCRF_INFO:
			s.fps = scr_showfps.integer;
			s.clock = scr_showclock.integer;
			s.speed = scr_showspeed.integer;
			s.fields = r_showfields_edict != 0;
			break;
		case SCRF_STATS: SCR_DrawDevStats (); break;
		case SCRF_PLAQUE: Plaque_Draw (plaquemessage, false); break;
		case SCRF_CONSOLE: SCR_DrawConsole (); break;
		case SCRF_MENU: M_Draw (); break;
		case SCRF_OBJECTIVES: SCR_DrawObjectives (); break;
		case SCRF_PALETTE:
			V_UpdatePalette ();
			s.copy_all = scr_copyeverything;
			s.copy_top = scr_copytop;
			break;
		case SCRF_FRAME_DONE: SCR_LoadingFrameDone (); break;
		default: Sys_Error ("Invalid screen frame operation %d", op);
		}
	}
}
