// SPDX-License-Identifier: GPL-2.0-or-later
//
// Entity bounds from sv_main.c, sv_send.c, pr_cmds.c, sv_move.c and sv_phys.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

/// C adds the bounds in float before the unsuffixed 0.5 promotes to double.
#[inline]
pub(crate) fn midpoint(min: f32, max: f32) -> f64 {
    0.5 * f64::from(min + max)
}

/// Findradius subtracts the center before narrowing the distance component.
#[inline]
pub(crate) fn center_axis_f64(origin: f32, min: f32, max: f32) -> f64 {
    f64::from(origin) + midpoint(min, max)
}

/// Wire coordinates, aim endpoints and water probes narrow the center itself.
#[inline]
pub(crate) fn center_axis(origin: f32, min: f32, max: f32) -> f32 {
    center_axis_f64(origin, min, max) as f32
}
