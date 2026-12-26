/*
 * Background music handling for Hexen II: Hammer of Thyrion (uHexen2)
 * Handles streaming music as raw sound samples and runs the midi driver
 *
 * Copyright (C) 1999-2005 Id Software, Inc.
 * Copyright (C) 2010-2018 O.Sezer <sezero@users.sourceforge.net>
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
 *
 */

#include "quakedef.h"
#include "q_ctype.h"
#include "snd_codec.h"
#include "snd_codeci.h"
#include "bgmusic.h"
#include "cdaudio.h"
#include "midi_drv.h"
#include "../rust/snd_music.h"

COMPILE_TIME_ASSERT(music_path, MAX_QPATH == 64);
COMPILE_TIME_ASSERT(music_stream_status, STREAM_NONE == -1 && STREAM_PAUSE == 1 && STREAM_PLAY == 2);

qboolean	bgmloop;
cvar_t		bgm_extmusic = {"bgm_extmusic", "1", CVAR_ARCHIVE};

static qboolean	no_extmusic= false;
/* An explicit music/music_stop in the startup script wins. Once the
 * startup stream has stopped it must not come back on returning to a menu. */
static int startup_music;

/* Set by BGM_PlayMapMusic around a lookup that has a fallback after it, so
 * the first source's "not found" lines drop to developer output and only the
 * last miss reaches the console.  BGM_Warn is the one place that reads it. */
static qboolean	bgm_quiet = false;

static void BGM_Warn (const char *fmt, ...) FUNC_PRINTF(1,2);
static void BGM_Warn (const char *fmt, ...)
{
	va_list		argptr;
	char		msg[MAX_QPATH + 128];

	va_start (argptr, fmt);
	q_vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);
	if (bgm_quiet)
		Con_DPrintf ("%s", msg);
	else
		Con_Printf ("%s", msg);
}

static midi_driver_t *midi_drivers = NULL;

/* In decreasing preference for equal search-path priorities. Native MIDI
 * gets the first attempt at a .mid file, then its streaming codec. */
static hw_music_handler_t wanted_handlers[] =
{
	{ CODECTYPE_VORBIS, -1, "ogg" },
	{ CODECTYPE_OPUS, -1, "opus" },
	{ CODECTYPE_MP3, -1, "mp3" },
	{ CODECTYPE_FLAC, -1, "flac" },
	{ CODECTYPE_WAV, -1, "wav" },
	{ CODECTYPE_MOD, -1, "it" },
	{ CODECTYPE_MOD, -1, "s3m" },
	{ CODECTYPE_MOD, -1, "xm" },
	{ CODECTYPE_MOD, -1, "mod" },
	{ CODECTYPE_UMX, -1, "umx" },
	{ CODECTYPE_FFMPEG, -1, "m4a" },
	{ CODECTYPE_FFMPEG, -1, "aac" },
	{ CODECTYPE_FFMPEG, -1, "ac3" },
	{ CODECTYPE_FFMPEG, -1, "wma" },
	{ MIDIDRIVER_MID, -1, "mid" },
	{ CODECTYPE_MID, -1, "mid" }
};
#define BGM_HANDLERS ((int)(sizeof(wanted_handlers) / sizeof(wanted_handlers[0])))
static int music_handlers;

/* only one of bgmstream and mid_handle is supposed to be
 * active, not both. */
static midi_handle_t midi_handle;
static snd_stream_t *bgmstream = NULL;

/* bgm_remap: maps a numeric CD track to a named music file.  Lets mappers
 * escape the 8-bit track ceiling and lets users override individual tracks
 * via the console.  Empty string = no remap, fall through to track%02d.<ext>. */
#define BGM_NUM_REMAPS 256
static char bgm_remap_names[BGM_NUM_REMAPS][32];

static void BGM_Play_f (void)
{
	bgm_quiet = false;	/* a typed command always reports a miss */
	if (Cmd_Argc() == 2) {
		BGM_Play (Cmd_Argv(1));
	}
	else {
		Con_Printf ("music <musicfile>\n");
	}
}

static void BGM_Pause_f (void)
{
	BGM_Pause ();
}

static void BGM_Resume_f (void)
{
	BGM_Resume ();
}

static void BGM_Loop_f (void)
{
	if (Cmd_Argc() == 2) {
		bgmloop = hw_bgm_loop (bgmloop, Cmd_Argv(1));
		if (bgmstream) bgmstream->loop = bgmloop;
	}

	if (developer.value >= 2)
	{
		if (bgmloop)
			Con_Printf("Music will be looped\n");
		else
			Con_Printf("Music will not be looped\n");
	}
}

static void BGM_Stop_f (void)
{
	BGM_Stop();
}

static void BGM_Jump_f (void)
{
	if (Cmd_Argc() != 2) {
		Con_Printf ("music_jump <ordernum>\n");
	}
	else if (bgmstream) {
		S_CodecJumpToOrder(bgmstream, atoi(Cmd_Argv(1)));
	}
}

static void BGM_Remap_f (void)
{
	int track, argc = Cmd_Argc();

	if (argc < 2)
	{
		Con_Printf("usage: bgm_remap <track> <name|->\n");
		Con_Printf("       bgm_remap reset    (clears all remaps)\n");
		Con_Printf("       bgm_remap list     (show active remaps)\n");
		return;
	}
	if (argc == 2)
	{
		const char *arg = Cmd_Argv(1);
		if (!q_strcasecmp(arg, "reset"))
		{
			memset(bgm_remap_names, 0, sizeof(bgm_remap_names));
			Con_Printf("bgm_remap: cleared\n");
		}
		else if (!q_strcasecmp(arg, "list"))
		{
			int i, count = 0;
			for (i = 0; i < BGM_NUM_REMAPS; i++)
			{
				if (bgm_remap_names[i][0])
				{
					Con_Printf("  %3d -> %s\n", i, bgm_remap_names[i]);
					count++;
				}
			}
			if (count == 0)
				Con_Printf("(no remaps)\n");
		}
		else
		{
			Con_Printf("bgm_remap: unknown subcommand '%s'\n", arg);
		}
		return;
	}
	track = atoi(Cmd_Argv(1));
	if (track < 0 || track >= BGM_NUM_REMAPS)
	{
		Con_Printf("bgm_remap: track must be 0-%d\n", BGM_NUM_REMAPS - 1);
		return;
	}
	if (!strcmp(Cmd_Argv(2), "-"))
	{
		bgm_remap_names[track][0] = '\0';
		Con_Printf("bgm_remap: %d cleared\n", track);
	}
	else
	{
		q_strlcpy(bgm_remap_names[track], Cmd_Argv(2), sizeof(bgm_remap_names[0]));
		Con_Printf("bgm_remap: %d -> %s\n", track, bgm_remap_names[track]);
	}
}

void BGM_RegisterMidiDRV (void *drv)
{
	midi_driver_t *driver = (midi_driver_t *) drv;
	driver->next = midi_drivers;
	midi_drivers = driver;
}

qboolean BGM_Init (void)
{
	int i;

	memset (&midi_handle, 0, sizeof(midi_handle_t));

	Cvar_RegisterVariable(&bgm_extmusic);
	Cmd_AddCommand("music", BGM_Play_f);
	Cmd_AddCommand("music_pause", BGM_Pause_f);
	Cmd_AddCommand("music_resume", BGM_Resume_f);
	Cmd_AddCommand("music_loop", BGM_Loop_f);
	Cmd_AddCommand("music_stop", BGM_Stop_f);
	Cmd_AddCommand("music_jump", BGM_Jump_f);
	Cmd_AddCommand("bgm_remap", BGM_Remap_f);

	if (COM_CheckParm("-noextmusic") != 0)
		no_extmusic = true;

	bgmloop = true;

	music_handlers = 0;
	for (i = 0; i < BGM_HANDLERS; i++)
	{
		hw_music_handler_t *h = &wanted_handlers[i];
		h->available = h->type == MIDIDRIVER_MID ? (midi_drivers ? 1 : -1)
							: S_CodecIsAvailable (h->type);
		if (h->available != -1)
			music_handlers++;
	}

	/* The active synth reports its own name and SoundFont. */
	if (!midi_drivers && S_CodecIsAvailable(CODECTYPE_MID) != 1 && shm)
	{
		if (COM_CheckParm("-nomidi"))
			Con_Diagf (SND, "MIDI: disabled (-nomidi)\n");
		else
			Con_Diagf (SND, "MIDI: no driver or codec available\n");
	}
	{
		char codecs[256];
		codecs[0] = '\0';
		for (i = 0; i < BGM_HANDLERS; i++)
		{
			size_t start;
			hw_music_handler_t *h = &wanted_handlers[i];
			if (h->type == MIDIDRIVER_MID || h->available != 1)
				continue;
			start = codecs[0] ? q_strlcat(codecs, ", ", sizeof(codecs)) : 0;
			if (q_strlcat(codecs, h->ext, sizeof(codecs)) >= sizeof(codecs))
				break;
			if (h->type == CODECTYPE_VORBIS || h->type == CODECTYPE_OPUS)
				codecs[start] = q_toupper(codecs[start]);
			else
				q_strupr(codecs + start);
		}
		Con_Diagf (SND, "Music formats: %s\n", codecs[0] ? codecs : "none");
	}
	if (no_extmusic)
		Con_Diagf (SND, "External music: disabled (-noextmusic)\n");

	return true;
}

void BGM_Shutdown (void)
{
	BGM_Stop();
/* sever our connections to
 * midi_drv and snd_codec */
	music_handlers = 0;
	midi_drivers = NULL;
}

static int BGM_Play_mididrv (const char *filename)
{
	midi_driver_t *drv = midi_drivers;
	while (drv)
	{
		if (drv->available)
		{
			midi_handle.handle = drv->mididrv_open (filename);
			if (midi_handle.handle != NULL)
			{
				BGM_MidiOpened (&midi_handle, drv);
				return 0;
			}
		}
		drv = drv->next;
	}
	return -1;
}

static qboolean BGM_Search (int kind, const char *name, int track, qboolean looping)
{
	hw_music_search_t s = {0};
	unsigned int id = 0;
	int action;

	s.kind = kind;
	s.track = track;
	s.external = !no_extmusic && bgm_extmusic.value;
	s.name = name;
	if (name)
	{
		s.extension = COM_FileGetExtension (name);
		if (*s.extension)
			s.kind = BGM_DIRECT;
	}
	if (s.kind == BGM_RIP || s.kind == BGM_PACK)
		s.portal = hw_bgm_portal (FS_GetPortalsPathID (), cls.state == ca_disconnected,
					cl.worldmodel ? cl.worldmodel->path_id : 0);
	if (s.kind == BGM_NAMED || s.kind == BGM_RIP)
		s.ndirs = FS_ListSearchSubdirs ("music", s.subdirs, 8);

	for (;;)
	{
		action = hw_bgm_search (&s, wanted_handlers, BGM_HANDLERS, id);
		if (action == BGM_PROBE)
		{
			if (s.kind == BGM_QUAKE)
				id = FS_FileExists (s.path, NULL);
			else if (!FS_FileExists (s.path, &id))
				id = 0;
			continue;
		}
		if (action != BGM_OPEN)
			break;
		if (s.kind == BGM_RIP)
			Con_DPrintf ("BGM: opening %s\n", s.path);
		if (s.type == MIDIDRIVER_MID)
		{
			if (BGM_Play_mididrv (s.path) != 0)
				continue;
		}
		else
		{
			bgmstream = S_CodecOpenStreamType (s.path, s.type, looping);
			if (!bgmstream)
			{
				if (s.kind == BGM_PACK || s.kind == BGM_MENU)
					Con_DPrintf ("BGM: couldn't decode %s\n", s.path);
				else if (s.kind == BGM_QUAKE || s.kind == BGM_RIP)
					BGM_Warn ("BGM: couldn't decode %s\n", s.path);
				continue;
			}
		}
		if (s.kind == BGM_QUAKE)
			Con_DPrintf ("BGM: playing Quake's %s\n", s.path);
		else if (s.kind != BGM_DIRECT)
			Con_DPrintf ("BGM: playing %s\n", s.path);
		return true;
	}

	if (action == BGM_UNHANDLED)
		BGM_Warn ("Unhandled extension for %s\n", name);
	else if (s.kind == BGM_DIRECT || s.kind == BGM_NAMED)
		BGM_Warn ("Couldn't handle music file %s\n", s.best ? s.path : name);
	else if (s.kind == BGM_QUAKE)
		BGM_Warn ("BGM: no Quake music file for track %d (music/track%02d.* in the Quake mode's folder or Quake's id1)\n", track, track);
	else if (s.kind == BGM_RIP && !s.best)
		BGM_Warn ("BGM: no music file for track %d (looked in music/ for track%02d.{ogg,mp3,flac,wav,...})\n", track, track);
	return false;
}

static qboolean BGM_PlayFile (const char *filename, int kind)
{
	if (kind == BGM_NAMED && !music_handlers)
		return false;
	BGM_Stop ();
	if (!music_handlers)
		return false;
	if (!filename || !*filename)
	{
		Con_DPrintf ("null music file name\n");
		return false;
	}
	return BGM_Search (kind, filename, 0, bgmloop);
}

qboolean BGM_Play (const char *filename)
{
	return BGM_PlayFile (filename, BGM_DIRECT);
}

qboolean BGM_PlayMIDIorMusic (const char *filename)
{
	return BGM_PlayFile (filename, BGM_NAMED);
}

void BGM_PlayStartupMusic (void)
{
	if (hw_bgm_startup (&startup_music, hw_bgm_mode (bgmtype.string),
			    !no_extmusic && bgm_extmusic.value, bgmvolume.value, 0)
	    && BGM_Search (BGM_MENU, NULL, 0, true))
	{
		bgmloop = true;
		startup_music = 1;
	}
}

static qboolean BGM_PlayTrack (byte track, qboolean looping, qboolean allow_disc, qboolean pack_only)
{
	int kind, quake;
	const char *remap = bgm_remap_names[track];

	BGM_Stop ();
	Con_DPrintf ("BGM: PlayCDtrack %d (loop=%d)\n", (int)track, (int)looping);
	bgmloop = looping;
	quake = cl.worldmodel && cl.worldmodel->path_id == 0 && FS_QuakeMode () != FS_QUAKE_NONE;
	for (;;)
	{
		kind = hw_bgm_track (quake, *remap, allow_disc, music_handlers,
				     !no_extmusic && bgm_extmusic.value, pack_only);
		switch (kind)
		{
		case BGM_REMAP:
			Con_DPrintf ("BGM: remap track %d -> %s\n", (int)track, remap);
			CDAudio_Stop ();
			return BGM_PlayMIDIorMusic (remap);
		case BGM_DISC:
			if (CDAudio_Play (track, looping) == 0)
				return true;
			if (!quake)
				Con_DPrintf ("BGM: CD audio failed, trying file fallback\n");
			allow_disc = false;
			break;
		case BGM_NO_HANDLERS:
			BGM_Warn ("BGM: no music handlers registered\n");
			return false;
		case BGM_DISABLED:
			BGM_Warn ("BGM: external music disabled (bgm_extmusic=%g, no_extmusic=%d)\n",
				  bgm_extmusic.value, (int)no_extmusic);
			return false;
		case BGM_SKIP:
			return false;
		default:
			return BGM_Search (kind, NULL, track, looping);
		}
	}
}

qboolean BGM_PlayCDtrack (byte track, qboolean looping)
{
	return BGM_PlayTrack (track, looping, true, false);
}

/*
 * BGM_PlayMapMusic
 *
 * A map names its music twice: a MIDI name (worldspawn "MIDI", sent as
 * svc_midi_name) and a CD track (worldspawn "CD", sent as svc_cdtrack).  Music
 * Type picks which one goes first, and the other is the fallback, so a mod
 * that ships only one kind still plays under either type (#819):
 *
 *   ALL CODECS / MIDI ONLY: music/<name>.<ext> or midi/<name>.mid, then the
 *	CD track's bgm_remap or music/trackNN.<ext> rip.  The disc itself is
 *	not tried; it plays only under CD ONLY.  MIDI ONLY's bgm_extmusic 0
 *	still keeps every streamed file out, rips included.
 *   CD ONLY: the disc, bgm_remap or music/trackNN.<ext>, then the named
 *	music.  Storm Over Thyrion ships named oggs only, so a saved CD ONLY
 *	was silent there.
 *   MUSIC PACK: remap or campaign-specific Ogg/MP3, then named music.
 *   None: stops both.
 *
 * A miss is reported once, after the last source, so a fallback that plays
 * leaves no "Couldn't handle" line behind it.
 */
void BGM_PlayMapMusic (const char *midi_name, byte cdtrack, qboolean looping)
{
	hw_music_map_t map = {hw_bgm_mode (bgmtype.string), midi_name && *midi_name, cdtrack, 0};
	qboolean ok = false;
	int action;

	while ((action = hw_bgm_map (&map, ok)) != BGM_DONE)
	{
		switch (action)
		{
		case BGM_STOP_DISC:
			CDAudio_Stop ();
			break;
		case BGM_STOP_PLAYER:
			BGM_Stop ();
			break;
		case BGM_TRY_TRACK:
			bgm_quiet = true;
			ok = BGM_PlayTrack (cdtrack, looping, map.mode == BGM_CD, map.mode == BGM_MP3);
			bgm_quiet = false;
			if (ok && map.mode == BGM_MIDI)
				Con_DPrintf ("BGM: no music named \"%s\", playing CD track %d\n",
					     map.have_name ? midi_name : "", (int)cdtrack);
			break;
		case BGM_TRY_NAME:
			bgmloop = looping;
			bgm_quiet = true;
			ok = BGM_PlayMIDIorMusic (midi_name);
			bgm_quiet = false;
			if (ok && map.mode != BGM_MIDI)
			{
				if (cdtrack)
					Con_DPrintf ("BGM: CD track %d has no music, playing \"%s\"\n",
						     (int)cdtrack, midi_name);
				else
					Con_DPrintf ("BGM: map names no CD track, playing \"%s\"\n", midi_name);
			}
			break;
		case BGM_FAILED:
			Con_Printf ("BGM: no music for this map (MIDI \"%s\", CD track %d, Music Type %s)\n",
				    map.have_name ? midi_name : "", (int)cdtrack,
				    map.mode == BGM_CD ? "CD ONLY" : map.mode == BGM_MP3 ? "MUSIC PACK" :
				    (bgm_extmusic.value && !no_extmusic) ? "ALL CODECS" : "MIDI ONLY");
			return;
		}
	}
}

static void BGM_Control (int command)
{
	int status = hw_bgm_control (command, bgmstream ? bgmstream->status : STREAM_NONE,
				     &startup_music, &s_rawend);
	if (midi_handle.handle)
	{
		if (command == BGM_CLOSE)
		{
			midi_handle.driver->mididrv_close (&midi_handle.handle);
			midi_handle.handle = NULL;
			midi_handle.driver = NULL;
		}
		else
			BGM_MidiPause (&midi_handle, command == BGM_PAUSE);
	}
	if (bgmstream)
	{
		bgmstream->status = (stream_status_t)status;
		if (command == BGM_CLOSE)
		{
			S_CodecCloseStream (bgmstream);
			bgmstream = NULL;
		}
	}
}

void BGM_Stop (void) { BGM_Control (BGM_CLOSE); }
void BGM_Pause (void) { BGM_Control (BGM_PAUSE); }
void BGM_Resume (void) { BGM_Control (BGM_RESUME); }

static void BGM_UpdateStream (void)
{
	byte raw[BGM_READ_BYTES];
	hw_music_fill_t fill = {
		bgmstream->info.rate, bgmstream->info.width, bgmstream->info.channels,
		shm->speed, bgmstream->status, bgmloop, bgmstream->codec->type,
		bgmvolume.value, S_MidiVolume (), 0, 0
	};
	int result = 0, action;
	for (;;)
	{
		action = hw_bgm_next (&fill, s_rawsamples, &s_rawend, paintedtime, result, raw);
		if (action > 0)
		{
			result = S_CodecReadStream (bgmstream, action, raw);
			continue;
		}
		switch (action)
		{
		case BGM_FILLED:
			return;
		case BGM_REWIND:
			result = S_CodecRewindStream (bgmstream);
			continue;
		case BGM_BAD_FORMAT:
			Con_Printf ("Stream %s has unsupported format (%d Hz, %d channels, %d-bit), stopping.\n",
				    bgmstream->name, fill.rate, fill.channels, fill.width * 8);
			break;
		case BGM_READ_ERROR:
			Con_Printf ("Stream read error (%i), stopping.\n", result);
			break;
		case BGM_SEEK_ERROR:
			Con_Printf ("Stream seek error (%i), stopping.\n", result);
			break;
		case BGM_REPEAT_EOF:
			Con_Printf ("Stream keeps returning EOF.\n");
			break;
		}
		BGM_Stop ();
		return;
	}
}

void BGM_Update (void)
{
	if (startup_music == 1 && hw_bgm_startup (&startup_music, hw_bgm_mode (bgmtype.string),
					       !no_extmusic && bgm_extmusic.value, bgmvolume.value, 1))
		BGM_Stop ();
	if (midi_handle.handle)
		BGM_UpdateMidi (&midi_handle);
	if (bgmstream)
		BGM_UpdateStream ();
}

