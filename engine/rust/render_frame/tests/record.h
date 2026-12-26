/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>

typedef int qboolean;
typedef struct { int integer; float value; } cvar_t;
typedef struct rect { int x, y, width, height; struct rect *pnext; } vrect_t;
static __attribute__((unused)) vrect_t scr_vrect = {12, 9, 280, 154, NULL};
static struct { int width, height, recalc_refdef, numpages, maxwarpwidth, maxwarpheight; float aspect; } vid;
static __attribute__((unused)) int sb_lines = 24;
static int tick;
#define DRAW(name) static void name (void) { printf (" " #name); }
#define TEST(name, value) static int name (void) { printf (" " #name "=%d", (value)); return (value); }
#define ARG(name) static void name (int x) { printf (" " #name "=%d", x); }
static double clock_step = 0.125;
static inline double Sys_DoubleTime (void) { printf (" clock%d", ++tick); return 0.125 + (tick - 1) * clock_step; }
#ifdef GLQUAKE
/* GL loader entry used by the gl_finish branch. */
static inline void glFinish_fp (void) { printf (" glFinish"); }
#endif
