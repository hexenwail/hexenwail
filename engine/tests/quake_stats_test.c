/* SPDX-License-Identifier: GPL-2.0-or-later
 * Run the Quake player HUD sender against real client, edict and message
 * layouts. Compare the reliable bytes, including the order of updates.
 */
#include "quakedef.h"
#include "quake_stats.h"
#include "../rust/sv_main_target.h"

#include <math.h>
#include <stdint.h>
#include <stdarg.h>

#define CHECK(cond) do { if (!(cond)) { \
	fprintf (stderr, "quake_stats:%d: %s\n", __LINE__, #cond); exit (1); \
} } while (0)

/* Only the server state and QC fields consumed by the sender. */
static client_t clients[2];
static edict_t players[2];
static int active, maxclients = 1;
static float serverflags;
static dprograms_t quake, hexen2, linked;
dprograms_t *progs, *pr_qplayer_image;

const sv_main_datagram_facts_t SvMainDatagram_TargetFacts = {
	.edict_v = offsetof (edict_t, v),
	.v_health = offsetof (entvars_t, health),
	.v_weapon = offsetof (entvars_t, weapon),
	.client_size = sizeof (client_t),
	.client_active = offsetof (client_t, active),
	.client_spawned = offsetof (client_t, spawned),
	.client_edict = offsetof (client_t, edict),
	.client_message = offsetof (client_t, message)
};
const size_t SvMain_ItemsOffset = offsetof (entvars_t, items);
client_t *SvMain_Clients (void) { return clients; }
int SvMain_MaxClients (void) { return maxclients; }
int SvMainInit_Active (void) { return active; }
float *SvMain_GlobalServerFlags (void) { return &serverflags; }

static struct {
	eval_t current, shells, nails, rockets, cells;
	eval_t qc_current, qc_shells, qc_nails, qc_rockets;
} ammo[2];

static int lookups;

eval_t *GetEdictFieldValue (edict_t *ed, const char *field)
{
	int i = (int)(ed - players);
	lookups++;
	if (!strcmp (field, "currentammo")) return &ammo[i].current;
	if (!strcmp (field, "ammo_shells")) return &ammo[i].shells;
	if (!strcmp (field, "ammo_nails")) return &ammo[i].nails;
	if (!strcmp (field, "ammo_rockets")) return &ammo[i].rockets;
	if (!strcmp (field, "ammo_cells") && i == 0) return &ammo[i].cells;
	if (!strcmp (field, "qc.currentammo")) return &ammo[i].qc_current;
	if (!strcmp (field, "qc.ammo_shells")) return &ammo[i].qc_shells;
	if (!strcmp (field, "qc.ammo_nails")) return &ammo[i].qc_nails;
	if (!strcmp (field, "qc.ammo_rockets")) return &ammo[i].qc_rockets;
	return NULL;
}

/* Both recoverable and fatal message overflows fail the test. */
void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list ap;
	(void)flags;
	va_start (ap, fmt);
	vfprintf (stderr, fmt, ap);
	va_end (ap);
	exit (1);
}

FUNC_NORETURN void Sys_Error (const char *fmt, ...)
{
	va_list ap;
	va_start (ap, fmt);
	vfprintf (stderr, fmt, ap);
	va_end (ap);
	exit (1);
}

static int consumed[2];

static void Expect (int slot, int index, uint32_t value)
{
	const sizebuf_t *msg = &clients[slot].message;
	const byte *p = msg->data + consumed[slot];
	CHECK (msg->cursize >= consumed[slot] + 6);
	CHECK (p[0] == svc_updatestat && p[1] == index);
	CHECK (p[2] == (byte)value && p[3] == (byte)(value >> 8));
	CHECK (p[4] == (byte)(value >> 16) && p[5] == (byte)(value >> 24));
	consumed[slot] += 6;
}

static void End (int slot)
{
	client_t *cl = &clients[slot];
	CHECK (cl->message.cursize == consumed[slot]);
	CHECK (!cl->message.overflowed && !cl->datagram.cursize);
	SZ_Clear (&cl->message);
	consumed[slot] = 0;
}

static void Spawn (int slot, int hud, int health, int current, int shells, int nails,
		   int rockets, int cells, int weapon, uint32_t items)
{
	SV_SpawnQuakeStats (&clients[slot]);
	Expect (slot, STAT_QUAKEHUD, hud);
	Expect (slot, STAT_HEALTH, health);
	Expect (slot, STAT_AMMO, current);
	Expect (slot, STAT_SHELLS, shells);
	Expect (slot, STAT_NAILS, nails);
	Expect (slot, STAT_ROCKETS, rockets);
	Expect (slot, STAT_CELLS, cells);
	Expect (slot, STAT_ACTIVEWEAPON, weapon);
	Expect (slot, STAT_ITEMS, items);
	End (slot);
}

static void Inactive (void)
{
	lookups = 0;
	SV_SpawnQuakeStats (&clients[0]);
	SV_UpdateQuakeStats ();
	CHECK (lookups == 0);
	End (0);
}

static void TestImages (void)
{
	progs = &quake;
	Inactive (); /* server not running */
	active = 1;
	progs = NULL;
	Inactive (); /* two NULL image pointers are not a linked player */
	progs = &hexen2;
	Inactive ();
	pr_qplayer_image = &linked;
	Inactive (); /* matching CRC isn't image identity */

	/* Private fields win even when zero. Cells fall back to a shared
	 * field on one client, and are entirely absent on the other. */
	progs = &linked;
	ammo[0].current._float = 55;
	ammo[0].qc_shells._float = 11;
	ammo[0].qc_nails._float = 22;
	ammo[0].qc_rockets._float = 33;
	ammo[0].cells._float = 44;
	Spawn (0, QHUD_HEXEN2_WORLD, 0, 0, 11, 22, 33, 44, 0, 0);
	maxclients = 2;
	ammo[1].qc_current._float = 9;
	Spawn (1, QHUD_HEXEN2_WORLD, 0, 9, 0, 0, 0, 0, 0, 0);
	maxclients = 1;
	progs = &quake;
	ammo[0].cells._float = 0;
}

static void TestValues (void)
{
	entvars_t *v = &players[0].v;
	v->health = 100;
	ammo[0].current._float = ammo[0].shells._float = 25;
	v->weapon = 1;
	v->items = 1 | 256 | 4096;
	Spawn (0, QHUD_QUAKE, 100, 25, 25, 0, 0, 0, 1, 4353);

	ammo[0].shells._float = ammo[0].rockets._float = 100;
	ammo[0].nails._float = ammo[0].cells._float = 200;
	v->weapon = 4096; /* the axe is not cut to a byte */
	v->health = -40;
	Spawn (0, 1, -40, 25, 100, 200, 100, 200, 4096, 4353);
	v->health = 99.9f;
	ammo[0].nails._float = 300;
	v->items = 4096;
	serverflags = 15;
	Spawn (0, 1, 99, 25, 100, 44, 100, 200, 4096, 0xf0001000u);
	v->health = 40000;
	serverflags = 2;
	Spawn (0, 1, -25536, 25, 100, 44, 100, 200, 4096, 0x20001000u);

	/* Saturate to int before narrowing; NaN is zero even under fast-math. */
	v->health = v->items = NAN;
	v->weapon = -NAN;
	ammo[0].current._float = 1e30f;
	ammo[0].shells._float = -1e30f;
	Spawn (0, 1, 0, 255, 0, 44, 100, 200, 0, 0x20000000u);
	serverflags = 0;
	v->weapon = 2147483648.0f;
	Spawn (0, 1, 0, 255, 0, 44, 100, 200, INT32_MAX, 0);
	v->weapon = 2147483520.0f;
	v->items = -3e9f;
	Spawn (0, 1, 0, 255, 0, 44, 100, 200, 2147483520, 0x80000000u);
	v->weapon = -INFINITY;
	v->items = INFINITY;
	Spawn (0, 1, 0, 255, 0, 44, 100, 200, INT32_MIN, INT32_MAX);
}

static void TestChanges (void)
{
	client_t *second = &clients[1];
	maxclients = 2;
	players[1].v.health = 70;
	second->spawned = false;
	Spawn (1, 1, 70, 0, 0, 0, 0, 0, 0, 0);
	players[1].v.health = 71;
	SV_UpdateQuakeStats ();
	End (0);
	End (1);
	second->spawned = true;
	second->active = false;
	SV_UpdateQuakeStats ();
	End (1);
	second->active = true;
	second->edict = NULL;
	SV_UpdateQuakeStats ();
	End (1);
	second->edict = &players[1];

	/* Compare wire values, not raw floats; append to the reliable queue. */
	ammo[0].nails._float = 44;
	players[0].v.health = 12;
	ammo[1].shells._float = 23;
	MSG_WriteByte (&second->message, svc_nop);
	SV_UpdateQuakeStats ();
	Expect (0, STAT_HEALTH, 12);
	End (0);
	CHECK (second->message.data[0] == svc_nop);
	consumed[1] = 1;
	Expect (1, STAT_HEALTH, 71);
	Expect (1, STAT_SHELLS, 23);
	End (1);
	SV_UpdateQuakeStats ();
	End (0);
	End (1);

	/* Same slot, new signon: even unchanged values and zeros must arrive. */
	Spawn (1, 1, 71, 0, 23, 0, 0, 0, 0, 0);
	progs = &hexen2;
	players[1].v.health = 20;
	Inactive ();
	End (1);
}

int main (void)
{
	int i;
	CHECK (STAT_QUAKEHUD == 31 && STAT_QUAKEHUD < MAX_CL_STATS);
	CHECK (STAT_HEALTH == 0 && STAT_AMMO == 3);
	CHECK (STAT_SHELLS == 6 && STAT_NAILS == 7 && STAT_ROCKETS == 8 && STAT_CELLS == 9);
	CHECK (STAT_ACTIVEWEAPON == 10 && STAT_ITEMS == 15);
	CHECK (QHUD_QUAKE == 1 && QHUD_HEXEN2_WORLD == 2);
	quake.crc = 5927;
	hexen2.crc = linked.crc = PROGHEADER_CRC;
	for (i = 0; i < 2; i++)
	{
		client_t *cl = &clients[i];
		cl->active = cl->spawned = true;
		cl->edict = &players[i];
		cl->message.data = cl->msgbuf;
		cl->message.maxsize = sizeof (cl->msgbuf);
		cl->datagram.data = cl->datagram_buf;
		cl->datagram.maxsize = sizeof (cl->datagram_buf);
	}
	TestImages ();
	TestValues ();
	TestChanges ();
	puts ("quake_stats_test: all checks passed");
	return 0;
}
