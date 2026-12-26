/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen pre-port oracle. Compiled only in this standalone differential. */
/*
 * snd_pan_math.h -- speaker layouts and panning for
 * multichannel (4.0 / 5.1 / 7.1) DMA output, GitHub #22.
 *
 * Header-only and dependency-free (libc math only) so tools/test_snd_surround.py
 * can drive the exact functions the mixer uses without linking the engine.
 *
 * Stereo and mono never come through here: the mixer branches on
 * shm->channels > 2 before calling anything below, so the default output is
 * the pre-#22 code path, byte for byte.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */
#ifndef H2_SND_PAN_MATH_H
#define H2_SND_PAN_MATH_H

#include <math.h>

#define SND_MAX_OUTPUT_CHANNELS	8
/* Output slots beyond the front pair; channel_t keeps leftvol/rightvol for
 * slots 0 and 1 and the rest in extravol[]. */
#define SND_EXTRA_CHANNELS	(SND_MAX_OUTPUT_CHANNELS - 2)

/* Constant-power gains sum to 1 in power.  Stereo's centre (both sides at
 * master_vol) is 2 in the same units, so scale by sqrt(2) to keep a source's
 * overall loudness where stereo puts it. */
#define SND_PAN_NORM		1.41421356f

/*
 * A layout lists, per output slot in SDL3's channel order, where that speaker
 * sits: azimuth in degrees, 0 straight ahead, +90 to the listener's right,
 * +-180 behind.  The LFE slot has no position and receives no positional gain
 * (it stays silent: Hexen II's sounds carry no separate low-frequency track,
 * and a receiver doing bass management routes the mains' lows there itself).
 * ring[] is the positioned slots in ascending azimuth, the order the pairwise
 * panner walks.
 */
typedef struct
{
	int		channels;
	const char	*name;
	int		lfe;		/* slot of the LFE channel, -1 for none */
	int		nring;
	int		ring[SND_MAX_OUTPUT_CHANNELS];
	float		azimuth[SND_MAX_OUTPUT_CHANNELS];
} snd_layout_t;

/* SDL3 channel order (SDL_audio.h): 4 = FL FR BL BR; 6 = FL FR FC LFE BL BR;
 * 8 = FL FR FC LFE BL BR SL SR.  Azimuths are ITU-R BS.775 positions. */
static inline const snd_layout_t *SND_LayoutFor (int channels)
{
	static const snd_layout_t layouts[] =
	{
		{ 4, "4.0 quad", -1, 4, { 2, 0, 1, 3 },
		  { -45.f, 45.f, -135.f, 135.f } },
		{ 6, "5.1 surround", 3, 5, { 4, 0, 2, 1, 5 },
		  { -30.f, 30.f, 0.f, 0.f, -110.f, 110.f } },
		{ 8, "7.1 surround", 3, 7, { 4, 6, 0, 2, 1, 7, 5 },
		  { -30.f, 30.f, 0.f, 0.f, -150.f, 150.f, -90.f, 90.f } },
	};
	int	i;

	for (i = 0; i < (int)(sizeof(layouts) / sizeof(layouts[0])); i++)
	{
		if (layouts[i].channels == channels)
			return &layouts[i];
	}
	return NULL;
}

/* What -sndchannels accepts. */
static inline int SND_ValidChannelRequest (int channels)
{
	return channels == 2 || SND_LayoutFor (channels) != NULL;
}

static inline const char *SND_ChannelLayoutName (int channels)
{
	const snd_layout_t	*l;

	if (channels == 2)
		return "stereo";
	if (channels == 1)
		return "mono";
	l = SND_LayoutFor (channels);
	return l ? l->name : "unsupported";
}

/*
 * How many channels to mix for, given what was asked for and what the
 * playback device has.  device_channels <= 0 means the device would not say,
 * and the request stands (the audio library converts).  A device with fewer
 * channels than asked gets the largest supported layout it can carry, at
 * least stereo.  Mono and stereo requests are never changed here.
 */
static inline int SND_NegotiateChannels (int requested, int device_channels)
{
	int	n;

	if (requested <= 2 || device_channels <= 0 || device_channels >= requested)
		return requested;
	for (n = device_channels; n > 2; n--)
	{
		if (SND_LayoutFor (n))
			return n;
	}
	return 2;
}

/*
 * Pairwise constant-power panning (2-D VBAP with the tangent law replaced by
 * the sine/cosine law): the source's azimuth falls between two adjacent
 * positioned speakers, which share it with cos/sin of the fraction of the
 * way across, so the gains' squares always sum to 1.  right and forward are
 * the source direction's components along the listener's right and forward
 * vectors.  A source with no horizontal component (overhead, or at the
 * listener) reads as straight ahead, as stereo's dot of 0 puts it in
 * the middle.
 */
static inline void SND_PanGains (const snd_layout_t *l, float right, float forward,
				 float gains[SND_MAX_OUTPUT_CHANNELS])
{
	double	az, a0, span, off, t;
	int	i, s0, s1;

	for (i = 0; i < SND_MAX_OUTPUT_CHANNELS; i++)
		gains[i] = 0.f;

	az = atan2 ((double) right, (double) forward) * (180.0 / 3.14159265358979323846);
	for (i = 0; i < l->nring; i++)
	{
		s0 = l->ring[i];
		s1 = l->ring[(i + 1) % l->nring];
		a0 = l->azimuth[s0];
		span = l->azimuth[s1] - a0;
		if (span <= 0)
			span += 360.0;
		off = az - a0;
		while (off < 0)
			off += 360.0;
		while (off >= 360.0)
			off -= 360.0;
		if (off <= span)
		{
			t = off / span * (3.14159265358979323846 / 2);
			gains[s0] = (float) cos (t);
			gains[s1] = (float) sin (t);
			return;
		}
	}
}

/*
 * The 0..255-ish per-slot volumes SND_Spatialize stores for a positioned
 * source: distance-attenuated volume, pan gain and SND_PAN_NORM.
 * Like stereo's, a value can exceed 255; the 8-bit painter clamps,
 * the 16-bit one does not.
 */
static inline void SND_PanVolumes (const snd_layout_t *l, float right, float forward,
				   float volume, int vols[SND_MAX_OUTPUT_CHANNELS])
{
	float	gains[SND_MAX_OUTPUT_CHANNELS];
	int	i, v;

	SND_PanGains (l, right, forward, gains);
	for (i = 0; i < SND_MAX_OUTPUT_CHANNELS; i++)
	{
		v = (int) (volume * gains[i] * SND_PAN_NORM);
		vols[i] = (v < 0) ? 0 : v;
	}
}

static inline int SND_AnyNonzero (const int *v, int n)
{
	int	i;

	for (i = 0; i < n; i++)
	{
		if (v[i])
			return 1;
	}
	return 0;
}

/* S_Update's static-sound combining, for the extra slots: add src into dst
 * and silence src. */
static inline void SND_MoveVolumes (int *dst, int *src, int n)
{
	int	i;

	for (i = 0; i < n; i++)
	{
		dst[i] += src[i];
		src[i] = 0;
	}
}

#endif	/* H2_SND_PAN_MATH_H */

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

static sfx_t	*ambient_sfx[NUM_AMBIENTS];

static qboolean	sound_started = false;


static	cvar_t	nosound = {"nosound", "0", CVAR_NONE};
static	cvar_t	ambient_level = {"ambient_level", "0.3", CVAR_NONE};
static	cvar_t	ambient_fade = {"ambient_fade", "100", CVAR_NONE};
	cvar_t	snd_waterfx = {"snd_waterfx", "1", CVAR_ARCHIVE};
static	cvar_t	snd_noextraupdate = {"snd_noextraupdate", "0", CVAR_NONE};
static	cvar_t	snd_show = {"snd_show", "0", CVAR_NONE};
static	cvar_t	_snd_mixahead = {"_snd_mixahead", "0.1", CVAR_ARCHIVE};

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
