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

#include "quakedef.h"
#include "hashindex.h"
#include "cfgfile.h"
#include "snd_sys.h"
#include "snd_codec.h"
#include "bgmusic.h"
#include "../rust/snd_playback.h"

COMPILE_TIME_ASSERT(playback_channels, NUM_AMBIENTS == 4 && MAX_DYNAMIC_CHANNELS == 128 && MAX_CHANNELS == 2048);
COMPILE_TIME_ASSERT(playback_ring, MAX_RAW_SAMPLES == 8192 && SND_MAX_OUTPUT_CHANNELS == 8);
COMPILE_TIME_ASSERT(playback_liquids, CONTENTS_WATER == -3 && CONTENTS_SLIME == -4 && CONTENTS_LAVA == -5);

static snd_driver_t	*qsnd_driver;

static void S_Play (void);
static void S_PlayVol (void);
static void S_ToggleMute(void);
static void S_VolumeDown(void);
static void S_VolumeUp(void);
static void S_SoundList (void);
static void S_Update_ (void);
void S_StopAllSounds (qboolean clear);
static void S_StopAllSoundsC (void);

// =======================================================================
// Internal sound data & structures
// =======================================================================

channel_t	snd_channels[MAX_CHANNELS];
int		total_channels;
static hw_static_cache_t static_cache;

static int	snd_blocked = 0;
static qboolean	snd_initialized = false;

static dma_t	sn;
volatile dma_t	*shm = NULL;

vec3_t		listener_origin;
vec3_t		listener_forward;
vec3_t		listener_right;
vec3_t		listener_up;

int		soundtime;	// sample PAIRS
int		paintedtime;	// sample PAIRS

int		s_rawend;
portable_samplepair_t	s_rawsamples[MAX_RAW_SAMPLES];


/* Sound names live here for the whole process: num_sfx is reset in S_Init and
 * nowhere else, and S_ClearPrecache is a stub, so every map transition appends
 * that map's new names and releases none.  1024 was not enough for a large mod
 * played end to end -- Storm over Thyrion's readme warns its players outright
 * that "if you would run through all the maps in one run, you may encounter
 * 'S_FindName: out of sfx_t'".  4096 is 288 KB of hunk against a 512 MB heap
 * and buys the headroom that report asks for; it does NOT fix the underlying
 * leak, which is uhexen2-2die. */
#define	MAX_SFX		4096
static sfx_t	*known_sfx = NULL;	// hunk allocated [MAX_SFX]
static int	num_sfx;
static hashindex_t	hash_sfx;

static sfx_t	*ambient_sfx[NUM_AMBIENTS];

static qboolean	sound_started = false;

int		desired_speed = SND_DEFAULT_SPEED;
int		desired_bits = 16;
int		desired_channels = 2;
const int	tryrates[] = { 44100, 48000, 22050, 11025, 96000, 24000, 16000, 8000 };
const int	MAX_TRYRATES = sizeof(tryrates)/sizeof(tryrates[0]);

cvar_t		bgmvolume = {"bgmvolume", "1", CVAR_ARCHIVE};
cvar_t		midi_volume = {"midi_volume", "-1", CVAR_ARCHIVE};
/* Default to named music; cd and mp3 prefer numbered tracks, none disables. */
cvar_t		bgmtype = {"bgmtype", "midi", CVAR_ARCHIVE};
cvar_t		sfxvolume = {"volume", "0.7", CVAR_ARCHIVE};

/* Which Music Type migrations a config.cfg has been through.  Cmd_Exec_f sets
 * it to 0 ahead of every config.cfg and runs bgm_cfgmigrate right after it,
 * so a file written before this cvar existed (no line for it) reads as 0 and
 * is migrated once.  The default is the current version, so a fresh install
 * with no config.cfg is never migrated and writes the current version.  #819. */
#define	BGM_CFGVERSION	1
static cvar_t	bgm_cfgversion = {"bgm_cfgversion", "1", CVAR_ARCHIVE};

/*
=================
S_MusicCfgMigrate_f

Version 1: Raven's default.cfg said "bgmtype cd", and every config.cfg saved
before #786 copied it, whether the player chose it or not.  CD ONLY skips a
map's named music, which is all some mods ship (Storm Over Thyrion), so move
such a file to ALL CODECS once.  A player who picks CD ONLY again keeps it:
the file is then saved with bgm_cfgversion 1.  autoexec.cfg runs after this,
so a "bgmtype cd" there still wins.
=================
*/
static void S_MusicCfgMigrate_f (void)
{
	if (bgm_cfgversion.integer < 1 && !q_strcasecmp(bgmtype.string, "cd"))
	{
		Cvar_Set ("bgmtype", "midi");
		if (Cvar_FindVar ("bgm_extmusic"))
			Cvar_Set ("bgm_extmusic", "1");
		Con_Printf ("Music Type: CD ONLY from an older config.cfg is now "
			    "ALL CODECS (Options > Sound to change it back)\n");
	}
	if (bgm_cfgversion.integer != BGM_CFGVERSION)
		Cvar_SetValue ("bgm_cfgversion", BGM_CFGVERSION);
}

cvar_t		precache = {"precache", "1", CVAR_NONE};
cvar_t		loadas8bit = {"loadas8bit", "0", CVAR_NONE};
/* 0 = legacy nearest-sample resample, 1 = band-limited windowed sinc.
 * See the header comment in effects.rs for the measurements.  Archived so a
 * user who prefers it keeps it; default off because it is a taste change,
 * not a bug fix, and this one has been reverted once already. */
cvar_t		snd_resample = {"snd_resample", "0", CVAR_ARCHIVE | CVAR_CALLBACK};
/* Ironwail-compatible resampler quality knob.  Here it selects the number of
 * taps used by snd_resample's load-time sinc bank rather than upstream's
 * per-frame sndspeed low-pass: the mixer architecture differs, but the visible
 * contract is the same 1..5 archived quality ladder with 5 as best. */
cvar_t		snd_filterquality = {"snd_filterquality", "5", CVAR_ARCHIVE | CVAR_CALLBACK};

/* The saved preference, not the temporary launcher override or the actual
 * negotiated rate (reported by soundinfo). Only applied at device open. */
cvar_t		snd_mixspeed = {"snd_mixspeed", STRINGIFY(SND_DEFAULT_SPEED), CVAR_ARCHIVE};

static	cvar_t	sfx_mutedvol = {"sfx_mutedvol", "0", CVAR_ARCHIVE};
static	cvar_t	bgm_mutedvol = {"bgm_mutedvol", "0", CVAR_ARCHIVE};
static	cvar_t	midi_mutedvol = {"midi_mutedvol", "0", CVAR_ARCHIVE};

static	cvar_t	nosound = {"nosound", "0", CVAR_NONE};
static	cvar_t	ambient_level = {"ambient_level", "0.3", CVAR_NONE};
static	cvar_t	ambient_fade = {"ambient_fade", "100", CVAR_NONE};
	cvar_t	snd_waterfx = {"snd_waterfx", "1", CVAR_ARCHIVE};
static	cvar_t	snd_noextraupdate = {"snd_noextraupdate", "0", CVAR_NONE};
static	cvar_t	snd_show = {"snd_show", "0", CVAR_NONE};
static	cvar_t	_snd_mixahead = {"_snd_mixahead", "0.1", CVAR_ARCHIVE};


static void S_SoundInfo_f (void)
{
	if (!sound_started || !shm)
	{
		Con_Printf ("Audio: not running\n");
		return;
	}

	Con_ShowReport (CON_REPORT_SND);
	Con_Printf ("Mixer: %d channels\n", total_channels);
	Con_Printf ("DMA buffer: %p, %d samples, position %d, chunk size %d\n",
		    (void *)shm->buffer, shm->samples, shm->samplepos, shm->submission_chunk);
}


static void S_MixSpeedChanged (cvar_t *var)
{
	if (!hw_snd_rate (var->string))
	{
		Con_Printf ("snd_mixspeed must be 8000..192000 Hz, using %s\n", var->default_string);
		Cvar_SetQuick (var, var->default_string);
		return;
	}
	if (snd_initialized)
		Con_Printf ("Restart the game to apply snd_mixspeed %d Hz\n", var->integer);
}

static void S_VolumeChanged (cvar_t *var)
{
	const int maxvol = (var == &midi_volume) ? 100 : 1;
	if (!(var->value >= 0))
		Cvar_SetQuick (var, var == &midi_volume ? "-1" : "0");
	else if (var->value > maxvol)
		Cvar_SetValueQuick (var, maxvol);
	else if (var == &sfxvolume && snd_initialized)
		SND_InitScaletable ();
}

static const char *S_Switch (const char *name)
{
	int arg = COM_CheckParm (name);
	return arg && arg < com_argc - 1 ? com_argv[arg + 1] : NULL;
}

static void S_ProcessCmdline (void)
{
	hw_sound_options_t opts = {snd_mixspeed.integer, desired_bits, desired_channels, 0};
	int warnings = hw_snd_options (&opts, tryrates, MAX_TRYRATES,
		S_Switch ("-sndspeed"), S_Switch ("-mixspeed"), S_Switch ("-sndbits"),
		S_Switch ("-sndchannels"), COM_CheckParm ("-sndmono"));
	if (warnings & 1)
		Con_Printf ("Unsupported -sndspeed, using %d Hz\n", snd_mixspeed.integer);
	if (warnings & 2)
		Con_Printf ("-mixspeed must be 8000..192000 Hz, using %d\n", opts.rate);
	if (warnings & 4)
		Con_Printf ("-sndchannels %d not supported (2, 4, 6 or 8), using %d\n",
			    opts.requested, desired_channels);
	desired_speed = opts.rate;
	desired_bits = opts.bits;
	desired_channels = opts.channels;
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

	qsnd_driver = hw_snd_driver (qsnd_driver, false);
	driver = qsnd_driver;
	while (driver)
	{
		snd_driver_t *next;
		sound_started = driver->Init (&sn);
		if (sound_started)
			break;
		next = hw_snd_driver (driver, true);
		if (!next)
			break;
		driver = next;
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


/*
================
S_ResampleChanged

snd_resample only takes effect at load time, and every sound the session has
touched is already sitting resampled in the cache.  Drop them so the next
play re-runs ResampleSfx -- otherwise the cvar looks like it does nothing
until a map change happens to evict the sound you were listening to, which
makes A/B comparison impossible.
================
*/
static void S_ResampleChanged (cvar_t *var)
{
	int	i;
	sfx_t	*sfx;

	if (var == &snd_filterquality && (var->integer < 1 || var->integer > 5))
	{
		Con_Printf ("snd_filterquality must be between 1 and 5\n");
		Cvar_SetQuick (&snd_filterquality, snd_filterquality.default_string);
		return;
	}

	if (!snd_initialized)
		return;

	if (var == &snd_filterquality && !snd_resample.integer)
		return;

	S_StopAllSounds (true);

	for (sfx = known_sfx, i = 0; i < num_sfx; i++, sfx++)
	{
		if (Cache_Check (&sfx->cache))
			Cache_Free (&sfx->cache);
	}
}

/*
================
S_Init
================
*/
static const char *read_vars[] =
{
	"bgmvolume",
	"midi_volume",
	"snd_mixspeed",
	"volume"
};
#define num_readvars	(int)(sizeof(read_vars) / sizeof(read_vars[0]))

void S_Init (void)
{
	int		i;

	if (snd_initialized)
	{
		Con_Printf("Sound is already initialized\n");
		return;
	}

	S_DriversInit();
	S_GetNullDriver(&qsnd_driver);

	Cvar_RegisterVariable(&precache);
	Cvar_RegisterVariable(&bgmtype);
	Cvar_RegisterVariable(&bgm_cfgversion);
	Cmd_AddCommand("bgm_cfgmigrate", S_MusicCfgMigrate_f);
	Cvar_RegisterVariable(&nosound);
	Cvar_RegisterVariable(&sfxvolume);
	Cvar_SetCallback(&sfxvolume, S_VolumeChanged);
	Cvar_RegisterVariable(&sfx_mutedvol);
	Cvar_RegisterVariable(&loadas8bit);
	Cvar_RegisterVariable(&snd_resample);
	Cvar_RegisterVariable(&snd_filterquality);
	Cvar_RegisterVariable(&snd_mixspeed);
	Cvar_SetCallback(&snd_mixspeed, S_MixSpeedChanged);
	Cvar_SetCallback(&snd_resample, S_ResampleChanged);
	Cvar_SetCallback(&snd_filterquality, S_ResampleChanged);
	Cvar_RegisterVariable(&bgmvolume);
	Cvar_SetCallback(&bgmvolume, S_VolumeChanged);
	Cvar_RegisterVariable(&midi_volume);
	Cvar_SetCallback(&midi_volume, S_VolumeChanged);
	Cvar_RegisterVariable(&midi_mutedvol);
	Cvar_RegisterVariable(&bgm_mutedvol);
	Cvar_RegisterVariable(&ambient_level);
	Cvar_RegisterVariable(&ambient_fade);
	Cvar_RegisterVariable(&snd_waterfx);
	Cvar_RegisterVariable(&snd_noextraupdate);
	Cvar_RegisterVariable(&snd_show);
	Cvar_RegisterVariable(&_snd_mixahead);

	Cmd_AddCommand("soundinfo", S_SoundInfo_f);
	if (safemode || COM_CheckParm("-nosound") || COM_CheckParm("-s"))
		return;

	Cmd_AddCommand("play", S_Play);
	Cmd_AddCommand("playvol", S_PlayVol);
	Cmd_AddCommand("stopsound", S_StopAllSoundsC);
	Cmd_AddCommand("soundlist", S_SoundList);
	Cmd_AddCommand("mute", S_ToggleMute);
	Cmd_AddCommand("volumeup", S_VolumeUp);
	Cmd_AddCommand("volumedown", S_VolumeDown);

	if (host_parms->memsize < 0x800000)
	{
		Cvar_SetQuick (&loadas8bit, "1");
		Con_Diagf (SND, "Audio: loading sound effects as 8-bit samples\n");
	}

	// perform an early read of config.cfg
	CFG_ReadCvars (read_vars, num_readvars);
	// check for command line overrides
	CFG_ReadCvarOverrides (read_vars, num_readvars);
	/* CFG_ReadCvarOverrides skips values starting with a switch prefix. */
	i = COM_CheckParm ("+midi_volume");
	if (i && i < com_argc - 1 && !strcmp (com_argv[i+1], "-1"))
		Cvar_SetQuick (&midi_volume, "-1");

	/* Only the device rate is fixed at startup. Let default.cfg, the
	 * active profile, config.cfg and +commands set levels in that order. */
	Cvar_LockVar ("snd_mixspeed");

	SND_InitScaletable ();

	known_sfx = (sfx_t *) Hunk_AllocName (MAX_SFX*sizeof(sfx_t), "sfx_t");
	num_sfx = 0;
	Hash_Allocate (&hash_sfx, MAX_SFX);

	snd_initialized = true;

	S_ProcessCmdline ();
	S_Startup ();

	if (sound_started == 0)
		return;

// provides a tick sound until washed clean
//	if (shm->buffer)
//		shm->buffer[4] = shm->buffer[5] = 0x7f;	// force a pop for debugging

	ambient_sfx[AMBIENT_WATER] = S_PrecacheSound ("ambience/water1.wav");
	ambient_sfx[AMBIENT_SKY] = S_PrecacheSound ("ambience/wind2.wav");

	S_CodecInit ();

	S_StopAllSounds (true);
}


// =======================================================================
// Shutdown sound engine
// =======================================================================
void S_Shutdown (void)
{
	if (!sound_started)
		return;

	sound_started = 0;
	snd_blocked = 0;

	S_CodecShutdown();

	qsnd_driver->Shutdown();
	shm = NULL;
}


// =======================================================================
// Load a sound
// =======================================================================

/*
==================
S_FindName

==================
*/
static sfx_t *S_FindName (const char *name)
{
	int		i, key;
	sfx_t	*sfx;

	if (!name)
		Sys_Error ("%s: NULL", __thisfunc__);

	if (strlen(name) >= MAX_QPATH)
		Sys_Error ("Sound name too long: %s", name);

// see if already loaded
	key = Hash_GenerateKeyString (&hash_sfx, name, true);
	for (i = Hash_First(&hash_sfx, key); i != -1; i = Hash_Next(&hash_sfx, i))
	{
		sfx = &known_sfx[i];
		if (!strcmp(name, sfx->name)) {
			return sfx;
		}
	}

	if (num_sfx == MAX_SFX)
	{
		/* Drop the sound instead of killing the session.  NULL is already a
		 * supported return the whole way up -- S_PrecacheSound returns it for
		 * nosound, S_StartSound and S_LocalSound both test for it -- so a
		 * player who exhausts the table loses individual sounds rather than
		 * the playthrough.  Warned once: it fires per missing sound after
		 * that, and a console filling with the same line is how the original
		 * crash's diagnostic value gets lost. */
		static qboolean	warned = false;

		if (!warned)
		{
			warned = true;
			Con_Printf ("WARNING: out of sfx_t (%d sounds), dropping \"%s\" "
				    "and any further new sounds this session\n",
				    MAX_SFX, name);
		}
		return NULL;
	}

	Hash_Add (&hash_sfx, key, num_sfx);
	sfx = &known_sfx[num_sfx];
	q_strlcpy (sfx->name, name, MAX_QPATH);

	num_sfx++;

	return sfx;
}


/*
==================
S_TouchSound

==================
*/
void S_TouchSound (const char *name)
{
	sfx_t	*sfx;

	if (!sound_started)
		return;

	sfx = S_FindName (name);
	if (!sfx)
		return;
	Cache_Check (&sfx->cache);
}

/*
==================
S_PrecacheSound

==================
*/
sfx_t *S_PrecacheSound (const char *name)
{
	sfx_t	*sfx;

	if (!sound_started || nosound.integer)
		return NULL;

	sfx = S_FindName (name);
	if (!sfx)
		return NULL;

// cache it in
	if (precache.integer)
		S_LoadSound (sfx);

	return sfx;
}


static hw_listener_t S_Listener (void)
{
	hw_listener_t listener = {shm->channels, cl.viewentity, listener_origin,
				  listener_forward, listener_right};
	return listener;
}

channel_t *SND_PickChannel (int entnum, int entchannel)
{
	return hw_snd_pick (snd_channels, paintedtime, cl.viewentity, entnum, entchannel);
}

void SND_Spatialize (channel_t *ch)
{
	hw_listener_t listener = S_Listener ();
	hw_snd_spatialize (ch, &listener);
}

int snd_mute_starts;

void S_StartSound (int entnum, int entchannel, sfx_t *sfx, vec3_t origin, float fvol, float attenuation)
{
	hw_listener_t listener;
	channel_t *target;
	sfxcache_t *sc;

	if (!sound_started || !sfx || nosound.integer || snd_mute_starts)
		return;
	listener = S_Listener ();
	target = hw_snd_start (snd_channels, &listener, paintedtime, entnum, entchannel,
			       origin, fvol, attenuation);
	if (!target)
		return;
	sc = S_LoadSound (sfx);
	if (sc)
		hw_snd_loaded (snd_channels, target, sfx, sc->length, paintedtime, shm->speed);
}

void S_StopSound (int entnum, int entchannel)
{
	hw_snd_stop (snd_channels, entnum, entchannel);
}

void S_UpdateSoundPos (int entnum, int entchannel, vec3_t origin)
{
	hw_snd_position (snd_channels, entnum, entchannel, origin);
}

void S_StopAllSounds (qboolean clear)
{
	if (!sound_started)
		return;
	total_channels = hw_snd_reset (snd_channels, &static_cache);
	if (clear)
		S_ClearBuffer ();
}
static void S_StopAllSoundsC (void)
{
	S_StopAllSounds (true);
}

void S_ClearBuffer (void)
{
	/* LockBuffer and Submit must pair even if the device lost its buffer. */
	if (!sound_started || !shm)
		return;

	IN_GPRumble(0.0f, 0.0f, 0);	/* stop controller rumble on level change / disconnect */

	qsnd_driver->LockBuffer ();
	hw_snd_clear (shm, &s_rawend);
	qsnd_driver->Submit ();
}

void S_StaticSound (sfx_t *sfx, vec3_t origin, float vol, float attenuation)
{
	int index;
	hw_listener_t listener;
	sfxcache_t *sc;

	if (!sfx)
		return;
	index = hw_snd_reserve (&static_cache, &total_channels);
	if (index < 0)
	{
		Con_Printf ("%s: MAX_CHANNELS reached\n", __thisfunc__);
		return;
	}
	sc = S_LoadSound (sfx);
	if (!sc)
		return;
	listener = S_Listener ();
	if (!hw_snd_static (&snd_channels[index], &listener, sfx, sc->length,
			    sc->loopstart, paintedtime, origin, vol, attenuation))
		Con_Printf ("Sound %s not looped\n", sfx->name);
}

void S_RawSamples (int samples, int rate, int width, int channels, byte *data, float volume)
{
	static qboolean warned;
	if (!hw_snd_raw (s_rawsamples, &s_rawend, paintedtime, shm->speed,
			 samples, rate, width, channels, data, volume) && !warned)
	{
		warned = true;
		Con_Printf ("S_RawSamples: %d channel %d-bit stream not supported, playing silence\n",
			    channels, width * 8);
	}
}

void S_Update (vec3_t origin, vec3_t forward, vec3_t right, vec3_t up)
{
	hw_listener_t listener;
	int reuse, audible;

	if (!sound_started || snd_blocked > 0)
		return;
	listener = S_Listener ();
	reuse = hw_snd_listener (&static_cache, &listener, origin, forward, right);
	VectorCopy (origin, listener_origin);
	VectorCopy (forward, listener_forward);
	VectorCopy (right, listener_right);
	VectorCopy (up, listener_up);
	if (cl.worldmodel && cls.state == ca_active)
	{
		mleaf_t *leaf = ambient_level.value ? Mod_PointInLeaf (listener_origin, cl.worldmodel) : NULL;
		float intensity = hw_snd_ambient (snd_channels, ambient_sfx,
				leaf ? leaf->ambient_sound_level : NULL, leaf ? leaf->contents : 0,
				ambient_level.value, host_frametime, ambient_fade.value);
		if (leaf)
			S_SetUnderwaterIntensity (intensity);
	}
	audible = hw_snd_update (snd_channels, total_channels, &listener, &static_cache,
				 reuse, snd_show.integer);
	if (snd_show.integer)
		Con_Printf ("----(%i)----\n", audible);
	S_Update_ ();
}

void S_ExtraUpdate (void)
{
	IN_Accumulate ();

	if (snd_noextraupdate.integer)
		return;		// don't pollute timings
	S_Update_();
}

static void S_Update_ (void)
{
	static hw_dma_clock_t clock;
	int endtime;

	if (!sound_started || (snd_blocked > 0))
		return;

	qsnd_driver->LockBuffer ();
	if (shm->buffer)
	{
		int position = qsnd_driver->GetDMAPos ();
		if (hw_snd_schedule (&clock, shm->samples, shm->channels, shm->speed, position,
				     _snd_mixahead.value, &soundtime, &paintedtime, &endtime))
			S_StopAllSounds (true);
		S_PaintChannels (endtime);
	}
	qsnd_driver->Submit ();
}

void S_BlockSound (void)
{
	if (sound_started && hw_snd_block (&snd_blocked, 1))
	{
		S_ClearBuffer ();
		if (shm)
			qsnd_driver->BlockSound();
	}
}

void S_UnblockSound (void)
{
	if (sound_started && hw_snd_block (&snd_blocked, 0))
	{
		qsnd_driver->UnblockSound();
		S_ClearBuffer ();
	}
}

/*
===============================================================================

console functions

===============================================================================
*/

// S.A. volume procs
static void S_MuteLevel (cvar_t *level, cvar_t *saved, qboolean restore)
{
	/* +mute runs in stuffcmds, while the early-read volume controls are
	   still locked against default.cfg. Don't save a level without also
	   silencing it (or lose the saved level without restoring it). */
	qboolean locked = (level->flags & CVAR_LOCKED) != 0;
	if (locked)
		Cvar_UnlockVar (level->name);
	if (restore)
	{
		Cvar_SetValueQuick (level, saved->value);
		Cvar_SetQuick (saved, "0");
	}
	else
	{
		Cvar_SetValueQuick (saved, level->value);
		Cvar_SetQuick (level, "0");
	}
	if (locked)
		Cvar_LockVar (level->name);
}

static void S_ToggleMute (void)
{
	qboolean restore = sfx_mutedvol.value || bgm_mutedvol.value || midi_mutedvol.value;
	if (!restore && !sfxvolume.value && !bgmvolume.value && !S_MidiVolume ())
		return;
	S_MuteLevel (&sfxvolume, &sfx_mutedvol, restore);
	S_MuteLevel (&bgmvolume, &bgm_mutedvol, restore);
	/* Linked MIDI mutes with bgmvolume; leave its -1 intact. */
	if (restore ? midi_mutedvol.value > 0 : midi_volume.value > 0)
		S_MuteLevel (&midi_volume, &midi_mutedvol, restore);
	Con_Printf ("%s\n", restore ? "Unmuted" : "Muted");
}

static void S_VolumeDown (void)
{
	if (sfxvolume.value >= 0.1)
		Cvar_SetValueQuick(&sfxvolume, sfxvolume.value - 0.1);
	if (bgmvolume.value >= 0.1)
		Cvar_SetValueQuick(&bgmvolume, bgmvolume.value - 0.1);
	if (midi_volume.value >= 10)
		Cvar_SetValueQuick(&midi_volume, midi_volume.value - 10);
	Con_Printf ("Volume is %3.1f\n", sfxvolume.value);
}

static void S_VolumeUp (void)
{
	if (sfxvolume.value <= 0.9)
		Cvar_SetValueQuick(&sfxvolume, sfxvolume.value + 0.1);
	if (bgmvolume.value <= 0.9)
		Cvar_SetValueQuick(&bgmvolume, bgmvolume.value + 0.1);
	if (midi_volume.value >= 0 && midi_volume.value <= 90)
		Cvar_SetValueQuick(&midi_volume, midi_volume.value + 10);
	Con_Printf ("Volume is %3.1f\n", sfxvolume.value);
}

static void S_Play (void)
{
	static int hash = 345;
	int		i;
	char	name[256];
	sfx_t	*sfx;

	i = 1;
	while (i < Cmd_Argc())
	{
		q_strlcpy(name, Cmd_Argv(i), sizeof(name));
		if (!strrchr(Cmd_Argv(i), '.'))
		{
			q_strlcat(name, ".wav", sizeof(name));
		}

		sfx = S_PrecacheSound(name);
		S_StartSound(hash++, 0, sfx, listener_origin, 1.0, 1.0);
		i++;
	}
}

static void S_PlayVol (void)
{
	static int hash = 543;
	int		i;
	float	vol;
	char	name[256];
	sfx_t	*sfx;

	i = 1;
	while (i < Cmd_Argc())
	{
		q_strlcpy(name, Cmd_Argv(i), sizeof(name));
		if (!strrchr(Cmd_Argv(i), '.'))
		{
			q_strlcat(name, ".wav", sizeof(name));
		}

		sfx = S_PrecacheSound(name);
		vol = atof(Cmd_Argv(i + 1));
		S_StartSound(hash++, 0, sfx, listener_origin, vol, 1.0);
		i += 2;
	}
}

static void S_SoundList (void)
{
	int		i;
	sfx_t	*sfx;
	sfxcache_t	*sc;
	int		size, total;

	total = 0;
	for (sfx = known_sfx, i = 0; i < num_sfx; i++, sfx++)
	{
		sc = (sfxcache_t *) Cache_Check (&sfx->cache);
		if (!sc)
			continue;
		size = sc->length*sc->width*(sc->stereo + 1);
		total += size;
		if (sc->loopstart >= 0)
			Con_Printf ("L");
		else
			Con_Printf (" ");
		Con_Printf("(%2db) %6i : %s\n", sc->width*8, size, sfx->name);
	}
	Con_Printf ("Total resident: %i\n", total);
}


void S_LocalSound (const char *name)
{
	sfx_t	*sfx;

	if (nosound.integer)
		return;
	if (!sound_started)
		return;

	sfx = S_PrecacheSound (name);
	if (!sfx)
	{
		Con_Printf ("%s: can't cache %s\n", __thisfunc__, name);
		return;
	}
	S_StartSound (cl.viewentity, -1, sfx, vec3_origin, 1, 1);
}


/*
=================
S_ClearPrecache

Drop the previous map's sound names.  num_sfx was reset in S_Init and nowhere
else, so the table grew for the whole process and a long playthrough across
enough maps hit MAX_SFX -- reported by the author of Storm over Thyrion in the
mod's own readme.  uhexen2-2die.

Three things hold a slot and all three must be broken before it can be handed
to a different sound:
  - playing channels point straight into known_sfx, so stop them first;
  - the cache holds a back-pointer to the cache_user_t embedded in each sfx_t,
    so each cached entry must be freed rather than orphaned (Cache_Free
    Sys_Errors on a user that was never allocated, hence the data test);
  - the name hash maps names to indices, so it must be emptied too.

The CALLER additionally has to re-take any sfx_t* it cached, which is why
cl_parse.c calls CL_PrecacheTEntSounds after this: those handles are
file-static in cl_tent.c, taken once at startup, and are not in
cl.sound_precache for the precache loop to rebuild.
=================
*/
void S_ClearPrecache (void)
{
	int	i;

	if (!known_sfx)
		return;

	S_StopAllSounds (true);

	for (i = 0; i < num_sfx; i++)
	{
		if (known_sfx[i].cache.data)
			Cache_Free (&known_sfx[i].cache);
	}

	memset (known_sfx, 0, MAX_SFX * sizeof(sfx_t));
	num_sfx = 0;
	Hash_Clear (&hash_sfx);
}


void S_BeginPrecaching (void)
{
}


void S_EndPrecaching (void)
{
}

