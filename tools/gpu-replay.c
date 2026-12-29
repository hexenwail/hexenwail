/* Linux preload helper for gpu-replay.py. Keep I/O and symbol lookup out of
 * measured frames. The Nix client is an unstripped PIE; offsets come from nm. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uintptr_t focus, focus_end, pace, pace_end;
static const int *frame, *samples;
static const double *oldtime;
static uint64_t stamps[30000], epoch, ticks;
static unsigned count;
static int scene = -1;
static uint64_t (*flags)(void *);
static uint64_t (*clock_ns)(void);

static uintptr_t offset(const char *key)
{
	return strtoull(getenv(key), NULL, 16);
}

static int locate(struct dl_phdr_info *info, size_t size, void *data)
{
	uintptr_t base = info->dlpi_addr;
	(void)size;
	(void)data;
	if (*info->dlpi_name)
		return 0;
	focus = base + offset("HW_FOCUS");
	focus_end = focus + offset("HW_FOCUS_SIZE");
	frame = (const int *)(base + offset("HW_FRAME"));
	samples = (const int *)(base + offset("HW_SAMPLES"));
	if (getenv("HW_CAPTURE")) {
		pace = base + offset("HW_PACE");
		pace_end = pace + offset("HW_PACE_SIZE");
		oldtime = (const double *)(base + offset("HW_OLDTIME"));
	}
	return 1;
}

__attribute__((constructor)) static void init(void)
{
	/* The bundled launcher is a shell; only instrument the SDL client. */
	flags = dlsym(RTLD_NEXT, "SDL_GetWindowFlags");
	clock_ns = dlsym(RTLD_NEXT, "SDL_GetTicksNS");
	if (flags && getenv("HW_FRAME"))
		dl_iterate_phdr(locate, NULL);
}

uint64_t SDL_GetWindowFlags(void *window)
{
	uintptr_t pc = (uintptr_t)__builtin_return_address(0);
	if (pc >= focus && pc < focus_end && (unsigned)*frame < sizeof(stamps)/sizeof(*stamps)) {
		struct timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		/* Focus may be checked more than once per host frame. */
		count = *frame + 1;
		stamps[count-1] = (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
		if (*frame == 64) {
			scene = *samples;
			if (!scene && getenv("HW_GL")) {
				typedef void (*get_int)(unsigned, int *);
				get_int (*proc)(const char *) = dlsym(RTLD_NEXT, "SDL_GL_GetProcAddress");
				get_int query = proc("glGetIntegerv");
				query(0x80a9 /* GL_SAMPLES */, &scene);
			}
		}
	}
	return flags(window);
}

/* Fixed simulation dt alone doesn't freeze realtime-driven water. Only the
 * screenshot run substitutes 72 Hz, and only inside the host frame pacer. */
uint64_t SDL_GetTicksNS(void)
{
	uintptr_t pc = (uintptr_t)__builtin_return_address(0);
	if (pc >= pace && pc < pace_end) {
		if (!ticks)
			epoch = (uint64_t)(*oldtime * 1e9 + 0.5);
		return epoch + (++ticks * 1000000000ULL + 36) / 72;
	}
	return clock_ns();
}

__attribute__((destructor)) static void finish(void)
{
	if (count) {
		FILE *fp = fopen(getenv("HW_STAMPS"), "w");
		if (!fp)
			return;
		fprintf(fp, "%d %lu\n", scene, (unsigned long)ticks);
		for (unsigned i = 0; i < count; ++i)
			fprintf(fp, "%lu\n", (unsigned long)stamps[i]);
		fclose(fp);
	}
}
