/* SPDX-License-Identifier: GPL-2.0-or-later
 * Hexen II demo target layouts, allocation, I/O and callback dispatch.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Private ABI with src/cl_demo.rs. No Rust activation survives a call to
 * another engine subsystem: parsing and commands can abort a host frame.
 */
#include "quakedef.h"
#include "cl_muzzle.h"
#include <stddef.h>

qboolean intro_playing;

_Static_assert(SIGNONS == 4 && ca_connected == 2 && ca_disconnected == 1 && svc_nop == 1,
               "demo state constants");

typedef struct {
	double time, mtime, realtime;
	float speed, start_time;
	int frame, last_frame, start_frame, signon, playback, timedemo;
} demo_clock_t;

static demo_clock_t DemoClock(void)
{
	demo_clock_t c = {
		cl.time, cl.mtime[0], realtime, cls.demospeed, cls.td_starttime,
		host_framecount, cls.td_lastframe, cls.td_startframe,
		cls.signon, cls.demoplayback, cls.timedemo
	};
	return c;
}

typedef struct {
	demo_clock_t clock;
	double oldtime;
	float base;
	int paused, recording, seeking, mute, connection, intro, track, number;
} demo_state_t;

typedef struct {
	int action, result;
	unsigned int word;
	int angle, count;
} demo_message_t;

enum {
	PK_POLL, PK_READ, PK_NET, PK_KEEPALIVE, PK_LENGTH, PK_ANGLE, PK_BODY,
	PK_WRITE, PK_END, PK_EOF, PK_TOO_BIG, PK_DONE
};

typedef struct {
	int action, local, result, argc, track, timed, backward, portals;
	int sign, digits, frames;
	float elapsed, fps;
	double target;
	long offset;
	const byte *raw;
	size_t raw_size, used;
	const char *arg, *text;
	char *name;
	size_t capacity;
	char *label;
	size_t label_size;
	char *stem;
	size_t stem_size;
} demo_command_t;

enum {
	D_STOP, D_RECORD, D_PLAY, D_TIMED, D_STOP_PLAYBACK, D_SEEK, D_REWIND,
	D_STOP_RECORDING, D_DISCONNECT_PACKET, D_CLOSE_RECORDING, D_RECORD_ARGS, D_RECORD_PATH,
	D_MAP, D_CREATE, D_WRITE_TRACK, D_PLAY_ARGS, D_DISCONNECT, D_OPEN, D_READ_TRACK, D_BAD_TRACK,
	D_LABEL, D_LONG_PATH, D_START_HOOK, D_GAME, D_STARTED_TIMED, D_STOPPING, D_MENU, D_LEAVE_GAME,
	D_CLOSE, D_END_HOOK, D_FINISH, D_REPORT, D_SEEK_ARGS, D_SHOW_TIME, D_RESTORE, D_READ, D_PARSE,
	D_CAPTURE, D_PARTICLES, D_PRINT, D_NO_MEMORY, D_CORRUPT, D_SHORT_DECODE, D_DONE
};

extern int Demo_Command(demo_command_t *, demo_state_t *);
extern int Demo_Advance(demo_clock_t *, double, float, int, int, int);
extern int Demo_Message(demo_message_t *, demo_clock_t *, sizebuf_t *, vec3_t *, int, int);
extern void Demo_WriteHeader(byte *, int, const float *);
extern int Demo_Keyframe(const demo_clock_t *, int, const demostate_t *, long);

/* The C heap owns all snapshots. Rust requests room for compressed runs or
 * the reusable decoder scratch and reports OOM through the dispatcher. */
static size_t DemoCapacity(const demostate_t *s, size_t need)
{
	size_t cap = s->cap ? s->cap : 65536;
	while (cap < need)
		cap *= 2;
	return cap;
}

int Demo_Reserve(demostate_t *s, size_t need)
{
	size_t cap = DemoCapacity(s, need);
	byte *p = (byte *)realloc(s->data, cap);
	if (!p)
		return 0;
	s->data = p;
	s->cap = cap;
	return 1;
}

void DemoState_Put(demostate_t *s, const void *p, size_t n)
{
	if (s->size + n > s->cap && !Demo_Reserve(s, s->size + n))
		Sys_Error("%s: out of memory (%lu bytes)", __thisfunc__, (unsigned long)DemoCapacity(s, s->size + n));
	memcpy(s->data + s->size, p, n);
	s->size += n;
}

/* The state image is private to this target and this level, never on disk.
 * A single field list keeps capture and restore in lockstep. Counts precede
 * the live ranges they size, including each of the three delta bases. */
static void DemoSnapshot(demostate_t *save, const byte **cur)
{
	const size_t before = offsetof(client_state_t, frames);
	const size_t after = before + sizeof(cl.frames);
	int i;
#define FIELD(p, n) do { if (save) DemoState_Put(save, p, n); else DemoState_Get(cur, p, n); } while (0)
	FIELD(&cl, before);
	for (i = 0; i < 3; i++) {
		FIELD(&cl.frames[i].count, sizeof(cl.frames[i].count));
		FIELD(cl.frames[i].states, cl.frames[i].count * sizeof(entity_state2_t));
	}
	FIELD((byte *)&cl + after, sizeof(cl) - after);
	if (cl.scores && cl.maxclients > 0)
		FIELD(cl.scores, cl.maxclients * sizeof(scoreboard_t));
	FIELD(cl_entities, cl.num_entities * sizeof(entity_t));
	FIELD(cl_lightstyle, sizeof(cl_lightstyle));
	FIELD(cl_dlights, sizeof(cl_dlights));
#undef FIELD
	if (save) {
		CL_TEnts_SaveState(save);
		CL_Effects_SaveState(save);
		CL_Muzzle_SaveState(save);
		V_SaveState(save);
	} else {
		CL_TEnts_RestoreState(cur);
		CL_Effects_RestoreState(cur);
		CL_Muzzle_RestoreState(cur);
		V_RestoreState(cur);
	}
}

void CL_DemoKeyframe(void)
{
	demo_clock_t clock = DemoClock();
	demostate_t raw = {0};
	int ok;
	if (!Demo_Keyframe(&clock, cls.demoseeking, NULL, 0))
		return;
	DemoSnapshot(&raw, NULL);
	ok = Demo_Keyframe(&clock, cls.demoseeking, &raw, FS_ftell(&cls.demofh));
	free(raw.data);
	if (!ok)
		Sys_Error("DemoKey_Encode: out of memory");
}

static void DemoWrite(void)
{
	byte header[16];
	Demo_WriteHeader(header, net_message.cursize, cl.viewangles);
	fwrite(header, sizeof(header), 1, cls.demofile);
	fwrite(net_message.data, net_message.cursize, 1, cls.demofile);
	fflush(cls.demofile);
}

static int DemoReceive(int action)
{
	demo_message_t m = {0};
	demo_clock_t clock = DemoClock();
	m.action = action;
	for (;;) {
		switch (Demo_Message(&m, &clock, &net_message, cl.mviewangles, cls.demorecording, MAX_MSGLEN)) {
		case PK_NET:
			m.result = NET_GetMessage(cls.netcon);
			break;
		case PK_KEEPALIVE:
			Con_Printf("<-- server to client keepalive\n");
			break;
		case PK_LENGTH:
			cls.td_lastframe = clock.last_frame;
			cls.td_starttime = clock.start_time;
			m.result = FS_fread(&net_message.cursize, 4, 1, &cls.demofh);
			break;
		case PK_ANGLE:
			FS_fread(&m.word, 4, 1, &cls.demofh);
			break;
		case PK_BODY:
			m.result = FS_fread(net_message.data, net_message.cursize, 1, &cls.demofh);
			break;
		case PK_WRITE:
			DemoWrite();
			break;
		case PK_EOF:
			Con_DPrintf("CL_GetDemoMessage: EOF reached after %d messages\n", m.count);
			/* fall through */
		case PK_END:
			CL_StopPlayback();
			return 0;
		case PK_TOO_BIG:
			Sys_Error("Demo message > MAX_MSGLEN");
		case PK_DONE:
			return m.result;
		default:
			Sys_Error("Invalid demo packet action");
		}
	}
}

int CL_GetMessage(void) { return DemoReceive(PK_POLL); }

static int DemoNext(demo_command_t *cmd)
{
	demo_state_t s = {
		DemoClock(), cl.oldtime, cls.basedemospeed, cls.demopaused,
		cls.demorecording, cls.demoseeking, snd_mute_starts, cls.state,
		intro_playing, cls.forcetrack, cls.demonum
	};
	int action;
	cmd->portals = !!(gameflags & GAME_PORTALS);
	action = Demo_Command(cmd, &s);
	cl.time = s.clock.time;
	cl.oldtime = s.oldtime;
	cls.demospeed = s.clock.speed;
	cls.basedemospeed = s.base;
	cls.demopaused = s.paused;
	cls.td_lastframe = s.clock.last_frame;
	cls.td_startframe = s.clock.start_frame;
	cls.signon = s.clock.signon;
	cls.demoplayback = s.clock.playback;
	cls.timedemo = s.clock.timedemo;
	cls.demorecording = s.recording;
	cls.demoseeking = s.seeking;
	snd_mute_starts = s.mute;
	cls.state = s.connection;
	intro_playing = s.intro;
	cls.forcetrack = s.track;
	cls.demonum = s.number;
	return action;
}

static void DemoClose(void)
{
	FS_fclose(&cls.demofh);
	memset(&cls.demofh, 0, sizeof(cls.demofh));
}

static void DemoRun(int action, double target)
{
	char name[MAX_OSPATH], command[CMD_LINE_SIZE + 1];
	demo_command_t cmd = {0};
	cmd.action = action;
	cmd.local = cmd_source == src_command;
	cmd.target = target;
	cmd.name = name;
	cmd.capacity = sizeof(name);
	cmd.label = cls.demofilename;
	cmd.label_size = sizeof(cls.demofilename);
	cmd.stem = cls.demopath;
	cmd.stem_size = sizeof(cls.demopath);
	for (;;) {
		switch (DemoNext(&cmd)) {
		case D_STOP_RECORDING:
			CL_Stop_f();
			break;
		case D_DISCONNECT_PACKET:
			SZ_Clear(&net_message);
			MSG_WriteByte(&net_message, svc_disconnect);
			DemoWrite();
			break;
		case D_CLOSE_RECORDING:
			fclose(cls.demofile);
			cls.demofile = NULL;
			break;
		case D_RECORD_ARGS:
		case D_PLAY_ARGS:
			cmd.argc = Cmd_Argc();
			cmd.arg = Cmd_Argv(1);
			if (cmd.timed && cmd.argc == 2)
				Con_DPrintf("CL_TimeDemo_f: Starting timedemo '%s'\n", cmd.arg);
			break;
		case D_RECORD_PATH:
			if (cmd.argc == 4) {
				cmd.track = atoi(Cmd_Argv(3));
				Con_Printf("Forcing CD track to %i\n", cls.forcetrack);
			}
			FS_MakePath_BUF(FS_USERDIR, NULL, name, sizeof(name), cmd.arg);
			break;
		case D_MAP:
			Cmd_ExecuteString(va("map %s", Cmd_Argv(2)), src_command);
			break;
		case D_CREATE:
			COM_AddExtension(name, ".dem", sizeof(name));
			Con_Printf("recording to %s.\n", name);
			cls.demofile = Sys_fopen(name, "wb");
			cmd.result = cls.demofile != NULL;
			if (!cmd.result)
				Con_Printf("ERROR: couldn't create %s\n", name);
			break;
		case D_WRITE_TRACK:
			fprintf(cls.demofile, "%i\n", cls.forcetrack);
			break;
		case D_DISCONNECT:
			CL_Disconnect();
			break;
		case D_OPEN:
			COM_AddExtension(name, ".dem", sizeof(name));
			Con_DPrintf("CL_PlayDemo_f: Opening demo '%s' (intro=%d)\n", name, intro_playing);
			Con_Printf("Playing demo from %s.\n", name);
			cmd.result = FS_OpenFileHandle(name, &cls.demofh, NULL) >= 0;
			if (cmd.result)
				Con_DPrintf("CL_PlayDemo_f: Demo file opened successfully\n");
			else
				Con_Printf("ERROR: couldn't open %s\n", name);
			break;
		case D_READ_TRACK:
			cmd.result = FS_fgetc(&cls.demofh);
			break;
		case D_BAD_TRACK:
			DemoClose();
			Con_Printf("ERROR: demo \"%s\" is invalid\n", name);
			break;
		case D_LABEL:
			Con_DPrintf("CL_PlayDemo_f: CD track = %d\n", cls.forcetrack);
			Con_DPrintf("CL_PlayDemo_f: Demo playback started, state=%d\n", cls.state);
			COM_StripExtension(name, name, sizeof(name));
			cmd.arg = COM_SkipPath(name);
			break;
		case D_LONG_PATH:
			Con_Printf("Demo path too long for start/end configs\n");
			break;
		case D_START_HOOK:
		case D_END_HOOK:
			q_snprintf(command, sizeof(command), "exec \"%s%s.cfg\"\n", cls.demopath,
			           cmd.action == D_START_HOOK ? "start" : "end");
			Cbuf_InsertText(command);
			break;
		case D_GAME:
		case D_LEAVE_GAME:
			Key_SetDest(key_game);
			break;
		case D_STARTED_TIMED:
			Con_DPrintf("CL_TimeDemo_f: Timedemo initialized (startframe=%d)\n", cls.td_startframe);
			break;
		case D_STOPPING:
			Con_DPrintf("CL_StopPlayback: Stopping demo playback (timedemo=%d)\n", cls.timedemo);
			break;
		case D_MENU:
			M_ToggleMenu_f();
			break;
		case D_CLOSE:
			DemoClose();
			break;
		case D_FINISH:
			Con_DPrintf("CL_FinishTimeDemo: Finishing timedemo\n");
			break;
		case D_REPORT:
			Con_Printf("%i frames %5.1f seconds %5.1f fps\n", cmd.frames, cmd.elapsed, cmd.fps);
			break;
		case D_SEEK_ARGS:
			cmd.argc = Cmd_Argc();
			if (cmd.argc == 2)
				cmd.target = atof(Cmd_Argv(1));
			break;
		case D_SHOW_TIME:
			Con_Printf("demo time %.3f\n", cl.time);
			break;
		case D_RESTORE: {
			const byte *cur = cmd.raw;
			DemoSnapshot(NULL, &cur);
			if ((size_t)(cur - cmd.raw) != cmd.raw_size)
				Sys_Error("CL_DemoKey_Restore: keyframe read %lu of %lu bytes",
				          (unsigned long)(cur - cmd.raw), (unsigned long)cmd.raw_size);
			FS_fseek(&cls.demofh, cmd.offset, SEEK_SET);
			break;
		}
		case D_READ:
			cmd.result = DemoReceive(PK_READ);
			break;
		case D_PARSE:
			CL_ParseServerMessage();
			break;
		case D_CAPTURE:
			CL_DemoKeyframe();
			break;
		case D_PARTICLES:
			R_ClearParticles();
			break;
		case D_PRINT:
			Con_Printf("%s", cmd.text);
			break;
		case D_NO_MEMORY:
			Sys_Error("DemoKey_Decode: out of memory");
		case D_CORRUPT:
			Sys_Error("DemoKey_Decode: corrupt keyframe");
		case D_SHORT_DECODE:
			Sys_Error("DemoKey_Decode: keyframe decoded to %lu of %lu bytes",
			          (unsigned long)cmd.used, (unsigned long)cmd.raw_size);
		case D_DONE:
			return;
		default:
			Sys_Error("Invalid demo command action");
		}
	}
}

void CL_AdvanceTime(void)
{
	demo_clock_t clock = DemoClock();
	int direction = 0, slow = 0, rewind;
	cl.oldtime = cl.time;
	if (cls.demoplayback && Key_GetDest() == key_game) {
		direction = Key_IsDown(K_RIGHTARROW) - Key_IsDown(K_LEFTARROW);
		slow = Key_IsDown(K_SHIFT) || Key_IsDown(K_CTRL);
	}
	rewind = Demo_Advance(&clock, host_frametime, cls.basedemospeed, cls.demopaused, direction, slow);
	cls.demospeed = clock.speed;
	if (rewind)
		DemoRun(D_REWIND, clock.time);
	else
		cl.time = clock.time;
}

void CL_StopPlayback(void) { DemoRun(D_STOP_PLAYBACK, 0); }
void CL_Stop_f(void) { DemoRun(D_STOP, 0); }
void CL_Record_f(void) { DemoRun(D_RECORD, 0); }
void CL_PlayDemo_f(void) { DemoRun(D_PLAY, 0); }
void CL_TimeDemo_f(void) { DemoRun(D_TIMED, 0); }
static void CL_DemoSeek_f(void) { DemoRun(D_SEEK, 0); }
void CL_InitDemo(void) { Cmd_AddCommand("demoseek", CL_DemoSeek_f); }
