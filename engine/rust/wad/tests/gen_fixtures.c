// SPDX-License-Identifier: GPL-2.0-or-later
// Directed wad.c calls, with the engine's file, free and fatal observers.
#include "quakedef.h"

#include <assert.h>
#include <limits.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define GUARD 16
static _Alignas(8) byte storage[4096 + GUARD * 2];
#define zone (storage + GUARD)
static byte image[1024];
static size_t image_len, mapped;
static char events[256], error[256];
static jmp_buf fatal;

static void hex(const void *data, size_t n)
{
	const byte *p = data;
	if (!n)
		putchar('-');
	for (size_t i = 0; i < n; i++)
		printf("%02x", p[i]);
}

static int offset(const void *p)
{
	return p ? (int)((const byte *)p - zone) : -1;
}

static void event(const char *fmt, ...)
{
	size_t pos = strlen(events);
	va_list args;
	va_start(args, fmt);
	int n = vsnprintf(events + pos, sizeof(events) - pos, fmt, args);
	va_end(args);
	assert(n > 0 && (size_t)n < sizeof(events) - pos);
}

byte *FS_LoadMallocFile(const char *path, unsigned int *path_id)
{
	event("L%d:%s;", path_id != NULL, path);
	if (!image_len)
		return NULL;
	memset(storage, 0xee, sizeof(storage));
	memcpy(zone, image, image_len);
	mapped = image_len;
	return zone;
}

void __real_free(void *p);
void __wrap_free(void *p)
{
	if ((uintptr_t)p - (uintptr_t)storage < sizeof(storage))
		event("F%d;", offset(p));
	else
		__real_free(p);
}

FUNC_NORETURN void Sys_Error(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	int n = vsnprintf(error, sizeof(error), fmt, args);
	va_end(args);
	assert(n > 0 && (size_t)n < sizeof(error));
	longjmp(fatal, 1);
}

static void reset(void)
{
	puts("reset");
	wad_base = NULL;
	wad_numlumps = 0;
	wad_lumps = NULL;
	mapped = 0;
	memset(storage, 0xee, sizeof(storage));
}

// Every operation, even a fatal one, carries the entire mapping, globals and
// ordered observer trace. The two guards are implicit, never part of the wad.
static void state(void)
{
	printf(" %d %d %d %s ", wad_numlumps, offset(wad_base), offset(wad_lumps),
		events[0] ? events : "-");
	hex(error, strlen(error));
	putchar(' ');
	hex(zone, mapped);
	putchar('\n');
	for (size_t i = 0; i < sizeof(storage); i++)
		if (i < GUARD || i >= GUARD + mapped)
			assert(storage[i] == 0xee);
	events[0] = error[0] = 0;
}

static void put32(byte *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (byte)(v >> (8 * i));
}

struct lump {
	char name[16];
	byte type;
	const byte *data;
	int len, size;
};
static const byte font[] = {16,0,0,0, 8,0,0,0, 'F','O','N','T'};
static const byte menu[] = {2,1,0,0, 4,3,0,0, 1,2,3,4};
static const byte palette[] = {0,1,2,3,4,5,6,7};
static const struct lump gfx[] = {
	{"TINYFONT", TYP_QPIC, font, 12, 12},
	{"Gfx/Pic1", TYP_QPIC, menu, 12, 12},
	{"MiXtEd", TYP_NONE, NULL, 0, 0},
	{"PALETTE", TYP_PALETTE, palette, 8, 8},
};
static const struct lump one[] = {{"GAUNTLET", TYP_QPIC, font, 12, 12}};
static const struct lump names[] = {
	{""}, {"a"}, {"Z"}, {"MiXeDcAsE"}, {"abcdefghijklmno"},
	{"ABCDEFGHIJKLMNOP"}, {"\x80" "A"},
	{"AB\0\x11\x22\x33\x44\x55\x66\x77\x88\x99\xaa\xbb\xcc\xdd"},
};
static const struct lump endian[] = {{"BIGVALS", TYP_NONE, palette, 8, 0x01020304}};
static const struct lump odd[] = {
	{"TINYFONT", TYP_QPIC, font, 12, 12},
	{"PALETTE", TYP_PALETTE, palette, 8, 8},
};

static void load(const char *path, const char *id, const struct lump *lumps,
		size_t count, size_t table, size_t data)
{
	image_len = 0; // No id means a missing file, not an empty wad.
	if (id) {
		memset(image, 0, sizeof(image));
		memcpy(image, id, 4);
		put32(image + 4, count);
		put32(image + 8, table);
		assert(table + count * 32 <= data && data <= sizeof(image));
		for (size_t i = 0; i < count; i++) {
			const struct lump *l = &lumps[i];
			byte *entry = image + table + 32 * i;
			put32(entry, data);
			put32(entry + 4, l->len);
			put32(entry + 8, l->size);
			entry[12] = l->type;
			memcpy(entry + 16, l->name, 16);
			assert(data + l->len <= sizeof(image));
			if (l->len)
				memcpy(image + data, l->data, l->len);
			data += l->len;
		}
		image_len = data;
	}
	printf("load %s ", path);
	hex(image, image_len);
	if (!setjmp(fatal))
		W_LoadWadFile(path);
	printf(" | -");
	state();
}
#define LOAD(lumps) load("gfx.wad", "WAD2", lumps, COUNT(lumps), 12, 12 + COUNT(lumps) * 32)

static void lookup(const char *kind, const char *name)
{
	printf("%s ", kind);
	hex(name, strlen(name));
	printf(" | ");
	if (!setjmp(fatal)) {
		void *p = *kind == 'i' ? W_GetLumpinfo(name) : W_GetLumpName(name);
		printf("%d", offset(p));
	} else {
		putchar('-');
	}
	state();
}

static void pic(uint32_t width, uint32_t height)
{
	qpic_t p;
	memset(&p, 0x5a, sizeof(p));
	put32((byte *)&p.width, width);
	put32((byte *)&p.height, height);
	printf("pic ");
	hex(&p, sizeof(p));
	SwapPic(&p);
	printf(" | ");
	hex(&p, sizeof(p));
	state();
}

int main(void)
{
	_Static_assert(sizeof(lumpinfo_t) == 32, "on-disk stride");
	printf("layout %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu\n",
		sizeof(wadinfo_t), offsetof(wadinfo_t, identification), offsetof(wadinfo_t, numlumps),
		offsetof(wadinfo_t, infotableofs), sizeof(lumpinfo_t), _Alignof(lumpinfo_t),
		offsetof(lumpinfo_t, filepos), offsetof(lumpinfo_t, disksize), offsetof(lumpinfo_t, size),
		offsetof(lumpinfo_t, type), offsetof(lumpinfo_t, compression), offsetof(lumpinfo_t, pad1),
		offsetof(lumpinfo_t, pad2), offsetof(lumpinfo_t, name), sizeof(qpic_t), _Alignof(qpic_t),
		offsetof(qpic_t, width), offsetof(qpic_t, height), offsetof(qpic_t, data));
	const int values[] = {0x01020304, 1, -1, 0, 0x7f000001, INT_MIN};
	for (size_t i = 0; i < COUNT(values); i++)
		printf("long %d %d\n", values[i], (int)LittleLong(values[i]));

	reset();
	load("gfx.wad", "WAD2", NULL, 0, 12, 12);
	lookup("info", "tinyfont");
	lookup("info", "");
	lookup("data", "tinyfont");

	reset();
	LOAD(one);
	lookup("info", "gauntlet");
	lookup("info", "GAUNTLET");
	lookup("info", "GaUnTlEt");
	lookup("info", "nope");
	lookup("info", "gauntle");
	lookup("info", "GauntletAndMore");
	lookup("data", "gauntlet");
	lookup("data", "GAUNTLET");

	reset();
	LOAD(names);
	// Never strcmp two matching unterminated names. The mapping checks all 16 bytes.
	const char *keys[] = {"", "a", "A", "Z", "mixedcase", "MiXeDcAsE", "abcdefghijklmno",
		"ABCDEFGHIJKLMNO", "\x80" "A", "AB"};
	for (size_t i = 0; i < COUNT(keys); i++)
		lookup("info", keys[i]);

	reset();
	LOAD(endian);
	reset();
	LOAD(gfx);
	lookup("info", "tinyfont");
	lookup("info", "GFX/pIC1");
	lookup("info", "mixted");
	lookup("info", "TINYFONTANDMORE");
	lookup("data", "TinyFontAndMoreThan16");
	lookup("info", "palette");
	lookup("data", "tinyfont");
	lookup("data", "palette");

	reset();
	load("gfx.wad", "WAD2", odd, COUNT(odd), 13, 78); // #249
	lookup("info", "tinyfont");
	lookup("info", "palette");
	lookup("data", "tinyfont");

	reset();
	const char *ids[] = {"WAD3", "2DAW", "XAD2", "WXD2", "WAX2", "WADX"};
	for (size_t i = 0; i < COUNT(ids); i++)
		load("gfx.wad", ids[i], one, 1, 12, 44);
	LOAD(gfx);
	lookup("info", "tinyfont");

	reset();
	load("NOTHERE.wad", NULL, NULL, 0, 0, 0);
	lookup("info", "tinyfont");
	LOAD(one);

	reset();
	LOAD(gfx);
	LOAD(one);
	lookup("info", "tinyfont");
	lookup("info", "gauntlet");
	LOAD(gfx);
	lookup("data", "tinyfont");
	// Fatal reloads leave the prior count and table but replace the base.
	load("bad.wad", "WAD3", one, 1, 16, 48);
	load("missing.wad", NULL, NULL, 0, 0, 0);
	LOAD(gfx);

	reset();
	pic(0x102, 0x304);
	pic(0x80000001, 0xffffffff);
	pic(0x02010000, 0x04030000);
	pic(0, 0);
	pic(1, 1);
	return 0;
}
