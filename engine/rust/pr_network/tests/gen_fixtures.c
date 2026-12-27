/* SPDX-License-Identifier: GPL-2.0-or-later
 * Drive the actual pr_cmds.c section against target-specific server layouts.
 * Log host calls, written bytes and raw state at callback and return points. */
#include "quakedef.h"
#include "pr_server.h"
#include "quake_tent.h"
#include <setjmp.h>
#include <stdint.h>

server_t sv;
server_static_t svs;
sv_globals_t sv_globals;
int host_string_count = 5;
double host_frametime = 0.03125;
static float words[64], parms[NUM_SPAWN_PARMS], serverflags;
float *pr_globals = words;
static int msg_entity, self;
static edict_t edicts[MAX_CLIENTS + 2];
static jmp_buf error;
static int bad_model;
static byte payload[7][2048];

#define MSG_BROADCAST 0
#define MSG_ONE 1
#define MSG_ALL 2
#define MSG_INIT 3
#define RETURN_STRING(s) (G_INT(OFS_RETURN) = PR_SetEngineString(s))
#ifdef H2W
#define SV_NETMSG(c) (c)->netchan.message
#define MSG_MULTICAST 4
FILE *sv_fraglogfile;
char localinfo[MAX_LOCALINFO_STRING+1];
#else
#define SV_NETMSG(c) (c)->message
static client_t clients[2];
static qboolean quake;
int sv_protocol = PROTOCOL_RAVEN_112;
qboolean PR_InQuakeCode(void) { return quake; }
static int mode = FS_QUAKE_CROSS;
int FS_QuakeMode(void) { return mode; }
const char *LOC_GetString(const char *s) { printf("localize %s\n", s); return "localized"; }
void SV_ReserveSignonSpace(int n) { printf("reserve %d at %d\n", n, sv.signon.cursize); }
#endif

static void bytes(const void *p, size_t n)
{
	for (size_t i = 0; i < n; i++) printf("%02x", ((const byte *)p)[i]);
	putchar('\n');
}

static void record(sizebuf_t *buf)
{
	printf("buffer %d:%s", buf->cursize, buf->cursize ? " " : "");
	bytes(buf->data, buf->cursize);
	SZ_Clear(buf);
}

void Sys_Error(const char *fmt, ...) { (void)fmt; abort(); }
void CON_Printf(unsigned flags, const char *fmt, ...) { (void)flags; (void)fmt; abort(); }
void PR_RunError(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vprintf(fmt, args);
	va_end(args);
	putchar('\n');
	longjmp(error, 1);
}
void Host_Error(const char *fmt, ...) { puts(fmt); longjmp(error, 1); }
static void must_fail(void (*call)(void))
{
	if (!setjmp(error)) { call(); abort(); }
}

char *va(const char *fmt, ...)
{
	static char out[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(out, sizeof(out), fmt, args);
	va_end(args);
	return out;
}
void Cbuf_AddText(const char *s) { printf("command %d: %s", svs.changelevel_issued, s); }
const char *PR_GetString(int index)
{
	static const char *const text[] = { "", "tower", "spot", " -23.75e2x", "name", "mode" };
	if (index < 0 || (size_t)index >= sizeof(text)/sizeof(*text)) abort();
	return text[index];
}
int PR_SetEngineString(const char *s) { printf("return [%s]\n", s); return strlen(s); }
int NUM_FOR_EDICT(edict_t *e) { return e - edicts; }
void ED_Free(edict_t *e) { printf("freed %d at %d\n", NUM_FOR_EDICT(e), sv.signon.cursize); }
int SV_ModelIndex(const char *name)
{
	printf("model %s at %d\n", name, sv.signon.cursize);
	if (bad_model) Host_Error("missing model");
	return 513;
}
static sizebuf_t *SV_BroadcastDest(void)
{
	printf("broadcast at %d\n", sv.datagram.cursize);
	return &sv.datagram;
}
#ifdef H2W
int SV_TryModelIndex(const char *name, int *index)
{
	if (bad_model) { printf("missing %s at %d\n", name, sv.signon.cursize); return 1; }
	*index = SV_ModelIndex(name);
	return 0;
}
void SV_Multicast(vec3_t org, int to) { printf("multicast %d ", to); bytes(org, sizeof(vec3_t)); }
void SV_StartRainEffect(vec3_t org, vec3_t size, int x, int y, int color, int count)
{
	printf("rain %d %d %d %d ", x, y, color, count);
	bytes(org, sizeof(vec3_t));
	bytes(size, sizeof(vec3_t));
}
#endif

/* No shipped image has QUAKE2's extra entvars. Use five distinct float
 * slots from the target layout to exercise both versions of this builtin. */
#define QUAKE2
#define air_finished button0
#define pain_finished button1
#define dmg button2
#define dmgtime impulse
#define radsuit_finished teleport_time
#include "network.inc"

/* Fold each group of eight water calls in order, including the state
 * seen inside every sound callback, not just the final return value. */
static uint64_t digest;
static int sounds;
static void fold(const void *p, size_t n)
{
	for (size_t i = 0; i < n; ++i)
		digest = (digest ^ ((const byte *)p)[i]) * UINT64_C(1099511628211);
}

static void water_state(edict_t *e)
{
	float fields[] = { e->v.flags, e->v.air_finished, e->v.pain_finished, e->v.dmg,
		e->v.dmgtime, e->v.velocity[0], e->v.velocity[1], e->v.velocity[2], G_FLOAT(OFS_RETURN) };
	fold(fields, sizeof(fields));
}
void SV_StartSound(edict_t *e, int channel, const char *sample, int volume, float attenuation)
{
	sounds++;
	fold(&channel, sizeof(channel));
	fold(sample, strlen(sample) + 1);
	fold(&volume, sizeof(volume));
	fold(&attenuation, sizeof(attenuation));
	water_state(e);
}

static void water(void)
{
	static const int flags[] = { 0, FL_GODMODE, FL_SWIM, FL_INWATER, FL_WATERJUMP,
		131072, 262144, 524288, FL_INWATER | FL_SWIM };
	edict_t *e = edicts;
	sv.time = 20.25;
	for (size_t i = 0; i < sizeof(flags)/sizeof(*flags); i++)
	for (int kind = -6; kind <= -3; kind++)
	for (int level = 0; level <= 3; level++)
	for (int n = 0; n < 8; n++) {
		if (n == 0) {
			digest = UINT64_C(14695981039346656037);
			sounds = 0;
		}
		e->v.flags = flags[i];
		e->v.movetype = n == 6 ? MOVETYPE_NOCLIP : MOVETYPE_WALK;
		e->v.health = n == 7 ? -1 : 0;
		e->v.deadflag = n == 3;
		e->v.waterlevel = level + 0.125f;
		e->v.watertype = kind;
		e->v.air_finished = n == 1 ? 20.25f : n == 2 ? 29.25f : 0;
		e->v.pain_finished = n == 4 ? 20.25f : 0;
		e->v.dmg = n == 5 ? 14 : 4;
		e->v.dmgtime = n == 1 ? 20.25f : 1;
		e->v.radsuit_finished = n == 2 ? 21 : 0;
		e->v.velocity[0] = 0.125f;
		e->v.velocity[1] = -4.25f;
		e->v.velocity[2] = 33.8125f;
		G_FLOAT(OFS_RETURN) = -1;
		PF_WaterMove();
		water_state(e);
		if (n == 7)
			printf("water %d %d %d %d %016llx\n", flags[i], kind, level, sounds,
				(unsigned long long)digest);
	}
}

static void writes(void)
{
	G_FLOAT(OFS_PARM0) = MSG_BROADCAST;
	G_FLOAT(OFS_PARM1) = -125.99f;
	PF_WriteByte(); PF_WriteChar(); PF_WriteShort(); PF_WriteLong(); PF_WriteCoord(); PF_WriteAngle();
	G_FLOAT(OFS_PARM1) = INFINITY;
	PF_WriteLong();
	G_INT(OFS_PARM1) = 1;
	PF_WriteString();
	G_INT(OFS_PARM1) = EDICT_TO_PROG(&edicts[2]);
	PF_WriteEntity();
	record(&sv.datagram);
	G_FLOAT(OFS_PARM0) = MSG_ONE;
	G_FLOAT(OFS_PARM1) = 22.75f;
	msg_entity = 0;
	must_fail(PF_WriteByte);
	msg_entity = EDICT_TO_PROG(&edicts[SV_MAXCLIENTS+1]);
	must_fail(PF_WriteByte);
	msg_entity = EDICT_TO_PROG(&edicts[SV_MAXCLIENTS]);
	PF_WriteByte();
	record(&SV_NETMSG(svs.clients + SV_MAXCLIENTS-1));
	G_FLOAT(OFS_PARM0) = MSG_INIT;
#ifdef H2W
	sv.state = ss_active;
	must_fail(PF_WriteByte);
	sv.state = ss_loading;
#endif
	G_FLOAT(OFS_PARM1) = -1;
	must_fail(PF_plaque_draw);
	G_FLOAT(OFS_PARM1) = 6;
	must_fail(PF_plaque_draw);
	G_FLOAT(OFS_PARM1) = 0;
	PF_plaque_draw();
	G_FLOAT(OFS_PARM1) = 5.99f;
	PF_plaque_draw();
	record(&sv.signon);
	G_FLOAT(OFS_PARM0) = 4;
#ifdef H2W
	PF_WriteShort(); record(&sv.multicast);
#else
	must_fail(PF_WriteByte);
	quake = true;
#endif
	G_FLOAT(OFS_PARM0) = 2.5f;
	for (int i = 0; i < 10; i++) {
		G_FLOAT(OFS_PARM1) = svc_temp_entity;
		PF_WriteByte();
		G_FLOAT(OFS_PARM1) = i;
		PF_WriteByte();
		int expected = i;
#ifndef H2W
		expected = QuakeTEnt_ToWire(i);
#endif
		if (sv.reliable_datagram.data[sv.reliable_datagram.cursize - 1] != expected)
			abort();
	}
	G_FLOAT(OFS_PARM1) = svc_temp_entity;
	PF_WriteByte(); PF_WriteShort();
	G_FLOAT(OFS_PARM1) = 3;
	PF_WriteByte();
	if (sv.reliable_datagram.data[sv.reliable_datagram.cursize - 1] != 3)
		abort();
	G_FLOAT(OFS_PARM1) = svc_temp_entity;
	PF_WriteByte();
	G_FLOAT(OFS_PARM0) = MSG_BROADCAST;
	G_FLOAT(OFS_PARM1) = 3;
	PF_WriteByte();
	if (sv.datagram.data[sv.datagram.cursize - 1] != 3)
		abort();
#ifndef H2W
	for (int source = 0; source < 2; source++) {
		quake = source;
		mode = source ? FS_QUAKE_NONE : FS_QUAKE_CROSS;
		G_FLOAT(OFS_PARM1) = svc_temp_entity;
		PF_WriteByte();
		G_FLOAT(OFS_PARM1) = QTE_EXPLOSION;
		PF_WriteByte();
		if (sv.datagram.data[sv.datagram.cursize - 1] != QTE_EXPLOSION)
			abort();
	}
	mode = FS_QUAKE_CROSS;
#endif
	G_INT(OFS_PARM1) = 1;
	PF_WriteString();
	record(&sv.datagram); record(&sv.reliable_datagram);
	G_FLOAT(OFS_PARM0) = -1;
	must_fail(PF_WriteShort);
	must_fail(PF_Fixme);
}

static void effects(void)
{
	edict_t *e = &edicts[1];
	e->v.model = 2;
	e->v.frame = 12.99f;
	e->v.colormap = -3.5f;
	e->v.skin = 512;
	e->v.drawflags = 123.5f;
	e->v.scale = 0.29f;
	e->v.abslight = 0.7f;
	for (int i = 0; i < 3; i++) {
		e->v.origin[i] = 1.2345f * i - 8.5f;
		e->v.angles[i] = 181.875f * i - 61.5f;
	}
	G_INT(OFS_PARM0) = EDICT_TO_PROG(e);
	bad_model = 1;
#ifdef H2W
	PF_makestatic();
#else
	must_fail(PF_makestatic);
#endif
	record(&sv.signon);
	bad_model = 0;
	PF_makestatic();
	record(&sv.signon);
#ifndef H2W
	if (svs.js_protocol19) {
		sv.num_static_entities = 256;
		must_fail(PF_makestatic);
	}
	printf("static count %d\n", sv.num_static_entities);
#endif
	for (int i = 0; i < 18; i++) G_FLOAT(OFS_PARM0+i) = 123.125f - i * 14.75f;
	PF_rain_go(); PF_particleexplosion(); record(&sv.datagram);
}

static void maps(void)
{
	G_INT(OFS_PARM0) = 0;
	must_fail(PF_setspawnparms);
	G_INT(OFS_PARM0) = EDICT_TO_PROG(&edicts[1]);
	for (int i = 0; i < NUM_SPAWN_PARMS; i++) svs.clients[0].spawn_parms[i] = i * -1.125f;
	PF_setspawnparms();
	bytes(parms, sizeof(parms));
	G_INT(OFS_PARM0) = 1;
	G_INT(OFS_PARM1) = 2;
	for (int i = 0; i <= 2; i++) {
		svs.changelevel_issued = false;
		serverflags = i * SFL_NEW_UNIT;
		PF_changelevel(); PF_changelevel();
	}
#ifndef H2W
	quake = true;
	svs.changelevel_issued = false;
	G_INT(OFS_PARM1) = -1; /* Quake has no spot argument. */
	PF_changelevel();
#else
	strcpy(svs.clients[0].name, "killer");
	strcpy(svs.clients[1].name, "target");
	G_INT(OFS_PARM1) = EDICT_TO_PROG(&edicts[2]);
	G_INT(OFS_PARM0) = 0;
	PF_logfrag();
	G_INT(OFS_PARM0) = EDICT_TO_PROG(&edicts[1]);
	svs.logsequence = 3;
	sv_fraglogfile = tmpfile();
	if (!sv_fraglogfile) abort();
	PF_logfrag(); PF_logfrag();
	rewind(sv_fraglogfile);
	int ch;
	while ((ch = fgetc(sv_fraglogfile)) != EOF) putchar(ch);
	fclose(sv_fraglogfile);
	record(&svs.log[0]); record(&svs.log[1]);
	strcpy(svs.info, "\\mode\\ctf");
	strcpy(localinfo, "\\mode\\dm\\name\\fallback");
	strcpy(svs.clients[0].userinfo, "\\name\\alice");
	int entities[] = { 0, 1, SV_MAXCLIENTS+1 };
	for (int j = 0; j < 3; j++) {
		G_INT(OFS_PARM0) = EDICT_TO_PROG(&edicts[entities[j]]);
		for (int i = 4; i <= 5; i++) {
			G_INT(OFS_PARM1) = i;
			PF_infokey();
			printf("handle %d\n", G_INT(OFS_RETURN));
		}
	}
	G_FLOAT(OFS_PARM1) = 3.5f;
	PF_multicast();
#endif
	G_INT(OFS_PARM0) = 3;
	PF_stof(); bytes(&G_FLOAT(OFS_RETURN), sizeof(float));
	G_FLOAT(OFS_PARM0) = 1.875f;
	PF_sqrt(); bytes(&G_FLOAT(OFS_RETURN), sizeof(float));
	PF_sin(); bytes(&G_FLOAT(OFS_RETURN), sizeof(float));
	PF_cos(); bytes(&G_FLOAT(OFS_RETURN), sizeof(float));
}
#ifdef PR_EXEC_LIVE
/* Independent wire model in replay.rs. Vary the base alignment, preserve
 * both guards and return the actual cursor and QC arguments too. */
static void wire_grid(void)
{
	sizebuf_t *msg = &sv.reliable_datagram;
	byte data[24];
	for (int i = -512; i <= 512; i++) {
		int offset = 1 + (i + 512) % 4;
		memset(data, 0xa5, sizeof(data));
		msg->data = data + offset;
		msg->cursize = 0;
		msg->maxsize = sizeof(data) - offset - 1;
		G_FLOAT(OFS_PARM0) = MSG_ALL;
		G_FLOAT(OFS_PARM1) = i + 0.875f;
		PF_WriteByte(); PF_WriteChar(); PF_WriteShort(); PF_WriteLong();
		PF_WriteCoord(); PF_WriteAngle();
		fwrite(&msg->cursize, sizeof(msg->cursize), 1, stdout);
		fwrite(&G_FLOAT(OFS_PARM0), sizeof(float), 1, stdout);
		fwrite(&G_FLOAT(OFS_PARM1), sizeof(float), 1, stdout);
		fwrite(data, 1, sizeof(data), stdout);
	}
}
#endif

int main(int argc, char **argv)
{
	sv.edicts = edicts;
	sv_globals.parm = parms;
	sv_globals.serverflags = &serverflags;
	sv_globals.self = &self;
	sv_globals.msg_entity = &msg_entity;
#ifndef H2W
	svs.clients = clients;
	svs.maxclients = 2;
#endif
	sizebuf_t *buffers[] = { &sv.datagram, &sv.reliable_datagram, &sv.signon,
		&SV_NETMSG(svs.clients + SV_MAXCLIENTS-1),
#ifdef H2W
		&sv.multicast, &svs.log[0], &svs.log[1],
#endif
	};
	for (size_t i = 0; i < sizeof(buffers)/sizeof(*buffers); i++) {
		buffers[i]->data = payload[i];
		buffers[i]->maxsize = sizeof(payload[i]);
	}
#ifdef PR_EXEC_LIVE
	if (argc == 2 && !strcmp(argv[1], "--wire")) {
		wire_grid();
#ifndef H2W
		svs.js_protocol19 = true;
		wire_grid();
#endif
		return ferror(stdout) != 0;
	}
#else
	(void)argv;
#endif
	if (argc != 1) abort();
	puts("maps");
	maps();
#ifndef H2W
	quake = false;
#endif
	puts("standard");
	writes(); effects();
#ifndef H2W
	svs.js_protocol19 = true;
	quake = false;
	puts("protocol19");
	writes(); effects();
#endif
	water();
	return ferror(stdout) != 0;
}
