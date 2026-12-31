/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Private ABI for the effect adapters, matching sv_effect_init.rs.  Keep
 * parse and send failures distinct even when a parse ends in a send.
 */
#ifndef SV_EFFECT_TARGET_H
#define SV_EFFECT_TARGET_H

_Static_assert (OFS_RETURN == 1 && OFS_PARM0 == 4 && OFS_PARM1 == 7 && OFS_PARM2 == 10 &&
		OFS_PARM3 == 13 && OFS_PARM4 == 16 && OFS_PARM5 == 19 && OFS_PARM6 == 22 &&
		OFS_PARM7 == 25, "QuakeC parameter offsets");

typedef enum {
	SV_EFFECT_OK,
	SV_EFFECT_FULL,
	SV_EFFECT_BAD_PARSE,
	SV_EFFECT_BAD_SEND,
	SV_EFFECT_BAD_MULTI
} sv_effect_status_t;

/* sv_effect_save.rs: a failed load leaves fclose to the adapter. A save
 * never closes the stream, including after writing a bad slot's header. */
typedef enum {
	SV_EFFECT_FILE_OK,
	SV_EFFECT_BAD_TYPE,
	SV_EFFECT_MISSING_COUNT,
	SV_EFFECT_BAD_COUNT,
	SV_EFFECT_MISSING_INDEX,
	SV_EFFECT_BAD_INDEX,
	SV_EFFECT_MALFORMED,
#ifndef H2W
	SV_EFFECT_MISSING_STYLE,
	SV_EFFECT_EARLY_HEADER,
#endif
} sv_effect_file_status_t;

typedef struct {
	sv_effect_file_status_t status;
	int index;
} sv_effect_file_result_t;

sv_effect_file_result_t SvEffect_Save (FILE *fh);
sv_effect_file_result_t SvEffect_Load (FILE *fh);
sv_effect_status_t SvEffect_Parse (sizebuf_t *sb);
#ifdef H2W
#ifdef VM_CALLBACKS
int SV_TrySendEffect (sizebuf_t *sb, int idx);
#endif
sv_effect_status_t SvEffect_Send (sizebuf_t *sb, int idx);
sv_effect_status_t SvEffect_ParseMulti (sizebuf_t *sb);
#else
sv_effect_file_result_t SvEffect_LoadLightstyles (FILE *fh, char str[32768]);
sv_effect_status_t SvEffect_Update (sizebuf_t *sb);
#endif

static inline const char *SvEffect_Diagnostic (sv_effect_status_t status)
{
	switch (status)
	{
	case SV_EFFECT_OK:
		return NULL;
	case SV_EFFECT_FULL:
		return "MAX_EFFECTS reached";
	case SV_EFFECT_BAD_PARSE:
		return "SV_ParseEffect: bad type";
	case SV_EFFECT_BAD_SEND:
		return "SV_SendEffect: bad type";
	case SV_EFFECT_BAD_MULTI:
		return "SV_ParseMultiEffect: bad type";
	}
	return NULL;
}

/* Only the C caller delivers the QC diagnostic, after the effect code has
 * returned. Do not substitute Host_Error: PR_RunError records VM history. */
static inline void SvEffect_Finish (sv_effect_status_t status)
{
	const char *message = SvEffect_Diagnostic (status);
	if (message)
		PR_RunError ("%s", message);
}

#endif
