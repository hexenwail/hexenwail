/* MIDI streaming music support using Timidity library.
 * libTiMidity v0.2.0 or newer needed
 * https://sf.net/p/libtimidity/ (local copy included under libs/)
 *
 * Copyright (C) 2010-2026 O.Sezer <sezero@users.sourceforge.net>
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

#if defined(USE_CODEC_TIMIDITY)
#include "snd_codec.h"
#include "snd_codeci.h"
#include "snd_timidity.h"
#include "soundfont.h"
#include <timidity.h>
#include "filenames.h"

#if !defined(LIBTIMIDITY_VERSION) || (LIBTIMIDITY_VERSION-0 < 0x000200L)
#error libtimidity v0.2.0 or newer is required.
#endif

#define CACHEBUFFER_SIZE 4096

typedef struct _midi_buf_t
{
	MidSong *song;
	sint8 midi_buffer[CACHEBUFFER_SIZE];
	int pos, last;
} midi_buf_t;


static size_t timidity_fread (void *ctx, void *ptr, size_t size, size_t nmemb)
{
	return FS_fread (ptr, size, nmemb, (fshandle_t *) ctx);
}

static int timidity_fseek (void *ctx, long offset, int whence)
{
	return FS_fseek ((fshandle_t *) ctx, offset, whence);
}

static long timidity_ftell (void *ctx)
{
	return FS_ftell ((fshandle_t *) ctx);
}

static int timidity_fclose (void *ctx)
{
	return 0;		/* we fclose() elsewhere. */
}

static const char *cfgfile[] = {
#if defined(__DJGPP__)  /* prefer '/' instead of '\\' */
	"C:/TIMIDITY",
#elif defined(PLATFORM_DOS) || defined(PLATFORM_WINDOWS) || defined(PLATFORM_OS2)
	"C:\\TIMIDITY",
#elif defined(__MORPHOS__)
	"LIBS:GerontoPlayer",
#elif defined(__AROS__)
	"Timidity:",/* disable the system requester for this (see below) */
#elif defined(PLATFORM_AMIGA)
	/**/
#else /* unix, osx, riscos, ... */
	"/etc",
	"/etc/timidity",
	"/usr/share/timidity",
	"/usr/local/share/timidity",
	"/usr/local/lib/timidity",
#endif
	NULL /* last entry must be NULL */
};

static int TIMIDITY_InitHelper (const char *cfgdir)
{
	char path[MAX_OSPATH], nativebuf[MAX_OSPATH];
	const char *native;
	int len;

	len = q_strlcpy(path, cfgdir, sizeof(path));
	if (len >= (int)sizeof(path) - 1)
		return -1;
	if (len && !IS_DIR_SEPARATOR(path[len - 1]))
		path[len++] = DIR_SEPARATOR_CHAR;

	path[len] = '\0';
	q_strlcat(path, "timidity.cfg", sizeof(path));
	Con_Diagf (SND, "TiMidity: trying %s\n", path);
#ifdef PLATFORM_AMIGA
	if (!Sys_PathExistsQuiet(path)) return -1;
#endif
	native = Sys_NativePath(path, nativebuf, sizeof(nativebuf));
	if (!native)
		return -1;
	return mid_init(native);
}

static qboolean S_TIMIDITY_CodecInitialize (void)
{
	const char *timi_env;
	#if (LIBTIMIDITY_VERSION >= 0x000208L)
	const char *sf2, *native;
	char sf2native[MAX_OSPATH];
	#endif
	int i, err;
	long ver;

	if (timidity_codec.initialized)
		return true;

	err = -1;
	#if (LIBTIMIDITY_VERSION >= 0x000208L)
	SF_RegisterCvar();
	#endif
	if (COM_CheckParm("-nomidi"))
		return false;
	#if (LIBTIMIDITY_VERSION >= 0x000208L)
	/* SF2 is the format we actually ship, and it is the same file FluidSynth
	 * uses, so prefer it over timidity.cfg -- that describes GUS patch sets,
	 * which are a different format we bundle nowhere.  Env var stays the
	 * top-priority override; otherwise use the shared search. */
	sf2 = getenv("TIMIDITY_SOUNDFONT");
	/* An SF3 here would not fail -- libTiMidity would play the Vorbis
	 * bitstream as raw PCM.  Refuse it even though the env var is an
	 * override, and fall through to the search for a font we can play. */
	if (sf2 && SF_IsCompressed(sf2))
	{
		Con_Printf("Timidity: TIMIDITY_SOUNDFONT '%s' is a compressed SF3, "
			   "which libTiMidity cannot decode; ignoring it\n", sf2);
		sf2 = NULL;
	}
	if (!sf2)
		sf2 = SF_FindSoundFont(false);
	if (sf2)
	{
		/* Since upstream ae66583df this opens and parses the font instead of
		 * just recording the path, so it can fail -- and it leaves no font set
		 * when it does.  Unlike upstream, our sf2 may have come from the
		 * automatic search rather than from the env var, so a font we cannot
		 * load is not grounds for failing the codec: fall through to the
		 * timidity.cfg tiers below. */
		/* libTiMidity opens with the ANSI fopen, and our paths are UTF-8 */
		native = Sys_NativePath(sf2, sf2native, sizeof(sf2native));
		if (!native || mid_set_soundfont(native) < 0)
		{
			Con_Printf("Timidity: could not load soundfont %s\n", sf2);
			sf2 = NULL;
		}
		else
		{
			err = mid_init(NULL);
			goto _finish;
		}
	}
	#endif
	timi_env = getenv("TIMIDITY_CFG");
	if (timi_env)
	{
		Con_Diagf (SND, "TiMidity: trying %s\n", timi_env);
		/* env is an override: if it fails, we
		 * don't bother trying anything else. */
		err = mid_init(timi_env);
		goto _finish;
	}
#if DO_USERDIRS
	/* check under the user's directory first: */
	err = TIMIDITY_InitHelper(FS_GetUserbase());
#endif
	/* then, check under the installation dir: */
	if (err != 0)
		err = TIMIDITY_InitHelper(FS_GetBasedir());
	/* lastly, check with the system locations: */
	for (i = 0; err != 0 && cfgfile[i] != NULL; ++i)
		err = TIMIDITY_InitHelper(cfgfile[i]);

	_finish:
	if (err != 0)
	{
		Con_Printf ("MIDI: could not start TiMidity\n");
		return false;
	}

#if (LIBTIMIDITY_VERSION >= 0x000208L)
	if (sf2)
	{
		Con_Infof (SND, "MIDI: TiMidity (%s)\n", COM_SkipPath(sf2));
		Con_Diagf (SND, "SoundFont: %s\n", sf2);
	}
	else
#endif
		Con_Infof (SND, "MIDI: TiMidity\n");
	ver = mid_get_version();
	Con_Diagf (SND, "MIDI codec: libTiMidity %ld.%ld.%ld\n",
			    (ver>>16)&255, (ver>>8)&255, ver&255);
	timidity_codec.initialized = true;

	return true;
}

static void S_TIMIDITY_CodecShutdown (void)
{
	if (!timidity_codec.initialized)
		return;
	timidity_codec.initialized = false;
	Con_DPrintf("Shutting down TiMidity\n");
	mid_exit ();
}

static qboolean S_TIMIDITY_CodecOpenStream (snd_stream_t *stream)
{
	midi_buf_t *data;
	MidSongOptions options;
	MidIStream *midistream;
	int width;

	if (!timidity_codec.initialized)
		return false;

	options.rate = shm->speed;
	width = shm->samplebits / 8;
	/* TiMidity renders mono or stereo only; the mixer puts it on the
	   front pair of a -sndchannels 4/6/8 device (GitHub #22) */
	options.channels = q_min (shm->channels, 2);
	if (width == 1)
		options.format = MID_AUDIO_U8;
	else if (host_byteorder == BIG_ENDIAN)
		options.format = MID_AUDIO_S16MSB;
	else /* assumed LITTLE_ENDIAN. */
		options.format = MID_AUDIO_S16LSB;
	options.buffer_size = CACHEBUFFER_SIZE / (width * options.channels);

	midistream = mid_istream_open_callbacks (timidity_fread, timidity_fseek,
						 timidity_ftell, timidity_fclose,
						 & stream->fh);
	if (!midistream)
	{
		Con_Printf ("Couldn't create Timidity stream for %s\n", stream->name);
		return false;
	}
	data = (midi_buf_t *) Z_Malloc(sizeof(midi_buf_t), Z_MAINZONE);
	data->song = mid_song_load (midistream, &options);
	mid_istream_close (midistream);
	if (data->song == NULL)
	{
		Con_Printf ("%s is not a valid MIDI file\n", stream->name);
		Z_Free(data);
		return false;
	}

	stream->info.rate = options.rate;
	stream->info.bits = shm->samplebits;
	stream->info.width = width;
	stream->info.channels = options.channels;
	stream->priv = data;

	mid_song_set_volume (data->song, 100);
	mid_song_start (data->song);

	return true;
}

static int S_TIMIDITY_CodecReadStream (snd_stream_t *stream, int bytes, void *buffer)
{
	midi_buf_t *data = (midi_buf_t *) stream->priv;
	if (data->pos == 0)
	{
		data->last = mid_song_read_wave (data->song, data->midi_buffer,
							CACHEBUFFER_SIZE);
		if (data->last == 0)
			return 0;
		if (bytes > data->last)
			bytes = data->last;
	}
	else if (data->pos + bytes > data->last)
	{
		bytes = data->last - data->pos;
	}
	memcpy (buffer, & data->midi_buffer[data->pos], bytes);
	/* Timidity byte swaps according to the format with which
	 * the stream is opened, therefore no swap needed here. */
	data->pos += bytes;
	if (data->pos == data->last)
		data->pos = 0;
	return bytes;
}

static void S_TIMIDITY_CodecCloseStream (snd_stream_t *stream)
{
	mid_song_free (((midi_buf_t *)stream->priv)->song);
	Z_Free(stream->priv);
	S_CodecUtilClose(&stream);
}

static int S_TIMIDITY_CodecRewindStream (snd_stream_t *stream)
{
	mid_song_start (((midi_buf_t *)stream->priv)->song);
	return 0;
}

snd_codec_t timidity_codec =
{
	CODECTYPE_MIDI,
	false,
	"mid",
	S_TIMIDITY_CodecInitialize,
	S_TIMIDITY_CodecShutdown,
	S_TIMIDITY_CodecOpenStream,
	S_TIMIDITY_CodecReadStream,
	S_TIMIDITY_CodecRewindStream,
	NULL, /* jump */
	S_TIMIDITY_CodecCloseStream,
	NULL
};

#endif	/* USE_CODEC_TIMIDITY */

