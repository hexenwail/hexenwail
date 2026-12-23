/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Replay HW commands through the original movement + traces and the Rust
 * pair. Only the read-only BSP data, clock and command stream are shared.
 */
#include "quakedef.h"
#ifdef H2W_INTEGRATED
#include "../../../hexenworld/shared/pmove.h"
#endif
#include <math.h>
#include <stdarg.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern void c_Pmove_Init (void), c_PlayerMove (void);
extern playermove_t c_pmove;
extern movevars_t c_movevars;
extern int c_onground, c_waterlevel, c_watertype;
extern vec3_t player_mins, player_maxs, player_maxs_crouch, beast_mins, beast_maxs;
extern vec3_t c_player_mins, c_player_maxs, c_player_maxs_crouch, c_beast_mins, c_beast_maxs;

double realtime;
static const char *phase = "ABI", *expected_error;
static int tick, msec, commands;

void Sys_Error (const char *fmt, ...)
{
	char message[512];
	va_list args;
	va_start (args, fmt);
	vsnprintf (message, sizeof (message), fmt, args);
	va_end (args);
	if (expected_error && !strcmp (message, expected_error))
		_Exit (42);
	fprintf (stderr, "%s cmd %d (%d ms): %s\n", phase, tick, msec, message);
	exit (1);
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	Sys_Error ("unexpected console output (%u): %s", flags, fmt);
}

#define CHECK(expr) do { if (!(expr)) Sys_Error ("%s", #expr); } while (0)
#define ABI(fn, value) do { extern size_t fn (void); CHECK (fn () == (value)); } while (0)
#define TYPE(name, type) ABI(name##_sizeof, sizeof (type)); ABI(name##_alignof, _Alignof (type))
#define FIELD(name, type, field) ABI(name##_offsetof_##field, offsetof (type, field))

static void check_layout (void)
{
	TYPE (UsercmdC, pm_usercmd_t);
	FIELD (UsercmdC, pm_usercmd_t, msec);
	FIELD (UsercmdC, pm_usercmd_t, angles);
	FIELD (UsercmdC, pm_usercmd_t, forwardmove);
	FIELD (UsercmdC, pm_usercmd_t, sidemove);
	FIELD (UsercmdC, pm_usercmd_t, upmove);
	FIELD (UsercmdC, pm_usercmd_t, buttons);
	FIELD (UsercmdC, pm_usercmd_t, impulse);
	FIELD (UsercmdC, pm_usercmd_t, light_level);
	TYPE (PMMoveVars, movevars_t);
	FIELD (PMMoveVars, movevars_t, gravity);
	FIELD (PMMoveVars, movevars_t, stopspeed);
	FIELD (PMMoveVars, movevars_t, maxspeed);
	FIELD (PMMoveVars, movevars_t, spectatormaxspeed);
	FIELD (PMMoveVars, movevars_t, accelerate);
	FIELD (PMMoveVars, movevars_t, airaccelerate);
	FIELD (PMMoveVars, movevars_t, wateraccelerate);
	FIELD (PMMoveVars, movevars_t, friction);
	FIELD (PMMoveVars, movevars_t, waterfriction);
	FIELD (PMMoveVars, movevars_t, entgravity);
	TYPE (PMPlayerMove, playermove_t);
	FIELD (PMPlayerMove, playermove_t, sequence);
	FIELD (PMPlayerMove, playermove_t, origin);
	FIELD (PMPlayerMove, playermove_t, angles);
	FIELD (PMPlayerMove, playermove_t, velocity);
	FIELD (PMPlayerMove, playermove_t, oldbuttons);
	FIELD (PMPlayerMove, playermove_t, waterjumptime);
	FIELD (PMPlayerMove, playermove_t, teleport_time);
	FIELD (PMPlayerMove, playermove_t, dead);
	FIELD (PMPlayerMove, playermove_t, spectator);
	FIELD (PMPlayerMove, playermove_t, hasted);
	FIELD (PMPlayerMove, playermove_t, movetype);
	FIELD (PMPlayerMove, playermove_t, crouched);
	FIELD (PMPlayerMove, playermove_t, numphysent);
	FIELD (PMPlayerMove, playermove_t, physents);
	FIELD (PMPlayerMove, playermove_t, cmd);
	FIELD (PMPlayerMove, playermove_t, numtouch);
	FIELD (PMPlayerMove, playermove_t, touchindex);
	printf ("ABI: pmove=%zu movevars=%zu cmd=%zu model.hulls=%zu\n",
	        sizeof (pmove), sizeof (movevars), sizeof (pm_usercmd_t), offsetof (qmodel_t, hulls));
}

/* The point hull can have a liquid surface and a ledge starting at x=20.
 * The player hull clips against the floor plus expanded entity boxes. */
static mplane_t planes[] = {
	{ .normal = {0, 0, 1}, .type = 2 },
	{ .normal = {0, 0, 1}, .type = 2 },
	{ .normal = {1, 0, 0}, .type = 0, .dist = 20 },
	{ .normal = {0, 0, 1}, .type = 2, .dist = 44 },
	{ .normal = {0.8f, 0, 0.6f}, .type = 3 }
};
static mclipnode_t nodes[] = {
	{0, {CONTENTS_EMPTY, CONTENTS_SOLID}},
	{2, {2, 3}},
	{3, {CONTENTS_EMPTY, CONTENTS_SOLID}},
	{1, {CONTENTS_EMPTY, 4}},
	{0, {CONTENTS_WATER, CONTENTS_SOLID}},
	{4, {CONTENTS_EMPTY, CONTENTS_SOLID}}
};
static qmodel_t world;
static playermove_t start;

static hull_t hull (int first, int last)
{
	return (hull_t){ .planes = planes, .clipnodes = nodes,
	                 .firstclipnode = first, .lastclipnode = last };
}

static void scene (const char *name)
{
	phase = name;
	tick = msec = 0;
	realtime = 1;
	memset (&start, 0, sizeof (start));
	start.movetype = MOVETYPE_WALK;
	start.hasted = 1;
	start.numphysent = 1;
	start.physents[0].model = &world;
	start.oldbuttons = 1;
	start.numtouch = 1;
	start.touchindex[0] = 37;
	world.hulls[0] = world.hulls[1] = world.hulls[3] = hull (0, 0);
	movevars = (movevars_t){800, 100, 320, 500, 10, 0.7f, 9, 6, 1, 1};
	onground = c_onground = 17;
	waterlevel = c_waterlevel = 2;
	watertype = c_watertype = CONTENTS_SLIME;
}

static void box (float x, float y, float z, float dx, float dy, float height)
{
	int index = start.numphysent++;
	start.physents[index] = (physent_t){ .origin = {x, y, z}, .mins = {-dx, -dy, 0},
	                                      .maxs = {dx, dy, height}, .info = 1000 - index };
}

#define SAME(name) CHECK (!memcmp (&name, &c_##name, sizeof (name)))
static void compare (void)
{
	/* Both sides receive identical bytes, including padding, at initialization
	 * and on command input. Check even inactive touch slots for stray writes. */
	if (memcmp (&pmove, &c_pmove, sizeof (pmove))) {
		for (int i = 0; i < 3; i++) {
#define COMPONENT(v) if (memcmp (&c_pmove.v[i], &pmove.v[i], sizeof (float))) \
	Sys_Error (#v "[%d] C %a Rust %a", i, c_pmove.v[i], pmove.v[i])
			COMPONENT (origin);
			COMPONENT (velocity);
			COMPONENT (angles);
#undef COMPONENT
		}
		for (size_t i = 0; i < sizeof (pmove); i++) {
			byte c = ((byte *)&c_pmove)[i], rust = ((byte *)&pmove)[i];
			if (c != rust)
				Sys_Error ("pmove byte %zu: C %02x Rust %02x (touch count %d/%d)",
				           i, c, rust, c_pmove.numtouch, pmove.numtouch);
		}
	}
	SAME (onground);
	SAME (waterlevel);
	SAME (watertype);
	SAME (movevars);
	SAME (player_mins);
	SAME (player_maxs);
	SAME (player_maxs_crouch);
	SAME (beast_mins);
	SAME (beast_maxs);
}

static void step (pm_usercmd_t cmd)
{
	if (!tick) {
		memcpy (&pmove, &start, sizeof (start));
		memcpy (&c_pmove, &start, sizeof (start));
		c_movevars = movevars;
	}
	msec = cmd.msec;
	pmove.sequence = c_pmove.sequence = ++tick;
	memcpy (&pmove.cmd, &cmd, sizeof (cmd));
	memcpy (&c_pmove.cmd, &cmd, sizeof (cmd));
	c_PlayerMove ();
	PlayerMove ();
	compare ();
	realtime += msec * 0.001;
	commands++;
}

enum { JUMP = 2, TICK_RATE = 72, TICKS = 2 * TICK_RATE };
static pm_usercmd_t tape[TICKS];

static void walk (void)
{
	int climbed = 0, wall = 0, corner = 0, airborne = 0, elapsed = 0;
	scene ("steps, walls and air control");
	box (64, 0, 0, 12, 128, 16);
	box (152, 0, 0, 8, 256, 160);
	box (0, 88, 0, 256, 8, 160);
	for (int i = 0; i < TICKS; i++) {
		/* Quantize absolute tick times, not the period, to whole msec. */
		tape[i] = (pm_usercmd_t){ .msec = (i+1)*1000/TICK_RATE - i*1000/TICK_RATE,
			.angles = {i % 23 - 11, i < 88 ? 0 : i * 2.25f, i % 7},
			.forwardmove = i < 88 ? 400 : -420, .sidemove = i < 32 ? 0 : -240,
			.buttons = i >= 72 && i < 80 ? JUMP : 0, .impulse = 51, .light_level = 193 };
		step (tape[i]);
		elapsed += msec;
		climbed += onground == 1;
		airborne += onground == -1;
		for (int j = 0; j < pmove.numtouch; j++) {
			wall += pmove.touchindex[j] == 2;
			corner += pmove.touchindex[j] == 3;
		}
	}
	CHECK (climbed && wall && corner && airborne && elapsed == 2000);
	printf ("walk: %d commands, C/Rust %d Hz (msec=13/14, %d ms), step=%d wall=%d corner=%d air=%d\n",
	        TICKS, TICK_RATE, elapsed, climbed, wall, corner, airborne);
}

static void jump (void)
{
	pm_usercmd_t held = { .msec = 20, .buttons = JUMP };
	scene ("jump latch and landing");
	step (held);
	CHECK (onground == -1 && pmove.velocity[2] > 0 && pmove.oldbuttons == 3);
	for (int i = 0; i < 45; i++)
		step (held);
	CHECK (onground == 0 && pmove.velocity[2] == 0);
	step ((pm_usercmd_t){ .msec = 20 });
	CHECK (pmove.oldbuttons == 1);
	step (held);
	CHECK (onground == -1 && pmove.velocity[2] > 0);

	scene ("dead");
	start.dead = true;
	held.forwardmove = 400;
	step (held);
	CHECK (onground == 0 && pmove.oldbuttons == 3 && pmove.velocity[0] == 0);
	scene ("teleport lock at and past deadline");
	start.teleport_time = realtime;
	start.hasted = 1.666f;
	start.origin[2] = 60;
	movevars.entgravity = 0.625f;
	step (held);
	CHECK (pmove.velocity[0] == 0 && pmove.velocity[2] < 0);
	step (held);
	CHECK (pmove.velocity[0] > 0);
}

static void collision (void)
{
	pm_usercmd_t run = { .msec = 25, .forwardmove = 400 };
	for (int crouch = 0; crouch <= 1; crouch++) {
		scene ("low tunnel");
		box (64, 0, 40, 8, 32, 128);
		start.crouched = crouch;
		for (int i = 0; i < 20; i++)
			step (run);
		CHECK (crouch ? pmove.origin[0] > 88 : pmove.origin[0] < 40);
	}
	scene ("precision nudge");
	box (24, 0, 0, 8, 32, 128);
	start.origin[0] = -0.01f; /* truncation puts the player inside the box */
	step ((pm_usercmd_t){ .msec = 0 });
	CHECK (pmove.origin[0] < -0.125f);
	/* The scaled coordinate reaches the signed int boundary at 2^28.
	 * Compare the native cast with C rather than assuming a fixed overflow result. */
	static const float edge[] = {0x1.fffffep27f, 0x1p28f, -0x1p28f, -0x1.000002p28f, NAN};
	for (size_t i = 0; i < sizeof (edge) / sizeof (edge[0]); i++) {
		scene ("nudge conversion boundary");
		start.origin[0] = edge[i];
		step ((pm_usercmd_t){ .msec = 0 });
	}
	scene ("trapped");
	box (0, 0, 0, 8, 32, 128);
	start.origin[2] = 11.7f;
	start.velocity[0] = 80;
	step (run);
	CHECK (pmove.origin[2] == start.origin[2] && pmove.velocity[0] == 0);
	scene ("steep plane");
	world.hulls[1] = hull (5, 5);
	start.velocity[2] = -160;
	step ((pm_usercmd_t){ .msec = 25 });
	CHECK (onground == -1 && pmove.numtouch && pmove.velocity[0] > 0);

	/* The nearest float to 0.7 is below the double cutoff. */
	const mplane_t steep = planes[4];
	for (int above = 0; above <= 1; above++) {
		scene (above ? "first walkable slope" : "last unwalkable slope");
		world.hulls[1] = hull (5, 5);
		float z = above ? nextafterf (0.7f, 1.0f) : 0.7f;
		planes[4].normal[0] = sqrtf (1.0f - z * z);
		planes[4].normal[2] = z;
		step ((pm_usercmd_t){ .msec = 0 });
		CHECK (onground == (above ? 0 : -1));
	}
	planes[4] = steep;
}

static void water (void)
{
	static const int types[] = {CONTENTS_WATER, CONTENTS_SLIME, CONTENTS_LAVA};
	static const byte durations[] = {8, 12, 16, 24, 10, 30, 20, 40};
	pm_usercmd_t held = { .msec = 20, .buttons = JUMP };
	for (int k = 0; k < 3; k++) {
		scene ("swim, crouch and drift");
		world.hulls[0] = hull (3, 4);
		nodes[4].children[0] = types[k];
		planes[1].dist = k == 0 ? 42 : 144;
		box (52, 0, 0, 12, 128, 160);
		start.origin[2] = 8;
		step (held);
		CHECK (watertype == types[k] && waterlevel == (k == 0 ? 2 : 3));
		int hit = 0;
		for (int i = 0; i < 64; i++) {
			pmove.crouched = c_pmove.crouched = i >= 16 && i < 48;
			pm_usercmd_t cmd = { .msec = durations[i % 8], .angles = {-12, 17, 3} };
			if (i < 32) {
				cmd.forwardmove = 480;
				cmd.sidemove = -440;
				cmd.upmove = 140;
			}
			step (cmd);
			hit += pmove.numtouch;
		}
		CHECK (hit);
	}
	scene ("water jump over ledge");
	nodes[4].children[0] = CONTENTS_WATER;
	planes[1].dist = 24;
	world.hulls[0] = hull (1, 4);
	box (44, 0, 0, 24, 64, 44);
	start.origin[2] = 4;
	step (held);
	CHECK (waterlevel == 1 && pmove.waterjumptime > 1 && pmove.velocity[2] > 180);
	for (int i = 0; i < 40; i++)
		step (held);
	CHECK (pmove.waterjumptime == 0);
	scene ("plunging past ledge");
	world.hulls[0] = hull (1, 4);
	start.origin[2] = 8;
	start.velocity[2] = -181;
	step (held);
	CHECK (waterlevel == 1 && pmove.waterjumptime == 0 && pmove.velocity[2] < 0);
	scene ("water jump timer expires");
	start.origin[2] = 80;
	start.waterjumptime = 0.01f;
	step (held);
	CHECK (pmove.waterjumptime == 0);
	puts ("swim: C/Rust msec=20 then [8,12,16,24,10,30,20,40] x8 per liquid");
}

static void flight (void)
{
	for (int spectator = 0; spectator <= 1; spectator++) {
		scene (spectator ? "spectator" : "flight");
		start.movetype = MOVETYPE_FLY;
		start.spectator = spectator;
		start.hasted = 1.25f;
		VectorSet (start.angles, -25, 10, 5);
		box (52, 0, 0, 16, 256, 256);
		int touches = 0;
		for (int i = 0; i < 96; i++) {
			pm_usercmd_t cmd = { .msec = 1 + i % 50, .angles = {i - 45, i * 3, -i} };
			if (i < 72) {
				cmd.forwardmove = 640;
				cmd.sidemove = -512;
				cmd.upmove = i < 36 ? 720 : -720;
			}
			step (cmd);
			touches += pmove.numtouch;
		}
		if (spectator)
			CHECK (!touches && onground == 17 && waterlevel == 2 && pmove.origin[0] > 52);
		else
			CHECK (touches && pmove.origin[0] < 20);
	}
	scene ("frozen spectator");
	start.movetype = MOVETYPE_NONE;
	start.spectator = 1;
	step ((pm_usercmd_t){ .msec = 50, .buttons = 255, .forwardmove = 400 });
	CHECK (!pmove.cmd.buttons && !pmove.oldbuttons && !pmove.numtouch);
}

/* An invalid world point hull must reach Sys_Error from either movement
 * path, not return a command result or die with a signal. */
static void bad_hull (void)
{
	scene ("invalid point hull");
	fflush (NULL);
	for (int rust = 0; rust <= 1; rust++) {
		pid_t pid = fork ();
		CHECK (pid >= 0);
		if (!pid) {
			world.hulls[0] = hull (1, 0);
			pmove = c_pmove = start;
			expected_error = rust ? "PM_PointContents: bad node number" : "c_PM_PointContents: bad node number";
			if (rust) PlayerMove (); else c_PlayerMove ();
			_Exit (0);
		}
		int status;
		CHECK (waitpid (pid, &status, 0) == pid && WIFEXITED (status) && WEXITSTATUS (status) == 42);
	}
}

/* Time exactly the previously compared walk replay. No comparisons, scene
 * construction or command generation in the measured loop. */
enum { PASSES = 256, BATCHES = 4 };
static double measure (playermove_t *player, void (*move)(void))
{
	clock_t begin = clock ();
	for (int pass = 0; pass < PASSES; pass++) {
		*player = start;
		realtime = 1;
		for (int i = 0; i < TICKS; i++) {
			player->sequence = i + 1;
			player->cmd = tape[i];
			move ();
			realtime += tape[i].msec * 0.001;
		}
	}
	return (double)(clock () - begin) / CLOCKS_PER_SEC;
}

static void benchmark (void)
{
	double c = 0, rust = 0;
	phase = "CPU budget";
	for (int i = 0; i < BATCHES; i++) {
		if (i & 1) {
			rust += measure (&pmove, PlayerMove);
			c += measure (&c_pmove, c_PlayerMove);
		} else {
			c += measure (&c_pmove, c_PlayerMove);
			rust += measure (&pmove, PlayerMove);
		}
	}
	printf ("CPU: %d commands at %d Hz: C %.6fs Rust %.6fs (%.3fx; limit 2x)\n",
	        TICKS * PASSES * BATCHES, TICK_RATE, c, rust, rust / c);
	CHECK (c > 0 && rust > 0 && rust <= 2 * c);
}

int main (void)
{
	check_layout ();
	c_Pmove_Init ();
	Pmove_Init ();
	compare ();
	walk ();
	benchmark ();
	jump ();
	collision ();
	water ();
	flight ();
	bad_hull ();
	printf ("RESULT: PASS (%d matched HW commands + invalid hull)\n", commands);
	return 0;
}
