// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Shot attribution from hexen2/cl_muzzle_math.h (#567, #574).

#[repr(C)]
pub struct Candidate {
    enabled: i32,
    duration_ok: i32,
    entnum: i32,
    viewentity: i32,
    maxclients: i32,
    chase: i32,
    intermission: i32,
    dead: i32,
    gun_hidden: i32,
    has_point: i32,
    foreign_mesh: i32,
    local: i32,
    gone: i32,
    owned: i32,
    moving: i32,
    motion_known: i32,
    demo: i32,
    eye_dist: f32,
    other_dist: f32,
    front: f32,
    attack_age: f64,
    hexenworld: i32,
    hw_enabled: i32,
    once_per_attack: i32,
    gun_matches: i32,
    attack_fresh: i32,
    follower: i32,
    lead_accepted: i32,
    rtt: f64,
    pooled: i32,
}

// mz_verdict_t: offset, obstruction and pool capacity (18..20) are decided
// outside this pass. The first failure is also the player's debug message.
#[repr(i32)]
pub enum Verdict {
    Accept,
    Off,
    NoTime,
    Player,
    Chase,
    Intermission,
    Dead,
    NoGun,
    NoPoint,
    Foreign,
    Gone,
    NotMine,
    Still,
    NoAttack,
    Far,
    Behind,
    Theirs,
    NotOut,
    HwOff = 21,
    WrongGun,
    Latched,
    NoLead,
}

const ATTACK_WINDOW: f64 = 0.5;
const MAX_RTT: f64 = 0.5;

#[no_mangle]
pub extern "C" fn MZ_HW_Rtt(rtt: f64) -> f64 {
    if rtt > 0.0 {
        rtt.min(MAX_RTT)
    } else {
        0.0
    }
}

#[no_mangle]
pub extern "C" fn MZ_HW_Window(rtt: f64) -> f64 {
    ATTACK_WINDOW + MZ_HW_Rtt(rtt)
}

#[no_mangle]
pub extern "C" fn MZ_Judge(c: &Candidate) -> Verdict {
    use Verdict::*;
    let hw = c.hexenworld != 0;
    if c.enabled == 0 {
        return Off;
    }
    if hw && c.hw_enabled == 0 {
        return HwOff;
    }
    if c.duration_ok == 0 {
        return NoTime;
    }
    if c.entnum == c.viewentity || (c.entnum >= 1 && c.entnum <= c.maxclients) {
        return Player;
    }
    if c.chase != 0 {
        return Chase;
    }
    if c.intermission != 0 {
        return Intermission;
    }
    if c.dead != 0 {
        return Dead;
    }
    if c.gun_hidden != 0 {
        return NoGun;
    }
    if c.foreign_mesh != 0 {
        return Foreign;
    }
    if c.has_point == 0 {
        return NoPoint;
    }
    if hw && c.gun_matches == 0 {
        return WrongGun;
    }
    // Pooled and packet shots may already have flown two server ticks.
    let pooled = hw && c.pooled != 0;
    if pooled && (c.eye_dist > 32.0 || c.front > 208.0) {
        return Far;
    }
    if c.eye_dist > 48.0 {
        return Far;
    }
    if c.front <= 0.0 {
        return Behind;
    }
    let window = if hw {
        MZ_HW_Window(c.rtt)
    } else {
        ATTACK_WINDOW
    };
    let attacked = c.attack_age >= 0.0 && c.attack_age <= window;
    // Only a local H2 server can provide authoritative edict ownership.
    if c.local != 0 && !hw {
        if c.gone != 0 {
            return Gone;
        }
        if c.owned == 0 {
            return NotMine;
        }
        if c.moving == 0 {
            return Still;
        }
        return if attacked { Accept } else { NoAttack };
    }
    if pooled && c.other_dist >= 0.0 && c.other_dist < 32.0 {
        return Theirs;
    }
    if c.other_dist >= 0.0 && c.other_dist < c.eye_dist {
        return Theirs;
    }
    if c.motion_known != 0 && c.moving == 0 {
        return NotOut;
    }
    if (c.demo == 0 || hw) && !attacked {
        return NoAttack;
    }
    if hw {
        if c.follower != 0 {
            if c.lead_accepted == 0 {
                return NoLead;
            }
        } else if c.attack_fresh == 0 && c.once_per_attack != 0 {
            return Latched;
        }
    }
    Accept
}

type Point = [f32; 3];

// Inverse smoothstep has zero slope at both ends, preserving velocity
// on departure and when rejoining the real path.
#[no_mangle]
pub extern "C" fn MZ_Weight(age: f64, duration: f64) -> f32 {
    if duration <= 0.0 || age >= duration {
        return 0.0;
    }
    if age <= 0.0 {
        return 1.0;
    }
    let s = age / duration;
    ((1.0 - s) * (1.0 - s) * (1.0 + 2.0 * s)) as f32
}

#[no_mangle]
pub extern "C" fn MZ_OffsetTooLong(offset: &Point) -> i32 {
    const MAX_OFFSET: f32 = 40.0;
    let [x, y, z] = *offset;
    (x * x + y * y + z * z > MAX_OFFSET * MAX_OFFSET) as i32
}

#[no_mangle]
pub extern "C" fn MZ_OffsetTooLongShifted(offset: &Point, eyeshift: &Point) -> i32 {
    let rest = core::array::from_fn(|i| offset[i] - eyeshift[i]);
    MZ_OffsetTooLong(&rest)
}

// A large correction must still converge on the real position as the cap decays.
#[no_mangle]
pub extern "C" fn MZ_HoldProgress(prev: &Point, u: &Point, cap: f32, drawn: &mut Point) {
    let mut behind =
        (prev[0] - drawn[0]) * u[0] + (prev[1] - drawn[1]) * u[1] + (prev[2] - drawn[2]) * u[2];
    if behind <= 0.0 {
        return;
    }
    if behind > cap {
        behind = cap;
    }
    for i in 0..3 {
        drawn[i] += u[i] * behind;
    }
}

// Keep the C update order even when both particle endpoints share a buffer.
#[no_mangle]
pub unsafe extern "C" fn MZ_TrailOnSlide(
    drawn_valid: i32,
    drawn: *const Point,
    offset: &Point,
    weight: f32,
    from: *mut Point,
    to: *mut Point,
) {
    for i in 0..3 {
        if drawn_valid != 0 {
            (*from)[i] = (*drawn)[i];
        }
        (*to)[i] += weight * offset[i];
    }
}

pub(crate) fn dot(a: Point, b: Point) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
pub(crate) fn root(x: f32) -> f32 {
    extern "C" {
        fn sqrt(x: f64) -> f64;
    }
    unsafe { sqrt(x as f64) as f32 }
}

fn delta(a: &Point, b: &Point) -> Point {
    core::array::from_fn(|i| a[i] - b[i])
}
fn length(d: Point) -> f32 {
    root(dot(d, d))
}

// Choose by lateral and vertical distance only. Keep the first barrel on ties.
#[no_mangle]
pub unsafe extern "C" fn MZ_Nearest(points: *const Point, count: i32, target: &Point) -> i32 {
    let mut best = -1;
    let mut best_dist = 0.0;
    for i in 0..count {
        let p = &*points.add(i as usize);
        let r = p[1] - target[1];
        let u = p[2] - target[2];
        let dist = r * r + u * u;
        if best < 0 || dist < best_dist {
            best = i;
            best_dist = dist;
        }
    }
    best
}

// A remote shot must fly at least 200 units/s along the view and stay
// within 60 degrees of forward. Retain double precision for elapsed time.
#[no_mangle]
pub extern "C" fn MZ_FliesOut(d: &Point, dt: f64, fwd: &Point) -> i32 {
    let along = dot(*d, *fwd);
    (dt > 0.0 && f64::from(along) >= 200.0 * dt && along >= 0.5 * length(*d)) as i32
}

#[no_mangle]
pub extern "C" fn MZ_SegmentDist(a: &Point, b: &Point, p: &Point) -> f32 {
    let ab = delta(b, a);
    let ap = delta(p, a);
    let len2 = dot(ab, ab);
    if len2 == 0.0 {
        return length(ap);
    }
    let t = (dot(ap, ab) / len2).clamp(0.0, 1.0);
    length(core::array::from_fn(|i| ap[i] - ab[i] * t))
}

#[no_mangle]
pub extern "C" fn MZ_IsChild(parent_dist: f32, eye_dist: f32) -> i32 {
    (parent_dist <= 32.0 && parent_dist < eye_dist) as i32
}

#[no_mangle]
pub extern "C" fn MZ_BoundsRadius(mins: &Point, maxs: &Point) -> f32 {
    length(core::array::from_fn(|i| mins[i].abs().max(maxs[i].abs())))
}

// Use the viewmodel depth slice only while the shot's near side is
// closer than the far side of the gun (#1197).
#[no_mangle]
pub extern "C" fn MZ_InGunReach(
    shot: &Point,
    shot_radius: f32,
    eye: &Point,
    gun: &Point,
    gun_radius: f32,
) -> i32 {
    (length(delta(shot, eye)) - shot_radius < length(delta(gun, eye)) + gun_radius) as i32
}
