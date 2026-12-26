/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen gl_vidsdl.c, see oracle.inc for full notices.
 * Copyright (C) 1996-1997 Id Software, Inc.
 * Copyright (C) 1997-1998 Raven Software Corp.
 * Copyright (C) 2004-2005 Steven Atkinson <stevenaaus@yahoo.com>
 * Copyright (C) 2005-2016 O.Sezer <sezero@users.sourceforge.net> */
#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE void Hexenwail_ResizeCanvas (int css_width, int css_height)
{
	int dw, dh;

	if (!window || css_width <= 0 || css_height <= 0)
		return;

	SDL_SetWindowSize(window, css_width, css_height);
	SDL_SyncWindow(window);
	SDL_GetWindowSizeInPixels(window, &dw, &dh);
	if (dw <= 0 || dh <= 0)
		return;

	if (WRWidth == dw && WRHeight == dh)
		return;

	WRWidth = vid_adopted_w = dw;
	WRHeight = vid_adopted_h = dh;
	vid.width = vid.conwidth = WRWidth;
	vid.height = vid.conheight = WRHeight;
	VID_RecalcInterfaceSize ();
	{
		/* The browser resized us; the player did not ask for anything, so
		 * do not tell them a vid_restart is pending. */
		qboolean saved = vid_internal_change;
		vid_internal_change = true;
		Cvar_SetValueQuick (&vid_config_glx, WRWidth);
		Cvar_SetValueQuick (&vid_config_gly, WRHeight);
		vid_internal_change = saved;
	}
	vid.recalc_refdef = 1;
	glViewport_fp(0, 0, WRWidth, WRHeight);
	Con_SafeDPrintf("[RENDERER] Canvas synchronized: CSS=%dx%d drawable=%dx%d\n",
		       css_width, css_height, WRWidth, WRHeight);
}
#endif
void VID_AutoConScale (void)
{
	float	scale;

	if (!vid_initialized || vid_modenum < 0)
		return;

	scale = (float)WRWidth / 640.0f;
	if ((float)WRHeight / 480.0f < scale)
		scale = (float)WRHeight / 480.0f;
	if (scale < 1.0f)
		scale = 1.0f;

	Cvar_SetValueQuick (&scr_conscale, scale);
}
static const char *VID_DriverName (void)
{
	const char *driver = SDL_GetCurrentVideoDriver ();

	if (!driver) return "(unknown)";
	if (!strcmp (driver, "wayland")) return "Wayland";
	if (!strcmp (driver, "x11")) return "X11";
	if (!strcmp (driver, "windows")) return "Windows";
	if (!strcmp (driver, "cocoa")) return "Cocoa";
	if (!strcmp (driver, "kmsdrm")) return "KMSDRM";
	return driver;
}
