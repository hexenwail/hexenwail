/* SPDX-License-Identifier: GPL-2.0-or-later
 * Run the owning QC builtins inside the nested touch. The reference lane
 * delivers errors immediately; checked calls have two Rust callers to exit. */
#include "sv_effect_target.h"

server_static_t svs;
cvar_t sv_ce_scale, sv_ce_max_size;
int sv_protocol;
static struct action pending;
static int sound_channel, sound_volume;
static float sound_attenuation;
static char model_error[128];
static byte payload[256];
static qmodel_t world;

int NUM_FOR_EDICT(edict_t *ent) { CHECK(ent == sv.edicts); return 0; }
edict_t *EDICT_NUM(int n) { CHECK(n == 0); return sv.edicts; }
void *Hunk_AllocName(int size, const char *name) { (void)size; (void)name; abort(); }
#ifdef H2W
cvar_t sv_phs, coop, deathmatch, randomclass, damageScale, shyRespawn, spartanPrint;
cvar_t meleeDamScale, manaScale, tomeMode, tomeRespawn, w2Respawn, altRespawn;
cvar_t fixedLevel, autoItems, dmMode, easyFourth, patternRunner, maxclients, skill, max_temp_edicts;
unsigned int clients_multicast;
char localmodels[MAX_MODELS][8];
int host_hunklevel, host_string_count;
double host_frametime, realtime;
client_t *host_client;
static byte visibility[4];
mleaf_t *Mod_PointInLeaf(vec3_t point, qmodel_t *model)
{
	(void)point;
	CHECK(model == &world);
	return NULL;
}
void ED_Free(edict_t *ent) { (void)ent; abort(); }
void VM_RecordHostError(const char *format, ...)
{
	va_list ap;
	CHECK(!pending.tag);
	va_start(ap, format);
	vsnprintf(model_error, sizeof(model_error), format, ap);
	va_end(ap);
	pending.tag = MODEL_ERROR;
}
extern int SV_TryModelIndex(const char *, int *);
int lookup_model(const char *name, int *index)
{
	if (protocol) return SV_TryModelIndex(name, index);
	*index = SV_ModelIndex(name);
	return 0;
}
#define VM_CALLBACKS
#define SV_TryModelIndex lookup_model
#define SV_WriteAngle MSG_WriteAngle
#include "static.inc"
#undef SV_WriteAngle
#undef SV_TryModelIndex
#undef VM_CALLBACKS
#else
int q_strcasecmp(const char *a, const char *b) { return strcasecmp(a, b); }
void SV_EntTraceStartSound(edict_t *e, int c, const char *s, int v, float a)
{
	(void)e; (void)c; (void)s; (void)v; (void)a;
	abort();
}
#endif

static void start_sound(edict_t *ent, int channel, const char *sample, int volume, float attenuation)
{
	if (!protocol) {
		reference_sound(ent, channel, sample, volume, attenuation);
		return;
	}
#ifdef H2W
	sv_sound_result_t status = SvMulticastHw_TryStartSound(ent, channel, sample, volume, attenuation);
#else
	sv_sound_result_t status = SvMain_TryStartSound(ent, channel, sample, volume, attenuation);
#endif
	if (status != SV_SOUND_OK) {
		sound_channel = channel;
		sound_volume = volume;
		sound_attenuation = attenuation;
		pending = (struct action){ SOUND_ERROR, status };
	}
}
static void parse_effect(sizebuf_t *sb)
{
	if (!protocol) {
		SV_ParseEffect(sb);
		return;
	}
	sv_effect_status_t status = SvEffect_Parse(sb);
	if (status != SV_EFFECT_OK) pending = (struct action){ EFFECT_ERROR, status };
}
#define PR_SoundToPlay(sample) (sample)
#define SV_StartSound start_sound
#define SV_ParseEffect parse_effect
#include "helpers-qc.inc"
#undef SV_ParseEffect
#undef SV_StartSound
#undef PR_SoundToPlay

static struct action helper(int number)
{
	sizebuf_t buffer = { .data = payload, .maxsize = sizeof(payload) };
#ifdef H2W
	sv.pvs = sv.phs = visibility;
	sv.multicast = buffer;
	if (number == 69) {
		sv.signon = buffer;
		put_int(OFS_PARM0, 0);
		sv.edicts[0].v.model = 1;
		PF_makestatic();
		return pending;
	}
#else
	sv.reliable_datagram = buffer;
	sv.datagram = buffer;
#endif
	if (number == 8) {
		put_int(OFS_PARM0, 0);
		pr_globals[OFS_PARM1] = 16;
		put_int(OFS_PARM2, 1);
		pr_globals[OFS_PARM3] = 2;
		pr_globals[OFS_PARM4] = 5;
		PF_sound();
	} else {
		CHECK(number == 88);
		pr_globals[OFS_PARM0] = test == EFFECT_OK || test == EFFECT_FULL ? CE_QUAKE : 255;
		pr_globals[OFS_RETURN] = -1;
		if (test == EFFECT_FULL)
			for (int i = 0; i < MAX_EFFECTS; ++i) sv.Effects[i].type = CE_RAIN;
		else
			sv.Effects[0].expire_time = 123;
		PF_starteffect();
		if (test == EFFECT_OK) {
			CHECK(!pending.tag && sv.Effects[0].type == CE_QUAKE && pr_globals[OFS_RETURN] == 0);
			CHECK(payload[0] == svc_start_effect);
		}
	}
	return pending;
}

static void check_helper_error(void)
{
	if (test == SOUND_BAD) {
		CHECK(pr_depth == 2 && !strcmp(diagnostic, "SV_StartSound: volume = 510"));
		CHECK(!payload[0]);
	} else if (test == MODEL_BAD) {
#ifdef H2W
		CHECK(pr_depth == 2 && !strcmp(diagnostic, "SV_ModelIndex: model oracle.hc not precached"));
		CHECK(sv.signon.cursize == 1 && payload[0] == svc_spawnstatic);
#endif
	} else {
		CHECK(!pr_depth && strstr(diagnostic, "oracle.hc") && pr_globals[OFS_RETURN] == -1);
		CHECK(!payload[0]);
		if (test == EFFECT_FULL) {
			CHECK(strstr(diagnostic, "MAX_EFFECTS reached\nProgram error"));
			for (int i = 0; i < MAX_EFFECTS; ++i) CHECK(sv.Effects[i].type == CE_RAIN);
		} else {
			CHECK(strstr(diagnostic, "SV_ParseEffect: bad type\nProgram error"));
			CHECK(!sv.Effects[0].type && !sv.Effects[0].expire_time);
		}
	}
}
