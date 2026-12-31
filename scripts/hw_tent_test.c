/*
 * Unit tests for the HexenWorld temp-entity parser
 * (engine/hexen2/cl_hw_tent.inc).  GitHub #213.
 *
 * The parser's one hard duty is to consume every svc_temp_entity payload
 * exactly: one byte short or long and everything after it in the packet --
 * reliable svc_update_inv included -- is misread or dropped.  Each case
 * here builds a payload the way gamecode/hc/hw writes it, appends a
 * sentinel byte, parses, and checks the reader stopped exactly on the
 * sentinel.  scripts/hw_tent_layout_check.py derives the fixed sizes from
 * the gamecode writers independently; the sizes below are this test's own
 * copy of that same spec, so the table in the .inc is checked twice.
 *
 * The effects half (cl_hw_tent_fx.inc, part 2 of #213) is driven through
 * the same parser.  Its cases check what can go wrong without a renderer:
 * that every effect still reads exactly its table size, that the explosion
 * pool is fixed and reuses the oldest slot, that entity numbers and skins
 * off the wire are range-checked before they index anything, that a
 * missing model means no explosion rather than a crash, and that a level
 * change or disconnect leaves nothing behind.
 *
 * Build and run:
 *     nix develop --command bash scripts/check-hw-tent.sh
 * Exit status 0 on pass, 1 on any failed assertion.
 */

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int qboolean;
#define true	1
#define false	0
typedef float vec3_t[3];
typedef unsigned char byte;

/* ------------------------------------------------------------------ */
/* stubs for the engine symbols the .inc uses                          */
/* ------------------------------------------------------------------ */

#include "../engine/h2shared/sizebuf.h"

static unsigned char	buf[4096];
sizebuf_t net_message = { .data = buf, .maxsize = sizeof(buf) };
#define buf_len net_message.cursize
extern int msg_readcount;
extern qboolean msg_badread;
extern vec3_t		vec3_origin;

extern int MSG_ReadByte (void);


/* A trace distinguishes a missing call from one left over from the last
 * packet and records the order in which the renderer and mixer see it. */
static struct {
	char calls[8];
	const char *script, *sample;
	float count, radius;
	int color, particles, channel;
} impact;
static void record (char call, const vec3_t pos)
{
	size_t n = strlen (impact.calls);
	if (n < sizeof(impact.calls) - 1)
		impact.calls[n] = pos[0] == 1 && pos[1] == 2 && pos[2] == 3 ? call : '!';
}

int r_partscript_live;
static qboolean script_found;
#ifdef GLQUAKE
enum { DECAL_IMPACT, DECAL_BLOOD, DECAL_SCORCH };
void R_AddDecal (const vec3_t pos, int kind)
{
	record (kind == 0 ? 'I' : kind == 1 ? 'B' : kind == 2 ? 'S' : '!', pos);
}
#endif
qboolean R_PartScript_Effect (const char *name, const vec3_t org,
				     const vec3_t dir, float count, int color)
{
	record (!dir && color == -1 ? 's' : '!', org);
	impact.script = name;
	impact.count = count;
	return script_found;
}

void R_RunParticleEffect (vec3_t o, vec3_t d, int c, int n)
{
	record (d == vec3_origin ? 'p' : d == o ? 'g' : '!', o);
	impact.color = c;
	impact.particles = n;
}
void R_BlobExplosion (vec3_t o) { record ('b', o); }

static int verbose;
static int model_warnings;
#define Con_DPrintf(...) CON_Printf (2, __VA_ARGS__)
void CON_Printf (unsigned flags, const char *fmt, ...)
{
	va_list ap;
	(void)flags;
	if (strstr (fmt, "temp entity model")) model_warnings++;
	if (!verbose)
		return;
	va_start (ap, fmt);
	vprintf (fmt, ap);
	va_end (ap);
}

static int hwte_size_mismatches, cancel_debug, trace_allocs, trace_streams;
int q_snprintf (char *out, size_t size, const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	int written = vsnprintf (out, size, fmt, args);
	va_end (args);
	return written;
}

int Host_TryPacketDebug (const char *text)
{
	if (strstr (text, "bytes, expected")) hwte_size_mismatches++;
	if (!strncmp (text, "HW tent ", 8))
		sscanf (text, "HW tent %*d: alloc'd %d, streams %d", &trace_allocs, &trace_streams);
	Con_DPrintf ("%s", text);
	return cancel_debug;
}

/* --- what cl_hw_tent_fx.inc needs ------------------------------------ */

#define M_PI			3.14159265358979323846
#define DRF_TRANSLUCENT		128
#define MLS_ABSLIGHT		7
#define SCALE_TYPE_UNIFORM	0
#define SCALE_TYPE_XYONLY	8
#define SCALE_ORIGIN_CENTER	0
#define CONTENTS_EMPTY		-1
#define CONTENTS_SOLID		-2
/* Above the pool size on purpose: with every slot linkable, a think
 * function allocating mid-update reuses slots that are already linked,
 * which is the path test 18 has to reach. */
#define MAX_VISEDICTS		512
#define MAX_DYNAMIC_CHANNELS	128
#define MAX_EDICTS		8192
#define HWCL_MAX_ENTITIES	768	/* cl_hw.c */

#define THINGTYPE_GREYSTONE	1
#define THINGTYPE_WOOD		2
#define THINGTYPE_METAL		3
#define THINGTYPE_FLESH		4
#define THINGTYPE_CLAY		6
#define THINGTYPE_LEAVES	7
#define THINGTYPE_HAY		8
#define THINGTYPE_BROWNSTONE	9
#define THINGTYPE_CLOTH		10
#define THINGTYPE_WOOD_LEAF	11
#define THINGTYPE_WOOD_METAL	12
#define THINGTYPE_WOOD_STONE	13
#define THINGTYPE_METAL_STONE	14
#define THINGTYPE_METAL_CLOTH	15
#define THINGTYPE_WEBS		16
#define THINGTYPE_GLASS		17
#define THINGTYPE_ICE		18
#define THINGTYPE_CLEARGLASS	19
#define THINGTYPE_REDGLASS	20
#define THINGTYPE_ACID		21
#define THINGTYPE_METEOR	22
#define THINGTYPE_GREENFLESH	23

typedef enum { pt_static, pt_grav, pt_explode = 5, pt_darken = 25 } ptype_t;
enum { rt_smoke = 1, rt_blood = 2, rt_fireball = 7, rt_ice = 8,
	rt_vorpal = 11, rt_magicmissile = 13, rt_acidball = 16,
	rt_grensmoke = 18, rt_purify = 19 };

#define VectorCopy(a,b)		((b)[0] = (a)[0], (b)[1] = (a)[1], (b)[2] = (a)[2])
#define VectorSet(v,a,b,c)	((v)[0] = (a), (v)[1] = (b), (v)[2] = (c))
#define VectorClear(a)		((a)[0] = (a)[1] = (a)[2] = 0)
#define VectorAdd(a,b,c)	((c)[0] = (a)[0] + (b)[0], (c)[1] = (a)[1] + (b)[1], (c)[2] = (a)[2] + (b)[2])
#define VectorSubtract(a,b,c)	((c)[0] = (a)[0] - (b)[0], (c)[1] = (a)[1] - (b)[1], (c)[2] = (a)[2] - (b)[2])
#define VectorScale(a,s,c)	((c)[0] = (a)[0] * (s), (c)[1] = (a)[1] * (s), (c)[2] = (a)[2] * (s))
#define VectorMA(a,s,b,c)	((c)[0] = (a)[0] + (s) * (b)[0], (c)[1] = (a)[1] + (s) * (b)[1], (c)[2] = (a)[2] + (s) * (b)[2])

static float VectorNormalizeFast (vec3_t v)
{
	float len = sqrtf (v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
	if (len)
	{
		v[0] /= len; v[1] /= len; v[2] /= len;
	}
	return len;
}

static void q_sincosrad (float a, float *s, float *c) { *s = sinf (a); *c = cosf (a); }
static void q_sincosdeg (float a, float *s, float *c) { q_sincosrad (a * (float)M_PI / 180, s, c); }

/* Original C direction calculation, independent of the Rust launch paths. */
static void reference_direction (float angle, float pitch, float speed,
		vec3_t out)
{
	float	sinval, cosval;

	q_sincosrad (angle, &sinval, &cosval);
	out[0] = cosval;
	out[1] = sinval;
	q_sincosrad (pitch, &sinval, &cosval);
	out[0] *= cosval;
	out[1] *= cosval;
	out[2] = sinval;
	VectorScale (out, speed, out);
}

static int basis_calls;
static vec3_t basis_right = {0, -1, 0};
static vec3_t last_basis_angles;
static void AngleVectors (vec3_t angles, vec3_t f, vec3_t r, vec3_t u)
{
	++basis_calls;
	VectorCopy (angles, last_basis_angles);
	VectorSet (f, 1, 0, 0); VectorCopy (basis_right, r); VectorSet (u, 0, 0, 1);
}

typedef struct { const char *name; int numframes; } qmodel_t;
#include "../engine/hexen2/cl_parse_renderer.h"
const cl_parse_renderer_t H2_ParseRenderer = { .numframes = offsetof(qmodel_t, numframes) };
typedef struct { const char *name; } sfx_t;
typedef struct { int contents; } mleaf_t;
typedef struct {
	vec3_t origin;
	float radius, die, decay, minlight;
	int key;
	qboolean dark;
	float color[4];
} dlight_t;
typedef struct
{
	vec3_t origin, angles;
	qmodel_t *model;
	int frame, skinnum, drawflags, abslight, scale;
	byte *colormap;
	int lerp_marker;
} entity_t;

static struct { double time; qmodel_t *worldmodel; } cl;
static struct { int integer; } developer;
static struct { byte *colormap; } vid;
static struct { float gravity; } movevars = { 800 };
static double host_frametime = 0.01;
static entity_t *cl_visedicts[MAX_VISEDICTS];
static int cl_numvisedicts;

/* Mod_ForName: every name loads, with 5 frames, unless models_missing. */
static qboolean models_missing;
static int mod_calls;
static qmodel_t mod_pool[256];
static int mod_pool_used;
static qmodel_t worldmodel = { "maps/test.bsp", 1 };
static qmodel_t *Mod_ForName (const char *name, qboolean crash)
{
	(void)crash;
	mod_calls++;
	if (models_missing)
		return NULL;
	if (mod_pool_used == 256)
		return NULL;
	mod_pool[mod_pool_used].name = name;
	mod_pool[mod_pool_used].numframes = 5;
	return &mod_pool[mod_pool_used++];
}
static int cancel_model;
int Host_TryLoadModel (const char *name, qmodel_t **out)
{
	if (cancel_model) return cancel_model;
	*out = Mod_ForName (name, false);
	return 0;
}

/* The engine's Mod_PointInLeaf Sys_Errors on a NULL model, so any call
 * with one is a crash in the client; counted, and asserted zero. */
static mleaf_t test_leaf = { CONTENTS_EMPTY };
static int null_leaf_calls;
static int leaf_probes;
static vec3_t last_probe;
static int floor_depth = -1, floor_mismatch;
static mleaf_t *Mod_PointInLeaf (vec3_t p, qmodel_t *m)
{
	if (floor_depth >= 0)
	{
		if (p[0] != -10 || p[1] != 20 || p[2] != 31.125f - 16 * leaf_probes)
			floor_mismatch = 1;
		test_leaf.contents = leaf_probes < floor_depth ? CONTENTS_EMPTY : CONTENTS_SOLID;
	}
	leaf_probes++;
	VectorCopy (p, last_probe);
	if (!m)
		null_leaf_calls++;
	return &test_leaf;
}

static int meteor_block, meteor_probes;
static vec3_t meteor_points[10];
static int meteor_empty (vec3_t point)
{
	VectorCopy (point, meteor_points[meteor_probes]);
	return ++meteor_probes != meteor_block;
}

static sfx_t test_sfx[64];
static int sfx_count;
static sfx_t *S_PrecacheSound (const char *name)
{
	sfx_t *sfx = &test_sfx[sfx_count++ & 63];
	sfx->name = name;
	return sfx;
}
static int cancel_at, missing_at;
int Host_TryPrecacheSound (const char *name, sfx_t **out)
{
	if (cancel_at == sfx_count + 1)
		return 1;
	*out = S_PrecacheSound (name);
	if (missing_at == sfx_count)
		*out = NULL;
	return 0;
}
static int cancel_sound, host_status, sound_channel;
static sfx_t *cancel_sample;
static void Host_Propagate (int status) { host_status = status; }
int Host_TrySound (int e, int ch, sfx_t *sfx, vec3_t o, float v, float a)
{
	record (v == 1 && a == 1 && ch == 1 ? 'A' : !ch && v == 1 && a == 1 ? 'a' : '!', o);
	impact.sample = sfx ? sfx->name : NULL;
	impact.channel = e;
	sound_channel = ch;
	return cancel_sample && sfx == cancel_sample ? 3 : cancel_sound;
}

static dlight_t test_dlight;
static dlight_t *CL_AllocDlight (int key) { (void)key; return &test_dlight; }

static int chunk_trail;
static vec3_t trail_start, trail_end;
static int advance_trail;
void R_RocketTrail (vec3_t a, vec3_t b, int t)
{
	VectorCopy (b, trail_end);
	chunk_trail = t;
	VectorCopy (a, trail_start);
	if (advance_trail) a[0] += 8;
}
void R_RunParticleEffect2 (vec3_t o, vec3_t a, vec3_t b, int c, ptype_t e, int n)
{
	if (e == pt_explode && c == 145 && n == 14 &&
		a[0] == -10 && a[1] == -10 && a[2] == -10 && b[0] == 10 && b[1] == 10 && b[2] == 10)
		record ('e', o);
	if (e == pt_darken && n == 20 &&
		a[0] == -40 && a[1] == -40 && a[2] == 10 && b[0] == 40 && b[1] == 40 && b[2] == 40)
	{
		record ('b', o);
		impact.color = c;
	}
}
void R_RunParticleEffect4 (vec3_t o, float r, int c, ptype_t e, int n)
{
	if (e == pt_grav && (r == 3 || r == 50))
	{
		record ('p', o);
		impact.radius = r;
		impact.color = c;
		impact.particles = n;
	}
}
void R_ColoredParticleExplosion (vec3_t o, int c, int r, int n)
{
	record (c == 14 && r == 10 && n == 10 ? 'c' : '!', o);
}
static int sun_trails;
static vec3_t sun_start, sun_end;
void R_SunStaffTrail (vec3_t a, vec3_t b)
{
	VectorCopy (a, sun_start);
	VectorCopy (b, sun_end);
	if (advance_trail) a[2] -= 2;
	++sun_trails;
}

/* Record generated streams and flag any entity
 * number that would have indexed cl_entities out of range. */
static int stream_calls, stream_bad_ent, stream_attached, stream_attach_ok;
static vec3_t last_stream_source, last_stream_dest;
static int last_stream_type, last_stream_flags, last_stream_tag, last_stream_skin;
static float last_stream_duration;
static vec3_t storm_source[5], storm_dest[5];
static qmodel_t *stream_layers[4];
static int storm_refuse = -1;
static qboolean record_stream (int type, int ent, int flags, int tag,
		float duration, int skin, qmodel_t *const models[4],
		const vec3_t source, const vec3_t dest, const vec3_t attach_origin)
{
	if (attach_origin && tag >= 0 && tag < 5)
	{
		VectorCopy (source, storm_source[tag]);
		VectorCopy (dest, storm_dest[tag]);
	}
	if (ent < 0 || ent >= MAX_EDICTS)
		stream_bad_ent++;
	if (!models[0])
		return false;
	if (storm_refuse >= 0 && tag == storm_refuse)
		return false;
	stream_calls++;
	last_stream_type = type;
	last_stream_flags = flags;
	last_stream_tag = tag;
	last_stream_skin = skin;
	last_stream_duration = duration;
	memcpy (stream_layers, models, sizeof(stream_layers));
	VectorCopy (source, last_stream_source);
	VectorCopy (dest, last_stream_dest);
	/* an attached stream must be offset from where the lookup put the
	 * entity (10 20 30 below), not from cl_entities */
	if (flags & 16)
	{
		stream_attached++;
		if (attach_origin && attach_origin[0] == 10 &&
				attach_origin[1] == 20 && attach_origin[2] == 30)
			stream_attach_ok++;
	}
	return true;
}

/* cl_hw.c's lookup.  The index it is handed must already be in range; a
 * call outside [1, HWCL_MAX_ENTITIES) would be an out-of-bounds read of
 * hwcl_server_state there. */
static qboolean entities_present = true;
static int state_calls, state_bad_ent;
int HWCL_EntityStateOrigin (int ent, vec3_t origin)
{
	state_calls++;
	if (ent < 1 || ent >= HWCL_MAX_ENTITIES)
	{
		state_bad_ent++;
		return false;
	}
	if (!entities_present)
		return false;
	VectorSet (origin, 10, 20, 30);
	return true;
}

/* Snapshot every entity as it is linked; test 18 proves none of them is
 * written again before the frame is drawn. */
static entity_t link_snap[MAX_VISEDICTS];
#define HWCL_TENT_LINKED(ent)	(link_snap[cl_numvisedicts - 1] = *(ent))

/* cl_muzzle.c's HexenWorld temp-entity hooks (cl_muzzle_hw, #574): every
 * flyer part is recorded, and no slide is ever drawn here (test 19 checks
 * what the parser hands over; tools/test_hw_muzzle.py the slide itself). */
static struct { int type, slot; unsigned int gen; entity_t *ent; vec3_t origin, velocity; } muzzle_calls[16];
static int muzzle_ncalls;
static void CL_Muzzle_NewHWTEnt (int type, int slot, unsigned int gen, entity_t *ent,
		const vec3_t origin, const vec3_t velocity)
{
	if (muzzle_ncalls < 16)
	{
		muzzle_calls[muzzle_ncalls].type = type;
		muzzle_calls[muzzle_ncalls].slot = slot;
		muzzle_calls[muzzle_ncalls].gen = gen;
		muzzle_calls[muzzle_ncalls].ent = ent;
		VectorCopy (origin, muzzle_calls[muzzle_ncalls].origin);
		VectorCopy (velocity, muzzle_calls[muzzle_ncalls].velocity);
	}
	muzzle_ncalls++;
}
static qboolean CL_Muzzle_HWTEntSlide (int slot, unsigned int gen, entity_t *ent,
		vec3_t origin, vec3_t oldorg, vec3_t real)
{
	(void)slot; (void)gen; (void)ent; (void)origin; (void)oldorg; (void)real;
	return false;
}

#include "../engine/hexen2/cl_hw_tent.inc"

extern int HWCL_TryParseTempEntity (double now, const hwte_inputs_t *inputs);

static int HWCL_ReadTempEntity (double now, int (*draw)(void),
		void (*vectors)(vec3_t, vec3_t, vec3_t, vec3_t))
{
	hwte_inputs_t inputs = hwcl_tent_inputs;
	inputs.draw = draw;
	inputs.vectors = vectors;
	return HWCL_TryParseTempEntity (now, &inputs);
}

/* A missing or unknown type leaves no reliable payload boundary. */
static qboolean HWCL_ParseTempEntity (void)
{
	int status = HWCL_ReadTempEntity (cl.time, rand, AngleVectors);
	if (status == -1)
		return false;
	Host_Propagate (status);
	return true;
}

extern hwcl_explosion_t hwcl_explosions[HWCL_MAX_EXPLOSIONS];
/* Replay alone can seed the lifetime counters across the signed boundary. */
extern int hwcl_tent_allocs, hwcl_tent_streams;
extern unsigned int hwcl_explosion_gen[HWCL_MAX_EXPLOSIONS];
extern qboolean HWCL_TEntLive (int slot, unsigned int gen);
extern hwcl_explosion_t *HWCL_AllocExplosionSlot (qmodel_t *model, double now);
hwcl_explosion_t *HWCL_AllocExplosion (qmodel_t *model);

extern int HWCL_TryEffectModel (int id, qmodel_t **out);
extern int HWCL_TryPrecacheTEntSounds (void);
extern int HWCL_TrySoundChan (int channel, int id, vec3_t pos);
extern sfx_t *hwcl_tent_sfx[HWS_COUNT];

/* Nonnegative routes identify the H2 type already handled in Rust. */
enum { HWTE_ROUTE_TABLE = -1, HWTE_ROUTE_IMPACT = -2, HWTE_ROUTE_BEAM = -3,
       HWTE_ROUTE_UNKNOWN = -4, HWTE_ROUTE_SKIP = -5 };

typedef struct { int route, size; } hwte_plan_t;
extern hwte_plan_t HWCL_TEntRoute (int type, int world_loaded);

static int fixed_size (int type)
{
	return HWCL_TEntRoute (type, true).size;
}

/* ------------------------------------------------------------------ */
/* harness                                                             */
/* ------------------------------------------------------------------ */

#define SENTINEL	0xAB

static int failures, checks;

static qmodel_t *HWCL_TEntModel (int id)
{
	qmodel_t *model = NULL;
	Host_Propagate (HWCL_TryEffectModel (id, &model));
	return model;
}

static hwcl_explosion_t *HWCL_NewExplosion (int model)
{
	qmodel_t		*mod;

	mod = HWCL_TEntModel (model);
	if (!mod)
		return NULL;
	return HWCL_AllocExplosion (mod);
}

static void begin (int type)
{
	memset (&impact, 0, sizeof(impact));
	memset (buf, 0, sizeof(buf));
	buf_len = 0;
	msg_readcount = 0;
	msg_badread = false;
	buf[buf_len++] = (unsigned char)type;
}

static void put_byte (int b) { buf[buf_len++] = (unsigned char)b; }
static void put_short (int s) { put_byte (s & 255); put_byte ((s >> 8) & 255); }
static void put_bytes (int n, int v) { while (n-- > 0) put_byte (v); }
static void put_coord3 (int x, int y, int z) { put_short (x * 8); put_short (y * 8); put_short (z * 8); }

static void expect (int cond, const char *what, int type)
{
	checks++;
	if (!cond)
	{
		failures++;
		printf ("FAIL: type %d: %s (read %d of %d)\n", type, what,
				msg_readcount, buf_len);
	}
}

/* Parse; the reader must accept, stay in bounds and stop on the sentinel. */
static void run_exact (int type, const char *what)
{
	qboolean ok;

	put_byte (SENTINEL);
	ok = HWCL_ParseTempEntity ();
	expect (ok, what, type);
	expect (!msg_badread, "no bad read", type);
	expect (msg_readcount == buf_len - 1 && buf[msg_readcount] == SENTINEL,
			"stopped exactly on the sentinel", type);
}

static void test_impacts (void)
{
	/* H2 has no count byte. HW has one even when the count is zero;
	 * lightning blood instead has a fixed script and particle count. */
	static const struct {
		int type, count, color, particles;
		const char *script, *decal;
	} cases[] = {
		{2, 0, 0, 0, "te_gunshot", ""},
		{2, 1, 0, 20, "te_gunshot", "I"},
		{2, 3, 0, 60, "te_gunshot", "I"},
		{2, 255, 0, 5100, "te_gunshot", "I"},
		{12, 0, 73, 0, "te_blood", ""},
		{12, 3, 73, 60, "te_blood", "B"},
		{12, 128, 73, 2560, "te_blood", "B"},
		{12, 255, 73, 5100, "te_blood", "B"},
		{13, 1, 225, 50, "te_lightningblood", "B"},
	};
	int prev = 0;
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		int type = cases[i].type;
		/* No decal, script or fallback until the final coordinate is complete. */
		for (int bytes = 0; bytes < (type == 13 ? 6 : 7); ++bytes)
		{
			begin (type);
			put_bytes (bytes, 255);
			expect (HWCL_ParseTempEntity () && msg_badread && !impact.calls[0],
					"truncated impact has no renderer side effects", type);
		}
		for (int mode = 0; mode < 3; mode++)
		{
			char expected[4] = "";
			r_partscript_live = mode != 0;
			script_found = mode == 2;
			begin (type);
			if (type != 13)
				put_byte (cases[i].count);
			put_coord3 (1, 2, 3);
			run_exact (type, cases[i].script);
#ifdef GLQUAKE
			strcpy (expected, cases[i].decal);
#endif
			if (mode != 0)
			{
				strcat (expected, "s");
				expect (impact.script && !strcmp (impact.script, cases[i].script) &&
					impact.count == cases[i].count, "script name and impact count", type);
			}
			if (mode != 2)
			{
				strcat (expected, "p");
				expect (impact.color == cases[i].color && impact.particles == cases[i].particles,
					"fallback color and particle count", type);
			}
			expect (!strcmp (impact.calls, expected), "decal, script and fallback order", type);
		}
	}

	/* HW tar has a scorch (unlike H2 tar), then a blob and a sound from
	 * the HW cache. Its negative sound entity cycles, even for a miss. */
	expect (!HWCL_TryPrecacheTEntSounds (), "HW sound bank loaded", 4);
	for (int bytes = 0; bytes < 6; ++bytes)
	{
		begin (HWTE_TAREXPLOSION);
		put_bytes (bytes, 255);
		expect (HWCL_ParseTempEntity () && msg_badread && !impact.calls[0],
			"truncated tar produces no scorch, blob or sound", bytes);
	}
	for (int i = 0; i < 21; i++)
	{
		if (i == 20)
			HWCL_ClearTempEntities ();
		begin (4);
		put_coord3 (1, 2, 3);
		run_exact (4, "tar explosion");
#ifdef GLQUAKE
		expect (!strcmp (impact.calls, "Sba"), "tar scorch, blob and sound", 4);
#else
		expect (!strcmp (impact.calls, "ba"), "tar blob and sound", 4);
#endif
		expect (i == 20 ? !impact.sample :
			impact.sample && !strcmp (impact.sample, "weapons/r_exp3.wav"),
			"tar uses only the current HW precache", 4);
		expect (impact.channel < 0 && impact.channel >= -20 &&
			(!prev || impact.channel == (prev == -20 ? -1 : prev - 1)),
			"tar sound rotates through temp entities", 4);
		prev = impact.channel;
	}
	cancel_sound = 3;
	begin (HWTE_TAREXPLOSION);
	put_coord3 (1, 2, 3);
	run_exact (HWTE_TAREXPLOSION, "cancel tar playback");
	expect (host_status == 3 && strstr (impact.calls, "ba") && !sound_channel,
		"tar cancellation propagates after blob emission", HWTE_TAREXPLOSION);
	prev = impact.channel;
	vec3_t origin = {1, 2, 3};
	Host_Propagate (HWCL_TrySoundChan (1, HWS_BONEPHIT, origin));
	expect (host_status == 3 && sound_channel == 1 &&
		impact.channel == (prev == -20 ? -1 : prev - 1),
		"mixer exit propagates after reserving the explicit channel", 4);
	prev = impact.channel;
	cancel_sound = 0;
	Host_Propagate (HWCL_TrySoundChan (0, HWS_EXPLODE, origin));
	expect (!host_status && !sound_channel && impact.channel == (prev == -20 ? -1 : prev - 1),
		"playback resumes on the next entity after cancellation", 4);

	/* Stop before a partial short, like MSG_ReadShort in msg_io.rs. */
	static const int types[] = {2, 4, 12, 13};
	for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
	{
		int type = types[i], counted = type == 2 || type == 12;
		for (int len = 0; len < 6 + counted; len++)
		{
			int prefix = counted && len > 0;
			begin (type);
			put_bytes (len, 1);
			expect (HWCL_ParseTempEntity () && msg_badread &&
				msg_readcount == 1 + prefix + ((len - prefix) & ~1),
				"short impact stops after last complete field", type);
			expect (!impact.calls[0], "short impact emits nothing", type);
		}
	}
	r_partscript_live = script_found = false;
}

/* Writer-derived payload sizes (bytes after the type byte), from the
 * gamecode/hc/hw writers; -1 = variable, tested separately. */
static const struct { int type, size; } spec[] =
{
	{0, 6}, {1, 6}, {2, 7}, {3, 6}, {4, 6}, {5, 14}, {6, 14}, {7, 6},
	{8, 6}, {9, 14}, {10, 6}, {11, 6}, {12, 7}, {13, 6},
	{25, 16}, {26, 16}, {27, 16}, {28, 16}, {29, 17}, {30, 16}, {31, 16},
	{32, 16},
	{33, 6}, {34, 14}, {35, 13}, {36, 7}, {37, 6}, {38, 6}, {39, 6},
	{40, 14}, {41, 13}, {42, 7}, {43, 2}, {44, 10}, {46, 2}, {47, 6},
	{49, 8}, {50, 8}, {51, 6}, {52, 6}, {53, 6}, {54, 6}, {55, 14},
	{56, 6}, {57, 10}, {58, 10}, {59, 8}, {60, 12}, {61, 10}, {62, 16},
	{63, 6}, {64, 6}, {65, 9}, {66, 6}, {67, 7}, {68, 13}, {69, 10},
	{70, 9}, {71, 9}, {72, 9}, {73, 9}, {74, 9}, {75, 11}, {76, 9},
	{77, 4}, {78, 8}, {79, 9}, {80, 9},
};

/* ------------------------------------------------------------------ */
/* effects (cl_hw_tent_fx.inc)                                         */
/* ------------------------------------------------------------------ */

static void reset_world (void)
{
	HWCL_ClearTempEntities ();
	memset (mod_pool, 0, sizeof(mod_pool));
	mod_pool_used = 0;
	mod_calls = 0;
	models_missing = false;
	entities_present = true;
	test_leaf.contents = CONTENTS_EMPTY;
	cl.time = 100;
	cl.worldmodel = &worldmodel;
	cl_numvisedicts = 0;
	host_frametime = 0.01;
}

static int meteor_roll;
static int draw_meteor (void) { return meteor_roll++; }

static int puff_roll;
static int draw_puff (void) { return puff_roll; }

static void fill_pool (void);

static void test_puff_motion (void)
{
	reset_world ();
	hwcl_explosion_t *parent = HWCL_NewExplosion (HWM_BSPARK);
	VectorSet (parent->origin, 10, 20, 30);
	puff_roll = 0;
	parent->endTime = 5;
	parent->frameFunc = HWCL_TelEffectUpdate;
	int status = HWCL_TryTeleportPuff (parent, 2.4, .1,
			draw_puff, 1.0 / RAND_MAX);
	expect (!status && parent->startTime == 2.4 + .01 && hwcl_explosions[1].frameFunc == HWCL_TelPuffMove,
			"puff schedules parent and installs orbit update", -1);
	hwcl_explosion_t puff = hwcl_explosions[1];
	expect (puff.angles[0] == 10 && puff.angles[1] == 20 && puff.angles[2] == 30 &&
			puff.startTime == 2.4 && puff.endTime == 2.4 + 3.2 && puff.scale == 100 &&
			puff.flags == MLS_ABSLIGHT && puff.abslight == 128, "lit puff retains orbit centre", -1);
	expect (puff.origin[0] == 20 && puff.origin[1] == 20 && puff.origin[2] == 30 &&
			!puff.velocity[0] && puff.velocity[1] == 200 && puff.velocity[2] == 20,
			"puff launches tangent to its orbit", -1);
	VectorCopy (puff.origin, puff.oldorg);
	VectorSet (puff.origin, 16, 28, 30);
	chunk_trail = -1;
	HWCL_TelPuffMove (&puff);
	expect (puff.velocity[0] == -262 && puff.velocity[1] == 184 &&
			puff.velocity[2] >= 20 && puff.velocity[2] <= 21 && chunk_trail == rt_magicmissile &&
			trail_start[0] == 20 && trail_end[0] == 16 && trail_end[1] == 28,
			"puff spirals inward and draws a magic missile trail", -1);
	reset_world ();
	fill_pool ();
	parent = hwcl_explosions;
	VectorSet (parent->origin, 16, 28, 30);
	parent->endTime = 3;
	parent->frameFunc = HWCL_TelEffectUpdate;
	status = HWCL_TryTeleportPuff (parent, 3, .1,
			draw_puff, 1.0 / RAND_MAX);
	puff = *parent;
	expect (!status && puff.frameFunc == HWCL_TelPuffMove && puff.startTime == 3.01 &&
			puff.origin[0] == 10 && !puff.velocity[0] && !puff.velocity[1] &&
			puff.velocity[2] == 20, "replacing the emitter cancels the launch tangent", -1);
	VectorCopy (puff.angles, puff.origin);
	puff.velocity[2] = 39.5f;
	puff_roll = 2;
	HWCL_StepPuff (&puff, draw_puff, .25, HWCL_NormalizeFast);
	expect (!puff.velocity[0] && !puff.velocity[1] && puff.velocity[2] == 40,
			"centred puff keeps vertical speed at forty", -1);
	puff_roll = 1;
	HWCL_StepPuff (&puff, draw_puff, .25, HWCL_NormalizeFast);
	expect (puff.velocity[2] == 30, "puff resets only above forty", -1);
	reset_world ();
}

/* Exercise the wire reader, not just the vector helper. HW uses a 6.28
 * turn, including the intermediate float rounding before model rotation. */
static void test_projectile_bytes (void)
{
	float s[256], c[256], degrees[256];
	int yaw, pitch;
	const int type = HWTE_SWORD_SHOT;

	for (yaw = 0; yaw < 256; yaw++)
	{
		float rad = (float)(yaw * (6.28 / 256));
		s[yaw] = sinf (rad);
		c[yaw] = cosf (rad);
		degrees[yaw] = (float)((rad * 360.0f) / 6.28);
	}
	reset_world ();
	for (yaw = 0; yaw < 256; yaw++)
	for (pitch = 0; pitch < 256; pitch++)
	{
		hwcl_explosion_t *ex = &hwcl_explosions[0];
		vec3_t velocity = {c[yaw] * c[pitch] * 1200, s[yaw] * c[pitch] * 1200,
				   s[pitch] * 1200};
		muzzle_ncalls = 0;
		begin (type);
		put_coord3 (40, 50, 60);
		put_byte (yaw);
		put_byte (pitch);
		put_byte (100);
		run_exact (type, "sword direction packet");
		expect (ex->model && ex->angles[0] == degrees[pitch] &&
			ex->angles[1] == degrees[yaw] && ex->angles[2] == 0 &&
			!memcmp (ex->velocity, velocity, sizeof(velocity)) &&
			muzzle_ncalls == 1 && !memcmp (muzzle_calls[0].velocity, velocity, sizeof(velocity)),
			"sword model and muzzle direction", type);
		if (failures)
		{
			printf ("sword yaw %d pitch %d\n", yaw, pitch);
			return;
		}
		ex->model = NULL;	/* release the first slot for the next packet */
	}
}

/* Every linked entity has a model and is exactly what it was linked as. */
static int visedicts_intact (void)
{
	int i, j;

	for (i = 0; i < cl_numvisedicts; i++)
	{
		if (!cl_visedicts[i] || !cl_visedicts[i]->model)
			return 0;
		if (memcmp (cl_visedicts[i], &link_snap[i], sizeof(entity_t)))
			return 0;
		for (j = 0; j < i; j++)
			if (cl_visedicts[j] == cl_visedicts[i])
				return 0;	/* linked twice */
	}
	return 1;
}

/* Fill the pool: every slot live and drawable, slot 0 the oldest. */
static void fill_pool (void)
{
	int n;
	hwcl_explosion_t *ex;

	for (n = 0; n < HWCL_MAX_EXPLOSIONS; n++)
	{
		ex = HWCL_NewExplosion (HWM_GEN_EXPL);
		ex->startTime = cl.time - 60 + n * 0.1;
		ex->endTime = cl.time + 60;
	}
}

static int live_explosions (void)
{
	int i, n = 0;

	for (i = 0; i < HWCL_MAX_EXPLOSIONS; i++)
		if (hwcl_explosions[i].model)
			n++;
	return n;
}

/* One frame as the client runs it: visedicts reset, then the update. */
static int run_frame (double dt)
{
	cl.time += dt;
	host_frametime = dt;
	cl_numvisedicts = 0;
	HWCL_UpdateTempEntities ();
	return cl_numvisedicts;
}

/* A fixed-size payload whose entity shorts, where it has any, read `ent'. */
static void put_fixed (int type, int size, int ent)
{
	int n;

	begin (type);
	switch (type)
	{
	case HWTE_ICESTORM: case HWTE_LIGHTNING_HAMMER:
		put_short (ent);
		break;
	case HWTE_CUBEBEAM:
		put_short (ent);
		put_short (ent);
		break;
	case HWTE_LIGHTNINGEXPLODE: case HWTE_SUNSTAFF_POWER:
		put_short (ent);
		put_bytes (size - 2, 1);
		break;
	case HWTE_SWORD_EXPLOSION:
		put_coord3 (1, 2, 3);
		put_short (ent);
		break;
	default:
		for (n = 0; n < size; n++)
			put_byte (1 + (n % 7));
	}
}

static void put_gibs (void)
{
	begin (HWTE_PLAYER_DEATH);
	put_coord3 (1, 2, 3);
	put_bytes (4, 10);	/* angle, pitch, force, style */
}

static void spiral_vectors (vec3_t angles, vec3_t forward, vec3_t right, vec3_t up)
{
	AngleVectors (angles, forward, right, up);
	VectorSet (right, .3f, -.4f, .5f);
	VectorSet (up, .7f, .2f, -.3f);
}

static hwcl_explosion_t flame_path[510];
static int flame_count, capture_flames;
static hwcl_explosion_t *pending_flame;

/* Snapshot the last published streak before the next allocation can reuse it. */
static void capture_pending_flame (void)
{
	hwcl_explosion_t *slot = pending_flame;
	pending_flame = NULL;
	if (!slot)
		return;
	expect (slot->model == HWCL_TEntModel (HWM_FLAMESTR) && flame_count < 510,
			"power flame streak model", flame_count);
	if (flame_count < 510)
		flame_path[flame_count++] = *slot;
}

hwcl_explosion_t *HWCL_AllocExplosion (qmodel_t *model)
{
	hwcl_explosion_t *slot;
	if (capture_flames)
		capture_pending_flame ();
	slot = HWCL_AllocExplosionSlot (model, cl.time);
	if (capture_flames)
		pending_flame = slot;
	return slot;
}

static int sound_roll, sound_draws;
static int draw_sound (void) { ++sound_draws; return sound_roll; }

static int zero_grenade_draw (void) { return 0; }
static int max_grenade_draw (void) { return RAND_MAX; }
static int grenade_rolls[3 + 5 * 5], grenade_cursor;
static int grenade_draw (void) { return grenade_rolls[grenade_cursor++]; }

static int run_fragment (hwcl_explosion_t *ex, int frames, int rising)
{
	ex->model->numframes = frames;
	ex->exflags = rising ? HWEX_RISING : 0;
	return HWCL_TryGrenadeFragment (ex, 100, grenade_draw, RAND_MAX);
}

static int capture_burst, burst_stop, burst_count;
static vec3_t burst_source[10], burst_dest[10];
static int capture_bolt (int type, int ent, int flags, int tag, float duration,
		int skin, qmodel_t *const models[4], const vec3_t source,
		const vec3_t dest, const vec3_t attachment)
{
	if (ent != 17 || tag != burst_count || tag < 0 || tag >= 10 ||
			type != HWTE_STREAM_LIGHTNING || flags != tag || duration != .5f ||
			skin || !models[0] || attachment)
	{
		burst_count = -1;
		return 0;
	}
	VectorCopy (source, burst_source[tag]);
	VectorCopy (dest, burst_dest[tag]);
	++burst_count;
	return tag != burst_stop;
}

enum { HWBEAM_SUN, HWBEAM_POWER, HWBEAM_BURST, HWBEAM_CUBE, HWBEAM_STORM, HWBEAM_CHAIN };
int HWCL_ReplayBeam (int type, int ent, int flags, int tag, float duration,
		int skin, qmodel_t *const models[4], const vec3_t source,
		const vec3_t dest, const vec3_t attachment)
{
	if (capture_burst)
		return capture_bolt (type, ent, flags, tag, duration, skin, models, source, dest, attachment);
	return record_stream (type, ent, flags, tag, duration, skin, models, source, dest, attachment);
}

extern int HWCL_TryBeam (int profile, int ent, int tag, const vec3_t source, const vec3_t dest,
		const vec3_t attach_origin, int *created, int (*draw)(void));

static void test_effects (void)
{
	static const int bad_ents[] = {-1, -32768, 0, HWCL_MAX_ENTITIES,
			HWCL_MAX_ENTITIES + 1, 32767};
	size_t i, b;
	int n, r, allocs, calls;
	hwcl_explosion_t *ex;

	reset_world ();
	static const struct { int profile, type, tag, flags; float duration; } beams[] = {
		{HWBEAM_SUN, HWTE_STREAM_SUNSTAFF1, 0, 16, .5f},
		{HWBEAM_SUN, HWTE_STREAM_SUNSTAFF1, 3, 3, .5f},
		{HWBEAM_POWER, HWTE_STREAM_SUNSTAFF2, 0, 0, .8f},
		{HWBEAM_BURST, HWTE_STREAM_LIGHTNING, 4, 4, .5f},
		{HWBEAM_CHAIN, HWTE_STREAM_LIGHTNING, 4, 4, .3f},
		{HWBEAM_CUBE, HWTE_STREAM_COLORBEAM, 0, 0, .1f},
		{HWBEAM_STORM, HWTE_STREAM_ICECHUNKS, 2, 18, .3f}
	};
	for (i = 0; i < sizeof(beams) / sizeof(beams[0]); ++i)
	{
		vec3_t start = {1, 2, 3}, end = {4, 5, 6};
		const int primary[] = {HWM_STSUNSF1, HWM_STSUNSF2, HWM_STLGHTNG, HWM_STCLRBM, HWM_STICE};
		int type = beams[i].type;
		srand (42);
		int skin = type == HWTE_STREAM_COLORBEAM ? rand () % 5 : 0;
		int next = rand ();
		srand (42);
		int created;
		expect (!HWCL_TryBeam (beams[i].profile, 5, beams[i].tag, start, end,
			(beams[i].flags & 16) ? start : NULL, &created, rand) && created &&
			stream_layers[0] == HWCL_TEntModel (primary[type - HWTE_STREAM_SUNSTAFF1]),
			"generated stream primary model", type);
		expect (last_stream_type == type && last_stream_tag == beams[i].tag &&
			last_stream_flags == beams[i].flags && last_stream_duration == beams[i].duration &&
			last_stream_skin == skin && rand () == next, "generated beam profile and draw order", type);
		if (type <= HWTE_STREAM_SUNSTAFF2)
			expect (stream_layers[1] == HWCL_TEntModel (type == HWTE_STREAM_SUNSTAFF1 ? HWM_STSUNSF2 : HWM_STSUNSF1) &&
				stream_layers[2] == HWCL_TEntModel (HWM_STSUNSF3) && stream_layers[3] == HWCL_TEntModel (HWM_STSUNSF4),
				"generated sunstaff swaps only its first two layers", type);
		else
			expect (!stream_layers[1] && !stream_layers[2] && !stream_layers[3], "single-layer stream", type);
	}

	/* A powered beam must look up model 2 first, not just swap after loading. */
	for (int power = 0; power <= 1; ++power)
	{
		reset_world ();
		stream_calls = 0;
		cancel_model = 3;
		int created;
		int status = HWCL_TryBeam (power ? HWBEAM_POWER : HWBEAM_SUN, 5, 1,
				vec3_origin, vec3_origin, NULL, &created, rand);
		cancel_model = 0;
		expect (!created && !stream_calls && status == 3,
				"cancelled layer never publishes a beam", power);
		expect (!HWCL_TEntModel (power ? HWM_STSUNSF2 : HWM_STSUNSF1) &&
				HWCL_TEntModel (power ? HWM_STSUNSF1 : HWM_STSUNSF2) &&
				HWCL_TEntModel (HWM_STSUNSF3) && HWCL_TEntModel (HWM_STSUNSF4),
				"beam cancellation stops at first model in draw order", power);
	}

	/* 8. every fixed type still reads exactly its table size through its
	 * effect: with models, without them, and with no entity found */
	for (r = 0; r < 3; r++)
	{
		reset_world ();
		models_missing = (r == 1);
		entities_present = (r != 2);
		for (i = 0; i < sizeof(spec) / sizeof(spec[0]); i++)
		{
			if (spec[i].type >= HWTE_COUNT || !fixed_size (spec[i].type))
				continue;
			put_fixed (spec[i].type, spec[i].size, 5);
			run_exact (spec[i].type, "effect reads its table size");
			run_frame (0.01);
		}
	}
	expect (hwte_size_mismatches == 0, "no effect read off its table size", -1);

	/* Cache a miss for one colour only. Surviving puffs keep their slots
	 * in the fan, and the sound still plays even without any sprites. */
	for (r = 0; r < 2; ++r)
	for (int missing = 0; missing < 4; ++missing)
	{
		int type = r ? HWTE_HWRAVENDIE : HWTE_HWRAVENEXPLODE;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "raven sound bank", type);
		for (int bytes = 0; bytes < 6; ++bytes)
		{
			begin (type);
			put_bytes (bytes, 255);
			expect (HWCL_ParseTempEntity () && msg_badread && !impact.calls[0] && !live_explosions (),
					"partial raven origin produces neither smoke nor sound", type);
		}
		if (missing)
		{
			models_missing = true;
			if (missing & 1) HWCL_TEntModel (HWM_WHTSMK1);
			if (missing & 2) HWCL_TEntModel (HWM_REDSMK1);
			models_missing = false;
		}
		begin (type);
		put_coord3 (10, 20, 30);
		run_exact (type, "raven smoke");
		expect (sound_channel == 1 && impact.sample &&
				!strcmp (impact.sample, r ? "raven/death.wav" : "raven/ravengo.wav"),
				"raven variant plays its channel-one sound", type);
		n = 0;
		for (int puff = 0; puff < 3; ++puff)
		{
			int red = r && puff == 1;
			if (missing & (red ? 2 : 1))
				continue;
			ex = &hwcl_explosions[n++];
			expect (ex->model == HWCL_TEntModel (red ? HWM_REDSMK1 : HWM_WHTSMK1) &&
					!ex->flags && ex->origin[0] == 10 && ex->origin[1] == 20 && ex->velocity[0] == 0 &&
					ex->origin[2] == (r ? 30 : 30 - 5 * puff) && ex->velocity[2] == (r ? -10 : 8) &&
					ex->velocity[1] == (r ? 8 - 8 * puff : 0) && ex->startTime == cl.time &&
					ex->endTime == cl.time + 0.5, "raven fan or rising stack", type);
		}
		expect (live_explosions () == n, "only available smoke colours spawn", type);
	}

	for (int dying = 0; dying <= 1; ++dying)
	for (int stage = 0; stage < 3; ++stage)
	{
		if (!dying && stage == 1) continue; /* no red layer */
		int type = dying ? HWTE_HWRAVENDIE : HWTE_HWRAVENEXPLODE;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "raven cancellation bank", type);
		if (stage == 1) HWCL_TEntModel (HWM_WHTSMK1);
		host_status = 0;
		cancel_model = stage < 2 ? 3 : 0;
		cancel_sound = stage == 2 ? 3 : 0;
		begin (type);
		put_coord3 (1, 2, 3);
		run_exact (type, "cancel raven effect");
		cancel_model = cancel_sound = 0;
		expect (host_status == 3 && live_explosions () == (stage == 2 ? 3 : stage) &&
				(impact.sample != NULL) == (stage == 2) && (stage == 2 || !impact.calls[0]),
				"raven cancellation retains only completed layers", stage);
		if (stage == 1)
			expect (hwcl_explosions[0].velocity[1] == 8, "first white puff survives red cancellation", type);
	}

	/* 9. the pool: fixed size, free slots first, then the oldest start */
	reset_world ();
	for (n = 0; n < HWCL_MAX_EXPLOSIONS; n++)
	{
		ex = HWCL_NewExplosion (HWM_GEN_EXPL);
		ex->startTime = 50 + n;
		ex->endTime = 200;
	}
	expect (live_explosions () == HWCL_MAX_EXPLOSIONS, "pool fills", -1);
	hwcl_explosions[57].startTime = 10;	/* the oldest */
	hwcl_explosions[58].startTime = 10;
	hwcl_explosion_gen[57] = ~0u;
	expect (!HWCL_TEntLive (-1, 0) && !HWCL_TEntLive (HWCL_MAX_EXPLOSIONS, 0),
			"out-of-range muzzle slots are not live", -1);
	expect (HWCL_TEntLive (57, ~0u), "old muzzle allocation is live", 57);
	hwcl_explosions[57].frameFunc = HWCL_ChunkThink;
	hwcl_explosions[57].data = 42;
	hwcl_explosions[57].drawn = true;
	hwcl_explosions[57].trail = rt_fireball;
	ex = HWCL_AllocExplosion (NULL);
	expect (ex == &hwcl_explosions[57] && !hwcl_explosion_gen[57],
			"oldest tie reuses the first slot and wraps its generation", -1);
	expect (!ex->model && !ex->frameFunc && ex->startTime == 0 && ex->endTime == 0 &&
			!ex->data && !ex->drawn && !ex->trail, "a reused slot comes back zeroed", -1);
	expect (!HWCL_TEntLive (57, 0), "matching generation without model is retired", 57);
	{
		vec3_t saved = {10, 20, 30};
		entity_t ent = {0};
		entity_t *entries[1] = {NULL};
		int count = 0;
		const hwcl_explosion_list_t list = {entries, &count, 1, sizeof(ent)};
		byte palette = 0;
		ex->origin[0] = 42;
		expect (!HWCL_FinishExplosion (57, 0, cl.time, saved, &ent, &list, 0, NULL) &&
				ex->origin[0] == 10 && saved[0] == 42, "retired shot restores without drawing", 57);
		ex->model = &worldmodel;
		ex->startTime = cl.time + 1;
		expect (!HWCL_FinishExplosion (57, 0, cl.time, saved, &ent, &list, 0, NULL) &&
				ex->origin[0] == 42 && saved[0] == 10, "delayed shot restores without drawing", 57);
		expect (!HWCL_FinishExplosion (57, ~0u, ex->startTime, saved, &ent, &list, 0, NULL) &&
				ex->origin[0] == 42 && saved[0] == 10, "recycled slot rejects old draw and restore", 57);
		expect (!count && !entries[0], "rejected frames leave the list untouched", 57);
		count = 1;
		expect (HWCL_FinishExplosion (57, 0, ex->startTime, saved, &ent, &list, 0, NULL) == HWCL_DRAW_SKIP &&
				ex->origin[0] == 10 && saved[0] == 42 && !ex->drawn && count == 1 && !entries[0],
				"full list restores slide and defers first draw", 57);
		ex->angles[1] = 90;
		ex->flags = MLS_ABSLIGHT | DRF_TRANSLUCENT;
		ex->abslight = 173;
		ex->scale = 75;
		ex->skin = 2;
		count = 0;
		expect (HWCL_FinishExplosion (57, 0, ex->startTime, saved, &ent, &list, 3, &palette) == HWCL_DRAW_FIRST &&
				ent.origin[0] == 10 && ex->origin[0] == 42 && ent.angles[1] == 90 && ent.model == &worldmodel &&
				ent.frame == 3 && ent.skinnum == 2 && ent.drawflags == ex->flags && ent.abslight == 173 &&
				ent.scale == 75 && ent.colormap == &palette, "publish slid shot at start time", 57);
		ex->flags = DRF_TRANSLUCENT;
		ent.lerp_marker = 19;
		expect (count == 1 && entries[0] == &ent, "publish one renderer pointer", 57);
		count = 0;
		expect (HWCL_FinishExplosion (57, 0, ex->startTime, NULL, &ent, &list, 4, NULL) == HWCL_DRAW_REPEAT &&
				ent.origin[0] == 42 && ent.frame == 4 && !ent.abslight && !ent.colormap && ent.lerp_marker == 19,
				"repeat draw refreshes lighting and preserves interpolation", 57);
	}
	expect (HWCL_TEntLive (57, 0) && !HWCL_TEntLive (57, ~0u),
			"only the new muzzle allocation survives generation wrap", 57);
	hwcl_explosions[90].model = NULL;
	expect (HWCL_AllocExplosion (&worldmodel) == &hwcl_explosions[90] &&
			hwcl_explosions[90].model == &worldmodel, "a free slot wins and receives the model", -1);
	for (n = 0; n < HWCL_MAX_EXPLOSIONS; n++)
		hwcl_explosions[n].startTime = cl.time + 5;	/* all in the future */
	expect (HWCL_AllocExplosion (&worldmodel) == &hwcl_explosions[0],
			"nothing older than now: slot 0, as the original", -1);
	for (n = 0; n < 500; n++)
	{
		ex = HWCL_NewExplosion (HWM_SM_EXPLD);
		expect (ex >= hwcl_explosions && ex < hwcl_explosions + HWCL_MAX_EXPLOSIONS,
				"allocation stays in the pool", -1);
		ex->startTime = cl.time - n;
	}
	expect (live_explosions () == HWCL_MAX_EXPLOSIONS,
			"overflow reuses, never grows", -1);
	{
		unsigned int generation = hwcl_explosion_gen[0];
		int total = hwcl_tent_allocs;
		HWCL_ClearTempEntities ();
		expect (!live_explosions () && hwcl_tent_allocs == total,
				"map clear frees effects without resetting allocation totals", -1);
		expect (HWCL_AllocExplosion (&worldmodel) == hwcl_explosions &&
				hwcl_explosion_gen[0] == generation + 1 && hwcl_tent_allocs == total + 1,
				"first post-clear allocation advances the prior slot generation", -1);
	}

	for (int ice = 0; ice <= 1; ++ice)
	for (int bytes = 0; bytes < 7; ++bytes)
	{
		int type = ice ? HWTE_ICEHIT : HWTE_HWBONEPOWER2;
		reset_world ();
		begin (type);
		if (!ice) put_byte (0);
		put_coord3 (1, 2, 3);
		if (ice) put_byte (1);
		buf_len = 1 + bytes;
		expect (HWCL_ParseTempEntity () && msg_badread && !live_explosions () && !impact.calls[0],
				"short bone and ice hits have no audiovisual effects", type);
	}

#ifdef GLQUAKE
	for (int ice = 0; ice <= 1; ++ice)
	for (int variant = 0; variant <= 255; ++variant)
	{
		int type = ice ? HWTE_ICEHIT : HWTE_HWBONEPOWER2;
		reset_world ();
		begin (type);
		if (!ice) put_byte (variant);
		put_coord3 (1, 2, 3);
		if (ice) put_byte (variant);
		run_exact (type, "bone and ice decal variant");
		expect ((impact.calls[0] == 'I') == (variant == ice) && !strpbrk (impact.calls, "BS"),
				"only bone and ice wall hits leave impact marks", variant);
	}
#endif

	for (int ice = 0; ice <= 1; ++ice)
	for (int variant = 0; variant <= 255; ++variant)
	{
		int type = ice ? HWTE_ICEHIT : HWTE_HWBONEPOWER2;
		reset_world ();
		begin (type);
		if (!ice) put_byte (variant);
		put_coord3 (1, 2, 3);
		if (ice) put_byte (variant);
		run_exact (type, "projectile decal variant");
		if (ice)
			expect (variant ? !strpbrk (impact.calls, "ce") : !strncmp (impact.calls, "ce", 2),
					"only ice flesh hits launch a colored blast then a particle box", variant);
#ifdef GLQUAKE
		expect ((impact.calls[0] == 'I') == (variant == ice),
				"only wall hits mark before other effects", variant);
#else
		expect (!strchr (impact.calls, 'I'), "software skips projectile marks", variant);
#endif
	}

	for (int ice = 0; ice <= 1; ++ice)
	{
		int type = ice ? HWTE_ICEHIT : HWTE_HWBONEPOWER2;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "hit playback sound bank", type);
		cl.time = 23.625;
		int frames = ice ? 9 : 3;
		HWCL_TEntModel (ice ? HWM_ICEHIT : HWM_WHTSMK1)->numframes = frames;
		begin (type);
		if (!ice) put_byte (1);
		put_coord3 (1, 2, 3);
		if (ice) put_byte (0);
		srand (42);
		int next = rand ();
		srand (42);
		host_status = 0;
		cancel_sound = 3;
		run_exact (type, "cancel hit playback");
		cancel_sound = 0;
		expect (host_status == 3 && sound_channel == !ice && live_explosions () == 1 &&
				!strchr (impact.calls, 'p') && rand () == next,
				"cancelled playback keeps sprite but skips bone palette", type);
		expect (hwcl_explosions[0].startTime == cl.time &&
				hwcl_explosions[0].endTime == cl.time + frames * .1,
				"cancelled playback preserves the selected sprite clock", type);
	}

	/* Cancel smoke, the shard group, or the flash after a full shatter. */
	for (int stage = 0; stage < 3; ++stage)
	{
		int type = stage ? HWTE_ICEHIT : HWTE_HWBONEPOWER2;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "hit cancellation sound bank", stage);
		if (stage == 2)
			HWCL_TEntModel (HWM_SHARD);
		begin (type);
		if (!stage) put_byte (1);
		put_coord3 (1, 2, 3);
		if (stage) put_byte (2);
		srand (42);
		int shards = stage == 2 ? 9 : 0;
		for (n = 0; n < shards * 10; ++n) (void)rand ();
		int next = rand ();
		srand (42);
		host_status = 0;
		cancel_model = 3;
		run_exact (type, "cancel hit layer");
		cancel_model = 0;
		expect (host_status == 3 && live_explosions () == shards && !impact.calls[0] &&
				rand () == next, "cancelled layer preserves only completed shards", stage);
		if (stage == 1)
			expect (HWCL_TEntModel (HWM_ICEHIT) != NULL, "cancelled shards skip flash lookup", stage);
	}

	static const int point_types[] = {HWTE_DRILLA_EXPLODE, HWTE_BIGGRENADE, HWTE_AXE_BOUNCE};
	for (i = 0; i < sizeof(point_types) / sizeof(point_types[0]); ++i)
	{
		int type = point_types[i];
		reset_world ();
		for (int bytes = 0; bytes < 6; ++bytes)
		{
			begin (type);
			put_bytes (bytes, 1);
			expect (HWCL_ParseTempEntity () && msg_badread && !impact.calls[0] &&
					!mod_calls && !live_explosions (), "short point impact has no effects", type);
		}
		for (int cancel = 0; cancel <= 1; ++cancel)
		{
			reset_world ();
			expect (!HWCL_TryPrecacheTEntSounds (), "point impact sounds", type);
			host_status = 0;
			models_missing = !cancel;
			cancel_model = cancel ? 3 : 0;
			begin (type);
			put_coord3 (1, 2, 3);
			run_exact (type, "point impact model failure");
			cancel_model = 0;
			expect (host_status == (cancel ? 3 : 0) && !live_explosions () &&
					(impact.sample != NULL) == (!cancel && type != HWTE_BIGGRENADE),
					"only model cancellation suppresses point impact sound", type);
#ifdef GLQUAKE
			expect (impact.calls[0] == (type == HWTE_AXE_BOUNCE ? 'I' : 'S'),
					"point mark precedes model lookup", type);
#endif
			if (type == HWTE_BIGGRENADE)
				expect (strchr (impact.calls, 'g') && impact.color == 225 && impact.particles == 1024,
						"grenade particles precede model lookup", type);
		}
	}

	for (i = 0; i < sizeof(point_types) / sizeof(point_types[0]); ++i)
	{
		int type = point_types[i];
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "point playback bank", type);
		begin (type);
		put_coord3 (1, 2, 3);
		host_status = 0;
		cancel_sound = 3;
		run_exact (type, "cancel point playback");
		cancel_sound = 0;
		expect (live_explosions () == 1 && (type == HWTE_BIGGRENADE ?
				!host_status && !impact.sample : host_status == 3 && !sound_channel && impact.sample),
				"point playback follows placement and skips silent grenades", type);
	}

	static const struct { int type, model; } impacts[] = {
		{HWTE_DRILLA_EXPLODE, HWM_GEN_EXPL}, {HWTE_BIGGRENADE, HWM_SM_EXPLD},
		{HWTE_HWBONEPOWER2, HWM_WHTSMK1}, {HWTE_ICEHIT, HWM_ICEHIT},
		{HWTE_AXE_BOUNCE, HWM_SPARK}
	};
	for (i = 0; i < sizeof(impacts) / sizeof(impacts[0]); ++i)
	for (r = 0; r < 2; ++r)
	{
		int type = impacts[i].type, lit = type == HWTE_AXE_BOUNCE;
		reset_world ();
		models_missing = r;
		if (!r)
			HWCL_TEntModel (impacts[i].model)->numframes = 7;
		begin (type);
		if (type == HWTE_HWBONEPOWER2)
			put_byte (1);
		put_coord3 (1, 2, 3);
		if (type == HWTE_ICEHIT)
			put_byte (0);
		run_exact (type, "impact sprite");
		expect (live_explosions () == !r, "missing impact consumes no slot", type);
		if (r)
			continue;
		ex = hwcl_explosions;
		expect (ex->origin[0] == 1 && ex->origin[1] == 2 && ex->origin[2] == 3 &&
			ex->startTime == cl.time && ex->endTime == cl.time + 7 * (lit ? .05 : .1) &&
			ex->flags == (lit ? MLS_ABSLIGHT : 0), "impact uses model clock and lighting", type);
		if (type == HWTE_BIGGRENADE)
			expect (ex->frameFunc == HWCL_MultiGrenadeThink && ex->data == 250, "grenade keeps think", type);
	}

	for (int power = 0; power <= 1; ++power)
	{
		int type = power ? HWTE_HWBONEPOWER : HWTE_HWBONEPOWER2;
		reset_world ();
		models_missing = true;
		begin (type);
		put_byte (255);
		put_coord3 (1, 2, 3);
		if (power) put_coord3 (1, 0, 0);
		srand (19);
		run_exact (type, "bone particles without sprites");
		srand (19);
		expect (impact.radius == (power ? 50 : 3), "bone power particle radius", type);
		expect (impact.color == 368 + rand () % 16 && impact.particles == (power ? 10 : 7) &&
			strstr (impact.calls, power ? "pA" : "Ap"), "bone particle count, palette and sound order", type);
	}

	for (int power = 0; power <= 1; ++power)
	for (int bytes = 0; bytes < (power ? 13 : 7); ++bytes)
	{
		reset_world ();
		begin (power ? HWTE_HWBONEPOWER : HWTE_HWBONERIC);
		put_bytes (bytes, 1);
		expect (HWCL_ParseTempEntity () && msg_badread && !impact.calls[0] &&
				!mod_calls && !live_explosions (), "short bone packet has no effects", bytes);
	}

	/* Cancel the flash, first ghost or first shard, respectively. */
	for (int stage = 0; stage < 3; ++stage)
	{
		reset_world ();
		if (stage) HWCL_TEntModel (HWM_SM_EXPLD);
		begin (HWTE_HWBONEPOWER);
		put_byte (stage == 1);
		put_coord3 (1, 2, 3);
		put_coord3 (0, 0, 0);
		host_status = 0;
		cancel_model = 3;
		srand (42);
		run_exact (HWTE_HWBONEPOWER, "cancel bone model");
		cancel_model = 0;
		int next = rand ();
		srand (42);
		int draws = 1 + (stage == 0 ? 0 : stage == 1 ? 3 : 6);
		for (n = 0; n < draws; ++n) (void)rand ();
		expect (host_status == 3 && live_explosions () == (stage != 0) && next == rand () &&
				impact.particles == 10 && !strchr (impact.calls, 'A'),
				"cancelled bone load keeps earlier effects and skips sound", stage);
	}

	reset_world ();
	expect (!HWCL_TryPrecacheTEntSounds (), "bone power sound bank", -1);
	begin (HWTE_HWBONEPOWER);
	put_byte (2);
	put_coord3 (1, 2, 3);
	put_coord3 (0, 0, 0);
	host_status = 0;
	cancel_sound = 3;
	run_exact (HWTE_HWBONEPOWER, "cancel bone power sound");
	cancel_sound = 0;
	expect (host_status == 3 && live_explosions () == 23 && sound_channel == 1 &&
			impact.sample == hwcl_tent_sfx[HWS_BONEPHIT]->name && strstr (impact.calls, "pA"),
			"cancelled bone sound keeps flash, ghosts and shards", -1);

	/* A miss terminates only that group, not the other model's launch. */
	for (int missing_ghost = 0; missing_ghost <= 1; ++missing_ghost)
	{
		reset_world ();
		models_missing = true;
		HWCL_TEntModel (missing_ghost ? HWM_GHOST : HWM_BONESHRD);
		models_missing = false;
		begin (HWTE_HWBONEPOWER);
		put_byte (2);
		put_coord3 (10, 20, 30);
		put_coord3 (0, 0, 0);
		srand (42);
		run_exact (HWTE_HWBONEPOWER, "one missing bone model");
		int next = rand ();
		srand (42);
		int draws = 1 + (missing_ghost ? 3 + 20 * 13 : 2 * 3 + 6);
		for (n = 0; n < draws; ++n) (void)rand ();
		expect (next == rand () && live_explosions () == (missing_ghost ? 21 : 3) &&
			hwcl_explosions[1].model == HWCL_TEntModel (missing_ghost ? HWM_BONESHRD : HWM_GHOST),
			"bone groups fail independently and preserve draw order", missing_ghost);
	}

	/* A missing model stops its own group after the pre-allocation draws. */
	for (r = 0; r < 5; ++r)
	{
		int ghosts = r == 0 ? 0 : r == 3 ? 1 : r == 4 ? 255 : 2, next;
		reset_world ();
		allocs = hwcl_tent_allocs;
		models_missing = r == 2;
		if (r == 1)
		{
			cl.time = 7.25;
			HWCL_TEntModel (HWM_GHOST)->numframes = 10;
		}
		begin (HWTE_HWBONEPOWER);
		put_byte (ghosts);
		put_coord3 (10, 20, 30);
		put_coord3 (1, -2, 3);
		srand (42);
		run_exact (HWTE_HWBONEPOWER, "bone impact");
		next = rand ();
		srand (42);
		(void)rand (); /* particle colour */
		if (models_missing)
		{
			for (n = 0; n < 3 + 6; ++n) (void)rand ();
			expect (!live_explosions () && rand () == next, "missing ghost and shard draw order", r);
			continue;
		}
		expect (hwcl_tent_allocs - allocs == 21 + ghosts, "bone impact allocation count", r);
		if (ghosts == 255)
		{
			for (n = 0; n < ghosts * 3 + 20 * 13; ++n) (void)rand ();
			expect (live_explosions () == HWCL_MAX_EXPLOSIONS && rand () == next,
				"maximum ghost count finishes shards after pool reuse", r);
			continue;
		}
		expect (live_explosions () == 21 + ghosts, "bone impact counts", r);
		ex = hwcl_explosions;
		expect (ex->origin[0] == 4 && ex->origin[1] == 32 && ex->origin[2] == 12 &&
			ex->data == 250 && !ex->frameFunc && ex->endTime == cl.time + .5,
			"bone flash backs up six direction units", r);
		for (n = 0; n < ghosts; ++n)
		{
			int x = rand () % 40 - 20;
			int y = rand () % 40 - 20;
			int z = rand () % 40 - 20;
			ex = &hwcl_explosions[1 + n];
			expect (ex->origin[0] == 2 + x && ex->origin[1] == 36 + y && ex->origin[2] == 6 + z &&
					ex->velocity[2] == z + 30 && ex->flags == (DRF_TRANSLUCENT | MLS_ABSLIGHT) &&
					ex->data == 250 && !ex->frameFunc && ex->startTime == cl.time &&
					ex->endTime == cl.time + (r == 1 ? 1.0 : 0.5),
					"ghost offset, rise and independent model duration", n);
		}
		for (n = 0; n < 20; ++n)
		{
			ex = &hwcl_explosions[1 + ghosts + n];
			for (int j = 0; j < 3; ++j)
			{
				int speed = 300 + rand () % 400;
				expect (ex->velocity[j] == (rand () % 2 ? -speed : speed), "shard velocity", n);
			}
			expect (ex->endTime == cl.time + (rand () % 50) / 100.0 &&
				ex->origin[0] == 10 && ex->origin[1] == 20 && ex->origin[2] == 30 &&
					ex->flags == (HWEX_ROTATE | HWEX_COLLIDE) && !ex->exflags &&
					ex->data == 250,
					"unspun shard lifetime and draw flags", n);
			for (int j = 0; j < 3; ++j)
				expect (ex->angles[j] == rand () % 700, "shard orientation", n);
			for (int j = 0; j < 3; ++j)
				expect (ex->avel[j] == rand () % 700, "shard angular velocity", n);
		}
		expect (rand () == next, "bone impact RNG cursor", r);
		/* Hold all shards alive through an open step and a blocked step,
		 * independent of their random lifetimes. Ghosts and flash never probe. */
		for (n = 0; n < 20; ++n)
			hwcl_explosions[1 + ghosts + n].endTime = cl.time + 1;
		leaf_probes = 0;
		test_leaf.contents = CONTENTS_EMPTY;
		expect (run_frame (.0625) == 21 + ghosts && leaf_probes == 20 &&
				last_probe[0] == 10 + ex->velocity[0] * .0625,
				"shards probe the moved position in open air", r);
		test_leaf.contents = CONTENTS_SOLID;
		expect (run_frame (.0625) == 21 + ghosts && leaf_probes == 40 &&
				last_probe[0] == 10 + ex->velocity[0] * .125,
				"shards draw on the contact frame", r);
		expect (run_frame (.0625) == 1 + ghosts && leaf_probes == 40 && !ex->model,
				"only flash and ghosts survive contact", r);
		test_leaf.contents = CONTENTS_EMPTY;
	}
	reset_world ();

	/* 10. entity numbers off the wire are refused before they index
	 * anything, and the payload is still consumed exactly */
	{
		static const int types[] = {
			HWTE_ICESTORM, HWTE_LIGHTNING_HAMMER, HWTE_SWORD_EXPLOSION,
			HWTE_SUNSTAFF_POWER, HWTE_CUBEBEAM, HWTE_LIGHTNINGEXPLODE
		};
		size_t t;

		for (t = 0; t < sizeof(types) / sizeof(types[0]); t++)
		{
			for (b = 0; b < sizeof(bad_ents) / sizeof(bad_ents[0]); b++)
			{
				reset_world ();
				state_bad_ent = stream_bad_ent = stream_calls = 0;
				put_fixed (types[t], fixed_size (types[t]), bad_ents[b]);
				run_exact (types[t], "bad entity: payload consumed");
				expect (state_bad_ent == 0, "no state lookup out of range", types[t]);
				expect (stream_bad_ent == 0, "no stream keyed out of range", types[t]);
				/* entity 0 is a legal stream key (LIGHTNINGEXPLODE never
				 * looked its entity up); anything else out of range
				 * must make no stream at all */
				if (bad_ents[b] != 0)
					expect (stream_calls == 0, "no stream for a bad entity", types[t]);
			}
			/* the positive control: a present entity makes streams */
			reset_world ();
			stream_calls = 0;
			put_fixed (types[t], fixed_size (types[t]), 5);
			run_exact (types[t], "good entity");
			expect (stream_calls > 0, "a present entity makes its streams", types[t]);
		}
	}

	for (int bytes = 0; bytes < 4; ++bytes)
	{
		reset_world ();
		state_calls = sun_trails = stream_calls = 0;
		begin (HWTE_CUBEBEAM);
		put_bytes (bytes, 1);
		expect (HWCL_ParseTempEntity () && msg_badread && !state_calls && !impact.calls[0] &&
				!sun_trails && !stream_calls, "short cube IDs skip both lookups", bytes);
	}
	for (int second = 0; second <= 1; ++second)
	{
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "cube sound bank", second);
		sun_trails = stream_calls = host_status = 0;
		begin (HWTE_CUBEBEAM);
		put_short (5);
		put_short (6);
		srand (123);
		int next = rand ();
		srand (123);
		cancel_sample = hwcl_tent_sfx[second ? HWS_SUNHIT : HWS_SUNSTAFF];
		run_exact (HWTE_CUBEBEAM, "cancel cube playback");
		cancel_sample = NULL;
		expect (host_status == 3 && !sound_channel && strlen (impact.calls) == (size_t)second + 1 &&
				impact.sample == hwcl_tent_sfx[second ? HWS_SUNHIT : HWS_SUNSTAFF]->name &&
				!sun_trails && !stream_calls && !mod_calls && rand () == next,
				"cube mixer exit stops before trail and skin draw", second);
	}

	for (int mode = 0; mode < 4; ++mode)
	{
		reset_world ();
		stream_calls = sun_trails = host_status = 0;
		cancel_model = mode == 3 ? 3 : 0;
		models_missing = mode == 1;
		begin (HWTE_CUBEBEAM);
		put_short (mode == 2 ? -1 : 5);
		put_short (5);
		srand (123);
		int skin = rand () % 5;
		int next = rand ();
		srand (123);
		run_exact (HWTE_CUBEBEAM, "cube stream rejection");
		expect (sun_trails == 1 && host_status == cancel_model,
				"cube model cancellation propagates after the trail", mode);
		cancel_model = 0;
		expect (rand () == next && stream_calls == !mode && (mode || last_stream_skin == skin),
			"cube draws skin before model or entity rejection", mode);
	}
	/* Entity zero is a valid stream key but has no resolved origin. */
	for (int mask = 0; mask < 4; ++mask)
	{
		reset_world ();
		sun_trails = stream_calls = 0;
		begin (HWTE_CUBEBEAM);
		put_short ((mask & 1) ? 5 : 0);
		put_short ((mask & 2) ? 5 : 0);
		run_exact (HWTE_CUBEBEAM, "cube endpoint visibility");
		expect (stream_calls == (mask != 0) && sun_trails == stream_calls,
				"cube needs one endpoint for trail and stream", HWTE_CUBEBEAM);
		if (mask)
			expect (last_stream_source[2] == ((mask & 1) ? 30 : 40) &&
				!memcmp (sun_start, last_stream_dest, sizeof(sun_start)) &&
				!memcmp (sun_end, last_stream_source, sizeof(sun_end)) &&
				last_stream_dest[2] == ((mask & 2) ? 60 : 40), "cube fallback heights", HWTE_CUBEBEAM);
	}
	reset_world ();
	stream_calls = sun_trails = 0;
	begin (HWTE_CUBEBEAM);
	put_short (5);
	put_short (5);
	advance_trail = 1;
	run_exact (HWTE_CUBEBEAM, "cube reversed particle walk");
	advance_trail = 0;
	expect (sun_trails == 1 && stream_calls == 1 && sun_start[2] == 60 && sun_end[2] == 30 &&
			last_stream_source[2] == 30 && last_stream_dest[2] == 58,
			"cube installs the renderer-advanced destination", HWTE_CUBEBEAM);
	for (int missing = 0; missing < 2; ++missing)
	{
		vec3_t expected, origin = {10, -30, 25};
		reset_world ();
		models_missing = missing;
		stream_calls = 0;
		srand (712);
		(void) rand(); /* sound */
		for (int bolt = 0; bolt < (missing ? 1 : 10); ++bolt)
		{
			float yaw = (rand() % 628) / 100.0;
			float pitch = (rand() % 628) / 100.0;
			reference_direction (yaw, pitch, 75, expected);
			VectorAdd (expected, origin, expected);
		}
		int next = rand();
		srand (712);
		begin (HWTE_LIGHTNINGEXPLODE);
		put_short (5);
		put_coord3 (10, -30, 25);
		run_exact (HWTE_LIGHTNINGEXPLODE, "radial bolts");
		expect (stream_calls == (missing ? 0 : 10) && rand() == next,
			"radial draw count stops on failure", HWTE_LIGHTNINGEXPLODE);
		if (!missing)
			expect (!memcmp (expected, last_stream_dest, sizeof(expected)),
				"radial endpoint rounding", HWTE_LIGHTNINGEXPLODE);
	}

	/* Replay the original ten draws per chunk before the impact sprites. */
	static const struct { int type, hit, full, reduced, scale, lifetime; } debris[] = {
		{HWTE_METEORHIT, 0, 8, 4, 45, 4},
		{HWTE_ICEHIT, 0, 0, 0, 0, 0},
		{HWTE_ICEHIT, 1, 9, 4, 35, 2},
		{HWTE_ICEHIT, 2, 9, 4, 65, 5}
	};
	for (i = 0; i < sizeof(debris) / sizeof(debris[0]); ++i)
	for (r = 0; r < 3; ++r)
	{
		int type = debris[i].type, ice = type == HWTE_ICEHIT;
		int count = r ? debris[i].reduced : debris[i].full;
		int sprites = ice ? 1 : (r ? 3 : 11);
		reset_world ();
		host_frametime = r ? 0.07 : 0.069;
		models_missing = r == 2;
		begin (type);
		put_coord3 (10, 20, 30);
		if (ice) put_byte (debris[i].hit);
		srand (42);
		run_exact (type, "impact debris");
		expect (live_explosions () == (models_missing ? 0 : count + sprites), "impact detail budget", type);
		if (models_missing)
			continue;
		srand (42);
		for (n = 0; n < count; ++n)
		{
			ex = &hwcl_explosions[n];
			for (int j = 0; j < 2; ++j)
				expect (ex->velocity[j] == (ice ? rand () % 1000 - 500 : rand () % 400 - 200),
						"impact spread", type);
			expect (ex->velocity[2] == rand () % 200 + (ice ? -50 : 150), "impact lift", type);
			for (int j = 0; j < 3; ++j)
				expect (ex->angles[j] == rand () % 360, "impact angles", type);
			for (int j = 0; j < 3; ++j)
				expect (ex->avel[j] == (rand () % 850 - 425) * (ice ? 1 : 4), "impact spin", type);
			expect (ex->scale == debris[i].scale + rand () % 10 && ex->endTime == cl.time + debris[i].lifetime &&
					ex->data == (ice ? THINGTYPE_ICE : THINGTYPE_METEOR) && ex->exflags == HWEX_ROTATE &&
					ex->flags == (ice ? DRF_TRANSLUCENT | MLS_ABSLIGHT : 0) && ex->abslight == (ice ? 128 : 0),
					"impact scale, lifetime and lighting", type);
		}
	}

	/* Cache sprite misses so only the chunk lookup can fail. Skipped
	 * sprites still draw their offsets and, for variable models, a pick. */
	static const struct { int type, material, model, sprite_draws; } groups[] = {
		{HWTE_ICEHIT, THINGTYPE_ICE, HWM_SHARD, 0},
		{HWTE_ACIDBLOB, THINGTYPE_ACID, HWM_SUCWP2P, 5 * 4},
		{HWTE_METEORHIT, THINGTYPE_METEOR, HWM_TEMPMETR, 3 * 4}
	};
	for (i = 0; i < sizeof(groups) / sizeof(groups[0]); ++i)
	for (int mode = 1; mode <= 3; ++mode)
	{
		vec3_t pos = {10, 20, 30};
		reset_world ();
		cl.time = 12.75;
		host_frametime = .07;
		int type = groups[i].type;
		models_missing = true;
		HWCL_TEntModel (HWM_ICEHIT);
		HWCL_TEntModel (HWM_AXPLSN_1);
		HWCL_TEntModel (HWM_AXPLSN_2);
		HWCL_TEntModel (HWM_AXPLSN_5);
		HWCL_TEntModel (HWM_SM_EXPLD);
		HWCL_TEntModel (HWM_BG_EXPLD);
		HWCL_TEntModel (HWM_GEN_EXPL);
		int cached = mod_calls;
		begin (type);
		put_coord3 (10, 20, 30);
		if (type == HWTE_ICEHIT) put_byte (1);
		models_missing = mode == 1;
		cancel_model = mode == 2 ? 3 : 0;
		host_status = 0;
		srand (17);
		int draws = cancel_model && type == HWTE_METEORHIT ? 0 : groups[i].sprite_draws;
		if (mode == 3) draws += 4 * 10;
		for (n = 0; n < draws; ++n) (void)rand ();
		int next = rand ();
		srand (17);
		run_exact (type, "impact chunk lookup");
		expect (live_explosions () == (mode == 3 ? 4 : 0) && rand () == next &&
			mod_calls == cached + !cancel_model && host_status == cancel_model,
			"impact group model lookup and draw count", mode);
		if (mode == 3)
			for (n = 0; n < 4; ++n)
			{
				ex = &hwcl_explosions[n];
				expect (ex->model == HWCL_TEntModel (groups[i].model) && ex->data == groups[i].material &&
					!memcmp (ex->origin, pos, sizeof(pos)), "impact group launch pose", n);
				expect (ex->startTime == cl.time && ex->endTime == cl.time +
						(groups[i].material == THINGTYPE_ICE ? 2 : 4) && ex->frameFunc == HWCL_ChunkThink,
						"impact debris uses the launch clock and chunk physics", n);
			}
		cancel_model = 0;
	}

	/* Acid balls use the burst pass but never request blob debris. */
	reset_world ();
	HWCL_TEntModel (HWM_AXPLSN_2);
	host_status = 0;
	cancel_model = 3;
	begin (HWTE_ACIDBALL);
	put_coord3 (10, 20, 30);
	run_exact (HWTE_ACIDBALL, "acid ball without chunks");
	cancel_model = 0;
	expect (!host_status && mod_calls == 1, "empty chunk pass skips model lookup", HWTE_ACIDBALL);

	/* SUNSTAFF_CHEAP and CHAINLIGHTNING carry an entity too */
	for (b = 0; b < sizeof(bad_ents) / sizeof(bad_ents[0]); b++)
	{
		reset_world ();
		state_bad_ent = stream_bad_ent = stream_calls = 0;
		begin (HWTE_SUNSTAFF_CHEAP);
		put_short (bad_ents[b]);
		put_byte (1);
		for (n = 0; n < 3; n++)
			put_coord3 (10 + n, 20, 30);
		run_exact (HWTE_SUNSTAFF_CHEAP, "sunstaff, bad entity");
		expect (state_bad_ent == 0 && stream_bad_ent == 0 && stream_calls == 0,
				"sunstaff: bad entity refused", HWTE_SUNSTAFF_CHEAP);

		begin (HWTE_CHAINLIGHTNING);
		put_short (bad_ents[b]);
		put_coord3 (1, 2, 3);
		put_coord3 (4, 5, 6);
		put_coord3 (0, 0, 0);
		run_exact (HWTE_CHAINLIGHTNING, "chain, bad entity");
		expect (stream_bad_ent == 0, "chain: no stream out of range",
				HWTE_CHAINLIGHTNING);
		if (bad_ents[b] != 0)
			expect (stream_calls == 0, "chain: bad entity makes no bolt",
					HWTE_CHAINLIGHTNING);
	}

	static const int directional[] = {HWTE_PLAYER_DEATH, HWTE_PURIFY1_EFFECT,
		HWTE_AXE, HWTE_LIGHTNINGBALL, HWTE_BLOODRAIN};
	for (size_t j = 0; j < sizeof(directional) / sizeof(directional[0]); ++j)
	{
		int type = directional[j];
		for (int bytes = 0; bytes < fixed_size (type); ++bytes)
		{
			reset_world ();
			chunk_trail = -1;
			begin (type);
			put_bytes (bytes, 255);
			srand (42);
			int next = rand ();
			srand (42);
			expect (HWCL_ParseTempEntity () && msg_badread && !live_explosions () &&
					!impact.calls[0] && chunk_trail == -1 && rand () == next,
					"short directional packet has no effects", type);
		}
	}

	reset_world ();
	begin (HWTE_PURIFY1_EFFECT);
	put_coord3 (2, 2, 3);
	put_byte (0);
	put_byte (0);
	put_short (-1);
	run_exact (HWTE_PURIFY1_EFFECT, "negative one is a valid signed distance");
	expect (chunk_trail == rt_purify && trail_start[0] == 2 && trail_end[0] == 1 &&
			live_explosions () == 1 && hwcl_explosions[0].origin[0] == 1,
			"Purify accepts signed -1", HWTE_PURIFY1_EFFECT);
#ifdef GLQUAKE
	expect (impact.calls[0] == 'S', "Purify scorches the endpoint before sound", HWTE_PURIFY1_EFFECT);
#endif

	for (int stage = 0; stage < 3; ++stage)
	{
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "Purify sound bank", stage);
		host_status = chunk_trail = mod_calls = 0;
		cancel_sample = stage == 2 ? NULL : hwcl_tent_sfx[stage ? HWS_PURIFY1_HIT : HWS_PURIFY1_FIRE];
		cancel_model = stage == 2 ? 3 : 0;
		begin (HWTE_PURIFY1_EFFECT);
		put_coord3 (1, 2, 3);
		put_byte (0);
		put_byte (0);
		put_short (-80);
		run_exact (HWTE_PURIFY1_EFFECT, "cancel Purify impact");
		cancel_sample = NULL;
		cancel_model = 0;
		expect (chunk_trail == rt_purify && trail_start[0] == 1 && host_status == 3 &&
				impact.sample == hwcl_tent_sfx[stage ? HWS_PURIFY1_HIT : HWS_PURIFY1_FIRE]->name &&
				!mod_calls && !live_explosions (),
				"Purify stops at cancelled fire, hit or flash", stage);
	}

	for (r = 0; r < 2; ++r)
	{
		int type = r ? HWTE_PURIFY2_EXPLODE : HWTE_PURIFY1_EFFECT;
		reset_world ();
		cl.time = 18.375;
		int frames = r ? 9 : 3;
		HWCL_TEntModel (r ? HWM_XPLOD29 : HWM_FCIRCLE)->numframes = frames;
		begin (type);
		put_coord3 (10, 20, 30);
		if (!r)
		{
			put_byte (0);
			put_byte (0);
			put_short (-80);
		}
		run_exact (type, "Purify impact");
		ex = hwcl_explosions;
		expect (ex->model == HWCL_TEntModel (r ? HWM_XPLOD29 : HWM_FCIRCLE) &&
				ex->origin[0] == (r ? 10 : -70) && ex->flags == MLS_ABSLIGHT &&
				ex->abslight == 128 && ex->scale == 100 && ex->startTime == cl.time &&
				ex->endTime == cl.time + frames * .05, "Purify lights the signed endpoint or blast centre", type);
	}

	for (int bytes = 0; bytes < 12; ++bytes)
	{
		reset_world ();
		begin (HWTE_LINE_EXPLOSION);
		put_coord3 (-240, 0, 0);
		put_coord3 (240, 0, 0);
		buf_len = 1 + bytes;
		srand (42);
		int next = rand ();
		srand (42);
		expect (HWCL_ParseTempEntity () && msg_badread && !live_explosions () && rand () == next,
				"short line consumes no model draws", bytes);
	}

	reset_world ();
	begin (HWTE_LINE_EXPLOSION);
	put_coord3 (-240, 0, 0);
	put_coord3 (240, 0, 0);
	srand (42);
	(void)rand ();
	int after_choice = rand ();
	srand (42);
	host_status = 0;
	cancel_model = 3;
	run_exact (HWTE_LINE_EXPLOSION, "cancel mirrored explosion");
	cancel_model = 0;
	expect (host_status == 3 && !live_explosions () && rand () == after_choice,
			"cancelled line skips duration and remaining passes", -1);

	for (r = 0; r < 3; ++r)
	{
		int next;
		reset_world ();
		models_missing = r == 2;
		begin (HWTE_LINE_EXPLOSION);
		put_coord3 (0, 0, 0);
		put_coord3 (r ? 240 : 79, 0, 0);
		srand (42);
		run_exact (HWTE_LINE_EXPLOSION, "mirrored explosion");
		next = rand ();
		expect (live_explosions () == (r == 1 ? 6 : 0), "line needs a full step and a model", r);
		srand (42);
		for (n = 0; r && n < 6; ++n)
		{
			double start, end, ratio = (n % 3) / 3.0f;
			const int models[] = {HWM_GEN_EXPL, HWM_BG_EXPLD, HWM_SM_EXPLD};
			int model = models[rand () % 3];
			if (models_missing)
				continue;
			start = cl.time + ratio * 0.75;
			end = start + 5 * (0.025 + rand () * (1.0 / RAND_MAX) * 0.01);
			ex = &hwcl_explosions[n];
			expect (ex->model == HWCL_TEntModel (model), "line explosion model order", n);
			expect (ex->origin[0] == 120 + (n % 3) * (n < 3 ? 40 : -40) &&
					ex->scale == 200 - (int)(150 * ratio) && ex->startTime == start &&
					ex->endTime == end && ex->abslight == 128, "line restarts at midpoint", n);
		}
		expect (rand () == next, "line draws duration only for loaded models", r);
	}

	/* Reversed, diagonal ray. Skip a model mid-pass and compare the
	 * accumulated float positions on both sides of the midpoint. */
	{
		vec3_t start = {321, 172, -49}, end = {-90, 15, 63};
		vec3_t mid, step, expected;
		VectorAdd (start, end, mid);
		VectorScale (mid, .5, mid);
		VectorSubtract (mid, start, step);
		int half = (int)(VectorNormalizeFast (step) * .025);
		VectorScale (step, 40, step);
		reset_world ();
		models_missing = true;
		HWCL_TEntModel (HWM_BG_EXPLD);
		models_missing = false;
		begin (HWTE_LINE_EXPLOSION);
		put_coord3 (321, 172, -49);
		put_coord3 (-90, 15, 63);
		srand (42);
		run_exact (HWTE_LINE_EXPLOSION, "diagonal line with missing model");
		srand (42);
		int emitted = 0;
		for (int pass = 0; pass < 2; ++pass)
		{
			VectorCopy (mid, expected);
			for (n = 0; n < half; ++n)
			{
				if (rand () % 3 != 1)
				{
					(void)rand ();
					ex = &hwcl_explosions[emitted++];
					expect (!memcmp (ex->origin, expected, sizeof(expected)) &&
							ex->startTime == cl.time + (n / (float)half) * .75,
							"line advances across gaps", n);
				}
				VectorAdd (expected, step, expected);
			}
			VectorScale (step, -1, step);
		}
		expect (live_explosions () == emitted, "line ends after mirrored pass", -1);
	}
	for (int high = 0; high <= 1; ++high)
	{
		reset_world ();
		begin (HWTE_LINE_EXPLOSION);
		put_coord3 (0, 0, 0);
		put_coord3 (80, 0, 0);
		puff_roll = high ? RAND_MAX : 0;
		const int models[] = {HWM_GEN_EXPL, HWM_BG_EXPLD, HWM_SM_EXPLD};
		HWCL_TEntModel (models[puff_roll % 3])->numframes = 7;
		int saved = hwcl_tent_allocs;
		hwcl_tent_allocs = INT_MAX;
		developer.integer = 2;
		trace_allocs = trace_streams = -1;
		int status = HWCL_ReadTempEntity (1.0, draw_puff, AngleVectors);
		developer.integer = 0;
		hwcl_tent_allocs = saved;
		expect (!status && live_explosions () == 2, "line lifetime pair", high);
		expect (trace_allocs == 2 && !trace_streams, "line trace across counter wrap", high);
		for (n = 0; n < 2; ++n)
		{
			ex = &hwcl_explosions[n];
			expect (ex->startTime == 1 && ex->endTime == 1 + 7 * (.025 + high * .01),
					"line duration endpoints use the resolved model", high);
		}
	}
	for (int length = 0; length <= 80; length += 80)
	{
		reset_world ();
		begin (HWTE_LINE_EXPLOSION);
		put_coord3 (0, 0, 0);
		put_coord3 (length, 0, 0);
		run_exact (HWTE_LINE_EXPLOSION, "line length boundary");
		expect (live_explosions () == (length ? 2 : 0), "first full mirrored pair", length);
	}

	/* Decode both segments before a stream or its endpoint can cancel. */
	for (int stage = 0; stage < 3; ++stage)
	{
		int type = stage ? HWTE_CHAINLIGHTNING : HWTE_SUNSTAFF_CHEAP;
		reset_world ();
		if (stage == 2) HWCL_TEntModel (HWM_STLGHTNG);
		host_status = stream_calls = 0;
		cancel_model = 3;
		begin (type);
		put_short (5);
		if (!stage) put_byte (1);
		for (n = 0; n < 3; ++n)
			put_coord3 (n + 1, 20, 30);
		if (stage) put_coord3 (0, 0, 0);
		run_exact (type, "cancel variable beam");
		cancel_model = 0;
		expect (host_status == 3 && stream_calls == (stage == 2) && !live_explosions (),
				"beam cancellation preserves only the submitted segment", stage);
	}

	/* a reflect count far past the original's four-point array */
	reset_world ();
	stream_calls = 0;
	stream_attached = stream_attach_ok = state_calls = 0;
	begin (HWTE_SUNSTAFF_CHEAP);
	put_short (5);
	put_byte (255);
	for (n = 0; n < 257; n++)
		put_coord3 (n + 1, 20, 30);
	run_exact (HWTE_SUNSTAFF_CHEAP, "sunstaff, 255 reflections");
	expect (stream_calls == 3 && last_stream_dest[0] == 4,
			"sunstaff keeps the first four points", HWTE_SUNSTAFF_CHEAP);
	expect (stream_attached == 1 && stream_attach_ok == 1 && state_calls == 1,
			"only the first reflection attaches to the looked-up entity", HWTE_SUNSTAFF_CHEAP);

	for (n = 0; n <= 1; ++n)
	{
		reset_world ();
		stream_calls = 0;
		begin (HWTE_CHAINLIGHTNING);
		put_short (5);
		if (n) put_coord3 (1, 2, 3);
		put_coord3 (0, 0, 0);
		run_exact (HWTE_CHAINLIGHTNING, "short chain");
		expect (!stream_calls && !live_explosions (), "chain needs two points to shock", n);
	}

	for (r = 0; r < 2; ++r)
	{
		int type = r ? HWTE_CHAINLIGHTNING : HWTE_SUNSTAFF_CHEAP;
		/* Every prefix, including a partial chain terminator, must be silent. */
		for (int bytes = 0; bytes < (r ? 20 : 15); ++bytes)
		{
			reset_world ();
			stream_calls = 0;
			begin (type);
			put_short (5);
			if (!r) put_byte (0);
			put_coord3 (1, 2, 3);
			put_coord3 (4, 5, 6);
			if (r) put_coord3 (0, 0, 0);
			buf_len = 1 + bytes;
			expect (HWCL_ParseTempEntity () && msg_badread && msg_readcount <= buf_len &&
				!stream_calls && !live_explosions (), "truncated variable beam", bytes);
		}
		reset_world ();
		stream_calls = 0;
		begin (type);
		put_short (5);
		if (!r) put_byte (0);
		put_coord3 (1, 2, 3);
		put_short (-15);
		put_short (9);
		put_short (0);
		if (r) put_coord3 (0, 0, 0);
		run_exact (type, "fractional beam");
		expect (stream_calls == 1 && last_stream_dest[0] == (r ? -1.875f : -1) &&
				last_stream_dest[1] == (r ? 1.125f : 1), "only sunstaff truncates coordinates", type);

		/* A partial point beyond the rendering cap must still cancel the effect. */
		reset_world ();
		stream_calls = 0;
		begin (type);
		put_short (5);
		if (!r) put_byte (8);
		for (n = 0; n < 9; ++n) put_coord3 (1, 2, 3);
		put_short (4);
		expect (HWCL_ParseTempEntity () && msg_badread && msg_readcount == buf_len &&
				!stream_calls && !live_explosions (), "partial overflow point cancels beam", type);
	}

	for (int bolts = 5; bolts <= 10; bolts += 5)
	for (burst_stop = 0; burst_stop <= bolts; ++burst_stop)
	{
		vec3_t origin = {1.125f, -62.5f, 75.25f};
		int type = bolts == 10 ? HWTE_LIGHTNINGEXPLODE : HWTE_LIGHTNING_HAMMER;
		reset_world ();
		begin (type);
		put_short (17);
		if (bolts == 10)
			for (int axis = 0; axis < 3; ++axis)
				put_short ((int)(origin[axis] * 8));
		else
			VectorSet (origin, 10, 20, 30);
		int count = burst_stop == bolts ? bolts : burst_stop + 1;
		burst_count = 0;
		srand (42);
		capture_burst = 1;
		int saved = hwcl_tent_streams;
		hwcl_tent_streams = INT_MAX;
		developer.integer = 2;
		trace_streams = -1;
		int status = HWCL_ReadTempEntity (cl.time, rand, AngleVectors);
		developer.integer = 0;
		hwcl_tent_streams = saved;
		capture_burst = 0;
		int next = rand ();
		srand (42);
		(void)rand (); /* sound variant */
		for (n = 0; n < count; ++n)
		{
			vec3_t source, dest;
			VectorCopy (origin, source);
			if (bolts == 10)
			{
				float yaw = (rand() % 628) / 100.0;
				float pitch = (rand() % 628) / 100.0;
				reference_direction (yaw, pitch, 75, dest);
				VectorAdd (dest, source, dest);
			}
			else
			{
				for (int j = 0; j < 2; ++j) source[j] += rand () % 30 - 15;
				VectorCopy (source, dest);
				for (int j = 0; j < 2; ++j) dest[j] += rand () % 80 - 40;
				dest[2] += 64 + rand () % 48;
			}
			expect (!memcmp (source, burst_source[n], sizeof(source)) &&
				!memcmp (dest, burst_dest[n], sizeof(dest)), "burst endpoints", n);
		}
		expect (!status && burst_count == count && rand () == next, "burst stops at refused tag", burst_stop);
		expect (trace_streams == burst_stop, "trace excludes refused streams across wrap", burst_stop);
	}

	for (int radial = 0; radial <= 1; ++radial)
	{
		int type = radial ? HWTE_LIGHTNINGEXPLODE : HWTE_LIGHTNING_HAMMER;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "lightning sound bank", type);
		put_fixed (type, fixed_size (type), 5);
		srand (42);
		const char *sample = (rand () & 1) ? "crusader/lghtn1.wav" : "crusader/lghtn2.wav";
		srand (42);
		run_exact (type, "lightning sound before bolts");
		expect (impact.sample && !strcmp (impact.sample, sample), "first draw selects lightning", type);
	}

	for (int variant = 0; variant < 3; ++variant)
	{
		int type = variant == 0 ? HWTE_LIGHTNING_HAMMER :
				variant == 1 ? HWTE_SWORD_EXPLOSION : HWTE_LIGHTNINGEXPLODE;
		for (int bytes = 0; bytes < fixed_size (type); ++bytes)
		{
			reset_world ();
			state_calls = stream_calls = 0;
			begin (type);
			put_bytes (bytes, 1);
			expect (HWCL_ParseTempEntity () && msg_badread && !state_calls && !stream_calls &&
					!impact.calls[0] && !live_explosions (), "short lightning packet has no effects", type);
		}
	}

#ifdef GLQUAKE
	/* Only world impacts scorch, before audio or model callbacks can cancel. */
	static const int scorch_cases[] = {HWTE_LIGHTNING_HAMMER, HWTE_SWORD_EXPLOSION,
		HWTE_LIGHTNINGEXPLODE, HWTE_FIREBALL, HWTE_SUNSTAFF_POWER, HWTE_FIREWALL_IMPACT};
	for (i = 0; i < sizeof(scorch_cases) / sizeof(scorch_cases[0]); ++i)
	{
		int type = scorch_cases[i];
		reset_world ();
		begin (type);
		if (type == HWTE_SWORD_EXPLOSION) put_coord3 (1, 2, 3);
		if (type != HWTE_FIREBALL && type != HWTE_FIREWALL_IMPACT) put_short (5);
		if (type == HWTE_SUNSTAFF_POWER) put_coord3 (1, 2, 3);
		if (type != HWTE_LIGHTNING_HAMMER && type != HWTE_SWORD_EXPLOSION)
			put_coord3 (1, 2, 3);
		run_exact (type, "blast mark order");
		if (type == HWTE_LIGHTNING_HAMMER || type == HWTE_SUNSTAFF_POWER)
			expect (!strchr (impact.calls, 'S'), "no scorch on caster beams", type);
		else
			expect (impact.calls[0] == 'S' && !strchr (impact.calls + 1, 'S'),
					"one scorch before blast effects", type);
	}
#endif

	for (int variant = 0; variant < 3; ++variant)
	for (int model = 0; model <= 1; ++model)
	{
		int type = variant == 0 ? HWTE_LIGHTNING_HAMMER :
				variant == 1 ? HWTE_SWORD_EXPLOSION : HWTE_LIGHTNINGEXPLODE;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "burst cancellation sound bank", type);
		stream_calls = host_status = 0;
		put_fixed (type, fixed_size (type), 5);
		srand (42);
		int draws = 1 + (model ? (variant == 2 ? 2 : 5) : 0);
		for (n = 0; n < draws; ++n) (void)rand ();
		int next = rand ();
		srand (42);
		cancel_model = model ? 3 : 0;
		cancel_sound = model ? 0 : 3;
		run_exact (type, "cancel lightning burst");
		cancel_model = cancel_sound = 0;
		expect (host_status == 3 && !stream_calls && !live_explosions () && rand () == next &&
				impact.sample && !strncmp (impact.sample, "crusader/lghtn", 14),
				"burst cancellation stops later draws, shock and sound", type);
	}

	/* Hammer bolts use the entity origin; a sword still flashes without it. */
	for (r = 0; r < 2; ++r)
	for (int mode = 0; mode < 3; ++mode)
	{
		int type = r ? HWTE_SWORD_EXPLOSION : HWTE_LIGHTNING_HAMMER;
		int next, draws = mode == 1 ? 0 : mode == 2 ? 6 : 26;
		reset_world ();
		stream_calls = 0;
		entities_present = mode != 1;
		models_missing = mode == 2;
		put_fixed (type, fixed_size (type), 5);
		srand (42);
		run_exact (type, "lightning burst");
		next = rand ();
		srand (42);
		for (n = 0; n < draws; ++n) (void)rand ();
		expect (stream_calls == (mode ? 0 : 5) && rand () == next,
				"burst stops drawing on the first refused bolt", type);
		if (!mode)
			expect (last_stream_source[2] == (r ? 3 : 30), "sword uses packet, hammer uses entity", type);
		expect (live_explosions () == (r && !models_missing), "only sword adds a shock", type);
		if (r && !models_missing)
		{
			ex = hwcl_explosions;
			expect (ex->origin[0] == 1 && ex->animation == HWANIM_SWORD && ex->scale == 100 &&
					ex->flags == MLS_ABSLIGHT && !ex->exflags &&
					ex->abslight == 128 && ex->skin == 0 && ex->endTime == cl.time + 1,
					"sword shock uses packet origin regardless of entity", type);
		}
	}

	/* a chain longer than the original kept */
	reset_world ();
	stream_calls = 0;
	begin (HWTE_CHAINLIGHTNING);
	put_short (5);
	for (n = 0; n < 40; n++)
		put_coord3 (n + 1, 1, 1);
	put_coord3 (0, 0, 0);
	srand (42);
	run_exact (HWTE_CHAINLIGHTNING, "chain, 40 targets");
	expect (stream_calls == 8, "chain: 9 targets kept, 8 bolts",
			HWTE_CHAINLIGHTNING);
	srand (42);
	for (n = 0; n < 8; ++n)
	{
		ex = &hwcl_explosions[n];
		expect (ex->origin[0] == n + 2 && ex->animation == HWANIM_ZAP && ex->scale == 150 &&
				ex->flags == MLS_ABSLIGHT && !ex->exflags &&
				ex->abslight == 224 && ex->endTime == cl.time + 0.3 && ex->skin == (rand () & 1),
				"chain shock at each accepted destination", n);
	}

	/* A failed visual pass must not suppress the final impact sound. */
	static const struct { int type; const char *sample; } blast_sounds[] = {
		{HWTE_METEORHIT, "weapons/explode.wav"}, {HWTE_AXE_EXPLODE, "weapons/explode.wav"},
		{HWTE_TIME_BOMB, "weapons/explode.wav"}, {HWTE_PURIFY2_EXPLODE, "weapons/exphuge.wav"},
		{HWTE_ACIDBALL, "succubus/acidhit.wav"}, {HWTE_ACIDBLOB, "succubus/acidhit.wav"}
	};
	for (i = 0; i < sizeof(blast_sounds) / sizeof(blast_sounds[0]); ++i)
	{
		int type = blast_sounds[i].type;
		for (int bytes = 0; bytes < fixed_size (type); ++bytes)
		{
			reset_world ();
			begin (type);
			put_bytes (bytes, 1);
			expect (HWCL_ParseTempEntity () && msg_badread && !impact.calls[0] &&
					!mod_calls && !live_explosions (), "short blast leaves no mark or effects", type);
		}
	}
	for (i = 0; i < sizeof(blast_sounds) / sizeof(blast_sounds[0]); ++i)
	for (int missing = 0; missing <= 1; ++missing)
	{
		int type = blast_sounds[i].type;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "blast sound bank", type);
		models_missing = missing;
		begin (type);
		put_coord3 (1, 2, 3);
		run_exact (type, "blast sound");
#ifdef GLQUAKE
		expect (impact.calls[0] == (type == HWTE_ACIDBALL ? 'I' : 'S'),
				"blast marks the centre before model-dependent effects", type);
#endif
		expect (impact.sample && !strcmp (impact.sample, blast_sounds[i].sample) &&
			(live_explosions () != 0) == !missing, "blast sound independent of models", type);
	}

	/* Acid balls have a fixed model; other blasts draw their model after jitter. */
	for (int fixed = 0; fixed <= 1; ++fixed)
	{
		int type = fixed ? HWTE_ACIDBALL : HWTE_TIME_BOMB;
		reset_world ();
		cancel_model = 3;
		srand (42);
		begin (type);
		put_coord3 (1, 2, 3);
		run_exact (type, "cancel blast sprite");
		cancel_model = 0;
		int next = rand ();
		srand (42);
		for (n = 0; n < 4 - fixed; ++n) (void)rand ();
		expect (host_status == 3 && !impact.sample && !live_explosions () && next == rand (),
				"cancelled blast stops before lighting and later sprites", type);
	}

	for (int stage = 0; stage < 4; ++stage)
	{
		int type = stage == 0 ? HWTE_PURIFY2_EXPLODE : stage == 1 ? HWTE_METEORHIT : HWTE_ACIDBLOB;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "blast cancellation sound bank", stage);
		if (stage == 2)
		{
			HWCL_TEntModel (HWM_AXPLSN_1);
			HWCL_TEntModel (HWM_AXPLSN_2);
			HWCL_TEntModel (HWM_AXPLSN_5);
		}
		host_status = 0;
		cancel_model = stage == 3 ? 0 : 3;
		cancel_sound = stage == 3 ? 3 : 0;
		begin (type);
		put_coord3 (1, 2, 3);
		run_exact (type, "cancel ordered blast pass");
		cancel_model = cancel_sound = 0;
		expect (host_status == 3 && live_explosions () == (stage < 2 ? 0 : stage == 2 ? 12 : 20) &&
				(impact.sample != NULL) == (stage == 3),
				"cancelled blast retains only earlier passes", stage);
	}

	/* Check the native RNG cursor and sprite fields against Raven's draw order. */
	static const struct { int type, full, reduced, spread; } blasts[] = {
		{HWTE_AXE_EXPLODE, 5, 2, 15}, {HWTE_TIME_BOMB, 20, 6, 40},
		{HWTE_METEORHIT, 11, 3, 12}, {HWTE_PURIFY2_EXPLODE, 12, 12, 12}
	};
	for (i = 0; i < sizeof(blasts) / sizeof(blasts[0]); ++i)
	for (r = 0; r < 2; ++r)
	{
		int type = blasts[i].type, rapid = blasts[i].spread == 12;
		int count = r ? blasts[i].reduced : blasts[i].full;
		int chunks = type == HWTE_METEORHIT ? (r ? 4 : 8) : 0;
		int first = chunks + (type == HWTE_PURIFY2_EXPLODE);
		int next;

		reset_world ();
		host_frametime = r ? 0.07 : 0.069;
		begin (type);
		put_coord3 (10, 20, 30);
		srand (42);
		run_exact (type, "weighted blast");
		next = rand ();
		expect (live_explosions () == first + count, "blast detail budget", type);
		srand (42);
		for (n = 0; n < chunks * 10; ++n) (void)rand ();
		for (n = 0; n < count; ++n)
		{
			int flags = rapid && r ? 0 : MLS_ABSLIGHT | DRF_TRANSLUCENT;
			int pick, light, scale;
			double start;
			ex = &hwcl_explosions[first + n];
			int jitter = type == HWTE_METEORHIT ? 5 : type == HWTE_PURIFY2_EXPLODE ? 10 : 3;
			for (int j = 0; j < 3; ++j)
			{
				int delta = rand () % (2 * jitter) - jitter;
				expect (ex->origin[j] == 10 * (j + 1) + delta && ex->velocity[j] == delta * blasts[i].spread,
					"blast jitter and outward velocity", type);
			}
			pick = rand ();
			int model;
			if (type == HWTE_AXE_EXPLODE)
				model = pick % 6 < 4 ? HWM_XPSPBLUE : HWM_SPARK0;
			else if (pick % 4 == 2)
				model = HWM_BG_EXPLD;
			else
				model = pick % 4 <= rapid ? HWM_SM_EXPLD : HWM_GEN_EXPL;
			expect (ex->model == HWCL_TEntModel (model), "weighted blast model", type);
			if (type == HWTE_AXE_EXPLODE && pick % 6 < 2) flags = MLS_ABSLIGHT;
			light = 160 + rand () % (rapid ? 64 : 24);
			scale = 80 + rand () % 40;
			start = cl.time + (rand () % 50) / 200.0;
			expect (ex->flags == flags && ex->abslight == light && ex->scale == scale &&
					ex->startTime == start && ex->endTime == start + (rapid ? 0.2 : 0.25),
					"blast lighting, spread and animation", type);
		}
		expect (rand () == next, "blast RNG cursor", type);
	}

	/* The acid ball skips model selection. Both variants consume their
	 * offset draws even when the model is unavailable. */
	for (r = 0; r < 2; ++r)
	{
		int type = r ? HWTE_ACIDBLOB : HWTE_ACIDBALL;
		reset_world ();
		models_missing = true;
		begin (type);
		put_coord3 (10, 20, 30);
		srand (42);
		run_exact (type, "missing acid burst models");
		int next = rand ();
		srand (42);
		for (n = 0; n < (r ? 12 * 4 : 5 * 3); ++n) (void)rand ();
		expect (!live_explosions () && rand () == next, "missing burst stops before lighting draws", type);
	}

	for (r = 0; r < 2; ++r)
	{
		int type = r ? HWTE_HWTELEPORT : HWTE_HWMISSILEFLASH;
		reset_world ();
		for (int bytes = 0; bytes < (r ? 8 : 10); ++bytes)
		{
			begin (type);
			put_bytes (bytes, 255);
			srand (42);
			int next = rand ();
			srand (42);
			expect (HWCL_ParseTempEntity () && msg_badread && !mod_calls && !impact.calls[0] &&
				!live_explosions () && rand () == next, "partial flash has no side effects", bytes);
		}
	}

	for (r = 0; r < 4; ++r)
	{
		int roll, spin, scale;
		reset_world ();
		cl.time = 12.375;
		models_missing = r == 1;
		host_status = 0;
		cancel_model = r == 2 ? 3 : 0;
		begin (HWTE_HWMISSILEFLASH);
		put_coord3 (1, 2, 3);
		put_short (r == 3 ? -32768 : -81);
		put_short (r == 3 ? 32767 : 161);
		srand (42);
		roll = rand () % 360;
		spin = (rand () & 0x7fff) * 360 + 360;
		scale = 80 + rand () % 40;
		n = rand ();
		srand (42);
		run_exact (HWTE_HWMISSILEFLASH, "missile flash");
		expect (host_status == cancel_model, "missile propagates only cancelled loads", r);
		cancel_model = 0;
		if (r == 1 || r == 2)
		{
			int next = rand ();
			srand (42);
			(void)rand ();
			expect (!live_explosions () && next == rand (), "unavailable flash consumes only roll", r);
			continue;
		}
		ex = hwcl_explosions;
		expect (ex->origin[0] == 1 && ex->origin[1] == 2 && ex->origin[2] == 3 &&
			ex->startTime == cl.time && ex->endTime == cl.time + 2 && ex->animation == HWANIM_MISSILE,
			"missile flash origin and animation clock", r);
		expect (ex->angles[0] == (r == 3 ? -4096.f : -10.125f) &&
			ex->angles[1] == (r == 3 ? 4095.875f : 20.125f) && ex->angles[2] == roll &&
			ex->flags == (MLS_ABSLIGHT | DRF_TRANSLUCENT) && ex->abslight == 128 &&
				ex->avel[2] == spin && ex->exflags == HWEX_ROTATE && ex->scale == scale && rand () == n,
				"missile preserves wire angles and bounded spin", -1);
		expect (run_frame (0.01) == 1 && ex->scale == scale + 5 && ex->abslight == 115,
				"missile starts fading on its first draw", -1);
	}

	/* 11. teleport skins: the wire value is held to the model skin range */
	{
		static const struct { int wire, want; } skins[] = {
			{0, 0}, {1, 1}, {99, 99}, {100, 0}, {255, 0}, {256, 0},
			{32767, 0}, {-1, 0}, {-32768, 0}
		};

		for (i = 0; i < sizeof(skins) / sizeof(skins[0]); i++)
		{
			reset_world ();
			cl.time = 13.625;
			begin (HWTE_HWTELEPORT);
			put_coord3 (1, 2, 3);
			put_short (skins[i].wire);
			run_exact (HWTE_HWTELEPORT, "teleport skin");
			expect (hwcl_explosions[0].model &&
					hwcl_explosions[0].skin == skins[i].want,
					"teleport skin clamped", skins[i].wire);
		}
	}
	ex = hwcl_explosions;
	expect (live_explosions () == 17 && ex->scale == 100 && !ex->exflags &&
		ex->origin[0] == 1 && ex->origin[1] == 2 && ex->origin[2] == 3 && ex->startTime == cl.time &&
		ex->flags == (SCALE_TYPE_XYONLY | DRF_TRANSLUCENT) &&
			ex->animation == HWANIM_TELEPORT && ex->endTime == cl.time + 2,
			"stationary teleport flash and two smoke rings", -1);
	for (n = 0; n < 16; ++n)
	{
		float s, c;
		q_sincosdeg ((n / 2) * 45, &s, &c);
		ex = &hwcl_explosions[1 + n];
		expect (ex->animation == HWANIM_NONE && !ex->skin && !ex->scale,
				"ring smoke does not inherit teleport flash animation or skin", n);
		expect (ex->model == HWCL_TEntModel (HWM_TELESMK2) && ex->origin[0] == 1 &&
			ex->origin[1] == 2 && ex->velocity[2] == 0 && ex->startTime == cl.time,
			"teleport ring model, center and start", n);
		expect (ex->origin[2] == 3 + 64 * (n % 2) && ex->velocity[0] == c * 10 &&
				ex->velocity[1] == s * 10 && ex->endTime == cl.time + 0.5 && ex->flags == DRF_TRANSLUCENT,
				"paired teleport smoke launch", n);
	}
	/* The same all-ones short is a valid coordinate and a fallback skin. */
	reset_world ();
	begin (HWTE_HWTELEPORT);
	put_short (-1);
	put_short (17);
	put_short (-27);
	put_short (-1);
	run_exact (HWTE_HWTELEPORT, "signed fractional teleport");
	expect (live_explosions () == 17 && hwcl_explosions[0].skin == 0,
			"signed skin fallback keeps both rings", HWTE_HWTELEPORT);
	for (n = 0; n < 17; ++n)
	{
		ex = &hwcl_explosions[n];
		expect (ex->origin[0] == -.125f && ex->origin[1] == 2.125f &&
				ex->origin[2] == -3.375f + (n && !(n & 1) ? 64 : 0),
				"teleport flash and rings preserve signed eighths", n);
	}

	/* Stop at playback, flash lookup or smoke lookup, respectively. */
	for (int stage = 0; stage < 3; ++stage)
	{
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "teleport cancellation sound bank", stage);
		if (stage == 2)
			HWCL_TEntModel (HWM_TELEPORT);
		begin (HWTE_HWTELEPORT);
		put_coord3 (1, 2, 3);
		put_short (7);
		srand (42);
		(void)rand ();
		int next = rand ();
		srand (42);
		host_status = 0;
		cancel_sound = stage == 0 ? 3 : 0;
		cancel_model = stage == 0 ? 0 : 3;
		run_exact (HWTE_HWTELEPORT, "cancel teleport");
		cancel_sound = cancel_model = 0;
		expect (host_status == 3 && impact.sample && sound_channel == 0 && rand () == next &&
				live_explosions () == (stage == 2), "teleport cancellation preserves prior effects", stage);
		if (!stage)
			expect (!mod_calls, "cancelled playback avoids both model loads", stage);
		if (stage == 1)
			expect (HWCL_TEntModel (HWM_TELESMK2) != NULL, "cancelled flash leaves smoke uncached", stage);
		if (stage == 2)
			expect (hwcl_explosions[0].skin == 7, "cancelled smoke preserves flash skin", stage);
	}

	for (int missing = 1; missing <= 3; ++missing)
	{
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "teleport sound bank", missing);
		models_missing = true;
		if (missing & 1) HWCL_TEntModel (HWM_TELEPORT);
		if (missing & 2) HWCL_TEntModel (HWM_TELESMK2);
		models_missing = false;
		begin (HWTE_HWTELEPORT);
		put_coord3 (1, 2, 3);
		put_short (7);
		run_exact (HWTE_HWTELEPORT, "independent teleport assets");
		expect (live_explosions () == ((missing & 1) ? 0 : 1) + ((missing & 2) ? 0 : 16) &&
			impact.sample && !strncmp (impact.sample, "misc/teleprt", 12),
			"missing flash or smoke suppresses only that effect", missing);
	}

	reset_world ();
	expect (!HWCL_TEntModel (-1) && !HWCL_TEntModel (HWM_COUNT) && !mod_calls,
			"invalid effect IDs do not load models", -1);
	cancel_model = 3;
	model_warnings = 0;
	expect (!HWCL_TEntModel (HWM_GEN_EXPL) && host_status == 3 && !model_warnings,
			"cancelled model load propagates without a missing asset warning", -1);
	cancel_model = 0;
	HWCL_ClearTempEntities ();
	models_missing = true;
	expect (!HWCL_TEntModel (HWM_GEN_EXPL) && !HWCL_TEntModel (HWM_GEN_EXPL) &&
			mod_calls == 1 && model_warnings == 1, "one warning per missing effect model", -1);

	/* 12. a missing model: no explosion, no entity, and one lookup */
	reset_world ();
	models_missing = true;
	allocs = hwcl_tent_allocs;
	put_gibs ();
	run_exact (HWTE_PLAYER_DEATH, "gibs without models");
	calls = mod_calls;
	put_gibs ();
	run_exact (HWTE_PLAYER_DEATH, "gibs without models, again");
	expect (hwcl_tent_allocs == allocs, "missing model allocates nothing", -1);
	expect (live_explosions () == 0, "missing model leaves the pool empty", -1);
	expect (mod_calls == calls, "a missing model is looked up once per map", -1);
	expect (run_frame (0.01) == 0, "missing model links nothing", -1);

	/* Both acid impacts drop detail at exactly 70 ms. Each sprite uses
	 * six draws: blobs pick a model instead of rolling brightness. */
	for (r = 0; r < 4; ++r)
	{
		int blob = r & 1, slow = r & 2;
		int type = blob ? HWTE_ACIDBLOB : HWTE_ACIDBALL;
		int bursts = (int[]){5, 12, 3, 5}[r];
		int chunks = (int[]){0, 8, 0, 4}[r];
		int next;

		reset_world ();
		host_frametime = slow ? 0.07 : 0.069;
		begin (type);
		put_coord3 (10, 20, 30);
		srand (42);
		for (n = 0; n < bursts * 6 + chunks * 10; ++n)
			(void)rand ();
		next = rand ();
		srand (42);
		run_exact (type, "acid impact");
		expect (live_explosions () == bursts + chunks && rand () == next,
				"acid impact budget and RNG cursor", type);
		srand (42);
		for (n = 0; n < bursts; ++n)
		{
			ex = &hwcl_explosions[n];
			for (int axis = 0; axis < 3; ++axis) (void)rand ();
			int pick = rand (); /* model for blobs, light for balls */
			int model = !blob || pick % 4 == 0 ? HWM_AXPLSN_2 : pick % 4 == 1 ? HWM_AXPLSN_1 : HWM_AXPLSN_5;
			expect (ex->model == HWCL_TEntModel (model), "weighted acid model", type);
			(void)rand ();
			(void)rand ();
			expect (ex->flags == (slow ? 0 : (MLS_ABSLIGHT | DRF_TRANSLUCENT)) &&
					(blob ? ex->abslight == 1 : (ex->abslight >= 160 && ex->abslight < 184)) &&
					ex->velocity[0] == (ex->origin[0] - 10) * (blob ? 25 : 6) &&
					ex->endTime == ex->startTime + 0.25, "acid burst lighting, spread and duration", type);
		}
		srand (42);
		for (int j = 0; j < bursts * 6; ++j) (void)rand ();
		for (; n < bursts + chunks; ++n)
		{
			ex = &hwcl_explosions[n];
			int rolls[10];
			for (int j = 0; j < 10; ++j) rolls[j] = rand ();
			for (int axis = 0; axis < 3; ++axis)
			{
				int velocity = axis == 2 ? rolls[axis] % 200 + 200 : rolls[axis] % 500 - 250;
				expect (ex->origin[axis] == (axis + 1) * 10 && ex->velocity[axis] == velocity &&
					ex->angles[axis] == rolls[3 + axis] % 360 &&
					ex->avel[axis] == (rolls[6 + axis] % 850 - 425) * 4,
					"acid debris follows sprite draws with its own spread and lift", axis);
			}
			expect (ex->frameFunc == HWCL_ChunkThink && ex->data == THINGTYPE_ACID &&
				ex->model == HWCL_TEntModel (HWM_SUCWP2P) && ex->exflags == HWEX_ROTATE &&
				ex->scale == 45 + rolls[9] % 10 && ex->endTime == cl.time + 4,
					"blob ejects rotating acid chunks", type);
		}
	}

	/* 13. drawing: gibs link, and are gone by their end time */
	reset_world ();
	put_gibs ();
	run_exact (HWTE_PLAYER_DEATH, "gibs");
	n = live_explosions ();
	expect (n == 12, "fast frame: all 12 gibs", -1);
	for (r = 0; r < n; ++r) hwcl_explosion_ents[r].lerp_marker = 99;
	expect (run_frame (0.01) == n, "every gib is linked", -1);
	for (r = 0; r < n; ++r)
	{
		expect (!cl_visedicts[r]->lerp_marker, "first draw clears prior tenant's lerp state", r);
		cl_visedicts[r]->lerp_marker = r + 1;
	}
	expect (cl_visedicts[0] && cl_visedicts[0]->model &&
			cl_visedicts[0]->frame >= 0 && cl_visedicts[0]->frame < 5,
			"linked entity has a model and a frame in range", -1);
	expect (run_frame (0.01) == n, "second frame links every gib", -1);
	for (r = 0; r < n; ++r)
		expect (cl_visedicts[r]->lerp_marker == r + 1, "repeat draw preserves lerp state", r);
	expect (run_frame (5.0) == 0 && live_explosions () == 0,
			"gibs gone after their 4 seconds", -1);

	/* a slow frame makes 4 of the 12, as the original did */
	reset_world ();
	host_frametime = 0.1;
	put_gibs ();
	run_exact (HWTE_PLAYER_DEATH, "gibs, slow frame");
	expect (live_explosions () == 4, "slow frame: 4 gibs", -1);

	/* Gib models are selected last; firewall sprites share one model up front. */
	for (int death = 0; death <= 1; ++death)
	{
		int type = death ? HWTE_PLAYER_DEATH : HWTE_FIREWALL_IMPACT;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "impact sound bank", type);
		begin (type);
		put_coord3 (1, 2, 3);
		if (death) put_bytes (4, 0);
		srand (42);
		if (death)
			for (int j = 0; j < 14; ++j) (void)rand ();
		int next = rand ();
		srand (42);
		host_status = 0;
		cancel_model = 3;
		run_exact (type, "cancel impact model");
		cancel_model = 0;
#ifdef GLQUAKE
		const char *expected = death ? "B" : "S";
#else
		const char *expected = "";
#endif
		expect (host_status == 3 && !live_explosions () && !impact.sample &&
				!strcmp (impact.calls, expected) && rand () == next,
				"cancel stops later impact draws and sound", type);
	}

	for (int style = 0; style <= 3; ++style)
	{
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "death variants", style);
		host_frametime = .1;
		begin (HWTE_PLAYER_DEATH);
		put_coord3 (1, 2, 3);
		put_bytes (3, 0);
		put_byte (style);
		srand (42);
		for (n = 0; n < 4 * 14; ++n) (void)rand ();
		int id = style == 1 ? (rand () & 1 ? HWS_GIB1 : HWS_GIB2) :
				style == 0 ? HWS_BIG_GIB : HWS_TELEFRAG;
		int next = rand ();
		srand (42);
		host_status = 0;
		cancel_sound = 3;
		run_exact (HWTE_PLAYER_DEATH, "death playback after gibs");
		cancel_sound = 0;
		expect (live_explosions () == 4 && rand () == next &&
				(style == 3 ? !host_status && !impact.sample :
				 host_status == 3 && !sound_channel && impact.sample == hwcl_tent_sfx[id]->name),
				"death variant follows all pieces and preserves them on cancellation", style);
	}

	/* Replay Raven's launch arithmetic independently of model availability. */
	for (r = 0; r < 6; ++r)
	{
		int force = (r & 1) ? 255 : 0;
		int pieces = force ? 4 : 12;
		int next;

		reset_world ();
		int loaded = 0;
		models_missing = r >= 2;
		if (r >= 4)
		{
			HWCL_TEntModel (HWM_FLESH2);
			models_missing = false;
		}
		host_frametime = force ? 0.07 : 0.069;
		begin (HWTE_PLAYER_DEATH);
		put_coord3 (1, 2, 3);
		put_byte (255);
		put_byte (63);
		put_byte (force);
		put_byte (10); /* silent style */
		srand (42);
		run_exact (HWTE_PLAYER_DEATH, "debris launch");
		next = rand ();
		srand (42);
		for (n = 0; n < pieces; ++n)
		{
			vec3_t org, velocity;
			if (models_missing)
			{
				for (int j = 0; j < 14; ++j) (void)rand ();
				continue;
			}
			float power, yaw, tilt;
			if (r >= 4)
			{
				for (int j = 0; j < 13; ++j) (void)rand ();
				int model = HWM_FLESH1 + rand () % 3;
				if (model != HWM_FLESH2)
					expect (hwcl_explosions[loaded++].model == HWCL_TEntModel (model),
						"missing gib variant leaves no slot gap", n);
				continue;
			}
			ex = &hwcl_explosions[loaded++];
			org[0] = 1 + rand () % 40 - 20;
			org[1] = 2 + rand () % 40 - 20;
			org[2] = 3 + rand () % 40;
			power = 3.5 + (rand () % 100) / 100.0;
			power *= force;
			yaw = 255 * 6.28 / 256.0 + (rand () % 100) / 50.0 - 1.0;
			tilt = 63 * 6.28 / 256.0 + (rand () % 100) / 100.0 - 0.5;
			reference_direction (yaw, tilt, power, velocity);
			expect (!memcmp (org, ex->origin, sizeof(org)) && !memcmp (velocity, ex->velocity, sizeof(velocity)),
						"debris origin and velocity match C", r);
			for (int j = 0; j < 3; ++j)
				expect (ex->angles[j] == rand () % 360, "debris angle", r);
			for (int j = 0; j < 3; ++j)
				expect (ex->avel[j] == rand () % 850 - 425, "debris spin", r);
			expect (ex->scale == 80 + rand () % 40, "debris scale", r);
			expect (ex->model == HWCL_TEntModel (HWM_FLESH1 + rand () % 3) &&
				ex->exflags == HWEX_ROTATE && ex->frameFunc == HWCL_ChunkThink &&
				ex->data == THINGTYPE_FLESH && ex->startTime == cl.time && ex->endTime == cl.time + 4,
				"gib model follows launch draws and retains rotating flesh motion", n);
		}
		expect (live_explosions () == loaded, "debris budget", r);
		expect (rand () == next, "debris RNG cursor including missing models", r);
	}

	/* the visedict list is never overrun */
	reset_world ();
	fill_pool ();
	cl.time += 0.01;
	cl_numvisedicts = MAX_VISEDICTS - 10;
	HWCL_UpdateTempEntities ();
	expect (cl_numvisedicts == MAX_VISEDICTS, "visedicts capped, not overrun", -1);
	expect (hwcl_explosions[9].drawn && !hwcl_explosions[10].drawn,
			"only admitted slots count as drawn", -1);
	expect (cl_visedicts[MAX_VISEDICTS - 10] == &hwcl_explosion_ents[0] &&
			cl_visedicts[MAX_VISEDICTS - 1] == &hwcl_explosion_ents[9],
			"explosions append in slot order after existing visible entities", -1);

	/* A cancelled first lookup consumes the count and model rolls only. */
	reset_world ();
	ex = HWCL_NewExplosion (HWM_SM_EXPLD);
	VectorSet (ex->velocity, 1, 2, 3);
	srand (83);
	(void)rand ();
	(void)rand ();
	int after_model = rand ();
	srand (83);
	host_status = 0;
	cancel_model = 3;
	HWCL_MultiGrenadeThink (ex);
	cancel_model = 0;
	expect (host_status == 3 && live_explosions () == 1 && rand () == after_model &&
			ex->frameFunc == HWCL_MultiGrenadeExplodeSound &&
			!memcmp (ex->velocity, vec3_origin, sizeof(vec3_t)),
			"cancelled grenade stops parent without launching later pieces", -1);

	/* Replay the launch draws independently, including failed allocations. */
	for (r = 0; r < 4; ++r)
	{
		reset_world ();
		ex = HWCL_NewExplosion (HWM_SM_EXPLD);
		ex->data = 250;
		VectorSet (ex->origin, 10, 20, 30);
		VectorSet (ex->velocity, 7, -8, 9);
		VectorSet (ex->accel, -4, 5, -6);
		models_missing = true;
		if (r & 1) HWCL_TEntModel (HWM_GEN_EXPL);
		if (r & 2) HWCL_TEntModel (HWM_BG_EXPLD);
		models_missing = false;
		srand (83);
		HWCL_MultiGrenadeThink (ex);
		int next = rand();
		srand (83);
		int count = (rand() & 2) + 6;
		int loaded = 0;
		expect (!memcmp (ex->velocity, vec3_origin, sizeof(vec3_t)) &&
			!memcmp (ex->accel, vec3_origin, sizeof(vec3_t)) &&
			ex->frameFunc == HWCL_MultiGrenadeExplodeSound, "burst stops parent before spawning", r);
		for (n = 1; n <= count; ++n)
		{
			int kind = n % 3;
			int model = (rand() & 1) ? HWM_GEN_EXPL : HWM_BG_EXPLD;
			if (r & (model == HWM_GEN_EXPL ? 1 : 2)) continue;
			hwcl_explosion_t *piece = &hwcl_explosions[++loaded];
			expect (piece->model == HWCL_TEntModel (model), "grenade model draw order", n);
			double start = cl.time;
			if (!kind)
			{
				for (int axis = 0; axis < 3; ++axis)
					expect (piece->origin[axis] == ex->origin[axis] + (rand() % 50 - 25), "grenade jitter", n);
				start += (float)(rand() / RAND_MAX * .2);
				expect (!piece->frameFunc, "stationary burst does not recurse", n);
			}
			else
			{
				int range = kind == 1 ? 80 : 600;
				for (int axis = 0; axis < 2; ++axis)
					expect (piece->velocity[axis] == rand() % range - range / 2, "grenade spread", n);
				expect (piece->velocity[2] == (kind == 1 ? rand() % 150 + 150 : 0) &&
					piece->frameFunc == HWCL_MultiGrenadePieceThink &&
					piece->exflags == (kind == 1 ? HWEX_RISING : 0),
					"grenade branch velocity and family", n);
			}
			float jitter = rand() / RAND_MAX * (kind ? .3 : .2) - (kind ? .15 : .1);
			float boost = rand() / RAND_MAX * .2;
			expect (piece->startTime == start && piece->endTime == start + .5 + jitter &&
				piece->data == (float)(250 * (.7 + boost)), "grenade clocks and strength", n);
		}
		expect (live_explosions () == loaded + 1, "grenade launch count", r);
		expect (rand() == next, "grenade launch draw cursor", r);
	}
	for (r = 0; r < 2; ++r)
	{
		reset_world ();
		ex = HWCL_NewExplosion (HWM_GEN_EXPL);
		ex->data = 250;
		int count = r ? 8 : 6;
		expect (!HWCL_TryGrenadePieces (ex, 10, r ? max_grenade_draw : zero_grenade_draw,
				RAND_MAX) &&
				live_explosions () == count + 1, "full grenade burst size", r);
		for (n = 1; n <= count; ++n)
		{
			const hwcl_explosion_t *piece = &hwcl_explosions[n];
			float jitter = n % 3 ? .15f : .1f;
			expect (piece->startTime == 10.0 + (r && !(n % 3) ? .2f : 0) &&
				piece->endTime == piece->startTime + .5 + (r ? jitter : -jitter) &&
				piece->data == (r ? 225 : 175), "grenade roll extremes across cycles", n);
		}
	}

	/* Fragment schedules use integer random quotients and float jitter. */
	reset_world ();
	ex = HWCL_NewExplosion (HWM_GEN_EXPL);
	ex->velocity[0] = ex->accel[2] = 12;
	grenade_rolls[0] = RAND_MAX;
	grenade_rolls[1] = RAND_MAX - 1;
	grenade_cursor = 0;
	expect (!run_fragment (ex, 14, 0) && grenade_cursor == 2 && live_explosions () == 1 &&
			ex->data == 70 && !ex->velocity[0] && !ex->accel[2] &&
			ex->frameFunc == HWCL_MultiGrenadeExplodeSound &&
			ex->startTime == 100 + (1 - 1 / 180.0 + 0.1f - 0.3) * 1.25 &&
			ex->endTime == ex->startTime + 14 * 0.1 - 0.4f, "terminal fragment schedule", -1);
	ex->data = 250;
	grenade_rolls[0] = 0;
	grenade_rolls[1] = RAND_MAX;
	grenade_rolls[2] = 3;
	grenade_cursor = 0;
	expect (!run_fragment (ex, 15, 0) && grenade_cursor == 28 && live_explosions () == 6 &&
			ex->startTime == 99.6 && ex->endTime == 101.1,
			"long fragment shifts both clocks after clamping", -1);
	grenade_cursor = 1;
	expect (!run_fragment (ex, 15, 1) && grenade_cursor == 11 && live_explosions () == 8 &&
			ex->startTime < 100 && ex->endTime == ex->startTime + 1.5 + 0.2f,
			"rising fragment neither clamps nor shifts", -1);
	for (r = 0; r < 2; r++)
	{
		int next, children;
		reset_world ();
		ex = HWCL_NewExplosion (HWM_GEN_EXPL);
		ex->data = 71;
		srand (42);
		for (n = 0; n < 2 - r; n++) (void)rand ();
		next = rand ();
		srand (42);
		ex->exflags = r ? HWEX_RISING : 0;
		HWCL_MultiGrenadePieceThink (ex);
		expect (live_explosions () == 1 && rand () == next, "power 71 stops before child rolls", r);
		ex->data = 72;
		srand (42);
		for (n = 0; n < 2 - r; n++) (void)rand ();
		children = 2 + (r ? rand () % 3 : (rand () & 3));
		for (n = 0; n < children * (5 - r); n++) (void)rand ();
		next = rand ();
		srand (42);
		HWCL_MultiGrenadePieceThink (ex);
		expect (live_explosions () == children + 1 && rand () == next &&
				hwcl_explosions[1].frameFunc == HWCL_MultiGrenadePieceThink &&
				hwcl_explosions[1].exflags == (r ? HWEX_RISING : 0),
				"recursive fragments preserve family and random stream", r);

		/* Only a maximum draw gives a nonzero integer quotient. */
		memset (grenade_rolls, 0, sizeof(grenade_rolls));
		int first = 3 - r; /* scheduling draws, including a two-child count */
		grenade_rolls[first + 1] = 299;
		grenade_rolls[first + 2] = 9;
		grenade_rolls[first + 3 - r] = RAND_MAX;
		reset_world ();
		cl.time = 100;
		ex = HWCL_NewExplosion (HWM_SM_EXPLD);
		VectorSet (ex->origin, 10, 20, 30);
		ex->data = 250;
		for (int pick = 0; pick < 8; ++pick)
		{
			grenade_cursor = 0;
			grenade_rolls[first + 4 - r] = pick;
			int model = r ? (pick & 1 ? HWM_GEN_EXPL : HWM_BG_EXPLD) : (pick ? HWM_BG_EXPLD : HWM_FL_EXPLD);
			qmodel_t *expected = HWCL_TEntModel (model);
			expected->numframes = 7;
			int status = run_fragment (ex, 5, r);
			expect (!status && grenade_cursor == first + 2 * (5 - r) &&
					hwcl_explosions[1 + 2 * pick].model == expected,
					"fragment model weights and draw count", pick);
		}
		const hwcl_explosion_t *child = &hwcl_explosions[15];
		expect (child->origin[0] == (r ? -5 : -40) && child->origin[1] == (r ? 34 : 69) &&
			child->origin[2] == (r ? 67 : 35) && child->data == (r ? 220 : 225) &&
			child->startTime == 100.01 && child->endTime == 100.01 + 7 * .1,
			"recursive fragment maximum roll and model clock", r);

		reset_world ();
		ex = HWCL_NewExplosion (HWM_SM_EXPLD);
		ex->data = 72;
		models_missing = true;
		srand (42);
		ex->exflags = r ? HWEX_RISING : 0;
		HWCL_MultiGrenadePieceThink (ex);
		expect (live_explosions () == 1 && rand () == next, "missing children consume all placement draws", r);

		reset_world ();
		ex = HWCL_NewExplosion (HWM_SM_EXPLD);
		ex->data = 72;
		cancel_model = 3;
		srand (42);
		ex->exflags = r ? HWEX_RISING : 0;
		HWCL_MultiGrenadePieceThink (ex);
		cancel_model = 0;
		int after_cancel = rand ();
		srand (42);
		for (n = 0; n < (3 - r) + (5 - r); ++n) (void)rand ();
		expect (host_status == 3 && live_explosions () == 1 && after_cancel == rand (),
				"cancelled child lookup stops after one placement", r);

		reset_world ();
		ex = HWCL_NewExplosion (HWM_SM_EXPLD);
		ex->data = 72;
		ex->origin[2] = 1000;
		memset (grenade_rolls, 0, sizeof(grenade_rolls));
		grenade_cursor = 0;
		expect (!run_fragment (ex, 5, r) && hwcl_explosions[1].origin[2] == (r ? 1030 : 996) &&
				hwcl_explosions[2].origin[2] == hwcl_explosions[1].origin[2],
			"siblings use the same origin while the parent survives", r);

		reset_world ();
		fill_pool ();
		for (n = 0; n < HWCL_MAX_EXPLOSIONS; ++n)
			hwcl_explosions[n].startTime = cl.time + 1;
		ex = hwcl_explosions; /* slot zero is reused when no start predates now */
		ex->data = 72;
		ex->origin[2] = 1000;
		grenade_cursor = 0;
		expect (!run_fragment (ex, 5, r) && ex->origin[2] == (r ? 1060 : 992) &&
				ex->data == (r ? -20 : 0),
			"two parent replacements accumulate offsets but read reset power", r);
	}

	/* 18. pool_full_think_reuses_linked_slot: with every slot live, a
	 * spawning think in a high slot reuses the oldest -- low -- slots,
	 * which this frame has already linked.  Their entities must be left
	 * exactly as linked: the sky pass reads e->model->type from every
	 * visedict, and a zeroed one is a NULL deref. */
	reset_world ();
	fill_pool ();
	ex = &hwcl_explosions[120];
	ex->frameFunc = HWCL_MultiGrenadeThink;
	ex->data = 250;
	{
		unsigned int gen_before[HWCL_MAX_EXPLOSIONS];
		int reused_linked = 0;

		memcpy (gen_before, hwcl_explosion_gen, sizeof(gen_before));
		allocs = hwcl_tent_allocs;
		run_frame (0.01);
		for (n = 0; n < 120; n++)
			reused_linked += hwcl_explosion_gen[n] != gen_before[n];
		expect (hwcl_tent_allocs - allocs >= 6 && reused_linked >= 6,
				"pool_full_think_reuses_linked_slot: the think reused "
				"slots linked earlier this frame", -1);
		expect (cl_numvisedicts == HWCL_MAX_EXPLOSIONS,
				"pool_full_think_reuses_linked_slot: each slot linked once", -1);
		expect (visedicts_intact (),
				"pool_full_think_reuses_linked_slot: every linked entity "
				"has a model and is unchanged since it was linked", -1);
		/* next frame the reused slots draw their new explosions */
		run_frame (0.01);
		expect (visedicts_intact (),
				"pool_full_think_reuses_linked_slot: next frame intact", -1);
	}

	/* 19. think_reuses_own_slot: the running think's first allocation is
	 * its own slot (the oldest).  That slot now holds a new explosion; it
	 * must not be linked this frame under the old one's frame number. */
	reset_world ();
	fill_pool ();
	hwcl_explosions[120].startTime = cl.time - 500;	/* now the oldest */
	hwcl_explosions[120].frameFunc = HWCL_MultiGrenadeThink;
	hwcl_explosions[120].data = 250;
	{
		unsigned int gen120 = hwcl_explosion_gen[120];
		int linked120 = 0;

		run_frame (0.01);
		for (n = 0; n < cl_numvisedicts; n++)
			linked120 += cl_visedicts[n] == &hwcl_explosion_ents[120];
		expect (hwcl_explosion_gen[120] != gen120,
				"think_reuses_own_slot: the think took its own slot", -1);
		expect (linked120 == 0,
				"think_reuses_own_slot: the reused slot waits a frame", -1);
		expect (visedicts_intact (), "think_reuses_own_slot: visedicts intact", -1);
	}

	reset_world ();
	ex = HWCL_NewExplosion (HWM_TEMPMETR);
	ex->data = THINGTYPE_METEOR;
	ex->scale = 100;
	host_frametime = 0.125;
	ex->endTime = cl.time + 5 * host_frametime;
	HWCL_ChunkThink (ex);
	expect (ex->scale == 100 && ex->velocity[2] == -100 && chunk_trail == rt_smoke,
			"meteor unchanged at five-frame boundary", -1);
	cl.time += 0.0625;
	HWCL_ChunkThink (ex);
	expect (ex->abslight == 200 && ex->scale == 140 && ex->angles[0] == 20 &&
			ex->flags == (DRF_TRANSLUCENT | MLS_ABSLIGHT), "meteor enters fade", -1);
	cl.time += 0.0625;
	test_leaf.contents = CONTENTS_SOLID;
	ex->oldorg[2] = 7;
	ex->avel[0] = 42;
	HWCL_ChunkThink (ex);
	expect (ex->abslight == 165 && ex->origin[2] == 7 && !ex->avel[0] &&
			ex->velocity[2] == -100 && trail_start[2] == 23 && ex->oldorg[2] == 7,
			"resting meteor emits raised smoke at four-frame boundary", -1);
	ex->data = THINGTYPE_ICE;
	chunk_trail = -1;
	HWCL_ChunkThink (ex);
	expect (ex->velocity[2] == -50 && chunk_trail == -1, "resting ice has half gravity without a trail", -1);
	test_leaf.contents = CONTENTS_EMPTY;
	ex->scale = 99;
	host_frametime = 0.01;
	ex->velocity[2] = 0.1f;
	HWCL_ChunkThink (ex);
	expect (ex->velocity[2] == (float)((float)(0.1f - 8.0) + 4.0) && chunk_trail == rt_ice &&
			ex->scale == 99, "ice gravity rounds between assignments", -1);
	ex->endTime = cl.time + 0.02;
	ex->data = THINGTYPE_FLESH;
	HWCL_ChunkThink (ex);
	expect (chunk_trail == rt_blood && ex->scale == 79, "flesh shrinks and bleeds", -1);
	ex->data = THINGTYPE_ACID;
	HWCL_ChunkThink (ex);
	expect (chunk_trail == rt_grensmoke, "acid uses grenade smoke", -1);
	chunk_trail = -1;
	ex->data = THINGTYPE_GREENFLESH;
	HWCL_ChunkThink (ex);
	expect (chunk_trail == rt_grensmoke, "green flesh uses grenade smoke", -1);

	for (int resting = 0; resting <= 1; ++resting)
	for (int seed = 1; seed <= 8; ++seed)
	{
		const vec3_t start = {12.5f, -21.25f, 7};
		vec3_t expected;
		reset_world ();
		test_leaf.contents = resting ? CONTENTS_SOLID : CONTENTS_EMPTY;
		ex = HWCL_NewExplosion (HWM_TEMPMETR);
		ex->data = THINGTYPE_METEOR;
		VectorCopy (start, ex->oldorg);
		VectorCopy (start, expected);
		srand (seed);
		if (resting)
		{
			expected[0] += rand() % 7 - 3;
			expected[1] += rand() % 7 - 3;
			expected[2] += 16;
		}
		int next = rand();
		srand (seed);
		chunk_trail = -1;
		HWCL_ChunkThink (ex);
		expect (chunk_trail == rt_smoke && !memcmp (trail_start, expected, sizeof(expected)) &&
			!memcmp (ex->oldorg, start, sizeof(start)) && rand() == next,
			"only resting meteor smoke draws jitter, without moving the rollback point", seed);
	}

	/* Only fast red flesh and acid consume a collision draw. Both
	 * effects must see the previous position, before gravity resumes. */
	for (int material = 0; material < 3; ++material)
	for (int speed = 100; speed <= 101; ++speed)
	for (int seed = 1; seed <= 8; ++seed)
	{
		int draw, next;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "chunk sound bank", material);
		test_leaf.contents = CONTENTS_SOLID;
		ex = HWCL_NewExplosion (HWM_FLESH1);
		ex->data = material == 0 ? THINGTYPE_FLESH : material == 1 ? THINGTYPE_ACID : THINGTYPE_GREENFLESH;
		VectorSet (ex->oldorg, 1, 2, 3);
		ex->velocity[0] = speed;
		srand (seed);
		draw = speed > 100 && material != 2 ? rand() : -1;
		next = rand();
		srand (seed);
		memset (&impact, 0, sizeof(impact));
		HWCL_ChunkThink (ex);
		expect (rand() == next && ex->origin[2] == 3 && !ex->velocity[0] && ex->velocity[2] == -8,
			"chunk rollback, draw and gravity order", material);
		if (draw >= 0 && material == 0)
			expect (!strcmp (impact.calls, "b") && impact.color == 136 + draw % 5, "flesh splash", speed);
		else if (draw >= 0 && draw % 3 == 0)
		{
			expect (!strcmp (impact.calls, "a") && impact.sample == hwcl_tent_sfx[HWS_DROPFIZZLE]->name,
				"acid fizzle", speed);
			/* Cancellation keeps the rewind but skips stopping and gravity. */
			srand (seed);
			VectorSet (ex->origin, 9, 8, 7);
			VectorSet (ex->velocity, 101, 0, 0);
			ex->avel[1] = 17;
			ex->scale = 100;
			ex->endTime = cl.time;
			host_status = 0;
			cancel_sound = 3;
			HWCL_ChunkThink (ex);
			cancel_sound = 0;
			expect (host_status == 3 && !memcmp (ex->origin, ex->oldorg, sizeof(vec3_t)) &&
					ex->velocity[2] == 0 && ex->avel[1] == 17 && ex->scale == 100 && rand () == next,
					"cancelled fizzle stops after rollback", seed);
		}
		else
			expect (!impact.calls[0], "silent chunk collision", speed);
	}

	for (int roll = 125; roll <= 126; ++roll)
	{
		reset_world ();
		hwcl_explosion_t emitter = {0};
		VectorSet (emitter.origin, 10, -20, 30);
		emitter.data = 245.5f;
		meteor_roll = roll - 6; /* first launch precedes the fractional roll */
		int status = HWCL_TryMeteorWave (&emitter, 3.25, .0625, draw_meteor);
		int count = 1 + (roll == 125);
		expect (!status && live_explosions () == count && meteor_roll == roll + 1 + 6 * (count - 1),
			"meteor threshold follows six draws and is inclusive", roll);
		for (n = 0; n < count; ++n)
		{
			int first = roll - 6 + 7 * n;
			ex = &hwcl_explosions[n];
			expect (ex->origin[0] == 10 + first - 80 && ex->origin[1] == -20 + first + 1 - 80 &&
					ex->data == emitter.data && ex->frameFunc == HWCL_MeteorBlastThink &&
					ex->origin[2] == 30 && ex->velocity[0] == first + 2 - 90 &&
					ex->velocity[1] == first + 3 - 90 && ex->velocity[2] == -1600 - (first + 4) &&
					ex->scale == 200 + (first + 5) % 120 && ex->startTime == 3.25 && ex->endTime == 5.25,
					"meteor launch consumes the wave draw stream in order", n);
		}
	}
	reset_world ();
	cancel_model = 3;
	host_frametime = .05;
	hwcl_explosion_t cancelled_emitter = {0};
	HWCL_MeteorCrushSpawnThink (&cancelled_emitter);
	expect (host_status == 3 && !live_explosions (), "cancelled meteor lookup stops the wave", -1);
	cancel_model = 0;

	reset_world ();
	/* Block each tenth in turn. Zero means clear, eleven means the
	 * distance ran out and no BSP lookup should occur. */
	for (meteor_block = 0; meteor_block <= 11; ++meteor_block)
	{
		reset_world ();
		hwcl_explosion_t meteor = {0};
		vec3_t start = {-4095.125f, 77.625f, 1500.75f};
		vec3_t end = {3911.375f, -131.125f, -2001.875f}, last, point;
		VectorCopy (start, meteor.oldorg);
		VectorCopy (end, meteor.origin);
		VectorCopy (start, last);
		meteor.data = meteor_block == 11 ? 80 : 160;
		meteor_probes = 0;
		chunk_trail = -1;
		int status = HWCL_StepMeteor (&meteor, .05, meteor_empty);
		expect (chunk_trail == rt_fireball && !memcmp (trail_start, start, sizeof(start)) &&
			!memcmp (trail_end, end, sizeof(end)), "meteor trails before collision rollback", meteor_block);
		int probes = meteor_block == 11 ? 0 : meteor_block ? meteor_block : 10;
		expect (!status && meteor_probes == probes && live_explosions () == (meteor_block ? 12 : 0) &&
			meteor.data == (meteor_block == 11 ? 0 : 80),
			"meteor stops at first obstruction or distance limit", meteor_block);
		for (n = 0; n < probes; ++n)
		{
			VectorScale (end, .1 * (n + 1), point);
			VectorMA (point, 1.0 - .1 * (n + 1), start, point);
			expect (!memcmp (point, meteor_points[n], sizeof(point)), "meteor probe rounding", n);
			if (n + 1 != meteor_block)
				VectorCopy (point, last);
		}
		expect (!memcmp (meteor.origin, meteor_block && probes ? last : end, sizeof(end)),
			"meteor keeps last free point only on collision", meteor_block);
	}
	/* A blocked first probe must roll back to the renderer-advanced start. */
	{
		reset_world ();
		hwcl_explosion_t meteor = {0};
		meteor.origin[0] = 48;
		meteor.data = 160;
		meteor_block = advance_trail = 1;
		meteor_probes = 0;
		int status = HWCL_StepMeteor (&meteor, .05, meteor_empty);
		advance_trail = 0;
		expect (!status && meteor_probes == 1 && meteor_points[0][0] == 12 && meteor.origin[0] == 8,
			"meteor probes and rolls back from the advanced trail start", -1);
	}
	/* Compare the next random value after the entire wave, not just its count. */
	static const struct { double dt; int whole, threshold; } waves[] = {
		{0, 0, -1}, {.00625, 0, 25}, {.05, 2, -1}, {.0625, 1, 25}
	};
	for (i = 0; i < sizeof(waves) / sizeof(waves[0]); ++i)
	for (int missing = 0; missing <= 1; ++missing)
	for (int seed = 0; seed < 128; ++seed)
	{
		reset_world ();
		hwcl_explosion_t emitter = {0};
		models_missing = missing;
		host_frametime = waves[i].dt;
		srand (seed);
		int count = missing ? 0 : waves[i].whole;
		for (int j = 0; j < 6 * count; ++j) (void)rand ();
		int attempt = waves[i].whole > 0;
		if ((!missing || !attempt) && waves[i].threshold >= 0 && rand () % 100 <= waves[i].threshold)
		{
			attempt = 1;
			if (!missing)
			{
				++count;
				for (int j = 0; j < 6; ++j) (void)rand ();
			}
		}
		int next = rand ();
		srand (seed);
		HWCL_MeteorCrushSpawnThink (&emitter);
		expect (live_explosions () == count && mod_calls == attempt && rand () == next,
			"meteor wave lookup, fractional roll and launch cursor", seed);
	}
	/* When the emitter is oldest, its first child replaces it. The
	 * second launch must use the recycled position, not a saved copy. */
	reset_world ();
	for (n = 0; n < HWCL_MAX_EXPLOSIONS; ++n)
	{
		ex = HWCL_NewExplosion (HWM_NULL);
		ex->startTime = cl.time - (n ? 1 : 2);
		ex->endTime = cl.time + 1;
	}
	ex = hwcl_explosions;
	ex->origin[2] = 77;
	ex->data = 160;
	host_frametime = .05;
	srand (42);
	HWCL_MeteorCrushSpawnThink (ex);
	srand (42);
	for (n = 0; n < 6; ++n) (void)rand ();
	expect (ex->frameFunc == HWCL_MeteorBlastThink && !ex->data &&
		hwcl_explosions[1].origin[0] == ex->origin[0] + (rand () % 160 - 80) &&
		!hwcl_explosions[1].origin[2] && !hwcl_explosions[1].data,
		"meteor wave follows recycled emitter", -1);
	reset_world ();
	begin (HWTE_METEOR_CRUSH);
	put_coord3 (0, 0, 0);
	put_short (160);
	put_short (0);
	run_exact (HWTE_METEOR_CRUSH, "meteor emitter packet");
	ex = hwcl_explosions;
	expect (ex->frameFunc == HWCL_MeteorCrushSpawnThink, "meteor emitter callback", -1);
	host_frametime = 0.05;
	if (ex->frameFunc)
		ex->frameFunc (ex);
	expect (live_explosions () == 3, "meteor pair launched", -1);
	ex = &hwcl_explosions[1];
	expect (ex->velocity[2] <= -1600 && ex->velocity[2] >= -1799 && ex->avel[1] == 800 &&
			ex->endTime == cl.time + 2 && ex->data == 160, "meteor launch state", -1);
	ex->origin[2] = 50;
	HWCL_MeteorBlastThink (ex);
	expect (ex->model && ex->data == 80 && chunk_trail == rt_fireball,
			"free flight spends travel distance", -1);
	HWCL_MeteorBlastThink (ex);
	expect (!ex->model && live_explosions () == 14, "exact travel limit emits twelve bursts", -1);
	ex = &hwcl_explosions[3];
	expect (ex->velocity[2] == (ex->origin[2] - 50) * 12 && ex->endTime == ex->startTime + 5 * 0.03 &&
			ex->abslight >= 160 && ex->abslight <= 223, "burst uses impact centre and model duration", -1);
	ex = &hwcl_explosions[2];
	test_leaf.contents = CONTENTS_SOLID;
	ex->oldorg[2] = 27;
	host_frametime = 0.0625;
	HWCL_MeteorBlastThink (ex);
	expect (!ex->model && ex->origin[2] == 27 && live_explosions () == 18,
			"slow wall impact emits five bursts at last free point", -1);

	/* A cancelled burst keeps its source alive, including when playback
	 * cancels after all sprites have been committed. */
	for (int playback = 0; playback <= 1; ++playback)
	{
		reset_world ();
		ex = HWCL_NewExplosion (HWM_TEMPMETR);
		ex->endTime = cl.time + 2;
		host_frametime = .05;
		host_status = 0;
		if (playback) cancel_sound = 3;
		else cancel_model = 3;
		/* Choose an audible roll after twelve seven-draw sprites. */
		unsigned seed = 0;
		do {
			srand (++seed);
			for (n = 0; n < 12 * 7; ++n) (void)rand ();
		} while (!(rand () & 1));
		srand (seed);
		HWCL_MeteorBlastThink (ex);
		cancel_sound = cancel_model = 0;
		expect (host_status == 3 && ex->model && ex->endTime == cl.time + 2 &&
				live_explosions () == (playback ? 13 : 1),
				"cancelled meteor keeps committed effects and skips retirement", playback);
	}

	for (int slow = 0; slow <= 1; ++slow)
	for (int mode = 0; mode < 3; ++mode)
	{
		const int models[] = {HWM_SM_EXPLD, HWM_SM_EXPLD, HWM_BG_EXPLD, HWM_GEN_EXPL};
		/* Fractional centres expose velocity computed from raw jitter instead
		 * of the displacement left after rounding the world position. */
		vec3_t centre = {0.1f, -0.3f, 0.7f};
		reset_world ();
		cl.time = 12.25;
		if (mode != 1)
			HWCL_TEntModel (HWM_SM_EXPLD)->numframes = 9;
		if (mode == 2) fill_pool ();
		ex = mode == 2 ? hwcl_explosions : HWCL_NewExplosion (HWM_TEMPMETR);
		VectorCopy (centre, ex->origin);
		models_missing = mode == 1;
		host_frametime = slow ? .051 : .05;
		srand (42);
		HWCL_MeteorBlastThink (ex);
		int next = rand ();
		srand (42);
		for (n = 0; n < (slow ? 5 : 12); ++n)
		{
			vec3_t org;
			for (int j = 0; j < 3; ++j)
				org[j] = centre[j] + (rand () % 10 - (j == 2 ? 0 : 5));
			int model = models[rand () % 4];
			if (models_missing) continue;
			hwcl_explosion_t *piece = &hwcl_explosions[n + (mode != 2)];
			if (piece == ex) VectorCopy (org, centre);
			for (int j = 0; j < 3; ++j)
				expect (piece->origin[j] == org[j] && piece->velocity[j] == (org[j] - centre[j]) * 12,
					"meteor burst follows recycled impact centre", n);
			int light = 160 + rand () % 64;
			int scale = 80 + rand () % 40;
			double start = cl.time + (rand () % 30) / 200.0;
			expect (piece->flags == (MLS_ABSLIGHT | DRF_TRANSLUCENT) && piece->abslight == light &&
				piece->scale == scale && piece->startTime == start && (piece == ex ? !piece->model :
				(piece->model == HWCL_TEntModel (model) &&
				 piece->endTime == start + (model == HWM_SM_EXPLD ? 9 : 5) * .03)),
				"meteor burst model, lighting and timing", n);
		}
		(void)rand (); /* sound */
		expect (!ex->model && rand () == next, "meteor burst draw order and retirement", mode);
	}

	static const struct { int roll; double dt; int spawn; } rates[] = {
		{199, .05, 1}, {199, .051, 0}, {179, .1, 1}, {180, .1, 0}
	};
	for (i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i)
	{
		reset_world ();
		ex = HWCL_NewExplosion (HWM_BLAST);
		ex->trail = rt_purify;
		sound_roll = rates[i].roll;
		int loads = mod_calls;
		int status = HWCL_TryTrailSprite (ex, 0, rates[i].dt, draw_sound);
		expect (!status && live_explosions () == 1 + rates[i].spawn &&
				mod_calls == loads + rates[i].spawn &&
				(!rates[i].spawn || hwcl_explosions[1].model == HWCL_TEntModel (HWM_RING)),
				"Purify rate gates model lookup and ring spawn", i);
	}
	for (int ring = 0; ring <= 1; ++ring)
	for (int mode = 0; mode < 4; ++mode)
	{
		reset_world ();
		if (mode == 2) fill_pool ();
		ex = mode == 2 ? hwcl_explosions : HWCL_NewExplosion (HWM_BLAST);
		VectorSet (ex->oldorg, 4, 5, 6);
		VectorSet (ex->origin, 10, -20, 30);
		VectorSet (ex->angles, 15, 25, -35);
		VectorSet (ex->velocity, 12, 13, 14);
		ex->skin = 3;
		models_missing = mode == 1;
		cl.time = 100.225; /* cross the even 100.2 tick in 50 ms */
		host_frametime = .05;
		allocs = hwcl_tent_allocs;
		chunk_trail = -1;
		ex->trail = ring ? rt_purify : rt_acidball;
		srand (42);
		if (ring) (void)rand ();
		int next = rand ();
		srand (42);
		host_status = 0;
		cancel_model = mode == 3 ? 3 : 0;
		HWCL_UpdateSpriteShot (ex);
		cancel_model = 0;
		expect (host_status == (mode == 3 ? 3 : 0) && rand () == next,
				"only Purify draws, even on cancellation, miss or slot reuse", mode);
		expect (chunk_trail == (ring ? rt_purify : rt_acidball) &&
			trail_start[0] == 4 && trail_end[0] == 10 && trail_end[1] == -20 &&
			hwcl_tent_allocs == allocs + (mode == 0 || mode == 2), "trail survives unavailable sprite", ring);
		if (mode == 1 || mode == 3) continue;
		hwcl_explosion_t *sprite = &hwcl_explosions[mode == 0];
		expect (sprite->model == HWCL_TEntModel (ring ? HWM_RING : HWM_MUZZLE1) &&
			sprite->origin[0] == (mode ? 0 : 10) && sprite->origin[1] == (mode ? 0 : -20) &&
			sprite->origin[2] == (mode ? 0 : 30) && sprite->angles[0] == (mode ? 0 : 15) &&
			sprite->angles[1] == (mode ? 0 : 25) && !sprite->skin &&
			!sprite->frameFunc && !sprite->velocity[0] && !sprite->velocity[1] &&
			sprite->angles[2] == (mode ? 90 : 55) && sprite->flags == DRF_TRANSLUCENT &&
			sprite->startTime == cl.time && sprite->endTime == cl.time + (ring ? 1.2 : .4),
			"trail sprite inherits post-allocation pose and rolls ninety degrees", ring);
		expect (sprite->scale == (ring ? 150 : 0) && sprite->velocity[2] == (ring ? 15 : 0) &&
			sprite->exflags == (ring ? HWEX_STILL_FRAME : 0) &&
			sprite->animation == (ring ? HWANIM_SMOKE_RING : 0), "only rings rise and animate", ring);
	}

	reset_world ();
	cl.time = 0;
	host_frametime = 0.05;
	ex = HWCL_NewExplosion (HWM_BLAST);
	ex->endTime = 2;
	ex->trail = rt_purify;
	HWCL_UpdateSpriteShot (ex);
	expect (live_explosions () == 2, "purify emits a ring at full probability", -1);
	ex = &hwcl_explosions[1];
	for (n = 0; n < 4; n++)
	{
		cl.time = (n * 3) / 10.0;
		run_frame (0);
		expect (ex->skin == n, "ring changes skin at each 300 ms boundary", n);
	}
	for (int meteor = 0; meteor <= 1; ++meteor)
	{
		int type = meteor ? HWTE_METEOR_CRUSH : HWTE_TELEPORT_LINGER;
		for (int bytes = 0; bytes < fixed_size (type); ++bytes)
		{
			reset_world ();
			begin (type);
			put_bytes (bytes, 255);
			expect (HWCL_ParseTempEntity () && msg_badread && !mod_calls &&
					!live_explosions () && !impact.calls[0], "short emitter packet has no effects", bytes);
		}
		for (int stage = 0; stage <= meteor; ++stage)
		{
			reset_world ();
			expect (!HWCL_TryPrecacheTEntSounds (), "emitter cancellation sound bank", type);
			begin (type);
			put_coord3 (1, 2, 3);
			put_short (-1);
			if (meteor) put_short (-1);
			host_status = 0;
			cancel_model = stage ? 0 : 3;
			cancel_sound = stage ? 3 : 0;
			run_exact (type, "cancel emitter with signed parameter");
			cancel_model = cancel_sound = 0;
			expect (host_status == 3 && live_explosions () == stage &&
					!strcmp (impact.calls, stage ? "a" : ""), "emitter load precedes sound", type);
			if (stage)
				expect (hwcl_explosions[0].data == -1, "signed distance survives mixer exit", type);
		}
	}

	for (int missing = 0; missing <= 1; ++missing)
	{
		reset_world ();
		cl.time = 123.625;
		expect (!HWCL_TryPrecacheTEntSounds (), "meteor emitter sound bank", missing);
		models_missing = missing;
		begin (HWTE_METEOR_CRUSH);
		put_coord3 (-6, 9, 12);
		put_short (1);
		put_short (-2);
		run_exact (HWTE_METEOR_CRUSH, "signed meteor distance");
		ex = hwcl_explosions;
		expect (live_explosions () == !missing && impact.sample && !strcmp (impact.sample, "weapons/explode.wav"),
			"meteor sound survives missing emitter", missing);
		if (!missing)
			expect (ex->origin[0] == -6 && ex->origin[1] == 9 && ex->origin[2] == 12 &&
				ex->data == -131071 && !ex->flags && ex->startTime == cl.time && ex->endTime == cl.time + .4,
				"unlit meteor emitter keeps signed long and fixed lifetime", missing);
	}
	reset_world ();
	models_missing = true;
	begin (HWTE_TELEPORT_LINGER);
	put_coord3 (10, -20, 30);
	put_short (16);
	run_exact (HWTE_TELEPORT_LINGER, "missing teleport linger model");
	expect (mod_calls == 1 && !live_explosions () && !impact.calls[0],
			"missing teleport emitter neither allocates nor plays meteor sound", -1);

	for (int ticks = -1; ticks <= 1; ++ticks)
	{
		reset_world ();
		cl.time = 123.625;
		begin (HWTE_TELEPORT_LINGER);
		put_coord3 (10, -20, 30);
		put_short (ticks);
		run_exact (HWTE_TELEPORT_LINGER, "signed teleport duration");
		ex = hwcl_explosions;
		expect (ex->model && ex->frameFunc == HWCL_TelEffectUpdate && ex->origin[1] == -20 &&
			ex->startTime == cl.time && ex->endTime == cl.time + ticks / 8.0 &&
			ex->flags == MLS_ABSLIGHT && ex->abslight == 128 && !ex->scale && !ex->data,
			"invisible emitter keeps signed coordinate deadline", HWTE_TELEPORT_LINGER);
	}

	reset_world ();
	ex = HWCL_NewExplosion (HWM_BLAST);
	cl.time = 1.125;
	host_frametime = 0.25;
	ex->trail = rt_acidball;
	HWCL_UpdateSpriteShot (ex);
	expect (live_explosions () == 1 && mod_calls == 1, "skipped acid tick avoids a model lookup", -1);
	cl.time = 1.25;
	host_frametime = 0.125;
	HWCL_UpdateSpriteShot (ex);
	host_frametime = 0.01;
	HWCL_UpdateSpriteShot (ex);
	expect (live_explosions () == 2, "acid emits only once within an even tick", -1);
	ex->frameFunc = HWCL_TelEffectUpdate;
	ex->endTime = cl.time + 1;
	host_frametime = 0.125;
	HWCL_TelEffectUpdate (ex);
	expect (!ex->frameFunc && live_explosions () == 3,
			"teleport may emit on its final callback", -1);
	for (int missing = 0; missing <= 1; ++missing)
	for (int seed = 0; seed < 32; ++seed)
	{
		reset_world ();
		cl.time = 1.25;
		host_frametime = .125;
		ex = HWCL_NewExplosion (HWM_BSPARK);
		VectorSet (ex->origin, 10, 20, 30);
		ex->endTime = cl.time + 1;
		ex->frameFunc = HWCL_TelEffectUpdate;
		models_missing = missing;
		srand (seed);
		float s, c;
		if (!missing)
			q_sincosrad (rand () * (1.0 / RAND_MAX) * 3.14159, &s, &c);
		int next = rand ();
		srand (seed);
		HWCL_TelEffectUpdate (ex);
		expect (!ex->frameFunc && ex->startTime == cl.time + .01 && rand () == next &&
			live_explosions () == 2 - missing, "final puff draw requires a model", seed);
		if (!missing)
		{
			hwcl_explosion_t *child = &hwcl_explosions[1];
			float x = 10 + c * 10, y = 20 + s * 10;
			expect (child->origin[0] == x && child->origin[1] == y &&
				child->velocity[0] == (20 - y) * 20 && child->velocity[1] == -(10 - x) * 20,
				"half-turn puff angle and tangent use rounded offsets", seed);
		}
	}

	for (int final = 0; final <= 1; ++final)
	{
		reset_world ();
		cl.time = 1.25;
		host_frametime = .125;
		ex = HWCL_NewExplosion (HWM_BSPARK);
		ex->startTime = -10;
		ex->endTime = cl.time + (final ? 1 : 2);
		ex->frameFunc = HWCL_TelEffectUpdate;
		srand (42);
		int first = rand ();
		srand (42);
		host_status = 0;
		cancel_model = 3;
		HWCL_TelEffectUpdate (ex);
		cancel_model = 0;
		expect (host_status == 3 && rand () == first && live_explosions () == 1 &&
				ex->startTime == -10 && ex->frameFunc == (final ? NULL : HWCL_TelEffectUpdate),
				"cancelled puff preserves retirement but skips launch and reschedule", final);
	}

	for (int full = 0; full <= 1; ++full)
	{
		reset_world ();
		cl.time = 1.25;
		host_frametime = .125;
		if (full) fill_pool ();
		ex = full ? hwcl_explosions : HWCL_NewExplosion (HWM_BSPARK);
		ex->startTime = -100;
		ex->endTime = cl.time + .01;
		ex->frameFunc = HWCL_TelEffectUpdate;
		HWCL_TelEffectUpdate (ex);
		expect (ex->startTime == (full ? cl.time + .01 : -100) &&
			ex->frameFunc == (full ? HWCL_TelPuffMove : NULL),
			"puff reschedule uses post-allocation deadline and excludes equality", full);
	}

	/* Delayed, expired and non-colliding effects share the same frame step. */
	for (int mode = 0; mode < 4; ++mode)
	{
		reset_world ();
		ex = HWCL_NewExplosion (HWM_AXTAIL);
		ex->startTime = cl.time + .5;
		ex->endTime = mode == 1 ? cl.time + .25 : cl.time + 1;
		ex->origin[0] = 17;
		ex->velocity[0] = 8;
		ex->exflags = mode == 2 ? 0 : HWEX_COLLIDE;
		test_leaf.contents = mode == 1 || mode == 3 ? CONTENTS_EMPTY : CONTENTS_SOLID;
		leaf_probes = 0;
		expect (!run_frame (.25) && leaf_probes == (mode != 2) &&
			(mode == 2 || last_probe[0] == 17), "probe before motion and expiry only for collision", mode);
		expect (!!ex->model == (mode >= 2) && ex->origin[0] == (mode >= 2 ? 19 : 17),
			"retired effects stop while delayed survivors move", mode);
	}

	reset_world ();
	ex = HWCL_NewExplosion (HWM_AXTAIL);
	ex->startTime = cl.time + 0.5;
	ex->endTime = ex->startTime + 1;
	ex->origin[0] = 1;
	ex->velocity[0] = 4;
	ex->accel[0] = -8;
	ex->avel[2] = 20;
	expect (!run_frame (0.25) && ex->oldorg[0] == 1 && ex->origin[0] == 2 &&
			ex->velocity[0] == 2 && ex->angles[2] == 0,
			"delayed effect moves before accelerating, without implicit rotation", -1);
	ex->exflags = HWEX_ROTATE;
	expect (run_frame (0.25) == 1 && ex->oldorg[0] == 2 && ex->origin[0] == 2.5 &&
			cl_visedicts[0]->angles[2] == 5 && cl_visedicts[0]->frame == 0,
			"first visible step rotates and starts at frame zero", -1);
	expect (run_frame (0.5) == 1 && cl_visedicts[0]->frame == 2,
			"half lifetime selects the middle frame", -1);
	ex->exflags = HWEX_STILL_FRAME;
	ex->data = -2;
	expect (run_frame (0.25) == 1 && cl_visedicts[0]->frame == 0,
			"negative still frame clamps without delaying the effect", -1);
	expect (!run_frame (0.25) && !ex->model, "expires exactly at end time", -1);

	reset_world ();
	ex = HWCL_NewExplosion (HWM_HANDFX);
	ex->animation = HWANIM_MISSILE;
	ex->startTime = cl.time + 0.25;
	ex->endTime = ex->startTime + 2;
	ex->scale = 50;
	ex->abslight = 26;
	expect (!run_frame (0.125) && ex->abslight == 26, "delayed flash does not fade", -1);
	expect (run_frame (0.125) && ex->abslight == 13 && ex->scale == 55 && ex->endTime > cl.time,
			"missile fade truncates after subtraction", -1);
	expect (run_frame (0.125) && ex->endTime == ex->startTime && !run_frame (0.125),
			"faded missile draws once before retirement", -1);
	ex = HWCL_NewExplosion (HWM_TELEPORT);
	ex->animation = HWANIM_TELEPORT;
	ex->startTime = cl.time;
	ex->endTime = cl.time + 2;
	ex->scale = 25;
	expect (run_frame (0.125) && ex->scale == 10 && ex->endTime > cl.time,
			"teleport survives at scale ten", -1);
	expect (run_frame (0.125) && ex->endTime == ex->startTime, "smaller teleport expires", -1);

	reset_world ();
	ex = HWCL_NewExplosion (HWM_BLAST);
	ex->startTime = cl.time;
	ex->endTime = cl.time + 1;
	ex->animation = HWANIM_SWORD;
	expect (run_frame (0.25) && ex->scale == 113 && ex->skin == 0, "sword odd skin tick", -1);
	ex->animation = HWANIM_ZAP;
	expect (run_frame (0.25) && ex->scale == 251 && ex->skin == 1, "zap even skin tick", -1);
	ex->animation = HWANIM_FIREBALL;
	expect (run_frame (0.125) && ex->scale == 157, "fireball grows from elapsed time", -1);
	ex->animation = HWANIM_SUNBALL;
	expect (run_frame (0.125) && ex->scale == 9, "sunball truncates before subtraction", -1);

	for (int zap = 0; zap <= 1; ++zap)
	for (int missing = 0; missing <= 1; ++missing)
	{
		int type = zap ? HWTE_CHAINLIGHTNING : HWTE_SWORD_EXPLOSION;
		reset_world ();
		cl.time = 42.125;
		stream_calls = 0;
		entities_present = false; /* Isolate the sword shock from its caster bolts. */
		if (zap) HWCL_TEntModel (HWM_STLGHTNG);
		models_missing = missing;
		if (zap)
		{
			begin (type);
			put_short (5);
			put_coord3 (1, 2, 3);
			put_coord3 (4, 5, 6);
			put_coord3 (0, 0, 0);
		}
		else
			put_fixed (type, fixed_size (type), 5);
		srand (42);
		if (zap && !missing) (void)rand ();
		int next = rand ();
		srand (42);
		run_exact (type, "spell shock with and without its model");
		expect (stream_calls == zap && live_explosions () == !missing && rand () == next,
			"only a loaded chain shock draws a skin", type);
		if (!missing)
			expect (hwcl_explosions[0].model == HWCL_TEntModel (HWM_VORPSHOK) &&
				hwcl_explosions[0].origin[2] == (zap ? 6 : 3) &&
				hwcl_explosions[0].startTime == cl.time &&
				hwcl_explosions[0].endTime == cl.time + (zap ? .3 : 1.0) &&
				hwcl_explosions[0].animation == (zap ? HWANIM_ZAP : HWANIM_SWORD),
				"shared shock model uses spell-specific animation and deadline", type);
	}

	for (int stage = 0; stage < 4; ++stage)
	{
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "sun impact sounds", stage);
		entities_present = true;
		if (stage == 1) HWCL_TEntModel (HWM_BLAST);
		host_status = stream_calls = 0;
		cancel_model = stage < 2 ? 3 : 0;
		cancel_sample = stage < 2 ? NULL : hwcl_tent_sfx[stage == 2 ? HWS_FIREBALL : HWS_SUNSTAFF];
		begin (HWTE_SUNSTAFF_POWER);
		put_short (5);
		put_coord3 (1, 2, 3);
		put_coord3 (10, 20, 30);
		run_exact (HWTE_SUNSTAFF_POWER, "cancel sun impact");
		expect (host_status == 3 && !stream_calls && live_explosions () == (stage < 2 ? stage : 2) &&
				impact.sample == (cancel_sample ? cancel_sample->name : NULL),
				"cancelled layer or sound stops before sun beam", stage);
		cancel_model = 0;
		cancel_sample = NULL;
		if (stage == 0)
			expect (HWCL_TEntModel (HWM_STSUNSF3) != NULL,
					"cancelled primary leaves overlay cache untouched", stage);
	}

	/* The sunstaff beam needs an entity; neither impact layer does. */
	for (r = 0; r < 5; ++r)
	{
		int type = r ? HWTE_SUNSTAFF_POWER : HWTE_FIREBALL;
		int layers = (r == 1 || r == 2) ? 2 : 1;
		reset_world ();
		stream_calls = 0;
		entities_present = r != 2;
		if (r >= 3)
		{
			models_missing = true;
			HWCL_TEntModel (r == 3 ? HWM_BLAST : HWM_STSUNSF3);
			models_missing = false;
		}
		begin (type);
		if (r)
		{
			put_short (5);
			put_coord3 (1, 2, 3);
		}
		put_coord3 (10, 20, 30);
		run_exact (type, "rotating spell impact");
		expect (live_explosions () == layers && stream_calls == (r && r != 2),
				"spell impact layers independent of beam source", r);
		for (n = 0; n < layers; ++n)
		{
			int overlay = n || r == 3;
			ex = &hwcl_explosions[n];
			expect (ex->model == HWCL_TEntModel (overlay ? HWM_STSUNSF3 : HWM_BLAST) &&
					ex->origin[0] == 10 && ex->scale == (r ? 200 : 1) && ex->abslight == 128 &&
					ex->exflags == HWEX_ROTATE && (ex->flags & MLS_ABSLIGHT) == MLS_ABSLIGHT &&
					ex->animation == (overlay ? HWANIM_NONE : r ? HWANIM_SUNBALL : HWANIM_FIREBALL) &&
					!!(ex->flags & DRF_TRANSLUCENT) == (r && !overlay) &&
					ex->endTime == cl.time + (r ? 0.8 : 1.0), "spell layer at endpoint", r);
		}
		expect (run_frame (0.25) == layers, "all spell layers draw", r);
		for (n = 0; n < layers; ++n)
		{
			ex = &hwcl_explosions[n];
			expect (ex->angles[0] == 12.5 && ex->angles[1] == 12.5 && ex->angles[2] == 12.5 &&
					ex->scale == (!r ? 63 : (n || r == 3) ? 200 : 84), "rotation and layer scaling", r);
		}
	}

	reset_world ();
	expect (!HWCL_TryPrecacheTEntSounds (), "spell impact sound bank", -1);
	models_missing = true;
	entities_present = false;
	begin (HWTE_SUNSTAFF_POWER);
	put_short (5);
	put_coord3 (4, 5, 6);
	put_coord3 (1, 2, 3);
	run_exact (HWTE_SUNSTAFF_POWER, "missing sunstaff layers");
	expect (!live_explosions () && impact.sample && !strcmp (impact.sample, "weapons/fbfire.wav"),
		"sun impact sound survives missing layers and beam source", -1);
	expect (!strchr (impact.calls, 'S'), "sun impact leaves no scorch", HWTE_SUNSTAFF_POWER);

	reset_world ();
	begin (HWTE_FIREBALL);
	put_coord3 (1, 2, 3);
	host_status = 0;
	cancel_model = 3;
	run_exact (HWTE_FIREBALL, "cancel fireball model");
	cancel_model = 0;
#ifdef GLQUAKE
	expect (host_status == 3 && !strcmp (impact.calls, "S"),
			"fireball scorches before model cancellation", HWTE_FIREBALL);
#else
	expect (host_status == 3 && !impact.calls[0], "software skips fireball scorch", HWTE_FIREBALL);
#endif

	/* 14. Negative still indices must not skip a draw. Short models still animate. */
	for (int frames = 0; frames <= 5; ++frames)
	{
		qmodel_t model = {"short", frames};
		reset_world ();
		ex = HWCL_AllocExplosion (&model);
		ex->startTime = cl.time;
		ex->endTime = cl.time + 1;
		ex->animation = HWANIM_FIREBALL;
		expect (run_frame (.5) == 1 && cl_visedicts[0]->frame == (frames ? (frames - 1) / 2 : 0) &&
			cl_visedicts[0]->scale == 126, "short models still animate", frames);
		ex->exflags = HWEX_STILL_FRAME;
		for (int index = -2; index <= 6; ++index)
		{
			ex->data = index;
			int expected = !frames || index < 0 ? 0 : index >= frames ? frames - 1 : index;
			expect (run_frame (.01) == 1 && cl_visedicts[0]->frame == expected,
				"still frame bounded by model", index);
		}
	}

	/* 15. a colliding flyer dies in a wall */
	reset_world ();
	begin (HWTE_AXE);
	put_coord3 (1, 2, 3);
	put_byte (0);
	put_byte (0);
	put_byte (100);
	run_exact (HWTE_AXE, "axe");
	expect (live_explosions () == 2, "axe: blade and tail", HWTE_AXE);
	test_leaf.contents = CONTENTS_SOLID;
	expect (run_frame (0.01) == 0 && live_explosions () == 0,
			"axe removed on hitting solid", HWTE_AXE);

	/* Each possible first solid sample, then a floor beyond the limit. */
	for (floor_depth = 0; floor_depth <= 256; ++floor_depth)
	{
		reset_world ();
		leaf_probes = floor_mismatch = 0;
		begin (HWTE_FIREWALL);
		put_short (-10 * 8);
		put_short (20 * 8);
		put_short (249); /* 31.125 */
		put_bytes (2, 0);
		put_byte (1);
		srand (42);
		run_exact (HWTE_FIREWALL, "grounded flame pair");
		srand (42);
		/* Light, floor model, then x/y jitter before the floor z draw. */
		for (n = 0; n < 4; ++n) (void)rand ();
		float floor_z = 31.125f - 16 * (floor_depth - 1) + (rand () % 6 + 21);
		(void)rand ();
		(void)rand ();
		float streak_z = 31.125f + (rand () % 6 - 3);
		expect (!floor_mismatch && leaf_probes == (floor_depth == 256 ? 256 : floor_depth + 1) &&
			live_explosions () == 2 && hwcl_explosions[0].origin[2] == floor_z &&
			hwcl_explosions[1].origin[2] == streak_z,
			"fire wall samples downward and backs up exactly one step", floor_depth);
	}
	floor_depth = -1;

	for (int power = 0; power <= 1; ++power)
	for (int bytes = 0; bytes < (power ? 13 : 9); ++bytes)
	{
		int type = power ? HWTE_POWERFLAME : HWTE_FIREWALL;
		reset_world ();
		test_dlight.radius = 0;
		begin (type);
		put_coord3 (1, 2, 3);
		put_bytes (3, 2);
		if (power) put_bytes (4, 255);
		buf_len = 1 + bytes;
		expect (HWCL_ParseTempEntity () && msg_badread && !test_dlight.radius && !live_explosions (),
				"short flame packet emits neither light nor sprites", bytes);
	}

	for (int stage = 0; stage < 3; ++stage)
	{
		int type = stage == 0 ? HWTE_POWERFLAME : HWTE_FIREWALL;
		reset_world ();
		test_leaf.contents = CONTENTS_SOLID;
		if (stage == 2)
		{
			HWCL_TEntModel (HWM_FIREWAL1);
			HWCL_TEntModel (HWM_FIREWAL5);
			HWCL_TEntModel (HWM_FIREWAL4);
		}
		begin (type);
		put_coord3 (1, 2, 3);
		put_bytes (3, 255);
		if (!stage) put_bytes (4, 255);
		srand (42);
		for (n = 0; n < (stage == 0 ? 1 : stage == 1 ? 2 : 5); ++n) (void)rand ();
		int next = rand ();
		srand (42);
		host_status = leaf_probes = 0;
		cancel_model = 3;
		run_exact (type, "cancel flame layer");
		cancel_model = 0;
		expect (host_status == 3 && live_explosions () == (stage == 2) &&
				leaf_probes == (stage == 2) && rand () == next,
				"cancelled flame stops before jitter, probes and later pairs", stage);
	}

	/* Zero pieces isolate the flash draw from the flame sprite draws. */
	for (int power = 0; power <= 1; ++power)
	{
		int type = power ? HWTE_POWERFLAME : HWTE_FIREWALL;
		reset_world ();
		cl.time = 12.125;
		test_dlight = (dlight_t){.decay = 7, .color = {1, 1, 1, 1}};
		begin (type);
		put_coord3 (-1, 2, 3);
		put_byte (0);
		put_byte (0);
		put_byte (0);
		if (power) put_bytes (4, 0);
		srand (42);
		int radius = 200 + (rand () & 31);
		int next = rand ();
		srand (42);
		run_exact (type, "flame light");
		expect (rand () == next && test_dlight.radius == radius && test_dlight.origin[0] == -1 &&
			test_dlight.die == (float)(cl.time + .001) && test_dlight.decay == 7 &&
			test_dlight.color[0] == 1 && test_dlight.color[3] == 1,
			"flame light uses one draw and keeps allocator defaults", type);
	}

	/* A non-axial ray at a large origin exposes endpoint rounding. */
	for (r = 0; r < 4; ++r)
	{
		vec3_t origin = {4095, -3900, 2550}, expected, actual = {0};
		float yaw = 217 * 6.28 / 256.0, pitch = 43 * 6.28 / 256.0;
		int distance = r == 0 ? -32768 : r == 1 ? 32767 : r == 2 ? 450 : 375;
		reference_direction (yaw, pitch, distance, expected);
		VectorAdd (expected, origin, expected);
		if (r < 2)
		{
			reset_world ();
			begin (HWTE_PURIFY1_EFFECT);
			put_coord3 (4095, -3900, 2550);
			put_byte (217);
			put_byte (43);
			put_short (distance);
			run_exact (HWTE_PURIFY1_EFFECT, "Purify signed distance limit");
			VectorCopy (hwcl_explosions[0].origin, actual);
		}
		else
		{
			VectorSubtract (expected, origin, expected);
			VectorScale (expected, .125, expected);
			int type = r == 3 ? HWTE_POWERFLAME : HWTE_FIREWALL;
			reset_world ();
			begin (type);
			put_coord3 (4095, -3900, 2550);
			put_byte (217);
			put_byte (43);
			put_byte (2);
			if (r == 3) put_bytes (4, 0);
			srand (42);
			run_exact (type, "non-axial flame step");
			VectorAdd (origin, expected, expected);
			if (r == 3)
			{
				float s, c;
				q_sincosrad (.3f, &s, &c);
				VectorMA (expected, -10 * c, basis_right, expected);
				expected[2] -= 10 * s;
			}
			/* Light, first pair, second leading layer and both floor picks for a wall. */
			srand (42);
			for (int j = 0; j < (r == 3 ? 10 : 12); ++j) (void)rand ();
			expected[0] += rand () % 8 - 4;
			expected[1] += rand () % 8 - 4;
			expected[2] += rand () % 6 - 3;
			VectorCopy (hwcl_explosions[3].origin, actual);
		}
		expect (!memcmp (actual, expected, sizeof(actual)), "rounded directed effect", r);
		if (r == 3)
			expect (last_basis_angles[0] == (float)(pitch*360/(2*M_PI)) &&
				last_basis_angles[1] == (float)(yaw*360/(2*M_PI)),
				"power flame basis uses a true turn", HWTE_POWERFLAME);
	}

	for (int power = 0; power <= 1; ++power)
	for (int missing = 0; missing < 4; ++missing)
	{
		static const int floor_models[] = {HWM_FIREWAL1, HWM_FIREWAL5, HWM_FIREWAL4};
		int type = power ? HWTE_POWERFLAME : HWTE_FIREWALL;
		reset_world ();
		models_missing = true;
		if (missing & 1)
			for (int j = 0; j < 3; ++j) HWCL_TEntModel (floor_models[j]);
		if (missing & 2) HWCL_TEntModel (HWM_FLAMESTR);
		models_missing = false;
		test_leaf.contents = CONTENTS_SOLID;
		leaf_probes = 0;
		begin (type);
		put_coord3 (1, 2, 3);
		put_byte (0);
		put_byte (0);
		put_byte (8);
		if (power) put_bytes (4, 0);
		srand (42);
		run_exact (type, "flame layer model gaps");
		int next = rand ();
		srand (42);
		(void)rand (); /* light */
		n = 0;
		for (int layer = 0; layer < 16; ++layer)
		{
			int floor = !power && !(layer & 1);
			int model = floor ? floor_models[rand () % 3] : HWM_FLAMESTR;
			if (missing & (floor ? 1 : 2)) continue;
			ex = &hwcl_explosions[n++];
			int dx = rand () % 8 - 4;
			expect (ex->model == HWCL_TEntModel (model) &&
				ex->origin[0] == 1 + (layer / 2) * (power ? 375 : 450) / 8.0 + dx,
				"flame layers keep model and jitter order", layer);
			(void)rand ();
			(void)rand ();
		}
		expect (live_explosions () == n && rand () == next && leaf_probes == (power || (missing & 1) ? 0 : 8),
			"only loaded floor sprites probe and only survivors draw jitter", missing);
	}

	/* a fire wall over a floorless void stops looking for the floor */
	reset_world ();
	begin (HWTE_FIREWALL);
	put_coord3 (1, 2, 3);
	put_byte (0);
	put_byte (0);
	put_byte (8);
	run_exact (HWTE_FIREWALL, "fire wall over a void");
	expect (live_explosions () == 16, "fire wall: 8 flames, 8 streaks", -1);
	ex = hwcl_explosions;
	expect (ex[0].origin[2] >= -4056 && ex[0].origin[2] <= -4051 && !ex[0].flags &&
			ex[1].origin[2] >= 0 && ex[1].origin[2] <= 5 && ex[1].flags == DRF_TRANSLUCENT,
			"only the ground flame follows the capped floor probe", -1);
	expect (ex[2].origin[0] >= 53.25 && ex[2].origin[0] <= 60.25 &&
			ex[2].startTime == cl.time + 0.0375 && ex[3].startTime == ex[2].startTime,
			"wall pair advances 450/8 units per tick", -1);

	reset_world ();
	begin (HWTE_POWERFLAME);
	put_coord3 (1, 2, 3);
	put_byte (0);
	put_byte (0);
	put_byte (2);
	put_bytes (4, 0);
	run_exact (HWTE_POWERFLAME, "power flame at phase zero");
	expect (live_explosions () == 4 && ex[0].velocity[1] == -40 && ex[1].velocity[1] == 40 &&
			ex[0].flags == DRF_TRANSLUCENT && ex[1].flags == DRF_TRANSLUCENT,
			"power flame launches mirrored streaks", -1);
	expect (ex[2].velocity[2] > 0 && ex[2].velocity[2] == -ex[3].velocity[2] &&
			ex[2].origin[0] >= 43.875 && ex[2].origin[0] <= 50.875 &&
			ex[2].startTime == cl.time + 0.0375 && ex[2].endTime == ex[2].startTime + 0.25,
			"power flame rotates and advances 375/8 units per tick", -1);
	static const int times[] = {-13, -1, 9, 16777217};
	for (size_t clock = 0; clock < sizeof(times) / sizeof(times[0]); ++clock)
	{
		vec3_t center = {10.25f, -3.5f, 1};
		vec3_t delta, right = {.3f, -.4f, .5f}, up = {.7f, .2f, -.3f};
		reference_direction (217 * 6.28 / 256.0, 43 * 6.28 / 256.0, 375, delta);
		VectorAdd (delta, center, delta);
		VectorSubtract (delta, center, delta);
		VectorScale (delta, .125, delta);
		flame_count = 0;
		capture_flames = 1;
		reset_world ();
		begin (HWTE_POWERFLAME);
		for (int axis = 0; axis < 3; ++axis) put_short (center[axis] * 8);
		put_byte (217);
		put_byte (43);
		put_byte (255);
		put_short (times[clock]);
		put_short ((unsigned)times[clock] >> 16);
		srand (42);
		expect (!HWCL_ReadTempEntity (1.25, rand, spiral_vectors) &&
				!msg_badread && msg_readcount == buf_len,
				"complete power flame spiral", HWTE_POWERFLAME);
		capture_pending_flame ();
		capture_flames = 0;
		expect (test_dlight.die == (float)(1.25 + .001),
				"spiral light follows the supplied launch clock", clock);
		expect (flame_count == 510, "maximum flame path", clock);
		srand (42);
		(void)rand (); /* light */
		for (int step = 0; step < 255; ++step)
		{
			const hwcl_explosion_t *pair = &flame_path[2 * step];
			float s, c;
			q_sincosrad (((float)times[clock] + step * .3 / 8.0) * 8, &s, &c);
			for (int layer = 0; layer < 2; ++layer)
			{
				float x = c * (layer ? -10 : 10), y = s * (layer ? -10 : 10);
				vec3_t origin, velocity = {0};
				VectorMA (center, x, right, origin);
				VectorMA (origin, y, up, origin);
				VectorMA (velocity, x * 4.0, right, velocity);
				VectorMA (velocity, y * 4.0, up, velocity);
				origin[0] += rand () % 8 - 4;
				origin[1] += rand () % 8 - 4;
				origin[2] += rand () % 6 - 3;
				expect (pair[layer].startTime == 1.25 + step * (0.3 / 8.0) &&
						pair[layer].endTime == pair[layer].startTime + .25,
						"paired flame launch and animation clock", step);
				expect (!memcmp (origin, pair[layer].origin, sizeof(origin)) &&
					!memcmp (velocity, pair[layer].velocity, sizeof(velocity)), "power flame phase and rounding", step);
			}
			VectorAdd (center, delta, center);
		}
	}

	for (int cancel = 0; cancel <= 1; ++cancel)
	for (r = 0; r < 3; ++r)
	{
		int count = r == 2 ? 0 : r ? 4 : 12, next;
		reset_world ();
		expect (!HWCL_TryPrecacheTEntSounds (), "firewall impact sound bank", r);
		host_status = 0;
		cancel_sound = cancel ? 3 : 0;
		models_missing = r == 2;
		srand (937);
		host_frametime = r ? 0.07 : 0.069;
		begin (HWTE_FIREWALL_IMPACT);
		put_coord3 (1, 2, 3);
		run_exact (HWTE_FIREWALL_IMPACT, "fire wall impact");
		expect (host_status == cancel_sound && impact.sample == hwcl_tent_sfx[HWS_FLAMEEND]->name,
			"firewall sound follows sprites even without a model", r);
		cancel_sound = 0;
		next = rand();
		expect (live_explosions () == count, "impact budget changes at 70 ms", r);
		srand (937);
		for (n = 0; n < count; ++n)
		{
			for (int axis = 0; axis < 3; ++axis)
				expect (ex[n].origin[axis] == axis + 1 + rand() % 32 - 16,
					"fire wall impact jitter order", n);
			(void)rand(); /* integer delay */
			expect (ex[n].startTime == cl.time && ex[n].endTime == cl.time + .25,
				"fire wall impacts never stagger", n);
		}
		expect (rand() == next, "only loaded fire impacts consume four draws", r);
	}

	/* 20. firewall_without_world: a fire wall between svc_serverdata and
	 * the model list must not trace a NULL world (Mod_PointInLeaf
	 * Sys_Errors on one); the bytes are consumed and nothing is made */
	reset_world ();
	cl.worldmodel = NULL;
	allocs = hwcl_tent_allocs;
	begin (HWTE_FIREWALL);
	put_coord3 (1, 2, 3);
	put_byte (0);
	put_byte (0);
	put_byte (8);
	run_exact (HWTE_FIREWALL, "firewall_without_world");
	expect (null_leaf_calls == 0,
			"firewall_without_world: no Mod_PointInLeaf on a NULL world", -1);
	expect (hwcl_tent_allocs == allocs,
			"firewall_without_world: nothing spawned without a world", -1);
	/* and every other fixed-size type */
	for (i = 0; i < sizeof(spec) / sizeof(spec[0]); i++)
	{
		if (spec[i].type >= HWTE_COUNT || !fixed_size (spec[i].type))
			continue;
		put_fixed (spec[i].type, spec[i].size, 5);
		run_exact (spec[i].type, "no world: payload consumed");
		if (HWCL_TEntRoute (spec[i].type, false).route != HWTE_ROUTE_SKIP)
			continue;
		for (int bytes = 0; bytes < spec[i].size; ++bytes)
		{
			begin (spec[i].type);
			put_bytes (bytes, 0);
			expect (HWCL_ParseTempEntity () && msg_badread && msg_readcount == buf_len,
					"no world: short skip drains only available bytes", spec[i].type);
		}
	}
	expect (null_leaf_calls == 0 && hwcl_tent_allocs == allocs,
			"no_world_any_type: nothing traced or spawned", -1);

	/* no_world_variable_types: the two variable-size types have their own
	 * world guard in the parser, which the loop above never reaches */
	stream_calls = 0;
	begin (HWTE_SUNSTAFF_CHEAP);
	put_short (5);
	put_byte (2);
	for (n = 0; n < 4; n++)
		put_coord3 (10 + n, 20, 30);
	run_exact (HWTE_SUNSTAFF_CHEAP, "no_world_variable_types: sunstaff consumed");
	begin (HWTE_CHAINLIGHTNING);
	put_short (5);
	put_coord3 (1, 2, 3);
	put_coord3 (4, 5, 6);
	put_coord3 (7, 8, 9);
	put_coord3 (0, 0, 0);
	run_exact (HWTE_CHAINLIGHTNING, "no_world_variable_types: chain consumed");
	expect (stream_calls == 0 && hwcl_tent_allocs == allocs,
			"no_world_variable_types: no stream or explosion without a world", -1);

	for (int bytes = 0; bytes <= 2; ++bytes)
	{
		reset_world ();
		entities_present = false;
		stream_calls = 0;
		host_frametime = .125;
		srand (314);
		int next = rand ();
		srand (314);
		begin (HWTE_ICESTORM);
		if (bytes == 2) put_short (5);
		else put_bytes (bytes, 5);
		expect (HWCL_ParseTempEntity () && msg_badread == (bytes < 2) &&
				!impact.calls[0] && !stream_calls && rand () == next,
				"short or unresolved storm leaves cadence and offsets untouched", bytes);
		entities_present = true;
		host_frametime = 0;
		put_fixed (HWTE_ICESTORM, 2, 5);
		run_exact (HWTE_ICESTORM, "first resolved storm after map clear");
		expect (impact.channel < 0, "first storm is due", bytes);
		host_frametime = .5;
		put_fixed (HWTE_ICESTORM, 2, 5);
		run_exact (HWTE_ICESTORM, "storm after rejected packet");
		expect (!impact.calls[0], "rejected storm added no elapsed time", bytes);
	}

	for (int sound = 0; sound <= 1; ++sound)
	{
		reset_world ();
		host_status = stream_calls = 0;
		cancel_sound = sound ? 3 : 0;
		cancel_model = sound ? 0 : 3;
		srand (314);
		if (!sound) { (void)rand (); (void)rand (); }
		int next = rand ();
		srand (314);
		put_fixed (HWTE_ICESTORM, 2, 5);
		run_exact (HWTE_ICESTORM, "cancel storm");
		cancel_sound = cancel_model = 0;
		expect (host_status == 3 && !stream_calls && rand () == next,
				"storm cancellation stops before later offsets", sound);
		host_frametime = 0;
		put_fixed (HWTE_ICESTORM, 2, 5);
		run_exact (HWTE_ICESTORM, "resume storm");
		/* An interrupted model lookup stays unavailable until map clear. */
		expect ((impact.channel < 0) == sound && stream_calls == (sound ? 5 : 0),
				"only a cancelled sound remains due", sound);
	}

	/* 21. attached_stream_uses_resolved_origin: an ice storm's attached
	 * streams take their offset from the origin just looked up, not from
	 * cl_entities, which is not relinked until after the parse */
	reset_world ();
	expect (!HWCL_TryPrecacheTEntSounds (), "storm sound bank", HWTE_ICESTORM);
	stream_attached = stream_attach_ok = 0;
	put_fixed (HWTE_ICESTORM, 2, 5);
	run_exact (HWTE_ICESTORM, "ice storm");
	expect (impact.channel < 0 && !sound_channel && impact.sample == hwcl_tent_sfx[HWS_ICESTORM]->name,
			"storm plays immediately after clear", HWTE_ICESTORM);
	for (int beam = 0; beam < 5; ++beam)
	{
		const float *src = storm_source[beam], *dst = storm_dest[beam];
		expect (src[0] >= -40 && src[0] < 60 && src[1] >= -30 && src[1] < 70 &&
			src[2] == 30 && dst[0] == src[0] && dst[1] == src[1] && dst[2] == 158,
			"vertical storm beam around resolved origin", HWTE_ICESTORM);
	}
	begin (HWTE_SUNSTAFF_CHEAP);
	put_short (5);
	put_byte (0);
	put_coord3 (1, 2, 3);
	put_coord3 (4, 5, 6);
	run_exact (HWTE_SUNSTAFF_CHEAP, "sunstaff");
	expect (stream_attached == 6 && stream_attach_ok == 6,
			"attached_stream_uses_resolved_origin", -1);
	{
		/* The initial packet left .01 seconds. A delayed packet must
		 * carry excess into the next update rather than play twice. */
		static const double dt[] = {.58, .01, 1.25, 0, 0};
		static const int plays[] = {0, 1, 1, 1, 0};
		for (int step = 0; step < 5; ++step)
		{
			host_frametime = dt[step];
			put_fixed (HWTE_ICESTORM, 2, 5);
			run_exact (HWTE_ICESTORM, "storm cadence");
			expect ((impact.channel < 0) == plays[step], "storm sound carry", HWTE_ICESTORM);
		}
	}
	{
		reset_world ();
		stream_calls = host_status = 0;
		srand (314);
		int first_draw = rand ();
		srand (314);
		cancel_sound = 3;
		put_fixed (HWTE_ICESTORM, 2, 5);
		run_exact (HWTE_ICESTORM, "cancel storm playback");
		cancel_sound = 0;
		expect (host_status == 3 && !stream_calls && rand () == first_draw &&
				impact.channel < 0,
				"cancelled storm retains elapsed time and skips offsets", HWTE_ICESTORM);
		host_frametime = 0;
		put_fixed (HWTE_ICESTORM, 2, 5);
		run_exact (HWTE_ICESTORM, "retry storm playback");
		expect (impact.channel < 0 && sound_channel == 0 && stream_calls == 5,
				"retry consumes one interval before emitting beams", HWTE_ICESTORM);
		host_frametime = .589;
		put_fixed (HWTE_ICESTORM, 2, 5);
		run_exact (HWTE_ICESTORM, "storm just before retry remainder matures");
		expect (!impact.calls[0], "retry consumed the due interval", HWTE_ICESTORM);
		host_frametime = .002;
		put_fixed (HWTE_ICESTORM, 2, 5);
		run_exact (HWTE_ICESTORM, "storm after retry remainder matures");
		expect (impact.channel < 0, "retry retained the original frame time", HWTE_ICESTORM);
	}

	reset_world ();
	models_missing = true;
	srand (314);
	(void) rand();
	(void) rand();
	int next_draw = rand();
	srand (314);
	put_fixed (HWTE_ICESTORM, 2, 5);
	run_exact (HWTE_ICESTORM, "storm without beam model");
	expect (rand() == next_draw, "failed stream stops after one offset pair", HWTE_ICESTORM);

	for (storm_refuse = 0; storm_refuse <= 5; ++storm_refuse)
	{
		reset_world ();
		stream_calls = stream_attached = stream_attach_ok = 0;
		srand (314);
		put_fixed (HWTE_ICESTORM, 2, 5);
		run_exact (HWTE_ICESTORM, "storm stream capacity");
		next_draw = rand ();
		srand (314);
		for (int tag = 0; tag <= storm_refuse && tag < 5; ++tag)
		{
			int x = 10 + rand () % 100 - 50;
			int y = 20 + rand () % 100 - 50;
			expect (storm_source[tag][0] == x && storm_source[tag][1] == y &&
				storm_dest[tag][0] == x && storm_dest[tag][1] == y,
				"storm draws x then y for each attempted tag", tag);
		}
		expect (rand () == next_draw && stream_calls == storm_refuse &&
			stream_attach_ok == storm_refuse && impact.channel < 0,
			"storm sound survives refusal and later beams consume no draws", storm_refuse);
	}
	storm_refuse = -1;

	/* 16. level change / disconnect: nothing survives the clear */
	reset_world ();
	sfx_count = 0;
	cancel_at = 3;
	expect (HWCL_TryPrecacheTEntSounds () && sfx_count == 2,
			"cancelled ricochet stops before later sounds", -1);
	HWCL_ClearTempEntities ();
	sfx_count = 0;
	cancel_at = HWS_TELEPORT4 + 1;
	expect (HWCL_TryPrecacheTEntSounds () == 1 && sfx_count == HWS_TELEPORT4 &&
			!strcmp (hwcl_tent_sfx[HWS_TELEPORT3]->name, "misc/teleprt3.wav") &&
			!hwcl_tent_sfx[HWS_TELEPORT4] && !hwcl_tent_sfx[HWS_TELEPORT5],
			"late cancellation stops the HW-only bank at the failed slot", -1);
	sfx_count = 0;
	cancel_at = 0;
	missing_at = sfx_count + 2;
	expect (!HWCL_TryPrecacheTEntSounds () && sfx_count == HWS_COUNT &&
			!strcmp (hwcl_tent_sfx[HWS_TELEPORT5]->name, "misc/teleprt5.wav") &&
			!strcmp (hwcl_tent_sfx[HWS_RIC1]->name, "weapons/ric1.wav") &&
			!hwcl_tent_sfx[HWS_RIC2] &&
			!strcmp (hwcl_tent_sfx[HWS_RIC3]->name, "weapons/ric3.wav") &&
			!strcmp (hwcl_tent_sfx[HWS_EXPLODE]->name, "weapons/explode.wav"),
			"missing ricochet leaves a hole without shifting HW sounds", -1);
	missing_at = 0;
	for (int seed = 0; seed < 256; ++seed)
	{
		srand (seed);
		int color = 368 + rand() % 16;
		int roll = rand() % 100;
		int next = rand();
		const char *sample = roll > 95 ? "weapons/ric1.wav" :
			roll > 91 ? NULL : roll > 87 ? "weapons/ric3.wav" : NULL;
		begin (HWTE_HWBONERIC);
		put_coord3 (1, 2, 3);
		put_byte (seed);
		srand (seed);
		host_status = 0;
		cancel_sound = seed & 1 ? 3 : 0;
		run_exact (HWTE_HWBONERIC, "bone ricochet packet");
		expect (host_status == (roll > 87 ? cancel_sound : 0),
				"silent rolls skip playback cancellation", seed);
		cancel_sound = 0;
		expect (impact.radius == 3 && impact.particles == seed && impact.color == color && rand() == next,
			"bone particle count, colour and random cursor", seed);
		expect ((impact.channel < 0) == (roll > 87) &&
			(sample ? impact.sample && !strcmp (sample, impact.sample) : !impact.sample),
			"missing ricochet reserves a channel but silence does not", seed);
		expect (strstr (impact.calls, roll > 87 ? "pa" : "p") != NULL,
			"bone particles precede sound", seed);
	}
	begin (HWTE_TIME_BOMB);
	put_coord3 (1, 2, 3);
	run_exact (HWTE_TIME_BOMB, "time bomb");
	expect (live_explosions () > 0, "time bomb made explosions", -1);
	HWCL_ClearTempEntities ();
	expect (live_explosions () == 0, "clear empties the pool", -1);
	calls = mod_calls;
	for (n = 0; n < HWM_COUNT; n++)
	{
		qmodel_t *loaded = HWCL_TEntModel (n);
		expect (loaded && HWCL_TEntModel (n) == loaded, "warm lookup reuses the model", n);
	}
	expect (mod_calls == calls + HWM_COUNT, "clear forgets every model lookup", -1);
	expect (!strcmp (HWCL_TEntModel (HWM_GEN_EXPL)->name, "models/gen_expl.spr") &&
			!strcmp (HWCL_TEntModel (HWM_STCLRBM)->name, "models/stclrbm.mdl"),
			"effect model table endpoints", -1);
	expect (!strcmp (HWCL_TEntModel (HWM_SPLNTER1)->name, "models/splnter1.mdl") &&
			!strcmp (HWCL_TEntModel (HWM_SFLESH3)->name, "models/sflesh3.mdl") &&
			!strcmp (HWCL_TEntModel (HWM_GHOST)->name, "models/ghost.spr"),
			"debris range ends before ghost", -1);
	expect (!strcmp (HWCL_TEntModel (HWM_STSUNSF1)->name, "models/stsunsf1.mdl") &&
			!strcmp (HWCL_TEntModel (HWM_STSUNSF4)->name, "models/stsunsf4.mdl") &&
			!strcmp (HWCL_TEntModel (HWM_STICE)->name, "models/stice.mdl") &&
			!strcmp (HWCL_TEntModel (HWM_STLGHTNG)->name, "models/stlghtng.mdl"),
			"stream models retain HW cache slots", -1);
	for (n = 0, r = 0; n < HWS_COUNT; n++)
		r += hwcl_tent_sfx[n] != NULL;
	expect (r == 0, "clear drops every sound handle", -1);
	expect (run_frame (0.01) == 0, "nothing drawn after the clear", -1);
	expect (!HWCL_TryPrecacheTEntSounds () && hwcl_tent_sfx[HWS_RIC2] &&
			!strcmp (hwcl_tent_sfx[HWS_RIC2]->name, "weapons/ric2.wav"),
			"next map retries a missing ricochet", -1);

	/* no world yet (before signon): update is a no-op, not a NULL deref */
	reset_world ();
	begin (HWTE_ICEHIT);
	put_coord3 (1, 2, 3);
	put_byte (1);
	run_exact (HWTE_ICEHIT, "ice hit");
	cl.worldmodel = NULL;
	expect (run_frame (0.01) == 0, "no world: nothing linked", -1);

	/* 17. every type byte, random payloads, random frames: never reads
	 * past the message, never hands a lookup an out-of-range entity */
	srand (1234);
	state_bad_ent = stream_bad_ent = 0;
	for (r = 0; r < 20000; r++)
	{
		int len = rand () % 64;

		if (!(r % 500))
			reset_world ();
		memset (buf, 0, sizeof(buf));
		buf_len = 0;
		msg_readcount = 0;
		msg_badread = false;
		buf[buf_len++] = (unsigned char)(rand () % HWTE_COUNT);
		for (n = 0; n < len; n++)
			buf[buf_len++] = (unsigned char)rand ();
		entities_present = rand () & 1;
		models_missing = !(rand () % 8);
		cl.worldmodel = (rand () % 10) ? &worldmodel : NULL;
		(void)HWCL_ParseTempEntity ();
		checks++;
		if (msg_readcount > buf_len)
		{
			failures++;
			printf ("FAIL: fuzz read past the end (type %d)\n", buf[0]);
		}
		if (!(r % 3))
			run_frame (0.013 * (1 + rand () % 8));
	}
	expect (state_bad_ent == 0 && stream_bad_ent == 0,
			"fuzz: no out-of-range entity reached a lookup", -1);
	/* cumulative, never reset: covers every test above as well */
	expect (null_leaf_calls == 0, "no Mod_PointInLeaf on a NULL world, anywhere", -1);
	expect (hwte_size_mismatches == 0, "fuzz: no effect read off its table size", -1);
}

/* 19. cl_muzzle_hw: each flyer temp entity hands every part it made to
 * CL_Muzzle_NewHWTEnt, with its own slot, allocation, entity, origin and
 * velocity, and no other temp entity hands over anything. */
static void test_muzzle_hooks (void)
{
	static const struct { int type, health, parts, model; } flyers[] =
	{
		{HWTE_BLOODRAIN, 90, 1, HWM_SUCWP1P}, {HWTE_BLOODRAIN, 91, 3, HWM_SUCWP1P},
		{HWTE_BLOODRAIN, 255, 3, HWM_SUCWP1P}, {HWTE_AXE, 0, 2, HWM_AXBLADE},
		{HWTE_PURIFY2_MISSILE, 0, 1, HWM_DRGNBALL}, {HWTE_SWORD_SHOT, 0, 1, HWM_VORPSHOT},
		{HWTE_ICESHOT, 0, 2, HWM_ICESHOT1}, {HWTE_METEOR, 0, 1, HWM_TEMPMETR},
		{HWTE_LIGHTNINGBALL, 0, 1, HWM_LBALL}, {HWTE_MEGAMETEOR, 0, 1, HWM_TEMPMETR},
		{HWTE_ACID_BALL_FLY, 0, 1, HWM_SUCWP2P}, {HWTE_ACID_BLOB_FLY, 0, 1, HWM_SUCWP2P},
	};
	size_t i, k;
	int n;

	for (int complete = 0; complete <= 1; ++complete)
	{
		reset_world ();
		memset (&test_dlight, 0, sizeof(test_dlight));
		muzzle_ncalls = host_status = 0;
		cancel_model = 3;
		begin (HWTE_LIGHTNINGBALL);
		put_coord3 (10, 20, 30);
		put_byte (0);
		put_byte (0);
		put_short (-1); /* valid speed, not a read error */
		if (complete) put_byte (100);
		(void)HWCL_ParseTempEntity ();
		cancel_model = 0;
		expect (msg_badread == !complete && host_status == (complete ? 3 : 0) &&
				test_dlight.radius == (complete ? 350 : 0) && !muzzle_ncalls && !live_explosions (),
				"only complete lightning packets light before model cancellation", complete);
	}

	for (int ice = 0; ice <= 1; ++ice)
	for (int outer = 0; outer <= 1; ++outer)
	{
		int type = ice ? HWTE_ICESHOT : HWTE_AXE;
		reset_world ();
		if (outer)
			HWCL_TEntModel (ice ? HWM_ICESHOT1 : HWM_AXBLADE);
		muzzle_ncalls = 0;
		cancel_model = 3;
		begin (type);
		put_coord3 (10, 20, 30);
		put_byte (0);
		put_byte (0);
		put_byte (100);
		run_exact (type, "cancelled multipart shot");
		cancel_model = 0;
		expect (host_status == 3 && muzzle_ncalls == outer && live_explosions () == outer,
				"cancelled shot keeps only completed layers", type);
		if (!outer)
			expect (HWCL_TEntModel (ice ? HWM_ICESHOT2 : HWM_AXTAIL) != NULL,
					"cancelled core leaves outer cache untouched", type);
	}

	/* Cache one missing layer, or force both allocations into slot zero. */
	for (int ice = 0; ice <= 1; ++ice)
	for (int mode = 0; mode < 4; ++mode)
	{
		int type = ice ? HWTE_ICESHOT : HWTE_AXE;
		int core = ice ? HWM_ICESHOT1 : HWM_AXBLADE;
		int outer = ice ? HWM_ICESHOT2 : HWM_AXTAIL;
		reset_world ();
		if (mode == 1 || mode == 2)
		{
			models_missing = true;
			HWCL_TEntModel (mode == 1 ? core : outer);
			models_missing = false;
		}
		if (mode == 3)
		{
			fill_pool ();
			for (n = 0; n < HWCL_MAX_EXPLOSIONS; ++n)
				hwcl_explosions[n].startTime = cl.time;
		}
		muzzle_ncalls = 0;
		begin (type);
		put_coord3 (10, 20, 30);
		put_byte (0);
		put_byte (0);
		put_byte (100);
		run_exact (type, "multipart shot");
		expect (muzzle_ncalls == (mode == 1 ? !ice : mode == 2 ? 1 : 2), "surviving shot layers", type);
		if (mode == 0 || mode == 2)
		{
			hwcl_explosion_t *first = hwcl_explosions;
			expect (first->model == HWCL_TEntModel (core) && !first->flags &&
				first->exflags == (ice ? HWEX_ROTATE : HWEX_COLLIDE) &&
				first->frameFunc == (ice ? HWCL_UpdateShot : NULL) &&
				(!ice || (first->scale == 100 && first->avel[0] == 425 && first->trail == rt_ice)),
				"shot core motion and trail", type);
		}
		if (mode == 2 || (mode == 1 && ice)) continue;
		hwcl_explosion_t *last = &hwcl_explosions[mode == 0];
		expect (last->model == HWCL_TEntModel (outer) && !last->frameFunc &&
			last->flags == (MLS_ABSLIGHT | DRF_TRANSLUCENT) && last->abslight == 128 &&
			last->exflags == (ice ? HWEX_ROTATE : HWEX_COLLIDE | HWEX_STILL_FRAME) &&
			(!ice || (last->scale == 200 && last->avel[2] == (mode == 3 ? 0 : 425))),
			"lit shot overlay and recycled spin", type);
	}

	/* Lightning alone carries signed speed and uses a shorter trail clock. */
	static const struct { int type, speed, length, parts; } launches[] = {
		{HWTE_LIGHTNINGBALL, -32768, 255, 1}, {HWTE_LIGHTNINGBALL, 32767, 0, 1},
		{HWTE_LIGHTNINGBALL, 0, 127, 1}, {HWTE_SWORD_SHOT, 1200, 201, 1},
		{HWTE_PURIFY2_MISSILE, 1000, 37, 1}, {HWTE_METEOR, 1000, 99, 1},
		{HWTE_ACID_BLOB_FLY, 1000, 254, 1},
		{HWTE_AXE, 1100, 255, 2}, {HWTE_ICESHOT, 1200, 1, 2},
		{HWTE_MEGAMETEOR, 1600, 1, 1}, {HWTE_ACID_BALL_FLY, 850, 255, 1}
	};
	for (i = 0; i < sizeof(launches) / sizeof(launches[0]); ++i)
	{
		int type = launches[i].type;
		float length = launches[i].length * .01;
		reset_world ();
		muzzle_ncalls = 0;
		begin (type);
		put_coord3 (40, 50, 60);
		put_byte (0);
		put_byte (0);
		if (type == HWTE_LIGHTNINGBALL)
			put_short (launches[i].speed);
		put_byte (launches[i].length);
		memset (&test_dlight, 0, sizeof(test_dlight));
		run_exact (type, "flyer speed and length");
		expect (muzzle_ncalls == launches[i].parts, "one muzzle handoff per flight layer", type);
		if (type == HWTE_LIGHTNINGBALL)
		{
			const float color[] = {.2f, .1f, .05f, .7f};
			expect (test_dlight.origin[0] == 40 && test_dlight.origin[1] == 50 && test_dlight.origin[2] == 60 &&
				test_dlight.radius == 350 && test_dlight.decay == 300 && test_dlight.die == (float)(cl.time + .5) &&
				!memcmp (test_dlight.color, color, sizeof(color)), "lightning flash outlives a zero-length shot", type);
		}
		for (n = 0; n < launches[i].parts; ++n)
		{
			hwcl_explosion_t *ex = &hwcl_explosions[n];
			expect (ex->model && ex->velocity[0] == launches[i].speed &&
					muzzle_calls[n].velocity[0] == launches[i].speed &&
					ex->endTime == cl.time + length * (type == HWTE_LIGHTNINGBALL ? .2 : .3),
					"each part uses packet speed and rounded duration", type);
		}
	}

	VectorSet (basis_right, .25f, -.5f, .75f);
	for (int scenario = 0; scenario < 258; ++scenario)
	{
		int missing = scenario == 256, cancelled = scenario == 257;
		int scale = scenario > 255 ? 91 : scenario;
		int count = missing || cancelled ? 0 : scale > 90 ? 3 : 1;
		const vec3_t pos = {10, -20, 30};
		float yaw = 17 * 6.28 / 256.0, pitch = 91 * 6.28 / 256.0;
		vec3_t velocity, angles = {pitch * 360 / 6.28, yaw * 360 / 6.28, 0};
		reference_direction (yaw, pitch, 800, velocity);
		reset_world ();
		cl.time = 12.125;
		basis_calls = muzzle_ncalls = host_status = 0;
		models_missing = missing;
		cancel_model = cancelled ? 3 : 0;
		begin (HWTE_BLOODRAIN);
		put_coord3 (10, -20, 30);
		put_byte (17);
		put_byte (91);
		put_byte (255);
		put_byte (scale);
		run_exact (HWTE_BLOODRAIN, "blood rain volley");
		cancel_model = 0;
		expect (host_status == (cancelled ? 3 : 0) && muzzle_ncalls == count &&
				live_explosions () == count && basis_calls == (count == 3),
				"rain resolves before spread and publishes only loaded drops", scenario);
		for (n = 0; n < count; ++n)
		{
			hwcl_explosion_t *drop = &hwcl_explosions[n];
			vec3_t expected;
			VectorMA (pos, n == 0 ? 0 : n == 1 ? 7 : -7, basis_right, expected);
			expect (!memcmp (expected, drop->origin, sizeof(expected)) &&
				!memcmp (velocity, drop->velocity, sizeof(velocity)) &&
				!memcmp (angles, drop->angles, sizeof(angles)) &&
				drop->scale == scale - (n ? 90 : 0) && drop->exflags == HWEX_COLLIDE &&
				drop->trail == rt_blood && drop->frameFunc == HWCL_UpdateShot &&
				drop->startTime == 12.125 && drop->endTime == 12.125 + 255 * .3 / 240,
				"rain offsets position without changing trajectory or lifetime", scenario);
		}
	}
	VectorSet (basis_right, 0, -1, 0);

	for (int cancel = 0; cancel <= 1; ++cancel)
	{
		reset_world ();
		basis_calls = muzzle_ncalls = host_status = 0;
		models_missing = !cancel;
		cancel_model = cancel ? 3 : 0;
		begin (HWTE_BLOODRAIN);
		put_coord3 (1, 2, 3);
		put_bytes (4, 255);
		run_exact (HWTE_BLOODRAIN, "unavailable rain model");
		expect (!live_explosions () && !muzzle_ncalls && !basis_calls && host_status == cancel_model,
				"unavailable rain model suppresses all drops", cancel);
		cancel_model = 0;
	}

	for (i = 0; i < sizeof(flyers) / sizeof(flyers[0]); i++)
	{
		int type = flyers[i].type, ok = 1;

		reset_world ();
		muzzle_ncalls = 0;
		begin (type);
		put_coord3 (40, 50, 60);
		put_byte (64);		/* travel angle: a quarter turn */
		put_byte (0);
		if (type == HWTE_LIGHTNINGBALL)
			put_short (1000);
		put_byte (100);		/* trail */
		if (type == HWTE_BLOODRAIN)
			put_byte (flyers[i].health);
		run_exact (type, "flyer for cl_muzzle_hw");
		expect (muzzle_ncalls == flyers[i].parts, "cl_muzzle_hw hears of every part", type);
		expect (live_explosions () == flyers[i].parts, "one explosion per part", type);
		for (k = 0; k < (size_t)muzzle_ncalls && k < 16; k++)
		{
			int slot = muzzle_calls[k].slot;
			hwcl_explosion_t *ex = &hwcl_explosions[slot];
			int model = flyers[i].model;
			if (k && type == HWTE_AXE) model = HWM_AXTAIL;
			if (k && type == HWTE_ICESHOT) model = HWM_ICESHOT2;
			expect (ex->model == HWCL_TEntModel (model), "projectile model at muzzle", type);

			if (type == HWTE_ACID_BALL_FLY)
				expect (ex->frameFunc == HWCL_UpdateShot, "acid balls never emit blob puffs", type);
			if (type == HWTE_METEOR || type == HWTE_MEGAMETEOR)
			{
				expect (ex->frameFunc == HWCL_UpdateShot, "meteor keeps its smoke trail update", type);
				int mega = type == HWTE_MEGAMETEOR;
				expect (ex->exflags == HWEX_ROTATE && ex->scale == (mega ? 230 : 100) &&
					ex->flags == (mega ? DRF_TRANSLUCENT : 0) && ex->avel[0] == 200 &&
					ex->avel[1] == 200 && ex->avel[2] == 200, "meteors rotate without collision", type);
			}
			else if (type == HWTE_PURIFY2_MISSILE || type == HWTE_ACID_BLOB_FLY)
			{
				int blob = type == HWTE_ACID_BLOB_FLY;
				expect (ex->exflags == HWEX_COLLIDE && ex->scale == (blob ? 230 : 150) &&
					ex->frameFunc == HWCL_UpdateSpriteShot && ex->trail == (blob ? rt_acidball : rt_purify),
					"colliding shot retains emitter callback", type);
			}
			else if (type == HWTE_LIGHTNINGBALL)
				expect (ex->exflags == HWEX_COLLIDE && !ex->frameFunc, "lightning ball has no trail", type);

			if (muzzle_calls[k].type != type || slot < 0 || slot >= HWCL_MAX_EXPLOSIONS ||
			    !ex->model || muzzle_calls[k].gen != hwcl_explosion_gen[slot] ||
			    muzzle_calls[k].ent != &hwcl_explosion_ents[slot] ||
			    memcmp (muzzle_calls[k].origin, ex->origin, sizeof(vec3_t)) ||
			    memcmp (muzzle_calls[k].velocity, ex->velocity, sizeof(vec3_t)) ||
			    fabsf (ex->velocity[1]) < 500)
				ok = 0;
			for (n = 0; n < (int)k; n++)
				if (muzzle_calls[n].slot == slot)
					ok = 0;
		}
		expect (ok, "each part: its type, slot, allocation, entity, origin and velocity", type);
		chunk_trail = -1;
		switch (type)
		{
		case HWTE_BLOODRAIN:
		{
			float yaw = 64 * 6.28 / 256.0;
			if (flyers[i].parts == 3)
				expect (last_basis_angles[1] == (float)(yaw * 360 / (2 * M_PI)),
					"rain spread uses a true turn", type);
			for (n = 0; n < flyers[i].parts; ++n)
			{
				hwcl_explosion_t *drop = &hwcl_explosions[n];
				expect (drop->scale == flyers[i].health - (n ? 90 : 0) &&
					drop->origin[1] == (n == 1 ? 43 : n == 2 ? 57 : 50) &&
					drop->angles[1] == (float)(yaw * 360 / 6.28) &&
					drop->endTime == cl.time + 100 * .3 / 240.0,
					"rain drop offset, scale, facing and deadline", type);
			}
		}
			hwcl_explosions[0].scale = 5;
			expect (run_frame (0.025) && chunk_trail == rt_blood &&
					hwcl_explosions[0].scale == 0 && hwcl_explosions[0].endTime < cl.time,
					"rain draws a final blood trail at zero scale", type);
			run_frame (0.01);
			expect (!hwcl_explosions[0].model, "expired rain retires next frame", type);
			break;
		case HWTE_SWORD_SHOT:
		{
			hwcl_explosion_t *shot = &hwcl_explosions[0];
			shot->model->numframes = 32;
			expect (run_frame (0.0625) && chunk_trail == rt_vorpal &&
					cl_visedicts[0]->frame == 16 + 2000 % 13 && shot->data == 16 + 2001 % 13 &&
					shot->skin == 0 && shot->abslight == 128 && (shot->flags & MLS_ABSLIGHT) == MLS_ABSLIGHT,
					"sword draws the spawn frame and prepares the next", type);
			expect (run_frame (0.0625) && cl_visedicts[0]->frame == 16 + 2001 % 13 && shot->skin == 1,
					"sword advances its frame and alternates skin", type);
			break;
		}
		case HWTE_ICESHOT:
		case HWTE_METEOR:
		case HWTE_MEGAMETEOR:
		case HWTE_ACID_BALL_FLY:
			expect (run_frame (0.01) && chunk_trail == (type == HWTE_ICESHOT ? rt_ice :
					type == HWTE_ACID_BALL_FLY ? rt_acidball : rt_smoke), "projectile trail", type);
			break;
		}
	}

	/* the streams, beams and bursts are not shots */
	for (i = 0; i < sizeof(spec) / sizeof(spec[0]); i++)
	{
		int type = spec[i].type, flyer = 0;

		for (k = 0; k < sizeof(flyers) / sizeof(flyers[0]); k++)
			if (flyers[k].type == type)
				flyer = 1;
		if (flyer || type >= HWTE_COUNT || !fixed_size (type))
			continue;
		reset_world ();
		muzzle_ncalls = 0;
		put_fixed (type, spec[i].size, 5);
		run_exact (type, "not a flyer");
		expect (muzzle_ncalls == 0, "cl_muzzle_hw hears of no other temp entity", type);
	}
}

static void check_impact_angles (void)
{
	static const struct { vec3_t velocity; int pitch, yaw; } cases[] = {
		{{0, 0, 0}, 270, 0}, {{0, 0, 1}, 90, 0}, {{0, 0, -1}, 270, 0},
		{{3, 4, 5}, 45, 53}, {{-3, -4, -5}, 315, 234},
		{{100, -1, -1}, 0, 0}
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		const float *v = cases[i].velocity;
		reset_world ();
		begin (HWTE_XBOWHIT);
		put_coord3 (1, 2, 3);
		put_coord3 (v[0], v[1], v[2]);
		put_byte (THINGTYPE_FLESH);
		put_byte (1);
		run_exact (HWTE_XBOWHIT, "crossbow orientation");
		const float *angles = hwcl_explosions[0].angles;
		expect (live_explosions () == 1 && angles[0] == cases[i].pitch && angles[1] == cases[i].yaw &&
			angles[2] == 0, "crossbow impact pitch, yaw and roll", HWTE_XBOWHIT);
	}
	for (int bytes = 0; bytes < 14; ++bytes)
	{
		reset_world ();
		begin (HWTE_XBOWHIT);
		put_bytes (bytes, 0);
		expect (HWCL_ParseTempEntity () && msg_badread && !impact.calls[0] &&
				!mod_calls && !live_explosions (), "short crossbow hit has no effects", bytes);
	}
	for (int smoke = 0; smoke <= 1; ++smoke)
	{
		reset_world ();
		if (smoke)
			HWCL_TEntModel (HWM_ARROWHIT);
		begin (HWTE_XBOWHIT);
		put_coord3 (1, 2, 3);
		put_coord3 (3, 4, 5);
		put_byte (THINGTYPE_FLESH);
		put_byte (0);
		srand (42);
		if (smoke) (void)rand ();
		int next = rand ();
		srand (42);
		host_status = 0;
		cancel_model = 3;
		run_exact (HWTE_XBOWHIT, "cancel crossbow layer");
		cancel_model = 0;
		expect (host_status == 3 && live_explosions () == smoke && rand () == next,
				"cancel preserves only a completed bolt and its spin", smoke);
#ifdef GLQUAKE
		expect (!strcmp (impact.calls, "B"), "blood decal precedes cancelled load", smoke);
#endif
		if (!smoke)
			expect (HWCL_TEntModel (HWM_WHTSMK1) != NULL, "cancelled bolt leaves smoke uncached", smoke);
	}

	reset_world ();
	fill_pool ();
	models_missing = true;
	begin (HWTE_XBOWHIT);
	put_coord3 (1, 2, 3);
	put_coord3 (3, 4, 5);
	put_bytes (2, 0);
	int allocations = hwcl_tent_allocs, loads = mod_calls;
	run_exact (HWTE_XBOWHIT, "both crossbow layers missing");
	expect (hwcl_tent_allocs == allocations && mod_calls == loads + 2,
			"missing crossbow layers do not evict live effects", -1);

	/* Prime a negative cache entry for just one model at a time. */
	for (int missing = 0; missing < 3; ++missing)
	for (int damage = 0; damage <= 1; ++damage)
	for (int flesh = 0; flesh <= 1; ++flesh)
	{
		int arrow = missing != 1, smoke = !damage && missing != 2;
		reset_world ();
		if (missing)
		{
			models_missing = true;
			HWCL_TEntModel (missing == 1 ? HWM_ARROWHIT : HWM_WHTSMK1);
			models_missing = false;
		}
		begin (HWTE_XBOWHIT);
		put_coord3 (1, 2, 3);
		put_coord3 (3, 4, 5);
		put_byte (flesh ? THINGTYPE_FLESH : THINGTYPE_WOOD);
		put_byte (damage);
		srand (42);
		int spin = arrow ? 200 + rand () % 500 : 0;
		int next = rand ();
		srand (42);
		run_exact (HWTE_XBOWHIT, "crossbow hit");
#ifdef GLQUAKE
		expect (!strcmp (impact.calls, flesh ? "B" : damage ? "" : "I"),
			"crossbow flesh overrides impact independently of smoke and model availability", damage);
#else
		expect (!impact.calls[0], "software crossbow hit skips decals", damage);
#endif
		expect (rand () == next, "only a loaded bolt consumes spin", HWTE_XBOWHIT);
		expect (live_explosions () == arrow + smoke, "independent bolt and smoke", HWTE_XBOWHIT);
		if (arrow)
		{
			hwcl_explosion_t *bolt = &hwcl_explosions[0];
			expect (bolt->origin[0] == -2 && bolt->origin[1] == -2 && bolt->origin[2] == -2 &&
				bolt->angles[0] == 45 && bolt->angles[1] == 53 && bolt->avel[2] == spin &&
				bolt->exflags == HWEX_ROTATE && bolt->flags == (DRF_TRANSLUCENT | MLS_ABSLIGHT) &&
				bolt->scale == 10 && bolt->abslight == 128 &&
				bolt->endTime == cl.time + .3, "spinning bolt placement", HWTE_XBOWHIT);
		}
		if (smoke)
		{
			hwcl_explosion_t *puff = &hwcl_explosions[arrow];
			expect (puff->origin[0] == -5 && puff->origin[1] == -6 && puff->origin[2] == -7 &&
				puff->angles[0] == 45 && puff->angles[1] == 53 && puff->velocity[2] == 80 &&
				puff->flags == DRF_TRANSLUCENT && !puff->exflags && !puff->abslight &&
				puff->endTime == cl.time + .35, "rising bolt smoke", HWTE_XBOWHIT);
		}
	}
}

static int debris_draws, debris_percentile;
static int draw_debris (void) { return ++debris_draws == 14 ? debris_percentile : 0; }

static void check_debris (void)
{
	/* 0.42 and 0.84 round below their double thresholds. */
	static const struct { int material, roll, model, skin, flags; } cases[] = {
		{THINGTYPE_WOOD_LEAF, 42, HWM_SPLNTER2, 0, 0},
		{THINGTYPE_WOOD_LEAF, 43, HWM_LEAFCHK2, 0, 0},
		{THINGTYPE_METAL_CLOTH, 84, HWM_CLTHCHK3, 0, 0},
		{THINGTYPE_METAL_CLOTH, 85, HWM_METLCHK4, 0, 0},
		{THINGTYPE_WEBS, 80, HWM_SHARD5, 3, DRF_TRANSLUCENT},
		{THINGTYPE_ICE, 0, HWM_SHARD, 0, DRF_TRANSLUCENT | MLS_ABSLIGHT},
		{24, 99, HWM_SCHUNK4, 0, 0}, /* H2 bone, unknown in HW */
		{25, 99, HWM_SCHUNK4, 1, 0}, /* HW dirt */
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		reset_world ();
		begin (HWTE_CHUNK);
		put_bytes (12, 0);
		put_byte (cases[i].material);
		put_byte (1);
		debris_draws = 0;
		debris_percentile = cases[i].roll;
		int status = HWCL_ReadTempEntity (cl.time, draw_debris, AngleVectors);
		hwcl_explosion_t *piece = hwcl_explosions;
		expect (!status && debris_draws == 14 && piece->model == HWCL_TEntModel (cases[i].model) &&
			piece->skin == cases[i].skin && piece->flags == cases[i].flags &&
			piece->data == cases[i].material && piece->frameFunc == HWCL_ChunkThink,
			"chunk model, skin and draw flags", cases[i].material);
	}
}

static void check_chunk_pool (void)
{
	static const struct { int x, y, z, count, scale; } boxes[] = {
		{16, 16, 31, 0, 0}, {16, 16, 32, 3, 45}, {49, 20, 50, 15, 45},
		{50, 20, 50, 6, 50}, {64, 64, 64, 30, 50}, {100, 100, 50, 30, 75},
		{100, 100, 100, 30, 100}
	};
	for (int volume = 0; volume <= 1; ++volume)
	for (int bytes = 0; bytes < 14 - volume; ++bytes)
	{
		int type = volume ? HWTE_CHUNK2 : HWTE_CHUNK;
		reset_world ();
		begin (type);
		put_coord3 (1, 2, 3);
		put_coord3 (16, 16, 32);
		put_byte (THINGTYPE_FLESH);
		buf_len = 1 + bytes;
		expect (HWCL_ParseTempEntity () && msg_badread && !live_explosions () && !impact.calls[0],
				"truncated chunks emit neither debris nor decal", bytes);
	}
	for (int volume = 0; volume <= 1; ++volume)
	for (int empty = 0; empty <= 1; ++empty)
	{
		int type = volume ? HWTE_CHUNK2 : HWTE_CHUNK;
		reset_world ();
		begin (type);
		/* Centre the nonempty box on the directed hit at (1, 2, 3). */
		if (volume) put_coord3 (-7, -6, -13);
		else put_coord3 (1, 2, 3);
		put_coord3 (16, 16, empty ? 31 : 32);
		put_byte (THINGTYPE_FLESH);
		if (!volume) put_byte (empty ? 0 : 3);
		run_exact (type, "flesh chunk decal");
#ifdef GLQUAKE
		expect (!strcmp (impact.calls, empty ? "" : "B"), "one blood mark per nonempty packet", type);
#else
		expect (!impact.calls[0], "software chunks skip decals", type);
#endif
	}
	for (int volume = 0; volume <= 1; ++volume)
	for (int mode = 0; mode < 3; ++mode)
	{
		int type = volume ? HWTE_CHUNK2 : HWTE_CHUNK;
		int rolls[14], next;
		reset_world ();
		models_missing = mode == 1;
		cancel_model = mode == 2 ? 3 : 0;
		int attempts = cancel_model ? 1 : 3;
		srand (42);
		for (int j = 0; j < attempts * (14 - volume); ++j) rolls[j % (14 - volume)] = rand ();
		next = rand ();
		srand (42);
		begin (type);
		put_coord3 (1, 2, 3);
		put_coord3 (16, 16, 32);
		put_byte (THINGTYPE_METEOR);
		if (!volume) put_byte (3);
		run_exact (type, "meteor debris");
		expect (rand () == next && live_explosions () == (mode ? 0 : 3) && host_status == cancel_model,
			"missing debris continues but cancellation stops after one launch", volume);
		cancel_model = 0;
		if (mode) continue;
		hwcl_explosion_t *last = &hwcl_explosions[2];
		expect (last->avel[0] == 4 * (volume ? rolls[9] % 1200 : rolls[9] % 850 - 425) &&
			last->exflags == (volume ? 0 : HWEX_ROTATE) && last->startTime == cl.time &&
			last->endTime == cl.time + 4, "meteor spin and four-second lifetime", volume);
	}
	for (size_t b = 0; b < sizeof(boxes) / sizeof(boxes[0]); ++b)
	{
		reset_world ();
		begin (HWTE_CHUNK2);
		put_coord3 (-10, 20, 30);
		put_coord3 (boxes[b].x, boxes[b].y, boxes[b].z);
		put_byte (THINGTYPE_WOOD);
		srand (42);
		run_exact (HWTE_CHUNK2, "volume debris");
		expect (live_explosions () == boxes[b].count, "volume count and cap", b);
		srand (42);
		for (int i = 0; i < boxes[b].count; ++i)
		{
			hwcl_explosion_t *ex = &hwcl_explosions[i];
			int rolls[13];
			for (int j = 0; j < 13; ++j) rolls[j] = rand ();
			expect (ex->origin[0] == (float)(-10 + rolls[0] * (1.0 / RAND_MAX) * boxes[b].x) &&
					ex->velocity[2] == (float)(-210 + rolls[5] * (1.0 / RAND_MAX) * 490) &&
					ex->angles[1] == rolls[7] % 360 && ex->avel[2] == rolls[11] % 1200 &&
					ex->scale == boxes[b].scale && !ex->exflags, "volume placement without rotation", b);
		}
	}

	reset_world ();
	begin (HWTE_CHUNK);
	put_coord3 (1, 2, 3);
	put_coord3 (123, -57, 89);
	put_byte (THINGTYPE_WOOD);
	put_byte (3);
	srand (42);
	run_exact (HWTE_CHUNK, "directed debris");
	srand (42);
	for (int i = 0; i < 3; ++i)
	{
		vec3_t v = {123, -57, 89};
		hwcl_explosion_t *ex = &hwcl_explosions[i];
		VectorScale (v, .80 + (rand () % 4) / 10.0, v);
		for (int j = 0; j < 3; ++j) v[j] += rand () % 140 - 70;
		expect (!memcmp (v, ex->velocity, sizeof(v)) && ex->exflags == HWEX_ROTATE,
				"directed debris draws three multipliers before jitter", i);
		for (int j = 0; j < 6; ++j) (void)rand ();
		expect (ex->scale == 37 + rand () % 40, "directed scale uses packet count", i);
		(void)rand (); /* model */
	}

	reset_world ();
	fill_pool ();
	/* Three tied oldest tenants: two pieces displace the first two even
	 * with no room to draw. No group reservation or rollback as in H2. */
	for (int i = 8; i <= 10; ++i)
		hwcl_explosions[i].startTime = cl.time - 90;
	cl_numvisedicts = MAX_VISEDICTS;
	begin (HWTE_CHUNK);
	put_coord3 (1, 2, 3);
	put_coord3 (0, 0, 0);
	put_byte (THINGTYPE_WOOD);
	put_byte (2);
	run_exact (HWTE_CHUNK, "two chunks under pool pressure");
	expect (hwcl_explosions[8].origin[0] == 1 && hwcl_explosions[9].origin[0] == 1 &&
			hwcl_explosions[10].origin[0] == 0, "oldest ties broken in slot order", HWTE_CHUNK);
	expect (run_frame (3.75) == HWCL_MAX_EXPLOSIONS && visedicts_intact (),
			"both pieces live just before expiry", HWTE_CHUNK);
	expect (run_frame (0.25) == HWCL_MAX_EXPLOSIONS - 2 &&
			!hwcl_explosions[8].model && !hwcl_explosions[9].model,
			"chunks released at exactly four seconds", HWTE_CHUNK);
	expect (HWCL_NewExplosion (HWM_GEN_EXPL) == &hwcl_explosions[8],
			"expired hole beats the surviving oldest", HWTE_CHUNK);
}

static void check_grenade_channels (void)
{
	/* A silent callback consumes its roll, not the next sound channel. */
	reset_world ();
	expect (!HWCL_TryPrecacheTEntSounds (), "grenade sound bank", -1);
	hwcl_explosion_t grenade = { .origin = {10, 20, 30} };
	/* Exercise every channel with both mixer outcomes and cross the wrap. */
	for (int i = 0; i <= 2 * MAX_DYNAMIC_CHANNELS; ++i)
	{
		int wanted = i % MAX_DYNAMIC_CHANNELS;
		if (i == 1)
		{
			HWCL_ClearTempEntities ();
			expect (!HWCL_TryPrecacheTEntSounds (), "grenade bank after map clear", i);
		}
		memset (&impact, 0, sizeof(impact));
		sound_channel = -1;
		sound_draws = 0;
		for (sound_roll = 1; sound_roll < 8; ++sound_roll)
		{
			grenade.frameFunc = HWCL_MultiGrenadeExplodeSound;
			expect (!HWCL_TryGrenadeSound (&grenade, MAX_DYNAMIC_CHANNELS, draw_sound) &&
					sound_draws == sound_roll && !grenade.frameFunc && sound_channel == -1,
					"silent grenade disarms without playback", sound_roll);
		}
		grenade.frameFunc = HWCL_MultiGrenadeExplodeSound;
		cancel_sound = i < MAX_DYNAMIC_CHANNELS ? 3 : 0;
		expect (HWCL_TryGrenadeSound (&grenade, MAX_DYNAMIC_CHANNELS, draw_sound) == cancel_sound &&
				sound_draws == 8 && grenade.frameFunc == (cancel_sound ? HWCL_MultiGrenadeExplodeSound : NULL) &&
				sound_channel == wanted && impact.sample &&
				!strcmp (impact.sample, "weapons/explode.wav"),
				"grenade advances once even on cancellation or map clear", i);
	}

	HWCL_ClearTempEntities ();
}

int main (void)
{
	size_t i;
	int r, n;

	/* The channel cursor starts at zero only at process startup. */
	check_grenade_channels ();
	check_debris ();
	check_impact_angles ();
	/* 1. every fixed layout, filled with 0x01 so no short reads as zero */
	for (i = 0; i < sizeof(spec) / sizeof(spec[0]); i++)
	{
		begin (spec[i].type);
		put_bytes (spec[i].size, 1);
		run_exact (spec[i].type, "fixed layout accepted");
	}

	/* 2. SUNSTAFF_CHEAP: entity, reflect count, (2 + reflect) points */
	for (r = 0; r <= 3; r++)
	{
		begin (HWTE_SUNSTAFF_CHEAP);
		put_short (12);
		put_byte (r);
		for (n = 0; n < 2 + r; n++)
			put_coord3 (10 + n, 20, 30);
		run_exact (HWTE_SUNSTAFF_CHEAP, "sunstaff reflect layout");
	}

	/* 3. CHAINLIGHTNING: entity, points, all-zero terminator */
	for (r = 0; r <= 10; r += 5)
	{
		begin (HWTE_CHAINLIGHTNING);
		put_short (7);
		for (n = 0; n < r; n++)
			put_coord3 (n + 1, 0, 0);
		put_coord3 (0, 5, 0);	/* zero x alone does not end the list */
		put_coord3 (0, 0, 0);
		run_exact (HWTE_CHAINLIGHTNING, "chain lightning list");
	}

	/* A partial entity short must not consume its low byte as a reflection count. */
	for (int chain = 0; chain <= 1; ++chain)
	{
		int type = chain ? HWTE_CHAINLIGHTNING : HWTE_SUNSTAFF_CHEAP;
		begin (type);
		put_byte (255);
		expect (HWCL_ParseTempEntity () && msg_badread && msg_readcount == 1,
				"short beam header stops before endpoint data", type);
	}

	/* 4. a truncated chain (no terminator) must stop at the end */
	begin (HWTE_CHAINLIGHTNING);
	put_short (7);
	put_coord3 (1, 2, 3);
	(void)HWCL_ParseTempEntity ();
	expect (msg_badread && msg_readcount == buf_len,
			"unterminated chain stops at end of message", HWTE_CHAINLIGHTNING);

	/* 5. types no HexenWorld server sends are refused, nothing consumed */
	{
		static const int bad[] = {14, 20, 24, 48, 82, 200, 255};
		for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		{
			begin (bad[i]);
			put_bytes (8, 1);
			expect (!HWCL_ParseTempEntity (), "unknown type refused", bad[i]);
			expect (msg_readcount == 1, "nothing past the type byte", bad[i]);
		}
		begin (255);
		put_byte (SENTINEL);
		cancel_debug = 3;
		expect (HWCL_ReadTempEntity (cl.time, rand, AngleVectors) == 3 && msg_readcount == 1,
			"cancelled unknown-type diagnostic leaves payload alone", 255);
		cancel_debug = 0;
	}

	/* 6. shared payloads, HW impacts, variable beams and table lookups */
	/* Exercise every byte, including H2-only pulse and Quake aliases. */
	for (int wire = 0; wire <= 255; ++wire)
	{
		int expected = HWTE_ROUTE_UNKNOWN, size = 0;
		for (size_t j = 0; j < sizeof(spec) / sizeof(spec[0]); ++j)
			if (spec[j].type == wire)
			{
				expected = HWTE_ROUTE_TABLE;
				size = spec[j].size;
				break;
			}
		switch (wire)
		{
		case HWTE_SPIKE: case HWTE_SUPERSPIKE: case HWTE_EXPLOSION:
		case HWTE_LIGHTNING1: case HWTE_LIGHTNING2: case HWTE_LIGHTNING3:
		case HWTE_WIZSPIKE: case HWTE_KNIGHTSPIKE:
		case HWTE_LAVASPLASH: case HWTE_TELEPORT:
		case HWTE_STREAM_CHAIN: case HWTE_STREAM_SUNSTAFF1: case HWTE_STREAM_SUNSTAFF2:
		case HWTE_STREAM_LIGHTNING: case HWTE_STREAM_COLORBEAM: case HWTE_STREAM_ICECHUNKS:
		case 31: /* gaze */ case HWTE_STREAM_FAMINE:
			expected = wire;
			break;
		case HWTE_STREAM_LIGHTNING_SMALL:
			expected = 24;
			break;
		case HWTE_GUNSHOT: case HWTE_TAREXPLOSION: case HWTE_BLOOD: case HWTE_LIGHTNINGBLOOD:
			expected = HWTE_ROUTE_IMPACT;
			break;
		case HWTE_SUNSTAFF_CHEAP: case HWTE_CHAINLIGHTNING:
			expected = HWTE_ROUTE_BEAM;
			break;
		}
		hwte_plan_t live = HWCL_TEntRoute (wire, true);
		hwte_plan_t loading = HWCL_TEntRoute (wire, false);
		expect (live.route == expected, "HW payload route and H2 remap", wire);
		expect (loading.route == (expected == HWTE_ROUTE_TABLE ? HWTE_ROUTE_SKIP : expected),
				"no world: only table effects skip", wire);
		expect (live.size == (expected >= 0 ? 0 : size) && loading.size == live.size,
				"HW fixed payload size matches writer", wire);
	}
	begin (HWTE_STREAM_LIGHTNING_SMALL);
	put_bytes (16, 1);
	/* The route matrix checks 62 -> 24. Exercise the H2 reader itself. */
	run_exact (HWTE_STREAM_LIGHTNING_SMALL, "stream lightning small");

	begin (HWTE_BIGGRENADE);
	put_bytes (6, 1);
	run_exact (HWTE_BIGGRENADE, "big grenade");

	/* A byte-count skip would consume the low byte of this incomplete Z. */
	begin (HWTE_SPIKE);
	put_bytes (5, 1);
	expect (HWCL_ParseTempEntity () && msg_badread && msg_readcount == 5,
			"shared H2 spike leaves partial coordinate unread", HWTE_SPIKE);

	check_chunk_pool ();
	test_impacts ();

	/* 7. packet survival: a reliable temp entity followed by the
	 * svc_update_inv that clears the rook -- the #211 chain */
	begin (HWTE_ICEHIT);
	put_coord3 (100, 200, 300);
	put_byte (1);
	put_byte (58);		/* svc_update_inv follows in the same packet */
	(void)HWCL_ParseTempEntity ();
	expect (MSG_ReadByte () == 58, "the next svc is still readable", HWTE_ICEHIT);

	test_effects ();
	test_muzzle_hooks ();
	test_projectile_bytes ();
	test_puff_motion ();

	printf ("%s: %d checks, %d failed\n", failures ? "FAIL" : "PASS",
			checks, failures);
	return failures ? 1 : 0;
}
