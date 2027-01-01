/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Record the cursor at callback entry, not just after a packet: ordering
 * and partial updates are observable. The protocol, mixer and music tests
 * supply some of these interfaces themselves. */
/* These clients link the real playback archive. Keep the parser's other
 * audio sinks local to the fixture, without overriding engine symbols. */
#if defined(TEST_WIRE) || defined(TEST_BASELINE) || defined(TEST_MUSIC)
// The playback archive also owns the production hunk. Keep parser allocations
// in this fixture, where their size and ordering are observable.
#define Hunk_AllocName Record_AllocName
#define Hunk_Check Record_HunkCheck
#define S_TouchSound Record_TouchSound
#define S_PrecacheSound Record_PrecacheSound
#define S_BeginPrecaching Record_BeginPrecaching
#define S_ClearPrecache Record_ClearPrecache
#define S_EndPrecaching Record_EndPrecaching
#define S_StaticSound Record_StaticSound
#ifdef TEST_BASELINE
#define S_LocalSound Record_LocalSound
#endif
#ifndef TEST_BASELINE
#define S_StartSound Record_StartSound
#define S_StopSound Record_StopSound
#define S_UpdateSoundPos Record_UpdateSoundPos
#endif
#ifndef TEST_MUSIC
#define BGM_PlayMapMusic Record_PlayMapMusic
#define BGM_Pause Record_MusicPause
#define BGM_Resume Record_MusicResume
#endif
#endif
#include "quakedef.h"
#include "game_rules.h"
#include "cl_muzzle.h"
#include "bgmusic.h"
#include <assert.h>
#include <setjmp.h>
#include <strings.h>

/* Standalone packet replays own the level, entity pools and cvars. */
extern cvar_t precache;
void Replay_PlayMapMusic(const char *name, byte track, qboolean loop)
{
	BGM_PlayMapMusic(name, track, loop);
}
#ifdef GLQUAKE
#define PARSE_GL 1
#else
#define PARSE_GL 0
#endif
#include "fields.h"
const parse_fields_t H2_ParseFields = {
	&svs.js_protocol19, &cl_shownet.integer, &r_lerpmove.integer, &cls.demoplayback,
	&cls.demoseeking, &cls.signon, &cls.demorecording, &cls.forcetrack, &bgmtype.string, &sv.active, &precache.integer, PARSE_GL,
	&cl_lightstyle,
	cl.stats, &cl.viewangles, cl.mvelocity, &cl.velocity, &cl.punchangle, &cl.punchtime, &cl.time, cl.mtime,
	&cl.viewheight, &cl.crouch, &cl.idealpitch, &cl.idealroll,
	&cl.onground, &cl.inwater, &cl.paused, &cl.viewentity, &cl.viewent.drawflags,
	&cl.viewent.colorshade, &cl.cdtrack, &cl.looptrack, cl.midi_name, cl.mod_name, cl.levelname, cl.mapname,
	&cl.maxclients, &cl.gametype, &cl.num_entities, &cl.num_statics,
	cl.model_precache, &cl.worldmodel, cl.sound_precache, &cl.scores, &cl.ex_items, &cl.num_ex_items,
	cl.ex_inventory, &cl.next_page_id, cl.puzzle_pieces, &cl.info_mask, &cl.info_mask2,
	&cl.v.cameramode, {
		&cl.v.health, &cl.v.level, &cl.v.intelligence, &cl.v.wisdom,
		&cl.v.strength, &cl.v.dexterity, &cl.v.weapon, &cl.v.bluemana,
		&cl.v.greenmana, &cl.v.experience, &cl.v.cnt_torch, &cl.v.cnt_h_boost,
		&cl.v.cnt_sh_boost, &cl.v.cnt_mana_boost, &cl.v.cnt_teleport, &cl.v.cnt_tome,
		&cl.v.cnt_summon, &cl.v.cnt_invisibility, &cl.v.cnt_glyph, &cl.v.cnt_haste,
		&cl.v.cnt_blast, &cl.v.cnt_polymorph, &cl.v.cnt_flight, &cl.v.cnt_cubeofforce,
		&cl.v.cnt_invincibility, &cl.v.artifact_active, &cl.v.artifact_low, &cl.v.movetype,
		NULL, &cl.v.hasted, &cl.v.inventory, &cl.v.rings_active,
		&cl.v.rings_low, &cl.v.armor_amulet, &cl.v.armor_bracer, &cl.v.armor_breastplate,
		&cl.v.armor_helmet, &cl.v.ring_flight, &cl.v.ring_water, &cl.v.ring_turning,
		&cl.v.ring_regeneration, &cl.v.haste_time, &cl.v.tome_time, &cl.v.max_health,
		&cl.v.max_mana, &cl.v.flags,
	},
	&cl.current_frame, &cl.last_frame, &cl.reference_frame,
	&cl.current_sequence, &cl.last_sequence, &cl.need_build,
	cl.frames, cl.RemoveList, &cl.NumToRemove,
	cl_entities, cl_static_entities, sizeof(entity_t), {
	offsetof(entity_t, baseline), offsetof(entity_t, forcelink), offsetof(entity_t, msgtime),
	offsetof(entity_t, msg_origins), offsetof(entity_t, msg_angles), offsetof(entity_t, origin),
	offsetof(entity_t, angles), offsetof(entity_t, model), offsetof(entity_t, frame),
	offsetof(entity_t, syncbase), offsetof(entity_t, colormap), offsetof(entity_t, sourcecolormap),
	offsetof(entity_t, colorshade), offsetof(entity_t, effects), offsetof(entity_t, skinnum),
	offsetof(entity_t, scale), offsetof(entity_t, drawflags), offsetof(entity_t, abslight),
	offsetof(entity_t, alpha), offsetof(entity_t, movelerptime), offsetof(entity_t, movethinktime),
	offsetof(entity_t, lerpflags), offsetof(entity_t, lerpfinish),
	}
};

#ifdef TRACE_PARSER
unsigned long long trace_hash;
unsigned trace_events;
#endif

static void event(const char *name, const char *fmt, ...)
{
#ifdef TRACE_PARSER
	char text[8192];
	va_list ap;
	int n = snprintf(text, sizeof(text), "%d/%d %s ", msg_readcount, msg_badread, name);
	assert(n >= 0 && n < (int)sizeof(text));
	va_start(ap, fmt);
	int len = vsnprintf(text + n, sizeof(text) - n, fmt, ap);
	va_end(ap);
	assert(len >= 0 && len < (int)sizeof(text) - n);
	text[n + len] = '\n';
	for (int i = 0; i <= n + len; i++)
		trace_hash = (trace_hash ^ (byte)text[i]) * 1099511628211ULL;
	trace_events++;
#else
	(void) name; (void) fmt;
#endif
}
#ifndef TEST_BASELINE
int Host_TryPacketPrint(const char *text)
{
	Con_Printf("%s", text);
	return 0;
}
#endif
#define EV(...) event(__func__, __VA_ARGS__)
#define RECORD(name) void name(void) { EV("%d:%d", cls.signon, current_loading_size); }

#if !defined(TEST_WIRE) && !defined(TEST_BASELINE)
client_state_t cl;
server_static_t svs;
viddef_t vid;
sizebuf_t net_message;
#ifndef TEST_MUSIC
void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	char line[4096];
	va_start(ap, fmt); vsnprintf(line, sizeof(line), fmt, ap); va_end(ap);
	EV("%u %s", flags, line);
}
#endif
#endif

jmp_buf parse_abort;
#ifdef FROZEN_PARSER
#define action_abort parse_abort
#else
void Replay_S_ClearPrecache(void) { S_ClearPrecache(); }
void Replay_S_BeginPrecaching(void) { S_BeginPrecaching(); }
void Replay_S_EndPrecaching(void) { S_EndPrecaching(); }
static jmp_buf action_abort;
extern int CL_TryParseServerMessage(void);
#define REPLAY_CALL(call) do { \
    switch (setjmp(action_abort)) { \
    case 0: call; return 0; \
    case 1: return 1; \
    case 2: return 2; \
    case 3: return 3; \
    default: abort(); \
    } \
} while (0)
#ifdef TEST_BASELINE
int Host_TryPacketPrint(const char *text) { REPLAY_CALL(Con_Printf("%s", text)); }
#endif
int Cmd_TryInvoke(xcommand_t callback) { REPLAY_CALL(callback()); }
int Host_TryText(void (*callback)(const char *), const char *text) { REPLAY_CALL(callback(text)); }
int Host_TryIndex(void (*callback)(int), int index) { REPLAY_CALL(callback(index)); }
int Host_TryAddEfrags(entity_t *e) { REPLAY_CALL(R_AddEfrags(e)); }
int Host_TryLoadModel(const char *s, qmodel_t **out) { REPLAY_CALL(*out = Mod_ForName(s, false)); }
int Host_TryFindModel(const char *s, qmodel_t **out) { REPLAY_CALL(*out = Mod_FindName(s)); }
#define HOST_CALLBACK REPLAY_CALL
#include "cl_effect_boundary.inc"
#include "cl_packet_boundary.inc"
void Replay_MusicPause(void) { BGM_Pause(); }
void Replay_MusicResume(void) { BGM_Resume(); }
void Replay_HunkCheck(void) { Hunk_Check(); }
#undef HOST_CALLBACK
#undef REPLAY_CALL
void Replay_S_TouchSound(const char *s) { S_TouchSound(s); }
int Host_PacketError(int kind, const char *message)
{
	if (setjmp(action_abort)) return kind;
	if (kind == 2) Sys_Error("%s", message);
	if (kind == 3) Host_EndGame("%s", message);
	Host_Error("%s", message);
}
void CL_ParseServerMessage(void)
{
	int failure_code = CL_TryParseServerMessage();
	if (failure_code) longjmp(parse_abort, failure_code);
}
#endif
char failure[512];
#define ABORT(name, code) void name(const char *fmt, ...) { \
	va_list ap; va_start(ap, fmt); vsnprintf(failure, sizeof(failure), fmt, ap); va_end(ap); \
	EV("%s", failure); longjmp(action_abort, code); }
#ifndef TEST_WIRE
ABORT(Host_Error, 1)
#endif
#ifndef TEST_WIRE
ABORT(Sys_Error, 2)
#endif
ABORT(Host_EndGame, 3)

#ifndef TEST_WIRE
server_t sv;
client_static_t cls;
entity_t cl_entities[MAX_EDICTS];
cvar_t cl_shownet, r_lerpmove;
unsigned short pr_crc;
qboolean intro_playing;
byte globalcolormap[VID_GRADES * 256];
double realtime;
static scoreboard_t scoreboard[MAX_CLIENTS];
static ex_item_t items[MAX_ITEMS_EX];
#ifdef TEST_BASELINE
int cancel_scores;
#endif
void *Hunk_AllocName(int n, const char *name)
{
	EV("%d %s", n, name);
#ifdef TEST_BASELINE
	if (!strcmp(name, "hw_scores")) {
		static scoreboard_t hw_scores[MAX_SCOREBOARD_SLOTS];
		assert(n == sizeof(hw_scores));
		if (cancel_scores) Host_EndGame("score allocation cancelled");
		memset(hw_scores, 0, sizeof(hw_scores));
		return hw_scores;
	}
#endif
	void *p = !strcmp(name, "scores") ? (void *)scoreboard : (void *)items;
	memset(p, 0, n);
	return p;
}
qboolean NET_IsLocalConnection(struct qsocket_s *sock) { EV("%d", !!sock); return true; }
static qboolean removed[MAX_EDICTS];
qboolean CL_Muzzle_TakeRemoved(int n) { qboolean v = removed[n]; removed[n] = false; EV("%d %d", n, v); return v; }
void CL_Muzzle_NewEntity(int n) { EV("%d", n); }
int INV_UpdateExItem(ex_inventory_page_t *page, int id, int cnt, qboolean inc)
{
	assert(page == cl.ex_inventory && !inc);
	EV("%d %d", id, cnt);
	page->item_id[id - 1] = id;
	return page->item_cnt[id - 1] = cnt;
}
#ifdef TEST_BASELINE
int view_latches, cancel_latch;
vec3_t latched_angles;
void CL_LatchFixAngle(void)
{
	view_latches++;
	VectorCopy(cl.viewangles, latched_angles);
	if (cancel_latch) Host_EndGame("fixangle cancelled");
}
#else
RECORD(CL_LatchFixAngle)
#endif
RECORD(CL_StopPlayback)
RECORD(CL_SignonReply)
#endif
void CL_Muzzle_Removed(int n)
{
#ifndef TEST_WIRE
	removed[n] = true;
#endif
	EV("%d", n);
}

#ifndef TEST_BASELINE
entity_t cl_static_entities[MAX_STATIC_ENTITIES];
int host_string_count = 2;
const char *Host_GetString(int index) { EV("%d", index); return index ? "second" : "first"; }
void SCR_SetPlaqueMessage(const char *s) { EV("%s", s); }
void R_AddEfrags(entity_t *e) { EV("%ld %d", (long)(e - cl_static_entities), e->frame); }
#define V(v) (v)[0],(v)[1],(v)[2]
void S_StartSound(int e, int c, sfx_t *s, vec3_t p, float vol, float att)
{ EV("%d %d %d %a %a %a %a %a", e, c, !!s, V(p), vol, att); }
void S_StaticSound(sfx_t *s, vec3_t p, float vol, float att) { EV("%d %a %a %a %a %a", !!s, V(p), vol, att); }
void S_StopSound(int e, int c) { EV("%d %d", e, c); }
void S_UpdateSoundPos(int e, int c, vec3_t p) { EV("%d %d %a %a %a", e, c, V(p)); }
void R_RunParticleEffect(vec3_t p, vec3_t v, int c, int n) { EV("%a %a %a %a %a %a %d %d", V(p), V(v), c, n); }
void R_RunParticleEffect2(vec3_t p, vec3_t a, vec3_t b, int c, ptype_t t, int n)
{ EV("%a %a %a %a %a %a %a %a %a %d %d %d", V(p), V(a), V(b), c, t, n); }
void R_RunParticleEffect3(vec3_t p, vec3_t a, int c, ptype_t t, int n)
{ EV("%a %a %a %a %a %a %d %d %d", V(p), V(a), c, t, n); }
void R_RunParticleEffect4(vec3_t p, float r, int c, ptype_t t, int n)
{ EV("%a %a %a %a %d %d %d", V(p), r, c, t, n); }
void R_ColoredParticleExplosion(vec3_t p, int c, int r, int n) { EV("%a %a %a %d %d %d", V(p), c, r, n); }
void R_RainEffect(vec3_t p, vec3_t s, int x, int y, int z, int c, int n)
{ EV("%a %a %a %a %a %a %d %d %d %d %d", V(p), V(s), x, y, z, c, n); }
#endif

int sv_kingofhill, total_loading_size, current_loading_size, loading_stage;
qboolean menu_disabled_mouse;
vec3_t v_punchangles[2];
lightstyle_t cl_lightstyle[MAX_LIGHTSTYLES];
#if !defined(TEST_WIRE) && !defined(TEST_BASELINE) && !defined(TEST_MUSIC)
cvar_t precache, bgmtype;
#endif
const game_class_t game_classes[MAX_PLAYER_CLASS] = {
	{.model="player.mdl"}, {.model="crusader.mdl"}, {.model="necro.mdl"},
	{.model="assassin.mdl"}, {.model="missing"}
};
qboolean Game_ClassAvailable(int n) { EV("%d", n); return n == 1; }
qboolean Game_HasPortals(void) { EV("%d", cl_protocol); return cl_protocol >= 19; }
int quake_mode, poll_result;
int FS_QuakeMode(void) { EV("%d", quake_mode); return quake_mode; }
#ifdef GLQUAKE
void R_TranslatePlayerSkin(int slot) { EV("%d %d %d", slot, cl_entities[slot+1].frame, cl_entities[slot+1].lerpflags); }
#else
const int color_offsets[MAX_PLAYER_CLASS] = {0};
static byte translations[4096];
byte *playerTranslation = translations;
#endif
int q_strcasecmp(const char *a, const char *b) { return strcasecmp(a, b); }
int q_snprintf(char *s, size_t n, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt); int result = vsnprintf(s, n, fmt, ap); va_end(ap);
	return result;
}
char *va(const char *fmt, ...)
{
	static char s[256];
	va_list ap;
	va_start(ap, fmt); vsnprintf(s, sizeof(s), fmt, ap); va_end(ap);
	return s;
}
void CL_ClearState(void)
{
	EV("%d", cl_protocol);
	memset(&cl, 0, sizeof(cl));
	memset(cl_entities, 0, sizeof(cl_entities));
}
void COM_FileBase(const char *s, char *dest, size_t size) { EV("%s", s); q_strlcpy(dest, s, size); }
void Mod_TouchModel(const char *s) { EV("%s", s); }
void S_TouchSound(const char *s) { EV("%s", s); }
qmodel_t *Mod_FindName(const char *s)
{
	static qmodel_t models[3];
	EV("%s", s);
	if (!strcmp(s, "missing")) return NULL;
	int i = !strncmp(s, "maps/", 5) ? 0 : !strcmp(s, "player.mdl") ? 1 : 2;
	q_strlcpy(models[i].name, s, sizeof(models[i].name));
	models[i].path_id = i;
	return &models[i];
}
#ifdef TEST_BASELINE
const char *cancel_precache;
int sound_finishes;
#endif
qmodel_t *Mod_ForName(const char *s, qboolean crash)
{
	EV("%s %d", s, crash);
#ifdef TEST_BASELINE
	if (cancel_precache && !strcmp(cancel_precache, s)) Host_EndGame("precache cancelled");
#endif
	return Mod_FindName(s);
}
sfx_t *S_PrecacheSound(const char *s)
{
	static sfx_t sample;
	EV("%s", s);
#ifdef TEST_BASELINE
	if (cancel_precache && !strcmp(cancel_precache, s)) Host_EndGame("precache cancelled");
#endif
	return &sample;
}
#ifdef TEST_BASELINE
const char *cancel_loading_status;
char retry_notice[112];
void SCR_SetLoadingRetry(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt); vsnprintf(retry_notice, sizeof(retry_notice), fmt, ap); va_end(ap);
	if (cancel_loading_status && !strcmp(retry_notice, cancel_loading_status)) Host_EndGame("retry cancelled");
}
#endif
void SCR_SetLoadingStatus(const char *fmt, ...)
{
	char text[256]; va_list ap;
	va_start(ap, fmt); vsnprintf(text, sizeof(text), fmt, ap); va_end(ap);
#ifdef TEST_BASELINE
	if (cancel_loading_status && !strcmp(text, cancel_loading_status)) Host_EndGame("loading cancelled");
#endif
	EV("%s %d %d", text, total_loading_size, loading_stage);
}
void Con_ResetReport(con_report_t category) { EV("%d", category); }
int CL_GetMessage(void) { int result = poll_result; poll_result = 0; EV("%d", result); return result; }
double Sys_DoubleTime(void) { EV("%a", realtime); return realtime; }
#ifndef TEST_WIRE
int NET_SendMessage(struct qsocket_s *s, sizebuf_t *b) { EV("%d %d %d", !!s, b->cursize, b->data[0]); return 1; }
#endif
void Cbuf_AddText(const char *s) { EV("%s", s); }
#ifndef TEST_BASELINE
void SCR_CenterPrint(const char *s) { EV("%s", s); }
#endif
void CL_SetupIntermission(int n) { EV("%d", n); }
void SbarQ_StatChanged(int stat, int old, int val) { EV("%d %d %d", stat, old, val); }
void SbarQ_Finale(const char *s) { EV("%s", s); }
void SbarQ_FinaleQuakeMaps(const char *s) { EV("%s", s); }
void VID_HandlePause(qboolean pause) { EV("%d", pause); }
void Sky_LoadSkyBox(const char *s) { EV("%s", s); }
#ifndef TEST_MUSIC
void BGM_PlayMapMusic(const char *s, byte track, qboolean loop) { EV("%s %u %d", s, track, loop); }
RECORD(BGM_Pause)
RECORD(BGM_Resume)
#else
/* Bridge the virtual music filesystem fixture to the actual client. */
void music_packet(int code, int track)
{
	byte info[] = {svc_serverinfo, 19,0,0,0, 1,0, 'a',0, 'm',0, 0,0};
	byte cd[] = {svc_cdtrack, track, track};
	byte midi[] = {svc_midi_name, 'c','o','u','r','t',0};
	sv.active = true;
	if (code == svc_serverinfo) SZ_Init(&net_message, info, sizeof(info));
	else if (code == svc_cdtrack) SZ_Init(&net_message, cd, sizeof(cd));
	else SZ_Init(&net_message, midi, sizeof(midi));
	net_message.cursize = net_message.maxsize;
	if (setjmp(parse_abort)) abort();
	CL_ParseServerMessage();
	assert(msg_readcount == net_message.cursize);
}
#endif
RECORD(CDAudio_Pause)
RECORD(CDAudio_Resume)
RECORD(CL_DemoKeys_Clear)
RECORD(CL_EndEffect)
RECORD(CL_LoadInfoStrings)
RECORD(CL_LoadPuzzleStrings)
RECORD(CL_NextDemo)
RECORD(CL_ParseEffect)
RECORD(CL_ParseTEnt)
RECORD(CL_PrecacheTEntSounds)
RECORD(D_ShowLoadingSize)
RECORD(Fog_ParseServerMessage)
RECORD(GL_PostProcess_ResetWaterwarpPreview)
RECORD(Host_LoadStrings)
RECORD(Hunk_Check)
RECORD(IN_ActivateMouse)
#ifdef TEST_BASELINE
int world_builds, cancel_world;
void R_NewMap(void)
{
	assert(cl.worldmodel && cl.worldmodel == cl.model_precache[1]);
	assert(cl_entities[0].model == cl.worldmodel);
	/* Replay COM_FileBase copies the supplied path verbatim. */
	assert(!strcmp(cl.mapname, cl.worldmodel->name));
	world_builds++;
	if (cancel_world) Host_EndGame("world build cancelled");
}
#else
RECORD(R_NewMap)
#endif
#ifndef TEST_BASELINE
RECORD(SB_InvChanged)
#endif
RECORD(SCR_BeginLoadingPlaque)
RECORD(SCR_LoadingTick)
RECORD(S_BeginPrecaching)
RECORD(S_ClearPrecache)
#ifdef TEST_BASELINE
void S_EndPrecaching(void) { sound_finishes++; }
#else
RECORD(S_EndPrecaching)
#endif
RECORD(SbarQ_Intermission)
#ifndef TEST_BASELINE
RECORD(Sbar_Changed)
#endif
#ifndef TEST_BASELINE
RECORD(V_ParseDamage)
#endif
