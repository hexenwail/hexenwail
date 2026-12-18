/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * The C original of engine/rust/src/sv_spawn_hw.rs as the harness links it.
 * run_diff_harness.sh compiles this twice, with every name prefixed c_ (IEEE)
 * and f_ (the engine's -O2 -ffast-math).  SV_CalcPHS and SV_CreateBaseline
 * are static in the original; the two doors below are how the harness calls
 * them directly.
 */
#include "original.c"

void SV_CalcPHSDoor (void)		{ SV_CalcPHS (); }
void SV_CreateBaselineDoor (void)	{ SV_CreateBaseline (); }
