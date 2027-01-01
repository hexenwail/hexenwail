// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

// Keep the ring order and both rounding steps: average in seconds before
// scaling to milliseconds, all in single precision.
fn mean_ms(samples: impl Iterator<Item = f32>) -> Option<f32> {
    let mut total = 0.0;
    let mut count = 0;
    for sample in samples {
        total += sample;
        count += 1;
    }
    (count != 0).then(|| total / count as f32 * 1000.0)
}

// Both H2 hosts count the entire ring, including unused slots, and saturate.
#[cfg(any(test, all(feature = "engine_storage", feature = "sv_main_init")))]
pub(crate) fn h2(samples: &[f32]) -> i32 {
    mean_ms(samples.iter().copied()).unwrap_or_default() as i32
}

// HW counts only positive frames and uses the target C cast on overflow.
#[cfg(feature = "sv_main_hw")]
pub(crate) fn hw(samples: impl Iterator<Item = f32>) -> i32 {
    mean_ms(samples.filter(|&t| t > 0.0)).map_or(9999, crate::c_cast::cvt_c)
}
