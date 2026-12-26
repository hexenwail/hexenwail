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

int main (void)
{
	/* Start after an unaligned level name. Distinct little-endian words
	 * expose swaps, canonicalization of NaNs or loss of signed zero. */
	byte payload[] = { 0,
		0,0,0x48,0x44, 0,0,0xc8,0x42, 0,0,0xa0,0x43, 0,0,0xfa,0x43,
		0,0,0x20,0x41, 0x33,0x33,0x33,0x3f, 0,0,0,0x80, 0,0,0x80,0x40,
		0x12,0x34,0xc0,0x7f, 0,0,0,0x3f, 0xff };
	int protocols[] = { 100, 24, 25, 26 };
	sizebuf_t buf = { .data = payload, .maxsize = sizeof(payload) };
	for (size_t i = 0; i < sizeof(protocols)/sizeof(*protocols); ++i) {
		int protocol = protocols[i];
		for (int n = 0; n <= (int)sizeof(payload); ++n) {
			buf.cursize = n;
			MSG_BeginReadingFrom (&buf);
			MSG_ReadByte ();
			hwcl_server_state.maxspeed = hwcl_server_state.entgravity = 0;
			original (protocol);
			movevars_t expected = movevars;
			int count = msg_readcount;
			qboolean bad = msg_badread;

			MSG_BeginReadingFrom (&buf);
			MSG_ReadByte ();
			memset (&movevars, 0xa5, sizeof(movevars));
			float speed = 0, gravity = 0;
			HWCL_ReadMoveVars (protocol >= HW_PROTOCOL_VERSION, &speed, &gravity);
			if (memcmp (&movevars, &expected, sizeof(expected)) ||
			    count != msg_readcount || bad != msg_badread ||
			    speed != hwcl_server_state.maxspeed || gravity != hwcl_server_state.entgravity) {
				fprintf (stderr, "HW %d: serverdata mismatch at byte %d\n", protocol, n);
				return 1;
			}
		}
	}
	puts ("HW 24/25/26/100: client state, cursor and badread matched C at every prefix");
	return 0;
}
