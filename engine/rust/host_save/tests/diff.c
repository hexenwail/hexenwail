/* SPDX-License-Identifier: GPL-2.0-or-later
 * Drive the two hosts against real, private save directories. Engine callbacks
 * log their inputs and observable state; the gate also compares every file. */
#include "quakedef.h"
#include "adapter.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <setjmp.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const save_api_t *api;
static const char *slot = "slot";
static int argc_ = 2, fail_spawn, fail_copy, fail_open, fail_write, dropped, selected = 7;
static jmp_buf recover;
static char error[1024];
cmd_source_t cmd_source = src_command;
server_t sv;
server_static_t svs;
client_t *host_client;
sv_globals_t sv_globals;
cvar_t skill, deathmatch, coop, teamplay, randomclass, sv_ce_scale, sv_ce_max_size;
int current_skill, sv_protocol = 19, host_string_count;
unsigned int info_mask, info_mask2;
static client_t players[3];
static edict_t entities[10];
static ex_inventory_page_t pages[3 * MAX_INVENTORY_EX_PAGES];
static float globals[128];
float *pr_globals = globals;
static int self, spot;
static func_t reenter = 24;
static char styles[256][64];
static int style;

int Cmd_Argc(void) { return argc_; }
const char *Cmd_Argv(int i) { assert(i == 1); return slot; }
const char *FS_GetUserdir(void) { return "data"; }
char *Sys_DateTimeString(char *buf) { return strcpy(buf, "2026-05-03 14:09:17"); }
const char *PR_GetString(int i) { return i == 7 ? "orb" : "North Gate of the Vale"; }
const char *Host_GetString(int i) { abort(); }
int PR_SetEngineString(const char *s) { printf("string %s\n", s); return 8; }
void Cvar_Set(const char *key, const char *value) { printf("reset %s %s\n", key, value); }
void Cvar_SetValue(const char *key, float value) { printf("set %s %a\n", key, value); }
void CON_Printf(unsigned int flags, const char *fmt, ...)
{
	va_list ap;
	printf("print %u ", flags);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}
void Host_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(error, sizeof(error), fmt, ap);
	va_end(ap);
	printf("fatal %s\n", error);
	longjmp(recover, 1);
}
int q_snprintf(char *s, size_t size, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(s, size, fmt, ap);
	va_end(ap);
	return n;
}
char *FS_MakePath_BUF(int base, int *err, char *s, size_t size, const char *path)
{
	assert(base == FS_USERDIR);
	int overflow = snprintf(s, size, "data/%s", path) >= (int)size;
	if (err) *err = overflow;
	return s;
}
char *FS_MakePath_VABUF(int base, int *err, char *s, size_t size, const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	return FS_MakePath_BUF(base, err, s, size, buf);
}
int Sys_mkdir(const char *path, qboolean crash)
{
	printf("mkdir %s\n", path);
	return mkdir(path, 0700) && errno != EEXIST;
}
int Sys_rmdir(const char *path) { printf("rmdir %s\n", path); return rmdir(path); }
int Sys_unlink(const char *path) { printf("unlink %s\n", path); return unlink(path); }
FILE *Sys_fopen(const char *path, const char *mode)
{
	printf("open %s %s\n", path, mode);
	int kind = strstr(path, "/info.dat") ? 2 : 1;
	if (fail_open == kind && !strcmp(mode, "w")) return NULL;
	if (fail_write == kind && !strcmp(mode, "w")) {
		FILE *f = fopen("/dev/full", "w");
		assert(f);
		setbuf(f, NULL);
		return f;
	}
	return fopen(path, mode);
}
const char *Sys_FindNextFile(fsfind_t *ctx)
{
	struct dirent *e;
	while (ctx->priv && (e = readdir(ctx->priv))) {
		size_t n = strlen(e->d_name);
		if (n >= 4 && !strcmp(e->d_name+n-4, ".gip")) return e->d_name;
	}
	return NULL;
}
const char *Sys_FindFirstFile(fsfind_t *ctx, const char *path, const char *pattern)
{
	assert(!strcmp(pattern, "*.gip"));
	ctx->priv = opendir(path);
	return Sys_FindNextFile(ctx);
}
void Sys_FindClose(fsfind_t *ctx) { if (ctx->priv) closedir(ctx->priv); }
int Host_CopyFiles(const char *from, const char *pat, const char *to)
{
	fsfind_t ctx;
	printf("copy %s %s %s\n", from, pat, to);
	if (fail_copy) return 1;
	for (const char *n = Sys_FindFirstFile(&ctx, from, pat); n; n = Sys_FindNextFile(&ctx)) {
		char a[512], b[512];
		snprintf(a, sizeof(a), "%s/%s", from, n);
		snprintf(b, sizeof(b), "%s/%s", to, n);
		FILE *in = fopen(a, "r"), *out = fopen(b, "w");
		assert(in && out);
		int c;
		while ((c = fgetc(in)) != EOF) fputc(c, out);
		assert(!ferror(in) && !ferror(out));
		fclose(in);
		fclose(out);
	}
	Sys_FindClose(&ctx);
	return 0;
}
char *Hunk_Strdup(const char *s, const char *name)
{
	assert(!strcmp(name, "lightstyles") && style < 256 && strlen(s) < 64);
	return strcpy(styles[style++], s);
}
void SV_SpawnServer(const char *name, const char *start)
{
	printf("spawn %s %s max=%d masks=%u,%u artifact=%d skill=%d\n", name, start ? start : "-",
	       svs.maxclients, info_mask, info_mask2, selected, current_skill);
	sv.active = !fail_spawn;
	style = 0;
	sv.num_edicts = 2;
	strcpy(sv.startspot, start ? start : "");
	memset(pages, 0, sizeof(pages));
	memset(entities, 0, sizeof(entities));
}
edict_t *EDICT_NUM(int n)
{
	assert(n >= 0 && n < 10);
	return entities+n;
}
void ED_WriteGlobals(FILE *f) { fputs("{\n\"time\" \"99\"\n}\n", f); }
void ED_Write(FILE *f, edict_t *ent)
{
	if (ent->free) fputs("{\n}\n", f);
	else fprintf(f, "{\n\"class\" \"%f\"\n}\n", ent->v.playerclass);
}
void ED_ParseGlobals(const char *s) { printf("globals [%s]\n", s); }
const char *ED_ParseEdict(const char *s, edict_t *ent)
{
	printf("edict %td [%s]\n", ent-entities, s);
	ent->free = s[strspn(s, " \r\n\t")] == '}';
	if (!ent->free) {
		assert(sscanf(s, " \"class\" \"%f\"", &ent->v.playerclass) == 1);
		ent->v.model = 7;
		ent->v.modelindex = ent == entities+1 ? 15 : 9;
	}
	return s;
}
void SV_LinkEdict(edict_t *e, qboolean touch)
{
	assert(!touch);
	printf("link %td restored=%a count=%d\n", e-entities, e->v.stats_restored, sv.num_edicts);
}
int SV_ModelIndex(const char *s) { assert(!strcmp(s, "orb")); return 9; }
void PR_ExecuteProgram(func_t fn, const char *name)
{
	assert(fn == reenter);
	printf("%s client=%td time=%a diff=%a team=%a parm=%a self=%d\n", name, host_client-players,
	       *sv_globals.time, G_FLOAT(OFS_PARM0), host_client->edict->v.team, sv_globals.parm[15], self);
}
#ifndef SERVERONLY
client_state_t cl;
client_static_t cls;
cvar_t cl_playerclass;
void ED_ResetDroppedFields(void) { puts("reset dropped"); }
int ED_DroppedFields(void) { return dropped; }
void CL_Disconnect(void) { puts("disconnect"); }
void CL_EstablishConnection(const char *s) { printf("connect %s\n", s); }
void Key_SetDest(keydest_t key) { printf("key %d\n", key); }
void SCR_EndLoadingPlaque(void) { puts("plaque"); }
void Host_WaitForSaveThread(void) { puts("wait"); }
qboolean Host_IsSaving(void) { return true; }
int SB_GetSelectedArtifact(void) { return selected; }
void SB_SetSelectedArtifact(int n) { printf("select %d\n", n); if (n >= 0 && n < 16) selected = n; }
#endif

static void setup(void)
{
	sv.active = true;
	svs.maxclients = svs.maxclientslimit = 3;
	svs.clients = host_client = players;
	sv.edicts = entities;
	sv.num_edicts = 6;
	sv.time = 512.000029;
	strcpy(sv.name, "keep");
	for (int i = 0; i < 3; ++i) {
		players[i].active = i != 1;
		players[i].edict = entities + i + 1;
		players[i].colors = 36+i;
		players[i].playerclass = i + 3;
		players[i].edict->v.health = 16;
		players[i].edict->v.playerclass = i + 3;
		for (int j = 0; j < 16; ++j) players[i].spawn_parms[j] = i + (j-7)/12.0f;
	}
	entities[2].free = true;
	entities[4].v.flags = FL_ARCHIVE_OVERRIDE;
	entities[5].v.playerclass = 5;
	sv.lightstyles[0] = "bob";
	sv.lightstyles[255] = "abc";
	sv.ex_inventory_pages = pages;
	players[0].ex_inventory = pages;
	pages[0].id = 93;
	pages[0].item_id[0] = 12;
	pages[0].item_cnt[0] = 37;
	sv_globals.serverflags = globals+65;
	sv_globals.cl_playerclass = globals+66;
	sv_globals.startspot = &spot;
	sv_globals.self = &self;
	sv_globals.time = globals+67;
	sv_globals.ClientReEnter = &reenter;
	sv_globals.parm = globals+68;
	current_skill = 2;
	skill.value = 3;
	coop.value = 1;
	teamplay.value = -1;
	randomclass.value = 2;
	info_mask = 0x80000001u;
	info_mask2 = 0xffffffffu;
#ifndef SERVERONLY
	cl_playerclass.value = 4;
	cls.state = ca_connected;
#endif
}
static void state(void)
{
	printf("state %d paused=%d load=%d time=%a skill=%d max=%d flags=%a masks=%u,%u selected=%d class=%a page=%d,%d edicts=%d cursor=%td\n",
	       sv.active, sv.paused, sv.loadgame, sv.time, current_skill, svs.maxclients, *sv_globals.serverflags,
	       info_mask, info_mask2, selected, *sv_globals.cl_playerclass, pages[0].id, pages[0].item_cnt[0],
	       sv.num_edicts, host_client-players);
	for (int i = 1; i < 6; ++i) printf("%d: %d %a %a %a\n", i, entities[i].free,
	       entities[i].v.stats_restored, entities[i].v.playerclass, entities[i].v.modelindex);
#ifndef SERVERONLY
	printf("lastsave=%s demonum=%d\n", sv.lastsave, cls.demonum);
#endif
}
static void put(const char *path, const char *text)
{
	FILE *f = fopen(path, "w"); assert(f);
	fputs(text, f);
	assert(!fclose(f));
}
static void legacy(const char *tail)
{
	FILE *f = fopen("data/old/info.dat", "w"); assert(f);
	fputs("0x5\r\nOld_save\r\n", f);
	for (int i = 0; i < 16; ++i) fprintf(f, "%d\r\n", i);
	fputs(tail, f);
	assert(!fclose(f));
}
static void errors(int n)
{
	slot = "old";
	switch (n) {
	case 0: slot = "missing"; api->load(); break;
	case 1: put("data/old/info.dat", "4\n"); api->load(); break;
	case 2: put("data/old/info.dat", "5\nempty\n"); api->load(); break;
	case 3: legacy("2.0\n"); api->load(); break;
	case 4: legacy("3\nkeep\n8\n"); fail_copy = 1; api->load(); break;
	case 5: api->load_gip("missing", NULL, 2); break;
	case 6: put("data/bad.gip", "bad\n"); api->load_gip("bad", NULL, 2); break;
	case 7: put("data/bad.gip", "5\nfoo\n3\nkeep\n"); api->load_gip("bad", NULL, 2); break;
	case 8: put("data/clients.gip", "5\nPages: 0\n1\nwrong}"); api->load_gip(NULL, NULL, 1); break;
	case 9: {
		FILE *f = fopen("data/clients.gip", "w"); assert(f);
		fprintf(f, "5\nPages: 0\n1\n{%032765d}", 0);
		fclose(f);
		api->load_gip(NULL, NULL, 1); break;
	}
	case 10: fail_open = 1; api->save_gip(false); break;
	case 11: fail_write = 1; api->save_gip(true); break;
	case 12: put("data/clients.gip", "5\nPages: -1\n"); api->load_gip(NULL, NULL, 1); break;
	case 13: {
		FILE *f = fopen("data/bad.gip", "w"); assert(f);
		fputs("5\nold\n2\nkeep\n1.5\n", f);
		for (int i = 0; i < 64; ++i) fputs("m\n", f);
		fputs("Effects: 0\n", f);
		fclose(f);
		api->load_gip("bad", NULL, 2); break;
	}
#ifdef SERVERONLY
	case 14: fail_copy = 1; api->save(); break;
	case 15: fail_open = 2; api->save(); break;
	case 16: fail_write = 2; api->save(); break;
#endif
	}
}
static void failure_paths(void)
{
	/* Child recovery exercises the same landing pad for the C and Rust hosts.
	 * Each child loads a known-good slot again after the Host_Error. */
#ifdef SERVERONLY
	const int cases = 17;
#else
	const int cases = 14;
#endif
	for (int i = 0; i < cases; ++i) {
		pid_t pid = fork(); assert(pid >= 0);
		if (!pid) {
			if (!setjmp(recover)) { errors(i); abort(); }
			state();
			fail_open = fail_write = fail_copy = 0;
			slot = "slot";
			sv.loadgame = false;
			style = -1;
			if (setjmp(recover)) abort();
			api->load();
			assert(sv.loadgame && sv.num_edicts == 6 && style == 256);
			_exit(0);
		}
		int status;
		assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
	}
}
int main(int argc, char **argv)
{
	assert(argc == 2);
	setbuf(stdout, NULL);
	api = !strcmp(argv[1], "c") ? &reference : &port;
	if (setjmp(recover)) abort();
	setup();
	assert(!mkdir("data", 0700));
	assert(!mkdir("data/old", 0700));
	cmd_source = src_client; api->load(); api->save(); api->remove();
	cmd_source = src_command; argc_ = 1; api->save(); api->load(); api->remove(); argc_ = 2;
	slot = "bad..save"; api->save(); api->remove(); slot = "slot";
	sv.active = false; api->save(); assert(api->load_gip(NULL, NULL, 1) < 0); sv.active = true;
	entities[3].v.health = 0; api->save(); entities[3].v.health = 1;
#ifndef SERVERONLY
	cl.intermission = 1; api->save(); cl.intermission = 0;
	assert(!api->named(NULL, true));
	assert(!api->named("", false));
	assert(api->named("quiet", true));
	fail_copy = 1; assert(api->named("copy", true)); fail_copy = 0;
	fail_open = 2; assert(api->named("open", true)); fail_open = 0;
	fail_write = 2; assert(api->named("full", true)); fail_write = 0;
	assert(access("data/copy/info.dat", F_OK) && access("data/open/info.dat", F_OK));
#endif
	char too_long[MAX_OSPATH+1];
	memset(too_long, 'x', sizeof(too_long)-1);
	too_long[MAX_OSPATH] = 0;
	slot = too_long; api->save(); api->remove();
	slot = "no_parent/child"; api->save(); slot = "slot";
	assert(api->load_gip("absent", NULL, 0) == -1);
	assert(api->load_gip("absent", NULL, 3) == -1);
	assert(api->save_gip(true) == 0);
	/* Keep the exact transient bytes for diff after the host unlinks them. */
	assert(!link("data/clients.gip", "hub-clients"));
	api->save();
	assert(access("data/slot/clients.gip", F_OK) && access("data/clients.gip", F_OK));
	assert(!access("data/slot/keep.gip", F_OK));
	FILE *f = fopen("data/slot/info.dat", "r"); assert(f);
	char title[40], scratch[256] = "data/slot/info.dat";
	assert(Host_ReadSaveTitle(f, title, scratch));
	assert(!strcmp(title, "North Gate of the Va 2026-05-03 14:09  "));
	fclose(f);
	put("data/old/info.dat", "4\nwrong_version\n");
	f = fopen("data/old/info.dat", "r"); assert(f);
	assert(!Host_ReadSaveTitle(f, title, scratch));
	fclose(f);
	selected = 2; info_mask = info_mask2 = 0; dropped = 2;
	api->load(); state();
	assert(sv.paused && sv.loadgame && sv.num_edicts == 6 && entities[1].v.modelindex == 9);
	assert(!strcmp(sv.lightstyles[0], "bob") && !strcmp(sv.lightstyles[255], "abc") && !strcmp(sv.lightstyles[3], "m"));
	assert(pages[0].item_cnt[0] == 37 && info_mask2 == 0xffffffffu);
#ifndef SERVERONLY
	assert(selected == 7 && !strcmp(sv.lastsave, "slot"));
#endif
	assert(!Host_CopyFiles("data/slot", "*.gip", "data/old"));
	slot = "old"; selected = 11; dropped = 1;
	legacy("1.999\r\nkeep\r\n10\r\n99\n-1\n2\n-1\n3\n4\n42\n2147483648\n");
	api->load(); state();
	assert(current_skill == 2 && selected == 11 && info_mask == 42 && info_mask2 == 2147483648u && svs.maxclients == 3);
	legacy("1.0\nkeep\n"); api->load(); state();
	assert(selected == 11 && info_mask2 == 2147483648u && current_skill == 1);
	legacy("1.0\nkeep\n10\n0\n1\n2\n3\n4\n5\n6\n7\n999\n"); api->load(); state();
	assert(selected == 11 && info_mask == 6 && info_mask2 == 7);
	fail_spawn = 1; api->load(); fail_spawn = 0;
	sv.active = true; dropped = 0;
	assert(!api->save_gip(true));
	svs.serverflags = 17;
	assert(!api->load_gip("keep", "gate", 0)); state();
	assert(*sv_globals.serverflags == 17 && G_FLOAT(OFS_PARM0) == (float)(sv.time - 12.125));
	assert(!api->load_gip("keep", "here", 3)); state();
	assert(G_FLOAT(OFS_PARM0) == 0);
	assert(players[0].ex_inventory && players[2].ex_inventory);
	printf("inventory pages %td %td next %d\n", players[0].ex_inventory-pages,
	       players[2].ex_inventory-pages, sv.next_page_id);
	entities[1].v.flags = FL_ARCHIVE_OVERRIDE;
	assert(!api->save_gip(true) && host_client == players + 2);
	assert(!api->load_gip(NULL, NULL, 1)); state();
	assert(!link("data/clients.gip", "override-clients"));
	api->erase("outside");
	entities[1].v.health = entities[3].v.health = 1;
	failure_paths();
	slot = "old"; api->remove();
	assert(access("data/old", F_OK));
	return 0;
}
