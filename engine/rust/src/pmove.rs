// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld player movement, from engine/hexenworld/shared/pmove.c
// and engine/h2shared/sv_phys.c.
// Client serverdata from engine/hexen2/cl_hw.c, frozen in pmove/tests/serverdata.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Both prediction and hwsv run one command at a time. Work directly on the
// live pmove, without borrowing the whole block mutably: collision queries
// read its crouch flag and physents during the move.

use core::ffi::c_int;
use core::mem::{align_of, offset_of, size_of};

use crate::c_cast::cvt_c;
use crate::mathlib::Vec3;
use crate::movement::{
    self, advance, basis, dot, length_f32, normalize, wish_velocity, Slide, GROUND_NORMAL_Z, STEP_SIZE,
};
use crate::movement::water::{self, Probe};
#[cfg(feature = "sv_user_hw")]
pub(super) use crate::pmovetst::MAX_PHYSENTS;
pub(super) use crate::pmovetst::pmove;
use crate::pmovetst::{
    layout, player_mins, PmTrace,
    PM_InitBoxHull, PM_PlayerMove, PM_PointContents, PM_TestPlayerPosition,
};
use crate::world_trace::{CONTENTS_EMPTY, CONTENTS_SOLID, CONTENTS_WATER};

const MOVETYPE_NONE: c_int = 0;
const MOVETYPE_FLY: c_int = 5;
const CONTENTS_SLIME: c_int = -4;
const BUTTON_JUMP: c_int = 2;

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

// The isolated collision replay links the original pmove.c instead. Keep the
// engine's bounds writable: callers change them when switching player hulls.
#[cfg(feature = "engine_storage")]
pub(super) mod storage {
    use super::{c_int, MoveVars, Vec3};
    use crate::pmovetst::PlayerMoveState;

    // Both C records contain only numbers, arrays and nullable model pointers.
    #[no_mangle]
    pub(crate) static mut pmove: PlayerMoveState = unsafe { core::mem::zeroed() };
    #[no_mangle]
    pub(crate) static mut movevars: MoveVars = unsafe { core::mem::zeroed() };
    #[no_mangle]
    pub(crate) static mut onground: c_int = 0;
    #[no_mangle]
    pub(crate) static mut waterlevel: c_int = 0;
    #[no_mangle]
    pub(crate) static mut watertype: c_int = 0;
    #[no_mangle]
    pub(crate) static mut player_mins: Vec3 = [-16.0, -16.0, 0.0];
    #[no_mangle]
    pub(crate) static mut player_maxs: Vec3 = [16.0, 16.0, 56.0];
    #[no_mangle]
    pub(crate) static mut player_maxs_crouch: Vec3 = [16.0, 16.0, 28.0];
    #[no_mangle]
    pub(crate) static mut beast_mins: Vec3 = [-48.0, -48.0, 0.0];
    #[no_mangle]
    pub(crate) static mut beast_maxs: Vec3 = [48.0, 48.0, 100.0];
}

#[cfg(feature = "engine_storage")]
pub(super) use storage::{movevars, onground, waterlevel, watertype};
#[cfg(not(feature = "engine_storage"))]
extern "C" {
    pub(super) static mut movevars: MoveVars;
    pub(super) static mut onground: c_int;
    pub(super) static mut waterlevel: c_int;
    pub(super) static mut watertype: c_int;
}

extern "C" {
    pub(super) static mut realtime: f64;
}

/// The outer parser handles msg_badread, including partially read records.
#[cfg(feature = "cl_hw_serverdata")]
pub(super) unsafe fn read_movevars(present: bool) {
    use crate::msg_io::MSG_ReadFloat;

    if !present {
        // Protocol 24: reset prediction to hwsv defaults on every signon.
        movevars = MoveVars {
            gravity: 800.0,
            stopspeed: 100.0,
            maxspeed: 360.0,
            spectatormaxspeed: 500.0,
            accelerate: 10.0,
            airaccelerate: 0.7,
            wateraccelerate: 10.0,
            friction: 4.0,
            waterfriction: 1.0,
            entgravity: 1.0,
        };
        return;
    }

    // SV_New_f writes these in movevars_t field order.
    movevars = MoveVars {
        gravity: MSG_ReadFloat(),
        stopspeed: MSG_ReadFloat(),
        maxspeed: MSG_ReadFloat(),
        spectatormaxspeed: MSG_ReadFloat(),
        accelerate: MSG_ReadFloat(),
        airaccelerate: MSG_ReadFloat(),
        wateraccelerate: MSG_ReadFloat(),
        friction: MSG_ReadFloat(),
        waterfriction: MSG_ReadFloat(),
        entgravity: MSG_ReadFloat(),
    };
}

// Live overrides target the same prediction fields as the signon snapshot.
// A truncated float still writes the reader's zero and sets msg_badread.
#[cfg(feature = "cl_hw_serverdata")]
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadMoveVar(service: c_int) {
    use crate::msg_io::MSG_ReadFloat;
    match service {
        49 => movevars.maxspeed = MSG_ReadFloat(),
        50 => movevars.entgravity = MSG_ReadFloat(),
        _ => unreachable!(),
    }
}

/// Snapshot cvars at map spawn, not on each replay. Per-player gravity is
/// applied later and must not survive a server restart.
#[cfg(feature = "sv_user_hw")]
#[no_mangle]
pub unsafe extern "C" fn SV_SetMoveVars() {
    use crate::cvar::CvarC;
    extern "C" {
        static sv_gravity: CvarC;
        static sv_stopspeed: CvarC;
        static sv_maxspeed: CvarC;
        static sv_spectatormaxspeed: CvarC;
        static sv_accelerate: CvarC;
        static sv_airaccelerate: CvarC;
        static sv_wateraccelerate: CvarC;
        static sv_friction: CvarC;
        static sv_waterfriction: CvarC;
    }
    movevars = MoveVars {
        gravity: sv_gravity.value,
        stopspeed: sv_stopspeed.value,
        maxspeed: sv_maxspeed.value,
        spectatormaxspeed: sv_spectatormaxspeed.value,
        accelerate: sv_accelerate.value,
        airaccelerate: sv_airaccelerate.value,
        wateraccelerate: sv_wateraccelerate.value,
        friction: sv_friction.value,
        waterfriction: sv_waterfriction.value,
        entgravity: 1.0,
    };
}

#[no_mangle]
pub unsafe extern "C" fn Pmove_Init() {
    PM_InitBoxHull();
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

// PM_FlyMove: the collision slide shared by all non-spectator movement.
unsafe fn slide_move(dt: f32) {
    let original = pmove.velocity;
    let mut slide = Slide::new(dt);
    for _ in 0..Slide::BUMPS {
        let end = slide.endpoint(pmove.origin, pmove.velocity);
        let hit = trace(pmove.origin, end);
        if trapped(&hit) {
            pmove.velocity = [0.0; 3];
            return;
        }
        if hit.fraction > 0.0 {
            pmove.origin = hit.endpos;
        }
        if hit.fraction == 1.0 {
            break;
        }
        touch(hit.ent);
        pmove.velocity = slide.clip(hit.fraction, hit.plane.normal, original, None).unwrap_or([0.0; 3]);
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
    if (hit.plane.normal[2] as f64) < GROUND_NORMAL_Z || distance_squared(down) > distance_squared(up) {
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
    let speed = length_f32(pmove.velocity);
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
    movement::apply_friction(&mut *(&raw mut pmove.velocity), speed, speed - drop);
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
    let target = if mode == Accel::Air { movement::air_target(speed) } else { speed };
    let add = target - dot(pmove.velocity, dir);
    // PM_AirAccelerate uses accelerate (not airaccelerate), the uncapped
    // speed and a different multiply order from PM_Accelerate.
    let amount = match mode {
        Accel::Air => movevars.accelerate * speed * dt,
        Accel::Water => movevars.wateraccelerate * dt * speed,
        _ => movevars.accelerate * dt * speed,
    };
    movement::accelerate(&mut *(&raw mut pmove.velocity), dir, add, amount)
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
    let mut dir = wish_velocity(forward, right, f, s);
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
    let wish = wish_velocity(forward, right, f, s);
    let mut dir = core::array::from_fn(|i| wish[i] + up[i] * u);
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
        onground = if (hit.plane.normal[2] as f64) < GROUND_NORMAL_Z { -1 } else { hit.ent };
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

    // Keep the pre-trace horizontal coordinates, but sample the new height.
    (waterlevel, watertype) = water::depth(|probe| {
        match probe {
            Probe::Feet => point[2] = pmove.origin[2] + player_mins[2] + 1.0,
            Probe::Waist => point[2] += 26.0,
            Probe::Eyes => point[2] += 22.0,
        }
        PM_PointContents(point.as_ptr())
    });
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
    let mut point = base.map(|x| cvt_c(x * 8.0) as f32 * 0.125);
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
    let mut dir = wish_velocity(forward, right, f, s);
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
    let (forward, right, up) = basis(pmove.angles);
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

layout!(MoveVars, PMMoveVars_sizeof, PMMoveVars_alignof,
    gravity => PMMoveVars_offsetof_gravity, stopspeed => PMMoveVars_offsetof_stopspeed,
    maxspeed => PMMoveVars_offsetof_maxspeed, spectatormaxspeed => PMMoveVars_offsetof_spectatormaxspeed,
    accelerate => PMMoveVars_offsetof_accelerate, airaccelerate => PMMoveVars_offsetof_airaccelerate,
    wateraccelerate => PMMoveVars_offsetof_wateraccelerate, friction => PMMoveVars_offsetof_friction,
    waterfriction => PMMoveVars_offsetof_waterfriction, entgravity => PMMoveVars_offsetof_entgravity);
