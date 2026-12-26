// SPDX-License-Identifier: GPL-2.0-or-later
// Run once per C build. Everything before the HW layout must be identical.
#include "q_stdinc.h"
#include "sizebuf.h"
#include "msg_io.h"
#ifdef H2W
#include "protocol.h"
#endif
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// sizebuf.c uses caller storage; allocation and overflow are never expected.
void Sys_Error(const char *fmt, ...) { (void)fmt; abort(); }
void CON_Printf(unsigned flags, const char *fmt, ...) { (void)flags; (void)fmt; abort(); }
void *Hunk_AllocName(int size, const char *name) { (void)size; (void)name; abort(); }

sizebuf_t net_message;
static sizebuf_t output, other;
static byte wire[4096], input[4096];

static void hex(const void *ptr, size_t len)
{
	const byte *p = ptr;
	if (!len) putchar('-');
	while (len--) printf("%02x", *p++);
}

static unsigned bits(float f)
{
	unsigned u;
	memcpy(&u, &f, sizeof u);
	return u;
}

static float value(unsigned u)
{
	float f;
	memcpy(&f, &u, sizeof f);
	return f;
}

static void written(void)
{
	putchar(' ');
	hex(wire, output.cursize);
	putchar('\n');
}

static void integers(const char *op, void (*write_int)(sizebuf_t *, int), const int *v, size_t n)
{
	for (size_t i = 0; i < n; ++i) {
		SZ_Clear(&output);
		write_int(&output, v[i]);
		printf("write %s %d", op, v[i]);
		written();
	}
}

static void floats(const char *op, void (*write_float)(sizebuf_t *, float), const float *v, size_t n)
{
	for (size_t i = 0; i < n; ++i) {
		SZ_Clear(&output);
		write_float(&output, v[i]);
		printf("write %s %08x", op, bits(v[i]));
		written();
	}
}

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void writes(void)
{
	const int bytes[] = {0, 127, -128, -1, 255, -129, 256};
	const int shorts[] = {0x1234, 32767, -32768, -1, 65535, 65536, -32769, 0x12345678};
	const int longs[] = {0x12345678, -1, INT_MIN, INT_MAX, 0};
	const float raw[] = {1, 0, -0.0f, value(0x40490fdb), value(0x7fc00000), value(0xffc00000),
		value(0x7f800001), value(0x7f800000), value(0xff800000), value(1)};
	// Preserve even the out-of-range conversions. These record the x86-64 C
	// compiler's answer (INT_MIN), not a portable C float-to-int guarantee.
	const float coords[] = {0, 1, -1, .5f, -.5f, .0625f, -.0625f, .0624f, -.0624f,
		4095.875f, -4095.875f, 4096, -4096, value(0x7fc00000), value(0xff800000),
		value(0x7f800000), 2147483648.f, 268435456.f, 536870912.f, 268435424.f, 268435440.f};
	const float angles[] = {0, 1, 45, 90, 180, 359.9f, 360, -45, -90, .5f, -.5f,
		.703125f, -.703125f, .00274658203125f, -.00274658203125f, value(0x7fc00000),
		value(0xff800000), value(0x7f800000), 1e7f, 1e8f, 1e9f, 2e9f, 3e9f, 4e9f};
	char big[2101];
	const char *strings[] = {NULL, "", "a", "abc", "\xff\x80", "0123456789abcdefghijklmnopqrstuvwxyz", big};
	memset(big, 'A', sizeof big - 1);
	big[sizeof big - 1] = 0;
	integers("char", MSG_WriteChar, bytes, COUNT(bytes));
	integers("byte", MSG_WriteByte, bytes, COUNT(bytes));
	integers("short", MSG_WriteShort, shorts, COUNT(shorts));
	integers("long", MSG_WriteLong, longs, COUNT(longs));
	floats("float", MSG_WriteFloat, raw, COUNT(raw));
	floats("coord", MSG_WriteCoord, coords, COUNT(coords));
	floats("angle", MSG_WriteAngle, angles, COUNT(angles));
	for (size_t i = 0; i < COUNT(strings); ++i) {
		SZ_Clear(&output);
		MSG_WriteString(&output, strings[i]);
		printf("write string ");
		if (strings[i]) hex(strings[i], strlen(strings[i]) + 1);
		else printf("null");
		written();
	}
}

static void state(void)
{
	printf(" %d %d\n", msg_readcount, msg_badread);
}

static void packet(const void *p, size_t len)
{
	memset(input, 0xcc, sizeof input);
	memcpy(input, p, len);
	net_message.cursize = (int)len;
	MSG_BeginReadingFrom(&net_message);
	printf("packet ");
	hex(input, len);
	state();
}

// Emit one observation after *each* operation, including direct writes by
// callers to the exported globals. Never reconstruct state from packet length.
static void reads(const char *ops)
{
	for (; *ops; ++ops) {
		switch (*ops) {
		case 'c': printf("read char %d", MSG_ReadChar()); break;
		case 'b': printf("read byte %d", MSG_ReadByte()); break;
		case 's': printf("read short %d", MSG_ReadShort()); break;
		case 'l': printf("read long %d", MSG_ReadLong()); break;
		case 'f': printf("read float %08x", bits(MSG_ReadFloat())); break;
		case 'x': printf("read coord %08x", bits(MSG_ReadCoord())); break;
		case 'a': printf("read angle %08x", bits(MSG_ReadAngle())); break;
		case 't': {
			const char *s = MSG_ReadString();
			printf("read string "); hex(s, strlen(s) + 1); break;
		}
		case 'o':
			MSG_BeginReadingFrom(&other);
			printf("read other "); hex(other.data, other.cursize); break;
		case 'd': MSG_BeginReading(); printf("read default -"); break;
		case 'r': msg_readcount = msg_badread = 0; printf("read rewind -"); break;
		case '!': msg_badread = 1; printf("read sticky -"); break;
#ifdef H2W
		case 'A': printf("read angle16 %08x", bits(MSG_ReadAngle16())); break;
		case 'L': {
			const char *s = MSG_ReadStringLine();
			printf("read line "); hex(s, strlen(s) + 1); break;
		}
		case 'U': case 'u': {
			usercmd_t cmd;
			memset(&cmd, 0xa5, sizeof cmd);
			MSG_ReadUsercmd(&cmd, *ops == 'U');
			printf("read %s ", *ops == 'U' ? "cmdlong" : "cmdshort");
			hex(&cmd, sizeof cmd); break;
		}
#endif
		default: abort();
		}
		state();
	}
}

static void mixed(void)
{
	const float coords[] = {0, 1, -1, 123.5f, -123.5f};
	const float angles[] = {0, 45, 90, 180, 270, -45};
	SZ_Clear(&output);
	MSG_WriteByte(&output, 0x5a);
	MSG_WriteChar(&output, -7);
	MSG_WriteShort(&output, -12345);
	MSG_WriteLong(&output, 0x0badf00d);
	MSG_WriteFloat(&output, 3.5f);
	MSG_WriteString(&output, "hello world");
	for (size_t i = 0; i < COUNT(coords); ++i) MSG_WriteCoord(&output, coords[i]);
	for (size_t i = 0; i < COUNT(angles); ++i) MSG_WriteAngle(&output, angles[i]);
	printf("write mixed -");
	written();
	packet(wire, output.cursize);
	reads("bcslftxxxxxaaaaaa");
}

static void read_cases(void)
{
	static byte alternate[] = {0xaa, 0xbb, 0xcc, 0xdd};
	SZ_Init(&other, alternate, sizeof alternate);
	other.cursize = sizeof alternate;
	packet("\0\x7f\x80\xff", 4); reads("ccccc");
	packet("\0\x7f\x80\xff", 4); reads("bbbb");
	packet("\x34\x12\xff\xff\0\x80\xff\x7f", 8); reads("ssss");
	packet("\x78\x56\x34\x12\xff\xff\xff\xff\0\0\0\x80\xff\xff\xff\x7f", 16); reads("llll");
	packet("\xdb\x0f\x49\x40\0\0\xc0\x7f\1\0\x80\x7f\0\0\x80\x7f"
	       "\0\0\x80\xff\1\0\0\0\0\0\0\x80", 28); reads("fffffff");
	packet("\0\0\x08\0\xf8\xff\1\0\0\x80\0\x40\xe0\x80", 14); reads("xxxxxaaaa");
	packet("abc\0\0\xff\x80" "A\0xy", 11); reads("ttttt");
	byte big[2100];
	for (size_t i = 0; i < sizeof big; ++i) big[i] = 'A' + i % 26;
	packet(big, sizeof big); reads("tt");
	packet("\x34", 1); reads("sb");
	packet("\x34\x12\x56", 3); reads("l");
	packet("\x34\x12", 2); reads("sl");
	packet("\x34\x12\x56", 3); reads("bsb");
	packet("", 0); reads("cbslxa");
	packet("", 0); reads("ff");
	packet("\xdb\x0f\x49", 3); reads("f");
	packet("\xdb\x0f\x49\x40", 4); reads("f");
	packet(alternate, 4); reads("dbrb");
	packet("\x11\x22\x33\x44", 4); reads("obbbbdbb");
	packet("", 0); reads("!b");
	packet("\1", 1); reads("b");
}

#ifdef H2W
static void command(const usercmd_t *cmd, qboolean full, int truncate)
{
	SZ_Clear(&output);
	MSG_WriteUsercmd(&output, cmd, full);
	printf("write %s ", full ? "cmdlong" : "cmdshort");
	hex(cmd, sizeof *cmd);
	written();
	for (int n = truncate ? 0 : output.cursize; n <= output.cursize; ++n) {
		packet(wire, n);
		reads(full ? "U" : "u");
	}
}

static void world(void)
{
	printf("layout %zu %zu %zu %zu %zu %zu %zu %zu %zu %zu\n",
		sizeof(usercmd_t), _Alignof(usercmd_t), offsetof(usercmd_t, msec),
		offsetof(usercmd_t, angles), offsetof(usercmd_t, forwardmove),
		offsetof(usercmd_t, sidemove), offsetof(usercmd_t, upmove),
		offsetof(usercmd_t, buttons), offsetof(usercmd_t, impulse), offsetof(usercmd_t, light_level));
	const float angles[] = {0, 1, 45, 90, 180, 359.9f, 360, -90, .00274658203125f,
		-.00274658203125f, value(0x7fc00000), value(0xff800000), value(0x7f800000), 1e7f, 1e8f, 1e9f};
	floats("angle16", MSG_WriteAngle16, angles, COUNT(angles));
	packet("\0\x40\0\xc0\xee\xff", 6); reads("AAAA");
	packet("ab\ncd\0e\nf\r\n", 11); reads("LLLLL");
	packet("\xff\x80\nxyz", 6); reads("LL");
	usercmd_t cmd;
	memset(&cmd, 0, sizeof cmd);
	command(&cmd, false, 0);
	command(&cmd, true, 0);
	cmd.angles[1] = 90; cmd.angles[2] = 180;
	command(&cmd, false, 0);
	cmd.angles[0] = 10; cmd.angles[2] = 0;
	cmd.msec = 13; cmd.forwardmove = 100; cmd.sidemove = -50;
	cmd.buttons = 3; cmd.impulse = 7; cmd.light_level = 64;
	command(&cmd, false, 0);
	command(&cmd, true, 0);
	cmd.angles[2] = -45; cmd.upmove = -512;
	command(&cmd, false, 1);
	command(&cmd, true, 1);
}
#endif

int main(void)
{
	SZ_Init(&output, wire, sizeof wire);
	SZ_Init(&net_message, input, sizeof input);
	printf("sizebuf %zu\n", sizeof(sizebuf_t));
	writes();
	read_cases();
	mixed();
#ifdef H2W
	world();
#endif
	return ferror(stdout) != 0;
}
