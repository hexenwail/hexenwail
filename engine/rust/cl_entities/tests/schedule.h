/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Common inputs and observations only. Each executable has one driver:
 * the archived C in gen_fixtures.c or the engine adapter in adapter.c.
 */
#include <assert.h>
#include <inttypes.h>
#include <stddef.h>
#include <setjmp.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#include "hashindex.h"
#ifdef GLQUAKE
#include "img_load.h"
#endif

static int bench, frame_number, events;
static uint64_t digest = UINT64_C(14695981039346656037);

static void fold(const void *p, size_t len)
{
	const unsigned char *data = p;
	for (size_t i = 0; i < len; i++)
		digest = (digest ^ data[i]) * UINT64_C(1099511628211);
}

static void observe(const char *what, const void *p, size_t len)
{
	if (bench) return;
	events++;
	fold(what, strlen(what) + 1);
	fold(p, len);
}

/* Hash the whole initialized slot, replacing its one live pointer by a
 * checked byte offset plus one (zero denotes NULL). Keep the rest of the
 * bytes, including the tails that must survive a clear, as in the caller. */
static void slots(const char *what, const void *p, size_t count, size_t stride,
		  size_t field, const void *base, size_t size)
{
	const unsigned char *slot = p;
	observe(what, &count, sizeof(count));
	for (size_t i = 0; i < count; i++, slot += stride) {
		uintptr_t ref;
		memcpy(&ref, slot + field, sizeof(ref));
		if (ref) {
			ref -= (uintptr_t)base;
			assert(ref < size);
			ref++;
		}
		fold(slot, field);
		fold(&ref, sizeof(ref));
		fold(slot + field + sizeof(ref), stride - field - sizeof(ref));
	}
}

static void record(const char *kind)
{
	printf("%s %d %016" PRIx64 "\n", kind, events, digest);
	digest = UINT64_C(14695981039346656037);
}

#define SNAP(x) observe(#x, &(x), sizeof(x))
#define SLOTS(label, p, n, type, field, base) \
	slots(label, p, n, sizeof(type), offsetof(type, field), &(base), sizeof(base))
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
#ifndef TRAIL_ABORT
#define TRAIL_ABORT abort_frame
#endif
static int trail_action;
static qmodel_t models[40];
#define ACTORS(p,n) SLOTS("actors", p, n, entity_t, model, models)
#define VISIBLE(n) slots("visible", cl_visedicts, n, sizeof(entity_t *), 0, cl_entities, sizeof(cl_entities))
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
	if (!bench) { event(1000 + (int)(e-cl_entities)); ACTORS(e, 1); observe("trail start", old, sizeof(vec3_t)); }
	if (e == &cl_entities[7]) { e->origin[0] += 10; old[0] -= 2; }
	return e != &cl_entities[9];
}
void R_RemoveEfrags(entity_t *e) { event(2000 + (int)(e-cl_entities)); e->efrag = NULL; }
void R_DarkFieldParticles(entity_t *e) { event(3000 + (int)(e-cl_entities)); (void)rand(); }
#ifdef GLQUAKE
static int hw_flashes, flash_key;
void R_AliasMuzzleFlash(int i, qboolean one_shot)
{
	if (!one_shot) {
		event(4000+i);
		return;
	}
	/* The first event must arrive before the keyed light resets. */
	assert(i == flash_key);
	if (!hw_flashes)
		assert(cl_dlights[7].decay == 10);
	hw_flashes++;
}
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
		if (trail_action == 1) longjmp(TRAIL_ABORT, 1);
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
	printf("frame %d %.17g %.17g %.17g %d %d %d %d ", frame_number,
		cl.time, cl.mtime[0], cl.mtime[1], cl_nolerp.integer, cls.timedemo, hw, intro_playing);
	CL_RelinkEntities();
	printf("%.17g %.17g %.9g %.9g %.9g %d ", cl.time, cl.mtime[1],
		cl.velocity[0], cl.viewangles[1], cl.viewangles[2], cl_numvisedicts);
	if (cl.num_entities == 36) {
		/* Keep step interpolation readable and directly replayable in Rust. */
		const entity_t *e = &cl_entities[6];
		printf("%.9g %.9g %.9g %.9g %.9g %d ", e->origin[0], e->origin[1],
			e->origin[2], e->angles[0], e->angles[1], e->lerpflags);
	}
	SNAP(cl.time); SNAP(cl.mtime); SNAP(cl.velocity); SNAP(cl.viewangles);
	ACTORS(cl_entities, cl.num_entities);
	SNAP(cl_numvisedicts);
	VISIBLE(cl_numvisedicts);
	SNAP(cl_dlights);
	CL_VisEdictsForRender();
	for (int j = 0; j < 6; j++) {
		cl_numvisedicts += 9;
		CL_VisEdictsForRender(); SNAP(cl_numvisedicts);
	}
	cl_numvisedicts = 1;
	CL_VisEdictsForRender(); SNAP(cl_numvisedicts);
	record("trace");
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
	CL_ClearState();
	SLOTS("client", &cl, 1, client_state_t, free_efrags, cl_efrags);
	SNAP(cls.message);
	SLOTS("efrags", cl_efrags, MAX_EFRAGS, efrag_t, entnext, cl_efrags);
	SNAP(cl_static_entities); SNAP(cl_lightstyle);
	SNAP(cl_entities[0]); SNAP(cl_entities[MAX_EDICTS-1]); SNAP(cl_dlights);
	printf("clear %d %d %d %d %d %d ", cl.current_frame, cl.current_sequence,
		cl.reference_frame, cl.last_frame, cl.last_sequence, cl.need_build);
	record("pools");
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
	host_frametime = .3; CL_DecayLights(); SNAP(cl_dlights);
	printf("decay %.9g %.9g", cl_dlights[0].radius, cl_dlights[1].radius);
	/* The full-pool test overwrites X only. Preserve the off-axis owners
	 * left by the last frame; their distance can break a victim tie. */
	for (int i = 0; i < MAX_DLIGHTS; i++) {
		const float *org = cl_dlights[i].origin;
		if (org[1] || org[2]) printf(" %d %.9g %.9g", i, org[1], org[2]);
	}
	putchar(' ');
	record("lights");
	for (int n = 0; n < 7; n++) {
		int key = (int[]){4,4,5,0,-1,1024,6}[n];
		cl_entities[4].origin[0] = n == 0 ? 900 : 32;
		if (n == 2) for (int i=0; i<MAX_DLIGHTS; i++) cl_dlights[i].origin[0] = 30;
		if (n == 6) cl_dlights[2].die = 0;
		dlight_t *d = CL_AllocDlight(key);
		d->radius = 100; d->die = 3; SNAP(*d); SNAP(cl_dlights);
		int slot = -1;
		for (int i = 0; i < MAX_DLIGHTS; i++)
			if (d == &cl_dlights[i]) slot = i;
		printf("alloc %d %d ", key, slot);
		record("lights");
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
		CL_RelinkEntities();
		assert(0 && "expected the trail to abort the frame");
	}
	ACTORS(actor, 1); SNAP(cl_numvisedicts); SNAP(cl_dlights);
	record("abort");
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
	CL_RelinkEntities();
	bench = 0;
	assert(cl_numvisedicts == MAX_VISEDICTS && !cl_entities[cl.num_entities-1].forcelink);
	VISIBLE(MAX_VISEDICTS);
	record("capacity");
}

#define MAX_MOD_KNOWN 2048
static qmodel_t mod_known[MAX_MOD_KNOWN];
static int mod_numknown, load_failure;
static hashindex_t hash_mod;
static int cache_data;
#define MODELS(p,n) SLOTS("models", p, n, qmodel_t, cache.data, cache_data)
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
static void cache_event(cache_user_t *c, int code)
{
	event(code);
	if (!bench) slots("cache", &c, 1, sizeof(c), 0, mod_known, sizeof(mod_known));
}
void *Cache_Check(cache_user_t *c) { cache_event(c, 6006); return c->data; }
void Cache_Free(cache_user_t *c) { cache_event(c, 6007); c->data = NULL; }
#ifndef ORIGINAL
#include "cl_model_registry.h"
#elif defined(GLQUAKE)
#include "gl_model.c"
#else
#include "model.c"
#endif

static const char *failure;
void Sys_Error(const char *fmt, ...)
{
	char error[256]; va_list ap;
	va_start(ap, fmt); vsnprintf(error, sizeof(error), fmt, ap); va_end(ap);
	if (!failure || !strstr(error, failure)) { fprintf(stderr, "unexpected error: %s\n", error); abort(); }
	assert(dprintf(STDOUT_FILENO, "fatal %s\n", error) > 0);
	_exit(81);
}
static void fails(const char *reason, int which)
{
	assert(fflush(stdout) == 0);
	pid_t child = fork(); int status;
	assert(child >= 0);
	if (!child) {
		bench = 1; failure = reason;
		if (which == 0) Mod_FindName("");
		if (which == 1) Mod_FindName("overflow");
		if (which == 2) { load_failure = 1; Mod_Extradata(&mod_known[0]); }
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
	assert(!Mod_FindExisting(""));
	Hash_Allocate(&hash_mod, MAX_MOD_KNOWN);
	fails("caching failed", 2);
	for (int i=0; i<MAX_MOD_KNOWN*2; i++) {
		snprintf(name, sizeof(name), "missing-%d", i);
		assert(!Mod_FindExisting(name));
	}
	assert(!mod_numknown);
	qmodel_t *alias = Mod_FindName("models/Torch.mdl");
	assert(alias == Mod_FindName(alias->name));
	assert(alias == Mod_FindExisting(alias->name));
	assert(!Mod_FindExisting("models/torch.mdl"));
	alias->type = mod_alias; alias->needload = NL_PRESENT;
	alias->flags = EF_GIB; alias->ex_flags = XF_TORCH_GLOW; alias->glow_settings[9] = 55;
	Mod_SaveAliasModelDefaults(alias);
	alias->flags = EF_HOLEY; alias->ex_flags = XF_NO_DLIGHT; alias->glow_settings[9] = 0;
	Mod_RestoreAliasModelDefaults(); MODELS(alias, 1);
#ifdef GLQUAKE
	stream = 1; flush_textures = false; gl_purge_maptex.integer = mod_mapdirs = 0;
#endif
	assert(Mod_Extradata(alias) == &cache_data); MODELS(alias, 1);
	assert(Mod_Extradata(alias) == &cache_data);
	Mod_TouchModel(alias->name);
	alias->flags ^= EF_HOLEY;
	Mod_RestoreAliasModelDefaults(); MODELS(alias, 1);
	record("defaults");
	qmodel_t *sprite = Mod_FindName("s.spr");
	sprite->type = mod_sprite; sprite->cache.data = &cache_data; sprite->is_placeholder = true;
	qmodel_t *other = Mod_FindName("other");
	other->type = mod_alias; other->cache.data = &cache_data; other->needload = NL_PRESENT;
#ifdef GLQUAKE
	other->cache_is_hunk = true;
	Mod_TouchModel(other->name);
	assert(Mod_Extradata(other) == &cache_data);
	Mod_InvalidateAliasModels(); MODELS(other, 1);
	other->cache_is_hunk = true; other->cache.data = &cache_data;
	alias->pending_skins = (void *)&cache_data;
#endif
	Mod_ClearAll();
	MODELS(mod_known, 3);
	qmodel_t *known = Mod_FindExisting("s.spr");
	slots("known", &known, 1, sizeof(known), 0, mod_known, sizeof(mod_known));
	record("map");
#ifdef GLQUAKE
	for (int i = 0; i < 4; i++) {
		alias->cache.data = &cache_data; alias->needload = NL_PRESENT;
		flush_textures = i > 0; gl_purge_maptex.integer = i == 2;
		mod_mapdirs = i == 3 ? IMG_MAP_MODELS : 0;
		Mod_ClearAll(); MODELS(alias, 1);
		record("purge");
	}
#endif
	memset(name, 'a', sizeof(name)-1); name[sizeof(name)-1] = 0;
	known = Mod_FindName(name); MODELS(known, 1);
	printf("truncate %zu %zu\n", strlen(name), strlen(known->name));
	while (mod_numknown < MAX_MOD_KNOWN) {
		snprintf(name, sizeof(name), "slot-%d", mod_numknown);
		known = Mod_FindName(name);
		assert(known == Mod_FindExisting(name));
	}
	known = Mod_FindName("recycled");
	slots("known", &known, 1, sizeof(known), 0, mod_known, sizeof(mod_known));
	MODELS(known, 1);
	printf("recycle %td %d %d\n", known - mod_known, known->needload, known->is_placeholder);
	assert(!known->is_placeholder);
	for (int i=0; i<mod_numknown; i++) mod_known[i].needload = NL_PRESENT;
	fails("mod_numknown == MAX_MOD_KNOWN", 1);
	SNAP(mod_numknown); MODELS(mod_known, mod_numknown);
	observe("buckets",hash_mod.hash,MAX_MOD_KNOWN*sizeof(int));
	observe("chains",hash_mod.indexChain,MAX_MOD_KNOWN*sizeof(int));
	record("registry");
	Hash_Free(&hash_mod);
}

static double benchmark(void)
{
	/* Same state as the end of the relink sweep, without timing setup. */
	bench = 1;
	cl.time = cl.mtime[0] = 2;
	cl.mtime[1] = 1.98;
	cl.maxclients = 4; cl.viewentity = 1;
	mode = QEX_MODE_PLAYER;
	cls.demoplayback = true;
	r_lerpmove.integer = chase_active.integer = 1;
	gl_extra_dynamic_lights.integer = gl_torch_dlight.integer = gl_missile_glows.integer = 1;
	r_dynamic.integer = gl_coloredlight.integer = r_dlight_profiles.integer = 1;
	gl_flashintensity.value = .75f;
	memset(models, 0, sizeof(models));
	memset(cl_entities, 0, 1024 * sizeof(*cl_entities));
	cl.num_entities = 1024;
	for (int i=1; i<1024; i++) {
		cl_entities[i].model = models;
		cl_entities[i].msgtime = cl.mtime[0];
		cl_entities[i].msg_origins[0][0] = 15;
	}
	clock_t start = clock();
	for (int i=0; i<250; i++) CL_RelinkEntities();
	assert(cl_numvisedicts == 1022); /* slot 9 withheld by CL_Muzzle_Apply */
	return (clock()-start)*1e6/CLOCKS_PER_SEC/250;
}

#ifndef ORIGINAL
#include "cl_hw_entities.h"
sizebuf_t net_message;
static hwcl_entity_state_t players[HWCL_MAX_CLIENTS], packets[HWCL_MAX_ENTITIES];

static void flash_packet(int number, int length, int accepted)
{
	static byte wire[3];
	wire[0] = (byte)number;
	wire[1] = (byte)((unsigned)number >> 8);
	wire[2] = svc_nop;
	net_message.data = wire;
	net_message.cursize = length;
	MSG_BeginReading();
#ifdef GLQUAKE
	int before = hw_flashes;
	flash_key = number;
#endif
	HWCL_ParseMuzzleFlash(players, packets);
#ifdef GLQUAKE
	assert(hw_flashes == before + accepted);
#else
	(void)accepted;
#endif
	if (length == 3)
		assert(MSG_ReadByte() == svc_nop && !msg_badread);
	else
		assert(msg_badread);
}

static void hw_muzzle_light(void)
{
	const vec3_t origin = {13, -2, 40};
	vec3_t angles = {-53.125f, 231.75f, 17}, forward, right, up;
	const float tint[] = {0.2f, 0.1f, 0.05f, 0.7f};
	cl.time = 12.5;
	cl.viewentity = 31;
	cl.num_entities = 33;
	VectorCopy(angles, cl.viewangles);
	VectorClear(cl_entities[31].angles);
	memset(cl_dlights, 0, sizeof(cl_dlights));
	dlight_t *light = &cl_dlights[7];
	light->key = 31;
	light->die = 15;
	light->decay = 10;
	vec3_t expected;
	AngleVectors(angles, forward, right, up);
	VectorMA(origin, 18, forward, expected);
	srand(73);
	int radius = 200 + (rand() & 31);
	int next = rand();
	srand(73);
	players[30].active = players[31].active = true;
	VectorCopy(origin, players[30].origin);
	VectorCopy(origin, players[31].origin);
	flash_packet(31, 3, 1);
	assert(light->key == 31 && light->radius == radius && rand() == next);
	assert(light->minlight == 32 && light->die == 12.6f && !light->decay);
	assert(!memcmp(light->origin, expected, sizeof(expected)));
	assert(!memcmp(light->color, tint, sizeof(tint)));

	/* A full pool rejects the distant owner even for a nearby packet
	 * origin. Once a slot expires, use the remote pose, not viewangles. */
	VectorClear(r_origin);
	VectorClear(cl_entities[32].angles);
	VectorClear(cl_entities[32].origin);
	cl_entities[32].origin[0] = 900;
	for (int i = 0; i < MAX_DLIGHTS; ++i) {
		cl_dlights[i].die = 15;
		cl_dlights[i].origin[0] = 1500;
	}
	srand(73);
	flash_packet(32, 3, 1);
	assert(rand() == next);
	for (int i = 0; i < MAX_DLIGHTS; ++i)
		assert(cl_dlights[i].key != 32);
	cl_dlights[3].die = 0;
	flash_packet(32, 3, 1);
	light = &cl_dlights[3];
	assert(light->key == 32 && light->origin[0] == origin[0] + 18);
	assert(light->origin[1] == origin[1] && light->origin[2] == origin[2]);

	/* Inactive player 2 shadows active packet slot 2. Rejections must
	 * neither allocate a light nor consume a jitter draw. */
	memset(cl_dlights, 0, sizeof(cl_dlights));
	packets[0].active = packets[2].active = true;
	players[0].active = true;
	const int rejected[] = {-1, 0, 2, 34, HWCL_MAX_ENTITIES};
	srand(73);
	for (unsigned i = 0; i < sizeof(rejected)/sizeof(*rejected); ++i)
		flash_packet(rejected[i], 3, 0);
	flash_packet(1, 0, 0);
	flash_packet(1, 1, 0);
	assert(200 + (rand() & 31) == radius && rand() == next);
	for (int i = 0; i < MAX_DLIGHTS; ++i)
		assert(!cl_dlights[i].radius);

	const int slots[] = {1, 33, HWCL_MAX_ENTITIES - 1};
	for (int i = 0; i < 3; ++i) {
		int slot = slots[i];
		hwcl_entity_state_t *state = slot == 1 ? &players[0] : &packets[slot];
		state->active = true;
		state->origin[0] = slot;
		VectorClear(cl_entities[slot].angles);
		flash_packet(slot, 3, 1);
		assert(cl_dlights[i].key == slot && cl_dlights[i].origin[0] == slot + 18);
	}
}
#endif

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--benchmark"))
		printf("%.9g\n", benchmark());
	else {
		assert(argc == 1);
		entities();
		registry();
#ifndef ORIGINAL
		hw_muzzle_light();
#endif
	}
	return 0;
}
