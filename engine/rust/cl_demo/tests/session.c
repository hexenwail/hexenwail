/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * In-process engine surface for the two target layouts. The generator links
 * cl_demo.c; Cargo links the production Rust modules and host boundary.
 * The same callbacks exercise real FILE/pack and inflated quakefs handles. */
#include "quakedef.h"
#include "cl_muzzle.h"
#ifdef DEMO_ORACLE
#include "oracle.h"
#endif
#include <assert.h>
#include <float.h>
#include <math.h>
#include <setjmp.h>
#include <stdint.h>
#include <time.h>
#ifdef CARGO_REPLAY
#include "cl_demo_boundary.inc"
#include <stddef.h>
typedef struct { int *count; entity_state2_t *states; } demo_frame_t;
#define DEMO_FRAME(i) { &cl.frames[i].count, cl.frames[i].states }
#define DEMO_TAIL (offsetof(client_state_t, frames) + sizeof(cl.frames))
const struct {
	double *time, *oldtime;
	const double *mtime;
	const vec3_t *angles;
	vec3_t (*views)[2];
	demo_region_t prefix, tail, styles, lights;
	demo_frame_t frames[3];
	size_t state_size;
	scoreboard_t **scores;
	int *maxclients;
	size_t score_size;
	entity_t *entities;
	int *num_entities;
	size_t entity_size;
	float *last_received;
} Demo_Fields = {
	&cl.time, &cl.oldtime, cl.mtime, &cl.viewangles, &cl.mviewangles,
	{ &cl, offsetof(client_state_t, frames) }, { (byte *)&cl + DEMO_TAIL, sizeof(cl) - DEMO_TAIL },
	{ cl_lightstyle, sizeof(cl_lightstyle) }, { cl_dlights, sizeof(cl_dlights) },
	{ DEMO_FRAME(0), DEMO_FRAME(1), DEMO_FRAME(2) }, sizeof(entity_state2_t),
	&cl.scores, &cl.maxclients, sizeof(scoreboard_t), cl_entities, &cl.num_entities, sizeof(entity_t),
	&cl.last_received_message
};
#undef DEMO_FRAME
#undef DEMO_TAIL
extern demo_outcome_t replay_advance(void);
static void CL_AdvanceTime(void) { Demo_Finish(replay_advance()); }
#else
void CL_AdvanceTime(void);
void CL_InitDemo(void);
client_static_t cls;
#endif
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
static jmp_buf escape, fatal_escape;
static int escape_parse;

#ifdef CARGO_REPLAY
/* Catch parser exits below Rust, then resume the outer C escape only once
 * the checked operation returns. Nested disconnects restore the enclosing guard. */
static jmp_buf *callback;
int Cmd_TryInvoke(xcommand_t fn)
{
	jmp_buf env, *parent = callback;
	callback = &env;
	if (setjmp(env)) {
		callback = parent;
		return 1;
	}
	fn();
	callback = parent;
	return 0;
}
void Host_Propagate(int failed)
{
	assert(failed && escape_parse);
	longjmp(callback ? *callback : escape, 1);
}
#endif

void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	char message[1024];
	va_start(ap, fmt);
	vsnprintf(message, sizeof(message), fmt, ap);
	va_end(ap);
	if ((expected_error == 1 && !strcmp(message, "Demo message > MAX_MSGLEN")) ||
	    (expected_error == 2 && strstr(message, "keyframe read")))
		longjmp(fatal_escape, 1);
	fputs(message, stderr);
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
	if (cls.demoplayback) CL_StopPlayback();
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
#ifdef DEMO_ORACLE
static void save(demostate_t *s, int i)
{
	byte gap[9] = {0};
	saves += i == 0;
	DemoState_Put(s, extra + i, sizeof(int));
	DemoState_Put(s, gap, 6 + i);
}
static void restore(const byte **cur, int i)
{
	byte gap[9];
	restores += i == 0;
	if (i == 3 && expected_error == 2)
		return; /* simulate a saver/loader layout mismatch */
	DemoState_Get(cur, extra + i, sizeof(int));
	DemoState_Get(cur, gap, 6 + i);
	for (int j = 0; j < 6 + i; j++) assert(!gap[j]);
}
#define STATIC_STATE(p, i) \
	void p##_SaveState(demostate_t *s) { save(s, i); } \
	void p##_RestoreState(const byte **cur) { restore(cur, i); }
STATIC_STATE(CL_TEnts, 0)
STATIC_STATE(CL_Effects, 1)
STATIC_STATE(CL_Muzzle, 2)
STATIC_STATE(V, 3)
#else
static byte gap[4][9];
#define GAP(i, off, len) { &gap[i][off], len }
const demo_region_t CL_TEnts_Regions[] = { DEMO_REGION(extra[0]), GAP(0,0,3), GAP(0,3,3) };
const demo_region_t CL_Effects_Regions[] = { DEMO_REGION(extra[1]), GAP(1,0,2), GAP(1,2,5) };
const demo_region_t CL_Muzzle_Regions[] = { DEMO_REGION(extra[2]), GAP(2,0,8) };
const demo_region_t V_Regions[] = { DEMO_REGION(extra[3]), GAP(3,0,2), GAP(3,2,2), GAP(3,4,2), GAP(3,6,3) };
void CL_Muzzle_AfterRestore(void)
{
	restores++;
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 6 + i; j++) assert(!gap[i][j]);
}
void captured(void) { saves++; }
extern void extend_keyframe(void);
#endif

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
	if (escape_parse) {
#ifdef CARGO_REPLAY
		assert(callback);
		longjmp(*callback, 1);
#else
		longjmp(escape, 1);
#endif
	}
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
	        cls.forcetrack, intro_playing, snd_mute_starts, net_message.cursize, cls.demofh.pos,
	        cl.time, cl.oldtime, cl.mtime[0], cls.demospeed, cls.basedemospeed, cls.td_starttime,
	        cls.demopath, cls.demofilename, parses, saves, restores, clears);
}
static void reset(void)
{
	assert(!cls.demoplayback && !cls.demorecording);
	CL_DemoKeys_Clear();
	memset(&cls, 0, sizeof(cls));
	cls.state = ca_disconnected;
	cls.demonum = 3;
	cls.forcetrack = 17;
	intro_playing = false;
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
	CL_PlayDemo_f();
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
		assert(cls.demoplayback == (i >= 3) && intro_playing == (i == 3));
		CL_StopPlayback();
		sample();
	}
	char name[MAX_OSPATH + 1];
	/* Compare both hook commands at the last usable stem and the first
	 * rejected length. Short-path platforms reject these before playback. */
	for (size_t n = sizeof(cls.demopath) - 1; n <= sizeof(cls.demopath) && n + 5 <= sizeof(name); n++) {
		reset();
		memset(name, 'd', n);
		name[0] = '\200';
		name[n] = 0;
		args[1] = name;
		start("-1\n", 3);
		assert(cls.demoplayback && strlen(cls.demopath) == (n < sizeof(cls.demopath) ? n : 0));
		CL_StopPlayback();
	}
	for (int i = 0; i <= 5; i++) {
		reset();
		memset(name, 'd', sizeof(name));
		name[MAX_OSPATH - i] = 0;
		args[1] = name;
		start("-1\n", 3);
		assert(cls.demoplayback == (i == 5));
		CL_StopPlayback();
	}
	reset();
	missing = 1;
	start("", 0);
	assert(cls.demonum == -1);
	reset();
	cmd_source = src_client;
	CL_PlayDemo_f(); CL_TimeDemo_f(); CL_Record_f(); CL_Stop_f(); sample();
	cmd_source = src_command;
	nargs = 1;
	CL_PlayDemo_f(); CL_TimeDemo_f(); CL_Record_f(); CL_Stop_f(); seek(); sample();
	reset();
	start("123\n", 4);
	cls.basedemospeed = 4;
	cls.demopaused = true;
	start("-1\n", 3);
	assert(!cls.demopaused && cls.basedemospeed == 4 && cls.demospeed == 1);
	CL_StopPlayback();
}

static void recording(void)
{
	reset();
	args[1] = "../bad"; CL_Record_f();
	args[1] = "dir/..bad"; CL_Record_f();
	args[1] = "myrun";
	cls.state = ca_connected; CL_Record_f();
	create_failed = 1;
	cls.state = ca_disconnected; CL_Record_f();
	create_failed = 0;
	nargs = 3; map_failed = 1; CL_Record_f();
	assert(!cls.demorecording);
	/* Last map fitting va("map %s") and first clipped map. The replay
	 * compares both the developer warning and the raw command bytes. */
	char map[(MAX_OSPATH > 1024 ? MAX_OSPATH : 1024)];
	memset(map, 'm', sizeof(map));
	map[0] = '\200';
	for (size_t n = sizeof(map) - 5; n <= sizeof(map) - 4; n++) {
		map[n - 1] = 'x';
		map[n] = 0;
		args[2] = map;
		nargs = 3;
		CL_Record_f();
		assert(!cls.demorecording && !nargs);
	}
	args[2] = "demo1";
	nargs = 4; map_failed = 0; CL_Record_f(); sample();
	assert(cls.demorecording && cls.forcetrack == -13);
	const unsigned words[3] = {0x80000000, 0x7fcabcde, 0xff800000};
	memcpy(cl.viewangles, words, sizeof(words));
	for (result = -1; result <= 2; result++) {
		received = 0;
		assert(CL_GetMessage() == result && received == 3);
	}
	CL_Stop_f(); sample();
	assert(!cls.demorecording && !cls.demofile && output_size == 4 + 19 + 19 + 17);
	assert(!memcmp(output, "-13\n\3\0\0\0", 8));
	assert(!memcmp(output + 8, words, 12) && output[output_size - 1] == svc_disconnect);
	fwrite(output, 1, output_size, trace);
	reset();
	start(output, output_size);
	assert(CL_GetMessage() == 1 && net_message.cursize == 3 && !memcmp(bytes, "\1\2\3", 3));
	assert(!memcmp(cl.mviewangles[0], words, 12));
	assert(CL_GetMessage() == 1 && !memcmp(cl.mviewangles[1], words, 12));
	assert(CL_GetMessage() == 1 && net_message.cursize == 1 && bytes[0] == svc_disconnect);
	assert(CL_GetMessage() == 0 && !cls.demoplayback);
	reset();
	CL_Record_f();
	assert(cls.forcetrack == -1);
	nargs = 1;
	CL_Record_f(); /* even a rejected request finishes the previous recording */
	assert(!cls.demorecording);
	static const char *tracks[] = {"-2147483648", "0", "2147483647"};
	for (size_t i = 0; i < sizeof(tracks)/sizeof(*tracks); i++) {
		reset();
		nargs = 4;
		args[3] = tracks[i];
		CL_Record_f();
		assert(cls.demorecording);
		CL_Stop_f();
		size_t n = strlen(tracks[i]);
		assert(output_size == n + 1 + 17 && !memcmp(output, tracks[i], n) && output[n] == '\n');
	}
}

static void framing(const byte *data, size_t cut)
{
	reset();
	start(data, cut);
	int packets = 0;
	while (cls.demoplayback) {
		long before = cls.demofh.pos;
		int r = CL_GetMessage();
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
	fprintf(trace, "packets %d\n", packets);
}

static void frame_limits(void)
{
	byte data[3 + 16 + MAX_MSGLEN] = "-1\n";
	int size = MAX_MSGLEN;
	reset(); start(data, 3 + 16);
	assert(!CL_GetMessage() && !cls.demoplayback);
	memcpy(data + 3, &size, 4);
	data[sizeof(data) - 1] = 0x7b;
	reset(); start(data, sizeof(data));
	assert(CL_GetMessage() == 1 && net_message.cursize == MAX_MSGLEN && bytes[MAX_MSGLEN - 1] == 0x7b);
	assert(!CL_GetMessage() && !cls.demoplayback);
	sample();
}

static void clocks(void)
{
	/* Low byte 0x20 must NOT be consumed as trailing header whitespace. */
	byte data[3 + 3 * 48] = "-1\n";
	for (int i = 0; i < 3; i++) data[3 + i * 48] = 32;
	reset();
	CL_AdvanceTime(); sample();
	start(data, sizeof(data));
	cls.demospeed = 0;
	assert(CL_GetMessage() == 1 && net_message.cursize == 32);
	cls.signon = SIGNONS;
	assert(!CL_GetMessage());
	cls.demospeed = 1;
	cl.time = cl.mtime[0]; assert(!CL_GetMessage());
	cl.time += 1; assert(CL_GetMessage() == 1);
	for (int i = 0; i < 128; i++) {
		keys = i & 15;
		dest = i & 16 ? key_menu : key_game;
		cls.demopaused = !!(i & 32);
		cls.basedemospeed = i & 64 ? 2.5f : 0;
		CL_AdvanceTime(); sample();
	}
	CL_StopPlayback(); sample();
	static const double durations[] = {0, 0.375, 1.25, -0.25, FLT_MAX, NAN, -NAN};
	for (size_t i = 0; i < sizeof(durations)/sizeof(*durations); i++) {
		reset();
		movie = data; length = sizeof(data);
		CL_TimeDemo_f(); sample();
		cls.signon = SIGNONS;
		assert(CL_GetMessage() == 1 && !CL_GetMessage());
		host_framecount++;
		realtime = 44.333333333;
		assert(CL_GetMessage() == 1 && !CL_GetMessage()); sample();
		assert(cls.td_starttime == (float)realtime);
		host_framecount++;
		assert(CL_GetMessage() == 1);
		host_framecount++;
		realtime = cls.td_starttime + durations[i];
		assert(!CL_GetMessage() && !cls.timedemo && !cls.signon); sample();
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
	CL_DemoKeyframe(); assert(!saves);
	nargs = 1;
	cl.time = -0.0; seek();
	cl.time = 1.0625; seek();
	cl.time = -DBL_MAX; seek();
	cl.time = 1; seek();
	nargs = 2;
	args[1] = "0"; seek(); assert(cl.time == 1 && !restores);
	cls.demospeed = 1; CL_DemoKeyframe();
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
	CL_AdvanceTime(); sample();
	assert(cl.time == 2.25 && cl.oldtime == 2.25); check_world(3);
	args[1] = "-50"; seek(); sample(); check_world(1);
	assert(cl.time == 1 && cls.demofh.pos == 3);
	args[1] = "999"; seek(); sample();
	assert(!cls.demoplayback && !cls.signon && !cls.demoseeking && snd_mute_starts == 2);
	start(data, sizeof(data));
	cls.signon = SIGNONS; cl.time = 300;
	args[1] = "0"; seek(); assert(cl.time == 300); /* stop dropped the old index */
	saves = 0;
	for (int n = 1; n <= 258; n++) { world(n); CL_DemoKeyframe(); }
	assert(saves == 257); /* 257 thins the store and doubles its interval */
	args[1] = "257"; seek(); check_world(257);
	args[1] = "-1"; seek(); check_world(1);
	CL_DemoKeys_Clear(); cl.time = 5; seek(); assert(cl.time == 5);
	world(3); CL_DemoKeyframe(); world(4); CL_DemoKeyframe();
	assert(saves == 259);
	CL_StopPlayback(); sample();
	reset(); start(data, sizeof(data));
	cls.signon = SIGNONS;
	escape_parse = 1;
	if (!setjmp(escape)) {
		args[1] = "2"; seek(); abort();
	}
	escape_parse = 0;
	CL_StopPlayback(); sample();
}

/* Catch only the requested Sys_Error. The jump always stays inside C:
 * the target dispatcher raises errors after the Rust continuation returns. */
static void fatal(int negative, int layout)
{
	byte data[20] = "-1\n";
	int size = negative ? -1 : MAX_MSGLEN + 1;
	memcpy(data + 3, &size, sizeof(size));
	reset(); start(data, sizeof(data));
	if (!setjmp(fatal_escape)) {
		if (layout) {
			cls.signon = SIGNONS;
			world(1); cl.time = 2;
			CL_DemoKeyframe();
			expected_error = 2;
#ifdef CARGO_REPLAY
			extend_keyframe();
#endif
			args[1] = "1";
			seek();
		} else {
			expected_error = 1;
			CL_GetMessage();
		}
		abort();
	}
	fprintf(trace, "error %d\n", expected_error);
	expected_error = 0;
	CL_StopPlayback();
}

/* One trace per scenario (one prefix for a movie). Include all callback
 * text, file positions, angles, packets and the complete recorded bytes. */
char *DemoTest_Run(int file, const char *scenario, const byte *data, size_t n, size_t *size)
{
	char *log;
	trace = open_memstream(&log, size);
	assert(trace);
#ifdef CARGO_REPLAY
	seek = CL_DemoSeek_f;
#else
	if (!seek) CL_InitDemo();
#endif
	file_backed = file;
	if (!strcmp(scenario, "commands")) commands();
	else if (!strcmp(scenario, "record")) recording();
	else if (!strcmp(scenario, "prefix")) framing(data, n);
	else if (!strcmp(scenario, "limits")) frame_limits();
	else if (!strcmp(scenario, "clocks")) clocks();
	else if (!strcmp(scenario, "seek")) seeking();
	else if (!strcmp(scenario, "oversize")) fatal(0, 0);
	else if (!strcmp(scenario, "layout")) fatal(0, 1);
	else if (!strcmp(scenario, "negative")) fatal(1, 0);
	else abort();
	assert(!fclose(trace));
	free(output);
	output = NULL;
	return log;
}

double DemoTest_Bench(void)
{
	reset();
	cls.demoplayback = true;
	cls.signon = SIGNONS;
	cls.basedemospeed = 1;
	dest = key_game;
	cl.mtime[0] = 1e9;
	clock_t start = clock();
	for (int i = 0; i < 200000; i++) {
		keys = (i & 1) ? 2 : 4;
		CL_AdvanceTime();
		assert(!CL_GetMessage());
	}
	cls.demoplayback = false;
	return (double)(clock() - start) / CLOCKS_PER_SEC;
}
