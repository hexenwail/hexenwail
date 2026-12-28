/* SPDX-License-Identifier: GPL-2.0-or-later
 * Drive one host in a private save directory. Capture callback order,
 * state, fatal recovery, and every resulting directory and file byte. */
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <setjmp.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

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
int PR_SetEngineString(const char *s) { printf("string [%s]\n", s); return 8; }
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
#ifdef CHECK_TITLE
	if (record_callback) {
		Host_RecordError(error);
		longjmp(*record_callback, 1);
	}
#endif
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
/* Freeze directory order, not a particular filesystem's readdir order. */
struct search {
	struct dirent **entries;
	int count, index;
};
static int gip_name(const struct dirent *e)
{
	size_t n = strlen(e->d_name);
	return n >= 4 && !strcmp(e->d_name+n-4, ".gip");
}
const char *Sys_FindNextFile(fsfind_t *ctx)
{
	struct search *s = ctx->priv;
	return s->index < s->count ? s->entries[s->index++]->d_name : NULL;
}
const char *Sys_FindFirstFile(fsfind_t *ctx, const char *path, const char *pattern)
{
	assert(!strcmp(pattern, "*.gip"));
	struct search *s = calloc(1, sizeof(*s));
	assert(s);
	s->count = scandir(path, &s->entries, gip_name, alphasort);
	ctx->priv = s;
	return Sys_FindNextFile(ctx);
}
void Sys_FindClose(fsfind_t *ctx)
{
	struct search *s = ctx->priv;
	for (int i = 0; i < s->count; ++i) free(s->entries[i]);
	free(s->entries);
	free(s);
}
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
#ifndef CHECK_TITLE
client_static_t cls;
#endif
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
	case 0: slot = "missing"; Host_Loadgame_f(); break;
	case 1: put("data/old/info.dat", "4\n"); Host_Loadgame_f(); break;
	case 2: put("data/old/info.dat", "5\nempty\n"); Host_Loadgame_f(); break;
	case 3: legacy("2.0\n"); Host_Loadgame_f(); break;
	case 4: legacy("3\nkeep\n8\n"); fail_copy = 1; Host_Loadgame_f(); break;
	case 5: LoadGamestate("missing", NULL, 2); break;
	case 6: put("data/bad.gip", "bad\n"); LoadGamestate("bad", NULL, 2); break;
	case 7: put("data/bad.gip", "5\nfoo\n3\nkeep\n"); LoadGamestate("bad", NULL, 2); break;
	case 8: put("data/clients.gip", "5\nPages: 0\n1\nwrong}"); LoadGamestate(NULL, NULL, 1); break;
	case 9: {
		FILE *f = fopen("data/clients.gip", "w"); assert(f);
		fprintf(f, "5\nPages: 0\n1\n{%032765d}", 0);
		fclose(f);
		LoadGamestate(NULL, NULL, 1); break;
	}
	case 10: fail_open = 1; SaveGamestate(false); break;
	case 11: fail_write = 1; SaveGamestate(true); break;
	case 12: put("data/clients.gip", "5\nPages: -1\n"); LoadGamestate(NULL, NULL, 1); break;
	case 13:
	case 14:
	case 15: {
		FILE *f = fopen("data/bad.gip", "w"); assert(f);
		fputs("5\nold\n2\nkeep\n1.5\n", f);
		int count = n == 13 ? 64 : MAX_LIGHTSTYLES;
		for (int i = 0; i < count; ++i) fputs("m\n", f);
		fputs(n == 13 ? "Effects: 0\n" : n == 14 ? "Effects: -1\n" : "Effects: 1\nEffect: -1\n", f);
		fclose(f);
		LoadGamestate("bad", NULL, 2); break;
	}
#ifdef SERVERONLY
	case 16: fail_copy = 1; Host_Savegame_f(); break;
	case 17: fail_open = 2; Host_Savegame_f(); break;
	case 18: fail_write = 2; Host_Savegame_f(); break;
#endif
	}
}
static void failure_paths(void)
{
	/* Recovery stays on the C side of the ABI. Each child loads a known-good
	 * slot again after the Host_Error. */
#ifdef SERVERONLY
	const int cases = 19;
#else
	const int cases = 16;
#endif
	for (int i = 0; i < cases; ++i) {
		pid_t pid = fork(); assert(pid >= 0);
		if (!pid) {
			printf("failure %d\n", i);
			if (!setjmp(recover)) { errors(i); abort(); }
			state();
			fail_open = fail_write = fail_copy = 0;
			slot = "slot";
			sv.loadgame = false;
			style = -1;
			if (setjmp(recover)) abort();
			Host_Loadgame_f();
			assert(sv.loadgame && sv.num_edicts == 6 && style == 256);
			printf("recovered %d\n", i);
			_exit(0);
		}
		int status;
		assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
	}
}
static void tree(const char *dir)
{
	struct dirent **entries;
	int n = scandir(*dir ? dir : ".", &entries, NULL, alphasort);
	assert(n >= 0);
	for (int i = 0; i < n; ++i) {
		char path[512];
		struct stat st;
		const char *name = entries[i]->d_name;
		if (strcmp(name, ".") && strcmp(name, "..")) {
			assert(snprintf(path, sizeof(path), "%s%s%s", dir, *dir ? "/" : "", name) < (int)sizeof(path));
			assert(!lstat(path, &st));
			if (S_ISDIR(st.st_mode)) {
				printf("dir %s\n", path);
				tree(path);
			} else {
				assert(S_ISREG(st.st_mode));
				FILE *f = fopen(path, "r"); assert(f);
				printf("file %s %jd\n", path, (intmax_t)st.st_size);
				int c;
				while ((c = fgetc(f)) != EOF) putchar(c);
				assert(!ferror(f) && !fclose(f));
				putchar('\n');
			}
		}
		free(entries[i]);
	}
	free(entries);
}

int main(void)
{
	setbuf(stdout, NULL);
	if (setjmp(recover)) abort();
	setup();
	assert(!mkdir("data", 0700));
	assert(!mkdir("data/old", 0700));
	cmd_source = src_client; Host_Loadgame_f(); Host_Savegame_f(); Host_DeleteSave_f();
	cmd_source = src_command; argc_ = 1; Host_Savegame_f(); Host_Loadgame_f(); Host_DeleteSave_f(); argc_ = 2;
	slot = "bad..save"; Host_Savegame_f(); Host_DeleteSave_f(); slot = "slot";
	sv.active = false; Host_Savegame_f(); assert(LoadGamestate(NULL, NULL, 1) < 0); sv.active = true;
	entities[3].v.health = 0; Host_Savegame_f(); entities[3].v.health = 1;
#ifndef SERVERONLY
	cl.intermission = 1; Host_Savegame_f(); cl.intermission = 0;
	assert(!Host_SaveGameToName(NULL, true));
	assert(!Host_SaveGameToName("", false));
	assert(Host_SaveGameToName("quiet", true));
	fail_copy = 1; assert(Host_SaveGameToName("copy", true)); fail_copy = 0;
	fail_open = 2; assert(Host_SaveGameToName("open", true)); fail_open = 0;
	fail_write = 2; assert(Host_SaveGameToName("full", true)); fail_write = 0;
	assert(access("data/copy/info.dat", F_OK) && access("data/open/info.dat", F_OK));
#endif
	char too_long[MAX_OSPATH+1];
	memset(too_long, 'x', sizeof(too_long)-1);
	too_long[MAX_OSPATH] = 0;
	slot = too_long; Host_Savegame_f(); Host_DeleteSave_f();
	slot = "no_parent/child"; Host_Savegame_f(); slot = "slot";
	assert(LoadGamestate("absent", NULL, 0) == -1);
	assert(LoadGamestate("absent", NULL, 3) == -1);
	assert(SaveGamestate(true) == 0);
	/* Preserve ephemeral bytes after the host unlinks them. */
	assert(!link("data/clients.gip", "hub-clients"));
	Host_Savegame_f();
	assert(access("data/slot/clients.gip", F_OK) && access("data/clients.gip", F_OK));
	assert(!access("data/slot/keep.gip", F_OK));
#ifdef CHECK_TITLE
	FILE *f = fopen("data/slot/info.dat", "r"); assert(f);
	char title[40], scratch[256] = "data/slot/info.dat";
	assert(Host_ReadSaveTitle(f, title, scratch));
	assert(!strcmp(title, "North Gate of the Va 2026-05-03 14:09  "));
	fclose(f);
#endif
	put("data/old/info.dat", "4\nwrong_version\n");
#ifdef CHECK_TITLE
	f = fopen("data/old/info.dat", "r"); assert(f);
	assert(!Host_ReadSaveTitle(f, title, scratch));
	fclose(f);
#endif
	selected = 2; info_mask = info_mask2 = 0; dropped = 2;
	Host_Loadgame_f(); state();
	assert(sv.paused && sv.loadgame && sv.num_edicts == 6 && entities[1].v.modelindex == 9);
	assert(!strcmp(sv.lightstyles[0], "bob") && !strcmp(sv.lightstyles[255], "abc") && !strcmp(sv.lightstyles[3], "m"));
	assert(pages[0].item_cnt[0] == 37 && info_mask2 == 0xffffffffu);
#ifndef SERVERONLY
	assert(selected == 7 && !strcmp(sv.lastsave, "slot"));
#endif
	assert(!Host_CopyFiles("data/slot", "*.gip", "data/old"));
	slot = "old"; selected = 11; dropped = 1;
	legacy("1.999\r\nkeep\r\n10\r\n99\n-1\n2\n-1\n3\n4\n42\n2147483648\n");
	Host_Loadgame_f(); state();
	assert(current_skill == 2 && selected == 11 && info_mask == 42 && info_mask2 == 2147483648u && svs.maxclients == 3);
	legacy("1.0\nkeep\n"); Host_Loadgame_f(); state();
	assert(selected == 11 && info_mask2 == 2147483648u && current_skill == 1);
	legacy("1.0\nkeep\n10\n0\n1\n2\n3\n4\n5\n6\n7\n999\n"); Host_Loadgame_f(); state();
	assert(selected == 11 && info_mask == 6 && info_mask2 == 7);
	fail_spawn = 1; Host_Loadgame_f(); fail_spawn = 0;
	sv.active = true; dropped = 0;
	assert(!SaveGamestate(true));
	svs.serverflags = 17;
	assert(!LoadGamestate("keep", "gate", 0)); state();
	assert(*sv_globals.serverflags == 17 && G_FLOAT(OFS_PARM0) == (float)(sv.time - 12.125));
	assert(!LoadGamestate("keep", "here", 3)); state();
	assert(G_FLOAT(OFS_PARM0) == 0);
	assert(players[0].ex_inventory && players[2].ex_inventory);
	printf("inventory pages %td %td next %d\n", players[0].ex_inventory-pages,
	       players[2].ex_inventory-pages, sv.next_page_id);
	entities[1].v.flags = FL_ARCHIVE_OVERRIDE;
	assert(!SaveGamestate(true) && host_client == players + 2);
	assert(!LoadGamestate(NULL, NULL, 1)); state();
	assert(!link("data/clients.gip", "override-clients"));
	Host_DeleteSave("outside");
	entities[1].v.health = entities[3].v.health = 1;
	failure_paths();
	slot = "old"; Host_DeleteSave_f();
	assert(access("data/old", F_OK));

	/* Optional effect fields share their last newline with the page reader.
	 * Preserve the empty-effect slot above and round-trip this variant too. */
	strcpy(sv.name, "effects");
	sv.Effects[3].type = CE_TELEPORTERBODY;
	sv.Effects[3].ef.Teleporter.velocity[0][1] = 5.25f;
	sv.Effects[7].type = CE_TELEPORTERBODY;
	sv.Effects[7].ef.Teleporter.origin[2] = -23;
	assert(!SaveGamestate(false));
	memset(sv.Effects, 0, sizeof(sv.Effects));
	assert(!LoadGamestate("effects", NULL, 2));
	assert(sv.Effects[3].ef.Teleporter.velocity[0][1] == 5.25f);
	assert(sv.Effects[7].ef.Teleporter.origin[2] == -23);
	state();

	/* COM_Parse skips both comment syntaxes, unquotes the opening token
	 * and stops on an empty token, leaving the last edict unparsed. */
	put("data/clients.gip", "5\nPages: 0\n-1\n// vm\n{\n}\n0x3\n/* vm */ \"{\" \"class\" \"8\" }\n"
	    "1\n\"\" }\n3\n{ \"class\" \"99\" }");
	assert(!LoadGamestate(NULL, NULL, 1));
	assert(entities[3].v.playerclass == 8);
	state();
	tree("");
	assert(!ferror(stdout));
	return 0;
}
