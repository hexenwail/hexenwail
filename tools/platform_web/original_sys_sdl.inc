/* sys_sdl.c -- Shared system functions using SDL3
 *
 * Platform-independent implementations of system functions.
 * Platform-specific code (file I/O, console input, entry points)
 * remains in sys_unix.c and sys_win.c.
 *
 * Copyright (C) 2008-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#include "quakedef.h"
#include "sdl_inc.h"
#ifdef __EMSCRIPTEN__
/* Sys_MainLoop hands the frame to requestAnimationFrame.  Included here
 * rather than relied on transitively: the software-renderer web build never
 * pulls in glheader.h, which is where this used to arrive from. */
#include <emscripten/emscripten.h>
#endif

#include <time.h>
#if defined(PLATFORM_UNIX) && !defined(__EMSCRIPTEN__)
#include "sys_launcherenv.h"
#endif

#define PAUSE_SLEEP		50	/* sleep time on pause or minimization		*/
#define NOT_FOCUS_SLEEP		20	/* sleep time when not focus			*/

/*
================
Sys_DoubleTime
================
*/
double Sys_DoubleTime (void)
{
	return (double)SDL_GetTicksNS() / 1e9;
}

/*
================
Sys_Sleep
================
*/
void Sys_Sleep (unsigned long msecs)
{
	SDL_Delay ((Uint32)msecs);
}

/*
================
Sys_SendKeyEvents
================
*/
void Sys_SendKeyEvents (void)
{
	IN_SendKeyEvents();
}

/*
================
Sys_OpenURL

SDL_OpenURL, with the player's own environment for whatever it spawns:
xdg-open and the browser are host programs, and the nix launcher's GL
overrides (scripts/nix-gl-env.sh) would hand them a Mesa built for our glibc.
SDL forks from this thread and the child takes the environment as it is at
that moment, so the player's values are put back for the length of the call.
sys_launcherenv.h has the protocol; without the launcher this is SDL_OpenURL.
================
*/
void Sys_OpenURL (const char *url)
{
#if defined(PLATFORM_UNIX) && !defined(__EMSCRIPTEN__)
	launcherenv_t	env;

	LauncherEnv_Restore (&env);
#endif
	if (!SDL_OpenURL (url))
		Con_Printf ("Could not open %s: %s\n", url, SDL_GetError ());
#if defined(PLATFORM_UNIX) && !defined(__EMSCRIPTEN__)
	LauncherEnv_Reapply (&env);
#endif
}

/*
================
Sys_GetClipboardData
================
*/
#define MAX_CLIPBOARDTXT	MAXCMDLINE	/* 256 */
char *Sys_GetClipboardData (void)
{
	char *data = NULL;
	char *cliptext;

	cliptext = SDL_GetClipboardText();
	if (cliptext && cliptext[0])
	{
		size_t size = strlen(cliptext) + 1;
		size = q_min(MAX_CLIPBOARDTXT, size);
		data = (char *) Z_Malloc(size, Z_MAINZONE);
		q_strlcpy (data, cliptext, size);
	}
	SDL_free(cliptext);
	return data;
}

/*
================
Sys_DateTimeString
================
*/
char *Sys_DateTimeString (char *buf)
{
	static char strbuf[24];
	time_t t;
	struct tm *l;

	if (!buf) buf = strbuf;

	t = time(NULL);
	l = localtime(&t);
	strftime(buf, 20, "%m/%d/%Y %H:%M:%S", l);

	return buf;
}

/*
================
Sys_CheckSDL
================
*/
void Sys_CheckSDL (void)
{
	int sdl_ver = SDL_GetVersion();
	if (isDedicated)
		Sys_Printf ("SDL: %i.%i.%i\n", SDL_VERSIONNUM_MAJOR(sdl_ver),
				SDL_VERSIONNUM_MINOR(sdl_ver), SDL_VERSIONNUM_MICRO(sdl_ver));
	else
		Con_Diagf (SYS, "SDL: %i.%i.%i\n", SDL_VERSIONNUM_MAJOR(sdl_ver),
				SDL_VERSIONNUM_MINOR(sdl_ver), SDL_VERSIONNUM_MICRO(sdl_ver));
}

/*
================
Sys_SDLInit — call early from platform main()
================
*/
void Sys_SDLInit (void)
{
	/* The app id is the Flatpak/AppStream id and the .desktop file's basename.
	 * On Wayland SDL sends it as the xdg-toplevel app_id, which is how the
	 * compositor finds the window's icon and groups it with its launcher;
	 * on X11 it becomes WM_CLASS.  Must precede SDL_Init to reach the video
	 * backend. */
	SDL_SetAppMetadata("Hexenwail", HW_BASE_VERSION, "io.github.hexenwail.hexenwail");

	/* S_SDL_Init owns SDL_INIT_AUDIO. A missing driver must not prevent
	 * video startup, including when the user requested -nosound. */
	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
		Sys_Error("SDL failed to initialize: %s", SDL_GetError());
}

/*
================
Sys_SDLShutdown — registered via atexit()
================
*/
void Sys_SDLShutdown (void)
{
	SDL_Quit();
}

/*
================
Sys_MainLoop — shared client/server frame loop
================
*/
static double	mainloop_oldtime;

static void Sys_MainFrame (void)
{
	double	time, newtime;

	if (isDedicated)
	{
		newtime = Sys_DoubleTime ();
		time = newtime - mainloop_oldtime;

#ifndef __EMSCRIPTEN__
		while (time < sys_ticrate.value)
		{
			SDL_Delay (1);
			newtime = Sys_DoubleTime ();
			time = newtime - mainloop_oldtime;
		}
#endif

		Host_Frame (time);
		mainloop_oldtime = newtime;
	}
	else
	{
		qboolean focused, minimized;

		/* pump SDL events first so window flags are current */
		Sys_SendKeyEvents();

		focused = VID_HasMouseOrInputFocus();
		(void)focused; /* web still queries focus but never sleeps */
		minimized = VID_IsMinimized();

		/* yield the CPU when minimized or blocked — skip drawing */
		if (minimized || block_drawing)
		{
#ifndef __EMSCRIPTEN__
			SDL_Delay (PAUSE_SLEEP);
#endif
			scr_skipupdate = 1;
		}
#ifndef __EMSCRIPTEN__
		else if (!focused)
		{
			/* unfocused but visible — keep drawing, just throttle */
			SDL_Delay (NOT_FOCUS_SLEEP);
		}
#endif

		newtime = Sys_DoubleTime ();
		time = newtime - mainloop_oldtime;

		/* Clamp frame time after focus loss to prevent physics
		 * backlog — avoids sound accumulation on alt-tab */
		if (time > 0.5)
			time = 0.1;

#ifndef __EMSCRIPTEN__
		/* Frame rate limiting.
		 *
		 * When VSync is off, use host_maxfps as a software cap.
		 * When VSync is on, it should rate-limit frames to the
		 * display refresh. However, VSync can silently fail (driver
		 * thermal throttle, Windows compositor interference), causing
		 * uncapped frame rates and inconsistent frame pacing.
		 *
		 * Safety net: if VSync is on but frames are consistently
		 * too fast (>2x expected refresh), fall back to a software
		 * cap at ~500 FPS to prevent runaway CPU/GPU usage.
		 */
		{
			static int vsync_fast_frames;
			int vsync = VID_MenuGetVSync();
			double cap = 0;

			if (vsync == 0 && host_maxfps.value > 0)
			{
				cap = host_maxfps.value;
			}
			else if (vsync != 0)
			{
				/* Detect broken vsync: if 32 consecutive frames
				 * complete in under 2ms each, vsync isn't working */
				if (time < 0.002 && time > 0.0)
					vsync_fast_frames++;
				else
					vsync_fast_frames = 0;

				if (vsync_fast_frames > 32)
					cap = 500.0;	/* safety net */
			}

			if (cap > 0)
			{
				double mintime = 1.0 / cap;
				while (time < mintime)
				{
					/* Coarse sleep when >2ms remains, busy-wait
					 * for the last stretch. SDL_Delay(1) on Windows
					 * can sleep 10-15ms, destroying frame pacing. */
					double remaining = mintime - time;
					if (remaining > 0.002)
						SDL_Delay (1);
					newtime = Sys_DoubleTime ();
					time = newtime - mainloop_oldtime;
				}
			}
		}
#endif

		Host_Frame (time);

		mainloop_oldtime = newtime;
	}
}

void Sys_MainLoop (void)
{
	mainloop_oldtime = Sys_DoubleTime ();

#ifdef __EMSCRIPTEN__
	/* Emscripten: use requestAnimationFrame (fps=0), simulate infinite loop */
	emscripten_set_main_loop(Sys_MainFrame, 0, 1);
#else
	while (1)
		Sys_MainFrame();
#endif
}
