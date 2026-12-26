/* Frozen engine/h2shared/snd_mix.c and the transfer section of snd_pan_math.h. */
/* snd_mix.c -- portable code to mix sounds for snd_dma.c.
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
#ifdef __SSE2__
#include <emmintrin.h>
#endif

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

#define	PAINTBUFFER_SIZE	2048
ASM_LINKAGE_BEGIN /* global vars referenced by asm */
static portable_samplepair_t paintbuffer[PAINTBUFFER_SIZE];
static int		snd_scaletable[32][256];
static int		*snd_p, snd_linear_count;
short		*snd_out;
ASM_LINKAGE_END

static int	snd_vol;

/* Output slots 2.. of a -sndchannels 4/6/8 mix, frame for frame with
 * paintbuffer, which keeps the front pair.  Untouched while shm->channels <= 2. */
static int	paintextra[PAINTBUFFER_SIZE][SND_EXTRA_CHANNELS];

/* Underwater low-pass filter state (ported from Ironwail) */
static struct {
	float	intensity;	/* 0 = dry, 1 = fully submerged */
	float	alpha;		/* IIR coefficient, derived from intensity */
	float	accum[2];	/* persistent left/right filter state */
	float	accum_extra[SND_EXTRA_CHANNELS];	/* the same, slots 2.. */
} underwater = {0.f, 1.f, {0.f, 0.f}, {0.f}};

void S_SetUnderwaterIntensity (float target)
{
	target *= CLAMP (0.f, snd_waterfx.value, 2.f);
	if (underwater.intensity < target)
	{
		underwater.intensity += host_frametime * 4.f;
		underwater.intensity = q_min (underwater.intensity, target);
	}
	else if (underwater.intensity > target)
	{
		underwater.intensity -= host_frametime * 4.f;
		underwater.intensity = q_max (underwater.intensity, target);
	}
	else
		return;	/* alpha already corresponds to this intensity */
	underwater.alpha = exp (-underwater.intensity * log (12.f));
}

static void S_UnderwaterFilter (int count)
{
	int i;
	if (!underwater.intensity)
	{
		if (count > 0)
		{
			underwater.accum[0] = paintbuffer[count-1].left;
			underwater.accum[1] = paintbuffer[count-1].right;
		}
		return;
	}
	for (i = 0; i < count; i++)
	{
		underwater.accum[0] += underwater.alpha * (paintbuffer[i].left  - underwater.accum[0]);
		underwater.accum[1] += underwater.alpha * (paintbuffer[i].right - underwater.accum[1]);
		paintbuffer[i].left  = (int) underwater.accum[0];
		paintbuffer[i].right = (int) underwater.accum[1];
	}
}

/* S_UnderwaterFilter for the extra slots of a multichannel mix. */
static void S_UnderwaterFilterExtra (int count, int nextra)
{
	int i, k;
	if (!underwater.intensity)
	{
		if (count > 0)
		{
			for (k = 0; k < nextra; k++)
				underwater.accum_extra[k] = paintextra[count-1][k];
		}
		return;
	}
	for (i = 0; i < count; i++)
	{
		for (k = 0; k < nextra; k++)
		{
			underwater.accum_extra[k] += underwater.alpha * (paintextra[i][k] - underwater.accum_extra[k]);
			paintextra[i][k] = (int) underwater.accum_extra[k];
		}
	}
}

#if	!id386
static void Snd_WriteLinearBlastStereo16 (void)
{
	int	i = 0;

#ifdef __SSE2__
	/* Four interleaved frames: shift in 32 bits, then saturate to signed
	 * 16-bit samples. Either end of a ring wrap can be unaligned. */
	for (; i + 8 <= snd_linear_count; i += 8)
	{
		__m128i a = _mm_loadu_si128 ((const __m128i *) (snd_p + i));
		__m128i b = _mm_loadu_si128 ((const __m128i *) (snd_p + i + 4));
		a = _mm_srai_epi32 (a, 8);
		b = _mm_srai_epi32 (b, 8);
		_mm_storeu_si128 ((__m128i *) (snd_out + i), _mm_packs_epi32 (a, b));
	}
#endif
	for (; i < snd_linear_count; i++)
		snd_out[i] = (short) SND_ClampSample16 (snd_p[i] >> 8);
}
#endif

static void S_TransferStereo16 (int endtime)
{
	int		lpos;
	int		lpaintedtime;

	snd_p = (int *) paintbuffer;
	lpaintedtime = paintedtime;

	while (lpaintedtime < endtime)
	{
	// handle recirculating buffer issues
		lpos = lpaintedtime & ((shm->samples >> 1) - 1);

		snd_out = (short *)shm->buffer + (lpos << 1);

		snd_linear_count = (shm->samples >> 1) - lpos;
		if (lpaintedtime + snd_linear_count > endtime)
			snd_linear_count = endtime - lpaintedtime;

		snd_linear_count <<= 1;

	// write a linear blast of samples
		Snd_WriteLinearBlastStereo16 ();

		snd_p += snd_linear_count;
		lpaintedtime += (snd_linear_count >> 1);
	}
}

static void S_TransferPaintBuffer (int endtime)
{
	int	out_idx, out_mask;
	int	count, step, val;
	int	*p;

	if (shm->samplebits == 16 && shm->channels == 2)
	{
		S_TransferStereo16 (endtime);
		return;
	}

#if id68k
	if (shm->channels == 2 && ((shm->samplebits == 8 && (shm->signed8 & 2)) || shm->samplebits == 16))
	{
		S_TransferStereoAmiga (endtime);
		return;
	}
#endif

	if (shm->channels > 2)
	{	/* the ring is a power-of-two number of whole frames (snd_sdl.c) */
		SND_TransferFrames ((const int *) paintbuffer, &paintextra[0][0], SND_EXTRA_CHANNELS,
				    endtime - paintedtime, shm->channels, shm->samplebits,
				    shm->signed8, shm->buffer, paintedtime,
				    shm->samples / shm->channels);
		return;
	}

	p = (int *) paintbuffer;
	count = (endtime - paintedtime) * shm->channels;
	out_mask = shm->samples - 1;
	out_idx = paintedtime * shm->channels & out_mask;
	step = 3 - shm->channels;

	if (shm->samplebits == 16)
	{
		short *out = (short *)shm->buffer;
		while (count--)
		{
			val = *p >> 8;
			p+= step;
			if (val > 0x7fff)
				val = 0x7fff;
			else if (val < (short)0x8000)
				val = (short)0x8000;
			out[out_idx] = val;
			out_idx = (out_idx + 1) & out_mask;
		}
	}
	else if (shm->samplebits == 8 && !shm->signed8)
	{
		unsigned char *out = shm->buffer;
		while (count--)
		{
			val = *p >> 8;
			p+= step;
			if (val > 0x7fff)
				val = 0x7fff;
			else if (val < (short)0x8000)
				val = (short)0x8000;
			out[out_idx] = (val >> 8) + 128;
			out_idx = (out_idx + 1) & out_mask;
		}
	}
	else if (shm->samplebits == 8)	/* S8 format, e.g. with Amiga AHI */
	{
		signed char *out = (signed char *) shm->buffer;
		while (count--)
		{
			val = *p >> 8;
			p+= step;
			if (val > 0x7fff)
				val = 0x7fff;
			else if (val < (short)0x8000)
				val = (short)0x8000;
			out[out_idx] = (val >> 8);
			out_idx = (out_idx + 1) & out_mask;
		}
	}
}


/*
===============================================================================

CHANNEL MIXING

===============================================================================
*/

#if	!id386
static void SND_PaintChannelFrom8 (channel_t *ch, sfxcache_t *sc, int endtime);
#endif
static void SND_PaintChannelFrom16 (channel_t *ch, sfxcache_t *sc, int endtime);
static void SND_PaintExtra (channel_t *ch, sfxcache_t *sc, int count, int nextra);

void S_PaintChannels (int endtime)
{
	int		i;
	int		end, ltime, count;
	int		nextra;
	channel_t	*ch;
	sfxcache_t	*sc;

	snd_vol = sfxvolume.value * 256;
	nextra = (shm->channels > 2) ? shm->channels - 2 : 0;

	while (paintedtime < endtime)
	{
	// if paintbuffer is smaller than DMA buffer
		end = endtime;
		if (endtime - paintedtime > PAINTBUFFER_SIZE)
			end = paintedtime + PAINTBUFFER_SIZE;

	// clear the paint buffer
		if (s_rawend <= paintedtime)
		{	// clear
			memset(paintbuffer, 0, (end - paintedtime) * sizeof(portable_samplepair_t));
		}
		else
		{	// copy from the streaming sound source
			int stop = (end < s_rawend) ? end : s_rawend;
			int copied = 0;
			int available = stop - paintedtime;
			while (copied < available)
			{
				int slot = (paintedtime + copied) & (MAX_RAW_SAMPLES - 1);
				int span = MAX_RAW_SAMPLES - slot;
				if (span > available - copied)
					span = available - copied;
				memcpy (paintbuffer + copied, s_rawsamples + slot,
					span * sizeof (*paintbuffer));
				copied += span;
			}
			if (stop < end)
				memset (paintbuffer + copied, 0, (end - stop) * sizeof (*paintbuffer));
		}
		/* streamed music is stereo: it stays on the front pair */
		if (nextra)
			memset (paintextra, 0, (end - paintedtime) * sizeof(paintextra[0]));

	// paint in the channels.
		ch = snd_channels;
		for (i = 0; i < total_channels; i++, ch++)
		{
			if (!ch->sfx)
				continue;
			if (!ch->leftvol && !ch->rightvol
					&& !SND_AnyNonzero (ch->extravol, nextra))
				continue;
			sc = S_LoadSound (ch->sfx);
			if (!sc)
				continue;

			ltime = paintedtime;

			while (ltime < end)
			{	// paint up to end
				if (ch->end < end)
					count = ch->end - ltime;
				else
					count = end - ltime;

				if (count > 0)
				{
					if (nextra)	/* before the front pair, which advances ch->pos */
						SND_PaintExtra (ch, sc, count, nextra);
					if (sc->width == 1)
						SND_PaintChannelFrom8(ch, sc, count);
					else
						SND_PaintChannelFrom16(ch, sc, count);

					ltime += count;
				}

			// if at end of loop, restart
				if (ltime >= ch->end)
				{
					if (sc->loopstart >= 0)
					{
						ch->pos = sc->loopstart;
						ch->end = ltime + sc->length - ch->pos;
					}
					else
					{	// channel just stopped
						ch->sfx = NULL;
						break;
					}
				}
			}
		}

	// underwater low-pass filter
		S_UnderwaterFilter(end - paintedtime);
		if (nextra)
			S_UnderwaterFilterExtra (end - paintedtime, nextra);

	// transfer out according to DMA format
		S_TransferPaintBuffer(end);
		paintedtime = end;
	}
}

void SND_InitScaletable (void)
{
	int		i, j;
	int		scale;

	for (i = 0; i < 32; i++)
	{
		scale = i * 8 * 256 * sfxvolume.value;
		for (j = 0; j < 256; j++)
		{
		/* When compiling with gcc-4.1.0 at optimisations O1 and
		   higher, the tricky signed char type conversion is not
		   guaranteed. Therefore we explicity calculate the signed
		   value from the index as required. From Kevin Shanahan.
		   See: http://gcc.gnu.org/bugzilla/show_bug.cgi?id=26719
		*/
		//	snd_scaletable[i][j] = ((signed char)j) * scale;
			snd_scaletable[i][j] = ((j < 128) ?  j : j - 256) * scale;
		}
	}
}


#if	!id386

static void SND_PaintChannelFrom8 (channel_t *ch, sfxcache_t *sc, int count)
{
	int	data;
	int		*lscale, *rscale;
	unsigned char	*sfx;
	int		i;

	if (ch->leftvol > 255)
		ch->leftvol = 255;
	if (ch->rightvol > 255)
		ch->rightvol = 255;

	lscale = snd_scaletable[ch->leftvol >> 3];
	rscale = snd_scaletable[ch->rightvol >> 3];
	/* Entry 1 is the row's gain. A silent front pair still consumes
	 * samples, including when only the surround speakers are audible. */
	if (!lscale[1] && !rscale[1])
	{
		ch->pos += count;
		return;
	}
	sfx = (unsigned char *)sc->data + ch->pos;

	i = 0;
#ifdef __SSE2__
	/* Column 1 of each row is the exact gain.
	 * Split it into low byte and signed high part so pmaddwd computes
	 * sample * lo + (sample * 256) * hi without narrowing the gain. */
	if (count >= 8 && (unsigned)lscale[1] < (1u << 23) && (unsigned)rscale[1] < (1u << 23))
	{
		const __m128i lg = _mm_set1_epi32 ((lscale[1] & 255) | (lscale[1] >> 8 << 16));
		const __m128i rg = _mm_set1_epi32 ((rscale[1] & 255) | (rscale[1] >> 8 << 16));
		for (; i + 8 <= count; i += 8)
		{
			__m128i bytes = _mm_loadl_epi64 ((const __m128i *)(sfx + i));
			__m128i high = _mm_unpacklo_epi8 (_mm_setzero_si128 (), bytes);
			__m128i low = _mm_srai_epi16 (high, 8);
			__m128i a = _mm_unpacklo_epi16 (low, high);
			__m128i b = _mm_unpackhi_epi16 (low, high);
			__m128i al = _mm_madd_epi16 (a, lg), ar = _mm_madd_epi16 (a, rg);
			__m128i bl = _mm_madd_epi16 (b, lg), br = _mm_madd_epi16 (b, rg);
			__m128i *dst = (__m128i *)(paintbuffer + i);
			_mm_storeu_si128 (dst, _mm_add_epi32 (_mm_loadu_si128 (dst), _mm_unpacklo_epi32 (al, ar)));
			_mm_storeu_si128 (dst+1, _mm_add_epi32 (_mm_loadu_si128 (dst+1), _mm_unpackhi_epi32 (al, ar)));
			_mm_storeu_si128 (dst+2, _mm_add_epi32 (_mm_loadu_si128 (dst+2), _mm_unpacklo_epi32 (bl, br)));
			_mm_storeu_si128 (dst+3, _mm_add_epi32 (_mm_loadu_si128 (dst+3), _mm_unpackhi_epi32 (bl, br)));
		}
	}
#endif
	for (; i < count; i++)
	{
		data = sfx[i];
		paintbuffer[i].left += lscale[data];
		paintbuffer[i].right += rscale[data];
	}

	ch->pos += count;
}

#endif	/* !id386 */


static void SND_PaintChannelFrom16 (channel_t *ch, sfxcache_t *sc, int count)
{
	int	data;
	int	leftvol, rightvol;
	signed short	*sfx;
	int	i = 0;

	/* Scale the gains before multiplying samples to avoid overflow. */
	leftvol = ch->leftvol * snd_vol;
	rightvol = ch->rightvol * snd_vol;
	leftvol >>= 8;
	rightvol >>= 8;
	if (!leftvol && !rightvol)
	{
		ch->pos += count;
		return;
	}
	sfx = (signed short *)sc->data + ch->pos;

#ifdef __SSE2__
	/* Duplicate each mono sample into a stereo pair. Recombine both
	 * halves of the signed products before adding to the 32-bit mix.
	 * Combined static channels can have gains too large for a lane. */
	if (count >= 4 && (unsigned)(leftvol | rightvol) <= 32767)
	{
		const __m128i gains = _mm_set1_epi32 (leftvol | (rightvol << 16));
		for (; i + 4 <= count; i += 4)
		{
			__m128i mono = _mm_loadl_epi64 ((const __m128i *)(sfx + i));
			__m128i pairs = _mm_unpacklo_epi16 (mono, mono);
			__m128i lo = _mm_mullo_epi16 (pairs, gains);
			__m128i hi = _mm_mulhi_epi16 (pairs, gains);
			__m128i *dst = (__m128i *)(paintbuffer + i);
			_mm_storeu_si128 (dst, _mm_add_epi32 (_mm_loadu_si128 (dst), _mm_unpacklo_epi16 (lo, hi)));
			_mm_storeu_si128 (dst+1, _mm_add_epi32 (_mm_loadu_si128 (dst+1), _mm_unpackhi_epi16 (lo, hi)));
		}
	}
#endif
	for (; i < count; i++)
	{
		data = sfx[i];
		paintbuffer[i].left += data * leftvol;
		paintbuffer[i].right += data * rightvol;
	}

	ch->pos += count;
}


/* The extra output slots of one channel, scaled exactly as the front pair's
 * painters scale theirs, so a gain means the same level on every speaker. */
static void SND_PaintExtra (channel_t *ch, sfxcache_t *sc, int count, int nextra)
{
	int	i, k, vol;

	for (k = 0; k < nextra; k++)
	{
		if (!ch->extravol[k])
			continue;
		if (sc->width == 1)
		{
			unsigned char	*sfx = (unsigned char *)sc->data + ch->pos;
			int		*scale;

			vol = ch->extravol[k];
			if (vol > 255)
				vol = 255;
			scale = snd_scaletable[vol >> 3];
			if (!scale[1])
				continue;
			for (i = 0; i < count; i++)
				paintextra[i][k] += scale[sfx[i]];
		}
		else
		{
			signed short	*sfx = (signed short *)sc->data + ch->pos;

			vol = (ch->extravol[k] * snd_vol) >> 8;
			if (!vol)
				continue;
			for (i = 0; i < count; i++)
				paintextra[i][k] += sfx[i] * vol;
		}
	}
}
