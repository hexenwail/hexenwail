// SPDX-License-Identifier: GPL-2.0-or-later
//
// Sound and damage origins from Hexen II sv_main.c and HexenWorld sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

/// C adds the bounds in float, then the unsuffixed 0.5 promotes the
/// product and origin addition to double. Narrow before wire quantization.
#[inline]
pub(crate) fn center_axis(origin: f32, min: f32, max: f32) -> f32 {
    (origin as f64 + 0.5 * (min + max) as f64) as f32
}
