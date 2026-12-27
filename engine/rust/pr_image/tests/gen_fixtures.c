/* SPDX-License-Identifier: GPL-2.0-or-later
 * Record both target layouts, or exercise the production ABI separately. */
#include <inttypes.h>
#include "quakedef.h"
#include "pr_image.h"
#include "pr_animation.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%d: %s\n", __LINE__, #expr); exit(1); } } while (0)

dprograms_t *progs;
dfunction_t *pr_functions, *pr_xfunction;
dstatement_t *pr_statements;
float *pr_globals;
sv_globals_t sv_globals;
int pr_edict_size, pr_numbuiltins, pr_xstatement, pr_argc;
unsigned short pr_crc;
qboolean is_progs_v6, pr_trace;
const builtin_t *pr_builtins;
static char *pr_strings;
static const char **pr_knownstrings;
static int pr_stringssize, pr_numknownstrings, pr_maxknownstrings;
static ddef_t *pr_fielddefs, *pr_globaldefs;
static edict_t actor;
static int rng;
static float draw(void) { return ++rng * 0.25f; }
#undef PROG_TO_EDICT
#define PROG_TO_EDICT(n) (&actor)
#define PR_RandomFloat draw
#define Hunk_AllocName(bytes, name) calloc(1, bytes)
#ifdef PR_EXEC_LIVE
#include "bindings.inc"
#endif
#include "bodies.inc"

static uint64_t digest = UINT64_C(14695981039346656037);

static void feed(uint32_t bits)
{
	for (int i = 0; i < 4; ++i, bits >>= 8)
		digest = (digest ^ (bits & 255)) * UINT64_C(1099511628211);
}

static void number(float value)
{
	uint32_t bits;
	memcpy(&bits, &value, sizeof(bits));
	feed(bits);
}

static void finish(const char *kind, int id, int count)
{
	printf("%s %d %d %016" PRIx64 "\n", kind, id, count, digest);
	digest = UINT64_C(14695981039346656037);
}

/* Compare the live variables themselves: a swapped pair of bindings could
 * survive both directions of a round trip. Don't record process addresses. */
static void check_state(const pr_vmstate_t *s)
{
	CHECK(progs == s->progs && pr_functions == s->functions && pr_statements == s->statements);
	CHECK(pr_globals == s->globals && !memcmp(&sv_globals, &s->sv_globals, sizeof(sv_globals)));
	CHECK(pr_edict_size == s->edict_size && is_progs_v6 == s->is_v6 && pr_crc == s->crc);
	CHECK(pr_strings == s->strings && pr_stringssize == s->stringssize);
	CHECK(pr_knownstrings == s->knownstrings && pr_maxknownstrings == s->maxknownstrings);
	CHECK(pr_numknownstrings == s->numknownstrings);
	CHECK(pr_fielddefs == s->fielddefs && pr_globaldefs == s->globaldefs);
	CHECK(pr_builtins == s->builtins && pr_numbuiltins == s->numbuiltins);
	CHECK(pr_xfunction == s->xfunction && pr_xstatement == s->xstatement);
	CHECK(pr_argc == s->argc && pr_trace == s->trace);
}

static void image(void)
{
	/* Include the sign boundary, backward jumps, high addresses and byte
	 * offsets whose top two bytes are nonzero. */
	enum { count = 65536 };
	ddef_v6_t *defs = calloc(count, sizeof(*defs));
	dstatement_v6_t *stmts = calloc(count, sizeof(*stmts));
	for (int i = 0; i < count; ++i) {
		defs[i] = (ddef_v6_t){LittleShort(i ^ 0x8000), LittleShort(i), LittleLong(i * 12345)};
		stmts[i] = (dstatement_v6_t){LittleShort(i), LittleShort(i), LittleShort(~i), LittleShort(i ^ 0xaaaa)};
	}
	ddef_t *a = PR_ConvertV6Defs(defs, count);
	dstatement_t *s = PR_ConvertV6Stmts(stmts, count);
	for (int i = 0; i < count; ++i) {
		unsigned short pad;
		memcpy(&pad, &a[i], sizeof(pad));
		feed(pad);
		feed(a[i].type);
		feed(a[i].ofs);
		feed(a[i].s_name);
		memcpy(&pad, &s[i], sizeof(pad));
		feed(pad);
		feed(s[i].op);
		feed(s[i].a);
		feed(s[i].b);
		feed(s[i].c);
		if ((i & 4095) == 4095)
			finish("v6", i / 4096, 4096);
	}
	free(a); free(s); free(defs); free(stmts);

	struct {
		dprograms_t hdr;
		dfunction_t fn;
		dstatement_t code;
		ddef_t gd, fd;
		int words[2];
	} data = {0};
#define OFFSET(member) ((byte *)&data.member - (byte *)&data)
	data.hdr = (dprograms_t){LittleLong(7), 0, LittleLong(OFFSET(code)), LittleLong(1),
		LittleLong(OFFSET(gd)), LittleLong(1), LittleLong(OFFSET(fd)), LittleLong(1),
		LittleLong(OFFSET(fn)), LittleLong(1), 0, 0, LittleLong(OFFSET(words)), LittleLong(2), 0};
	data.fn = (dfunction_t){LittleLong(-5), LittleLong(16), LittleLong(3), 27, LittleLong(64), LittleLong(33), LittleLong(1), {3}};
	data.code = (dstatement_t){0, LittleShort(OP_GOTO), LittleLong(-4), LittleLong(0x12345), LittleLong(-17)};
	data.gd = (ddef_t){0, LittleShort(ev_float), LittleLong(0x12345), LittleLong(0x23456)};
	data.fd = (ddef_t){0, LittleShort(ev_vector), LittleLong(11), LittleLong(51)};
	data.words[0] = LittleLong(789);
	int copy[] = {LittleLong(0x12345678), LittleLong(-2), 19};
#ifdef PR_EXEC_LIVE
	VM_DecodeHeader(&data.hdr);
	VM_DecodeTables(&data.hdr, (float *)copy);
	CHECK(data.hdr.version == 7 && data.hdr.ofs_fielddefs == OFFSET(fd));
	CHECK(data.fn.first_statement == -5 && data.fn.profile == 27 && data.fn.parm_size[0] == 3);
	CHECK(data.code.op == OP_GOTO && data.code.a == -4 && data.code.b == 0x12345 && data.code.c == -17);
	CHECK(data.gd.ofs == 0x12345 && data.fd.type == ev_vector && data.fd.s_name == 51);
	CHECK(copy[0] == 0x12345678 && copy[1] == -2 && copy[2] == 19 && data.words[0] == LittleLong(789));
#endif

	pr_vmstate_t live = {0}, empty = {0};
	static const char *slots[] = {"known"};
	static const builtin_t table[] = {NULL};
	static char strings[] = "\0image";
	pr_vmstate_t seed = {.progs=&data.hdr, .functions=&data.fn, .statements=&data.code,
		.globals=(float *)copy, .edict_size=1056, .is_v6=1, .crc=0xfaba,
		.strings=strings, .stringssize=sizeof(strings), .knownstrings=slots,
		.maxknownstrings=8, .numknownstrings=1, .fielddefs=&data.fd, .globaldefs=&data.gd,
		.builtins=table, .numbuiltins=6, .xfunction=&data.fn, .xstatement=123, .argc=7, .trace=1};
	seed.sv_globals.time = seed.globals + 1;
	PR_RestoreVMState(&seed);
	check_state(&seed);
	PR_SaveVMState(&live);
	CHECK(!memcmp(&seed, &live, sizeof(live)));
	PR_RestoreVMState(&empty);
	check_state(&empty);
	PR_RestoreVMState(&live);
	check_state(&seed);
	printf("state %zu %zu %zu\n", sizeof(live), sizeof(live.sv_globals),
		offsetof(pr_vmstate_t, sv_globals));
	PR_RestoreVMState(&empty);
}

static void animations(void)
{
	float words[32] = {0};
	vec3_t x = {1, -2, 3}, y = {4, 5, -6}, z = {7, 8, 9};
	pr_globals = words;
	sv_globals.v_right = &x;
	sv_globals.v_forward = &y;
	sv_globals.v_up = &z;
	for (int i = -4; i <= 6; i++) for (int j = -4; j <= 6; j++) for (int k = -6; k <= 8; k++) {
		float f = k * 0.5f;
		G_FLOAT(OFS_PARM0) = i;
		G_FLOAT(OFS_PARM1) = j;
		for (int back = 0; back < 2; back++) {
			actor.v.frame = f;
			PF_StepFrame(back);
			number(actor.v.frame);
			number(G_FLOAT(OFS_RETURN));
		}
		actor.v.weaponframe = f;
		PF_advanceweaponframe();
		number(actor.v.weaponframe);
		number(G_FLOAT(OFS_RETURN));
		G_FLOAT(OFS_PARM0 + 1) = f;
		G_FLOAT(OFS_PARM0 + 2) = j;
		G_FLOAT(OFS_PARM1 + 1) = i;
		G_FLOAT(OFS_PARM1 + 2) = f;
#define VECTOR(fn) do { rng = 0; memset(G_VECTOR(OFS_RETURN), 0, sizeof(vec3_t)); fn(); \
		feed(rng); for (int n = 0; n < 3; ++n) number(G_FLOAT(OFS_RETURN + n)); } while (0)
		VECTOR(PF_concatv);
		VECTOR(PF_v_factor);
		VECTOR(PF_v_factorrange);
		G_FLOAT(OFS_PARM0) = k * 30.01f;
		PF_Sin();
		number(G_FLOAT(OFS_RETURN));
		PF_Cos();
		number(G_FLOAT(OFS_RETURN));
		if (j == 6 && k == 8)
			finish("builtins", i, 165);
	}
#ifdef PR_EXEC_LIVE
	VM_Slope(x, 20, (vec3_t){1,0,0}, (vec3_t){0.25f,0,0}, (vec3_t){-1,0,0});
	CHECK(x[0] == 5 && x[1] == -2 && x[2] == 15);
	CHECK(VM_LocalSample("effects/crash_2-a.wav") && !VM_LocalSample("a;b") && !VM_LocalSample("a\"b"));
	const struct {const char *name; int number; builtin_t fn;} entries[] = {{"ex_Print", 0, NULL}, {"stof", 81, NULL}};
	CHECK(VM_QuakeEntry(0, 0, 0, "ex_PRINT", entries, 2) == 0);
	CHECK(VM_QuakeEntry(0, 1, 0, "ex_Print", entries, 2) == -1);
	CHECK(VM_QuakeEntry(-81, 1, 0, NULL, entries, 2) == 1);
	CHECK(VM_QuakeEntry(-79, 0, 0, NULL, entries, 2) == -1);

	dprograms_t header = {.numstatements=9, .numfunctions=2};
	dfunction_t functions[2] = {{0}, {.first_statement=-19}};
	dstatement_t code[9] = {
		{0}, {0,OP_STORE_S,2,OFS_PARM0,0}, {0,OP_CALL1,3,0,0},
		{0,OP_STORE_V,2,OFS_PARM0,0}, {0,OP_CALL1,4,0,0},
		{0,OP_RETURN,2,0,0}, {0,OP_STORE_S,2,OFS_PARM0,0}, {0,OP_CALL1,4,0,0}, {0}
	};
	int globals[] = {0,0,117,-1,1}, next = 1, arg;
	CHECK(VM_NextPrecache(&header, code, functions, (float *)globals, 20, &next, &arg) == 19);
	CHECK(next == 4 && arg == 117);
	CHECK(!VM_NextPrecache(&header, code, functions, (float *)globals, 20, &next, &arg));
	next = 1;
	CHECK(!VM_NextPrecache(&header, code, functions, (float *)globals, 19, &next, &arg));
#endif
	sv_globals = (sv_globals_t){0};
	pr_globals = NULL;
}

int main(void)
{
	image();
	animations();
	return 0;
}
