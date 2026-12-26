/* SPDX-License-Identifier: GPL-2.0-or-later
 * #1667: two independent processes run the same loaded fixture. In the C
 * reference, PR_ExecuteProgram calls a C builtin and reenters directly. The
 * experiment replaces that path with Rust server -> C driver -> Rust poll
 * (returns) -> C builtin -> Rust movement -> C driver -> Rust poll ...
 * No production callers are migrated. Movement, touch and shutdown are
 * witnesses for their contracts, not engine physics or a live client. */
#include <setjmp.h>
#include "quakedef.h"

/* Keep the oracle's fatal recorder in front of the actual host body. In HW
 * the shared header aliases Host_Error to SV_Error. */
#ifdef H2W
#define SV_Error oracle_error
#else
#define Host_Error oracle_error
#endif
FUNC_NORETURN void oracle_error(const char *, ...);
#define main oracle_main
#include "../../pr_exec/tests/oracle.c"
#undef main
#define SV_StartSound reference_sound
#include "sv_sound_target.inc"
#undef SV_StartSound
#ifdef H2W
/* Keep the name in __func__ without colliding with the live Rust export. */
extern int SV_ModelIndex(const char *) __asm__("C_SV_ModelIndex");
#include "model.inc"
#endif
#ifdef H2W
#undef SV_Error
#else
#undef Host_Error
#endif

/* By-value C/Rust ABI. ENTRY_ERROR and CALLBACK_ERROR originate in C and
 * must pass unchanged through every intervening caller. */
enum { DONE, BUILTIN, RUN_ERROR, ENTRY_ERROR, CALLBACK_ERROR, EFFECT_ERROR, SOUND_ERROR, MODEL_ERROR };
struct action { int tag, value; };
struct invocation { int pc, exit_depth; };
struct entities { int self, other; };
extern struct action server(void);
extern struct action movement(int touch);
extern struct action poll_vm(struct invocation *, int, _Bool, const int *);

static enum { RESUME, ENTRY, INNER, CALLBACK, IMAGE, IMAGE_ERROR, EFFECT_OK, EFFECT_BAD,
              EFFECT_FULL, SOUND_BAD, MODEL_BAD, CASE_COUNT } test;
static int protocol, live, handed_off;
static int self = 11, other = 12;
static char events[32];
static size_t count;
static float moved[4096];
enum { slot = 60, callee = 40 };

#ifndef SERVERONLY
#include "cl_csqc.h"
static struct image client_image;
#include "csqc.inc"
#endif

void frame(int delta)
{
	live += delta;
	CHECK(live >= 0 && live <= 3);
}

_Noreturn void bad_depth(void) { abort(); }

static void event(char name, int callers)
{
	CHECK(live == (protocol ? callers : 0));
	CHECK(count + 1 < sizeof(events));
	events[count++] = name;
	printf("%c image=%hu fn=%td pc=%d argc=%d stack=%d/%d slot=%.0f ret=%.0f self=%d other=%d\n",
	       name, pr_crc, pr_xfunction ? pr_xfunction - pr_functions : -1,
	       pr_xstatement, pr_argc, pr_depth, localstack_used, pr_globals[slot],
	       pr_globals[OFS_RETURN], self, other);
}

struct entities replace_entities(struct entities next)
{
	struct entities saved = { *sv_globals.self, *sv_globals.other };
	*sv_globals.self = next.self;
	*sv_globals.other = next.other;
	return saved;
}

static struct action callback(void);
#include "helpers.inc"


/* Candidate adapter for this fixture only. Enter/Leave share the real C
 * stack; the two known one-word frames cannot hit their limits. The Rust
 * borrow ends before invoking a callback. In particular the published
 * pr_xstatement after a nested return is NOT the suspended cursor. */
struct action drive(int function)
{
	dfunction_t *f = &pr_functions[function];
	if (f->first_statement < 0)
		return (struct action){ ENTRY_ERROR, -f->first_statement };
	pr_trace = false;
	struct invocation inv = { .exit_depth = pr_depth };
	inv.pc = EnterFunction(f) + 1;
	for (;;) {
		const dstatement_t *st = &pr_statements[inv.pc];
		CHECK(st->op == OP_CALL0 || st->op == OP_CALL1 || st->op == OP_RETURN);
		pr_xstatement = inv.pc;
		pr_xfunction->profile++;
		struct action a = poll_vm(&inv, pr_depth, st->op == OP_RETURN,
		                          (const int *)(pr_globals + st->a));
		if (a.tag == DONE) {
			CHECK(st->op == OP_RETURN);
			/* Only the first word is nonzero in either return triple. */
			put_int(OFS_RETURN, a.value);
			LeaveFunction();
			return a;
		}
		pr_argc = st->op - OP_CALL0;
		if (a.tag != BUILTIN) return a;
		CHECK(a.value == 7 && pr_functions[a.value].first_statement == -1);
		a = callback();
		if (a.tag != DONE) return a;
	}
}

static struct action callback(void)
{
	if (pr_xfunction == &pr_functions[2]) {
		/* Image selection reenters directly, not via movement. */
		event('B', test == IMAGE ? 1 : 2);
		CHECK(pr_depth == 2 && localstack_used == 2 && pr_xstatement == 10);
		CHECK(pr_globals[slot] == (test == IMAGE ? 33 : 22));
		if (test == CALLBACK) {
			int detail = (int)pr_globals[slot];
			if (!protocol) oracle_error("callback %d", detail);
			return (struct action){ CALLBACK_ERROR, detail };
		}
		if (test >= EFFECT_OK) {
			struct action result = helper();
			if (result.tag != DONE) return result;
		}
		/* Replace backing storage and poison the former slot. A cached
		 * pointer on either resume will produce the wrong return word. */
		memcpy(moved, pr_globals, sizeof(moved));
		pr_globals[slot] = -999;
		pr_globals = moved;
		pr_globals[slot]++;
		return (struct action){ DONE, 0 };
	}

	event('W', 1);
	CHECK(pr_depth == 1 && localstack_used == 1 && pr_globals[slot] == 11);
	CHECK(pr_xstatement == 1 && pr_argc == 1);
	struct action a = { DONE, 0 };
#ifndef SERVERONLY
	if (test == IMAGE || test == IMAGE_ERROR) {
		CSQC_SwitchToCSQC();
		event('I', 1);
		CHECK(!sv_globals.self && !pr_xfunction && !pr_xstatement && !pr_argc);
		CHECK(pr_crc == 202 && pr_depth == 1 && localstack_used == 1);
		if (protocol) a = drive(2);
		else run_vm(2);
		if (a.tag != DONE) return a;
		CHECK(pr_globals == moved && pr_globals[slot] == -33 && pr_globals[OFS_RETURN] == 34);
		CSQC_SwitchToServer();
		CHECK(!in_csqc && csqc_state.globals == moved && pr_globals == server_image.words);
		CHECK(pr_xstatement == 1 && pr_argc == 1 && pr_crc == 101);
	} else
#endif
	{
		int touch = test == ENTRY ? 7 : 2;
		pr_globals[OFS_PARM0] = 22;
		if (protocol) a = movement(touch);
		else {
			struct entities saved = replace_entities((struct entities){ 31, 32 });
			run_vm(touch);
			replace_entities(saved);
		}
		if (a.tag != DONE) return a;
		CHECK(pr_globals == moved && pr_globals[OFS_RETURN] == 23);
		CHECK(pr_xstatement == 11 && pr_argc == 0);
	}
	event('R', 1);
	CHECK(pr_xfunction == &pr_functions[1] && pr_globals[slot] == 11);
	CHECK(pr_depth == 1 && localstack_used == 1 && sv_globals.self == &self);
	CHECK(self == 11 && other == 12);
	return a;
}

static void reference_builtin(void) { CHECK(callback().tag == DONE); }

#include "host_hooks.inc"

static void setup(void)
{
	reset_vm();
	hook = reference_builtin;
	fatal_hook = at_host;
	sv_globals.self = &self;
	sv_globals.other = &other;
	pr_crc = 101;
	pr_functions[1].parm_start = slot;
	pr_functions[1].locals = pr_functions[1].numparms = 1;
	pr_functions[1].parm_size[0] = 1;
	pr_functions[2] = pr_functions[1];
	pr_functions[2].first_statement = 10;
	pr_globals[slot] = -11;
	pr_globals[OFS_PARM0] = 11;
	put_int(callee, 7);
	/* CALL1's parameter already occupies OFS_PARM0. Both calls overlap
	 * the same local; only their saved stack words are distinct. */
	ins(1, OP_CALL1, callee, OFS_PARM0, 0);
	ins(2, OP_RETURN, slot, 0, 0);
	ins(10, OP_CALL0, test == INNER ? callee + 1 : callee, 0, 0);
	ins(11, OP_RETURN, slot, 0, 0);
#ifndef SERVERONLY
	sv.active = true;
	cls.state = ca_connected;
	cls.demonum = 123;
	if (test == IMAGE || test == IMAGE_ERROR) {
		static char strings[] = "\0client.hc\0draw";
		csqc_active = true;
		client_image = server_image;
		client_image.words[slot] = -33;
		client_image.words[OFS_PARM0] = 33;
		if (test == IMAGE_ERROR) client_image.code[10].a = callee + 1;
		csqc_state = (pr_vmstate_t){ .progs = &client_image.header,
			.functions = client_image.functions, .globals = client_image.words,
			.statements = client_image.code, .crc = 202, .strings = strings,
			.stringssize = sizeof(strings), .builtins = table, .numbuiltins = 2 };
	}
#endif
}

int main(int argc, char **argv)
{
	static const char *const names[CASE_COUNT] = { "resume", "entry", "inner", "callback", "image",
		"image-error", "effect-ok", "effect-bad", "effect-full", "sound-bad", "model-bad" };
	CHECK(argc == 3);
	protocol = !strcmp(argv[1], "protocol");
	CHECK(protocol || !strcmp(argv[1], "c"));
	for (test = RESUME; test < CASE_COUNT && strcmp(names[test], argv[2]); ++test) {}
	CHECK(test < CASE_COUNT);
	setup();
#ifndef SERVERONLY
	if (setjmp(host_abort)) {
		CHECK(cls.demonum == -1);
		event('J', 0);
		check_host();
		return 0;
	}
#endif
	if (!protocol) run_vm(1);
	else {
		struct action a = server();
		CHECK(!live);
		handed_off = 1;
		/* First point at which diagnostics may nonlocally transfer. Keep
		 * the failing image, stack and public context intact until here. */
		switch (a.tag) {
		case DONE: break;
		case ENTRY_ERROR:
			oracle_error("PR_ExecuteProgram: oracle is builtin #%d, not a QuakeC function", a.value);
		case RUN_ERROR: PR_RunError("NULL function");
		case CALLBACK_ERROR: oracle_error("callback %d", a.value);
		case EFFECT_ERROR: SvEffect_Finish(a.value); abort();
		case SOUND_ERROR: SvSound_Finish(a.value, sound_channel, sound_volume, sound_attenuation); abort();
		case MODEL_ERROR: oracle_error("%s", model_error);
		default: abort();
		}
	}
	event('D', 0);
	CHECK(!strcmp(events, test == IMAGE ? "WIBRD" : "WBRD"));
	CHECK(test == RESUME || test == IMAGE || test == EFFECT_OK);
	CHECK(!pr_depth && !localstack_used && !pr_xfunction && pr_xstatement == 2);
	CHECK(pr_globals[OFS_RETURN] == 11 && pr_globals[slot] == -11);
	CHECK(pr_functions[1].profile == 2 && pr_functions[2].profile == (test == IMAGE ? 0 : 2));
	CHECK(!diagnostic[0]);
	return 0;
}
