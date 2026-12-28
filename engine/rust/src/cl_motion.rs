// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II keyboard and mouse movement from hexen2/cl_input.c.
// Tick sampling and server-forced view angles from hexen2/cl_main.c.
// Quake is a trademark of Id Software, Inc., (c) 1996 Id Software, Inc.
// All rights reserved.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::cl_buttons::*;
use crate::cvar::{CvarC, CVAR_ARCHIVE};
use core::ffi::c_char;
use crate::server_client_h2::UserCommand;

#[no_mangle]
pub static mut cl_upspeed: CvarC = CvarC::new(c"cl_upspeed", c"200", 0);
#[no_mangle]
pub static mut cl_forwardspeed: CvarC = CvarC::new(c"cl_forwardspeed", c"200", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_backspeed: CvarC = CvarC::new(c"cl_backspeed", c"200", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_sidespeed: CvarC = CvarC::new(c"cl_sidespeed", c"225", 0);
#[no_mangle]
pub static mut cl_movespeedkey: CvarC = CvarC::new(c"cl_movespeedkey", c"2.0", 0);
#[no_mangle]
pub static mut cl_alwaysrun: CvarC = CvarC::new(c"cl_alwaysrun", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_maxpitch: CvarC = CvarC::new(c"cl_maxpitch", c"80", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_minpitch: CvarC = CvarC::new(c"cl_minpitch", c"-70", CVAR_ARCHIVE);
#[no_mangle]
pub static mut m_fullangles: CvarC = CvarC::new(c"m_fullangles", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut m_accel: CvarC = CvarC::new(c"m_accel", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut m_accelscale: CvarC = CvarC::new(c"m_accelscale", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_yawspeed: CvarC = CvarC::new(c"cl_yawspeed", c"140", 0);
#[no_mangle]
pub static mut cl_pitchspeed: CvarC = CvarC::new(c"cl_pitchspeed", c"150", 0);
#[no_mangle]
pub static mut cl_anglespeedkey: CvarC = CvarC::new(c"cl_anglespeedkey", c"1.5", 0);
#[no_mangle]
pub static mut cl_mwheelpitch: CvarC = CvarC::new(c"cl_mwheelpitch", c"5", CVAR_ARCHIVE);

#[cfg(feature = "cvar")]
use crate::cvar::{Cvar_HasValue, Cvar_RegisterVariable};
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_HasValue(var: *const CvarC, value: *const c_char) -> i32;
    fn Cvar_RegisterVariable(var: *mut CvarC);
}

#[no_mangle]
pub unsafe extern "C" fn CL_InitInput() {
    Cvar_RegisterVariable(&raw mut m_fullangles);
    Cvar_RegisterVariable(&raw mut m_accel);
    Cvar_RegisterVariable(&raw mut m_accelscale);
    crate::cl_buttons::init();
}

#[no_mangle]
pub unsafe extern "C" fn CL_FixedSpeedChanged(var: *mut CvarC) {
    if Cvar_HasValue(var, (*var).default_string) == 0 {
        CON_Printf(0, c"%s has no effect in Hexen II; movement speeds are fixed\n".as_ptr(), (*var).name);
    }
}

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
    pending: *mut UserCommand,
    analog: *const UserCommand,
    forced: *mut [f32; 3],
    forced_at: *mut f64,
}

#[cfg(feature = "engine_storage")]
const CL_Motion: Motion = unsafe {
    use crate::cl_storage::cl;
    Motion {
        angles: &raw mut cl.view_angles,
        roll: &raw mut cl.ideal_roll,
        movetype: &raw const cl.vars.movetype,
        haste: &raw const cl.vars.hasted,
        camera: &raw const cl.vars.cameramode,
        intermission: &raw const cl.intermission,
        light: &raw const cl.light_level,
        signon: &raw const crate::client_static::cls.signon,
        pending: &raw mut cl.pending,
        analog: &raw const cl.analog,
        forced: &raw mut cl.forced_angles,
        forced_at: &raw mut cl.forced_time,
    }
};

extern "C" {
    #[cfg(not(feature = "engine_storage"))]
    static CL_Motion: Motion;
    static mut host_frametime: f64;
    static mut realtime: f64;
    fn CON_Printf(flags: u32, format: *const c_char, ...);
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

// Mouse motion is a delta consumed once. Stick deflection is a rate that
// persists across every physics tick until the next render sample.
#[no_mangle]
pub unsafe extern "C" fn CL_BuildMove(cmd: *mut UserCommand) {
    let f = &CL_Motion;
    if *f.signon != 4 { return; }
    CL_BaseMove(cmd);
    for source in [&*f.pending, &*f.analog] {
        (*cmd).forward += source.forward;
        (*cmd).side += source.side;
        (*cmd).up += source.up;
    }
    f.pending.write_bytes(0, 1);
}

#[no_mangle]
pub unsafe extern "C" fn CL_LatchFixAngle() {
    let f = &CL_Motion;
    *f.forced = *f.angles;
    *f.forced_at = realtime;
}

// QC forces the view once per think (50 ms), not once per render or
// physics tick. Restore only angles: movement still accumulates while held.
#[no_mangle]
pub unsafe extern "C" fn CL_RestoreFixAngle(hold: f64) {
    let f = &CL_Motion;
    let at = *f.forced_at;
    if hold > 0.0 && at > 0.0 && realtime - at < hold {
        *f.angles = *f.forced;
    }
}
