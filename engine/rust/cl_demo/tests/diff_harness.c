/* SPDX-License-Identifier: GPL-2.0-or-later
 * Compare the original and shipped demo paths in one process. Use real
 * quakefs FILE/pack and inflated handles, message primitives and path helpers.
 * Only engine callbacks and the searchpath/network inputs are scripted. */
#include "quakedef.h"
#include "cl_muzzle.h"
#include <assert.h>
#include <setjmp.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define intro_playing ref_intro_playing
#define DemoState_Put ref_DemoState_Put
#define DemoState_Get ref_DemoState_Get
#define CL_DemoKeys_Clear ref_CL_DemoKeys_Clear
#define CL_DemoKeyframe ref_CL_DemoKeyframe
#define CL_InitDemo ref_CL_InitDemo
#define CL_StopPlayback ref_CL_StopPlayback
#define CL_AdvanceTime ref_CL_AdvanceTime
#define CL_GetMessage ref_CL_GetMessage
#define CL_Stop_f ref_CL_Stop_f
#define CL_Record_f ref_CL_Record_f
#define CL_PlayDemo_f ref_CL_PlayDemo_f
#define CL_TimeDemo_f ref_CL_TimeDemo_f
#include "cl_demo.c"
#undef intro_playing
#undef DemoState_Put
#undef DemoState_Get
#undef CL_DemoKeys_Clear
#undef CL_DemoKeyframe
#undef CL_InitDemo
#undef CL_StopPlayback
#undef CL_AdvanceTime
#undef CL_GetMessage
#undef CL_Stop_f
#undef CL_Record_f
#undef CL_PlayDemo_f
#undef CL_TimeDemo_f

typedef struct {
	void (*init)(void), (*play)(void), (*timed)(void), (*stop)(void), (*record)(void), (*finish)(void);
	void (*advance)(void), (*capture)(void), (*clear)(void);
	int (*get)(void);
	void (*put)(demostate_t *, const void *, size_t);
	void (*take)(const byte **, void *, size_t);
	qboolean *intro;
} api_t;
#define API(p) { p##CL_InitDemo, p##CL_PlayDemo_f, p##CL_TimeDemo_f, p##CL_StopPlayback, \
	p##CL_Record_f, p##CL_Stop_f, p##CL_AdvanceTime, p##CL_DemoKeyframe, p##CL_DemoKeys_Clear, \
	p##CL_GetMessage, p##DemoState_Put, p##DemoState_Get, &p##intro_playing }
static const api_t original = API(ref_), port = API();
static const api_t *api;

client_static_t cls;
client_state_t cl;
entity_t cl_entities[MAX_EDICTS];
lightstyle_t cl_lightstyle[MAX_LIGHTSTYLES];
dlight_t cl_dlights[MAX_DLIGHTS];
sizebuf_t net_message;
int snd_mute_starts, host_framecount;
double host_frametime, realtime;
cmd_source_t cmd_source;

static scoreboard_t scores[2];
static byte bytes[MAX_MSGLEN];
static FILE *trace;
static xcommand_t seek;
static int nargs, missing, file_backed, create_failed, map_failed;
static const char *args[4];
static const byte *movie;
static size_t length;
static char *output;
static size_t output_size;
static keydest_t dest;
static int keys, received, result, parses, clears, saves, restores, expected_error;
static int extra[4];
static jmp_buf escape;
static int escape_parse;

void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	if (expected_error == 1 && !strcmp(fmt, "Demo message > MAX_MSGLEN"))
		_Exit(73);
	if (expected_error == 2 && strstr(fmt, "keyframe read"))
		_Exit(73);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	abort();
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	fprintf(trace, "print %u ", flags);
	va_start(ap, fmt);
	vfprintf(trace, fmt, ap);
	va_end(ap);
}

void Cmd_AddCommand(const char *name, xcommand_t fn)
{
	assert(!strcmp(name, "demoseek"));
	seek = fn;
}
int Cmd_Argc(void) { return nargs; }
const char *Cmd_Argv(int n) { return n < nargs ? args[n] : ""; }
void Cbuf_InsertText(const char *s) { fprintf(trace, "hook %d %s", cls.demoplayback, s); }
void Cmd_ExecuteString(const char *s, cmd_source_t source)
{
	assert(source == src_command);
	fprintf(trace, "cmd %s\n", s);
	cls.state = map_failed ? ca_disconnected : ca_connected;
	nargs = 0; /* map replaces the caller's command tokens */
}
void CL_Disconnect(void)
{
	fprintf(trace, "disconnect %d\n", cls.demoplayback);
	if (cls.demoplayback) api->stop();
	cls.state = ca_disconnected;
	cls.timedemo = false;
	cls.signon = 0;
}
void M_ToggleMenu_f(void) { fputs("menu\n", trace); dest = key_menu; }
keydest_t Key_GetDest(void) { return dest; }
void Key_SetDest(keydest_t d) { fprintf(trace, "key %d\n", d); dest = d; }
qboolean Key_IsDown(int k)
{
	switch (k) {
	case K_LEFTARROW: return !!(keys & 1);
	case K_RIGHTARROW: return !!(keys & 2);
	case K_SHIFT: return !!(keys & 4);
	case K_CTRL: return !!(keys & 8);
	default: abort();
	}
}
void R_ClearParticles(void) { clears++; fprintf(trace, "particles %a %d\n", cl.time, snd_mute_starts); }

long __wrap_FS_OpenFileHandle(const char *name, fshandle_t *fh, unsigned *id)
{
	assert(!id);
	fprintf(trace, "open %s %zu\n", name, length);
	if (missing) return -1;
	fh->length = length;
	fh->pos = 0;
	fh->pak = true;
	if (file_backed) {
		fh->file = tmpfile();
		assert(fh->file);
		fh->start = 37;
		assert(!fseek(fh->file, fh->start, SEEK_SET));
		assert(fwrite(movie, 1, length, fh->file) == length);
		assert(!fseek(fh->file, fh->start, SEEK_SET));
	} else {
		fh->data = malloc(length + 1);
		memcpy(fh->data, movie, length);
	}
	return length;
}
char *__wrap_FS_MakePath_BUF(int base, int *err, char *out, size_t cap, const char *name)
{
	assert(base == FS_USERDIR && !err);
	snprintf(out, cap, "user/%s", name);
	return out;
}
FILE *Sys_fopen(const char *path, const char *mode)
{
	fprintf(trace, "create %s %s\n", path, mode);
	assert(!strcmp(mode, "wb"));
	if (create_failed) return NULL;
	free(output);
	output = NULL;
	return open_memstream(&output, &output_size);
}
int NET_GetMessage(struct qsocket_s *socket)
{
	assert(socket == cls.netcon);
	received++;
	if (received < 3) {
		bytes[0] = svc_nop;
		net_message.cursize = 1;
		return received;
	}
	net_message.cursize = 3;
	memcpy(bytes, "\1\2\3", 3);
	return result;
}

/* Distinct values and sizes detect omission, reordering and wrong offsets in
 * the target snapshot, including a gap right at the zero-run threshold. */
static void save(demostate_t *s, int i)
{
	byte gap[9] = {0};
	saves += i == 0;
	api->put(s, extra + i, sizeof(int));
	api->put(s, gap, 6 + i);
}
static void restore(const byte **cur, int i)
{
	byte gap[9];
	restores += i == 0;
	if (i == 3 && expected_error == 2)
		return; /* simulate a saver/loader layout mismatch */
	api->take(cur, extra + i, sizeof(int));
	api->take(cur, gap, 6 + i);
	for (int j = 0; j < 6 + i; j++) assert(!gap[j]);
}
#define STATIC_STATE(p, i) \
	void p##_SaveState(demostate_t *s) { save(s, i); } \
	void p##_RestoreState(const byte **cur) { restore(cur, i); }
STATIC_STATE(CL_TEnts, 0)
STATIC_STATE(CL_Effects, 1)
STATIC_STATE(CL_Muzzle, 2)
STATIC_STATE(V, 3)

static void world(int n)
{
	cl.mtime[0] = n;
	cl.scores = scores;
	cl.maxclients = 2;
	scores[1].frags = n * 3;
	cl.num_entities = 2;
	cl_entities[1].origin[0] = n + 0.25f;
	cl_dlights[1].radius = n + 100;
	cl_lightstyle[0].length = n & 31;
	for (int i = 0; i < 3; i++) {
		cl.frames[i].count = i + 1;
		cl.frames[i].states[i].index = n + i;
	}
	for (int i = 0; i < 4; i++) extra[i] = n * 100 + i;
}
static void check_world(int n)
{
	assert(cl.mtime[0] == n && cl.maxclients == 2 && cl.scores == scores && scores[1].frags == 3 * n);
	assert(cl.num_entities == 2 && cl_entities[1].origin[0] == n + 0.25f);
	assert(cl_dlights[1].radius == n + 100 && cl_lightstyle[0].length == (n & 31));
	for (int i = 0; i < 3; i++)
		assert(cl.frames[i].count == i + 1 && cl.frames[i].states[i].index == n + i);
	for (int i = 0; i < 4; i++) assert(extra[i] == n * 100 + i);
}
void CL_ParseServerMessage(void)
{
	assert(cls.demoseeking && snd_mute_starts == 3);
	parses++;
	fprintf(trace, "parse %ld %a %a\n", cls.demofh.pos, cl.time, cl.mtime[0]);
	if (escape_parse) longjmp(escape, 1);
	MSG_BeginReading();
	assert(MSG_ReadByte() == svc_time);
	world((int)MSG_ReadFloat());
	assert(!msg_badread && msg_readcount == net_message.cursize);
}

static void sample(void)
{
	fprintf(trace, "state %d %d %d %d %d %d %d %d %d %d %d %d %d %d %ld %a %a %a %a %a %a %s|%s %d %d %d %d\n",
	        cls.state, cls.signon, cls.demoplayback, cls.demorecording, cls.demoseeking,
	        cls.timedemo, cls.demopaused, cls.td_startframe, cls.td_lastframe, cls.demonum,
	        cls.forcetrack, *api->intro, snd_mute_starts, net_message.cursize, cls.demofh.pos,
	        cl.time, cl.oldtime, cl.mtime[0], cls.demospeed, cls.basedemospeed, cls.td_starttime,
	        cls.demopath, cls.demofilename, parses, saves, restores, clears);
}
static void reset(void)
{
	assert(!cls.demoplayback && !cls.demorecording);
	api->clear();
	memset(&cls, 0, sizeof(cls));
	cls.state = ca_disconnected;
	cls.demonum = 3;
	cls.forcetrack = 17;
	*api->intro = false;
	cl.time = cl.oldtime = cl.mtime[0] = 0;
	memset(cl.mviewangles, 0, sizeof(cl.mviewangles));
	memset(bytes, 0xa5, sizeof(bytes));
	net_message = (sizebuf_t){.data = bytes, .maxsize = sizeof(bytes)};
	cmd_source = src_command;
	gameflags = 0;
	dest = key_console;
	keys = received = missing = create_failed = map_failed = 0;
	parses = saves = restores = clears = 0;
	host_framecount = 42;
	host_frametime = 0.125;
	realtime = 9.0;
	snd_mute_starts = 2;
	nargs = 2;
	args[1] = "reels/my run;02.5";
	args[2] = "demo1";
	args[3] = "-13";
}
static void start(const void *data, size_t size)
{
	movie = data;
	length = size;
	api->play();
	sample();
}

static void commands(void)
{
	static const char *bad[] = {"", "\n", "-\n", "--2\n", "+1\n", "-12", "3\r\n", "1 \n"};
	static const char *names[] = {"a\nb", "\"cfg", "bad\r", "T9", "T9.dem", "t9.DEM", "a.dem", "a.02",
		"dir/this.demo.has.a.very.long.name.for.the.hud"};
	for (size_t i = 0; i < sizeof(bad)/sizeof(*bad); i++) {
		reset();
		start(bad[i], strlen(bad[i]));
		assert(!cls.demoplayback && cls.demonum == -1 && !cls.demofh.data && !cls.demofh.file);
	}
	for (size_t i = 0; i < sizeof(names)/sizeof(*names); i++) {
		reset();
		gameflags = GAME_PORTALS;
		args[1] = names[i];
		start("-12\n", 4);
		assert(cls.demoplayback == (i >= 3) && *api->intro == (i == 3));
		api->stop();
		sample();
	}
	char name[MAX_OSPATH + 1];
	for (int i = 0; i <= 5; i++) {
		reset();
		memset(name, 'd', sizeof(name));
		name[MAX_OSPATH - i] = 0;
		args[1] = name;
		start("-1\n", 3);
		assert(cls.demoplayback == (i == 5));
		api->stop();
	}
	reset();
	missing = 1;
	start("", 0);
	assert(cls.demonum == -1);
	reset();
	cmd_source = src_client;
	api->play(); api->timed(); api->record(); api->finish(); sample();
	cmd_source = src_command;
	nargs = 1;
	api->play(); api->timed(); api->record(); api->finish(); seek(); sample();
	reset();
	start("123\n", 4);
	cls.basedemospeed = 4;
	cls.demopaused = true;
	start("-1\n", 3);
	assert(!cls.demopaused && cls.basedemospeed == 4 && cls.demospeed == 1);
	api->stop();
}

static void recording(void)
{
	reset();
	args[1] = "../bad"; api->record();
	args[1] = "dir/..bad"; api->record();
	args[1] = "myrun";
	cls.state = ca_connected; api->record();
	create_failed = 1;
	cls.state = ca_disconnected; api->record();
	create_failed = 0;
	nargs = 3; map_failed = 1; api->record();
	assert(!cls.demorecording);
	nargs = 4; map_failed = 0; api->record(); sample();
	assert(cls.demorecording && cls.forcetrack == -13);
	const unsigned words[3] = {0x80000000, 0x7fcabcde, 0xff800000};
	memcpy(cl.viewangles, words, sizeof(words));
	for (result = -1; result <= 2; result++) {
		received = 0;
		assert(api->get() == result && received == 3);
	}
	api->finish(); sample();
	assert(!cls.demorecording && !cls.demofile && output_size == 4 + 19 + 19 + 17);
	assert(!memcmp(output, "-13\n\3\0\0\0", 8));
	assert(!memcmp(output + 8, words, 12) && output[output_size - 1] == svc_disconnect);
	fwrite(output, 1, output_size, trace);
	reset();
	start(output, output_size);
	assert(api->get() == 1 && net_message.cursize == 3 && !memcmp(bytes, "\1\2\3", 3));
	assert(!memcmp(cl.mviewangles[0], words, 12));
	assert(api->get() == 1 && !memcmp(cl.mviewangles[1], words, 12));
	assert(api->get() == 1 && net_message.cursize == 1 && bytes[0] == svc_disconnect);
	assert(api->get() == 0 && !cls.demoplayback);
	reset();
	api->record();
	assert(cls.forcetrack == -1);
	nargs = 1;
	api->record(); /* even a rejected request finishes the previous recording */
	assert(!cls.demorecording);
}

static void framing(const char *path)
{
	byte data[1024];
	FILE *f = fopen(path, "rb");
	assert(f);
	size_t n = fread(data, 1, sizeof(data), f);
	assert(n > 3 && feof(f));
	fclose(f);
	for (size_t cut = 0; cut <= n; cut++) {
		reset();
		start(data, cut);
		int packets = 0;
		while (cls.demoplayback) {
			long before = cls.demofh.pos;
			int r = api->get();
			sample();
			/* The original's first float is indeterminate if its read
			 * failed. Compare only defined angles on these prefixes. */
			if ((long)cut - before >= 8)
				fwrite(cl.mviewangles, 1, sizeof(cl.mviewangles), trace);
			if (!r) break;
			assert(r == 1 && ++packets <= 3);
			fwrite(bytes, 1, net_message.cursize, trace);
		}
		assert(!cls.demoplayback && cls.state == ca_disconnected && !cls.signon);
		if (cut == n) assert(packets == 3);
	}
}

static void frame_limits(void)
{
	byte data[3 + 16 + MAX_MSGLEN] = "-1\n";
	int size = MAX_MSGLEN;
	reset(); start(data, 3 + 16);
	assert(!api->get() && !cls.demoplayback);
	memcpy(data + 3, &size, 4);
	data[sizeof(data) - 1] = 0x7b;
	reset(); start(data, sizeof(data));
	assert(api->get() == 1 && net_message.cursize == MAX_MSGLEN && bytes[MAX_MSGLEN - 1] == 0x7b);
	assert(!api->get() && !cls.demoplayback);
	sample();
}

static void clocks(void)
{
	/* Low byte 0x20 must NOT be consumed as trailing header whitespace. */
	byte data[3 + 3 * 48] = "-1\n";
	for (int i = 0; i < 3; i++) data[3 + i * 48] = 32;
	reset();
	api->advance(); sample();
	start(data, sizeof(data));
	cls.demospeed = 0;
	assert(api->get() == 1 && net_message.cursize == 32);
	cls.signon = SIGNONS;
	assert(!api->get());
	cls.demospeed = 1;
	cl.time = cl.mtime[0]; assert(!api->get());
	cl.time += 1; assert(api->get() == 1);
	for (int i = 0; i < 128; i++) {
		keys = i & 15;
		dest = i & 16 ? key_menu : key_game;
		cls.demopaused = !!(i & 32);
		cls.basedemospeed = i & 64 ? 2.5f : 0;
		api->advance(); sample();
	}
	api->stop(); sample();
	for (int i = 0; i < 2; i++) {
		reset();
		movie = data; length = sizeof(data);
		api->timed(); sample();
		cls.signon = SIGNONS;
		assert(api->get() == 1 && !api->get());
		host_framecount++;
		realtime = 44.333333333;
		assert(api->get() == 1 && !api->get()); sample();
		assert(cls.td_starttime == (float)realtime);
		host_framecount++;
		assert(api->get() == 1);
		host_framecount++;
		realtime = cls.td_starttime + (i ? 0.375 : 0.0);
		assert(!api->get() && !cls.timedemo && !cls.signon); sample();
	}
}

static void seeking(void)
{
	byte data[3 + 8 * 21] = "-1\n";
	for (int i = 0; i < 8; i++) {
		byte *p = data + 3 + i * 21;
		float t = i + 2;
		p[0] = 5; p[16] = svc_time; memcpy(p + 17, &t, 4);
	}
	reset(); start(data, sizeof(data));
	cls.signon = SIGNONS;
	world(1); cl.time = 1;
	cls.demopaused = true; cls.demospeed = 0;
	api->capture(); assert(!saves);
	nargs = 1; seek(); nargs = 2;
	args[1] = "0"; seek(); assert(cl.time == 1 && !restores);
	cls.demospeed = 1; api->capture();
	cls.demospeed = 0;
	args[1] = "6.5"; seek(); sample();
	assert(parses == 6 && saves == 7 && clears == 1 && cl.time == 6.5 && cl.oldtime == 6.5);
	assert(snd_mute_starts == 2 && !cls.demoseeking && cls.demopaused);
	world(90);
	args[1] = "4"; seek(); sample(); check_world(4);
	assert(cls.demofh.pos == 3 + 3 * 21 && parses == 6);
	args[1] = "3.5"; seek(); sample(); check_world(4);
	assert(parses == 7 && saves == 7);
	keys = 1; cls.basedemospeed = 2;
	api->advance(); sample();
	assert(cl.time == 2.25 && cl.oldtime == 2.25); check_world(3);
	args[1] = "-50"; seek(); sample(); check_world(1);
	assert(cl.time == 1 && cls.demofh.pos == 3);
	args[1] = "999"; seek(); sample();
	assert(!cls.demoplayback && !cls.signon && !cls.demoseeking && snd_mute_starts == 2);
	start(data, sizeof(data));
	cls.signon = SIGNONS; cl.time = 300;
	args[1] = "0"; seek(); assert(cl.time == 300); /* stop dropped the old index */
	saves = 0;
	for (int n = 1; n <= 258; n++) { world(n); api->capture(); }
	assert(saves == 257); /* 257 thins the store and doubles its interval */
	args[1] = "257"; seek(); check_world(257);
	args[1] = "-1"; seek(); check_world(1);
	api->clear(); cl.time = 5; seek(); assert(cl.time == 5);
	world(3); api->capture(); world(4); api->capture();
	assert(saves == 259);
	api->stop(); sample();
	reset(); start(data, sizeof(data));
	cls.signon = SIGNONS;
	escape_parse = 1;
	if (!setjmp(escape)) {
		args[1] = "2"; seek(); abort();
	}
	escape_parse = 0;
	api->stop(); sample();
}

enum failure { OVERSIZE, NEGATIVE, BAD_LAYOUT };
static void fatal(enum failure failure)
{
	pid_t pid = fork();
	assert(pid >= 0);
	if (!pid) {
		byte data[20] = "-1\n";
		int size = failure == NEGATIVE ? -1 : MAX_MSGLEN + 1;
		memcpy(data + 3, &size, sizeof(size));
		reset(); start(data, sizeof(data));
		if (failure == BAD_LAYOUT) {
			cls.signon = SIGNONS;
			world(1); cl.time = 2;
			api->capture();
			expected_error = 2;
			args[1] = "1";
			seek();
		} else {
			expected_error = 1;
			api->get();
		}
		_Exit(1);
	}
	int status;
	assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 73);
}

static char *run(const api_t *impl, int argc, char **argv, size_t *size)
{
	char *log;
	trace = open_memstream(&log, size);
	assert(trace);
	api = impl;
	api->init();
	for (file_backed = 0; file_backed < 2; file_backed++) {
		commands();
		recording();
		for (int i = 1; i < argc; i++) framing(argv[i]);
		frame_limits();
		clocks();
		seeking();
		fatal(OVERSIZE);
		fatal(BAD_LAYOUT);
		/* Negative lengths cause the C oracle to pass SIZE_MAX to fread;
		 * there is no defined state to compare. Reject before the I/O. */
		if (api == &port) fatal(NEGATIVE);
	}
	fclose(trace);
	return log;
}

static double bench(const api_t *impl)
{
	api = impl;
	reset();
	cls.demoplayback = true;
	cls.signon = SIGNONS;
	cls.basedemospeed = 1;
	dest = key_game;
	cl.mtime[0] = 1e9;
	clock_t start = clock();
	for (int i = 0; i < 200000; i++) {
		keys = (i & 1) ? 2 : 4;
		api->advance();
		assert(!api->get());
	}
	cls.demoplayback = false;
	return (double)(clock() - start) / CLOCKS_PER_SEC;
}

int main(int argc, char **argv)
{
	assert(argc >= 7);
	size_t n, m;
	char *a = run(&original, argc, argv, &n);
	char *b = run(&port, argc, argv, &m);
	if (n != m || memcmp(a, b, n)) {
		size_t i = 0;
		while (i < n && i < m && a[i] == b[i]) i++;
		fprintf(stderr, "demo divergence at %zu (%zu/%zu) C: %.200s\nRust: %.200s\n", i, n, m, a+i, b+i);
		return 1;
	}
	free(a); free(b); free(output);
	double c = bench(&original), rs = bench(&port);
	printf("H2 demo: %zu trace bytes identical; 200k clock + poll CPU: C %.3f ms, Rust %.3f ms\n",
	       n, c * 1000, rs * 1000);
	return 0;
}
