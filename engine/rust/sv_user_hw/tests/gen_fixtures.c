/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * The C audit and production replay run the same packet scripts separately.
 * Record what game code sees; movement, contacts and area nodes are real.
 */
#include "quakedef.h"
#include <stdarg.h>
#include <time.h>
#include "record.h"

extern void SV_ReplayCommands (client_t *, const usercmd_t *, const usercmd_t *, const usercmd_t *);
#ifdef REPLAY
#define IMPLEMENTATION "Rust"
extern cvar_t cl_rollspeed, cl_rollangle;
#else
#define IMPLEMENTATION "C"
extern void c_SetRoll (float, float);
#endif

server_t sv;
#ifndef REPLAY
areanode_t sv_areanodes[AREA_NODES];
#endif
client_t *host_client;
edict_t *sv_player;
sv_globals_t sv_globals;
double realtime, host_frametime;
int net_drop;
func_t SpectatorThink;

static client_t clients[2];
static edict_t edicts[MAX_EDICTS];
static qmodel_t world, brush;
static mplane_t floor_plane = { .normal = {0, 0, 1}, .type = 2 };
static mclipnode_t floor_node = {0, {CONTENTS_EMPTY, CONTENTS_SOLID}};
static globalvars_v015_t qc;
static const char *phase;
static int recording, cursor, packets, mutate;

enum { PRE = 1, THINK, LINK, PLAYER_TOUCH, PLATFORM_TOUCH, POST, MISSILES, SPEC, END,
       REBOUND_PRE, REBOUND_POST, PLATFORM = MAX_EDICTS - 1 };

void Sys_Error (const char *fmt, ...)
{
	va_list args;
	fprintf (stderr, "%s (%s, event %d): ", phase, IMPLEMENTATION, cursor);
	va_start (args, fmt);
	vfprintf (stderr, fmt, args);
	va_end (args);
	fputc ('\n', stderr);
	exit (1);
}
#define CHECK(expr) do { if (!(expr)) Sys_Error ("%s", #expr); } while (0)

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	Sys_Error ("unexpected console output (%u): %s", flags, fmt);
}

edict_t *EDICT_NUM (int n)
{
	CHECK (n >= 0 && n < MAX_EDICTS);
	return &edicts[n];
}

int NUM_FOR_EDICT (edict_t *ent)
{
	return ent - edicts;
}

/* The two padding regions in usercmd_t need not survive a struct copy. */
static int same_cmd (const usercmd_t *a, const usercmd_t *b)
{
	return a->msec == b->msec && !memcmp (a->angles, b->angles, sizeof (a->angles)) &&
	       a->forwardmove == b->forwardmove && a->sidemove == b->sidemove &&
	       a->upmove == b->upmove && a->buttons == b->buttons &&
	       a->impulse == b->impulse && a->light_level == b->light_level;
}

static void append_cmd (const usercmd_t *cmd)
{
	APPEND (cmd->msec);
	APPEND (cmd->angles);
	APPEND (cmd->forwardmove);
	APPEND (cmd->sidemove);
	APPEND (cmd->upmove);
	APPEND (cmd->buttons);
	APPEND (cmd->impulse);
	APPEND (cmd->light_level);
}

/* Check the player and VM state at each callback, not only after the last
 * substep. END observes the lastcmd update after post-think and missiles. */
static struct event {
	int op;
	float time, dt, impulse;
	double frame;
	uint64_t prefix;
} events[512];

static void record (int op)
{
	if (!recording)
		return;
	CHECK (cursor < (int)(sizeof (events) / sizeof (events[0])));
	APPEND (op);
	APPEND (qc.self);
	APPEND (qc.other);
	APPEND (net_drop);
	APPEND (host_client->oldbuttons);
	APPEND (qc.time);
	APPEND (qc.frametime);
	APPEND (host_client->waterjumptime);
	APPEND (host_frametime);
	APPEND (sv_player->v);
	append_cmd (&host_client->lastcmd);
	append_cmd (&pmove.cmd);
	events[cursor++] = (struct event){op, qc.time, qc.frametime, sv_player->v.impulse,
	                                  host_frametime, digest};
}

void PR_ExecuteProgram (func_t function, const char *name)
{
	if (!recording)
		return;
	record (function);
	switch (function) {
	case PRE:
		if (mutate) {
			/* The next substep and final post-think must follow the new
			 * bindings, not the original pointers or function numbers. */
			static func_t pre = REBOUND_PRE, post = REBOUND_POST;
			sv_globals.PlayerPreThink = &pre;
			sv_globals.PlayerPostThink = &post;
		}
		/* fall through */
	case REBOUND_PRE:
		CHECK (!strcmp (name, "PlayerPreThink"));
		sv_player->v.impulse = 0; /* consumed by game code */
		if (mutate) {
			sv_player->v.hull = HULL_CROUCH;
			sv_player->v.gravity = 0.25f;
			sv_player->v.velocity[1] += 17;
		}
		break;
	case POST:
	case REBOUND_POST: CHECK (!strcmp (name, "PlayerPostThink")); break;
	case SPEC: CHECK (!strcmp (name, "SpectatorThink")); break;
	case PLAYER_TOUCH:
		if (mutate) {
			edicts[PLATFORM].v.touch = 0;
			/* Subsequent recovered/split commands must rebuild the list. */
			edicts[PLATFORM].v.owner = EDICT_TO_PROG (sv_player);
		}
		/* fall through */
	case PLATFORM_TOUCH: CHECK (!strcmp (name, "touch")); break;
	default: Sys_Error ("unexpected program %d", function);
	}
}

qboolean SV_RunThink (edict_t *ent)
{
	CHECK (ent == sv_player);
	record (THINK);
	if (mutate)
		host_client->maxspeed = 125;
	return true;
}

void SV_LinkEdict (edict_t *ent, qboolean triggers)
{
	CHECK (ent == sv_player && triggers);
	record (LINK);
}

void SV_RunNewmis (void)
{
	record (MISSILES);
}

static void select_client (int n)
{
	host_client = &clients[n];
	sv_player = host_client->edict;
}

static void leaf (areanode_t *node)
{
	node->axis = -1;
	ClearLink (&node->solid_edicts);
	ClearLink (&node->trigger_edicts);
}

static void split (int n, int axis, float dist, int high, int low)
{
	areanode_t *node = &sv_areanodes[n];
	node->axis = axis;
	node->dist = dist;
	leaf (node->children[0] = &sv_areanodes[high]);
	leaf (node->children[1] = &sv_areanodes[low]);
}

static void setup (void)
{
	cursor = mutate = packets = 0;
	begin_record ();
	memset (&pmove, 0, sizeof pmove);
	movevars = (movevars_t){800, 100, 320, 500, 10, 0.7f, 9, 6, 1, 1};
	onground = -1; waterlevel = 2; watertype = CONTENTS_SLIME;
	qc = (globalvars_v015_t){.time = -1, .frametime = -2, .self = -3, .other = -4,
	                          .PlayerPreThink = PRE, .PlayerPostThink = POST};
	sv_globals.PlayerPreThink = &qc.PlayerPreThink;
	sv_globals.PlayerPostThink = &qc.PlayerPostThink;
	SpectatorThink = SPEC;
	host_frametime = -5;
	realtime = 130.25;
	sv.time = 70.123456;
	for (int i = 0; i < 2; i++) {
		edict_t *p = &edicts[i + 1];
		clients[i].edict = p;
		clients[i].spectator = 0;
		clients[i].waterjumptime = 0;
		clients[i].maxspeed = 290;
		clients[i].oldbuttons = 1;
		clients[i].lastcmd = (usercmd_t){.msec = 7, .forwardmove = 32, .impulse = 13};
		p->v = (entvars_t){.health = 100, .hasted = 1, .gravity = 0.8f, .movetype = MOVETYPE_WALK,
			.flags = 16, .flags2 = 32, .mins = {-15, -14, -3}, .origin = {-1, -2, 3.125f},
			.velocity = {32, 210, 0}, .touch = PLAYER_TOUCH};
	}
	select_client (0);
	leaf (sv_areanodes);
}

static void platform (void)
{
	edict_t *p = &edicts[PLATFORM];
	p->v = (entvars_t){.solid = SOLID_BBOX, .touch = PLATFORM_TOUCH,
		.mins = {-128, -128, 0}, .maxs = {128, 128, 8},
		.absmin = {-128, -128, 0}, .absmax = {128, 128, 8}};
	split (0, 0, -192, 1, 2);
	InsertLinkBefore (&p->area, &sv_areanodes[1].solid_edicts);
	sv_player->v.origin[2] += 8;
}

static void packet (int drop, usercmd_t cmd)
{
	const usercmd_t oldest = {.msec = 11, .angles = {0, 90, 0}, .sidemove = 52, .impulse = 17};
	const usercmd_t oldcmd = {.msec = 19, .angles = {-5, 45, 1}, .forwardmove = -80, .impulse = 18};
	net_drop = drop;
	SV_ReplayCommands (host_client, &oldest, &oldcmd, &cmd);
	record (END);
	if (!recording)
		return;
	cmd.buttons = 0;
	CHECK (same_cmd (&cmd, &host_client->lastcmd));
	CHECK (net_drop == (drop > 2 && drop < 20 ? 2 : drop));
	packets++;
}

static int count (int op)
{
	int n = 0;
	for (int i = 0; i < cursor; i++)
		n += events[i].op == op;
	return n;
}

static const usercmd_t input = {.msec = 50, .angles = {21, 67, 4}, .forwardmove = 220,
	.sidemove = -180, .upmove = 8, .buttons = 5, .impulse = 31, .light_level = 123};
static int msec, drops;

static void recovery (void)
{
	usercmd_t cmd = input;
	cmd.msec = msec;
	packet (drops, cmd);
	int parts = 1, part = msec;
	while (part > 50) { parts *= 2; part /= 2; }
	int recover = drops > 0 && drops < 20 ? drops : 0;
	CHECK (count (PRE) == recover + parts && count (POST) == 1 && count (MISSILES) == 1);
	int step = 0;
	for (int i = 0; i < cursor; i++) {
		struct event *e = &events[i];
		if (e->op != PRE)
			continue;
		int left = recover - step++;
		int dt = left > 2 ? 7 : left == 2 ? 11 : left == 1 ? 19 : part;
		int impulse = left > 2 ? 13 : left == 2 ? 17 : left == 1 ? 18 : left == 0 ? 31 : 0;
		CHECK (e->frame == dt * 0.001 && e->dt == (float)e->frame);
		CHECK (e->time == (float)sv.time && e->impulse == impulse);
	}
}

static entvars_t *link_box (int node, int index, float solid, float x, float y, float z)
{
	edict_t *p = &edicts[index];
	p->v = (entvars_t){.solid = solid, .origin = {x, y, z}, .angles = {3, index, -9},
		.mins = {-1, -2, -3}, .maxs = {4, 5, 6},
		.absmin = {x - 1, y - 2, z - 3}, .absmax = {x + 4, y + 5, z + 6}};
	InsertLinkBefore (&p->area, &sv_areanodes[node].solid_edicts);
	return &p->v;
}

/* MOVETYPE_NONE stops PlayerMove after setup, before any traces. */
static void area_order (void)
{
	sv_player->v.movetype = MOVETYPE_NONE;
	sv_player->v.origin[2] = 3; /* pmove.origin = (0,0,0) */
	split (0, 0, 0, 5, 1);
	split (5, 1, 32, 9, 7);
	sv_player->v.solid = SOLID_SLIDEBOX;
	InsertLinkBefore (&sv_player->area, &sv_areanodes[0].solid_edicts);
	link_box (0, 10, SOLID_BBOX, 0, 0, 0)->owner = EDICT_TO_PROG (sv_player);
	link_box (0, 31, SOLID_SLIDEBOX, 0, -261, 0)->owner = EDICT_TO_PROG (&edicts[2]);
	link_box (0, 11, SOLID_TRIGGER, 0, 0, 0);
	link_box (0, 12, SOLID_NOT, 0, 0, 0);
	link_box (0, 13, SOLID_BBOX + 0.5f, 0, 0, 0);
	link_box (0, 14, SOLID_BBOX, 0, -262, 0);
	link_box (0, 15, SOLID_BBOX, 0, 0, 260);
	link_box (0, 23, SOLID_BSP, 0, 0, 259)->modelindex = 7.75f;
	sv.models[7] = &brush;
	link_box (5, 17, SOLID_BBOX, 257, 32, 0);
	link_box (5, 18, SOLID_BBOX, 258, 32, 0);
	link_box (9, 41, SOLID_SLIDEBOX, 60, 90, 0);
	link_box (7, 20, SOLID_BBOX, 48, -8, 0);
	link_box (1, 19, SOLID_BBOX, -64, 4, 0);
	pmove.physents[1].model = &brush;
	pmove.physents[2].mins[0] = 123;
	packet (0, input);
	const int order[] = {0, 31, 23, 17, 41, 20, 19};
	CHECK (pmove.numphysent == (int)(sizeof order / sizeof order[0]));
	for (int i = 0; i < pmove.numphysent; i++)
		CHECK (pmove.physents[i].info == order[i]);
	CHECK (pmove.physents[0].model == &world && !pmove.physents[1].model);
	CHECK (pmove.physents[2].model == &brush && pmove.physents[2].mins[0] == 123);

	/* Keep stale links in the excluded branch to distinguish strict split
	 * tests from the inclusive entity overlap comparisons above. */
	sv_areanodes[0].dist = 256;
	packet (0, input);
	CHECK (pmove.numphysent == 4 && pmove.physents[3].info == 19);
	sv_areanodes[0].dist = -256;
	packet (0, input);
	CHECK (pmove.numphysent == 6 && pmove.physents[5].info == 20);
}

static void area_limit (void)
{
	sv_player->v.movetype = MOVETYPE_NONE;
	split (0, 0, 0, 4, 2);
	link_box (0, 3, SOLID_BBOX, 0, 0, 0);
	for (int i = 0; i < MAX_PHYSENTS; i++)
		link_box (4, 100 + i, SOLID_BBOX, 32, i, 0);
	link_box (2, 4, SOLID_BBOX, -32, 0, 0);
	packet (0, input);
	CHECK (pmove.numphysent == MAX_PHYSENTS && pmove.physents[1].info == 3);
	for (int i = 2; i < MAX_PHYSENTS; i++)
		CHECK (pmove.physents[i].info == 100 + i - 2);
}

static void contacts (void)
{
	platform ();
	usercmd_t cmd = input;
	cmd.msec = 101;
	packet (3, cmd);
	CHECK (count (PLAYER_TOUCH) > count (LINK) && count (PLATFORM_TOUCH) == 1);
	CHECK (sv_player->v.groundentity == EDICT_TO_PROG (&edicts[PLATFORM]));
	packet (0, cmd);
	CHECK (count (PLATFORM_TOUCH) == 2);
}

static void changed_by_qc (void)
{
	platform ();
	mutate = 1;
	sv_player->v.fixangle = 1;
	sv_player->v.v_angle[YAW] = -24;
	sv_player->v.playerclass = CLASS_DWARF;
	packet (1, (usercmd_t){.msec = 51, .forwardmove = 120});
	CHECK (count (PRE) == 1 && count (REBOUND_PRE) == 2 && count (REBOUND_POST) == 1);
	CHECK (pmove.crouched && ((int)sv_player->v.flags2 & FL2_CROUCHED));
	CHECK (count (PLAYER_TOUCH) && !count (PLATFORM_TOUCH));
	CHECK (pmove.numphysent == 1);
}

static void spectator (void)
{
	host_client->spectator = 1;
	packet (3, input);
	CHECK (cursor == 2 && events[0].op == SPEC && qc.frametime == -2);
	SpectatorThink = 0;
	packet (1, input);
	CHECK (cursor == 3 && events[2].op == END && host_frametime == 0.05);
}

static void timers (void)
{
	usercmd_t cmd = {.msec = 25, .forwardmove = 400, .buttons = 2};
	sv_player->v.origin[2] = 55;
	sv_player->v.velocity[2] = 250;
	host_client->waterjumptime = 0.5f;
	packet (0, cmd);
	CHECK (clients[0].waterjumptime == 0.475f);
	select_client (1);
	sv_player->v.origin[2] = 75;
	VectorClear (sv_player->v.velocity);
	sv_player->v.teleport_time = sv.time + 0.125;
	packet (0, cmd);
	CHECK (pmove.teleport_time > realtime && !sv_player->v.velocity[0]);
	CHECK (!pmove.waterjumptime && !clients[1].waterjumptime);
	sv.time += 0.25;
	realtime += 0.25;
	packet (0, cmd);
	CHECK (pmove.teleport_time < realtime && sv_player->v.velocity[0] > 0);
	select_client (0);
	packet (0, cmd);
	CHECK (pmove.waterjumptime == 0.475f - 0.025f);
}
static void buttons (void)
{
	for (int bits = 7; bits >= 0; bits--) {
		packet (0, (usercmd_t){.msec = 14, .buttons = bits});
		CHECK (sv_player->v.button0 == !!(bits & 1));
		CHECK (sv_player->v.button2 == !!(bits & 2));
		CHECK (sv_player->v.flags2 == 32 + ((bits & 4) ? FL2_CROUCHED : 0));
	}
}

/* Turning 180 degrees reverses the roll sign for the same world velocity.
 * A fixed view must still bank, but about the original facing. */
static void turning (void)
{
	for (int fixed = 0; fixed <= 1; fixed++) {
		sv_player->v.fixangle = fixed;
		VectorClear (sv_player->v.angles);
		sv_player->v.angles[YAW] = 180;
		VectorClear (sv_player->v.velocity);
		sv_player->v.velocity[1] = 210;
		packet (0, (usercmd_t){.msec = 14, .angles = {21, 0, 0}});
		CHECK (sv_player->v.angles[PITCH] == (fixed ? 0 : -7));
		CHECK (sv_player->v.angles[YAW] == (fixed ? 180 : 0));
		CHECK (sv_player->v.angles[ROLL] == (fixed ? 10 : -10));
	}
}

static void dead_player (void)
{
	sv_player->v.health = 0;
	sv_player->v.flags2 = FL2_CROUCHED;
	sv_player->v.angles[ROLL] = 7;
	packet (1, (usercmd_t){.msec = 34, .buttons = 2, .angles = {30, 145, 0}});
	CHECK (pmove.dead && sv_player->v.angles[ROLL] == 7 && !sv_player->v.flags2);
}

static void scenario (const char *name, void (*run)(void))
{
	phase = name;
	setup ();
	run ();
	APPEND (movevars);
	APPEND (onground);
	APPEND (waterlevel);
	APPEND (watertype);
	append_bytes (&pmove, offsetof (playermove_t, numphysent));
	APPEND (pmove.numphysent);
	for (int i = 0; i < MAX_PHYSENTS; i++) {
		const physent_t *p = &pmove.physents[i];
		CHECK (!p->model || p->model == &world || p->model == &brush);
		int model = !p->model ? 0 : p->model == &world ? 1 : 2;
		APPEND (p->origin);
		APPEND (model);
		APPEND (p->mins);
		APPEND (p->maxs);
		APPEND (p->angles);
		APPEND (p->info);
	}
	append_cmd (&pmove.cmd);
	APPEND (pmove.numtouch);
	APPEND (pmove.touchindex);
	printf ("%s %d %d %016" PRIx64, name, packets, cursor, digest);
	if (run == recovery)
		printf (" %d %d", msec, drops);
	putchar ('\n');
}

/* The Rust test interleaves batches, timing only the walk in each process. */
enum { TICKS = 64, PASSES = 256 };
static usercmd_t tape[TICKS];
static void walk (void)
{
	for (int i = 0; i < TICKS; i++) {
		packet (i % 17 == 0 ? 3 : 0, tape[i]);
		realtime += 0.014;
		sv.time += 0.014;
	}
}

static double measure (void)
{
	clock_t start = clock ();
	for (int i = 0; i < PASSES; i++) {
		setup ();
		walk ();
	}
	return (double)(clock () - start) / CLOCKS_PER_SEC;
}

#ifdef REPLAY
/* Give Rust the actual callback order, elapsed command time and impulses
 * across the entire byte range, not just the boundary vectors. */
static void probe (void)
{
	phase = "subdivision";
	for (int ms = 0; ms <= 255; ms++) {
		setup ();
		usercmd_t cmd = input;
		cmd.msec = ms;
		packet (0, cmd);
		for (int i = 0; i < cursor; i++) {
			const struct event *e = &events[i];
			printf ("%d", e->op);
			if (e->op == PRE)
				printf (":%d:%d", (int)lround (e->frame * 1000), (int)e->impulse);
			putchar (i + 1 == cursor ? '\n' : ' ');
		}
	}
}
#endif

#ifdef VM_CALLBACKS
#include "sv_main_hw/tests/vm_fault.h"
extern int SV_TryReplayCommands (client_t *, const usercmd_t *, const usercmd_t *, const usercmd_t *);

int PR_TryExecuteProgram (func_t fn, const char *name)
{
	PR_ExecuteProgram (fn, name);
	return fault_at (fn == PLAYER_TOUCH ? "player touch" : fn == PLATFORM_TOUCH ? "platform touch" : name, cursor);
}

int World_TryLinkEdict (edict_t *ent, qboolean triggers)
{
	SV_LinkEdict (ent, triggers);
	return fault_at ("SV_LinkEdict", cursor);
}

int Phys_TryRunThink (edict_t *ent, qboolean *alive)
{
	qboolean result = SV_RunThink (ent);
	if (fault_at ("SV_RunThink", cursor))
		return 1;
	*alive = result;
	return 0;
}

int Phys_TryRunNewmis (void)
{
	SV_RunNewmis ();
	return fault_at ("SV_RunNewmis", cursor);
}

#endif

#if !defined(REPLAY) || defined(VM_CALLBACKS)
static void check_failures (void)
{
	static const char *const faults[] = { "PlayerPreThink", "SV_RunThink", "SV_LinkEdict",
		"player touch", "platform touch", "PlayerPostThink", "SV_RunNewmis", "SpectatorThink" };
#ifndef REPLAY
	static const int stop[] = { PRE, THINK, LINK, PLAYER_TOUCH, PLATFORM_TOUCH, POST, MISSILES, SPEC };
#endif
	usercmd_t cmd = input;
	cmd.msec = 101;
	for (size_t i = 0; i < sizeof faults / sizeof faults[0]; i++) {
		phase = faults[i];
		setup ();
		platform ();
		host_client->spectator = i == 7;
		net_drop = 3;
#ifdef REPLAY
		usercmd_t last = host_client->lastcmd;
		fault_target = faults[i];
		int status = SV_TryReplayCommands (host_client, &input, &input, &cmd);
		CHECK (same_cmd (&last, &host_client->lastcmd));
		check_cancelled (status, cursor);
#else
		/* Freeze exactly the prefix through the first cancelled callback.
		 * The original C runs to completion; no error path is invented. */
		SV_ReplayCommands (host_client, &input, &input, &cmd);
		int first = 0;
		while (first < cursor && events[first].op != stop[i])
			first++;
		CHECK (first < cursor);
		cursor = first + 1;
#endif
		printf ("fault %zu %d %016" PRIx64 " %s\n", i, cursor, events[cursor-1].prefix, phase);
	}
}
#endif

int main (int argc, char **argv)
{
	const int times[] = {0, 1, 49, 50, 51, 100, 101, 120, 255};
	const int losses[] = {-1, 0, 1, 2, 3, 19, 20, 21};
	phase = "init";
	Pmove_Init ();
#ifdef REPLAY
	cl_rollspeed.value = 170;
	cl_rollangle.value = 2.5f;
#else
	c_SetRoll (170, 2.5f);
#endif
	sv.edicts = edicts;
	sv.num_edicts = MAX_EDICTS;
	sv.worldmodel = &world;
	world.hulls[0] = world.hulls[1] = world.hulls[3] =
		(hull_t){.planes = &floor_plane, .clipnodes = &floor_node};
	sv_globals.self = &qc.self;
	sv_globals.other = &qc.other;
	sv_globals.time = &qc.time;
	sv_globals.frametime = &qc.frametime;
	for (int i = 0; i < TICKS; i++) {
		tape[i] = input;
		tape[i].msec = i % 13 == 0 ? 51 : 14;
		tape[i].angles[YAW] = (i * 7) % 360;
		tape[i].impulse = 0;
	}
	CHECK (argc == 2);
	if (!strcmp (argv[1], "--batch")) {
		printf ("%.9f\n", measure ());
		return 0;
	}
	recording = 1;
#ifdef REPLAY
	if (!strcmp (argv[1], "--probe")) {
		probe ();
		return 0;
	}
#endif
	CHECK (!strcmp (argv[1], "--replay"));
	for (size_t i = 0; i < sizeof (times) / sizeof (times[0]); i++) {
		msec = times[i];
		for (size_t j = 0; j < sizeof (losses) / sizeof (losses[0]); j++) {
			drops = losses[j];
			scenario ("recovery", recovery);
		}
	}
	scenario ("area_order", area_order);
	scenario ("area_limit", area_limit);
	scenario ("contacts", contacts);
	scenario ("buttons", buttons);
	scenario ("changed_by_qc", changed_by_qc);
	scenario ("spectator", spectator);
	scenario ("timers", timers);
	scenario ("turning", turning);
	scenario ("dead_player", dead_player);
	scenario ("walk", walk);
#if !defined(REPLAY) || defined(VM_CALLBACKS)
	check_failures ();
#endif
	return 0;
}
