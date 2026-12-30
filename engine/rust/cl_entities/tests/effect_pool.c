/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise the client archive, including its real message cursor, effect
 * union, ownership bits and visedict list. No private pool access. */
#include "quakedef.h"
#include "cl_muzzle.h"
#include <assert.h>

int CL_TryParseEffect (void);
int CL_TryParseHWEffect (const byte *packet, int size, hw_start_result_t *result);
int CL_TryMultiHWEffect (int *unknown);
int CL_TryUpdateEffects (void);

viddef_t vid;
byte globalcolormap[VID_GRADES * 256];
#ifndef GLQUAKE
byte *playerTranslation;
/* The Rust archive provides this table only on the actual wasm target. */
const float sincos_tab[SINCOS_SIZE] = {
#include "sincos.h"
};
#endif

/* Use the host's H2_ParseRenderer layout, not a second description of it. */
#define HOST_CALLBACK(call) do { call; return 0; } while (0)
#include "cl_packet_boundary.inc"

vec3_t r_origin;
cvar_t gl_missile_glows;
static qmodel_t model;
static int loads, hw_starts, blasts;
static vec3_t blast;

int Host_TryRequiredModel (const char *name, qmodel_t **out)
{
	assert (name && *name);
	loads++;
	*out = &model;
	return 0;
}

mleaf_t *Mod_PointInLeaf (vec3_t p, qmodel_t *world)
{
	static mleaf_t leaf;
	assert (world == &model);
	leaf.contents = CONTENTS_EMPTY;
	return &leaf;
}

void CL_Muzzle_NewHWEffect (int index)
{
	assert (cl.Effects[index].type != CE_NONE);
	hw_starts++;
}

static int moves;
static entity_t *raven;
void CL_Muzzle_HWEffectMoved (int idx, const entity_t *ent)
{
	assert (idx == 85 && ent == raven);
	assert (ent->origin[0] == 5);
	moves++;
}

void R_ParticleExplosion (vec3_t pos)
{
	blasts++;
	VectorCopy (pos, blast);
}

/* No other renderer or host events are expected in these records. */
void Host_RecordError (const char *s) { abort (); }
void Sys_Error (const char *fmt, ...) { abort (); }
void CON_Printf (unsigned flags, const char *fmt, ...) { abort (); }
void CL_Muzzle_NewEffect (int index, entity_t *ent) { abort (); }
int CL_Muzzle_EffectTrail (const entity_t *ent, vec3_t from, vec3_t to) { abort (); }
#ifdef GLQUAKE
void R_AddDecal (const vec3_t pos, decal_kind_t kind) { abort (); }
#endif
void R_RocketTrail (vec3_t from, vec3_t to, int type) { abort (); }
void R_RunQuakeEffect (vec3_t p, float r) { abort (); }
void R_RunParticleEffect2 (vec3_t p, vec3_t a, vec3_t b, int c, ptype_t t, int n) { abort (); }
void R_RunParticleEffect4 (vec3_t p, float r, int c, ptype_t t, int n) { abort (); }
void R_RainEffect (vec3_t p, vec3_t s, int x, int y, int z, int c, int n) { abort (); }
void R_SnowEffect (vec3_t p, vec3_t s, int f, vec3_t dir, int n) { abort (); }
void RiderParticle (int count, vec3_t org) { abort (); }
void GravityWellParticle (int count, vec3_t org, int color) { abort (); }

static void read_record (byte *bytes, int len)
{
	static sizebuf_t message;
	SZ_Init (&message, bytes, len);
	message.cursize = len;
	MSG_BeginReadingFrom (&message);
}

static void check_end (void)
{
	assert (MSG_ReadByte () == 0xab && !msg_badread);
}

static void check_type (int index, int type)
{
	assert (cl.Effects[index].type == type);
	assert (!!(cl.active_effects[index / 32] & (1u << (index % 32))) == (type != CE_NONE));
}

static void chunks (int index, int count)
{
	byte record[] = {index, CE_CHUNK, 8,0, 16,0, 24,0, THINGTYPE_WOOD, 0,0, 0,0, 0,0, count, 0xab};
	read_record (record, sizeof(record));
	assert (CL_TryParseEffect () == 0);
	check_end ();
}

static void h2_pool (void)
{
	byte end[] = {15, 0xab};
	CL_ClearEffects ();
	cl.worldmodel = &model;
	cl_numvisedicts = 0;
	for (int i = 0; i < 15; ++i)
		chunks (i, 16);
	chunks (15, 15);
	/* The one remaining entity is acquired and then rolled back. The
	 * untouched tail must not free slot zero out from under effect 0. */
	int before = loads;
	chunks (32, 3);
	check_type (32, CE_NONE);
	assert (loads == before + 1);
	chunks (32, 1);
	check_type (32, CE_CHUNK);
	assert (cl.Effects[32].ef.Chunk.entity_index[0] == 255);
	chunks (33, 1);
	check_type (33, CE_NONE);
	assert (loads == before + 2);
	/* Replacement releases its old child before trying the new group.
	 * Failure leaves the wire index vacant, not restored or half live. */
	chunks (32, 2);
	check_type (32, CE_NONE);
	chunks (32, 1);
	check_type (32, CE_CHUNK);

	read_record (end, sizeof(end));
	CL_EndEffect ();
	check_end ();
	check_type (15, CE_NONE);
	chunks (15, 15);
	check_type (15, CE_CHUNK);
	/* A chunk lives through time_amount == 0 and is freed as a group
	 * on the first tick below zero, even if the visible list is full. */
	host_frametime = 12;
	assert (CL_TryUpdateEffects () == 0 && cl_numvisedicts == 256);
	assert (cl_visedicts[0] != cl_visedicts[255]);
	cl_numvisedicts = MAX_VISEDICTS;
	host_frametime = 0.125;
	assert (CL_TryUpdateEffects () == 0 && cl_numvisedicts == MAX_VISEDICTS);
	check_type (0, CE_NONE);
	check_type (32, CE_NONE);
	before = loads;
	chunks (0, 1);
	check_type (0, CE_NONE);
	assert (loads == before);
	cl_numvisedicts = 0;
	chunks (0, 255);
	check_type (0, CE_CHUNK);
	assert (loads == before + 16 && cl.Effects[0].ef.Chunk.entity_index[0] == 0);
}

static void hw_star (int index)
{
	hw_start_result_t result;
	byte record[21] = {index, 42}; /* HW missile star: point and velocity */
	record[20] = 0xab;
	read_record (record, sizeof(record));
	assert (CL_TryParseHWEffect (record, sizeof(record), &result) == 0);
	assert (result.known_layout && result.wire == -1);
	check_end ();
}

static void hw_pool (void)
{
	int unknown;
	/* Type, origin, velocity, three independent slot IDs and a sentinel. */
	byte volley[] = {53, 40,0, 48,0, 56,0, 64,0, 0,0, 0,0, 85,86,87, 0xab};
	CL_ClearEffects ();
	cl_numvisedicts = 0;
	for (int i = 0; i < 85; ++i)
		hw_star (i);
	assert (hw_starts == 85);
	int before = loads;
	hw_star (85);
	check_type (85, CE_NONE);
	assert (loads == before && hw_starts == 85);
	for (int type = 0; type <= 255; ++type) {
		if (type == 53)
			continue;
		byte invalid[] = {type, 0xab};
		read_record (invalid, sizeof(invalid));
		assert (CL_TryMultiHWEffect (&unknown) == 0 && unknown == type);
		check_end ();
		assert (loads == before && blasts == 0 && hw_starts == 85);
	}
	/* Three separate raven effects, not a single three-child star: the
	 * first succeeds, its siblings fail, and the batch still sparks. */
	for (int cut = 0; cut < 16; ++cut) {
		read_record (volley, cut);
		assert (CL_TryMultiHWEffect (&unknown) == 0 && unknown == -1 && msg_badread);
		assert (loads == before && blasts == 0 && hw_starts == 85);
		check_type (85, CE_NONE);
		check_type (0, CE_HW_MISSILESTAR);
	}
	read_record (volley, sizeof(volley));
	assert (CL_TryMultiHWEffect (&unknown) == 0 && unknown == -1);
	check_end ();
	check_type (85, CE_HW_RAVENPOWER);
	check_type (86, CE_NONE);
	check_type (87, CE_NONE);
	assert (cl.Effects[85].ef.Missile.entity_index == 255);
	assert (loads == before + 1 && blasts == 1 && blast[0] == 5);
	host_frametime = 0.25;
	assert (CL_TryUpdateEffects () == 0 && cl_numvisedicts == 256);
	assert (cl_visedicts[255] == CL_EffectMissileEntity (85, 0));
	byte ends[] = {85, 85, 0, 0xab};
	read_record (ends, 0);
	assert (!CL_EndHWEffect () && msg_badread && msg_readcount == 0);
	check_type (85, CE_HW_RAVENPOWER);
	read_record (ends, sizeof(ends));
	msg_badread = true;
	assert (!CL_EndHWEffect () && msg_readcount == 1 && blasts == 1);
	check_type (85, CE_HW_RAVENPOWER);
	read_record (ends, sizeof(ends));
	assert (CL_EndHWEffect ());
	assert (CL_EndHWEffect ());
	check_type (85, CE_NONE);
	assert (!CL_EffectMissileEntity (85, 0) && blasts == 2 && blast[0] == 7);
	assert (CL_EndHWEffect ());
	check_end ();
	check_type (0, CE_NONE);
	assert (blasts == 2);
	hw_star (87);
	check_type (87, CE_HW_MISSILESTAR);
	assert (cl.Effects[87].ef.Star.entity_index == 0 && hw_starts == 86);
	read_record (volley, sizeof(volley));
	assert (CL_TryMultiHWEffect (&unknown) == 0 && unknown == -1);
	check_end ();
	check_type (85, CE_HW_RAVENPOWER);
	check_type (86, CE_NONE);
	check_type (87, CE_HW_RAVENPOWER);

	/* PF_turneffect: slot, legacy float time, signed origin and velocity. */
	byte turn[] = {85, 0,0,128,63, 8,0, 240,255, 24,0, 32,0, 0,0, 248,255, 0xab};
	raven = CL_EffectMissileEntity (85, 0);
	for (int cut = 0; cut < 17; cut++) {
		read_record (turn, cut);
		assert (!CL_TurnHWEffect () && msg_badread);
		assert (!moves && raven->origin[0] == 5 && cl.Effects[85].ef.Missile.velocity[0] == 8);
	}
	read_record (turn, sizeof(turn));
	assert (CL_TurnHWEffect ());
	check_end ();
	assert (moves == 1 && raven->origin[0] == 1 && raven->origin[1] == -2 && raven->origin[2] == 3);
	assert (cl.Effects[85].ef.Missile.origin[0] == 5);
	assert (cl.Effects[85].ef.Missile.velocity[0] == 4 && cl.Effects[85].ef.Missile.velocity[2] == -1);
	turn[0] = 86; /* vacant slots still consume the full record */
	read_record (turn, sizeof(turn));
	assert (CL_TurnHWEffect () && moves == 1);
	check_end ();
}

static void hw_updates (void)
{
	const int wire[] = {44, 52, 54};
	hw_start_result_t result;
	byte start[] = {255, 49, 8, 0, 16, 0, 24, 0, 0, 0, 7, 0xab};
	byte chain[] = {255, 49, 0x23, 0x41, 0xab};
	CL_ClearEffects ();
	cl_numvisedicts = 0;
	read_record (start, sizeof(start));
	assert (CL_TryParseHWEffect (start, sizeof(start), &result) == 0);
	assert (result.known_layout && result.wire == -1);
	check_end ();
	check_type (255, CE_HW_SCARABCHAIN);
	assert (cl.Effects[255].ef.Chain.origin[0] == 1 && cl.Effects[255].ef.Chain.tag == 7);
	for (int cut = 0; cut < 11; ++cut) {
		read_record (start, cut);
		assert (CL_TryParseHWEffect (start, cut, &result) == 0 && msg_badread);
		assert (msg_readcount == (cut < 2 ? cut : 2));
		assert (cl.Effects[255].ef.Chain.tag == 7);
	}
	byte unknown[] = {255, 200, 0xab};
	read_record (unknown, sizeof(unknown));
	assert (CL_TryParseHWEffect (unknown, sizeof(unknown), &result) == 0);
	assert (!result.known_layout && result.wire == 200);
	check_end ();
	assert (cl.Effects[255].ef.Chain.tag == 7);
	for (int cut = 0; cut < 4; ++cut) {
		read_record (chain, cut);
		assert (CL_UpdateHWEffect () == -1);
		assert (msg_badread && msg_readcount == (cut < 2 ? cut : 2));
		assert (!cl.Effects[255].ef.Chain.owner);
	}
	read_record (chain, sizeof(chain));
	assert (CL_UpdateHWEffect () == -1);
	check_end ();
	assert (cl.Effects[255].ef.Chain.owner == 0x123 && cl.Effects[255].ef.Chain.material == 4);
	assert (cl.Effects[255].ef.Chain.state == 1);

	/* Header-only types include zero, known starts, and unknown IDs. */
	for (int type = 0; type <= 255; ++type) {
		byte header[] = {255, type, 0xab};
		if (type == 44 || type == 49 || type == 52 || type == 54)
			continue;
		read_record (header, sizeof(header));
		assert (CL_UpdateHWEffect () == type);
		check_end ();
		assert (cl.Effects[255].ef.Chain.owner == 0x123);
	}

	/* Late packets for a replaced slot must drain without changing it. */
	for (int t = 0; t < 3; ++t) {
		for (int cmd = 0; cmd < 256; ++cmd) {
			byte record[12] = {255, wire[t], cmd};
			int size = 2 + (t == 2 ? (cmd ? 9 : 8) : ((cmd & 129) == 128 ? 9 : 3));
			record[size] = 0xab;
			for (int cut = 0; cut < size; ++cut) {
				read_record (record, cut);
				assert (CL_UpdateHWEffect () == -1);
				assert (msg_badread && msg_readcount <= cut);
			}
			read_record (record, size + 1);
			assert (CL_UpdateHWEffect () == -1);
			check_end ();
			check_type (255, CE_HW_SCARABCHAIN);
			assert (cl.Effects[255].ef.Chain.owner == 0x123);
		}
	}
	/* Three rendered bolts, but the fifth turned bit adds an unused pose. */
	byte volley[23] = {1, 52, [10] = 3, 17, 16, 7, [22] = 0xab};
	read_record (volley, sizeof(volley));
	assert (CL_TryParseHWEffect (volley, sizeof(volley), &result) == 0);
	assert (result.known_layout && result.wire == -1);
	check_end ();
	check_type (1, CE_HW_XBOWSHOOT);
}

/* The production archive owns main. Wrap only the executable entry point. */
int __wrap_main (void)
{
	h2_pool ();
	hw_pool ();
	hw_updates ();
	puts ("PASS: persistent H2 and HW effect pools");
	return 0;
}
