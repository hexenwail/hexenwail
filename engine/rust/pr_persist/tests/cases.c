/* SPDX-License-Identifier: GPL-2.0-or-later
 * Include the engine to seed its private tables. A fresh child per dictionary
 * also captures partial writes and state at the exact point of Host_Error. */
#include <sys/wait.h>
#include <unistd.h>
#include "pr_edict.c"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); abort(); } } while (0)
server_t sv;
int sv_max_edicts = 3;
static edict_t entities[3], *subject;
static struct qmodel_s model;
static dprograms_t image;
static float globals[1024];
static ddef_t fields[24], saved[12];
static dfunction_t callbacks[4];
static char strings[1024], hunk[4096];
static int allocated;

/* Use the real classname offset, then a contiguous set of synthetic words. */
enum {
	CLASS = offsetof(entvars_t, classname) / 4, ANGLES, LIGHT = ANGLES + 3,
	TEXT, TARGET, PROPERTY, THINK, SOUNDS, MESSAGE, WORLD, SKY, PTR, NOTHING, END
};
#define WORD(i) (((int *)&subject->v)[i])

/* Lossless sparse bytes: length, then offset:hex for each nonzero run. */
static void dump(const char *label, const void *data, size_t bytes)
{
	const unsigned char *p = data;
	printf("%s %zu", label, bytes);
	for (size_t i = 0; i < bytes; i++) {
		if (!p[i]) continue;
		if (!i || !p[i - 1]) printf(" %zu:", i);
		printf("%02x", p[i]);
	}
	putchar('\n');
}

static void snapshot(void)
{
	printf("free=%d dropped=%d midi=%s cd=%d token=%s\n", subject->free,
	       ED_DroppedFields(), sv.midi_name, sv.cd_track, com_token);
#ifndef H2W
	printf("quake=%d/%d/%s\n", ed_qkeys.sounds, qm_worldtype, ed_qkeys.message);
#endif
	dump("vars", &subject->v, sizeof(subject->v));
	dump("globals", globals, sizeof(globals));
	dump("hunk", hunk, allocated);
}

void CON_Printf(unsigned flags, const char *fmt, ...)
{
	va_list ap;
	printf("console %u: ", flags);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}

void Host_Error(const char *fmt, ...)
{
	va_list ap;
	printf("fatal: ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	snapshot();
	exit(42);
}

void Sys_Error(const char *fmt, ...) { (void)fmt; abort(); }

void *Hunk_AllocName(int size, const char *name)
{
	CHECK(size > 0 && size <= (int)sizeof(hunk) - allocated);
	printf("allocate %d %s\n", size, name);
	allocated += size;
	return hunk + allocated - size;
}

static int symbol(const char *name)
{
	int offset = pr_stringssize;
	pr_stringssize += strlen(name) + 1;
	CHECK(pr_stringssize <= (int)sizeof(strings));
	strcpy(strings + offset, name);
	return offset;
}

static void field(int type, int ofs, const char *name)
{
	fields[image.numfielddefs++] = (ddef_t){0, type, ofs, symbol(name)};
}

static void global(int type, int ofs, const char *name)
{
	saved[image.numglobaldefs++] = (ddef_t){0, type, ofs, symbol(name)};
}

enum { NORMAL, CROSS, PLAYER, TRANSLATE, NONQUAKE, BAD_NAME, BAD_VALUE, SPECIAL, RELOAD };
struct testcase {
	int mode, world, globals, fatal;
	const char *text;
};

static void init(const struct testcase *t)
{
	progs = &image;
	pr_strings = strings;
	pr_stringssize = 1;
	pr_fielddefs = fields;
	pr_globaldefs = saved;
	pr_globals = globals;
	pr_functions = callbacks;
	pr_edict_size = sizeof(edict_t);
	image.numglobals = sizeof(globals) / 4;
	image.entityfields = sizeof(entvars_t) / 4;
	CHECK(END < image.entityfields && END < image.numglobals);
	image.numfunctions = 4;
	callbacks[1].s_name = callbacks[3].s_name = symbol("use");
	callbacks[2].s_name = symbol("other");
	sv.edicts = entities;
	sv.num_edicts = 3;
	entities[2].free = true;
	sv.worldmodel = &model;
	model.path_id = t->mode == NONQUAKE;
	subject = &entities[!t->world];
	WORD(LIGHT) = 0x3f800000; /* world retains, other entities clear */
	sv.cd_track = 1;
	pr_crc = 65535;
#ifndef H2W
	pr_cross_crc = 50000;
	pr_cross_first = 2;
	if (t->mode == PLAYER) pr_qplayer_image = progs;
	if (t->mode == CROSS) pr_cross_image = progs;
	qm_fixture_calls = t->mode == CROSS;
	ed_qkeys.active = t->mode == TRANSLATE;
#endif
	field(ev_void, 0, "");
	field(ev_string, CLASS, "classname");
	field(ev_vector, ANGLES, "angles");
	field(ev_float, ANGLES, "angles_x");
	field(ev_float, ANGLES + 1, "angles_y");
	field(ev_float, ANGLES + 2, "angles_z");
	field(ev_float, LIGHT, "light_lev");
	field(ev_string, TEXT, "text");
	field(ev_entity, TARGET, "target");
	field(ev_field, PROPERTY, "property");
	field(ev_function, THINK, "think");
	field(ev_float, SOUNDS, t->mode == CROSS ? "qc.sounds" : "sounds");
	field(ev_float, MESSAGE, "message");
	field(ev_float, WORLD, "worldtype");
	field(ev_float, SKY, "sky");
	field(ev_pointer, PTR, "pointer");
	field(ev_void, NOTHING, "nothing");
	G_INT(LIGHT) = LIGHT;
	global(ev_float | DEF_SAVEGLOBAL, 0, "time");
	global(ev_string | DEF_SAVEGLOBAL, 1, "mapname");
	global(ev_entity | DEF_SAVEGLOBAL, 2, "self");
	global(ev_vector | DEF_SAVEGLOBAL, 3, "direction");
	global(ev_float, 6, "unsaved");
	global(ev_function, 7, "use");
	global(ev_field, 8, "attr");
}

static void run(const struct testcase *t)
{
	init(t);
	if (t->globals) {
		ED_ParseGlobals(t->text);
		ED_WriteGlobals(stdout);
	} else {
		const char *end = ED_ParseEdict(t->text, subject);
		printf("consumed %td\n", end - t->text);
		/* #1212: music follows the Quake map, not a non-world entity
		 * or an H2/HW map. The key must still reach the gamecode. */
		if (strstr(t->text, "sounds 7 ")) {
			int track = t->world ? 4 : 1;
#ifndef H2W
			if (t->world && !model.path_id) track = 7;
#endif
			CHECK(sv.cd_track == track);
			CHECK(((float *)&subject->v)[SOUNDS] == 7.0f);
		}
		if (t->mode == BAD_NAME) fields[2].s_name = 54321;
		if (t->mode == BAD_VALUE) WORD(TEXT) = -1234;
		if (t->mode == SPECIAL) WORD(PTR) = WORD(NOTHING) = 1;
		if (t->mode == RELOAD) {
			char *data = NULL;
			size_t len = 0;
			FILE *out = open_memstream(&data, &len);
			CHECK(out);
			ED_Write(out, subject);
			CHECK(!fclose(out));
			CHECK(len && *data == '{');
			fputs(data, stdout);
			CHECK(ED_ParseEdict(data + 1, subject) == data + len - 1);
			free(data);
		}
		ED_Write(stdout, subject);
	}
	snapshot();
}

#ifdef PR_EXEC_LIVE
/* Send the entire guarded output windows to the independent Rust model. */
static void buffers(void)
{
	char src[7], dst[40];
	float values[] = {-0.f, 3.25f, -5.5f};
	for (int len = 0; len <= 6; ++len) {
		for (int n = 0; n < (1 << (2 * len)); ++n) {
			for (int i = 0; i < len; ++i)
				src[i] = "an\\_"[(n >> (2 * i)) & 3];
			src[len] = '\0';
			memset(dst, 0xa5, 10);
			memset(dst + 1, 0, len + 1);
			VM_Unescape(dst + 1, src, len + 1);
			CHECK(fwrite(dst, 1, 10, stdout) == 10);
		}
	}
	for (size_t size = 0; size <= 36; ++size) {
		memset(dst, 0xa5, sizeof(dst));
		VM_FormatSave(dst + 1, size, ev_vector, (const int *)values, NULL, 0, -1);
		CHECK(fwrite(dst, 1, sizeof(dst), stdout) == sizeof(dst));
	}
}
#endif

int main(int argc, char **argv)
{
#ifdef PR_EXEC_LIVE
	if (argc == 2 && !strcmp(argv[1], "--buffers")) {
		buffers();
		return 0;
	}
#endif
	CHECK(argc == 1);
	char long_input[4096];
	snprintf(long_input, sizeof(long_input), "angle %090d angles \"%0130d 3 4\" text %01100d %0300d 5 }", 5, 4, 7, 8);
	const struct testcase cases[] = {
		{NORMAL, 0, 0, 0, "} tail"},
		{NORMAL, 0, 0, 0, "_editor x }"},
		{NORMAL, 0, 0, 0, "// skip\n classname \"thing\" angle -45.75 light -0 text \"a\\nb\\q\\\\c\\\" target 2 property light_lev think use } next"},
		{NORMAL, 0, 0, 0, "angles \"1  3\" \"light_lev  \" -1.75e2 fog x \"angle \" 8 }"},
		{NORMAL, 0, 0, 0, "angles \"1 2 3\" angles \"4\t5 6\" angles \"\" }"},
		{NORMAL, 0, 0, 0, long_input},
		{NORMAL, 1, 0, 0, "sky 123 skyname a qlsky b skyfog c fog d wad e mapversion f _sky g bad h }"},
		{NORMAL, 1, 0, 0, "miDi \"midi name\" cD 260 sounds 7 worldtype 2 }"},
		{NONQUAKE, 1, 0, 0, "CD 4 sounds 7 worldtype 2 }"},
		{NORMAL, 0, 0, 0, "sounds 7 worldtype 2 }"},
		{SPECIAL, 1, 0, 0, "pointer 123 nothing 333 }"},
		{RELOAD, 0, 0, 0, "classname door angle 180 text msg target 1 think use property light_lev }"},
		{NORMAL, 0, 1, 0, "time 0.123456789 mapname \"map\\nname\" self 2 direction \"1 2 3\" unsaved -7 use use attr light_lev bogus 11 }"},
		{NORMAL, 0, 1, 0, "time -0 direction \"5\" }"},
		{NORMAL, 0, 1, 0, "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz 77 }"},
		{NORMAL, 0, 0, 0, "angle 000000000000000000000000000000045 }"},
		{NORMAL, 0, 0, 0, "angles \"0 0 -0\" light -0 text \"\" }"},
		{NORMAL, 0, 1, 1, "time 1"},
		{NORMAL, 0, 1, 1, "mapname }"},
		{NORMAL, 0, 1, 1, "use unknown }"},
		{NORMAL, 0, 0, 1, "key"},
		{NORMAL, 0, 0, 1, "classname test light }"},
		{NORMAL, 0, 0, 1, "target -1 }"},
		{NORMAL, 0, 0, 1, "property nonexistent }"},
		{NORMAL, 0, 0, 1, "think nonexistent }"},
		{BAD_NAME, 0, 0, 1, "classname foo }"},
		{BAD_VALUE, 0, 0, 1, "light 5 }"},
#ifdef H2W
		{NORMAL, 0, 1, 0, "qc.program 1:2 qc.player 1:2 }"},
#else
		{TRANSLATE, 1, 0, 0, "message \"the key\" sounds 8 worldtype 1 }"},
		{CROSS, 1, 0, 0, "message \"Quake text\" sounds 9 think qc.use }"},
		{CROSS, 0, 0, 0, "think use }"},
		{CROSS, 0, 1, 0, "qc.program 65535:50000 use qc.use }"},
		{CROSS, 0, 0, 1, "think qc.absent }"},
		{PLAYER, 0, 0, 0, "think qc.other }"},
		{CROSS, 0, 1, 0, "qc.program 65535:50000 time 3 }"},
		{PLAYER, 0, 1, 0, "time 3 qc.player 65535:50000 }"},
		{CROSS, 0, 1, 1, "qc.program 1:2 }"},
		{PLAYER, 0, 1, 1, "qc.player 065535:50000 }"},
		{CROSS, 0, 1, 1, "time 3 }"},
		{PLAYER, 0, 1, 1, "}"},
		{CROSS, 0, 1, 1, "qc.player 65535:50000 }"},
		{PLAYER, 0, 1, 1, "qc.program 65535:50000 }"},
#endif
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		pid_t child = fork();
		int status;
		CHECK(child >= 0);
		if (!child) {
			printf("case %zu mode=%d world=%d globals=%d input=%s\n", i,
			       cases[i].mode, cases[i].world, cases[i].globals, cases[i].text);
			run(&cases[i]);
			exit(0);
		}
		CHECK(waitpid(child, &status, 0) == child);
		if (!WIFEXITED(status) || WEXITSTATUS(status) != (cases[i].fatal ? 42 : 0)) {
			fprintf(stderr, "unexpected status %d for fixture %zu\n", status, i);
			return 1;
		}
		printf("status %d\n", WEXITSTATUS(status));
		CHECK(!fflush(stdout)); /* Do not duplicate the status across fork. */
	}
	return 0;
}
