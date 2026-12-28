/* SPDX-License-Identifier: GPL-2.0-or-later
 * Test-only snapshot callbacks for the frozen Hexen II demo oracle.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
typedef struct
{
	byte	*data;
	size_t	size, cap;
} demostate_t;
void DemoState_Put (demostate_t *s, const void *p, size_t n);
void DemoState_Get (const byte **cur, void *p, size_t n);
void CL_TEnts_SaveState (demostate_t *s);
void CL_TEnts_RestoreState (const byte **cur);
void CL_Effects_SaveState (demostate_t *s);
void CL_Effects_RestoreState (const byte **cur);
void V_SaveState (demostate_t *s);
void V_RestoreState (const byte **cur);
void CL_Muzzle_SaveState (demostate_t *s);
void CL_Muzzle_RestoreState (const byte **cur);
