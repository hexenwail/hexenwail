// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Weapon kick from hexen2/view.c (Ironwail / QuakeSpasm, johnfitz).
use crate::{cl_storage::cl, host_frame::host_frametime};

type Vec3 = [f32; 3];
// [current, previous], shared with Hexen II clientdata and demo rewind.
#[no_mangle]
pub static mut v_punchangles: [Vec3; 2] = [[0.0; 3]; 2];

#[no_mangle]
pub unsafe extern "C" fn V_ResetPunchAngle() {
    v_punchangles = [cl.punch; 2];
    cl.punch_time = cl.time;
}

#[no_mangle]
pub unsafe extern "C" fn V_SetPunchAngle(pitch: f32) {
    let next = [pitch, 0.0, 0.0];
    // SAFETY: the client owns both fields and the update cannot reenter.
    if crate::cl_clock::push_punch(
        &mut *(&raw mut v_punchangles), next, &mut *(&raw mut cl.punch_time), cl.time,
    ) {
        cl.punch = next;
    }
}

// HexenWorld transmits one-shot kicks, not a maintained punch angle.
#[no_mangle]
pub unsafe extern "C" fn V_DecayPunchAngle() {
    if cl.punch[0] < 0.0 {
        let pitch = (f64::from(cl.punch[0]) + 10.0 * host_frametime) as f32;
        V_SetPunchAngle(if pitch > 0.0 { 0.0 } else { pitch });
    }
}

#[no_mangle]
pub unsafe extern "C" fn V_ApplyPunchAngle(angles: &mut Vec3, mode: f32) {
    let kick = if mode == 1.0 {
        cl.punch
    } else if mode == 2.0 {
        let blend = (((cl.time - cl.punch_time) / 0.1) as f32).clamp(0.0, 1.0);
        let [current, previous] = v_punchangles;
        core::array::from_fn(|i| previous[i] + (current[i] - previous[i]) * blend)
    } else {
        return;
    };
    for i in 0..3 {
        angles[i] += kick[i];
    }
}
