/* Observe gl_rmain.c's RPROF ring (+r_speeds 2), including sets retired
 * together, only when the engine's final GL_QUERY_RESULT_AVAILABLE succeeds.
 * Dispatches through swap share that lifetime. Those after the last view
 * marker (e.g. Hi-Z) need one more availability check. */
#include "trace.h"
#include <GL/glcorearb.h>

typedef void (*proc)(void);
static proc (*get_proc)(const char *);
static bool (*swap)(void *);
static PFNGLGENQUERIESPROC generate;
static PFNGLQUERYCOUNTERPROC counter;
static PFNGLGETQUERYOBJECTIVPROC available;
static PFNGLGETQUERYOBJECTUI64VPROC result;
static PFNGLCLIENTWAITSYNCPROC client_wait;
static PFNGLFINISHPROC finish;
static PFNGLMULTIDRAWELEMENTSINDIRECTPROC multidraw;
static PFNGLDISPATCHCOMPUTEPROC dispatch;

/* Index 6 closes the view. 7/8 bracket shadow drawing inside world. */
enum { RING = 4, END = 6, QUERIES = END + 3, DISPATCHES = 64 };
struct dispatch_sample {
	unsigned x, y, z;
	stamp cpu;
};
static struct view {
	GLuint ids[QUERIES];
	stamp times[QUERIES];
	GLuint compute_ids[DISPATCHES * 2];
	struct dispatch_sample samples[DISPATCHES];
	unsigned count, nested;
	unsigned written, batch;
	int frame;
} views[RING], *active;
static uint64_t mask;

static void gen_queries(GLsizei count, GLuint *ids)
{
	generate(count, ids);
	active = NULL;
	dropped += pending;
	pending = 0;
	memset(views, 0, sizeof(views));
	mask = 0;
	GLint bits = 0;
	PFNGLGETQUERYIVPROC get = (PFNGLGETQUERYIVPROC)get_proc("glGetQueryiv");
	if (get)
		get(GL_TIMESTAMP, GL_QUERY_COUNTER_BITS, &bits);
	if (count != RING * QUERIES || !result || bits <= 0 || bits > 64) {
		fprintf(stderr, "gpu-time: GL timestamps unavailable or unexpected RPROF layout\n");
		return;
	}
	fflush(stdout);
	fprintf(stderr, "gpu-time: GL timestamp bits=%d\n", bits);
	mask = UINT64_MAX >> (64 - bits);
	for (int i = 0; i < RING; i++) {
		memcpy(views[i].ids, ids + i * QUERIES, sizeof(views[i].ids));
		generate(2 * DISPATCHES, views[i].compute_ids);
	}
}

static void read_dispatches(const struct view *v, unsigned first, unsigned limit, const char *name)
{
	for (unsigned i = first; i < limit; i++) {
		GLuint64 a, b;
		result(v->compute_ids[2*i], GL_QUERY_RESULT, &a);
		result(v->compute_ids[2*i + 1], GL_QUERY_RESULT, &b);
		const struct dispatch_sample *s = v->samples + i;
		interval(v->frame, v->batch, END + 1 + i, name, s->cpu,
		         (b - a) & mask, s->x, s->y, s->z);
	}
}

/* The view can retire while post-view compute is still running. Hold
 * those pairs until the ring comes back to this slot, then read or skip. */
static void retire_post(const struct view *v)
{
	if (v->count <= v->nested)
		return;
	GLint landed = 0;
	available(v->compute_ids[2*v->count - 1], GL_QUERY_RESULT_AVAILABLE, &landed);
	if (landed)
		read_dispatches(v, v->nested, v->count, "post_dispatch");
	else
		dropped += v->count - v->nested;
	pending -= v->count - v->nested;
}

static void timestamp(GLuint id, GLenum target)
{
	if (!mask || target != GL_TIMESTAMP)
		goto issue;
	for (struct view *v = views; v < views + RING; v++) {
		for (int i = 0; i < QUERIES; i++) {
			if (v->ids[i] != id)
				continue;
			if (i == 0) {
				retire_post(v);
				v->frame = *host;
				v->batch = ++batches;
				v->written = 0;
				v->count = 0;
				active = v;
			} else if (i == END) {
				pending += END + 1 + v->count;
				v->nested = v->count;
			}
			v->times[i] = now();
			v->written |= 1u << i;
			goto issue;
		}
	}
issue:
	counter(id, target);
}

static void poll(GLuint id, GLenum pname, GLint *ready)
{
	static const char *labels[] = {"world", "part", "water", "trans", "vm", "mirror", "shadow"};
	available(id, pname, ready);
	if (!mask || pname != GL_QUERY_RESULT_AVAILABLE || !*ready)
		return;
	for (struct view *v = views; v < views + RING; v++) {
		if (v->ids[END] != id)
			continue;
		if (active == v)
			active = NULL;
		pending -= END + 1 + v->nested;
		if (v->written != (1u << QUERIES) - 1) {
			dropped += END + 1 + v->nested;
			return;
		}
		GLuint64 t[QUERIES];
		for (int i = 0; i < QUERIES; i++)
			result(v->ids[i], GL_QUERY_RESULT, &t[i]);
		for (int i = 0; i <= END; i++) {
			int j = i == END ? END + 1 : i;
			stamp d = elapsed(v->times[j], v->times[j + 1]);
			uint64_t gpu = (t[j + 1] - t[j]) & mask;
			if (i == 0) {
				stamp shadow = elapsed(v->times[END + 1], v->times[END + 2]);
				d.wall -= shadow.wall;
				d.cpu -= shadow.cpu;
				gpu -= (t[END + 2] - t[END + 1]) & mask;
			}
			interval(v->frame, v->batch, i, labels[i], d, gpu, 0, 0, 0);
		}
		read_dispatches(v, 0, v->nested, "dispatch");
		v->written = 0;
		return;
	}
}

static GLenum wait_sync(GLsync sync, GLbitfield flags, GLuint64 timeout)
{
	stamp t = now();
	GLenum status = client_wait(sync, flags, timeout);
	api(timeout ? "wait" : "poll", "glClientWaitSync", t);
	return status;
}

static void finish_gl(void)
{
	stamp t = now();
	finish();
	api("wait", "glFinish", t);
}

static void draw(GLenum mode, GLenum type, const void *indirect, GLsizei count, GLsizei stride)
{
	stamp t = now();
	multidraw(mode, type, indirect, count, stride);
	api("driver", "glMultiDrawElementsIndirect", t);
}

static void compute(GLuint x, GLuint y, GLuint z)
{
	if (!active || active->count == DISPATCHES) {
		if (active)
			dropped++;
		dispatch(x, y, z);
		return;
	}
	unsigned i = active->count++;
	if (active->written & (1u << END))
		pending++;
	counter(active->compute_ids[2*i], GL_TIMESTAMP);
	stamp t = now();
	dispatch(x, y, z);
	active->samples[i] = (struct dispatch_sample){x, y, z, elapsed(t, now())};
	counter(active->compute_ids[2*i + 1], GL_TIMESTAMP);
}

bool SDL_GL_SwapWindow(void *window)
{
	active = NULL;
	if (!swap)
		swap = dlsym(RTLD_NEXT, "SDL_GL_SwapWindow");
	if (!out)
		return swap(window);
	stamp t = now();
	bool ok = swap(window);
	api("driver", "SDL_GL_SwapWindow", t);
	return ok;
}

proc SDL_GL_GetProcAddress(const char *name)
{
	if (!get_proc) {
		get_proc = dlsym(RTLD_NEXT, "SDL_GL_GetProcAddress");
		start_trace();
	}
	proc p = get_proc(name);
#define HOOK(symbol, original, wrapper) if (!strcmp(name, #symbol)) { \
	original = (__typeof__(original))p; return p ? (proc)wrapper : NULL; }
	HOOK(glGenQueries, generate, gen_queries)
	HOOK(glQueryCounter, counter, timestamp)
	HOOK(glGetQueryObjectiv, available, poll)
	HOOK(glClientWaitSync, client_wait, wait_sync)
	HOOK(glFinish, finish, finish_gl)
	HOOK(glMultiDrawElementsIndirect, multidraw, draw)
	HOOK(glDispatchCompute, dispatch, compute)
	if (!strcmp(name, "glGetQueryObjectui64v"))
		result = (PFNGLGETQUERYOBJECTUI64VPROC)p;
	return p;
}
