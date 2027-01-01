#!/usr/bin/env python3
"""-sndchannels 4/6/8: quad, 5.1 and 7.1 output from the DMA mixer (GitHub #22).

The default stays stereo, and stereo must stay exactly what it was.  This
checks the mixer through scripts/check-rust-snd-mix.sh and links the Rust
playback client against a C host using the engine's own headers:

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
  (e) music: the real BGM_UpdateStream and raw PCM writer, fed a looping
      tracker or MIDI stream at every output channel count, fill the raw
      buffer and return (the Rust adapters ask libxmp and libTiMidity
      for stereo at most), and S_RawSamples advances, silently, even for a
      channel count no caller sends, so no future codec can hang the loop;
  (d) the platform audio differential checks the SDL backend falls back to what the
      device has, in one console line, and leaves shm->channels equal to the
      stream's input format (also when re-querying the stream fails) with a ring of whole, power-of-two frames; the
      command line accepts 2/4/6/8, refuses the rest, and -sndmono wins;

The playback differential covers mix-ahead and combined static loops.
Mutation checks exercise the device, command line and codec adapters.

Stock python3, a C compiler and Rust; extended.yml.

  python3 tools/test_snd_surround.py [-v]   # -v: how each mutant was caught
"""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUST = ROOT / "engine/rust"
FILES = {
    "playback": RUST / "src/snd_playback.rs",
    "sdl": RUST / "src/platform_audio.rs",
    "alsa": RUST / "src/platform_audio/alsa.rs",
    "tracker": RUST / "audio/src/tracker.rs",
}

PRELUDE = r'''
#include "quakedef.h"
static int nprints;
void CON_Printf (unsigned int flags, const char *fmt, ...) { nprints++; }
static int failures;
#define CHECK(c, ...) do { if (!(c)) { if (failures < 20) { printf ("FAIL line %d: ", __LINE__); printf (__VA_ARGS__); printf ("\n"); } failures++; } } while (0)
'''

SPAT_STUBS = r'''
client_state_t cl;
int hw_snd_viewentity (void) { return cl.viewentity; }
static dma_t dma;
static unsigned int rng_state = 1;
static unsigned int rng (void) { rng_state = rng_state * 1664525u + 1013904223u; return rng_state >> 8; }
static int rnd (int lo, int hi) { return lo + (int)(rng () % (unsigned int)(hi - lo + 1)); }

#define SND_Spatialize REF_SND_Spatialize
#include "snd_spatialize_ref.c"
#undef SND_Spatialize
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
	cl.viewentity = 1;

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
extern void S_ProcessCmdline (void);
static char *args[16];
static quakeparms_t parms = { .argv = args };
quakeparms_t *host_parms = &parms;
int COM_CheckParm (const char *p)
{
	int i;
	for (i = 1; i < com_argc; i++)
		if (!strcmp (com_argv[i], p))
			return i;
	return 0;
}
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
	CHECK (desired_channels == 2, "default output is not stereo");
	snd_mixspeed.integer = 44100;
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

# The real BGM_UpdateStream and S_RawSamples, with a codec that always fills
# its buffer (a looping tracker module), at every output channel count.
# BGM_UpdateStream loops until the raw writer has advanced s_rawend by a
# whole MAX_RAW_SAMPLES; a stream the writer ignores hangs the
# main loop (GitHub #22 review: both tracker and MIDI codecs used to ask
# their libraries for shm->channels).
RAW_STUBS = r'''
#include "snd_codec.h"
#include "snd_codeci.h"
#include "bgmusic.h"
#include "midi_drv.h"
#include "timidity.h"
extern int tracker_channels(int, int);
extern MidSongOptions timidity_options(int, int, int);
extern void S_ToggleMute (void);
extern void BGM_UpdateStream (void);
extern snd_stream_t *bgmstream;
static snd_codec_t codec;
static snd_stream_t stream;
static dma_t dma;
void Cvar_UnlockVar (const char *s) { if (!strcmp (s, "midi_volume")) midi_volume.flags &= ~CVAR_LOCKED; }
void Cvar_LockVar (const char *s) { if (!strcmp (s, "midi_volume")) midi_volume.flags |= CVAR_LOCKED; }
void Cvar_SetValueQuick (cvar_t *v, float f) { if (!(v->flags & CVAR_LOCKED)) v->value = f; }
void Cvar_SetQuick (cvar_t *v, const char *s) { Cvar_SetValueQuick (v, (float) atof (s)); }
static int paused;
static float gain;
static void pause_midi (void **p) { paused = 1; }
static void resume_midi (void **p) { paused = 0; }
static void advance_midi (void **p) { }
static void gain_midi (void **p, float v) { gain = v; }
static long	reads;
void S_CodecCloseStream (snd_stream_t *s) { s->status = STREAM_NONE; }
int S_CodecRewindStream (snd_stream_t *s) { CHECK (false, "unexpected rewind"); return -1; }
int S_CodecReadStream (snd_stream_t *s, int bytes, void *buf)
{
	CHECK (s == &stream, "read from wrong stream");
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
	bgmloop = true;
	bgmvolume.value = 1;
	midi_volume.value = -1;
	sfxvolume.value = 0;
	shm = &dma;
	dma.speed = 44100;
	for (ni = 0; ni < 5; ni++)
	{
		for (width = 1; width <= 2; width++)
		{
			dma.channels = ns[ni];
			dma.samplebits = width * 8;
			int want = ns[ni] == 1 ? 1 : 2;
			int xmp = tracker_channels(dma.channels, dma.samplebits);
			MidSongOptions tim = timidity_options(dma.speed, dma.channels, dma.samplebits);
			const unsigned short one = 1;
			int format = width == 1 ? MID_AUDIO_U8 : *(const byte *)&one ? MID_AUDIO_S16LSB : MID_AUDIO_S16MSB;
			CHECK (xmp == want, "%d ch: xmp renders %d channels", ns[ni], xmp);
			CHECK (tim.channels == want, "%d ch: TiMidity renders %d channels", ns[ni], tim.channels);
			CHECK (tim.rate == dma.speed && tim.format == format && tim.buffer_size * width * want == 4096,
			       "%d ch %d-bit TiMidity: %d Hz format %#x %u frames", ns[ni], dma.samplebits, tim.rate, tim.format, tim.buffer_size);
			for (int mid = 0; mid <= 1; mid++)
			{
				bgmstream = &stream;
				codec.type = mid ? CODECTYPE_MID : CODECTYPE_MOD;
				stream.info.rate = mid ? tim.rate : dma.speed;
				stream.info.width = width;
				stream.info.bits = width * 8;
				stream.info.channels = mid ? tim.channels : xmp;
				stream.status = STREAM_PLAY;
				paintedtime = 100000 * (ni + 1);
				s_rawend = 0;
				reads = 0;
				memset (s_rawsamples, 0, sizeof(s_rawsamples));
				BGM_UpdateStream ();
				CHECK (s_rawend == paintedtime + MAX_RAW_SAMPLES, "%d ch %d-bit %s: s_rawend %d, want %d",
				       ns[ni], width * 8, mid ? "MIDI" : "tracker", s_rawend, paintedtime + MAX_RAW_SAMPLES);
				int sample = width == 1 ? (0x40 - 128) * 256 * 256 : 0x4040 * 256;
				for (int j = 0; j < MAX_RAW_SAMPLES; j++)
					CHECK (s_rawsamples[j].left == sample && s_rawsamples[j].right == sample,
					       "%d ch %d-bit %s: bad PCM at %d", ns[ni], width * 8, mid ? "MIDI" : "tracker", j);
			}
		}
	}
	/* Same decoder output, different winning codecs. Only MIDI follows
	 * the override, even with ordinary music turned all the way down. */
	bgmstream = &stream;
	stream.status = STREAM_PLAY;
	codec.type = CODECTYPE_MOD;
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
			memset (&s_rawsamples[paintedtime], 0x55, 64 * sizeof(s_rawsamples[0]));
			S_RawSamples (64, 44100, width, ch, data, 1.f);
			CHECK (s_rawend == 5064, "S_RawSamples, %d channel %d-bit stream: s_rawend %d, want 5064",
			       ch, width * 8, s_rawend);
			for (int j = 0; j < 64; j++)
				CHECK (!s_rawsamples[paintedtime+j].left && !s_rawsamples[paintedtime+j].right,
				       "unsupported %d channel %d-bit PCM not silent at %d", ch, width * 8, j);
		}
	}
	CHECK (nprints == 1, "an unsupported stream is reported once (%d lines)", nprints);
	if (failures)
		return 1;
	printf ("ok\n");
	return 0;
}
'''


def build_playback(td, mutant=None):
    crate = RUST
    target = td
    if mutant is not None:
        # Keep Cargo's production feature selection. Only the policy file is
        # writable; the client modules and other sources stay in the checkout.
        crate = td / "mutant"
        target = crate / "target"
        if not crate.exists():
            (crate / "src").mkdir(parents=True)
            shutil.copyfile(RUST / "Cargo.toml", crate / "Cargo.toml")
            (crate / "build.rs").symlink_to(RUST / "build.rs")
            (td / "hexenworld").symlink_to(RUST.parent / "hexenworld")  # build.rs reads hufffreq.h
            (crate / "hashindex").symlink_to(RUST / "hashindex")
            for src in (RUST / "src").iterdir():
                if src != FILES["playback"]:
                    (crate / "src" / src.name).symlink_to(src)
        (crate / "src/snd_playback.rs").write_text(mutant)
    subprocess.run(["cargo", "build", "--release", "--offline", "--quiet",
                    "--manifest-path", crate / "Cargo.toml", "--target-dir", target,
                    "--features", "playback_client,strlcpy,strlcat"], check=True)
    return target / "release/libengine_rs.a"


def build_drivers(cc, td):
    for name, text in (("spat", SPAT_STUBS + SPAT_MAIN), ("proc", PROC_STUBS + PROC_MAIN),
                       ("raw", RAW_STUBS + RAW_MAIN)):
        subprocess.run([cc, "-std=gnu11", "-O1", "-Wall", "-ffp-contract=off",
                        "-ffunction-sections", "-fdata-sections", "-DWEBSOFT", "-DWEBQUAKE",
                        "-Icommon", "-Iengine/hexen2", "-Iengine/h2shared", "-Ilibs/timidity",
                        "-Itools/snd_surround", "-c", "-x", "c", "-", "-o", td / (name + ".o")],
                       cwd=ROOT, input=PRELUDE + text, text=True, check=True)


def check_audio(s, td):
    """Run the same device scenarios on the mutated Rust source, not a C excerpt."""
    src = RUST / "src"
    work = Path(td) / "audio"
    if not work.exists():
        (work / "platform_audio").mkdir(parents=True)
        shutil.copyfile(src / "lib.rs", work / "lib.rs")
        for item in ("host_args.rs", "platform_flags.rs", "snd_playback", "snd_playback.rs", "snd_types.rs"):
            (work / item).symlink_to(src / item)
    (work / "platform_audio.rs").write_text(s["sdl"])
    (work / "platform_audio/alsa.rs").write_text(s["alsa"])
    features = ("snd_playback", "platform_audio", "platform_alsa")
    cfg = [f'--cfg=feature="{feature}"' for feature in features]
    lib = work / "audio.a"
    subprocess.run(["rustc", "--edition=2021", "--crate-type=staticlib", "-O", "-Cpanic=abort",
                    *cfg, "-o", lib, work / "lib.rs"], check=True)
    run = subprocess.run(["bash", ROOT / "scripts/check-rust-platform-audio.sh", "--mutant", lib],
                         capture_output=True, text=True, cwd=work)
    if run.returncode == 0:
        return None
    # A compile or link failure cannot count as catching a mutant.
    if (run.returncode == 134 and "Assertion" in run.stderr) or (run.returncode == 1 and "@@" in run.stdout):
        return (run.stdout + run.stderr).strip()
    run.check_returncode()


def build_tracker(obj, source):
    subprocess.run(["rustc", "--edition=2021", "--crate-name", "tracker", "--crate-type=lib",
                    '--cfg=feature="xmp"', '--cfg=feature="timidity"', "-Cpanic=abort",
                    "--emit=obj", "-O", "-o", obj, "-"], check=True, text=True,
                   input=source + """
#[no_mangle]
pub extern "C" fn tracker_channels(channels: i32, bits: i32) -> i32 {
    format(44100, channels, bits, 0x040700).channels
}
#[no_mangle]
pub extern "C" fn timidity_options(rate: i32, channels: i32, bits: i32) -> MidSongOptions {
    MidSongOptions::new(rate, channels, bits)
}
""")


def check(cc, s, td, which=None):
    """Only a runtime assertion can catch a mutant, never a failed build."""
    if which in ("sdl", "alsa"):
        return check_audio(s, td)
    tracker = td / ("tracker-mutant.o" if which == "tracker" else "tracker.o")
    if which in (None, "tracker"):
        build_tracker(tracker, s["tracker"])
    if which == "tracker":
        lib = td / "release/libengine_rs.a"
        cases = ("raw",)
    else:
        lib = build_playback(td, s["playback"] if which else None)
        cases = ("spat", "proc", "raw")

    for name in cases:
        exe = td / name
        objects = [td / (name + ".o")]
        if name == "raw":
            objects.append(tracker)
        subprocess.run([cc, "-o", exe, *objects, lib, "-Wl,--gc-sections", "-lm"], check=True)
        result = subprocess.run([exe], capture_output=True, text=True, timeout=120)
        if result.returncode == 1 and "FAIL line " in result.stdout:
            return f"{name}:\n{result.stdout}"
        if result.returncode or result.stdout.strip() != "ok":
            sys.exit(f"FAIL: {name} (rc {result.returncode}):\n{result.stdout}{result.stderr}")
    return None


# (name, file, old, new, count): each must make check() fail.
MUTANTS = [
    ("SDL ring not whole frames", "sdl",
     "frames * channels;", "frames * channels.min(2);", 1),
    ("SDL mixes the device's count when the stream could not be switched to it", "sdl",
     'print!(c"SDL audio: device has %d channels, could not switch',
     'spec = want; print!(c"SDL audio: device has %d channels, could not switch', 1),
    ("libxmp gets the device channel count again (tracker music hangs the main loop)", "tracker",
     "let channels = music_channels(channels);", "let channels = channels;", 1),
    ("TiMidity gets the device channel count again (MIDI silent)", "tracker",
     "music_channels(channels) as u8", "channels as u8", 1),
    ("SDL trusts the re-query after switching the stream", "sdl",
     "spec = want;",
     "if unsafe { SDL_GetAudioStreamFormat(stream, &mut spec, null_mut()) } { spec = want; }", 1),
    ("-sndchannels is ignored", "playback",
     "options.channels = options.requested;", "options.channels = 2;", 1),
    ("-sndchannels beats -sndmono", "playback",
     "if mono != 0 {", "if mono != 0 && channels.is_null() {", 1),
    ("ALSA takes a surround request", "alsa",
     "channels = 2;", "channels = requested_channels;", 1),
]

CONTROLS = [
    ("a comment in the sound options parser", "playback",
     "let mut warnings = 0;", "/* control */ let mut warnings = 0;", 1),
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
    with tempfile.TemporaryDirectory() as work:
        td = Path(work)
        build_drivers(cc, td)
        err = check(cc, srcs, td)
        if not err:
            err = check_audio(srcs, td)
        if err:
            sys.exit("FAIL: multichannel output (#22):\n" + err)
        blind = []
        for name, which, old, new, count in MUTANTS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: %s: %s" % (name, e))
            why = check(cc, m, td, which)
            if why is None:
                blind.append(name)
            elif which == "tracker" and "renders" not in why:
                sys.exit("FAIL: %s did not reach the channel assertion:\n%s" % (name, why))
            elif which == "playback" and '"-sndchannels ' not in why:
                sys.exit("FAIL: %s did not reach the command-line assertion:\n%s" % (name, why))
            elif "-v" in sys.argv[1:]:
                print("caught: %s\n    %s" % (name, why.strip().splitlines()[-1][:150]))
        if blind:
            sys.exit("FAIL: mutants not caught (a check has gone blind):\n  " + "\n  ".join(blind))
        for name, which, old, new, count in CONTROLS:
            try:
                m = apply(srcs, which, old, new, count)
            except ValueError as e:
                sys.exit("FAIL: control %s: %s" % (name, e))
            err = check(cc, m, td, which)
            if err:
                sys.exit("FAIL: control %s fails:\n%s" % (name, err))
    print("PASS -sndchannels 4/6/8 with stereo unchanged (#22): %d mutants caught, %d controls pass"
          % (len(MUTANTS), len(CONTROLS)))


if __name__ == "__main__":
    main()
