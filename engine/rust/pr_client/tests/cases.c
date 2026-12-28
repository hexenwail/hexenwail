/* SPDX-License-Identifier: GPL-2.0-or-later
 * Shared inputs and host observations only. Each executable contains one
 * renderer and one implementation of the loader, VM and builtin table. */
#include <assert.h>
#include <setjmp.h>
#ifdef PR_EXEC_LIVE
#include "quakedef.h"
#include "cl_csqc.h"
cvar_t cl_nocsqc = {"cl_nocsqc", "0", CVAR_ARCHIVE};
#define HOST_CALLBACK(call) do { call; return 0; } while (0)
#define Host_Propagate(status) do { if (status) abort(); } while (0)
#include "cl_csqc_boundary.inc"
#undef Host_Propagate
#undef HOST_CALLBACK
int Host_TryPacketPrint(const char *s) { Con_Printf("%s", s); return 0; }
int Host_TryPacketDebug(const char *s) { Con_DPrintf("%s", s); return 0; }
int Host_TryPacketAlloc(int bytes, const char *name, void **out)
{
    *out = Hunk_AllocName(bytes, name);
    return 0;
}
#include "cl_builtin_boundary.inc"
extern const builtin_t csqc_builtins[400];
enum { csqc_numbuiltins = 400 };
#else
#include "quakedef.h"
extern const builtin_t *csqc_builtins;
extern const int csqc_numbuiltins;
#include "original.c"
#include "builtins_original.c"
#endif

static struct image {
	dprograms_t header;
	dfunction_t functions[9];
	dstatement_t code[2];
	char names[16][32];
	float globals[64];
} image, original;
static float arena[64 + PR_GLOBALS_TAIL_SLACK];
static float server_globals[64];
static int self;
static dprograms_t server;
static dfunction_t outer;
static dstatement_t server_code;
static ddef_t server_field, server_global;
static char server_text[] = "server";
static const char *server_slots[] = {"sentinel"};
static jmp_buf stopped;
static enum { NORMAL, FAIL_HUD, FAIL_SHUTDOWN } failure;
static int aborts, calls;

client_state_t cl;
viddef_t vid;
long fs_filesize;
const builtin_t *pr_builtins;
int pr_numbuiltins, pr_argc, pr_xstatement;
dfunction_t *pr_xfunction;
qboolean pr_trace;
cvar_t pr_checkextension;

static void check_server(void)
{
	assert(!in_csqc && progs == &server && pr_globals == server_globals);
	assert(pr_crc == 123 && sv_globals.self == &self && pr_builtins == NULL);
	assert(pr_xfunction == &outer && pr_xstatement == 1234 && pr_argc == 7 && pr_trace);
	pr_vmstate_t s;
	PR_SaveVMState(&s);
	assert(s.functions == &outer && s.statements == &server_code);
	assert(s.fielddefs == &server_field && s.globaldefs == &server_global);
	assert(s.is_v6 && s.edict_size == 456 && !s.numbuiltins);
	assert(s.strings == server_text && s.stringssize == sizeof(server_text));
	assert(s.knownstrings == server_slots && s.numknownstrings == 1 && s.maxknownstrings == 1);
	assert(!memcmp(&original, &image, sizeof(image)));
}

static void checkpoint(const char *stage)
{
	check_server();
	const pr_vmstate_t *s = &csqc_state;
	if (csqc_active) {
		assert(s->progs == &image.header && s->globals == arena);
		assert(s->functions == image.functions && s->statements == image.code);
		assert(s->strings == image.names[0] && s->stringssize == sizeof(image.names));
		assert(s->builtins == csqc_builtins && s->numbuiltins == csqc_numbuiltins);
		assert(!s->is_v6 && !s->sv_globals.self && !s->xfunction && !s->xstatement && !s->trace);
	} else {
		assert(!s->progs && !s->globals && !s->knownstrings && !s->builtins);
	}
	printf("state %s active %d calls %d aborts %d crc %u edict %d argc %d slots %d/%d\n",
		stage, csqc_active, calls, aborts, s->crc, s->edict_size, s->argc,
		s->numknownstrings, s->maxknownstrings);
}

void PR_AbortExecution(void)
{
	aborts++;
	checkpoint("abort");
}

static FUNC_NORETURN void fail(const char *fmt, va_list ap)
{
	assert(failure && in_csqc && csqc_active);
	vprintf(fmt, ap);
	putchar('\n');
	CL_AbortCSProgs();
	longjmp(stopped, 1);
}

void Host_Error(const char *fmt, ...)
{
	va_list ap;
	printf("error Host_Error: ");
	va_start(ap, fmt);
	fail(fmt, ap);
}

void PR_RunError(const char *fmt, ...)
{
	va_list ap;
	printf("error PR_RunError: ");
	va_start(ap, fmt);
	fail(fmt, ap);
}

void Sys_Error(const char *fmt, ...) { (void)fmt; abort(); }
void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	printf("console %u: ", flags);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
}

qboolean FS_FileExists(const char *path, unsigned *id)
{
	assert(!id && !strcmp(path, "csprogs.dat"));
	return true;
}

byte *FS_LoadHunkFile(const char *path, unsigned *id)
{
	assert(!id && !strcmp(path, "csprogs.dat"));
	fs_filesize = sizeof(image);
	memcpy(&original, &image, sizeof(image));
	printf("image v%d fields %d globals %d@%d op %u entries %d %d %d %d %d crc %u\n",
		image.header.version, image.header.entityfields, image.header.numglobals,
		image.header.ofs_globals, image.code[0].op, image.functions[1].s_name,
		image.functions[2].s_name, image.functions[3].s_name, image.functions[4].s_name,
		image.functions[5].s_name, CRC_Block((byte *)&image, sizeof(image)));
	return (byte *)&image;
}

void *Hunk_AllocName(int size, const char *name)
{
	assert(!strcmp(name, "csqcglob") && size == sizeof(arena));
	printf("hunk %s %d\n", name, size);
	memset(arena, 0, sizeof(arena));
	return arena;
}

/* Argument trace at the reentrant host entry boundary. During failures,
 * grow the live string table before abandoning the interrupted image. */
void PR_ExecuteProgram(func_t function, const char *name)
{
	assert(in_csqc && csqc_active && progs == &image.header && pr_globals == arena);
	assert(!sv_globals.self && !pr_xfunction && !pr_xstatement && !pr_trace);
	assert(pr_builtins == csqc_builtins && pr_numbuiltins == csqc_numbuiltins);
	assert(!strcmp(PR_GetString(pr_functions[function].s_name), name));
	pr_vmstate_t s;
	PR_SaveVMState(&s);
	assert(s.statements == image.code && s.functions == image.functions);
	assert(s.strings == image.names[0] && s.stringssize == sizeof(image.names));
	assert(s.fielddefs == (ddef_t *)&image && s.globaldefs == (ddef_t *)&image);
	printf("context builtins %d slots %d/%d globals %u\n", s.numbuiltins,
		s.numknownstrings, s.maxknownstrings, CRC_Block((byte *)arena, sizeof(arena)));
	printf("enter %s fn %d argc %d edict %d crc %u", name, function, pr_argc, pr_edict_size, pr_crc);
	for (int i = OFS_PARM0; i <= OFS_PARM2; ++i) printf(" %08x", (unsigned)G_INT(i));
	putchar('\n');
	calls++;
	if (function == 1) assert(!strcmp(G_STRING(OFS_PARM1), ENGINE_NAME));
	if (function == 5) assert(!G_FLOAT(OFS_PARM1) && pr_argc == 2);
	if (function == 4) assert(G_FLOAT(OFS_PARM1) == 1 && pr_argc == 2);
	if ((failure == FAIL_HUD && function == 5) || (failure == FAIL_SHUTDOWN && function == 2)) {
		G_FLOAT(OFS_PARM0) = 33;
		pr_builtins[26]();
		assert(!strcmp(G_STRING(OFS_RETURN), "33"));
		printf("temporary %08x [%s]\n", (unsigned)G_INT(OFS_RETURN), G_STRING(OFS_RETURN));
		if (failure == FAIL_HUD) pr_builtins[319]();
		G_INT(OFS_PARM0) = 32;
		G_INT(OFS_PARM1) = 9999;
		pr_argc = 2;
		pr_builtins[1](); /* first argument must print before the second fails */
		abort();
	}
}

static qpic_t sprite = {.width = 43, .height = 51};
qpic_t *Draw_CachePic(const char *name)
{
	printf("cache %s\n", name);
	return !strcmp(name, "pic") ? &sprite : NULL;
}
void Draw_Pic(int x, int y, qpic_t *pic) { assert(pic == &sprite); printf("pic %d %d\n", x, y); }
void Draw_AlphaPic(int x, int y, qpic_t *pic, float a)
{
	assert(pic == &sprite);
	printf("alpha %d %d %a\n", x, y, a);
}
void Draw_SubPic(int x, int y, qpic_t *pic, int sx, int sy, int w, int h)
{
	assert(pic == &sprite);
	printf("sub %d %d %d %d %d %d\n", x, y, sx, sy, w, h);
}
void Draw_Character(int x, int y, unsigned n) { printf("char %d %d %u\n", x, y, n); }
void Draw_String(int x, int y, const char *s) { printf("text %d %d %s\n", x, y, s); }
void Draw_Fill(int x, int y, int w, int h, int color) { printf("fill %d %d %d %d %d\n", x, y, w, h, color); }
#ifdef GLQUAKE
void GL_SetScissor(int x, int y, int w, int h) { printf("clip %d %d %d %d\n", x, y, w, h); }
void GL_ResetScissor(void) { puts("reset"); }
#endif
float Cvar_VariableValue(const char *name) { printf("cvar %s\n", name); return -1.25f; }
void Cbuf_AddText(const char *s) { printf("cmd %s\n", s); }
int PR_FindExtensionByName(const char *s) { printf("find %s\n", s); return 9; }
void PR_ExtensionAsked(int e, const char *s) { printf("ask %d %s\n", e, s); }

static void builtin(int n)
{
	G_FLOAT(OFS_RETURN) = 77;
	G_FLOAT(OFS_RETURN + 1) = 78;
	G_FLOAT(OFS_RETURN + 2) = 79;
	float args[24];
	memcpy(args, &G_FLOAT(OFS_PARM0), sizeof(args));
	pr_builtins[n]();
	assert(!memcmp(args, &G_FLOAT(OFS_PARM0), sizeof(args)));
	printf("#%d %08x %08x %08x", n, (unsigned)G_INT(1), (unsigned)G_INT(2), (unsigned)G_INT(3));
	if (n == 26 || n == 27 || n == 115 || n == 116 || n == 317 || n == 332 || n == 348)
		printf(" [%s]", G_STRING(OFS_RETURN));
	putchar('\n');
}

static void builtins(void)
{
	static scoreboard_t score = {.name = "Ada", .frags = -5, .colors = 0xa4, .playerclass = 2.25f};
	cl.maxclients = 1;
	cl.scores = &score;
	cl.stats[0] = 0x7fc01234;
	cl.stats[MAX_CL_STATS - 1] = -42;
	CSQC_SwitchToCSQC();
	pr_argc = 3;
	G_INT(OFS_PARM0) = 32;
	G_INT(OFS_PARM1) = 64;
	G_INT(OFS_PARM2) = 96;
	builtin(1); builtin(45); builtin(46); builtin(99);
	pr_checkextension.value = 1;
	builtin(99); builtin(114); builtin(115); builtin(327);
	G_FLOAT(OFS_PARM1) = -4; G_FLOAT(OFS_PARM2) = 2;
	builtin(116);
	G_FLOAT(OFS_PARM1) = 3; G_FLOAT(OFS_PARM2) = -1;
	builtin(116);
	G_FLOAT(OFS_PARM1) = 200;
	builtin(116);
	G_FLOAT(OFS_PARM0) = -9.75f; G_FLOAT(OFS_PARM0 + 1) = 4.9f; G_FLOAT(OFS_PARM0 + 2) = 13;
	builtin(26); builtin(27);
	G_FLOAT(OFS_PARM0) = -9;
	builtin(26);
	G_FLOAT(OFS_PARM1) = 65.75f;
	builtin(320);
	G_INT(OFS_PARM1) = 32;
	builtin(321); builtin(326);
	for (int i = 0; i < 2; ++i) {
		int handle = i ? 64 : 32;
		G_INT(OFS_PARM0) = handle;
		builtin(316); builtin(317); builtin(318);
		G_FLOAT(OFS_PARM0) = -9.5f;
		G_INT(OFS_PARM1) = G_INT(OFS_PARM2) = handle;
		G_FLOAT(OFS_PARM3) = 0.25f; G_FLOAT(OFS_PARM3 + 1) = 0.625f;
		G_FLOAT(OFS_PARM4) = 0.75f; G_FLOAT(OFS_PARM4 + 1) = 0.4f;
		builtin(328); builtin(322);
		G_FLOAT(OFS_PARM4) = 1;
		builtin(322);
		G_FLOAT(OFS_PARM4) = -2;
		builtin(322);
	}
	G_FLOAT(OFS_PARM1) = 18.9f; G_FLOAT(OFS_PARM1 + 1) = 11.5f;
	for (int n = 0; n < 4; ++n) {
		for (int i = 0; i < 3; ++i) G_FLOAT(OFS_PARM2 + i) = i >= n ? 0.75f : 0.5f;
		builtin(323);
	}
	G_FLOAT(OFS_PARM2) = 12.3f; G_FLOAT(OFS_PARM3) = 27.7f;
	builtin(324); builtin(325);
	int indices[] = {-1, 0, MAX_CL_STATS - 1, MAX_CL_STATS};
	for (int i = 0; i < 4; ++i) {
		G_FLOAT(OFS_PARM0) = indices[i];
		builtin(330); builtin(331);
	}
	builtin(332);
	for (int i = -1; i <= 1; ++i) {
		G_FLOAT(OFS_PARM0) = i;
		for (int key = 3; key < 8; ++key) {
			G_INT(OFS_PARM1) = key * 32;
			builtin(348);
		}
	}
	CSQC_SwitchToServer();
	check_server();
}

static void fixture(void)
{
	image = (struct image){
		.header = {.version = 7, .entityfields = 17,
			.ofs_functions = offsetof(struct image, functions), .numfunctions = 9,
			.ofs_statements = offsetof(struct image, code), .numstatements = 2,
			.ofs_strings = offsetof(struct image, names), .numstrings = sizeof(image.names),
			.ofs_globals = offsetof(struct image, globals), .numglobals = 64},
		.names = {"", "hello", "pic", "name", "frags", "colors", "playerclass", "bad",
			"CSQC_Init", "CSQC_Shutdown", "CSQC_DrawHud", "CSQC_DrawScores", "CSQC_DrawHudX"}
	};
	for (int i = 1; i <= 4; ++i) image.functions[i].s_name = (7 + i) * 32;
	image.functions[5].s_name = image.functions[3].s_name; /* duplicate name */
	image.functions[6].s_name = -1;
	image.functions[7].s_name = sizeof(image.names);
	image.functions[8] = (dfunction_t){ .first_statement = -26, .s_name = 10 * 32 };
}

/* A separate, unfrozen parameter sweep for the Rust lifecycle model. */
static void matrix(void)
{
	for (int mask = 0; mask < 16; ++mask) {
		float version = ENGINE_VERSION;
		unsigned bits;
		memcpy(&bits, &version, sizeof(bits));
		printf("matrix %d %08x\n", mask, bits);
		fixture();
		/* Legacy hcc may read three words starting at the last global. */
		image.code[0].op = OP_RETURN;
		image.code[0].a = image.header.numglobals - 1;
		for (int i = 1; i <= 4; ++i)
			if (!(mask & (1 << (i - 1)))) image.functions[i].s_name = 0;
		image.functions[5].s_name = image.functions[3].s_name;
		vid.width = 320 + mask;
		vid.height = 480 - mask;
		CL_LoadCSProgs();
		int loaded = csqc_active;
		CL_AbortCSProgs(); /* server error must not unload a client */
		int retained = csqc_active;
		int hud = CSQC_DrawHud();
		check_server();
		int scores = CSQC_DrawScores();
		check_server();
		CL_ShutdownCSProgs();
		checkpoint("shutdown");
		printf("outcome %d %d %d %d %d %d\n", loaded, retained, hud, scores, csqc_active, aborts);
	}
}

int main(int argc, char **argv)
{
#ifndef PR_EXEC_LIVE
	CSQC_InitBuiltins();
#endif
	vid.width = 1280; vid.height = 720;
	pr_vmstate_t state = {.progs = &server, .globals = server_globals, .crc = 123,
		.functions = &outer, .statements = &server_code, .is_v6 = true, .edict_size = 456,
		.fielddefs = &server_field, .globaldefs = &server_global,
		.strings = server_text, .stringssize = sizeof(server_text),
		.knownstrings = server_slots, .numknownstrings = 1, .maxknownstrings = 1,
		.sv_globals.self = &self, .xfunction = &outer, .xstatement = 1234, .argc = 7, .trace = true};
	PR_RestoreVMState(&state);
	if (argc == 2 && !strcmp(argv[1], "--matrix")) {
		matrix();
		return 0;
	}
	assert(argc == 1);
	for (int n = 0; n < 7; ++n) {
		fixture();
		switch (n) {
		case 0: image.header.version = 6; break;
		case 1: image.header.entityfields = -1; break;
		case 2: image.header.entityfields = INT_MAX; break;
		case 3: image.header.numglobals = RESERVED_OFS - 1; break;
		case 4: image.functions[3].s_name = image.functions[5].s_name = 12 * 32; break;
		case 5: image.code[0].op = 999; break;
		case 6: image.header.ofs_globals = -1; break;
		}
		CL_LoadCSProgs();
		assert(!csqc_active && !CSQC_DrawHud() && !CSQC_DrawScores() && !calls);
		checkpoint("reject");
	}
	fixture();
	CL_LoadCSProgs();
	assert(csqc_active && calls == 1);
	checkpoint("init");
	assert(CSQC_DrawHud());
	checkpoint("hud");
	assert(CSQC_DrawScores());
	checkpoint("scores");
	builtins();
	checkpoint("builtins");
	CL_ShutdownCSProgs();
	assert(!csqc_active && calls == 4);
	checkpoint("shutdown");
	fixture();
	image.functions[1].s_name = image.functions[2].s_name = image.functions[4].s_name = 0;
	CL_LoadCSProgs();
	assert(CSQC_DrawHud() && !CSQC_DrawScores() && calls == 5);
	checkpoint("hud-only");
	CL_ShutdownCSProgs();
	assert(!csqc_active && calls == 5);
	checkpoint("shutdown");
	for (failure = FAIL_HUD; failure <= FAIL_SHUTDOWN; ++failure) {
		fixture();
		CL_LoadCSProgs();
		checkpoint("init");
		if (!setjmp(stopped)) {
			if (failure == FAIL_HUD) CSQC_DrawHud();
			else CL_ShutdownCSProgs();
			abort();
		}
		checkpoint("recovered");
		assert(!csqc_active && !csqc_state.progs && !csqc_state.knownstrings);
		CL_ShutdownCSProgs();
		checkpoint("shutdown");
	}
	assert(aborts == 2 && calls == 9);
	return 0;
}
