/* SPDX-License-Identifier: GPL-2.0-or-later
 * Each process starts with fresh storage. Record QC words, variable-stride
 * edicts and the ordered observations at the host boundary. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(H2W) && !defined(PR_EXEC_LIVE)
/* The original PF_infokey reads the host's fallback string. Live HW
 * owns it in Rust, but the standalone C oracle has no engine storage. */
#include "info_str.h"
static char localinfo[MAX_LOCALINFO_STRING + 1];
#endif
#include "pr_cmds.c"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
#define DUMP(x) CHECK(fwrite(&(x), sizeof(x), 1, stdout) == 1)

server_t sv;
server_static_t svs;
sv_globals_t sv_globals;
static float words[64];
float *pr_globals = words;
static struct entity { edict_t ed; int extra[8]; } entities[9];
int pr_edict_size = sizeof(struct entity);
int pr_argc;
static int self;
static vec3_t forward = {1, 0, 0};
cvar_t teamplay, deathmatch, sv_aim, registered, oem;
cvar_t sv_gameplayfix_random, pr_checkextension;
qboolean ignore_precache;
static char long_arg[1200];
static const char *texts[] = {
	"", "target", "different", "registered", "sv_protocol", "pr_monstermovement", "pr_flymovement",
	"SV_PROTOCOL", "sample.wav", "models/test.mdl", "foo %% %s %s %d %", long_arg
};
static int quake, moves, direct;

#ifndef H2W
static client_t clients[2];
static dprograms_t image;
dprograms_t *progs = &image, *pr_qplayer_image;
int sv_protocol;
qboolean sv_enttrace_on;
qboolean PR_InQuakeCode(void) { return quake; }
int FS_QuakeMode(void) { return 1; }
int FS_QuakeRegistered(void) { return 5; }
int SV_MaxSounds(void) { return MAX_SOUNDS; }
void SV_ReserveSignonSpace(int n) { printf("reserve:%d\n", n); }
const char *LOC_GetString(const char *key) { return !strcmp(key, "target") ? "translated" : key; }
qboolean LOC_HasPlaceholders(const char *s) { return strchr(s, '{') != NULL; }
size_t LOC_Format(const char *fmt, const char *(*get)(int,void *), void *data, char *out, size_t size)
{
	(void)fmt;
	return q_strlcpy(out, get(0, data), size);
}
void SV_EntTraceStartSound(edict_t *e, int c, const char *s, int v, float a)
{
	printf("trace:");
	SV_StartSound(e, c, s, v, a);
}
#else
cvar_t spartanPrint;
#endif

#ifndef SERVERONLY
qboolean isDedicated;
int d_lightstylevalue[256];
static qmodel_t model;
static pimp_override_t override;
pimp_override_t *R_GetPimpOverride(int n) { CHECK(n == 1); return &override; }
void R_AddPimpSelfOnly(int n) { printf("self:%d\n", n); }
void Mod_ReuploadAliasSkins(qmodel_t *m) { printf("skins:%x\n", m->flags); }
qmodel_t *Mod_FindExisting(const char *s) { return !strcmp(s, texts[9]) ? &model : NULL; }
qmodel_t *Mod_ForNamePlaceholder(const char *s) { printf("load:%s\n", s); return &model; }
const char *ED_GetProperty(edict_t *e, char *key) { CHECK(e == &entities[1].ed && !strcmp(key, "style")); return "11"; }
#endif

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	printf("print:%u:", flags);
	va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
	putchar('\n');
}
void PR_RunError(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
	DUMP(words); DUMP(entities);
	exit(77);
}
void Host_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
	DUMP(words); DUMP(entities);
	exit(78);
}
const char *VM_TryString(int n) { return (unsigned)n < sizeof(texts)/sizeof(texts[0]) ? texts[n] : NULL; }
const char *PR_GetString(int n)
{
	const char *s = VM_TryString(n);
	if (!s) Host_Error("bad string %d", n);
	return s;
}
int PR_SetEngineString(const char *s) { printf("string:%s\n", s); return -(int)strlen(s); }
float Cvar_VariableValue(const char *s) { printf("cvar:%s\n", s); return strlen(s); }
edict_t *EDICT_NUM(int n) { CHECK((unsigned)n < sv.num_edicts); return &entities[n].ed; }
int NUM_FOR_EDICT(edict_t *e) { return EDICT_TO_PROG(e) / pr_edict_size; }
void SV_LinkEdict(edict_t *e, qboolean touch) { CHECK(!touch); printf("link:%d\n", NUM_FOR_EDICT(e)); DUMP(e->v); }
void SV_StartSound(edict_t *e, int channel, const char *sample, int volume, float attenuation)
{
	printf("sound:%d:%d:%s:%d:%a\n", NUM_FOR_EDICT(e), channel, sample, volume, attenuation);
}
void SV_StopSound(edict_t *e, int channel) { printf("stop:%d:%d\n", NUM_FOR_EDICT(e), channel); }
void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
	abort();
}

trace_t SV_Move(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, int type, edict_t *e)
{
	trace_t tr = {0};
	int target;
	(void)mins; (void)maxs;
	CHECK(!type && e == &entities[1].ed);
	printf("move:%a\n", e->v.hull);
	CHECK(fwrite(start, sizeof(vec3_t), 1, stdout) == 1);
	CHECK(fwrite(end, sizeof(vec3_t), 1, stdout) == 1);
	/* First trace, then the visible and occluded candidate centers. */
	target = moves++ == 0 ? direct : (int)(end[0] / 100);
	if (target == 5) target = 0;
	tr.ent = EDICT_NUM(target);
	tr.fraction = target ? 0.5f : 1;
	VectorCopy(end, tr.endpos);
	return tr;
}

static void math_cases(void)
{
	static const float values[] = {0, -0.0f, .49f, -.5f, 1.9f, -2.9f, 3.14f, 1.0e-25f, 16777215, -178.95f};
	void (*ops[])(void) = { PF_normalize, PF_vlen, PF_vhlen, PF_vectoyaw, PF_vectoangles,
		PF_rint, PF_floor, PF_ceil, PF_fabs, PF_ftos, PF_vtos };
	unsigned i, j;
	edict_t *e = EDICT_NUM(1);
	for (quake = 0; quake <= 1; quake++)
	for (i = 0; i < 1000; i++)
	{
		float *v = G_VECTOR(OFS_PARM0);
		VectorSet(v, values[i%10], values[i/10%10], values[i/100]);
		for (j = 0; j < sizeof(ops)/sizeof(ops[0]); j++)
		{
			ops[j]();
			DUMP(words);
		}
		e->v.angles[1] = v[0]; e->v.ideal_yaw = v[1]; e->v.yaw_speed = v[2];
		PF_changeyaw(); DUMP(e->v.angles); DUMP(words);
		sv_gameplayfix_random.value = i & 1;
		PF_random(); DUMP(words);
	}
	quake = 0;
}

static void entity_cases(void)
{
	int i, mode;
	edict_t *e = EDICT_NUM(1);
	G_INT(OFS_PARM0) = self;
	VectorSet(G_VECTOR(OFS_PARM1), -5, -7, -9);
	VectorSet(G_VECTOR(OFS_PARM2), 8, 9, 10);
	PF_setsize(); DUMP(entities);
	for (i = 2; i < sv.num_edicts; i++)
	{
		edict_t *t = EDICT_NUM(i);
		t->free = i == 2;
		t->v.classname = i % 2 ? 2 : 1;
		t->v.solid = i == 5 ? SOLID_NOT : SOLID_BBOX;
		VectorSet(t->v.origin, i*100, i*2, i*10);
		VectorSet(t->v.mins, -5, -3, -4);
		VectorSet(t->v.maxs, 5, 7, i*4);
	}
	PF_nextent(); DUMP(words);
	G_INT(OFS_PARM1) = offsetof(entvars_t, classname)/4;
	G_INT(OFS_PARM2) = 1;
	PF_Find(); DUMP(words);
	G_INT(OFS_PARM0) = 8 * pr_edict_size;
	PF_Find(); DUMP(words);
	PF_nextent(); DUMP(words);
	for (i = 0; i < 7; i++)
	{
		VectorSet(G_VECTOR(OFS_PARM0), 400, 10, 46);
		G_FLOAT(OFS_PARM1) = i * -80;
		PF_findradius(); DUMP(words); DUMP(entities);
	}
	G_INT(OFS_PARM0) = self;
	VectorSet(G_VECTOR(OFS_PARM1), 10, 3, -6);
	VectorSet(e->v.origin, 30, -3, 5);
	e->v.hull = 3; e->v.team = 4;
	for (mode = 0; mode < 3; mode++)
	{
#ifndef H2W
		quake = mode != 0;
		pr_qplayer_image = mode == 2 ? progs : NULL;
#endif
		for (i = 1; i < sv.num_edicts; i++)
		{
			EDICT_NUM(i)->v.takedamage = quake && mode == 1 ? 2 : DAMAGE_YES;
			EDICT_NUM(i)->v.team = i <= 3 ? 4 : 5;
		}
		for (direct = 0; direct <= 4; direct += 2)
		for (teamplay.integer = 0; teamplay.integer < 2; teamplay.integer++)
		{
			sv_aim.value = direct == 2 ? 1.0 : .8;
			moves = 0;
			PF_aim(); DUMP(words); DUMP(entities);
		}
	}
	for (direct = 0; direct <= 1; direct++)
	{
		moves = 0;
		PF_droptofloor(); DUMP(words); DUMP(entities);
	}
}

static void message_cases(void)
{
	byte signon[256] = {0}, reliable[256] = {0};
	sizebuf_t *msg = &SV_NETMSG(&svs.clients[0]);
	int i;
	memset(long_arg, 'x', sizeof(long_arg)-1);
	sv.signon.data = signon;
	sv.signon.maxsize = sizeof(signon);
	msg->data = reliable;
	msg->maxsize = sizeof(reliable);
	for (quake = 0; quake < 2; quake++)
	{
		pr_argc = 3;
		G_INT(OFS_PARM0) = 1;
		G_INT(OFS_PARM1) = 2;
		G_INT(OFS_PARM2) = 1;
		PF_dprint();
		G_INT(OFS_PARM1) = 11;
		G_INT(OFS_PARM2) = 999; /* overflow must stop the lookup loop */
		PF_dprint();
		G_INT(OFS_PARM0) = 10;
		VectorSet(G_VECTOR(OFS_PARM1), -1.25f, 0, 3.5f);
		PF_dprintf(); PF_dprintv();
		for (i = 3; i <= 7; i++)
		{
			G_INT(OFS_PARM0) = i;
			PF_cvar(); DUMP(words);
		}
#ifndef H2W
		clients[0].printcmds = true;
		G_INT(OFS_PARM0) = 4;
		PF_cvar(); DUMP(words);
#endif
		for (i = 0; i < 4; i++)
		{
			sv.sound_precache[1] = i & 1 ? "sample.wav" : i & 2 ? "quake:sample.wav" : NULL;
			sv.sound_precache[2] = i == 3 ? "quake:sample.wav" : NULL;
			G_INT(OFS_PARM0) = self; G_FLOAT(OFS_PARM1) = 3.75f;
			G_INT(OFS_PARM2) = 8; G_FLOAT(OFS_PARM3) = .678f; G_FLOAT(OFS_PARM4) = 1.25f;
			PF_sound(); PF_StopSound();
			VectorSet(G_VECTOR(OFS_PARM0), 11, 12, 13);
			G_INT(OFS_PARM1) = 8; G_FLOAT(OFS_PARM2) = .5f; G_FLOAT(OFS_PARM3) = 1.25f;
			PF_ambientsound();
		}
		for (i = 0; i < 4; i++)
		{
			registered.integer = i & 1; oem.integer = i & 2;
			printf("precache:%d:%d\n", PR_CanPrecache2(), PR_CanPrecache3());
		}
	}
	quake = 0;
	CHECK(sv.signon.cursize > 0);
	DUMP(sv.signon.cursize); DUMP(signon);
	sv.sound_precache[1] = sv.sound_precache[2] = NULL;
	PR_PrecacheSound("new.wav"); PR_PrecacheSound("new.wav");
	PR_PrecacheModel(texts[9]); PR_PrecacheModel(texts[9]);
	CHECK(!strcmp(sv.sound_precache[1], "new.wav") && !sv.sound_precache[2]);
	CHECK(sv.model_precache[1] == texts[9] && !sv.model_precache[2]);
#ifdef H2W
	for (i = 0; i < MAX_SOUNDS; i++) sv.sound_precache[i] = "occupied";
	PR_PrecacheSound("omit.wav"); PR_PrecacheSound("omit2.wav");
	CHECK(sv.sound_overflow);
	svs.clients[0].state = cs_spawned;
#else
	clients[0].active = true;
#endif
	sv.state = ss_active;
	for (i = -1; i <= 26; i++)
	{
		G_FLOAT(OFS_PARM0) = i < 0 ? NAN : (float)i + .75f;
		G_FLOAT(OFS_PARM1) = i*2 - 5;
		PF_lightstylestatic(); PF_lightstylevalue(); DUMP(words);
	}
	CHECK(msg->cursize > 0);
	DUMP(msg->cursize); DUMP(reliable);
#ifndef SERVERONLY
	G_INT(OFS_PARM0) = self;
	entities[1].ed.v.model = 9;
	for (i = 0; i < 256; i++)
	{
		model.orig_flags = EF_ROTATE | MOD_NOLERP;
		model.ex_flags = EF_FLOAT;
		entities[1].ed.v.spawnflags = i;
		entities[1].ed.v.flags = i % 2 ? EF_HOLEY | EF_ROCKET : 0;
		entities[1].ed.v.abslight = i % 3 ? 0.6f : 0;
		VectorSet(G_VECTOR(OFS_PARM1), i, i % 3, 0);
		PF_pimpmodel(); DUMP(words);
		DUMP(override.ex_flags); DUMP(override.self_orb); DUMP(override.self_light);
		DUMP(override.trail_flags); DUMP(override.glow_settings);
		DUMP(model.flags); DUMP(model.ex_flags); DUMP(model.glow_settings);
	}
#endif
}

#ifdef H2W
int host_string_count = 513;
const char *Host_GetString(int i) { printf("lookup:%d\n", i); return "obituary"; }
client_t *host_client;
void Cbuf_AddText(const char *text) { printf("command:%s\n", text); }

static void print_records(const char *scenario)
{
	byte data[8][64] = {{0}};
	sizebuf_t *dest[] = { &svs.clients[0].netchan.message, &svs.clients[1].netchan.message,
		&svs.clients[2].netchan.message, &svs.clients[3].netchan.message,
		&sv.reliable_datagram, &sv.signon, &sv.multicast, &sv.datagram };
	int msg_entity = self;
	sv_globals.msg_entity = &msg_entity;
	for (int i = 0; i < 8; i++) {
		*dest[i] = (sizebuf_t){ .data = data[i], .maxsize = sizeof(data[i]) };
	}
	svs.clients[0].state = cs_spawned;
	svs.clients[1].state = cs_connected;
	svs.clients[2].state = cs_spawned;
	svs.clients[2].messagelevel = 3;
	strcpy(svs.clients[1].name, "player two");
	G_FLOAT(OFS_PARM0) = MSG_BROADCAST;
	G_FLOAT(OFS_PARM1) = 2;
	G_INT(OFS_PARM2) = 0;
	if (!strcmp(scenario, "name-index")) PF_name_print();
	if (!strcmp(scenario, "string-index")) { G_FLOAT(OFS_PARM2) = 514; PF_print_indexed(); }
	if (!strcmp(scenario, "bad-dest")) {
		G_FLOAT(OFS_PARM0) = MSG_ONE; msg_entity = 0;
		G_FLOAT(OFS_PARM2) = 1; PF_print_indexed();
	}
	if (!strcmp(scenario, "late-print")) {
		sv.state = ss_active; G_FLOAT(OFS_PARM0) = MSG_INIT;
		G_INT(OFS_PARM2) = self; PF_name_print();
	}
	/* Suppression precedes even index validation. */
	spartanPrint.integer = 1; G_FLOAT(OFS_PARM1) = 0;
	PF_name_print(); PF_print_indexed();
	spartanPrint.integer = 0;
	for (int to = MSG_BROADCAST; to <= MSG_MULTICAST; to++) {
		G_FLOAT(OFS_PARM0) = to; G_FLOAT(OFS_PARM1) = 2;
		G_INT(OFS_PARM2) = 2 * self; PF_name_print();
		G_FLOAT(OFS_PARM2) = 513; PF_print_indexed();
		if (!to) {
			CHECK(dest[0]->cursize == 7 && data[0][2] == 1 && data[0][6] == 2);
			CHECK(data[1][0] == svc_print && !strcmp((char *)data[1]+2, "player two"));
			CHECK(!dest[2]->cursize && !dest[3]->cursize);
		}
	}
	pr_argc = 1; G_INT(OFS_PARM0) = 1; PF_bcenterprint2();
	G_INT(OFS_PARM0) = self; G_INT(OFS_PARM1) = 2; pr_argc = 2;
	PF_centerprint(); PF_stuffcmd(); CHECK(!host_client);
	for (int i = 0; i < 8; i++) { DUMP(dest[i]->cursize); DUMP(data[i]); }
	/* Test each overflow cut, including the two-byte index field. */
	for (int left = 0; left <= 4; left++) {
		sv.reliable_datagram.allowoverflow = true;
		sv.reliable_datagram.overflowed = false;
		sv.reliable_datagram.cursize = sizeof(data[4]) - left;
		G_FLOAT(OFS_PARM0) = MSG_ALL; G_FLOAT(OFS_PARM1) = 255; G_FLOAT(OFS_PARM2) = 513;
		PF_print_indexed();
		DUMP(sv.reliable_datagram.overflowed); DUMP(sv.reliable_datagram.cursize); DUMP(data[4]);
	}
}
#endif

/* Independent radius-chain property. Feed the Rust test raw entity handles
 * from the actual target adapter, not a C implementation of the model. */
static void radius_grid(void)
{
	DUMP(pr_edict_size);
	for (int mask = 0; mask < 256; ++mask) {
		for (int i = 1; i <= 8; ++i) {
			edict_t *e = EDICT_NUM(i);
			int live = mask & (1 << (i - 1));
			e->free = !live && (i & 1);
			e->v.solid = live || e->free ? SOLID_BBOX : SOLID_NOT;
			VectorSet(e->v.origin, 3*i - 1, 4*i + 2, -3);
			VectorSet(e->v.mins, -1, -5, -1);
			VectorSet(e->v.maxs, 3, 1, 7);
		}
		for (int radius = -41; radius <= 41; ++radius) {
			for (int i = 1; i <= 8; ++i) EDICT_NUM(i)->v.chain = -1;
			G_FLOAT(OFS_PARM1) = radius;
			PF_findradius();
			DUMP(G_INT(OFS_RETURN));
			for (int i = 1; i <= 8; ++i) DUMP(EDICT_NUM(i)->v.chain);
		}
	}
}

int main(int argc, char **argv)
{
	int i;
	CHECK(argc == 2);
	srand(997);
	sv.edicts = &entities[0].ed;
	sv.num_edicts = sizeof(entities)/sizeof(entities[0]);
	sv.state = ss_loading;
	sv.sound_precache[0] = sv.model_precache[0] = "";
#ifndef H2W
	svs.maxclients = 2; svs.clients = clients;
#endif
	self = pr_edict_size;
	sv_globals.self = &self;
	sv_globals.v_forward = &forward;
	if (!strcmp(argv[1], "radius-grid")) {
		radius_grid();
		return 0;
	}
	G_INT(OFS_PARM0) = self;
#ifdef H2W
	if (!strcmp(argv[1], "prints") || !strcmp(argv[1], "name-index") ||
	    !strcmp(argv[1], "string-index") || !strcmp(argv[1], "bad-dest") ||
	    !strcmp(argv[1], "late-print")) {
		print_records(argv[1]);
		return 0;
	}
#endif
	if (!strcmp(argv[1], "bounds")) { G_FLOAT(OFS_PARM1+2) = 1; PF_setsize(); }
	else if (!strcmp(argv[1], "bad-string")) {
		entities[2].ed.v.classname = 222;
		G_INT(OFS_PARM1) = offsetof(entvars_t, classname)/4;
		G_INT(OFS_PARM2) = 1;
		PF_Find();
	} else if (!strcmp(argv[1], "late")) { sv.state = ss_active; PR_PrecacheSound(""); }
	else if (!strcmp(argv[1], "empty")) PR_PrecacheModel(" model");
	else if (!strcmp(argv[1], "full")) {
		for (i = 0; i < MAX_MODELS; i++) sv.model_precache[i] = "occupied";
		PR_PrecacheModel("extra");
	} else if (!strcmp(argv[1], "channel")) { G_FLOAT(OFS_PARM1) = 8; PF_StopSound(); }
	else if (!strcmp(argv[1], "success")) {
		math_cases(); entity_cases(); message_cases();
#ifndef H2W
		byte flash[8] = {0};
		sv.reliable_datagram = (sizebuf_t){ .data = flash, .maxsize = sizeof(flash) };
		PF_doWhiteFlash(); DUMP(sv.reliable_datagram.cursize); DUMP(flash);
#endif
		return 0;
	}
	return 1;
}
