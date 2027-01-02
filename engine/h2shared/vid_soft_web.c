/*
 * vid_soft_web.c -- video backend for the 8bpp software renderer on the
 * web platform.
 *
 * Adapt the engine's cvars, hunk, globals and non-local errors to the SDL
 * and WebGL2 backend in engine/rust/src/platform_web/{soft,canvas}.rs.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026  Hexenwail contributors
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
#include "d_local.h"
#include "web_canvas.h"
#include "sdl_inc.h"
#include "menu_pointer.h"
#include "soft_colormap.h"

#include <emscripten/emscripten.h>

viddef_t	vid;			// global video state
modestate_t	modestate = MS_FULLSCREEN;
qboolean	in_mode_set;

extern const char *Soft_CreateWindow (void);
extern void Soft_Shutdown (void);
extern int Soft_Resize (int width, int height);
extern int Soft_BeginFrame (int filter);
extern void Soft_Present (int width, int height, int stride, int stretch);
extern void Soft_PointerRect (int pw, int ph, int width, int height, int stretch,
			     int *x, int *y, int *w, int *h);
extern int Soft_Select (int mode, int stretch, int *width, int *height, float *aspect);
extern byte *Soft_Allocate (int mode);
extern void Soft_Commit (int mode);
extern int Soft_CurrentMode (int *width, int *height);
extern const char *Soft_AutoName (int stretch);
extern const char *Soft_ModeName (int index);
extern const char *Soft_MenuResolution (int mode);
extern int Soft_StepMode (int mode, int dir);
extern byte *Soft_Lock (void);
extern int Soft_Unlock (void);

cvar_t		_enable_mouse = {"_enable_mouse", "1", CVAR_ARCHIVE};

byte		globalcolormap[VID_GRADES * 256];
byte		lastglobalcolor = 0;
byte		*lastsourcecolormap = NULL;
/* Fixed backing store for vid.colormap so entities holding e->colormap ==
 * vid.colormap pick up live gl_fullbrights toggles without stale pointers. */
static byte	soft_colormap[VID_GRADES * 256];
static byte	soft_basepal[768];
static qboolean	soft_basepal_valid;
unsigned short	d_8to16table[256];
unsigned int	d_8to24table[256];

void VID_RebuildColormap (void)
{
	if (!host_colormap)
		return;
	CM_BuildSoftwareColormap (soft_colormap, host_colormap,
				  soft_basepal_valid ? soft_basepal : NULL,
				  vid.fullbright, gl_fullbrights.integer);
	lastsourcecolormap = NULL;
	if (d_pzbuffer)
		D_FlushCaches ();
}

/* 0 = automatic, positive values select a rung of the software ladder. */
static cvar_t	vid_soft_mode = {"vid_soft_mode", "0", CVAR_ARCHIVE};
/* 0 = nearest neighbour (classic crunchy pixels), 1 = pixel-art antialiasing. */
static cvar_t	vid_soft_filter = {"vid_soft_filter", "0", CVAR_ARCHIVE};
/* 0 = keep the 4:3 render aspect and pillarbox, 1 = stretch to fill. */
static cvar_t	vid_soft_stretch = {"vid_soft_stretch", "0", CVAR_ARCHIVE};

/* The high hunk is the renderer's. Its allocation and cache callbacks may
 * signal engine errors, so run them between selection and commit. */
static void VID_CheckMode (qboolean announce)
{
	static int highmark;
	int width, height, zbytes, cache, mode;
	float aspect;
	byte *framebuffer;

	mode = Soft_Select (vid_soft_mode.integer, vid_soft_stretch.integer,
				&width, &height, &aspect);
	if (mode < 0)
		return;
	in_mode_set = true;
	zbytes = width * height * (int)sizeof(*d_pzbuffer);
	cache = D_SurfaceCacheForRes (width, height);
	framebuffer = Soft_Allocate (mode);
	if (!framebuffer)
		Sys_Error ("Not enough memory for a %dx%d software framebuffer", width, height);
	if (d_pzbuffer)
	{
		D_FlushCaches ();
		Hunk_FreeToHighMark (highmark);
		d_pzbuffer = NULL;
	}
	highmark = Hunk_HighMark ();
	d_pzbuffer = (short *) Hunk_HighAllocName (zbytes + cache, "video");

	vid.width = vid.conwidth = width;
	vid.height = vid.conheight = height;
	/* The 8bpp target has no scaled canvases and draws into a real pixel
	 * buffer, so scr_pixelaspect is not registered here (an inert archived
	 * cvar is the uhexen2-a5nn.38 bug).  Square is the standing answer for
	 * anything shared that asks.  uhexen2-a5nn.37 */
	vid.guipixelaspect = 1.0f;
	vid.rowbytes = vid.conrowbytes = width;
	vid.buffer = vid.conbuffer = vid.direct = framebuffer;
	vid.aspect = aspect;
	vid.numpages = 1;
	vid.recalc_refdef = 1;

	D_InitCaches ((byte *)d_pzbuffer + zbytes, cache);
	Soft_Commit (mode);

	/* Shared client code (menu.c) sizes its canvas from these. */
	glwidth = width;
	glheight = height;

	in_mode_set = false;
	if (announce)
	{
		Soft_CurrentMode (&width, &height);
		Con_DPrintf ("software resolution: %s (canvas %dx%d, %s)\n",
			Soft_ModeName (mode), width, height, WebCanvas_BackendName ());
	}
}

/*
================
Hexenwail_ResizeCanvas

Called from the PWA launcher whenever the visual viewport changes. Sizes are
CSS pixels; the canvas backing store runs at full device resolution so the
GPU upscale of the software image stays as sharp as the panel allows.

Same export name and same contract as the GL build's copy in gl_vidsdl.c --
web/app.js calls one symbol and must not care which renderer answers.
================
*/
EMSCRIPTEN_KEEPALIVE void Hexenwail_ResizeCanvas (int css_width, int css_height)
{
	if (Soft_Resize (css_width, css_height))
		VID_CheckMode (true);
}

static void VID_SoftMode_f (void)
{
	int	i;

	if (Cmd_Argc () < 2)
	{
		int current = Soft_CurrentMode (NULL, NULL);
		const char *name;
		Con_Printf ("software resolutions (vid_soft_mode):\n");
		Con_Printf ("  0 : auto (currently %s)\n", Soft_AutoName (vid_soft_stretch.integer));
		for (i = 0; (name = Soft_ModeName (i)) != NULL; ++i)
			Con_Printf ("%s%2d : %s\n", i == current ? "* " : "  ", i + 1, name);
		return;
	}
	Cvar_SetValueQuick (&vid_soft_mode, atoi (Cmd_Argv (1)));
	VID_CheckMode (true);
}

void VID_Init (const unsigned char *palette)
{
	int width, height, mode;
	const char *failure;

	Cvar_RegisterVariable (&_enable_mouse);
	Cvar_RegisterVariable (&vid_soft_mode);
	Cvar_RegisterVariable (&vid_soft_filter);
	Cvar_RegisterVariable (&vid_soft_stretch);
	Cmd_AddCommand ("vid_softmode", VID_SoftMode_f);
	/* Before Draw_Init()/R_Init() so config execution sees the same cvar
	 * set the GL build publishes, whichever renderer is linked. */
	R_SoftWebInitCvars ();

	if (palette)
	{
		memcpy (soft_basepal, palette, sizeof(soft_basepal));
		soft_basepal_valid = true;
	}
	vid.maxwarpwidth = WARP_WIDTH;
	vid.maxwarpheight = WARP_HEIGHT;
	vid.colormap = soft_colormap;
	vid.fullbright = CM_FullbrightStart (host_colormap, host_colormapsize);
	CM_BuildSoftwareColormap (soft_colormap, host_colormap,
				  soft_basepal_valid ? soft_basepal : NULL,
				  vid.fullbright, gl_fullbrights.integer);
	lastsourcecolormap = NULL;

	failure = Soft_CreateWindow ();
	if (failure)
		Sys_Error ("%s: %s", failure, SDL_GetError ());
	WebCanvas_Init ();
	WebCanvas_SetFilter (vid_soft_filter.integer != 0);
	VID_SetPalette (palette);
	VID_CheckMode (false);
	mode = Soft_CurrentMode (&width, &height);
	Con_SafePrintf ("Software renderer: %s on %s canvas %dx%d\n",
		Soft_ModeName (mode), WebCanvas_BackendName (), width, height);
}

/* The software build's one backend (GitHub #103; vid.h). */
const char *VID_RendererName (void)
{
	return "software";
}

qboolean VID_RendererAuto (void)
{
	return false;
}

void VID_Shutdown (void)
{
	Soft_Shutdown ();
	vid.buffer = vid.conbuffer = vid.direct = NULL;
}

void VID_Update (vrect_t *rects)
{
	(void) rects;
	if (!Soft_BeginFrame (vid_soft_filter.integer))
		return;
	VID_CheckMode (true);
	Soft_Present (vid.width, vid.height, vid.rowbytes, vid_soft_stretch.integer);
}

void VID_LockBuffer (void)
{
	byte *framebuffer = Soft_Lock ();
	if (!framebuffer)
		return;
	vid.buffer = vid.conbuffer = vid.direct = framebuffer;
	vid.rowbytes = vid.conrowbytes = vid.width;

	if (r_dowarp)
	{
		d_viewbuffer = r_warpbuffer;
		screenwidth = WARP_WIDTH;
	}
	else
	{
		d_viewbuffer = vid.buffer;
		screenwidth = vid.rowbytes;
	}
}

void VID_UnlockBuffer (void)
{
	if (Soft_Unlock () < 0)
		Sys_Error ("Unbalanced unlock");
}

void VID_HandlePause (qboolean paused)
{
	if (_enable_mouse.integer)
	{
		if (paused)
			IN_DeactivateMouse ();
		else
			IN_ReactivateMouse ();
	}
}

/* Fullscreen on the web is the browser's business: web/app.js drives the
 * Fullscreen API on the canvas element. */
void VID_ToggleFullscreen (void) {}
/* No mode cvars on this renderer, so nothing to hold back. */
void VID_Lock (void) {}
void D_ShowLoadingSize (void) {}
void VID_InitMouseCursors (void) {}
void VID_SetMouseCursor (mousecursor_t cursor) { (void)cursor; }

/* Window points -> device pixels of the canvas -> the framebuffer pixel the
 * presenter drew there. Reuse the menu's point/pixel conversion with the
 * same letterbox rectangle that the presenter draws. */
void VID_PointerToFramebuffer (float wx, float wy, float *fx, float *fy)
{
	SDL_Window *sdl_window = VID_GetWindow ();
	int	w = 0, h = 0, pw = 0, ph = 0;
	int	dx, dy, dw, dh;

	if (sdl_window)
	{
		SDL_GetWindowSize (sdl_window, &w, &h);
		SDL_GetWindowSizeInPixels (sdl_window, &pw, &ph);
	}
	Soft_PointerRect (pw, ph, vid.width, vid.height, vid_soft_stretch.integer,
			  &dx, &dy, &dw, &dh);
	*fx = MenuPointer_UnLetterbox (MenuPointer_PointsToPixels (wx, w, pw),
				       dx, dw, vid.width);
	*fy = MenuPointer_UnLetterbox (MenuPointer_PointsToPixels (wy, h, ph),
				       dy, dh, vid.height);
}

/* The console shares the software framebuffer, so there is no separate
 * console size to scale -- these exist for the shared menu code. */
void VID_ChangeConsize (int dir) { (void)dir; }
float VID_ReportConsize (void) { return (float)vid.conwidth; }
/* Nothing to derive: this target picks its console straight off the resolution
 * ladder and has no width or multiplier cvar to put a number into.  Present so
 * the declaration in vid.h holds for every target that includes it. */
void VID_AutoConScale (void) { }

/* Changes are immediate: the menu has no separate pending mode. */
void VID_MenuInit (void) {}
qboolean VID_MenuNeedApply (void) { return false; }
void VID_MenuApply (void) { VID_CheckMode (true); }
void VID_MenuReset (void) {}

const char *VID_MenuGetResolution (qboolean *is_current)
{
	if (is_current)
		*is_current = true;
	return Soft_MenuResolution (vid_soft_mode.integer);
}

const char *VID_MenuGetAspect (void)
{
	return vid_soft_stretch.integer ? "Stretch" : "4:3";
}

int VID_MenuGetWindowMode (void) { return 1; }
qboolean VID_MenuWindowModePending (void) { return false; }

int VID_MenuGetMultisample (qboolean *is_current, qboolean *available)
{
	if (is_current) *is_current = true;
	if (available) *available = false;
	return 0;
}

int VID_MenuGetVSync (void) { return 1; }

qboolean VID_MenuGetTexFilter (void) { return vid_soft_filter.integer != 0; }

int VID_MenuGetAnisotropy (qboolean *available)
{
	if (available) *available = false;
	return 1;
}

void VID_MenuAdjustWindowMode (int dir) { (void)dir; }

void VID_MenuAdjustAspect (int dir)
{
	(void) dir;
	Cvar_SetValueQuick (&vid_soft_stretch, vid_soft_stretch.integer ? 0 : 1);
	vid.recalc_refdef = 1;
}

void VID_MenuAdjustResolution (int dir)
{
	Cvar_SetValueQuick (&vid_soft_mode, Soft_StepMode (vid_soft_mode.integer, dir));
	VID_MenuApply ();
}

void VID_MenuAdjustMultisample (int dir) { (void)dir; }
void VID_MenuAdjustVSync (int dir) { (void)dir; }

void VID_MenuAdjustTexFilter (void)
{
	Cvar_SetValueQuick (&vid_soft_filter, vid_soft_filter.integer ? 0 : 1);
}

void VID_MenuAdjustAnisotropy (int dir) { (void)dir; }
