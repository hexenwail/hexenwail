/* HexenWorld client movement state from engine/hexen2/cl_hw.c before #1735.
 * Copyright (C) 2026 Hexenwail contributors.
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */
#include "quakedef.h"
#include "cl_hw.h"
#include "../../../hexenworld/shared/pmove.h"

sizebuf_t net_message;
#ifdef ORIGINAL
movevars_t movevars;
static struct { float maxspeed, entgravity; } hwcl_server_state;
#define HW_PROTOCOL_VERSION 25

/* Protocol 24 sends no movevars, and a zeroed movevars_t means no gravity and
 * a maxspeed of zero.  These are hwsv's own cvar defaults (sv_phys.c). */
static void HWCL_DefaultMoveVars (void)
{
	movevars.gravity = 800.0f;
	movevars.stopspeed = 100.0f;
	movevars.maxspeed = 360.0f;
	movevars.spectatormaxspeed = 500.0f;
	movevars.accelerate = 10.0f;
	movevars.airaccelerate = 0.7f;
	movevars.wateraccelerate = 10.0f;
	movevars.friction = 4.0f;
	movevars.waterfriction = 1.0f;
	movevars.entgravity = 1.0f;
}

static void original (int hwcl_protocol)
{
	HWCL_DefaultMoveVars ();
	if (hwcl_protocol >= HW_PROTOCOL_VERSION)
	{
		/* SV_New_f writes these in movevars_t field order. */
		movevars.gravity = MSG_ReadFloat ();
		movevars.stopspeed = MSG_ReadFloat ();
		movevars.maxspeed = MSG_ReadFloat ();
		movevars.spectatormaxspeed = MSG_ReadFloat ();
		movevars.accelerate = MSG_ReadFloat ();
		movevars.airaccelerate = MSG_ReadFloat ();
		movevars.wateraccelerate = MSG_ReadFloat ();
		movevars.friction = MSG_ReadFloat ();
		movevars.waterfriction = MSG_ReadFloat ();
		movevars.entgravity = MSG_ReadFloat ();
		hwcl_server_state.maxspeed = movevars.maxspeed;
		hwcl_server_state.entgravity = movevars.entgravity;
	}
}
#endif

static uint64_t hash = UINT64_C(14695981039346656037);
static void feed (const void *data, size_t len)
{
	const unsigned char *bytes = data;
	while (len--) hash = (hash ^ *bytes++) * UINT64_C(1099511628211);
}

static void checkpoint (int protocol, int variant, int prefixes)
{
	printf ("%d %d %d %016llx\n", protocol, variant, prefixes, (unsigned long long)hash);
	hash = UINT64_C(14695981039346656037);
}

#ifndef ORIGINAL
static char announcement[112];
static int cancel_announcement;
static int mount_cursor, cancel_mount, reject_mount;
int Host_TryHWMount (const char *dir, int *mounted)
{
	mount_cursor = dir ? msg_readcount : -1;
	if (!cancel_mount) *mounted = dir && !reject_mount;
	return cancel_mount;
}

int Host_PacketError (int kind, const char *message)
{
	if (kind != 1 || cancel_mount) return 2;
	if (reject_mount)
		return mount_cursor == 11 && !strcmp (message, "Invalid HexenWorld server game directory: hw") ? 1 : 2;
	if (mount_cursor != -1 ||
	    strcmp (message, "Invalid HexenWorld server game directory"))
		return 2;
	return 1;
}
#endif

/* Stop exactly where the original would disconnect, fail the mount, or
 * clear the map. Compare both cursor positions, not just the final one. */
static int check (sizebuf_t *buf)
{
	int protocol, count = -99, result, ready = 0, player = -1, spectator = -1;
	hwcl_serverdata_t data = {0};
	float speed = 0, gravity = 0;
	int header_bytes = 0;
	memset (&movevars, 0xa5, sizeof(movevars));
#ifdef ORIGINAL
	result = 0;
	hwcl_server_state.maxspeed = hwcl_server_state.entgravity = 0;
	MSG_BeginReadingFrom (buf);
	protocol = MSG_ReadLong ();
	if (protocol == 24 || protocol == 25 || protocol == 26 || protocol == 100) {
		count = MSG_ReadLong ();
		const char *dir = MSG_ReadString ();
		result = -1;
		if (!msg_badread && strlen (dir) < sizeof(data.gamedir)) {
			result = 1;
			q_strlcpy (data.gamedir, dir, sizeof(data.gamedir));
			header_bytes = msg_readcount;
			int slot = MSG_ReadByte ();
			q_strlcpy (data.levelname, MSG_ReadString (), sizeof(data.levelname));
			original (protocol);
			ready = !msg_badread;
			if (ready) { player = slot & 127; spectator = slot >> 7; }
			speed = hwcl_server_state.maxspeed;
			gravity = hwcl_server_state.entgravity;
		}
	}
#else
	MSG_BeginReadingFrom (buf);
	announcement[0] = 0;
	mount_cursor = 0;
	result = -2;
	int error = HWCL_TryReadServerData (&data, &protocol, &count, &result);
	if (error) {
		if (error != 1 || result != -2 || mount_cursor != -1) return 1;
		result = -1; /* original header outcome for the differential hash */
	}
	if (result == 1) header_bytes = mount_cursor;
	else if (mount_cursor != result) return 1;
	char expected[112] = {0};
	if (!result)
		snprintf (expected, sizeof(expected), "HexenWorld server returned unsupported protocol %d.\n", protocol);
	if (result != 1 && strcmp (announcement, expected)) return 1;
	if (result == 1) {
		ready = !msg_badread;
		snprintf (expected, sizeof(expected), "HexenWorld server set the gamedir to %s\n", data.gamedir);
		if (strcmp (announcement, expected)) return 1;
		/* The frozen C digest includes two redundant copies only for
		 * protocols that actually carried a movevars snapshot. */
		if (protocol >= 25) {
			speed = movevars.maxspeed;
			gravity = movevars.entgravity;
		}
		if (ready) { player = data.player; spectator = data.spectator; }
	}
#endif
	int fields[] = { protocol, count, result, header_bytes, ready, player, spectator, msg_readcount, msg_badread };
	feed (fields, sizeof(fields));
	if (result == 1) {
		feed (data.gamedir, strlen(data.gamedir) + 1);
		feed (data.levelname, strlen(data.levelname) + 1);
	}
	feed (&movevars, sizeof(movevars));
	feed (&speed, sizeof(speed));
	feed (&gravity, sizeof(gravity));
	return 0;
}

#ifndef ORIGINAL
static int live_overrides (void)
{
	byte wire[] = {0, 0, 0xa0, 0x43, 0, 0, 0, 0x3f, 1};
	sizebuf_t buf = { .data = wire, .maxsize = sizeof(wire), .cursize = sizeof(wire) };
	movevars_t expected = movevars;
	MSG_BeginReadingFrom (&buf);
	HWCL_ReadMoveVar (49);
	expected.maxspeed = 320;
	if (msg_badread || msg_readcount != 4 || memcmp (&movevars, &expected, sizeof(expected)))
		return 1;
	HWCL_ReadMoveVar (50);
	expected.entgravity = 0.5f;
	if (msg_badread || msg_readcount != 8 || memcmp (&movevars, &expected, sizeof(expected)) ||
	    MSG_ReadByte () != 1)
		return 1;

	for (int service = 49; service <= 50; ++service) {
		for (int cut = 0; cut < 4; ++cut) {
			movevars = expected;
			movevars_t partial = expected;
			if (service == 49) partial.maxspeed = 0;
			else partial.entgravity = 0;
			buf.cursize = cut;
			MSG_BeginReadingFrom (&buf);
			HWCL_ReadMoveVar (service);
			if (!msg_badread || msg_readcount || memcmp (&movevars, &partial, sizeof(partial)))
				return 1;
		}
	}
	return 0;
}

void Sys_Error (const char *fmt, ...)
{
	fprintf (stderr, "unexpected queue error: %s\n", fmt);
	abort ();
}

void CON_Printf (unsigned flags, const char *fmt, ...)
{
	(void)flags;
	fprintf (stderr, "unexpected console diagnostic: %s\n", fmt);
	abort ();
}

static int offset_errors;
int Host_TryPacketPrint (const char *text)
{
	if (!strcmp (text, "HexenWorld sound list offset out of range.\n")) offset_errors++;
	else q_strlcpy (announcement, text, sizeof(announcement));
	return cancel_announcement ? 3 : 0;
}

static int cancelled_serverdata (void)
{
	byte wire[] = {25,0,1,0, 7,0,0,0, 'h','w',0, 2,'x',0};
	sizebuf_t buf = { .data = wire, .maxsize = sizeof(wire), .cursize = sizeof(wire) };
	hwcl_serverdata_t data = { .player = -1 };
	int protocol, count = -1, status = -1;
	movevars_t before = movevars;
	/* A full 32-bit version with v25 in its low word is not v25. */
	MSG_BeginReadingFrom (&buf);
	if (HWCL_TryReadServerData (&data, &protocol, &count, &status) ||
	    protocol != 65561 || status || count != -1 || msg_readcount != 4 || msg_badread ||
	    strcmp (announcement, "HexenWorld server returned unsupported protocol 65561.\n")) return 1;
	wire[0] = 27;
	wire[2] = 0;
	status = -1;
	cancel_announcement = 1;
	MSG_BeginReadingFrom (&buf);
	if (HWCL_TryReadServerData (&data, &protocol, &count, &status) != 3 ||
	    msg_readcount != 4 || count != -1 || status != -1) return 1;
	wire[0] = 24;
	MSG_BeginReadingFrom (&buf);
	if (HWCL_TryReadServerData (&data, &protocol, &count, &status) != 3 ||
	    status != 1 || msg_readcount != 11 ||
	    data.player != -1 || memcmp (&movevars, &before, sizeof(before))) return 1;
	cancel_announcement = 0;
	announcement[0] = 0;
	cancel_mount = 3;
	status = -1;
	MSG_BeginReadingFrom (&buf);
	if (HWCL_TryReadServerData (&data, &protocol, &count, &status) != 3 ||
	    status != -1 || mount_cursor != 11 || msg_readcount != 11 || announcement[0] ||
	    data.player != -1 || memcmp (&movevars, &before, sizeof(before))) return 1;
	buf.cursize = 10; /* no directory terminator: reset cancellation wins */
	MSG_BeginReadingFrom (&buf);
	if (HWCL_TryReadServerData (&data, &protocol, &count, &status) != 3 ||
	    status != -1 || mount_cursor != -1 || !msg_badread || announcement[0]) return 1;
	cancel_mount = 0;
	reject_mount = 1;
	buf.cursize = sizeof(wire);
	MSG_BeginReadingFrom (&buf);
	if (HWCL_TryReadServerData (&data, &protocol, &count, &status) != 1 ||
	    status != -1 || msg_readcount != 11 || msg_badread || announcement[0] ||
	    data.player != -1 || memcmp (&movevars, &before, sizeof(before))) return 1;
	reject_mount = 0;
	return 0;
}

static int precache_lists (void)
{
	char names[5][MAX_QPATH] = {"reserved", "keep", "", "", "guard"};
	int count = 1, dirty = 0, end;
	const hwcl_precache_list_t lists[2] = {{names, 4, &count}};
	byte wire[] = {1,0,0,0, 'a',0, 'b',0, 'c',0, 0, 3,0,0,0, 1};
	sizebuf_t buf = { .data = wire, .maxsize = sizeof(wire) };
	static const byte expected[] = "\004soundlist 7 3";
	byte data[sizeof(expected)];
	sizebuf_t queue = { .data = data, .maxsize = sizeof(data) };
	/* A completed name survives a later truncation. The short offset is
	 * rejected, whereas an incomplete string or trailer stops the chunk. */
	for (int cut = 0; cut < 15; ++cut) {
		names[2][0] = names[3][0] = 0;
		buf.cursize = cut;
		MSG_BeginReadingFrom (&buf);
		if (HWCL_TryPrecacheList (lists, 0, 26, &dirty, 7, &queue, &end)) return 1;
		int cursor = cut < 4 ? 0 : cut > 11 ? 11 : cut;
		if (queue.cursize || end != (cut < 4 ? -1 : 0) || !msg_badread || msg_readcount != cursor ||
		    strcmp (names[2], cut >= 6 ? "a" : "") || strcmp (names[3], cut >= 8 ? "b" : ""))
			return 1;
	}
	buf.cursize = sizeof(wire);
	MSG_BeginReadingFrom (&buf);
	if (HWCL_TryPrecacheList (lists, 0, 26, &dirty, 7, &queue, &end) || end ||
	    queue.cursize != sizeof(expected) || memcmp (data, expected, sizeof(expected)) ||
	    msg_badread || MSG_ReadByte () != 1 || strcmp (names[1], "keep") ||
	    strcmp (names[2], "a") || strcmp (names[3], "b"))
		return 1;
	queue.cursize = 0;
	wire[0] = 3;
	wire[11] = 0;
	MSG_BeginReadingFrom (&buf);
	if (HWCL_TryPrecacheList (lists, 0, 26, &dirty, 7, &queue, &end) || end != 4 || queue.cursize ||
	    msg_badread || MSG_ReadByte () != 1 || strcmp (names[4], "guard"))
		return 1;
	const unsigned offsets[] = {4, 0x7fffffff, 0x80000000, 0xffffffff};
	for (size_t i = 0; i < sizeof(offsets)/sizeof(offsets[0]); ++i) {
		for (int j = 0; j < 4; ++j) wire[j] = offsets[i] >> (8 * j);
		MSG_BeginReadingFrom (&buf);
		if (HWCL_TryPrecacheList (lists, 0, 26, &dirty, 7, &queue, &end) || end != -1 || queue.cursize ||
		    msg_badread || msg_readcount != 4)
			return 1;
	}
	/* Classic lists have neither long. Truncate the stored path, not
	 * the wire read, and stop at the empty string before the next opcode. */
	byte classic[MAX_QPATH + 5];
	memset (classic, 'x', MAX_QPATH + 2);
	classic[MAX_QPATH + 2] = classic[MAX_QPATH + 3] = 0;
	classic[MAX_QPATH + 4] = 1;
	buf.data = classic;
	buf.maxsize = buf.cursize = sizeof(classic);
	MSG_BeginReadingFrom (&buf);
	if (HWCL_TryPrecacheList (lists, 0, 25, &dirty, 7, &queue, &end) || end != 2 || queue.cursize ||
	    dirty || offset_errors != 8 ||
	    msg_badread || MSG_ReadByte () != 1 || strcmp (names[0], "reserved") ||
	    memcmp (names[1], classic, MAX_QPATH - 1) || names[1][MAX_QPATH - 1])
		return 1;
	return 0;
}

static const char *expected_line;
static int logged, spawning;

int Host_TryPacketDebug (const char *text)
{
	const char prefix[] = "HexenWorld server command: ";
	logged++;
	return strncmp (text, prefix, sizeof(prefix) - 1) || strcmp (text + sizeof(prefix) - 1, expected_line);
}

int Host_TryLoadingStatus (const char *text)
{
	spawning++;
	return logged != 1 || strcmp (text, "Spawning");
}

static int signon_commands (void)
{
	static const struct {
		const char *line;
		hwcl_signon_action_t action;
	} cases[] = {
		{"cmd prespawn 17 2\n", HWCL_FORWARD}, {"CmD SpAwN 17\n", HWCL_SPAWN},
		{"cmd begin", HWCL_FORWARD}, {"CMD BEGIN 17\n", HWCL_FORWARD},
		{"SKINS\n", HWCL_SKINS}, {"Changing\n", HWCL_CHANGING},
		{"reconnect\n", HWCL_RECONNECT}, {"skins", HWCL_IGNORE},
		{"changing\nextra", HWCL_IGNORE}, {"reconnect\r\n", HWCL_IGNORE},
		{"cmd spawn", HWCL_IGNORE}, {"cmd prespawn", HWCL_IGNORE},
		{"cmd echo hello\n", HWCL_IGNORE}, {"", HWCL_IGNORE}
	};
	for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
		byte wire[64];
		int n = strlen (cases[i].line) + 1;
		memcpy (wire, cases[i].line, n);
		wire[n] = 1;
		sizebuf_t buf = { .data = wire, .maxsize = sizeof(wire), .cursize = n + 1 };
		byte data[64];
		sizebuf_t queue = { .data = data, .maxsize = sizeof(data) };
		hwcl_signon_action_t action;
		expected_line = cases[i].line;
		logged = spawning = 0;
		MSG_BeginReadingFrom (&buf);
		if (HWCL_TrySignonCommand (&queue, &action) || action != cases[i].action ||
		    logged != 1 || spawning != (action == HWCL_SPAWN) || msg_badread || msg_readcount != n ||
		    MSG_ReadByte () != 1)
			return 1;
		/* Even a complete prefix is not actionable without its NUL. */
		for (int cut = 0; cut < n; ++cut) {
			buf.cursize = cut;
			logged = spawning = queue.cursize = 0;
			MSG_BeginReadingFrom (&buf);
			if (HWCL_TrySignonCommand (&queue, &action) || action != HWCL_IGNORE ||
			    logged || spawning || queue.cursize ||
			    !msg_badread || msg_readcount != cut)
				return 1;
		}
	}
	return 0;
}
#endif

int main (void)
{
	/* C-only 0.8.0-beta.r30, demo1 UDP svc_serverdata (protocol 25).
	 * Exclude the opcode and replace the map title with ten neutral bytes. */
	byte captured[] = {
		25,0,0,0, 1,0,0,0, 'h','w',0, 0,
		'L','e','v','e','l',' ','n','a','m','e',0,
		0,0,0x48,0x44, 0,0,0xc8,0x42, 0,0,0xb4,0x43, 0,0,0xfa,0x43,
		0,0,0x20,0x41, 0x33,0x33,0x33,0x3f, 0,0,0x20,0x41,
		0,0,0x80,0x40, 0,0,0x80,0x3f, 0,0,0x80,0x3f
	};
	sizebuf_t packet = { .data = captured, .maxsize = sizeof(captured), .cursize = sizeof(captured) };
	if (check (&packet) || msg_badread || msg_readcount != sizeof(captured) ||
	    movevars.gravity != 800 || movevars.maxspeed != 360 || movevars.airaccelerate != 0.7f) {
		fprintf (stderr, "HW 25 captured signon mismatch\n");
		return 1;
	}

	checkpoint (25, -1, 1);
#ifndef ORIGINAL
	if (live_overrides ()) {
		fprintf (stderr, "HW live movevar state or cursor mismatch\n");
		return 1;
	}
#endif
	/* Distinct little-endian words include a NaN and signed zero. */
	const byte movement[] = {
		0,0,0x48,0x44, 0,0,0xc8,0x42, 0,0,0xa0,0x43, 0,0,0xfa,0x43,
		0,0,0x20,0x41, 0x33,0x33,0x33,0x3f, 0,0,0,0x80, 0,0,0x80,0x40,
		0x12,0x34,0xc0,0x7f, 0,0,0,0x3f, 0xff };
	const int protocols[] = { 100, 24, 25, 26, 23, 27, 99, 101 };
	const int cases[][3] = { {2,5,0}, {0,0,255}, {63,1023,31}, {64,1,32}, {2,1024,128}, {3,2047,132} };
	byte payload[2200] = { 0,0,0,0, 255,127,1,128 };
	sizebuf_t buf = { .data = payload, .maxsize = sizeof(payload) };
	for (size_t i = 0; i < sizeof(protocols)/sizeof(*protocols); ++i) {
		payload[0] = protocols[i];
		for (size_t j = 0; j < sizeof(cases)/sizeof(*cases); ++j) {
			int dir = cases[j][0], level = cases[j][1];
			byte *p = payload + 8;
			memset (p, 'a', dir); p += dir;
			*p++ = 0;
			*p++ = cases[j][2];
			memset (p, 'b', level); p += level;
			*p++ = 0;
			memcpy (p, movement, sizeof(movement));
			for (int n = 0; n <= (int)(p - payload + sizeof(movement)); ++n) {
				buf.cursize = n;
				int mismatch = check (&buf);
				if (mismatch) {
					fprintf (stderr, "HW %d case %zu byte %d mismatch %d\n", protocols[i], j, n, mismatch);
					return 1;
				}
			}
			checkpoint (protocols[i], (int)j, buf.cursize + 1);
		}
	}
#ifndef ORIGINAL
	if (cancelled_serverdata ()) {
		fprintf (stderr, "HW cancelled serverdata advanced the reader or movement state\n");
		return 1;
	}
	if (precache_lists ()) {
		fprintf (stderr, "HW precache list or cursor mismatch\n");
		return 1;
	}
	if (signon_commands ()) {
		fprintf (stderr, "HW signon command routing or cursor mismatch\n");
		return 1;
	}
#endif
	return 0;
}
