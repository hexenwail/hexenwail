/* SPDX-License-Identifier: GPL-2.0-or-later
 * Real host callbacks for the selected target. Only the VM and host
 * services are scripted, not dispatch, signon or client reentry. */
#ifndef GENERATE
#include "vm_disposition.h"
extern int Cmd_TryExecuteString(const char *, cmd_source_t);
extern int Cbuf_TryExecute(void);
#endif

static const char *inject, *diagnostic;
static char events[64];
static int nevents;

static void event(char kind)
{
	if (nevents >= sizeof(events) - 1) abort();
	events[nevents++] = kind;
	events[nevents] = 0;
}

static int try_program(int func, const char *name)
{
	event('0' + func);
	rec_str(name);
	if (inject && !strcmp(inject, name)) {
		if (!diagnostic) diagnostic = name;
		return 1;
	}
	return 0;
}
#ifndef GENERATE

/* Keep xcommand_t intact, including Rust builtins. The status is consumed
 * immediately on return from the C handler, before the next dispatch. */
int Cmd_TryInvoke(xcommand_t callback)
{
	callback();
	return diagnostic != NULL;
}
#endif

static void next_command(void) { event('N'); }

#ifdef H2W
/* The full operator and user handlers have their own HW differential gates.
 * Here the registered operator exercises the shared command dispatcher. */
static void smite(void)
{
	check(cmd_source == src_command && !strcmp(Cmd_Argv(1), "7"), "smite arguments");
	if (try_program(1, "SmitePlayer")) return;
	event('S');
}
#else
static client_t peers[2];
static edict_t entities[4];
static byte wire[8192];
static float globals[64];
static int self_id;
static func_t connect_fn = 1, put_fn = 2, reenter_fn = 3, kill_fn = 4;
static dprograms_t program;
server_static_t svs;
server_t sv;
client_t *host_client;
edict_t *sv_player;
sv_globals_t sv_globals;
float *pr_globals = globals;
dprograms_t *progs = &program;
cvar_t deathmatch, skill;
int sv_protocol = 19;
qboolean ignore_precache;

int PR_SetEngineString(const char *s) { return 1; }
void PR_InitSpawnParms(void) { event('P'); }
double Sys_DoubleTime(void) { return 0; }
double NET_QSocketGetTime(const struct qsocket_s *s) { return 0; }
edict_t *EDICT_NUM(int n) { return entities + n; }
void SV_SpawnQuakeStats(client_t *cl) { event('Q'); }
void SV_UpdateEffects(sizebuf_t *msg) { event('E'); }
void SV_WriteClientdataToMessage(client_t *cl, edict_t *e, sizebuf_t *msg) { event('W'); }
void SV_ClientPrintf(unsigned flags, const char *fmt, ...)
{
	check(cmd_source == src_client && !flags && !strcmp(fmt, "Can't suicide -- already dead!\n"),
	      "unexpected kill reply: %s", fmt);
	event('!');
}
#ifdef SERVERONLY
static ex_inventory_page_t pages[2];
/* Observe the actual assignment before the next callback, not just an
 * attempted page lookup. Keep the same inventory event in the trace. */
static void check_page(int index)
{
	check(peers[index].ex_inventory == pages + index && pages[index].id == index + 1,
	      "bad restored inventory for client %d", index);
	event('I');
}
#endif
int PR_TryExecuteProgram(int fn, const char *name)
{
	if (fn == kill_fn) {
		check(cmd_source == src_client, "kill must run from a client");
		check(*sv_globals.time == (float)sv.time && *sv_globals.self == EDICT_TO_PROG(sv_player),
		      "wrong ClientKill globals");
	}
#ifdef SERVERONLY
	if (fn == reenter_fn && host_client == peers + 1) check_page(0);
#endif
	return try_program(fn, name);
}
extern void Host_Kill_f(void);
int LoadGamestate(const char *level, const char *spot, int mode)
{
	/* No saved level: Host_Restart respawns, then restores both clients. */
	if (mode == 3) {
		event('R');
		return -1;
	}
	check(mode == 1, "expected client restore");
	event('L');
	return 0;
}
void SV_SpawnServer(const char *name, const char *spot) { event('M'); }
int SV_TrySpawnServer(const char *name, const char *spot)
{
	SV_SpawnServer(name, spot);
	if (inject && !strcmp(inject, "worldspawn")) {
		diagnostic = inject;
		return 1;
	}
	return 0;
}
#ifdef SERVERONLY
const int host_listen = 0;
#else
const int host_listen = 1;
#endif
void Host_RecordError(const char *message) { diagnostic = message; }
int SaveGamestate(qboolean clients_only)
{
	check(clients_only, "expected clients-only save");
#ifdef SERVERONLY
	check_page(1);
#endif
	event('S');
	return 0;
}
ex_inventory_page_t *SV_ClientInventoryPage(int n)
{
#ifdef SERVERONLY
	abort(); /* dedicated restore uses the bounded page prefix */
#else
	event('I');
	return NULL;
#endif
}
#ifndef SERVERONLY
static dfunction_t functions[6];
dfunction_t *pr_functions = functions;
vec3_t r_origin, vpn;
char key_lines[32][MAXCMDLINE];
int key_linepos, edit_line;
int Host_TryAllocEdict(edict_t **out) { event('A'); *out = entities + 3; return 0; }
dfunction_t *ED_FindFunctioni(const char *s) { return !strcmp(s, "monster") ? functions + 5 : NULL; }
static char long_names[2][300];
const char *PR_GetString(int n) { return n ? long_names[n-1] : "monster"; }
extern void Host_Create_f(void);
#endif

#endif

static void vm_setup(void)
{
	Cbuf_Init();
	Cmd_Init();
	Cmd_AddCommand("nextcmd", next_command);
#ifdef H2W
	Cmd_AddCommand("smite", smite);
#else
	svs.clients = peers;
	svs.maxclients = 1;
	sv.active = true;
#ifdef SERVERONLY
	sv.ex_inventory_pages = pages;
#endif
	sv.edicts = entities;
	sv.time = 10;
	program.entityfields = sizeof(entvars_t) / 4;
	sv_globals.time = globals + 32;
	sv_globals.self = &self_id;
	sv_globals.parm = globals + 33;
	sv_globals.total_secrets = sv_globals.total_monsters = globals + 50;
	sv_globals.found_secrets = sv_globals.killed_monsters = globals + 51;
	sv_globals.ClientConnect = &connect_fn;
	sv_globals.PutClientInServer = &put_fn;
	sv_globals.ClientReEnter = &reenter_fn;
	sv_globals.ClientKill = &kill_fn;
	for (int i = 0; i < 2; ++i) {
		peers[i].active = true;
		peers[i].edict = entities + i + 1;
	}
	host_client = peers;
	sv_player = peers->edict;
	SZ_Init(&peers->message, wire, sizeof(wire));
	extern void Host_Spawn_f(void), Host_Restart_f(void);
	Cmd_AddCommand("kill", Host_Kill_f);
	Cmd_AddCommand("spawn", Host_Spawn_f);
	Cmd_AddCommand("restart", Host_Restart_f);
#ifndef SERVERONLY
	Cmd_AddCommand("create", Host_Create_f);
#endif
#endif
}

void run_vm_commands(void)
{
	vm_setup();
#ifdef H2W
	Cbuf_AddText("smite 7;nextcmd\n");
	Cbuf_Execute();
	check(!strcmp(events, "1SN"), "operator order: %s", events);
#else
	Cmd_ExecuteString("spawn", src_client);
	check(peers->sendsignon && peers->message.cursize > 2 &&
		wire[peers->message.cursize - 2] == svc_signonnum &&
		wire[peers->message.cursize - 1] == 3, "missing signon 3");
	rec(wire, peers->message.cursize);
	Cmd_ExecuteString("kill", src_client);
#ifndef SERVERONLY
	Cbuf_AddText("create monster;nextcmd\n");
	Cbuf_Execute();
	check(!ignore_precache && !strcmp(events, "P12QEW4A5N"), "console order: %s", events);
#else
	check(!strcmp(events, "P12QEW4"), "signon order: %s", events);
#endif
	rec_str(events);
	nevents = 0;
	svs.maxclients = 2;
	Cbuf_AddText("restart restore;nextcmd\n");
	Cbuf_Execute();
	check(!strcmp(events, "RML3I3ISN"), "reentry order: %s", events);
#endif
	rec_str(events);
}

#ifndef GENERATE
#ifndef H2W
void run_js_signon(void)
{
	static const byte boundary[] = {
		svc_lightstyle, 62, 0, svc_lightstyle, 63, 'a', 'z', 0,
		svc_updatestat, STAT_TOTALSECRETS, 3, 0, 0, 0
	};
	static const byte view[] = {
		svc_setangle, 0, 0, 180, 66, 0, 0, 52, 194, 0, 0, 0, 0,
		svc_signonnum, 3
	};
	vm_setup();
	svs.js_protocol19 = true;
	sv.loadgame = true;
	VectorSet(sv_player->v.angles, 90, -45, 180);
	sv.lightstyles[63] = "az";
	sv.lightstyles[64] = "native";
	*sv_globals.total_secrets = 3.5f;
	check(!Cmd_TryExecuteString("spawn", src_client), "JS spawn cancelled");
	check(peers->message.cursize >= (int)sizeof(view) &&
	      !memcmp(wire + peers->message.cursize - sizeof(view), view, sizeof(view)),
	      "JS restore must send float pitch and yaw with zero roll before signon 3");
	for (int i = 0; i <= peers->message.cursize - (int)sizeof(boundary); ++i)
		if (!memcmp(wire + i, boundary, sizeof(boundary)))
			return;
	check(0, "JS signon must send level stats immediately after lightstyle 63");
}
#endif

static void cancel_command(const char *text, cmd_source_t source, const char *reason, const char *prefix)
{
	int status;
	inject = reason;
	diagnostic = NULL;
	nevents = 0;
	events[0] = 0;
	if (source == src_client) {
		status = Cmd_TryExecuteString(text, source);
	} else {
		Cbuf_AddText(text);
		Cbuf_AddText(";nextcmd\n");
		status = Cbuf_TryExecute();
	}
	check(status != 0 && diagnostic && !strcmp(diagnostic, reason), "%s not returned", reason);
	check(!strcmp(events, prefix), "%s trace: %s, expected %s", reason, events, prefix);
#ifndef H2W
	check(!peers->sendsignon && !peers->message.cursize, "%s wrote signon", reason);
	check(!ignore_precache, "%s leaked precache override", reason);
#endif
	if (status && diagnostic) VM_CheckDisposition(diagnostic);
	Cbuf_Clear();
}

void run_vm_failures(void)
{
	vm_setup();
#ifdef H2W
	cancel_command("smite 7", src_command, "SmitePlayer", "1");
#else
	cancel_command("spawn", src_client, "ClientConnect", "P1");
	cancel_command("spawn", src_client, "PutClientInServer", "P12");
	inject = diagnostic = NULL;
	nevents = 0;
	*sv_globals.time = -1;
	*sv_globals.self = -1;
	sv_player->v.deadflag = DEAD_DEAD;
	check(!Cmd_TryExecuteString("kill", src_client) && !strcmp(events, "!"),
	      "dead player kill trace: %s", events);
	check(*sv_globals.time == -1 && *sv_globals.self == -1, "dead kill changed VM globals");
	sv_player->v.deadflag = DEAD_NO;
	cancel_command("kill", src_client, "ClientKill", "4");
#ifndef SERVERONLY
	cancel_command("create monster", src_command, "monster", "A5");
	/* A shared prefix longer than the edit buffer must not touch history. */
	inject = diagnostic = NULL;
	program.numfunctions = 2;
	for (int i = 0; i < 2; ++i) {
		functions[i].s_name = i + 1;
		memset(long_names[i], 'x', 298);
		long_names[i][298] = 'a' + i;
	}
	strcpy(key_lines[1], "history");
	check(!Cmd_TryExecuteString("create X", src_command), "create completion failed");
	check(key_linepos == MAXCMDLINE - 1 && !strncmp(key_lines[0], ">create ", 8)
	      && strspn(key_lines[0] + 8, "x") == MAXCMDLINE - 9 && !strcmp(key_lines[1], "history"),
	      "create completion crossed the edit line");
#endif
	svs.maxclients = 2;
	cancel_command("restart restore", src_command, "ClientReEnter", "RML3");
	cancel_command("restart restore", src_command, "worldspawn", "RM");
#endif
}
#endif
