// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Weapon projection shared by both renderers and muzzle placement (hexen2/view.c).

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::{CvarC, CVAR_ARCHIVE};

#[no_mangle]
pub static mut cl_gun_fovscale: CvarC = CvarC::new(c"cl_gun_fovscale", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_gun_x: CvarC = CvarC::new(c"cl_gun_x", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_gun_y: CvarC = CvarC::new(c"cl_gun_y", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_gun_z: CvarC = CvarC::new(c"cl_gun_z", c"0", CVAR_ARCHIVE);

/// # Safety
/// The client thread must own the initialized screen and gun cvars.
#[no_mangle]
pub unsafe extern "C" fn V_GunFovScale() -> f32 {
    extern "C" {
        static scr_fov: CvarC;
    }
    // SAFETY: Read both live cvars on the client thread, without retaining either.
    let (fov, correction) = unsafe { (scr_fov.value, cl_gun_fovscale.value) };
    fov_scale(fov, correction)
}

fn tangent(angle: f64) -> f64 {
    extern "C" {
        fn tan(x: f64) -> f64;
    }
    // SAFETY: libm accepts every double, including non-finite inputs.
    unsafe { tan(angle) }
}

#[forbid(unsafe_code)]
fn fov_scale(fov: f32, correction: f32) -> f32 {
    // Use player FOV rather than the aspect-adjusted projection. Round the
    // tangent before interpolation, as the renderer and muzzle both expect.
    if fov <= 90.0 || correction == 0.0 {
        return 1.0;
    }
    let scale = tangent(f64::from(fov) * (core::f64::consts::PI / 360.0)) as f32;
    1.0 + (scale - 1.0) * correction
}

/// # Safety
/// Run on the client thread. Supply a readable scale and an exclusive,
/// disjoint output triple, neither overlapping the gun cvars.
#[no_mangle]
pub unsafe extern "C" fn V_GunOffset(scale: &[f32; 3], fov: f32, offset: &mut [f32; 3]) {
    // SAFETY: The client owns the controls; only their values leave the snapshot.
    let controls = unsafe { [cl_gun_x.value, cl_gun_y.value, cl_gun_z.value] };
    *offset = gun_offset(*scale, fov, controls);
}

#[forbid(unsafe_code)]
fn gun_offset(scale: [f32; 3], fov: f32, [x, y, z]: [f32; 3]) -> [f32; 3] {
    // Each screen control uses its own scale index. Translate to model-local
    // forward, left, up before rotation; FOV only affects the last two axes.
    [z * scale[2], -x * scale[0] * fov, y * scale[1] * fov]
}
