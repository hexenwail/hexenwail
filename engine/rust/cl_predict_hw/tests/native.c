/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * The production client and engine archive, without the frozen predictor. */
#include "cl_hw.c"
#include "session.h"

/* msg_io's default buffer is H2's, not the integrated transport alias. */
#undef net_message
sizebuf_t net_message;
extern void MSG_ReadUsercmd (hw_usercmd_t *, qboolean);

static void roundtrip (void)
{
	byte bytes[128];
	sizebuf_t buf = {.data = bytes, .maxsize = sizeof(bytes)};
	for (int i = -1024; i <= 1024; i++) {
		float angle = i * (360.0f / 65536) * 0.5f;
		hwcl_usercmd_t cmd = {{angle, 360 + angle, -179.995f},
			i, -i, i / 2, i, i * 2, i + 1, i & 255};
		hwcl_usercmd_t rs;
		hw_usercmd_t decoded;
		HWCL_PredWireCmd (&cmd, &rs);
		for (int full = 0; full <= 1; full++) {
			buf.cursize = 0;
			HWCL_WriteUsercmd (&buf, &cmd, full);
			MSG_BeginReadingFrom (&buf);
			MSG_ReadUsercmd (&decoded, full);
			CHECK (!msg_badread && msg_readcount == buf.cursize);
			CHECK (!memcmp (rs.angles, decoded.angles, sizeof(vec3_t)));
			CHECK (decoded.forwardmove == rs.forwardmove && decoded.sidemove == rs.sidemove);
			CHECK (decoded.upmove == rs.upmove && decoded.buttons == rs.buttons);
			CHECK (decoded.impulse == rs.impulse && decoded.msec == rs.msec);
			CHECK (!full || decoded.light_level == rs.lightlevel);
		}
	}
}

int main (void)
{
	roundtrip ();
	exercise ("Rust");
	return 0;
}
