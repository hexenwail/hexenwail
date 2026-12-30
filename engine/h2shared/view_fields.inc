/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Renderer fields shared by the Rust view and standalone palette fixture.
 */
#include "quake_stats.h"

byte **const V_Colormap = &vid.colormap;
vec3_t *const V_ViewOrigin = &r_refdef.vieworg;
vec3_t *const V_ViewAngles = &r_refdef.viewangles;
int *const V_RecalcRefdef = &vid.recalc_refdef;
cshift_t *const V_Shifts = cl.cshifts;
cshift_t *const V_PreviousShifts = cl.prev_cshifts;
const int *const V_QuakeHUD = &cl.stats[STAT_QUAKEHUD];
const int *const V_Items = &cl.items;
const float *const V_Artifacts = &cl.v.artifact_active;
const cactive_t *const V_Connection = &cls.state;
#ifdef GLQUAKE
const int V_GL = 1;
#else
const int V_GL = 0;
#endif
