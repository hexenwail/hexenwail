// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld player movement, from engine/hexenworld/shared/pmove.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Both prediction and hwsv run one command at a time. Work directly on the
// target's pmove, without borrowing the whole block mutably: collision queries
// read its crouch flag and physents through pmovetst_target.c during the move.

use core::ffi::c_int;
use core::mem::{align_of, offset_of, size_of};

use crate::mathlib::{AngleVectors, Vec3};
use crate::msg_io::UsercmdC;
use crate::pmovetst::{
    dot, layout, player_mins, Physent, PmTrace, CONTENTS_EMPTY, CONTENTS_SOLID,
    PM_InitBoxHull, PM_PlayerMove, PM_PointContents, PM_TestPlayerPosition,
};

const MAX_PHYSENTS: usize = 64;
const MOVETYPE_NONE: c_int = 0;
const MOVETYPE_FLY: c_int = 5;
const CONTENTS_WATER: c_int = -3;
const CONTENTS_SLIME: c_int = -4;
const BUTTON_JUMP: c_int = 2;
const STEP_SIZE: f32 = 18.0;
const MAX_BUMPS: usize = 4;

#[repr(C)]
pub(super) struct PlayerMoveState {
    sequence: c_int,
    pub(super) origin: Vec3,
    pub(super) angles: Vec3,
    pub(super) velocity: Vec3,
    pub(super) oldbuttons: c_int,
    pub(super) waterjumptime: f32,
    pub(super) teleport_time: f32,
    pub(super) dead: c_int,
    pub(super) spectator: c_int,
    pub(super) hasted: f32,
    pub(super) movetype: c_int,
    pub(super) crouched: c_int,
    pub(super) numphysent: c_int,
    pub(super) physents: [Physent; MAX_PHYSENTS],
    pub(super) cmd: UsercmdC,
    pub(super) numtouch: c_int,
    pub(super) touchindex: [c_int; MAX_PHYSENTS],
}

#[repr(C)]
pub(super) struct MoveVars {
    gravity: f32,
    stopspeed: f32,
    pub(super) maxspeed: f32,
    spectatormaxspeed: f32,
    accelerate: f32,
    airaccelerate: f32,
    wateraccelerate: f32,
    friction: f32,
    waterfriction: f32,
    pub(super) entgravity: f32,
}

extern "C" {
    pub(super) static mut pmove: PlayerMoveState;
    pub(super) static mut movevars: MoveVars;
    pub(super) static mut onground: c_int;
    pub(super) static mut waterlevel: c_int;
    pub(super) static mut watertype: c_int;
    pub(super) static mut realtime: f64;
    fn sqrt(x: f64) -> f64;
}

#[no_mangle]
pub unsafe extern "C" fn Pmove_Init() {
    PM_InitBoxHull();
}

#[inline]
fn length(v: Vec3) -> f32 {
    // mathlib.h rounds the dot product to float before calling sqrt.
    unsafe { sqrt(dot(v, v) as f64) as f32 }
}

#[inline]
fn normalize(v: &mut Vec3) -> f32 {
    let speed = length(*v);
    if speed != 0.0 {
        let inverse = (1.0 / speed as f64) as f32;
        *v = v.map(|x| x * inverse);
    }
    speed
}

#[inline]
fn advance(start: Vec3, scale: f32, delta: Vec3) -> Vec3 {
    core::array::from_fn(|i| start[i] + scale * delta[i])
}

#[inline]
unsafe fn trace(start: Vec3, end: Vec3) -> PmTrace {
    PM_PlayerMove(start.as_ptr(), end.as_ptr())
}

#[inline]
fn trapped(hit: &PmTrace) -> bool {
    hit.startsolid != 0 || hit.allsolid != 0
}

#[inline]
unsafe fn touch(ent: c_int) {
    // Keep duplicates, including contacts from both attempts at a step.
    pmove.touchindex[pmove.numtouch as usize] = ent;
    pmove.numtouch += 1;
}

// Try sliding the original velocity along each plane without entering any
// other plane. At a crease, project the *last clipped* velocity onto it.
fn slide_velocity(original: Vec3, planes: &[Vec3]) -> Vec3 {
    let mut velocity = [0.0; 3];
    for (i, &normal) in planes.iter().enumerate() {
        let backoff = dot(original, normal);
        velocity = core::array::from_fn(|j| {
            let v = original[j] - normal[j] * backoff;
            if (v as f64).abs() < 0.1 { 0.0 } else { v }
        });
        if !planes.iter().enumerate().any(|(j, &n)| i != j && dot(velocity, n) < 0.0) {
            return velocity;
        }
    }
    if let [a, b] = planes {
        let dir = [
            a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0],
        ];
        let d = dot(dir, velocity);
        return dir.map(|x| x * d);
    }
    [0.0; 3]
}

// PM_FlyMove: the collision slide shared by all non-spectator movement.
unsafe fn slide_move(mut time_left: f32) {
    let original = pmove.velocity;
    // One new plane at most per bump, reset whenever we cover distance.
    let mut planes = [[0.0; 3]; MAX_BUMPS];
    let mut count = 0;
    for _ in 0..MAX_BUMPS {
        let end = advance(pmove.origin, time_left, pmove.velocity);
        let hit = trace(pmove.origin, end);
        if trapped(&hit) {
            pmove.velocity = [0.0; 3];
            return;
        }
        if hit.fraction > 0.0 {
            pmove.origin = hit.endpos;
            count = 0;
        }
        if hit.fraction == 1.0 {
            break;
        }
        touch(hit.ent);
        time_left -= time_left * hit.fraction;
        planes[count] = hit.plane.normal;
        count += 1;
        pmove.velocity = slide_velocity(original, &planes[..count]);
        if dot(pmove.velocity, original) <= 0.0 {
            pmove.velocity = [0.0; 3];
            break;
        }
    }
    if pmove.waterjumptime != 0.0 {
        pmove.velocity = original;
    }
}

unsafe fn ground_move(dt: f32) {
    pmove.velocity[2] = 0.0;
    if pmove.velocity[0] == 0.0 && pmove.velocity[1] == 0.0 {
        return;
    }
    let start = pmove.origin;
    let velocity = pmove.velocity;
    let dest = [start[0] + velocity[0] * dt, start[1] + velocity[1] * dt, start[2]];
    let hit = trace(start, dest);
    if hit.fraction == 1.0 {
        pmove.origin = hit.endpos;
        return;
    }

    // Compare a plain slide with a step up, slide and press back down.
    slide_move(dt);
    let down = pmove.origin;
    let down_velocity = pmove.velocity;
    pmove.origin = start;
    pmove.velocity = velocity;
    let mut above = start;
    above[2] += STEP_SIZE;
    let hit = trace(start, above);
    if !trapped(&hit) {
        pmove.origin = hit.endpos;
    }
    slide_move(dt);
    let mut below = pmove.origin;
    below[2] -= STEP_SIZE;
    let hit = trace(pmove.origin, below);
    let distance_squared = |p: Vec3| {
        let x = p[0] - start[0];
        let y = p[1] - start[1];
        x * x + y * y
    };
    let up = if trapped(&hit) { pmove.origin } else { hit.endpos };
    if (hit.plane.normal[2] as f64) < 0.7 || distance_squared(down) > distance_squared(up) {
        pmove.origin = down;
        pmove.velocity = down_velocity;
    } else {
        pmove.origin = up;
        pmove.velocity[2] = down_velocity[2];
    }
}

unsafe fn friction(dt: f32) {
    let spectator = pmove.spectator != 0;
    if !spectator && pmove.waterjumptime != 0.0 {
        return;
    }
    let speed = length(pmove.velocity);
    if speed < 1.0 {
        pmove.velocity[0] = 0.0;
        pmove.velocity[1] = 0.0;
        if spectator {
            pmove.velocity[2] = 0.0;
        }
        return;
    }
    let mut drop = 0.0;
    if spectator || onground != -1 || pmove.movetype == MOVETYPE_FLY {
        let control = if speed < movevars.stopspeed { movevars.stopspeed } else { speed };
        let mut friction = movevars.friction;
        if spectator {
            friction = (friction as f64 * 1.5) as f32;
        }
        drop += control * friction * dt;
    }
    if !spectator && waterlevel != 0 {
        drop += speed * movevars.waterfriction * waterlevel as f32 * dt;
    }
    let mut remaining = speed - drop;
    if remaining < 0.0 {
        remaining = 0.0;
    }
    let scale = remaining / speed;
    pmove.velocity = pmove.velocity.map(|v| v * scale);
}

#[derive(Clone, Copy, PartialEq)]
enum Accel {
    Normal,
    Air,
    Water,
    Spectator,
}

// The spectator also skips position integration when no speed can be added.
unsafe fn accelerate(dir: Vec3, speed: f32, dt: f32, mode: Accel) -> bool {
    if mode != Accel::Spectator && (pmove.dead != 0 || pmove.waterjumptime != 0.0) {
        return false;
    }
    let target = if mode == Accel::Air && speed > 30.0 { 30.0 } else { speed };
    let add = target - dot(pmove.velocity, dir);
    if add <= 0.0 {
        return false;
    }
    // PM_AirAccelerate uses accelerate (not airaccelerate), the uncapped
    // speed and a different multiply order from PM_Accelerate.
    let mut amount = match mode {
        Accel::Air => movevars.accelerate * speed * dt,
        Accel::Water => movevars.wateraccelerate * dt * speed,
        _ => movevars.accelerate * dt * speed,
    };
    if amount > add {
        amount = add;
    }
    pmove.velocity = advance(pmove.velocity, amount, dir);
    true
}

// Clamp each input separately so strafe running works.
#[inline]
unsafe fn command_axis(input: i16, limit: f32, divisor: f32) -> f32 {
    let mut value = input as f32;
    if value.abs() > limit {
        value = if value < 0.0 { -limit } else { limit };
    }
    value / divisor * movevars.maxspeed
}

#[inline]
fn capped(speed: f32, limit: f32) -> f32 {
    if speed > limit { limit } else { speed }
}

unsafe fn water_move(dt: f32, forward: Vec3, right: Vec3) {
    let limit = movevars.maxspeed * pmove.hasted;
    let crouched = pmove.crouched != 0;
    let divisor = if crouched { 600.0 } else { 400.0 };
    let f = command_axis(pmove.cmd.forwardmove, limit, divisor);
    let s = command_axis(pmove.cmd.sidemove, limit, divisor);
    let mut dir: Vec3 = core::array::from_fn(|i| forward[i] * f + right[i] * s);
    let idle = pmove.cmd.forwardmove == 0 && pmove.cmd.sidemove == 0 && pmove.cmd.upmove == 0;
    if idle && crouched {
        dir[2] -= 120.0;
    } else if idle || crouched {
        dir[2] -= 60.0;
    } else {
        dir[2] += pmove.cmd.upmove as f32;
    }
    let speed = capped(normalize(&mut dir), limit);
    let speed = capped((speed as f64 * 0.7) as f32, limit);
    accelerate(dir, speed, dt, Accel::Water);

    let dest = advance(pmove.origin, dt, pmove.velocity);
    let mut above = dest;
    above[2] += STEP_SIZE + 1.0;
    let hit = trace(above, dest);
    if trapped(&hit) {
        slide_move(dt);
    } else {
        pmove.origin = hit.endpos;
    }
}

unsafe fn air_move(dt: f32, mut forward: Vec3, mut right: Vec3) {
    let (f, s) = if (pmove.teleport_time as f64) < realtime {
        (pmove.cmd.forwardmove, pmove.cmd.sidemove)
    } else {
        (0, 0)
    };
    let haste = pmove.hasted;
    let limit = movevars.maxspeed * haste;
    let f = command_axis(f, limit, 400.0);
    let s = command_axis(s, limit, 400.0);
    forward[2] = 0.0;
    right[2] = 0.0;
    normalize(&mut forward);
    normalize(&mut right);
    let mut dir = [0.0; 3];
    for i in 0..2 {
        dir[i] = forward[i] * f * haste + right[i] * s * haste;
    }
    let speed = capped(normalize(&mut dir), limit);
    if onground != -1 {
        pmove.velocity[2] = 0.0;
        accelerate(dir, speed, dt, Accel::Normal);
        ground_move(dt);
    } else {
        accelerate(dir, speed, dt, Accel::Air);
        slide_move(dt);
        pmove.velocity[2] -= movevars.entgravity * movevars.gravity * dt;
    }
}

// Ring of flight: clamp the three axes, not the combined wish speed.
unsafe fn flying_move(dt: f32, mut forward: Vec3, mut right: Vec3, mut up: Vec3) {
    let limit = movevars.maxspeed * pmove.hasted;
    let f = command_axis(pmove.cmd.forwardmove, limit, 400.0);
    let s = command_axis(pmove.cmd.sidemove, limit, 400.0);
    let u = command_axis(pmove.cmd.upmove, limit, 400.0);
    normalize(&mut forward);
    normalize(&mut right);
    normalize(&mut up);
    let mut dir = core::array::from_fn(|i| forward[i] * f + right[i] * s + up[i] * u);
    let speed = normalize(&mut dir);
    accelerate(dir, speed, dt, Accel::Normal);
    slide_move(dt);
}

unsafe fn categorize_position() {
    let mut point = pmove.origin;
    point[2] -= 1.0;
    if pmove.velocity[2] > 180.0 {
        onground = -1;
    } else {
        let hit = trace(pmove.origin, point);
        onground = if (hit.plane.normal[2] as f64) < 0.7 { -1 } else { hit.ent };
        if onground != -1 {
            pmove.waterjumptime = 0.0;
            if !trapped(&hit) {
                pmove.origin = hit.endpos;
            }
        }
        if hit.ent > 0 {
            touch(hit.ent);
        }
    }

    waterlevel = 0;
    watertype = CONTENTS_EMPTY;
    point[2] = pmove.origin[2] + player_mins[2] + 1.0;
    let contents = PM_PointContents(point.as_ptr());
    if contents <= CONTENTS_WATER {
        watertype = contents;
        waterlevel = 1;
        point[2] += 26.0;
        if PM_PointContents(point.as_ptr()) <= CONTENTS_WATER {
            waterlevel = 2;
            point[2] += 22.0;
            if PM_PointContents(point.as_ptr()) <= CONTENTS_WATER {
                waterlevel = 3;
            }
        }
    }
}

unsafe fn jump_button(dt: f32) {
    if pmove.dead != 0 {
        pmove.oldbuttons |= BUTTON_JUMP;
    } else if pmove.waterjumptime != 0.0 {
        pmove.waterjumptime -= dt;
        if pmove.waterjumptime < 0.0 {
            pmove.waterjumptime = 0.0;
        }
    } else if waterlevel >= 2 {
        onground = -1;
        pmove.velocity[2] = match watertype {
            CONTENTS_WATER => 100.0,
            CONTENTS_SLIME => 80.0,
            _ => 50.0,
        };
    } else if onground != -1 && pmove.oldbuttons & BUTTON_JUMP == 0 {
        onground = -1;
        pmove.velocity[2] += 270.0;
        pmove.oldbuttons |= BUTTON_JUMP;
    }
}

unsafe fn check_water_jump(forward: Vec3) {
    if pmove.waterjumptime != 0.0 || pmove.velocity[2] < -180.0 {
        return;
    }
    let mut flat = [forward[0], forward[1], 0.0];
    normalize(&mut flat);
    let mut spot = advance(pmove.origin, 24.0, flat);
    spot[2] += 32.0;
    if PM_PointContents(spot.as_ptr()) != CONTENTS_SOLID {
        return;
    }
    spot[2] += 24.0;
    if PM_PointContents(spot.as_ptr()) == CONTENTS_EMPTY {
        pmove.velocity = [forward[0] * 200.0, forward[1] * 200.0, 275.0];
        pmove.waterjumptime = 2.0;
        pmove.oldbuttons |= BUTTON_JUMP;
    }
}

unsafe fn nudge_position() {
    let base = pmove.origin;
    let mut point = base.map(|x| {
        let scaled = x * 8.0;
        // Match the x86 C cast (cvttss2si) on non-representable inputs.
        let units = if cfg!(any(target_arch = "x86", target_arch = "x86_64"))
            && (scaled.is_nan() || scaled >= 2147483648.0)
        {
            c_int::MIN
        } else {
            scaled as c_int
        };
        units as f32 * 0.125
    });
    point[2] = (point[2] as f64 + 0.124) as f32;
    if PM_TestPlayerPosition(point.as_ptr()) != 0 {
        pmove.origin = point;
        return;
    }
    // Retry around the unquantized position in the original z/x/y order.
    for z in [-0.125, 0.0, 0.125] {
        for x in [-0.125, 0.0, 0.125] {
            for y in [-0.125, 0.0, 0.125] {
                point = [base[0] + x, base[1] + y, base[2] + z];
                if PM_TestPlayerPosition(point.as_ptr()) != 0 {
                    pmove.origin = point;
                    return;
                }
            }
        }
    }
}

unsafe fn spectator_move(dt: f32, mut forward: Vec3, mut right: Vec3) {
    friction(dt);
    let f = pmove.cmd.forwardmove as f32;
    let s = pmove.cmd.sidemove as f32;
    normalize(&mut forward);
    normalize(&mut right);
    let mut dir: Vec3 = core::array::from_fn(|i| forward[i] * f + right[i] * s);
    dir[2] += pmove.cmd.upmove as f32;
    let speed = capped(normalize(&mut dir), movevars.spectatormaxspeed);
    if accelerate(dir, speed, dt, Accel::Spectator) {
        pmove.origin = advance(pmove.origin, dt, pmove.velocity);
    }
}

#[no_mangle]
pub unsafe extern "C" fn PlayerMove() {
    let dt = (pmove.cmd.msec as f64 * 0.001) as f32;
    pmove.numtouch = 0;
    if pmove.movetype == MOVETYPE_NONE {
        pmove.oldbuttons = 0;
        pmove.cmd.buttons = 0;
        return;
    }

    // The basis uses the incoming angles, before copying the command angles.
    let mut forward = [0.0; 3];
    let mut right = [0.0; 3];
    let mut up = [0.0; 3];
    AngleVectors((&raw const pmove.angles).cast(), forward.as_mut_ptr(), right.as_mut_ptr(), up.as_mut_ptr());
    if pmove.spectator != 0 {
        spectator_move(dt, forward, right);
        return;
    }

    nudge_position();
    pmove.angles = pmove.cmd.angles;
    categorize_position();
    if waterlevel == 1 {
        check_water_jump(forward);
    }
    if pmove.velocity[2] < 0.0 && pmove.waterjumptime != 0.0 {
        pmove.waterjumptime = 0.0;
    }
    if pmove.cmd.buttons as c_int & BUTTON_JUMP != 0 {
        jump_button(dt);
    } else {
        pmove.oldbuttons &= !BUTTON_JUMP;
    }
    friction(dt);
    if waterlevel >= 2 {
        water_move(dt, forward, right);
    } else if pmove.movetype == MOVETYPE_FLY {
        flying_move(dt, forward, right, up);
    } else {
        air_move(dt, forward, right);
    }
    categorize_position();
}

// The differential harness checks both targets, including msg_io's UsercmdC.
layout!(PlayerMoveState, PMPlayerMove_sizeof, PMPlayerMove_alignof,
    sequence => PMPlayerMove_offsetof_sequence, origin => PMPlayerMove_offsetof_origin,
    angles => PMPlayerMove_offsetof_angles, velocity => PMPlayerMove_offsetof_velocity,
    oldbuttons => PMPlayerMove_offsetof_oldbuttons, waterjumptime => PMPlayerMove_offsetof_waterjumptime,
    teleport_time => PMPlayerMove_offsetof_teleport_time, dead => PMPlayerMove_offsetof_dead,
    spectator => PMPlayerMove_offsetof_spectator, hasted => PMPlayerMove_offsetof_hasted,
    movetype => PMPlayerMove_offsetof_movetype, crouched => PMPlayerMove_offsetof_crouched,
    numphysent => PMPlayerMove_offsetof_numphysent, physents => PMPlayerMove_offsetof_physents,
    cmd => PMPlayerMove_offsetof_cmd, numtouch => PMPlayerMove_offsetof_numtouch,
    touchindex => PMPlayerMove_offsetof_touchindex);
layout!(MoveVars, PMMoveVars_sizeof, PMMoveVars_alignof,
    gravity => PMMoveVars_offsetof_gravity, stopspeed => PMMoveVars_offsetof_stopspeed,
    maxspeed => PMMoveVars_offsetof_maxspeed, spectatormaxspeed => PMMoveVars_offsetof_spectatormaxspeed,
    accelerate => PMMoveVars_offsetof_accelerate, airaccelerate => PMMoveVars_offsetof_airaccelerate,
    wateraccelerate => PMMoveVars_offsetof_wateraccelerate, friction => PMMoveVars_offsetof_friction,
    waterfriction => PMMoveVars_offsetof_waterfriction, entgravity => PMMoveVars_offsetof_entgravity);
