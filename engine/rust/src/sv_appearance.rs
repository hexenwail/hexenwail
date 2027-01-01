// SPDX-License-Identifier: GPL-2.0-or-later
//
// Entity appearance from Hexen II's sv_main.c and HexenWorld's sv_init.c and sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::c_int;

use crate::c_cast::cvt_c_f64;

#[cfg(any(feature = "sv_main_ents", feature = "sv_ents_hw"))]
pub const FL_CLASS_DEPENDENT: c_int = 1 << 21;

// Replace the byte before the four-byte extension. Stop at the first NUL
// or the path limit, and only fetch the target-specific class if it fits.
#[cfg(any(feature = "sv_main_ents", feature = "sv_ents_hw"))]
pub fn class_model_name(
    new_name: &mut [u8; crate::shared_consts::MAX_QPATH],
    byte_at: impl Fn(usize) -> u8,
    digit: impl FnOnce() -> u8,
) {
    let mut len = 0;
    while len < new_name.len() - 1 {
        let byte = byte_at(len);
        if byte == 0 {
            break;
        }
        new_name[len] = byte;
        len += 1;
    }
    new_name[len] = 0;
    if len >= 5 {
        new_name[len - 5] = digit();
    }
}

/// HexenWorld's protocol.h `entity_state_t`: ints, floats and one byte, so
/// one layout on every target.  The harness checks it against the header.
#[cfg(any(feature = "sv_spawn_hw", feature = "sv_ents_hw"))]
#[repr(C)]
pub struct EntityStateHw {
    pub number: c_int,
    pub flags: c_int,
    pub origin: [f32; 3],
    pub angles: [f32; 3],
    pub modelindex: c_int,
    pub frame: c_int,
    pub colormap: c_int,
    pub skinnum: c_int,
    pub effects: c_int,
    pub scale: c_int,
    pub drawflags: c_int,
    pub abslight: c_int,
    pub wpn_sound: c_int,
    pub alpha: u8,
}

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
