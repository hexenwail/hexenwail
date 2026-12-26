// SPDX-License-Identifier: GPL-2.0-or-later
// Directed scenarios adapted from Hexenwail's cvar differential harness.
// Oracle: engine/h2shared/cvar.c, Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 2008-2010 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#include "quakedef.h"
#include "q_ctype.h"
#include <assert.h>
#include <stdarg.h>
#include <sys/wait.h>
#include <unistd.h>

/* Strings in the observations are byte strings, including config file output
 * and diagnostics. Escape whitespace and delimiters, not just newlines. */
static void bytes(const char *s)
{
	for (; *s; s++) {
		unsigned char c = *s;
		if (c <= 32 || c >= 127 || c == '%' || c == '|')
			printf("%%%02x", c);
		else
			putchar(c);
	}
}

static unsigned int bits(float value)
{
	unsigned int u;
	memcpy(&u, &value, sizeof u);
	return u;
}

/* Allocation indices distinguish a copy from a shared string. Quarantine
 * freed blocks until process exit, so addresses are never recycled. */
static struct { void *p; int freed; } allocs[512];
static int nalloc;

static int allocation(const void *p)
{
	for (int i = 0; i < nalloc; i++) {
		if (p == allocs[i].p) {
			assert(!allocs[i].freed);
			return i;
		}
	}
	return -1;
}

void *Z_Malloc(int size, int zone)
{
	assert(size > 0 && nalloc < 512);
	printf("malloc %d %d %d\n", nalloc, size, zone);
	void *p = calloc(1, size);
	assert(p);
	allocs[nalloc++].p = p;
	return p;
}

char *Z_Strdup(const char *s)
{
	printf("dup "); bytes(s); putchar('\n');
	return strcpy(Z_Malloc(strlen(s) + 1, Z_MAINZONE), s);
}

void Z_Free(void *p)
{
	int i = allocation(p);
	assert(i >= 0);
	printf("free %d\n", i);
	allocs[i].freed = 1;
}

void CON_Printf(unsigned int flags, const char *fmt, ...)
{
	char buf[2048];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	assert(n >= 0 && n < (int)sizeof buf);
	printf("print %u ", flags); bytes(buf); putchar('\n');
}

static struct { const char *name; xcommand_t fn; } cmds[16];
static int ncmd, argc;
static const char *argv[8];

void Cmd_AddCommand(const char *name, xcommand_t fn)
{
	assert(ncmd < 16 && fn);
	printf("add %s\n", name);
	cmds[ncmd].name = name;
	cmds[ncmd++].fn = fn;
}

static xcommand_t command(const char *name)
{
	for (int i = 0; i < ncmd; i++)
		if (!strcmp(name, cmds[i].name)) return cmds[i].fn;
	return NULL;
}

qboolean Cmd_Exists(const char *name)
{
	printf("exists %s\n", name);
	return command(name) != NULL;
}

int Cmd_Argc(void) { return argc; }
const char *Cmd_Argv(int i) { return i >= 0 && i < argc ? argv[i] : ""; }

/* ASCII command names; use the same fold as engine/h2shared/common.c. */
int q_strcasecmp(const char *a, const char *b)
{
	while (*a && q_tolower((unsigned char)*a) == q_tolower((unsigned char)*b)) {
		a++; b++;
	}
	return q_tolower((unsigned char)*a) - q_tolower((unsigned char)*b);
}

static cvar_t nodes[160];
static int count, callbacks;

static int index_of(const cvar_t *v)
{
	if (!v) return -1;
	for (int i = 0; i < count; i++)
		if (&nodes[i] == v) return i;
	abort();
}

static void record(cvar_t *v)
{
	printf("callback %d %d %d %08x %d ", ++callbacks, index_of(v),
		Cvar_ConfigDirty(), bits(v->value), v->integer);
	bytes(v->string); putchar('\n');
}

static void set_self(cvar_t *v) { record(v); Cvar_Set(v->name, "again"); }
static void set_other(cvar_t *v) { record(v); Cvar_Set("other", "from-callback"); }
static cvarcallback_t const functions[] = { NULL, record, set_self, set_other };

static void storage(const char *s)
{
	if (!s) { printf(" -"); return; }
	printf(" %d:", allocation(s)); bytes(s);
}

static void order(const char *prev, unsigned int flags)
{
	int n = 0;
	printf("order");
	for (cvar_t *v; (v = Cvar_FindVarAfter(prev, flags)); prev = v->name) {
		assert(++n <= count);
		printf(" %d", index_of(v));
	}
	putchar('\n');
}

static void state(void)
{
	puts("> state");
	printf("state %d %d %d\n", Cvar_ConfigDirty(), ncmd, callbacks);
	order("", 0);
	for (int i = 0; i < count; i++) {
		cvar_t *v = &nodes[i];
		printf("node %d %s %u %08x %d %d %d", i, v->name, v->flags,
			bits(v->value), v->integer, !!v->callback, index_of(v->next));
		storage(v->string); storage(v->default_string); putchar('\n');
	}
}

/* One operation and its ordered side effects. Keep declaration storage alive
 * until the child exits, just like the engine's file-scope initializers. */
static void step(const char *line)
{
	char *text = strdup(line), *rest = text;
	const char *op = strsep(&rest, "|");
	const char *a[8] = { NULL };
	int n = 0;
	printf("> %s", op);
	while (rest) {
		assert(n < 8);
		a[n] = strsep(&rest, "|");
		putchar('|'); bytes(a[n++]);
	}
	putchar('\n');
#define IS(s) (!strcmp(op, s))
#define NODE(i) (&nodes[atoi(a[i])])
	if (IS("node")) {
		assert(count < 160);
		cvar_t *v = &nodes[count++];
		v->name = a[0]; v->string = a[1]; v->flags = atoi(a[2]);
		if (n == 4) v->callback = record;
		return;
	}
	if (IS("reg")) Cvar_RegisterVariable(NODE(0));
	else if (IS("init")) Cvar_Init();
	else if (IS("find")) printf("found %d\n", index_of(Cvar_FindVar(a[0])));
	else if (IS("alias")) Cvar_RegisterAlias(NODE(0), NODE(1));
	else if (IS("cb")) Cvar_SetCallback(NODE(0), functions[atoi(a[1])]);
	else if (IS("set")) Cvar_Set(a[0], a[1]);
	else if (IS("quick")) Cvar_SetQuick(NODE(0), a[1]);
	else if (IS("value")) Cvar_SetValue(a[0], strtof(a[1], NULL));
	else if (IS("valueq")) Cvar_SetValueQuick(NODE(0), strtof(a[1], NULL));
	else if (IS("rom")) Cvar_SetROM(a[0], a[1]);
	else if (IS("romval")) Cvar_SetValueROM(a[0], strtof(a[1], NULL));
	else if (IS("lock")) Cvar_LockVar(a[0]);
	else if (IS("unlock")) Cvar_UnlockVar(a[0]);
	else if (IS("unlockall")) Cvar_UnlockAll();
	else if (IS("reset")) Cvar_Reset(a[0]);
	else if (IS("legacy")) NODE(0)->default_string = NULL;
	else if (IS("number")) printf("number %08x\n", bits(Cvar_VariableValue(a[0])));
	else if (IS("string")) {
		printf("string"); storage(Cvar_VariableString(a[0])); putchar('\n');
	} else if (IS("has")) {
		printf("has %d\n", Cvar_HasValue(!strcmp(a[0], "-") ? NULL : NODE(0), a[1]));
	} else if (IS("order")) order(a[0], atoi(a[1]));
	else if (IS("dirty")) printf("dirty %d\n", Cvar_ConfigDirty());
	else if (IS("mark")) Cvar_MarkConfigDirty();
	else if (IS("written")) Cvar_ConfigWritten();
	else if (IS("write")) {
		char *buf = NULL;
		size_t size;
		FILE *f = open_memstream(&buf, &size);
		assert(f);
		Cvar_WriteVariables(f);
		int rc = fclose(f);
		assert(!rc && strlen(buf) == size);
		printf("config %zu ", size); bytes(buf); putchar('\n');
		free(buf);
	} else if (IS("dispatch") || IS("cmd")) {
		argc = n;
		for (int i = 0; i < n; i++) argv[i] = a[i];
		if (IS("dispatch")) printf("handled %d\n", Cvar_Command());
		else {
			xcommand_t fn = command(argv[0]);
			assert(fn); fn();
		}
	} else abort();
#undef IS
#undef NODE
}

/* A checkpoint after each operation except declarations and batched sweeps. */
static void run(const char *script)
{
	char *rest = strdup(script);
	while (rest) {
		const char *line = strsep(&rest, ";");
		step(line);
		if (strncmp(line, "node|", 5)) state();
	}
}

static void registration(void)
{
	run("node|alpha|1|1;node|beta|two words|0;reg|0;reg|1;node|alpha|9|0;reg|2;"
	    "init;node|toggle|1|0;reg|3;find|gamma;find|Alpha;find|beta");
	assert(!Cvar_FindVar("gamma"));
}

static void sets(void)
{
	run("node|same|abcd|1;node|grow|a|1;node|shrink|abcdef|0;node|cb|0|1;"
	    "reg|0;reg|1;reg|2;reg|3;cb|3|1;set|same|wxyz;written;set|same|wxyz;"
	    "set|grow|0123456789;set|shrink|x;set|cb|1;written;set|cb|1;set|nosuch|1;"
	    "quick|0|ab;quick|0|ab;cb|3|0;set|cb|2;legacy|3;reset|cb;reset|nosuch");
}

static void values(void)
{
	const char *nums[] = {"0", "1", "-1", "2", "0.5", "1.25", "-0.125", "100",
		"3.14159", "123456", "0.1", "-273.15", "0.0000001", "-0", "1.0000001", NULL};
	run("node|num|0|1;node|numq|0|0;reg|0;reg|1");
	for (int i = 0; nums[i]; i++) {
		char line[96];
		snprintf(line, sizeof line, "value|num|%s;valueq|1|%s", nums[i], nums[i]);
		run(line);
	}
}

static void locks(void)
{
	run("node|rom|1|64;node|locked|1|256;node|plain|1|0;reg|0;reg|1;reg|2;"
	    "set|rom|2;rom|rom|2;romval|rom|3.5;set|locked|2;unlock|locked;set|locked|2;"
	    "lock|locked;set|locked|3;lock|plain;unlockall;set|plain|9;lock|nosuch;"
	    "unlock|nosuch;rom|nosuch|1;romval|nosuch|1;rom|plain|5");
}

static void reads(void)
{
	const char *strings[] = {"", "0", "1", "1.0", "1.000", "abc", "-2", "2",
		"1x", "1 ", " 1", "1e0", "1.00000000001", NULL};
	run("node|num|1.000|1;node|str|abc|1;node|plain|7|0;reg|0;reg|1;reg|2");
	step("number|num"); step("number|str"); step("number|nosuch");
	assert(Cvar_VariableValue("num") == 1 && Cvar_VariableValue("str") == 0 &&
		Cvar_VariableValue("nosuch") == 0);
	step("string|num"); step("string|nosuch");
	for (int i = 0; strings[i]; i++) {
		for (int j = 0; j < 2; j++) {
			char line[64];
			snprintf(line, sizeof line, "has|%d|%s", j, strings[i]);
			step(line);
		}
	}
	step("has|-|1"); step("has|0"); step("order||0"); step("order||1");
	step("order|nosuch|0"); step("order|plain|65"); step("order||64"); state();
}

static void ordering(void)
{
	run("node|one|1|0;node|two|2|0;node|three|3|0;reg|0;reg|1;reg|2");
}

static void config(void)
{
	run("node|archive_a|1|1;node|not_archived|2|0;node|archive_b|3|1;reg|0;reg|1;reg|2;"
	    "dirty;mark;written;set|archive_a|changed;written;set|not_archived|changed;write;"
	    "set|archive_a|\"a\\b\"\n\t\377;write");
}

static void aliases(void)
{
	run("node|target|0|1;node|alias|0|1;node|second|0|0;reg|0;cb|0|1;alias|1|0;"
	    "set|alias|1;set|target|2;set|alias|2;reset|target;reset|alias;alias|2|0;"
	    "alias|2|1;alias|2|2;node|extra|default|1;reg|3;set|extra|current;"
	    "node|extra|x|0;alias|4|3;alias|2|3;write;reset|second");
}

static void limit(void)
{
	run("node|base|0|0;reg|0");
	for (int i = 0; i < 65; i++) {
		char line[64];
		snprintf(line, sizeof line, "node|target_%d|%d|0", i, i); step(line);
		snprintf(line, sizeof line, "reg|%d", 1 + 2*i); step(line);
		snprintf(line, sizeof line, "node|alias_%d|%d|0", i, i); step(line);
		snprintf(line, sizeof line, "alias|%d|%d", 2 + 2*i, 1 + 2*i); step(line);
	}
	step("find|alias_0"); step("find|alias_63"); step("find|alias_64");
	assert(Cvar_FindVar("alias_63") && !Cvar_FindVar("alias_64"));
	step("set|alias_63|last"); step("set|target_0|first"); state();
}

static void commands(void)
{
	run("node|cv|start|1;node|other|1|1;init;reg|0;reg|1;dispatch|cv;dispatch|cv|set;"
	    "dispatch|nosuch;dispatch;cmd|cycle;cmd|cycle|cv|a|b;cmd|cycle|cv|a|b;"
	    "cmd|cycleback|cv|a|b;cmd|cycle|nosuch|a;cmd|inc|other;cmd|inc|other|2.5;"
	    "cmd|inc;cmd|toggle|other;cmd|toggle|other;cmd|toggle;set|cv|changed;"
	    "cmd|reset|cv;set|cv|changed;set|other|5;cmd|resetall;set|cv|changed;"
	    "set|other|5;cmd|resetcfg;cmd|reset;node|local|a|0;reg|2;set|local|b;"
	    "cmd|resetcfg;cmd|resetall;cmd|cycleback|local|a|b|c;cmd|cycle|local|a|b|c");
}

static void reentry(void)
{
	run("node|self|0|1;node|other|0|1;node|target|0|1;node|alias|0|0;reg|0;reg|1;reg|2;"
	    "cb|1|3;cb|0|2;cb|2|1;alias|3|2;set|other|1;set|self|1;set|alias|1;"
	    "set|target|2;cb|0|3;set|other|reset;cb|1|1;set|other|before;written;set|self|cross");
}

static void boundaries(void)
{
	char line[540];
	strcpy(line, "node|long|");
	memset(line + 10, 'x', 512);
	strcpy(line + 522, "|65536|callback");
	step(line);
	run("reg|0;set|long|;node|plain||0|callback;reg|1;quick|1|\200\376;write");
}

/* Both list and alias table are private statics. Never reuse them. */
static void scenario(const char *name, void (*fn)(void))
{
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		alarm(10);
		printf("case %s\n", name);
		fn();
		exit(0);
	}
	int status;
	if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) {
		fprintf(stderr, "failed to generate %s\n", name);
		exit(1);
	}
}

int main(void)
{
	printf("layout %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu\n",
		sizeof(cvar_t), _Alignof(cvar_t), offsetof(cvar_t, name), offsetof(cvar_t, string),
		offsetof(cvar_t, flags), offsetof(cvar_t, value), offsetof(cvar_t, integer),
		offsetof(cvar_t, callback), offsetof(cvar_t, next), offsetof(cvar_t, default_string));
	scenario("register", registration);
	scenario("set", sets);
	scenario("values", values);
	scenario("rom_locked", locks);
	scenario("reads", reads);
	scenario("order", ordering);
	scenario("config", config);
	scenario("aliases", aliases);
	scenario("alias_limit", limit);
	scenario("commands", commands);
	scenario("reentry", reentry);
	scenario("boundaries", boundaries);
	return 0;
}
