/* CSQC native builtin boundary (Ironwail-compatible subset)
 *
 * These builtins are available only to the CSQC VM (csprogs.dat).
 * They provide 2D drawing primitives and stat/player info access
 * so mods can replace the HUD with QuakeC-drawn overlays.
 *
 * Builtin numbering matches Ironwail/DarkPlaces for QC compatibility.
 *
 * Copyright (C) 2025  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */
#if defined(GLQUAKE)
#include "gl_pipeline.h"	/* GL_SetScissor / GL_ResetScissor (#453) */
#endif
/* pr_client.rs owns argument interpretation, results and dispatch. A poll
 * returns before string lookup, console output or rendering can abort the
 * client. The command (including picture metadata) lives on the C stack. */
enum csqc_action {
	CSQC_DONE, CSQC_FETCH, CSQC_FETCH_SECOND, CSQC_PRINT, CSQC_STRING,
	CSQC_CVAR, CSQC_LOCALCMD, CSQC_EXTENSION, CSQC_RECORD_EXTENSION,
	CSQC_CACHE, CSQC_PIC, CSQC_ALPHA_PIC, CSQC_SUB_PIC, CSQC_CHARACTER,
	CSQC_TEXT, CSQC_FILL, CSQC_CLIP, CSQC_RESET_CLIP, CSQC_PLAYER, CSQC_UNIMPLEMENTED
};

struct csqc_command {
	const char *text, *second;
	int word, x, y, w, h, src[4];
	float value;
};

extern int VM_CSQCBuiltin (int id, int step, const float *args, float *result, int argc,
			  int height, const int *stats, int stat_count, int clients,
			  float extensions, struct csqc_command *cmd);
extern const char *VM_CSQCPlayer (const char *key, const char *name,
				 int frags, int colors, float playerclass);

static void CSQC_Builtin (int id)
{
	struct csqc_command cmd = {0};
	qpic_t *pic = NULL;
	int step = 0;

	for (;;)
	{
		int action = VM_CSQCBuiltin (id, step++, &G_FLOAT(OFS_PARM0), &G_FLOAT(OFS_RETURN),
				pr_argc, vid.height, cl.stats, MAX_CL_STATS, cl.maxclients,
				pr_checkextension.value, &cmd);
		switch (action)
		{
		case CSQC_DONE:
			return;
		case CSQC_FETCH:
			cmd.text = PR_GetString (cmd.word);
			break;
		case CSQC_FETCH_SECOND:
			cmd.second = PR_GetString (cmd.word);
			break;
		case CSQC_PRINT:
			Con_Printf ("%s", PR_GetString (cmd.word));
			break;
		case CSQC_STRING:
			G_INT(OFS_RETURN) = PR_SetEngineString (cmd.text);
			return;
		case CSQC_CVAR:
			G_FLOAT(OFS_RETURN) = Cvar_VariableValue (PR_GetString (cmd.word));
			return;
		case CSQC_LOCALCMD:
			Cbuf_AddText (PR_GetString (cmd.word));
			return;
		case CSQC_EXTENSION:
		case CSQC_RECORD_EXTENSION:
		{
			const char *name = PR_GetString (cmd.word);
			int ext = PR_FindExtensionByName (name);
			if (action == CSQC_RECORD_EXTENSION)
				PR_ExtensionAsked (ext, name);
			G_FLOAT(OFS_RETURN) = cmd.value;
			return;
		}
		case CSQC_CACHE:
			pic = Draw_CachePic (PR_GetString (cmd.word));
			cmd.word = pic != NULL;
			if (pic)
			{
				cmd.w = pic->width;
				cmd.h = pic->height;
			}
			break;
		case CSQC_PIC:
			Draw_Pic (cmd.x, cmd.y, pic);
			return;
		case CSQC_ALPHA_PIC:
			Draw_AlphaPic (cmd.x, cmd.y, pic, cmd.value);
			return;
		case CSQC_SUB_PIC:
			Draw_SubPic (cmd.x, cmd.y, pic, cmd.src[0], cmd.src[1], cmd.src[2], cmd.src[3]);
			return;
		case CSQC_CHARACTER:
			Draw_Character (cmd.x, cmd.y, cmd.word);
			G_FLOAT(OFS_RETURN) = cmd.value;
			return;
		case CSQC_TEXT:
			Draw_String (cmd.x, cmd.y, PR_GetString (cmd.word));
			G_FLOAT(OFS_RETURN) = cmd.value;
			return;
		case CSQC_FILL:
			Draw_Fill (cmd.x, cmd.y, cmd.w, cmd.h, cmd.word);
			return;
		case CSQC_CLIP:
#if defined(GLQUAKE)
			GL_SetScissor (cmd.x, cmd.y, cmd.w, cmd.h);
#endif
			G_FLOAT(OFS_RETURN) = cmd.value;
			return;
		case CSQC_RESET_CLIP:
#if defined(GLQUAKE)
			GL_ResetScissor ();
#endif
			return;
		case CSQC_PLAYER:
		{
			const scoreboard_t *s = &cl.scores[cmd.word];
			G_INT(OFS_RETURN) = PR_SetEngineString (VM_CSQCPlayer (cmd.text, s->name,
						s->frags, s->colors, s->playerclass));
			return;
		}
		case CSQC_UNIMPLEMENTED:
			PR_RunError ("unimplemented CSQC builtin");
			return;
		}
	}
}

/* The interpreter's native ABI is void(void), so bind the DP numbers
 * directly instead of reconstructing them from the suspended CALL. */
#define CSQC_BUILTINS(X) \
	X(1) X(26) X(27) X(45) X(46) X(99) X(114) X(115) X(116) \
	X(316) X(317) X(318) X(320) X(321) X(322) X(323) X(324) \
	X(325) X(326) X(327) X(328) X(330) X(331) X(332) X(348)
#define CSQC_WRAP(n) void CSQC_Builtin_##n (void) { CSQC_Builtin (n); }
CSQC_WRAP(0)
CSQC_BUILTINS(CSQC_WRAP)
#undef CSQC_WRAP
#undef CSQC_BUILTINS
