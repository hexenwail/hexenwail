/* SPDX-License-Identifier: GPL-2.0-or-later
 * Exercise pr_edict.c's actual load loop with three parsed class names.
 * A failure belongs to the current program: no next allocation, map hook
 * or HW signon flush, and no change to the failing self. */
#include "quakedef.h"
#include "vm_disposition.h"

server_t sv;
sv_globals_t sv_globals;
cvar_t coop, deathmatch;
char com_token[1024];
static edict_t entities[3];
static dfunction_t functions[4];
dfunction_t *pr_functions = functions;
static const char *const names[] = { "", "worldspawn", "monster", "item" };
static int self, parsed, executed, published, complete, fail_at;
static float qc_time;
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr, "entity walk: %s\n", #x); abort(); } } while (0)
#define SV_CURSKILL 1
#undef Host_Error
#define Host_Error(...) abort()
void CON_Printf(unsigned flags, const char *fmt, ...)
{
	REQUIRE(flags == _PRINT_DEVEL && !strcmp(fmt, "%i entities inhibited\n"));
	complete++;
}
#define ED_SinglePlayerExclusions() 0

const char *COM_Parse(const char *data)
{
	if (!*data) return NULL;
	com_token[0] = *data;
	return data + 1;
}
edict_t *EDICT_NUM(int i) { REQUIRE(i == 0); return entities; }
edict_t *ED_Alloc(void) { REQUIRE(parsed < 3); return entities + parsed; }
const char *ED_ParseEdict(const char *data, edict_t *ent)
{
	REQUIRE(ent == entities + parsed && *data == '}');
	ent->v.classname = ++parsed;
	return data + 1;
}
void ED_Print(edict_t *ent) { (void)ent; abort(); }
void ED_Free(edict_t *ent) { (void)ent; abort(); }
const char *PR_GetString(int n) { REQUIRE(n > 0 && n <= 3); return names[n]; }
static dfunction_t *ED_FindFunction(const char *name)
{
	REQUIRE(!strcmp(name, names[parsed]));
	return functions + parsed;
}
static int PR_TryExecuteProgram(func_t n, const char *name)
{
	REQUIRE(n == ++executed && n == parsed && !strcmp(name, names[n]));
	REQUIRE(self == EDICT_TO_PROG(&entities[n - 1]));
	return n == fail_at;
}
#ifdef H2W
void SV_FlushSignon(void) { REQUIRE(++published == executed); }
#else
/* Ordinary H2 map: no crossover, map census or loading display. */
static qmodel_t world;
static dprograms_t image;
dprograms_t *progs = &image;
#define pr_cross_image NULL
#define pr_qplayer_image NULL
#define pr_cross_first 0
#define qm_fixture_calls 0
static const struct { int active; } ed_qkeys = {0};
#define ED_QuakeMapLoading() (parsed = 0)
#define ED_QuakeFixturesLoading() REQUIRE(!parsed)
#define SV_EntTraceLoading() REQUIRE(!parsed)
#define SV_EntTraceBrush(ent) parsed
#define SV_EntTraceSpawned(ent, index, brush) REQUIRE((index) == published && (brush) == ++published)
#define ED_QuakeMapLoaded() REQUIRE(published == 3)
#define ED_TranslateQuakeSpawn(ent) 1
#define ED_IsSkillSelector(ent) 0
#define ED_FindField(name) NULL
#define ED_QuakePlayerSpawn(ent, func) (func)
#define ED_IsCrossSpawn(name) 0
#define ED_CrossSecret(ent) NULL
#define ED_FindCrossFunction(name) NULL
#define ED_QuakeLightning(ent) NULL
#define ED_QuakeBossSpawn(ent) NULL
#define ED_QuakePlayerWorld() abort()
#define PR_CrossPrecache() abort()
#define ED_QuakeMapSpawned(ent, name) abort()
#define ED_CrossSounds(ent, name) abort()
#define GetEdictFieldValue(ent, name) NULL
#ifndef SERVERONLY
int current_loading_size, entity_file_size;
void D_ShowLoadingSize(void) { abort(); }
#endif
#endif
#include "entities.inc"

int main(void)
{
	sv.edicts = entities;
	sv_globals.time = &qc_time;
	sv_globals.self = &self;
#ifndef H2W
	world.path_id = 1;
	sv.worldmodel = &world;
#endif
	for (fail_at = 3; fail_at >= 0; --fail_at) {
		parsed = executed = published = complete = 0;
		int status = ED_TryLoadFromFile("{}{}{}");
		REQUIRE(parsed == (fail_at ? fail_at : 3) && executed == parsed);
		REQUIRE(status == !!fail_at && complete == !fail_at && published == executed - status);
		REQUIRE(self == EDICT_TO_PROG(&entities[executed - 1]));
		if (status) VM_CheckDisposition(names[fail_at]);
	}
	puts("entity spawn cancellation and subsequent load passed");
	return 0;
}
