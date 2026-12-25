/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Private ABI for the effect adapters, matching sv_effect_init.rs.  Keep
 * parse and send failures distinct even when a parse ends in a send.
 */
#ifndef SV_EFFECT_TARGET_H
#define SV_EFFECT_TARGET_H

typedef enum {
	SV_EFFECT_OK,
	SV_EFFECT_FULL,
	SV_EFFECT_BAD_PARSE,
	SV_EFFECT_BAD_SEND,
	SV_EFFECT_BAD_MULTI
} sv_effect_status_t;

sv_effect_status_t SvEffect_Parse (sizebuf_t *sb);
#ifdef H2W
sv_effect_status_t SvEffect_Send (sizebuf_t *sb, int idx);
sv_effect_status_t SvEffect_ParseMulti (sizebuf_t *sb);
#else
sv_effect_status_t SvEffect_Update (sizebuf_t *sb);
#endif

/* Only the C caller delivers the QC diagnostic, after the effect code has
 * returned.  Do not substitute Host_Error: PR_RunError records VM history. */
static inline void SvEffect_Finish (sv_effect_status_t status)
{
	switch (status)
	{
	case SV_EFFECT_OK:
		return;
	case SV_EFFECT_FULL:
		PR_RunError ("MAX_EFFECTS reached");
	case SV_EFFECT_BAD_PARSE:
		PR_RunError ("%s: bad type", "SV_ParseEffect");
	case SV_EFFECT_BAD_SEND:
		PR_RunError ("%s: bad type", "SV_SendEffect");
	case SV_EFFECT_BAD_MULTI:
		PR_RunError ("%s: bad type", "SV_ParseMultiEffect");
	}
}

#endif
