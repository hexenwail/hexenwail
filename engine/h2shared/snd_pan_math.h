/*
 * snd_pan_math.h -- speaker layouts, panning and frame transfer for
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
#ifdef __SSE2__
#include <emmintrin.h>
#include <string.h>
#endif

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

static inline int SND_ClampSample16 (int val)
{
	if (val > 0x7fff)
		return 0x7fff;
	if (val < -0x8000)
		return -0x8000;
	return val;
}

/*
 * Write nframes mixed frames into the DMA ring as interleaved samples in
 * SDL channel order.  front holds the paint buffer's left/right pairs (slots
 * 0 and 1), extra holds slots 2.. at extra_stride ints per frame.  Values are
 * the mixer's <<8 fixed point; each is scaled, clamped and converted exactly
 * as the mono/stereo transfer does it.  ring_frames must be a power of two
 * (the DMA ring is ring_frames * channels samples), and frame_pos is the
 * absolute frame (paintedtime), so no frame ever straddles the wrap.
 */
static inline void SND_TransferFrames (const int *front, const int *extra, int extra_stride,
				       int nframes, int channels, int samplebits, int signed8,
				       unsigned char *buffer, int frame_pos, int ring_frames)
{
	int	i, k, val, idx;

	if (samplebits == 16)
	{
		for (i = 0; i < nframes; i++)
		{
			short *out = (short *)buffer + ((frame_pos + i) & (ring_frames - 1)) * channels;
#ifdef __SSE2__
			/* Assemble one complete frame, shift before saturating, and
			 * never read or store padding at the end of a 5.1 frame. */
			if (channels == 4 || channels == 6 || channels == 8)
			{
				const int *tail = extra + i * extra_stride;
				__m128i lr = _mm_loadl_epi64 ((const __m128i *)(front + 2*i));
				__m128i pair = _mm_loadl_epi64 ((const __m128i *)tail);
				__m128i lo = _mm_srai_epi32 (_mm_unpacklo_epi64 (lr, pair), 8);
				__m128i hi = _mm_setzero_si128 ();
				__m128i samples;

				if (channels == 8)
					hi = _mm_loadu_si128 ((const __m128i *)(tail + 2));
				else if (channels == 6)
					hi = _mm_loadl_epi64 ((const __m128i *)(tail + 2));
				samples = _mm_packs_epi32 (lo, _mm_srai_epi32 (hi, 8));
				if (channels == 8)
					_mm_storeu_si128 ((__m128i *)out, samples);
				else
				{
					_mm_storel_epi64 ((__m128i *)out, samples);
					if (channels == 6)
					{
						int rear = _mm_cvtsi128_si32 (_mm_srli_si128 (samples, 8));
						memcpy (out + 4, &rear, sizeof(rear));
					}
				}
				continue;
			}
#endif
			out[0] = (short) SND_ClampSample16 (front[2*i] >> 8);
			out[1] = (short) SND_ClampSample16 (front[2*i+1] >> 8);
			for (k = 2; k < channels; k++)
				out[k] = (short) SND_ClampSample16 (extra[i * extra_stride + k - 2] >> 8);
		}
		return;
	}

	for (i = 0; i < nframes; i++)
	{
		idx = ((frame_pos + i) & (ring_frames - 1)) * channels;
		for (k = 0; k < channels; k++)
		{
			val = (k < 2) ? front[2 * i + k] : extra[i * extra_stride + (k - 2)];
			val = SND_ClampSample16 (val >> 8);
			if (signed8)
				((signed char *) buffer)[idx + k] = (signed char) (val >> 8);
			else
				buffer[idx + k] = (unsigned char) ((val >> 8) + 128);
		}
	}
}

#endif	/* H2_SND_PAN_MATH_H */
