/* SPDX-License-Identifier: GPL-2.0-or-later
 * One target at a time, using live cvars, command layout and SV_Move ABI.
 * The original and production replay both use the shipping AngleVectors.
 */
#include "quakedef.h"
#include <time.h>
#include <inttypes.h>
#ifdef TEST_AOT
#undef USE_AOT_FRICTION
#define USE_AOT_FRICTION 1
#endif
#ifdef ORIGINAL_STORAGE
#include "storage.h"
#else
extern cvar_t cl_rollspeed, cl_rollangle, sv_idealpitchscale;
extern cvar_t sv_maxspeed, sv_accelerate, sv_edgefriction, sv_altnoclip;
const int sv_aot_friction = USE_AOT_FRICTION;
#endif

server_t sv;
static edict_t player;
static client_t client;
client_t *host_client = &client;
static dprograms_t program;
dprograms_t *progs = &program;
cvar_t sv_stopspeed, sv_friction;
double host_frametime;
#ifndef SERVERONLY
client_state_t cl;
cvar_t cl_rollspeed = {"cl_rollspeed", "200", CVAR_NONE};
cvar_t cl_rollangle = {"cl_rollangle", "2.0", CVAR_ARCHIVE};
#ifndef ORIGINAL_STORAGE
void V_ResetPitchDrift (void)
{
	cl.nodrift = false;
	cl.driftmove = 0;
}
#endif
#endif

typedef struct {
	vec3_t start, end, angles, velocity;
	float hull;
} query_t;

typedef struct {
	query_t queries[7];
	int count;
#ifndef SERVERONLY
	int nodrift;
	float driftmove;
#endif
} log_t;

static log_t events;
static int terrain, edge, recording = 1, cases;

__attribute__((noinline)) trace_t SV_Move (vec3_t start, vec3_t mins, vec3_t maxs,
					vec3_t end, int type, edict_t *pass)
{
	trace_t hit = {0};
	int i = events.count;
	if (recording)
	{
		if (i >= 7 || pass != &player || type != 1 || mins != vec3_origin || maxs != vec3_origin)
		{
			fprintf (stderr, "bad SV_Move call, case %d\n", cases);
			exit (1);
		}
		query_t *q = &events.queries[events.count++];
		VectorCopy (start, q->start);
		VectorCopy (end, q->end);
		VectorCopy (pass->v.angles, q->angles);
		VectorCopy (pass->v.velocity, q->velocity);
		q->hull = pass->v.hull;
	}
	hit.fraction = 0.5f;
	if (start[2] - end[2] < 100)
		hit.fraction = edge ? 1.0f : 0.25f;
	else switch (terrain)
	{
	case 1: hit.allsolid = i == 2; break;
	case 2: if (i == 4) hit.fraction = 1; break;
	case 3: hit.fraction += i * 0.0625f; break;
	case 4: hit.fraction -= (i / 2) * 0.0625f; break;
	case 5: if (i) hit.fraction -= 0.0625f; break;
	case 6: if (i == 1) hit.fraction += 0.0625f; break;
	case 7: hit.fraction += i * 0.005f; break;
	}
	return hit;
}

static void run (void)
{
	memset (&events, 0, sizeof(events));
#ifndef SERVERONLY
	cl.nodrift = true;
	cl.driftmove = 4.25f;
#endif
	SV_SetIdealPitch ();
	SV_ClientThink ();
#ifndef SERVERONLY
	events.nodrift = cl.nodrift;
	events.driftmove = cl.driftmove;
#endif
}

/* All storage is zeroed before use. The edict has no live links here;
 * record its complete representation, including any unintended writes. */
#define SEED UINT64_C(14695981039346656037)
static uint64_t state = SEED, calls = SEED;
static int queries;

static uint64_t fold (uint64_t hash, const void *data, size_t length)
{
	const unsigned char *p = data;
	while (length--)
		hash = (hash ^ *p++) * UINT64_C(1099511628211);
	return hash;
}

static void emit (const char *kind)
{
	printf ("%s %d %d %016" PRIx64 " %016" PRIx64 "\n",
		kind, cases, queries, state, calls);
	state = calls = SEED;
	queries = 0;
}

static void check (void)
{
	usercmd_t input;
	memcpy (&input, &client.cmd, sizeof(input));
	run ();
	if (memcmp (&input, &client.cmd, sizeof(input)))
	{
		fprintf (stderr, "case %d modified input\n", cases);
		exit (1);
	}
	state = fold (state, &player, sizeof(player));
	calls = fold (calls, &events, sizeof(events));
	queries += events.count;
	cases++;
}

static void directed (void)
{
	check ();
	emit ("edge");
}

static void reset (void)
{
	memset (&player, 0, sizeof(player));
	sv_player = client.edict = &player;
	program.crc = PROGS_V112_CRC;
	host_frametime = 1.0 / 72.0;
	sv.time = 1;
	sv_maxspeed.value = 640;
	sv_accelerate.value = 10;
	sv_friction.value = 4;
	sv_stopspeed.value = 100;
	sv_edgefriction.value = 2;
	sv_altnoclip.integer = 1;
	sv_idealpitchscale.value = 0.8f;
	cl_rollspeed.value = 200;
	cl_rollangle.value = 2;
	player.v.health = 100;
	player.v.movetype = MOVETYPE_WALK;
	player.v.flags = FL_ONGROUND;
	player.v.hull = 3;
	player.v.friction = 0.75f;
	player.v.idealpitch = -13;
	player.v.view_ofs[2] = 24;
	player.v.mins[2] = -24;
	player.v.origin[2] = 120.125f;
	player.v.angles[YAW] = 33.3f;
	player.v.v_angle[PITCH] = -24.5f;
	player.v.v_angle[YAW] = 63.125f;
	player.v.v_angle[ROLL] = -8.75f;
	player.v.punchangle[0] = 12.25f;
	player.v.punchangle[1] = -3.5f;
	player.v.movedir[0] = -114;
	player.v.movedir[1] = 12;
	player.v.velocity[0] = -120;
	player.v.velocity[1] = 12;
	player.v.velocity[2] = 15;
	client.cmd.forwardmove = 421;
	client.cmd.sidemove = -360;
	client.cmd.upmove = 75;
}

static void targeted (void)
{
	for (int i = 0; i < 8; i++)
	{
		reset ();
		terrain = i;
		edge = i & 1;
		program.crc = (i & 2) ? 0 : PROGS_V112_CRC;
		player.v.friction = (i & 2) ? 0 : 0.875f;
		if (i & 4) player.v.velocity[0] = 0.05f;
		directed ();
	}
	reset ();
	player.v.movetype = MOVETYPE_NONE;
	directed ();
	player.v.movetype = MOVETYPE_WALK;
	player.v.health = 0;
	directed ();
	for (int i = 0; i < 3; i++)
	{
		reset ();
		player.v.flags = FL_ONGROUND | FL_WATERJUMP;
		player.v.teleport_time = i == 0 ? 0.5f : 1;
		player.v.waterlevel = i == 1 ? 0 : 2;
		directed ();
	}
	for (int i = 0; i < 13; i++)
	{
		reset ();
		player.v.movetype = MOVETYPE_FLY;
		player.v.waterlevel = 2;
		player.v.playerclass = i == 11 ? CLASS_DEMON : i == 12 ? 2 : CLASS_PALADIN;
		player.v.level = i;
		VectorClear (player.v.velocity);
		directed ();
	}
	reset ();
	VectorClear (player.v.velocity);
	memset (&client.cmd, 0, sizeof(client.cmd));
	directed ();
	player.v.waterlevel = 3;
	directed ();
	client.cmd.upmove = 120;
	sv_maxspeed.value = 0;
	directed ();
	client.cmd.upmove = 0;
	sv_maxspeed.value = 640;
	player.v.waterlevel = 0;
	player.v.movetype = MOVETYPE_FLY;
	directed ();
	host_frametime = 0.5;
	directed ();
	host_frametime = 1.0 / 72.0;
	client.cmd.upmove = 200;
	directed ();
	client.cmd.upmove = 0;
	player.v.movetype = MOVETYPE_NOCLIP;
	directed ();
	client.cmd.upmove = 321;
	directed ();
	sv_altnoclip.integer = 0;
	player.v.waterlevel = 3;
	client.cmd.forwardmove = -300;
	player.v.teleport_time = 2;
	directed ();
	reset ();
	player.v.velocity[0] = 0.01f;
	player.v.velocity[1] = 0;
	player.v.punchangle[0] = 0.01f;
	player.v.punchangle[1] = 0;
	directed ();
	host_frametime = 0.5;
	player.v.waterlevel = 2;
	directed ();
	player.v.flags = player.v.waterlevel = 0;
	client.cmd.forwardmove = 5;
	client.cmd.sidemove = 2;
	directed ();
}

/* Carry velocity, punch, roll, pitch and position across 72 Hz commands. */
static void replay (void)
{
	static const int kinds[] = {MOVETYPE_WALK, MOVETYPE_WALK, MOVETYPE_FLY,
		MOVETYPE_WALK, MOVETYPE_NOCLIP, MOVETYPE_NOCLIP, MOVETYPE_TOSS};
	reset ();
	for (int tick = 0; tick < 72 * 140; tick++)
	{
		int mode = tick / 72 % 7;
		sv.time += host_frametime;
		terrain = tick % 8;
		edge = tick % 11 == 1;
		program.crc = tick % 17 ? PROGS_V112_CRC : 0;
		sv_maxspeed.value = 151.25f + tick % 513;
		sv_accelerate.value = 2.125f + tick % 13;
		sv_friction.value = 0.75f + tick % 7;
		cl_rollspeed.value = 30 + tick % 331;
		cl_rollangle.value = 3.2f;
		sv_altnoclip.integer = mode == 4;
		player.v.movetype = kinds[mode];
		player.v.flags = mode == 0 || mode == 3 ? FL_ONGROUND : 0;
		player.v.fixangle = tick % 9 == 0;
		player.v.waterlevel = mode == 3 || mode == 4 ? 2 : 0;
		player.v.playerclass = 1 + tick / 11 % 5;
		player.v.level = tick % 12;
		player.v.v_angle[YAW] += 2.625f;
		player.v.v_angle[PITCH] = tick % 145 - 72;
		if (tick % 79 == 0) player.v.punchangle[2] = 6.125f;
		if (tick % 101 == 0) player.v.teleport_time = sv.time + 0.2;
		client.cmd.forwardmove = (tick * 37) % 1441 - 720;
		client.cmd.sidemove = (tick * 13) % 801 - 400;
		client.cmd.upmove = (tick * 19) % 561 - 280;
		check ();
		if (tick % 72 == 71) emit ("second");
		for (int i = 0; i < 3; i++) player.v.origin[i] += player.v.velocity[i] * host_frametime;
	}
}

static double bench (void)
{
	reset ();
	recording = 0;
	terrain = 3;
	clock_t start = clock ();
	for (int i = 0; i < 200000; i++)
	{
		player.v.flags = i % 2 ? FL_ONGROUND : 0;
		player.v.waterlevel = i % 7 ? 0 : 2;
		player.v.movetype = i % 5 ? MOVETYPE_WALK : MOVETYPE_FLY;
		player.v.v_angle[YAW] = i % 360;
		SV_SetIdealPitch ();
		SV_ClientThink ();
	}
	return (double)(clock () - start) / CLOCKS_PER_SEC;
}

/* Additional production probes: axis-aligned vertical commands with the
 * speed cap exactly on, just above and just below the requested speed. */
static void noclip (void)
{
	for (int alt = 0; alt < 2; alt++)
		for (int up = -400; up <= 400; up++)
		{
			reset ();
			player.v.movetype = MOVETYPE_NOCLIP;
			sv_altnoclip.integer = alt;
			client.cmd.forwardmove = client.cmd.sidemove = 0;
			client.cmd.upmove = up;
			run ();
			printf ("%d %d %.9g %.9g %.9g\n", alt, up, player.v.velocity[0],
				player.v.velocity[1], player.v.velocity[2]);
		}
}

int main (int argc, char **argv)
{
	if (argc == 2 && !strcmp (argv[1], "--bench"))
	{
		double total = 0;
		for (int i = 0; i < 3; i++) total += bench ();
		printf ("%.9f\n", total);
		return 0;
	}
	if (argc == 2 && !strcmp (argv[1], "--noclip"))
	{
		noclip ();
		return 0;
	}
	if (argc != 1) return 2;
	targeted ();
	replay ();
	return 0;
}
