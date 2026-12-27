// SPDX-License-Identifier: GPL-2.0-or-later
// Include the original to freeze the private node layouts too. No Rust cmd
// symbols are linked. The allocator, sizebuf and signon services are shared.
#include "cmd.c"
#include <assert.h>
#include <inttypes.h>
#include <setjmp.h>
#include <sys/wait.h>
#include <unistd.h>

extern void add_var(const char *), set_file(const char *), set_args(const char *);
extern void run_vm_commands(void);
static _Alignas(16) byte arena[8 << 20];
static uint64_t hash;
static size_t bytes;

// Each row covers one operation, including all prints and callbacks in order,
// followed by the public state. Strings include NUL, integers use the native ABI.
void rec(const void *data, size_t len)
{
	const byte *p = data;
	bytes += len;
	while (len--) hash = (hash ^ *p++) * UINT64_C(1099511628211);
}
static void number(int n) { rec(&n, sizeof n); }
static void text(const char *s) { rec(s, strlen(s) + 1); }

static void state(void)
{
	static const char *const probes[] = {
		"stuffcmds", "exec", "echo", "alias", "unalias", "unaliasall", "wait",
		"commands", "cmdlist", "cvarlist", "aliaslist", "apropos", "find",
		"notacommand", "harnesscmd", "earlycommand", "latecommand", "forwarded",
		"cfg_enginedefaults", "greet", "a1", "a2", "ha", "from_config", "from_autoexec",
		"from_args", "from_mod", "unwanted", "zoom_in", "zoom_out", NULL
	};
	number(Cmd_Argc());
	for (int i = 0; i < Cmd_Argc(); ++i) {
		const char *s = Cmd_Argv(i);
		text(s);
		uintptr_t off = (uintptr_t)s - (uintptr_t)arena;
		assert(off < sizeof arena);
		number((int)off);
	}
	number(Hunk_LowMark());
	for (cvar_t *v = Cvar_FindVarAfter("", 0); v; v = v->next) {
		text(v->name);
		text(v->string);
		number(v->flags);
		rec(&v->value, sizeof v->value);
		number(v->integer);
	}
	number(-1);
	for (int i = 0; probes[i]; ++i) {
		number(Cmd_Exists(probes[i]));
		number(Cmd_CheckCommand(probes[i]));
		number(Cmd_AliasExists(probes[i]));
	}
	number(cmd_source);
	printf("\t%zu\t%016" PRIx64 "\n", bytes, hash);
}

static void begin(const char *op, const char *arg)
{
	printf("%s\t", op);
	for (; *arg; ++arg) {
		if (*arg == '\n') printf("\\n");
		else if (*arg == '\t') printf("\\t");
		else { assert(*arg != '\\'); putchar(*arg); }
	}
	hash = UINT64_C(14695981039346656037);
	bytes = 0;
}

#define STEP(op, arg, action) do { begin(op, arg); action; state(); } while (0)
#define INIT() STEP("init", "", Cmd_Init())
#define BUF() STEP("buffer", "", Cbuf_Init())
#define ADD(s) STEP("add", s, Cbuf_AddText(s))
#define EXEC(s) STEP("exec", s, Cmd_ExecuteString(s, src_command))
#define DRAIN() STEP("drain", "", Cbuf_Execute())
#define FILES(s) STEP("file", s, set_file(s))
#define VAR(s) STEP("var", s, add_var(s))
#define ARGS(s) STEP("args", s, set_args(s))
#define REGISTER(s) STEP("register", s, Cmd_AddCommand(s, echo_cmd))
static void echo_cmd(void) { CON_Printf(0, "echo-ran\n"); }
static void migrate(void) { number((int)Cvar_FindVarAfter("", 0)->value); }

// Only the C generator unwinds with longjmp. The replay observes fatal errors
// in fresh processes, and keeps testing the registry in the surviving parent.
static jmp_buf guard;
static int armed;
static char error[256];
FUNC_NORETURN void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(error, sizeof error, fmt, ap);
	va_end(ap);
	if (!armed) { fprintf(stderr, "%s\n", error); abort(); }
	longjmp(guard, 1);
}

static void fatal(const char *op, void (*call)(void))
{
	armed = 1;
	if (setjmp(guard) == 0) {
		call();
		abort();
	}
	armed = 0;
	STEP(op, error, text(error));
}
static void late(void) { Cmd_AddCommand("latecommand", echo_cmd); }
static void null_parm(void) { Cmd_CheckParm(NULL); }

static void init(void) { INIT(); BUF(); INIT(); }
static void tokenize(const char *s)
{
	begin("token", s);
	Cmd_TokenizeString(s);
	text(Cmd_Args()); // borrowed from s, not valid after buffered execution
	state();
}
static void tokens(void)
{
	const char *cases[] = { "", " ", "one", "one two three", "   spaced\ttabs  ",
		"\"quoted string\" tail", "a // comment\nb", "a /* block */ b", "\nsecond",
		"cmd arg1;arg2", "\"unterminated", "caret\"with space\"", NULL };
	for (int i = 0; cases[i]; i++) tokenize(cases[i]);
	char big[1024] = "";
	for (int i = 0; i < 82; ++i) sprintf(big + strlen(big), "t%d ", i);
	tokenize(big);
}
static void buffer(void)
{
	BUF();
	ADD("echo a\n"); ADD("echo b;echo c\n"); ADD("echo \"d;e\"\n"); DRAIN();
	STEP("insert", "echo f\n", Cbuf_InsertText("echo f\n")); DRAIN();
	ADD("wait\necho g\n"); DRAIN(); DRAIN();
	STEP("clear", "", Cbuf_Clear());
	// Repeat with the builtins actually registered. The pre-init case above
	// exercises unknown-command diagnostics, not the wait/frame boundary.
	INIT(); ADD("echo a;wait;echo \"b;c\"\n"); DRAIN(); DRAIN();
}
static void aliases(void)
{
	BUF(); INIT();
	EXEC("alias"); EXEC("alias greet echo hello"); EXEC("alias greet");
	EXEC("alias greet echo goodbye"); EXEC("greet"); DRAIN(); EXEC("alias nosuch");
	EXEC("alias xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx echo x");
	EXEC("unalias greet"); EXEC("unalias nosuch"); STEP("unaliasall", "", Cmd_Unaliasall_f());
	EXEC("alias a1 echo one"); EXEC("alias a2 echo two"); STEP("unaliasall", "", Cmd_Unaliasall_f());
}
static void dispatch(void)
{
	const char *legacy[] = { "gl_ztrick", "gl_max_size", "sys_delay", "r_transwater",
		"_windowed_mouse", "vid_stretch_by_2", "vid_config_y", "vid_config_x",
		"_vid_default_mode_win", "_vid_default_mode", "_vid_wait_override",
		"vid_nopageflip", "sys_quake2", NULL };
	BUF(); INIT(); REGISTER("harnesscmd");
	EXEC("harnesscmd arg1 arg2"); EXEC("HarnessCmd"); REGISTER("harnesscmd");
	REGISTER("cfg_enginedefaults");
	for (int i = 0; legacy[i]; i++) {
		char line[64];
		snprintf(line, sizeof line, "%s 1", legacy[i]);
		EXEC(line);
	}
	EXEC("nosuchcommand x"); EXEC(""); EXEC("harnesscmd -width 320 +height 200");
	STEP("parm", "-width", number(Cmd_CheckParm("-width")));
	STEP("parm", "+height", number(Cmd_CheckParm("+height")));
	STEP("parm", "-nosuch", number(Cmd_CheckParm("-nosuch")));
	fatal("nullparm", null_parm);
}
static void after_init(void)
{
	INIT(); REGISTER("earlycommand");
	host_initialized = true;
	fatal("late", late);
	host_initialized = false;
	REGISTER("latecommand");
}
static void startup(void)
{
	INIT(); STEP("script", "", text(Cmd_StartupScript()));
	FILES("hexen.rc"); STEP("script", "", text(Cmd_StartupScript()));
	ARGS("hexenwail -width 320"); STEP("stuff", "", Cmd_StuffCmds_f());
	ARGS("hexenwail +map demo1 +skill 3 -nosound"); STEP("stuff", "", Cmd_StuffCmds_f());
}
static void vm(void) { STEP("vm", "", run_vm_commands()); }

#ifndef SERVERONLY
static void mod_switch(void)
{
	BUF(); INIT(); VAR("midi_volume 0"); ARGS("hexenwail +mark_args +midi_volume -1 -window");
	FILES("default alias mark_config \"alias from_config echo\"\n");
	FILES("config midi_volume 50\nmark_config\nalias mark_autoexec \"alias from_autoexec echo\"\n");
	FILES("autoexec mark_autoexec\nalias mark_args \"alias from_args echo\"\n");
	STEP("boot", "", Cbuf_AddText(Cmd_StartupScript())); DRAIN();
	assert(Cmd_AliasExists("from_config") && Cmd_AliasExists("from_autoexec") && Cmd_AliasExists("from_args"));
	assert(!strcmp(Cvar_VariableString("midi_volume"), "-1"));
	FILES("hexen.rc alias from_mod echo\n"); FILES("default alias unwanted echo\n");
	STEP("boot", "", Cbuf_AddText(Cmd_StartupScript())); DRAIN();
	assert(Cmd_AliasExists("from_mod") && !Cmd_AliasExists("unwanted"));
}
static void lists(void)
{
	const char *buf[MAX_MATCHES];
	INIT(); REGISTER("harnesscmd"); EXEC("alias ha echo hello");
	STEP("commands", "", number(ListCommands(NULL, NULL, 0)));
	STEP("commands", "cmd", number(ListCommands("cmd", NULL, 0)));
	begin("matches", "cmd");
	int n = ListCommands("cmd", buf, 0);
	number(n);
	for (int i = 0; i < n; i++) text(buf[i]);
	state();
	STEP("cvars", "", number(ListCvars(NULL, NULL, 0)));
	STEP("cvars", "cfg_", number(ListCvars("cfg_", NULL, 0)));
	STEP("aliases", "", number(ListAlias(NULL, NULL, 0)));
	STEP("aliases", "ha", number(ListAlias("ha", NULL, 0)));
	EXEC("cmdlist"); EXEC("cvarlist cfg_"); EXEC("aliaslist"); EXEC("apropos harness"); EXEC("find cfg_");
}
#elif defined(H2W)
static void null_handler(void)
{
	INIT(); STEP("null", "forwarded", Cmd_AddCommand("forwarded", NULL)); EXEC("forwarded arg");
}
#endif

#define DEFAULTS() do { ADD("exec default.cfg\n"); DRAIN(); } while (0)
#define BOTH() do { ADD("exec default.cfg\nexec config.cfg\n"); DRAIN(); } while (0)
#define CONFIG() do { ADD("exec config.cfg\n"); DRAIN(); } while (0)
static void defaults(void)
{
	BUF(); INIT(); VAR("bgmtype midi"); VAR("bgm_extmusic 1"); VAR("viewsize 110");
	FILES("default pak0"); EXEC("bgm_extmusic 0"); DEFAULTS();
	EXEC("viewsize 120"); BOTH();
	FILES("default pak3"); EXEC("bgm_extmusic 0"); DEFAULTS();
	FILES("default aug97"); EXEC("bgm_extmusic 0"); DEFAULTS();
	FILES("default bgmtype cd\nviewsize 100\n"); EXEC("bgmtype midi"); DEFAULTS();
	FILES("default near"); EXEC("bgmtype midi"); DEFAULTS();
	FILES("default pak0"); FILES("config bgmtype \"cd\"\nbgm_extmusic \"0\"\nviewsize \"130\"\n"); BOTH();
	FILES("config"); EXEC("bgm_extmusic 1"); EXEC("cfg_enginedefaults 0"); BOTH();
	EXEC("cfg_enginedefaults 1");
	FILES("config bgmtype \"cd\"\nbgm_extmusic \"0\"\n");
	FILES("shared bgmtype \"midi\"\nbgm_extmusic \"1\"\n"); BOTH();
	FILES("shared"); EXEC("bgmtype midi"); CONFIG();
}
static void hook(void)
{
	BUF(); INIT(); VAR("bgmtype midi"); VAR("bgm_cfgversion 1");
#if !defined(SERVERONLY) && !defined(_NO_SOUND)
	STEP("hook", "bgm_cfgmigrate", Cmd_AddCommand("bgm_cfgmigrate", migrate));
#endif
	FILES("config bgmtype \"cd\"\n"); CONFIG();
	FILES("config bgmtype \"cd\"\nbgm_cfgversion \"1\"\n"); CONFIG();
	FILES("config large"); CONFIG();
	assert(!strcmp(Cvar_VariableString("bgmtype"), "midi"));
	EXEC("bgm_cfgversion 1"); FILES("config"); CONFIG();
	EXEC("cfg_enginedefaults 0"); FILES("config bgmtype \"cd\"\n"); CONFIG();
	EXEC("cfg_enginedefaults 1"); FILES("config"); FILES("default bgmtype cd\n"); DEFAULTS();
}

static void scenario(const char *name, void (*run)(void))
{
	fflush(stdout);
	pid_t pid = fork();
	if (pid < 0) abort();
	if (!pid) {
		printf("case %s\n", name);
		memset(arena, 0xee, sizeof arena);
		Memory_Init(arena, sizeof arena);
		run();
		exit(0);
	}
	int status;
	if (waitpid(pid, &status, 0) != pid || status != 0) {
		fprintf(stderr, "failed C fixture: %s\n", name);
		exit(1);
	}
}

int main(void)
{
	printf("layout %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %d %d\n",
		sizeof(cmd_function_t), _Alignof(cmd_function_t), offsetof(cmd_function_t, next),
		offsetof(cmd_function_t, name), offsetof(cmd_function_t, function),
		sizeof(cmdalias_t), _Alignof(cmdalias_t), offsetof(cmdalias_t, next),
		offsetof(cmdalias_t, name), offsetof(cmdalias_t, value), MAX_ARGS, MAX_ALIAS_NAME);
	scenario("init", init);
	scenario("tokens", tokens);
	scenario("buffer", buffer);
	scenario("aliases", aliases);
	scenario("dispatch", dispatch);
	scenario("vm", vm);
	scenario("startup", startup);
	scenario("after_init", after_init);
	scenario("defaults", defaults);
	scenario("hook", hook);
#ifndef SERVERONLY
	scenario("mod_switch", mod_switch);
	scenario("lists", lists);
#elif defined(H2W)
	scenario("null_handler", null_handler);
#endif
	return 0;
}
