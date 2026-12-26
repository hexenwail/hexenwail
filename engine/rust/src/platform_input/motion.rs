// SPDX-License-Identifier: GPL-2.0-or-later
// Mouse, joystick, flick stick and gyro motion from engine/h2shared/in_sdl.c.
// Copyright (C) 2001  contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  Steven Atkinson, O.Sezer, Sander van Dijk
// Copyright (C) 2025  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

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

#[no_mangle]
pub unsafe extern "C" fn Force_CenterView_f() { (*in_client.angles)[PITCH] = 0.; }

unsafe fn mouse_move(cmd: *mut Command, x: i32, y: i32) {
    let accel = CL_MouseAccel(x, y);
    let scale = (sensitivity.value + accel) * SCR_ZoomFovScale();
    let mut counts = [x as f32, y as f32];
    for (i, v) in counts.iter_mut().enumerate() {
        if m_filter.integer != 0 { *v = (*v + MOUSE.old[i] as f32) * 0.5; }
        // Preserve both whole-count roundings unless acceleration is active.
        *v = if accel != 0. { *v * scale } else { truncf(truncf(*v) * scale) };
    }
    MOUSE.old = [x, y];
    let [mx, my] = counts;
    let strafe = *in_client.strafe & 1 != 0;
    let looking = CL_MouseLookActive() != 0;
    if strafe || (lookstrafe.integer != 0 && looking) {
        (*cmd).side += m_side.value * mx;
    } else {
        (*in_client.angles)[YAW] -= m_yaw.value * mx;
    }
    if looking { V_StopPitchDrift(); }
    if looking && !strafe {
        (*in_client.angles)[PITCH] += m_pitch.value * my;
        CL_ClampPitch();
    } else if strafe && *in_client.movetype == NOCLIP {
        (*cmd).up -= m_forward.value * my;
    } else {
        (*cmd).forward -= m_forward.value * my;
    }
    if *in_client.roll == 0. && *in_client.movetype == FLY {
        if mx < 0. { *in_client.roll = -10.; }
        if mx > 0. { *in_client.roll = 10.; }
    }
}

unsafe fn touch_move() {
    let [dx, dy] = MOUSE.touch;
    MOUSE.touch = [0.; 2];
    if dx == 0. && dy == 0. { return; }
    // CSS pixels always steer the view, even with freelook off. A real mouse
    // keeps its own filter history and uses counts rather than CSS pixels.
    let pitch = if m_pitch.value < 0. { -touch_lookspeed.value } else { touch_lookspeed.value };
    (*in_client.angles)[YAW] -= touch_lookspeed.value * dx;
    (*in_client.angles)[PITCH] += pitch * dy;
    CL_ClampPitch();
    V_StopPitchDrift();
}

unsafe fn joystick_move() {
    if RAW.stick.is_null() || Key_IsGameKey() == 0 { return; }
    const FORWARD: i32 = 1;
    const TILT: i32 = 2;
    const SIDE: i32 = 3;
    const TURN: i32 = 4;
    let speed = if (*in_client.speed & 1 != 0) ^ (cl_alwaysrun.integer != 0) {
        cl_movespeedkey.value
    } else { 1. };
    let looking = CL_MouseLookActive() != 0;
    let advanced = joyadvanced.integer != 0;
    for i in 0..RAW.axes {
        let mut control = if advanced {
            joyadvaxis[i as usize].integer
        } else {
            match i { 0 => TURN, 1 if looking => TILT, 1 => FORWARD, _ => break }
        };
        let mut value;
        let mut rate = host_frametime as f32;
        if matches!(control, 18 | 20) {
            // Relative samples are event deltas, never replay the last level.
            control &= !16;
            value = RAW.relative[i as usize];
            rate = 180.;
        } else {
            if !(FORWARD..=TURN).contains(&control) { continue; }
            value = SDL_GetJoystickAxis(RAW.stick, i) as f32 / 32768.;
            if control == TURN && (*in_client.strafe & 1 != 0 || (lookstrafe.integer != 0 && looking)) {
                control = SIDE;
                value = -value;
            }
            if value.abs() <= joy_control[control as usize - 1].threshold.value { continue; }
            if control == TURN { rate *= cl_yawspeed.value; }
            if control == TILT { rate *= cl_pitchspeed.value; }
        }
        if value == 0. || (control == TILT && !looking) { continue; }
        LAST = Device::Joystick;
        value *= joy_control[control as usize - 1].sensitivity.value * speed;
        // Sum the axes with the pad's current level, not with the mouse delta.
        match control {
            FORWARD => (*in_client.analog).forward += value * 200.,
            SIDE => (*in_client.analog).side += value * 225.,
            TURN => (*in_client.angles)[YAW] += value * rate,
            TILT => {
                if !advanced && m_pitch.value < 0. { value = -value; }
                (*in_client.angles)[PITCH] += value * rate;
                V_StopPitchDrift();
            }
            _ => unreachable!(),
        }
    }
    CL_ClampPitch();
}

#[repr(C)]
#[derive(Clone, Copy)]
struct Stick { x: f32, y: f32 }
const CENTRE: Stick = Stick { x: 0., y: 0. };
impl Stick {
    unsafe fn read(first: i32) -> Self {
        Self { x: axis(first), y: axis(first + 1) }
    }
    fn magnitude(self) -> f32 { unsafe { sqrtf(self.x * self.x + self.y * self.y) } }
    fn active(self) -> bool { self.x != 0. || self.y != 0. }
    fn scale(self, k: f32) -> Self { Self { x: self.x * k, y: self.y * k } }
    fn eased(self, deadzone: f32, outer: f32, exponent: f32) -> Self {
        let mag = self.magnitude();
        if mag <= deadzone { return CENTRE; }
        let gain = (mag - deadzone) / (1. - deadzone - outer.clamp(0., 0.5));
        let v = self.scale(gain.min(1.) / mag);
        let mag = v.magnitude();
        if mag < 0.001 { return CENTRE; }
        v.scale(unsafe { powf(mag.min(1.), exponent) } / mag)
    }
    fn direction(self, dir: i32) -> bool {
        match dir { 0 => self.x < -0.7, 1 => self.x > 0.7, 2 => self.y < -0.7, _ => self.y > 0.7 }
    }
}

unsafe fn axis(i: i32) -> f32 { SDL_GetGamepadAxis(PAD.handle, i) as f32 / 32768. }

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

#[no_mangle]
pub unsafe extern "C" fn IN_BeginMove(cmd: *mut Command, out: *mut Sample) -> i32 {
    if *in_client.camera != 0 {
        cmd.write_bytes(0, 1);
        if MOUSE.initialized {
            MOUSE.old = [0; 2];
            SDL_GetRelativeMouseState(null_mut(), null_mut());
        }
        MOUSE.touch = [0.; 2];
        return 0;
    }
    let minimized = VID_IsMinimized() != 0;
    apply_raw();
    if MOUSE.captured {
        let (mut x, mut y) = (0., 0.);
        SDL_GetRelativeMouseState(&mut x, &mut y);
        if x as i32 != 0 || y as i32 != 0 { mouse_move(cmd, x as i32, y as i32); }
    }
    touch_move();
    if minimized { return 0; }
    if PAD.handle.is_null() {
        joystick_move();
        return 0;
    }
    let speed = if *in_client.speed & 1 != 0 { cl_movespeedkey.value } else { 1. };
    let left = Stick::read(0);
    let right = Stick::read(2);
    let (raw_move, raw_look) = if joy_swapmovelook.integer != 0 { (right, left) } else { (left, right) };
    let movement = raw_move.eased(joy_deadzone_move.value, joy_outer_threshold_move.value, joy_exponent_move.value);
    let look = raw_look.eased(joy_deadzone_look.value, joy_outer_threshold_look.value, joy_exponent.value);
    let triggers = [4, 5].map(|i| (axis(i) > joy_deadzone_trigger.value) as i32);
    if movement.active() || look.active() || triggers != [0; 2] { LAST = Device::Pad; }
    let game = Key_IsGameKey();
    out.write(Sample { movement, look, raw_look, speed, game, next: if game != 0 { 4 } else { 0 }, triggers });
    1
}

#[no_mangle]
pub unsafe extern "C" fn IN_NextEdge(sample: &mut Sample) -> i32 {
    while sample.next < 6 {
        let i = sample.next;
        sample.next += 1;
        let (old, down, key) = if i < 4 {
            (OLD_MOVE.direction(i), sample.movement.direction(i), [LEFT, RIGHT, UP, DOWN][i as usize])
        } else {
            let j = i as usize - 4;
            (OLD_TRIGGERS[j] != 0, sample.triggers[j] != 0,
             if sample.game != 0 { 249 + j as i32 } else { ENTER })
        };
        if old != down {
            LAST = Device::Pad;
            return signed(key, down);
        }
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn IN_EndMove(sample: &Sample) {
    OLD_TRIGGERS = sample.triggers;
    OLD_MOVE = sample.movement;
    if sample.game != 0 {
        // Deflection is a rate: overwrite rather than accumulating it once
        // per render frame. The host clears analogmove even on menu frames.
        (*in_client.analog).side = sample.movement.x * sample.speed * 225.;
        (*in_client.analog).forward = -(sample.movement.y * sample.speed * 200.);
        if joy_flick.value != 0. {
            flick(sample.raw_look, host_frametime);
        } else {
            reset_flick();
            turn(YAW, -(sample.look.x * joy_sensitivity_yaw.value), false);
        }
        if sample.look.active() { V_StopPitchDrift(); }
        turn(PITCH, sample.look.y * joy_sensitivity_pitch.value, joy_invert.integer != 0);
        gyro_move();
        CL_ClampPitch();
    }
    joystick_move();
}

// Preserve the C double promotion through host_frametime and +=.
unsafe fn turn(axis: usize, rate: f32, invert: bool) {
    let delta = rate as f64 * host_frametime;
    let angle = (*in_client.angles)[axis] as f64;
    (*in_client.angles)[axis] = (angle + if invert { -delta } else { delta }) as f32;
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
pub(super) unsafe fn reset_flick() { FLICK = IDLE; }
#[no_mangle]
pub unsafe extern "C" fn IN_JoyFlickChanged(_: *mut CvarC) { reset_flick(); }

fn normalize(angle: f32) -> f32 {
    let d = angle + 180.;
    let turns = unsafe { floor((d * (1. / 360.)) as f64) };
    (d as f64 - turns * 360.) as f32 - 180.
}
fn ease(f: f32) -> f32 { 1. - (1. - f) * (1. - f) }

unsafe fn flick(stick: Stick, dt: f64) {
    let mut angle = normalize((atan2(stick.y as f64, stick.x as f64).to_degrees() + 90.) as f32);
    let scale = stick.magnitude();
    if scale > joy_flick_deadzone.value {
        if FLICK.scale > joy_flick_deadzone.value {
            let mut delta = normalize(angle - FLICK.angle);
            if joy_flick_noise_thresh.value > 0. {
                let k = delta.abs() / joy_flick_noise_thresh.value;
                if k < 1. {
                    delta *= 0.05 + 0.95 * (k * k);
                    angle = normalize(FLICK.angle + delta);
                }
            }
            FLICK.owed += delta;
        } else {
            FLICK.fraction = 0.;
            FLICK.yaw = angle;
            FLICK.pitch = (*in_client.angles)[PITCH];
        }
    }
    // Pay down the rotation still owed, not a gain on the stick rotation.
    let adjust = joy_flick_adjust_speed.value;
    let delta = if adjust > 0. {
        (FLICK.owed as f64 * (dt * adjust as f64).min(1.)) as f32
    } else { FLICK.owed };
    if delta.abs() as f64 > 0.01 {
        (*in_client.angles)[YAW] -= delta;
        FLICK.owed -= delta;
    }
    let fraction = if joy_flick_time.value > 0. {
        ((FLICK.fraction as f64 + dt / joy_flick_time.value as f64) as f32).clamp(0., 1.)
    } else { 1. };
    let delta = ease(fraction) - ease(FLICK.fraction);
    (*in_client.angles)[YAW] -= FLICK.yaw * delta;
    (*in_client.angles)[PITCH] -= FLICK.pitch * delta * joy_flick_recenter.value.clamp(0., 1.);
    FLICK.scale = scale;
    FLICK.angle = angle;
    FLICK.fraction = fraction;
}

const SAMPLES: u32 = 300;
static mut REMAINING: u32 = 0;
static mut SUM: [f32; 3] = [0.; 3];
static mut HELD: bool = false;
pub(super) unsafe fn calibrating() -> bool { REMAINING != 0 }
#[no_mangle]
pub unsafe extern "C" fn IN_GyroActiveDown_f() { HELD = true; }
#[no_mangle]
pub unsafe extern "C" fn IN_GyroActiveUp_f() { HELD = false; }

#[no_mangle]
pub unsafe extern "C" fn IN_GyroCalibrate_f() {
    if PAD.handle.is_null() || !PAD.gyro {
        log!(c"gyro_calibrate: no gyro-capable gamepad open\n");
        return;
    }
    SUM = [0.; 3];
    REMAINING = SAMPLES;
    log!(c"Calibrating gyro — hold controller still for ~3 seconds...\n");
}

fn gate(rate: f32, threshold: f32) -> f32 {
    let a = rate.abs();
    if threshold > 0. && a < 2. * threshold {
        rate * if a < threshold { 0. } else { (a - threshold) / threshold }
    } else { rate }
}

unsafe fn gyro_move() {
    if PAD.handle.is_null() || !PAD.gyro || gyro_enable.integer == 0 { return; }
    let mut data = [0.; 3];
    if !SDL_GetGamepadSensorData(PAD.handle, GYRO, data.as_mut_ptr(), 3) { return; }
    let rates = data.map(|v| v * (180. / core::f32::consts::PI));
    if calibrating() {
        for i in 0..3 { SUM[i] += rates[i]; }
        REMAINING -= 1;
        if REMAINING == 0 {
            Cvar_SetValueQuick(&raw mut gyro_calibration_x, SUM[0] / SAMPLES as f32);
            Cvar_SetValueQuick(&raw mut gyro_calibration_y, SUM[1] / SAMPLES as f32);
            Cvar_SetValueQuick(&raw mut gyro_calibration_z, SUM[2] / SAMPLES as f32);
            log!(c"Gyro calibrated: x=%.3f y=%.3f z=%.3f deg/s\n", gyro_calibration_x.value as f64,
                 gyro_calibration_y.value as f64, gyro_calibration_z.value as f64);
        }
        return;
    }
    if !joy_active() || *in_client.paused != 0 || Key_GetDest() != GAME ||
        *in_client.camera != 0 || *in_client.intermission != 0 { return; }
    let sign = match gyro_mode.integer {
        1 if !HELD => return,
        2 if HELD => return,
        3 if HELD => -1.,
        4 => {
            let stick = Stick::read(if joy_swapmovelook.integer != 0 { 0 } else { 2 });
            if stick.magnitude() > joy_deadzone_look.value { return; }
            1.
        }
        _ => 1.,
    };
    let yaw = if gyro_turning_axis.integer != 0 {
        rates[2] - gyro_calibration_z.value
    } else { rates[1] - gyro_calibration_y.value };
    let scale = sign * SCR_ZoomFovScale();
    let yaw = gate(yaw, gyro_noise_thresh.value) * scale;
    let pitch = gate(rates[0] - gyro_calibration_x.value, gyro_noise_thresh.value) * scale;
    turn(YAW, -(yaw * gyro_yawsensitivity.value), false);
    turn(PITCH, pitch * gyro_pitchsensitivity.value, joy_invert.integer != 0);
    if yaw != 0. || pitch != 0. { V_StopPitchDrift(); }
}
