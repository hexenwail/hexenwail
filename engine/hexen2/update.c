/* update.c -- native client release notifications.
 * Copyright (C) 2026 Hexenwail contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "quakedef.h"
#include "sdl_inc.h"
#include "update.h"
#include "update_version.h"
#ifdef PLATFORM_WINDOWS
#include <windows.h>
#else
#include "sys_launcherenv.h"
#endif

/* Not a cvar or command: neither a mod's config nor server stufftext can
 * grant permission. Like quakepath.cfg, the choice spans all gamedirs. */
static char preference[MAX_OSPATH];
static qboolean enabled;
static const char *status;
static const char *available;
static SDL_Process *request;
static enum { CHECKING, DISCARD, RESTART } request_state;
static char reply[sizeof(UPDATE_REDIRECT) + 15];
static size_t used;
static Uint64 deadline;

/* One anonymous HEAD, no curlrc, shell, redirects or response body. Use the
 * OS curl by absolute path, never an executable found in the game folder.
 * The helper owns DNS and TLS; the game only polls a nonblocking SDL pipe. */
static SDL_Process *Update_Launch (void)
{
#ifdef PLATFORM_WINDOWS
	WCHAR systemdir[MAX_PATH];
	char curl[MAX_PATH * 3 + sizeof("\\curl.exe")];
	UINT len = GetSystemDirectoryW (systemdir, MAX_PATH);
	const char *sink = "NUL";
#else
	launcherenv_t env;
	const char *curl = UPDATE_CURL;
	const char *sink = "/dev/null";
#endif
	const char *args[] = {
		curl, "--disable", "--silent", "--head", "--proto", "=https",
		"--max-time", "7", "--connect-timeout", "3", "--user-agent", "Hexenwail",
		"--output", sink, "--write-out", "%{http_code} %{redirect_url}",
		UPDATE_RELEASES "latest", NULL
	};
	SDL_Process *p;

#ifdef PLATFORM_WINDOWS
	if (!len || len >= MAX_PATH || !WideCharToMultiByte (CP_UTF8, 0, systemdir,
			-1, curl, MAX_PATH * 3, NULL, NULL))
		return NULL;
	q_strlcat (curl, "\\curl.exe", sizeof(curl));
#else
	LauncherEnv_Restore (&env);
#endif
	p = SDL_CreateProcess (args, true);
#ifndef PLATFORM_WINDOWS
	LauncherEnv_Reapply (&env);
#endif
	return p;
}

static void Update_Start (void)
{
	/* An immediate off/on can arrive before the killed child is reaped. */
	if (request)
	{
		request_state = RESTART;
		status = "Checking GitHub...";
		return;
	}
	request_state = CHECKING;
	used = 0;
	deadline = SDL_GetTicks () + 10000;
	request = Update_Launch ();
	status = request ? "Checking GitHub..." : "Cannot start curl";
}

void Update_Init (void)
{
	int err = 0;
	FILE *f;

	FS_MakePath_BUF (FS_USERBASE, &err, preference, sizeof(preference), "updates.optin");
	if (err)
	{
		preference[0] = 0;
		return;
	}
	f = Sys_fopen (preference, "rb");
	if (!f)
		return;
	enabled = fgetc (f) == '1' && fgetc (f) == EOF && !ferror (f);
	fclose (f);
	if (enabled)
		Update_Start ();
}

/* Killing a helper doesn't synchronously reap it on Unix. Keep polling it
 * without blocking a frame, even if the player just switched checks off. */
static void Update_Cancel (void)
{
	if (request)
	{
		SDL_KillProcess (request, true);
		request_state = DISCARD;
	}
}

void Update_Shutdown (void)
{
	if (!request)
		return;
	if (!SDL_WaitProcess (request, false, NULL))
		SDL_KillProcess (request, true);
	SDL_DestroyProcess (request);
	request = NULL;
}

void Update_Toggle (void)
{
	if (enabled)
	{
		Update_Cancel ();
		available = NULL;
		enabled = false;
		status = Sys_unlink (preference) ? "Off now; cannot save preference" : NULL;
	}
	else
	{
		FILE *f = preference[0] ? Sys_fopen (preference, "wb") : NULL;
		int written = f && fputc ('1', f) == '1';
		if (!f || fclose (f) != 0 || !written)
		{
			status = "Cannot save preference";
			return;
		}
		enabled = true;
		Update_Start ();
	}
}

void Update_Poll (void)
{
	static const int installed[] = { HW_VERSION_MAJOR, HW_VERSION_MINOR, HW_VERSION_PATCH, HW_VERSION_REV };
	SDL_IOStream *out;
	int code;

	if (!request)
		return;
	out = SDL_GetProcessOutput (request);
	/* Check for exit before reading, so a completed reply cannot race the
	 * final read. Drain even while running: a huge Location can fill a pipe. */
	if (!SDL_WaitProcess (request, false, &code))
	{
		if (request_state != CHECKING)
			return;
		used += SDL_ReadIO (out, reply + used, sizeof(reply) - used);
		if (used < sizeof(reply) && SDL_GetTicks () < deadline)
			return;
		Update_Cancel ();
		status = "Check unavailable";
		return;
	}
	if (request_state == CHECKING && !code)
	{
		size_t n;
		do
		{
			n = SDL_ReadIO (out, reply + used, sizeof(reply) - used);
			used += n;
		} while (n && used < sizeof(reply));
	}
	SDL_DestroyProcess (request);
	request = NULL;
	if (request_state != CHECKING)
	{
		if (request_state == RESTART)
			Update_Start ();
		return;
	}
	status = "Check unavailable";
	if (code || used == sizeof(reply))
		return;
	reply[used] = 0;
	switch (Update_ParseReply (reply, used, installed))
	{
	case 0:
		status = "No newer stable release";
		break;
	case 1:
		available = reply + sizeof(UPDATE_REDIRECT) - 1;
		Con_Printf ("Hexenwail %s available. See Options > Release notes.\n", available);
		break;
	}
}

qboolean Update_Enabled (void)
{
	return enabled;
}

const char *Update_Available (void)
{
	return available;
}

const char *Update_Status (void)
{
	if (available)
		return va ("New stable release: %s", available);
	return status ? status : "Ask GitHub at startup. No installs.";
}

void Update_OpenReleases (void)
{
	Sys_OpenURL (UPDATE_RELEASES "latest");
}
