// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Weapon kick from hexen2/view.c (Ironwail / QuakeSpasm, johnfitz).

#![deny(unsafe_op_in_unsafe_fn)]

use crate::{cl_storage::cl, host_frame::host_frametime};

type Vec3 = [f32; 3];
// [current, previous], shared with Hexen II clientdata and demo rewind.
#[no_mangle]
pub static mut v_punchangles: [Vec3; 2] = [[0.0; 3]; 2];

/// # Safety
/// The client thread must exclusively own the punch history and client clock.
#[no_mangle]
pub unsafe extern "C" fn V_ResetPunchAngle() {
    // SAFETY: No clientdata update or rewind overlaps this reset.
    let (current, now) = unsafe { (cl.punch, cl.time) };
    // SAFETY: Rebase both pieces of exclusively owned history together.
    unsafe {
        v_punchangles = [current; 2];
        cl.punch_time = now;
    }
}

// HexenWorld transmits one-shot kicks, not a maintained punch angle.
/// # Safety
/// Run on the client thread with exclusive punch state and stable frame clocks.
#[no_mangle]
pub unsafe extern "C" fn V_DecayPunchAngle() {
    // SAFETY: These are disjoint client fields and a separate history static.
    // Decay and record_punch do not call back into the engine.
    let (punch, history, changed, now, dt) = unsafe {
        (&mut *(&raw mut cl.punch), &mut *(&raw mut v_punchangles),
         &mut *(&raw mut cl.punch_time), cl.time, host_frametime)
    };
    decay(punch, history, changed, now, dt);
}

#[forbid(unsafe_code)]
fn decay(punch: &mut Vec3, history: &mut [Vec3; 2], changed: &mut f64, now: f64, dt: f64) {
    if punch[0] < 0.0 {
        let pitch = (f64::from(punch[0]) + 10.0 * dt) as f32;
        let next = [if pitch > 0.0 { 0.0 } else { pitch }, 0.0, 0.0];
        // SAFETY: the client owns both fields and the update cannot reenter.
        if crate::cl_clock::record_punch(
            &mut *(&raw mut v_punchangles), &mut *(&raw mut cl.punch_time), cl.time, next,
        ) {
            cl.punch = next;
        }
    }
}

#[forbid(unsafe_code)]
fn interpolate([current, previous]: [Vec3; 2], elapsed: f64) -> Vec3 {
    let blend = ((elapsed / 0.1) as f32).clamp(0.0, 1.0);
    core::array::from_fn(|i| previous[i] + (current[i] - previous[i]) * blend)
}

/// # Safety
/// Supply an exclusive angle triple disjoint from the client clock and
/// punch samples. The client thread must keep these stable during the call.
#[no_mangle]
pub unsafe extern "C" fn V_ApplyPunchAngle(angles: &mut Vec3, mode: f32) {
    let kick = if mode == 1.0 {
        // SAFETY: The current sample is stable for the duration of the draw.
        unsafe { cl.punch }
    } else if mode == 2.0 {
        // SAFETY: The history and its time base belong to this client frame.
        let (history, elapsed) = unsafe { (v_punchangles, cl.time - cl.punch_time) };
        interpolate(history, elapsed)
    } else {
        return;
    };
    for i in 0..3 {
        angles[i] += kick[i];
    }
}
