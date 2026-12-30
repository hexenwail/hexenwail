// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II keyboard and mouse movement from hexen2/cl_input.c.
// Tick sampling and server-forced view angles from hexen2/cl_main.c.
// Quake is a trademark of Id Software, Inc., (c) 1996 Id Software, Inc.
// All rights reserved.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

/// # Safety
/// Run once on the client thread with the command and cvar registries ready.
#[no_mangle]
pub unsafe extern "C" fn CL_InitInput() {
    // SAFETY: Each mouse control is distinct and has process lifetime.
    unsafe {
        Cvar_RegisterVariable(&raw mut m_fullangles);
        Cvar_RegisterVariable(&raw mut m_accel);
        Cvar_RegisterVariable(&raw mut m_accelscale);
    }
    // SAFETY: The same initialization phase owns the button registrations.
    unsafe { crate::cl_buttons::init() };
}

/// # Safety
/// The cvar dispatcher must supply a live registered variable with readable
/// NUL-terminated name, value and default strings on the console thread.
#[no_mangle]
pub unsafe extern "C" fn CL_FixedSpeedChanged(var: *mut CvarC) {
    // SAFETY: The callback's variable and default stay live for comparison.
    if unsafe { Cvar_HasValue(var, (*var).default_string) == 0 } {
        // SAFETY: The single %s receives the registered name; no borrow of
        // the variable is held across console processing.
        unsafe {
            CON_Printf(0, c"%s has no effect in Hexen II; movement speeds are fixed\n".as_ptr(), (*var).name);
        }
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

// SAFETY: Form only raw field addresses in permanent client storage. The
// client thread controls access at each use, just as with the C fixture.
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

/// # Safety
/// Run on the client thread with initialized mouse controls and frame time.
#[no_mangle]
pub unsafe extern "C" fn CL_MouseAccel(mx: i32, my: i32) -> f32 {
    // SAFETY: Snapshot the input controls and clock without retaining a borrow.
    let (enabled, scale, dt) = unsafe { (m_accel.value, m_accelscale.value, host_frametime) };
    mouse_accel(mx, my, enabled, scale, dt)
}

fn root(value: f64) -> f64 {
    // SAFETY: libm accepts all doubles; the input here is a sum of squares.
    unsafe { sqrt(value) }
}

#[forbid(unsafe_code)]
fn mouse_accel(mx: i32, my: i32, enabled: f32, scale: f32, dt: f64) -> f32 {
    if enabled == 0.0 || scale == 0.0 { return 0.0; }
    let (x, y) = (f64::from(mx), f64::from(my));
    let mut speed = root(x * x + y * y);
    if dt > 0.0 { speed /= 200.0 * dt; }
    (speed * f64::from(scale)) as f32
}

/// # Safety
/// The client thread must own the pitch cvars and a live, exclusively
/// writable view angle triple in the motion table.
#[no_mangle]
pub unsafe extern "C" fn CL_ClampPitch() {
    // SAFETY: Pitch is a single live field, disjoint from the cvars.
    let (pitch, full, min, max) = unsafe {
        (&mut (*CL_Motion.angles)[0], m_fullangles.value, cl_minpitch.value, cl_maxpitch.value)
    };
    clamp_pitch(pitch, full, min, max);
}

#[forbid(unsafe_code)]
fn clamp_pitch(pitch: &mut f32, full: f32, min: f32, max: f32) {
    let (lower, upper) = if full != 0.0 {
        (-90.0, 90.0)
    } else {
        (min, max)
    };
    // Check in this order even for inverted user limits.
    if *pitch > upper { *pitch = upper; }
    if *pitch < lower { *pitch = lower; }
}

#[forbid(unsafe_code)]
fn running(speed: i32, always_run: i32) -> bool {
    (speed & 1) ^ always_run != 0
}

macro_rules! sample {
    ($button:ident) => { key_state(&raw mut $button) };
}

/// # Safety
/// Run on the client thread with the input buttons, cvars, clocks and drift
/// state initialized. Motion pointers and the wheel bank must designate
/// separate live fields, with exclusive access to outputs.
#[no_mangle]
pub unsafe extern "C" fn CL_AdjustAngles() {
    // SAFETY: The current frame owns the motion table and drift state.
    if unsafe { *CL_Motion.intermission != 0 } {
        // SAFETY: No angle or button references survive this call.
        unsafe { V_StopPitchDrift() };
        return;
    }
    // SAFETY: Copy the controls and raw angle address before consuming input.
    let (angles, dt, speed_key, always_run, multiplier, strafe) = unsafe {
        (CL_Motion.angles, host_frametime, in_speed.state, cl_alwaysrun.integer,
         cl_anglespeedkey.value, in_strafe.state)
    };
    let speed = if running(speed_key, always_run) {
        (dt * f64::from(multiplier)) as f32
    } else {
        dt as f32
    };
    if strafe & 1 == 0 {
        // SAFETY: Each sample consumes the named button's edges on this thread.
        let (mut yaw, rate, right, left) = unsafe {
            ((*angles)[1], cl_yawspeed.value, sample!(in_right), sample!(in_left))
        };
        yaw -= speed * rate * right;
        yaw += speed * rate * left;
        // SAFETY: anglemod takes a scalar; the live yaw slot is ours to update.
        unsafe { (*angles)[1] = anglemod(yaw) };
    }
    // SAFETY: These controls belong to the current input sample.
    let (rate, klook) = unsafe { (cl_pitchspeed.value, in_klook.state) };
    let delta = speed * rate;
    if klook & 1 != 0 {
        // SAFETY: No input borrow crosses the drift callback.
        unsafe { V_StopPitchDrift() };
        // SAFETY: Sample forward/back only when they control the view.
        let (pitch, forward, back) = unsafe {
            (&mut (*angles)[0], sample!(in_forward), sample!(in_back))
        };
        *pitch -= delta * forward;
        *pitch += delta * back;
    }
    // SAFETY: Roll and movement type are separate fields, unrelated to buttons.
    let (roll, movetype) = unsafe { (&mut *CL_Motion.roll, *CL_Motion.movetype) };
    *roll = 0.0;
    if movetype == 5.0 {
        // SAFETY: Flight resamples after yaw; a left turn must not consume right.
        if unsafe { sample!(in_left) } != 0.0 {
            *roll = -10.0;
        // SAFETY: Only the input thread samples the remaining right edge.
        } else if unsafe { sample!(in_right) } != 0.0 {
            *roll = 10.0;
        }
    }
    // SAFETY: Button and wheel storage are disjoint from the live pitch.
    let (pitch, up, down, bank) = unsafe {
        (&mut (*angles)[0], sample!(in_lookup), sample!(in_lookdown), *cl_wheel_pitch)
    };
    *pitch -= delta * up;
    *pitch += delta * down;
    if up != 0.0 || down != 0.0 || bank != 0.0 {
        // SAFETY: The pitch borrow ended before entering drift handling.
        unsafe { V_StopPitchDrift() };
    }
    // SAFETY: Reacquire these distinct fields after any drift callback.
    let (pitch, wheel) = unsafe { (&mut (*angles)[0], &mut *cl_wheel_pitch) };
    sweep(pitch, wheel, delta);
    // SAFETY: The wheel sweep has released pitch; the view remains exclusive.
    unsafe { CL_ClampPitch() };
    // SAFETY: Only the client thread updates the current roll.
    let roll = unsafe { &mut (*angles)[2] };
    *roll = roll.clamp(-50.0, 50.0);
}

#[forbid(unsafe_code)]
fn sweep(pitch: &mut f32, wheel: &mut f32, delta: f32) {
    // A notch is a short held-look sweep, not a snap.
    let bank = *wheel;
    if bank > 0.0 {
        *pitch += delta.min(bank);
        *wheel = (bank - delta).max(0.0);
    } else if bank < 0.0 {
        *pitch -= delta.min(-bank);
        *wheel = (bank + delta).min(0.0);
    }
}

#[forbid(unsafe_code)]
fn scale(cmd: &mut UserCommand, factor: f32) {
    cmd.forward *= factor;
    cmd.side *= factor;
    cmd.up *= factor;
}

/// # Safety
/// Run on the input thread with live motion fields and buttons. Once signed
/// on, `cmd` must be aligned and exclusively writable for one UserCommand,
/// disjoint from the inputs. Its previous contents need not be initialized.
#[no_mangle]
pub unsafe extern "C" fn CL_BaseMove(cmd: *mut UserCommand) {
    // SAFETY: The client owns the live signon and camera fields.
    if unsafe { *CL_Motion.signon } != 4 { return; }
    // SAFETY: Clear the entire output including C padding before borrowing it.
    // All-zero floats and integers are valid UserCommand fields.
    unsafe { cmd.write_bytes(0, 1) };
    // SAFETY: Camera mode leaves a signed-on command fully zeroed.
    if unsafe { *CL_Motion.camera } != 0 { return; }
    // SAFETY: The initialized output is exclusive and separate from button state.
    let cmd = unsafe { &mut *cmd };
    // Raven uses fixed speeds even if the Quake cvars have been set.
    // SAFETY: The input thread owns both modifier buttons.
    let (strafe, klook) = unsafe { (in_strafe.state, in_klook.state) };
    if strafe & 1 != 0 {
        // SAFETY: Consume turn-key edges only in strafe mode.
        let (right, left) = unsafe { (sample!(in_right), sample!(in_left)) };
        cmd.side += 225.0 * right;
        cmd.side -= 225.0 * left;
    }
    // SAFETY: Sample each dedicated motion button once, in command order.
    let (move_right, move_left, up_speed, up, down) = unsafe {
        (sample!(in_moveright), sample!(in_moveleft), cl_upspeed.value,
         sample!(in_up), sample!(in_down))
    };
    cmd.side += 225.0 * move_right;
    cmd.side -= 225.0 * move_left;
    cmd.up += up_speed * up;
    cmd.up -= up_speed * down;
    if klook & 1 == 0 {
        // SAFETY: These buttons have not been diverted to pitch control.
        let (forward, back) = unsafe { (sample!(in_forward), sample!(in_back)) };
        cmd.forward += 200.0 * forward;
        cmd.forward -= 200.0 * back;
    }
    // SAFETY: All modifiers and the light sample are live for this command.
    let (haste, speed, always_run, multiplier, light) = unsafe {
        (*CL_Motion.haste, in_speed.state, cl_alwaysrun.integer, cl_movespeedkey.value, *CL_Motion.light)
    };
    if running(speed, always_run) && haste <= 1.0 { scale(cmd, multiplier); }
    if haste != 0.0 { scale(cmd, haste); }
    cmd.lightlevel = light as u8;
}

// Mouse motion is a delta consumed once. Stick deflection is a rate that
// persists across every physics tick until the next render sample.
/// # Safety
/// As for `CL_BaseMove`. The output must also be disjoint from the initialized
/// pending and analog commands; the client thread exclusively owns pending.
#[no_mangle]
pub unsafe extern "C" fn CL_BuildMove(cmd: *mut UserCommand) {
    // SAFETY: Signon is live and stable throughout command construction.
    if unsafe { *CL_Motion.signon } != 4 { return; }
    // SAFETY: The caller provides the same output and input guarantees.
    unsafe { CL_BaseMove(cmd) };
    // SAFETY: BaseMove initialized the whole output. Neither input overlaps it.
    let (cmd, pending, analog) = unsafe { (&mut *cmd, &*CL_Motion.pending, &*CL_Motion.analog) };
    for source in [pending, analog] {
        cmd.forward += source.forward;
        cmd.side += source.side;
        cmd.up += source.up;
    }
    // SAFETY: Both input borrows ended. Only the one-shot delta is cleared.
    unsafe { CL_Motion.pending.write_bytes(0, 1) };
}

/// # Safety
/// Run on the client thread with a live motion table and clock and exclusive
/// access to the forced-angle and timestamp slots.
#[no_mangle]
pub unsafe extern "C" fn CL_LatchFixAngle() {
    // SAFETY: Read the current angle triple and its frame time together.
    let (angles, now) = unsafe { (*CL_Motion.angles, realtime) };
    // SAFETY: The two destination slots are live, distinct and exclusive.
    unsafe {
        *CL_Motion.forced = angles;
        *CL_Motion.forced_at = now;
    }
}

// QC forces the view once per think (50 ms), not once per render or
// physics tick. Restore only angles: movement still accumulates while held.
/// # Safety
/// Run on the client thread with live motion fields, a stable clock and
/// exclusive access to the output angles.
#[no_mangle]
pub unsafe extern "C" fn CL_RestoreFixAngle(hold: f64) {
    // SAFETY: The current client owns both timestamps.
    let (at, now) = unsafe { (*CL_Motion.forced_at, realtime) };
    if hold > 0.0 && at > 0.0 && now - at < hold {
        // SAFETY: A latched triple is initialized and distinct from the output.
        unsafe { *CL_Motion.angles = *CL_Motion.forced };
    }
}
