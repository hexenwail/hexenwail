/* SPDX-License-Identifier: GPL-2.0-or-later
 * One driver table per executable. The original and the production adapter
 * see the same scripted backend, but are never linked to one another. */
#include <assert.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Digest each session separately: the lookup prefixes, diagnostics, device
 * calls and DMA observations repeat thousands of lines across the grid. */
static FILE *records;
static uint64_t hash;
static void digest(const unsigned char *data, size_t len)
{
	while (len--) hash = (hash ^ *data++) * UINT64_C(1099511628211);
}

static void tracev(const char *fmt, va_list args)
{
	char line[512];
	int n = vsnprintf(line, sizeof(line), fmt, args);
	assert(n >= 0 && (size_t)n < sizeof(line));
	digest((const unsigned char *)line, n);
}
static void tracef(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void tracef(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	tracev(fmt, args);
	va_end(args);
}
#define printf tracef
#define puts(s) tracef("%s\n", (s))

volatile dma_t *shm;
int desired_speed, desired_bits, desired_channels;
static int fallback_lines;
static dma_t descriptor;
static quakeparms_t args;
quakeparms_t *host_parms = &args;
int safemode;
int COM_CheckParm(const char *name)
{
	for (int i = 1; i < com_argc; ++i)
		if (!strcmp(com_argv[i], name)) return i;
	return 0;
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list args;
	printf("print %u ", flags);
	va_start(args, fmt);
	tracev(fmt, args);
	va_end(args);
	if (strstr(fmt, "device has") || strstr(fmt, "channel output is not supported")) fallback_lines++;
}

static void trace_dma(const snd_driver_t *d)
{
	assert(shm == &descriptor && shm->buffer);
	printf("%s id=%d channels=%d samples=%d chunk=%d pos=%d bits=%d signed=%d speed=%d\n",
	       d->snddrv_name, d->snddrv_id, shm->channels, shm->samples, shm->submission_chunk,
	       shm->samplepos, shm->samplebits, shm->signed8, shm->speed);
}

static int fail_alloc;
/* Cargo's test runner allocates concurrently with the fake audio thread. */
static _Thread_local int tracking;
static _Thread_local void *allocation;
static size_t allocated_bytes;
void *__real_calloc(size_t, size_t);
void __real_free(void *);
void *__wrap_calloc(size_t n, size_t size)
{
	if (!tracking || !shm) return __real_calloc(n, size);
	assert(!allocation);
	allocated_bytes = n * size;
	return allocation = fail_alloc ? NULL : __real_calloc(n, size);
}
void __wrap_free(void *p)
{
	if (p == allocation) allocation = NULL;
	__real_free(p);
}

struct SDL_AudioStream {
	SDL_AudioSpec spec;
	SDL_AudioStreamCallback callback;
	void *data;
	int open, locked, playing;
};
static SDL_AudioStream fake;
static const char *driver;
static int initialized, device_channels, fail_init, fail_query, fail_set, fail_requery, did_set;
static int max_rate = 192000;
static SDL_AudioFormat override_format;
static unsigned char pcm_bytes[256 * 1024];
static size_t emitted;

bool SDL_InitSubSystem(SDL_InitFlags f)
{
	assert(!initialized && f == SDL_INIT_AUDIO);
	puts("init");
	initialized = !fail_init;
	return initialized;
}
void SDL_QuitSubSystem(SDL_InitFlags f)
{
	assert(initialized && f == SDL_INIT_AUDIO && !fake.open);
	initialized = 0;
	puts("quit");
}
const char *SDL_GetError(void) { return "test SDL error"; }
const char *SDL_GetCurrentAudioDriver(void) { return driver; }
SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID id, const SDL_AudioSpec *spec,
                                          SDL_AudioStreamCallback cb, void *data)
{
	assert(initialized && !fake.open && id == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
	printf("open %u %d %d\n", (unsigned)spec->format, spec->channels, spec->freq);
	if (spec->freq > max_rate) return NULL;
	fake = (SDL_AudioStream){*spec, cb, data, 1, 0, 0};
	if (override_format) fake.spec.format = override_format;
	return &fake;
}
void SDL_DestroyAudioStream(SDL_AudioStream *s)
{
	assert(s == &fake && s->open && !s->locked);
	s->open = s->playing = 0;
	puts("destroy");
}
bool SDL_GetAudioStreamFormat(SDL_AudioStream *s, SDL_AudioSpec *src, SDL_AudioSpec *dst)
{
	assert(s->open && !dst);
	puts("get format");
	if (fail_query || (did_set && fail_requery)) return false;
	*src = s->spec;
	return true;
}
bool SDL_SetAudioStreamFormat(SDL_AudioStream *s, const SDL_AudioSpec *src, const SDL_AudioSpec *dst)
{
	assert(s->open && !dst);
	printf("set %u %d %d\n", (unsigned)src->format, src->channels, src->freq);
	if (fail_set) return false;
	s->spec = *src;
	did_set = 1;
	return true;
}
SDL_AudioDeviceID SDL_GetAudioStreamDevice(SDL_AudioStream *s) { assert(s->open); return 7; }
bool SDL_GetAudioDeviceFormat(SDL_AudioDeviceID id, SDL_AudioSpec *spec, int *frames)
{
	assert(id == 7 && !frames);
	printf("device %d\n", device_channels);
	*spec = (SDL_AudioSpec){SDL_AUDIO_S16, device_channels, 48000};
	return device_channels >= 0;
}
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *s)
{
	assert(s->open && shm && shm->buffer && !s->playing);
	s->playing = 1;
	puts("resume");
	return true;
}
bool SDL_PauseAudioStreamDevice(SDL_AudioStream *s)
{
	assert(s->open && s->playing);
	s->playing = 0;
	puts("pause");
	return true;
}
bool SDL_LockAudioStream(SDL_AudioStream *s)
{
	assert(s->open && !s->locked);
	s->locked = 1;
	puts("lock");
	return true;
}
bool SDL_UnlockAudioStream(SDL_AudioStream *s)
{
	assert(s->open && s->locked);
	s->locked = 0;
	puts("unlock");
	return true;
}
bool SDL_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len)
{
	assert(s->playing && !s->locked && emitted + len <= sizeof(pcm_bytes));
	memcpy(pcm_bytes + emitted, buf, len);
	emitted += len;
	return true;
}

static void callback(snd_driver_t *d, int position, int bytes)
{
	emitted = 0;
	descriptor.samplepos = position;
	fake.callback(fake.data, &fake, bytes, bytes + 80);
	assert(emitted == bytes);
	digest(pcm_bytes, emitted);
	d->LockBuffer();
	printf("pcm %d %d %d\n", position, bytes, shm ? d->GetDMAPos() : -1);
	for (int i = 0; i < bytes; i++) {
		unsigned start = position * (descriptor.samplebits / 8);
		assert(pcm_bytes[i] == (shm ? descriptor.buffer[(start + i) % allocated_bytes] : 0));
	}
	d->Submit();
}

static void sdl_case(snd_driver_t *d, int success, int paint)
{
	int requested = desired_channels;
	hash = UINT64_C(14695981039346656037);
	did_set = fallback_lines = 0;
	memset(&descriptor, 0xa5, sizeof(descriptor));
	int ok = d->Init(&descriptor);
	assert(ok == success && !!shm == ok && fake.open == ok && initialized == ok);
	if (ok) {
		int channels = requested;
		if (requested > 2 && device_channels > 0 && device_channels < requested)
			channels = device_channels >= 6 ? 6 : device_channels >= 4 ? 4 : 2;
		assert(fallback_lines == (requested != channels));
		if (fail_set) channels = requested;
		assert(shm->channels == channels && channels == fake.spec.channels);
		int frames = shm->samples / channels;
		assert(frames > 0 && !(frames & (frames - 1)) && frames * channels == shm->samples);
		if (requested <= 2 && shm->speed == 44100) assert(shm->samples == 16384 * requested);
		assert(shm->buffer == allocation && allocated_bytes == shm->samples * (shm->samplebits / 8));
		trace_dma(d);
		d->BlockSound();
		d->UnblockSound();
		if (paint) {
			d->LockBuffer();
			for (size_t i = 0; i < allocated_bytes; ++i) {
				assert(!shm->buffer[i]);
				shm->buffer[i] = i * 37 + i / 251;
			}
			d->Submit();
			int frame = channels * (shm->samplebits / 8);
			callback(d, 0, 47 * frame);
			callback(d, shm->samples - 2 * channels, 2 * frame);
			callback(d, shm->samplepos, 3 * frame);
			callback(d, shm->samples - 2 * channels, 11 * frame);
			callback(d, shm->samples, 2 * frame);
			shm = NULL;
			callback(d, 0, frame * 1000);
			shm = &descriptor;
		}
	}
	d->Shutdown();
	d->Shutdown();
	d->LockBuffer(); d->Submit(); d->BlockSound(); d->UnblockSound();
	assert(!initialized && !fake.open && !allocation && !shm && (!ok || !descriptor.buffer));
	assert(!strcmp(d->snddrv_name, "SDL"));
	fprintf(records, "sdl %d %d %d %d %d %d %d %d %d %d %d %d %u %s %d %d %d %016" PRIx64 "\n",
	        requested, desired_bits, desired_speed, device_channels, max_rate, fail_set,
	        fail_requery, fail_init, fail_query, fail_alloc, paint, ok, (unsigned)override_format,
	        driver ? driver : "-", ok ? descriptor.channels : 0, ok ? descriptor.samples : 0,
	        ok ? descriptor.speed : 0, hash);
}

static void test_sdl(snd_driver_t *d)
{
	const int requests[] = {1, 2, 4, 6, 8};
	const int devices[] = {-1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 16};
	const int rates[] = {8000, 11025, 11026, 22050, 22051, 44100, 44101, 56000, 56001, 192000};
	const char *names[] = {NULL, "pipewire", "pulseaudio", "alsa", "wasapi", "coreaudio", "emscripten", "other"};
	max_rate = 192000;
	driver = "emscripten";
	desired_speed = 44100;
	for (int fail = 0; fail < 3; fail++) {
		fail_set = fail == 1;
		fail_requery = fail == 2;
		for (desired_bits = 8; desired_bits <= 16; desired_bits += 8)
		for (size_t i = 0; i < SDL_arraysize(requests); i++)
		for (size_t j = 0; j < SDL_arraysize(devices); j++) {
			desired_channels = requests[i];
			device_channels = devices[j];
			sdl_case(d, 1, !fail && device_channels == 8);
		}
	}
	fail_requery = 0;
	desired_bits = 16;
	desired_channels = 2;
	for (size_t i = 0; i < SDL_arraysize(rates); ++i) {
		driver = names[i % SDL_arraysize(names)];
		desired_speed = rates[i];
		sdl_case(d, 1, 1);
	}
	desired_speed = 48000;
	max_rate = 44100;
	sdl_case(d, 1, 0);
	assert(descriptor.speed == 44100);
	max_rate = 0;
	sdl_case(d, 0, 0);
	desired_speed = 44100;
	sdl_case(d, 0, 0);
	max_rate = 44100;
	fail_init = 1; sdl_case(d, 0, 0); fail_init = 0;
	fail_query = 1; sdl_case(d, 0, 0); fail_query = 0;
	fail_alloc = 1; sdl_case(d, 0, 0); fail_alloc = 0;
	override_format = SDL_AUDIO_F32; sdl_case(d, 0, 0);
	override_format = SDL_AUDIO_S8; sdl_case(d, 1, 1);
	override_format = 0;
	desired_channels = 5; sdl_case(d, 0, 0);
}

#if HAVE_ALSA_SOUND
#include "pcm.inc"
#endif

static void audio_trace(FILE *out)
{
	records = out;
	tracking = 1;
	test_sdl(&snddrv_sdl);
#if HAVE_ALSA_SOUND
	test_alsa(&snddrv_alsa);
#endif
	tracking = 0;
	records = NULL;
}

#if HAVE_ALSA_SOUND && !ORIGINAL
static void failed_mapping(void)
{
	/* Undefined in C: the original dereferences uninitialized areas. */
	bad_map = 1;
	desired_speed = 44100; desired_channels = 2; desired_bits = 16;
	alsa_case(&snddrv_alsa, "", 0);
	bad_map = 0;
}
#endif

#ifdef STANDALONE
#if !ORIGINAL
#include "../../snd_playback.h"
static void test_drivers(int argc, char **argv)
{
	snd_driver_t *first, *sink, *expected;
	S_GetNullDriver(&sink);
	S_GetDriverList(&first);
	assert(first == sink && sink->snddrv_id == SNDDRV_ID_NULL && !sink->next);
	assert(!strcmp(sink->snddrv_name, "NULL"));
	com_argc = argc;
	com_argv = argv;
	safemode = COM_CheckParm("-safe");
	S_DriversInit();
	S_GetDriverList(&first);
	assert(first == &snddrv_sdl);
	assert(first->userpreferred == !!COM_CheckParm("-sndsdl"));
	assert(sink->userpreferred == !!(safemode || COM_CheckParm("-s") || COM_CheckParm("-nosound")));
	expected = sink->userpreferred ? sink : first;
#if HAVE_ALSA_SOUND
	assert(first->next == &snddrv_alsa && snddrv_alsa.next == sink);
	assert(snddrv_alsa.userpreferred == !!COM_CheckParm("-sndalsa"));
	if (snddrv_alsa.userpreferred) expected = &snddrv_alsa;
#else
	assert(first->next == sink);
#endif
	if (first->userpreferred) expected = first;
	com_argc = 0;
	safemode = 0;
	S_DriversInit();
	assert(hw_snd_driver(first, 0) == expected);
	assert(hw_snd_driver(expected, 1) == (expected->userpreferred ? NULL : expected->next));
	shm = &descriptor;
	assert(!sink->Init(&descriptor) && !shm);
	sink->LockBuffer();
	assert(!sink->GetDMAPos());
	sink->Submit();
	sink->BlockSound();
	sink->UnblockSound();
	sink->Shutdown();
}
#endif

/* Time the steady-state 48 kHz stereo stream including natural ring wraps.
 * A fake SDL still copies bytes, but does not wait for a physical device. */
static double time_callback(snd_driver_t *d)
{
	enum { iterations = 100000, bytes = 1000 * 2 * 2 };
	desired_speed = 48000; desired_channels = 2; desired_bits = 16;
	assert(d->Init(&descriptor));
	clock_t start = clock();
	for (int i = 0; i < iterations; i++) {
		emitted = 0;
		fake.callback(fake.data, &fake, bytes, bytes);
		assert(emitted == bytes);
	}
	clock_t elapsed = clock() - start;
	d->Shutdown();
	return elapsed * 1e9 / CLOCKS_PER_SEC / iterations;
}

int main(int argc, char **argv)
{
	if (argc == 1) {
		audio_trace(stdout);
#if !ORIGINAL
	} else if (!strcmp(argv[1], "drivers")) {
		test_drivers(argc - 1, argv + 1);
#endif
	} else if (argc == 2 && !strcmp(argv[1], "benchmark")) {
		tracking = 1;
		fprintf(stdout, "%.9f\n", time_callback(&snddrv_sdl));
#if HAVE_ALSA_SOUND && !ORIGINAL
	} else if (argc == 2 && !strcmp(argv[1], "failed-mapping")) {
		failed_mapping();
#endif
	} else {
		return 2;
	}
	return fflush(stdout) || ferror(stdout);
}
#endif
