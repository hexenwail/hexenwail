// SPDX-License-Identifier: GPL-2.0-or-later
//
// Native float-to-int conversion shared by the world and server message ports.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::c_int;
#[cfg(any(feature = "sv_main_ents", feature = "sv_ents_hw"))]
use core::ffi::c_long;

/// C's `(int) f` as this target's C performs it: on x86,
/// cvttss2si -- truncation toward zero, INT_MIN for NaN or any value outside
/// int range; elsewhere the saturating conversion of wasm32's trunc_sat and
/// aarch64's fcvtzs, which is Rust's `as`.
#[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
#[inline(always)]
pub(crate) fn cvt_c(f: f32) -> c_int {
    if f.is_nan() || f >= 2147483648.0 || f < -2147483648.0 {
        c_int::MIN
    } else {
        f as c_int
    }
}

#[cfg(not(any(target_arch = "x86", target_arch = "x86_64")))]
#[inline(always)]
pub(crate) fn cvt_c(f: f32) -> c_int {
    f as c_int
}

/// C's double-to-int conversion. The negative limit is exclusive after
/// truncation: -2147483648.5 still converts to INT_MIN.
#[cfg(any(
    feature = "cl_inlude",
    feature = "pr_exec_live",
    feature = "sv_main_connect",
    feature = "sv_main_ents",
    feature = "sv_ents_hw",
    feature = "sv_spawn_hw",
    feature = "sv_main_hw",
    feature = "sv_ccmds_hw",
    feature = "sv_ucmd_hw"
))]
#[inline(always)]
pub(crate) fn cvt_c_f64(d: f64) -> c_int {
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    if d.is_nan() || d >= 2147483648.0 || d <= -2147483649.0 {
        return c_int::MIN;
    }
    d as c_int
}

/// Entity flags and player effects use C long (64 bits on LP64, 32 on Windows).
#[cfg(any(feature = "sv_main_ents", feature = "sv_ents_hw"))]
#[inline(always)]
pub(crate) fn cvt_c_long(f: f32) -> c_long {
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    {
        let lim = c_long::MAX as f64 + 1.0;
        if f.is_nan() || f as f64 >= lim || (f as f64) < -lim {
            return c_long::MIN;
        }
    }
    f as c_long
}
