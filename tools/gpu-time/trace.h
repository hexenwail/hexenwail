/* Linux, one Hexenwail render thread. HW_FRAME is the PIE offset used by
 * gpu-replay.py. Keep the recording frame, not the query retirement frame. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <inttypes.h>
#include <link.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static FILE *out;
static const int *host;
static unsigned batches, measured, dropped, pending;

static int locate(struct dl_phdr_info *info, size_t size, void *data)
{
	(void)size;
	if (*info->dlpi_name)
		return 0;
	host = (const int *)(info->dlpi_addr + strtoull(data, NULL, 16));
	return 1;
}

static void start_trace(void)
{
	static char buffer[65536];
	if (out)
		return;
	char *frame = getenv("HW_FRAME"), *path = getenv("HW_GPU_TIME");
	if (!frame || !*frame || !path || !dl_iterate_phdr(locate, frame)) {
		fprintf(stderr, "gpu-time: need HW_FRAME and HW_GPU_TIME\n");
		exit(1);
	}
	/* SDL can unload/reload its Vulkan library during driver probes. */
	out = fopen(path, "a");
	if (!out) {
		perror(path);
		exit(1);
	}
	setvbuf(out, buffer, _IOFBF, sizeof(buffer));
	if (ftell(out) == 0)
		fputs("host_frame,batch,kind,label,pass,wall_ns,cpu_ns,device_ns,x,y,z\n", out);
}

__attribute__((destructor)) static void finish_trace(void)
{
	if (!out)
		return;
	bool failed = ferror(out);
	if (fclose(out) || failed)
		fprintf(stderr, "gpu-time: trace write failed\n");
	fflush(stdout);
	fprintf(stderr, "gpu-time: measured %u passes, dropped %u, unretired %u; %s\n",
	        measured, dropped, pending,
	        measured ? "see CSV for device intervals" : "GPU timing unavailable");
}

typedef struct { uint64_t wall, cpu; } stamp;

static uint64_t ns(clockid_t id)
{
	struct timespec t;
	clock_gettime(id, &t);
	return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static stamp now(void)
{
	return (stamp){ns(CLOCK_MONOTONIC), ns(CLOCK_THREAD_CPUTIME_ID)};
}

static stamp elapsed(stamp begin, stamp end)
{
	return (stamp){end.wall - begin.wall, end.cpu - begin.cpu};
}

static void api(const char *kind, const char *label, stamp begin)
{
	stamp d = elapsed(begin, now());
	fprintf(out, "%d,,%s,%s,,%" PRIu64 ",%" PRIu64 ",,,,\n", *host, kind, label, d.wall, d.cpu);
}

static void interval(int frame, unsigned batch, unsigned pass, const char *label,
                     stamp d, uint64_t device, unsigned x, unsigned y, unsigned z)
{
	fprintf(out, "%d,%u,pass,%s,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%u,%u\n",
	        frame, batch, label, pass, d.wall, d.cpu, device, x, y, z);
	measured++;
}
