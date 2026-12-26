/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * One address space, two implementations. Replay the same schedule against
 * the same target storage so even interior pointers can be compared as bytes.
 */
#include <assert.h>
#include <setjmp.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#include "../../../hexen2/cl_main.c"
#include "hashindex.h"
#ifdef GLQUAKE
#include "img_load.h"
#endif

#define CL_AllocDlight C_AllocDlight
#define CL_ClearState C_ClearState
#define CL_VisEdictsForRender C_VisEdictsForRender
#define CL_RelinkEntities C_RelinkEntities
#define CL_DecayLights C_DecayLights
#include "cl_main.c"
#undef CL_AllocDlight
#undef CL_ClearState
#undef CL_VisEdictsForRender
#undef CL_RelinkEntities
#undef CL_DecayLights

static FILE *golden;
static int rust, bench, frame_number, events;
static void observe(const char *what, const void *p, size_t len)
{
	unsigned char buf[4096];
	const unsigned char *data = p;
	if (bench) return;
	events++;
	if (!rust) {
		assert(fwrite(data, 1, len, golden) == len);
		return;
	}
	for (size_t off = 0; off < len; off += sizeof(buf)) {
		size_t n = len - off < sizeof(buf) ? len - off : sizeof(buf);
		assert(fread(buf, 1, n, golden) == n);
		for (size_t i = 0; i < n; i++) if (buf[i] != data[off+i]) {
			fprintf(stderr, "frame %d event %d %s byte %zu: C %02x Rust %02x\n",
				frame_number, events, what, off+i, buf[i], data[off+i]);
			exit(1);
		}
	}
}
#define SNAP(x) observe(#x, &(x), sizeof(x))
#define CALL(fn) (rust ? CL_##fn : C_##fn)
#define MOD(fn) (rust ? Mod_##fn : C_##fn)
static void event(int code) { SNAP(code); }

cvar_t chase_active, r_dynamic, gl_extra_dynamic_lights, gl_torch_dlight,
	gl_missile_glows, gl_coloredlight, gl_flashintensity;
vec3_t r_origin;
server_t sv;
texteff_blood_t v_bloodscreen;
double host_frametime;
qboolean intro_playing;
static int mode, hw;
static jmp_buf abort_frame;
static int trail_action;
static qmodel_t models[40];
static pimp_override_t controllers[4];
static model_light_t profile = {{.25f,.5f,.75f}, 240, 13, false};
void CL_ShutdownCSProgs(void) { event(1); }
void Host_ClearMemory(void) { event(2); }
void V_ResetPunchAngle(void) { event(3); SNAP(cl.time); }
void CL_DemoKeys_Clear(void) { event(4); }
void CL_ClearTEnts(void) { event(5); SNAP(cl_entities[1]); }
void CL_ClearEffects(void) { event(6); }
void CL_Muzzle_Clear(void) { event(7); }
void SCR_SetPlaqueMessage(const char *s) { event(8); assert(!*s); }
void SB_InvReset(void) { event(9); }
int FS_QuakeMode(void) { return mode; }
qboolean HWCL_Active(void) { return hw; }
float HWCL_LerpPoint(void) { event(10); return 0.375f; }
void CL_Muzzle_BeginFrame(void) { event(11); SNAP(cl.time); }
qboolean CL_Muzzle_Apply(entity_t *e, vec3_t old)
{
	if (!bench) { event(1000 + (int)(e-cl_entities)); SNAP(*e); observe("trail start", old, sizeof(vec3_t)); }
	if (e == &cl_entities[7]) { e->origin[0] += 10; old[0] -= 2; }
	return e != &cl_entities[9];
}
void R_RemoveEfrags(entity_t *e) { event(2000 + (int)(e-cl_entities)); e->efrag = NULL; }
void R_DarkFieldParticles(entity_t *e) { event(3000 + (int)(e-cl_entities)); (void)rand(); }
#ifdef GLQUAKE
void R_AliasMuzzleFlash(int i, qboolean value) { assert(!value); event(4000+i); }
#endif
void R_RocketTrail(vec3_t start, vec3_t end, int type)
{
	event(5000+type);
	observe("start", start, sizeof(vec3_t)); observe("end", end, sizeof(vec3_t));
	(void)rand();
	if (trail_action) {
		entity_t *e = &cl_entities[1];
		assert(end == e->origin);
		SNAP(cl_numvisedicts); SNAP(e->forcelink); SNAP(cl_dlights);
		end[2] += 9;
		if (trail_action == 1) longjmp(abort_frame, 1);
		if (trail_action == 2) e->effects |= EF_NODRAW;
		if (trail_action == 3) e->alpha = ENTALPHA_ZERO;
		if (trail_action == 5) { e->model = NULL; e->alpha = ENTALPHA_ZERO; }
	}
}
int R_GetPimpFlags(entity_t *e, float **gs) { *gs = e->model->glow_settings; return e->model->ex_flags; }
int R_GetEntityModelFlags(entity_t *e) { return e->model->flags; }
int R_GetPimpSelfOnly(const int **list)
{
	static const int keys[] = {35,36,37,38,39};
	*list = keys;
	return bench ? 0 : 5;
}
pimp_override_t *R_GetPimpOverride(int i) { return i == 39 ? NULL : &controllers[i-35]; }

static void relink(void)
{
	frame_number++;
	CALL(RelinkEntities)();
	SNAP(cl.time); SNAP(cl.mtime); SNAP(cl.velocity); SNAP(cl.viewangles);
	observe("entities", cl_entities, cl.num_entities * sizeof(*cl_entities));
	SNAP(cl_numvisedicts);
	observe("visible", cl_visedicts, cl_numvisedicts * sizeof(*cl_visedicts));
	SNAP(cl_dlights);
	CALL(VisEdictsForRender)();
	for (int j = 0; j < 6; j++) {
		cl_numvisedicts += 9;
		CALL(VisEdictsForRender)(); SNAP(cl_numvisedicts);
	}
	cl_numvisedicts = 1;
	CALL(VisEdictsForRender)(); SNAP(cl_numvisedicts);
}

static void entities(void)
{
	srand(187);
	memset(&cl, 0x1b, sizeof(cl));
	memset(&cls, 0, sizeof(cls));
	memset(cl_static_entities, 0x41, sizeof(cl_static_entities));
	memset(cl_entities, 0x42, sizeof(cl_entities));
	memset(cl_dlights, 0x43, sizeof(cl_dlights));
	memset(cl_efrags, 0x44, sizeof(cl_efrags));
	memset(cl_lightstyle, 0x45, sizeof(cl_lightstyle));
	cl.num_statics = 3;
	cls.message.cursize = 10;
	CALL(ClearState)();
	SNAP(cl); SNAP(cls.message); SNAP(cl_efrags); SNAP(cl_static_entities); SNAP(cl_lightstyle);
	SNAP(cl_entities[0]); SNAP(cl_entities[MAX_EDICTS-1]); SNAP(cl_dlights);
	memset(models, 0, sizeof(models));
	memset(controllers, 0, sizeof(controllers));
	mode = hw = cl_nolerp.integer = intro_playing = chase_active.integer = 0;
	cl.maxclients = 4; cl.viewentity = 1; cl.num_entities = 36;
	cl.mtime[0] = 2; cl.mtime[1] = 1.94; cl.time = 1.97;
	cl.mvelocity[1][0] = 21; cl.mvelocity[0][0] = -31;
	cl.mviewangles[0][1] = -170; cl.mviewangles[1][1] = 170;
	cl.mviewangles[0][2] = 350; cl.mviewangles[1][2] = 15;
	cl_lightstyle[2].length = 3; memcpy(cl_lightstyle[2].map, "afz", 3);
	cls.demoplayback = true;
	r_lerpmove.integer = gl_torch_dlight.integer = gl_missile_glows.integer = r_dynamic.integer = 1;
	gl_coloredlight.integer = gl_extra_dynamic_lights.integer = r_dlight_profiles.integer = 1;
	gl_flashintensity.value = .75f;
	profile.torch = false;
	for (int i = 1; i < cl.num_entities; i++) {
		entity_t *e = &cl_entities[i];
		e->model = &models[i]; models[i].type = mod_alias;
		e->msgtime = 2;
		e->msg_origins[0][0] = 2 * i; e->msg_origins[1][0] = i - 1;
		e->msg_angles[0][1] = 340; e->msg_angles[1][1] = -10;
		e->angles[1] = 56; e->origin[0] = i * 3;
		if (i <= 24) models[i].flags = 1 << (i - 1);
	}
	cl_entities[2].forcelink = true; cl_entities[2].model = NULL;
	cl_entities[3].msgtime = 1.95;
	cl_entities[4].msgtime = 1.95; cl_entities[4].baseline.flags = BE_ON;
	cl_entities[5].forcelink = true;
	cl_entities[6].lerpflags = LERP_MOVESTEP;
	cl_entities[6].movelerpstart = 1.94; cl_entities[6].currentorigin[1] = 4;
	cl_entities[6].currentangles[0] = -321;
	cl_entities[7].msg_origins[0][2] = -101;
	cl_entities[8].msg_origins[0][2] = 101; cl_entities[8].lerpflags = LERP_MOVESTEP;
	cl_entities[9].forcelink = true;
	cl_entities[10].alpha = ENTALPHA_ZERO; cl_entities[11].alpha = 90;
	cl_entities[12].alpha = ENTALPHA_ZERO; models[12].type = mod_brush;
	cl_entities[13].effects = EF_NODRAW;
	cl_entities[14].lerpflags = LERP_FLASH_HELD;
	models[25].ex_flags = XF_TORCH_GLOW; models[25].glow_settings[1] = .8f;
	models[26].ex_flags = EF_ILLUMINATE; models[26].glow_settings[8] = 2;
	models[26].glow_settings[4] = 11; models[26].glow_settings[9] = 95;
	models[27].light_profile = &profile; models[27].flags = EF_ROTATE | EF_FIREBALL;
	models[28].flags = EF_GIB | EF_MAGICMISSILE;
	for (int i = 0; i < 3; i++) controllers[i].self_light = true;
	controllers[1].glow_settings[8] = 900; controllers[1].glow_settings[2] = .8f;
	controllers[1].origin[0] = 123;
	controllers[2].model = &models[37]; models[37].ex_flags = XF_NO_DLIGHT;
	relink();
	cl_entities[6].lerpflags |= LERP_FINISH; cl_entities[6].lerpfinish = 2.02;
	cl_entities[6].msg_origins[0][2] += 3;
	cl_entities[8].msgtime = 1.5; cl_entities[8].baseline.flags = BE_ON;
	for (int n = 0; n < 14; n++) {
		mode = n % 3 == 0 ? QEX_MODE_PROGS : n % 3 == 1 ? QEX_MODE_PLAYER : 0;
		cl_entities[1].effects = EF_DARKLIGHT; cl_entities[4].effects = EF_DARKFIELD;
		for (int i = 0; i < 7; i++) {
			cl_entities[15+i].effects = 1 << (i+1);
			models[15+i].ex_flags = n & 1 ? XF_NO_DLIGHT : 0;
		}
		cl_entities[27].effects = n % 3 ? 0 : EF_BRIGHTLIGHT | EF_DIMLIGHT;
		cl_entities[6].lerpfinish = n == 0 ? 2.02 : 0;
		gl_torch_dlight.integer = n % 2; gl_extra_dynamic_lights.integer = n % 3;
		gl_missile_glows.integer = n % 4; gl_coloredlight.integer = n % 2;
		profile.torch = n > 6; chase_active.integer = n % 2;
		cl.time = (double[]){2.03,2.8,1.9399,1.91,2,2.1,2.5,2.01,2,2,2,2,2,2}[n];
		if (n == 4) cl.mtime[1] = 1;
		if (n == 5) cl.mtime[1] = 2;
		if (n == 6) cl.mtime[1] = 1.98;
		cl_nolerp.integer = n == 6; cls.timedemo = n == 7;
		hw = n == 8; intro_playing = n == 9;
		relink();
	}
	// Exhaust the light pool and exercise keyed reuse, decay in both
	// directions, the near/far dead band, anonymous and discarded lights.
	for (int i = 0; i < MAX_DLIGHTS; i++) {
		dlight_t *d = &cl_dlights[i];
		d->key = 1024+i; d->origin[0] = i * 12; d->radius = i&1 ? -5 : 10;
		d->die = 10; d->decay = 20;
	}
	host_frametime = .3; CALL(DecayLights)(); SNAP(cl_dlights);
	for (int n = 0; n < 7; n++) {
		int key = (int[]){4,4,5,0,-1,1024,6}[n];
		cl_entities[4].origin[0] = n == 0 ? 900 : 32;
		if (n == 2) for (int i=0; i<MAX_DLIGHTS; i++) cl_dlights[i].origin[0] = 30;
		if (n == 6) cl_dlights[2].die = 0;
		dlight_t *d = CALL(AllocDlight)(key);
		d->radius = 100; d->die = 3; SNAP(*d); SNAP(cl_dlights);
	}
	// Isolate each standing light, including Quake's player-only mode.
	// Stale keyed lights must not hide a missed XF_NO_DLIGHT gate.
	cl.num_entities = 2;
	entity_t *actor = &cl_entities[1];
	gl_extra_dynamic_lights.integer = 1;
	for (int n = 0; n < 24; n++) {
		memset(cl_dlights, 0, sizeof(cl_dlights));
		actor->model->flags = 1 << n;
		actor->effects = 0;
		relink();
	}
	actor->model->flags = 0;
	for (int n = 0; n < 32; n++) {
		memset(cl_dlights, 0, sizeof(cl_dlights));
		mode = n & 16 ? QEX_MODE_PLAYER : 0;
		actor->model->ex_flags = n & 8 ? XF_NO_DLIGHT : 0;
		if ((n & 7) == 0) actor->model->ex_flags |= XF_TORCH_GLOW;
		if ((n & 7) == 7) actor->model->ex_flags |= EF_ILLUMINATE;
		actor->effects = 1 << (n & 7);
		relink();
	}
	// A trail may abort the frame before force is cleared or anything
	// published. On retry its changes must reach both the light and list.
	chase_active.integer = 1;
	actor->model->flags = EF_FIREBALL;
	actor->model->ex_flags = 0;
	actor->effects = EF_BRIGHTLIGHT;
	actor->forcelink = true;
	trail_action = 1;
	if (!setjmp(abort_frame)) {
		CALL(RelinkEntities)();
		assert(0 && "expected the trail to abort the frame");
	}
	SNAP(*actor); SNAP(cl_numvisedicts); SNAP(cl_dlights);
	for (trail_action = 2; trail_action <= 5; trail_action++) {
		actor->effects = 0; actor->alpha = ENTALPHA_DEFAULT;
		relink();
	}
	trail_action = 0;
	// Exceed the list limit with a final visible actor. Retain the first
	// MAX_VISEDICTS entries, but still process the remaining actors.
	bench = 1;
	cl.num_entities = MAX_VISEDICTS + 3;
	memset(cl_entities, 0, cl.num_entities * sizeof(*cl_entities));
	for (int i = 1; i < cl.num_entities; i++) {
		cl_entities[i].model = models;
		cl_entities[i].msgtime = cl.mtime[0];
	}
	cl_entities[cl.num_entities-1].forcelink = true;
	CALL(RelinkEntities)();
	bench = 0;
	assert(cl_numvisedicts == MAX_VISEDICTS && !cl_entities[cl.num_entities-1].forcelink);
	SNAP(cl_visedicts);
}

#define MAX_MOD_KNOWN 2048
static qmodel_t mod_known[MAX_MOD_KNOWN];
static int mod_numknown, load_failure;
static hashindex_t hash_mod;
static int cache_data;
#ifdef GLQUAKE
static qmodel_t *mod_texture_world;
static unsigned int mod_mapdirs;
static int stream;
qboolean flush_textures;
cvar_t gl_purge_maptex;
void GL_FreeAliasGPUMeshes(void) { event(6000); }
unsigned int IMG_SetTextureMap(const char *name) { assert(!name); event(6001); return 0; }
void Mod_SetExtraFlags(qmodel_t *m) { event(6002); m->flags |= MOD_NOLERP; }
void Mod_ReuploadAliasSkins(qmodel_t *m) { event(6003); SNAP(m->flags); }
static qboolean Mod_StreamAliasSkins(void) { return stream; }
static void Mod_FreePendingSkins(qmodel_t *m) { event(6004); m->pending_skins = NULL; }
#endif
static qmodel_t *Mod_LoadModelBatched(qmodel_t *m, qboolean crash)
{
	assert(crash); event(6005); SNAP(m->flags);
	m->flags = 81; m->cache.data = load_failure ? NULL : &cache_data;
	return m;
}
void *Cache_Check(cache_user_t *c) { event(6006); SNAP(c); return c->data; }
void Cache_Free(cache_user_t *c) { event(6007); SNAP(c); c->data = NULL; }
#include "cl_model_registry.h"
#define Mod_FindName C_FindName
#define Mod_FindExisting C_FindExisting
#define Mod_ClearAll C_ClearAll
#define Mod_Extradata C_Extradata
#define Mod_TouchModel C_TouchModel
#define Mod_SaveAliasModelDefaults C_SaveAliasModelDefaults
#define Mod_RestoreAliasModelDefaults C_RestoreAliasModelDefaults
#define Mod_InvalidateAliasModels C_InvalidateAliasModels
#ifdef GLQUAKE
#include "gl_model.c"
#else
#include "model.c"
#endif
#undef Mod_FindName
#undef Mod_FindExisting
#undef Mod_ClearAll
#undef Mod_Extradata
#undef Mod_TouchModel
#undef Mod_SaveAliasModelDefaults
#undef Mod_RestoreAliasModelDefaults
#undef Mod_InvalidateAliasModels

static const char *failure;
void Sys_Error(const char *fmt, ...)
{
	char error[256]; va_list ap;
	va_start(ap, fmt); vsnprintf(error, sizeof(error), fmt, ap); va_end(ap);
	if (!failure || !strstr(error, failure)) { fprintf(stderr, "unexpected error: %s\n", error); abort(); }
	_exit(81);
}
static void fails(const char *reason, int which)
{
	pid_t child = fork(); int status;
	assert(child >= 0);
	if (!child) {
		bench = 1; failure = reason;
		if (which == 0) MOD(FindName)("");
		if (which == 1) MOD(FindName)("overflow");
		if (which == 2) { load_failure = 1; MOD(Extradata)(&mod_known[0]); }
		_exit(2);
	}
	assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 81);
}
static void registry(void)
{
	char name[100];
	mod_numknown = 0;
	memset(mod_known, 0, sizeof(mod_known));
	fails("NULL name", 0);
	assert(!MOD(FindExisting)(""));
	Hash_Allocate(&hash_mod, MAX_MOD_KNOWN);
	fails("caching failed", 2);
	for (int i=0; i<MAX_MOD_KNOWN*2; i++) {
		snprintf(name, sizeof(name), "missing-%d", i);
		assert(!MOD(FindExisting)(name));
	}
	assert(!mod_numknown);
	qmodel_t *alias = MOD(FindName)("models/Torch.mdl");
	assert(alias == MOD(FindName)(alias->name));
	assert(alias == MOD(FindExisting)(alias->name));
	assert(!MOD(FindExisting)("models/torch.mdl"));
	alias->type = mod_alias; alias->needload = NL_PRESENT;
	alias->flags = EF_GIB; alias->ex_flags = XF_TORCH_GLOW; alias->glow_settings[9] = 55;
	MOD(SaveAliasModelDefaults)(alias);
	alias->flags = EF_HOLEY; alias->ex_flags = XF_NO_DLIGHT; alias->glow_settings[9] = 0;
	MOD(RestoreAliasModelDefaults)(); SNAP(*alias);
#ifdef GLQUAKE
	stream = 1; flush_textures = false; gl_purge_maptex.integer = mod_mapdirs = 0;
#endif
	assert(MOD(Extradata)(alias) == &cache_data); SNAP(*alias);
	assert(MOD(Extradata)(alias) == &cache_data);
	MOD(TouchModel)(alias->name);
	alias->flags ^= EF_HOLEY;
	MOD(RestoreAliasModelDefaults)(); SNAP(*alias);
	qmodel_t *sprite = MOD(FindName)("s.spr");
	sprite->type = mod_sprite; sprite->cache.data = &cache_data; sprite->is_placeholder = true;
	qmodel_t *other = MOD(FindName)("other");
	other->type = mod_alias; other->cache.data = &cache_data; other->needload = NL_PRESENT;
#ifdef GLQUAKE
	other->cache_is_hunk = true;
	MOD(TouchModel)(other->name);
	assert(MOD(Extradata)(other) == &cache_data);
	MOD(InvalidateAliasModels)(); SNAP(*other);
	other->cache_is_hunk = true; other->cache.data = &cache_data;
	alias->pending_skins = (void *)&cache_data;
#endif
	MOD(ClearAll)();
	observe("map change", mod_known, 3*sizeof(qmodel_t));
	qmodel_t *known = MOD(FindExisting)("s.spr"); SNAP(known);
#ifdef GLQUAKE
	for (int i = 0; i < 4; i++) {
		alias->cache.data = &cache_data; alias->needload = NL_PRESENT;
		flush_textures = i > 0; gl_purge_maptex.integer = i == 2;
		mod_mapdirs = i == 3 ? IMG_MAP_MODELS : 0;
		MOD(ClearAll)(); SNAP(*alias);
	}
#endif
	memset(name, 'a', sizeof(name)-1); name[sizeof(name)-1] = 0;
	known = MOD(FindName)(name); SNAP(*known);
	while (mod_numknown < MAX_MOD_KNOWN) {
		snprintf(name, sizeof(name), "slot-%d", mod_numknown);
		known = MOD(FindName)(name);
		assert(known == MOD(FindExisting)(name));
	}
	known = MOD(FindName)("recycled"); SNAP(known); SNAP(*known);
	assert(!known->is_placeholder);
	for (int i=0; i<mod_numknown; i++) mod_known[i].needload = NL_PRESENT;
	fails("mod_numknown == MAX_MOD_KNOWN", 1);
	SNAP(mod_numknown); SNAP(mod_known);
	observe("buckets",hash_mod.hash,MAX_MOD_KNOWN*sizeof(int));
	observe("chains",hash_mod.indexChain,MAX_MOD_KNOWN*sizeof(int));
	Hash_Free(&hash_mod);
}

static double benchmark(int port)
{
	bench = 1; rust = port;
	memset(models, 0, sizeof(models));
	memset(cl_entities, 0, 1024 * sizeof(*cl_entities));
	cl.num_entities = 1024;
	for (int i=1; i<1024; i++) {
		cl_entities[i].model = models;
		cl_entities[i].msgtime = cl.mtime[0];
		cl_entities[i].msg_origins[0][0] = 15;
	}
	clock_t start = clock();
	for (int i=0; i<250; i++) CALL(RelinkEntities)();
	assert(cl_numvisedicts == 1022); /* slot 9 withheld by CL_Muzzle_Apply */
	return (clock()-start)*1e6/CLOCKS_PER_SEC/250;
}

int main(void)
{
	golden = tmpfile(); assert(golden);
	for (rust=0; rust<=1; rust++) {
		events = frame_number = 0;
		entities(); registry();
		if (!rust) rewind(golden);
	}
	assert(fgetc(golden) == EOF && !ferror(golden)); fclose(golden);
	int within = 0;
	for (int i = 0; i < 3; i++) {
		double original = benchmark(0), port = benchmark(1);
		printf("%d matching observations; 1023 entities: C %.2f us, Rust %.2f us\n", events, original, port);
		within += original > 0 && port > 0 && port <= 1.25 * original;
	}
	if (within < 2) fprintf(stderr, "FAIL: relink over 1.25x C budget\n");
	return within < 2;
}
