/* SPDX-License-Identifier: GPL-2.0-or-later
 * Each binary starts with a fresh VM. Record raw globals and ordered host
 * effects, including a nested call overwriting the interpreter's registers. */
#include "quakedef.h"
#include "pr_server.h"
#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#ifdef VM_CALLBACKS
#include "callback_test.h"
#endif
#include "builtins.inc"

server_t sv;
server_static_t svs;
client_t *host_client;
sv_globals_t sv_globals;
vec3_t vec3_origin;
int pr_edict_size, sv_max_edicts, pr_argc;
dfunction_t *pr_xfunction;
static dfunction_t caller, nested;
#ifndef H2W
static qboolean quake;
dprograms_t *progs, *pr_qplayer_image;
static int rays, blocked, spider_x, spider_y;
qboolean PR_InQuakeCode(void) { return quake; }
#endif
static int self;
static float words[64];
float *pr_globals = words;
/* Deliberately unlike sizeof(edict_t). */
static struct { edict_t ent; int extra[8]; } actors[MAX_CLIENTS + 2];
static mleaf_t leaves[MAX_MAP_LEAFS + 2];
static qmodel_t world;
static byte row[sizeof(checkpvs)];
static jmp_buf failure;

/* Sparse, bit-exact VM snapshots: omitted words are positive zero. */
static void dump(const char *label, const float *values, int count)
{
	printf("%s %d", label, count);
	for (int i = 0; i < count; ++i) {
		uint32_t bits;
		memcpy(&bits, &values[i], sizeof(bits));
		if (bits) printf(" %d=%08x", i, bits);
	}
	putchar('\n');
}

static void snapshot(void)
{
	assert(self == pr_edict_size && pr_xfunction == &caller);
	dump("words", words, sizeof(words) / sizeof(*words));
}

edict_t *EDICT_NUM(int i)
{
	assert(i >= 0 && i < sv_max_edicts);
	return &actors[i].ent;
}

int NUM_FOR_EDICT(edict_t *e) { return EDICT_TO_PROG(e) / pr_edict_size; }

trace_t SV_Move(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, int mode, edict_t *ignore)
{
#ifndef H2W
	if (quake) {
		/* Cross the top of a small spider's 24x24x16 box. */
		float t = (start[2] - 16) / (start[2] - end[2]);
		float x = t * end[0] - spider_x, y = t * end[1] - spider_y;
		vec3_t d;
		VectorSubtract(end, start, d);
		assert(DotProduct(d, d) <= 64 * 64);
		++rays;
		if (blocked) return (trace_t){ .fraction = 0.1f, .ent = sv.edicts };
		if (t > 0 && t < 1 && x >= -12 && x <= 12 && y >= -12 && y <= 12)
			return (trace_t){ .fraction = t, .ent = EDICT_NUM(2) };
		return (trace_t){ .fraction = 1 };
	}
#endif
	assert(start == G_VECTOR(OFS_PARM0) && end == G_VECTOR(OFS_PARM1));
	assert(ignore->v.hull == 0);
	printf("trace %d %d\n", mode, NUM_FOR_EDICT(ignore));
	dump("mins", mins, 3);
	dump("maxs", maxs, 3);
	return (trace_t){ .fraction = 0.25f, .inwater = true, .startsolid = true,
		.endpos = { 10, 20, 30 }, .plane = { { 1, -2, 3 }, -13 },
		.ent = mins == vec3_origin ? NULL : EDICT_NUM(3) };
}

qboolean SV_movestep(edict_t *ent, vec3_t delta, qboolean link, qboolean noenemy, qboolean trace)
{
	assert(ent == EDICT_NUM(1) && !link && noenemy);
	printf("step %d\n", (int)trace);
	dump("delta", delta, 3);
	self = 0;
	pr_xfunction = &nested;
	return trace;
}

static void traces(void)
{
	sv_globals.trace_allsolid = &words[32];
	sv_globals.trace_startsolid = &words[33];
	sv_globals.trace_fraction = &words[34];
	sv_globals.trace_inwater = &words[35];
	sv_globals.trace_inopen = &words[36];
	sv_globals.trace_endpos = (vec3_t *)&words[37];
	sv_globals.trace_plane_normal = (vec3_t *)&words[40];
	sv_globals.trace_plane_dist = &words[43];
	sv_globals.trace_ent = &G_INT(44);
	for (int i = OFS_PARM0; i < OFS_PARM5; ++i) words[i] = i - 10.75f;
	EDICT_NUM(2)->v.hull = 5;
	G_INT(OFS_PARM5) = 2 * pr_edict_size;
	PF_tracearea();
	assert(EDICT_NUM(2)->v.hull == 5);
	snapshot();
	G_FLOAT(OFS_PARM2) = -2.75f;
	G_INT(OFS_PARM3) = pr_edict_size;
	EDICT_NUM(1)->v.hull = 3;
	PF_traceline();
	assert(EDICT_NUM(1)->v.hull == 3);
	snapshot();
	for (int i = 0; i < 2; ++i) {
		G_FLOAT(OFS_PARM3) = i + 0.75f;
		PF_movestep();
		snapshot();
	}
}

mleaf_t *Mod_PointInLeaf(vec3_t point, qmodel_t *model)
{
	assert(model == &world);
	dump("point", point, 3);
	return &leaves[(int)point[0]];
}

byte *Mod_LeafPVS(mleaf_t *leaf, qmodel_t *model)
{
	assert(model == &world);
	printf("row %td\n", leaf - leaves);
	return row;
}

static void check(double time, int leaf)
{
	sv.time = time;
	EDICT_NUM(1)->v.origin[0] = leaf - 2;
	PF_checkclient();
	printf("check %d %a\n", sv.lastcheck, sv.lastchecktime);
	/* Include the entire cache, even beyond the current model's row. */
	printf("pvs");
	for (size_t i = 0, next; i < sizeof(checkpvs); i = next) {
		next = i + 1;
		while (next < sizeof(checkpvs) && checkpvs[next] == checkpvs[i]) ++next;
		printf(" %zu*%02x", next - i, checkpvs[i]);
	}
	putchar('\n');
	snapshot();
}

static void checks(void)
{
	sv.worldmodel = &world;
	world.leafs = leaves;
	world.numleafs = 10;
	for (int i = 1; i <= SV_MAXCLIENTS; ++i) {
		edict_t *e = EDICT_NUM(i);
		e->v.origin[0] = i;
		e->v.view_ofs[0] = 2;
		e->v.view_ofs[1] = -i;
		e->v.health = 10;
		e->v.flags = FL_NOTARGET;
	}
	EDICT_NUM(2)->free = true;
	EDICT_NUM(3)->v.health = 0;
	EDICT_NUM(2)->v.flags = EDICT_NUM(3)->v.flags = 0;
	EDICT_NUM(5)->v.flags = 0;
	memset(row, 0xff, sizeof(row));
	check(0, 1); /* cached world */
	check(0.05, 9); /* HW refreshes first */
	check(0.10, 9);
	row[1] = 0;
	check(0.11, 9); /* cached row, not the model's scratch buffer */
	check(0.12, 0);
	check(1, 9);
	EDICT_NUM(5)->v.flags = FL_NOTARGET;
	world.numleafs = MAX_MAP_LEAFS + 128;
	check(2, MAX_MAP_LEAFS); /* full cycle falls back to NOTARGET */
	check(2.01, MAX_MAP_LEAFS + 1);
	EDICT_NUM(5)->free = true;
	check(2.02, 1);
	check(3, 1); /* dead fallback still refreshes its PVS */
	EDICT_NUM(1)->v.flags = 0;
	sv.lastcheck = SV_MAXCLIENTS + 10;
	check(4, 5);
	sv.lastcheck = -10;
	check(5, 5);
}

void PR_RunError(const char *fmt, ...)
{
	puts(fmt);
	longjmp(failure, 1);
}

const char *PR_GetString(int id)
{
	if (id == 1001) return "W_FireAxe";
	if (id == 1002) return "FireBullets";
	printf("lookup %d\n", id);
	return id == 42 ? "echo %s\n" : "local\n";
}

void Cbuf_AddText(const char *text) { printf("local %s", text); }
#ifdef H2W
#ifdef PR_EXEC_LIVE
static byte opcode;
static sizebuf_t *pending;
void *SZ_GetSpace(sizebuf_t *msg, int length)
{
	assert(!pending && msg == &host_client->netchan.message && length == 1);
	pending = msg;
	printf("byte %td ", host_client - svs.clients);
	return &opcode;
}
void SZ_Write(sizebuf_t *msg, const void *data, int length)
{
	assert(msg == pending && msg == &host_client->netchan.message);
	assert(length == (int)strlen(data) + 1);
	printf("%d\nstring %s", opcode, (const char *)data);
	pending = NULL;
}
#else
void MSG_WriteByte(sizebuf_t *msg, int code)
{
	assert(msg == &host_client->netchan.message);
	printf("byte %td %d\n", host_client - svs.clients, code);
}
void MSG_WriteString(sizebuf_t *msg, const char *text)
{
	assert(msg == &host_client->netchan.message);
	printf("string %s", text);
}
#endif
#else
void Host_ClientCommands(const char *fmt, ...)
{
	va_list args;
	assert(!strcmp(fmt, "%s"));
	va_start(args, fmt);
	printf("client %td %s", host_client - svs.clients, va_arg(args, const char *));
	va_end(args);
}
#endif

static void command(int n)
{
	G_INT(OFS_PARM0) = n * pr_edict_size;
	G_INT(OFS_PARM1) = 42;
	if (!setjmp(failure)) PF_stuffcmd();
	assert(host_client == &svs.clients[2]);
	snapshot();
}

#ifndef H2W
static float movement;
float Cvar_VariableValue(const char *name) { puts(name); return movement; }
void SV_MoveToGoal(void) { puts("classic"); G_FLOAT(OFS_RETURN) = -1; }
int SV_PursueGoal(edict_t *ent, edict_t *enemy, float dist, int visible, const float *destination)
{
	assert(ent == EDICT_NUM(1) && G_FLOAT(OFS_RETURN) == 0);
	printf("pursue %d %a %d %d\n", NUM_FOR_EDICT(enemy), dist, visible, !!destination);
	if (destination) dump("destination", destination, 3);
	self = 0;
	pr_xfunction = &nested;
	return 1;
}

#ifdef VM_CALLBACKS
static int cancel_touch;
int Move_TryMoveToGoal(void)
{
	SV_MoveToGoal();
	if (cancel_touch) {
		self = 0;
		pr_xfunction = &nested;
		G_FLOAT(OFS_RETURN) = 47;
		return 1;
	}
	return 0;
}

int Move_TryPursueGoal(edict_t *ent, edict_t *enemy, float dist, int visible,
		       const float *destination, int *result)
{
	int moved = SV_PursueGoal(ent, enemy, dist, visible, destination);
	if (cancel_touch) {
		G_FLOAT(OFS_RETURN) = 47;
		return 1;
	}
	*result = moved;
	return 0;
}
#endif

static void goal(int argc, int flags, int enemy, int goal, int target, float dist)
{
	edict_t *ent = EDICT_NUM(1);
	ent->v.flags = flags;
	ent->v.enemy = enemy;
	ent->v.goalentity = goal;
	pr_argc = argc;
	G_FLOAT(OFS_RETURN) = 23;
	G_FLOAT(OFS_PARM0) = dist;
	G_INT(OFS_PARM1) = target;
#ifdef VM_CALLBACKS
	int status = PF_TryMoveToGoal();
	assert(status == cancel_touch);
	printf("callback %d\n", status);
	if (status) {
		/* A cancelled touch retains the failing frame and its return word. */
		assert(self == 0 && pr_xfunction == &nested && G_FLOAT(OFS_RETURN) == 47);
		self = pr_edict_size;
		pr_xfunction = &caller;
	}
#else
	PF_movetogoal();
#endif
	snapshot();
}

static void goals(void)
{
	int e = 2 * pr_edict_size;
	int invalid[] = { 0, -1, e + 1, sv.num_edicts * pr_edict_size };
	EDICT_NUM(1)->v.movetype = MOVETYPE_STEP;
	EDICT_NUM(2)->free = false;
	goal(2, FL_ONGROUND, e, e, e, 12); /* cvar disabled */
	movement = 1;
	goal(1, FL_ONGROUND, e, e, e, 12);
	goal(2, FL_ONGROUND, e, e, e, 12);
	goal(2, FL_ONGROUND, e, e, 0, 12);
	goal(2, FL_ONGROUND, e, e, e, 0);
	goal(2, FL_ONGROUND, e, e, e * 2, 12);
	goal(2, FL_ONGROUND, e, e * 2, e, 12);
	goal(2, FL_ONGROUND | FL_PARTIALGROUND, e, e, e, 12);
	goal(2, FL_ONGROUND | FL_FLY, e, e, e, 12);
	goal(3, FL_FLY, e, e, e, 12);
#ifdef VM_CALLBACKS
	cancel_touch = 1;
	goal(1, FL_ONGROUND, e, e, e, 12);
	goal(3, FL_FLY, e, e, e, 12);
	cancel_touch = 0;
#endif
	goal(3, FL_FLY, e, e, 0, 12);
	goal(3, FL_FLY | FL_SWIM, e, e, e, 12);
	for (size_t i = 0; i < sizeof(invalid) / sizeof(int); ++i)
		goal(2, FL_ONGROUND, invalid[i], invalid[i], 0, 12);
	EDICT_NUM(2)->free = true;
	goal(2, FL_ONGROUND, e, e, e, 12);
}
#endif

int main(void)
{
#ifndef H2W
	static client_t clients[MAX_CLIENTS];
	svs.clients = clients;
	svs.maxclients = 6;
#endif
	sv.edicts = &actors[0].ent;
	sv_max_edicts = sv.num_edicts = MAX_CLIENTS + 2;
	pr_edict_size = sizeof(actors[0]);
	sv_globals.self = &self;
	self = pr_edict_size;
	pr_xfunction = &caller;
#ifndef H2W
	{
		dprograms_t image = {0};
		vec3_t up = {0, 0, 1}, right = {0, -1, 0};
		trace_t miss = { .fraction = 1 }, swing = miss;
		sv_globals.v_up = &up;
		sv_globals.v_right = &right;
		G_VECTOR(OFS_PARM0)[2] = G_VECTOR(OFS_PARM1)[2] = 40;
		G_VECTOR(OFS_PARM1)[0] = 64;
		EDICT_NUM(2)->v.flags = FL_MONSTER;
		EDICT_NUM(2)->v.takedamage = DAMAGE_YES;
		progs = &image;
		quake = true;
		caller.s_name = 1001;
		PF_AxeSweep(&swing, 0, EDICT_NUM(1));
		assert(!rays); /* regular Quake */
		pr_qplayer_image = progs;
		caller.s_name = 1002;
		PF_AxeSweep(&swing, 0, EDICT_NUM(1));
		assert(!rays);
		caller.s_name = 1001;
		spider_x = 40;
		spider_y = 18;
		PF_AxeSweep(&swing, 0, EDICT_NUM(1));
		assert(swing.ent == EDICT_NUM(2) && rays == 2);
		PF_AxeSweep(&swing, 0, EDICT_NUM(1));
		assert(rays == 2); /* direct hit wins */
		swing = miss;
		blocked = 1;
		PF_AxeSweep(&swing, 0, EDICT_NUM(1));
		assert(swing.fraction == 1 && !swing.ent);
		blocked = 0;
		spider_x = 80;
		PF_AxeSweep(&swing, 0, EDICT_NUM(1));
		assert(swing.fraction == 1);
		spider_x = 12;
		spider_y = 0;
		PF_AxeSweep(&swing, 0, EDICT_NUM(1));
		assert(swing.ent == EDICT_NUM(2));
		EDICT_NUM(2)->v.flags = EDICT_NUM(2)->v.takedamage = 0;
		sv_globals.v_up = sv_globals.v_right = NULL;
		progs = pr_qplayer_image = NULL;
		caller.s_name = 0;
		quake = false;
	}
#endif
	traces();
	checks();
	host_client = &svs.clients[2];
	command(0);
	command(1);
	command(SV_MAXCLIENTS);
	command(SV_MAXCLIENTS + 1);
	G_INT(OFS_PARM0) = -23;
	PF_localcmd();
	snapshot();
#ifndef H2W
	goals();
#endif
	return 0;
}
