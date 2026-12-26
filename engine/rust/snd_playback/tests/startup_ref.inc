/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen pre-port oracle. Compiled only in this standalone differential. */
/*
 * snd_dma.c -- main control for any streaming sound output device
 *
 * Copyright (C) 1996-2001 Id Software, Inc.
 * Copyright (C) 2010-2011 O. Sezer <sezero@users.sourceforge.net>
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

int		desired_speed = SND_DEFAULT_SPEED;
int		desired_bits = 16;
int		desired_channels = 2;
const int	tryrates[] = { 44100, 48000, 22050, 11025, 96000, 24000, 16000, 8000 };
const int	MAX_TRYRATES = sizeof(tryrates)/sizeof(tryrates[0]);

/* The saved preference, not the temporary launcher override or the actual
 * negotiated rate (reported by soundinfo). Only applied at device open. */
cvar_t		snd_mixspeed = {"snd_mixspeed", STRINGIFY(SND_DEFAULT_SPEED), CVAR_ARCHIVE};

static int S_ParseMixSpeed (const char *value)
{
	char *end;
	long rate = strtol (value, &end, 10);
	if (*end || rate < 8000 || rate > 192000)
		return 0;
	return (int)rate;
}

static void S_ProcessCmdline (void)
{
	int		i, tmp;

	/* -sndspeed is limited to the historical list, -mixspeed accepts
	   arbitrary rates. Neither switch rewrites the saved preference. */
	desired_speed = snd_mixspeed.integer;
	tmp = COM_CheckParm("-sndspeed");
	if (tmp != 0 && tmp < com_argc - 1)
	{
		tmp = S_ParseMixSpeed (com_argv[tmp + 1]);
		for (i = 0; i < MAX_TRYRATES; i++)
		{
			if (tmp == tryrates[i])
			{
				desired_speed = tmp;
				break;
			}
		}
		if (i == MAX_TRYRATES)
			Con_Printf ("Unsupported -sndspeed, using %d Hz\n", desired_speed);
	}

	/* -mixspeed is Ironwail's spelling and takes any rate the device will
	   accept, not just one off the tryrates list.  It wins over -sndspeed
	   when both are given, being the explicit one. */
	tmp = COM_CheckParm("-mixspeed");
	if (tmp != 0 && tmp < com_argc - 1)
	{
		int rate = S_ParseMixSpeed (com_argv[tmp + 1]);
		if (rate)
			desired_speed = rate;
		else
			Con_Printf ("-mixspeed must be 8000..192000 Hz, using %d\n", desired_speed);
	}

	tmp = COM_CheckParm("-sndbits");
	if (tmp != 0 && tmp < com_argc - 1)
	{
		tmp = atoi(com_argv[tmp + 1]);
		if (tmp == 16 || tmp == 8)
			desired_bits = tmp;
	}

	/* 4.0 / 5.1 / 7.1 output, GitHub #22. -sndmono still wins. */
	tmp = COM_CheckParm("-sndchannels");
	if (tmp != 0 && tmp < com_argc - 1)
	{
		tmp = atoi(com_argv[tmp + 1]);
		if (SND_ValidChannelRequest (tmp))
			desired_channels = tmp;
		else
			Con_Printf ("-sndchannels %d not supported (2, 4, 6 or 8), using %d\n",
				    tmp, desired_channels);
	}

	tmp = COM_CheckParm("-sndmono");
	if (tmp != 0)
		desired_channels = 1;
}


/*
================
S_Startup
================
*/
void S_Startup (void)
{
	snd_driver_t	*driver;

	if (!snd_initialized)
		return;

	S_GetDriverList(&qsnd_driver);

	driver = qsnd_driver;
	while (driver)
	{
		if (driver->userpreferred)
		{
			qsnd_driver = driver;	/* don't try other available drivers upon failure */
			break;
		}
		driver = driver->next;
	}

	driver = qsnd_driver;
	while (driver)
	{
		sound_started = driver->Init(&sn);
		if (sound_started)
			break;
		if (driver->userpreferred)
			break;
		if (driver->snddrv_id == SNDDRV_ID_NULL)		/* ->next is NULL already */
			break;
		driver = driver->next;
	}

	if (!sound_started)
	{
		if (!driver || driver->snddrv_id != SNDDRV_ID_NULL)
			Con_Printf("Audio: could not start the sound driver\n");
		S_GetNullDriver(&qsnd_driver);	/* just in case. */
	}
	else
	{
		qsnd_driver = driver;	/* set the active driver */
		Con_Infof (SND, "Audio: %s Hz, %d-bit %s, %s\n", Con_Count (shm->speed),
			   shm->samplebits, SND_ChannelLayoutName (shm->channels),
			   qsnd_driver->snddrv_name);
		Con_Diagf (SND, "Audio buffer: %g KiB (%s frames)\n",
			   shm->samples * (shm->samplebits / 8) / 1024.0,
			   Con_Count (shm->samples / shm->channels));
	}
}
