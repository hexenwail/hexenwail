// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// H2/HW VM vector builtins, client effects, streams and HW crossbow impacts.

type Vec3 = [f32; 3];

extern "C" {
    fn atan2(y: f64, x: f64) -> f64;
    fn sqrt(x: f64) -> f64;
}

pub(crate) fn horizontal_root(d: f32) -> f32 {
    // libm takes and returns scalars, with no pointer or callback lifetime.
    unsafe { sqrt(d.into()) as f32 }
}

fn polar(y: f32, x: f32) -> f64 {
    unsafe { atan2(y.into(), x.into()) }
}

mod geometry {
    #![forbid(unsafe_code)]
    use super::{polar, Vec3};

    pub(crate) fn degrees(y: f32, x: f32, quantize: impl FnOnce(f64) -> f32) -> f32 {
        // Truncate before wrapping: a direction just below zero is 0, not 359.
        let d = quantize(polar(y, x) * 180.0 / core::f64::consts::PI);
        if d < 0.0 { d + 360.0 } else { d }
    }

    pub(crate) fn angles(
        [x, y, z]: Vec3,
        root: impl FnOnce(f32) -> f32,
        quantize: impl Fn(f64) -> f32,
    ) -> Vec3 {
        if x == 0.0 && y == 0.0 {
            return [if z > 0.0 { 90.0 } else { 270.0 }, 0.0, 0.0];
        }
        let yaw = degrees(y, x, &quantize);
        [degrees(z, root(x * x + y * y), quantize), yaw, 0.0]
    }
}

pub(crate) use geometry::angles;
#[cfg(feature = "pr_exec_live")]
pub(crate) use geometry::degrees;

#[cfg(any(feature = "cl_entities", test))]
pub(crate) fn whole(a: f64) -> f32 { a as i32 as f32 }

// HW uses libm here, not the fast square-root estimate used by H2 beams.
/// # Safety
/// `v` must be readable for three initialized, aligned floats and `out`
/// exclusively writable for three aligned floats. They may overlap. No
/// client state or callbacks are involved; neither pointer is retained.
#[cfg(feature = "cl_entities")]
#[deny(unsafe_op_in_unsafe_fn)]
#[no_mangle]
unsafe extern "C" fn HWCL_TEntVecToAngles(v: *const Vec3, out: *mut Vec3) {
    // SAFETY: Copy all three input components before any overlapping write.
    let velocity = unsafe { *v };
    // SAFETY: The exclusive output receives one complete vector by value.
    unsafe { *out = angles(velocity, horizontal_root, whole) };
}
