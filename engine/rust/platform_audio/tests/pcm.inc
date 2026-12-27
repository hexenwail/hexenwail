/* SPDX-License-Identifier: GPL-2.0-or-later
 * libasound's nonblocking PCM protocol, including lookup and ownership. */
static quakeparms_t args;
quakeparms_t *host_parms = &args;
const int tryrates[] = {44100, 48000, 22050, 11025, 96000, 24000, 16000, 8000};
const int MAX_TRYRATES = sizeof(tryrates) / sizeof(*tryrates);
int paintedtime, soundtime;
int COM_CheckParm(const char *name)
{
	assert(!strcmp(name, "-alsadev"));
	return com_argc > 1;
}

static snd_pcm_t device;
static snd_pcm_hw_params_t hardware;
static snd_pcm_sw_params_t software;
static snd_pcm_channel_area_t area = { pcm_bytes, 0, 32 };
static int opened, have_hw, have_sw, loaded, lookup, missing, fail_load;
static int bad_format, bad_channels, bad_rate, odd_buffer, bad_map;
static const char *failure = "";
static unsigned long frames_requested;
static unsigned long map_offset;
static int event(const char *name)
{
	puts(name);
	return !strcmp(failure, name) ? -19 : 0;
}
static int snd_pcm_open(snd_pcm_t **dest, const char *name, snd_pcm_stream_t stream, int mode)
{
	assert(loaded && !opened && stream == SND_PCM_STREAM_PLAYBACK && mode == SND_PCM_NONBLOCK);
	printf("device name=%s\n", name);
	if (event("open") < 0) return -19;
	*dest = &device;
	opened = 1;
	return 0;
}
static int snd_pcm_close(snd_pcm_t *p)
{
	assert(opened && p == &device && !have_hw && !have_sw);
	opened = 0;
	return event("close");
}
static const char *snd_strerror(int error) { assert(error == -19); return "test ALSA error"; }
#define PARAMS(type, storage, active) \
static int snd_pcm_##type##_params_malloc(snd_pcm_##type##_params_t **out) \
{ \
	assert(opened && !active); \
	if (event(#type " malloc") < 0) return -19; \
	*out = &storage; active = 1; return 0; \
} \
static void snd_pcm_##type##_params_free(snd_pcm_##type##_params_t *p) \
{ \
	assert(opened && active && p == &storage); \
	active = 0; puts(#type " free"); \
} \
static int snd_pcm_##type##_params(snd_pcm_t *p, snd_pcm_##type##_params_t *v) \
{ \
	assert(p == &device && active && v == &storage); \
	return event(#type " install"); \
}
PARAMS(hw, hardware, have_hw)
PARAMS(sw, software, have_sw)
#undef PARAMS

#define HW snd_pcm_t *p, snd_pcm_hw_params_t *h
#define SW snd_pcm_t *p, snd_pcm_sw_params_t *s
#define CHECK_HW() assert(p == &device && h == &hardware && have_hw)
#define CHECK_SW() assert(p == &device && s == &software && have_sw)
static int snd_pcm_hw_params_any(HW) { CHECK_HW(); return event("hw any"); }
static int snd_pcm_hw_params_set_access(HW, int access)
{
	CHECK_HW(); assert(access == SND_PCM_ACCESS_MMAP_INTERLEAVED); return event("access");
}
static int snd_pcm_hw_params_set_format(HW, int format)
{
	CHECK_HW(); printf("format %d\n", format); return bad_format-- > 0 ? -19 : 0;
}
static int snd_pcm_hw_params_set_channels(HW, unsigned channels)
{
	CHECK_HW(); assert(channels == 1 || channels == 2);
	printf("channels %u\n", channels); return bad_channels-- > 0 ? -19 : 0;
}
static int snd_pcm_hw_params_set_rate_near(HW, unsigned *rate, int *dir)
{
	CHECK_HW(); assert(!dir); printf("rate %u\n", *rate);
	if (bad_rate-- > 0) { *rate = 197; return -19; }
	if (odd_buffer) *rate += 101;
	return 0;
}
static int snd_pcm_hw_params_set_buffer_size_near(HW, unsigned long *frames)
{
	CHECK_HW(); frames_requested = *frames;
	printf("buffer %lu\n", *frames); return event("set buffer");
}
static int snd_pcm_hw_params_get_buffer_size(const snd_pcm_hw_params_t *h, unsigned long *frames)
{
	assert(h == &hardware && have_hw); *frames = frames_requested + odd_buffer;
	return event("get buffer");
}
static int snd_pcm_hw_params_get_period_size(const snd_pcm_hw_params_t *h, unsigned long *n, int *dir)
{
	abort(); /* Required symbol, never queried by the engine. */
}
static int snd_pcm_hw_params_set_period_size_near(HW, unsigned long *frames, int *dir)
{
	CHECK_HW(); assert(!dir); printf("frames %lu\n", *frames); return event("set period");
}
static int snd_pcm_sw_params_current(SW) { CHECK_SW(); return event("current"); }
static int snd_pcm_sw_params_set_start_threshold(SW, unsigned long n)
{
	CHECK_SW(); assert(n == ~0U); return event("start threshold");
}
static int snd_pcm_sw_params_set_stop_threshold(SW, unsigned long n)
{
	CHECK_SW(); assert(n == ~0U); return event("stop threshold");
}
static int snd_pcm_avail_update(snd_pcm_t *p) { assert(opened && p == &device); return event("avail"); }
static int snd_pcm_mmap_begin(snd_pcm_t *p, const snd_pcm_channel_area_t **areas,
                              unsigned long *offset, unsigned long *n)
{
	assert(opened && p == &device);
	if (bad_map) return -19;
	printf("mmap %lu\n", *n);
	*areas = &area;
	*offset = map_offset;
	if (*n > 73) *n = 73;
	map_offset += *n;
	return 0;
}
static long snd_pcm_mmap_commit(snd_pcm_t *p, unsigned long offset, unsigned long n)
{
	assert(opened && p == &device); printf("commit %lu %lu\n", offset, n); return n;
}
static int snd_pcm_state(snd_pcm_t *p) { printf("state %d\n", p->state); return p->state; }
static int snd_pcm_start(snd_pcm_t *p) { assert(p->state == SND_PCM_STATE_PREPARED); return event("start"); }
static int snd_pcm_pause(snd_pcm_t *p, int enable) { assert(opened); printf("pause %d\n", enable); return 0; }
static int snd_pcm_drop(snd_pcm_t *p) { assert(opened && p == &device); return event("drop"); }

void *__wrap_dlopen(const char *name, int flags)
{
	assert(!loaded && !strcmp(name, "libasound.so.2") && flags == (RTLD_GLOBAL | RTLD_NOW));
	puts("dlopen");
	if (fail_load) return NULL;
	loaded = 1;
	return &loaded;
}
char *__wrap_dlerror(void) { return "test loader error"; }
int __wrap_dlclose(void *handle)
{
	assert(loaded && !opened && handle == &loaded);
	loaded = 0;
	if (strcmp(failure, "open")) puts("dlclose");
	return 0;
}
void *__wrap_dlsym(void *handle, const char *name)
{
#ifndef STANDALONE
	/* libtest resolves optional libc symbols, not PCM symbols. */
	extern void *__real_dlsym(void *, const char *);
	if (handle == RTLD_DEFAULT) return __real_dlsym(handle, name);
#endif
	assert(handle == &loaded && loaded);
	printf("lookup %s\n", name);
	if (++lookup == missing) return NULL;
#define ALSA_FUNC(ret, func, params) if (!strcmp(name, #func)) return (void *)func;
#include "alsa_funcs.h"
#undef ALSA_FUNC
	abort();
}

static void alsa_case(snd_driver_t *d, const char *fail, int success)
{
	int formats = bad_format, layouts = bad_channels, rates = bad_rate;
	hash = UINT64_C(14695981039346656037);
	failure = fail;
	map_offset = 37;
	lookup = fallback_lines = 0;
	memset(&descriptor, 0xa5, sizeof(descriptor));
	int ok = d->Init(&descriptor);
	assert(ok == success && !!shm == ok && opened == ok && !have_hw && !have_sw);
	if (ok) {
		assert(shm->buffer == pcm_bytes && shm->channels <= 2);
		assert(fallback_lines == (desired_channels > 2));
		trace_dma(d);
		assert(shm->samplepos == 37 * shm->channels);
		d->BlockSound(); d->UnblockSound();
		for (device.state = 1; device.state <= 4; device.state++) {
			d->LockBuffer();
			printf("position %d\n", d->GetDMAPos());
			trace_dma(d);
			paintedtime = 90 + 17 * device.state; soundtime = 70;
			d->Submit();
		}
	}
	d->Shutdown(); d->Shutdown();
	assert(!shm && !opened && !d->GetDMAPos() && (!ok || !descriptor.buffer));
	/* One intentional delta: the frozen C leaks its loader reference when
	 * opening the PCM fails. Rust must release it without closing a PCM. */
	assert(loaded == (ORIGINAL && !strcmp(fail, "open")));
	if (records)
		fprintf(records, "alsa %d %d %d %d %d %d %d %d %d %d %d %d %d %s %016" PRIx64 "\n",
		        desired_channels, desired_bits, desired_speed, com_argc, fail_load, missing,
		        odd_buffer, formats, layouts, rates, lookup, ok, ok ? descriptor.samples : 0,
		        *fail ? fail : "-", hash);
	loaded = 0;
	bad_rate = bad_channels = bad_format = 0;
}

static void test_alsa(snd_driver_t *d)
{
	static char *argv[] = {"hexenwail", "-alsadev", "hw:test", NULL};
	const char *stages[] = {"open", "hw malloc", "hw any", "access", "set buffer", "get buffer",
		"set period", "hw install", "sw malloc", "current", "start threshold", "stop threshold", "sw install"};
	bad_rate = bad_channels = bad_format = odd_buffer = 0;
	com_argv = argv;
	com_argc = 2; /* -alsadev without a value */
	desired_speed = 48000; desired_channels = 8; desired_bits = 16;
	alsa_case(d, "", 1);
	int total = lookup;
	fail_load = 1; alsa_case(d, "", 0); fail_load = 0;
	for (missing = 1; missing <= total; missing++) alsa_case(d, "", 0);
	missing = 0;
	com_argc = 3;
	for (size_t i = 0; i < SDL_arraysize(stages); i++) alsa_case(d, stages[i], 0);
	bad_format = 2; alsa_case(d, "", 0);
	bad_channels = 2; alsa_case(d, "", 0);
	bad_rate = MAX_TRYRATES + 1; alsa_case(d, "", 0);
	for (int i = 0; i < MAX_TRYRATES; i++) {
		desired_speed = tryrates[i];
		desired_channels = i % 3 == 0 ? 1 : i % 3 == 1 ? 2 : 6;
		desired_bits = i % 2 ? 16 : 8;
		odd_buffer = i % 2;
		alsa_case(d, "", 1);
		bad_format = bad_channels = 1;
		bad_rate = i + 1;
		alsa_case(d, "", 1);
	}
}
