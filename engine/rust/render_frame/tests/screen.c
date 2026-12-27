/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
/* Replay loading, view suppression, HUD selection and presentation. */
#include "record.h"

#define FULLSCREEN_INTERMISSIONS 1
enum { ca_dedicated = 9, SIGNONS = 4, CANVAS_DEFAULT, CANVAS_INFO, UI_CANVAS_WIDTH=320, UI_SBAR_CANVAS_HEIGHT=200 };
static struct { int intermission; void *worldmodel; } cl;
static struct { int state, signon, demoplayback; } cls;
static int scr_initialized, con_initialized, block_drawing, scr_skipupdate, scr_loadactive;
static int scr_copytop, scr_copyeverything, scr_drawloading, scr_loadinglive, scr_drawdialog;
static int r_showfields_edict, quake, onscreen, show_fields, change_zoom, copy;
static int scr_disabled_for_loading, scr_loadingintick, total_loading_size, loading_stage, scr_loadframes;
static double realtime, scr_disabled_time, scr_loadstart, scr_loadnextdraw, scr_loaddrawstart;
static double scr_loaddrawn, scr_loadcost;
static cvar_t crosshair, scr_showfps, scr_showclock, scr_showspeed;
static const char *plaquemessage;
typedef int scr_readouts_t;

#ifndef FREEZE
static _Noreturn void Sys_Error (const char *fmt, int op) { fprintf (stderr, fmt, op); abort (); }
#endif
static void SCR_LoadingEnd (void) { printf (" end"); scr_loadactive = scr_drawloading = 0; }
static void Con_Printf (const char *s) { printf (" log:%s", s); }
#ifdef FREEZE
#include "original_scr_loading.inc"
#else
#include "render_frame.h"
#include "loading.inc"
#endif
TEST(SbarQ_Screens, quake)
TEST(Sbar_Draw, onscreen)
DRAW(SCR_CalcRefdef)
DRAW(SCR_SetUpToDrawConsole)
DRAW(Draw_FadeScreen)
DRAW(SCR_DrawNotifyString)
DRAW(SCR_DrawIntermission)
DRAW(Draw_Crosshair)
DRAW(SCR_DrawRam)
DRAW(SCR_DrawNet)
DRAW(SCR_DrawTurtle)
DRAW(SCR_DrawPause)
DRAW(SCR_CheckDrawCenterString)
DRAW(SCR_DrawDemoBar)
DRAW(SCR_DrawDevStats)
DRAW(SCR_DrawConsole)
DRAW(M_Draw)
DRAW(SCR_DrawObjectives)
ARG(GL_SetCanvas)
static void SCR_DrawLoading (void) { printf (" loading:%d,%d", scr_loadinglive, scr_drawloading); }
static void SCR_UpdateZoom (void) { printf (" zoom"); vid.recalc_refdef = change_zoom; }
static void V_RenderView (void) { printf (" view"); r_showfields_edict = show_fields; }
static void V_UpdatePalette (void) {
	printf (" palette");
	if (copy == 1) scr_copytop = 1;
	if (copy == 2) scr_copyeverything = 1;
}
static void Plaque_Draw (const char *s, int always) { printf (" plaque:%s,%d", s ? s : "-", always); }
static int SCR_ReadoutCorner (int x, int y, int w, int h, int bw, int bh, int occupied) {
	printf (" corner:%d,%d,%d,%d,%d,%d,%d", x, y, w, h, bw, bh, occupied);
	return w - occupied;
}
static void SCR_DrawReadouts (int *corner, int fps, int clock, int speed) {
	printf (" info:%d,%d,%d,%d", *corner, fps, clock, speed);
}
static void SCR_DrawShowFields (int *corner, int h) { printf (" fields:%d,%d", *corner, h); }

#ifdef GLQUAKE
static int glx, gly, glwidth, glheight, scr_startup_pending, startup_done, hud, pp;
DRAW(GL_PostProcess_BeginFrame)
DRAW(GL_PostProcess_End3D)
DRAW(GL_PostProcess_EndFrame)
DRAW(GL_Set2D)
DRAW(SCR_TileClear)
DRAW(Draw_MenuBackdrop)
DRAW(R_TextEff_DrawBlood)
DRAW(SCR_DrawPointFileLabel)
DRAW(GL_EndRendering)
ARG(GL_WarmupShaders)
TEST(CSQC_DrawHud, hud)
static void GL_BeginRendering (int *x, int *y, int *w, int *h) {
	printf (" begin:%d", scr_loadinglive); *x = *y = 0; *w = 1000; *h = 600;
}
static void SCR_InfoCanvasSize (int *w, int *h) { *w = 640; *h = 400; }
static void SCR_SbarCanvasSize (int *w, int *h) { *w = 320; *h = 200; }
static void SCR_StartupPresent (double begin, double present) {
	printf (" startup:%g,%g", begin, present);
	if (startup_done) scr_startup_pending = 0;
}
#ifndef USE_GLES
TEST(GL_PostProcess_Active, pp)
DRAW(R_BuildHiZForNextFrame)
#endif
#ifdef __EMSCRIPTEN__
static int scr_shot_pending, scr_shot_quality = 80;
static const char *scr_shot_ext = "png";
static void SCR_TakeScreenShot (const char *ext, int quality) { printf (" shot:%s%d,%d", ext, quality, scr_shot_pending); }
#endif
#ifdef FREEZE
#include "original_gl_screen.inc"
#endif
#else
static int minimized, scr_needfull, scr_fullupdate, scr_topupdate, center;
TEST(VID_IsMinimized, minimized)
TEST(SCR_CheckDrawCenterString2, center)
DRAW(SCR_LoadBatchEnd)
DRAW(D_EnableBackBufferAccess)
DRAW(D_DisableBackBufferAccess)
DRAW(VID_LockBuffer)
DRAW(VID_UnlockBuffer)
DRAW(Sbar_Changed)
static void Draw_TileClear (int x, int y, int w, int h) { printf (" clear:%d,%d,%d,%d", x,y,w,h); }
static void VID_Update (vrect_t *r) { printf (" present:%d,%d,%d,%d,%d",r->x,r->y,r->width,r->height,r->pnext != NULL); }
#ifdef FREEZE
#include "original_screen.inc"
#endif
#endif
#ifndef FREEZE
#include "scr_frame.inc"
#endif

int main (void)
{
	vid.width = 800; vid.height = 600; vid.numpages = 2;
	for (int i = 0; i <= 180; i++) {
		printf ("%d:", i);
		tick = 0;
		block_drawing = i == 1;
		scr_skipupdate = i == 2;
		scr_initialized = i != 3;
		con_initialized = i != 4;
		cls.state = i == 5 ? ca_dedicated : 1;
		scr_copyeverything = scr_copytop = 7;
		scr_loadactive = i % 4 != 1;
		scr_drawloading = i % 13 == 9;
		scr_disabled_for_loading = i % 6 == 3 || i == 4;
		scr_loadingintick = i % 5 == 3;
		realtime = i % 7 < 2 ? 25.01 : 25.0;
		scr_loadstart = i % 5 == 0 ? -0.374 : -0.375;
		scr_loadnextdraw = i % 7 == 4 ? 0.126 : 0.125;
		scr_loadframes = (i / 4) % 3;
		clock_step = (i / 3) % 5 == 0 ? 0.001 : i % 7 == 2 ? 0.025 : 0.125;
		scr_loadcost = 0.025;
		scr_loaddrawn = scr_loaddrawstart = 0;
		/* In the sweep, every due frame has scr_loadframes == 0.
		 * Exercise the rolling average after an earlier, slower draw. */
		if (i == 180) {
			scr_disabled_for_loading = 1;
			scr_loadstart = -0.375;
			scr_loadframes = 2;
		}
		change_zoom = i % 3 == 1;
		scr_drawdialog = i % 17 == 7;
		cl.intermission = i % 5 == 2;
		quake = i % 2;
		cl.worldmodel = i % 7 == 5 ? NULL : &cl;
		cls.signon = i % 8 == 7 ? 1 : SIGNONS;
		cls.demoplayback = i % 4 == 2;
		show_fields = i % 4 == 3;
		r_showfields_edict = 1;
		crosshair.integer = i % 3;
		scr_showfps.integer = i % 4 == 0;
		scr_showclock.integer = i % 6 == 2 ? 3 : 0;
		scr_showspeed.integer = i % 8 == 1;
		onscreen = i % 2 ? 48 : 0;
		plaquemessage = i % 4 == 1 ? NULL : i % 4 == 3 ? "" : "test";
		copy = i % 3;
#ifdef GLQUAKE
		scr_startup_pending = i % 3 == 0;
		startup_done = i % 2;
		hud = i % 3 == 0;
		pp = i % 2;
#ifdef __EMSCRIPTEN__
		scr_shot_pending = i % 3 == 1;
#endif
#else
		minimized = i == 6;
		scr_fullupdate = i % 6;
		scr_topupdate = i % 4;
		scr_needfull = i % 3 == 1;
		center = i % 5 != 0;
#endif
		SCR_UpdateScreen ();
		printf (" state:%d,%d,%d,%d,%d", scr_copyeverything, scr_copytop, scr_drawloading, scr_loadinglive, r_showfields_edict);
		printf (" load:%d,%d,%a,%a,%a,%a", scr_disabled_for_loading, scr_loadframes,
			scr_loaddrawstart, scr_loaddrawn, scr_loadcost, scr_loadnextdraw);
#ifndef GLQUAKE
		printf (" pages:%d,%d", scr_fullupdate, scr_topupdate);
#endif
		puts ("");
	}
	return 0;
}
