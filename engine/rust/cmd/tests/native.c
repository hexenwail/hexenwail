// SPDX-License-Identifier: GPL-2.0-or-later
// Native services the engine normally supplies to command callbacks. Neither
// the C command implementation nor any expected command results live here.
#include "quakedef.h"
#include "q_ctype.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

extern void rec(const void *, size_t);
static void rec_str(const char *s) { rec(s, strlen(s) + 1); }
static void check(int ok, const char *fmt, ...)
{
	va_list ap;
	if (ok) return;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	abort();
}

void CON_Printf(unsigned int flags, const char *fmt, ...)
{
	char buf[4096];
	va_list ap;
	va_start(ap, fmt);
	int len = vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	check(len >= 0 && (size_t)len < sizeof buf, "truncated command diagnostic");
	rec(&flags, sizeof flags);
	rec_str(buf);
}

#ifndef GENERATE
FUNC_NORETURN void Sys_Error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	exit(93); // the Rust parent checks status and the entire diagnostic
}
#endif

static quakeparms_t parms;
quakeparms_t *host_parms = &parms;
qboolean host_initialized;
int Zone_TargetDefSize(void) { return 0x200000; }
int Zone_TargetSecSize(void) { return 0x40000; }
int Zone_TargetHasCache(void) { return 0; }
int Zone_TargetDedicated(void) { return 0; }

void set_args(const char *args)
{
	static char *argv[12];
	char *s = strdup(args);
	parms.argv = argv;
	parms.argc = 0;
	while (s) {
		check(parms.argc < 12, "too many startup arguments");
		argv[parms.argc++] = strsep(&s, " ");
	}
}

static char fs_path_buf[256];
static const char *fs_hunk_text;	// what FS_LoadHunkFile returns
static int fs_file_exists;
// The configs the startup script execs:
// Cmd_Exec_f injects its defaults after a file named default.cfg only.
static const char *fs_default_cfg;
static const char *fs_config_cfg;
static const char *fs_autoexec_cfg;

byte *FS_LoadHunkFile(const char *path, unsigned int *path_id)
{
	(void)path_id;
	if (fs_file_exists && !strcmp(path, "hexen.rc"))
		return (byte *)fs_hunk_text;
	if (fs_default_cfg && !strcmp(path, "default.cfg"))
		return (byte *)fs_default_cfg;
	if (fs_config_cfg && !strcmp(path, "config.cfg"))
		return (byte *)fs_config_cfg;
	if (fs_autoexec_cfg && !strcmp(path, "autoexec.cfg"))
		return (byte *)fs_autoexec_cfg;
	return NULL;
}

// engine/rust/quakefs_target.c's FS_SharedConfigPath: in the mission pack
// config.cfg is data1's file, read by OS path instead of through the
// searchpath (engine/h2shared/cfgshare.h).  The test redirects config.cfg
// to fs_shared_ospath while that is set, and serves fs_shared_text for it.
static const char *fs_shared_ospath;
static const char *fs_shared_text;

int FS_SharedConfigPath(const char *name, int for_write, char *buf, size_t size)
{
	(void)for_write;
	if (!fs_shared_ospath || strcmp(name, "config.cfg"))
		return 0;
	snprintf(buf, size, "%s", fs_shared_ospath);
	return 1;
}

byte *FS_LoadHunkFileFromOSPath(const char *ospath)
{
	if (fs_shared_ospath && fs_shared_text && !strcmp(ospath, fs_shared_ospath))
		return (byte *)fs_shared_text;
	return NULL;
}

char *FS_MakePath(int base, int *error, const char *path)
{
	(void)base;
	if (error)
		*error = 0;
	snprintf(fs_path_buf, sizeof fs_path_buf, "/tmp/%s", path);
	return fs_path_buf;
}

/* sys_fopen.c's non-Windows half: cmd.c's Cmd_WriteCommands_f calls it. */
FILE *Sys_fopen(const char *path, const char *mode)
{
	return fopen(path, mode);
}

qboolean FS_FileExists(const char *filename, unsigned int *path_id)
{
	(void)filename;
	(void)path_id;
	return fs_file_exists;
}


static cvar_t *cvar_head;

static cvar_t *find_var(const char *name);

void Cvar_Init(void) {}

void Cvar_RegisterVariable(cvar_t *variable)
{
	const char *value = variable->string ? variable->string : "";

	// As cvar.c does: a name that is already registered is refused, so a
	// second Cmd_Init cannot link the same node to itself.
	if (find_var(variable->name))
		return;

	// As cvar.c does: copy the value off, keep it as the default, then set it
	// back through the same path so value/integer are derived from the string.
	variable->default_string = strdup(value);
	variable->string = strdup(value);
	variable->value = (float)atof(value);
	variable->integer = (int)variable->value;
	variable->flags |= (1u << 10);	/* CVAR_REGISTERED */
	variable->next = cvar_head;
	cvar_head = variable;
}

static cvar_t *find_var(const char *name)
{
	cvar_t *v;

	for (v = cvar_head; v; v = v->next)
		if (!strcmp(name, v->name))
			return v;
	return NULL;
}

const char *Cvar_VariableString(const char *var_name)
{
	cvar_t *v = find_var(var_name);

	return v ? v->string : "";
}

cvar_t *Cvar_FindVarAfter(const char *prev_name, unsigned int with_flags)
{
	cvar_t *v;

	if (*prev_name) {
		v = find_var(prev_name);
		if (!v)
			return NULL;
		v = v->next;
	} else {
		v = cvar_head;
	}
	while (v) {
		if ((v->flags & with_flags) || !with_flags)
			break;
		v = v->next;
	}
	return v;
}
qboolean Cvar_Command(void)
{
	cvar_t *v = find_var(Cmd_Argv(0));

	if (!v)
		return false;
	if (Cmd_Argc() >= 2) {
		free((void *)v->string);
		v->string = strdup(Cmd_Argv(1));
		v->value = (float)atof(v->string);
		v->integer = (int)v->value;
	}
	return true;
}

void add_var(const char *spec)
{
	cvar_t *v = calloc(1, sizeof *v);
	char *value = strdup(spec);
	v->name = strsep(&value, " ");
	v->string = value;
	v->flags = 1;
	Cvar_RegisterVariable(v);
}


/* Stand-ins for Raven's default.cfg without shipping Raven's files: same length
 * as the real body, and a 6-byte tail chosen so the FNV-1a 32 matches too.
 * Layout: "bgmtype        cd\n" and "viewsize       100\n", 64-byte
 * "//xxx...\n" comment lines while more than 70 bytes remain, then "//xxx..."
 * and the tail.  The tails were found by a meet-in-the-middle search over
 * [A-Za-z0-9_-]: forward three bytes from the body's FNV state, backward three
 * from the target through the inverse of the FNV prime. */
static void retail_standin(char *buf, size_t len, const char *tail)
{
	size_t n, at;

	strcpy(buf, "bgmtype        cd\nviewsize       100\n");
	at = strlen(buf);
	n = len - at;
	while (n > 70) {
		buf[at++] = '/';
		buf[at++] = '/';
		memset(buf + at, 'x', 61);
		at += 61;
		buf[at++] = '\n';
		n -= 64;
	}
	buf[at++] = '/';
	buf[at++] = '/';
	memset(buf + at, 'x', n - 8);
	at += n - 8;
	memcpy(buf + at, tail, 6);
	at += 6;
	buf[at] = '\0';
	check(at == len, "stand-in length %zu, expected %zu", at, len);
}

// Scripts are copied because the caller can drop its input between steps.
// Use compact names for the three synthetic retail files and the 24K file.
void set_file(const char *spec)
{
	char *body = strdup(spec);
	const char *path = strsep(&body, " ");
	if (!strcmp(path, "default")) {
		static char retail[3165];
		if (body && (!strcmp(body, "pak0") || !strcmp(body, "near"))) {
			retail_standin(retail, 2793, "6IF8Ol");
			if (!strcmp(body, "near")) retail[100] = 'y';
			body = retail;
		} else if (body && !strcmp(body, "pak3")) {
			retail_standin(retail, 3164, "Om2BZG");
			body = retail;
		} else if (body && !strcmp(body, "aug97")) {
			retail_standin(retail, 2646, "5V25Zh");
			body = retail;
		}
		fs_default_cfg = body;
	} else if (!strcmp(path, "config")) {
		if (body && !strcmp(body, "large")) {
			static char large[24576];
			memset(large, ' ', 24000);
			for (int i = 79; i < 24000; i += 80) large[i] = '\n';
			strcpy(large + 24000, "bgmtype \"midi\"\n");
			body = large;
		}
		fs_config_cfg = body;
	} else if (!strcmp(path, "shared")) {
		fs_shared_ospath = "/userdir/data1/config.cfg";
		fs_shared_text = body;
	} else if (!strcmp(path, "autoexec")) {
		fs_autoexec_cfg = body;
	} else {
		check(!strcmp(path, "hexen.rc"), "unknown file %s", path);
		fs_file_exists = 1;
		fs_hunk_text = body;
	}
}

#include "vm_commands.inc"
