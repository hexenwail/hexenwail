/* SPDX-License-Identifier: GPL-2.0-or-later
 * #1672: Interrupt server QC with real HUD/shutdown entry points,
 * then exercise Host_Error -> Host_ShutdownServer -> SV_DropClient -> QC.
 * The loader, network and display are not needed for these loaded images. */
#include <setjmp.h>
#include "quakedef.h"
#include "cl_csqc.h"

/* Observe the failing VM before entering the host, as in boundary.c. Use
 * the real string lookup in CSQC builtins rather than the oracle's reader. */
#define Host_Error oracle_error
#define PR_GetString oracle_string
FUNC_NORETURN void oracle_error(const char *, ...);
const char *oracle_string(int);
#define main oracle_main
#include "../../pr_exec/tests/oracle.c"
#undef main
#undef PR_GetString
#include "strings.inc"
#undef Host_Error
#include "builtins.inc"

static const char **client_slots;
static void release_slots(void *p)
{
	CHECK(p == client_slots);
	free(p);
	client_slots = NULL;
}
#define free release_slots
#include "csqc.inc"
#undef free

viddef_t vid;
server_static_t svs;
client_t *host_client;
qboolean isDedicated;
int net_activeconnections;
static jmp_buf host_abort;
#include "modal.inc"
#define PR_EXEC_LIVE 1
#include "host.inc"
#undef PR_EXEC_LIVE

/* The loaded-image oracle names its interpreter C_PR_ExecuteProgram. */
void run_disconnect(func_t fn, const char *name) __asm__("PR_ExecuteProgram");
void run_disconnect(func_t fn, const char *name) { PR_ExecuteProgram(fn, name); }

static struct image client_image;
static const char *server_slots[] = { "server" };
static func_t disconnect_fn = 2;
static int self;
static enum { BAD_ENTRY, BAD_BUILTIN, BAD_SHUTDOWN, BAD_SERVER, BAD_MODAL } failure;
static enum { OUTER, FAILING, TEARDOWN, DROPPED, RECOVERED } stage;
enum { callee = 40, local = 60 };

static void check_server(void)
{
	CHECK(!in_csqc && !csqc_active && !csqc_state.progs && !client_slots);
	CHECK(progs == &server_image.header && pr_functions == server_image.functions);
	CHECK(pr_statements == server_image.code && pr_globals == server_image.words);
	CHECK(pr_crc == 101 && pr_builtins == table && pr_numbuiltins == 2);
	CHECK(pr_knownstrings == server_slots && pr_maxknownstrings == 1 && pr_numknownstrings == 1);
	CHECK(!strcmp(PR_GetString(-1), "server") && !strcmp(PR_GetString(1), "oracle.hc"));
	CHECK(sv_globals.self == &self && self == 11 && sv_globals.ClientDisconnect == &disconnect_fn);
	CHECK(!pr_depth && !localstack_used && !pr_xfunction && !pr_trace);
	CHECK(pr_functions[1].profile == 1); /* no outer continuation */
}

static void at_failure(void)
{
	CHECK(stage == FAILING && in_csqc && csqc_active && !sv_globals.self);
	CHECK(pr_crc == 202 && pr_globals == client_image.words && !csqc_state.knownstrings);
	CHECK(sv_saved.knownstrings == server_slots && sv_saved.xfunction == &server_image.functions[1]);
	CHECK(sv_saved.xstatement == 1 && sv_saved.argc == 1 && sv_saved.trace);
	const char *message;
	if (failure == BAD_ENTRY) {
		CHECK(pr_depth == 1 && localstack_used == 1 && !pr_xfunction && pr_argc == 2);
		CHECK(!strcmp(diagnostic, "PR_ExecuteProgram: CSQC_DrawHud is builtin #1, not a QuakeC function"));
		message = diagnostic;
	} else {
		CHECK(pr_xfunction == &client_image.functions[1] && pr_xstatement == 11);
		CHECK(localstack_used == 2 && pr_numknownstrings == 1 && pr_knownstrings);
		client_slots = pr_knownstrings; /* ftos grew the live table after the switch */
		CHECK(!strcmp(PR_GetString(-1), "33"));
		if (failure == BAD_BUILTIN || failure == BAD_MODAL) {
			CHECK(!pr_depth && strstr(diagnostic, "client.hc"));
			CHECK(strstr(diagnostic, "unimplemented CSQC builtin\nProgram error"));
			message = strstr(diagnostic, "Program error");
		} else {
			CHECK(pr_depth == 2 && pr_argc == 1);
			message = strstr(diagnostic, "PR_GetString: invalid string offset 999\n");
		}
	}
	CHECK(message);
	Host_Error("%s", message);
}

/* Host shutdown must already have a clean VM at its first external call. */
void SCR_EndLoadingPlaque(void)
{
	CHECK(stage == FAILING && !pr_xstatement && !pr_argc);
	check_server();
	qm_fixture_calls = true; /* The server still owns the map hooks at this point. */
	stage = TEARDOWN;
}
void FS_LookupBatchReset(void) { CHECK(stage == TEARDOWN); }
void Host_WaitForSaveThread(void) { CHECK(stage == TEARDOWN && sv.active && qm_fixture_calls); check_server(); }
void CL_Disconnect(void)
{
	CHECK(!sv.active && !qm_fixture_calls);
	cls.state = ca_disconnected;
}
void Sys_Error(const char *fmt, ...) { (void)fmt; abort(); }

/* One spawned client with no queued messages and no connected socket. */
double Sys_DoubleTime(void) { return 0; }
void SZ_Init(sizebuf_t *sb, byte *data, int n) { *sb = (sizebuf_t){ .data = data, .maxsize = n }; }
void MSG_WriteByte(sizebuf_t *sb, int c) { CHECK(sb->cursize < sb->maxsize); sb->data[sb->cursize++] = c; }
int NET_SendToAll(sizebuf_t *sb, double timeout)
{
	CHECK(sb->cursize == 1 && *sb->data == svc_disconnect && timeout > 0);
	return 0;
}
qboolean NET_CanSendMessage(struct qsocket_s *s) { CHECK(!s); return false; }
void NET_Close(struct qsocket_s *s) { CHECK(!s && stage == DROPPED); }
void ED_ClearEdict(edict_t *ed) { CHECK(ed == &entities[1] && self == 11); }
int NET_GetMessage(struct qsocket_s *s) { (void)s; abort(); }
int NET_SendMessage(struct qsocket_s *s, sizebuf_t *sb) { (void)s; (void)sb; abort(); }
void SZ_Clear(sizebuf_t *sb) { (void)sb; abort(); }
void MSG_WriteString(sizebuf_t *sb, const char *s) { (void)sb; (void)s; abort(); }
void MSG_WriteShort(sizebuf_t *sb, int n) { (void)sb; (void)n; abort(); }

/* The modal redraw enters the same failing HUD as BAD_BUILTIN. A non-jumping
 * command failure can also be pending by the time the event pump returns. */
int SCR_ModalMessage(const char *text, float timeout)
{
	CHECK(!strcmp(text, "Load last save? (y/n)") && timeout == 0);
	if (failure == BAD_MODAL)
		CSQC_DrawHud();
	else if (stage == FAILING)
		Host_RecordError("cancelled event");
	return 1;
}

static void server_builtin(void)
{
	if (stage == OUTER) {
		CHECK(pr_depth == 1 && localstack_used == 1 && pr_globals[local] == 11);
		stage = FAILING;
		pr_trace = true;
		if (failure == BAD_SERVER) Host_Error("server builtin");
		if (failure == BAD_MODAL) {
			int answer = -1;
			CHECK(Host_TryModalMessage("Load last save? (y/n)", 0, &answer));
			CHECK(answer == -1 && !host_callback && host_failure == HOST_ERROR);
			CHECK(stage == FAILING && strstr(host_diagnostic, "Program error"));
			/* Only the caller, after checking cancellation, may recover. */
			host_failure = HOST_OK;
			Host_Error("%s", host_diagnostic);
		}
		if (failure == BAD_SHUTDOWN) CL_ShutdownCSProgs();
		else CSQC_DrawHud();
		abort();
	}
	CHECK(stage == TEARDOWN && self == EDICT_TO_PROG(&entities[1]));
	CHECK(pr_depth == 1 && localstack_used == LOCALSTACK_SIZE && !pr_stack[0].f);
	CHECK(pr_xfunction == &server_image.functions[2] && pr_xstatement == 20);
	stage = DROPPED;
}

static void setup(void)
{
	static client_t client;
	static char strings[] = "\0client.hc\0draw";
	static const builtin_t builtins[] = { [1] = PF_csqc_print, [2] = PF_Fixme, [26] = PF_csqc_ftos };
	reset_vm();
	stage = OUTER;
	hook = server_builtin;
	fatal_hook = at_failure;
	pr_crc = 101;
	pr_knownstrings = server_slots;
	pr_maxknownstrings = pr_numknownstrings = 1;
	self = 11;
	sv_globals.self = &self;
	sv_globals.ClientDisconnect = &disconnect_fn;
	sv.active = true;
	cls.state = ca_connected;
	cls.demonum = 123;
	client.active = client.spawned = true;
	client.edict = &entities[1];
	svs.clients = &client;
	svs.maxclients = svs.maxclientslimit = net_activeconnections = 1;
	pr_functions[1].locals = pr_functions[1].numparms = 1;
	pr_functions[1].parm_start = local;
	pr_functions[1].parm_size[0] = 1;
	pr_globals[OFS_PARM0] = 11;
	put_int(callee, 7);
	ins(1, OP_CALL1, callee, OFS_PARM0, 0);
	ins(2, OP_RETURN, local, 0, 0);
	/* ClientDisconnect needs every word of the shared local stack. */
	pr_functions[2] = pr_functions[1];
	pr_functions[2].first_statement = 20;
	pr_functions[2].locals = LOCALSTACK_SIZE;
	ins(20, OP_CALL0, callee, 0, 0);
	ins(21, OP_RETURN, local, 0, 0);
	pr_functions[3] = pr_functions[1];
	pr_functions[3].first_statement = 2;
	if (failure == BAD_SERVER) return;

	client_image = server_image;
	client_image.functions[1].first_statement = 10;
	client_image.functions[5].first_statement = -26;
	client_image.functions[6].first_statement = -2;
	csqc_state = (pr_vmstate_t){ .progs = &client_image.header, .crc = 202,
		.functions = client_image.functions, .statements = client_image.code,
		.globals = client_image.words, .strings = strings, .stringssize = sizeof(strings),
		.builtins = builtins, .numbuiltins = 27 };
	extern func_t csqc_entries[4];
	csqc_active = true;
	csqc_entries[CSQC_HUD] = failure == BAD_ENTRY ? 7 : 1; /* injected after loader validation */
	csqc_entries[CSQC_SHUTDOWN] = 1;
	client_image.words[OFS_PARM0] = vid.width = 33;
	client_image.code[10] = (dstatement_t){ .op = OP_CALL1, .a = callee + 1, .b = OFS_PARM0 };
	client_image.code[11] = (dstatement_t){ .op = failure == BAD_SHUTDOWN ? OP_CALL1 : OP_CALL0,
		.a = failure == BAD_SHUTDOWN ? callee : callee + 2, .b = callee + 3 };
	int *words = (int *)client_image.words;
	words[callee + 1] = 5;
	words[callee + 2] = 6;
	words[callee + 3] = 999;
}

int main(void)
{
	int answer = -1;
	CHECK(!Host_TryModalMessage("Load last save? (y/n)", 0, &answer) && answer == 1);
	stage = FAILING;
	answer = -1;
	CHECK(Host_TryModalMessage("Load last save? (y/n)", 0, &answer));
	CHECK(answer == -1 && !host_callback && host_failure == HOST_ERROR);
	CHECK(!strcmp(host_diagnostic, "cancelled event"));
	host_failure = HOST_OK;
	for (failure = BAD_ENTRY; failure <= BAD_MODAL; ++failure) {
		setup();
		if (!setjmp(host_abort)) {
			run_vm(1);
			abort();
		}
		CHECK(stage == DROPPED && cls.demonum == -1 && !net_activeconnections);
		Host_ShutdownServer(false); /* No second save wait, disconnect or drop. */
		CHECK(pr_globals[OFS_RETURN] == 11 && pr_functions[2].profile == 2);
		CHECK(strstr(diagnostic, "Host_Error: "));
		check_server();
		stage = RECOVERED;
		CL_ShutdownCSProgs(); /* the failed shutdown must not be retried */
		pr_globals[OFS_PARM0] = 44;
		run_vm(3);
		CHECK(pr_globals[OFS_RETURN] == 44 && pr_functions[3].profile == 1);
		check_server();
	}
	puts("listen: C recovery passed (CSQC entry, builtin, shutdown, server builtin; ClientDisconnect and next server call)");
	return 0;
}
