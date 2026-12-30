// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// HexenWorld effect RNG. QuakeC and demo-rewindable client state are
// independent, but their draws must use the same fast-math rounding.

#![forbid(unsafe_code)]

pub(crate) fn scaled(seed: &mut u32, scale: f32) -> f32 {
    *seed = seed.wrapping_mul(877).wrapping_add(573) % 9968;
    // Fast-math folds the multiplier into the reciprocal. A separate
    // normalization rounds some crossbow velocities twice; division also
    // changes 15 of the 9968 unscaled QuakeC results by one ulp.
    *seed as f32 * (scale / 9968.0)
}
