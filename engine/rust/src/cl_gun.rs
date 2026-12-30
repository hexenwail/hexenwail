// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Weapon projection shared by both renderers and muzzle placement (hexen2/view.c).

use crate::cvar::{CvarC, CVAR_ARCHIVE};

#[no_mangle]
pub static mut cl_gun_fovscale: CvarC = CvarC::new(c"cl_gun_fovscale", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_gun_x: CvarC = CvarC::new(c"cl_gun_x", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_gun_y: CvarC = CvarC::new(c"cl_gun_y", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_gun_z: CvarC = CvarC::new(c"cl_gun_z", c"0", CVAR_ARCHIVE);

#[no_mangle]
pub unsafe extern "C" fn V_GunFovScale() -> f32 {
    extern "C" {
        static scr_fov: CvarC;
        fn tan(angle: f64) -> f64;
    }
    // Use player FOV rather than the aspect-adjusted projection. Round the
    // tangent before interpolation, as the renderer and muzzle both expect.
    let fov = scr_fov.value;
    let correction = cl_gun_fovscale.value;
    if fov <= 90.0 || correction == 0.0 {
        return 1.0;
    }
    let scale = tan(f64::from(fov) * (core::f64::consts::PI / 360.0)) as f32;
    1.0 + (scale - 1.0) * correction
}

#[no_mangle]
pub unsafe extern "C" fn V_GunOffset(scale: &[f32; 3], fov: f32, offset: &mut [f32; 3]) {
    // Each screen control uses its own scale index. Translate to model-local
    // forward, left, up before rotation; FOV only affects the last two axes.
    *offset = [
        cl_gun_z.value * scale[2],
        -cl_gun_x.value * scale[0] * fov,
        cl_gun_y.value * scale[1] * fov,
    ];
}
