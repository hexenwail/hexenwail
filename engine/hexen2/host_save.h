/* SPDX-License-Identifier: GPL-2.0-or-later
 * Recovery boundaries for the record codecs called by host_gip.rs.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
#ifndef HX2_HOST_SAVE_H
#define HX2_HOST_SAVE_H

int Host_TrySaveEffects (FILE *file)
{
	HOST_CALLBACK (SV_SaveEffects (file));
}
int Host_TryLoadEffects (FILE *file, char *block)
{
	HOST_CALLBACK (SV_LoadLightstyles (file, block);
		       SV_LoadEffects (file));
}
int Host_TryWriteGlobals (FILE *file)
{
	HOST_CALLBACK (ED_WriteGlobals (file));
}
int Host_TryWriteEdict (FILE *file, edict_t *ent)
{
	HOST_CALLBACK (ED_Write (file, ent));
}
int Host_TryGetString (int handle, const char **out)
{
	HOST_CALLBACK (*out = PR_GetString (handle));
}
int Host_TryParseGlobals (const char *start)
{
	HOST_CALLBACK (ED_ParseGlobals (start));
}
int Host_TryParseEdict (const char *start, int number, edict_t **out)
{
	HOST_CALLBACK (*out = EDICT_NUM(number);
		       (*out)->free = false;
		       ED_ParseEdict (start, *out));
}

#endif /* HX2_HOST_SAVE_H */
