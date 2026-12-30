// SPDX-License-Identifier: GPL-2.0-or-later
// Mouse, joystick, flick stick and gyro motion from engine/h2shared/in_sdl.c.
// Copyright (C) 2001  contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  Steven Atkinson, O.Sezer, Sander van Dijk
// Copyright (C) 2025  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::*;

cvars!(sensitivity, m_filter, m_pitch, m_yaw, m_side, m_forward, lookstrafe,
       touch_lookspeed, cl_alwaysrun, cl_movespeedkey, cl_yawspeed, cl_pitchspeed,
       joy_deadzone_move, joy_deadzone_trigger, joy_outer_threshold_move,
       joy_outer_threshold_look, joy_exponent_move, joy_exponent, joy_flick,
       joy_sensitivity_yaw, joy_sensitivity_pitch, joy_flick_time, joy_flick_recenter,
       joy_flick_deadzone, joy_flick_noise_thresh, joy_flick_adjust_speed,
       gyro_enable, gyro_turning_axis, gyro_yawsensitivity, gyro_pitchsensitivity,
       gyro_noise_thresh);

// Hexen II's usercmd_t, not HexenWorld's wire command in msg_io.
#[repr(C)]
pub struct Command {
    angles: [f32; 3],
    forward: f32,
    side: f32,
    up: f32,
    light: u8,
}

#[repr(C)]
struct Client {
    angles: *mut [f32; 3],
    roll: *mut f32,
    movetype: *const f32,
    analog: *mut Command,
    camera: *const i32,
    intermission: *const i32,
    paused: *const i32,
    speed: *const i32,
    strafe: *const i32,
}

extern "C" {
    static in_client: Client;
    static mut host_frametime: f64;
    fn CL_MouseAccel(x: i32, y: i32) -> f32;
    fn CL_MouseLookActive() -> i32;
    fn CL_ClampPitch();
    fn SCR_ZoomFovScale() -> f32;
    fn V_StopPitchDrift();
    fn VID_IsMinimized() -> i32;
    fn SDL_GetGamepadAxis(pad: Handle, axis: i32) -> i16;
    fn SDL_GetGamepadSensorData(pad: Handle, sensor: i32, data: *mut f32, count: i32) -> bool;
    fn floor(x: f64) -> f64;
    fn atan2(y: f64, x: f64) -> f64;
    fn sqrtf(x: f32) -> f32;
    fn powf(x: f32, y: f32) -> f32;
    fn truncf(x: f32) -> f32;
}

const PITCH: usize = 0;
const YAW: usize = 1;
const FLY: f32 = 5.;
const NOCLIP: f32 = 8.;

// libm is supplied by each C target, including the no_std web clients.
// These scalar functions cannot enter the engine or retain any state.
fn truncate(x: f32) -> f32 {
    // SAFETY: C truncf takes all float values by value.
    unsafe { truncf(x) }
}

fn root(x: f32) -> f32 {
    // SAFETY: C sqrtf has no pointer or caller-state preconditions.
    unsafe { sqrtf(x) }
}

fn power(x: f32, y: f32) -> f32 {
    // SAFETY: C powf accepts two floats, including nonfinite cvar values.
    unsafe { powf(x, y) }
}

fn round_down(x: f64) -> f64 {
    // SAFETY: C floor accepts any double by value.
    unsafe { floor(x) }
}

fn bearing(y: f64, x: f64) -> f64 {
    // SAFETY: C atan2 takes two doubles and no pointers.
    unsafe { atan2(y, x) }
}

/// # Safety
/// Client command thread with in_client installed.
#[no_mangle]
pub unsafe extern "C" fn Force_CenterView_f() {
    // SAFETY: in_sdl.c points at the client's permanent three-angle array.
    unsafe { (*in_client.angles)[PITCH] = 0.; }
}

/// # Safety
/// Client thread with live in_client fields and `cmd` pointing at the
/// current writable command with initialized movement fields.
unsafe fn mouse_move(cmd: *mut Command, x: i32, y: i32) {
    // SAFETY: client callbacks get only scalar counts. Read the settings
    // and previous sample in their original order around those calls.
    let accel = unsafe { CL_MouseAccel(x, y) };
    let scale = (unsafe { sensitivity.value } + accel) * unsafe { SCR_ZoomFovScale() };
    let (filter, old) = unsafe { (m_filter.integer != 0, MOUSE.old) };
    let [mx, my] = policy::counts([x, y], old, filter, accel, scale);
    // SAFETY: update history before querying mlook. The C client field
    // pointers are stable, but no borrow may span a client callback.
    unsafe { MOUSE.old = [x, y]; }
    let strafe = unsafe { *in_client.strafe } & 1 != 0;
    let looking = unsafe { CL_MouseLookActive() } != 0;
    // SAFETY: read client cvars and write only the selected command/angle.
    if strafe || (unsafe { lookstrafe.integer } != 0 && looking) {
        unsafe { (*cmd).side += m_side.value * mx; }
    } else {
        unsafe { (*in_client.angles)[YAW] -= m_yaw.value * mx; }
    }
    // SAFETY: client owns pitch drift, view angles and movement fields.
    if looking { unsafe { V_StopPitchDrift(); } }
    if looking && !strafe {
        unsafe { (*in_client.angles)[PITCH] += m_pitch.value * my; }
        unsafe { CL_ClampPitch(); }
    } else if strafe && unsafe { *in_client.movetype == NOCLIP } {
        unsafe { (*cmd).up -= m_forward.value * my; }
    } else {
        unsafe { (*cmd).forward -= m_forward.value * my; }
    }
    // SAFETY: no other client access to idealroll during this adjustment.
    if unsafe { *in_client.roll == 0. && *in_client.movetype == FLY } {
        if mx < 0. { unsafe { *in_client.roll = -10.; } }
        if mx > 0. { unsafe { *in_client.roll = 10.; } }
    }
}

/// # Safety
/// Client thread with the live view and touch accumulator.
unsafe fn touch_move() {
    // SAFETY: consume the client-owned delta before any callback can add more.
    let [dx, dy] = unsafe { core::mem::replace(&mut *(&raw mut MOUSE.touch), [0.; 2]) };
    if dx == 0. && dy == 0. { return; }
    // CSS pixels always steer the view, independently of mouse filter history.
    // SAFETY: use a short exclusive view borrow ending before pitch callbacks.
    let (angles, speed, invert) = unsafe {
        (&mut *in_client.angles, touch_lookspeed.value, m_pitch.value < 0.)
    };
    policy::touch(angles, dx, dy, speed, invert);
    // SAFETY: the view has been updated on the client thread.
    unsafe { CL_ClampPitch(); }
    unsafe { V_StopPitchDrift(); }
}

/// # Safety
/// Client thread with live client fields, registered controls and SDL input.
unsafe fn joystick_move() {
    use policy::{FORWARD, SIDE, TILT, TURN};
    // SAFETY: key and speed fields belong to the client. Only take copies
    // across calls, since other input may reset the device.
    if unsafe { RAW.stick.is_null() || Key_IsGameKey() == 0 } { return; }
    let running = unsafe { (*in_client.speed & 1 != 0) ^ (cl_alwaysrun.integer != 0) };
    let speed = if running { unsafe { cl_movespeedkey.value } } else { 1. };
    let looking = unsafe { CL_MouseLookActive() } != 0;
    // SAFETY: discovery bounded axes by the six registered axis cvars.
    let (advanced, axes) = unsafe { (joyadvanced.integer != 0, RAW.axes) };
    for i in 0..axes {
        // SAFETY: i is a current axis index; no control borrow spans SDL.
        let control = if advanced {
            unsafe { joyadvaxis[i as usize].integer }
        } else {
            match i { 0 => TURN, 1 if looking => TILT, 1 => FORWARD, _ => break }
        };
        // SAFETY: copy frame duration before querying the current axis.
        let frame = unsafe { host_frametime } as f32;
        let (value, strafe) = if matches!(control, 18 | 20) {
            // SAFETY: relative samples are event deltas, not SDL levels.
            (unsafe { RAW.relative[i as usize] }, false)
        } else {
            if !(FORWARD..=TURN).contains(&control) { continue; }
            // SAFETY: use the currently open stick, then sample key state.
            let value = unsafe { SDL_GetJoystickAxis(RAW.stick, i) } as f32 / 32768.;
            let strafe = unsafe { *in_client.strafe & 1 != 0 || (lookstrafe.integer != 0 && looking) };
            (value, strafe)
        };
        // SAFETY: the four control pairs and cvars are read only for this
        // calculation. No reference survives into a pitch callback.
        let settings = unsafe { policy::Axis {
            controls: &*(&raw const joy_control), speed, looking, frame,
            yaw_speed: cl_yawspeed.value, pitch_speed: cl_pitchspeed.value,
            invert: !advanced && m_pitch.value < 0.,
        } };
        let Some((control, delta)) = settings.motion(control, value, strafe) else { continue; };
        // Sum with the pad's current level, not with the mouse delta.
        // SAFETY: in_client supplies stable, client-owned movement and view
        // pointers; finish each scalar write before calling back into C.
        unsafe { LAST = Device::Joystick; }
        match control {
            FORWARD => unsafe { (*in_client.analog).forward += delta; },
            SIDE => unsafe { (*in_client.analog).side += delta; },
            TURN => unsafe { (*in_client.angles)[YAW] += delta; },
            TILT => {
                unsafe { (*in_client.angles)[PITCH] += delta; }
                unsafe { V_StopPitchDrift(); }
            }
            _ => unreachable!(),
        }
    }
    // SAFETY: clamp the live client view after processing all axes.
    unsafe { CL_ClampPitch(); }
}

#[repr(C)]
#[derive(Clone, Copy)]
struct Stick { x: f32, y: f32 }
const CENTRE: Stick = Stick { x: 0., y: 0. };

/// # Safety
/// The client thread must have an open gamepad; i is an SDL axis index.
unsafe fn axis(i: i32) -> f32 {
    // SAFETY: pass the current handle by value to the synchronous SDL read.
    let value = unsafe { SDL_GetGamepadAxis(PAD.handle, i) };
    value as f32 / 32768.
}

/// # Safety
/// The client thread must have an open pad; first is the left or right X axis.
unsafe fn read_stick(first: i32) -> Stick {
    // SAFETY: paired X/Y axes are adjacent; neither SDL query delivers events.
    Stick { x: unsafe { axis(first) }, y: unsafe { axis(first + 1) } }
}

#[repr(C)]
pub struct Sample {
    movement: Stick,
    look: Stick,
    raw_look: Stick,
    speed: f32,
    game: i32,
    next: i32,
    triggers: [i32; 2],
}
static mut OLD_MOVE: Stick = CENTRE;
static mut OLD_TRIGGERS: [i32; 2] = [0; 2];

/// # Safety
/// Client thread only. `cmd` must be the current initialized writable command
/// and `out` separate writable sample storage. Only a return of 1 initializes it.
#[no_mangle]
pub unsafe extern "C" fn IN_BeginMove(cmd: *mut Command, out: *mut Sample) -> i32 {
    // SAFETY: camera points into stable client state. The current command
    // is exclusively writable, including its ABI padding.
    if unsafe { *in_client.camera } != 0 {
        unsafe { cmd.write_bytes(0, 1); }
        // SAFETY: discard pending mouse motion using SDL's optional outputs.
        if unsafe { MOUSE.initialized } {
            unsafe { MOUSE.old = [0; 2]; }
            unsafe { SDL_GetRelativeMouseState(null_mut(), null_mut()); }
        }
        // SAFETY: this thread owns the touch accumulator.
        unsafe { MOUSE.touch = [0.; 2]; }
        return 0;
    }
    // SAFETY: current client window and registered mouse settings.
    let minimized = unsafe { VID_IsMinimized() } != 0;
    unsafe { apply_raw(); }
    if unsafe { MOUSE.captured } {
        let (mut x, mut y) = (0., 0.);
        // SAFETY: SDL writes two distinct locals; cmd remains live for this frame.
        unsafe { SDL_GetRelativeMouseState(&mut x, &mut y); }
        if x as i32 != 0 || y as i32 != 0 { unsafe { mouse_move(cmd, x as i32, y as i32); } }
    }
    // SAFETY: apply client touch deltas even while minimized.
    unsafe { touch_move(); }
    if minimized { return 0; }
    // SAFETY: use the current device after the mouse/touch callbacks.
    if unsafe { PAD.handle.is_null() } {
        unsafe { joystick_move(); }
        return 0;
    }
    // SAFETY: live client speed toggle and open pad. Read X/Y pairs in
    // SDL order before selecting the role of each stick.
    let speed = if unsafe { *in_client.speed } & 1 != 0 { unsafe { cl_movespeedkey.value } } else { 1. };
    let left = unsafe { read_stick(0) };
    let right = unsafe { read_stick(2) };
    // SAFETY: copy only scalar settings, not references to cvar nodes.
    let swap = unsafe { joy_swapmovelook.integer } != 0;
    let (raw_move, raw_look) = if swap { (right, left) } else { (left, right) };
    let (dead, outer, exponent) = unsafe {
        (joy_deadzone_move.value, joy_outer_threshold_move.value, joy_exponent_move.value)
    };
    let movement = raw_move.eased(dead, outer, exponent);
    let (dead, outer, exponent) = unsafe {
        (joy_deadzone_look.value, joy_outer_threshold_look.value, joy_exponent.value)
    };
    let look = raw_look.eased(dead, outer, exponent);
    // SAFETY: trigger axes on the same open pad; no client callback until
    // after LAST has been published.
    let triggers = [4, 5].map(|i| unsafe { (axis(i) > joy_deadzone_trigger.value) as i32 });
    if movement.active() || look.active() || triggers != [0; 2] { unsafe { LAST = Device::Pad; } }
    let game = unsafe { Key_IsGameKey() };
    let sample = Sample { movement, look, raw_look, speed, game, next: if game != 0 { 4 } else { 0 }, triggers };
    // SAFETY: initialize the caller's private storage once, without reading it.
    unsafe { out.write(sample); }
    1
}

/// # Safety
/// Client thread; pass the private sample initialized by IN_BeginMove and
/// deliver each returned edge before resuming.
#[no_mangle]
pub unsafe extern "C" fn IN_NextEdge(sample: &mut Sample) -> i32 {
    // SAFETY: re-read previous levels on each invocation, as a nested move
    // can change them between edges. No history borrow spans key delivery.
    let (movement, triggers) = unsafe { (OLD_MOVE, OLD_TRIGGERS) };
    let edge = sample.next_edge(movement, triggers);
    if edge != 0 {
        // SAFETY: last device is client-thread state.
        unsafe { LAST = Device::Pad; }
    }
    edge
}

/// # Safety
/// On the client thread finish a live IN_BeginMove sample after edge
/// delivery. The sample is caller-owned, not part of the client globals.
#[no_mangle]
pub unsafe extern "C" fn IN_EndMove(sample: &Sample) {
    // SAFETY: commit both levels before callbacks can process another frame.
    unsafe { OLD_TRIGGERS = sample.triggers; OLD_MOVE = sample.movement; }
    if sample.game != 0 {
        // Deflection is a rate: overwrite rather than accumulating it once
        // per render frame. The host clears analogmove even on menu frames.
        // SAFETY: in_client points to the live client analog command.
        unsafe {
            (*in_client.analog).side = sample.movement.x * sample.speed * 225.;
            (*in_client.analog).forward = -(sample.movement.y * sample.speed * 200.);
        }
        // SAFETY: use current settings and view pointers, not device state
        // captured before delivery (the pad may no longer exist).
        if unsafe { joy_flick.value } != 0. {
            unsafe { flick(sample.raw_look, host_frametime); }
        } else {
            unsafe { reset_flick(); }
            unsafe { turn(YAW, -(sample.look.x * joy_sensitivity_yaw.value), false); }
        }
        // SAFETY: client owns pitch state. No view borrow spans callbacks.
        if sample.look.active() { unsafe { V_StopPitchDrift(); } }
        unsafe { turn(PITCH, sample.look.y * joy_sensitivity_pitch.value, joy_invert.integer != 0); }
        unsafe { gyro_move(); }
        unsafe { CL_ClampPitch(); }
    }
    // SAFETY: resample the client's current unmapped stick last.
    unsafe { joystick_move(); }
}

// Preserve the C double promotion through host_frametime and +=.
/// # Safety
/// Client thread with the live view and a PITCH or YAW axis.
unsafe fn turn(axis: usize, rate: f32, invert: bool) {
    // SAFETY: the angle is exclusively accessed for the scalar calculation.
    let (angle, dt) = unsafe { (&mut (*in_client.angles)[axis], host_frametime) };
    let delta = rate as f64 * dt;
    *angle = (*angle as f64 + if invert { -delta } else { delta }) as f32;
}

struct Flick {
    yaw: f32,
    pitch: f32,
    owed: f32,
    fraction: f32,
    angle: f32,
    scale: f32,
}
const IDLE: Flick = Flick { yaw: 0., pitch: 0., owed: 0., fraction: 0., angle: 0., scale: 0. };
static mut FLICK: Flick = IDLE;

/// # Safety
/// Only the client thread may reset flick history.
pub(super) unsafe fn reset_flick() {
    // SAFETY: no history reference spans any engine call.
    unsafe { FLICK = IDLE; }
}

/// # Safety
/// Run as the client's flick cvar callback.
#[no_mangle]
pub unsafe extern "C" fn IN_JoyFlickChanged(_: *mut CvarC) {
    // SAFETY: callback owns the input thread, not the cvar argument.
    unsafe { reset_flick(); }
}

/// # Safety
/// Client thread with view angles and registered flick cvars live.
unsafe fn flick(stick: Stick, dt: f64) {
    // SAFETY: snapshot settings, borrowing only the two disjoint writable
    // fields. The calculation uses scalar libm and cannot reenter the engine.
    let config = unsafe { policy::Gesture {
        deadzone: joy_flick_deadzone.value, noise: joy_flick_noise_thresh.value,
        adjust: joy_flick_adjust_speed.value, time: joy_flick_time.value,
        recenter: joy_flick_recenter.value,
    } };
    let (state, angles) = unsafe { (&mut *(&raw mut FLICK), &mut *in_client.angles) };
    config.apply(state, angles, stick, dt);
}

const SAMPLES: u32 = 300;
static mut REMAINING: u32 = 0;
static mut SUM: [f32; 3] = [0.; 3];
static mut HELD: bool = false;

/// # Safety
/// Read only on the client thread performing calibration.
pub(super) unsafe fn calibrating() -> bool {
    // SAFETY: this thread owns the calibration countdown.
    (unsafe { REMAINING }) != 0
}

/// # Safety
/// Client command thread only.
#[no_mangle]
pub unsafe extern "C" fn IN_GyroActiveDown_f() {
    // SAFETY: client thread owns the gyro modifier.
    unsafe { HELD = true; }
}

/// # Safety
/// Client command thread only.
#[no_mangle]
pub unsafe extern "C" fn IN_GyroActiveUp_f() {
    // SAFETY: client thread owns the gyro modifier.
    unsafe { HELD = false; }
}

/// # Safety
/// Client command thread with device and console state available.
#[no_mangle]
pub unsafe extern "C" fn IN_GyroCalibrate_f() {
    // SAFETY: check client-owned device state; log text has no arguments.
    if unsafe { PAD.handle.is_null() || !PAD.gyro } {
        unsafe { log!(c"gyro_calibrate: no gyro-capable gamepad open\n"); }
        return;
    }
    // SAFETY: publish both client-owned fields before console output.
    unsafe { SUM = [0.; 3]; REMAINING = SAMPLES; }
    unsafe { log!(c"Calibrating gyro — hold controller still for ~3 seconds...\n"); }
}

/// # Safety
/// The client thread must own SDL devices, cvars and live view state.
unsafe fn gyro_move() {
    // SAFETY: check the live device again after key delivery.
    if unsafe { PAD.handle.is_null() || !PAD.gyro || gyro_enable.integer == 0 } { return; }
    let mut data = [0.; 3];
    // SAFETY: SDL writes at most three floats into this stack array.
    if !unsafe { SDL_GetGamepadSensorData(PAD.handle, GYRO, data.as_mut_ptr(), 3) } { return; }
    let rates = data.map(|v| v * (180. / core::f32::consts::PI));
    // SAFETY: the client's sample accumulators are borrowed only for the
    // calculation and released before any cvar callback.
    if unsafe { calibrating() } {
        let (sum, remaining) = unsafe { (&mut *(&raw mut SUM), &mut *(&raw mut REMAINING)) };
        for i in 0..3 { sum[i] += rates[i]; }
        *remaining -= 1;
        if *remaining == 0 {
            // SAFETY: pass registered nodes; reread SUM for each setter
            // because a previous setter can reenter calibration.
            unsafe { Cvar_SetValueQuick(&raw mut gyro_calibration_x, SUM[0] / SAMPLES as f32); }
            unsafe { Cvar_SetValueQuick(&raw mut gyro_calibration_y, SUM[1] / SAMPLES as f32); }
            unsafe { Cvar_SetValueQuick(&raw mut gyro_calibration_z, SUM[2] / SAMPLES as f32); }
            // SAFETY: three promoted doubles match the variadic format.
            unsafe {
                log!(c"Gyro calibrated: x=%.3f y=%.3f z=%.3f deg/s\n", gyro_calibration_x.value as f64,
                     gyro_calibration_y.value as f64, gyro_calibration_z.value as f64);
            }
        }
        return;
    }
    // SAFETY: in_client references stable client fields, read by value
    // around the key destination query.
    if unsafe { !joy_active() || *in_client.paused != 0 || Key_GetDest() != GAME ||
                *in_client.camera != 0 || *in_client.intermission != 0 } { return; }
    // SAFETY: the client owns gyro settings and the modifier.
    let (mode, held) = unsafe { (gyro_mode.integer, HELD) };
    if mode == 4 {
        // SAFETY: the current pad is open; choose its look X/Y pair.
        let first = if unsafe { joy_swapmovelook.integer } != 0 { 0 } else { 2 };
        let stick = unsafe { read_stick(first) };
        if stick.magnitude() > unsafe { joy_deadzone_look.value } { return; }
    }
    let Some(sign) = policy::gyro_sign(mode, held) else { return; };
    // SAFETY: read axis calibration before the zoom query and the remaining
    // cvars afterwards. No cvar reference crosses the query.
    let yaw = if unsafe { gyro_turning_axis.integer } != 0 {
        rates[2] - unsafe { gyro_calibration_z.value }
    } else { rates[1] - unsafe { gyro_calibration_y.value } };
    let scale = sign * unsafe { SCR_ZoomFovScale() };
    let (noise, x) = unsafe { (gyro_noise_thresh.value, gyro_calibration_x.value) };
    let yaw = policy::gate(yaw, noise) * scale;
    let pitch = policy::gate(rates[0] - x, noise) * scale;
    // SAFETY: apply rates to the live client angles before stopping drift.
    unsafe { turn(YAW, -(yaw * gyro_yawsensitivity.value), false); }
    unsafe { turn(PITCH, pitch * gyro_pitchsensitivity.value, joy_invert.integer != 0); }
    if yaw != 0. || pitch != 0. { unsafe { V_StopPitchDrift(); } }
}

mod policy {
    #![forbid(unsafe_code)]
    use super::*;

    pub(super) fn counts(raw: [i32; 2], old: [i32; 2], filter: bool, accel: f32, scale: f32) -> [f32; 2] {
        let mut counts = raw.map(|v| v as f32);
        for (i, v) in counts.iter_mut().enumerate() {
            if filter { *v = (*v + old[i] as f32) * 0.5; }
            // Preserve both whole-count roundings unless acceleration is active.
            *v = if accel != 0. { *v * scale } else { truncate(truncate(*v) * scale) };
        }
        counts
    }

    pub(super) fn touch(angles: &mut [f32; 3], dx: f32, dy: f32, speed: f32, invert: bool) {
        let pitch = if invert { -speed } else { speed };
        angles[YAW] -= speed * dx;
        angles[PITCH] += pitch * dy;
    }

    pub(super) const FORWARD: i32 = 1;
    pub(super) const TILT: i32 = 2;
    pub(super) const SIDE: i32 = 3;
    pub(super) const TURN: i32 = 4;

    pub(super) struct Axis<'a> {
        pub controls: &'a [Control; 4],
        pub speed: f32,
        pub looking: bool,
        pub frame: f32,
        pub yaw_speed: f32,
        pub pitch_speed: f32,
        pub invert: bool,
    }

    impl Axis<'_> {
        pub(super) fn motion(&self, mut control: i32, mut value: f32, strafe: bool) -> Option<(i32, f32)> {
            let mut rate = self.frame;
            if matches!(control, 18 | 20) {
                control &= !16;
                rate = 180.;
            } else {
                if control == TURN && strafe {
                    control = SIDE;
                    value = -value;
                }
                if value.abs() <= self.controls[control as usize - 1].threshold.value { return None; }
                if control == TURN { rate *= self.yaw_speed; }
                if control == TILT { rate *= self.pitch_speed; }
            }
            if value == 0. || (control == TILT && !self.looking) { return None; }
            value *= self.controls[control as usize - 1].sensitivity.value * self.speed;
            if control == TILT && self.invert { value = -value; }
            let factor = match control { FORWARD => 200., SIDE => 225., _ => rate };
            Some((control, value * factor))
        }
    }

    impl Stick {
        pub(super) fn magnitude(self) -> f32 { root(self.x * self.x + self.y * self.y) }
        pub(super) fn active(self) -> bool { self.x != 0. || self.y != 0. }
        fn scale(self, k: f32) -> Self { Self { x: self.x * k, y: self.y * k } }

        pub(super) fn eased(self, deadzone: f32, outer: f32, exponent: f32) -> Self {
            let mag = self.magnitude();
            if mag <= deadzone { return CENTRE; }
            let gain = (mag - deadzone) / (1. - deadzone - outer.clamp(0., 0.5));
            let v = self.scale(gain.min(1.) / mag);
            let mag = v.magnitude();
            if mag < 0.001 { return CENTRE; }
            v.scale(power(mag.min(1.), exponent) / mag)
        }

        fn direction(self, dir: i32) -> bool {
            match dir { 0 => self.x < -0.7, 1 => self.x > 0.7, 2 => self.y < -0.7, _ => self.y > 0.7 }
        }
    }

    impl Sample {
        pub(super) fn next_edge(&mut self, movement: Stick, triggers: [i32; 2]) -> i32 {
            while self.next < 6 {
                let i = self.next;
                self.next += 1;
                let (old, down, key) = if i < 4 {
                    (movement.direction(i), self.movement.direction(i), [LEFT, RIGHT, UP, DOWN][i as usize])
                } else {
                    let j = i as usize - 4;
                    (triggers[j] != 0, self.triggers[j] != 0,
                     if self.game != 0 { 249 + j as i32 } else { ENTER })
                };
                if old != down { return signed(key, down); }
            }
            0
        }
    }

    fn normalize(angle: f32) -> f32 {
        let d = angle + 180.;
        let turns = round_down((d * (1. / 360.)) as f64);
        (d as f64 - turns * 360.) as f32 - 180.
    }

    fn ease(f: f32) -> f32 { 1. - (1. - f) * (1. - f) }

    pub(super) struct Gesture {
        pub deadzone: f32,
        pub noise: f32,
        pub adjust: f32,
        pub time: f32,
        pub recenter: f32,
    }

    impl Gesture {
        pub(super) fn apply(&self, state: &mut Flick, angles: &mut [f32; 3], stick: Stick, dt: f64) {
            let mut angle = normalize((bearing(stick.y as f64, stick.x as f64).to_degrees() + 90.) as f32);
            let scale = stick.magnitude();
            if scale > self.deadzone {
                if state.scale > self.deadzone {
                    let mut delta = normalize(angle - state.angle);
                    if self.noise > 0. {
                        let k = delta.abs() / self.noise;
                        if k < 1. {
                            delta *= 0.05 + 0.95 * (k * k);
                            angle = normalize(state.angle + delta);
                        }
                    }
                    state.owed += delta;
                } else {
                    state.fraction = 0.;
                    state.yaw = angle;
                    state.pitch = angles[PITCH];
                }
            }
            // Pay down the rotation still owed, not a gain on the stick rotation.
            let delta = if self.adjust > 0. {
                (state.owed as f64 * (dt * self.adjust as f64).min(1.)) as f32
            } else { state.owed };
            if delta.abs() as f64 > 0.01 {
                angles[YAW] -= delta;
                state.owed -= delta;
            }
            let fraction = if self.time > 0. {
                ((state.fraction as f64 + dt / self.time as f64) as f32).clamp(0., 1.)
            } else { 1. };
            let delta = ease(fraction) - ease(state.fraction);
            angles[YAW] -= state.yaw * delta;
            angles[PITCH] -= state.pitch * delta * self.recenter.clamp(0., 1.);
            state.scale = scale;
            state.angle = angle;
            state.fraction = fraction;
        }
    }

    pub(super) fn gyro_sign(mode: i32, held: bool) -> Option<f32> {
        match mode {
            1 if !held => None,
            2 if held => None,
            3 if held => Some(-1.),
            _ => Some(1.),
        }
    }

    pub(super) fn gate(rate: f32, threshold: f32) -> f32 {
        let a = rate.abs();
        if threshold > 0. && a < 2. * threshold {
            rate * if a < threshold { 0. } else { (a - threshold) / threshold }
        } else { rate }
    }
}
