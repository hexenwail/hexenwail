/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * gl_vidsdl.c -- SDL GL vid component
 * Select window size and mode and init SDL in GL mode.
 *
 * Changed 7/11/04 by S.A.
 * - Fixed fullscreen opengl mode, window sizes
 * - Options are now: -fullscreen, -height, -width, -bpp
 * - The "-mode" option has been removed
 *
 * Changed 7/01/06 by O.S
 * - Added video modes enumeration via SDL
 * - Added video mode changing on the fly.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
 * Copyright (C) 2005-2016  O.Sezer <sezero@users.sourceforge.net>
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
/* Frozen pre-port window policy, exercised against the same display traces as the Rust port. */
#define MAXWIDTH		10000
#define MAXHEIGHT		10000
#define MIN_WIDTH		320
/* 320x200: the minimum Quake and WinHexen2 define, and a smaller virtual
 * canvas would be an engine bug (Spoike).  The mode floor had been raised to
 * 240 without a recorded reason, so `-width 320 -height 200` was rejected as
 * "invalid" and silently ran at 640x480.  Checked at a real 320x200 before
 * lowering it: the HUD, console, in-game view and menus all render; the one
 * collision -- the main menu's renderer label printing over QUIT -- yields to
 * the menu now (M_Main_Draw).  One floor serves both the modes and the
 * console/HUD canvas again; MIN_HEIGHT was the second spelling of it.
 * uhexen2-c01c, GitHub #135. */
#define MIN_HEIGHT		200
#define MAX_DESC		33

typedef struct {
	modestate_t	type;
	int			width;
	int			height;
	int			modenum;
	int			fullscreen;
	int			bpp;
	int			halfscreen;
	char		modedesc[MAX_DESC];
} vmode_t;

typedef struct {
	int	width;
	int	height;
} stdmode_t;

#define RES_640X480	3
static const stdmode_t	std_modes[] = {
// NOTE: keep this list in order
	{320, 240},	// 0
	{400, 300},	// 1
	{512, 384},	// 2
	{640, 480},	// 3 == RES_640X480, this is our default, below
			//		this is the lowresmodes region.
			//		either do not change its order,
			//		or change the above define, too
	{800,  600},	// 4, RES_640X480 + 1
	{1024, 768},	// 5, RES_640X480 + 2
	{1280, 1024},	// 6
	{1600, 1200}	// 7
};

#define MAX_MODE_LIST	128
#define MAX_STDMODES	(sizeof(std_modes) / sizeof(std_modes[0]))
#define NUM_LOWRESMODES	(RES_640X480)
static vmode_t	fmodelist[MAX_MODE_LIST+1];	// list of enumerated fullscreen modes
static vmode_t	wmodelist[MAX_STDMODES +1];	// list of standart 4:3 windowed modes
static vmode_t	*modelist;	// modelist in use, points to one of the above lists

static int	num_fmodes;
static int	num_wmodes;
static int	*nummodes;
static int	vid_default = -1;	// modenum of 640x480 as a safe default
static int	vid_modenum = -1;	// current video mode, set after mode setting succeeds
static int	vid_maxwidth = 640, vid_maxheight = 480;
/* The largest size the offscreen driver accepts without -force (VID_InitModes).
 * 8192 covers an 8K capture; past it, -force still works as before. */
#define OFFSCREEN_MAX_SIZE	8192
static qboolean	vid_conscale = false;
static int	WRHeight, WRWidth;
static qboolean	vid_locked = false;
static qboolean	vid_changed = false;
static qboolean	vid_internal_change = false;
/* One reserved, reused mode-list slot for a size the display never advertised;
 * see VID_ModeForSize. */
static int	vid_usermode = -1;
/* The windowed drawable size the last mode set came out at: what
 * VID_WriteSizeCvars writes back while windowed.  Not WRWidth/WRHeight, which a
 * drag moves, so that vid_unlock or a failed vid_restart cannot save a dragged
 * size behind vid_saveresize 0's back.  #1270 */
static int	vid_adopted_w, vid_adopted_h;
static void VID_StoreConWidth (int w)
{
	if (vid_config_consize.integer <= 0)
		return;
	vid_consize_recalc = true;
	Cvar_SetValueQuick (&vid_config_consize, w);
	vid_consize_recalc = false;
}

/*
================
VID_ResolveConWidth

The requested console width at a given mode width, in upstream's precedence
order: an explicit width wins, else the multiplier, else 1:1 with the mode.
================
*/
static int VID_ResolveConWidth (int modewidth)
{
	if (vid_config_consize.integer > 0)
		return vid_config_consize.integer;
	if (scr_conscale.value > 0.0f)
		return (int)(modewidth / scr_conscale.value);
	return modewidth;
}
void VID_RecalcInterfaceSize (void)
{
	float	num, denom, a = 1.0f;

	if (scr_pixelaspect.string && *scr_pixelaspect.string)
	{
		if (sscanf (scr_pixelaspect.string, "%f:%f", &num, &denom) == 2)
		{
			if (num != 0.0f && denom != 0.0f)
				a = q_max (0.5f, q_min (num / denom, 2.0f));
		}
		else if (scr_pixelaspect.value != 0.0f)
			a = q_max (0.5f, q_min (scr_pixelaspect.value, 2.0f));
	}
	vid.guipixelaspect = a;

	if (vid.conwidth > 0 && vid.conheight > 0)
	{
		vid.width  = (int)((float)vid.conwidth  / q_max (a, 1.0f));
		vid.height = (int)((float)vid.conheight * q_min (a, 1.0f));
		if (vid.width < 1)  vid.width = 1;
		if (vid.height < 1) vid.height = 1;
	}
}
static void VID_ConBasis (int modenum, int *basew, int *baseh)
{
	*basew = modelist[modenum].width;
	*baseh = modelist[modenum].height;
#ifndef __EMSCRIPTEN__
	if (window && !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))
	{
		int	lw = 0, lh = 0;
		if (SDL_GetWindowSize (window, &lw, &lh) && lw > 0 && lh > 0)
		{
			*basew = lw;
			*baseh = lh;
		}
	}
#endif
}

/* modewidth is still what the archived width tracks and what says whether the
 * console is scaled at all, so a drag fits the console to the window without
 * rewriting either. */
static void VID_ConWidth (int modenum)
{
	const int	modewidth = modelist[modenum].width;
	int		basew, baseh;
	int		w, h;

	VID_ConBasis (modenum, &basew, &baseh);

	if (vid_config_consize.integer > 0)
	{
		/* An absolute width, and vid_conscale says whether it is really
		 * in force.  At 1:1 the archived width only tracks the mode, so
		 * honouring it at the next, larger mode would silently re-shrink
		 * a console the player had just put back to full size. */
		if (!vid_conscale)
		{
			VID_StoreConWidth (modewidth);
			return;
		}
		w = vid_config_consize.integer;
	}
	else if (scr_conscale.value > 0.0f)
	{
		/* A ratio needs no such guard -- meaning the same thing at every
		 * mode is the whole reason to have it. */
		w = (int)(basew / scr_conscale.value);
	}
	else
	{
		/* Neither knob set: 1:1, and nothing archived to keep in step.
		 * Leave vid.width/vid.conwidth where the caller put them, which
		 * on a HiDPI backing store is the drawable size rather than
		 * modelist[] width. */
		vid_conscale = false;
		return;
	}

	w &= ~7; /* make it a multiple of eight */
	if (w < MIN_WIDTH)
		w = MIN_WIDTH;
	else if (w > basew)
		w = basew;

	h = w * baseh / basew;
	if (h < MIN_HEIGHT || h > baseh)
	{
		vid_conscale = false;
		VID_StoreConWidth (modewidth);
		return;
	}
	vid.width = vid.conwidth = w;
	vid.height = vid.conheight = h;
	VID_RecalcInterfaceSize ();
	vid_conscale = (w != modewidth);
}
void VID_ChangeConsize (int dir)
{
	int	w, h;

	switch (dir)
	{
	case -1: /* smaller text */
		w = ((float)vid.conwidth/(float)vid.width + 0.05f) * vid.width; /* use 0.10f increment ?? */
		w &= ~7; /* make it a multiple of eight */
		if (w > modelist[vid_modenum].width)
			w = modelist[vid_modenum].width;
		break;

	case 1: /* bigger text */
		w = ((float)vid.conwidth/(float)vid.width - 0.05f) * vid.width;
		w &= ~7; /* make it a multiple of eight */
		if (w < MIN_WIDTH)
			w = MIN_WIDTH;
		break;

	default:	/* bad key */
		return;
	}

	h = w * modelist[vid_modenum].height / modelist[vid_modenum].width;
	if (h < MIN_HEIGHT)
		return;
	vid.width = vid.conwidth = w;
	vid.height = vid.conheight = h;
	VID_RecalcInterfaceSize ();
	/* The menu's +/- is an explicit width, so it moves the console onto
	 * vid_config_consize and takes scr_conscale out of the picture.  Leaving
	 * the multiplier set would win it back at the next mode change and the
	 * player's adjustment would evaporate. */
	vid_consize_recalc = true;
	Cvar_SetValueQuick (&scr_conscale, 0);
	Cvar_SetValueQuick (&vid_config_consize, vid.conwidth);
	vid_consize_recalc = false;
	vid.recalc_refdef = 1;
	if (vid.conwidth != modelist[vid_modenum].width)
		vid_conscale = true;
	else	vid_conscale = false;
}
float VID_PixelAspect (void)
{
	const SDL_DisplayMode	*dm;
	float			par;

	if (vid_pixelaspect.value > 0.0f)
		return vid_pixelaspect.value;

	if (modestate != MS_FULLDIB || !window)
		return 1.0f;

	if (WRWidth <= 0 || WRHeight <= 0)
		return 1.0f;

	dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
	if (!dm || dm->w <= 0 || dm->h <= 0)
		return 1.0f;

	par = (((float)dm->w / (float)dm->h) /
	       ((float)WRWidth / (float)WRHeight));

	/* Anything outside this is a mode/desktop pair we have misread rather
	 * than a real display; square is the safer answer than a wrong FOV. */
	if (par < 0.25f || par > 4.0f)
		return 1.0f;

	return par;
}
static void VID_Changed_f (cvar_t *var)
{
	if (vid_internal_change || in_mode_set)
		return;
	vid_changed = true;
	if (vid_initialized && !vid_locked)
		Con_Printf ("%s %s will be applied after a vid_restart\n",
			    var->name, var->string);
}
static void VID_MirrorFullscreen_f (cvar_t *var)
{
	qboolean	saved = vid_internal_change;

	vid_internal_change = true;
	if (var == &vid_config_fscr)
	{
		Cvar_SetQuick (&vid_fullscreen, vid_config_fscr.integer ? "1" : "0");
		/* Only a fullscreen mode says anything about which kind; staying
		 * windowed leaves the preference where the player left it. */
		if (vid_config_fscr.integer)
			Cvar_SetQuick (&vid_desktopfullscreen,
				       (vid_config_fscr.integer == 1) ? "1" : "0");
	}
	else
	{
		int	fscr = 0;
		if (vid_fullscreen.integer)
			fscr = vid_desktopfullscreen.integer ? 1 : 2;
		Cvar_SetValueQuick (&vid_config_fscr, fscr);
	}
	vid_internal_change = saved;

	VID_Changed_f (var);
}
static void VID_ModeCvar_f (cvar_t *var)
{
	qboolean	saved;

	if (!nummodes || !modelist || var->integer < 0 || var->integer >= *nummodes)
		return;

	saved = vid_internal_change;
	vid_internal_change = true;
	Cvar_SetValueQuick (&vid_width, modelist[var->integer].width);
	Cvar_SetValueQuick (&vid_height, modelist[var->integer].height);
	vid_internal_change = saved;
}
static int VID_ModeForSize (int width, int height)
{
	int	i, limit;

	if (!nummodes || !modelist)
		return -1;

	for (i = 0; i < *nummodes; i++)
	{
		if (modelist[i].width == width && modelist[i].height == height)
			return i;
	}

	if (width < MIN_WIDTH || height < MIN_HEIGHT)
		return -1;
	if ((width > vid_maxwidth || height > vid_maxheight) && !COM_CheckParm("-force"))
		return -1;

	limit = (modelist == fmodelist) ? MAX_MODE_LIST : (int)MAX_STDMODES;
	i = (vid_usermode >= 0) ? vid_usermode : *nummodes;
	if (i > limit)
		return -1;

	modelist[i].width = width;
	modelist[i].height = height;
	modelist[i].halfscreen = 0;
	modelist[i].fullscreen = 1;
	modelist[i].bpp = 32;
	q_snprintf (modelist[i].modedesc, MAX_DESC, "%d x %d (user mode)", width, height);
	if (vid_usermode < 0)
	{
		vid_usermode = i;
		(*nummodes)++;
	}

	return i;
}
static void VID_RequestSize (qboolean fullscreen, int drawable_w, int drawable_h,
			     int mode_w, int mode_h, int *out_w, int *out_h)
{
	if (fullscreen)
	{
		*out_w = mode_w;
		*out_h = mode_h;
	}
	else
	{
		*out_w = drawable_w;
		*out_h = drawable_h;
	}
}

static void VID_WriteSizeCvars (void)
{
	int	w, h;

	VID_RequestSize ((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0,
			 vid_adopted_w, vid_adopted_h,
			 modelist[vid_modenum].width, modelist[vid_modenum].height,
			 &w, &h);
	Cvar_SetValueQuick (&vid_config_glx, w);
	Cvar_SetValueQuick (&vid_config_gly, h);
}
static void VID_SyncCvars (void)
{
	qboolean	saved = vid_internal_change;

	if (!window || vid_modenum < 0)
		return;

	vid_internal_change = true;
	VID_WriteSizeCvars ();
	/* Written as vid_fullscreen rather than vid_config_fscr so the mirror
	 * decides borderless-vs-exclusive from the stored preference: whether we
	 * are fullscreen is a fact about the window, but which KIND to use next
	 * time is the player's, and upstream's VID_SyncCvars leaves it alone for
	 * the same reason.  vid_fsaa is left alone too -- nothing here has
	 * changed the sample count, only queued one for the next restart. */
	Cvar_SetQuick (&vid_fullscreen,
		       (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) ? "1" : "0");
	{
		const SDL_DisplayMode *dm =
			SDL_GetCurrentDisplayMode (SDL_GetDisplayForWindow (window));
		if (dm && dm->refresh_rate > 0.0f)
			Cvar_SetValueQuick (&vid_refreshrate,
					    (float)(int)(dm->refresh_rate + 0.5f));
	}
	vid_internal_change = saved;

	vid_changed = false;
}
static void VID_ApplyVSync (void)
{
#ifdef USE_SDL_GPU
	if (R_GPU())
	{
		RG_SetVSync (vid_vsync.integer);
		return;
	}
#endif
	if (!SDL_GL_SetSwapInterval(vid_vsync.integer))
	{
		if (vid_vsync.integer == -1)
		{
			Con_Printf ("Adaptive vsync not supported, falling back to vsync on\n");
			Cvar_SetQuick(&vid_vsync, "1");
			SDL_GL_SetSwapInterval(1);
		}
	}
}

static float VID_RefreshDelta (float have, float want)
{
	float	d = have - want;
	return (d < 0.0f) ? -d : d;
}
static void VID_ReportRequest (int modenum)
{
	const vmode_t *mode = &modelist[modenum];
	Con_Diagf (GL, "Requested video mode: %dx%d, %d-bit (mode %d)\n",
		   mode->width, mode->height, mode->bpp, modenum);
}
static void VID_ApplyFullscreen (int modenum)
{
	SDL_DisplayID	display_id;

	/* SDL's offscreen driver has no display to fill, and its EGL surface
	 * keeps the size it was created at while a fullscreen switch still
	 * reports the "desktop" size (1024x768): the frame then drew into a
	 * 640x480 corner of what the engine believed was 1024x768, and
	 * `screenshot` read back the whole of it, garbage included.  Headless
	 * runs stay windowed.  GitHub #401. */
#ifdef __EMSCRIPTEN__
	/* In the browser the page owns the canvas: its size, through
	 * Hexenwail_ResizeCanvas, and fullscreen, on the stage element that also
	 * carries the touch controls.  SDL3's Emscripten backend implements a
	 * fullscreen window as "fill document" -- it moves the canvas to <body>,
	 * fixes it over the whole window and hides every other element -- which
	 * took the page's bar and drawer away for as long as the game ran. */
	if (vid_config_fscr.integer != 0)
	{
		Con_Diagf (GL, "Fullscreen is controlled by the browser.\n");
	}
	else
#endif
	if (vid_config_fscr.integer != 0 && SDL_GetCurrentVideoDriver () &&
	    !strcmp (SDL_GetCurrentVideoDriver (), "offscreen"))
	{
		Con_Diagf (GL, "Offscreen video uses a windowed surface.\n");
	}
	// Handle fullscreen modes after window creation
	else if (vid_config_fscr.integer == 2)
	{
		// Exclusive fullscreen: find matching SDL display mode
		display_id = SDL_GetDisplayForWindow(window);
		{
			int num_modes = 0;
			SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(display_id, &num_modes);
			SDL_DisplayMode *best = NULL;
			if (modes)
			{
				int j;
				/* SDL lists modes highest-refresh-first, so the first
				 * match is already the best one when the player has
				 * expressed no preference.  vid_refreshrate > 0 asks
				 * for a specific rate: take the nearest advertised,
				 * because an exact-match requirement would silently
				 * drop the whole request to borderless on a panel
				 * reporting 59.94 for what its box calls 60. */
				float want = vid_refreshrate.value;
				for (j = 0; j < num_modes; j++)
				{
					if (modes[j]->w != modelist[modenum].width ||
					    modes[j]->h != modelist[modenum].height)
						continue;
					if (!best)
					{
						best = modes[j];
						if (want <= 0.0f)
							break;
						continue;
					}
					if (VID_RefreshDelta(modes[j]->refresh_rate, want) <
					    VID_RefreshDelta(best->refresh_rate, want))
						best = modes[j];
				}
			}
			if (!best || !SDL_SetWindowFullscreenMode (window, best))
			{
				Con_SafePrintf ("WARNING: Exclusive fullscreen at %dx%d is unavailable. Trying borderless fullscreen.\n",
						modelist[modenum].width, modelist[modenum].height);
				SDL_SetWindowFullscreenMode (window, NULL);
			}
			SDL_free (modes);
		}
		if (!SDL_SetWindowFullscreen (window, true))
			Con_SafePrintf ("WARNING: Could not enter fullscreen: %s\n", SDL_GetError ());
		SDL_SyncWindow(window);
	}
	else if (vid_config_fscr.integer == 1)
	{
		// Borderless fullscreen: desktop resolution
		SDL_SetWindowFullscreenMode(window, NULL);
		if (!SDL_SetWindowFullscreen (window, true))
			Con_SafePrintf ("WARNING: Could not enter fullscreen: %s\n", SDL_GetError ());
		SDL_SyncWindow(window);
	}
	else if (vid_config_fscr.integer == 0 && (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))
	{
		if (!SDL_SetWindowFullscreen (window, false))
			Con_SafePrintf ("WARNING: Could not leave fullscreen: %s\n", SDL_GetError ());
		SDL_SyncWindow(window);
	}
}
static void VID_AdoptWindowSize (int modenum)
{
	int	drawable_w, drawable_h, is_fullscreen;
	float	scale;
	char	scaling[32] = "";

	is_fullscreen = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) ? 1 : 0;

	/* Use drawable pixel size for rendering dimensions.
	 * SDL3 HiDPI: logical size can differ from actual framebuffer size. */
	SDL_GetWindowSizeInPixels(window, &drawable_w, &drawable_h);
	WRWidth = vid_adopted_w = drawable_w;
	WRHeight = vid_adopted_h = drawable_h;

	/* Borderless uses the desktop size by design. For a window compare
	 * window coordinates, not the larger HiDPI framebuffer, to the request. */
	if (!is_fullscreen && !vid_config_fscr.integer)
	{
		int w, h;
		if (SDL_GetWindowSize (window, &w, &h) &&
		    (w != modelist[modenum].width || h != modelist[modenum].height))
			Con_SafePrintf ("WARNING: Requested window size %dx%d is unavailable. Using %dx%d.\n",
					modelist[modenum].width, modelist[modenum].height, w, h);
	}
	scale = SDL_GetWindowDisplayScale (window);
	if (scale > 0)
		q_snprintf (scaling, sizeof(scaling), "%.0f%% scaling, ", 100.0 * scale);

	// set vid_modenum properly and adjust other vars
	vid_modenum = modenum;
	modestate = (is_fullscreen) ? MS_FULLDIB : MS_WINDOWED;
	VID_WriteSizeCvars ();
	if (!is_fullscreen && vid_config_fscr.integer != 0)
		Cvar_SetValueQuick (&vid_config_fscr, 0);
	/* Report the rate we ended up on, not the one that was asked for.  The
	 * mode list carries no refresh rate, so SDL is the only source. */
	{
		const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode (SDL_GetDisplayForWindow (window));
		if (dm && dm->refresh_rate > 0.0f)
			Cvar_SetValueQuick (&vid_refreshrate, (float)(int)(dm->refresh_rate + 0.5f));
	}
	vid.width = vid.conwidth = WRWidth;
	vid.height = vid.conheight = WRHeight;
	VID_RecalcInterfaceSize ();

	// setup the effective console width
	VID_ConWidth(modenum);
	Con_Infof (GL, "\nVideo: %dx%d, %s%s\n", WRWidth, WRHeight, scaling, VID_DriverName ());
}
static void VID_SaveResize (void)
{
	qboolean	saved;
	int		m;

	if (!vid_saveresize.integer || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))
		return;
	vid_adopted_w = WRWidth;
	vid_adopted_h = WRHeight;
	saved = vid_internal_change;
	vid_internal_change = true;	/* nothing is pending a vid_restart */
	m = VID_ModeForSize (WRWidth, WRHeight);
	if (m >= 0)
	{
		vid_modenum = m;
		Cvar_SetValueQuick (&vid_mode, m);
	}
	Cvar_SetValueQuick (&vid_config_glx, WRWidth);
	Cvar_SetValueQuick (&vid_config_gly, WRHeight);
	vid_internal_change = saved;
}
static void VID_AdoptFullscreen (void)
{
	qboolean	fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
	qboolean	saved;

	modestate = fs ? MS_FULLDIB : MS_WINDOWED;
	if ((vid_config_fscr.integer != 0) == fs)
		return;
	Con_DPrintf ("Window %s fullscreen\n", fs ? "entered" : "left");
	saved = vid_internal_change;
	vid_internal_change = true;	/* what is running, not a pending request */
	Cvar_SetQuick (&vid_fullscreen, fs ? "1" : "0");
	vid_internal_change = saved;
}
static void VID_AdoptResize (void)
{
	int	dw = 0, dh = 0;

	vid.resized = false;
	if (!window || vid_modenum < 0 || in_mode_set)
		return;
	VID_AdoptFullscreen ();
	SDL_GetWindowSizeInPixels (window, &dw, &dh);
	if (dw <= 0 || dh <= 0)
		return;		/* minimised */
	if (dw == WRWidth && dh == WRHeight)
		return;
	Con_DPrintf ("Window resized: %dx%d -> %dx%d\n", WRWidth, WRHeight, dw, dh);
	WRWidth = dw;
	WRHeight = dh;
	vid.width = vid.conwidth = WRWidth;
	vid.height = vid.conheight = WRHeight;
	VID_RecalcInterfaceSize ();
	VID_SaveResize ();	/* first: it can move the mode the console tracks */
	VID_ConWidth (vid_modenum);
	vid.recalc_refdef = 1;
}
static qboolean VID_GLFallbackAllowed (void)
{
	return !vid_initialized && !vid_gpu_tried && gl_library == NULL;
}
static qboolean VID_SetMode (int modenum)
{
	in_mode_set = true;

	// setup the attributes — always 32bpp RGBA8 + D24S8
	SDL_GL_SetAttribute( SDL_GL_RED_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_GREEN_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_BLUE_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_ALPHA_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_DEPTH_SIZE, 24 );
	SDL_GL_SetAttribute( SDL_GL_STENCIL_SIZE, 8 );
	SDL_GL_SetAttribute( SDL_GL_DOUBLEBUFFER, 1 );

#ifdef USE_GLES
	/* WebGL2 = OpenGL ES 3.0 */
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_MAJOR_VERSION, 3 );
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_MINOR_VERSION, 0 );
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES );
#else
	/* request OpenGL 4.3 compatibility profile — still have some
	 * legacy GL state/enum usage that doesn't work in core profile */
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_MAJOR_VERSION, 4 );
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_MINOR_VERSION, 3 );
	SDL_GL_SetAttribute( SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY );
#endif

	/* Window MSAA is intentionally NOT requested: a multisampled default
	 * framebuffer mis-rendered translucent surfaces (the "glass" screen-door,
	 * uhexen2-zroc).  This says nothing about vid_config_fsaa -- the world
	 * renders into the scene FBO, and PP_CreateFBO allocates that one
	 * multisampled from the cvar, resolving OIT per-sample.  Do NOT copy this
	 * 0 back into vid_config_fsaa; that was uhexen2-eh1c. */
	multisample = 0;

	VID_ReportRequest (modenum);

	// SDL3: SDL_CreateWindow no longer takes x,y position params
	{
		Uint32 wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifdef USE_SDL_GPU
		/* SDL_ClaimWindowForGPUDevice wants a window no GL owns. */
		if (vid_gpu_try)
			wflags &= ~SDL_WINDOW_OPENGL;
#endif
		if (vid_borderless.integer && vid_config_fscr.integer == 0)
			wflags |= SDL_WINDOW_BORDERLESS;
#ifndef __EMSCRIPTEN__
		/* Ironwail's, fullscreen or not, so a window alt-entered back out of
		 * fullscreen can still be dragged.  Not in the browser: SDL would size
		 * a resizable canvas to the page itself, and Hexenwail_ResizeCanvas
		 * owns that. */
		wflags |= SDL_WINDOW_RESIZABLE;
#endif
		window = SDL_CreateWindow("",
					  modelist[modenum].width, modelist[modenum].height,
					  wflags);
	}

	if (!window)
	{
		if (!multisample)
			Sys_Error ("Couldn't set video mode: %s", SDL_GetError());
		else
		{
			Uint32 rflags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifndef __EMSCRIPTEN__
			rflags |= SDL_WINDOW_RESIZABLE;
#endif

			Con_SafePrintf ("multisample window failed\n");
			multisample = 0;
			SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
			SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, multisample);
#ifdef USE_SDL_GPU
			if (vid_gpu_try)	/* as above: a window no GL owns */
				rflags &= ~SDL_WINDOW_OPENGL;
#endif
			window = SDL_CreateWindow("",
						  modelist[modenum].width, modelist[modenum].height, rflags);
			if (!window)
				Sys_Error ("Couldn't set video mode: %s", SDL_GetError());
		}
	}

#ifndef __EMSCRIPTEN__
	/* Ironwail's floor, so a drag cannot collapse the 2D canvases. */
	SDL_SetWindowMinimumSize (window, 320, 240);
#endif

	// Restore saved window position, or center on first run
	if (vid_config_fscr.integer == 0 && vid_window_x.integer >= 0 && vid_window_y.integer >= 0)
		SDL_SetWindowPosition(window, vid_window_x.integer, vid_window_y.integer);
	else
		SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);

	VID_ApplyFullscreen (modenum);

#ifdef USE_SDL_GPU
	if (vid_gpu_try)
	{
		vid_gpu_try = false;	/* one attempt per process: restart-only (#340) */
		vid_gpu_tried = true;
		if (!RG_CreateDevice(window, vid_vsync.integer))
		{
#ifdef RG_ONLY
			/* macOS has no GL renderer to fall back to (CMakeLists.txt's
			 * APPLE arm): the console above says why the device would not
			 * start. */
			Sys_Error ("SDL_GPU (Metal) could not start, and this build has no other renderer; "
				   "the console log says why");
#endif
			/* GL already failed: going back to it would only loop. */
			if (vid_gl_refused[0])
				Sys_Error ("OpenGL could not start: %s.\n"
					   "SDL_GPU could not start either; the log says why.\n"
					   "Check your graphics driver.\n"
					   "Include qconsole.log (-condebug) in your report.",
					   vid_gl_refused);
			/* Not fatal: the GL renderer is the shipping one, so a box
			 * without a usable SDL_GPU device still plays. */
			Con_SafePrintf ("SDL_GPU unavailable, falling back to OpenGL\n");
			SDL_DestroyWindow(window);
			window = NULL;
#ifdef GL_DLSYM
			if (!GL_OpenLibrary(gl_library))
				Sys_Error ("Unable to load GL library %s", (gl_library != NULL) ? gl_library : SDL_GetError());
#endif
			in_mode_set = false;
			return VID_SetMode (modenum);
		}
	}
	if (!R_GPU())
#endif
	{
	glcontext = SDL_GL_CreateContext(window);
#ifdef USE_SDL_GPU
	if (VID_GLFallbackAllowed () && VID_GLUnusable (vid_gl_refused, sizeof(vid_gl_refused)))
	{
		/* The game still starts where SDL_GPU can draw it (#833). */
		Con_SafePrintf ("OpenGL cannot start: %s; trying SDL_GPU\n", vid_gl_refused);
		if (glcontext)
			SDL_GL_DestroyContext (glcontext);
		glcontext = NULL;
		SDL_DestroyWindow (window);
		window = NULL;
		vid_gpu_try = true;
		in_mode_set = false;
		return VID_SetMode (modenum);
	}
#endif
	if (!glcontext)
	{
		SDL_DestroyWindow(window);
		window = NULL;
		Sys_Error ("Couldn't create gl context: %s", SDL_GetError());
	}
	}

	VID_SetIcon();
	VID_SetWindowTitle (NULL);

	VID_ApplyVSync();

	VID_AdoptWindowSize (modenum);

	if (multisample)
	{
		SDL_GL_GetAttribute(SDL_GL_MULTISAMPLESAMPLES, &multisample);
		Con_Diagf (GL, "Window MSAA samples: %d\n", multisample);
	}

	IN_HideMouse ();

	in_mode_set = false;

	return true;
}
static void VID_ChangeVideoMode_GPU (int newmode)
{
	if (!window)
		return;
	if (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN)
	{
		/* a size is a windowed size; fullscreen is re-entered below */
		SDL_SetWindowFullscreen(window, false);
		SDL_SyncWindow(window);
	}
	VID_ReportRequest (newmode);
	SDL_SetWindowSize(window, modelist[newmode].width, modelist[newmode].height);
	SDL_SyncWindow(window);
	VID_ApplyFullscreen (newmode);
	VID_AdoptWindowSize (newmode);
	vid.recalc_refdef = 1;
}
static void VID_Restart_f (void)
{
	int	newmode;

	if (vid_locked)
	{
		Con_Printf ("Video settings are locked; \"vid_unlock\" to apply them\n");
		return;
	}

	/* vid_width / vid_height are the request; vid_mode is the mode-list
	 * index that satisfies it.  Keep the index when it already does, so the
	 * Display menu (which picks an index, and whose vid_mode write has
	 * already updated the size through VID_ModeCvar_f) lands exactly where
	 * it meant to, while a console `vid_width 1280` still resolves.  Written
	 * in either order the later one wins, because whichever is set second
	 * puts the two out of agreement.
	 *
	 * The one case this cannot see is `vid_mode N` where N is the mode
	 * already running: Cvar_SetQuick returns without calling the callback
	 * when a set changes nothing, so there is no write to notice, and a size
	 * typed earlier still wins.  Retyping the current mode index asks for
	 * nothing, so that is a fair reading, but it is not the obvious one. */
	newmode = vid_mode.integer;
	if (newmode < 0 || newmode >= *nummodes ||
	    modelist[newmode].width != vid_width.integer ||
	    modelist[newmode].height != vid_height.integer)
	{
		newmode = VID_ModeForSize (vid_width.integer, vid_height.integer);
		if (newmode < 0)
		{
			Con_Printf ("%d x %d is not a valid mode\n",
				    vid_width.integer, vid_height.integer);
			Cvar_SetValueQuick (&vid_mode, vid_modenum);
			VID_SyncCvars ();
			return;
		}
		Cvar_SetValueQuick (&vid_mode, newmode);
	}

	Con_Printf ("Re-initializing video:\n");
#ifdef USE_SDL_GPU
	if (R_GPU())
		VID_ChangeVideoMode_GPU (newmode);
	else
#endif
	VID_ChangeVideoMode (newmode);
	VID_SyncCvars ();
}
static void VID_Test_f (void)
{
	int	old_mode, old_width, old_height, old_fscr;

	if (vid_locked)
	{
		Con_Printf ("Video settings are locked; \"vid_unlock\" to apply them\n");
		return;
	}

	/* Before the restart, not after it.  vid_restart happily restarts into
	 * the mode already running, so without this `vid_test` on its own would
	 * tear the GL context down and build it back up to ask the player
	 * whether they like a change nobody made. */
	if (!vid_changed)
	{
		Con_Printf ("no pending video mode change to test\n");
		return;
	}

	/* What is RUNNING, not what was requested.  vid_width and vid_height
	 * already hold the request by the time this is called -- that is the
	 * whole point of the command -- so reading them here would "revert" to
	 * the very mode being tested.  The mode list is the only honest source,
	 * and vid_config_fscr has to come from here too because VID_SetMode
	 * rewrites it when SDL declines the fullscreen it was asked for. */
	old_mode = vid_modenum;
	old_width = modelist[vid_modenum].width;
	old_height = modelist[vid_modenum].height;
	old_fscr = vid_config_fscr.integer;

	VID_Restart_f ();

	/* Nothing moved after all -- an invalid size, say.  Asking the player to
	 * confirm a change that did not happen is a prompt they cannot answer
	 * wrongly and should not see. */
	if (vid_config_fscr.integer == old_fscr &&
	    modelist[vid_modenum].width == old_width &&
	    modelist[vid_modenum].height == old_height)
		return;

	/* The only caller of SCR_ModalMessage outside the menus.  Where the target
	 * cannot deliver a keypress mid-frame this answers no at once rather than
	 * waiting out the five seconds, so the mode is reverted and the prompt is
	 * never drawn -- the safe outcome, and the only one reachable there, since
	 * VID_Restart_f cannot change a mode in the first place. */
	if (SCR_ModalMessage ("Keep this video mode?\n(y/n -- reverting in 5 seconds)\n", 5.0f))
		return;

	Con_Printf ("Reverting to %d x %d\n", old_width, old_height);
	Cvar_SetValueQuick (&vid_config_fscr, old_fscr);
	/* vid_mode first, then the size.  Restoring the index alone is not
	 * enough: VID_ModeForSize reuses ONE slot for sizes the display never
	 * advertised, so the index can be unchanged while the entry under it now
	 * describes the mode being reverted away from.  Setting the size after
	 * lets VID_Restart_f notice the disagreement and resolve it properly. */
	Cvar_SetValueQuick (&vid_mode, old_mode);
	Cvar_SetValueQuick (&vid_width, old_width);
	Cvar_SetValueQuick (&vid_height, old_height);
	VID_Restart_f ();
}
static int sort_modes (const void *arg1, const void *arg2)
{
	const vmode_t *a1, *a2;
	a1 = (vmode_t *) arg1;
	a2 = (vmode_t *) arg2;

#if 0
	/* low to high bpp ? */
	if (a1->bpp != a2->bpp)
		return a1->bpp - a2->bpp;
#endif
	/* lowres to highres */
	if (a1->width == a2->width)
		return a1->height - a2->height;
	return a1->width - a2->width;
}

static void VID_PrepareModes (void)
{
	int	i, j, k;
	qboolean	not_multiple;

	num_fmodes = 0;
	num_wmodes = 0;

	// Add the standart 4:3 modes to the windowed modes list
	// In an unlikely case that we receive no fullscreen modes,
	// this will be our modes list (kind of...)
	for (i = 0; i < (int)MAX_STDMODES; i++)
	{
		wmodelist[num_wmodes].width = std_modes[i].width;
		wmodelist[num_wmodes].height = std_modes[i].height;
		wmodelist[num_wmodes].halfscreen = 0;
		wmodelist[num_wmodes].fullscreen = 0;
		wmodelist[num_wmodes].bpp = 32;
		q_snprintf (wmodelist[num_wmodes].modedesc, MAX_DESC,
				"%d x %d", std_modes[i].width, std_modes[i].height);
		num_wmodes++;
	}

	// Build fullscreen mode list from SDL3 display mode enumeration
	{
		SDL_DisplayID	*displays;
		int		num_displays = 0;

		displays = SDL_GetDisplays(&num_displays);
		if (displays)
		{
			for (i = 0; i < num_displays; i++)
			{
				int			mode_count = 0;
				SDL_DisplayMode		**modes;

				modes = SDL_GetFullscreenDisplayModes(displays[i], &mode_count);
				if (!modes) continue;

				for (j = 0; j < mode_count && num_fmodes < MAX_MODE_LIST; j++)
				{
					const SDL_DisplayMode *mode = modes[j];

					// avoid multiple listings of the same dimension
					not_multiple = true;
					for (k = 0; k < num_fmodes; ++k)
					{
						if (fmodelist[k].width == mode->w && fmodelist[k].height == mode->h)
						{
							not_multiple = false;
							break;
						}
					}

					// avoid resolutions < 320x240
					if (not_multiple && mode->w >= MIN_WIDTH && mode->h >= MIN_HEIGHT)
					{
						fmodelist[num_fmodes].width = mode->w;
						fmodelist[num_fmodes].height = mode->h;
						fmodelist[num_fmodes].halfscreen = 0;
						fmodelist[num_fmodes].fullscreen = 1;
						fmodelist[num_fmodes].bpp = 32;
						q_snprintf (fmodelist[num_fmodes].modedesc, MAX_DESC, "%d x %d", mode->w, mode->h);
						num_fmodes++;
					}
				}
				SDL_free(modes);
			}
			SDL_free(displays);
		}
	}

	if (!num_fmodes)
	{
		Con_Diagf (GL, "Fullscreen modes: none reported\n");
		modelist = wmodelist;
		nummodes = &num_wmodes;
		/* SDL's offscreen driver has no display at all, so it lists no
		 * modes, and its surface is whatever size the window is created
		 * at.  There is no desktop to fit inside: keep every standard
		 * windowed size and let -width/-height (or vid_width) ask for any
		 * size up to OFFSCREEN_MAX_SIZE, instead of capping a headless run
		 * at 640x480 unless -force is given.  A real display that reports
		 * no modes is unknown territory and keeps the 640x480 cap. */
		if (SDL_GetCurrentVideoDriver () &&
		    !strcmp (SDL_GetCurrentVideoDriver (), "offscreen"))
		{
			vid_maxwidth = vid_maxheight = OFFSCREEN_MAX_SIZE;
			Con_Diagf (GL, "Maximum offscreen size: %dx%d\n", vid_maxwidth, vid_maxheight);
		}
		else
			num_wmodes = RES_640X480 + 1;
		vid_default = RES_640X480;
		Cvar_SetValueQuick (&vid_config_glx, modelist[vid_default].width);
		Cvar_SetValueQuick (&vid_config_gly, modelist[vid_default].height);
		return;
	}

	// At his point, we have a list of valid fullscreen modes:
	// Let's bind to it and use it for windowed modes, as well.
	// The only downside is that if SDL doesn't report any low
	// resolutions to us, we shall not have any for windowed
	// rendering where they would be perfectly legitimate...
	// Since our fullscreen/windowed toggling is instant and
	// doesn't require a vid_restart, switching lists won't be
	// feasible, either. The -width/-height commandline args
	// remain as the user's trusty old friends here.
	nummodes = &num_fmodes;
	modelist = fmodelist;

	// SDL versions older than 1.2.8 have sorting problems
	if (num_fmodes > 1)
		qsort(fmodelist, num_fmodes, sizeof fmodelist[0], sort_modes);

	vid_maxwidth = fmodelist[num_fmodes-1].width;
	vid_maxheight = fmodelist[num_fmodes-1].height;

	// find the 640x480 default resolution. this shouldn't fail
	// at all (for any adapter suporting the VGA/XGA legacy).
	for (i = 0; i < num_fmodes; i++)
	{
		if (fmodelist[i].width == 640 && fmodelist[i].height == 480)
		{
			vid_default = i;
			break;
		}
	}

	if (vid_default < 0)
	{
		// No 640x480? Unexpected, at least today..
		// Easiest thing is to set the default mode
		// as the highest reported one.
		Con_Diagf (GL, "640x480 not listed. Default video mode: %dx%d\n", vid_maxwidth, vid_maxheight);
		vid_default = num_fmodes-1;
	}

	// limit the windowed (standart) modes list to desktop dimensions
	for (i = 0; i < num_wmodes; i++)
	{
		if (wmodelist[i].width > vid_maxwidth || wmodelist[i].height > vid_maxheight)
			break;
	}
	if (i < num_wmodes)
		num_wmodes = i;

	Cvar_SetValueQuick (&vid_config_glx, modelist[vid_default].width);
	Cvar_SetValueQuick (&vid_config_gly, modelist[vid_default].height);
}
#ifndef __EMSCRIPTEN__
/* Apply the selected windowed/borderless mode in place. Only Alt+Enter
 * derives its target by inverting the window's current state. */
static void VID_ApplyWindowMode (void)
{
	qboolean toggled;

	S_ClearBuffer ();

	if (vid_menu_fs == 1)	/* borderless */
	{
		toggled = SDL_SetWindowFullscreenMode(window, NULL) &&
			SDL_SetWindowFullscreen(window, true);
	}
	else	/* windowed */
	{
		toggled = SDL_SetWindowFullscreen(window, false);
	}

	if (toggled)
	{
		int dw, dh;
		qboolean saved = vid_internal_change;
		SDL_SyncWindow(window);

		if (vid_menu_fs == 0)
		{
			SDL_SetWindowSize(window, modelist[vid_modenum].width,
						 modelist[vid_modenum].height);
			SDL_SyncWindow(window);
		}

		SDL_GetWindowSizeInPixels(window, &dw, &dh);
		WRWidth = vid_adopted_w = dw;
		WRHeight = vid_adopted_h = dh;
		vid.width = vid.conwidth = WRWidth;
		vid.height = vid.conheight = WRHeight;
		VID_RecalcInterfaceSize ();
		/* This change is already live; don't arm vid_test or print a
		 * reminder that it still needs vid_restart. */
		vid_internal_change = true;
		VID_WriteSizeCvars ();
		Cvar_SetValueQuick(&vid_config_fscr, vid_menu_fs);
		vid_internal_change = saved;
		modestate = (vid_menu_fs > 0) ? MS_FULLDIB : MS_WINDOWED;
		vid.recalc_refdef = 1;
		glViewport_fp(0, 0, WRWidth, WRHeight);

		/* Toggled from the Display menu: the pointer stays with whoever
		 * holds it there, captured or free, in either window mode.  This
		 * used to capture on the way to fullscreen whenever the menu flag
		 * was set, which killed the menu's hover (#91). */
		if (Key_GetDest () & key_menu)
			IN_MenuPointerFollowDest ();
	}
	else
	{
		Con_Printf ("SDL_SetWindowFullscreen failed\n");
	}
}
#endif

/*
================
VID_ToggleFullscreen
Handles switching between fullscreen/windowed modes
and brings the mouse to a proper state afterwards
================
*/
void VID_ToggleFullscreen (void)
{
	if (!window) return;
#ifdef __EMSCRIPTEN__
	/* The page owns fullscreen (see VID_SetMode); ask it, rather than have
	 * SDL fill the document.  A toggle of the page's real state, not a set
	 * from vid_menu_fs: Alt+Enter arrives here without touching it, and the
	 * browser's own Esc leaves fullscreen without telling the engine.
	 * web/app.js defines the hook. */
	EM_ASM({
		if (Module.hexenwailToggleFullscreen)
			Module.hexenwailToggleFullscreen();
	});
#else
	/* Alt+Enter doesn't step the menu first. Never apply a stale staged
	 * exclusive choice as if it were an instant windowed switch. */
	vid_menu_fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) ? 0 : 1;
	VID_ApplyWindowMode ();
#endif
}
// Aspect ratio filter for the video menu
typedef struct {
	const char	*name;
	int		num;	// numerator (0 = "All", no filter)
	int		den;	// denominator
} aspect_t;

static const aspect_t vid_aspects[] = {
	{ "All",	0,	0  },
	{ "4:3",	4,	3  },
	{ "5:4",	5,	4  },
	{ "16:9",	16,	9  },
	{ "16:10",	16,	10 },
	{ "21:9",	21,	9  },
	{ "32:9",	32,	9  },
};
#define NUM_ASPECTS	(int)(sizeof(vid_aspects) / sizeof(vid_aspects[0]))

static int	vid_menu_aspect;	// index into vid_aspects[]

static qboolean VID_ModeMatchesAspect (int mode_idx)
{
	int w, h, aspect_num, aspect_den;

	if (vid_menu_aspect == 0)	// "All"
		return true;

	w = modelist[mode_idx].width;
	h = modelist[mode_idx].height;
	aspect_num = vid_aspects[vid_menu_aspect].num;
	aspect_den = vid_aspects[vid_menu_aspect].den;

	// Cross-multiply to avoid floating point: w/h == num/den
	// Use a small tolerance: abs(w*den - h*num) <= h
	// This allows ~1 pixel of rounding per scanline
	return (abs(w * aspect_den - h * aspect_num) <= h);
}

// Find the next mode matching the current aspect ratio in the given direction.
// Returns -1 if no matching mode exists.
static int VID_FindNextFilteredMode (int from, int dir)
{
	int i = from + dir;

	while (i >= 0 && i < *nummodes)
	{
		if (VID_ModeMatchesAspect(i))
			return i;
		i += dir;
	}
	return -1;
}

// Snap vid_menunum to nearest matching mode when aspect filter changes
static void VID_SnapToFilteredMode (void)
{
	int lo, hi;

	if (vid_menu_aspect == 0)
		return;	// "All" — keep current selection

	if (VID_ModeMatchesAspect(vid_menunum))
		return;	// already matches

	// Search outward from current position
	lo = VID_FindNextFilteredMode(vid_menunum, -1);
	hi = VID_FindNextFilteredMode(vid_menunum, +1);

	if (hi >= 0)
		vid_menunum = hi;
	else if (lo >= 0)
		vid_menunum = lo;
	// else: no modes match this aspect, keep current
}
void VID_MenuInit (void)
{
	vid_menunum = vid_modenum;
	vid_menu_fs = vid_config_fscr.integer;
	vid_menu_aspect = 0;
	vid_menu_fsaa = vid_config_fsaa.integer;
}

qboolean VID_MenuWindowModePending (void)
{
	/* A successful live toggle writes the mode back immediately. Any
	 * remaining difference, including a refused SDL toggle, needs Apply. */
	return vid_menu_fs != vid_config_fscr.integer;
}

qboolean VID_MenuNeedApply (void)
{
	return VID_MenuWindowModePending () || vid_menunum != vid_modenum ||
		vid_menu_fsaa != vid_config_fsaa.integer;
}

void VID_MenuApply (void)
{
	if (!vid_locked)
	{
		qboolean saved = vid_internal_change;
		vid_internal_change = true;	/* restarting now, not a pending request */
		Cvar_SetValueQuick (&vid_mode, vid_menunum);
		Cvar_SetValueQuick (&vid_config_fscr, vid_menu_fs);
		Cvar_SetValueQuick (&vid_config_fsaa, vid_menu_fsaa);
		vid_internal_change = saved;
	}
	VID_Restart_f ();
}

void VID_MenuReset (void)
{
	vid_menu_fs = vid_config_fscr.integer;
	vid_menunum = vid_modenum;
	vid_menu_fsaa = vid_config_fsaa.integer;
}
#ifndef __EMSCRIPTEN__
/* Only a direct step between live windowed and borderless modes can
 * toggle in place. Cycling through exclusive must not switch a window
 * whose current mode is different from the previous menu selection. */
static qboolean VID_MenuStepWindowMode (int dir)
{
	qboolean direct = !VID_MenuWindowModePending () && vid_menu_fs != 2;

	vid_menu_fs += dir;
	if (vid_menu_fs < 0) vid_menu_fs = 2;
	if (vid_menu_fs > 2) vid_menu_fs = 0;
	if (!direct || vid_menu_fs == 2 || !window)
		return false;

	/* A console change can stage vid_config_fscr without a restart. If
	 * the new selection is already live, just bring the cvars back in
	 * sync; don't resize a window the player may have dragged. */
	VID_AdoptFullscreen ();
	return vid_config_fscr.integer != 2 && VID_MenuWindowModePending ();
}
#endif

void VID_MenuAdjustWindowMode (int dir)
{
#ifdef __EMSCRIPTEN__
	/* The browser only offers the page's fullscreen toggle, never an
	 * exclusive mode that a video restart could apply. */
	(void)dir;
	VID_ToggleFullscreen ();
#else
	if (VID_MenuStepWindowMode (dir))
		VID_ApplyWindowMode ();
#endif
}

void VID_MenuAdjustAspect (int dir)
{
	vid_menu_aspect += dir;
	if (vid_menu_aspect < 0)
		vid_menu_aspect = NUM_ASPECTS - 1;
	if (vid_menu_aspect >= NUM_ASPECTS)
		vid_menu_aspect = 0;
	VID_SnapToFilteredMode();
}

void VID_MenuAdjustResolution (int dir)
{
	int next = VID_FindNextFilteredMode(vid_menunum, dir);
	if (next >= 0)
		vid_menunum = next;
}

/* Standard MSAA steps. Filtered against GL_MAX_SAMPLES at runtime so the
 * menu cycle only exposes counts the driver can actually allocate. */
static const int msaa_steps[] = { 0, 2, 4, 8, 16, 32 };
#define NUM_MSAA_STEPS	(int)(sizeof(msaa_steps) / sizeof(msaa_steps[0]))

void VID_MenuAdjustMultisample (int dir)
{
	int i, cur, max_step;

	if (!sdl_has_multisample)
		return;

	/* clamp the upper bound by what the GL implementation reports */
	max_step = 0;
	for (i = 0; i < NUM_MSAA_STEPS; i++)
	{
		if (msaa_steps[i] <= gl_max_samples)
			max_step = i;
	}

	/* find current step (snap up to next supported value if the pending count
	 * isn't on a canonical step — handles arbitrary cfg values) */
	cur = 0;
	for (i = 0; i <= max_step; i++)
	{
		if (msaa_steps[i] <= vid_menu_fsaa)
			cur = i;
	}

	cur += dir;
	if (cur < 0) cur = 0;
	if (cur > max_step) cur = max_step;

	vid_menu_fsaa = msaa_steps[cur];
}

void VID_MenuAdjustVSync (int dir)
{
	if (dir < 0)
	{
		if (vid_vsync.integer == 1) Cvar_SetQuick(&vid_vsync, "0");
		else if (vid_vsync.integer == 0) Cvar_SetQuick(&vid_vsync, "-1");
		else Cvar_SetQuick(&vid_vsync, "1");
	}
	else
	{
		if (vid_vsync.integer == 0) Cvar_SetQuick(&vid_vsync, "1");
		else if (vid_vsync.integer == 1) Cvar_SetQuick(&vid_vsync, "-1");
		else Cvar_SetQuick(&vid_vsync, "0");
	}
	VID_ApplyVSync();
}
static void Configure (void) { int width, height, i;
	// windowed mode is default
	// see if the user wants fullscreen
	if (COM_CheckParm("-fullscreen") || COM_CheckParm("-f"))
	{
		Cvar_SetQuick (&vid_config_fscr, "2");	/* exclusive fullscreen */
	}
	else if (COM_CheckParm("-borderless"))
	{
		Cvar_SetQuick (&vid_config_fscr, "1");
	}
	else if (COM_CheckParm("-window") || COM_CheckParm("-w"))
	{
		Cvar_SetQuick (&vid_config_fscr, "0");
	}

	if (vid_config_fscr.integer == 2 && !num_fmodes) // FIXME: see below, as well
		Sys_Error ("No fullscreen modes available at this color depth");

	width = vid_config_glx.integer;
	height = vid_config_gly.integer;

	/* Default to desktop resolution for fullscreen/borderless on first run (640x480 = no saved config) */
	if (vid_config_fscr.integer > 0 && width == 640 && height == 480)
	{
		const SDL_DisplayMode *dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
		if (dm)
		{
			width = dm->w;
			height = dm->h;
			Cvar_SetValueQuick (&vid_config_glx, width);
			Cvar_SetValueQuick (&vid_config_gly, height);
		}
	}

	if (vid_config_consize.integer != width)
		vid_conscale = true;

	// user is always right ...
	i = COM_CheckParm("-width");
	if (i && i < com_argc-1)
	{	// FIXME: this part doesn't know about a disaster case
		// like we aren't reported any fullscreen modes.
		width = atoi(com_argv[i+1]);

		i = COM_CheckParm("-height");
		if (i && i < com_argc-1)
			height = atoi(com_argv[i+1]);
		else	// proceed with 4/3 ratio
			height = 3 * width / 4;
	}

	// user requested a mode either from the config or from the
	// command line; VID_ModeForSize scans the list and, failing that,
	// appends a user mode -- the same rule vid_restart now goes through
	i = VID_ModeForSize (width, height);
	if (i >= 0)
	{
		Cvar_SetValueQuick (&vid_mode, i);
	}
	else
	{
		Con_SafePrintf ("WARNING: Requested video mode %dx%d is unavailable. Using %dx%d.\n",
				width, height, modelist[vid_mode.integer].width, modelist[vid_mode.integer].height);
		width = modelist[vid_mode.integer].width;
		height = modelist[vid_mode.integer].height;
	}

	if (!vid_conscale)
		VID_StoreConWidth (width);

	// This will display a bigger hud and readable fonts at high
	// resolutions. The fonts will be somewhat distorted, though
	i = COM_CheckParm("-conwidth");
	if (i != 0 && i < com_argc-1)
	{
		/* An explicit width on the command line is an explicit width: it
		 * goes into the same cvar the console spells scr_conwidth, and
		 * so takes scr_conscale out of the picture for this run.  A zero
		 * here now means what it means everywhere else -- unset. */
		vid_consize_recalc = true;
		Cvar_SetValueQuick (&vid_config_consize, atoi(com_argv[i + 1]));
		if (vid_config_consize.integer > 0)
			Cvar_SetValueQuick (&scr_conscale, 0);
		vid_consize_recalc = false;
	}
	i = VID_ResolveConWidth (width);
	if (i < MIN_WIDTH)	i = MIN_WIDTH;
	else if (i > width)	i = width;
	VID_StoreConWidth (i);
	if (i != width)
		vid_conscale = true;

	/* -fsaa overrides the archived sample count.  It feeds vid_config_fsaa,
	 * not `multisample`: the scene FBO is what gets multisampled now, and the
	 * window request stays at 0 regardless (see VID_SetMode). */
	i = COM_CheckParm ("-fsaa");
	if (i && i < com_argc-1)
		Cvar_SetValueQuick (&vid_config_fsaa, atoi(com_argv[i+1]));
}
