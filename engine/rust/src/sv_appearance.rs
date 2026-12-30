// SPDX-License-Identifier: GPL-2.0-or-later
//
// Entity appearance from Hexen II's sv_main.c and HexenWorld's sv_init.c and sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::c_int;

use crate::c_cast::cvt_c_f64;

// Scale on both protocols and HexenWorld player light are percentages.
// Multiply in double before truncating and keeping the low byte.
#[inline]
pub(crate) fn percent_byte(value: f32) -> c_int {
    cvt_c_f64(value as f64 * 100.0) & 255
}

// Entity updates and baselines use the full range for absolute light.
#[inline]
pub(crate) fn light_byte(value: f32) -> c_int {
    cvt_c_f64(value as f64 * 255.0) & 255
}

// ENTALPHA_ENCODE: signed zero selects the host default. Clamp in float
// (passing NaN through) before Q_rint promotes the value to double.
#[cfg(any(feature = "sv_main_connect", feature = "sv_main_ents", feature = "sv_ents_hw"))]
#[inline]
pub(crate) fn entalpha_encode(default: c_int, a: f32) -> u8 {
    if a == 0.0 {
        return default as u8;
    }
    let c = (a * 254.0 + 1.0).clamp(1.0, 255.0);
    cvt_c_f64(c as f64 + 0.5) as u8
}
