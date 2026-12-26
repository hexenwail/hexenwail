#!/usr/bin/env python3
"""-sndchannels 4/6/8: quad, 5.1 and 7.1 output from the DMA mixer (GitHub #22).

The default stays stereo, and stereo must stay exactly what it was.  This
checks the mixer through scripts/check-rust-snd-mix.sh and compiles the
remaining components against stubs:

  (a) stereo identity: the live mixer and SND_Spatialize against frozen
      pre-#22 copies (tools/snd_surround/), fed the same seeded random
      channels, 8- and 16-bit sounds, a music stream, underwater filtering
      and ring wraps, for stereo and mono, 16-bit, U8 and S8.  The output
      bytes, every channel's position and every volume must be identical,
      though the channels carry random surround volumes stereo must ignore;
  (b) for 4.0, 5.1 and 7.1, a source at each of 8 angles around a randomly
      oriented listener is loudest on the speaker(s) nearest it (a table in
      this file, not the engine's), with constant total power, at most two
      speakers sounding and the LFE silent; a 720-step sweep holds the
      power; the player's own sounds stay on the front pair;
  (c) the N-channel transfer, 16-bit, U8 and S8, lays every frame out
      interleaved in SDL channel order across the ring wrap with each slot's
      own level, clamps, keeps music on the front pair, filters every slot
      underwater, and writes nothing outside the painted frames;
  (e) music: the real BGM_UpdateStream and S_RawSamples, fed a looping
      tracker stream at every output channel count, fill the raw buffer
      and return (snd_xmp.c and snd_timidity.c ask their libraries for
      stereo at most), and S_RawSamples advances, silently, even for a
      channel count no caller sends, so no future codec can hang the loop;
  (d) the SDL backend (S_SDL_Init against a fake SDL) falls back to what the
      device has, in one console line, and leaves shm->channels equal to the
      stream's input format (also when re-querying the stream fails) with a ring of whole, power-of-two frames; the
      command line accepts 2/4/6/8, refuses the rest, and -sndmono wins;

The playback differential covers mix-ahead and combined static loops.
Mutation checks exercise the device, command line and codec adapters.

Stock python3, a C compiler and Rust; extended.yml.

  python3 tools/test_snd_surround.py [-v]   # -v: how each mutant was caught
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
H2 = ROOT / "engine/h2shared"
FILES = {
    "dma": H2 / "snd_dma.c",
    "pan": H2 / "snd_pan_math.h",
    "math": H2 / "mathlib.h",
    "qs": H2 / "q_sound.h",
    "sdl": H2 / "snd_sdl.c",
    "alsa": H2 / "snd_alsa.c",
    "bgm": H2 / "bgmusic.c",
    "midi": H2 / "midi_drv.h",
    "xmp": H2 / "snd_xmp.c",
    "tim": H2 / "snd_timidity.c",
}
REF_SPAT = ROOT / "tools/snd_surround/snd_spatialize_ref.c"

PRELUDE = r'''
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char byte;
typedef int qboolean;
#define true 1
#define false 0
typedef float vec_t;
typedef vec_t vec3_t[3];
#define MAX_QPATH 64
typedef struct cache_user_s { void *data; } cache_user_t;
typedef struct cvar_s { const char *name; const char *string; int flags; float value; int integer; } cvar_t;
#define id386 0
#define id68k 0
#define ASM_LINKAGE_BEGIN
#define ASM_LINKAGE_END
#define CLAMP(min,val,max) ((val) < (min) ? (min) : ((val) > (max) ? (max) : (val)))
#define q_min(a, b) (((a) < (b)) ? (a) : (b))
#define q_max(a, b) (((a) > (b)) ? (a) : (b))
static unsigned int rng_state = 1;
static unsigned int rng (void) { rng_state = rng_state * 1664525u + 1013904223u; return rng_state >> 8; }
static int rnd (int lo, int hi) { return lo + (int)(rng () % (unsigned int)(hi - lo + 1)); }
static int failures;
#define CHECK(c, ...) do { if (!(c)) { if (failures < 20) { printf ("FAIL line %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); } failures++; } } while (0)
'''

SPAT_STUBS = r'''
static struct { int viewentity; } cl = { 1 };
vec3_t	listener_origin, listener_forward, listener_right, listener_up;
volatile dma_t	*shm;
static dma_t	dma;
typedef int fixed16_t;
'''

SPAT_MAIN = r'''
static void random_listener (void)
{
	double yaw = rnd (0, 35999) / 100.0 * M_PI / 180, pitch = rnd (-8900, 8900) / 100.0 * M_PI / 180;
	double roll = rnd (-3000, 3000) / 100.0 * M_PI / 180;
	double sy = sin (yaw), cy = cos (yaw), sp = sin (pitch), cp = cos (pitch), sr = sin (roll), cr = cos (roll);
	/* AngleVectors */
	listener_forward[0] = cp * cy; listener_forward[1] = cp * sy; listener_forward[2] = -sp;
	listener_right[0] = -sr * sp * cy + cr * sy; listener_right[1] = -sr * sp * sy - cr * cy; listener_right[2] = -sr * cp;
	listener_up[0] = cr * sp * cy + sr * sy; listener_up[1] = cr * sp * sy - sr * cy; listener_up[2] = cr * cp;
	listener_origin[0] = rnd (-2000, 2000); listener_origin[1] = rnd (-2000, 2000); listener_origin[2] = rnd (-500, 500);
}

static void place (channel_t *ch, double az_deg, double d)
{
	double a = az_deg * M_PI / 180;
	int j;
	for (j = 0; j < 3; j++)
		ch->origin[j] = listener_origin[j] + d * (cos (a) * listener_forward[j] + sin (a) * listener_right[j]);
}

static int slot_vol (const channel_t *ch, int k)
{
	return (k == 0) ? ch->leftvol : (k == 1) ? ch->rightvol : ch->extravol[k - 2];
}

/* Expected loudest speaker(s) per angle, by name; written out by hand from
 * the ITU positions, not taken from the engine's table. */
static const char *names4[] = { "FL", "FR", "BL", "BR" };
static const char *names6[] = { "FL", "FR", "FC", "LFE", "BL", "BR" };
static const char *names8[] = { "FL", "FR", "FC", "LFE", "BL", "BR", "SL", "SR" };
static const int angles[8] = { 0, 45, 90, 135, 180, -135, -90, -45 };
static const char *expect4[8] = { "FL FR", "FR", "FR BR", "BR", "BL BR", "BL", "FL BL", "FL" };
static const char *expect6[8] = { "FC", "FR", "BR", "BR", "BL BR", "BL", "BL", "FL" };
static const char *expect8[8] = { "FC", "FR", "SR", "BR", "BL BR", "BL", "SL", "FL" };

static int in_set (const char *set, const char *name)
{
	char buf[64], *t;
	strcpy (buf, set);
	for (t = strtok (buf, " "); t; t = strtok (NULL, " "))
		if (!strcmp (t, name))
			return 1;
	return 0;
}

int main (void)
{
	int trial, n, ai, k, i;
	channel_t a, b;

	shm = &dma;

	/* (a) stereo and mono: bit for bit the pre-#22 spatializer */
	for (n = 1; n <= 2; n++)
	{
		dma.channels = n;
		for (trial = 0; trial < 20000; trial++)
		{
			random_listener ();
			memset (&a, 0, sizeof(a));
			a.entnum = rnd (0, 3);
			a.master_vol = rnd (0, 255);
			a.dist_mult = rnd (0, 2000) / 1000000.f;
			for (k = 0; k < 3; k++)
				a.origin[k] = listener_origin[k] + rnd (-1500, 1500);
			if (trial % 50 == 0)
				VectorCopy (listener_origin, a.origin);
			b = a;
			SND_Spatialize (&a);
			REF_SND_Spatialize (&b);
			CHECK (a.leftvol == b.leftvol && a.rightvol == b.rightvol,
			       "%d ch trial %d: live %d/%d, pre-#22 %d/%d", n, trial, a.leftvol, a.rightvol, b.leftvol, b.rightvol);
		}
	}

	/* (b) surround */
	for (n = 4; n <= 8; n += 2)
	{
		const char **names = (n == 4) ? names4 : (n == 6) ? names6 : names8;
		const char **expect = (n == 4) ? expect4 : (n == 6) ? expect6 : expect8;
		const double want_power = (200 * 0.8 * 1.41421356) * (200 * 0.8 * 1.41421356);
		dma.channels = n;
		for (trial = 0; trial < 50; trial++)
		{
			random_listener ();
			for (ai = 0; ai < 8; ai++)
			{
				int best = 0, nz = 0;
				double power = 0;
				memset (&a, 0, sizeof(a));
				a.entnum = 5;
				a.master_vol = 200;
				a.dist_mult = 0.001f;
				place (&a, angles[ai], 200);
				SND_Spatialize (&a);
				for (k = 0; k < n; k++)
				{
					int v = slot_vol (&a, k);
					if (v > slot_vol (&a, best))
						best = k;
					if (v)
						nz++;
					power += (double) v * v;
				}
				CHECK (in_set (expect[ai], names[best]), "%d ch, source at %d deg: loudest is %s, want %s",
				       n, angles[ai], names[best], expect[ai]);
				for (k = 0; k < n; k++)
				{
					if (in_set (expect[ai], names[k]))
						CHECK (slot_vol (&a, best) - slot_vol (&a, k) <= 2,
						       "%d ch, source at %d deg: %s and %s should tie (%d vs %d)",
						       n, angles[ai], names[best], names[k], slot_vol (&a, best), slot_vol (&a, k));
				}
				CHECK (nz <= 2, "%d ch, %d deg: %d speakers sound", n, angles[ai], nz);
				CHECK (fabs (power / want_power - 1) < 0.03, "%d ch, %d deg: power %.0f, want %.0f",
				       n, angles[ai], power, want_power);
				if (n >= 6)
					CHECK (a.extravol[1] == 0, "%d ch, %d deg: LFE got %d", n, angles[ai], a.extravol[1]);
				for (k = n - 2; k < SND_EXTRA_CHANNELS; k++)
					CHECK (a.extravol[k] == 0, "%d ch: slot %d past the layout got %d", n, k + 2, a.extravol[k]);
			}
		}
		/* sweep: power constant all the way round, LFE silent */
		random_listener ();
		for (i = 0; i < 720; i++)
		{
			double power = 0;
			memset (&a, 0, sizeof(a));
			a.entnum = 5;
			a.master_vol = 200;
			a.dist_mult = 0.001f;
			place (&a, i * 0.5 - 180, 200);
			SND_Spatialize (&a);
			for (k = 0; k < n; k++)
				power += (double) slot_vol (&a, k) * slot_vol (&a, k);
			CHECK (fabs (power / want_power - 1) < 0.03, "%d ch sweep %.1f deg: power %.0f", n, i * 0.5 - 180, power);
			if (n >= 6)
				CHECK (a.extravol[1] == 0, "%d ch sweep: LFE got %d", n, a.extravol[1]);
		}
		/* the player's own sounds: front pair at full volume, nothing else */
		memset (&a, 0, sizeof(a));
		a.entnum = cl.viewentity;
		a.master_vol = 180;
		for (k = 0; k < SND_EXTRA_CHANNELS; k++)
			a.extravol[k] = 77;
		SND_Spatialize (&a);
		CHECK (a.leftvol == 180 && a.rightvol == 180 && !memcmp (a.extravol, (int[SND_EXTRA_CHANNELS]){0}, sizeof(a.extravol)),
		       "%d ch: the view entity plays %d/%d on the front pair, extras %d", n, a.leftvol, a.rightvol, a.extravol[0]);
		/* A previously audible source must clear every slot when clipped. */
		for (k = 0; k < SND_EXTRA_CHANNELS; k++)
			a.extravol[k] = 77;
		a.entnum = 5;
		a.master_vol = 255;
		a.dist_mult = 0.001f;
		place (&a, 30, 1500);
		SND_Spatialize (&a);
		CHECK (!a.leftvol && !a.rightvol && !memcmp (a.extravol, (int[SND_EXTRA_CHANNELS]){0}, sizeof(a.extravol)),
		       "%d ch: a source past the clip distance sounds", n);
		/* At the listener, a directionless source sounds straight ahead. */
		VectorSet (listener_forward, 1, 0, 0);
		VectorSet (listener_right, 0, 1, 0);
		VectorCopy (listener_origin, a.origin);
		b = a;
		b.origin[0] += 1;
		b.dist_mult = 0;
		SND_Spatialize (&a);
		SND_Spatialize (&b);
		for (k = 0; k < SND_MAX_OUTPUT_CHANNELS; k++)
			CHECK (slot_vol (&a, k) == slot_vol (&b, k),
			       "%d ch: zero-distance source differs from straight ahead in slot %d", n, k);
	}

	CHECK (!strcmp (SND_ChannelLayoutName (2), "stereo") && !strcmp (SND_ChannelLayoutName (1), "mono"),
	       "stereo and mono must print as before");
	CHECK (SND_ValidChannelRequest (2) && SND_ValidChannelRequest (4) && SND_ValidChannelRequest (6)
	       && SND_ValidChannelRequest (8) && !SND_ValidChannelRequest (1) && !SND_ValidChannelRequest (3)
	       && !SND_ValidChannelRequest (5) && !SND_ValidChannelRequest (7) && !SND_ValidChannelRequest (16)
	       && !SND_ValidChannelRequest (0) && !SND_ValidChannelRequest (-6), "-sndchannels accepts 2, 4, 6, 8 only");

	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''

# S_ProcessCmdline, against a fake command line.
PROC_STUBS = r'''
static int com_argc;
static char *com_argv[16];
static int COM_CheckParm (const char *p)
{
	int i;
	for (i = 1; i < com_argc; i++)
		if (!strcmp (com_argv[i], p))
			return i;
	return 0;
}
cvar_t snd_mixspeed = {"snd_mixspeed", "44100", 0, 44100.f, 44100};
int desired_speed = 44100, desired_bits = 16, desired_channels = 2;
const int tryrates[] = { 44100, 48000, 22050, 11025, 96000, 24000, 16000, 8000 };
const int MAX_TRYRATES = 8;
static int nprints;
static void Con_Printf (const char *fmt, ...) { (void) fmt; nprints++; }
'''

PROC_MAIN = r'''
static int run (const char *args, int *prints)
{
	static char buf[256];
	char *t;
	strcpy (buf, args);
	com_argc = 1;
	com_argv[0] = "hexenwail";
	for (t = strtok (buf, " "); t; t = strtok (NULL, " "))
		com_argv[com_argc++] = t;
	desired_channels = 2;
	nprints = 0;
	S_ProcessCmdline ();
	*prints = nprints;
	return desired_channels;
}

int main (void)
{
	static const struct { const char *args; int want, prints; } cases[] = {
		{ "", 2, 0 }, { "-sndchannels 2", 2, 0 }, { "-sndchannels 4", 4, 0 },
		{ "-sndchannels 6", 6, 0 }, { "-sndchannels 8", 8, 0 },
		{ "-sndchannels 5", 2, 1 }, { "-sndchannels 16", 2, 1 }, { "-sndchannels 1", 2, 1 },
		{ "-sndchannels 0", 2, 1 }, { "-sndchannels abc", 2, 1 }, { "-sndchannels", 2, 0 },
		{ "-sndchannels 6 -sndmono", 1, 0 }, { "-sndmono -sndchannels 8", 1, 0 }, { "-sndmono", 1, 0 },
	};
	int i, p, got;
	for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++)
	{
		got = run (cases[i].args, &p);
		CHECK (got == cases[i].want && p == cases[i].prints, "\"%s\": %d channels, %d console lines; want %d, %d",
		       cases[i].args, got, p, cases[i].want, cases[i].prints);
	}
	snd_mixspeed.integer = 22050;
	run ("", &p);
	CHECK (desired_speed == 22050, "saved rate ignored");
	run ("-sndspeed 48000", &p);
	CHECK (desired_speed == 48000, "-sndspeed lost to saved rate");
	run ("-mixspeed 32000 -sndspeed 48000", &p);
	CHECK (desired_speed == 32000 && snd_mixspeed.integer == 22050, "-mixspeed precedence or preference clobbered");
	run ("-mixspeed 96000junk -sndspeed 32000", &p);
	CHECK (desired_speed == 22050, "malformed or non-whitelisted rate displaced preference");
	run ("-mixspeed 192001 -sndspeed 48000", &p);
	CHECK (desired_speed == 48000, "out-of-range override displaced valid switch");
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''

# S_SDL_Init against a fake SDL whose device has a chosen channel count.
SDL_STUBS = r'''
typedef unsigned char Uint8;
typedef unsigned short SDL_AudioFormat;
#define SDL_AUDIO_U8	0x0008
#define SDL_AUDIO_S8	0x8008
#define SDL_AUDIO_S16	0x8010
#define SDL_INIT_AUDIO	0x10
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK	0xFFFFFFFFu
#define SDLCALL
#define USE_HUNK_ALLOC	0
typedef unsigned int SDL_AudioDeviceID;
typedef struct { SDL_AudioFormat format; int channels; int freq; } SDL_AudioSpec;
typedef struct SDL_AudioStream { SDL_AudioSpec src; int open; } SDL_AudioStream;
typedef void (SDLCALL *SDL_AudioStreamCallback) (void *, SDL_AudioStream *, int, int);

volatile dma_t	*shm;
int desired_speed = 44100, desired_bits = 16, desired_channels = 2;
static int buffersize;
static SDL_AudioStream *audio_stream;
static SDL_AudioStream fake;
static int fake_dev_channels, fake_query_fails, fake_set_fails, fake_get_fails_after_set, fake_did_set;
static int max_rate = 192000;
static char conlog[4096];

static void Con_Printf (const char *fmt, ...)
{
	va_list ap;
	size_t l = strlen (conlog);
	va_start (ap, fmt);
	vsnprintf (conlog + l, sizeof(conlog) - l, fmt, ap);
	va_end (ap);
}
#define Con_Diagf(category, ...) Con_Printf(__VA_ARGS__)
static struct { const char *snddrv_name; } snddrv_sdl;
static void *Hunk_AllocName (int n, const char *s) { (void) s; return calloc (1, n); }
static int SDL_InitSubSystem (int f) { (void) f; return 1; }
static void SDL_QuitSubSystem (int f) { (void) f; }
static const char *SDL_GetError (void) { return "fake"; }
static const char *SDL_GetCurrentAudioDriver (void) { return "fake"; }
static SDL_AudioStream *SDL_OpenAudioDeviceStream (SDL_AudioDeviceID id, const SDL_AudioSpec *spec,
						   SDL_AudioStreamCallback cb, void *ud)
{
	(void) id; (void) cb; (void) ud;
	if (spec->freq > max_rate) return NULL;
	fake.src = *spec;
	fake.open = 1;
	return &fake;
}
static int SDL_GetAudioStreamFormat (SDL_AudioStream *s, SDL_AudioSpec *src, SDL_AudioSpec *dst)
{
	(void) dst;
	if (fake_did_set && fake_get_fails_after_set)
		return 0;
	*src = s->src;
	return 1;
}
static int SDL_SetAudioStreamFormat (SDL_AudioStream *s, const SDL_AudioSpec *src, const SDL_AudioSpec *dst)
{
	(void) dst;
	if (fake_set_fails)
		return 0;
	s->src = *src;
	fake_did_set = 1;
	return 1;
}
static SDL_AudioDeviceID SDL_GetAudioStreamDevice (SDL_AudioStream *s) { (void) s; return 2; }
static int SDL_GetAudioDeviceFormat (SDL_AudioDeviceID id, SDL_AudioSpec *spec, int *frames)
{
	(void) id; (void) frames;
	if (fake_query_fails)
		return 0;
	spec->format = SDL_AUDIO_S16;
	spec->freq = 48000;
	spec->channels = fake_dev_channels;
	return 1;
}
static void SDL_DestroyAudioStream (SDL_AudioStream *s) { s->open = 0; }
static void SDL_ResumeAudioStreamDevice (SDL_AudioStream *s) { (void) s; }
static void SDLCALL paint_audio (void *u, SDL_AudioStream *s, int a, int t) { (void) u; (void) s; (void) a; (void) t; }
'''

SDL_MAIN = r'''
static int expect (int req, int dev)
{
	if (req <= 2 || dev <= 0 || dev >= req)
		return req;
	if (dev >= 6) return 6;
	if (dev >= 4) return 4;
	return 2;
}

static int count_lines (const char *needle)
{
	int n = 0;
	const char *p = conlog;
	while ((p = strstr (p, needle)) != NULL) { n++; p++; }
	return n;
}

int main (void)
{
	static const int reqs[] = { 1, 2, 4, 6, 8 };
	static const int devs[] = { -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 16 };
	int ri, di, bits, fails;
	dma_t d;

	for (fails = 0; fails <= 2; fails++)	/* 1: Set fails, 2: Get fails after a good Set */
	for (bits = 8; bits <= 16; bits += 8)
	for (ri = 0; ri < 5; ri++)
	for (di = 0; di < 11; di++)
	{
		int req = reqs[ri], dev = devs[di], want, frames, fell;
		conlog[0] = 0;
		desired_channels = req;
		desired_bits = bits;
		fake_dev_channels = dev < 0 ? 0 : dev;
		fake_query_fails = dev < 0;
		fake_set_fails = fails == 1;
		fake_get_fails_after_set = fails == 2;
		fake_did_set = 0;
		want = expect (req, dev < 0 ? 0 : dev);
		fell = want != req;
		if (fails == 1)
			want = req;
		CHECK (S_SDL_Init (&d), "init failed: request %d, device %d", req, dev);
		if (!shm)
			continue;
		CHECK (shm->channels == want, "request %d, device %d%s: mixing %d channels, want %d",
		       req, dev, fails == 1 ? " (switch fails)" : fails == 2 ? " (re-query fails)" : "", shm->channels, want);
		CHECK (shm->channels == fake.src.channels, "request %d, device %d: shm->channels %d but the stream takes %d",
		       req, dev, shm->channels, fake.src.channels);
		frames = shm->samples / shm->channels;
		CHECK (shm->samples % shm->channels == 0 && frames > 0 && !(frames & (frames - 1)),
		       "request %d, device %d: ring of %d samples is not whole power-of-two frames of %d", req, dev, shm->samples, shm->channels);
		CHECK (buffersize == shm->samples * bits / 8, "request %d: buffer %d bytes for %d samples", req, buffersize, shm->samples);
		if (req <= 2)
		{
			int old = 1024 * req * 10, v = 1;
			while (v < old) v <<= 1;
			CHECK (shm->samples == v, "request %d: ring %d samples, pre-#22 %d", req, shm->samples, v);
		}
		CHECK (count_lines ("device has") == fell, "request %d, device %d: %d fallback lines, want %d:\n%s",
		       req, dev, count_lines ("device has"), fell, conlog);
		free (shm->buffer);
		shm = NULL;
	}
	desired_speed = 48000;
	max_rate = 44100;
	CHECK (S_SDL_Init (&d) && shm && shm->speed == 44100, "rejected rate: no fallback");
	if (shm) free (shm->buffer);
	shm = NULL;
	max_rate = 0;
	CHECK (!S_SDL_Init (&d) && !shm && !audio_stream, "unavailable device left an active mixer");
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


# The real BGM_UpdateStream and S_RawSamples, with a codec that always fills
# its buffer (a looping tracker module), at every output channel count.
# BGM_UpdateStream loops until S_RawSamples has advanced s_rawend by a
# whole MAX_RAW_SAMPLES; a stream S_RawSamples writes nothing for hangs the
# main loop (GitHub #22 review: snd_xmp.c and snd_timidity.c used to ask
# their libraries for shm->channels).
RAW_STUBS = r'''
#ifdef __SSE2__
#include <emmintrin.h>
#endif
typedef enum { STREAM_NONE = -1, STREAM_INIT, STREAM_PAUSE, STREAM_PLAY } stream_status_t;
typedef struct { int rate, bits, width, channels; } snd_info_t;
#define CODECTYPE_MID 1
static struct codec { unsigned type; } codec;
typedef struct { char name[64]; snd_info_t info; stream_status_t status; struct codec *codec; } snd_stream_t;
volatile dma_t	*shm;
static dma_t	dma;
int		paintedtime, s_rawend;
portable_samplepair_t	s_rawsamples[MAX_RAW_SAMPLES];
cvar_t		bgmvolume = {"bgmvolume", "1", 0, 1.f, 1};
cvar_t		midi_volume = {"midi_volume", "-1", 0, -1.f, -1};
cvar_t		sfxvolume, sfx_mutedvol, bgm_mutedvol, midi_mutedvol;
#define CVAR_LOCKED 256
static void Cvar_UnlockVar (const char *s) { if (!strcmp (s, "midi_volume")) midi_volume.flags &= ~CVAR_LOCKED; }
static void Cvar_LockVar (const char *s) { if (!strcmp (s, "midi_volume")) midi_volume.flags |= CVAR_LOCKED; }
static void Cvar_SetValueQuick (cvar_t *v, float f) { if (!(v->flags & CVAR_LOCKED)) v->value = f; }
static void Cvar_SetQuick (cvar_t *v, const char *s) { Cvar_SetValueQuick (v, (float) atof (s)); }
static int paused;
static float gain;
static void pause_midi (void **p) { paused = 1; }
static void resume_midi (void **p) { paused = 0; }
static void advance_midi (void **p) { }
static void gain_midi (void **p, float v) { gain = v; }
qboolean	bgmloop = true;
static snd_stream_t	stream, *bgmstream = &stream;
static long	reads;
static int	nprints;
static void Con_Printf (const char *fmt, ...) { (void) fmt; nprints++; }
static void BGM_Stop (void) { bgmstream->status = STREAM_NONE; }
static int S_CodecRewindStream (snd_stream_t *s) { (void) s; return 0; }
static int S_CodecReadStream (snd_stream_t *s, int bytes, void *buf)
{
	(void) s;
	if (++reads > 200000)
	{
		printf ("FAIL: BGM_UpdateStream still looping after %ld reads, s_rawend %d of %d\n",
			reads, s_rawend, paintedtime + MAX_RAW_SAMPLES);
		exit (1);
	}
	memset (buf, 0x40, bytes);
	return bytes;
}
'''

RAW_MAIN = r'''
int main (void)
{
	static const int ns[] = { 1, 2, 4, 6, 8 };
	static byte data[64 * 8 * 2];
	int ni, width, ch;

	midi_driver_t driver = { .mididrv_pause = pause_midi, .mididrv_resume = resume_midi,
		.mididrv_setvol = gain_midi, .mididrv_advance = advance_midi };
	midi_handle_t midi = { .handle = &driver };
	stream.codec = &codec;
	shm = &dma;
	dma.speed = 44100;
	for (ni = 0; ni < 5; ni++)
	{
		for (width = 1; width <= 2; width++)
		{
			dma.channels = ns[ni];
			dma.samplebits = width * 8;
			/* what snd_xmp.c and snd_timidity.c ask their libraries for */
			CHECK (XMP_CHANNELS >= 1 && XMP_CHANNELS <= 2, "%d ch: xmp renders %d channels", ns[ni], XMP_CHANNELS);
			CHECK (TIM_CHANNELS >= 1 && TIM_CHANNELS <= 2, "%d ch: TiMidity renders %d channels (it takes 1 or 2)", ns[ni], TIM_CHANNELS);
			stream.info.rate = 44100;
			stream.info.width = width;
			stream.info.bits = width * 8;
			stream.info.channels = XMP_CHANNELS;
			stream.status = STREAM_PLAY;
			paintedtime = 100000 * (ni + 1);
			s_rawend = 0;
			reads = 0;
			BGM_UpdateStream ();
			CHECK (s_rawend == paintedtime + MAX_RAW_SAMPLES, "%d ch %d-bit tracker music: s_rawend %d, want %d",
			       ns[ni], width * 8, s_rawend, paintedtime + MAX_RAW_SAMPLES);
		}
	}
	/* Same decoder output, different winning codecs. Only MIDI follows
	 * the override, even with ordinary music turned all the way down. */
	stream.info.channels = 2;
	bgmvolume.value = 0;
	midi_volume.value = 25;
	BGM_UpdateStream ();
	CHECK (!s_rawend, "muted rip retained queued PCM");
	codec.type = CODECTYPE_MID;
	BGM_UpdateStream ();
	CHECK (s_rawend > paintedtime && s_rawsamples[paintedtime & (MAX_RAW_SAMPLES - 1)].left == 0x4040 * 64,
	       "streamed MIDI did not mix at independent 25%%");
	midi_volume.flags |= CVAR_LOCKED;
	S_ToggleMute ();
	BGM_UpdateStream ();
	CHECK (!s_rawend && !midi_volume.value, "MIDI-only mute left PCM");
	CHECK (midi_volume.flags & CVAR_LOCKED, "startup mute leaked the MIDI lock");
	midi_volume.flags &= ~CVAR_LOCKED;
	BGM_MidiOpened (&midi, &driver);
	CHECK (paused, "driver started unmuted");
	BGM_MidiPause (&midi, false);
	CHECK (paused, "resume bypassed mute");
	S_ToggleMute ();
	BGM_UpdateMidi (&midi);
	CHECK (!paused && gain == 0.25f && !bgmvolume.value, "driver didn't restore independent gain");
	BGM_MidiPause (&midi, true);
	midi_volume.value = -1;
	BGM_UpdateMidi (&midi);
	bgmvolume.value = 0.5f;
	BGM_UpdateMidi (&midi);
	CHECK (paused && gain == 0.5f, "changing gain bypassed explicit pause or lost linked volume");
	S_ToggleMute ();
	S_ToggleMute ();
	CHECK (midi_volume.value == -1 && S_MidiVolume () == 0.5f, "mute broke linked mode");
	/* Native PCM crossing the ring boundary: unsigned bytes are centred,
	 * signed shorts are not, and mono must reach both speakers. */
	for (int w = 1; w <= 2; w++)
	for (int c = 1; c <= 2; c++)
	{
		short signed_pcm[] = {-32768, 32767, 0, -1, 1234, -5678};
		byte unsigned_pcm[] = {0, 255, 128, 127, 64, 192};
		paintedtime = MAX_RAW_SAMPLES - 1;
		s_rawend = 0;
		S_RawSamples (3, shm->speed, w, c, w == 1 ? unsigned_pcm : (byte *)signed_pcm, 0.5f);
		CHECK (s_rawend == paintedtime + 3, "native PCM frame count");
		for (int j = 0; j < 3; j++)
		{
			int a = j*c, b = a+c-1;
			portable_samplepair_t pair = s_rawsamples[(paintedtime+j) & (MAX_RAW_SAMPLES-1)];
			CHECK (pair.left == (w == 1 ? (unsigned_pcm[a]-128)*256 : signed_pcm[a])*128 &&
			       pair.right == (w == 1 ? (unsigned_pcm[b]-128)*256 : signed_pcm[b])*128,
			       "native PCM %d-byte %d-channel frame %d", w, c, j);
		}
	}
	/* Two unaligned spans, each with complete groups and a scalar tail. */
	for (int c = 1; c <= 2; c++)
	for (int gain = 32767; gain <= 32768; gain++)
	{
		short pcm[27];
		for (int j = 0; j < 26; j++)
			pcm[j+1] = j & 1 ? 32767 - j : -32768 + j;
		paintedtime = MAX_RAW_SAMPLES - 6;
		s_rawend = 0;
		S_RawSamples (13, shm->speed, 2, c, (byte *)(pcm + 1), gain / 256.f);
		CHECK (s_rawend == paintedtime + 13, "16-bit PCM frame count");
		for (int j = 0; j < 13; j++)
		{
			portable_samplepair_t pair = s_rawsamples[(paintedtime+j) & (MAX_RAW_SAMPLES-1)];
			CHECK (pair.left == pcm[1+j*c]*gain && pair.right == pcm[(j+1)*c]*gain,
			       "16-bit PCM gain %d channels %d frame %d", gain, c, j);
		}
	}
	nprints = 0;	/* don't count mute/unmute feedback as stream warnings */
	/* S_RawSamples itself, for a stream no caller sends today: it must
	 * still advance (silently), or the next codec that does hangs. */
	for (ch = 3; ch <= 8; ch++)
	{
		for (width = 1; width <= 2; width++)
		{
			paintedtime = 5000;
			s_rawend = 0;
			S_RawSamples (64, 44100, width, ch, data, 1.f);
			CHECK (s_rawend == 5064, "S_RawSamples, %d channel %d-bit stream: s_rawend %d, want 5064",
			       ch, width * 8, s_rawend);
		}
	}
	CHECK (nprints == 1, "an unsupported stream is reported once (%d lines)", nprints);
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def assigned_expr(src, lhs, what):
    m = re.search(r"^\t%s = ([^;\n]+);$" % re.escape(lhs), src, re.M)
    if not m:
        raise ValueError("%s: no `%s = ...;` line" % (what, lhs))
    return m.group(1)


def function_body(src, name):
    m = re.search(r"^(?:static )?\w[\w \*]*\b%s \([^)]*\)\n\{\n" % re.escape(name), src, re.M)
    if not m:
        raise ValueError("%s not found" % name)
    end = src.index("\n}\n", m.end())
    return src[m.start():end + 3]


def sound_header(s):
    if '#include "snd_pan_math.h"' not in s["qs"]:
        raise ValueError('q_sound.h must include "snd_pan_math.h"')
    return s["pan"] + s["qs"].replace('#include "snd_pan_math.h"', "")


def build(cc, td, name, text):
    c = Path(td) / (name + ".c")
    exe = Path(td) / name
    c.write_text(text)
    r = subprocess.run([cc, "-std=gnu99", "-O1", "-Wall", "-Wno-unused-function", "-Wno-unused-variable",
                        "-Wno-unused-but-set-variable", "-I", ROOT / "engine/rust",
                        "-o", str(exe), str(c), Path(td) / "release/libengine_rs.a", "-Wl,--gc-sections", "-lm"],
                       capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError("%s does not build against the harness:\n%s" % (name, r.stderr[-3000:]))
    return exe


def run(exe, *args):
    r = subprocess.run([str(exe)] + [str(a) for a in args], capture_output=True, text=True, timeout=120)
    return r.returncode, r.stdout


def source_checks(s):
    errs = []
    alsa = function_body(s["alsa"], "S_ALSA_Init")
    if not re.search(r"\tif \(tmp_chan > 2\)\n\t\{[^}]*Con_Printf \([^}]*tmp_chan = 2;\n\t\}", alsa):
        errs.append("S_ALSA_Init must clamp a surround request to stereo, with a console line")
    return errs


def check(cc, s, ref_spat, td):
    """Returns None on pass, else the failure text."""
    errs = source_checks(s)
    if errs:
        return "\n".join(errs)
    try:
        head = PRELUDE + sound_header(s) + '\n#include "snd_playback.h"\n#include "snd_music.h"\n'
        spat_ref = ref_spat.replace("void SND_Spatialize (channel_t *ch)", "static void REF_SND_Spatialize (channel_t *ch)")
        if spat_ref == ref_spat:
            return "frozen SND_Spatialize reference not recognised"
        spat = build(cc, td, "spat", head + SPAT_STUBS + s["math"]
                     + function_body(s["dma"], "S_Listener")
                     + function_body(s["dma"], "SND_Spatialize") + spat_ref + SPAT_MAIN)
        proc = build(cc, td, "proc", head + PROC_STUBS + function_body(s["dma"], "S_Switch")
                     + function_body(s["dma"], "S_ProcessCmdline") + PROC_MAIN)
        sdl = build(cc, td, "sdl", head + SDL_STUBS + function_body(s["sdl"], "S_SDL_Init") + SDL_MAIN)
        raw = build(cc, td, "raw", head + RAW_STUBS
                    + s["midi"] + function_body(s["dma"], "S_MuteLevel") + function_body(s["dma"], "S_ToggleMute")
                    + "#define XMP_CHANNELS (%s)\n" % assigned_expr(s["xmp"], "stream->info.channels", "snd_xmp.c")
                    + "#define TIM_CHANNELS (%s)\n" % assigned_expr(s["tim"], "options.channels", "snd_timidity.c")
                    + function_body(s["dma"], "S_RawSamples") + function_body(s["bgm"], "BGM_UpdateStream") + RAW_MAIN)
    except (ValueError, RuntimeError) as e:
        return str(e)

    for exe in (spat, proc, sdl, raw):
        rc, out = run(exe)
        if rc or "ok" not in out.splitlines():
            return "%s (rc %d):\n%s" % (exe.name, rc, out[-3000:])
    return None


# (name, file, old, new, count): each must make check() fail.
MUTANTS = [
    ("SDL ring not whole frames", "sdl",
     "\tif (obtained_channels > 2)\n\t\ttmp *= obtained_channels;\n", "", 1),
    ("SDL mixes the device's count when the stream could not be switched to it", "sdl",
     "\t\t\t\telse\n\t\t\t\t\tCon_Printf (\"SDL audio: device has %d channels, could not switch",
     "\t\t\t\telse\n\t\t\t\t\tobtained_channels = use, Con_Printf (\"SDL audio: device has %d channels, could not switch", 1),
    ("snd_xmp.c asks libxmp for shm->channels again (tracker music hangs the main loop)", "xmp",
     "\tstream->info.channels = q_min (shm->channels, 2);\n", "\tstream->info.channels = shm->channels;\n", 1),
    ("snd_timidity.c asks TiMidity for shm->channels again (MIDI silent)", "tim",
     "\toptions.channels = q_min (shm->channels, 2);\n", "\toptions.channels = shm->channels;\n", 1),
    ("SDL trusts the re-query after switching the stream", "sdl",
     "\t\t\t\tif (SDL_SetAudioStreamFormat (audio_stream, &want, NULL))\n\t\t\t\t{\t/* the stream now takes `use`, whatever a re-query says */\n",
     "\t\t\t\tif (SDL_SetAudioStreamFormat (audio_stream, &want, NULL))\n\t\t\t\t{\n\t\t\t\t\tif (SDL_GetAudioStreamFormat (audio_stream, &spec, NULL)) use = spec.channels; else use = obtained_channels;\n", 1),
    ("-sndchannels is ignored", "dma", 'S_Switch ("-sndchannels")', 'NULL', 1),
    ("-sndchannels beats -sndmono", "dma", 'COM_CheckParm ("-sndmono")', '0', 1),
    ("ALSA takes a surround request", "alsa",
     "\t\ttmp_chan = 2;\n\t}\n\terr = hx2snd_pcm_hw_params_set_channels", "\t}\n\terr = hx2snd_pcm_hw_params_set_channels", 1),
]

CONTROLS = [
    ("a comment in S_ProcessCmdline", "dma", "int warnings =", "/* control */ int warnings =", 1),
]


def apply(srcs, which, old, new, count):
    s = srcs[which]
    if s.count(old) != count:
        raise ValueError("mutation anchor %r matches %d times, expected %d" % (old[:70], s.count(old), count))
    out = dict(srcs)
    out[which] = s.replace(old, new)
    return out


def main():
    subprocess.run(["bash", ROOT / "scripts/check-rust-snd-mix.sh"], check=True)
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        sys.exit("FAIL: no C compiler")
    srcs = {k: p.read_text() for k, p in FILES.items()}
    ref_spat = REF_SPAT.read_text()
    with tempfile.TemporaryDirectory() as td:
        subprocess.run(["cargo", "build", "--release", "--offline", "--quiet",
                        "--manifest-path", ROOT / "engine/rust/Cargo.toml",
                        "--target-dir", td, "--features", "snd_playback"], check=True)
        err = check(cc, srcs, ref_spat, td)
        if err:
            sys.exit("FAIL: multichannel output (#22):\n" + err)
        blind = []
        for name, which, old, new, count in MUTANTS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: %s: %s" % (name, e))
            why = check(cc, m, ref_spat, td)
            if why is None:
                blind.append(name)
            elif "-v" in sys.argv[1:]:
                print("caught: %s\n    %s" % (name, why.strip().splitlines()[-1][:150]))
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, which, old, new, count in CONTROLS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: control %s: %s" % (name, e))
            err = check(cc, m, ref_spat, td)
            if err:
                sys.exit("FAIL: control %s fails:\n%s" % (name, err))
    print("PASS -sndchannels 4/6/8 with stereo unchanged (#22): %d mutants caught, %d controls pass"
          % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
