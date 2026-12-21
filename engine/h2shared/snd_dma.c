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
#ifdef __SSE2__
#include <emmintrin.h>
#endif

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

#if defined(H2W)
/* HexenWorld hack. */
#define	viewentity	playernum+1
#endif

// =======================================================================
// Internal sound data & structures
// =======================================================================

channel_t	snd_channels[MAX_CHANNELS];
int		total_channels;
/* Static channels are appended until S_StopAllSounds. Remember the first
 * matching loop, whose playback position owns the combined sound. */
static unsigned short static_owner[MAX_CHANNELS];
/* The mixer can clamp the front pair, and combining consumes a duplicate's
 * gains. Keep each static source's uncombined gains separately. */
static int static_gains[MAX_CHANNELS][SND_MAX_OUTPUT_CHANNELS];
static int static_gain_end;

static int	snd_blocked = 0;
static qboolean	snd_initialized = false;

static dma_t	sn;
volatile dma_t	*shm = NULL;

vec3_t		listener_origin;
vec3_t		listener_forward;
vec3_t		listener_right;
vec3_t		listener_up;

#define	sound_nominal_clip_dist	1000.0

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
 * See the header comment in snd_mem.c for the measurements.  Archived so a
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
		Con_Printf ("sound system not started\n");
		return;
	}

	Con_Printf("Driver: %s\n", qsnd_driver->snddrv_name);
	Con_Printf("%d bit, %s, %d Hz\n", shm->samplebits,
			SND_ChannelLayoutName (shm->channels), shm->speed);
	Con_Printf("%5d samples\n", shm->samples);
	Con_Printf("%5d samplepos\n", shm->samplepos);
	Con_Printf("%5d submission_chunk\n", shm->submission_chunk);
	Con_Printf("%5d total_channels\n", total_channels);
	Con_Printf("%p dma buffer\n", shm->buffer);
}


static int S_ParseMixSpeed (const char *value)
{
	char *end;
	long rate = strtol (value, &end, 10);
	if (*end || rate < 8000 || rate > 192000)
		return 0;
	return (int)rate;
}

static void S_MixSpeedChanged (cvar_t *var)
{
	if (!S_ParseMixSpeed (var->string))
	{
		Con_Printf ("snd_mixspeed must be 8000..192000 Hz, using %s\n", var->default_string);
		Cvar_SetQuick (var, var->default_string);
		return;
	}
	if (snd_initialized)
		Con_Printf ("Restart the game to apply snd_mixspeed %d Hz\n", var->integer);
}

static void S_MusicVolumeChanged (cvar_t *var)
{
	const int maxvol = (var == &midi_volume) ? 100 : 1;
	if (!(var->value >= 0))
		Cvar_SetQuick (var, var == &midi_volume ? "-1" : "0");
	else if (var->value > maxvol)
		Cvar_SetValueQuick (var, maxvol);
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


static void SND_Callback_sfxvolume (cvar_t *var)
{
	SND_InitScaletable ();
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
			Con_Printf("Failed initializing sound\n");
		S_GetNullDriver(&qsnd_driver);	/* just in case. */
	}
	else
	{
		qsnd_driver = driver;	/* set the active driver */
		Con_Printf("Audio: %d bit, %s, %d Hz, using %s\n",
				shm->samplebits,
				SND_ChannelLayoutName (shm->channels),
				shm->speed, qsnd_driver->snddrv_name);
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
	Cvar_RegisterVariable(&sfx_mutedvol);
	Cvar_RegisterVariable(&loadas8bit);
	Cvar_RegisterVariable(&snd_resample);
	Cvar_RegisterVariable(&snd_filterquality);
	Cvar_RegisterVariable(&snd_mixspeed);
	Cvar_SetCallback(&snd_mixspeed, S_MixSpeedChanged);
	Cvar_SetCallback(&snd_resample, S_ResampleChanged);
	Cvar_SetCallback(&snd_filterquality, S_ResampleChanged);
	Cvar_RegisterVariable(&bgmvolume);
	Cvar_SetCallback(&bgmvolume, S_MusicVolumeChanged);
	Cvar_RegisterVariable(&midi_volume);
	Cvar_SetCallback(&midi_volume, S_MusicVolumeChanged);
	Cvar_RegisterVariable(&midi_mutedvol);
	Cvar_RegisterVariable(&bgm_mutedvol);
	Cvar_RegisterVariable(&ambient_level);
	Cvar_RegisterVariable(&ambient_fade);
	Cvar_RegisterVariable(&snd_waterfx);
	Cvar_RegisterVariable(&snd_noextraupdate);
	Cvar_RegisterVariable(&snd_show);
	Cvar_RegisterVariable(&_snd_mixahead);

	if (safemode || COM_CheckParm("-nosound") || COM_CheckParm("-s"))
		return;

	Con_Printf("\nSound Initialization\n");

	Cmd_AddCommand("play", S_Play);
	Cmd_AddCommand("playvol", S_PlayVol);
	Cmd_AddCommand("stopsound", S_StopAllSoundsC);
	Cmd_AddCommand("soundlist", S_SoundList);
	Cmd_AddCommand("soundinfo", S_SoundInfo_f);
	Cmd_AddCommand("mute", S_ToggleMute);
	Cmd_AddCommand("volumeup", S_VolumeUp);
	Cmd_AddCommand("volumedown", S_VolumeDown);

	if (host_parms->memsize < 0x800000)
	{
		Cvar_SetQuick (&loadas8bit, "1");
		Con_Printf ("loading all sounds as 8bit\n");
	}

	// perform an early read of config.cfg
	CFG_ReadCvars (read_vars, num_readvars);
	// check for command line overrides
	CFG_ReadCvarOverrides (read_vars, num_readvars);
	/* CFG_ReadCvarOverrides skips values starting with a switch prefix. */
	i = COM_CheckParm ("+midi_volume");
	if (i && i < com_argc - 1 && !strcmp (com_argv[i+1], "-1"))
		Cvar_SetQuick (&midi_volume, "-1");

	if (sfxvolume.value < 0)
		Cvar_SetQuick(&sfxvolume, "0");
	else if (sfxvolume.value > 1)
		Cvar_SetQuick(&sfxvolume, "1");

	Cvar_SetCallback(&sfxvolume, SND_Callback_sfxvolume);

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


//=============================================================================

/*
=================
SND_PickChannel

picks a channel based on priorities, empty slots, number of channels
=================
*/
channel_t *SND_PickChannel (int entnum, int entchannel)
{
	int	ch_idx;
	int	first_to_die;
	int	life_left;

// Check for replacement sound, or find the best one to replace
	first_to_die = -1;
	life_left = 0x7fffffff;
	for (ch_idx = NUM_AMBIENTS; ch_idx < NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS; ch_idx++)
	{
		if (entchannel != 0		// channel 0 never overrides
			&& snd_channels[ch_idx].entnum == entnum
			&& (snd_channels[ch_idx].entchannel == entchannel || entchannel == -1) )
		{	// always override sound from same entity
			first_to_die = ch_idx;
			break;
		}

		// don't let monster sounds override player sounds
		if (snd_channels[ch_idx].entnum == cl.viewentity && entnum != cl.viewentity && snd_channels[ch_idx].sfx)
			continue;

		if (snd_channels[ch_idx].end - paintedtime < life_left)
		{
			life_left = snd_channels[ch_idx].end - paintedtime;
			first_to_die = ch_idx;
		}
	}

	if (first_to_die == -1)
		return NULL;

	if (snd_channels[first_to_die].sfx)
		snd_channels[first_to_die].sfx = NULL;

	return &snd_channels[first_to_die];
}

/*
=================
SND_SpatializeSurround

SND_Spatialize for a 4.0 / 5.1 / 7.1 device: the same distance falloff,
panned across the layout's speakers by azimuth (snd_pan_math.h).
=================
*/
static void SND_SpatializeSurround (channel_t *ch, int channels, vec3_t source_vec)
{
	int	vols[SND_MAX_OUTPUT_CHANNELS];
	float	length = VectorLength(source_vec);
	vec_t	dist = length * ch->dist_mult;
	float	scale = 1.0 - dist;
	float	volume = ch->master_vol * scale;

	/* All speaker gains are nonnegative. Skip even the direction
	 * calculation when every slot will clamp to silence. */
	if (volume <= 0.f)
	{
		memset (ch->extravol, 0, sizeof(ch->extravol));
		ch->leftvol = ch->rightvol = 0;
		return;
	}

	/* Match VectorNormalize's rounding and zero-length handling. */
	if (length)
	{
		float	ilength = 1.0 / length;
		VectorScale (source_vec, ilength, source_vec);
	}
	SND_PanVolumes (SND_LayoutFor (channels), DotProduct(listener_right, source_vec),
			DotProduct(listener_forward, source_vec), volume, vols);
	ch->leftvol = vols[0];
	ch->rightvol = vols[1];
	memcpy (ch->extravol, vols + 2, sizeof(ch->extravol));
}

/*
=================
SND_Spatialize

spatializes a channel
=================
*/
void SND_Spatialize (channel_t *ch)
{
	vec_t	dot;
	vec_t	dist;
	vec_t	lscale, rscale, scale;
	vec3_t	source_vec;
	int	channels;

// anything coming from the view entity will always be full volume
	if (ch->entnum == cl.viewentity)
	{
		ch->leftvol = ch->master_vol;
		ch->rightvol = ch->master_vol;
		/* front pair only on a surround device, as stereo plays it */
		memset (ch->extravol, 0, sizeof(ch->extravol));
		return;
	}

// calculate distance attenuation and speaker separation
	VectorSubtract(ch->origin, listener_origin, source_vec);
	channels = shm->channels;
	if (channels > 2)
	{
		SND_SpatializeSurround (ch, channels, source_vec);
		return;
	}

	dist = VectorNormalize(source_vec) * ch->dist_mult;
	dot = DotProduct(listener_right, source_vec);
	if (channels == 1)
	{
		rscale = 1.0;
		lscale = 1.0;
	}
	else
	{
		rscale = 1.0 + dot;
		lscale = 1.0 - dot;
	}

// add in distance effect
	scale = (1.0 - dist) * rscale;
	ch->rightvol = (int) (ch->master_vol * scale);
	if (ch->rightvol < 0)
		ch->rightvol = 0;

	scale = (1.0 - dist) * lscale;
	ch->leftvol = (int) (ch->master_vol * scale);
	if (ch->leftvol < 0)
		ch->leftvol = 0;
}


// =======================================================================
// Start a sound effect
// =======================================================================

int		snd_mute_starts;	/* see q_sound.h; GitHub #76 */

void S_StartSound (int entnum, int entchannel, sfx_t *sfx, vec3_t origin, float fvol, float attenuation)
{
	channel_t	*target_chan, *check;
	sfxcache_t	*sc;
	int		ch_idx;
	int		skip;
//	qboolean	skip_dist_check = false;

	if (!sound_started)
		return;

	if (!sfx)
		return;

	if (nosound.integer || snd_mute_starts)
		return;

// pick a channel to play on
	target_chan = SND_PickChannel(entnum, entchannel);
	if (!target_chan)
		return;

	if (attenuation == 4)	// Looping sound- always play
	{
	//	skip_dist_check = true;
		attenuation = 1;	// was 3 - static
	}

// spatialize
	memset (target_chan, 0, sizeof(*target_chan));
	VectorCopy(origin, target_chan->origin);
	target_chan->dist_mult = attenuation / sound_nominal_clip_dist;
	target_chan->master_vol = (int) (fvol * 255);
	target_chan->entnum = entnum;
	target_chan->entchannel = entchannel;
	SND_Spatialize(target_chan);

#if 0	/* Allow initially silent channels to be active */
	/* because the player might teleport to them.   */
	if (!skip_dist_check)
	{
		if (!target_chan->leftvol && !target_chan->rightvol)
			return;		// not audible at all
	}
#endif

// new channel
	sc = S_LoadSound (sfx);
	if (!sc)
	{
		target_chan->sfx = NULL;
		return;		// couldn't load the sound's data
	}

	target_chan->sfx = sfx;
	target_chan->pos = 0.0;
	target_chan->end = paintedtime + sc->length;

// if an identical sound has also been started this frame, offset the pos
// a bit to keep it from just making the first one louder
	check = &snd_channels[NUM_AMBIENTS];
	for (ch_idx = NUM_AMBIENTS; ch_idx < NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS; ch_idx++, check++)
	{
		if (check == target_chan)
			continue;
		if (check->sfx == sfx && !check->pos)
		{
			/*
			skip = rand () % (int)(0.1 * shm->speed);
			if (skip >= target_chan->end)
				skip = target_chan->end - 1;
			*/
			/* LordHavoc: fixed skip calculations */
			skip = 0.1 * shm->speed; /* 0.1 * sc->speed */
			if (skip > sc->length)
				skip = sc->length;
			if (skip > 0)
				skip = rand() % skip;
			target_chan->pos += skip;
			target_chan->end -= skip;
			break;
		}
	}
}

void S_StopSound (int entnum, int entchannel)
{
	int	i;

	for (i = NUM_AMBIENTS; i < NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS; i++)
	{
		if (snd_channels[i].entnum == entnum
			&& ((!entchannel) || snd_channels[i].entchannel == entchannel))	// 0 matches any
		{
			snd_channels[i].end = 0;
			snd_channels[i].sfx = NULL;
			if (entchannel)
				return;	//got a match, not looking for more.
		}
	}
}

void S_UpdateSoundPos (int entnum, int entchannel, vec3_t origin)
{
	int	i;

	for (i = NUM_AMBIENTS; i < NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS; i++)
	{
		if (snd_channels[i].entnum == entnum
			&& snd_channels[i].entchannel == entchannel)
		{
			VectorCopy(origin, snd_channels[i].origin);
			return;
		}
	}
}

void S_StopAllSounds (qboolean clear)
{
	int		i;

	if (!sound_started)
		return;

	total_channels = MAX_DYNAMIC_CHANNELS + NUM_AMBIENTS;	// no statics
	static_gain_end = 0;

	for (i = 0; i < MAX_CHANNELS; i++)
	{
		if (snd_channels[i].sfx)
			snd_channels[i].sfx = NULL;
	}

	memset(snd_channels, 0, MAX_CHANNELS * sizeof(channel_t));

	if (clear)
		S_ClearBuffer ();
}

static void S_StopAllSoundsC (void)
{
	S_StopAllSounds (true);
}

void S_ClearBuffer (void)
{
	int		clear;

	if (!sound_started || !shm)
		return;

	IN_GPRumble(0.0f, 0.0f, 0);	/* stop controller rumble on level change / disconnect */

	qsnd_driver->LockBuffer ();
	if (! shm->buffer)
	{
		/* Must not return while holding the lock: LockBuffer and Submit
		 * are a pair, and for the SDL driver they are a real
		 * SDL_LockAudioStream / SDL_UnlockAudioStream.  Bailing out here
		 * left the stream locked forever, wedging the audio callback
		 * thread.  Latent only because shm->buffer is currently cleared
		 * solely on shutdown, where shm itself is NULLed too — but the
		 * check exists precisely because a driver may invalidate the
		 * buffer, and then this would be a live deadlock.  uhexen2-fqre. */
		qsnd_driver->Submit ();
		return;
	}

	s_rawend = 0;

	if (shm->samplebits == 8 && !shm->signed8)
		clear = 0x80;
	else
		clear = 0;

	memset(shm->buffer, clear, shm->samples * shm->samplebits / 8);

	qsnd_driver->Submit ();
}


/*
=================
S_StaticSound
=================
*/
void S_StaticSound (sfx_t *sfx, vec3_t origin, float vol, float attenuation)
{
	channel_t	*ss;
	sfxcache_t		*sc;

	if (!sfx)
		return;

	if (total_channels == MAX_CHANNELS)
	{
		Con_Printf ("%s: MAX_CHANNELS reached\n", __thisfunc__);
	//	Con_Printf (" failed at (%.2f, %.2f, %.2f)\n",origin[0],origin[1],origin[2]);
		return;
	}

	static_owner[total_channels] = NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS;
	ss = &snd_channels[total_channels];
	total_channels++;

	sc = S_LoadSound (sfx);
	if (!sc)
		return;

	if (sc->loopstart == -1)
	{
		Con_Printf ("Sound %s not looped\n", sfx->name);
		return;
	}

	ss->sfx = sfx;
	VectorCopy (origin, ss->origin);
	ss->master_vol = (int)vol;
	ss->dist_mult = (attenuation / 64) / sound_nominal_clip_dist;
	ss->end = paintedtime + sc->length;

	SND_Spatialize (ss);
}


//=============================================================================

/*
===================
S_UpdateAmbientSounds
===================
*/
static void S_UpdateAmbientSounds (void)
{
	mleaf_t		*l;
	int		vol, ambient_channel;
	channel_t	*chan;

// calc ambient sound levels
	if (!cl.worldmodel || cls.state != ca_active)
		return;

	l = ambient_level.value ? Mod_PointInLeaf (listener_origin, cl.worldmodel) : NULL;
	if (!l)
	{
		for (ambient_channel = 0; ambient_channel < NUM_AMBIENTS; ambient_channel++)
			snd_channels[ambient_channel].sfx = NULL;
		return;
	}

	for (ambient_channel = 0; ambient_channel < NUM_AMBIENTS; ambient_channel++)
	{
		chan = &snd_channels[ambient_channel];
		chan->sfx = ambient_sfx[ambient_channel];

		vol = (int) (ambient_level.value * l->ambient_sound_level[ambient_channel]);
		if (vol < 8)
			vol = 0;

	// don't adjust volume too fast
		if (chan->master_vol < vol)
		{
			chan->master_vol += (int) (host_frametime * ambient_fade.value);
			if (chan->master_vol > vol)
				chan->master_vol = vol;
		}
		else if (chan->master_vol > vol)
		{
			chan->master_vol -= (int) (host_frametime * ambient_fade.value);
			if (chan->master_vol < vol)
				chan->master_vol = vol;
		}

		chan->leftvol = chan->rightvol = chan->master_vol;
	}

	/* Underwater audio filter: ramp intensity based on leaf contents */
	{
		float uw = 0.f;
		switch (l->contents)
		{
		case CONTENTS_WATER:
		case CONTENTS_SLIME:
		case CONTENTS_LAVA:
			uw = 1.f;
			break;
		}
		S_SetUnderwaterIntensity(uw);
	}
}


/*
===================
S_RawSamples		(from QuakeII)

Streaming music support. Byte swapping
of data must be handled by the codec.
Expects data in signed 16 bit, or unsigned
8 bit format.
===================
*/
void S_RawSamples (int samples, int rate, int width, int channels, byte *data, float volume)
{
	int i;
	int src, dst;
	float scale;
	int intVolume;

	if (s_rawend < paintedtime)
		s_rawend = paintedtime;

	intVolume = (int) (256 * volume);

	/* Native-rate PCM needs volume scaling but no resampling.
	 * Process contiguous ring spans so the inner loop has no wrap. */
	if (rate == shm->speed && (channels == 1 || channels == 2) && (width == 1 || width == 2))
	{
		if (width == 1)
			intVolume *= 256;
		while (samples > 0)
		{
			int slot = s_rawend & (MAX_RAW_SAMPLES - 1);
			int span = MAX_RAW_SAMPLES - slot;
			if (span > samples)
				span = samples;
			if (width == 2)
			{
				const short *pcm = (const short *)data;
				i = 0;
#ifdef __SSE2__
				/* Each pair of signed lanes is multiplied by (gain, 0)
				 * and added, giving one full-width product per sample. */
				if (span >= 4 && (unsigned)intVolume <= 32767)
				{
					const __m128i gain = _mm_set1_epi32 (intVolume);
					for (; i + 4 <= span; i += 4)
					{
						__m128i pairs;
						__m128i *out = (__m128i *)(s_rawsamples + slot + i);
						if (channels == 2)
							pairs = _mm_loadu_si128 ((const __m128i *)(pcm + 2*i));
						else
						{
							__m128i mono = _mm_loadl_epi64 ((const __m128i *)(pcm + i));
							pairs = _mm_unpacklo_epi16 (mono, mono);
						}
						_mm_storeu_si128 (out, _mm_madd_epi16 (_mm_unpacklo_epi16 (pairs, pairs), gain));
						_mm_storeu_si128 (out + 1, _mm_madd_epi16 (_mm_unpackhi_epi16 (pairs, pairs), gain));
					}
				}
#endif
				if (channels == 2)
				{
					for (; i < span; i++)
					{
						s_rawsamples[slot+i].left = pcm[2*i] * intVolume;
						s_rawsamples[slot+i].right = pcm[2*i+1] * intVolume;
					}
				}
				else
				{
					for (; i < span; i++)
						s_rawsamples[slot+i].left = s_rawsamples[slot+i].right = pcm[i] * intVolume;
				}
			}
			else if (channels == 2)
			{
				for (i = 0; i < span; i++)
				{
					s_rawsamples[slot+i].left = (data[2*i] - 128) * intVolume;
					s_rawsamples[slot+i].right = (data[2*i+1] - 128) * intVolume;
				}
			}
			else
			{
				for (i = 0; i < span; i++)
					s_rawsamples[slot+i].left = s_rawsamples[slot+i].right = (data[i] - 128) * intVolume;
			}
			data += span * width * channels;
			s_rawend += span;
			samples -= span;
		}
		return;
	}

	scale = (float) rate / shm->speed;
	if (channels == 2 && width == 2)
	{
		for (i = 0; ; i++)
		{
			src = i * scale;
			if (src >= samples)
				break;
			dst = s_rawend & (MAX_RAW_SAMPLES - 1);
			s_rawend++;
			s_rawsamples [dst].left = ((short *) data)[src * 2] * intVolume;
			s_rawsamples [dst].right = ((short *) data)[src * 2 + 1] * intVolume;
		}
	}
	else if (channels == 1 && width == 2)
	{
		for (i = 0; ; i++)
		{
			src = i * scale;
			if (src >= samples)
				break;
			dst = s_rawend & (MAX_RAW_SAMPLES - 1);
			s_rawend++;
			s_rawsamples [dst].left = ((short *) data)[src] * intVolume;
			s_rawsamples [dst].right = ((short *) data)[src] * intVolume;
		}
	}
	else if (channels == 2 && width == 1)
	{
		intVolume *= 256;

		for (i = 0; ; i++)
		{
			src = i * scale;
			if (src >= samples)
				break;
			dst = s_rawend & (MAX_RAW_SAMPLES - 1);
			s_rawend++;
		//	s_rawsamples [dst].left = ((signed char *) data)[src * 2] * intVolume;
		//	s_rawsamples [dst].right = ((signed char *) data)[src * 2 + 1] * intVolume;
			s_rawsamples [dst].left = (((byte *) data)[src * 2] - 128) * intVolume;
			s_rawsamples [dst].right = (((byte *) data)[src * 2 + 1] - 128) * intVolume;
		}
	}
	else if (channels == 1 && width == 1)
	{
		intVolume *= 256;

		for (i = 0; ; i++)
		{
			src = i * scale;
			if (src >= samples)
				break;
			dst = s_rawend & (MAX_RAW_SAMPLES - 1);
			s_rawend++;
		//	s_rawsamples [dst].left = ((signed char *) data)[src] * intVolume;
		//	s_rawsamples [dst].right = ((signed char *) data)[src] * intVolume;
			s_rawsamples [dst].left = (((byte *) data)[src] - 128) * intVolume;
			s_rawsamples [dst].right = (((byte *) data)[src] - 128) * intVolume;
		}
	}
	else
	{
		/* Every caller passes mono or stereo today.  Anything else must still
		   advance s_rawend: BGM_UpdateStream loops until it has, so writing
		   nothing here hangs the main loop (GitHub #22 review).  Play
		   silence and say so once. */
		static qboolean	warned = false;

		if (!warned)
		{
			warned = true;
			Con_Printf ("S_RawSamples: %d channel %d-bit stream not supported, playing silence\n",
				    channels, width * 8);
		}
		for (i = 0; ; i++)
		{
			src = i * scale;
			if (src >= samples)
				break;
			dst = s_rawend & (MAX_RAW_SAMPLES - 1);
			s_rawend++;
			s_rawsamples [dst].left = 0;
			s_rawsamples [dst].right = 0;
		}
	}
}

/*
============
S_Update

Called once each time through the main loop
============
*/
void S_Update (vec3_t origin, vec3_t forward, vec3_t right, vec3_t up)
{
	static int	last_channels, last_viewentity;
	qboolean	cache_gains;
	int			i;
	int			total;
	int			nextra;
	channel_t	*ch;
	channel_t	*combine;

	if (!sound_started || (snd_blocked > 0))
		return;

	nextra = (shm->channels > 2) ? shm->channels - 2 : 0;
	/* Don't populate a cache while moving. The first repeated pose
	 * records gains and subsequent updates reuse them. */
	cache_gains = last_channels == shm->channels && last_viewentity == cl.viewentity &&
		      VectorCompare (origin, listener_origin) &&
		      VectorCompare (right, listener_right) &&
		      (!nextra || VectorCompare (forward, listener_forward));
	last_channels = shm->channels;
	last_viewentity = cl.viewentity;

	VectorCopy(origin, listener_origin);
	VectorCopy(forward, listener_forward);
	VectorCopy(right, listener_right);
	VectorCopy(up, listener_up);

// update general area ambient sound sources
	S_UpdateAmbientSounds ();

// update spatialization for static and dynamic sounds
	ch = snd_channels + NUM_AMBIENTS;
	for (i = NUM_AMBIENTS; i < total_channels; i++, ch++)
	{
		if (!ch->sfx)
			continue;
		if (cache_gains && i >= NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS && i < static_gain_end)
		{
			ch->leftvol = static_gains[i][0];
			ch->rightvol = static_gains[i][1];
			if (nextra)
				memcpy (ch->extravol, static_gains[i] + 2, nextra * sizeof(int));
		}
		else
		{
			SND_Spatialize (ch);
			if (i < NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS)
				continue;
			if (cache_gains)
			{
				static_gains[i][0] = ch->leftvol;
				static_gains[i][1] = ch->rightvol;
				if (nextra)
					memcpy (static_gains[i] + 2, ch->extravol, nextra * sizeof(int));
			}
		}
		if (!ch->leftvol && !ch->rightvol
				&& !SND_AnyNonzero (ch->extravol, nextra))
			continue;

	// try to combine static sounds with a previous channel of the same
	// sound effect so we don't mix five torches every frame

		{
			/* Resolve on first use, or if the mixer retired the owner.
			 * Even a silent earlier channel must win the search. */
			combine = &snd_channels[static_owner[i]];
			if (combine->sfx != ch->sfx)
			{
				do
					combine++;
				while (combine->sfx != ch->sfx);	/* ch itself always matches */
				static_owner[i] = combine - snd_channels;
			}
			if (combine != ch)
			{
				combine->leftvol += ch->leftvol;
				combine->rightvol += ch->rightvol;
				ch->leftvol = ch->rightvol = 0;
				SND_MoveVolumes (combine->extravol, ch->extravol, nextra);
			}
		}
	}
	static_gain_end = cache_gains ? total_channels : 0;

//
// debugging output
//
	if (snd_show.integer)
	{
		total = 0;
		ch = snd_channels;
		for (i = 0; i < total_channels; i++, ch++)
		{
			if (ch->sfx && (ch->leftvol || ch->rightvol
					|| SND_AnyNonzero (ch->extravol, nextra)) )
			{
			//	Con_Printf ("%3i %3i %s\n", ch->leftvol, ch->rightvol, ch->sfx->name);
				total++;
			}
		}

		Con_Printf ("----(%i)----\n", total);
	}

// add raw data from streamed samples
//	BGM_Update();	// moved to the main loop just before S_Update ()

// mix some sound
	S_Update_();
}

static void GetSoundtime (void)
{
	int		samplepos;
	static	int		buffers;
	static	int		oldsamplepos;
	int		fullsamples;

	fullsamples = shm->samples / shm->channels;

// it is possible to miscount buffers if it has wrapped twice between
// calls to S_Update.  Oh well.
	samplepos = qsnd_driver->GetDMAPos();

	if (samplepos < oldsamplepos)
	{
		buffers++;	// buffer wrapped

		if (paintedtime > 0x40000000)
		{	// time to chop things off to avoid 32 bit limits
			buffers = 0;
			paintedtime = fullsamples;
			S_StopAllSounds (true);
		}
	}
	oldsamplepos = samplepos;

	soundtime = buffers*fullsamples + samplepos/shm->channels;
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
	unsigned int	endtime;
	int		samps;

	if (!sound_started || (snd_blocked > 0))
		return;

	qsnd_driver->LockBuffer ();
	if (! shm->buffer)
	{
		/* Same unbalanced-lock bail-out as in S_ClearBuffer — release
		 * before returning.  uhexen2-fqre. */
		qsnd_driver->Submit ();
		return;
	}

// Updates DMA time
	GetSoundtime();

// check to make sure that we haven't overshot
	if (paintedtime < soundtime)
	{
	//	Con_Printf ("%s : overflow\n", __thisfunc__);
		paintedtime = soundtime;
	}

// mix ahead of current position
	endtime = soundtime + (unsigned int)(_snd_mixahead.value * shm->speed);
	samps = shm->samples / shm->channels;	/* frames in the ring */
	endtime = q_min(endtime, (unsigned int)(soundtime + samps));

	S_PaintChannels (endtime);

	qsnd_driver->Submit ();
}

void S_BlockSound (void)
{
/* FIXME: do we really need the blocking at the
 * driver level?
 */
	if (sound_started && ++snd_blocked == 1)
	{
		S_ClearBuffer ();
		if (shm)
			qsnd_driver->BlockSound();
	}
}

void S_UnblockSound (void)
{
	if (!sound_started || !snd_blocked)
		return;
	if (--snd_blocked == 0)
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

