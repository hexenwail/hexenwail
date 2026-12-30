// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// Vector orientation for cl_effect.c, cl_tent.c and HW crossbow impacts.

type Vec3 = [f32; 3];

extern "C" {
    fn atan2(y: f64, x: f64) -> f64;
    fn sqrt(x: f64) -> f64;
}

#[derive(Clone, Copy)]
pub(crate) enum Precision {
    Whole,
    Fractional,
}

pub(crate) fn angles(
    [x, y, z]: Vec3,
    horizontal_root: impl FnOnce(f32) -> f32,
    precision: Precision,
) -> Vec3 {
    if x == 0.0 && y == 0.0 {
        return [if z > 0.0 { 90.0 } else { 270.0 }, 0.0, 0.0];
    }
    let degrees = |y: f32, x: f32| {
        let a = unsafe { atan2(y.into(), x.into()) } * 180.0 / core::f64::consts::PI;
        // Truncate before wrapping: a direction just below zero is 0, not 359.
        let d = match precision {
            Precision::Whole => a as i32 as f32,
            Precision::Fractional => a as f32,
        };
        if d < 0.0 { d + 360.0 } else { d }
    };
    let yaw = degrees(y, x);
    [degrees(z, horizontal_root(x * x + y * y)), yaw, 0.0]
}

// HW uses libm here, not the fast square-root estimate used by H2 beams.
#[no_mangle]
unsafe extern "C" fn HWCL_TEntVecToAngles(v: *const Vec3, out: *mut Vec3) {
    *out = angles(*v, |d| sqrt(d.into()) as f32, Precision::Whole);
}
