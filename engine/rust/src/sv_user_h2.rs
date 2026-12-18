// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II sv_user.c: ideal pitch and per-command player movement.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::mathlib::{AngleVectors, Vec3};
use core::array::from_fn;
use core::ffi::c_int;

// sv_user.c supplies the actual target's edict/client offsets and live cvars.
#[repr(C)]
struct Facts {
    flags: usize,
    movetype: usize,
    angles: usize,
    origin: usize,
    view_ofs: usize,
    hull: usize,
    idealpitch: usize,
    velocity: usize,
    mins: usize,
    friction: usize,
    punchangle: usize,
    v_angle: usize,
    health: usize,
    fixangle: usize,
    teleport_time: usize,
    waterlevel: usize,
    movedir: usize,
    playerclass: usize,
    level: usize,
    forwardmove: usize,
    sidemove: usize,
    upmove: usize,
    time: *const f64,
    pitchscale: *const f32,
    rollspeed: *const f32,
    rollangle: *const f32,
    maxspeed: *const f32,
    accelerate: *const f32,
    friction_value: *const f32,
    edgefriction: *const f32,
    stopspeed: *const f32,
    altnoclip: *const c_int,
    onground: c_int,
    waterjump: c_int,
    walk: c_int,
    fly: c_int,
    noclip: c_int,
    none: c_int,
    paladin: c_int,
    demon: c_int,
    aot_friction: c_int,
}

extern "C" {
    static SvUserH2_TargetFacts: Facts;
    static mut sv_player: *mut u8;
    static mut host_client: *mut u8;
    static mut host_frametime: f64;
    fn SvUserH2_V112() -> c_int;
    fn SvUserH2_Trace(start: *mut f32, end: *mut f32, allsolid: *mut c_int) -> f32;
    #[cfg(not(feature = "h2ded_target"))]
    fn SvUserH2_ResetDrift();
    fn sin(angle: f64) -> f64;
    fn cos(angle: f64) -> f64;
    fn sqrt(x: f64) -> f64;
}

#[derive(Clone, Copy)]
struct Player(*mut u8);

impl Player {
    unsafe fn scalar(self, field: usize) -> *mut f32 {
        self.0.add(field).cast()
    }

    unsafe fn vector(self, field: usize) -> *mut Vec3 {
        self.0.add(field).cast()
    }
}

#[no_mangle]
pub unsafe extern "C" fn SV_SetIdealPitch() {
    let f = &SvUserH2_TargetFacts;
    let p = Player(sv_player);
    if *p.scalar(f.flags) as i32 & f.onground == 0 || *p.scalar(f.movetype) == f.fly as f32 {
        return;
    }
    let yaw = (*p.vector(f.angles))[1] as f64;
    let angle = (yaw * core::f64::consts::PI * 2.0 / 360.0) as f32;
    let (s, c) = (sin(angle as f64) as f32, cos(angle as f64) as f32);
    let hull = *p.scalar(f.hull);
    *p.scalar(f.hull) = 0.0;
    let mut heights = [0.0; 6];
    for (i, height) in heights.iter_mut().enumerate() {
        let origin = *p.vector(f.origin);
        let n = (i + 3) as f32;
        let mut top = [origin[0] + c * n * 12.0, origin[1] + s * n * 12.0,
                       origin[2] + (*p.vector(f.view_ofs))[2]];
        let mut bottom = [top[0], top[1], top[2] - 160.0];
        let mut solid = 0;
        let fraction = SvUserH2_Trace(top.as_mut_ptr(), bottom.as_mut_ptr(), &mut solid);
        if solid != 0 || fraction == 1.0 {
            *p.scalar(f.hull) = hull;
            return;
        }
        *height = top[2] + fraction * (bottom[2] - top[2]);
    }
    *p.scalar(f.hull) = hull;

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
        *p.scalar(f.idealpitch) = 0.0;
    } else if steps >= 2 {
        *p.scalar(f.idealpitch) = -(dir as f32) * *f.pitchscale;
    }
}

fn dot(a: Vec3, b: Vec3) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

fn length(v: Vec3) -> f64 {
    unsafe { sqrt(dot(v, v) as f64) }
}

fn normalize(v: &mut Vec3) -> f32 {
    let speed = length(*v) as f32;
    if speed != 0.0 {
        let inverse = (1.0 / speed as f64) as f32;
        *v = v.map(|x| x * inverse);
    }
    speed
}

fn basis(angles: Vec3) -> (Vec3, Vec3, Vec3) {
    let (mut front, mut right, mut up) = ([0.0; 3], [0.0; 3], [0.0; 3]);
    unsafe { AngleVectors(angles.as_ptr(), front.as_mut_ptr(), right.as_mut_ptr(), up.as_mut_ptr()) };
    (front, right, up)
}

unsafe fn roll(f: &Facts, angles: Vec3, velocity: Vec3) -> f32 {
    let side = dot(velocity, basis(angles).1);
    let amount = if side.abs() < *f.rollspeed {
        side.abs() * *f.rollangle / *f.rollspeed
    } else {
        *f.rollangle
    };
    if side < 0.0 { -amount } else { amount }
}

fn slow(v: &mut Vec3, speed: f32, control: f32, friction: f32, dt: f64) -> f32 {
    let next = (speed as f64 - dt * control as f64 * friction as f64) as f32;
    let next = if next < 0.0 { 0.0 } else { next };
    let ratio = next / speed;
    *v = v.map(|x| x * ratio);
    next
}

unsafe fn ground_friction(f: &Facts, p: Player) {
    let v = *p.vector(f.velocity);
    let speed = sqrt((v[0] * v[0] + v[1] * v[1]) as f64) as f32;
    if speed == 0.0 {
        return;
    }
    let origin = *p.vector(f.origin);
    let mut start = [origin[0] + v[0] / speed * 16.0, origin[1] + v[1] / speed * 16.0,
                     origin[2] + (*p.vector(f.mins))[2]];
    let mut stop = [start[0], start[1], start[2] - 34.0];
    let hull = *p.scalar(f.hull);
    *p.scalar(f.hull) = 0.0;
    let mut solid = 0;
    let fraction = SvUserH2_Trace(start.as_mut_ptr(), stop.as_mut_ptr(), &mut solid);
    *p.scalar(f.hull) = hull;

    // Older progs do not initialize the entity's friction field.
    let legacy = SvUserH2_V112() == 0;
    let friction = if legacy && f.aot_friction != 0 {
        6.0
    } else {
        if legacy {
            *p.scalar(f.friction) = 1.0;
        }
        let mut factor = *f.friction_value;
        if fraction == 1.0 {
            factor *= *f.edgefriction;
        }
        factor * *p.scalar(f.friction)
    };
    let control = if speed < *f.stopspeed { *f.stopspeed } else { speed };
    slow(&mut *p.vector(f.velocity), speed, control, friction, host_frametime);
}

fn accelerate(v: &mut Vec3, dir: Vec3, add: f32, amount: f32) {
    if add <= 0.0 {
        return;
    }
    let delta = if amount > add { add } else { amount };
    *v = from_fn(|i| v[i] + delta * dir[i]);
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

unsafe fn water_scale(f: &Facts, p: Player) -> f64 {
    let class = *p.scalar(f.playerclass);
    if class == f.demon as f32 {
        0.5
    } else if class != f.paladin as f32 {
        0.7
    } else {
        match *p.scalar(f.level) {
            1.0 => 0.75,
            2.0 => 0.80,
            3.0 | 4.0 => 0.85,
            5.0 | 6.0 => 0.90,
            7.0 | 8.0 => 0.95,
            _ => 1.0,
        }
    }
}

unsafe fn view_move(f: &Facts, p: Player, cmd: Vec3, noclip: bool, water: bool) {
    #[cfg(not(feature = "h2ded_target"))]
    if !noclip && !water {
        SvUserH2_ResetDrift();
    }
    let (front, right, up) = basis(*p.vector(f.v_angle));
    let mut wish: Vec3 = from_fn(|i| front[i] * cmd[0] + right[i] * cmd[1]);
    if noclip {
        wish[2] += cmd[2] * 2.0;
        // This comparison uses the double result of VectorLength directly.
        if length(wish) > *f.maxspeed as f64 {
            normalize(&mut wish);
            wish = wish.map(|x| x * *f.maxspeed);
        }
        *p.vector(f.velocity) = wish;
        return;
    }
    if water {
        wish[2] += if cmd == [0.0; 3] { -60.0 } else { cmd[2] };
    } else {
        wish = from_fn(|i| wish[i] + up[i] * cmd[2]);
    }
    let speed = length(wish) as f32;
    let mut target = cap(&mut wish, speed, *f.maxspeed);
    if water {
        target = (target as f64 * water_scale(f, p)) as f32;
    }
    let v = &mut *p.vector(f.velocity);
    let speed = length(*v) as f32;
    let next = if speed != 0.0 {
        slow(v, speed, speed, *f.friction_value, host_frametime)
    } else {
        0.0
    };
    if target == 0.0 || target <= next {
        return;
    }
    normalize(&mut wish);
    let amount = ((*f.accelerate * target) as f64 * host_frametime) as f32;
    accelerate(v, wish, target - next, amount);
}

unsafe fn air_move(f: &Facts, p: Player, mut cmd: Vec3, grounded: bool) {
    let (front, right, _) = basis(*p.vector(f.angles));
    if *f.time < *p.scalar(f.teleport_time) as f64 && cmd[0] < 0.0 {
        cmd[0] = 0.0;
    }
    let kind = *p.scalar(f.movetype);
    let mut wish = [front[0] * cmd[0] + right[0] * cmd[1],
                    front[1] * cmd[0] + right[1] * cmd[1],
                    if kind as i32 == f.walk { 0.0 } else { cmd[2] }];
    let mut dir = wish;
    let speed = normalize(&mut dir);
    let target = cap(&mut wish, speed, *f.maxspeed);
    if kind == f.noclip as f32 {
        *p.vector(f.velocity) = wish;
        return;
    }
    // Ground acceleration promotes before multiplying by target. Air uses
    // the rounded float product, and normalizes again *after* the speed cap.
    let (limit, amount) = if grounded {
        ground_friction(f, p);
        (target, *f.accelerate as f64 * host_frametime * target as f64)
    } else {
        dir = wish;
        let speed = normalize(&mut dir);
        (if speed > 30.0 { 30.0 } else { speed }, (*f.accelerate * target) as f64 * host_frametime)
    };
    let v = &mut *p.vector(f.velocity);
    accelerate(v, dir, limit - dot(*v, dir), amount as f32);
}

#[no_mangle]
pub unsafe extern "C" fn SV_ClientThink() {
    let f = &SvUserH2_TargetFacts;
    let p = Player(sv_player);
    let kind = *p.scalar(f.movetype);
    if kind == f.none as f32 {
        return;
    }
    let flags = *p.scalar(f.flags) as i32;
    let punch = &mut *p.vector(f.punchangle);
    let len = (normalize(punch) as f64 - 10.0 * host_frametime) as f32;
    let len = if len < 0.0 { 0.0 } else { len };
    *punch = punch.map(|x| x * len);
    if *p.scalar(f.health) <= 0.0 {
        return;
    }
    let cmd = [f.forwardmove, f.sidemove, f.upmove].map(|off| *host_client.add(off).cast::<f32>());
    let view = *p.vector(f.v_angle);
    let angles = &mut *p.vector(f.angles);
    angles[2] = roll(f, *angles, *p.vector(f.velocity)) * 4.0;
    if *p.scalar(f.fixangle) == 0.0 {
        angles[0] = -(view[0] + punch[0]) / 3.0;
        angles[1] = view[1] + punch[1];
    }
    let level = *p.scalar(f.waterlevel);
    if flags & f.waterjump != 0 {
        if *f.time > *p.scalar(f.teleport_time) as f64 || level == 0.0 {
            *p.scalar(f.flags) = (flags & !f.waterjump) as f32;
            *p.scalar(f.teleport_time) = 0.0;
        }
        let movedir = *p.vector(f.movedir);
        (*p.vector(f.velocity))[0] = movedir[0];
        (*p.vector(f.velocity))[1] = movedir[1];
        return;
    }
    let noclip = kind == f.noclip as f32;
    let water = level >= 2.0 && !noclip;
    if (noclip && *f.altnoclip != 0) || water || kind == f.fly as f32 {
        view_move(f, p, cmd, noclip, water);
    } else {
        air_move(f, p, cmd, flags & f.onground != 0);
    }
}
