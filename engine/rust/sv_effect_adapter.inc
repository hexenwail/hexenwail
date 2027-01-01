/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Included once by the selected server adapter. Keep PR_RunError in C,
 * after Rust returns, including when parsing failed during delivery.
 */
#include "sv_effect_target.h"
#include "sv_effect_pool.inc"

void SV_ParseEffect (sizebuf_t *sb)
{
	SvEffect_Finish (SvEffect_Parse (sb));
}
