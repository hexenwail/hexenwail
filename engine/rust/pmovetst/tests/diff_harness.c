/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Compare the original pmovetst.c and the Rust replacement in the same
 * process. The two pmove.c callers have separate command state and player
 * bounds, and share the same read-only model data and simulation clock.
 */
#include "quakedef.h"
#ifdef H2W_INTEGRATED
#include "../../../hexenworld/shared/pmove.h"
#endif
#include <stdarg.h>
#include <time.h>

extern void c_Pmove_Init (void), c_PlayerMove (void);
extern int c_PM_PointContents (vec3_t);
extern int c_PM_HullPointContents (hull_t *, int, vec3_t);
extern qboolean c_PM_TestPlayerPosition (vec3_t);
extern pmtrace_t c_PM_PlayerMove (vec3_t, vec3_t);
extern playermove_t c_pmove;
extern movevars_t c_movevars;
extern int c_onground, c_waterlevel, c_watertype;
extern vec3_t player_mins, player_maxs, player_maxs_crouch, beast_mins, beast_maxs;
extern vec3_t c_player_mins, c_player_maxs, c_player_maxs_crouch;

double realtime;
static int backups, queries;
static const char *phase;

void Sys_Error (const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	vfprintf (stderr, fmt, args);
	va_end (args);
	fputc ('\n', stderr);
	exit (1);
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	if (flags != _PRINT_DEVEL || strcmp (fmt, "backup past 0\n"))
		Sys_Error ("unexpected console output: %s", fmt);
	backups++;
}

#define CHECK(expr) do { if (!(expr)) Sys_Error ("%s, query %d: %s", phase, queries, #expr); } while (0)
#define ABI(fn, value) do { extern size_t fn (void); CHECK (fn () == (value)); } while (0)
#define FIELD(name, type, field) ABI(name##_offsetof_##field, offsetof (type, field))

static void check_layout (void)
{
	phase = "ABI";
	ABI (MathlibMPlane_sizeof, sizeof (mplane_t));
	FIELD (MathlibMPlane, mplane_t, normal);
	FIELD (MathlibMPlane, mplane_t, dist);
	FIELD (MathlibMPlane, mplane_t, type);
	FIELD (MathlibMPlane, mplane_t, signbits);
	ABI (WorldMClipNode_sizeof, sizeof (mclipnode_t));
	FIELD (WorldMClipNode, mclipnode_t, planenum);
	FIELD (WorldMClipNode, mclipnode_t, children);
	ABI (WorldHull_sizeof, sizeof (hull_t));
	ABI (WorldHull_alignof, _Alignof (hull_t));
	FIELD (WorldHull, hull_t, clipnodes);
	FIELD (WorldHull, hull_t, planes);
	FIELD (WorldHull, hull_t, firstclipnode);
	FIELD (WorldHull, hull_t, lastclipnode);
	FIELD (WorldHull, hull_t, clip_mins);
	FIELD (WorldHull, hull_t, clip_maxs);
	ABI (PMPhysent_sizeof, sizeof (physent_t));
	ABI (PMPhysent_alignof, _Alignof (physent_t));
	FIELD (PMPhysent, physent_t, origin);
	FIELD (PMPhysent, physent_t, model);
	FIELD (PMPhysent, physent_t, mins);
	FIELD (PMPhysent, physent_t, maxs);
	FIELD (PMPhysent, physent_t, angles);
	FIELD (PMPhysent, physent_t, info);
	ABI (PMPlane_sizeof, sizeof (pmplane_t));
	ABI (PMPlane_alignof, _Alignof (pmplane_t));
	FIELD (PMPlane, pmplane_t, normal);
	FIELD (PMPlane, pmplane_t, dist);
	ABI (PMTrace_sizeof, sizeof (pmtrace_t));
	ABI (PMTrace_alignof, _Alignof (pmtrace_t));
	FIELD (PMTrace, pmtrace_t, allsolid);
	FIELD (PMTrace, pmtrace_t, startsolid);
	FIELD (PMTrace, pmtrace_t, inopen);
	FIELD (PMTrace, pmtrace_t, inwater);
	FIELD (PMTrace, pmtrace_t, fraction);
	FIELD (PMTrace, pmtrace_t, endpos);
	FIELD (PMTrace, pmtrace_t, plane);
	FIELD (PMTrace, pmtrace_t, ent);
	/* No padding: a full byte comparison includes all four flags, the
	 * fraction, every vector component, plane distance and entity index. */
	_Static_assert (sizeof (pmtrace_t) == 13 * 4, "pmtrace_t padding");
	printf ("ABI: model.hulls=%zu physent=%zu pmtrace=%zu hull=%zu\n",
	        offsetof (qmodel_t, hulls), sizeof (physent_t), sizeof (pmtrace_t), sizeof (hull_t));
}

/* A floor, a pool over the floor, two different brush hulls for standing
 * and crouching, and an oblique split. Use nonzero firstclipnodes. */
static mplane_t planes[] = {
	{ .normal = {0, 0, 1}, .dist = 0, .type = 2 },
	{ .normal = {0, 0, 1}, .dist = 42, .type = 2 },
	{ .normal = {1, 0, 0}, .dist = 0, .type = 0 },
	{ .normal = {1, 0, 0}, .dist = 12, .type = 0 },
	{ .normal = {0.6f, -0.48f, 0.64f}, .dist = 3.125f, .type = 3 },
	{ .normal = {1, 0, 0}, .dist = 2097152, .type = 0 },
	{ .normal = {0.6f, 0.8f, 0}, .dist = -5, .type = 3 }
};
static mclipnode_t nodes[] = {
	{0, {CONTENTS_EMPTY, CONTENTS_SOLID}},
	{1, {CONTENTS_EMPTY, 2}},
	{0, {CONTENTS_WATER, CONTENTS_SOLID}},
	{2, {CONTENTS_SOLID, CONTENTS_EMPTY}},
	{3, {CONTENTS_SOLID, CONTENTS_EMPTY}},
	{4, {CONTENTS_EMPTY, CONTENTS_SOLID}},
	{5, {CONTENTS_SOLID, CONTENTS_EMPTY}},
	{6, {CONTENTS_EMPTY, CONTENTS_SOLID}}
};
static qmodel_t world, brush;

static hull_t hull (int first, int last)
{
	return (hull_t){ .planes = planes, .clipnodes = nodes,
	                 .firstclipnode = first, .lastclipnode = last };
}

static void reset (void)
{
	memset (&pmove, 0, sizeof (pmove));
	pmove.hasted = 1;
	pmove.movetype = MOVETYPE_WALK;
	pmove.numphysent = 1;
	pmove.physents[0].model = &world;
	world.hulls[0] = hull (1, 2);
	world.hulls[1] = world.hulls[3] = hull (0, 0);
	world.hulls[5] = hull (CONTENTS_SOLID, CONTENTS_SOLID);
	brush.hulls[1] = hull (3, 3);
	brush.hulls[3] = hull (4, 4);
	brush.hulls[5] = hull (CONTENTS_SOLID, CONTENTS_SOLID);
}

static physent_t *add_box (float x, float y, float z, float radius, float height)
{
	int i = pmove.numphysent++;
	physent_t *pe = &pmove.physents[i];
	*pe = (physent_t){ .origin = {x, y, z}, .mins = {-radius, -radius, 0},
	                   .maxs = {radius, radius, height}, .info = 1000 - i };
	return pe;
}

static physent_t *add_brush (float x)
{
	int i = pmove.numphysent++;
	physent_t *pe = &pmove.physents[i];
	*pe = (physent_t){ .origin = {x, 0, 0}, .model = &brush, .info = 2000 - i };
	return pe;
}

static pmtrace_t compare (vec3_t start, vec3_t end)
{
	pmtrace_t c, r;
	int before = backups, after;
	queries++;
	c_pmove = pmove;
	c = c_PM_PlayerMove (start, end);
	after = backups;
	r = PM_PlayerMove (start, end);
	if (memcmp (&c, &r, sizeof (r)))
		Sys_Error ("%s query %d: C vs Rust ent %d/%d fraction %a/%a end (%a %a %a)/(%a %a %a) "
		           "normal (%a %a %a)/(%a %a %a) dist %a/%a flags %d%d%d%d/%d%d%d%d",
		           phase, queries, c.ent, r.ent, c.fraction, r.fraction,
		           c.endpos[0], c.endpos[1], c.endpos[2], r.endpos[0], r.endpos[1], r.endpos[2],
		           c.plane.normal[0], c.plane.normal[1], c.plane.normal[2],
		           r.plane.normal[0], r.plane.normal[1], r.plane.normal[2], c.plane.dist, r.plane.dist,
		           c.allsolid, c.startsolid, c.inopen, c.inwater, r.allsolid, r.startsolid, r.inopen, r.inwater);
	CHECK (after - before == backups - after);
	CHECK (c_PM_TestPlayerPosition (start) == PM_TestPlayerPosition (start));
	CHECK (c_PM_TestPlayerPosition (end) == PM_TestPlayerPosition (end));
	if (pmove.numphysent) {
		CHECK (c_PM_PointContents (start) == PM_PointContents (start));
		CHECK (c_PM_PointContents (end) == PM_PointContents (end));
		for (int i = 0; i < pmove.numphysent; i++) {
			qmodel_t *model = pmove.physents[i].model;
			if (model) {
				hull_t *h = &model->hulls[pmove.crouched ? 3 : 1];
				int n = h->firstclipnode;
				CHECK (c_PM_HullPointContents (h, n, start) == PM_HullPointContents (h, n, start));
			}
		}
	}
	return r;
}

#define V(x,y,z) ((vec3_t){x,y,z})
static void edge_cases (void)
{
	pmtrace_t tr;
	physent_t *box, *door;
	vec3_t mins, maxs;
	phase = "empty, solid, liquid, grazing";
	reset ();
	pmove.numphysent = 0;
	CHECK (compare (V(0,0,0), V(4,5,6)).ent == -1);
	pmove.numphysent = 1;
	CHECK (compare (V(0,0,0), V(20,0,0)).ent == -1);
	CHECK (compare (V(0,0,0), V(0,0,-1)).fraction == 0);
	CHECK (compare (V(0,0,-4), V(0,0,-2)).allsolid);
	tr = compare (V(0,0,-1), V(0,0,8));
	CHECK (tr.startsolid && !tr.allsolid && tr.inopen);
	world.hulls[1] = world.hulls[0];
	tr = compare (V(0,0,70), V(0,0,-2));
	CHECK (tr.inopen && tr.inwater && tr.ent == 0);
	compare (V(0,0,42), V(0,0,0));
	world.hulls[1] = hull (CONTENTS_SOLID, CONTENTS_SOLID);
	CHECK (compare (V(1,2,3), V(1,2,3)).allsolid);

	/* In single precision the dot rounds to -5. The server's double
	 * dot puts this same point just inside solid (world_trace harness). */
	phase = "player plane precision";
	world.hulls[0] = world.hulls[1] = hull (7, 7);
	CHECK (compare (V(-3,-4,0), V(-3,-4,0)).ent == -1);

	phase = "box/BSP tie, reversed and overlapping";
	reset ();
	box = add_box (80, 0, 0, 8, 64);
	door = add_brush (56);
	CHECK (compare (V(0,0,1), V(100,0,1)).ent == 1);
	CHECK (compare (V(80,0,1), V(120,0,1)).ent == 1);
	physent_t swap = *door;
	*door = *box;
	*box = swap;
	door = &pmove.physents[1];
	box = &pmove.physents[2];
	CHECK (compare (V(0,0,1), V(100,0,1)).ent == 1);
	pmove.crouched = true;
	CHECK (compare (V(0,0,1), V(100,0,1)).ent == 2);
	pmove.crouched = false;
	door->origin[0] = 256;
	CHECK (compare (V(0,24,1), V(120,24,1)).ent == -1);
	CHECK (compare (V(0,-24,1), V(120,-24,1)).ent == 2);
	compare (V(120,0,1), V(0,0,1));
	compare (V(80,60,1), V(80,-60,1));
	compare (V(80,-60,1), V(80,60,1));
	compare (V(80,0,90), V(80,0,0));

	phase = "changing bounds, crouch and beast";
	box->origin[2] = 42;
	pmove.hasted = 1.666f; /* not a hull selector */
	CHECK (compare (V(0,0,1), V(100,0,1)).ent == 2);
	pmove.crouched = true;
	CHECK (compare (V(0,0,1), V(100,0,1)).ent == -1);
	compare (V(80,0,1), V(80,0,55));
	c_player_maxs_crouch[2] = player_maxs_crouch[2] = 48;
	CHECK (compare (V(0,0,1), V(100,0,1)).ent == 2);
	c_player_maxs_crouch[2] = player_maxs_crouch[2] = 28;
	pmove.crouched = false;
	VectorCopy (player_mins, mins);
	VectorCopy (player_maxs, maxs);
	VectorCopy (beast_mins, player_mins);
	VectorCopy (beast_mins, c_player_mins);
	VectorCopy (beast_maxs, player_maxs);
	VectorCopy (beast_maxs, c_player_maxs);
	box->origin[2] = 90;
	CHECK (compare (V(0,40,1), V(100,40,1)).ent == 2);
	compare (V(160,40,1), V(0,40,1));
	VectorCopy (mins, player_mins);
	VectorCopy (mins, c_player_mins);
	VectorCopy (maxs, player_maxs);
	VectorCopy (maxs, c_player_maxs);
	CHECK (compare (V(0,40,1), V(100,40,1)).ent == -1);
	VectorCopy (beast_mins, box->mins);
	VectorCopy (beast_maxs, box->maxs);
	CHECK (compare (V(0,40,60), V(100,40,60)).ent == 2);

	phase = "rotation threshold and clip_mins";
	reset ();
	door = add_brush (30);
	VectorSet (door->origin, 30, -4, 11);
	brush.hulls[1].clip_mins[2] = -13.125f;
	VectorSet (door->angles, -1, 1, 1);
	compare (V(0,-4,20), V(60,-4,21));
	door->angles[1] = 1.0001f;
	compare (V(0,-4,20), V(60,-4,21));
	VectorSet (door->angles, 17, 81, -12);
	CHECK (compare (V(30,-40,20), V(30,40,21)).ent == 1);
	compare (V(30,40,21), V(30,-40,20));

	phase = "rounded midpoint backup";
	reset ();
	world.hulls[1] = hull (6, 6);
	compare (V(2097136,0,2), V(2097168,0,2));
	compare (V(2097151.875f,0,2), V(2097168,0,2));
	CHECK (backups > 0);
}

static unsigned seed = 0x6a09e667;
static float coord (void)
{
	seed = seed * 1664525u + 1013904223u;
	return ((int)(seed >> 16) - 32768) * (1.0f / 256);
}

enum { SAMPLES = 512 };
static struct { vec3_t start, end; } cases[SAMPLES];

static void mixed_scene (void)
{
	phase = "seeded mixed hulls";
	reset ();
	world.hulls[1] = world.hulls[0];
	brush.hulls[1] = hull (5, 5);
	brush.hulls[1].clip_mins[2] = 7.5f;
	add_brush (-52);
	for (int i = 2; i < MAX_PHYSENTS; i++) {
		float x = coord (), y = coord (), z = coord ();
		add_box (x, y, z, i % 15 + 2, i % 48 + 12);
	}
	for (int i = 0; i < SAMPLES; i++) {
		for (int j = 0; j < 3; j++) {
			cases[i].start[j] = coord ();
			cases[i].end[j] = coord ();
		}
		if (i % 3 == 0)
			cases[i].start[2] = 0.03125f;
	}
	for (int i = 0; i < 4096; i++) {
		int k = i % SAMPLES;
		pmove.crouched = (i / SAMPLES) & 1;
		pmove.numphysent = 2 + i % (MAX_PHYSENTS - 1);
		pmove.physents[1].angles[i % 3] = coord ();
		pmove.physents[2].maxs[i % 3] = 1 + i % 64;
		compare (cases[k].start, cases[k].end);
	}
}

/* Replay a walk up a step and into a wall, then a swim. Each command is
 * already within SV_RunCmd's 50 ms split limit. The clock advances by the
 * command duration, with both sequences averaging 50 ticks/s. */
static void replay (int swim)
{
	static const byte durations[] = {8, 12, 16, 24, 10, 30, 20, 40};
	int touches = 0, wet = 0, grounded = 0, airborne = 0;
	phase = swim ? "swim replay" : "walk replay";
	reset ();
	if (!swim)
		world.hulls[0] = hull (0, 0);
	add_box (72, 0, 0, 14, 12);
	add_brush (160);
	VectorSet (pmove.origin, 0, 0, 0.125f);
	movevars = (movevars_t){800, 100, 320, 500, 10, 0.7f, 10, 6, 1, 1};
	c_movevars = movevars;
	c_pmove = pmove;
	realtime = 1.0;
	for (int i = 0; i < 96; i++) {
		pm_usercmd_t cmd = {0};
		cmd.msec = swim ? durations[i % 8] : 20;
		cmd.forwardmove = i < 72 ? 320 : -240;
		cmd.sidemove = i < 44 ? 0 : 120;
		cmd.upmove = swim && i < 24 ? 100 : 0;
		cmd.buttons = i == 36 ? 2 : 0;
		cmd.angles[1] = i > 48 ? 17 : 0;
		c_pmove.cmd = pmove.cmd = cmd;
		c_pmove.crouched = pmove.crouched = i >= 56 && i < 70;
		c_PlayerMove ();
		PlayerMove ();
		if (memcmp (&pmove, &c_pmove, sizeof (pmove)) || onground != c_onground ||
		    waterlevel != c_waterlevel || watertype != c_watertype)
			Sys_Error ("%s mismatch at command %d (%d ms)", phase, i, cmd.msec);
		touches += pmove.numtouch;
		wet += waterlevel >= 2;
		grounded += onground != -1;
		airborne += onground == -1;
		realtime += cmd.msec * 0.001;
	}
	if (swim)
		CHECK (wet);
	else
		CHECK (touches && grounded && airborne);
	printf ("%s: 96 commands, 50 Hz mean, msec=%s; touches=%d grounded=%d submerged=%d\n",
	        phase, swim ? "[8,12,16,24,10,30,20,40] x12" : "20", touches, grounded, wet);
}

/* Timed region: only the same four public query calls per sample. Calls
 * cross object boundaries, with no LTO. Alternate order between batches. */
static double measure (int rust)
{
	pmtrace_t (*move)(vec3_t, vec3_t) = rust ? PM_PlayerMove : c_PM_PlayerMove;
	qboolean (*valid)(vec3_t) = rust ? PM_TestPlayerPosition : c_PM_TestPlayerPosition;
	int (*point)(vec3_t) = rust ? PM_PointContents : c_PM_PointContents;
	int (*contents)(hull_t *, int, vec3_t) = rust ? PM_HullPointContents : c_PM_HullPointContents;
	hull_t *h = &brush.hulls[1];
	clock_t begin = clock ();
	for (int pass = 0; pass < 32; pass++) {
		for (int i = 0; i < SAMPLES; i++) {
			move (cases[i].start, cases[i].end);
			valid (cases[i].start);
			point (cases[i].end);
			contents (h, h->firstclipnode, cases[i].start);
		}
	}
	return (double)(clock () - begin) / CLOCKS_PER_SEC;
}

static void benchmark (void)
{
	double c = 0, rust = 0;
	phase = "hot path";
	pmove.numphysent = 16;
	pmove.crouched = false;
	VectorClear (pmove.physents[1].angles);
	for (int i = 0; i < SAMPLES; i++)
		compare (cases[i].start, cases[i].end);
	for (int i = 0; i < 4; i++) {
		if (i & 1) {
			rust += measure (1);
			c += measure (0);
		} else {
			c += measure (0);
			rust += measure (1);
		}
	}
	printf ("CPU: %d query sets, 16 physents: C %.6fs Rust %.6fs (%.3fx; limit 2x)\n",
	        SAMPLES * 32 * 4, c, rust, rust / c);
	CHECK (c > 0 && rust > 0 && rust <= c * 2);
}

int main (void)
{
	check_layout ();
	c_Pmove_Init ();
	Pmove_Init ();
	edge_cases ();
	replay (0);
	replay (1);
	mixed_scene ();
	benchmark ();
	printf ("RESULT: PASS (%d trace/contents/position comparisons)\n", queries);
	return 0;
}
