// SPDX-License-Identifier: GPL-2.0-or-later
//
// Native float-to-int conversion shared by the world and server message ports.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_int;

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
