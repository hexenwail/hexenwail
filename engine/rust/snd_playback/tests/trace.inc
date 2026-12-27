/* SPDX-License-Identifier: GPL-2.0-or-later
 * Deterministic client scenario. Each executable supplies just one playback
 * implementation; the only shared state between runs is the text fixture. */
#include <assert.h>
#include <stdio.h>
#include <inttypes.h>

static FILE *trace;
#define printf(...) fprintf(trace, __VA_ARGS__)
#define puts(s) fprintf(trace, "%s\n", (s))

#define FNV_OFFSET UINT64_C(14695981039346656037)
static uint64_t digest(uint64_t hash, const void *data, size_t size)
{
	const unsigned char *p = data;
	while (size--) hash = (hash ^ *p++) * UINT64_C(1099511628211);
	return hash;
}

client_state_t cl;
client_static_t cls;
static quakeparms_t parameters;
quakeparms_t *host_parms = &parameters;
double host_frametime = 0.073;
cvar_t developer;
static qmodel_t model;
static mleaf_t leaf;
static int dma_pos, locks, loads;
static sfx_t sounds[5];
static sfxcache_t cache[5];
static byte device[1024 * 8 * 2];
static const char *argument;
static snd_stream_t stream;
static snd_codec_t codec;
static int read_mode, reads, seek_error, disc, quake, native;
static const char *damage;

void CON_Printf(unsigned flags, const char *format, ...)
{
	va_list args;
	printf("print %u ", flags);
	va_start(args, format);
	vfprintf(trace, format, args);
	va_end(args);
}

static void lock(void) { printf("lock %d\n", ++locks); }
static void submit(void) { assert(locks > 0); printf("submit %d\n", locks--); }
static int position(void) { printf("position %d\n", dma_pos); return dma_pos; }
static void block(void) { puts("block"); }
static void unblock(void) { puts("unblock"); }
static snd_driver_t driver = {.LockBuffer=lock, .Submit=submit, .GetDMAPos=position,
	.BlockSound=block, .UnblockSound=unblock};

static qboolean backend_reject(dma_t *d) { assert(d == &sn); puts("reject"); return false; }
static qboolean backend_accept(dma_t *d) { assert(d == &sn); puts("accept"); return true; }
static qboolean backend_null(dma_t *d) { assert(d == &sn); puts("null"); return false; }
static snd_driver_t sink = {.Init=backend_null, .snddrv_id=SNDDRV_ID_NULL, .snddrv_name="sink"};
static snd_driver_t second = {.Init=backend_accept, .snddrv_id=SNDDRV_ID_ALSA, .snddrv_name="second", .next=&sink};
static snd_driver_t first = {.Init=backend_reject, .snddrv_id=SNDDRV_ID_SDL, .snddrv_name="first", .next=&second};
void S_GetDriverList(snd_driver_t **p) { *p = &first; }
void S_GetNullDriver(snd_driver_t **p) { *p = &sink; }
static void startup(void)
{
	char *args[] = {"client", "-sndspeed", "22050", "-mixspeed", "37800", "-sndchannels", "8", "-sndmono", "-sndbits", "8"};
	parameters.argv = args;
	snd_mixspeed.integer = 44100;
	for (int n = 1; n <= 10; n++)
	{
		parameters.argc = n;
		S_ProcessCmdline();
		printf("format %d %d %d\n", desired_speed, desired_bits, desired_channels);
	}
	args[2] = "37800"; args[4] = "9000suffix"; args[6] = "3";
	S_ProcessCmdline();
	parameters.argc = 0;
	parameters.argv = NULL;
	snd_initialized = true;
	for (int i = 0; i < 4; i++)
	{
		first.userpreferred = i == 1;
		second.userpreferred = i == 2;
		if (i == 3) second.Init = backend_reject;
		S_Startup();
		printf("active %s %d\n", qsnd_driver->snddrv_name, sound_started);
	}
}
void IN_GPRumble(float a, float b, unsigned duration) { printf("rumble %g %g %u\n", a, b, duration); }
void S_PaintChannels(int end)
{
	printf("paint %d %d %d\n", soundtime, paintedtime, end);
	if (paintedtime < end) paintedtime = end;
}
void S_SetUnderwaterIntensity(float target) { printf("underwater %g\n", target); }
mleaf_t *Mod_PointInLeaf(vec3_t origin, qmodel_t *world)
{
	assert(world == &model);
	printf("leaf %g %g %g\n", origin[0], origin[1], origin[2]);
	return &leaf;
}
sfxcache_t *S_LoadSound(sfx_t *sfx)
{
	int n = sfx - sounds;
	printf("load %d\n", n);
	loads++;
	return n == 4 ? NULL : &cache[n];
}

/* Include every field, in order, without padding or host pointer values. */
static void channels(void)
{
	uint64_t hash = FNV_OFFSET;
	for (int i = 0; i < total_channels; ++i)
	{
		channel_t *c = &snd_channels[i];
		int fields[] = {c->sfx ? (int)(c->sfx - sounds) : -1,
			c->leftvol, c->rightvol, c->end, c->pos, c->entnum, c->entchannel};
		hash = digest(hash, fields, sizeof(fields));
		hash = digest(hash, c->origin, sizeof(c->origin));
		hash = digest(hash, &c->dist_mult, sizeof(c->dist_mult));
		hash = digest(hash, &c->master_vol, sizeof(c->master_vol));
		hash = digest(hash, c->extravol, sizeof(c->extravol));
	}
	printf("channels %d raw %d %016" PRIx64 "\n", total_channels, s_rawend, hash);
}

static void effects(void)
{
	vec3_t origin = {0}, right = {0, 1, 0}, forward = {1, 0, 0}, up = {0, 0, 1};
	vec3_t near = {-100, 0, 0}, far = {4000, 0, 0}, moved = {30, -60, 8};
	int first = NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS;
	cl.viewentity = 1;
	cl.worldmodel = &model;
	cls.state = ca_active;
	leaf.contents = CONTENTS_WATER;
	for (int i = 0; i < NUM_AMBIENTS; ++i)
	{
		ambient_sfx[i] = &sounds[i];
		leaf.ambient_sound_level[i] = i * 80;
		cache[i].length = i ? 8321 + i : 7;
		cache[i].loopstart = i == 3 ? -1 : 0;
	}
	ambient_level.value = .3f;
	ambient_fade.value = 100;
	snd_show.integer = 1;
	_snd_mixahead.value = .1f;
	S_StopAllSounds(true);
	S_StartSound(4, 0, sounds, near, .9f, 4);
	S_StartSound(4, 0, sounds, moved, .25f, 1);
	S_StartSound(1, 5, sounds+1, far, 1, 1);
	S_StartSound(2, 5, sounds+1, far, 1, 1);
	channels();
	S_StartSound(2, -1, sounds+2, near, .43f, .75f);
	S_UpdateSoundPos(1, 5, moved);
	S_StopSound(4, 0);
	S_StartSound(2, -1, sounds+4, moved, 1, 1);
	S_StopSound(1, 5);
	snd_mute_starts = 1;
	S_StartSound(7, 1, sounds, moved, 1, 1);
	snd_mute_starts = 0;
	channels();
	for (int i = NUM_AMBIENTS; i < first; ++i)
	{
		snd_channels[i].sfx = sounds;
		snd_channels[i].entnum = cl.viewentity;
		snd_channels[i].end = paintedtime + 399 - i;
	}
	assert(!SND_PickChannel(90, 0));
	assert(SND_PickChannel(1, 0) == &snd_channels[first-1]);
	S_StopAllSounds(false);
	S_StaticSound(sounds, far, 200, 64); /* the silent owner must still win */
	S_StaticSound(sounds, near, 230, 64);
	S_StaticSound(sounds+1, moved, 112, 42);
	S_StaticSound(sounds, near, 250, 64);
	S_StaticSound(sounds+3, near, 255, 64);
	S_StaticSound(sounds+4, near, 255, 64);
	S_StartSound(99, 0, sounds+2, moved, 1, .2f);
	for (int n = 1; n <= 8; n = n == 1 ? 2 : n + 2)
	{
		sn.channels = n;
		sn.samples = n * 1024;
		origin[0] = 0;
		for (int step = 0; step < 8; step++)
		{
			dma_pos = ((step * 411 + 125) % 1024) * n + n - 1;
			if (step == 2) snd_channels[first].leftvol = 255;
			if (step == 3 && n == 8) snd_channels[first].sfx = NULL;
			if (step == 4) origin[0] = 23;
			if (step == 5) cl.viewentity = 99;
			if (step == 6) cl.viewentity = 1;
			leaf.contents = step & 1 ? CONTENTS_SLIME : CONTENTS_EMPTY;
			leaf.ambient_sound_level[3] = step > 4 ? 2 : 150;
			ambient_level.value = step == 7 ? 0 : .3f;
			S_Update(origin, forward, right, up);
			channels();
		}
	}
	total_channels = MAX_CHANNELS;
	S_StaticSound(sounds, near, 220, 64);
	S_StopAllSounds(false);
	for (int i = 0; i < 3; i++)
	{
		memset(device, 0x51, sizeof(device));
		sn.samplebits = i ? 8 : 16;
		sn.signed8 = i == 2;
		s_rawend = 9823;
		S_ClearBuffer();
		printf("clear %d %d %d %016" PRIx64 "\n", sn.samplebits, sn.signed8, s_rawend,
			digest(FNV_OFFSET, device, sizeof(device)));
	}
	sn.buffer = NULL;
	s_rawend = 28;
	S_ClearBuffer();
	S_ExtraUpdate();
	assert(!locks && s_rawend == 28);
	sn.buffer = device;
	S_BlockSound();
	puts("nested block");
	S_BlockSound(); S_ExtraUpdate();
	S_UnblockSound(); S_ExtraUpdate(); S_UnblockSound(); S_UnblockSound();
	_snd_mixahead.value = .0025f;
	dma_pos = sn.samples - 1;
	S_ExtraUpdate();
	paintedtime = 0x40000001;
	dma_pos = 1;
	S_ExtraUpdate();
	assert(!locks && paintedtime == 1024);
}

static void raw_pcm(void)
{
	static short input[2 * 8219];
	for (int i = 0; i < 2 * 8219; i++) input[i] = (short)(i * 13717 + 32767);
	const int rates[] = {11025, 44100, 48000, 384000};
	for (int i = 0; i < 4; i++)
	for (int width = 1; width <= 2; width++)
	for (int n = 1; n <= 3; n++)
	{
		memset(s_rawsamples, 0xa5, sizeof(s_rawsamples));
		paintedtime = MAX_RAW_SAMPLES - 7;
		s_rawend = i & 1 ? 0 : paintedtime + 2;
		S_RawSamples(8219, rates[i], width, n, (byte *)input, .347f);
		printf("raw %d %d %d %d %016" PRIx64 "\n", rates[i], width, n, s_rawend,
			digest(FNV_OFFSET, s_rawsamples, sizeof(s_rawsamples)));
	}
}

/* Virtual searchpaths and a disc; no actual media or host files. */
static const struct { const char *path; unsigned id; } files[] = {
	{"music/menu.mp3", 2}, {"music/menu.ogg", 1},
	{"music/portal/track02.ogg", 4}, {"music/hexen2/track02.mp3", 3},
	{"music/track02.ogg", 2}, {"music/loose/track02.mp3", 8},
	{"quake/music/track02.ogg", 1}, {"quake/music/track02.mp3", 1},
	{"music/raven.ogg", 1}, {"music/loose/raven.mp3", 9},
	{"midi/raven.mid", 3}, {"midi/only.mid", 1}, {"music/direct.OGG", 1},
	{"music/track255.flac", 4}, {NULL, 0}
};
qboolean FS_FileExists(const char *name, unsigned *id)
{
	printf("probe %s\n", name);
	for (int i = 0; files[i].path; ++i)
		if (!strcmp(files[i].path, name)) { if (id) *id = files[i].id; return true; }
	return false;
}
unsigned FS_GetPortalsPathID(void) { return 4; }
int FS_QuakeMode(void) { return quake; }
int FS_ListSearchSubdirs(const char *dir, char dirs[][64], int max)
{
	assert(!strcmp(dir, "music") && max >= 3);
	strcpy(dirs[0], "portal"); strcpy(dirs[1], "loose"); strcpy(dirs[2], "hexen2");
	return 3;
}
int CDAudio_Play(byte track, qboolean loop) { printf("disc %d %d\n", track, loop); return disc ? 0 : -1; }
void CDAudio_Stop(void) { puts("stop disc"); }
int S_CodecIsAvailable(unsigned type)
{
	return type == CODECTYPE_VORBIS || type == CODECTYPE_MP3 || type == CODECTYPE_MID || type == CODECTYPE_FLAC ? 1 : -1;
}
snd_stream_t *S_CodecOpenStreamType(const char *name, unsigned type, qboolean loop)
{
	printf("open %s %u %d\n", name, type, loop);
	if (!FS_FileExists(name, NULL) || (damage && !strcmp(damage, name))) return NULL;
	codec.type = type;
	stream.codec = &codec;
	stream.loop = loop;
	stream.status = STREAM_PLAY;
	strcpy(stream.name, name);
	return &stream;
}
void S_CodecCloseStream(snd_stream_t *s) { printf("close %s %d\n", s->name, s->status); }
int S_CodecRewindStream(snd_stream_t *s) { printf("seek %s\n", s->name); return seek_error; }
int S_CodecJumpToOrder(snd_stream_t *s, int n) { printf("order %s %d\n", s->name, n); return 0; }
int S_CodecReadStream(snd_stream_t *s, int bytes, void *dest)
{
	assert(bytes > 0 && bytes <= 16384 && ++reads < 200);
	printf("read %s %d %d\n", s->name, bytes, reads);
	for (int i = 0; i < bytes; ++i) ((byte *)dest)[i] = i * 107 + reads;
	switch (read_mode) {
	case 1: return 0;
	case 2: return -19;
	case 3: return 1;
	case 4: return bytes + 3;
	case 5: return reads == 1 || reads == 3 ? 0 : bytes / 2;
	default: return bytes;
	}
}
static void *midi_open(const char *name) { printf("midi %s\n", name); return native ? &codec : NULL; }
static void midi_close(void **p) { puts("midi close"); *p = NULL; }
static void midi_pause(void **p) { assert(*p); puts("midi pause"); }
static void midi_resume(void **p) { assert(*p); puts("midi resume"); }
static void midi_advance(void **p) { assert(*p); puts("midi advance"); }
static void midi_gain(void **p, float gain) { assert(*p); printf("gain %g\n", gain); }
static midi_driver_t midi = {.available=true, .mididrv_open=midi_open, .mididrv_close=midi_close,
	.mididrv_pause=midi_pause, .mididrv_resume=midi_resume, .mididrv_advance=midi_advance, .mididrv_setvol=midi_gain};
void Cvar_RegisterVariable(cvar_t *v) { printf("register %s\n", v->name); }
void Cmd_AddCommand(const char *name, xcommand_t fn) { assert(fn); printf("command %s\n", name); }
int Cmd_Argc(void) { return 2; }
const char *Cmd_Argv(int i) { assert(i == 1); return argument; }

static void music(void)
{
	BGM_RegisterMidiDRV(&midi);
	BGM_Init();
	bgmtype.string = "midi";
	bgmvolume.value = .75f;
	midi_volume.value = 25;
	bgm_extmusic.value = 1;
	damage = "music/menu.mp3";
	BGM_PlayStartupMusic(); BGM_PlayStartupMusic();
	bgmtype.string = "none";
	BGM_Update(); BGM_PlayStartupMusic();
	assert(!bgmstream);
	damage = NULL;
	const char *types[] = {"midi", "CD", "mp3", "NONE"};
	for (int i = 0; i < 4; ++i)
	for (int n = 0; n < 4; ++n)
	{
		bgmtype.string = (char *)types[i];
		model.path_id = n == 1 ? 4 : 1;
		disc = n == 2;
		bgm_extmusic.value = n != 3;
		BGM_PlayMapMusic("raven", 2, n & 1);
		BGM_PlayMapMusic("missing", 2, true);
		BGM_PlayMapMusic(NULL, 0, true);
		BGM_PlayMapMusic("missing", 177, false);
	}
	bgmtype.string = "cd";
	bgm_extmusic.value = 1;
	strcpy(bgm_remap_names[2], "only");
	for (int i = 0; i < 4; i++)
	{
		quake = i != 0;
		model.path_id = i == 1 ? 1 : 0;
		disc = i == 3;
		damage = "quake/music/track02.ogg";
		BGM_PlayCDtrack(2, false);
		if (i == 2) assert(bgmstream && !strcmp(bgmstream->name, "quake/music/track02.mp3"));
	}
	quake = disc = 0;
	damage = NULL;
	BGM_PlayCDtrack(255, true);
	BGM_Play("direct.OGG");
	BGM_Play("unhandled.xyz");
	BGM_Play("raven");
	BGM_PlayMIDIorMusic("only.mid");
	BGM_PlayMIDIorMusic("");
	BGM_Play(NULL);
	native = 1;
	BGM_PlayMIDIorMusic("only");
	BGM_Pause(); BGM_Resume(); BGM_Update();
	s_rawend = 199;
	BGM_Stop(); assert(!s_rawend);
	native = 0;
	const char *args[] = {"0", "on", "toggle", "off", "1", "bogus"};
	BGM_Play("only.mid");
	for (unsigned i = 0; i < sizeof(args)/sizeof(*args); i++)
	{
		argument = args[i]; BGM_Loop_f();
		printf("loop %d %d\n", bgmloop, bgmstream->loop);
	}
	for (int i = 0; i < 17; ++i)
	{
		read_mode = i <= 5 ? i : (i == 6 || i == 7 ? 1 : 0);
		seek_error = i == 6 ? -25 : 0;
		bgmloop = i != 7;
		bgmvolume.value = i == 8 || i == 9 ? 0 : .75f;
		BGM_Play(i == 9 ? "only.mid" : "direct.OGG");
		stream.info.rate = i == 10 ? 0 : i == 11 ? 384000 : i == 12 ? 11025 : 44100;
		stream.info.width = i == 13 ? 3 : i == 14 ? 1 : 2;
		stream.info.channels = i == 15 ? 6 : i == 14 ? 1 : 2;
		paintedtime = 8173;
		s_rawend = i == 16 ? paintedtime + 99 : 29;
		reads = 0;
		memset(s_rawsamples, 0x33, sizeof(s_rawsamples));
		BGM_Pause(); BGM_Pause(); BGM_Update();
		printf("paused %d %d\n", stream.status, s_rawend);
		BGM_Resume(); BGM_Resume(); BGM_Update();
		printf("filled %d %d %d %d %016" PRIx64 "\n", i, stream.status, s_rawend, reads,
			digest(FNV_OFFSET, s_rawsamples, sizeof(s_rawsamples)));
	}
	BGM_Shutdown();
}

static void playback(FILE *out)
{
	trace = out;
	srand(8223);
	/* Startup drives both explicit selection and automatic fallback. */
	shm = &sn;
	sn.buffer = device;
	sn.speed = 44100;
	sn.channels = 2;
	sn.samples = 2048;
	sn.samplebits = 16;
	startup();
	qsnd_driver = &driver;
	sound_started = true;
	effects();
	raw_pcm();
	music();
}

#undef printf
#undef puts
