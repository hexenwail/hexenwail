/* SPDX-License-Identifier: GPL-2.0-or-later
 * Loaded-image oracle for PR_ExecuteProgram. No loader or engine startup. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "quakedef.h"

/* Keep __func__ (part of host diagnostics) intact. */
extern void PR_ExecuteProgram(func_t, const char *) __asm__("C_PR_ExecuteProgram");
#include "interpreter.inc"

#ifdef H2W
#define TARGET "hw"
#else
#define TARGET "h2"
#endif
#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, TARGET " %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

server_t sv;
dprograms_t *progs;
dfunction_t *pr_functions;
dstatement_t *pr_statements;
float *pr_globals;
sv_globals_t sv_globals;
int pr_edict_size, pr_numbuiltins;
unsigned short pr_crc;
qboolean is_progs_v6;
const builtin_t *pr_builtins;
static char *pr_strings;
static const char **pr_knownstrings;
static int pr_stringssize, pr_numknownstrings, pr_maxknownstrings;
static ddef_t *pr_fielddefs, *pr_globaldefs;
#include "switch.inc"

static qboolean quake;
#ifndef H2W
dprograms_t *pr_cross_image, *pr_qplayer_image;
qboolean sv_enttrace_on, qm_fixture_calls;
qboolean PR_InQuakeCode(void) { return quake; }
/* None of these optional routes is enabled in these fixtures. */
void SV_EntTraceCall(int n) { (void)n; abort(); }
void PR_CrossCall(func_t n) { (void)n; abort(); }
func_t PR_QuakePlayerEntry(func_t n) { (void)n; abort(); }
func_t PR_QuakePlayerCall(func_t n) { (void)n; abort(); }
qboolean ED_QuakeFixtureCall(int n) { (void)n; abort(); }
qboolean ED_QuakeFixtureEntry(int n) { (void)n; abort(); }
#endif

static char diagnostic[8192];
static void (*fatal_hook)(void);
static void (*hook)(void);
static void record(const char *fmt, va_list ap)
{
	size_t used = strlen(diagnostic);
	int n = vsnprintf(diagnostic + used, sizeof(diagnostic) - used, fmt, ap);
	CHECK(n >= 0 && (size_t)n < sizeof(diagnostic) - used);
}
void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	(void)flags;
	va_start(ap, fmt);
	record(fmt, ap);
	va_end(ap);
}
void Host_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	record(fmt, ap);
	va_end(ap);
	if (fatal_hook) fatal_hook();
	fprintf(stderr, "unexpected fatal: %s\n", diagnostic);
	abort();
}
void ED_Print(edict_t *ed) { (void)ed; abort(); }
const char *PR_GetString(int n) { CHECK(n >= 0 && n < pr_stringssize); return pr_strings + n; }
const char *PR_GlobalString(int n)
{
	static char text[32];
	snprintf(text, sizeof(text), "g%d", n);
	return text;
}
const char *PR_GlobalStringNoContents(int n) { return PR_GlobalString(n); }

static void builtin(void) { CHECK(hook); hook(); }
static const builtin_t table[] = { NULL, builtin };
static struct image {
	dprograms_t header;
	dfunction_t functions[8];
	dstatement_t code[128];
	float words[4096 + PR_GLOBALS_TAIL_SLACK];
} server_image;
static edict_t entities[2];

static void reset_vm(void)
{
	static char strings[] = "\0oracle.hc\0main";
	memset(&server_image, 0, sizeof(server_image));
	memset(entities, 0, sizeof(entities));
	memset(pr_stack, 0, sizeof(pr_stack));
	memset(localstack, 0, sizeof(localstack));
	pr_depth = localstack_used = 0;
	pr_vmstate_t state = {
		.progs = &server_image.header, .functions = server_image.functions,
		.statements = server_image.code, .globals = server_image.words,
		.strings = strings, .stringssize = sizeof(strings), .edict_size = sizeof(edict_t),
		.builtins = table, .numbuiltins = 2
	};
	PR_RestoreVMState(&state);
	progs->numfunctions = 8;
	progs->numstatements = 128;
	progs->numglobals = 4096;
	pr_functions[1].first_statement = 1;
	pr_functions[1].s_file = 1;
	pr_functions[1].s_name = 11;
	pr_functions[7].first_statement = -1;
	sv.edicts = entities;
	quake = false;
	hook = fatal_hook = NULL;
	diagnostic[0] = 0;
}
static void ins(int pc, int op, int a, int b, int c)
{
	pr_statements[pc] = (dstatement_t){ .op = op, .a = a, .b = b, .c = c };
}
static void put_int(int i, int value) { memcpy(pr_globals + i, &value, sizeof(value)); }
static void (*executor)(func_t, const char *) = PR_ExecuteProgram;
static void run_vm(int n) { executor(n, "oracle"); }

#ifdef VM_GENERATE
enum { generating = 1 };
#else
enum { generating = 0 };
#endif

/* Preserve all bits (including NaN payloads and signed zero) without
 * recording process addresses or thousands of untouched global words. */
static unsigned long long digest(const void *data, size_t length)
{
	const byte *p = data;
	uint64_t hash = UINT64_C(14695981039346656037);
	for (size_t i = 0; i < length; ++i)
		hash = (hash ^ p[i]) * UINT64_C(1099511628211);
	return hash;
}

/* A pointer-free result, suitable for comparing another interpreter. */
struct snapshot {
	float words[4096];
	int profile[8];
	int depth, locals, function, pc, argc;
	float nextthink;
};
static void capture(struct snapshot *s)
{
	memcpy(s->words, pr_globals, sizeof(s->words));
	for (int i = 0; i < 8; i++) s->profile[i] = pr_functions[i].profile;
	s->depth = pr_depth;
	s->locals = localstack_used;
	s->function = pr_xfunction ? pr_xfunction - pr_functions : -1;
	s->pc = pr_xstatement;
	s->argc = pr_argc;
	s->nextthink = entities[1].v.nextthink;
}

static void frame_record(void)
{
	struct snapshot s;
	capture(&s);
	printf("frame %016llx %016llx %d %d %d %d %d %016llx\n",
	       digest(s.words, sizeof(s.words)), digest(s.profile, sizeof(s.profile)),
	       s.depth, s.locals, s.function, s.pc, s.argc, digest(&s.nextthink, sizeof(float)));
}
static void test_stores(void)
{
	struct snapshot result;
	float expected[4096] = {0};
	reset_vm();
	pr_globals[40] = 3;
	pr_globals[41] = 4;
	pr_globals[42] = 5;
	put_int(50, pr_edict_size);
	pr_globals[51] = 0.25f;
	float now = 12;
	sv_globals.time = &now;
	memcpy(expected, pr_globals, sizeof(expected));
	ins(1, OP_ADD_F, 40, 41, 40);
	ins(2, OP_STORE_V, 40, 41, 0); /* forward copy, not memmove */
	ins(3, OP_THINKTIME, 50, 51, 0);
	ins(4, OP_RETURN, 41, 0, 0);
	for (int i = 40; i <= 43; i++) expected[i] = 7;
	for (int i = 0; i < 3; i++) expected[OFS_RETURN + i] = 7;
	run_vm(1);
	capture(&result);
	CHECK(!memcmp(expected, result.words, sizeof(expected)));
	CHECK(result.profile[1] == 4 && result.nextthink == 12.25f);
	CHECK(!result.depth && !result.locals && result.function == -1 && result.pc == 4 && !result.argc);
	CHECK(!entities[0].v.nextthink);
}

#ifndef H2W
static void switch_image(void)
{
	pr_vmstate_t server, restored;
	struct image client = {0};
	pr_vmstate_t csqc = { .progs = &client.header, .functions = client.functions,
		.statements = client.code, .globals = client.words };
	PR_SaveVMState(&server);
	CHECK(pr_depth == 1 && localstack_used == 1 && server.xstatement == 1);
	PR_RestoreVMState(&csqc);
	progs->version = PROG_VERSION_V7;
	progs->numfunctions = 2;
	progs->numglobals = 4096;
	progs->numstatements = 128;
	/* CSQC_DrawHud(vector virtsize, float showscores) in its own image.
	 * Reuse the suspended server's local offsets, not its saved words. */
	pr_functions[1] = (dfunction_t){ .first_statement = 1, .parm_start = 60,
		.locals = 4, .numparms = 2, .parm_size = {3, 1} };
	pr_globals[60] = 23;
	pr_globals[OFS_PARM0] = 800;
	pr_globals[OFS_PARM0 + 1] = 600;
	pr_argc = 2;
	ins(1, OP_IF, 63, 2, 0);
	ins(2, OP_DIV_F, 60, 61, 40);
	ins(3, OP_RETURN, 40, 0, 0);
	executor(1, "CSQC_DrawHud");
	CHECK(client.words[OFS_RETURN] == 800.f / 600 && client.words[60] == 23);
	CHECK(!pr_builtins && !sv_globals.time && pr_argc == 2);
	frame_record();
	PR_RestoreVMState(&server);
	PR_SaveVMState(&restored);
	CHECK(restored.progs == &server_image.header && restored.globals == server_image.words);
	CHECK(restored.xfunction == &server_image.functions[1] && restored.xstatement == 1);
	CHECK(restored.builtins == table && restored.crc == 123 && restored.is_v6);
	CHECK(pr_depth == 1 && localstack_used == 1);
}
static void test_image(void)
{
	reset_vm();
	is_progs_v6 = true;
	pr_crc = 123;
	pr_functions[1].locals = 1;
	pr_functions[1].parm_start = 60;
	pr_globals[60] = -12;
	pr_globals[40] = 17;
	put_int(50, 7);
	hook = switch_image;
	ins(1, OP_CALL0, 50, 0, 0);
	ins(2, OP_RETURN, 40, 0, 0);
	run_vm(1);
	CHECK(pr_globals[OFS_RETURN] == 17 && !pr_depth && !localstack_used);
	CHECK(pr_globals[60] == -12 && !pr_argc);
	frame_record();
}
#endif

struct outcome { int pc, steps, status, detail; };
extern struct outcome VM_RunFlow(float *, size_t, const dstatement_t *, size_t, int);

#ifdef VM_COVERAGE
static byte observed[sizeof(pr_opnames) / sizeof(pr_opnames[0])];
void VM_Observed(unsigned short op)
{
	if (op < sizeof(observed)) observed[op] = 1;
}
#endif

#include "ops.inc"
#include "reentry.inc"
#include "limits.inc"
#include "flow.inc"
#include "arrays.inc"
#include "random.inc"
#include "frames.inc"
#include "entities.inc"
#include "bench.inc"
#ifdef VM_IMAGES
#include "images.inc"
#endif

/* Independent bit-truth probe for the release interpreter. */
static void truth_grid(void)
{
	for (int op = OP_IF; op <= OP_IFNOT; op++) {
		for (unsigned bit = 0; bit <= 32; bit++) {
			reset_flow(0);
			uint32_t value = bit ? UINT32_C(1) << (bit - 1) : 0;
			memcpy(pr_globals + 40, &value, sizeof(value));
			ins(1, op, 40, 2, 0);
			ins(2, OP_RETURN, OFS_RETURN, 0, 0);
			ins(3, OP_RETURN, OFS_RETURN, 0, 0);
			struct outcome r = VM_RunFlow(pr_globals, FLOW_WORDS, pr_statements, 4, 0);
			CHECK(!r.status && r.steps == 2);
			printf("%d %u %d\n", op == OP_IF, value, r.pc);
		}
	}
}

int main(int argc, char **argv)
{
	if (!generating && argc == 2 && !strcmp(argv[1], "--truth")) {
		truth_grid();
		return 0;
	}
	CHECK(argc == 1 || (argc == 2 && !strcmp(argv[1], "--bench")));
	if (generating) test_stores();
	test_ops();
	test_flow();
	test_arrays();
	test_random();
	test_frames();
	test_leaf_resume();
	test_entities();
#ifdef VM_COVERAGE
	for (size_t i = 0; i < sizeof(observed); i++) {
		if (!observed[i]) fprintf(stderr, "missing opcode %zu: %s\n", i, pr_opnames[i]);
		CHECK(observed[i]);
	}
	printf(TARGET ": exercised all %zu opcodes including explicit rejections\n", sizeof(observed));
#endif
	printf(TARGET ": VM oracle passed (edict %zu, statement %zu, function %zu bytes)\n",
	       sizeof(edict_t), sizeof(dstatement_t), sizeof(dfunction_t));
#ifdef VM_IMAGES
	test_bundled();
#endif
	if (!generating && argc == 2) benchmark();
	return 0;
}
