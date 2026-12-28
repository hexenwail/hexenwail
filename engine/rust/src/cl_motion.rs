// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II keyboard and mouse movement from hexen2/cl_input.c.
// Quake is a trademark of Id Software, Inc., (c) 1996 Id Software, Inc.
// All rights reserved.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::cl_buttons::*;
use crate::cvar::CvarC;
use crate::server_client_h2::UserCommand;

#[repr(C)]
struct Motion {
    angles: *mut [f32; 3],
    roll: *mut f32,
    movetype: *const f32,
    haste: *const f32,
    camera: *const i32,
    intermission: *const i32,
    light: *const i32,
    signon: *const i32,
}

extern "C" {
    static CL_Motion: Motion;
    static mut host_frametime: f64;
    static mut cl_upspeed: CvarC;
    static mut cl_movespeedkey: CvarC;
    static mut cl_alwaysrun: CvarC;
    static mut cl_maxpitch: CvarC;
    static mut cl_minpitch: CvarC;
    static mut m_fullangles: CvarC;
    static mut m_accel: CvarC;
    static mut m_accelscale: CvarC;
    static mut cl_yawspeed: CvarC;
    static mut cl_pitchspeed: CvarC;
    static mut cl_anglespeedkey: CvarC;
    fn anglemod(angle: f32) -> f32;
    fn sqrt(value: f64) -> f64;
    fn V_StopPitchDrift();
}

#[no_mangle]
pub unsafe extern "C" fn CL_MouseAccel(mx: i32, my: i32) -> f32 {
    if m_accel.value == 0.0 || m_accelscale.value == 0.0 { return 0.0; }
    let (x, y) = (f64::from(mx), f64::from(my));
    let mut speed = sqrt(x * x + y * y);
    if host_frametime > 0.0 { speed /= 200.0 * host_frametime; }
    (speed * f64::from(m_accelscale.value)) as f32
}

#[no_mangle]
pub unsafe extern "C" fn CL_ClampPitch() {
    let (lower, upper) = if m_fullangles.value != 0.0 {
        (-90.0, 90.0)
    } else {
        (cl_minpitch.value, cl_maxpitch.value)
    };
    // Check in this order even for inverted user limits.
    let pitch = &mut (*CL_Motion.angles)[0];
    if *pitch > upper { *pitch = upper; }
    if *pitch < lower { *pitch = lower; }
}

unsafe fn running() -> bool {
    (in_speed.state & 1) ^ cl_alwaysrun.integer != 0
}

macro_rules! sample {
    ($button:ident) => { key_state(&raw mut $button) };
}

#[no_mangle]
pub unsafe extern "C" fn CL_AdjustAngles() {
    let f = &CL_Motion;
    if *f.intermission != 0 {
        V_StopPitchDrift();
        return;
    }
    let speed = if running() {
        (host_frametime * f64::from(cl_anglespeedkey.value)) as f32
    } else {
        host_frametime as f32
    };
    let angles = f.angles;
    if in_strafe.state & 1 == 0 {
        (*angles)[1] -= speed * cl_yawspeed.value * sample!(in_right);
        (*angles)[1] += speed * cl_yawspeed.value * sample!(in_left);
        (*angles)[1] = anglemod((*angles)[1]);
    }
    let delta = speed * cl_pitchspeed.value;
    if in_klook.state & 1 != 0 {
        V_StopPitchDrift();
        (*angles)[0] -= delta * sample!(in_forward);
        (*angles)[0] += delta * sample!(in_back);
    }
    *f.roll = 0.0;
    if *f.movetype == 5.0 {
        if sample!(in_left) != 0.0 { *f.roll = -10.0; }
        else if sample!(in_right) != 0.0 { *f.roll = 10.0; }
    }
    let up = sample!(in_lookup);
    let down = sample!(in_lookdown);
    (*angles)[0] -= delta * up;
    (*angles)[0] += delta * down;
    if up != 0.0 || down != 0.0 || *cl_wheel_pitch != 0.0 { V_StopPitchDrift(); }
    // A notch is a short held-look sweep, not a snap.
    let bank = *cl_wheel_pitch;
    if bank > 0.0 {
        (*angles)[0] += delta.min(bank);
        *cl_wheel_pitch = (bank - delta).max(0.0);
    } else if bank < 0.0 {
        (*angles)[0] -= delta.min(-bank);
        *cl_wheel_pitch = (bank + delta).min(0.0);
    }
    CL_ClampPitch();
    (*angles)[2] = (*angles)[2].clamp(-50.0, 50.0);
}

fn scale(cmd: &mut UserCommand, factor: f32) {
    cmd.forward *= factor;
    cmd.side *= factor;
    cmd.up *= factor;
}

#[no_mangle]
pub unsafe extern "C" fn CL_BaseMove(cmd: *mut UserCommand) {
    let f = &CL_Motion;
    if *f.signon != 4 { return; }
    cmd.write_bytes(0, 1);
    if *f.camera != 0 { return; }
    let cmd = &mut *cmd;
    // Raven uses fixed speeds even if the Quake cvars have been set.
    if in_strafe.state & 1 != 0 {
        cmd.side += 225.0 * sample!(in_right);
        cmd.side -= 225.0 * sample!(in_left);
    }
    cmd.side += 225.0 * sample!(in_moveright);
    cmd.side -= 225.0 * sample!(in_moveleft);
    cmd.up += cl_upspeed.value * sample!(in_up);
    cmd.up -= cl_upspeed.value * sample!(in_down);
    if in_klook.state & 1 == 0 {
        cmd.forward += 200.0 * sample!(in_forward);
        cmd.forward -= 200.0 * sample!(in_back);
    }
    let haste = *f.haste;
    if running() && haste <= 1.0 { scale(cmd, cl_movespeedkey.value); }
    if haste != 0.0 { scale(cmd, haste); }
    cmd.lightlevel = *f.light as u8;
}
