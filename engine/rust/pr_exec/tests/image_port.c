/* SPDX-License-Identifier: GPL-2.0-or-later
 * Compare the live loader and frame builtins with their original C bodies. */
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
#include "original.inc"
#define PR_EXEC_LIVE 1
#include "live.inc"

static void image(void)
{
	/* Include the sign boundary, backward jumps, high addresses and byte
	 * offsets whose top two bytes are nonzero. */
	enum { count = 65536 };
	ddef_v6_t *defs = calloc(count, sizeof(*defs));
	dstatement_v6_t *stmts = calloc(count, sizeof(*stmts));
	for (int i = 0; i < count; ++i) {
		defs[i] = (ddef_v6_t){i ^ 0x8000, i, i * 12345};
		stmts[i] = (dstatement_v6_t){i, i, ~i, i ^ 0xaaaa};
	}
	ddef_t *a = C_PR_ConvertV6Defs(defs, count), *b = PR_ConvertV6Defs(defs, count);
	dstatement_t *s = C_PR_ConvertV6Stmts(stmts, count), *t = PR_ConvertV6Stmts(stmts, count);
	CHECK(!memcmp(a, b, count * sizeof(*a)));
	CHECK(!memcmp(s, t, count * sizeof(*s)));
	free(a); free(b); free(s); free(t); free(defs); free(stmts);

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
	VM_DecodeHeader(&data.hdr);
	VM_DecodeTables(&data.hdr, (float *)copy);
	CHECK(data.hdr.version == 7 && data.hdr.ofs_fielddefs == OFFSET(fd));
	CHECK(data.fn.first_statement == -5 && data.fn.profile == 27 && data.fn.parm_size[0] == 3);
	CHECK(data.code.op == OP_GOTO && data.code.a == -4 && data.code.b == 0x12345 && data.code.c == -17);
	CHECK(data.gd.ofs == 0x12345 && data.fd.type == ev_vector && data.fd.s_name == 51);
	CHECK(copy[0] == 0x12345678 && copy[1] == -2 && copy[2] == 19 && data.words[0] == LittleLong(789));

	pr_vmstate_t original = {0}, live = {0}, empty = {0};
	static const char *slots[] = {"known"};
	static const builtin_t table[] = {NULL};
	static char strings[] = "\0image";
	pr_vmstate_t seed = {.progs=&data.hdr, .functions=&data.fn, .statements=&data.code,
		.globals=(float *)copy, .edict_size=1056, .is_v6=1, .crc=0xfaba,
		.strings=strings, .stringssize=sizeof(strings), .knownstrings=slots,
		.maxknownstrings=8, .numknownstrings=1, .fielddefs=&data.fd, .globaldefs=&data.gd,
		.builtins=table, .numbuiltins=6, .xfunction=&data.fn, .xstatement=123, .argc=7, .trace=1};
	seed.sv_globals.time = seed.globals + 1;
	C_PR_RestoreVMState(&seed);
	C_PR_SaveVMState(&original);
	PR_SaveVMState(&live);
	CHECK(!memcmp(&original, &live, sizeof(live)));
	C_PR_RestoreVMState(&empty);
	PR_RestoreVMState(&live);
	memset(&live, 0, sizeof(live));
	C_PR_SaveVMState(&live);
	CHECK(!memcmp(&original, &live, sizeof(live)));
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
			C_PF_StepFrame(back);
			float want = actor.v.frame, status = G_FLOAT(OFS_RETURN);
			actor.v.frame = f;
			PF_StepFrame(back);
			CHECK(actor.v.frame == want && G_FLOAT(OFS_RETURN) == status);
		}
		actor.v.weaponframe = f;
		C_PF_advanceweaponframe();
		float want = actor.v.weaponframe, status = G_FLOAT(OFS_RETURN);
		actor.v.weaponframe = f;
		PF_advanceweaponframe();
		CHECK(actor.v.weaponframe == want && G_FLOAT(OFS_RETURN) == status);
		G_FLOAT(OFS_PARM0 + 1) = f;
		G_FLOAT(OFS_PARM0 + 2) = j;
		G_FLOAT(OFS_PARM1 + 1) = i;
		G_FLOAT(OFS_PARM1 + 2) = f;
#define COMPARE(fn) do { vec3_t expected; rng = 0; C_##fn(); VectorCopy(G_VECTOR(OFS_RETURN), expected); \
		int used = rng; rng = 0; memset(G_VECTOR(OFS_RETURN), 0, sizeof(expected)); fn(); \
		CHECK(used == rng && !memcmp(G_VECTOR(OFS_RETURN), expected, sizeof(expected))); } while (0)
		COMPARE(PF_concatv);
		COMPARE(PF_v_factor);
		COMPARE(PF_v_factorrange);
		G_FLOAT(OFS_PARM0) = k * 30.01f;
		C_PF_Sin(); want = G_FLOAT(OFS_RETURN); PF_Sin(); CHECK(G_FLOAT(OFS_RETURN) == want);
		C_PF_Cos(); want = G_FLOAT(OFS_RETURN); PF_Cos(); CHECK(G_FLOAT(OFS_RETURN) == want);
	}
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
}

int main(void)
{
	image();
	animations();
	puts("PASS: v6, v7, image binding roundtrip, frame and vector builtins, Quake bindings");
	return 0;
}
