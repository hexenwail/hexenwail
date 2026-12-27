/* SPDX-License-Identifier: GPL-2.0-or-later
 * Fixture recorder and native callback/benchmark driver. Preserve the
 * pre-#22 identity and speaker-level cases from tools/test_snd_surround.py.
 */
#include <time.h>
#if defined(PRE_SURROUND)
#include "../../../../tools/snd_surround/snd_mix_ref.c"
#elif defined(ORACLE)
#include "original.c"
#else
#include "quakedef.h"
extern const portable_samplepair_t *hw_snd_test_front (void);
#define paintbuffer hw_snd_test_front()
#endif

static unsigned int rng_state = 1;
static unsigned int rng (void) { rng_state = rng_state * 1664525u + 1013904223u; return rng_state >> 8; }
static int rnd (int lo, int hi) { return lo + (int)(rng () % (unsigned int)(hi - lo + 1)); }
static int failures;
#define CHECK(c, ...) do { if (!(c)) { if (failures < 20) { printf ("FAIL line %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); } failures++; } } while (0)
volatile dma_t	*shm;
static dma_t	dma;
int		paintedtime, soundtime, s_rawend, total_channels;
portable_samplepair_t	s_rawsamples[MAX_RAW_SAMPLES];
channel_t	snd_channels[MAX_CHANNELS];
cvar_t sfxvolume = {.value = 0.7f};
cvar_t snd_waterfx = {.value = 1.f};
double host_frametime = 0.1;

#define RING_FRAMES 4096
static _Alignas(short) unsigned char dmabuf[RING_FRAMES * 8 * 2];
static sfx_t sfxs[9];
static int tracing;

/* One digest per snapshot. Keep the ordered requests and raw ring (including
 * sentinel bytes) without committing 125 MiB of generated audio. */
static uint64_t digest = UINT64_C(14695981039346656037);
static void record (const void *data, size_t len)
{
    const unsigned char *p = data;
    while (len--)
        digest = (digest ^ *p++) * UINT64_C(1099511628211);
}
static void integer (int x) { record (&x, sizeof(x)); }
static void checkpoint (const char *kind)
{
    printf ("%s %016llx\n", kind, (unsigned long long) digest);
    digest = UINT64_C(14695981039346656037);
}

sfxcache_t *S_LoadSound (sfx_t *s)
{
	if (tracing)
    {
        integer (s - sfxs);
        integer (paintedtime);
    }
	return s->cache.data;
}

static sfxcache_t *make_sfx (sfx_t *s, int width, int len, int loop)
{
	sfxcache_t *sc = (sfxcache_t *) calloc (1, sizeof(sfxcache_t) + len * width);
	int k;
	sc->length = len;
	sc->loopstart = loop ? rnd (0, len - 1) : -1;
	sc->speed = 11025;
	sc->width = width;
	for (k = 0; k < len; k++)
	{
		if (width == 1)
			sc->data[k] = (byte) rng ();
		else
			((short *) sc->data)[k] = (short) rnd (-32768, 32767);
	}
	free (s->cache.data);
	s->cache.data = sc;
	return sc;
}

static void setup_dma (int channels, int bits, int signed8)
{
	memset (&dma, 0, sizeof(dma));
	dma.channels = channels;
	dma.samplebits = bits;
	dma.signed8 = signed8;
	dma.speed = 11025;
	dma.samples = RING_FRAMES * channels;
	dma.submission_chunk = 1;
	dma.buffer = dmabuf;
	memset (dmabuf, 0x5a, sizeof(dmabuf));
	shm = &dma;
}

static void snapshot (void)
{
    integer (paintedtime);
    integer (total_channels);
	for (int i = 0; i < total_channels; ++i)
	{
		const channel_t *ch = &snd_channels[i];
        integer (ch->sfx ? ch->sfx - sfxs : -1);
        integer (ch->pos);
        integer (ch->end);
        integer (ch->leftvol);
        integer (ch->rightvol);
        record (ch->extravol, sizeof(ch->extravol));
	}
	/* Include unpainted slots and the sentinel beyond the ring. */
    record (dmabuf, sizeof(dmabuf));
    checkpoint ("dma");
}

static void silence (void)
{
	memset (snd_channels, 0, sizeof(snd_channels));
	total_channels = s_rawend = paintedtime = 0;
	host_frametime = 0.5;
	snd_waterfx.value = 1.f;
	S_SetUnderwaterIntensity (0.f);
	S_PaintChannels (1);
	host_frametime = 0.1;
}

static void random_mix (int channels, int bits, int signed8, int seed)
{
	int i, k, step, uw;
	rng_state = seed;
	setup_dma (channels, bits, signed8);
	silence ();
	setup_dma (channels, bits, signed8);
	sfxvolume.value = 0.25f + rnd (0, 75) / 100.f;
	SND_InitScaletable ();
	for (i = 0; i < 8; i++)
    {
        /* Pin the GCC argument order used by the original Linux corpus. */
        int loop = rnd (0, 1);
        make_sfx (&sfxs[i], (i & 1) ? 2 : 1, rnd (50, 3000), loop);
    }
	paintedtime = RING_FRAMES - 700 + rnd (0, 100);
	total_channels = 64;
	for (i = 0; i < total_channels; i++)
	{
		channel_t *ch = &snd_channels[i];
		sfxcache_t *sc;
		for (k = 0; k < SND_EXTRA_CHANNELS; k++)
			ch->extravol[k] = rnd (0, 1) ? rnd (1, 300) : 0;
		if (rnd (0, 5) == 0)
			continue;
		ch->sfx = &sfxs[rnd (0, 7)];
		sc = (sfxcache_t *) ch->sfx->cache.data;
		ch->pos = rnd (0, sc->length - 1);
		ch->end = paintedtime + sc->length - ch->pos;
		ch->leftvol = rnd (0, 3) ? rnd (0, 300) : 0;
		ch->rightvol = rnd (0, 3) ? rnd (0, 300) : 0;
	}
	for (i = 0; i < MAX_RAW_SAMPLES; i++)
	{
		s_rawsamples[i].left = rnd (-40000, 40000) * 256;
		s_rawsamples[i].right = rnd (-40000, 40000) * 256;
	}
	s_rawend = rnd (0, 3) ? paintedtime + rnd (0, 3000) : 0;
	uw = rnd (0, 2);
	for (i = 0; i < uw * 2; i++)
		S_SetUnderwaterIntensity (1.f);
	for (step = 0; step < 10; step++)
	{
		if (step == 5)
		{
			sfxvolume.value = 0.25f + rnd (0, 75) / 100.f;
			SND_InitScaletable ();
		}
		S_PaintChannels (paintedtime + rnd (1, 2600));
		snapshot ();
	}
	/* Odd start and scalar tail around the signed SIMD gain boundary.
	 * Compare the full fixed-point sums before the output clamp, too. */
	silence ();
	sfxvolume.value = 1.f;
	SND_InitScaletable ();
	total_channels = 1;
	s_rawend = 0;
	for (i = 32767; i <= 32768; i++)
	{
		snd_channels[0] = (channel_t){.sfx = &sfxs[1], .pos = 1, .end = paintedtime + 11,
			.leftvol = i, .rightvol = 173};
		S_PaintChannels (paintedtime + 11);
		snapshot ();
        record (paintbuffer, 11 * sizeof(*paintbuffer));
        checkpoint ("wide");
	}
}

/* Rates include every driver fallback, an arbitrary -mixspeed and the upper
 * limit. Use actual time slices: at high rates these cross several blocks.
 * Exercise missing and expired sounds, a partial music wrap, zero gain, dry
 * history on entering water, ramps in both directions and the fx limits. */
static void stream (int n, int bits, int signed8, int rate)
{
	setup_dma (n, bits, signed8);
	silence ();
	dma.speed = rate;
	paintedtime = MAX_RAW_SAMPLES - 9;
	s_rawend = paintedtime + 2179;
	for (int i = 0; i < MAX_RAW_SAMPLES; i++)
		s_rawsamples[i] = (portable_samplepair_t){i * 1337, -i * 299};
	total_channels = 5;
	for (int i = 0; i < 4; i++)
	{
		sfxcache_t *sc = make_sfx (&sfxs[i], i % 2 + 1, 513 + i * 13, 0);
		sc->speed = rate;
		sc->loopstart = i == 2 ? -1 : 29;
		snd_channels[i] = (channel_t){.sfx = &sfxs[i], .leftvol = i == 3 ? 0 : 355,
			.rightvol = i == 3 ? 0 : 151, .extravol = {251, 255, 7, 19, 29, 281},
			.end = paintedtime + (i ? -3 : sc->length)};
	}
	snd_channels[4] = (channel_t){.sfx = &sfxs[8], .leftvol = 127, .pos = 7, .end = paintedtime + 84};
	S_PaintChannels (paintedtime - 1);
	S_PaintChannels (paintedtime);
	for (int step = 0; step < 6; step++)
	{
		sfxvolume.value = step == 2 ? 0.f : 0.734375f;
		SND_InitScaletable ();
		snd_waterfx.value = step == 5 ? -1.f : 3.f;
		host_frametime = step == 1 || step == 4 ? 0.013 : 0.5;
		S_SetUnderwaterIntensity (step != 0 && step != 4);
		S_PaintChannels (paintedtime + (step == 0 ? 11 : rate / 40));
		snapshot ();
	}
}

static int conv (int sum, int bits, int signed8)
{
	int val = sum >> 8;
	if (val > 32767) val = 32767;
	if (val < -32768) val = -32768;
	if (bits == 16) return val;
	return signed8 ? (val >> 8) : (val >> 8) + 128;
}

static int read_slot (int frame, int k, int n, int bits, int signed8)
{
	int idx = (frame & (RING_FRAMES - 1)) * n + k;
	if (bits == 16) return ((short *) dmabuf)[idx];
	return signed8 ? ((signed char *) dmabuf)[idx] : dmabuf[idx];
}

/* What one channel adds to slot k at frame offset i, in the mixer's units. */
static int contrib (const channel_t *ch, const sfxcache_t *sc, int pos0, int i, int k)
{
	int vol = (k == 0) ? ch->leftvol : (k == 1) ? ch->rightvol : ch->extravol[k - 2];
	if (sc->width == 1)
	{
		int d = sc->data[pos0 + i];
		int v = vol > 255 ? 255 : vol;
		int scale = (v >> 3) * 8 * 256 * sfxvolume.value;
		return ((d < 128) ? d : d - 256) * scale;
	}
	return ((short *) sc->data)[pos0 + i] * ((vol * (int) (sfxvolume.value * 256)) >> 8);
}

static void reset_channels (void)
{
	memset (snd_channels, 0, sizeof(snd_channels));
	total_channels = 3;
	s_rawend = 0;
}

/* Paints [start, start + total) in uneven calls, checks every slot of every
 * frame against the sum of the channels' contributions, and that the frames
 * around it were not written. */
static void run_case (const char *what, int n, int bits, int signed8, int nch,
		      sfxcache_t **scs, int *pos0, int music, int extras_equal_front)
{
	int start = RING_FRAMES - 300, total = 1500, i, k, c, bad = 0, sentinel_bad = 0;
	int before = (start - 1) & (RING_FRAMES - 1), after = (start + total) & (RING_FRAMES - 1);

	setup_dma (n, bits, signed8);
	paintedtime = start;
	if (music)
		s_rawend = start + total;
	S_PaintChannels (start + 700);
	S_PaintChannels (start + total);
	for (i = 0; i < total && bad < 3; i++)
	{
		for (k = 0; k < n; k++)
		{
			int sum = 0, want, got;
			if (music && k < 2)
			{
				int s = (start + i) & (MAX_RAW_SAMPLES - 1);
				sum = k ? s_rawsamples[s].right : s_rawsamples[s].left;
			}
			for (c = 0; c < nch; c++)
				sum += contrib (&snd_channels[c], scs[c], pos0[c], i, k);
			want = conv (sum, bits, signed8);
			got = read_slot (start + i, k, n, bits, signed8);
			if (extras_equal_front)
				want = read_slot (start + i, 0, n, bits, signed8);
			if (got != want)
			{
				CHECK (0, "%s: %d ch %d-bit%s frame %d slot %d: got %d want %d", what, n, bits,
				       signed8 ? " S8" : "", i, k, got, want);
				bad++;
				break;
			}
		}
	}
	for (k = 0; k < n * bits / 8; k++)
	{
		if (dmabuf[before * n * bits / 8 + k] != 0x5a || dmabuf[after * n * bits / 8 + k] != 0x5a)
			sentinel_bad = 1;
	}
	CHECK (!sentinel_bad, "%s: %d ch %d-bit: wrote outside the painted frames", what, n, bits);
}

/* Short stereo writes straddling the DMA wrap: vary the tail on both sides,
 * including fractional negative samples and both saturation boundaries. */
static void stereo16_wrap (void)
{
	static const int levels[] = {
		-8388609, -8388608, -8388352, -257, -1, 0, 255, 256,
		8388351, 8388607, 8388608, 16777216
	};
	int span, i, k;

	reset_channels ();
	for (span = 4; span <= 7; span++)
	{
		int start = RING_FRAMES - span;
		setup_dma (2, 16, 0);
		paintedtime = start;
		s_rawend = start + 11;
		for (i = 0; i < 11; i++)
		{
			int s = (start + i) & (MAX_RAW_SAMPLES - 1);
			s_rawsamples[s].left = levels[2*i % 12];
			s_rawsamples[s].right = levels[(2*i + 1) % 12];
		}
		S_PaintChannels (s_rawend);
		for (i = -1; i <= 11; i++)
		{
			for (k = 0; k < 2; k++)
			{
				int want = (i == -1 || i == 11) ? 0x5a5a : conv (levels[(2*i + k) % 12], 16, 0);
				CHECK (read_slot (start + i, k, 2, 16, 0) == want,
					"stereo wrap: span %d frame %d slot %d expected %d", span, i, k, want);
			}
		}
	}
}

static int levels (void)
{
	static const int ns[] = { 4, 6, 8 };
	static const int fmts[][2] = { { 16, 0 }, { 8, 0 }, { 8, 1 } };
	int ni, fi, k, i;

	stereo16_wrap ();
	sfxvolume.value = 0.7f;	/* not 1: the volume must reach every slot */
	for (ni = 0; ni < 3; ni++)
	{
		for (fi = 0; fi < 3; fi++)
		{
			int n = ns[ni], bits = fmts[fi][0], s8 = fmts[fi][1];
			sfxcache_t *scs[3];
			int pos0[3];

			SND_InitScaletable ();

			/* layout: a distinct level per slot, from a 16-bit and an 8-bit sound */
			reset_channels ();
			for (i = 0; i < 2; i++)
			{
				channel_t *ch = &snd_channels[i];
				scs[i] = make_sfx (&sfxs[i], i ? 1 : 2, 4000, 0);
				ch->sfx = &sfxs[i];
				pos0[i] = ch->pos = 100 * i;
				ch->end = RING_FRAMES - 300 + scs[i]->length - ch->pos;
				for (k = 0; k < n; k++)
				{
					int v = 20 + 25 * k + 7 * i;
					if (k == 0) ch->leftvol = v; else if (k == 1) ch->rightvol = v; else ch->extravol[k - 2] = v;
				}
			}
			run_case ("interleave", n, bits, s8, 2, scs, pos0, 0, 0);

			/* Both front gains round to zero, but the surround mix
			 * and the playback cursor must still progress. */
			for (i = 0; i < 2; i++)
			{
				channel_t *ch = &snd_channels[i];
				ch->pos = pos0[i];
				ch->leftvol = ch->rightvol = i ? 7 : 1;
				ch->extravol[0] = ch->leftvol;
			}
			run_case ("silent fronts", n, bits, s8, 2, scs, pos0, 0, 0);
			for (i = 0; i < 2; i++)
				CHECK (snd_channels[i].pos == pos0[i] + 1500, "silent front cursor %d", i);

			/* clamp: three loud channels overflow every slot */
			reset_channels ();
			for (i = 0; i < 3; i++)
			{
				channel_t *ch = &snd_channels[i];
				int j;
				scs[i] = make_sfx (&sfxs[i], 2, 4000, 0);
				for (j = 0; j < 4000; j++)
					((short *) scs[i]->data)[j] = (j & 64) ? 32767 : -32768;
				ch->sfx = &sfxs[i];
				pos0[i] = ch->pos = 0;
				ch->end = RING_FRAMES - 300 + 4000;
				ch->leftvol = ch->rightvol = 255;
				for (k = 0; k < SND_EXTRA_CHANNELS; k++)
					ch->extravol[k] = 255;
			}
			run_case ("clamp", n, bits, s8, 3, scs, pos0, 0, 0);

			/* music: a stereo stream stays on the front pair */
			reset_channels ();
			for (i = 0; i < MAX_RAW_SAMPLES; i++)
			{
				s_rawsamples[i].left = rnd (-40000, 40000) * 256;
				s_rawsamples[i].right = rnd (-40000, 40000) * 256;
			}
			run_case ("music", n, bits, s8, 0, scs, pos0, 1, 0);
		}
	}

	/* underwater: every slot filtered as the front pair is */
	for (ni = 0; ni < 3; ni++)
	{
		sfxcache_t *scs[1];
		int pos0[1] = { 0 };
		int n = ns[ni];
		channel_t *ch = &snd_channels[0];

		/* dry, then a silent paint, so every slot's filter starts at 0 */
		for (i = 0; i < 4; i++)
			S_SetUnderwaterIntensity (0.f);
		reset_channels ();
		setup_dma (n, 16, 0);
		S_PaintChannels (paintedtime + 64);
		for (i = 0; i < 4; i++)
			S_SetUnderwaterIntensity (1.f);
		reset_channels ();
		scs[0] = make_sfx (&sfxs[0], 2, 4000, 0);
		ch->sfx = &sfxs[0];
		ch->end = RING_FRAMES - 300 + 4000;
		ch->leftvol = ch->rightvol = 100;
		for (k = 0; k < SND_EXTRA_CHANNELS; k++)
			ch->extravol[k] = 100;
		run_case ("underwater", n, 16, 0, 1, scs, pos0, 0, 1);
	}

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}

static void bench (int n, int width)
{
	setup_dma (n, 16, 0);
	silence ();
	sfxvolume.value = 0.7f;
	SND_InitScaletable ();
	total_channels = 48;
	for (int i = 0; i < 8; i++)
		make_sfx (&sfxs[i], width, 2048, 0)->loopstart = 0;
	for (int i = 0; i < total_channels; i++)
	{
		channel_t *ch = &snd_channels[i];
		ch->sfx = &sfxs[i % 8];
		ch->leftvol = 251 - i;
		ch->rightvol = 132 + i;
		ch->end = paintedtime + 2048;
		if (n > 2)
			ch->extravol[i % (n - 2)] = 91;
	}
	/* CPU time, best of three warm batches. Same active voices and DMA
	 * writes in both implementations; no setup or checks in the timed loop. */
	S_PaintChannels (paintedtime + 2048);
	double best = 1e9;
	for (int r = 0; r < 3; r++)
	{
		clock_t start = clock ();
		for (int i = 0; i < 100; i++)
			S_PaintChannels (paintedtime + 2048);
		double ns = (clock () - start) * 1e9 / (CLOCKS_PER_SEC * 204800.);
		if (ns < best)
			best = ns;
	}
	printf ("%dch-%dbit %.3f\n", n, width * 8, best);
}

/* ALSA asks for a power of two, but warns and continues if the device
 * returns a different size. Exercise the absolute and incremental masks. */
static void alsa_ring (int n, int bits, int signed8)
{
	setup_dma (n, bits, signed8);
	silence ();
	dma.samples = 3000 * n;
	paintedtime = 2998;
	s_rawend = paintedtime + 1089;
	for (int i = paintedtime; i < s_rawend; i++)
		s_rawsamples[i] = (portable_samplepair_t){i * 421, -i * 1331};
	S_PaintChannels (s_rawend);
	snapshot ();
}

int main (int argc, char **argv)
{
	static const int seeds[] = {1, 7, 42, 1999, 31337, 65535};
	static const int rates[] = {44100, 48000, 22050, 11025, 96000, 24000, 16000, 8000, 37891, 192000};
	static const int outputs[] = {1, 2, 4, 6, 8};
	if (argc == 1)
		return levels ();
	if (!strcmp (argv[1], "bench"))
	{
		bench (2, 1);
		bench (2, 2);
		bench (6, 1);
		bench (8, 2);
		return 0;
	}
	tracing = 1;
	for (size_t i = 0; i < sizeof(outputs) / sizeof(*outputs); i++)
	{
		int n = outputs[i];
		if (n > atoi (argv[1]))
			break;
		for (int fmt = 0; fmt < 3; fmt++)
		{
			int bits = fmt ? 8 : 16, s8 = fmt == 2;
			for (size_t j = 0; j < sizeof(seeds) / sizeof(*seeds); j++)
				random_mix (n, bits, s8, seeds[j]);
			for (size_t j = 0; j < sizeof(rates) / sizeof(*rates); j++)
				stream (n, bits, s8, rates[j]);
			if (n <= 2)
				alsa_ring (n, bits, s8);
		}
	}
	return fflush (stdout) == EOF || ferror (stdout);
}
