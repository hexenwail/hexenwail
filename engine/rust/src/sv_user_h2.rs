// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II sv_user.c: ideal pitch and per-command player movement.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::mathlib::Vec3;
use crate::movement::{
    accelerate, air_target, apply_friction, basis, dot, length, length_f32, model_roll, normalize,
    set_model_facing, wish_velocity,
};
use core::array::from_fn;
use core::ffi::c_int;

use crate::cvar::CvarC;
use crate::edict_h2::EntVars;
use crate::player_h2::{cl_rollangle, cl_rollspeed, sv_player};
use crate::server_client_h2::sv;
use crate::server_client_h2::host_client;
use crate::world_trace::Trace;

#[no_mangle]
pub static mut sv_edgefriction: CvarC = CvarC::new(c"edgefriction", c"2", 0);
#[no_mangle]
pub static mut sv_altnoclip: CvarC = CvarC::new(c"sv_altnoclip", c"1", 1);
#[no_mangle]
pub static mut sv_maxspeed: CvarC = CvarC::new(c"sv_maxspeed", c"640", 2 | 4);
#[no_mangle]
pub static mut sv_accelerate: CvarC = CvarC::new(c"sv_accelerate", c"10", 0);
#[no_mangle]
pub static mut sv_idealpitchscale: CvarC = CvarC::new(c"sv_idealpitchscale", c"0.8", 0);
#[no_mangle]
pub static mut sv_idealrollscale: CvarC = CvarC::new(c"sv_idealrollscale", c"0.8", 0);

const FL_ONGROUND: i32 = 512;
const FL_WATERJUMP: i32 = 2048;
use crate::movetypes::MOVETYPE_WALK;
const MOVETYPE_NONE: f32 = crate::movetypes::MOVETYPE_NONE as f32;
const MOVETYPE_FLY: f32 = crate::movetypes::MOVETYPE_FLY as f32;
const MOVETYPE_NOCLIP: f32 = crate::movetypes::MOVETYPE_NOCLIP as f32;
const CLASS_PALADIN: f32 = 1.0;
const CLASS_DEMON: f32 = 5.0;
const PROGS_V112_CRC: i32 = 26905;

#[cfg(feature = "world_move")]
use crate::world_move::SV_Move;
extern "C" {
    static mut progs: *const crate::pr_exec::Program;
    static mut sv_friction: CvarC;
    static mut sv_stopspeed: CvarC;
    static sv_aot_friction: c_int;
    static mut host_frametime: f64;
    #[cfg(not(feature = "world_move"))]
    fn SV_Move(
        start: *mut f32,
        mins: *mut f32,
        maxs: *mut f32,
        end: *mut f32,
        kind: i32,
        pass: *mut u8,
    ) -> Trace;
    #[cfg(not(feature = "h2ded_target"))]
    fn V_ResetPitchDrift();
    fn sin(angle: f64) -> f64;
    fn cos(angle: f64) -> f64;
    fn sqrt(x: f64) -> f64;
}

/// # Safety
/// The current player and collision world are live, with the server thread
/// owning the trace state. The endpoints must not alias engine storage.
unsafe fn trace(start: &mut Vec3, end: &mut Vec3) -> Trace {
    let zero = (&raw mut crate::vec3_origin).cast();
    // SAFETY: SV_Move reads these bounds synchronously and does not retain
    // either stack endpoint. The shared zero bounds are read-only.
    unsafe { SV_Move(start.as_mut_ptr(), zero, zero, end.as_mut_ptr(), 1, sv_player.cast()) }
}

/// # Safety
/// Run on the server thread with a live current player and collision world.
/// The player's edict must stay allocated through the synchronous traces.
#[no_mangle]
pub unsafe extern "C" fn SV_SetIdealPitch() {
    // SAFETY: access the selected edict's entvars, not a guessed edict stride.
    let p = unsafe { &raw mut (*sv_player).v };
    // SAFETY: the entry contract provides these initialized player fields.
    let Some(angle) = motion::pitch_angle(unsafe { &*p }) else { return };
    // SAFETY: the C math functions take plain doubles, without pointers.
    let (s, c) = unsafe { (sin(angle as f64) as f32, cos(angle as f64) as f32) };
    // SAFETY: the live player owns this hull; don't borrow it across traces.
    let hull = unsafe { core::mem::replace(&mut (*p).hull, 0.0) };
    let mut heights = [0.0; 6];
    for (i, height) in heights.iter_mut().enumerate() {
        // SAFETY: reload the view position after each world query.
        let (origin, eye) = unsafe { ((*p).origin, (*p).view_ofs[2]) };
        let (mut top, mut bottom) = motion::pitch_probe(origin, eye, s, c, i);
        // SAFETY: stack endpoints and the live world satisfy trace's contract.
        let Trace {
            allsolid: solid,
            fraction,
            ..
        } = unsafe { trace(&mut top, &mut bottom) };
        if solid != 0 || fraction == 1.0 {
            // SAFETY: restore the same player's hull on early exit, too.
            unsafe { (*p).hull = hull };
            return;
        }
        *height = top[2] + fraction * (bottom[2] - top[2]);
    }
    // SAFETY: the edict survived all queries; the cvar is engine-thread owned.
    unsafe { (*p).hull = hull };
    if let Some(pitch) = motion::ideal_pitch(heights, unsafe { sv_idealpitchscale.value }) {
        // SAFETY: only this player's pitch is changed, after the final trace.
        unsafe { (*p).idealpitch = pitch };
    }
}

#[forbid(unsafe_code)]
mod motion {
    use super::*;

    pub(super) fn pitch_angle(p: &EntVars) -> Option<f32> {
        if p.flags as i32 & FL_ONGROUND == 0 || p.movetype == MOVETYPE_FLY {
            return None;
        }
        Some((p.angles[1] as f64 * core::f64::consts::PI * 2.0 / 360.0) as f32)
    }

    pub(super) fn pitch_probe(origin: Vec3, eye: f32, s: f32, c: f32, i: usize) -> (Vec3, Vec3) {
        let n = (i + 3) as f32;
        let top = [
            origin[0] + c * n * 12.0,
            origin[1] + s * n * 12.0,
            origin[2] + eye,
        ];
        (top, [top[0], top[1], top[2] - 160.0])
    }

    pub(super) fn ideal_pitch(heights: [f32; 6], scale: f32) -> Option<f32> {
        // C truncates to integer steps before testing against ON_EPSILON (0.1).
        let (mut dir, mut steps) = (0, 0);
        for pair in heights.windows(2) {
            let step = (pair[1] - pair[0]) as i32;
            if step != 0 {
                if dir != 0 && dir != step {
                    return None;
                }
                steps += 1;
                dir = step;
            }
        }
        if steps == 0 {
            Some(0.0)
        } else if steps >= 2 {
            Some(-(dir as f32) * scale)
        } else {
            None
        }
    }

    fn slow(v: &mut Vec3, speed: f32, control: f32, friction: f32, dt: f64) -> f32 {
        let next = (speed as f64 - dt * control as f64 * friction as f64) as f32;
        apply_friction(v, speed, next)
    }

    pub(super) fn edge_probe(p: &EntVars, v: Vec3, speed: f32) -> (Vec3, Vec3) {
        let start = [
            p.origin[0] + v[0] / speed * 16.0,
            p.origin[1] + v[1] / speed * 16.0,
            p.origin[2] + p.mins[2],
        ];
        (start, [start[0], start[1], start[2] - 34.0])
    }

    pub(super) fn ground_drag(
        p: &mut EntVars, speed: f32, fraction: f32, legacy: bool, aot: bool,
        mut factor: f32, edge: f32, stop: f32, dt: f64,
    ) {
        // Older progs do not initialize the entity's friction field.
        let friction = if legacy && aot {
            6.0
        } else {
            if legacy {
                p.friction = 1.0;
            }
            if fraction == 1.0 {
                factor *= edge;
            }
            factor * p.friction
        };
        let control = if speed < stop { stop } else { speed };
        slow(&mut p.velocity, speed, control, friction, dt);
    }

    fn cap(wish: &mut Vec3, speed: f32, max: f32) -> f32 {
        if speed > max {
            let scale = max / speed;
            *wish = wish.map(|x| x * scale);
            max
        } else {
            speed
        }
    }

    fn water_scale(p: &EntVars) -> f64 {
        if p.playerclass == CLASS_DEMON {
            0.5
        } else if p.playerclass != CLASS_PALADIN {
            0.7
        } else {
            match p.level {
                1.0 => 0.75,
                2.0 => 0.80,
                3.0 | 4.0 => 0.85,
                5.0 | 6.0 => 0.90,
                7.0 | 8.0 => 0.95,
                _ => 1.0,
            }
        }
    }

    pub(super) enum Mode {
        View { noclip: bool, water: bool },
        Air { grounded: bool },
    }

    pub(super) fn begin(
        p: &mut EntVars, dt: f64, time: f64, roll_angle: f32, roll_speed: f32, alt: bool,
    ) -> Option<Mode> {
        let kind = p.movetype;
        if kind == MOVETYPE_NONE {
            return None;
        }
        let flags = p.flags as i32;
        let punch = &mut p.punchangle;
        let len = (normalize(punch) as f64 - 10.0 * dt) as f32;
        let len = if len < 0.0 { 0.0 } else { len };
        *punch = punch.map(|x| x * len);
        if p.health <= 0.0 {
            return None;
        }
        let view = p.v_angle;
        p.angles[2] = model_roll(p.angles, p.velocity, roll_angle, roll_speed);
        if p.fixangle == 0.0 {
            set_model_facing(&mut p.angles, view[0] + punch[0], view[1] + punch[1]);
        }
        let level = p.waterlevel;
        if flags & FL_WATERJUMP != 0 {
            if time > p.teleport_time as f64 || level == 0.0 {
                p.flags = (flags & !FL_WATERJUMP) as f32;
                p.teleport_time = 0.0;
            }
            p.velocity[0] = p.movedir[0];
            p.velocity[1] = p.movedir[1];
            return None;
        }
        let noclip = kind == MOVETYPE_NOCLIP;
        let water = level >= 2.0 && !noclip;
        if (noclip && alt) || water || kind == MOVETYPE_FLY {
            Some(Mode::View { noclip, water })
        } else {
            Some(Mode::Air { grounded: flags & FL_ONGROUND != 0 })
        }
    }

    pub(super) fn view_move(
        p: &mut EntVars, cmd: Vec3, noclip: bool, water: bool,
        max: f32, friction: f32, accel: f32, dt: f64,
    ) {
        let (front, right, up) = basis(p.v_angle);
        let mut wish = wish_velocity(front, right, cmd[0], cmd[1]);
        if noclip {
            wish[2] += cmd[2] * 2.0;
            // This comparison uses the double result of VectorLength directly.
            if length(wish) > max as f64 {
                normalize(&mut wish);
                wish = wish.map(|x| x * max);
            }
            p.velocity = wish;
            return;
        }
        if water {
            wish[2] += if cmd == [0.0; 3] { -60.0 } else { cmd[2] };
        } else {
            wish = from_fn(|i| wish[i] + up[i] * cmd[2]);
        }
        let speed = length_f32(wish);
        let mut target = cap(&mut wish, speed, max);
        if water {
            target = (target as f64 * water_scale(p)) as f32;
        }
        let v = &mut p.velocity;
        let speed = length_f32(*v);
        let next = if speed != 0.0 { slow(v, speed, speed, friction, dt) } else { 0.0 };
        if target == 0.0 || target <= next {
            return;
        }
        normalize(&mut wish);
        let amount = ((accel * target) as f64 * dt) as f32;
        accelerate(v, wish, target - next, amount);
    }

    pub(super) struct AirMove {
        wish: Vec3,
        dir: Vec3,
        target: f32,
    }

    pub(super) fn air_move(p: &mut EntVars, mut cmd: Vec3, time: f64, max: f32) -> Option<AirMove> {
        let (front, right, _) = basis(p.angles);
        if time < p.teleport_time as f64 && cmd[0] < 0.0 {
            cmd[0] = 0.0;
        }
        let mut wish = wish_velocity(front, right, cmd[0], cmd[1]);
        wish[2] = if p.movetype as i32 == MOVETYPE_WALK { 0.0 } else { cmd[2] };
        let mut dir = wish;
        let speed = normalize(&mut dir);
        let target = cap(&mut wish, speed, max);
        if p.movetype == MOVETYPE_NOCLIP {
            p.velocity = wish;
            return None;
        }
        Some(AirMove { wish, dir, target })
    }

    pub(super) fn apply(v: &mut Vec3, plan: AirMove, grounded: bool, accel: f32, dt: f64) {
        let AirMove { wish, mut dir, target } = plan;
        // Ground promotes before multiplying by target. Air uses the rounded
        // float product, and normalizes again *after* the speed cap.
        let (limit, amount) = if grounded {
            (target, accel as f64 * dt * target as f64)
        } else {
            dir = wish;
            let speed = normalize(&mut dir);
            (air_target(speed), (accel * target) as f64 * dt)
        };
        accelerate(v, dir, limit - dot(*v, dir), amount as f32);
    }
}

/// # Safety
/// `p` is the current player's initialized entvars, exclusively accessible
/// between traces. The world, progs and movement cvars must be installed.
unsafe fn ground_friction(p: *mut EntVars) {
    // SAFETY: copy velocity before the trace; sqrt takes a plain double.
    let v = unsafe { (*p).velocity };
    let speed = unsafe { sqrt((v[0] * v[0] + v[1] * v[1]) as f64) } as f32;
    if speed == 0.0 {
        return;
    }
    // SAFETY: no reference to p spans the world query. Restore the exact
    // hull on return, before reading any post-trace friction settings.
    let (mut start, mut stop) = motion::edge_probe(unsafe { &*p }, v, speed);
    let hull = unsafe { core::mem::replace(&mut (*p).hull, 0.0) };
    let fraction = unsafe { trace(&mut start, &mut stop) }.fraction;
    unsafe { (*p).hull = hull };
    // SAFETY: progs and cvars belong to this server frame. The calculation
    // only borrows the player's fields until it returns, without callbacks.
    let legacy = unsafe { (*progs).crc != PROGS_V112_CRC };
    let aot = legacy && unsafe { sv_aot_friction != 0 };
    unsafe {
        motion::ground_drag(
            &mut *p, speed, fraction, legacy, aot, sv_friction.value,
            sv_edgefriction.value, sv_stopspeed.value, host_frametime,
        );
    }
}

/// # Safety
/// Run on the server thread with the current client, player, progs and
/// world installed. Player storage stays live through pitch and trace calls;
/// the engine grants exclusive field access between those calls.
#[no_mangle]
pub unsafe extern "C" fn SV_ClientThink() {
    // SAFETY: these globals select the current command's player and frame.
    // The safe calculation does not retain the mutable player borrow.
    let p = unsafe { &raw mut (*sv_player).v };
    let mode = unsafe {
        motion::begin(
            &mut *p, host_frametime, sv.time, cl_rollangle.value, cl_rollspeed.value,
            sv_altnoclip.integer != 0,
        )
    };
    let Some(mode) = mode else { return };
    // SAFETY: a live client supplied the command for this think.
    let cmd = unsafe { [(*host_client).cmd.forward, (*host_client).cmd.side, (*host_client).cmd.up] };
    match mode {
        motion::Mode::View { noclip, water } => {
            #[cfg(not(feature = "h2ded_target"))]
            if !noclip && !water {
                // SAFETY: client-only call on the engine thread, no live borrows.
                unsafe { V_ResetPitchDrift() };
            }
            // SAFETY: use live player and movement settings after pitch reset.
            unsafe {
                motion::view_move(
                    &mut *p, cmd, noclip, water, sv_maxspeed.value,
                    sv_friction.value, sv_accelerate.value, host_frametime,
                );
            }
        }
        motion::Mode::Air { grounded } => {
            // SAFETY: only copied movement values survive a possible trace.
            let plan = unsafe { motion::air_move(&mut *p, cmd, sv.time, sv_maxspeed.value) };
            let Some(plan) = plan else { return };
            if grounded {
                // SAFETY: the player and trace world remain live.
                unsafe { ground_friction(p) };
            }
            // SAFETY: resume exclusive field access after the trace.
            unsafe {
                motion::apply(&mut (*p).velocity, plan, grounded, sv_accelerate.value, host_frametime);
            }
        }
    }
}
