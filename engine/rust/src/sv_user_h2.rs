// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II sv_user.c: ideal pitch and per-command player movement.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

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
const MOVETYPE_NONE: f32 = 0.0;
const MOVETYPE_WALK: i32 = 3;
const MOVETYPE_FLY: f32 = 5.0;
const MOVETYPE_NOCLIP: f32 = 8.0;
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

unsafe fn trace(start: &mut Vec3, end: &mut Vec3) -> Trace {
    let zero = (&raw mut crate::vec3_origin).cast();
    SV_Move(
        start.as_mut_ptr(),
        zero,
        zero,
        end.as_mut_ptr(),
        1,
        sv_player.cast(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn SV_SetIdealPitch() {
    let p = &raw mut (*sv_player).v;
    if (*p).flags as i32 & FL_ONGROUND == 0 || (*p).movetype == MOVETYPE_FLY {
        return;
    }
    let yaw = ((*p).angles)[1] as f64;
    let angle = (yaw * core::f64::consts::PI * 2.0 / 360.0) as f32;
    let (s, c) = (sin(angle as f64) as f32, cos(angle as f64) as f32);
    let hull = (*p).hull;
    (*p).hull = 0.0;
    let mut heights = [0.0; 6];
    for (i, height) in heights.iter_mut().enumerate() {
        let origin = (*p).origin;
        let n = (i + 3) as f32;
        let mut top = [
            origin[0] + c * n * 12.0,
            origin[1] + s * n * 12.0,
            origin[2] + ((*p).view_ofs)[2],
        ];
        let mut bottom = [top[0], top[1], top[2] - 160.0];
        let Trace {
            allsolid: solid,
            fraction,
            ..
        } = trace(&mut top, &mut bottom);
        if solid != 0 || fraction == 1.0 {
            (*p).hull = hull;
            return;
        }
        *height = top[2] + fraction * (bottom[2] - top[2]);
    }
    (*p).hull = hull;

    // C truncates to integer steps before testing against ON_EPSILON (0.1).
    let (mut dir, mut steps) = (0, 0);
    for pair in heights.windows(2) {
        let step = (pair[1] - pair[0]) as i32;
        if step != 0 {
            if dir != 0 && dir != step {
                return;
            }
            steps += 1;
            dir = step;
        }
    }
    if steps == 0 {
        (*p).idealpitch = 0.0;
    } else if steps >= 2 {
        (*p).idealpitch = -(dir as f32) * sv_idealpitchscale.value;
    }
}

fn slow(v: &mut Vec3, speed: f32, control: f32, friction: f32, dt: f64) -> f32 {
    let next = (speed as f64 - dt * control as f64 * friction as f64) as f32;
    apply_friction(v, speed, next)
}

unsafe fn ground_friction(p: *mut EntVars) {
    let v = (*p).velocity;
    let speed = sqrt((v[0] * v[0] + v[1] * v[1]) as f64) as f32;
    if speed == 0.0 {
        return;
    }
    let origin = (*p).origin;
    let mut start = [
        origin[0] + v[0] / speed * 16.0,
        origin[1] + v[1] / speed * 16.0,
        origin[2] + ((*p).mins)[2],
    ];
    let mut stop = [start[0], start[1], start[2] - 34.0];
    let hull = (*p).hull;
    (*p).hull = 0.0;
    let fraction = trace(&mut start, &mut stop).fraction;
    (*p).hull = hull;

    // Older progs do not initialize the entity's friction field.
    let legacy = (*progs).crc != PROGS_V112_CRC;
    let friction = if legacy && sv_aot_friction != 0 {
        6.0
    } else {
        if legacy {
            (*p).friction = 1.0;
        }
        let mut factor = sv_friction.value;
        if fraction == 1.0 {
            factor *= sv_edgefriction.value;
        }
        factor * (*p).friction
    };
    let control = if speed < sv_stopspeed.value {
        sv_stopspeed.value
    } else {
        speed
    };
    slow(&mut (*p).velocity, speed, control, friction, host_frametime);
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

unsafe fn water_scale(p: *mut EntVars) -> f64 {
    let class = (*p).playerclass;
    if class == CLASS_DEMON {
        0.5
    } else if class != CLASS_PALADIN {
        0.7
    } else {
        match (*p).level {
            1.0 => 0.75,
            2.0 => 0.80,
            3.0 | 4.0 => 0.85,
            5.0 | 6.0 => 0.90,
            7.0 | 8.0 => 0.95,
            _ => 1.0,
        }
    }
}

unsafe fn view_move(p: *mut EntVars, cmd: Vec3, noclip: bool, water: bool) {
    #[cfg(not(feature = "h2ded_target"))]
    if !noclip && !water {
        V_ResetPitchDrift();
    }
    let (front, right, up) = basis((*p).v_angle);
    let mut wish = wish_velocity(front, right, cmd[0], cmd[1]);
    if noclip {
        wish[2] += cmd[2] * 2.0;
        // This comparison uses the double result of VectorLength directly.
        if length(wish) > sv_maxspeed.value as f64 {
            normalize(&mut wish);
            wish = wish.map(|x| x * sv_maxspeed.value);
        }
        (*p).velocity = wish;
        return;
    }
    if water {
        wish[2] += if cmd == [0.0; 3] { -60.0 } else { cmd[2] };
    } else {
        wish = from_fn(|i| wish[i] + up[i] * cmd[2]);
    }
    let speed = length_f32(wish);
    let mut target = cap(&mut wish, speed, sv_maxspeed.value);
    if water {
        target = (target as f64 * water_scale(p)) as f32;
    }
    let v = &mut (*p).velocity;
    let speed = length_f32(*v);
    let next = if speed != 0.0 {
        slow(v, speed, speed, sv_friction.value, host_frametime)
    } else {
        0.0
    };
    if target == 0.0 || target <= next {
        return;
    }
    normalize(&mut wish);
    let amount = ((sv_accelerate.value * target) as f64 * host_frametime) as f32;
    accelerate(v, wish, target - next, amount);
}

unsafe fn air_move(p: *mut EntVars, mut cmd: Vec3, grounded: bool) {
    let (front, right, _) = basis((*p).angles);
    if sv.time < (*p).teleport_time as f64 && cmd[0] < 0.0 {
        cmd[0] = 0.0;
    }
    let kind = (*p).movetype;
    let mut wish = wish_velocity(front, right, cmd[0], cmd[1]);
    wish[2] = if kind as i32 == MOVETYPE_WALK {
        0.0
    } else {
        cmd[2]
    };
    let mut dir = wish;
    let speed = normalize(&mut dir);
    let target = cap(&mut wish, speed, sv_maxspeed.value);
    if kind == MOVETYPE_NOCLIP {
        (*p).velocity = wish;
        return;
    }
    // Ground acceleration promotes before multiplying by target. Air uses
    // the rounded float product, and normalizes again *after* the speed cap.
    let (limit, amount) = if grounded {
        ground_friction(p);
        (
            target,
            sv_accelerate.value as f64 * host_frametime * target as f64,
        )
    } else {
        dir = wish;
        let speed = normalize(&mut dir);
        (
            air_target(speed),
            (sv_accelerate.value * target) as f64 * host_frametime,
        )
    };
    let v = &mut (*p).velocity;
    accelerate(v, dir, limit - dot(*v, dir), amount as f32);
}

#[no_mangle]
pub unsafe extern "C" fn SV_ClientThink() {
    let p = &raw mut (*sv_player).v;
    let kind = (*p).movetype;
    if kind == MOVETYPE_NONE {
        return;
    }
    let flags = (*p).flags as i32;
    let punch = &mut (*p).punchangle;
    let len = (normalize(punch) as f64 - 10.0 * host_frametime) as f32;
    let len = if len < 0.0 { 0.0 } else { len };
    *punch = punch.map(|x| x * len);
    if (*p).health <= 0.0 {
        return;
    }
    let cmd = [
        (*host_client).cmd.forward,
        (*host_client).cmd.side,
        (*host_client).cmd.up,
    ];
    let view = (*p).v_angle;
    let angles = &mut (*p).angles;
    angles[2] = model_roll(
        *angles,
        (*p).velocity,
        cl_rollangle.value,
        cl_rollspeed.value,
    );
    if (*p).fixangle == 0.0 {
        set_model_facing(angles, view[0] + punch[0], view[1] + punch[1]);
    }
    let level = (*p).waterlevel;
    if flags & FL_WATERJUMP != 0 {
        if sv.time > (*p).teleport_time as f64 || level == 0.0 {
            (*p).flags = (flags & !FL_WATERJUMP) as f32;
            (*p).teleport_time = 0.0;
        }
        let movedir = (*p).movedir;
        ((*p).velocity)[0] = movedir[0];
        ((*p).velocity)[1] = movedir[1];
        return;
    }
    let noclip = kind == MOVETYPE_NOCLIP;
    let water = level >= 2.0 && !noclip;
    if (noclip && sv_altnoclip.integer != 0) || water || kind == MOVETYPE_FLY {
        view_move(p, cmd, noclip, water);
    } else {
        air_move(p, cmd, flags & FL_ONGROUND != 0);
    }
}
